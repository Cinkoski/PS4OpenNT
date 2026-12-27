/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * uart.c - polled 8250/16550 console shared by all PS4 payloads.
 *
 * Where (first match wins):
 *   uart=io              legacy COM1 I/O port 0x3F8 (115200 8N1 programmed)
 *   uart=0x<phys>        8250 with 32-bit registers (stride 4) at <phys>
 *   PCI 0:20.4 Sony 0x90A1 (Aeolia) / 0x90CC (Belize): mmio32 0xD0340000
 *   PCI 0:20.4 any other Sony id (0x90DB Baikal and unknown ones): mmio32
 *     0xC890E000, as linux "console=uart8250,mmio32,0xC890E000" on Baikal
 *   otherwise (QEMU, PC): COM1 0x3F8, 115200 8N1 programmed
 * 0:20.4 is read through CF8/CFC, through ECAM 0xF8000000 if CF8 gives all
 * ones. On a PS4 the UART is left as Orbis configured it (115200 8N1); the
 * option "uartinit" reprograms 115200 8N1 from the clock "uartclk=" (Hz,
 * default UART_CLK_GUESS, a guess).
 *
 * Nothing ever waits for long: a character that cannot be sent within
 * UART_TX_TIMEOUT marks the UART dead, after which characters are written
 * without waiting until the transmitter shows ready again (then one
 * character time apart). Every character waits for THRE and TEMT (FIFO and
 * shift register empty, like the Linux console), and every line is followed
 * by a "uartdelay=" us pause (default 300) so slow USB adapters lose nothing.
 */
#include "uart.h"

#define UART_TX_TIMEOUT (10 * DISP_TSC_MS)      /* ~10 ms per character */
#define BAIKAL_UART     0xC890E000UL
#define AEOLIA_UART     0xD0340000UL
#define UART_CLK_GUESS  58500000UL

#define RBR 0
#define THR 0
#define DLL 0
#define IER 1
#define DLM 1
#define FCR 2
#define LCR 3
#define MCR 4
#define LSR 5
#define LSR_DR   0x01
#define LSR_THRE 0x20
#define LSR_TEMT 0x40         /* holding register and shift register empty */

struct uart_state uart;
static int bol = 1;
static u64 last_tx, pause_tsc;   /* time of the last character, pause wanted after it */
static u64 line_us = 300;   /* "uartdelay=" pause after every line (receiver FIFO) */

static u8 rd(int r)
{
    if (uart.mmio)
        return (u8)*(volatile u32 *)(uart.va + uart.base + (u64)r * 4);
    return d_inb((u16)(uart.base + (u64)r));
}

static void wr(int r, u8 v)
{
    if (uart.mmio)
        *(volatile u32 *)(uart.va + uart.base + (u64)r * 4) = v;
    else
        d_outb((u16)(uart.base + (u64)r), v);
}

static void set_baud(u64 clk)
{
    u32 div = (u32)((clk + 8 * 115200) / (16 * 115200));

    if (!div)
        div = 1;
    wr(IER, 0);
    wr(LCR, 0x80);
    wr(DLL, (u8)div);
    wr(DLM, (u8)(div >> 8));
    wr(LCR, 0x03);
    wr(FCR, 0xC7);
    wr(MCR, 0x03);
}

static void detect(void)
{
    const char *v;
    u64 a;
    u32 id = d_pci_rd(0, 0x14, 4, 0), dev;

    if (id == 0xFFFFFFFF)
        id = *(volatile u32 *)(uart.va + PS4_ECAM + (0x14 << 15 | 4 << 12));
    dev = id >> 16;
    uart.sbid = id;
    uart.base = 0x3F8;
    uart.mmio = 0;
    uart.kind = "legacy COM1 io 0x3F8";
    if (d_opt("uart", &v) && v && v[0] == 'i' && v[1] == 'o') {
        uart.kind = "io 0x3F8 (uart=io)";
    } else if (d_opt_num("uart", &a) && a) {
        uart.mmio = 1;
        uart.base = a;
        uart.kind = "mmio32 (uart= option)";
    } else if ((id & 0xFFFF) == 0x104D) {
        uart.mmio = 1;
        if (dev == 0x90A1 || dev == 0x90CC) {
            uart.base = AEOLIA_UART;
            uart.kind = dev == 0x90A1 ? "Aeolia mmio32" : "Belize mmio32";
        } else {
            uart.base = BAIKAL_UART;
            uart.kind = dev == 0x90DB ? "Baikal mmio32" : "Baikal mmio32 (assumed: unknown Sony id)";
        }
    }
    if (!uart.mmio) {
        set_baud(1843200);
    } else if (d_opt("uartinit", 0)) {
        u64 clk = UART_CLK_GUESS;
        d_opt_num("uartclk", &clk);
        set_baud(clk);
    }
}

void uart_init(u64 va)
{
    uart.va = va;
    if (!uart.ready) {
        uart.t0 = d_rdtsc();
        detect();
        d_opt_num("uartdelay", &line_us);
        uart.ready = 1;
    }
    uart.dead = 0;
    last_tx = d_rdtsc();
}

int uart_try(u8 c)
{
    u64 now = d_rdtsc();

    if (!uart.ready)
        return 1;
    if (now - last_tx < pause_tsc)
        return 0;
    if ((rd(LSR) & (LSR_THRE | LSR_TEMT)) == (LSR_THRE | LSR_TEMT)) {
        uart.dead = 0;
    } else {
        /* dead: one character time at 115200 apart, no overrun */
        if (now - last_tx <= (uart.dead ? DISP_TSC_MS / 10 : UART_TX_TIMEOUT))
            return 0;
        uart.dead = 1;
    }
    wr(THR, c);
    last_tx = d_rdtsc();
    pause_tsc = c == '\n' ? line_us * (DISP_TSC_MS / 1000) : 0;
    return 1;
}

static void tx(u8 c)
{
    while (!uart_try(c))
        __asm__ volatile("pause");
}

void uart_putc(char c)
{
    if (!uart.ready)
        return;
    if (c == '\n')
        tx('\r');
    tx((u8)c);
    bol = c == '\n';
}

void uart_puts(const char *s)
{
    while (*s)
        uart_putc(*s++);
}

void uart_printf(const char *fmt, ...)
{
    char out[256];
    __builtin_va_list ap;

    __builtin_va_start(ap, fmt);
    d_vsnprintf(out, sizeof(out), fmt, ap);
    __builtin_va_end(ap);
    uart_puts(out);
}

int uart_getc(void)
{
    u8 l;

    if (!uart.ready)
        return -1;
    l = rd(LSR);
    if (l == 0xFF || !(l & LSR_DR))
        return -1;
    return rd(RBR);
}

u64 uart_ms(void)
{
    return (d_rdtsc() - uart.t0) / DISP_TSC_MS;
}

void uart_log(const char *s)
{
    for (; *s; s++) {
        if (bol && *s != '\n') {
            char b[24];
            d_snprintf(b, sizeof(b), "[%6lums] ", uart_ms());
            uart_puts(b);
        }
        uart_putc(*s);
    }
}

/* ------------------------------------------------------ exception dump ---- */

static const char *const exc_name[32] = {
    "#DE divide error", "#DB debug", "NMI", "#BP breakpoint", "#OF overflow",
    "#BR bound range", "#UD invalid opcode", "#NM no FPU", "#DF double fault",
    "coprocessor overrun", "#TS invalid TSS", "#NP segment not present",
    "#SS stack fault", "#GP general protection", "#PF page fault", "reserved 15",
    "#MF x87 error", "#AC alignment check", "#MC machine check", "#XM SIMD error",
    "#VE virtualization", "#CP control protection", "reserved 22", "reserved 23",
    "reserved 24", "reserved 25", "reserved 26", "reserved 27", "#HV hypervisor",
    "#VC VMM communication", "#SX security", "reserved 31",
};

void uart_fault(const char *tag, const u64 *f, const u64 *r)
{
    static const char *const rn[15] = {
        "RAX", "RBX", "RCX", "RDX", "RSI", "RDI", "RBP", "R8 ",
        "R9 ", "R10", "R11", "R12", "R13", "R14", "R15",
    };
    u64 cr0, cr2, cr3, cr4;

    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    dlog("\n");
    dprintf("%s EXCEPTION %lu (%s) error code %#lx\n", tag, f[0],
            f[0] < 32 ? exc_name[f[0]] : "interrupt/watchdog", f[1]);
    dprintf("  RIP=%016lx CS=%04lx RFLAGS=%08lx\n", f[2], f[3], f[4]);
    dprintf("  RSP=%016lx SS=%04lx CR2=%016lx\n", f[5], f[6], cr2);
    dprintf("  CR0=%08lx CR3=%016lx CR4=%08lx\n", cr0, cr3, cr4);
    if (r)
        for (int i = 0; i < 15; i += 3)
            dprintf("  %s=%016lx %s=%016lx %s=%016lx\n", rn[i], r[i], rn[i + 1], r[i + 1],
                    rn[i + 2], r[i + 2]);
    if (f[5] >= 0x100000 && f[5] + 64 <= 1UL << 32 && !(f[5] & 7)) {
        const u64 *sp = (const u64 *)f[5];
        dprintf("  stack: %016lx %016lx %016lx %016lx\n", sp[0], sp[1], sp[2], sp[3]);
        dprintf("         %016lx %016lx %016lx %016lx\n", sp[4], sp[5], sp[6], sp[7]);
    }
}
