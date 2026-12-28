/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ps4.c - PS4 platform support on top of ps4/disp (bare-metal drivers that
 * are linked into the stub, see the Makefile):
 *  - PS4 detection: Sony southbridge (vendor 0x104D) at PCI 0:20.4, read
 *    through CF8/CFC, or ECAM 0xF8000000 if CF8 gives all ones;
 *  - console output on the southbridge UART through ps4/disp/uart.c (waits
 *    for THRE+TEMT, pause after every line), used by uart.c for every byte
 *    of the stub log and of the UEFI ConOut;
 *  - display: disp_init() (Liverpool DCE8 + DP link + MN86471A/MN864729
 *    DP->HDMI bridge over ICC) at 1080p60, 720p60 as fallback, then the GOP
 *    on the new linear 32 bpp scanout buffer in the VRAM carve-out.
 * Nothing here runs unless ps4_detect() found the southbridge, so QEMU and
 * PCs keep the other GOP backends.
 */
#include "stub.h"
#include "ps4disp.h"
#include "ps4/disp/dint.h"
#include "ps4/disp/disp.h"
#include "ps4/disp/icc.h"
#include "ps4/disp/uart.h"
#include "ps4mon.h"

extern int disp_link_unverified;    /* ps4/disp/dpriv.h */
void dce8_pipes_dump(const char *tag);
void gpu_engines_dump(const char *tag);

UINT32 g_ps4_sb;

#define SB_DEV          0x14
#define SB_FN           4
#define GPU_FIXED_BAR   0xE4800000ULL   /* register BAR as ps4-kexec programs it */
#define mmMC_VM_FB_LOCATION 0x809
#define mmMC_VM_FB_OFFSET   0x81a

static const char *sb_name(UINT32 id)
{
    switch (id >> 16) {
    case 0x90A1: return "Aeolia";
    case 0x90CC: return "Belize";
    case 0x90DB: return "Baikal";
    default: return "unknown Sony southbridge";
    }
}

UINT32 ps4_detect(void)
{
    UINT32 id = pci_cfg_read32(0, SB_DEV, SB_FN, 0);

    /* Before setup_paging(): the loader identity maps 0-4 GiB. */
    if (id == 0xFFFFFFFF)
        id = mmio_read32(PS4_ECAM + (SB_DEV << 15 | SB_FN << 12));
    g_ps4_sb = (id & 0xFFFF) == 0x104D ? id : 0;
    return g_ps4_sb;
}

/* g_uart_tx: one byte if the UART takes it now; a '\n' alone gets its '\r'. */
static int uart_tx(UINT8 c)
{
    static UINT8 prev;
    int add_cr = c == '\n' && prev != '\r';

    if (!ps4_uart_try(add_cr ? '\r' : c))
        return 0;
    prev = add_cr ? '\r' : c;
    return !add_cr;
}

void ps4_init(const char *cmdline, const UINT8 *bp)
{
#ifdef PS4_BUILTIN_OPTS
    /* Test builds (test-squares bundles): options without touching bootargs.txt. */
    static char opts[4096 + sizeof(PS4_BUILTIN_OPTS) + 1];
    UINTN n = strlen(cmdline);

    memcpy(opts, cmdline, n);
    opts[n] = ' ';
    memcpy(opts + n + 1, PS4_BUILTIN_OPTS, sizeof(PS4_BUILTIN_OPTS));
    cmdline = opts;
#endif
    disp_cmdline = cmdline;
    disp_verbose = g_debug != 0;
    disp_boot_params = (unsigned char *)(UINTN)bp;
    disp_log_hook = kputs;
    disp_idle_hook = uart_poll;
    if (!g_uart_mmio)
        return;
    /* The stub already chose the UART (uart= option, southbridge id). */
    ps4_uart.base = g_uart_base;
    ps4_uart.mmio = 1;
    ps4_uart.sbid = g_ps4_sb;
    ps4_uart.kind = "mmio32";
    ps4_uart.t0 = rdtsc();
    ps4_uart.ready = 1;
    ps4_uart_init(0);   /* identity mapped: also valid on the OS page tables after ExitBootServices() */
    g_uart_tx = uart_tx;
}

void ps4_report(void)
{
#ifdef PS4_BUILTIN_OPTS
    kprintf("PS4: test build, built-in options \"%s\"\n", PS4_BUILTIN_OPTS);
#endif
    if (!g_ps4_sb) {
        BOOT_INFO("PS4: no Sony southbridge at PCI 0:20.4 (0x%08x): not a PS4, generic display backends\n",
                pci_cfg_read32(0, SB_DEV, SB_FN, 0));
        return;
    }
    BOOT_INFO("PS4: %s southbridge %04x:%04x at PCI 0:20.4\n", sb_name(g_ps4_sb), g_ps4_sb & 0xFFFF, g_ps4_sb >> 16);
    if (g_uart_tx)
        BOOT_INFO("PS4: console on the UART at 0x%lx through ps4/disp uart.c (115200 8N1 as set up by Orbis)\n",
                g_uart_base);
}

/* ------------------------------------------------------------ display ---- */

static const char *const stage_name[DS_DONE + 1] = {
    "-", "GPU", "VBIOS", "ATOM", "HWINIT", "DPCD", "CRTC", "LINK", "BRIDGE", "DONE",
};
static int st_seen[DS_DONE + 1], st_err[DS_DONE + 1];

static void stage_hook(int s, int err)
{
    if (s <= 0 || s > DS_DONE)
        return;
    st_seen[s] = 1;
    st_err[s] = err;
}

static int stage_ok(int s)
{
    return st_seen[s] && !st_err[s];
}

static int attempt(const char *cmd, struct disp_fb *fb, const char *what)
{
    char line[160];
    UINTN n = 0;
    int r;

    memset(st_seen, 0, sizeof(st_seen));
    memset(st_err, 0, sizeof(st_err));
    kprintf("GOP: PS4: display bring-up at %s (ps4/disp disp_init), options \"%s\"\n", what, cmd);
    disp_cmdline = cmd;
    r = disp_init(fb);
    for (int s = DS_GPU; s < DS_DONE && n + 16 < sizeof(line); s++) {
        const char *v = !st_seen[s] ? "-" : s == DS_LINK && disp_link_unverified ? "WARN" : st_err[s] ? "FAIL" : "ok";
        n += d_snprintf(line + n, (u32)(sizeof(line) - n), " %s %s", stage_name[s], v);
    }
    kprintf("GOP: PS4: %s: disp_init %d, stages:%s\n", what, r, line);
    return r;
}

/* disp_init() returns 0 when the bridge is up even if the DP link status could
 * not be confirmed (disp_link_unverified, the normal case on the PS4 Slim). */
static int display_up(int r)
{
    return !r;
}

static UINT32 gpu_rd(UINT64 bar, UINT32 reg)
{
    return *(volatile UINT32 *)(UINTN)(g_uc_alias + bar + reg * 4ULL);
}

static UINT64 vram_base, vram_size;

/* The VRAM carve-out (MC_VM_FB_OFFSET, size from MC_VM_FB_LOCATION) must never
 * reach the OS as conventional memory: ps4-kexec's e820 reserves it, make sure. */
static void reserve_vram(UINT64 bar)
{
    UINT32 loc = gpu_rd(bar, mmMC_VM_FB_LOCATION), off = gpu_rd(bar, mmMC_VM_FB_OFFSET);
    UINT64 base = (UINT64)(off & 0x3FFFF) << 22, size, conv;

    if (!loc || loc == 0xFFFFFFFF || (loc >> 16) < (loc & 0xFFFF) || !base) {
        kprintf("GOP: PS4: MC_VM_FB_LOCATION 0x%x FB_OFFSET 0x%x: VRAM extent unknown\n", loc, off);
        return;
    }
    size = (UINT64)((loc >> 16) - (loc & 0xFFFF) + 1) << 24;
    if (base >= g_map_limit)
        return;
    size = MIN(size, g_map_limit - base);
    vram_base = base;
    vram_size = size;
    conv = mm_conventional_bytes(base, base + size);
    mm_reserve(base, base + size, EfiReservedMemoryType);
    kprintf("GOP: PS4: VRAM 0x%lx-0x%lx (%lu MiB, MC 0x%lx) reserved%s\n", base, base + size - 1, size >> 20,
            (UINT64)(loc & 0xFFFF) << 24, conv ? "" : " (e820 had it reserved already)");
    if (conv)
        kprintf("GOP: PS4: WARNING: %lu MiB of it were conventional RAM in the e820 map\n", conv >> 20);
}

/* GPU at PCI bus 0 (normally 0:1.0) for the device path and the register BAR. */
static UINT64 gpu_bar(UINT8 *pd, UINT8 *pf)
{
    for (UINT32 d = 0; d < 32; d++) {
        UINT32 id = pci_cfg_read32(0, d, 0, 0);
        if ((id & 0xFFFF) == 0x1002 && pci_cfg_read32(0, d, 0, 8) >> 24 == 3) {
            UINT64 bar = pci_cfg_read32(0, d, 0, 0x24) & ~0xFULL;
            *pd = (UINT8)d;
            *pf = 0;
            return bar ? bar : GPU_FIXED_BAR;
        }
    }
    *pd = 1;
    *pf = 0;
    return GPU_FIXED_BAR;
}

/* Memory type the variable MTRRs give physical address a (MTRR_TYPE_* numbering). */
static UINT32 mtrr_type(UINT64 a)
{
    UINT64 def = rdmsr(0x2FF), cap = rdmsr(0xFE);
    UINT32 t = 0xFF;

    if (!(def & 0x800))
        return 0;                               /* MTRRs off: UC */
    for (UINT32 i = 0; i < (cap & 0xFF) && i < 16; i++) {
        UINT64 base = rdmsr(0x200 + 2 * i), mask = rdmsr(0x201 + 2 * i), m = mask & 0xFFFFFFFFFF000ULL;
        if (!(mask & 0x800) || (a & m) != (base & m))
            continue;
        UINT32 ty = base & 0xFF;
        if (t == 0xFF || ty == 0)
            t = ty;
        else if (t != 0 && t != ty && (t == 4 || t == 6) && (ty == 4 || ty == 6))
            t = 4;                              /* WB + WT overlap: WT */
    }
    return t == 0xFF ? (UINT32)(def & 0xFF) : t;
}

static const char *mtrr_name(UINT32 t)
{
    switch (t) {
    case 0: return "UC";
    case 1: return "WC";
    case 4: return "WT";
    case 5: return "WP";
    case 6: return "WB";
    default: return "?";
    }
}

static UINT64 read_cr3(void)
{
#ifdef UNIT_TEST
    return 0x1000;      /* CR3 is privileged */
#else
    return READ_CR(3);
#endif
}

static UINT64 probe_cr3, scan_phys, scan_size, icc_cr3;

/* Display and GPU engine state, CPU memory types of the scanout buffer. Short
 * lines: the UART capture on the PS4 cuts them at about 64 characters. */
static void ps4_display_report(const char *tag)
{
    UINT64 cap = rdmsr(0xFE);

    dce8_pipes_dump(tag);
    gpu_engines_dump(tag);
    kprintf("PS4:[%s] FB 0x%lx MTRR %s/%s DEF %lx\n", tag, scan_phys, mtrr_name(mtrr_type(scan_phys)),
            mtrr_name(mtrr_type(scan_phys + scan_size - 1)), rdmsr(0x2FF));
    kprintf("PS4:[%s] PAT %016lx\n", tag, rdmsr(0x277));
    for (UINT32 i = 0; i < (cap & 0xFF) && i < 16; i++) {
        UINT64 mask = rdmsr(0x201 + 2 * i);
        if (mask & 0x800)
            kprintf("PS4:[%s] MTRR%u %lx %lx\n", tag, i, rdmsr(0x200 + 2 * i), mask);
    }
}

static void delay_ms(UINT32 ms)
{
    UINT64 t0 = rdtsc();

    while (rdtsc() - t0 < tsc_us(ms * 1000ULL)) {
        uart_poll();
        cpu_relax();
    }
}

/*
 * Something other than us writing into the scanout buffer (a DMA engine Orbis
 * left running, aiming at buffers that are now our VRAM): the buffer was just
 * cleared, read it back through the uncached alias and report what changed,
 * in row ranges (rows of the picture, so they compare with photos).
 */
static UINT64 fb_scan(const char *tag, UINT64 phys, UINT32 pitch, UINT32 height)
{
    volatile UINT32 *p = (volatile UINT32 *)(UINTN)(g_uc_alias + phys);
    UINT32 dw = pitch / 4, run0 = 0, runs = 0, first_v = 0, in_run = 0;
    UINT64 n = 0, first = ~0ULL;

    for (UINT32 y = 0; y <= height; y++) {
        UINT32 dirty = 0;
        for (UINT32 x = 0; y < height && x < dw; x++) {
            UINT32 v = p[(UINT64)y * dw + x];
            if (v) {
                if (first == ~0ULL)
                    first = (UINT64)y * pitch + x * 4, first_v = v;
                dirty++;
            }
        }
        n += dirty;
        if (dirty && !in_run)
            run0 = y, in_run = 1;
        else if (!dirty && in_run) {
            in_run = 0;
            if (runs++ < 8)
                kprintf("PS4:[%s] FB dirty rows %u-%u\n", tag, run0, y - 1);
        }
    }
    if (!n)
        kprintf("PS4:[%s] FB clean (nothing else writes it)\n", tag);
    else
        kprintf("PS4:[%s] FB %lu dwords dirty, %u runs, +%lx=%08x\n", tag, n, runs, first, first_v);
    return n;
}

/*
 * Southbridge functions with bus mastering left on by Orbis that nothing
 * here or in LiberNT drives: Ethernet (Rx DMA into Orbis buffers whenever a
 * packet arrives), AHCI, SD/Wi-Fi, DMA controller. Bus mastering off stops
 * their DMA. Option "keepdma" leaves them alone.
 */
/*
 * Stop AMD HDMI HDA audio (PCI 0:1.1, class 0403) left active by Orbis: halt
 * CORB/RIRB/DPLBASE/stream DMA, assert controller reset (GCTL.CRST=0), and
 * clear PCI bus master. Function 1 is independent of 0:1.0 video scanout.
 * Opt-out: "keephda" or "keepdma".
 */
static void hda_dma_off(void)
{
    UINT32 id, cls, cmd, lo, hi = 0;
    UINT64 bar;

    if (d_opt("keephda", 0)) {
        kputs("PS4: keephda: 0:1.1 HDA left on\n");
        return;
    }
    id = pci_cfg_read32(0, 1, 1, 0);
    cls = pci_cfg_read32(0, 1, 1, 8) >> 16;
    if ((id & 0xFFFF) != 0x1002 || cls != 0x0403)
        return;
    cmd = pci_cfg_read32(0, 1, 1, 4);
    lo = pci_cfg_read32(0, 1, 1, 0x10);
    if ((lo & 6) == 4)
        hi = pci_cfg_read32(0, 1, 1, 0x14);
    bar = ((UINT64)hi << 32 | lo) & ~0xFULL;
    if ((cmd & 2) && !(lo & 1) && bar && bar + 0x1000 <= g_map_limit) {
        volatile UINT32 *r = (volatile UINT32 *)(UINTN)(g_uc_alias + bar);
        volatile UINT8 *b = (volatile UINT8 *)r;
        UINT32 gcap = r[0] & 0xFFFFU;
        UINT32 gctl = r[0x08 / 4];
        UINT32 dpl = r[0x70 / 4];

        BOOT_INFO("PS4: 0:1.1 HDA %lx GCAP %04x GCTL %x DPL %x\n", bar, gcap, gctl, dpl);
        if (gcap != 0xFFFFU && gctl != 0xFFFFFFFFU) {
            UINT32 n = ((gcap >> 8) & 0xFU) + ((gcap >> 12) & 0xFU) + ((gcap >> 3) & 0x1FU);
            if (n > 30U)
                n = 30U;
            r[0x20 / 4] = 0;                        /* INTCTL: interrupts off */
            b[0x4C] &= (UINT8)~2U;                  /* CORBCTL: stop CORB DMA */
            b[0x5C] &= (UINT8)~2U;                  /* RIRBCTL: stop RIRB DMA */
            r[0x70 / 4] = 0;                        /* DPLBASE: stop pos writes */
            r[0x74 / 4] = 0;                        /* DPUBASE */
            for (UINT32 s = 0; s < n; s++)
                b[0x80 + s * 0x20] &= (UINT8)~2U;   /* SDnCTL: clear RUN */
            if (gctl & 1U) {
                r[0x08 / 4] = gctl & ~1U;           /* GCTL: clear CRST (reset) */
                for (UINT64 t0 = rdtsc(); (r[0x08 / 4] & 1U) && rdtsc() - t0 < tsc_us(2000);)
                    cpu_relax();
            }
        }
    }
    if (cmd & 4U)
        pci_cfg_write32(0, 1, 1, 4, cmd & 0xFFFB);
    BOOT_INFO("PS4: 0:1.1 %04x: HDA off (cmd %04x)\n", id >> 16, pci_cfg_read32(0, 1, 1, 4) & 0xFFFF);
}

static void sb_dma_off(void)
{
    static const UINT8 fns[] = { 1, 2, 3, 5 };

    if (d_opt("keepdma", 0)) {
        kputs("PS4: keepdma: southbridge/HDA DMA left on\n");
        return;
    }
    for (UINTN i = 0; i < sizeof(fns); i++) {
        UINT32 cmd = pci_cfg_read32(0, SB_DEV, fns[i], 4);
        if ((cmd & 0xFFFF) == 0xFFFF || !(cmd & 4))
            continue;
        pci_cfg_write32(0, SB_DEV, fns[i], 4, cmd & 0xFFFB);
        kprintf("PS4: 0:20.%u %04x: bus master off (cmd %04x)\n", fns[i],
                pci_cfg_read32(0, SB_DEV, fns[i], 0) >> 16, pci_cfg_read32(0, SB_DEV, fns[i], 4) & 0xFFFF);
    }
    hda_dma_off();
}

static UINT64 ahci_base, gpu_regs;
static UINT32 ahci_pi;

static int ahci_wait(volatile UINT32 *cmd, UINT32 bit)
{
    UINT64 t0 = rdtsc();

    while (*cmd & bit)
        if (rdtsc() - t0 > tsc_us(500000))
            return 0;
    return 1;
}

static int ahci_stop_port(volatile UINT32 *cmd)
{
    *cmd &= ~1U;
    if (!ahci_wait(cmd, 1U << 15))
        return 0;
    *cmd &= ~0x10U;
    return ahci_wait(cmd, 1U << 14);
}

