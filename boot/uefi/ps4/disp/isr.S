/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * isr.S - IDT stubs. Vectors 0-31 (exceptions): push a dummy error code when
 * the CPU does not, the vector and rax..r15, switch to a private stack and
 * call payload_fault(frame, regs), which never returns (it may longjmp).
 * Vectors 32-255 (interrupts): same frame on the current stack, then
 * payload_irq(frame, regs); if that returns, the registers are restored and
 * the interrupted code resumes.
 * frame[] = vec, err, rip, cs, rflags, rsp, ss;
 * regs[]  = rax rbx rcx rdx rsi rdi rbp r8 r9 r10 r11 r12 r13 r14 r15.
 */
    .text
    .code64

    .irp v, 0,1,2,3,4,5,6,7,9,15,16,18,19,20,22,23,24,25,26,27,28,31
isr_\v:
    pushq   $0
    pushq   $\v
    jmp     isr_common
    .endr

    .irp v, 8,10,11,12,13,14,17,21,29,30
isr_\v:
    pushq   $\v
    jmp     isr_common
    .endr

.macro PUSH_GPRS
    push    %r15
    push    %r14
    push    %r13
    push    %r12
    push    %r11
    push    %r10
    push    %r9
    push    %r8
    push    %rbp
    push    %rdi
    push    %rsi
    push    %rdx
    push    %rcx
    push    %rbx
    push    %rax
.endm

isr_common:
    cli
    PUSH_GPRS
    cld
    mov     %rsp, %rsi
    lea     120(%rsp), %rdi
    lea     fault_stack_top(%rip), %rsp
    call    payload_fault
1:  cli
    hlt
    jmp     1b

/* 16-byte stubs for vectors 32..255: irq_stubs + (v - 32) * 16 */
    .balign 16
    .globl irq_stubs
irq_stubs:
    .set    vec, 32
    .rept   224
    .balign 16
    pushq   $0
    pushq   $vec
    jmp     irq_common
    .set    vec, vec + 1
    .endr

irq_common:
    PUSH_GPRS
    cld
    mov     %rsp, %rsi
    lea     120(%rsp), %rdi
    mov     %rsp, %rbx
    and     $-16, %rsp
    call    payload_irq
    mov     %rbx, %rsp
    pop     %rax
    pop     %rbx
    pop     %rcx
    pop     %rdx
    pop     %rsi
    pop     %rdi
    pop     %rbp
    pop     %r8
    pop     %r9
    pop     %r10
    pop     %r11
    pop     %r12
    pop     %r13
    pop     %r14
    pop     %r15
    add     $16, %rsp
    iretq

/* int d_setjmp(u64 buf[8]); void d_longjmp(u64 buf[8], int v) */
    .globl d_setjmp
d_setjmp:
    mov     %rbx, 0(%rdi)
    mov     %rbp, 8(%rdi)
    mov     %r12, 16(%rdi)
    mov     %r13, 24(%rdi)
    mov     %r14, 32(%rdi)
    mov     %r15, 40(%rdi)
    lea     8(%rsp), %rdx
    mov     %rdx, 48(%rdi)
    mov     (%rsp), %rdx
    mov     %rdx, 56(%rdi)
    xor     %eax, %eax
    ret

    .globl d_longjmp
d_longjmp:
    mov     %esi, %eax
    test    %eax, %eax
    jnz     1f
    inc     %eax
1:  mov     0(%rdi), %rbx
    mov     8(%rdi), %rbp
    mov     16(%rdi), %r12
    mov     24(%rdi), %r13
    mov     32(%rdi), %r14
    mov     40(%rdi), %r15
    mov     48(%rdi), %rsp
    jmp     *56(%rdi)

    .section .rodata
    .balign 8
    .globl isr_table
isr_table:
    .irp v, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    .quad   isr_\v
    .endr

    .bss
    .balign 16
    .space  16384
fault_stack_top:
