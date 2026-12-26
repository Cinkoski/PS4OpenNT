/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ps4sim.c - emulate the fail0verflow ps4-kexec Linux hand-off under QEMU.
 *
 * Booted by QEMU as a multiboot-1 kernel (32-bit protected mode, paging
 * off). Module 1 is a bzImage, optional module 2 the initramfs, the
 * multiboot command line becomes the Linux command line. We prepare memory
 * exactly like linux_boot.c/linux_thunk.S and return to ps4sim.S, which
 * enables long mode and jumps to 0x6000200 with rsi = boot_params.
 * Memory layout: see ps4sim.h.
 */
#include "ps4sim.h"

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef __builtin_va_list va_list;
#define va_start __builtin_va_start
#define va_arg __builtin_va_arg
#define va_end __builtin_va_end

#define MB_BOOTLOADER_MAGIC 0x2BADB002
#define MBI_FLAG_MEM     (1u << 0)
#define MBI_FLAG_CMDLINE (1u << 2)
#define MBI_FLAG_MODS    (1u << 3)
#define MBI_FLAG_MMAP    (1u << 6)

/* struct boot_params / setup_header offsets (Documentation/arch/x86/zero-page.rst) */
#define BP_EXT_RAMDISK_IMAGE  0x0c0
#define BP_EXT_RAMDISK_SIZE   0x0c4
#define BP_EXT_CMD_LINE_PTR   0x0c8
#define BP_E820_ENTRIES       0x1e8
#define BP_SETUP_SECTS        0x1f1
#define BP_SYSSIZE            0x1f4
#define BP_BOOT_FLAG          0x1fe
#define BP_JUMP               0x200
#define BP_HEADER             0x202
#define BP_VERSION            0x206
#define BP_TYPE_OF_LOADER     0x210
#define BP_LOADFLAGS          0x211
#define BP_RAMDISK_IMAGE      0x218
#define BP_RAMDISK_SIZE       0x21c
#define BP_CMD_LINE_PTR       0x228
#define BP_XLOADFLAGS         0x236
#define BP_CMDLINE_SIZE       0x238
#define BP_HARDWARE_SUBARCH   0x23c
#define BP_PREF_ADDRESS       0x258
#define BP_INIT_SIZE          0x260
#define BP_E820_TABLE         0x2d0
#define BP_SIZE               0x1000
#define E820_MAX              128

#define X86_SUBARCH_PS4       5
#define LOADER_TYPE_KEXEC     0xd0

/* kexec page-table flags: PG_V | PG_RW | PG_U (+ PG_PS for 1 GiB pages) */
#define PTE_P   0x001
#define PTE_RW  0x002
#define PTE_U   0x004
#define PTE_PS  0x080

#define COM1 0x3f8

/* Read by ps4sim.S */
u32 ps4sim_efer_extra;
u32 ps4sim_pm_offset;
u32 ps4sim_image_base;

extern char ps4sim_thunk_start[], ps4sim_thunk_end[];
extern char __image_start[], __image_end[];

struct e820_entry {
    u64 addr;
    u64 size;
    u32 type;
};

static struct e820_entry e820[E820_MAX];
static u32 e820_count;
static char cmdline[4096];

/* ---------------------------------------------------------------- I/O */

