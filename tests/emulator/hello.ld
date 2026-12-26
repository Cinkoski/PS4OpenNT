/* SPDX-License-Identifier: GPL-3.0-or-later */
/* hello.ld - flat "bzImage": header at file offset 0, pm part at 0x6000000 */
OUTPUT_FORMAT("elf64-x86-64")
ENTRY(startup_64)

SECTIONS
{
    . = 0x6000000 - 0x400;
    .head : { KEEP(*(.head)) }
    _pm_end = .;

    .bss (NOLOAD) : ALIGN(16) {
        *(.bss .bss.*)
        *(COMMON)
    }
    . = ALIGN(4096);
    _end = .;

    _syssize = (_pm_end - 0x6000000 + 15) / 16;
    _init_size = _end - 0x6000000;

    /DISCARD/ : {
        *(.text .text.*) *(.data .data.*) *(.rodata .rodata.*)
        *(.comment) *(.note .note.*) *(.eh_frame .eh_frame_hdr)
    }
}
