/* SPDX-License-Identifier: GPL-3.0-or-later */
OUTPUT_FORMAT("elf64-x86-64")
ENTRY(startup_64)

SECTIONS
{
    . = 0x6000000 - 0x400;
    .head : {
        KEEP(*(.head))
        *(.text .text.*)
        *(.rodata .rodata.*)
        *(.data .data.*)
        . = ALIGN(16);
    }
    _pm_end = .;

    .bss (NOLOAD) : ALIGN(4096) {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
    }
    . = ALIGN(4096);
    _end = .;

    _syssize = (_pm_end - 0x6000000 + 15) / 16;
    _init_size = _end - 0x6000000;

    /DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame .eh_frame_hdr) }
}
