/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ps4sim.S - multiboot-1 entry and long-mode hand-off for the PS4 kexec
 * simulator. ps4sim.c does all the parsing/copying in 32-bit protected
 * mode; this file switches to long mode the same way the PS4 ends up after
 * ps4-kexec's jmp_to_linux and enters the bzImage at 0x6000200.
 * See ps4sim.h for the memory layout.
 */
#include "ps4sim.h"

#define MB_HEADER_MAGIC 0x1BADB002
#define MB_HEADER_FLAGS 0x00000003      /* bit0: page-align modules, bit1: memory map */

#define CR0_PE  (1 << 0)
#define CR0_MP  (1 << 1)
#define CR0_EM  (1 << 2)
#define CR0_TS  (1 << 3)
#define CR0_ET  (1 << 4)
#define CR0_NE  (1 << 5)
#define CR0_WP  (1 << 16)
#define CR0_NW  (1 << 29)
#define CR0_CD  (1 << 30)
#define CR0_PG  (1 << 31)

#define CR4_PSE         (1 << 4)
#define CR4_PAE         (1 << 5)
#define CR4_OSFXSR      (1 << 9)
#define CR4_OSXMMEXCPT  (1 << 10)

#define MSR_EFER        0xC0000080
#define EFER_SCE        (1 << 0)
#define EFER_LME        (1 << 8)

    .section .multiboot, "a"
    .balign 4
mb_header:
    .long MB_HEADER_MAGIC
    .long MB_HEADER_FLAGS
    .long -(MB_HEADER_MAGIC + MB_HEADER_FLAGS)

    .text
    .code32
    .globl _start
_start:
    cli
    cld
    mov     $boot_stack_top, %esp
    xor     %ebp, %ebp
    push    $0
    popf
    push    %ebx                    /* multiboot info */
    push    %eax                    /* multiboot magic */
    call    ps4sim_main             /* builds everything below 0x8000, copies the kernel */
    add     $8, %esp

    /* Switch to the kexec-style GDT that ps4sim_main built at 0x3000. */
    lgdt    gdtr32
    ljmp    $PS4SIM_SEL_CODE32, $1f
1:  mov     $PS4SIM_SEL_DATA, %eax
    mov     %eax, %ds
    mov     %eax, %es
    mov     %eax, %fs
    mov     %eax, %gs
    mov     %eax, %ss

    /*
     * Control-register state of FreeBSD/Orbis after kexec's quiesce:
     * PAE+PSE, SSE enabled (OSFXSR/OSXMMEXCPT), PGE off, CR0.WP cleared,
     * EFER.SCE/LME and NXE (if the CPU has NX).
     */
    mov     $(CR4_PAE | CR4_PSE | CR4_OSFXSR | CR4_OSXMMEXCPT), %eax
    mov     %eax, %cr4
    mov     $PS4SIM_PML4, %eax
    mov     %eax, %cr3
    mov     $MSR_EFER, %ecx
    rdmsr
    or      $(EFER_SCE | EFER_LME), %eax
    or      ps4sim_efer_extra, %eax
    wrmsr
    mov     %cr0, %eax
    and     $~(CR0_EM | CR0_TS | CR0_WP | CR0_NW | CR0_CD), %eax
    or      $(CR0_PG | CR0_PE | CR0_MP | CR0_ET | CR0_NE), %eax
    mov     %eax, %cr0

    /* Values kexec's jmp_to_linux leaves in rdx/r12 (see thunk below). */
    mov     ps4sim_pm_offset, %edx
    mov     ps4sim_image_base, %ebx
    ljmp    $PS4SIM_SEL_CODE64, $PS4SIM_THUNK

2:  hlt
    jmp     2b

/*
 * 64-bit hand-off thunk. ps4sim_main copies it to 0x3800 (where kexec puts
 * jmp_to_linux) and we execute it from there. Position independent.
 * Register state at the lretq mirrors kexec: rax=0x18, rcx=0,
 * rdx=pm offset, rdi=0x6000000-8, r12=bzImage source, r13=boot_params,
 * r14=0x6000200, rsi=boot_params, rsp=0x3a70 at payload entry.
 * IF=0. The payload must not rely on any of this except rsi.
 */
    .code64
    .globl ps4sim_thunk_start, ps4sim_thunk_end
ps4sim_thunk_start:
    mov     $PS4SIM_SEL_DATA, %eax
    mov     %eax, %ds
    mov     %eax, %ss
    mov     %eax, %es
    mov     %eax, %fs
    mov     %eax, %gs

    mov     $0xff, %al              /* mask both 8259 PICs */
    out     %al, $0x21
    out     %al, $0xa1

    mov     %edx, %edx              /* zero-extend values from compat mode */
    mov     %ebx, %r12d
    mov     $PS4SIM_BOOT_PARAMS, %r13d
    mov     $PS4SIM_KERNEL_ENTRY, %r14d
    mov     $(PS4SIM_KERNEL_DEST - 8), %edi
    mov     $PS4SIM_BOOT_PARAMS, %esi
    mov     $PS4SIM_SEL_DATA, %eax
    xor     %ecx, %ecx
    xor     %ebx, %ebx
    xor     %ebp, %ebp
    xor     %r8d, %r8d
    xor     %r9d, %r9d
    xor     %r10d, %r10d
    xor     %r11d, %r11d
    xor     %r15d, %r15d

    mov     $PS4SIM_STACK_TOP, %esp
    pushq   $PS4SIM_SEL_CODE64
    pushq   $PS4SIM_KERNEL_ENTRY
    lretq
ps4sim_thunk_end:
    .code32

    .data
    .balign 8
    .word   0
gdtr32:
    .word   PS4SIM_GDT_LIMIT
    .long   PS4SIM_GDT

    .bss
    .balign 16
boot_stack:
    .skip   0x4000
boot_stack_top:
