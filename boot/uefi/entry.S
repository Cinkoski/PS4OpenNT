/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * entry.S - bzImage header, 64-bit entry, exception stubs, setjmp/longjmp.
 *
 * File layout (linker.ld): the setup header is linked at 0x6000000-0x400 so
 * that the protected-mode part (file offset 0x400) lands at 0x6000000, where
 * ps4-kexec copies it, and entry64 at 0x6000200, where it jumps (64-bit mode,
 * identity mapping, IF=0, RSI=boot_params, unknown tiny stack).
 *
 * All code and data are position independent (RIP-relative, no absolute
 * relocations in loaded sections), so the stub runs correctly at whatever
 * address it was loaded and no self-relocation is needed.
 */

    .section .head, "ax"
    .code64
    .org 0x1f1
    .byte 1                 /* 0x1f1 setup_sects */
    .word 0                 /* 0x1f2 root_flags */
    .long _syssize          /* 0x1f4 syssize (16-byte units) */
    .word 0                 /* 0x1f8 ram_size */
    .word 0                 /* 0x1fa vid_mode */
    .word 0                 /* 0x1fc root_dev */
    .word 0xAA55            /* 0x1fe boot_flag */
    .byte 0xEB, 0x6a        /* 0x200 jump over the header */
    .ascii "HdrS"           /* 0x202 header magic */
    .word 0x020F            /* 0x206 boot protocol 2.15 */
    .long 0                 /* 0x208 realmode_swtch */
    .word 0                 /* 0x20c start_sys_seg */
    .word 0                 /* 0x20e kernel_version */
    .byte 0                 /* 0x210 type_of_loader */
    .byte 1                 /* 0x211 loadflags: LOADED_HIGH */
    .word 0                 /* 0x212 setup_move_size */
    .long 0x100000          /* 0x214 code32_start */
    .long 0                 /* 0x218 ramdisk_image */
    .long 0                 /* 0x21c ramdisk_size */
    .long 0                 /* 0x220 bootsect_kludge */
    .word 0                 /* 0x224 heap_end_ptr */
    .byte 0                 /* 0x226 ext_loader_ver */
    .byte 0                 /* 0x227 ext_loader_type */
    .long 0                 /* 0x228 cmd_line_ptr */
    .long 0x7fffffff        /* 0x22c initrd_addr_max */
    .long 0x200000          /* 0x230 kernel_alignment */
    .byte 0                 /* 0x234 relocatable_kernel */
    .byte 21                /* 0x235 min_alignment (2 MiB) */
    .word 1                 /* 0x236 xloadflags: XLF_KERNEL_64 */
    .long 4095              /* 0x238 cmdline_size */
    .long 0                 /* 0x23c hardware_subarch */
    .quad 0                 /* 0x240 hardware_subarch_data */
    .long 0                 /* 0x248 payload_offset */
    .long 0                 /* 0x24c payload_length */
    .quad 0                 /* 0x250 setup_data */
    .quad 0x6000000         /* 0x258 pref_address */
    .long _init_size        /* 0x260 init_size */
    .long 0                 /* 0x264 handover_offset */
    .long 0                 /* 0x268 kernel_info_offset */

    .org 0x400              /* ---- protected-mode part (0x6000000) ---- */
    .code32
startup_32:                 /* 32-bit entry is not supported */
    cli
1:  hlt
    jmp     1b
    .code64

    .org 0x600
    .globl entry64
entry64:                    /* 0x6000200 */
    xor     %r14d, %r14d
    jmp     .Lenter
    .globl warmboot_entry
warmboot_entry:
    mov     $1, %r14d
