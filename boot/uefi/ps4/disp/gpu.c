/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * gpu.c - Liverpool register access, BAR discovery and ATOM VBIOS search.
 *
 * After ps4-kexec the GPU function may be hidden from PCI config space, so
 * discovery tries CF8, then ECAM, then the fixed BAR ps4-kexec itself uses.
 */
#include "dpriv.h"
#include "../../acpi.h"

struct dstate dsp;

#define mmMM_INDEX              0x0
#define mmMM_DATA               0x1
#define mmMC_VM_FB_LOCATION     0x809
#define mmMC_VM_FB_OFFSET       0x81a
#define mmSMC_IND_INDEX_0       0x80
#define mmSMC_IND_DATA_0        0x81
#define ixROM_INDEX             0xc0600010
#define ixROM_DATA              0xc0600014
#define PS4_GPU_MMIO            0xE4800000UL
#define MMIO_DIRECT             0x40000     /* bytes of the BAR mapped directly */

u32 dreg_rd(u32 reg)
{
    if (reg * 4UL < MMIO_DIRECT)
        return d_rd32p(dsp.mmio + reg * 4UL);
    d_wr32p(dsp.mmio + mmMM_INDEX * 4, reg * 4);
    return d_rd32p(dsp.mmio + mmMM_DATA * 4);
}

void dreg_wr(u32 reg, u32 v)
{
    if (reg * 4UL < MMIO_DIRECT) {
        d_wr32p(dsp.mmio + reg * 4UL, v);
        return;
    }
    d_wr32p(dsp.mmio + mmMM_INDEX * 4, reg * 4);
    d_wr32p(dsp.mmio + mmMM_DATA * 4, v);
}

typedef u32 (*cfg_rd_t)(u32, u32, u32, u32);
typedef void (*cfg_wr_t)(u32, u32, u32, u32, u32);

static int pci_scan(cfg_rd_t rd, cfg_wr_t wr, const char *how)
{
    for (u32 d = 0; d < 32; d++) {
        for (u32 f = 0; f < 8; f++) {
            u32 id = rd(0, d, f, 0);
            if (id == 0xffffffff || id == 0) {
                if (f == 0)
                    break;
                continue;
            }
            u32 cls = rd(0, d, f, 8);
            if ((id & 0xffff) == 0x1002 && (cls >> 24) == 3) {
                u64 bar = rd(0, d, f, 0x24) & ~0xfUL;
                dprintf("disp: %s: GPU %04x:%04x at 0:%u.%u BAR5 %lx cmd %x\n", how,
                        id & 0xffff, id >> 16, d, f, bar, rd(0, d, f, 4) & 0xffff);
                /* power state D0 via the PM capability, memory decode on */
                if (rd(0, d, f, 4) & (1 << 20)) {
                    u32 p = rd(0, d, f, 0x34) & 0xfc;
                    for (int n = 0; p && n < 48; n++) {
                        u32 c = rd(0, d, f, p);
                        if ((c & 0xff) == 1) {
                            u32 pm = rd(0, d, f, p + 4);
                            if (pm & 3) {
                                dprintf("disp: GPU in D%u, -> D0\n", pm & 3);
                                wr(0, d, f, p + 4, pm & ~3U);
                                d_mdelay(10);
                            }
                            break;
                        }
                        p = (c >> 8) & 0xfc;
                    }
                }
                u32 cmd = rd(0, d, f, 4);
                if (!(cmd & 2))
                    wr(0, d, f, 4, (cmd & 0xffff) | 2);
                if (!bar)
                    continue;
                dsp.pci_b = 0;
                dsp.pci_d = d;
                dsp.pci_f = f;
                dsp.devid = id >> 16;
                dsp.mmio = bar;
                return 1;
            }
            if (f == 0 && !(rd(0, d, 0, 0xc) & 0x800000))
                break;
        }
    }
    return 0;
}

static int bar_ok(u64 bar)
{
    if (!bar || bar + MMIO_DIRECT > disp_map_limit)
        return 0;
    dsp.mmio = bar;
    u32 loc = dreg_rd(mmMC_VM_FB_LOCATION);
    u32 off = dreg_rd(mmMC_VM_FB_OFFSET);
    dprintf("disp: BAR %lx: FB_LOCATION %08x FB_OFFSET %08x\n", bar, loc, off);
    if (loc == 0 || loc == 0xffffffff || (loc >> 16) < (loc & 0xffff))
        return 0;
    if ((loc & 0xffff) != 0x0f00)
        dprintf("disp: warning: FB base %x, expected 0x0f00 (kexec)\n", loc & 0xffff);
    dsp.fb_loc = loc;
    dsp.fb_off = off;
    dsp.mc_base = (u64)(loc & 0xffff) << 24;
    dsp.vram_phys = (u64)(off & 0x3ffff) << 22;
    if (!dsp.vram_phys)
        dsp.vram_phys = 0x100000000UL;
    return 1;
}

int gpu_find(void)
{
    u64 v;
    dsp.pci_b = dsp.pci_d = dsp.pci_f = -1;
    if (d_opt_num("gpubase", &v)) {
        dsp.mmio = v;
        dprintf("disp: gpubase=%lx (option)\n", v);
    } else if (pci_scan(d_pci_rd, d_pci_wr, "CF8")) {
    } else if (pci_scan(d_ecam_rd, d_ecam_wr, "ECAM")) {
        dsp.pci_ecam = 1;
    } else {
        dprintf("disp: GPU not on PCI bus 0, trying fixed BAR %lx\n", PS4_GPU_MMIO);
        dsp.mmio = PS4_GPU_MMIO;
    }
    if (!bar_ok(dsp.mmio)) {
        if (dsp.mmio == PS4_GPU_MMIO || !bar_ok(PS4_GPU_MMIO))
            return -1;
        dprintf("disp: using fixed BAR instead\n");
    }
    if (d_opt_num("devid", &v))
        dsp.devid = v;
    if (!dsp.devid)
        dsp.devid = 0x9923;
    disp_devid = dsp.devid;
    dprintf("disp: GPU mmio %lx devid %04x VRAM phys %lx MC %lx\n",
            dsp.mmio, dsp.devid, dsp.vram_phys, dsp.mc_base);
    return 0;
}

/* ---------------- VBIOS ---------------- */

static u8 bios_buf[128 * 1024] __attribute__((aligned(16)));

static u32 rom_len(const u8 *b, u32 avail)
{
    if (avail < 0x80 || b[0] != 0x55 || b[1] != 0xaa)
        return 0;
    u32 hdr = b[0x48] | b[0x49] << 8;
    if (hdr < 0x4c || hdr + 8 > avail || d_memcmp(b + hdr + 4, "ATOM", 4))
        return 0;
    u32 pcir = b[0x18] | b[0x19] << 8;
    if (pcir + 8 < avail && !d_memcmp(b + pcir, "PCIR", 4) &&
        (b[pcir + 4] | b[pcir + 5] << 8) != 0x1002)
        return 0;
    u32 len = b[2] * 512;
    if (!len || len > avail)
        len = avail;
    return len;
}

static int take_mem(u64 pa, u64 max, const char *src)
{
    if (!pa || pa >= disp_map_limit)
        return 0;
    if (max > disp_map_limit - pa)
        max = disp_map_limit - pa;
    if (max < 0x80)
        return 0;
    if (max > sizeof(bios_buf))
        max = sizeof(bios_buf);
    volatile u8 *p = d_phys(pa);
    if (p[0] != 0x55 || p[1] != 0xaa)
        return 0;
    u32 hdr = p[0x48] | p[0x49] << 8;
    if (hdr < 0x4c || hdr + 8 > max || p[hdr + 4] != 'A' || p[hdr + 5] != 'T' ||
        p[hdr + 6] != 'O' || p[hdr + 7] != 'M')
        return 0;
    for (u64 i = 0; i < max; i++)
        bios_buf[i] = p[i];
    u32 len = rom_len(bios_buf, max);
    if (!len)
        return 0;
    dsp.bios = bios_buf;
    dsp.bios_size = len;
    dsp.bios_src = src;
    dprintf("disp: VBIOS from %s at %lx, %u bytes\n", src, pa, len);
    return 1;
}

static int bios_vfct(void)
{
    struct acpi_map map = { disp_map_limit, disp_va };
    const u8 *rsdp = acpi_find_rsdp(map, disp_boot_params ? acpi_rd64(disp_boot_params + 0x70) : 0);
    const u8 *t = acpi_find(map, acpi_root(map, rsdp), "VFCT");
    if (!t || acpi_rd32(t + 4) < 76)
        return 0;
    u32 tlen = acpi_rd32(t + 4), off = acpi_rd32(t + 52);
    u64 phys = (u64)t - disp_va;
    dprintf("disp: ACPI VFCT at %lx len %u\n", phys, tlen);
    while (off >= 76 && off <= tlen && tlen - off >= 28) {
        u32 ilen = acpi_rd32(t + off + 24);
        if (!ilen || ilen > tlen - off - 28)
            break;
        if (take_mem(phys + off + 28, ilen, "VFCT"))
            return 1;
        off += 28 + ilen;
    }
    return 0;
}

static int bios_smc(void)
{
    dreg_wr(mmSMC_IND_INDEX_0, ixROM_INDEX);
    dreg_wr(mmSMC_IND_DATA_0, 0);
    dreg_wr(mmSMC_IND_INDEX_0, ixROM_DATA);
    for (u32 i = 0; i < sizeof(bios_buf); i += 4) {
        u32 v = dreg_rd(mmSMC_IND_DATA_0);
        d_memcpy(bios_buf + i, &v, 4);
        if (i == 4 && (bios_buf[0] != 0x55 || bios_buf[1] != 0xaa))
            return 0;
    }
    u32 len = rom_len(bios_buf, sizeof(bios_buf));
    if (!len)
        return 0;
    dsp.bios = bios_buf;
    dsp.bios_size = len;
    dsp.bios_src = "SMC ROM";
    dprintf("disp: VBIOS from SMC ROM, %u bytes\n", len);
    return 1;
}

static int scan_range(u64 start, u64 end, const char *src)
{
    if (end > disp_map_limit)
        end = disp_map_limit;
    for (u64 a = (start + 0x7ff) & ~0x7ffUL; a + 0x200 <= end; a += 0x800) {
        volatile u8 *p = d_phys(a);
        if (p[0] == 0x55 && p[1] == 0xaa && take_mem(a, end - a, src))
            return 1;
    }
    return 0;
}

static int bios_scan(void)
{
    if (scan_range(dsp.vram_phys, dsp.vram_phys + (1UL << 30), "VRAM scan"))
        return 1;
    if (!disp_boot_params)
        return 0;
    u8 n = disp_boot_params[0x1e8];
    for (int i = 0; i < n && i < 128; i++) {
        u8 *e = disp_boot_params + 0x2d0 + i * 20;
        u64 a = *(u64 *)e, l = *(u64 *)(e + 8);
        u32 type = *(u32 *)(e + 16);
        if (type != 1 && type != 2)
            continue;
        if (a < 0x100000)
            continue;
        if (scan_range(a, a + l, "RAM scan"))
            return 1;
    }
    return 0;
}

int vbios_find(void)
{
    u64 v;
    if (d_opt_num("vbios", &v) && take_mem(v, sizeof(bios_buf), "vbios="))
        return 0;
    if (bios_vfct())
        return 0;
    if (take_mem(dsp.vram_phys, sizeof(bios_buf), "VRAM"))
        return 0;
    if (take_mem(0xc0000, 0x20000, "legacy 0xC0000"))
        return 0;
    if (dsp.pci_d >= 0 && !dsp.pci_ecam) {
        u32 rom = d_pci_rd(0, dsp.pci_d, dsp.pci_f, 0x30);
        if (rom & ~0x7ffU) {
            d_pci_wr(0, dsp.pci_d, dsp.pci_f, 0x30, rom | 1);
            int ok = take_mem(rom & ~0x7ffU, sizeof(bios_buf), "ROM BAR");
            d_pci_wr(0, dsp.pci_d, dsp.pci_f, 0x30, rom);
            if (ok)
                return 0;
        }
    }
    if (!d_opt("nosmcrom", 0) && bios_smc())
        return 0;
    if (!d_opt("noscan", 0) && bios_scan())
        return 0;
    return -1;
}

/* ---------------- engines Orbis may leave running ---------------- */

