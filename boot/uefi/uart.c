/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * uart.c - serial console driver with a transmit ring.
 *
 * At 115200 baud 12 KB of log take a second, so uart_putc() only queues the
 * byte and boot goes on. There are no interrupts: the ring is drained by
 * uart_poll(), called for every byte queued and from the places that wait
 * (udelay(), events_poll(), USB and display waits). A full ring blocks until
 * there is room: nothing is ever dropped.
 *
 * What is still in the ring is lost if the CPU stops for good without coming
 * back here, so output is synchronous (uart_set_sync(), as without the ring)
 *  - until paging, the IDT and the DMA shutdown are done (stub_main());
 *  - while an EFI image runs: it may hang, crash with its own IDT or use the
 *    UART itself, and its last lines must be out;
 *  - from ExitBootServices(), a reset, a fatal error or an exception on;
 *  - while the monitor CPU (ps4mon.c) prints too;
 *  - always, with the option "syncuart".
 * Only a hard hang in the stub's own hardware bring-up (e.g. an MMIO read
 * that never completes) can hide up to UART_RING bytes: use "syncuart" then.
 */
#include "stub.h"

#define UART_RING   16384       /* power of two; ~1.4 s at 115200 baud */
#define FIFO_SIZE   16
#define LSR_THRE    0x20        /* transmit FIFO (or holding register) empty */
#define LSR_TEMT    0x40        /* shift register empty too */

UINT64 g_uart_base = 0x3F8;
int g_uart_mmio;
int (*g_uart_tx)(UINT8 c);
int g_mon_on;
volatile UINT32 g_mon_lock;

static UINT8 ring[UART_RING];
static volatile UINT32 head, tail;      /* free-running: send at head, queue at tail */
static int sync_on = 1;
static int dead;                /* stuck transmitter: stop waiting for it */
static UINT32 burst = 1;        /* bytes that fit once THRE is set */
static UINT32 credit;           /* bytes that still fit without looking at THRE */
static UINT64 last_tx;

static UINT8 uart_rd(int reg)
{
    return g_uart_mmio ? (UINT8)mmio_read32(g_uart_base + reg * 4) : inb((UINT16)(g_uart_base + reg));
}

static void uart_wr(int reg, UINT8 v)
{
    if (g_uart_mmio)
        mmio_write32(g_uart_base + reg * 4, v);
    else
        outb((UINT16)(g_uart_base + reg), v);
}

static UINT64 ticks_20ms(void)
{
    return g_tsc_hz ? g_tsc_hz / 50 : 40000000;
}

/* Sends c if the UART takes it now. Never waits; returns 0 to try again. A
 * transmitter stuck for 20 ms is written to blindly, so callers always end. */
static int try_tx(UINT8 c)
{
    if (g_uart_tx)
        return g_uart_tx(c);
    if (sync_on || g_mon_on)
        credit = 0;             /* someone else may write to the FIFO too */
    if (!credit) {
        if (uart_rd(5) & LSR_THRE)
            dead = 0;
        else if (!dead && rdtsc() - last_tx <= ticks_20ms())
            return 0;
        else
            dead = 1;
        credit = dead || sync_on || g_mon_on ? 1 : burst;
    }
    credit--;
    uart_wr(0, c);
    last_tx = rdtsc();
    return 1;
}

void uart_poll(void)
{
    while (head != tail && try_tx(ring[head % UART_RING]))
        head++;
}

/* Everything queued is on the wire when this returns. */
void uart_flush(void)
{
    UINT64 t0;

    while (head != tail) {
        uart_poll();
        cpu_relax();
    }
    for (t0 = rdtsc(); !uart_tx_empty() && rdtsc() - t0 < ticks_20ms();)
        cpu_relax();
}

int uart_set_sync(int on)
{
    int old = sync_on;

    sync_on = on;
    if (on && !old)         /* already synchronous: touch nothing (exception on OS page tables) */
        uart_flush();
    return old;
}

void uart_set_baud(UINT64 baud)
{
    UINT16 div;

    if (g_uart_mmio || !baud || baud > 115200 || 115200 % baud)
        return;     /* PS4 MMIO UART: keep the firmware's settings */
    uart_flush();
    credit = 0;
    burst = 1;      /* a whole FIFO would outlast the 20 ms limit at low rates */
    div = (UINT16)(115200 / baud);
    uart_wr(3, 0x80);                   /* DLAB */
    uart_wr(0, (UINT8)div);
    uart_wr(1, (UINT8)(div >> 8));
    uart_wr(3, 0x03);                   /* 8N1 */
}

void uart_init(void)
{
    last_tx = rdtsc();
    if (g_uart_mmio)
        return;
    uart_wr(1, 0x00);                   /* no interrupts */
    uart_set_baud(115200);              /* flushes first */
    uart_wr(2, 0xC7);                   /* FIFO on, cleared */
    uart_wr(4, 0x03);                   /* DTR | RTS */
    burst = (uart_rd(2) & 0xC0) == 0xC0 ? FIFO_SIZE : 1;    /* 16550A: the FIFO works */
}

int uart_tx_empty(void)
{
    return head == tail && (uart_rd(5) & (LSR_THRE | LSR_TEMT)) == (LSR_THRE | LSR_TEMT);
}

/* With the ps4mon.c monitor CPU printing too: whole lines, one CPU at a time. */
void uart_putc(UINT8 c)
{
    static int held;

    scr_putc(c);
    if (g_mon_on && !held) {
        UINT64 t0 = rdtsc(), limit = g_tsc_hz ? g_tsc_hz / 10 : 200000000;
        while ((held = !__atomic_exchange_n(&g_mon_lock, 1, __ATOMIC_ACQUIRE)) == 0 && rdtsc() - t0 < limit)
            cpu_relax();
        if (!held)
            g_mon_on = 0;   /* the monitor CPU died holding it */
    }
    while (tail - head >= UART_RING) {
        uart_poll();
        cpu_relax();
    }
    ring[tail % UART_RING] = c;
    tail++;
    uart_poll();
    while ((sync_on || g_mon_on || held) && head != tail) {
        cpu_relax();
        uart_poll();
    }
    if (held && c == '\n') {
        uart_flush();
        udelay(300);        /* the PS4 capture wants a pause per line */
        held = 0;
        __atomic_store_n(&g_mon_lock, 0, __ATOMIC_RELEASE);
    }
}

int uart_getc(void)
{
    UINT8 lsr = uart_rd(5);
    if (lsr == 0xFF || !(lsr & 1))
        return -1;
    return uart_rd(0);
}