.Lenter:
    cli
    cld
    mov     %rsi, %r15                  /* boot_params (may be unaligned) */

    /* zero .bss (the loader leaves garbage there) */
    lea     __bss_start(%rip), %rdi
    lea     __bss_end(%rip), %rcx
    sub     %rdi, %rcx
    xor     %eax, %eax
    rep stosb
    lea     stack_top(%rip), %rsp

    lea     __data_start(%rip), %rsi
    lea     _pm_end(%rip), %rcx
    sub     %rsi, %rcx
    lea     __data_snapshot(%rip), %rdi
    rep movsb

    /* own GDT: 0x08 code64, 0x10 data, 0x18 TSS (filled in by C) */
    lea     gdt(%rip), %rax
    sub     $16, %rsp
    movw    $gdt_end - gdt - 1, (%rsp)
    mov     %rax, 2(%rsp)
    lgdt    (%rsp)
    add     $16, %rsp
    lea     1f(%rip), %rax
    pushq   $0x08
    push    %rax
    lretq
1:  mov     $0x10, %eax
    mov     %eax, %ds
    mov     %eax, %es
    mov     %eax, %ss
    mov     %eax, %fs
    mov     %eax, %gs

    /* x87/SSE for the EFI applications: CR0.EM=0 MP=1 TS=0, CR4.OSFXSR|OSXMMEXCPT */
    mov     %cr0, %rax
    and     $~((1 << 2) | (1 << 3)), %rax
    or      $(1 << 1), %rax
    mov     %rax, %cr0
    mov     %cr4, %rax
    or      $(3 << 9), %rax
    mov     %rax, %cr4
    fninit
    ldmxcsr mxcsr_default(%rip)     /* UEFI: all exceptions masked, round to nearest */
    /* XSAVE present: CR4.OSXSAVE, XCR0 = x87|SSE (|AVX if supported) */
    mov     $1, %eax
    xor     %ecx, %ecx
    cpuid
    bt      $26, %ecx
    jnc     2f
    mov     %ecx, %esi
    mov     %cr4, %rax
    or      $(1 << 18), %rax
    mov     %rax, %cr4
    mov     $3, %eax
    bt      $28, %esi
    jnc     3f
    or      $4, %eax
3:  xor     %edx, %edx
    xor     %ecx, %ecx
    xsetbv
2:
    mov     %r15, %rdi
    mov     %r14d, %esi
    call    stub_main
4:  cli
    hlt
    jmp     4b

    .text
/*
 * The page containing the CR3 switch is mapped at both addresses. No kernel
 * stack, GDT, or runtime virtual memory may be used after switching aliases.
 * Arguments: handoff in RSI (physical), new CR3 in RDI, physical PC in RDX.
 */
    .balign 256
    .globl warmboot_jump
warmboot_jump:
    cli
    cld
    mov     %cr4, %rax
    bt      $17, %rax
    jnc     1f
    mov     %cr3, %rcx
    and     $-4096, %rcx
    mov     %rcx, %cr3
1:  and     $~((1 << 7) | (1 << 17) | (1 << 20) | (1 << 21)), %rax
    mov     %rax, %cr4
    mov     %rdi, %cr3
    jmp     *%rdx
    .globl warmboot_physical
warmboot_physical:
    mov     %rsi, %rbx
    mov     0(%rbx), %rdi       /* .data destination */
    mov     8(%rbx), %rsi       /* pristine .data */
    mov     16(%rbx), %rcx
    rep movsb
    mov     24(%rbx), %rax      /* original PAT */
    mov     %rax, %rdx
    shr     $32, %rdx
    mov     $0x277, %ecx
    wbinvd
    wrmsr
    wbinvd
    xor     %eax, %eax
    mov     %rax, %cr8
    mov     32(%rbx), %rsi      /* boot parameters */
    mov     40(%rbx), %rax      /* stub entry */
    jmp     *%rax
    .globl warmboot_jump_end
warmboot_jump_end:

/*
 * Exception stubs: 16 bytes each, at isr_base + 16 * vector. Vectors that
 * push an error code: 8, 10-14, 17, 21, 29, 30 (mask 0x60227d00).
 */
    .balign 16
    .globl isr_base
