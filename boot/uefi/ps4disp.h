/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ps4disp.h - the stub links the PS4 display and UART drivers of ps4/disp.
 * The Makefile force-includes this header into those objects (and ps4.c
 * includes it after stub.h) to rename the ps4/disp UART symbols that would
 * clash with the stub's own UART driver in uart.c.
 */
#ifndef PS4DISP_H
#define PS4DISP_H

/* Like stub.h: direct RIP-relative access to every symbol, no GOT. */
#pragma GCC visibility push(hidden)

#define uart        ps4_uart
#define uart_init   ps4_uart_init
#define uart_putc   ps4_uart_putc
#define uart_try    ps4_uart_try
#define uart_puts   ps4_uart_puts
#define uart_printf ps4_uart_printf
#define uart_getc   ps4_uart_getc
#define uart_ms     ps4_uart_ms
#define uart_log    ps4_uart_log
#define uart_fault  ps4_uart_fault

#endif
