/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * uart.h - polled 8250/16550 console shared by all PS4 payloads, see uart.c.
 */
#ifndef DISP_UART_H
#define DISP_UART_H

#include "dint.h"

struct uart_state {
    u64 base;           /* physical MMIO address or I/O port */
    u64 va;             /* added to base for MMIO: 0 (kexec identity) or an UC alias */
    u64 t0;             /* TSC at the first uart_init() */
    int mmio;           /* 32-bit registers, stride 4 */
    int ready, dead;    /* dead: last character timed out (no waiting until THRE is seen again) */
    u32 sbid;           /* PCI 0:20.4 vendor/device */
    const char *kind;
};
extern struct uart_state uart;

/* Detects the UART once (disp_cmdline must be set for uart=/uartinit), then
 * (re)selects va, the offset of physical 0 for the MMIO registers. */
void uart_init(u64 va);
int uart_try(u8 c);             /* raw byte, never waits; 0 = not ready, try again */
void uart_putc(char c);         /* '\n' -> CRLF */
void uart_puts(const char *s);  /* raw, no timestamps */
void uart_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int uart_getc(void);            /* never waits; -1 if nothing received */
u64 uart_ms(void);              /* milliseconds since the first uart_init() */
/* disp_log_hook: like uart_puts but every line starts with "[  123ms] ". */
void uart_log(const char *s);
/* Full CPU exception dump through dlog(): frame[] = vec, err, rip, cs,
 * rflags, rsp, ss; regs[] = rax rbx rcx rdx rsi rdi rbp r8..r15 (may be 0). */
void uart_fault(const char *tag, const u64 *frame, const u64 *regs);

#endif