static inline void outb(u16 port, u8 v)
{
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline u8 inb(u16 port)
{
    u8 v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static void serial_init(void)
{
    outb(COM1 + 1, 0x00);       /* IER: no interrupts */
    outb(COM1 + 3, 0x80);       /* DLAB */
    outb(COM1 + 0, 0x01);       /* 115200 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);       /* 8N1 */
    outb(COM1 + 2, 0xc7);       /* FIFO on, cleared */
    outb(COM1 + 4, 0x0b);       /* DTR | RTS | OUT2 */
}

static void ser_putc(char c)
{
    u32 spin = 100000;
    while (!(inb(COM1 + 5) & 0x20) && --spin)
        ;
    outb(COM1, (u8)c);
}

static void ser_puts(const char *s)
{
    while (*s) {
        if (*s == '\n')
            ser_putc('\r');
        ser_putc(*s++);
    }
}

static void puthex(u64 v, int digits)
{
    static const char hex[] = "0123456789abcdef";
    for (int i = digits - 1; i >= 0; i--)
        ser_putc(hex[(u32)(v >> (i * 4)) & 0xf]);
}

static void putdec(u32 v)
{
    char buf[12];
    int i = 0;
    do {
        buf[i++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    while (i)
        ser_putc(buf[--i]);
}

/*
 * Tiny printf: %s, %c, %u (u32 decimal), %x (u32 as 0x%08x),
 * %X (u64 as 0x%016llx).
 */
static void kprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            if (*fmt == '\n')
                ser_putc('\r');
            ser_putc(*fmt);
            continue;
        }
        switch (*++fmt) {
        case 's': ser_puts(va_arg(ap, const char *)); break;
        case 'c': ser_putc((char)va_arg(ap, int)); break;
        case 'u': putdec(va_arg(ap, u32)); break;
        case 'x': ser_puts("0x"); puthex(va_arg(ap, u32), 8); break;
        case 'X': ser_puts("0x"); puthex(va_arg(ap, u64), 16); break;
        case '%': ser_putc('%'); break;
        case 0: va_end(ap); return;
        default: ser_putc('%'); ser_putc(*fmt); break;
        }
    }
    va_end(ap);
}

static __attribute__((noreturn)) void fatal(const char *msg)
{
    kprintf("ps4sim: FATAL: %s\nps4sim: halted\n", msg);
    for (;;)
        __asm__ volatile("cli; hlt");
}

/* ------------------------------------------------------------- memory */

/* Physical addresses are plain u32s; accessors keep the compiler away from
 * null-pointer and alignment assumptions (boot_params is unaligned). */
static inline u8 rd8(u32 a) { return *(volatile u8 *)a; }
static inline u16 rd16(u32 a) { return (u16)(rd8(a) | rd8(a + 1) << 8); }
static inline u32 rd32(u32 a) { return rd16(a) | (u32)rd16(a + 2) << 16; }
static inline u64 rd64(u32 a) { return rd32(a) | (u64)rd32(a + 4) << 32; }
static inline void wr8(u32 a, u8 v) { *(volatile u8 *)a = v; }
static inline void wr16(u32 a, u16 v) { wr8(a, (u8)v); wr8(a + 1, (u8)(v >> 8)); }
static inline void wr32(u32 a, u32 v) { wr16(a, (u16)v); wr16(a + 2, (u16)(v >> 16)); }
static inline void wr64(u32 a, u64 v) { wr32(a, (u32)v); wr32(a + 4, (u32)(v >> 32)); }

static void mem_set(u32 dst, u8 v, u32 n)
{
    __asm__ volatile("rep stosb" : "+D"(dst), "+c"(n) : "a"(v) : "memory");
}

static void mem_move(u32 dst, u32 src, u32 n)
{
    if (!n || dst == src)
        return;
    if (dst < src || dst >= src + n) {
        __asm__ volatile("rep movsb" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
    } else {
        dst += n - 1;
        src += n - 1;
        __asm__ volatile("std; rep movsb; cld" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
    }
}

/* In case the compiler emits library calls. */
void *memset(void *d, int c, __SIZE_TYPE__ n) { mem_set((u32)d, (u8)c, n); return d; }
void *memcpy(void *d, const void *s, __SIZE_TYPE__ n) { mem_move((u32)d, (u32)s, n); return d; }
void *memmove(void *d, const void *s, __SIZE_TYPE__ n) { mem_move((u32)d, (u32)s, n); return d; }

static u32 strlen_phys(u32 a)
{
    u32 n = 0;
    while (rd8(a + n))
        n++;
    return n;
}

static int overlaps(u64 a, u64 alen, u64 b, u64 blen)
{
    return alen && blen && a < b + blen && b < a + alen;
}

static int is_ram(u64 a, u64 len)
{
    for (u32 i = 0; i < e820_count; i++)
        if (e820[i].type == 1 && a >= e820[i].addr &&
            a + len <= e820[i].addr + e820[i].size)
            return 1;
    return 0;
}

static u32 align_up(u32 v, u32 a) { return (v + a - 1) & ~(a - 1); }

static void cpuid(u32 leaf, u32 *a, u32 *b, u32 *c, u32 *d)
{
    __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

/* --------------------------------------------------------- multiboot */

static void read_mmap(u32 mbi, u32 flags)
{
    if (flags & MBI_FLAG_MMAP) {
        u32 p = rd32(mbi + 48), end = p + rd32(mbi + 44);
        while (p < end && e820_count < E820_MAX) {
            u32 size = rd32(p);
            e820[e820_count].addr = rd64(p + 4);
            e820[e820_count].size = rd64(p + 12);
            e820[e820_count].type = rd32(p + 20);
            e820_count++;
            p += size + 4;
        }
    } else if (flags & MBI_FLAG_MEM) {
        e820[0].addr = 0;
        e820[0].size = (u64)rd32(mbi + 4) << 10;
        e820[0].type = 1;
        e820[1].addr = 0x100000;
        e820[1].size = (u64)rd32(mbi + 8) << 10;
        e820[1].type = 1;
        e820_count = 2;
    } else {
        fatal("multiboot info has no memory map");
    }
    for (u32 i = 0; i < e820_count; i++)
        kprintf("ps4sim: e820[%u] %X-%X type %u\n", i, e820[i].addr,
                e820[i].addr + e820[i].size - 1, e820[i].type);
}

/*
 * QEMU passes "<kernel path> <-append string>" as the multiboot command
 * line; drop the kernel path (everything up to "*.elf " or the first blank).
 */
static void read_cmdline(u32 mbi, u32 flags)
{
    cmdline[0] = 0;
    if (!(flags & MBI_FLAG_CMDLINE) || !rd32(mbi + 16))
        return;
    u32 s = rd32(mbi + 16), len = strlen_phys(s), start = len;
    for (u32 i = 0; i + 4 <= len; i++) {
        if (rd8(s + i) == '.' && (rd8(s + i + 1) | 0x20) == 'e' &&
            (rd8(s + i + 2) | 0x20) == 'l' && (rd8(s + i + 3) | 0x20) == 'f' &&
            (i + 4 == len || rd8(s + i + 4) == ' ')) {
            start = i + 4;
            break;
        }
    }
    if (start == len) {
        for (start = 0; start < len && rd8(s + start) != ' '; start++)
            ;
    }
    while (start < len && rd8(s + start) == ' ')
        start++;
    u32 n = 0;
    while (start + n < len && n < sizeof(cmdline) - 1) {
        cmdline[n] = (char)rd8(s + start + n);
        n++;
    }
    while (n && cmdline[n - 1] == ' ')
        n--;
    cmdline[n] = 0;
}

/*
 * Module 2: a bootargs.txt as the Linux loaders read it. Its first line is the
 * command line (it replaces -append). The rest (bundle/mkscatter pages) stays
 * in Orbis RAM at random physical addresses: here the pages go in reverse order
 * with a page gap to SCATTER_DEST, plus a corrupted copy of the first one, and
 * the module itself is wiped.
 */
#define SCATTER_DEST 0x40000000u
static void bootargs(u32 a, u32 end, u32 mods, u32 mods_count)
{
    u32 n = 0, pages = end - a > 4096 ? (end - a - 4096) / 4096 : 0, dest_end = SCATTER_DEST + (pages + 1) * 8192;

    while (a + n < end && n < sizeof(cmdline) - 1 && rd8(a + n) && rd8(a + n) != '\n') {
        cmdline[n] = (char)rd8(a + n);
        n++;
    }
    cmdline[n] = 0;
    kprintf("ps4sim: bootargs.txt: cmdline \"%s\", %u data pages -> %x-%x\n", cmdline, pages, SCATTER_DEST, dest_end);
    if (!is_ram(SCATTER_DEST, dest_end - SCATTER_DEST))
        fatal("bootargs.txt: the scatter area is not RAM (use -m 4G)");
    for (u32 i = 0; i < mods_count; i++)
        if (overlaps(rd32(mods + i * 16), rd32(mods + i * 16 + 4) - rd32(mods + i * 16), SCATTER_DEST,
                     dest_end - SCATTER_DEST))
            fatal("bootargs.txt: a module overlaps the scatter area");
    for (u32 i = 0; i < pages; i++)
        mem_move(SCATTER_DEST + (pages - 1 - i) * 8192, a + 4096 + i * 4096, 4096);
    if (pages) {
        mem_move(SCATTER_DEST + pages * 8192, a + 4096, 4096);
        wr8(SCATTER_DEST + pages * 8192 + 100, rd8(SCATTER_DEST + pages * 8192 + 100) ^ 0x55);
    }
    mem_set(a, 0, end - a);
}

/* --------------------------------------------------------------- main */

void ps4sim_main(u32 magic, u32 mbi)
{
    serial_init();
    kprintf("\nps4sim: PS4 ps4-kexec hand-off simulator\n");
    if (magic != MB_BOOTLOADER_MAGIC)
        fatal("not started by a multiboot-1 loader");

    u32 flags = rd32(mbi);
    kprintf("ps4sim: multiboot info %x flags %x, ps4sim image %x-%x\n", mbi, flags,
            (u32)__image_start, (u32)__image_end);

    u32 a, b, c, d, nx = 0;
    cpuid(0x80000000, &a, &b, &c, &d);
    if (a < 0x80000001)
        fatal("no extended CPUID leaves");
    cpuid(0x80000001, &a, &b, &c, &d);
    if (!(d & (1u << 29)))
        fatal("CPU has no long mode");
    if (!(d & (1u << 26)))
        fatal("CPU has no 1 GiB pages (pdpe1gb); use -cpu max");
    nx = (d >> 20) & 1;
    ps4sim_efer_extra = nx ? (1u << 11) : 0;

    read_mmap(mbi, flags);
    read_cmdline(mbi, flags);
    kprintf("ps4sim: cmdline \"%s\"\n", cmdline);

    /* ----- modules */
    if (!(flags & MBI_FLAG_MODS) || rd32(mbi + 20) == 0)
        fatal("no modules; use -initrd \"bzImage[,initramfs]\"");
    u32 mods_count = rd32(mbi + 20), mods = rd32(mbi + 24);
    for (u32 i = 0; i < mods_count; i++) {
        u32 m = mods + i * 16;
        kprintf("ps4sim: module %u: %x-%x size %x %s\n", i, rd32(m), rd32(m + 4),
                rd32(m + 4) - rd32(m), rd32(m + 8) ? (const char *)rd32(m + 8) : "");
    }
    if (mods_count > 3)
        kprintf("ps4sim: WARNING: only modules 0 (bzImage), 1 (initramfs) and 2 (bootargs.txt) are used\n");
    if (mods_count > 2)
        bootargs(rd32(mods + 32), rd32(mods + 36), mods, mods_count);

    u32 img = rd32(mods), img_size = rd32(mods + 4) - img;
    u32 rd_addr = 0, rd_size = 0;
    if (mods_count > 1) {
        rd_addr = rd32(mods + 16);
        rd_size = rd32(mods + 20) - rd_addr;
    }

    /* ----- validate bzImage */
    if (img_size < 0x270)
        fatal("bzImage module too small");
    if (rd32(img + BP_HEADER) != 0x53726448)
        fatal("bzImage has no \"HdrS\" signature at 0x202");
    u16 version = rd16(img + BP_VERSION);
    u32 setup_sects = rd8(img + BP_SETUP_SECTS);
    if (!setup_sects)
        setup_sects = 4;
    u32 syssize = rd32(img + BP_SYSSIZE);
    u32 pm_offset = (setup_sects + 1) * 512;
    u32 copy_len = syssize * 16;
    u32 init_size = version >= 0x20a ? rd32(img + BP_INIT_SIZE) : copy_len;
    u32 span = init_size > copy_len ? init_size : copy_len;
    u32 cmdline_size = version >= 0x206 ? rd32(img + BP_CMDLINE_SIZE) : 255;
    u16 xloadflags = version >= 0x20c ? rd16(img + BP_XLOADFLAGS) : 0;
    u32 hdr_end = BP_HEADER + rd8(img + BP_JUMP + 1);

    kprintf("ps4sim: bzImage protocol %u.%u setup_sects %u syssize %x (%x bytes) pm_offset %x\n",
            (u32)(version >> 8), (u32)(version & 0xff), setup_sects, syssize, copy_len, pm_offset);
    kprintf("ps4sim: bzImage init_size %x loadflags %x xloadflags %x cmdline_size %u",
            init_size, (u32)rd8(img + BP_LOADFLAGS), (u32)xloadflags, cmdline_size);
    if (version >= 0x20a)
        kprintf(" pref_address %X", rd64(img + BP_PREF_ADDRESS));
    kprintf("\n");
    if (rd16(img + BP_BOOT_FLAG) != 0xaa55)
        kprintf("ps4sim: WARNING: boot_flag at 0x1fe is not 0xaa55\n");
    if (rd8(img + BP_JUMP) != 0xeb)
        kprintf("ps4sim: WARNING: no short jmp (0xeb) at 0x200\n");
    if (!(xloadflags & 1))
        kprintf("ps4sim: WARNING: XLF_KERNEL_64 not set; kexec enters at +0x200 in 64-bit mode anyway\n");
    if (pm_offset + copy_len > img_size)
        kprintf("ps4sim: WARNING: pm_offset+syssize*16 (%x) exceeds module size (%x); kexec copies it anyway\n",
                pm_offset + copy_len, img_size);
    if (!is_ram(PS4SIM_KERNEL_DEST, span))
        kprintf("ps4sim: WARNING: kernel area %x+%x is not RAM in the memory map\n",
                PS4SIM_KERNEL_DEST, span);
    if (overlaps(PS4SIM_KERNEL_DEST, span, (u32)__image_start, (u32)__image_end - (u32)__image_start))
        fatal("kernel area overlaps ps4sim itself");

    /* ----- keep the initramfs out of the kernel's init_size area */
    if (rd_size && overlaps(rd_addr, rd_size, PS4SIM_KERNEL_DEST, span)) {
        u32 t = PS4SIM_INITRD_RELOC;
        if (overlaps(t, rd_size, PS4SIM_KERNEL_DEST, span))
            t = align_up(PS4SIM_KERNEL_DEST + span, 0x100000);
        if (overlaps(t, rd_size, img, img_size))
            t = align_up(img + img_size, 0x100000);
        if (overlaps(t, rd_size, PS4SIM_KERNEL_DEST, span))
            t = align_up(PS4SIM_KERNEL_DEST + span, 0x100000);
        kprintf("ps4sim: initramfs %x+%x overlaps kernel area, moving it to %x\n", rd_addr, rd_size, t);
        mem_move(t, rd_addr, rd_size);
        rd_addr = t;
    }
    if (rd_size && !is_ram(rd_addr, rd_size))
        kprintf("ps4sim: WARNING: initramfs %x+%x is not RAM in the memory map\n", rd_addr, rd_size);

    /*
     * ----- boot_params (kexec: memset 0, copy setup header
     * [0x1f1, 0x202 + jump[1]), e820, then the loader fields).
     * The header is copied before the kernel copy may clobber the module.
     */
    const u32 bp = PS4SIM_BOOT_PARAMS;
    mem_set(bp, 0, BP_SIZE);
    mem_move(bp + BP_SETUP_SECTS, img + BP_SETUP_SECTS, hdr_end - BP_SETUP_SECTS);

    for (u32 i = 0; i < e820_count; i++) {
        u32 e = bp + BP_E820_TABLE + i * 20;
        wr64(e, e820[i].addr);
        wr64(e + 8, e820[i].size);
        wr32(e + 16, e820[i].type);
    }
    wr8(bp + BP_E820_ENTRIES, (u8)e820_count);

    wr32(bp + BP_CMD_LINE_PTR, PS4SIM_CMDLINE);
    wr32(bp + BP_RAMDISK_IMAGE, rd_addr);
    wr32(bp + BP_RAMDISK_SIZE, rd_size);
    wr32(bp + BP_EXT_RAMDISK_IMAGE, 0);
    wr32(bp + BP_EXT_RAMDISK_SIZE, 0);
    wr32(bp + BP_HARDWARE_SUBARCH, X86_SUBARCH_PS4);
    wr8(bp + BP_TYPE_OF_LOADER, LOADER_TYPE_KEXEC);

    /* kexec: strlcpy(cmd_line, src, hdr.cmdline_size) */
    u32 limit = cmdline_size ? cmdline_size : 1;
    if (limit > sizeof(cmdline))
        limit = sizeof(cmdline);
    u32 n = 0;
    while (cmdline[n] && n < limit - 1) {
        wr8(PS4SIM_CMDLINE + n, (u8)cmdline[n]);
        n++;
    }
    wr8(PS4SIM_CMDLINE + n, 0);
    if (cmdline[n])
        kprintf("ps4sim: WARNING: cmdline truncated to %u chars (cmdline_size %u)\n", n, cmdline_size);

    /* ----- copy the protected-mode part to 0x6000000 (memmove semantics) */
    mem_move(PS4SIM_KERNEL_DEST, img + pm_offset, copy_len);
    kprintf("ps4sim: copied %x bytes %x -> %x\n", copy_len, img + pm_offset, PS4SIM_KERNEL_DEST);
    if (span > copy_len) {
        /* PS4 RAM still holds FreeBSD garbage there; QEMU RAM would be zero. */
        mem_set(PS4SIM_KERNEL_DEST + copy_len, 0xa5, span - copy_len);
        kprintf("ps4sim: filled %x-%x (init_size area past the image) with 0xa5\n",
                PS4SIM_KERNEL_DEST + copy_len, PS4SIM_KERNEL_DEST + span - 1);
    }
    ps4sim_pm_offset = pm_offset;
    ps4sim_image_base = img;

    /* ----- low memory: zero page, page tables, GDT, thunk (kexec layout) */
    mem_set(0, 0, 0x1000);
    mem_set(PS4SIM_PML4, 0, 0x2000);
    wr64(PS4SIM_PML4, PS4SIM_PDPT | PTE_U | PTE_RW | PTE_P);
    for (u32 i = 0; i < 4; i++)
        wr64(PS4SIM_PDPT + i * 8, ((u64)i << 30) | PTE_PS | PTE_U | PTE_RW | PTE_P);

    mem_set(PS4SIM_GDT, 0, PS4SIM_GDT_LIMIT + 1);
    wr64(PS4SIM_GDT + 0x08, 0x00cf9a000000ffffull);  /* code32, flat, for ps4sim */
    wr64(PS4SIM_GDT + 0x10, 0x002f9a000000ffffull);  /* code64 (kexec desc[2]) */
    wr64(PS4SIM_GDT + 0x18, 0x00cf92000000ffffull);  /* data, flat (kexec desc[3]: same in long mode) */
    wr64(PS4SIM_GDT + 0x20, 0x0000990000000000ull);  /* kexec desc[4] "TSS" */

    u32 thunk_size = (u32)ps4sim_thunk_end - (u32)ps4sim_thunk_start;
    if (thunk_size > PS4SIM_STACK_TOP - 0x40 - PS4SIM_THUNK)
        fatal("hand-off thunk too large");
    mem_move(PS4SIM_THUNK, (u32)ps4sim_thunk_start, thunk_size);

    kprintf("ps4sim: PML4 %x PDPT %x (0-4 GiB, 1 GiB pages) GDT %x thunk %x stack %x\n",
            PS4SIM_PML4, PS4SIM_PDPT, PS4SIM_GDT, PS4SIM_THUNK, PS4SIM_STACK_TOP);
    kprintf("ps4sim: boot_params %x cmd_line_ptr %x (%u chars) ramdisk %x size %x e820 %u subarch %u loader %x\n",
            bp, rd32(bp + BP_CMD_LINE_PTR), n, rd32(bp + BP_RAMDISK_IMAGE), rd32(bp + BP_RAMDISK_SIZE),
            (u32)rd8(bp + BP_E820_ENTRIES), rd32(bp + BP_HARDWARE_SUBARCH), (u32)rd8(bp + BP_TYPE_OF_LOADER));
    kprintf("ps4sim: entering long mode, lretq to %x:%x rsi=%x\n",
            PS4SIM_SEL_CODE64, PS4SIM_KERNEL_ENTRY, bp);
}
