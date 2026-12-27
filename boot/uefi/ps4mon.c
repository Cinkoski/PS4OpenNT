/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ps4mon.c - option "mon": a CPU hidden from the OS watches memory after
 * ExitBootServices(), to find who paints the coloured band into the PS4
 * scanout buffer.
 *
 * Before the OS starts, one application processor is started (INIT-SIPI-SIPI)
 * on a trampoline below 1 MiB, switched to long mode on page tables in the
 * stub's .bss (runtime memory: the OS keeps it), and its MADT entry is
 * disabled, so the OS never knows it. It then loops forever:
 *  - canary: a VRAM range (not the scanout buffer) filled with
 *    address ^ MON_KEY; every changed page is reported (address range, time,
 *    first value) and refilled. With "fboff=" the old scanout position is
 *    canary, so a writer aiming at it shows up with exact addresses;
 *  - the scanout buffer: dwords whose top byte is neither 0x00 nor 0xFF (no
 *    OS draws such pixels), as a row range;
 *  - PCI command registers of the southbridge and the GPU (bus master
 *    switched on again?) and the AHCI port commands, read through ECAM/MMIO
 *    only (CF8/CFC belong to the OS);
 *  - a heartbeat with GPU status registers.
 * Output goes straight to the UART, whole lines under g_mon_lock (uart.c),
 * short lines: the PS4 capture cuts them at about 64 characters.
 */
#include "stub.h"
#include "acpi.h"
#include "ps4mon.h"

#define MON_KEY         0xA5C35A3C00000000ULL
#define MON_LINES_MAX   3000
#define MON_RUNS_PASS   6
#define PS4_ECAM_BASE   0xF8000000ULL

extern char mon_tramp[], mon_tramp_end[], mon_t_gdt[], mon_t_gdtr[], mon_t_cr3[], mon_t_far[], mon_t_stack[],
    mon_t_entry[], mon_t_c64[], mon_exc_stubs[], mon_nmi[];

/* Real mode at page P (CS = P >> 4, IP 0) -> long mode on mon_pml4 -> C. */
__asm__(
    ".pushsection .text\n"
    ".balign 16\n"
    ".globl mon_tramp, mon_tramp_end, mon_t_gdt, mon_t_gdtr, mon_t_cr3, mon_t_far\n"
    ".globl mon_t_stack, mon_t_entry, mon_t_c64\n"
    ".code16\n"
    "mon_tramp:\n"
    "  cli\n"
    "  cld\n"
    "  mov %cs, %ax\n"
    "  mov %ax, %ds\n"
    "  .byte 0x66, 0x0f, 0x01, 0x16\n"          /* lgdtl ds:mon_t_gdtr */
    "  .word mon_t_gdtr - mon_tramp\n"
    "  mov %cr4, %eax\n"
    "  orl $0x620, %eax\n"                      /* PAE, OSFXSR, OSXMMEXCPT */
    "  mov %eax, %cr4\n"
    "  .byte 0x66, 0xa1\n"                      /* movl ds:mon_t_cr3, %eax */
    "  .word mon_t_cr3 - mon_tramp\n"
    "  mov %eax, %cr3\n"
    "  movl $0xC0000080, %ecx\n"
    "  rdmsr\n"
    "  orl $0x100, %eax\n"                      /* EFER.LME */
    "  wrmsr\n"
    "  mov %cr0, %eax\n"
    "  andl $0x9FFFFFFB, %eax\n"                /* caches on (CD, NW off), no EM */
    "  orl $0x80000003, %eax\n"                 /* PG, MP, PE */
    "  mov %eax, %cr0\n"
    "  .byte 0x66, 0xff, 0x2e\n"                /* ljmpl *ds:mon_t_far */
    "  .word mon_t_far - mon_tramp\n"
    ".code64\n"
    "mon_t_c64:\n"
    "  mov $0x10, %eax\n"
    "  mov %eax, %ds\n"
    "  mov %eax, %es\n"
    "  mov %eax, %ss\n"
    "  mov %eax, %fs\n"
    "  mov %eax, %gs\n"
    "  mov mon_t_stack(%rip), %rsp\n"
    "  jmp *mon_t_entry(%rip)\n"
    ".balign 8\n"
    "mon_t_gdt: .quad 0, 0x00AF9A000000FFFF, 0x00CF92000000FFFF\n"
    "mon_t_gdtr: .word 23\n"
    "  .long 0\n"
    ".balign 4\n"
    "mon_t_cr3: .long 0\n"
    "mon_t_far: .long 0\n"
    "  .word 8\n"
    ".balign 8\n"
    "mon_t_stack: .quad 0\n"
    "mon_t_entry: .quad 0\n"
    "mon_tramp_end:\n"
    /* Exceptions on the monitor CPU: vector, then mon_fault(frame). */
    ".balign 16\n"
    ".globl mon_exc_stubs, mon_nmi\n"
    "mon_exc_stubs:\n"
    ".irp v,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31\n"
    ".balign 16\n"
    "  pushq $\\v\n"
    "  jmp mon_exc_common\n"
    ".endr\n"
    "mon_exc_common:\n"
    "  mov %rsp, %rdi\n"
    "  and $-16, %rsp\n"
    "  call mon_fault\n"
    "mon_nmi:\n"
    "  iretq\n"
    ".popsection\n");

