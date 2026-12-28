/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * stub.h - shared declarations of the PS4 fake-UEFI stub.
 */
#ifndef STUB_H
#define STUB_H

/* Everything is hidden: direct RIP-relative access, no GOT. */
#pragma GCC visibility push(hidden)

#include "efi.h"

#define STUB_VERSION "0.1"
#define STUB_BASE    0x6000000ULL

typedef __builtin_va_list va_list;
#define va_start __builtin_va_start
#define va_arg   __builtin_va_arg
#define va_end   __builtin_va_end

#define ARRAY_SIZE(a)   (sizeof(a) / sizeof((a)[0]))
#define ALIGN_UP(x, a)  (((x) + (a) - 1) & ~((UINT64)(a) - 1))
#define MIN(a, b)       ((a) < (b) ? (a) : (b))
#define MAX(a, b)       ((a) > (b) ? (a) : (b))
#define NORETURN        __attribute__((noreturn))
#define UNUSED          __attribute__((unused))
/* State used by runtime services after SetVirtualAddressMap: keep it inside the
 * image (EfiRuntimeServicesCode range), not in .bss (EfiRuntimeServicesData). */
#define RTDATA          __attribute__((section(".data.rt")))

/* Status codes and GUIDs not in efi.h */
#define EFI_OPTIONAL_PTR      0x1

#define GUID_LOADED_IMAGE   {0x5b1b31a1, 0x9562, 0x11d2, {0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
#define GUID_LOADED_IMAGE_DP {0xbc62157e, 0x3e33, 0x4fec, {0x99, 0x20, 0x2d, 0x3b, 0x36, 0xd7, 0x50, 0xdf}}
#define GUID_DEVICE_PATH    {0x09576e91, 0x6d3f, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
#define GUID_BLOCK_IO       {0x964e5b21, 0x6459, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
#define GUID_DISK_IO       {0xce345171, 0xba0b, 0x11d2, {0x8e, 0x4f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
#define GUID_DRIVER_BINDING {0x18a031ab, 0xb443, 0x4d1a, {0xa5, 0xc0, 0x0c, 0x09, 0x26, 0x1e, 0x9f, 0x71}}
#define GUID_PARTITION_INFO {0x8cf2f62c, 0xbc9b, 0x4821, {0x80, 0x8d, 0xec, 0x9e, 0xc4, 0x21, 0xa1, 0xa0}}
#define GUID_SFS            {0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
#define GUID_FILE_INFO      {0x09576e92, 0x6d3f, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
#define GUID_FS_INFO        {0x09576e93, 0x6d3f, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
#define GUID_FS_LABEL       {0xdb47d7d3, 0xfe81, 0x11d3, {0x9a, 0x35, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}}
#define GUID_TEXT_IN        {0x387477c1, 0x69c7, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
#define GUID_TEXT_OUT       {0x387477c2, 0x69c7, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}}
#define GUID_SERIAL_IO      {0xbb25cf6f, 0xf1d4, 0x11d2, {0x9a, 0x0c, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0xfd}}
#define GUID_VT_UTF8        {0xad15a0d6, 0x8bec, 0x4acf, {0xa0, 0x73, 0xd0, 0x1d, 0xe7, 0x7e, 0x2d, 0x88}}
#define GUID_ACPI20         {0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}}
#define GUID_ACPI10         {0xeb9d2d30, 0x2d88, 0x11d3, {0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}}
#define GUID_SMBIOS         {0xeb9d2d31, 0x2d88, 0x11d3, {0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}}
#define GUID_SMBIOS3        {0xf2fd1544, 0x9794, 0x4a2c, {0x99, 0x2e, 0xe5, 0xbb, 0xcf, 0x20, 0xe3, 0x94}}
#define GUID_EVT_EBS        {0x27abf055, 0xb1b8, 0x4c26, {0x80, 0x48, 0x74, 0x8f, 0x37, 0xba, 0xa2, 0xdf}}
#define GUID_EVT_VAC        {0x13fa7698, 0xc831, 0x49c7, {0x87, 0xea, 0x8f, 0x43, 0xfc, 0xc2, 0x51, 0x96}}
#define GUID_GLOBAL_VAR     {0x8be4df61, 0x93ca, 0x11d2, {0xaa, 0x0d, 0x00, 0xe0, 0x98, 0x03, 0x2b, 0x8c}}
/* Vendor hardware nodes of stub-owned volumes and USB disks. */
#define GUID_PS4_CPIO       {0x7a2a6f1d, 0x3c55, 0x4b5e, {0x9e, 0x1f, 0x50, 0x53, 0x34, 0x43, 0x50, 0x49}}
#define GUID_PS4_USB_DISK   {0x7a2a6f1e, 0x3c55, 0x4b5e, {0x9e, 0x1f, 0x50, 0x53, 0x34, 0x55, 0x53, 0x42}}

extern const EFI_GUID gLoadedImageGuid, gLoadedImageDpGuid, gDevicePathGuid, gBlockIoGuid, gDiskIoGuid,
    gDriverBindingGuid, gPartitionInfoGuid, gSfsGuid, gFileInfoGuid, gFsInfoGuid, gFsLabelGuid,
    gTextInGuid, gTextOutGuid, gSerialIoGuid;

/* ---- CPU helpers ---- */
static inline UINT8 inb(UINT16 p) { UINT8 v; __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outb(UINT16 p, UINT8 v) { __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
static inline UINT32 inl(UINT16 p) { UINT32 v; __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outl(UINT16 p, UINT32 v) { __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(p)); }
static inline UINT16 inw(UINT16 p) { UINT16 v; __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(p)); return v; }
static inline void outw(UINT16 p, UINT16 v) { __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(p)); }
static inline UINT64 rdtsc(void) { UINT32 lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((UINT64)hi << 32) | lo; }
static inline UINT64 rdmsr(UINT32 m) { UINT32 lo, hi; __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(m)); return ((UINT64)hi << 32) | lo; }
static inline void cpuid(UINT32 leaf, UINT32 sub, UINT32 r[4])
{
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(sub));
}
static inline void cpu_relax(void) { __asm__ volatile("pause" ::: "memory"); }
static inline UINT32 mmio_read32(UINT64 a) { return *(volatile UINT32 *)a; }
static inline void mmio_write32(UINT64 a, UINT32 v) { *(volatile UINT32 *)a = v; }
#define READ_CR(n) ({ UINT64 _v; __asm__ volatile("mov %%cr" #n ", %0" : "=r"(_v)); _v; })

/* ---- lib.c: memory/string helpers, printf, TSC; uart.c: serial console ---- */
void *memcpy(void *d, const void *s, UINTN n);
void *memmove(void *d, const void *s, UINTN n);
void *memset(void *d, int c, UINTN n);
int memcmp(const void *a, const void *b, UINTN n);
UINTN strlen(const char *s);
int guid_eq(const EFI_GUID *a, const EFI_GUID *b);
UINTN wcslen(const CHAR16 *s);
int tolower_a(int c);

extern int g_debug;          /* 0 off, 1 trace BS/protocol calls, 2 also high-frequency calls */
extern int g_ascii;          /* map non-ASCII console output to ASCII */
extern int g_bs_active;      /* boot services available (cleared by ExitBootServices) */
extern UINT64 g_tsc_hz;
extern int g_tsc_emc;        /* g_tsc_hz was measured against the EMC timer, in this boot or the previous one */
extern UINT64 g_uart_base;   /* port number (g_uart_mmio == 0) or MMIO address */
extern int g_uart_mmio;
extern int (*g_uart_tx)(UINT8 c);   /* set: sends through it (PS4: ps4/disp uart.c); 0 = not ready, try again */
extern int g_mon_on;                /* ps4mon.c runs: uart_putc takes g_mon_lock per line */
extern volatile UINT32 g_mon_lock;

void uart_init(void);
void uart_putc(UINT8 c);     /* queues c: see uart.c */
void uart_poll(void);        /* sends what the UART takes now, never waits: call it in every wait loop */
void uart_flush(void);       /* waits until everything is on the wire */
int uart_set_sync(int on);   /* 1: flush, then no buffering; returns the old state */
int uart_getc(void);         /* -1 if no data */
int uart_tx_empty(void);
void uart_set_baud(UINT64 baud);
void kputs(const char *s);
void kprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
extern int g_quiet_uart;
#define BOOT_INFO(...) do { if (!g_quiet_uart || g_debug) kprintf(__VA_ARGS__); } while (0)
void kvprintf(const char *fmt, va_list ap);
const char *st_str(EFI_STATUS s);
#define DBG(...)  do { if (g_debug) kprintf(__VA_ARGS__); } while (0)
#define DBG2(...) do { if (g_debug > 1) kprintf(__VA_ARGS__); } while (0)