int ps4_warm_quiesce(void)
{
    UINT32 lo, hi = 0, cmd, cap, ports, usb_id;
    UINT64 bar;
    volatile UINT32 *h;

    if (!g_ps4_sb)
        return 1;
    usb_id = pci_cfg_read32(0, SB_DEV, 7, 0);
    if (g_ps4_sb != 0x90DB104D || usb_id != 0x90DE104D) {
        kprintf("warmboot: unsupported southbridge PCI IDs: %08x/%08x\n", g_ps4_sb, usb_id);
        return 0;
    }

    for (UINT32 dev = 0; dev < 32; ++dev) {
        for (UINT32 fn = 0; fn < 8; ++fn) {
            UINT32 id = pci_cfg_read32(0, dev, fn, 0);
            UINT32 actual;

            if ((id & 0xFFFF) == 0xFFFF)
                continue;
            /* Host bridges route DMA; their command bit is not an endpoint DMA switch. */
            if (pci_cfg_read32(0, dev, fn, 8) >> 16 == 0x0600)
                continue;
            cmd = pci_cfg_read32(0, dev, fn, 4) & 0xFFFF;
            if (cmd & 4U) {
                pci_cfg_write32(0, dev, fn, 4, cmd & ~4U);
                actual = pci_cfg_read32(0, dev, fn, 4) & 0xFFFF;
                if (actual & 4U) {
                    kprintf("warmboot: PCI 0:%u.%u ID %08x bus master stuck (CMD %04x -> %04x)\n",
                            dev, fn, id, cmd, actual);
                    return 0;
                }
            }
        }
    }

    /* AHCI and xHCI share the command register. Stop the AHCI engines
     * before usb_diag re-enables bus mastering for the reset USB controllers. */
    lo = pci_cfg_read32(0, SB_DEV, 7, 0x18);
    if ((lo & 6) == 4)
        hi = pci_cfg_read32(0, SB_DEV, 7, 0x1C);
    bar = ((UINT64)hi << 32 | lo) & ~0xFULL;
    if ((lo & 1) || !bar || bar > g_map_limit - 0x1100) {
        kprintf("warmboot: invalid AHCI BAR2 %08x:%08x (map limit %lx)\n", hi, lo, g_map_limit);
        return 0;
    }
    cmd = pci_cfg_read32(0, SB_DEV, 7, 4) & 0xFFFF;
    pci_cfg_write32(0, SB_DEV, 7, 4, cmd | 2U);
    cmd = pci_cfg_read32(0, SB_DEV, 7, 4) & 0xFFFF;
    if (!(cmd & 2U)) {
        kprintf("warmboot: AHCI MMIO did not enable (PCI CMD %04x)\n", cmd);
        return 0;
    }
    h = (volatile UINT32 *)(UINTN)(g_uc_alias + bar);
    cap = h[0];
    ports = h[3];
    if (!cap || cap == 0xFFFFFFFFU || ports == 0xFFFFFFFFU) {
        kprintf("warmboot: AHCI registers unavailable at %lx (CAP %08x PI %08x)\n", bar, cap, ports);
        return 0;
    }
    for (UINT32 i = 0; i < 32; ++i) {
        volatile UINT32 *port_cmd = h + (0x118 + i * 0x80) / 4;

        if ((ports & (1U << i)) && !ahci_stop_port(port_cmd)) {
            kprintf("warmboot: AHCI p%u DMA did not stop (PxCMD %08x)\n", i, *port_cmd);
            return 0;
        }
    }

    disp_va = g_uc_alias;
    disp_map_limit = g_map_limit;
    if (!gpu_warm_quiesce()) {
        kputs("warmboot: GPU DMA quiescence not confirmed\n");
        return 0;
    }
    return 1;
}

/*
 * The bus masters left on (0:20.7 also runs the xHCI that LiberNT uses, so it
 * keeps bus mastering) and the AHCI ports of 0:20.7 BAR2: a started port
 * fetches commands and receives FISes by DMA into Orbis memory. Keep the
 * AHCI state for the monitor; option "ahcistop" stops the ports (ST, then FRE).
 */