#define mmSRBM_STATUS2          0x393
#define mmSRBM_STATUS           0x394
#define mmVM_CONTEXT0_CNTL      0x504
#define mmVM_CONTEXT1_CNTL      0x505
#define mmIH_RB_CNTL            0xf80
#define mmIH_RB_BASE            0xf81
#define mmIH_RB_WPTR_ADDR_HI    0xf84
#define mmIH_RB_WPTR_ADDR_LO    0xf85
#define mmIH_CNTL               0xf86
#define mmVM_CONTEXT0_PAGE_TABLE_BASE_ADDR  0x54f
#define mmVM_CONTEXT0_PAGE_TABLE_START_ADDR 0x557
#define mmVM_CONTEXT0_PAGE_TABLE_END_ADDR   0x55f
#define mmMC_VM_AGP_TOP         0x80a
#define mmMC_VM_AGP_BOT         0x80b
#define mmMC_VM_AGP_BASE        0x80c
#define mmMC_VM_SYSTEM_APERTURE_LOW_ADDR     0x80d
#define mmMC_VM_SYSTEM_APERTURE_HIGH_ADDR    0x80e
#define mmMC_VM_SYSTEM_APERTURE_DEFAULT_ADDR 0x80f
#define mmHDP_HOST_PATH_CNTL                 0xb00
#define mmHDP_NONSURFACE_BASE                0xb01
#define mmHDP_ADDR_CONFIG                    0xbd2
#define mmHDP_MISC_CNTL                      0xbd3
#define mmCP_RB0_BASE           0x3040
#define mmCP_RB0_CNTL           0x3041
#define mmCP_RB0_WPTR           0x3045
#define mmCP_RB0_BASE_HI        0x30b1
#define mmSDMA0_GFX_RB_BASE     0x3481
#define mmSDMA0_GFX_RB_BASE_HI  0x3482
#define mmGRBM_STATUS2          0x2002
#define mmGRBM_STATUS           0x2004
#define mmCP_MEC_CNTL           0x208d
#define mmCP_STAT               0x21a0
#define mmCP_ME_CNTL            0x21b6
#define mmCP_RB0_RPTR           0x21c0
#define mmRLC_CNTL              0x30c0
#define mmSDMA0_STATUS_REG      0x340d
#define mmSDMA0_F32_CNTL        0x3412
#define mmSDMA0_GFX_RB_CNTL     0x3480
#define SDMA1                   0x200
#define CP_ME_HALT              0x15000000  /* CE, PFP, ME halt */
#define CP_MEC_HALT             0x50000000  /* MEC1, MEC2 halt */

/*
 * Engine state and every ring / write-back base (MC addresses >> 8) that
 * could point into the scanout buffer. Short lines: the UART capture on the
 * PS4 cuts lines at about 64 characters.
 */
void gpu_engines_dump(const char *tag)
{
    if (!dsp.mmio)
        return;
    dprintf("disp:[%s] GRBM %08x %08x SRBM %08x\n", tag, dreg_rd(mmGRBM_STATUS), dreg_rd(mmGRBM_STATUS2),
            dreg_rd(mmSRBM_STATUS));
    dprintf("disp:[%s] CP_STAT %08x ME %08x MEC %08x\n", tag, dreg_rd(mmCP_STAT), dreg_rd(mmCP_ME_CNTL),
            dreg_rd(mmCP_MEC_CNTL));
    dprintf("disp:[%s] RLC %08x RB0 %x:%08x C %08x\n", tag, dreg_rd(mmRLC_CNTL), dreg_rd(mmCP_RB0_BASE_HI),
            dreg_rd(mmCP_RB0_BASE), dreg_rd(mmCP_RB0_CNTL));
    for (u32 s = 0; s <= SDMA1; s += SDMA1)
        dprintf("disp:[%s] SDMA%u %08x F%x RB %08x %x:%08x\n", tag, s / SDMA1, dreg_rd(mmSDMA0_STATUS_REG + s),
                dreg_rd(mmSDMA0_F32_CNTL + s), dreg_rd(mmSDMA0_GFX_RB_CNTL + s),
                dreg_rd(mmSDMA0_GFX_RB_BASE_HI + s), dreg_rd(mmSDMA0_GFX_RB_BASE + s));
    dprintf("disp:[%s] IH %08x B %08x W %x:%08x C %08x\n", tag, dreg_rd(mmIH_RB_CNTL), dreg_rd(mmIH_RB_BASE),
            dreg_rd(mmIH_RB_WPTR_ADDR_HI), dreg_rd(mmIH_RB_WPTR_ADDR_LO), dreg_rd(mmIH_CNTL));
    dprintf("disp:[%s] VM0 %08x PT %08x %08x-%08x\n", tag, dreg_rd(mmVM_CONTEXT0_CNTL),
            dreg_rd(mmVM_CONTEXT0_PAGE_TABLE_BASE_ADDR), dreg_rd(mmVM_CONTEXT0_PAGE_TABLE_START_ADDR),
            dreg_rd(mmVM_CONTEXT0_PAGE_TABLE_END_ADDR));
    dprintf("disp:[%s] VM1 %08x SYS %08x-%08x %08x\n", tag, dreg_rd(mmVM_CONTEXT1_CNTL),
            dreg_rd(mmMC_VM_SYSTEM_APERTURE_LOW_ADDR), dreg_rd(mmMC_VM_SYSTEM_APERTURE_HIGH_ADDR),
            dreg_rd(mmMC_VM_SYSTEM_APERTURE_DEFAULT_ADDR));
    dprintf("disp:[%s] AGP %08x-%08x base %08x\n", tag, dreg_rd(mmMC_VM_AGP_BOT), dreg_rd(mmMC_VM_AGP_TOP),
            dreg_rd(mmMC_VM_AGP_BASE));
    dprintf("disp:[%s] HDP %08x NS %08x C %08x M %08x\n", tag, dreg_rd(mmHDP_HOST_PATH_CNTL),
            dreg_rd(mmHDP_NONSURFACE_BASE), dreg_rd(mmHDP_ADDR_CONFIG), dreg_rd(mmHDP_MISC_CNTL));
}

/*
 * Default scanout offset inside the VRAM carve-out: +256 MiB on >=512 MiB
 * carve-outs (clear of low-VRAM Orbis allocations and the ps4mon canary window),
 * clamped down automatically for smaller VRAM configurations.
 */
#define FB_OFFSET_DEFAULT   0x10000000UL    /* +256 MiB */
#define FB_OFFSET_FALLBACK  0x01000000UL    /* +16 MiB */

u64 gpu_fb_default_offset(u32 fb_loc, u64 fb_bytes)
{
    u32 lo = fb_loc & 0xffffU, hi = fb_loc >> 16;
    u64 vram = hi >= lo ? (u64)(hi - lo + 1) << 24 : 0;
    u64 off = FB_OFFSET_DEFAULT;

    if (vram && (vram < (512UL << 20) || off + fb_bytes > vram)) {
        if (vram >= (64UL << 20) && (vram / 2) + fb_bytes <= vram)
            off = (vram / 2) & ~0xfffUL;
        else if (vram >= FB_OFFSET_FALLBACK + fb_bytes)
            off = FB_OFFSET_FALLBACK;
        else
            off = 0;
    }
    return off;
}

/* UVD 4.2 / VCE 2.0 (amdgpu uvd_4_2_d.h, vce_2_0_d.h), opt-in ("mmhalt"):
 * these multimedia blocks may be power gated on PS4 Slim. */
#define mmUVD_VCPU_CNTL         0x3d98
#define mmUVD_RBC_RB_CNTL       0x3da9
#define mmUVD_STATUS            0x3daf
#define UVD_VCPU_CLK_EN         (1U << 9)
#define UVD_RB_NO_FETCH         0x11010101  /* uvd_v4_2_stop() */
#define mmVCE_STATUS            0x8001
#define mmVCE_VCPU_CNTL         0x8005
#define VCE_VCPU_CLK_EN         1U

static void gpu_mm_dump(const char *tag)
{
    dprintf("disp:[%s] UVD %08x V %08x RB %08x\n", tag, dreg_rd(mmUVD_STATUS), dreg_rd(mmUVD_VCPU_CNTL),
            dreg_rd(mmUVD_RBC_RB_CNTL));
    dprintf("disp:[%s] VCE %08x V %08x\n", tag, dreg_rd(mmVCE_STATUS), dreg_rd(mmVCE_VCPU_CNTL));
}

/*
 * Quiesce always-on GPU DMA engines left active by Orbis/ps4-kexec: disable
 * SDMA0/1 GFX rings and IH ring/WPTR writeback/interrupts (whose VM0 page
 * tables live in usable RAM) and verify CP/MEC/RLC/SDMA F32 stay halted.
 * Called after display bring-up so ATOM/bridge setup is unaffected.
 * Opt-out: "nogpuhalt". Power-gated UVD/VCE stay untouched unless "mmhalt".
 */