static UINT64 mon_pml4[512] __attribute__((aligned(4096)));
static UINT64 mon_pdpt[512] __attribute__((aligned(4096)));
static UINT64 mon_pd[8][512] __attribute__((aligned(4096)));
static UINT64 mon_idt[512] __attribute__((aligned(16)));
static UINT8 mon_stack[16384] __attribute__((aligned(16)));
static const UINT64 mon_gdt[3] = { 0, 0x00AF9A000000FFFFULL, 0x00CF92000000FFFFULL };
static UINT8 mon_seen[32768];       /* canary pages already reported: up to 1 GiB */

static struct {
    struct mon_cfg c;
    UINT64 uart, hz, t0;
    UINT32 uart_mmio, lines, pass;
    UINT16 pci_cmd[10];
    UINT32 ahci_cmd[8];
    volatile UINT32 alive, filled, ebs, ebs_said;
    char buf[96];
    UINT32 n;
} mon;

static const UINT8 pci_dev[10][2] = {
    { 20, 0 }, { 20, 1 }, { 20, 2 }, { 20, 3 }, { 20, 4 }, { 20, 5 }, { 20, 6 }, { 20, 7 }, { 1, 0 }, { 1, 1 },
};

/* ------------------------------------------------- output (monitor CPU) ---- */

static void m_tx(UINT8 c)
{
    UINT64 t = rdtsc(), to = mon.hz / 200;

    if (mon.uart_mmio) {
        volatile UINT32 *u = (volatile UINT32 *)(UINTN)mon.uart;
        while ((u[5] & 0x60) != 0x60 && rdtsc() - t < to)
            cpu_relax();
        u[0] = c;
    } else {
        while ((inb((UINT16)(mon.uart + 5)) & 0x60) != 0x60 && rdtsc() - t < to)
            cpu_relax();
        outb((UINT16)mon.uart, c);
    }
}

static void m_c(char c)
{
    if (mon.n < sizeof(mon.buf) - 1)
        mon.buf[mon.n++] = c;
}

static void m_s(const char *s)
{
    while (*s)
        m_c(*s++);
}

static void m_x(UINT64 v, int digits)
{
    for (int i = digits - 1; i >= 0; i--)
        m_c("0123456789abcdef"[(v >> (i * 4)) & 15]);
}

static void m_hx(UINT64 v)
{
    int d = 1;

    while (d < 16 && v >> (d * 4))
        d++;
    m_x(v, d);
}

static void m_u(UINT64 v)
{
    char t[20];
    int i = 0;

    do
        t[i++] = (char)('0' + v % 10);
    while ((v /= 10) && i < 20);
    while (i)
        m_c(t[--i]);
}

