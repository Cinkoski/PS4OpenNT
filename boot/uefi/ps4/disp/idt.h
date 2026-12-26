/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * idt.h - IDT for bare-metal payloads (all 256 vectors, see isr.S).
 *
 * Exceptions 0-31 call payload_fault(frame, regs) on a private 16 KiB
 * stack: frame[] = vec, err, rip, cs, rflags, rsp, ss; regs[] = rax rbx
 * rcx rdx rsi rdi rbp r8..r15. payload_fault() must not return; it may
 * d_longjmp() back into the payload.
 *
 * Watchdog: one-shot LAPIC timer on vector WD_VECTOR. While armed the CPU
 * runs with interrupts enabled but the LAPIC task priority blocks every
 * vector below 0xF0, so nothing else is delivered. When it fires,
 * payload_fault() is called with frame[0] == WD_VECTOR on the stack of the
 * code that hung.
 */
#ifndef DISP_IDT_H
#define DISP_IDT_H

#define WD_VECTOR 0xF0

void idt_init(void);
void payload_fault(unsigned long *frame, unsigned long *regs) __attribute__((noreturn));

/* LAPIC through va (0 = identity); returns 0 if there is no usable timer. */
int wd_init(unsigned long va);
void wd_arm(unsigned long ms);  /* (re)starts the countdown, enables interrupts */
void wd_disarm(void);           /* stops it, disables interrupts */
extern unsigned long wd_ticks_ms;

int d_setjmp(unsigned long buf[8]) __attribute__((returns_twice));
void d_longjmp(unsigned long buf[8], int v) __attribute__((noreturn));
#endif