void tsc_calibrate(UINT64 mhz_override, UINT64 known_hz);
UINT64 ps4_emc_tsc_hz(void);     /* emc_tsc.c: TSC Hz from the PS4 southbridge timer, 0 = none */
UINT64 tsc_us(UINT64 us);        /* microseconds -> TSC ticks */
void udelay(UINT64 us);
UINT32 pci_cfg_read32(UINT32 bus, UINT32 dev, UINT32 fn, UINT32 reg);
void pci_cfg_write32(UINT32 bus, UINT32 dev, UINT32 fn, UINT32 reg, UINT32 val);
NORETURN void halt_forever(void);

/* ---- stub.c ---- */
extern UINT64 g_map_limit;   /* end of the identity map */
extern UINT64 g_uc_alias;    /* uncached alias of physical 0 (0: none, use the identity map) */
/* Memory type of [start, end) in the identity map, 2 MiB granular: UC (MMIO) or
 * write-through (RAM that a device reads without snooping the CPU caches). */
void paging_set_cache(UINT64 start, UINT64 end, int uncached);
void paging_activate(void);  /* load the stub's identity map into CR3 */

/* ---- entry.S ---- */
typedef struct { UINT64 regs[12]; UINT8 xmm[10 * 16]; UINT32 mxcsr, fcw; } __attribute__((aligned(16))) jmp_buf_t;
int stub_setjmp(jmp_buf_t *jb) __attribute__((returns_twice));
NORETURN void stub_longjmp(jmp_buf_t *jb, int v);
extern char isr_base[];      /* 32 exception stubs, 16 bytes apart */
void isr_spurious(void);
extern UINT64 gdt[5];
extern char entry64[], __bss_start[], __bss_end[], _pm_end[], stack_bottom[];
extern const EFI_GUID warmboot_guid;
void warmboot_enter(const UINT8 *bp);
int warmboot_intact(const UINT8 *bp);
UINT64 warmboot_tsc_hz(void);           /* 0 on a cold boot */
UINT64 warmboot_usb_disks(UINTN controller);    /* 0 on a cold boot */
void warmboot_save_usb_disks(UINTN controller, UINT64 ports);
const char *warmboot_prepare(const UINT8 *bp, const char *cmd, UINT64 rd, UINT64 rd_size);
void warmboot_map(UINT64 virtual_jump);
UINT64 warmboot_jump_address(void);
int warmboot_ready(void);
int warmboot_reset(EFI_STATUS status, UINTN size, const void *data);
int warmboot_park_aps(void);
#define IMAGE_START ((UINT64)(UINTN)entry64 - 0x200)   /* actual load address of the pm part */

/* ---- mem.c ---- */
typedef struct { UINT64 addr, size; UINT32 type; } __attribute__((packed)) e820_entry_t;
extern UINT64 g_map_key;
void mm_init(const e820_entry_t *e, UINTN n, UINT64 limit);
void mm_reserve(UINT64 start, UINT64 end, UINT32 type);
UINT64 mm_conventional_bytes(UINT64 start, UINT64 end);   /* EfiConventionalMemory bytes in [start, end) */
void mm_claim(UINT64 start, UINT64 end, UINT32 type);    /* only its EfiConventionalMemory parts */
EFI_STATUS mm_alloc_pages(UINT32 how, UINT32 type, UINTN pages, EFI_PHYSICAL_ADDRESS *addr);
EFI_STATUS mm_alloc_pages_high(UINT32 type, UINTN pages, EFI_PHYSICAL_ADDRESS *addr);
EFI_STATUS mm_free_pages(EFI_PHYSICAL_ADDRESS addr, UINTN pages);
EFI_STATUS mm_alloc_pool(UINT32 type, UINTN size, void **buf);
EFI_STATUS mm_free_pool(void *buf);
void *bs_alloc(UINTN size);   /* zeroed BootServicesData pool, NULL on failure */
/* Highest free block of `size` bytes containing none of the (sorted) pages pfn[0..n). */
UINT64 mm_find_free_avoiding(UINT64 size, const UINT32 *pfn, UINTN n);

/* ---- scatter.c ---- */
extern UINT32 g_scatter_id;
extern int g_scatter;       /* cmdline scatter=<set id> */
void scatter_gather(const e820_entry_t *e820, UINTN n820, UINT64 *rd, UINT64 *rd_size);
void mm_dump(void);
EFI_STATUS EFIAPI efi_get_memory_map(UINTN *size, EFI_MEMORY_DESCRIPTOR *map, UINTN *key, UINTN *dsize, UINT32 *ver);

