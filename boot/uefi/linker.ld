/* SPDX-License-Identifier: GPL-3.0-or-later */
/* linker.ld - flat "bzImage": setup header at file offset 0, pm part at 0x6000000 */
OUTPUT_FORMAT("elf64-x86-64")
ENTRY(entry64)

SECTIONS
{
    . = 0x6000000 - 0x400;
    .head : { KEEP(*(.head)) }
    .text : { *(.text .text.*) }
    .rodata : ALIGN(16) { *(.rodata .rodata.*) }
    .data : ALIGN(16) {
        __data_start = .;
        *(.data .data.*) *(.data.rel.ro .data.rel.ro.*)
        . = ALIGN(16);              /* file size == syssize * 16 */
    }
    _pm_end = .;

    . = ALIGN(4096);
    __bss_start = .;
    .bss (NOLOAD) : {
        *(.bss .bss.*) *(COMMON)
        . = ALIGN(16);
        __data_snapshot = .;
        . += SIZEOF(.data);
    }
    . = ALIGN(4096);
    __bss_end = .;
    _end = .;

    _syssize = (_pm_end - 0x6000000 + 15) / 16;
    _init_size = _end - 0x6000000;
    ASSERT((warmboot_jump >> 12) == ((warmboot_jump_end - 1) >> 12),
           "warm reboot trampoline crosses a page boundary")

    /DISCARD/ : {
        *(.comment) *(.note .note.*) *(.eh_frame .eh_frame_hdr)
    }
}