/* "MON t=<seconds since the monitor started> " */
static void m_t(void)
{
    mon.n = 0;
    m_s("MON t=");
    m_u((rdtsc() - mon.t0) / mon.hz);
    m_c(' ');
}

static void m_end(void)
{
    UINT64 t = rdtsc();

    if (mon.lines >= MON_LINES_MAX)
        return;
    if (++mon.lines == MON_LINES_MAX) {
        mon.n = 0;
        m_s("MON: line limit, heartbeats only");
    }
    while (__atomic_exchange_n(&g_mon_lock, 1, __ATOMIC_ACQUIRE) && rdtsc() - t < mon.hz / 5)
        cpu_relax();
    for (UINT32 i = 0; i < mon.n; i++)
        m_tx((UINT8)mon.buf[i]);
    m_tx('\r');
    m_tx('\n');
    __atomic_store_n(&g_mon_lock, 0, __ATOMIC_RELEASE);
    t = rdtsc();
    while (rdtsc() - t < mon.hz / 1000)     /* the PS4 capture wants a pause per line */
        cpu_relax();
}

void mon_fault(const UINT64 *f);
void mon_fault(const UINT64 *f)
{
    mon.lines = 0;
    m_t();
    m_s("exception ");
    m_u(f[0]);
    m_s(" at ");
    m_hx(f[1]);
    m_c(' ');
    m_hx(f[2]);
    m_end();
    for (;;)
        __asm__ volatile("cli; hlt");
}

/* ---------------------------------------------------------- the checks ---- */

static UINT32 rd32(UINT64 a)
{
    return *(volatile UINT32 *)(UINTN)a;
}

/* One pass over the canary: changed pages, coalesced into runs, refilled. */
static struct { UINT64 s, e, v, a; UINT32 q, isnew, runs; } run;

static void run_flush(void)
{
    if (!run.q)
        return;
    if (++run.runs <= MON_RUNS_PASS) {
        m_t();
        m_s(run.isnew ? "N " : "A ");
        m_hx(run.s);
        m_c('-');
        m_hx(run.e - 1);
        m_s(" q=");
        m_u(run.q);
        m_end();
        if (run.isnew) {
            mon.n = 0;
            m_s("MON  v=");
            m_x(run.v, 16);
            m_s(" at ");
            m_hx(run.a);
            m_end();
        }
    }
    run.q = 0;
}

static void canary_pass(void)
{
    UINT64 fb0 = mon.c.fb & ~0xFFFULL, fb1 = ALIGN_UP(mon.c.fb + mon.c.fb_size, 4096);
    UINT32 pages = 0;

    run.q = run.runs = 0;
    for (UINT64 pg = mon.c.c0; pg < mon.c.c1; pg += 4096) {
        volatile UINT64 *q = (volatile UINT64 *)(UINTN)pg;
        UINT64 v0 = 0, a0 = 0, b = (pg - mon.c.c0) >> 12;
        UINT32 bad = 0, isnew = 0;

        if (pg >= fb0 && pg < fb1)
            continue;
        for (UINT32 i = 0; i < 512; i++) {
            UINT64 e = (pg + i * 8) ^ MON_KEY, v = q[i];
            if (v != e) {
                if (!bad++)
                    v0 = v, a0 = pg + i * 8;
                q[i] = e;
            }
        }
        if (!bad)
            continue;
        pages++;
        if (b < sizeof(mon_seen) * 8 && !(mon_seen[b >> 3] & (1 << (b & 7)))) {
            mon_seen[b >> 3] |= (UINT8)(1 << (b & 7));
            isnew = 1;
        }
        if (run.q && run.e == pg) {
            run.e += 4096;
            run.q += bad;
            run.isnew |= isnew;
        } else {
            run_flush();
            run.s = pg, run.e = pg + 4096, run.q = bad, run.v = v0, run.a = a0, run.isnew = isnew;
        }
    }
    run_flush();
    if (run.runs) {
        m_t();
        m_s("pass ");
        m_u(mon.pass);
        m_s(": ");
        m_u(pages);
        m_s(" pages, ");
        m_u(run.runs);
        m_s(" runs");
        m_end();
    }
}

