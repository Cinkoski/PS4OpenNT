/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * head.S - bzImage header + 64-bit entry for the PS4 HDMI smoke test.
 * Same layout as test/hello.S: ps4-kexec loads the pm part at 0x6000000
 * and jumps to 0x6000200 with %rsi = boot_params.
 * -DMAIN=fn picks the C entry (ps4/diag), -DBEACON=1/2/3 builds the tiny
 * timing beacons (halt / triple fault / triple fault after ~20 s).
 */
#ifndef MAIN
#define MAIN hdmi_main
#endif
#ifndef BEACON
#define BEACON 0
#endif
    .section .head, "ax"
    .code64
    .org 0x1f1
    .byte 1                 /* setup_sects */
    .word 0
    .long _syssize
    .word 0, 0, 0
    .word 0xAA55
    .byte 0xEB, 0x6a
    .ascii "HdrS"
    .word 0x020F
    .long 0
    .word 0, 0
    .byte 0                 /* type_of_loader */
    .byte 1                 /* loadflags: LOADED_HIGH */
    .word 0
    .long 0x6000000         /* code32_start */
    .long 0, 0, 0           /* ramdisk_image, ramdisk_size, bootsect_kludge */
    .word 0
    .byte 0, 0
    .long 0                 /* cmd_line_ptr */
    .long 0x7fffffff        /* initrd_addr_max */
    .long 0x200000          /* kernel_alignment */
    .byte 0, 0
    .word 1                 /* xloadflags: XLF_KERNEL_64 */
    .long 4095              /* cmdline_size */
    .long 0
    .quad 0
    .long 0, 0
    .quad 0
    .quad 0x6000000         /* pref_address */
    .long _init_size
    .long 0, 0

    .org 0x400
    .code32
startup_32:
    cli
1:  hlt
    jmp 1b
    .code64

    .org 0x600
    .globl startup_64
startup_64:                 /* 0x6000200 */
    cli
#if BEACON == 1             /* halt forever right at the entry */
1:  hlt
    jmp     1b
#elif BEACON == 2           /* triple fault right at the entry */
    lidt    null_idt(%rip)
    ud2
#elif BEACON == 3           /* spin ~20 s (TSC at 1.6 GHz), then triple fault */
    rdtsc
    shl     $32, %rdx
    or      %rax, %rdx
    mov     %rdx, %rbx
    movabs  $32000000000, %rcx
1:  pause
    rdtsc
    shl     $32, %rdx
    or      %rax, %rdx
    sub     %rbx, %rdx
    cmp     %rcx, %rdx
    jb      1b
    lidt    null_idt(%rip)
    ud2
#endif
#if BEACON
null_idt:
    .word   0
    .quad   0
#else
    cld
    mov     %rsi, %rbx
    lea     __bss_start(%rip), %rdi
    lea     _end(%rip), %rcx
    sub     %rdi, %rcx
    xor     %eax, %eax
    rep stosb
    lea     stack_top(%rip), %rsp
    mov     %rbx, %rdi
    call    MAIN
2:  cli
    hlt
    jmp     2b
#endif

    .bss
    .balign 16
    .space  32768
stack_top:
