/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ps4sim.ld - ELF32 multiboot-1 kernel loaded at 1 MiB by QEMU -kernel */
OUTPUT_FORMAT("elf32-i386")
OUTPUT_ARCH(i386)
ENTRY(_start)

PHDRS
{
    image PT_LOAD FLAGS(7);
}

SECTIONS
{
    . = 0x100000;
    __image_start = .;

    /* The multiboot header must lie in the first 8 KiB of the file. */
    .text : {
        KEEP(*(.multiboot))
        *(.text .text.*)
    } :image

    .rodata : { *(.rodata .rodata.*) } :image
    .data : { *(.data .data.*) } :image
    .bss : {
        *(.bss .bss.*)
        *(COMMON)
    } :image

    . = ALIGN(4096);
    __image_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.note .note.*)
        *(.eh_frame .eh_frame_hdr)
    }
}