/* Pixels no OS draws (top byte neither 0x00 nor 0xFF), as rows. */
static void fb_pass(void)
{
    static UINT64 last = ~0ULL, at;
    UINT32 pitch = mon.c.fb_pitch, rows = pitch ? (UINT32)(mon.c.fb_size / pitch) : 0, y0 = ~0U, y1 = 0;
    UINT64 n = 0;

    for (UINT32 y = 0; y < rows; y++) {
        volatile UINT32 *p = (volatile UINT32 *)(UINTN)(mon.c.fb + (UINT64)y * pitch);
        UINT32 k = 0;
        for (UINT32 x = 0; x < pitch / 4; x++) {
            UINT32 a = p[x] >> 24;
            k += a != 0 && a != 0xFF;
        }
        if (k) {
            n += k;
            if (y0 == ~0U)
                y0 = y;
            y1 = y;
        }
    }
    /* the OS draws too: at most one line per 5 s, and only on a change */
    if (n == last || (last && n && rdtsc() - at < mon.hz * 5))
        return;
    last = n;
    at = rdtsc();
    m_t();
    m_s("FB odd ");
    m_u(n);
    if (n) {
        m_s(" rows ");
        m_u(y0);
        m_c('-');
        m_u(y1);
    }
    m_end();
}

static void regs_pass(int first)
{
    for (UINT32 i = 0; mon.c.pci && i < 10; i++) {
        UINT16 c = (UINT16)rd32(PS4_ECAM_BASE + ((UINT64)pci_dev[i][0] << 15 | (UINT64)pci_dev[i][1] << 12) + 4);
        if (!first && c != mon.pci_cmd[i]) {
            m_t();
            m_s("pci 0:");
            m_u(pci_dev[i][0]);
            m_c('.');
            m_u(pci_dev[i][1]);
            m_s(" cmd ");
            m_x(mon.pci_cmd[i], 4);
            m_s("->");
            m_x(c, 4);
            m_end();
        }
        mon.pci_cmd[i] = c;
    }
    for (UINT32 i = 0; mon.c.ahci && i < 8; i++) {
        if (!(mon.c.ahci_pi >> i & 1))
            continue;
        UINT32 c = rd32(mon.c.ahci + 0x118 + i * 0x80);
        if (!first && c != mon.ahci_cmd[i]) {
            m_t();
            m_s("ahci p");
            m_u(i);
            m_s(" cmd ");
            m_x(mon.ahci_cmd[i], 8);
            m_s("->");
            m_x(c, 8);
            m_end();
        }
        mon.ahci_cmd[i] = c;
    }
}

static void heartbeat(void)
{
    m_t();
    m_c('#');
    m_u(mon.pass);
    if (mon.c.gpu) {
        m_s(" G ");
        m_x(rd32(mon.c.gpu + 0x2004 * 4), 8);       /* GRBM_STATUS */
        m_s(" S ");
        m_x(rd32(mon.c.gpu + 0x394 * 4), 8);        /* SRBM_STATUS */
        m_s(" I ");
        m_x(rd32(mon.c.gpu + 0xf83 * 4), 8);        /* IH_RB_WPTR */
    }
    m_end();
}

static NORETURN void mon_ap(void)
{
    struct __attribute__((packed)) { UINT16 lim; UINT64 base; } g = { 23, (UINT64)(UINTN)mon_gdt },
                                                                   i = { sizeof(mon_idt) - 1, (UINT64)(UINTN)mon_idt };
    UINT64 hb;

    /* Off the trampoline page (the OS reuses it): GDT and IDT in the image. */
    __asm__ volatile("lgdt %0\n"
                     "lidt %1\n"
                     "pushq $8\n"
                     "leaq 1f(%%rip), %%rax\n"
                     "pushq %%rax\n"
                     "lretq\n"
                     "1: mov $0x10, %%eax\n"
                     "mov %%eax, %%ss\n"
                     "mov %%eax, %%ds\n"
                     "mov %%eax, %%es\n"
                     : : "m"(g), "m"(i) : "rax", "memory");
    mon.t0 = rdtsc();
    mon.alive = 1;
    for (UINT64 pg = mon.c.c0; pg < mon.c.c1; pg += 8)
        *(volatile UINT64 *)(UINTN)pg = pg ^ MON_KEY;
    regs_pass(1);
    mon.filled = 1;
    m_t();
    m_s("up, canary ");
    m_hx(mon.c.c0);
    m_c('-');
    m_hx(mon.c.c1 - 1);
    m_end();
    hb = rdtsc();
    for (;;) {
        mon.pass++;
        canary_pass();
        if (mon.c.fb_pitch)
            fb_pass();
        regs_pass(0);
        if (mon.ebs && !mon.ebs_said) {
            mon.ebs_said = 1;
            m_t();
            m_s("ExitBootServices, pass ");
            m_u(mon.pass);
            m_end();
        }
        if (rdtsc() - hb >= mon.hz * 30 || mon.pass == 1) {
            hb = rdtsc();
            UINT32 l = mon.lines;
            mon.lines = 0;      /* heartbeats always */
            heartbeat();
            mon.lines = l > mon.lines ? l : mon.lines;
        }
    }
}

/* --------------------------------------------------------- start (BSP) ---- */

static UINT8 *find_madt(void)
{
    struct acpi_map map = { .limit = g_map_limit };
    const UINT8 *rsdp = acpi_find_rsdp(map, 0);
    const UINT8 *madt = acpi_find(map, acpi_root(map, rsdp), "APIC");
    return madt && acpi_rd32(madt + 4) >= 44 ? (UINT8 *)madt : NULL;
}

/* Last enabled processor that is not us: its MADT entry (type 0 or 9). */
static UINT8 *pick_ap(UINT8 *madt, UINT32 bsp, UINT32 *id)
{
    UINT32 len = acpi_rd32(madt + 4);
    UINT8 *best = 0;

    for (UINT32 o = 44; o < len;) {
        UINT8 *e = madt + o;
        if (len - o < 2 || e[1] < 2 || e[1] > len - o) {
            kputs("MON: malformed MADT entry\n");
            return NULL;
        }
        if (e[0] == 0 && e[1] >= 8 && (e[4] & 1) && e[3] != bsp)
            best = e, *id = e[3];
        else if (e[0] == 9 && e[1] >= 16 && (e[8] & 1) && acpi_rd32(e + 4) != bsp && (!best || best[0] == 9))
            best = e, *id = acpi_rd32(e + 4);
        o += e[1];
    }
    return best;
}

static void madt_hide(UINT8 *madt, UINT8 *e)
{
    e[e[0] == 9 ? 8 : 4] &= (UINT8)~3;     /* Enabled, Online Capable */
    madt[9] -= acpi_sum(madt, acpi_rd32(madt + 4));
}

static void ipi(UINT32 id, UINT32 lo)
{
    UINT64 base = rdmsr(0x1B);

    if (base & (1 << 10)) {
        UINT64 v = (UINT64)id << 32 | lo;
        __asm__ volatile("wrmsr" : : "c"(0x830), "a"((UINT32)v), "d"((UINT32)(v >> 32)));
        return;
    }
    UINT64 va = (base & 0xFFFFFF000ULL) + g_uc_alias;
    *(volatile UINT32 *)(UINTN)(va + 0x310) = id << 24;
    *(volatile UINT32 *)(UINTN)(va + 0x300) = lo;
    for (int i = 0; i < 100000 && (*(volatile UINT32 *)(UINTN)(va + 0x300) & (1 << 12)); i++)
        cpu_relax();
}

static int wait_alive(UINT32 ms)
{
    UINT64 t0 = rdtsc();

    while (!mon.alive && rdtsc() - t0 < tsc_us(ms * 1000ULL))
        cpu_relax();
    return mon.alive;
}

