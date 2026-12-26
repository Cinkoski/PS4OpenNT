/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * shim_asm.S - host (SysV) stub_setjmp/stub_longjmp for unit tests.
 * jmp_buf_t.regs: rbx rbp r12 r13 r14 r15 rsp rip; mxcsr/fcw at their offsets.
 */
#define JB_MXCSR (12 * 8 + 160)
#define JB_FCW   (JB_MXCSR + 4)

    .text
    .globl stub_setjmp
    .hidden stub_setjmp
    .type stub_setjmp, @function
stub_setjmp:
    mov     %rbx, 0(%rdi)
    mov     %rbp, 8(%rdi)
    mov     %r12, 16(%rdi)
    mov     %r13, 24(%rdi)
    mov     %r14, 32(%rdi)
    mov     %r15, 40(%rdi)
    lea     8(%rsp), %rax
    mov     %rax, 48(%rdi)
    mov     (%rsp), %rax
    mov     %rax, 56(%rdi)
    stmxcsr JB_MXCSR(%rdi)
    fnstcw  JB_FCW(%rdi)
    xor     %eax, %eax
    ret
    .size stub_setjmp, . - stub_setjmp

    .globl stub_longjmp
    .hidden stub_longjmp
    .type stub_longjmp, @function
stub_longjmp:
    mov     %esi, %eax
    test    %eax, %eax
    jnz     1f
    inc     %eax
1:  ldmxcsr JB_MXCSR(%rdi)
    fldcw   JB_FCW(%rdi)
    mov     0(%rdi), %rbx
    mov     8(%rdi), %rbp
    mov     16(%rdi), %r12
    mov     24(%rdi), %r13
    mov     32(%rdi), %r14
    mov     40(%rdi), %r15
    mov     48(%rdi), %rsp
    jmp     *56(%rdi)
    .size stub_longjmp, . - stub_longjmp

    .section .note.GNU-stack, "", @progbits
