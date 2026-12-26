/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ps4sim - shared constants for ps4sim.c / ps4sim.S
 *
 * Physical memory layout used at hand-off. It reproduces what
 * fail0verflow/ps4-kexec (linux_boot.c + linux_thunk.S) leaves behind on a
 * real PS4. Everything below 0x8000 is RAM in the PS4 e820 map
 * (0x0-0x8000 and 0x80000-0x9a000) and in QEMU's map (0x0-0x9fc00):
 *
 *   0x00000000-0x00000fff  zeroed (kexec memsets the "real-mode" page)
 *   0x00001000-0x00001fff  PML4   (entry 0 -> PDPT)
 *   0x00002000-0x00002fff  PDPT   (4 x 1 GiB identity pages, 0-4 GiB)
 *   0x00003000-0x000037ff  GDT    (256 descriptors, limit 0x7ff)
 *   0x00003800-0x00003878  64-bit hand-off thunk (kexec copies its
 *                          jmp_to_linux here; size 0x79)
 *   0x00003a70             stack top at the lretq (kexec: thunk end+0x200,
 *                          rounded down to 16); payload must not rely on it
 *   0x00003a79-0x00004a78  boot_params (zero page) - NOT page aligned,
 *                          exactly like kexec (thunk end + 0x200)
 *   0x00004a79-...         kernel command line (right after boot_params)
 *   0x06000000             bzImage protected-mode part (syssize*16 bytes),
 *                          entry = 0x06000200 with CS=0x10 (64-bit)
 *   0x10000000             initrd relocation target (only if the module
 *                          QEMU loaded overlaps the kernel's init_size area)
 *
 * GDT selectors: 0x08 flat code32 (used by ps4sim itself), 0x10 code64
 * (L=1, as kexec), 0x18 data (flat), 0x20 kexec's dummy "TSS" descriptor.
 */
#ifndef PS4SIM_H
#define PS4SIM_H

#define PS4SIM_KERNEL_DEST      0x06000000
#define PS4SIM_KERNEL_ENTRY     (PS4SIM_KERNEL_DEST + 0x200)
#define PS4SIM_PML4             0x00001000
#define PS4SIM_PDPT             0x00002000
#define PS4SIM_GDT              0x00003000
#define PS4SIM_GDT_LIMIT        0x7ff
#define PS4SIM_THUNK            0x00003800
#define PS4SIM_KEXEC_THUNK_SIZE 0x79
#define PS4SIM_BOOT_PARAMS      (PS4SIM_THUNK + PS4SIM_KEXEC_THUNK_SIZE + 0x200)
#define PS4SIM_STACK_TOP        (PS4SIM_BOOT_PARAMS & ~0xf)
#define PS4SIM_CMDLINE          (PS4SIM_BOOT_PARAMS + 0x1000)
#define PS4SIM_INITRD_RELOC     0x10000000

#define PS4SIM_SEL_CODE32       0x08
#define PS4SIM_SEL_CODE64       0x10
#define PS4SIM_SEL_DATA         0x18

#endif