void gpu_quiesce(void)
{
    u32 v;

    if (!dsp.mmio)
        return;
    if (d_opt("nogpuhalt", NULL)) {
        dlog("disp: nogpuhalt: GPU engines left alone\n");
        return;
    }
    v = dreg_rd(mmCP_ME_CNTL);
    if ((v & CP_ME_HALT) != CP_ME_HALT)
        dreg_wr(mmCP_ME_CNTL, v | CP_ME_HALT);
    v = dreg_rd(mmCP_MEC_CNTL);
    if ((v & CP_MEC_HALT) != CP_MEC_HALT)
        dreg_wr(mmCP_MEC_CNTL, v | CP_MEC_HALT);
    if (dreg_rd(mmRLC_CNTL))
        dreg_wr(mmRLC_CNTL, 0);
    for (u32 s = 0; s <= SDMA1; s += SDMA1) {
        v = dreg_rd(mmSDMA0_GFX_RB_CNTL + s);
        if (v & 1U)
            dreg_wr(mmSDMA0_GFX_RB_CNTL + s, v & ~1U);
        v = dreg_rd(mmSDMA0_F32_CNTL + s);
        if (!(v & 1U))
            dreg_wr(mmSDMA0_F32_CNTL + s, v | 1U);
    }
    v = dreg_rd(mmIH_RB_CNTL);
    if (v & 0x101U)
        dreg_wr(mmIH_RB_CNTL, v & ~0x101U);     /* RB_ENABLE, WPTR_WRITEBACK_ENABLE */
    v = dreg_rd(mmIH_CNTL);
    if (v & 1U)
        dreg_wr(mmIH_CNTL, v & ~1U);            /* ENABLE_INTR */
    if (d_opt("mmhalt", NULL)) {
        if (disp_verbose)
            gpu_mm_dump("orbis");
        if (dreg_rd(mmUVD_VCPU_CNTL) & UVD_VCPU_CLK_EN)
            dreg_wr(mmUVD_RBC_RB_CNTL, UVD_RB_NO_FETCH);
        v = dreg_rd(mmVCE_VCPU_CNTL);
        if (v & VCE_VCPU_CLK_EN)
            dreg_wr(mmVCE_VCPU_CNTL, v & ~VCE_VCPU_CLK_EN);
        if (disp_verbose)
            gpu_mm_dump("halted");
    }
    d_mdelay(1);
    if (disp_verbose)
        gpu_engines_dump("halted");
}

int gpu_warm_quiesce(void)
{
    const u32 grbm_gui_active = 1U << 31;
    const u32 srbm_sdma_pending_or_busy = 0x65U;
    u32 me, mec, rlc, ih, grbm = 0, srbm2 = 0;

    if (gpu_find() || dsp.pci_d != 1 || dsp.pci_f != 0 || dsp.devid != 0x9923) {
        dlog("warmboot: supported GPU MMIO not found\n");
        return 0;
    }
    gpu_quiesce();

    me = dreg_rd(mmCP_ME_CNTL);
    mec = dreg_rd(mmCP_MEC_CNTL);
    rlc = dreg_rd(mmRLC_CNTL);
    ih = dreg_rd(mmIH_RB_CNTL);
    if (me == ~0U || mec == ~0U || (me & CP_ME_HALT) != CP_ME_HALT ||
        (mec & CP_MEC_HALT) != CP_MEC_HALT || rlc || (ih & 0x101U)) {
        dprintf("warmboot: GPU halt unconfirmed ME=%08x MEC=%08x\n", me, mec);
        dprintf("warmboot: GPU RLC=%08x IH_RB=%08x\n", rlc, ih);
        return 0;
    }
    for (u32 s = 0; s <= SDMA1; s += SDMA1) {
        u32 rb = dreg_rd(mmSDMA0_GFX_RB_CNTL + s);
        u32 f32 = dreg_rd(mmSDMA0_F32_CNTL + s);

        if ((rb & 1U) || f32 == ~0U || !(f32 & 1U)) {
            dprintf("warmboot: SDMA%u halt unconfirmed RB=%08x F32=%08x\n",
                    s / SDMA1, rb, f32);
            return 0;
        }
    }
    for (int i = 0; i < 100; ++i) {
        grbm = dreg_rd(mmGRBM_STATUS);
        srbm2 = dreg_rd(mmSRBM_STATUS2);
        if (!(grbm & grbm_gui_active) && !(srbm2 & srbm_sdma_pending_or_busy))
            return 1;
        d_mdelay(1);
    }
    dprintf("warmboot: GPU busy GRBM=%08x SRBM2=%08x\n", grbm, srbm2);
    dprintf("warmboot: GPU CP=%08x RB0=%08x/%08x\n",
            dreg_rd(mmCP_STAT), dreg_rd(mmCP_RB0_RPTR), dreg_rd(mmCP_RB0_WPTR));
    for (u32 s = 0; s <= SDMA1; s += SDMA1)
        dprintf("warmboot: SDMA%u status=%08x\n", s / SDMA1, dreg_rd(mmSDMA0_STATUS_REG + s));
    return 0;
}