int mon_start(const struct mon_cfg *c)
{
    EFI_PHYSICAL_ADDRESS low = 0x9F000;
    UINT32 bsp, ap = 0, r[4];
    UINT8 *madt, *e, *t;
    UINT64 n = (UINT64)(mon_tramp_end - mon_tramp);

    if (mon.alive)
        return 1;
    if (!g_tsc_hz || !g_uart_base) {
        kputs("MON: no TSC frequency or UART\n");
        return 0;
    }
    cpuid(1, 0, r);
    bsp = r[1] >> 24;
    if ((rdmsr(0x1B) & (1 << 10)))
        bsp = (UINT32)rdmsr(0x802);
    madt = find_madt();
    e = madt ? pick_ap(madt, bsp, &ap) : 0;
    if (!e) {
        kprintf("MON: no second CPU in the MADT (%p)\n", madt);
        return 0;
    }
    if (mm_alloc_pages(AllocateMaxAddress, EfiBootServicesData, 1, &low) != EFI_SUCCESS || low < 0x1000) {
        kputs("MON: no page below 1 MiB for the trampoline\n");
        return 0;
    }
    mon.c = *c;
    mon.uart = g_uart_base;
    mon.uart_mmio = (UINT32)g_uart_mmio;
    mon.hz = g_tsc_hz;
    mon.c.c0 &= ~0xFFFULL;
    mon.c.c1 &= ~0xFFFULL;

    /* 0-8 GiB in 2 MiB pages, 3-5 GiB (MMIO, VRAM) uncached (PAT 3 after INIT: UC). */
    mon_pml4[0] = (UINT64)(UINTN)mon_pdpt | 3;
    for (UINT64 g = 0; g < 8; g++) {
        mon_pdpt[g] = (UINT64)(UINTN)mon_pd[g] | 3;
        for (UINT64 j = 0; j < 512; j++)
            mon_pd[g][j] = (g << 30 | j << 21) | 0x83 | (g == 3 || g == 4 ? 0x18 : 0);
    }
    for (UINT32 v = 0; v < 32; v++) {
        UINT64 h = (UINT64)(UINTN)(v == 2 ? mon_nmi : mon_exc_stubs + v * 16);
        mon_idt[v * 2] = (h & 0xFFFF) | 8ULL << 16 | 0x8E00ULL << 32 | (h >> 16 & 0xFFFF) << 48;
        mon_idt[v * 2 + 1] = h >> 32;
    }
    t = (UINT8 *)(UINTN)low;
    memcpy(t, mon_tramp, n);
    *(UINT32 *)(t + (mon_t_gdtr - mon_tramp) + 2) = (UINT32)(low + (UINT64)(mon_t_gdt - mon_tramp));
    *(UINT32 *)(t + (mon_t_cr3 - mon_tramp)) = (UINT32)(UINTN)mon_pml4;
    *(UINT32 *)(t + (mon_t_far - mon_tramp)) = (UINT32)(low + (UINT64)(mon_t_c64 - mon_tramp));
    *(UINT64 *)(t + (mon_t_stack - mon_tramp)) = (UINT64)(UINTN)(mon_stack + sizeof(mon_stack));
    *(UINT64 *)(t + (mon_t_entry - mon_tramp)) = (UINT64)(UINTN)mon_ap;
    __asm__ volatile("wbinvd" ::: "memory");

    kprintf("MON: starting CPU (APIC id %u, BSP %u) at 0x%lx\n", ap, bsp, low);
    uart_flush();                               /* no buffering with two CPUs printing */
    g_mon_on = 1;
    ipi(ap, 0x4500);                            /* INIT */
    udelay(10000);
    for (int i = 0; i < 2 && !mon.alive; i++) {
        ipi(ap, 0x4600 | (UINT32)(low >> 12));  /* SIPI */
        wait_alive(i ? 1000 : 2);
    }
    if (!wait_alive(5000)) {
        ipi(ap, 0x4500);
        g_mon_on = 0;
        kprintf("MON: CPU %u did not start, monitor off\n", ap);
        return 0;
    }
    madt_hide(madt, e);
    kprintf("MON: CPU %u runs the monitor, hidden from the OS\n", ap);
    return 1;
}

void mon_ebs(void)
{
    mon.ebs = 1;
}

int mon_filled(void)
{
    return mon.filled;
}
