/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: ps4/disp/util.c
/* ps4/disp/uart.c: pacing of uart_try() in virtual time. */
#include "shim.h"
#define dprintf disp_dprintf_unused
#include "ps4disp.h"
#include "ps4/disp/dint.h"

static u64 now = 1UL << 40;
static u8 lsr = 0x60, sent[64];
static int nsent;

static u64 m_rdtsc(void) { return now += 100; }
static u8 m_inb(u16 p) { return (p & 7) == 5 ? lsr : 0; }
static void m_outb(u16 p, u8 v)
{
    if (!(p & 7))
        sent[nsent++ % 64] = v;
}

#define d_rdtsc m_rdtsc
#define d_inb m_inb
#define d_outb m_outb
#include "ps4/disp/uart.c"
#undef dprintf

void disp_dprintf_unused(const char *fmt, ...) { (void)fmt; }

static u64 until_sent(u8 c)
{
    u64 t = now;

    while (!uart_try(c))
        ;
    return now - t;
}

int main(void)
{
    uart.base = 0x3F8;
    uart.ready = 1;
    uart_init(0);

    CHECK(uart_try('a'));
    lsr = 0x20;                 /* shift register still busy: not yet */
    CHECK(!uart_try('b'));
    CHECK_EQ(nsent, 1);
    lsr = 0x60;
    CHECK(uart_try('b'));

    /* 300 us between lines, without blocking the caller. */
    CHECK(uart_try('\n'));
    CHECK(!uart_try('c'));
    CHECK(until_sent('c') >= 300 * DISP_TSC_MS / 1000 - 1000);
    CHECK(uart_try('d'));

    /* Stuck: 10 ms once, then one character time each, then normal again. */
    lsr = 0;
    CHECK(until_sent('e') >= UART_TX_TIMEOUT - 1000);
    CHECK(uart.dead);
    CHECK(until_sent('f') < DISP_TSC_MS / 5);
    lsr = 0x60;
    CHECK(uart_try('g'));
    CHECK(!uart.dead);
    CHECK_EQ(nsent, 8);
    uart_putc('\n');
    CHECK(!memcmp(sent, "ab\ncdefg\r\n", 10) && nsent == 10);
    return unit_report();
}