isr_base:
    .set vec, 0
    .rept 32
    .balign 16
    .if ((0x60227d00 >> vec) & 1) == 0
    pushq   $0
    .endif
    pushq   $vec
    jmp     isr_common
    .set vec, vec + 1
    .endr

isr_common:
    push    %rax
    push    %rcx
    push    %rdx
    push    %rbx
    push    %rbp
    push    %rsi
    push    %rdi
    push    %r8
    push    %r9
    push    %r10
    push    %r11
    push    %r12
    push    %r13
    push    %r14
    push    %r15
    mov     %rsp, %rdi
    cld
    and     $-16, %rsp
    call    exc_handler
1:  cli
    hlt
    jmp     1b

/* Unexpected external interrupt (vectors 32-255): ignore it (no EOI, so the
 * source stays masked by its in-service bit). */
    .globl isr_spurious
isr_spurious:
    iretq

/*
 * int stub_setjmp(jmp_buf_t *jb) / void stub_longjmp(jmp_buf_t *jb, int v)
 * Saves the union of the SysV and Microsoft x64 callee-saved state, so that
 * BS->Exit() from an application restores everything its caller relies on.
 * Layout: rbx rbp r12 r13 r14 r15 rsp rip rdi rsi, pad, xmm6-15 @96,
 * mxcsr @256, x87 control word @260.
 */
    .globl stub_setjmp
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
    mov     %rdi, 64(%rdi)
    mov     %rsi, 72(%rdi)
    movaps  %xmm6, 96(%rdi)
    movaps  %xmm7, 112(%rdi)
    movaps  %xmm8, 128(%rdi)
    movaps  %xmm9, 144(%rdi)
    movaps  %xmm10, 160(%rdi)
    movaps  %xmm11, 176(%rdi)
    movaps  %xmm12, 192(%rdi)
    movaps  %xmm13, 208(%rdi)
    movaps  %xmm14, 224(%rdi)
    movaps  %xmm15, 240(%rdi)
    stmxcsr 256(%rdi)
    fnstcw  260(%rdi)
    xor     %eax, %eax
    ret

    .globl stub_longjmp
stub_longjmp:
    mov     %esi, %eax
    test    %eax, %eax
    jnz     1f
    inc     %eax
1:  movaps  96(%rdi), %xmm6
    movaps  112(%rdi), %xmm7
    movaps  128(%rdi), %xmm8
    movaps  144(%rdi), %xmm9
    movaps  160(%rdi), %xmm10
    movaps  176(%rdi), %xmm11
    movaps  192(%rdi), %xmm12
    movaps  208(%rdi), %xmm13
    movaps  224(%rdi), %xmm14
    movaps  240(%rdi), %xmm15
    ldmxcsr 256(%rdi)
    fldcw   260(%rdi)
    mov     0(%rdi), %rbx
    mov     8(%rdi), %rbp
    mov     16(%rdi), %r12
    mov     24(%rdi), %r13
    mov     32(%rdi), %r14
    mov     40(%rdi), %r15
    mov     72(%rdi), %rsi
    mov     48(%rdi), %rsp
    mov     56(%rdi), %rdx
    mov     64(%rdi), %rdi
    jmp     *%rdx

    .data
    .balign 16
    .globl gdt
gdt:
    .quad 0
    .quad 0x00af9a000000ffff    /* 0x08 code64 */
    .quad 0x00cf92000000ffff    /* 0x10 data */
    .quad 0, 0                  /* 0x18 TSS (16-byte system descriptor) */
gdt_end:

    .section .bss, "aw", @nobits
    .balign 4096
    .globl stack_bottom
stack_bottom:
    .skip 0x100000              /* 1 MiB: boot stack, also used by the EFI apps */
stack_top:

    .section .note.GNU-stack, "", @progbits

    .section .rodata
    .balign 4
mxcsr_default:
    .long   0x1F80
