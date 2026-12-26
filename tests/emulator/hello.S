/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * hello.S - minimal "bzImage" used only to validate ps4sim.
 *
 * Same header layout as the PS4 UEFI stub: setup header at file offset 0
 * (linked at 0x6000000-0x400), protected-mode part at file offset 0x400
 * linked at 0x6000000, 64-bit entry at 0x6000200 (where ps4-kexec jumps).
 * It dumps the hand-off state to COM1 and halts.
 */

#define COM1 0x3f8

    .section .head, "ax"
    .code64
hdr_base:
    .org 0x1f1
    .byte 1                 /* 0x1f1 setup_sects */
    .word 0                 /* 0x1f2 root_flags */
    .long _syssize          /* 0x1f4 syssize (16-byte units) */
    .word 0                 /* 0x1f8 ram_size */
    .word 0                 /* 0x1fa vid_mode */
    .word 0                 /* 0x1fc root_dev */
    .word 0xAA55            /* 0x1fe boot_flag */
    .byte 0xEB, 0x6a        /* 0x200 jump (end of header = 0x202 + 0x6a) */
    .ascii "HdrS"           /* 0x202 header */
    .word 0x020F            /* 0x206 version */
    .long 0                 /* 0x208 realmode_swtch */
    .word 0                 /* 0x20c start_sys_seg */
    .word 0                 /* 0x20e kernel_version */
    .byte 0                 /* 0x210 type_of_loader */
    .byte 1                 /* 0x211 loadflags: LOADED_HIGH */
    .word 0                 /* 0x212 setup_move_size */
    .long 0x6000000         /* 0x214 code32_start */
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
    .byte 0                 /* 0x235 min_alignment */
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

    .org 0x400
/* ---- protected-mode part, 0x6000000 ---- */
pm_start:
    .code32
startup_32:                 /* placeholder: never used by kexec */
    cli
1:  hlt
    jmp 1b
    .code64

    .org 0x600
    .globl startup_64
startup_64:                 /* 0x6000200 */
    cli
    cld
    mov     %rsi, %r15                  /* boot_params */
    mov     %rsp, %r14                  /* entry rsp (not used as stack) */
    lea     stack_top(%rip), %rsp

    lea     s_hello(%rip), %rdi
    call    puts
    lea     s_rsi(%rip), %rdi
    mov     %r15, %rax
    call    putkv
    lea     s_rsp(%rip), %rdi
    mov     %r14, %rax
    call    putkv
    lea     s_cs(%rip), %rdi
    xor     %eax, %eax
    mov     %cs, %ax
    call    putkv
    lea     s_ds(%rip), %rdi
    xor     %eax, %eax
    mov     %ds, %ax
    call    putkv
    lea     s_ss(%rip), %rdi
    xor     %eax, %eax
    mov     %ss, %ax
    call    putkv
    lea     s_rflags(%rip), %rdi
    pushfq
    pop     %rax
    call    putkv
    lea     s_cr0(%rip), %rdi
    mov     %cr0, %rax
    call    putkv
    lea     s_cr3(%rip), %rdi
    mov     %cr3, %rax
    call    putkv
    lea     s_cr4(%rip), %rdi
    mov     %cr4, %rax
    call    putkv
    lea     s_efer(%rip), %rdi
    mov     $0xC0000080, %ecx
    rdmsr
    shl     $32, %rdx
    or      %rdx, %rax
    call    putkv
    lea     s_gdt(%rip), %rdi
    sgdt    gdtr_buf(%rip)
    mov     gdtr_buf+2(%rip), %rax
    call    puthexkey
    lea     s_limit(%rip), %rdi
    movzwq  gdtr_buf(%rip), %rax
    call    putkv

    /* boot_params fields */
    lea     s_cmdline_ptr(%rip), %rdi
    mov     0x228(%r15), %eax
    mov     0xc8(%r15), %edx
    shl     $32, %rdx
    or      %rdx, %rax
    mov     %rax, %rbx
    call    putkv
    lea     s_cmdline(%rip), %rdi
    call    puts
    mov     %rbx, %rdi
    test    %rdi, %rdi
    jz      1f
    call    puts
1:  lea     s_close(%rip), %rdi
    call    puts

    lea     s_rd_image(%rip), %rdi
    mov     0x218(%r15), %eax
    mov     0xc0(%r15), %edx
    shl     $32, %rdx
    or      %rdx, %rax
    mov     %rax, %rbx
    call    putkv
    lea     s_rd_size(%rip), %rdi
    mov     0x21c(%r15), %eax
    mov     0xc4(%r15), %edx
    shl     $32, %rdx
    or      %rdx, %rax
    mov     %rax, %r12
    call    putkv
    lea     s_subarch(%rip), %rdi
    mov     0x23c(%r15), %eax
    call    putkv
    lea     s_loader(%rip), %rdi
    movzbl  0x210(%r15), %eax
    call    putkv
    lea     s_cmdline_size(%rip), %rdi
    mov     0x238(%r15), %eax
    call    putkv
    lea     s_init_size(%rip), %rdi
    mov     0x260(%r15), %eax
    call    putkv

    /* e820 */
    lea     s_e820(%rip), %rdi
    movzbl  0x1e8(%r15), %eax
    mov     %rax, %r13
    call    putkv
    lea     0x2d0(%r15), %rbp