/* ---- bs.c ---- */
extern EFI_SYSTEM_TABLE g_st;
extern EFI_BOOT_SERVICES g_bs;
extern EFI_TPL g_tpl;
void bs_init(void);
EFI_STATUS EFIAPI efi_install_protocol(EFI_HANDLE *h, EFI_GUID *g, UINT32 type, void *iface);
EFI_STATUS EFIAPI efi_uninstall_protocol(EFI_HANDLE h, EFI_GUID *g, void *iface);
EFI_STATUS EFIAPI efi_handle_protocol(EFI_HANDLE h, EFI_GUID *g, void **iface);
EFI_STATUS EFIAPI efi_locate_device_path(EFI_GUID *g, EFI_DEVICE_PATH **dp, EFI_HANDLE *dev);
EFI_STATUS EFIAPI efi_install_config_table(EFI_GUID *g, void *table);
EFI_STATUS EFIAPI efi_create_event(UINT32 type, EFI_TPL tpl, EFI_EVENT_NOTIFY fn, void *ctx, EFI_EVENT *ev);
EFI_STATUS EFIAPI efi_signal_event(EFI_EVENT ev);
EFI_STATUS EFIAPI efi_free_pool(void *buf);
void close_protocols_for_agent(EFI_HANDLE agent);
int handle_valid(EFI_HANDLE h);
void *handle_find(EFI_HANDLE h, const EFI_GUID *g);
void events_poll(void);
void signal_group(const EFI_GUID *group);
UINT32 crc32(const void *data, UINTN len);
void table_crc(EFI_TABLE_HEADER *h, UINTN size);

/* ---- image.c ---- */
EFI_STATUS EFIAPI efi_load_image(BOOLEAN policy, EFI_HANDLE parent, EFI_DEVICE_PATH *dp, void *src, UINTN size,
                                 EFI_HANDLE *ih);
EFI_STATUS EFIAPI efi_start_image(EFI_HANDLE ih, UINTN *exit_size, CHAR16 **exit_data);
EFI_STATUS EFIAPI efi_exit(EFI_HANDLE ih, EFI_STATUS st, UINTN size, CHAR16 *data);
EFI_STATUS EFIAPI efi_unload_image(EFI_HANDLE ih);
EFI_STATUS image_set_load_options(EFI_HANDLE ih, const void *data, UINTN size);
EFI_HANDLE image_init_self(void);
const char *image_name_for(UINT64 addr, UINT64 *off);
UINTN dp_size(const EFI_DEVICE_PATH *dp);    /* including the end node */
static inline UINT16 dp_len(const EFI_DEVICE_PATH *n) { return (UINT16)(n->Length[0] | (n->Length[1] << 8)); }
static inline int dp_is_end(const EFI_DEVICE_PATH *n) { return n->Type == DP_END && n->SubType == DP_END_ENTIRE; }
static inline EFI_DEVICE_PATH *dp_next(const EFI_DEVICE_PATH *n) { return (EFI_DEVICE_PATH *)((UINT8 *)n + dp_len(n)); }

/* ---- console.c ---- */
extern EFI_SIMPLE_TEXT_INPUT_PROTOCOL g_conin;
extern EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL g_conout;
extern EFI_HANDLE g_con_handle;
void con_init(void);
void con_poll(void);
#define SCAN_NULL      0x00
#define SCAN_UP        0x01
#define SCAN_DOWN      0x02
#define SCAN_RIGHT     0x03
#define SCAN_LEFT      0x04
#define SCAN_HOME      0x05
#define SCAN_END       0x06
#define SCAN_INSERT    0x07
#define SCAN_DELETE    0x08
#define SCAN_PAGE_UP   0x09
#define SCAN_PAGE_DOWN 0x0A
#define SCAN_F1        0x0B     /* F1..F10 = 0x0B..0x14 */
#define SCAN_F10       0x14
#define SCAN_F11       0x15
#define SCAN_F12       0x16
#define SCAN_ESC       0x17
#define CHAR_BACKSPACE       0x08
#define CHAR_TAB             0x09
#define CHAR_LINEFEED        0x0A
#define CHAR_CARRIAGE_RETURN 0x0D
#define EFI_SERIAL_IO_PROTOCOL_REVISION       0x00010000
#define EFI_SERIAL_DATA_TERMINAL_READY        0x0001
#define EFI_SERIAL_REQUEST_TO_SEND            0x0002
#define EFI_SERIAL_CLEAR_TO_SEND              0x0010
#define EFI_SERIAL_DATA_SET_READY             0x0020
#define EFI_SERIAL_RING_INDICATE              0x0040
#define EFI_SERIAL_CARRIER_DETECT             0x0080
#define EFI_SERIAL_INPUT_BUFFER_EMPTY         0x0100
#define EFI_SERIAL_OUTPUT_BUFFER_EMPTY        0x0200
#define EFI_SERIAL_HARDWARE_LOOPBACK_ENABLE   0x1000
#define EFI_SERIAL_SOFTWARE_LOOPBACK_ENABLE   0x2000
#define EFI_SERIAL_HARDWARE_FLOW_CONTROL_ENABLE 0x4000
enum { DefaultParity, NoParity, EvenParity, OddParity, MarkParity, SpaceParity };
enum { DefaultStopBits, OneStopBit, OneFiveStopBits, TwoStopBits };

/* ---- fs.c ---- */
extern EFI_HANDLE g_vol_handle;
extern EFI_DEVICE_PATH *g_vol_dp;
EFI_STATUS fs_init(const UINT8 *cpio, UINT64 size);
EFI_STATUS fs_add_file(const char *path, const UINT8 *data, UINT64 size);
UINT64 unxz_size(const UINT8 *in, UINT64 n);
EFI_STATUS unxz(const UINT8 *in, UINT64 n, UINT8 **out, UINT64 *out_size);
int fs_exists(const char *path);

/* ---- fatfs.c: GPT/MBR/superfloppy + FAT32 & exFAT read-only WIM loader ---- */
typedef struct blkdev blkdev_t;
struct blkdev {
    UINT64 block_count;
    UINT32 block_size;
    UINT32 max_blocks;          /* max blocks per read_blocks() call */
    int (*read_blocks)(blkdev_t *dev, UINT64 lba, UINT32 count, void *buf);
    void *ctx;
};
EFI_STATUS fatfs_load_wim(blkdev_t *dev, const char *const *paths,
                          UINT8 **out_buf, UINT64 *out_size,
                          const char **out_matched_path);
EFI_STATUS fat_sfs_install(EFI_HANDLE handle, EFI_BLOCK_IO_PROTOCOL *block, EFI_DISK_IO_PROTOCOL *disk);
EFI_STATUS fat_sfs_uninstall(EFI_HANDLE handle);
EFI_STATUS storage_init(EFI_HANDLE image_handle);
EFI_STATUS storage_connect_all(void);
EFI_STATUS bootmgr_run_variable_entries(EFI_HANDLE parent, UINTN *attempted);
EFI_STATUS bootmgr_run_filesystem_fallback(EFI_HANDLE parent, const char *path,
                                           const void *load_options, UINTN load_options_size,
                                           UINTN *attempted);

/* ---- rt.c ---- */
extern EFI_RUNTIME_SERVICES g_rt;
void rt_init(void);
void rt_exit_boot_services(void);
NORETURN void rt_reset(UINT32 type);
#define EFI_VARIABLE_NON_VOLATILE                          0x01
#define EFI_VARIABLE_BOOTSERVICE_ACCESS                    0x02
#define EFI_VARIABLE_RUNTIME_ACCESS                        0x04
#define EFI_VARIABLE_HARDWARE_ERROR_RECORD                 0x08
#define EFI_VARIABLE_AUTHENTICATED_WRITE_ACCESS            0x10
#define EFI_VARIABLE_TIME_BASED_AUTHENTICATED_WRITE_ACCESS 0x20
#define EFI_VARIABLE_APPEND_WRITE                          0x40
#define EFI_VARIABLE_ENHANCED_AUTHENTICATED_ACCESS         0x80
enum { EfiResetCold, EfiResetWarm, EfiResetShutdown, EfiResetPlatformSpecific };
#define EFI_UNSPECIFIED_TIMEZONE 0x07FF
#define EFI_TIME_ADJUST_DAYLIGHT 0x01
#define EFI_TIME_IN_DAYLIGHT     0x02

/* ---- gop.c ---- */
#define GUID_GOP            {0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}}
extern const EFI_GUID gGopGuid;
extern EFI_GRAPHICS_OUTPUT_PROTOCOL g_gop;   /* Mode == NULL: no display */
extern EFI_HANDLE g_gop_handle;
void gop_probe(void);        /* after mm_init: find a display, set it up, reserve its memory */
void gop_install(void);      /* after con_init: install GOP (own handle + console handle) */
void gop_setup(UINT64 fb, UINT32 width, UINT32 height, UINT32 pitch);   /* 32-bit BGRX */
extern UINT32 g_gop_width, g_gop_height;     /* cmdline gop=WxH (QEMU DISPI mode), 0 = 1024x768 */

