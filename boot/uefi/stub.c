/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * stub.c - PS4 fake-UEFI stub: entry, platform setup, boot manager launch.
 *
 * A minimal UEFI 2.x environment (boot + runtime services, serial console,
 * writable in-memory file system plus FAT volumes over USB, and GOP), packaged as a Linux bzImage,
 * so that ps4-kexec can start a UEFI boot manager (LiberNT bootmgr) on a
 * PlayStation 4. All console output goes to the PS4 UART and, until
 * ExitBootServices(), to the screen (scr.c).
 *
 * Build:   make            -> build/stub.bin (clang + ld.lld, see Makefile)
 *          make ps4        -> build/ps4/: USB bundle for the PS4 Linux loaders
 * Deploy:  use build/stub.bin as the "bzImage" and an UNCOMPRESSED newc
 *          cpio as the initramfs, e.g.
 *            cd esp && find . | cpio -o -H newc > ../initramfs.cpio
 *          containing \EFI\BOOT\BOOTX64.EFI (or \EFI\LiberNT\Boot\bootmgfw.efi)
 *          plus the files the boot manager needs (BCD, winload.efi, ...).
 *          A GPU-firmware cpio that the loader prepends is tolerated.
 * Cmdline: uart=0xADDR   UART is MMIO32 at ADDR (default: autodetect Sony
 *                        southbridge, Baikal 0xC890E000, Aeolia/Belize
 *                        0xD0340000, else I/O port 0x3F8)
 *          uart=io       force the legacy UART at I/O port 0x3F8 (115200 8N1)
 *          tsc=MHz       TSC frequency (default: EMC timer / AMD P0 / PIT)
 *          boot=\p\x.efi application to start (default: \EFI\LiberNT\Boot\
 *                        bootmgfw.efi, then \EFI\BOOT\BOOTX64.EFI)
 *          bootopts=text command-line data passed as UTF-16 LoadOptions
 *          debug[=2]     hardware register dumps and UEFI service traces (2: verbose traces)
 *          ascii         7-bit console output (box drawing -> +-|)
 *          nogop         no GraphicsOutput protocol (leave the display alone;
 *                        default: PS4 display bring-up with ps4/disp, or
 *                        QEMU std-vga/bochs-display)
 *          mode=720      PS4: 1280x720 (default 1080p, 720p as fallback);
 *                        the other ps4/disp options (strictlink, nofallback,
 *                        crtc=N, ...) are passed on to it
 *          gop=WxH       QEMU std-vga/bochs-display mode (default 1024x768)
 *          noscreen      GOP, but no on-screen copy of the console output
 *          fontscale=N   on-screen font size, 8x10 pixel cells times N
 *                        (default: vertical resolution / 540, 2 at 1080p)
 *          wim=\p\x.wim  load boot.wim (or .img RAM disk) from this path on USB
 *          ramimg        load LiberNT-ram.img instead of boot.wim from USB
 *          usbroot       expose USB MSC disks even if the initramfs has an EFI image
 *                        (otherwise they are exposed automatically as the fallback)
 *          warmboot      reserve a software restart path for usbroot (experimental)
 *          nousbboot     skip direct USB xHCI image loading
 *          syncuart      wait for the UART after every byte, as if there were no
 *                        transmit ring (uart.c). Slower boot, but after a hard
 *                        hang the log ends at the last line printed: use it to
 *                        debug hangs in the stub itself
 *          Anything else is ignored.
 */
#include "stub.h"
#include "acpi.h"

static UINT8 g_bp[4096] __attribute__((aligned(16)));    /* copy of boot_params */
static char g_cmdline[4096];
static char g_boot_path[256];
static char g_boot_options[1024];
static char g_wim_path[256];
static int g_ramimg;
static int g_usbroot;
static int g_warmboot;
static int g_nousbboot;
static int g_syncuart;
static UINT64 g_tsc_mhz;
static int g_uart_forced;
static int g_nogop;
UINT64 g_map_limit;
UINT64 g_uc_alias;

/* --------------------------------------------------------- cmdline ---- */

static UINT64 parse_num(const char *s, const char **end)
{
    UINT64 v = 0;
    int base = 10;

    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
    }
    for (;; s++) {
        int c = tolower_a(*s), d;
        if (c >= '0' && c <= '9')
            d = c - '0';
        else if (base == 16 && c >= 'a' && c <= 'f')
            d = c - 'a' + 10;
        else
            break;
        v = v * base + d;
    }
    if (end)
        *end = s;
    return v;
}

static int opt_is(const char *w, UINTN len, const char *name)
{
    UINTN n = strlen(name);
    return len >= n && !memcmp(w, name, n) && (len == n || w[n] == '=');
}

static void parse_cmdline(void)
{
    const char *p = g_cmdline;

    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n')
            p++;
        const char *w = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n')
            p++;
        UINTN len = p - w;
        const char *val = w;
        while (val < p && *val != '=')
            val++;
        val = val < p ? val + 1 : NULL;

        if (opt_is(w, len, "uart") && val) {
            g_uart_forced = 1;
            if (!memcmp(val, "io", 2)) {
                g_uart_mmio = 0;
                g_uart_base = 0x3F8;
            } else {
                g_uart_mmio = 1;
                g_uart_base = parse_num(val, NULL);
            }
        } else if (opt_is(w, len, "tsc") && val) {
            g_tsc_mhz = parse_num(val, NULL);
        } else if (opt_is(w, len, "boot") && val) {
            UINTN n = MIN((UINTN)(p - val), sizeof(g_boot_path) - 1);
            memcpy(g_boot_path, val, n);
            g_boot_path[n] = 0;
        } else if (opt_is(w, len, "bootopts") && val) {
            UINTN n = MIN((UINTN)(p - val), sizeof(g_boot_options) - 1);
            memcpy(g_boot_options, val, n);
            g_boot_options[n] = 0;
        } else if (opt_is(w, len, "debug")) {
            g_debug = val ? (int)parse_num(val, NULL) : 1;
        } else if (opt_is(w, len, "quietuart") && !val) {
            g_quiet_uart = 1;
        } else if (opt_is(w, len, "syncuart")) {
            g_syncuart = 1;
        } else if (opt_is(w, len, "ascii")) {
            g_ascii = 1;
        } else if (opt_is(w, len, "nogop")) {
            g_nogop = 1;
        } else if (opt_is(w, len, "gop") && val) {
            const char *e;
            g_gop_width = (UINT32)parse_num(val, &e);
            g_gop_height = *e == 'x' || *e == 'X' ? (UINT32)parse_num(e + 1, NULL) : 0;
        } else if (opt_is(w, len, "fontscale") && val) {
            g_scr_scale = (UINT32)MIN(parse_num(val, NULL), 8);
        } else if (opt_is(w, len, "noscreen")) {
            g_scr_disabled = 1;
        } else if (opt_is(w, len, "scatter") && val) {
            g_scatter = 1;
            g_scatter_id = (UINT32)parse_num(val, NULL);
        } else if (opt_is(w, len, "wim") && val) {
            UINTN n = MIN((UINTN)(p - val), sizeof(g_wim_path) - 1);
            memcpy(g_wim_path, val, n);
            g_wim_path[n] = 0;
        } else if (opt_is(w, len, "ramimg")) {
            g_ramimg = 1;
        } else if (opt_is(w, len, "usbroot")) {
            g_usbroot = 1;
        } else if (opt_is(w, len, "warmboot")) {
            g_warmboot = 1;
        } else if (opt_is(w, len, "nousbboot")) {
            g_nousbboot = 1;
        }
    }
}

static int path_ends_img(const char *s)
{
    UINTN n = strlen(s);
    return n >= 4 && s[n - 4] == '.' &&
           tolower_a(s[n - 3]) == 'i' &&
           tolower_a(s[n - 2]) == 'm' &&
           tolower_a(s[n - 1]) == 'g';
}

/* Sony southbridge (PCI 0:20.4, vendor 0x104D) -> its MMIO UART. */
static void uart_detect(int forced)
{
    UINT32 id = ps4_detect();

    if (forced)
        return;
    if ((id & 0xFFFF) == 0x104D && id >> 16 == 0x90DB) {
        g_uart_mmio = 1;
        g_uart_base = 0xC890E000;       /* Baikal */
    } else if ((id & 0xFFFF) == 0x104D && (id >> 16 == 0x90A1 || id >> 16 == 0x90CC)) {
        g_uart_mmio = 1;
        g_uart_base = 0xD0340000;       /* Aeolia, Belize */
    }
}

/* ------------------------------------------------------ CPU tables ---- */

static UINT64 pml4[512] __attribute__((aligned(4096)));
static UINT64 pdpt[512] __attribute__((aligned(4096)));
static UINT64 pdpt_uc[512] __attribute__((aligned(4096)));
static UINT64 pdir[16][512] __attribute__((aligned(4096)));
static UINT64 idt[512] __attribute__((aligned(16)));
static UINT32 tss[26] __attribute__((aligned(16)));
static UINT8 ist_stack[16384] __attribute__((aligned(16)));

/*
 * The loader only maps 0-4 GiB, but every range in the UEFI memory map must
 * be identity mapped: map 512 GiB with 1 GiB pages, or 16 GiB with 2 MiB
 * pages on CPUs without 1 GiB page support. With 1 GiB pages the next 512 GiB
 * (0x8000000000) are an uncached alias of the first for MMIO (ps4/disp).
 */
static void setup_paging(void)
{
    UINT32 r[4];
    int gb_pages = 0;

    cpuid(0x80000000, 0, r);
    if (r[0] >= 0x80000001) {
        cpuid(0x80000001, 0, r);
        gb_pages = (r[3] >> 26) & 1;
    }
    if (gb_pages) {
        for (UINT64 i = 0; i < 512; i++) {
            pdpt[i] = (i << 30) | 0x83;             /* P | RW | PS */
            pdpt_uc[i] = (i << 30) | 0x9B;          /* P | RW | PWT | PCD | PS */
        }
        g_map_limit = 512ULL << 30;
        pml4[1] = (UINT64)(UINTN)pdpt_uc | 0x03;
        g_uc_alias = 512ULL << 30;
    } else {
        for (UINT64 i = 0; i < 16; i++) {
            for (UINT64 j = 0; j < 512; j++)
                pdir[i][j] = (i << 30) | (j << 21) | 0x83;
            pdpt[i] = (UINT64)(UINTN)pdir[i] | 0x03;
        }
        g_map_limit = 16ULL << 30;
    }
    pml4[0] = (UINT64)(UINTN)pdpt | 0x03;
    paging_activate();
}

void paging_activate(void)
{
    __asm__ volatile("mov %0, %%cr3" : : "r"((UINT64)(UINTN)pml4) : "memory");
}

/*
 * Set the memory type of [start, end) through the PAT bits of its 2 MiB pages,
 * splitting 1 GiB pages on demand (pdir[] is unused when the CPU has them).
 * With the power-on PAT (kept by FreeBSD/Orbis) PWT selects write-through (the
 * Linux PAT: write-combining) and PCD|PWT uncached; the stricter of the PAT and
 * MTRR types applies.
 */
void paging_set_cache(UINT64 start, UINT64 end, int uncached)
{
    static UINTN nsplit;

    for (UINT64 a = start & ~0x1FFFFFULL; a < end && a < g_map_limit; a += 0x200000) {
        UINT64 gi = a >> 30, *pd;
        if (pdpt[gi] & 0x80) {
            if (nsplit == ARRAY_SIZE(pdir))
                break;
            pd = pdir[nsplit++];
            for (UINT64 j = 0; j < 512; j++)
                pd[j] = (gi << 30) | (j << 21) | 0x83;
            pdpt[gi] = (UINT64)(UINTN)pd | 0x03;
        }
        pd = (UINT64 *)(UINTN)(pdpt[gi] & ~0xFFFULL);
        pd[(a >> 21) & 511] = (pd[(a >> 21) & 511] & ~0x18ULL) | (uncached ? 0x18 : 0x08);
    }
    __asm__ volatile("mov %0, %%cr3; wbinvd" : : "r"((UINT64)(UINTN)pml4) : "memory");
}

static void set_gate(int vec, UINT64 off, int ist)
{
    idt[vec * 2] = (off & 0xFFFF) | (0x08ULL << 16) | ((UINT64)ist << 32) | (0x8EULL << 40) |
                   (((off >> 16) & 0xFFFF) << 48);
    idt[vec * 2 + 1] = off >> 32;
}

static void setup_idt(void)
{
    UINT64 base = (UINT64)(UINTN)tss;
    UINT64 ist = (UINT64)(UINTN)(ist_stack + sizeof(ist_stack));
    struct { UINT16 limit; UINT64 base; } __attribute__((packed)) idtr;

    tss[9] = (UINT32)ist;                  /* IST1 at offset 0x24 */
    tss[10] = (UINT32)(ist >> 32);
    tss[25] = 104 << 16;                   /* no I/O bitmap */
    gdt[3] = 103 | ((base & 0xFFFFFF) << 16) | (0x89ULL << 40) | (((base >> 24) & 0xFF) << 56);
    gdt[4] = base >> 32;
    __asm__ volatile("ltr %w0" : : "r"(0x18));

    for (int v = 0; v < 256; v++)
        set_gate(v, v < 32 ? (UINT64)(UINTN)isr_base + 16 * v : (UINT64)(UINTN)isr_spurious,
                 v == 2 || v == 8 || v == 18);
    idtr.limit = sizeof(idt) - 1;
    idtr.base = (UINT64)(UINTN)idt;
    __asm__ volatile("lidt %0" : : "m"(idtr));
}

/* Exception frame built by isr_common (entry.S), lowest address first. */
typedef struct {
    UINT64 r15, r14, r13, r12, r11, r10, r9, r8, rdi, rsi, rbp, rbx, rdx, rcx, rax;
    UINT64 vector, error, rip, cs, rflags, rsp, ss;
} exc_frame_t;

static const char *exc_name(UINT64 v)
{
    switch (v) {
    case 0: return "#DE divide error";
    case 1: return "#DB debug";
    case 2: return "NMI";
    case 3: return "#BP breakpoint";
    case 4: return "#OF overflow";
    case 5: return "#BR bound range";
    case 6: return "#UD invalid opcode";
    case 7: return "#NM device not available";
    case 8: return "#DF double fault";
    case 10: return "#TS invalid TSS";
    case 11: return "#NP segment not present";
    case 12: return "#SS stack fault";
    case 13: return "#GP general protection";
    case 14: return "#PF page fault";
    case 16: return "#MF x87 error";
    case 17: return "#AC alignment check";
    case 18: return "#MC machine check";
    case 19: return "#XM SIMD exception";
    case 20: return "#VE virtualization";
    case 21: return "#CP control protection";
    default: return "reserved";
    }
}

void exc_handler(exc_frame_t *f);
void exc_handler(exc_frame_t *f)
{
    static int nested;
    UINT64 off, cr0 = READ_CR(0), cr2 = READ_CR(2), cr3 = READ_CR(3), cr4 = READ_CR(4);
    const char *img;

    if (nested++) {
        uart_set_sync(1);
        scr_off();      /* the screen code itself may have faulted */
        kprintf("\n*** EXCEPTION %lu inside the exception handler, RIP=%lx\n", f->vector, f->rip);
        halt_forever();
    }
    uart_set_sync(1);
    scr_panic();
    kprintf("\n\n*** EXCEPTION %lu: %s, error code 0x%lx ***\n", f->vector, exc_name(f->vector), f->error);
    kprintf("RIP=%016lx CS=%04lx RFLAGS=%08lx RSP=%016lx SS=%04lx\n", f->rip, f->cs, f->rflags, f->rsp, f->ss);
    kprintf("CR0=%016lx CR2=%016lx CR3=%016lx CR4=%016lx\n", cr0, cr2, cr3, cr4);
    kprintf("RAX=%016lx RBX=%016lx RCX=%016lx RDX=%016lx\n", f->rax, f->rbx, f->rcx, f->rdx);
    kprintf("RSI=%016lx RDI=%016lx RBP=%016lx R8 =%016lx\n", f->rsi, f->rdi, f->rbp, f->r8);
    kprintf("R9 =%016lx R10=%016lx R11=%016lx R12=%016lx\n", f->r9, f->r10, f->r11, f->r12);
    kprintf("R13=%016lx R14=%016lx R15=%016lx\n", f->r13, f->r14, f->r15);
    img = image_name_for(f->rip, &off);
    if (img)
        kprintf("RIP is in %s at offset 0x%lx\n", img, off);
    else if (f->rip < 0x2000)
        kputs("RIP is in page 0/1: probably a call through a NULL function pointer ([rsp+00] = caller)\n");
    if (f->rsp >= 0x1000 && f->rsp < g_map_limit - 256 && !(f->rsp & 7)) {
        const UINT64 *s = (const UINT64 *)f->rsp;
        kputs("Stack:\n");
        for (int i = 0; i < 24; i++) {
            img = image_name_for(s[i], &off);
            kprintf("  [rsp+%02x] %016lx", i * 8, s[i]);
            if (img)
                kprintf("  (%s+0x%lx)", img, off);
            kputs("\n");
        }
    }
    halt_forever();
}

/* ------------------------------------------------------------ ACPI ---- */

static int checksum_ok(const UINT8 *p, UINTN n)
{
    UINT8 s = 0;
    while (n--)
        s += *p++;
    return s == 0;
}

static void publish_firmware_tables(void)
{
    static const EFI_GUID acpi20 = GUID_ACPI20, acpi10 = GUID_ACPI10, smbios = GUID_SMBIOS, smbios3 = GUID_SMBIOS3;
    struct acpi_map map = { .limit = g_map_limit };
    const UINT8 *rsdp = acpi_find_rsdp(map, acpi_rd64(g_bp + 0x70));
    struct acpi_root root = acpi_root(map, rsdp);

    if (root.table && g_ps4_sb) {
        rsdp = platform_publish_hpet(rsdp);
        root = acpi_root(map, rsdp);
    }
    if (root.table) {
        BOOT_INFO("ACPI: RSDP at %p, revision %u, OEM \"%c%c%c%c%c%c\"\n", rsdp, rsdp[15], rsdp[9], rsdp[10],
                rsdp[11], rsdp[12], rsdp[13], rsdp[14]);
        if (rsdp[15] >= 2 && (root.stride == 8 || !acpi_rd64(rsdp + 24)))
            efi_install_config_table((EFI_GUID *)&acpi20, (void *)rsdp);
        else if (rsdp[15] >= 2)
            kputs("ACPI: invalid XSDT, using the RSDT\n");
        if (root.stride == 4 || acpi_root_at(map, acpi_rd32(rsdp + 16), 4).table)
            efi_install_config_table((EFI_GUID *)&acpi10, (void *)rsdp);
        if (g_ps4_sb) {
            UINT64 doorbell = ps4_emc_doorbell();
            int n = acpi_hide_s5(rsdp);
            /* ACPI S5 on the PS4 writes a dead PM1 block and waits forever:
             * without \_S5 the OS leaves the power-off to pci.sys (EMC). */
            BOOT_INFO("ACPI: PS4: %s\n", n ? "\\_S5 renamed, power-off left to pci.sys (EMC)" : "no \\_S5");
            /* pci.sys resets the console itself, except after a crash: there it
             * only leaves the request in the mailbox, as the dump is yet to be
             * written, and the HAL rings the doorbell. */
            if (doorbell && acpi_set_reset_register(rsdp, doorbell, 1))
                BOOT_INFO("ACPI: PS4: reset register at 0x%lx (EMC doorbell)\n", doorbell);
            else
                kputs("ACPI: WARNING: no reset register, no restart after a crash\n");
            if (!cmos_rtc_absent())
                BOOT_INFO("ACPI: PS4: CMOS RTC answers, FADT left unchanged\n");
            else if (acpi_mark_no_rtc(rsdp))
                BOOT_INFO("ACPI: PS4: FADT marked: no CMOS RTC\n");
            else
                kputs("ACPI: WARNING: no FADT to mark, the OS will wait for a CMOS RTC that is not there\n");
        }
    } else {
        kputs(rsdp ? "ACPI: RSDP has no usable XSDT/RSDT\n" : "ACPI: no valid RSDP found\n");
    }
    if (g_debug)
        platform_probe(root.table ? rsdp : NULL);

    for (UINT64 a = 0xF0000; a < 0x100000; a += 16) {
        const UINT8 *p = (const UINT8 *)a;
        if (!memcmp(p, "_SM3_", 5) && p[6] <= 32 && checksum_ok(p, p[6])) {
            BOOT_INFO("SMBIOS 3.x entry point at %p\n", p);
            efi_install_config_table((EFI_GUID *)&smbios3, (void *)p);
        } else if (!memcmp(p, "_SM_", 4) && p[5] <= 32 && checksum_ok(p, p[5])) {
            BOOT_INFO("SMBIOS entry point at %p\n", p);
            efi_install_config_table((EFI_GUID *)&smbios, (void *)p);
        }
    }
}

/* -------------------------------------------------------- boot path ---- */

/* Device path: <volume path> \path\to\file.efi End */
static EFI_DEVICE_PATH *file_dp(const char *path)
{
    UINTN vlen = dp_size(g_vol_dp) - 4, plen = strlen(path), nlen = 4 + (plen + 1) * 2;
    UINT8 *dp = bs_alloc(vlen + nlen + 4);
    EFI_DEVICE_PATH *n;
    CHAR16 *s;

    if (!dp)
        return NULL;
    memcpy(dp, g_vol_dp, vlen);
    n = (EFI_DEVICE_PATH *)(dp + vlen);
    n->Type = DP_MEDIA;
    n->SubType = DP_MEDIA_FILEPATH;
    n->Length[0] = (UINT8)nlen;
    n->Length[1] = (UINT8)(nlen >> 8);
    s = (CHAR16 *)(n + 1);
    for (UINTN i = 0; i <= plen; i++)
        s[i] = path[i] == '/' ? '\\' : (UINT8)path[i];
    n = dp_next(n);
    n->Type = DP_END;
    n->SubType = DP_END_ENTIRE;
    n->Length[0] = 4;
    n->Length[1] = 0;
    return (EFI_DEVICE_PATH *)dp;
}

static const char *pick_boot_path(void)
{
    if (g_boot_path[0])
        return g_boot_path;
    if (fs_exists("\\EFI\\LiberNT\\Boot\\bootmgfw.efi"))
        return "\\EFI\\LiberNT\\Boot\\bootmgfw.efi";
    return "\\EFI\\BOOT\\BOOTX64.EFI";
}

static void wait_key(void)
{
    EFI_INPUT_KEY key;
    UINTN idx;

    while (g_conin.ReadKeyStroke(&g_conin, &key) == EFI_SUCCESS)
        ;
    g_bs.WaitForEvent(1, &g_conin.WaitForKey, &idx);
    g_conin.ReadKeyStroke(&g_conin, &key);
}

static UINTN boot_load_options(CHAR16 *options, UINTN capacity)
{
    UINTN size = 0;

    memset(options, 0, capacity);
    if (!g_boot_options[0])
        return 0;
    for (UINTN i = 0; g_boot_options[i] && i + 1 < capacity / sizeof(CHAR16); i++) {
        options[i] = (UINT8)g_boot_options[i];
        size = (i + 1) * sizeof(CHAR16);
    }
    if (size < capacity) {
        options[size / sizeof(CHAR16)] = 0;
        size += sizeof(CHAR16);
    }
    return size;
}

static EFI_STATUS start_path(EFI_HANDLE self, const char *path)
{
    EFI_DEVICE_PATH *dp = file_dp(path);
    EFI_HANDLE ih = NULL;
    CHAR16 *exit_data = NULL;
    CHAR16 options[sizeof(g_boot_options)] = { 0 };
    UINTN option_size = boot_load_options(options, sizeof(options)), exit_size = 0;
    EFI_STATUS st;

    if (!dp)
        return EFI_OUT_OF_RESOURCES;
    BOOT_INFO("Loading %s\n", path);
    st = efi_load_image(FALSE, self, dp, NULL, 0, &ih);
    if (!EFI_ERROR(st) && option_size)
        st = image_set_load_options(ih, options, option_size);
    if (EFI_ERROR(st)) {
        kprintf("LoadImage(%s) failed: %s\n", path, st_str(st));
        if (ih)
            efi_unload_image(ih);
    } else {
        BOOT_INFO("Starting %s\n", path);
        st = efi_start_image(ih, &exit_size, &exit_data);
        if (!g_bs_active) {
            kputs("Boot services were exited but the application returned.\n");
            halt_forever();
        }
        kprintf("\r\n%s returned: %s\n", path, st_str(st));
        if (exit_data && exit_size)
            kprintf("Exit data: %pW\n", exit_data);
        if (exit_data)
            efi_free_pool(exit_data);
        storage_connect_all();
    }
    efi_free_pool(dp);
    return st;
}

static EFI_STATUS start_filesystem_fallback(EFI_HANDLE self, const char *path)
{
    CHAR16 options[sizeof(g_boot_options)];
    UINTN option_size = boot_load_options(options, sizeof(options)), attempts = 0;
    EFI_STATUS st = EFI_SUCCESS, fallback;

    if (!g_nousbboot) {
        st = usbboot_expose_block_io();
        if (st == EFI_DEVICE_ERROR)
            return st;
    }
    st = storage_connect_all();
    fallback = bootmgr_run_filesystem_fallback(self, path, options, option_size, &attempts);
    return attempts ? fallback : EFI_ERROR(st) ? st : fallback;
}

static NORETURN void boot_loop(EFI_HANDLE self)
{
    for (;;) {
        UINTN variable_attempts = 0;
        EFI_STATUS st = storage_connect_all();

        if (EFI_ERROR(st))
            kprintf("Storage connection failed: %s\n", st_str(st));
        if (!g_boot_path[0])
            st = bootmgr_run_variable_entries(self, &variable_attempts);
        if (!g_bs_active) {
            kputs("Boot services were exited but the application returned.\n");
            halt_forever();
        }
        if (g_boot_path[0] || EFI_ERROR(st)) {
            const char *path = pick_boot_path();
            st = start_path(self, path);
            if (EFI_ERROR(st)) {
                st = start_filesystem_fallback(self, path);
                if (EFI_ERROR(st))
                    kprintf("Filesystem fallback failed: %s\n", st_str(st));
            }
            if (!g_bs_active) {
                kputs("Boot services were exited but the application returned.\n");
                halt_forever();
            }
        }
        kputs("Press any key to start it again.\n");
        wait_key();
    }
}

/* ------------------------------------------------------------ main ---- */

/* A failed warm entry must not leave the console halted: nobody may be there to
 * switch it off, and the previous system is already gone. */
static NORETURN void warm_fail(const char *why)
{
    uart_set_sync(1);
    kprintf("warmboot: %s; resetting the console\n", why);
    ps4_warm_reset();
    if (!g_ps4_sb)
        rt_reset(EfiResetCold);
    halt_forever();
}

/* A cold boot would most likely fail again: halt and keep its log on the screen. */
static NORETURN void boot_fail(int warm, const char *why)
{
    if (warm)
        warm_fail(why);
    halt_forever();
}

static struct {
    const char *name;
    UINT64 end;
} g_stages[9];
static UINTN g_nstages;

static void stage_end(const char *name)
{
    if (g_nstages == ARRAY_SIZE(g_stages))
        return;
    g_stages[g_nstages].name = name;
    g_stages[g_nstages++].end = rdtsc();
}

/* One line at the end: a line per stage would cost more than some stages take. */
static void stage_report(UINT64 start)
{
    UINT64 ms = g_tsc_hz / 1000, prev = start;

    BOOT_INFO("Timing (ms):");
    for (UINTN i = 0; i < g_nstages; prev = g_stages[i++].end)
        BOOT_INFO(" %s %lu,", g_stages[i].name, (g_stages[i].end - prev) / ms);
    BOOT_INFO(" total %lu\n", (prev - start) / ms);
}

void stub_main(const UINT8 *bp, int warm);
void stub_main(const UINT8 *bp, int warm)
{
    UINT64 cmd, rd, rd_size, start = rdtsc();
    const e820_entry_t *e820;
    UINTN n820;
    EFI_HANDLE self;
    EFI_STATUS st;

    memcpy(g_bp, bp, sizeof(g_bp));
    cmd = *(UINT32 *)(g_bp + 0x228) | (UINT64)*(UINT32 *)(g_bp + 0xC8) << 32;
    if (cmd)
        for (UINTN i = 0; i < sizeof(g_cmdline) - 1 && ((const char *)cmd)[i]; i++)
            g_cmdline[i] = ((const char *)cmd)[i];
    parse_cmdline();
    if (warm) {
        warmboot_enter(bp);
        g_scatter = 0;      /* the staged initramfs already contains the scattered data */
    }
    uart_detect(g_uart_forced);
    uart_init();
    ps4_init(g_cmdline, g_bp);

    kputs("\n\nPS4 UEFI stub " STUB_VERSION "\n");
    if (warm)
        kputs("warmboot: entered the stub without a hardware reset\n");
    BOOT_INFO("UART: %s 0x%lx\n", g_uart_mmio ? "MMIO32" : "I/O port", g_uart_base);
    BOOT_INFO("Command line: \"%s\"\n", g_cmdline);
    BOOT_INFO("Loaded at 0x%lx, boot_params at %p, hardware_subarch %u\n", IMAGE_START, bp, *(UINT32 *)(g_bp + 0x23C));
    ps4_report();
    stage_end("start");
    tsc_calibrate(g_tsc_mhz, warmboot_tsc_hz());
    stage_end("tsc");

    setup_paging();
    setup_idt();
    if (warm && !warmboot_park_aps())
        warm_fail("could not park secondary CPUs");
    if (warm && !ps4_warm_quiesce())
        warm_fail("unsafe DMA state");
    if (warm && !warmboot_intact(bp))
        warm_fail("damaged boot environment");
    BOOT_INFO("Identity map: 0-%lu GiB%s\n", g_map_limit >> 30, g_uc_alias ? ", uncached alias at 512 GiB" : "");

    e820 = (const e820_entry_t *)(g_bp + 0x2D0);
    n820 = MIN(g_bp[0x1E8], 128);
    DBG("e820 (%lu entries):\n", n820);
    for (UINTN i = 0; i < n820; i++)
        DBG("  %016lx-%016lx type %u\n", e820[i].addr, e820[i].addr + e820[i].size - 1, e820[i].type);
    if (!n820) {
        kputs("PANIC: the loader passed no e820 memory map\n");
        halt_forever();
    }
    ps4_quiesce_dma();
    stage_end("dma");
    uart_set_sync(g_syncuart);
    mm_init(e820, n820, g_map_limit);
    BOOT_INFO("RAM: %lu MiB usable\n", mm_conventional_bytes(0, ~0ULL) >> 20);

    /* Before gop_probe, which clears the framebuffer and may reserve VRAM. */
    rd = *(UINT32 *)(g_bp + 0x218) | (UINT64)*(UINT32 *)(g_bp + 0xC0) << 32;
    rd_size = *(UINT32 *)(g_bp + 0x21C) | (UINT64)*(UINT32 *)(g_bp + 0xC4) << 32;
    BOOT_INFO("initramfs: 0x%lx, %lu bytes\n", rd, rd_size);
    if (!rd || !rd_size) {
        kputs("ERROR: No initramfs passed by the loader. It must be a newc cpio (uncompressed or xz) "
              "containing \\EFI\\BOOT\\BOOTX64.EFI.\n");
        halt_forever();
    }
    if (rd >= g_map_limit || rd_size > g_map_limit - rd) {
        kputs("PANIC: the initramfs is outside the identity-mapped memory\n");
        halt_forever();
    }
    {
        UINT64 s = rd & ~0xFFFULL, e = ALIGN_UP(rd + rd_size, 4096);
        EFI_PHYSICAL_ADDRESS a = 0;
        if (rd < ALIGN_UP((UINT64)(UINTN)__bss_end, 4096) && rd + rd_size > (IMAGE_START & ~0xFFFULL))
            kputs("WARNING: the initramfs overlaps the stub image - it was probably overwritten\n");
        if (mm_conventional_bytes(s, e) == e - s) {
            mm_reserve(s, e, EfiBootServicesData);
        } else {
            /* Partly outside usable RAM (e.g. in VRAM): keep a copy in RAM. */
            mm_claim(s, e, EfiBootServicesData);
            /* With scatter= a copy made here could overwrite pages not collected yet:
             * scatter_gather() moves the initramfs itself. */
            if (!g_scatter) {
                if (mm_alloc_pages(AllocateAnyPages, EfiBootServicesData, (e - s) >> 12, &a)) {
                    kputs("PANIC: the initramfs is not in usable RAM and there is no room to move it\n");
                    halt_forever();
                }
                memmove((void *)(UINTN)a, (const void *)(UINTN)rd, rd_size);
                kprintf("initramfs: not in usable RAM, moved to 0x%lx\n", a);
                rd = a;
            }
        }
    }
    if (g_scatter) {
        uart_flush();   /* scans all RAM without polling the UART */
        scatter_gather(e820, n820, &rd, &rd_size);  /* before anything overwrites free RAM */
    }
    if (g_warmboot) {
        const char *why;
        if (!g_usbroot || g_nousbboot)
            why = "it needs usbroot, without nousbboot";
        else if (g_ps4_sb && (g_ps4_sb != 0x90DB104D || pci_cfg_read32(0, 1, 0, 0) != 0x99231002 ||
                              pci_cfg_read32(0, 0x14, 7, 0) != 0x90DE104D))
            why = "this console model is not supported";
        else
            why = warmboot_prepare(g_bp, g_cmdline, rd, rd_size);
        if (why)
            kprintf("warmboot: not available: %s\n", why);
        else
            kputs("warmboot: staged boot environment\n");
    }
    stage_end("initramfs");

    if (g_nogop) {
        kputs("GOP: disabled (nogop)\n");
        scr_off();
    } else {
        gop_probe();    /* may reserve the framebuffer */
        scr_init();     /* from here on the console output is also on the screen */
    }
    stage_end("gop");
    if (EFI_ERROR(usb_diag(warm)))
        boot_fail(warm, "could not reset the USB controllers");
    stage_end("usb");
    ahci_diag();
    sdhci_diag();
    gbe_diag();
    stage_end("devices");

    bs_init();
    rt_init();
    con_init();         /* also fills g_st.ConIn/ConOut/StdErr + handles */
    gop_install();
    self = image_init_self();
    if (EFI_ERROR(storage_init(self)))
        kputs("ERROR: cannot install the UEFI storage driver binding\n");
    publish_firmware_tables();
    if (EFI_ERROR(fs_init((const UINT8 *)rd, rd_size)))
        boot_fail(warm, "unusable staged initramfs");
    stage_end("services");
    if (!g_nousbboot) {
        st = EFI_SUCCESS;
        if (g_usbroot || !fs_exists(pick_boot_path())) {
            st = usbboot_expose_block_io();
        } else {
            int want_img = g_ramimg || (g_wim_path[0] && path_ends_img(g_wim_path));
            if (!fs_exists(want_img ? "\\LiberNT-ram.img" : "\\boot.wim"))
                st = usbboot_load_image(g_wim_path[0] ? g_wim_path : NULL, want_img);
        }
        if (st == EFI_DEVICE_ERROR)     /* the controller may still own DMA buffers */
            boot_fail(warm, "USB controller DMA did not stop");
    }
    stage_end("disks");
    stage_report(start);
    if (g_debug)
        mm_dump();
    boot_loop(self);
}