static void sb_dma_report(void)
{
    UINT32 cmd = pci_cfg_read32(0, SB_DEV, 7, 4), lo = pci_cfg_read32(0, SB_DEV, 7, 0x18), hi = 0;
    UINT64 base;
    volatile UINT32 *h;
    int stop = d_opt("ahcistop", 0);

    DBG("PS4: cmd 20.0 %04x .4 %04x .6 %04x .7 %04x 1.1 %04x\n", pci_cfg_read32(0, SB_DEV, 0, 4) & 0xFFFF,
        pci_cfg_read32(0, SB_DEV, 4, 4) & 0xFFFF, pci_cfg_read32(0, SB_DEV, 6, 4) & 0xFFFF, cmd & 0xFFFF,
        pci_cfg_read32(0, 1, 1, 4) & 0xFFFF);
    if ((cmd & 0xFFFF) == 0xFFFF)
        return;
    if ((lo & 6) == 4)
        hi = pci_cfg_read32(0, SB_DEV, 7, 0x1C);
    base = ((UINT64)hi << 32 | lo) & ~0xFULL;
    if (!(cmd & 2) || (lo & 1) || !base || base + 0x1000 > g_map_limit) {
        if (g_debug || stop)
            kprintf("PS4: 0:20.7 BAR2 %x:%08x: no AHCI registers\n", hi, lo);
        return;
    }
    h = (volatile UINT32 *)(UINTN)(g_uc_alias + base);
    DBG("PS4: AHCI %lx CAP %08x GHC %08x\n", base, h[0], h[1]);
    DBG("PS4: AHCI PI %08x VS %08x\n", h[3], h[4]);
    if (!h[0] || h[0] == 0xFFFFFFFF || h[4] == 0xFFFFFFFF)
        return;
    ahci_base = base;
    ahci_pi = h[3] & 0xFF;
    if (!g_debug && !stop)
        return;
    for (UINT32 i = 0; i < 8; i++) {
        volatile UINT32 *p = h + (0x100 + i * 0x80) / 4;
        if (!(ahci_pi >> i & 1))
            continue;
        DBG("PS4: AHCI p%u CMD %08x SSTS %x IS %x\n", i, p[6], p[10], p[4]);
        DBG("PS4: AHCI p%u CLB %x:%08x FB %x:%08x\n", i, p[1], p[0], p[3], p[2]);
        if (!stop || !(p[6] & 0x11))
            continue;
        int stopped = ahci_stop_port(p + 6);
        kprintf("PS4: ahcistop p%u CMD %08x%s\n", i, p[6], stopped ? "" : " (timeout)");
    }
}

/* Option "mon" (ps4mon.c): canary in VRAM (default 64 MiB from VRAM + 2 MiB,
 * "monsize=" bytes), or 4 MiB of RAM elsewhere (QEMU); "montest" writes into
 * it from here, once the monitor filled it and at ExitBootServices(). */
static UINT64 mon_test_at;

void ps4_mon_probe(UINT64 fb, UINT64 fb_size, UINT32 pitch)
{
    struct mon_cfg c = { .fb = fb, .fb_size = fb_size, .fb_pitch = pitch };
    EFI_PHYSICAL_ADDRESS a = 0;
    UINT64 sz = 64ULL << 20;

    if (!d_opt("mon", 0))
        return;
    d_opt_num("monsize", &sz);
    if (g_ps4_sb && vram_size > (4ULL << 20)) {
        c.c0 = vram_base + (2ULL << 20);
        c.c1 = vram_base + MIN(vram_size, (2ULL << 20) + MIN(sz, 1ULL << 30));
        c.gpu = gpu_regs;
        c.ahci = ahci_base;
        c.ahci_pi = ahci_pi;
        c.pci = 1;
    } else if (mm_alloc_pages(AllocateAnyPages, EfiReservedMemoryType, 1024, &a) == EFI_SUCCESS) {
        c.c0 = a;
        c.c1 = a + (4ULL << 20);
    } else {
        kputs("MON: no memory for the canary\n");
        return;
    }
    kprintf("MON: canary 0x%lx-0x%lx, FB 0x%lx+0x%lx\n", c.c0, c.c1 - 1, fb, fb_size);
    if (!mon_start(&c) || !d_opt("montest", 0))
        return;
    for (UINT64 t0 = rdtsc(); !mon_filled() && rdtsc() - t0 < tsc_us(30000000);)
        cpu_relax();
    mon_test_at = c.c0 + 0x3000;
    *(volatile UINT64 *)(UINTN)(c.c0 + 0x1238) = 0x1234567812345678ULL;
    kprintf("MON: montest: wrote 0x%lx\n", c.c0 + 0x1238);
}

/* ExitBootServices(): the last look at the display before the OS takes over,
 * only while our page tables (the uncached alias) are still in use. */
void ps4_exit_report(void)
{
    mon_ebs();
    if (mon_test_at) {
        for (UINT64 i = 0; i < 0x2000; i += 8)
            *(volatile UINT64 *)(UINTN)(mon_test_at + i) = 0xEB5EB5EB5ULL;
        kprintf("MON: montest: wrote 0x%lx+0x2000\n", mon_test_at);
    }
    if (!g_debug || !g_ps4_sb || !scan_phys)
        return;
    if (read_cr3() != probe_cr3) {
        kputs("GOP: PS4: [exit] the OS loader switched page tables, no register dump\n");
        return;
    }
    ps4_display_report("exit");
}

/* Read-only boot-time hwmon diagnostic line (never modifies fan or LED). */
static void ps4_hwmon_report(UINT64 bar)
{
    UINT32 cpu_raw = 0, gpu_apu = 0, gpu_mult = 0;
    INT32 cpu_mc = -1, gpu_mc = -1, emc_c = -1, fan_c = -1;
    UINT32 nb_id = pci_cfg_read32(0, 0x18, 3, 0);

    if (nb_id != 0xFFFFFFFFU && (nb_id & 0xFFFFU) == 0x1022U) {
        cpu_raw = pci_cfg_read32(0, 0x18, 3, 0xA4);
        if (cpu_raw != 0xFFFFFFFFU && cpu_raw != 0) {
            INT32 mc = (INT32)((cpu_raw >> 21) * 125U);
            if ((cpu_raw & 0x30000U) == 0x30000U)
                mc -= 49000;
            cpu_mc = mc < 0 ? 0 : mc;
        }
    }

    if (bar && bar + 0x1000ULL <= g_map_limit) {
        volatile UINT32 *idx = (volatile UINT32 *)(UINTN)(g_uc_alias + bar + 0x200ULL);
        volatile UINT32 *dat = (volatile UINT32 *)(UINTN)(g_uc_alias + bar + 0x204ULL);
        *idx = 0xC0300E0CU;
        gpu_apu = *dat;
        *idx = 0xC0300014U;
        gpu_mult = *dat;
        if (gpu_apu != 0xFFFFFFFFU && gpu_apu != 0) {
            INT32 mc = (INT32)(gpu_apu & 0xFFFFU) * 125 - 49000;
            if (mc >= 5000 && mc <= 125000)
                gpu_mc = mc;
        }
        if (gpu_mc < 0 && gpu_mult != 0xFFFFFFFFU && gpu_mult != 0) {
            UINT32 f = (gpu_mult >> 9) & 0x3FFU;
            INT32 mc = (f & 0x200U) ? 255000 : (INT32)(f & 0x1FFU) * 1000;
            if (mc >= 5000 && mc <= 125000)
                gpu_mc = mc;
        }
    }

    if (icc.ok) {
        u8 r[0x52];
        int n;
        memset(r, 0, sizeof(r));
        n = icc_cmd(0x0B, 1, 0, 0, r, 16, 300);
        if (n >= 4 && r[0] == 0 && r[3] >= 5 && r[3] <= 125)
            emc_c = r[3];
        memset(r, 0, sizeof(r));
        n = icc_cmd(0x0A, 7, 0, 0, r, sizeof(r), 300);
        if (n >= 6 && r[0] == 0 && r[5] >= 20 && r[5] <= 95)
            fan_c = r[5];
    }

    kprintf("PS4: hwmon: cpu=");
    if (cpu_mc >= 0)
        kprintf("%d.%dC", cpu_mc / 1000, (cpu_mc % 1000) / 100);
    else
        kprintf("n/a(0x%08x)", cpu_raw);
    kprintf(" gpu=");
    if (gpu_mc >= 0)
        kprintf("%d.%dC", gpu_mc / 1000, (gpu_mc % 1000) / 100);
    else
        kprintf("n/a(0x%08x/0x%08x)", gpu_apu, gpu_mult);
    if (emc_c >= 0)
        kprintf(" emc=%dC", emc_c);
    else
        kprintf(" emc=n/a");
    if (fan_c >= 0)
        kprintf(" fan_target=%dC", fan_c);
    kputs("\n");
}

void ps4_quiesce_dma(void)
{
    if (g_ps4_sb) {
        sb_dma_off();
        sb_dma_report();
    }
}

int ps4_gop_probe(UINT8 *pci_dev, UINT8 *pci_fn)
{
    static char cmd720[4096 + 16];
    const char *cmd = disp_cmdline ? disp_cmdline : "";
    struct disp_fb fb;
    UINT64 bar, size;
    UINT32 pat1;
    int r;

    if (!g_ps4_sb)
        return 0;
    disp_va = g_uc_alias;
    disp_map_limit = g_map_limit;
    disp_stage_hook = stage_hook;
    if (!icc_init(g_map_limit, g_uc_alias))
        kprintf("GOP: PS4: ICC (EMC mailbox) %s: the HDMI bridge cannot be programmed\n",
                icc.found ? "not answering" : "not found");
    else
        kprintf("GOP: PS4: ICC mailbox at 0x%lx ok\n", icc.regs);
    icc_cr3 = read_cr3();

    r = attempt(cmd, &fb, "1080p60");
    if (!display_up(r) && !d_opt("mode", 0) && !d_opt("nofallback", 0)) {
        UINTN n = strlen(cmd);
        if (n + 10 < sizeof(cmd720)) {
            memcpy(cmd720, cmd, n);
            memcpy(cmd720 + n, n ? " mode=720" : "mode=720", n ? 10 : 9);
            r = attempt(cmd720, &fb, "720p60");
        }
    }
    disp_cmdline = cmd;
    disp_stage_hook = 0;
    bar = gpu_bar(pci_dev, pci_fn);
    reserve_vram(bar);      /* whether or not the display came up */

    if (display_up(r))
        kprintf("GOP: PS4: HDMI output up%s\n",
                disp_link_unverified ? " (DP link status not confirmed by the bridge: normal on the Slim)" : "");
    else if (fb.phys && stage_ok(DS_CRTC))
        kputs("GOP: PS4: WARNING: HDMI output not confirmed, using the scanout buffer anyway "
              "(the TV may stay dark; the log continues on the UART)\n");
    else {
        kputs("GOP: PS4: display bring-up failed, no GOP\n");
        return 0;
    }
    size = (UINT64)fb.pitch * fb.height;
    if (fb.bpp != 32 || !fb.width || !fb.height || fb.pitch < fb.width * 4 || (fb.pitch & 3) || !fb.phys ||
        fb.phys >= g_map_limit || size > g_map_limit - fb.phys) {
        kprintf("GOP: PS4: unusable framebuffer %ux%u pitch %u bpp %u at 0x%lx\n", fb.width, fb.height, fb.pitch,
                fb.bpp, fb.phys);
        return 0;
    }
    mm_reserve(fb.phys & ~0xFFFULL, ALIGN_UP(fb.phys + size, 4096), EfiReservedMemoryType);
    /* Scanout does not snoop the CPU caches: PAT entry 1 (PWT) if it is write-through
     * or Linux's write-combining, else uncached; ps4-kexec's MTRRs make VRAM UC anyway. */
    pat1 = (rdmsr(0x277) >> 8) & 7;
    paging_set_cache(fb.phys, fb.phys + size, pat1 != 4 && pat1 != 1);
    kprintf("GOP: PS4: scanout %ux%u, pitch %u bytes, at physical 0x%lx (GPU MC 0x%lx), GPU 0:%u.%u, %s\n",
            fb.width, fb.height, fb.pitch, fb.phys, fb.mc, *pci_dev, *pci_fn,
            pat1 == 1 ? "write-combining" : pat1 == 4 ? "write-through" : "uncached");

    scan_phys = fb.phys;
    scan_size = size;
    probe_cr3 = read_cr3();
    if (g_debug)
        delay_ms(1500);     /* show the colour bars from disp_init() */
    memset((void *)(UINTN)fb.phys, 0, size);
    __asm__ volatile("mfence" ::: "memory");
    if (g_debug) {
        ps4_display_report("probe");
        delay_ms(300);
        if (fb_scan("scan", fb.phys, fb.pitch, fb.height)) {
            memset((void *)(UINTN)fb.phys, 0, size);
            __asm__ volatile("mfence" ::: "memory");
            delay_ms(300);
            fb_scan("rescan", fb.phys, fb.pitch, fb.height);
            memset((void *)(UINTN)fb.phys, 0, size);
            __asm__ volatile("mfence" ::: "memory");
        }
    }
    gpu_regs = bar;
    gop_setup(fb.phys, fb.width, fb.height, fb.pitch / 4);
    if (g_debug)
        ps4_hwmon_report(bar);
    return 1;
}

/* ResetSystem() before ExitBootServices(): the PS4 has no working reset or
 * sleep registers, its EMC powers it off or resets it (ICC 4:1, as Orbis
 * and PS4 Linux do). Returns if the console is still running. */
void ps4_emc_reset(UINT32 type)
{
    static const u8 off[6] = { 0, 0, 2, 0, 1, 0 }, reset[6] = { 0, 1, 2, 0, 1, 0 };
    u8 r[16];

    if (!g_ps4_sb || !icc.ok || read_cr3() != icc_cr3)
        return;
    kprintf("PS4: %s through the EMC (ICC 4:1)\n", type == EfiResetShutdown ? "power-off" : "reset");
    kprintf("PS4: EMC %s, waiting\n",
            icc_cmd(4, 1, type == EfiResetShutdown ? off : reset, 6, r, sizeof(r), 1000) < 0 ? "did not answer"
                                                                                             : "acknowledged");
    delay_ms(5000);
    kputs("PS4: still running after the EMC request\n");
}

/* Physical address of the register that makes the EMC take a request, 0 = no
 * mailbox. Any value with bit 0 set does. */
UINT64 ps4_emc_doorbell(void)
{
    if (!g_ps4_sb || (!icc.found && !icc_init(g_map_limit, g_uc_alias)))
        return 0;
    return icc.regs + ICC_REG_DOORBELL;
}

/* A warm restart that cannot go on: reset the console before memory is reused.
 * It may stop before ps4_gop_probe(), or run with nogop, so the mailbox may
 * still have to be opened. Our page tables must be active. Returns on failure. */
void ps4_warm_reset(void)
{
    if (!g_ps4_sb)
        return;
    if (!icc.ok && !icc_init(g_map_limit, g_uc_alias)) {
        kputs("warmboot: the EMC mailbox is not available\n");
        return;
    }
    icc_cr3 = read_cr3();
    ps4_emc_reset(EfiResetCold);
}