2:  test    %r13, %r13
    jz      3f
    lea     s_e820_ent(%rip), %rdi
    mov     0(%rbp), %rax
    call    puthexkey
    lea     s_e820_size(%rip), %rdi
    mov     8(%rbp), %rax
    call    puthexkey
    lea     s_e820_type(%rip), %rdi
    mov     16(%rbp), %eax
    call    putkv
    add     $20, %rbp
    dec     %r13
    jmp     2b
3:

    /* first 8 bytes of the ramdisk, as text and hex */
    lea     s_rd_bytes(%rip), %rdi
    call    puts
    test    %r12, %r12
    jz      5f
    xor     %ecx, %ecx
4:  cmp     $8, %rcx
    je      5f
    cmp     %r12, %rcx
    je      5f
    movzbl  (%rbx,%rcx), %eax
    cmp     $0x20, %al
    jb      6f
    cmp     $0x7e, %al
    jbe     7f
6:  mov     $'.', %al
7:  push    %rcx
    call    putc
    pop     %rcx
    inc     %rcx
    jmp     4b
5:  lea     s_close_hex(%rip), %rdi
    call    puts
    test    %r12, %r12
    jz      8f
    mov     (%rbx), %rax
    bswap   %rax
    call    puthex64
8:  lea     s_nl(%rip), %rdi
    call    puts

    lea     s_done(%rip), %rdi
    call    puts
9:  cli
    hlt
    jmp     9b

/* putc(al) */
putc:
    push    %rdx
    push    %rax
    mov     $COM1 + 5, %dx
1:  in      %dx, %al
    test    $0x20, %al
    jz      1b
    pop     %rax
    mov     $COM1, %dx
    out     %al, %dx
    pop     %rdx
    ret

/* puts(rdi) */
puts:
    push    %rdi
    push    %rax
1:  movzbl  (%rdi), %eax
    test    %al, %al
    jz      2f
    cmp     $'\n', %al
    jne     3f
    mov     $'\r', %al
    call    putc
    mov     $'\n', %al
3:  call    putc
    inc     %rdi
    jmp     1b
2:  pop     %rax
    pop     %rdi
    ret

/* puthex64(rax) */
puthex64:
    push    %rcx
    push    %rdx
    push    %rax
    mov     %rax, %rdx
    mov     $16, %ecx
1:  rol     $4, %rdx
    mov     %edx, %eax
    and     $0xf, %eax
    cmp     $10, %al
    jb      2f
    add     $('a' - '0' - 10), %al
2:  add     $'0', %al
    call    putc
    dec     %ecx
    jnz     1b
    pop     %rax
    pop     %rdx
    pop     %rcx
    ret

/* puthexkey(rdi = "key=", rax = value): no newline */
puthexkey:
    call    puts
    call    puthex64
    ret

/* putkv(rdi = "key=", rax = value): "key=<hex64>\n" */
putkv:
    call    puts
    call    puthex64
    push    %rdi
    lea     s_nl(%rip), %rdi
    call    puts
    pop     %rdi
    ret

s_hello:        .asciz "HELLO64\n"
s_rsi:          .asciz "hello: rsi="
s_rsp:          .asciz "hello: entry_rsp="
s_cs:           .asciz "hello: cs="
s_ds:           .asciz "hello: ds="
s_ss:           .asciz "hello: ss="
s_rflags:       .asciz "hello: rflags="
s_cr0:          .asciz "hello: cr0="
s_cr3:          .asciz "hello: cr3="
s_cr4:          .asciz "hello: cr4="
s_efer:         .asciz "hello: efer="
s_gdt:          .asciz "hello: gdt="
s_limit:        .asciz " limit="
s_cmdline_ptr:  .asciz "hello: cmd_line_ptr="
s_cmdline:      .asciz "hello: cmdline=["
s_close:        .asciz "]\n"
s_rd_image:     .asciz "hello: ramdisk_image="
s_rd_size:      .asciz "hello: ramdisk_size="
s_subarch:      .asciz "hello: hardware_subarch="
s_loader:       .asciz "hello: type_of_loader="
s_cmdline_size: .asciz "hello: cmdline_size="
s_init_size:    .asciz "hello: init_size="
s_e820:         .asciz "hello: e820_entries="
s_e820_ent:     .asciz "hello:   e820 addr="
s_e820_size:    .asciz " size="
s_e820_type:    .asciz " type="
s_rd_bytes:     .asciz "hello: ramdisk[0..8]=["
s_close_hex:    .asciz "] hex="
s_nl:           .asciz "\n"
s_done:         .asciz "HELLO64 done, halting\n"

    .balign 16
pm_end:

    .section .bss, "aw", @nobits
    .balign 16
gdtr_buf:
    .skip 16
stack:
    .skip 0x2000
stack_top:
