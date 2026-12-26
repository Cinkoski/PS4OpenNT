/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES:
/*
 * uart.c (transmit ring) against a 16550 model in virtual time: nothing may be
 * lost, reordered or overrun, and queueing must not wait for the wire.
 */
#include "shim.h"

#define CHAR_US 87              /* 10 bits at 115200 baud */
#define TSC_US  1000ULL

static UINT64 now;              /* virtual TSC, 1 GHz */
static UINT8 wire[1 << 20];
static UINTN wired, lost;
static UINTN in_fifo;           /* bytes accepted and not sent, shift register included */
static UINT64 next_done;
static int stuck, has_fifo = 1, lcr;

static UINT64 m_rdtsc(void)
{
    now += 50;
    while (in_fifo && !stuck && now >= next_done) {
        in_fifo--;
        next_done += CHAR_US * TSC_US;
    }
    return now;
}

static UINT8 m_inb(UINT16 port)
{
    now += TSC_US;
    m_rdtsc();
    switch (port - 0x3F8) {
    case 2: return has_fifo ? 0xC1 : 0x01;
    case 5: return (in_fifo <= 1 ? 0x20 : 0) | (in_fifo ? 0 : 0x40);
    }
    return 0;
}

static void m_outb(UINT16 port, UINT8 v)
{
    now += TSC_US;
    m_rdtsc();
    if (port == 0x3FB)
        lcr = v;
    if (port != 0x3F8 || lcr & 0x80)
        return;
    if (in_fifo > (has_fifo ? 16 : 1)) {
        lost++;
        return;
    }
    if (!in_fifo++)
        next_done = now + CHAR_US * TSC_US;
    wire[wired++] = v;
}

#define rdtsc m_rdtsc
#define inb m_inb
#define outb m_outb
#include "uart.c"
#undef rdtsc
#undef inb
#undef outb

void scr_putc(UINT8 c) { (void)c; }

static UINT8 want[1 << 20];
static UINTN wanted;

static void put(UINTN n)
{
    while (n--) {
        want[wanted] = (UINT8)(wanted * 7 + wanted / 251);
        uart_putc(want[wanted++]);
    }
}

static void check_wire(void)
{
    CHECK_EQ(wired, wanted);
    CHECK(!memcmp(wire, want, MIN(wired, wanted)));
    CHECK_EQ(lost, 0);
}

static void wait_us(UINT64 us, int poll)
{
    for (UINT64 end = now + us * TSC_US; m_rdtsc() < end;)
        if (poll)
            uart_poll();
}

static void run(int fifo)
{
    UINT64 t;

    has_fifo = fifo;
    uart_init();
    CHECK_EQ(burst, fifo ? 16 : 1);
    wired = wanted = 0;

    /* As before the ring: every byte is handed to the UART at once. */
    uart_set_sync(1);
    t = now;
    put(100);
    check_wire();
    CHECK(now - t > 90 * CHAR_US * TSC_US);

    /* Buffered: far faster than the wire. */
    CHECK_EQ(uart_set_sync(0), 1);
    t = now;
    put(8000);
    CHECK(now - t < 8000 * CHAR_US * TSC_US / 5);
    CHECK(wired < wanted);
    CHECK(!uart_tx_empty());

    /* Polling drains at line rate; a poll per millisecond keeps a FIFO busy. */
    wait_us((wanted - wired) * CHAR_US * 11 / 10 + 2000, 1);
    check_wire();
    if (fifo) {
        put(1000);
        for (int i = 0; i < 150; i++) {
            wait_us(1000, 0);
            uart_poll();
        }
        check_wire();
    }

    /* A full ring blocks, it does not drop. */
    t = now;
    put(3 * UART_RING);
    CHECK(now - t > UART_RING * CHAR_US * TSC_US);
    uart_flush();
    check_wire();
    CHECK(uart_tx_empty());
    CHECK_EQ(in_fifo, 0);

    /* Panic: the queued tail first, then every byte at once. */
    put(5000);
    CHECK(wired < wanted);
    CHECK_EQ(uart_set_sync(1), 0);
    check_wire();
    CHECK_EQ(in_fifo, 0);
    put(10);
    check_wire();

    /* A baud change sends what is queued first and stops the bursts. */
    uart_set_sync(0);
    put(500);
    uart_set_baud(9600);
    check_wire();
    CHECK_EQ(burst, 1);
    uart_init();
    put(100);
    uart_flush();
    check_wire();

    /* The monitor CPU prints too: nothing queued, the lock covers whole lines. */
    put(300);
    uart_flush();
    g_mon_on = 1;
    put(1);
    CHECK_EQ(g_mon_lock, 1);
    check_wire();
    want[wanted++] = '\n';
    uart_putc('\n');
    CHECK_EQ(g_mon_lock, 0);
    check_wire();
    CHECK_EQ(in_fifo, 0);
    g_mon_on = 0;
}

static UINTN refuse;
static int tx_hook(UINT8 c)
{
    now += 100;
    if (refuse) {
        refuse--;
        return 0;
    }
    wire[wired++] = c;
    return 1;
}

int main(void)
{
    UINT64 t;

    g_tsc_hz = 1000000 * TSC_US;
    run(1);
    run(0);

    /* A stuck transmitter costs 20 ms once (bytes are lost), and works again when it recovers. */
    uart_set_sync(0);
    stuck = 1;
    t = now;
    put(2 * UART_RING);
    uart_flush();
    CHECK(now - t < 200000 * TSC_US);
    stuck = 0;
    next_done = now;
    wait_us(100 * CHAR_US, 0);
    wired = wanted = lost = 0;
    put(100);
    uart_flush();
    CHECK_EQ(dead, 0);
    check_wire();

    /* The PS4 hook may refuse a byte: it stays queued. */
    g_uart_tx = tx_hook;
    refuse = 1000;
    put(20);
    CHECK(wired < wanted);
    refuse = 50;
    uart_set_sync(1);
    check_wire();
    return unit_report();
}
