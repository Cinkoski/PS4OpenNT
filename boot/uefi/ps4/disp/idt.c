/* SPDX-License-Identifier: GPL-3.0-or-later */
/* idt.c - see idt.h */
#include "dint.h"
#include "idt.h"

extern const u64 isr_table[32];
extern const char irq_stubs[];

static struct {
    u16 lo, sel;
    u8 ist, type;
    u16 mid;
    u32 hi, rsv;
} __attribute__((packed)) idt[256] __attribute__((aligned(16)));

void idt_init(void)
{
    struct {
        u16 limit;
        u64 base;
    } __attribute__((packed)) d = { sizeof(idt) - 1, (u64)idt };
    u16 cs;

    __asm__ volatile("mov %%cs, %0" : "=r"(cs));
    for (int v = 0; v < 256; v++) {
        u64 a = v < 32 ? isr_table[v] : (u64)irq_stubs + (u64)(v - 32) * 16;
        idt[v].lo = (u16)a;
        idt[v].sel = cs;
        idt[v].ist = 0;
        idt[v].type = 0x8E;
        idt[v].mid = (u16)(a >> 16);
        idt[v].hi = (u32)(a >> 32);
        idt[v].rsv = 0;
    }
    __asm__ volatile("lidt %0" :: "m"(d));
}

/* ------------------------------------------------------------ watchdog ---- */

#define LAPIC_TPR     0x080
#define LAPIC_EOI     0x0B0
#define LAPIC_SVR     0x0F0
#define LAPIC_LVT_TMR 0x320
#define LAPIC_LVT_THM 0x330
#define LAPIC_LVT_PMC 0x340
#define LAPIC_LVT_LI0 0x350
#define LAPIC_LVT_ERR 0x370
#define LAPIC_TMR_ICR 0x380
#define LAPIC_TMR_CCR 0x390
#define LAPIC_TMR_DIV 0x3E0
#define LVT_MASK      0x10000

static u64 lapic;       /* virtual address of the xAPIC page, 0 = x2APIC */
static int wd_ok, wd_armed;
unsigned long wd_ticks_ms;

static u64 rdmsr(u32 m)
{
    u32 lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m));
    return (u64)hi << 32 | lo;
}

static void wrmsr(u32 m, u64 v)
{
    __asm__ volatile("wrmsr" :: "c"(m), "a"((u32)v), "d"((u32)(v >> 32)));
}

static u32 ap_rd(u32 r)
{
    return lapic ? *(volatile u32 *)(lapic + r) : (u32)rdmsr(0x800 + (r >> 4));
}

static void ap_wr(u32 r, u32 v)
{
    if (lapic)
        *(volatile u32 *)(lapic + r) = v;
    else
        wrmsr(0x800 + (r >> 4), v);
}

int wd_init(unsigned long va)
{
    u64 base = rdmsr(0x1B), t;
    u32 left;

    wd_ok = 0;
    if (!(base & 0x800))
        wrmsr(0x1B, base |= 0x800);
    lapic = base & 0x400 ? 0 : va + (base & 0xFFFFF000UL);
    d_outb(0x21, 0xFF);     /* legacy PICs off, if any */
    d_outb(0xA1, 0xFF);
    ap_wr(LAPIC_SVR, (ap_rd(LAPIC_SVR) & ~0xFFU) | 0x1FF);
    ap_wr(LAPIC_TPR, 0xE0);
    ap_wr(LAPIC_LVT_THM, LVT_MASK);
    ap_wr(LAPIC_LVT_PMC, LVT_MASK);
    ap_wr(LAPIC_LVT_LI0, LVT_MASK);
    ap_wr(LAPIC_LVT_ERR, LVT_MASK);
    ap_wr(LAPIC_LVT_TMR, LVT_MASK | WD_VECTOR);
    ap_wr(LAPIC_TMR_DIV, 0x3);      /* /16 */
    ap_wr(LAPIC_TMR_ICR, 0xFFFFFFFF);
    t = d_rdtsc();
    while (d_rdtsc() - t < 10 * DISP_TSC_MS)
        ;
    left = ap_rd(LAPIC_TMR_CCR);
    ap_wr(LAPIC_TMR_ICR, 0);
    wd_ticks_ms = (0xFFFFFFFFU - left) / 10;
    if (left == 0xFFFFFFFF || !wd_ticks_ms)
        return 0;
    wd_ok = 1;
    return 1;
}

void wd_arm(unsigned long ms)
{
    u64 n;

    if (!wd_ok)
        return;
    n = ms * wd_ticks_ms;
    if (n > 0xFFFFFFFFUL)
        n = 0xFFFFFFFFUL;
    ap_wr(LAPIC_LVT_TMR, WD_VECTOR);        /* one-shot */
    ap_wr(LAPIC_TMR_ICR, (u32)n);
    wd_armed = 1;
    __asm__ volatile("sti");
}

void wd_disarm(void)
{
    __asm__ volatile("cli");
    if (!wd_ok)
        return;
    ap_wr(LAPIC_TMR_ICR, 0);
    ap_wr(LAPIC_LVT_TMR, LVT_MASK | WD_VECTOR);
    wd_armed = 0;
}

void payload_irq(u64 *frame, u64 *regs);
void payload_irq(u64 *frame, u64 *regs)
{
    if (frame[0] != 0xFF && wd_ok)
        ap_wr(LAPIC_EOI, 0);
    if (frame[0] == WD_VECTOR && wd_armed) {
        wd_disarm();
        payload_fault(frame, regs);
    }
}