/* ---- ps4.c: PS4 platform (ps4/disp display + UART drivers) ---- */
extern UINT32 g_ps4_sb;      /* Sony southbridge PCI id at 0:20.4, 0 = not a PS4 */
UINT32 ps4_detect(void);     /* before setup_paging(): sets g_ps4_sb */
void ps4_init(const char *cmdline, const UINT8 *boot_params);   /* after uart_init(): console via ps4/disp uart.c */
void ps4_report(void);
void ps4_quiesce_dma(void);  /* inherited southbridge/HDA DMA, independent of GOP */
int ps4_warm_quiesce(void);
void ps4_warm_reset(void);   /* cold reset through the EMC; returns if it did not happen */
void platform_probe(const UINT8 *rsdp);   /* probe.c: legacy timers, FADT/MADT, CPUID */
const UINT8 *platform_publish_hpet(const UINT8 *rsdp);  /* hpet.c: the RSDP for the OS, with a checked HPET if there is one */
int ps4_gop_probe(UINT8 *pci_dev, UINT8 *pci_fn);   /* display bring-up + gop_setup(), 0 = no display */
void ps4_exit_report(void);  /* ExitBootServices: display/GPU register dump on the UART */
void ps4_mon_probe(UINT64 fb, UINT64 fb_size, UINT32 pitch);   /* option "mon": ps4mon.c */
void ps4_emc_reset(UINT32 type);    /* ResetSystem before ExitBootServices: EMC power-off/reset, returns on failure */
UINT64 ps4_emc_doorbell(void);      /* where a write makes the EMC take a request, 0 = unknown */
int acpi_hide_s5(const UINT8 *rsdp);    /* probe.c: rename \_S5 in the DSDT/SSDTs, returns how many */
int cmos_rtc_absent(void);                  /* probe.c: nothing answers on ports 0x70/0x71 */
int acpi_mark_no_rtc(const UINT8 *rsdp);    /* probe.c: tell the OS that there is no CMOS RTC, returns how many FADTs */
int acpi_set_reset_register(const UINT8 *rsdp, UINT64 address, UINT8 value);    /* probe.c: returns how many FADTs */
#define MAX_XHCI_CONTROLLERS 8U
typedef struct {
    char name[48];
    UINT64 base;
} xhci_ctrl_t;
EFI_STATUS usb_diag(int warm);    /* USB power, BIOS handover and initial xHCI reset */
UINTN usb_xhci_list(const xhci_ctrl_t **out);   /* usbdiag.c: discovered xHCI controllers */
EFI_STATUS usb_xhci_reset(const char *name, UINT64 op);
EFI_STATUS usbboot_load_wim(const char *wim_path); /* usbboot.c: direct USB 3.0 boot.wim load */
EFI_STATUS usbboot_load_image(const char *path, int ramimg); /* usbboot.c: boot.wim or LiberNT-ram.img */
EFI_STATUS usbboot_expose_block_io(void);          /* usbboot.c: expose USB disks via EFI_BLOCK_IO_PROTOCOL */
EFI_STATUS usbboot_shutdown(void);                 /* HCRST live xHCI controllers at ExitBootServices */
void ahci_diag(void);        /* ahcidiag.c: Baikal SATA PHY init and AHCI report */
void sdhci_diag(void);       /* sdhcidiag.c: BT/WLAN power on (ICC), Baikal SD host register report */
void gbe_diag(void);         /* gbediag.c: read-only Baikal Gigabit Ethernet register report */

/* ---- scr.c: on-screen console (UART output mirrored on the GOP framebuffer) ---- */
extern UINT32 g_scr_scale;   /* cmdline fontscale=N, 0 = from the resolution */
extern int g_scr_disabled;   /* cmdline noscreen */
void scr_putc(UINT8 c);      /* from uart_putc: buffered before scr_init, drawn after, dropped after scr_stop */
void scr_init(void);         /* after gop_probe: start drawing (if there is a GOP), replay the buffer */
void scr_off(void);          /* no display: stop buffering */
void scr_stop(void);         /* ExitBootServices: the OS owns the framebuffer now */
void scr_repaint(void);      /* the framebuffer was cleared behind our back (GOP SetMode) */
void scr_alert(void);        /* the following text is white on red */
void scr_panic(void);        /* exception handler: red report area, also after ExitBootServices */

#endif
