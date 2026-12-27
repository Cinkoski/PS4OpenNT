/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * shim.c - weak fakes for everything in stub.h, so a unit test links only the
 * modules it lists. Real module definitions (strong) override these.
 */
#include "shim.h"

#pragma clang diagnostic ignored "-Wunused-parameter"

#define WEAK __attribute__((weak))
#define UNEXP(proto) WEAK proto { fprintf(stderr, "unexpected call: %s\n", __func__); abort(); }

WEAK UINTN strlen(const char *s)
{
    const char *p = s;
    while (*p)
        ++p;
    return (UINTN)(p - s);
}

int unit_failures, unit_checks;

/* ------------------------------------------------------------ globals ---- */
WEAK int g_debug;
WEAK int g_ascii;
WEAK int g_bs_active;
WEAK UINT64 g_tsc_hz;
WEAK UINT64 g_uart_base = 0x3f8;
WEAK int g_uart_mmio;
WEAK int g_quiet_uart;
WEAK UINT64 g_map_key;
WEAK EFI_SYSTEM_TABLE g_st;
WEAK EFI_BOOT_SERVICES g_bs;
WEAK EFI_TPL g_tpl = TPL_APPLICATION;
WEAK EFI_RUNTIME_SERVICES g_rt;
WEAK EFI_SIMPLE_TEXT_INPUT_PROTOCOL g_conin;
WEAK EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL g_conout;
WEAK EFI_HANDLE g_con_handle;
WEAK EFI_HANDLE g_vol_handle;
WEAK EFI_DEVICE_PATH *g_vol_dp;
WEAK UINT64 gdt[5];
WEAK char isr_base[32 * 16];
WEAK char entry64[16], __bss_start[16], __bss_end[16], _pm_end[16], stack_bottom[16];

WEAK const EFI_GUID gLoadedImageGuid = GUID_LOADED_IMAGE, gLoadedImageDpGuid = GUID_LOADED_IMAGE_DP,
    gDevicePathGuid = GUID_DEVICE_PATH, gBlockIoGuid = GUID_BLOCK_IO, gDiskIoGuid = GUID_DISK_IO,
    gDriverBindingGuid = GUID_DRIVER_BINDING, gPartitionInfoGuid = GUID_PARTITION_INFO,
    gSfsGuid = GUID_SFS, gFileInfoGuid = GUID_FILE_INFO, gFsInfoGuid = GUID_FS_INFO,
    gFsLabelGuid = GUID_FS_LABEL, gTextInGuid = GUID_TEXT_IN, gTextOutGuid = GUID_TEXT_OUT,
    gSerialIoGuid = GUID_SERIAL_IO;

__attribute__((constructor)) static void unit_ctor(void)
{
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    UINT64 t0 = rdtsc();
    do clock_gettime(CLOCK_MONOTONIC, &b);
    while ((b.tv_sec - a.tv_sec) * 1000000000L + (b.tv_nsec - a.tv_nsec) < 20000000L);
    UINT64 ns = (b.tv_sec - a.tv_sec) * 1000000000L + (b.tv_nsec - a.tv_nsec);
    if (!g_tsc_hz)
        g_tsc_hz = (rdtsc() - t0) * 1000000000ULL / ns;
    setvbuf(stderr, NULL, _IOLBF, 0);
}

/* ------------------------------------------------------- test helpers ---- */
int unit_report(void)
{
    const char *n = getenv("UNIT_NAME");
    fprintf(stderr, "%s: %d checks, %d failed\n", n ? n : "unit", unit_checks, unit_failures);
    return unit_failures ? 1 : 0;
}

void *unit_read_file(const char *path, UINTN *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "unit_read_file: %s: %s\n", path, strerror(errno)); abort(); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *p = malloc(n ? n : 1);
    if (!p || fread(p, 1, n, f) != (size_t)n) { fprintf(stderr, "unit_read_file: %s: short read\n", path); abort(); }
    fclose(f);
    if (size) *size = n;
    return p;
}

const char *unit_path(const char *env, const char *rel)
{
    static char buf[8][4096];
    static int i;
    const char *base = getenv(env);
    char *b = buf[i++ & 7];
    snprintf(b, sizeof buf[0], "%s/%s", base ? base : ".", rel);
    return b;
}

int unit_exists(const char *path) { return access(path, R_OK) == 0; }

/* --------------------------------------------------------------- UART ---- */
char unit_out[UNIT_OUT_MAX + 1];
UINTN unit_out_len;
char unit_log[UNIT_OUT_MAX + 1];
UINTN unit_log_len;
UINT64 unit_baud = 115200;
static UINT8 in_q[1 << 16];
static UINTN in_head, in_tail;

void unit_out_reset(void) { unit_out_len = 0; unit_out[0] = 0; }
void unit_log_reset(void) { unit_log_len = 0; unit_log[0] = 0; }
void unit_in_push(const void *p, UINTN n)
{
    for (UINTN i = 0; i < n; i++) {
        if (in_tail - in_head >= sizeof in_q) { fprintf(stderr, "unit_in_push: overflow\n"); abort(); }
        in_q[in_tail++ % sizeof in_q] = ((const UINT8 *)p)[i];
    }
}
UINTN unit_in_pending(void) { return in_tail - in_head; }

WEAK void uart_init(void) {}
WEAK void uart_putc(UINT8 c)
{
    if (unit_out_len >= UNIT_OUT_MAX) { fprintf(stderr, "unit_out overflow\n"); abort(); }
    unit_out[unit_out_len++] = (char)c;
    unit_out[unit_out_len] = 0;
}
WEAK int uart_getc(void) { return in_head == in_tail ? -1 : in_q[in_head++ % sizeof in_q]; }
WEAK int uart_tx_empty(void) { return 1; }
WEAK void uart_poll(void) {}
WEAK void uart_flush(void) {}
WEAK int uart_set_sync(int on) { return on; }
WEAK void uart_set_baud(UINT64 baud) { unit_baud = baud; }

/* ------------------------------------------------------------- printf ---- */
static void log_str(const char *s, size_t n)
{
    if (!getenv("UNIT_QUIET"))
        fwrite(s, 1, n, stderr);
    for (size_t i = 0; i < n && unit_log_len < UNIT_OUT_MAX; i++)
        unit_log[unit_log_len++] = s[i];
    unit_log[unit_log_len] = 0;
}

/* Same conversions as lib.c's kvprintf plus %pG (EFI_GUID *) and %pW (CHAR16 *). */
WEAK void kvprintf(const char *fmt, va_list ap)
{
    char out[8192];
    size_t o = 0;
#define PUT(s, n) do { size_t _n = (n); if (o + _n >= sizeof out) { log_str(out, o); o = 0; } \
    if (_n >= sizeof out) log_str((s), _n); else { memcpy(out + o, (s), _n); o += _n; } } while (0)
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { PUT(p, 1); continue; }
        const char *start = p++;
        char spec[32];
        size_t sl = 0;
        spec[sl++] = '%';
        while (*p && strchr("-0+ #", *p)) spec[sl++] = *p++;
        int width = -1, prec = -1;
        if (*p == '*') { width = va_arg(ap, int); p++; spec[sl++] = '*'; }
        else while (*p >= '0' && *p <= '9') spec[sl++] = *p++;
        if (*p == '.') {
            spec[sl++] = *p++;
            if (*p == '*') { prec = va_arg(ap, int); p++; spec[sl++] = '*'; }
            else while (*p >= '0' && *p <= '9') spec[sl++] = *p++;
        }
        int lng = 0;
        while (*p && strchr("hlzjt", *p)) { if (*p != 'h') lng = 1; p++; }
        char tmp[512];
        int n = 0;
        char c = *p;
        if (!c) { PUT(start, strlen(start)); break; }
        if (c == 'p' && (p[1] == 'G' || p[1] == 'W')) {
            p++;
            if (*p == 'G') {
                const EFI_GUID *g = va_arg(ap, const EFI_GUID *);
                n = g ? snprintf(tmp, sizeof tmp, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                                 g->Data1, g->Data2, g->Data3, g->Data4[0], g->Data4[1], g->Data4[2],
                                 g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7])
                      : snprintf(tmp, sizeof tmp, "(null)");
            } else {
                const CHAR16 *w = va_arg(ap, const CHAR16 *);
                if (!w) n = snprintf(tmp, sizeof tmp, "(null)");
                else for (; *w && n < (int)sizeof tmp - 1; w++) tmp[n++] = *w < 0x80 ? (char)*w : '?';
            }
            PUT(tmp, (size_t)n);
            continue;
        }
        spec[sl++] = lng && strchr("diuxXo", c) ? 'l' : 0;
        if (!spec[sl - 1]) sl--;
        spec[sl++] = c;
        spec[sl] = 0;
#define FMT(arg) (width >= 0 && prec >= 0 ? snprintf(tmp, sizeof tmp, spec, width, prec, arg) : \
                  width >= 0 ? snprintf(tmp, sizeof tmp, spec, width, arg) : \
                  prec >= 0 ? snprintf(tmp, sizeof tmp, spec, prec, arg) : snprintf(tmp, sizeof tmp, spec, arg))
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-nonliteral"
        switch (c) {
        case 'd': case 'i':
            if (lng) n = FMT(va_arg(ap, long)); else n = FMT(va_arg(ap, int));
            break;
        case 'u': case 'x': case 'X': case 'o':
            if (lng) n = FMT(va_arg(ap, unsigned long)); else n = FMT(va_arg(ap, unsigned));
            break;
        case 'c': n = FMT(va_arg(ap, int)); break;
        case 'p': n = FMT(va_arg(ap, void *)); break;
        case 's': { const char *s = va_arg(ap, const char *); n = FMT(s ? s : "(null)"); break; }
        case '%': tmp[0] = '%'; n = 1; break;
        default: n = snprintf(tmp, sizeof tmp, "%%%c", c); break;
        }
#pragma clang diagnostic pop
        if (n > (int)sizeof tmp - 1) n = sizeof tmp - 1;
        if (n > 0) PUT(tmp, (size_t)n);
    }
    if (o) log_str(out, o);
#undef PUT
#undef FMT
}

WEAK void kprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    kvprintf(fmt, ap);
    va_end(ap);
}

WEAK void kputs(const char *s) { log_str(s, strlen(s)); }

/* ------------------------------------------------------- real helpers ---- */
WEAK int guid_eq(const EFI_GUID *a, const EFI_GUID *b) { return memcmp(a, b, sizeof *a) == 0; }
WEAK UINTN wcslen(const CHAR16 *s) { UINTN n = 0; while (s[n]) n++; return n; }
WEAK int tolower_a(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

WEAK const char *st_str(EFI_STATUS s)
{
    static const char *const err[] = {
        "SUCCESS", "LOAD_ERROR", "INVALID_PARAMETER", "UNSUPPORTED", "BAD_BUFFER_SIZE", "BUFFER_TOO_SMALL",
        "NOT_READY", "DEVICE_ERROR", "WRITE_PROTECTED", "OUT_OF_RESOURCES", "VOLUME_CORRUPTED", "VOLUME_FULL",
        "NO_MEDIA", "MEDIA_CHANGED", "NOT_FOUND", "ACCESS_DENIED", "NO_RESPONSE", "NO_MAPPING", "TIMEOUT",
        "NOT_STARTED", "ALREADY_STARTED", "ABORTED", "ICMP_ERROR", "TFTP_ERROR", "PROTOCOL_ERROR",
        "INCOMPATIBLE_VERSION", "SECURITY_VIOLATION", "CRC_ERROR", "END_OF_MEDIA", "?", "?", "END_OF_FILE",
        "INVALID_LANGUAGE", "COMPROMISED_DATA",
    };
    static const char *const warn[] = { "SUCCESS", "WARN_UNKNOWN_GLYPH", "WARN_DELETE_FAILURE",
        "WARN_WRITE_FAILURE", "WARN_BUFFER_TOO_SMALL", "WARN_STALE_DATA" };
    UINTN c = s & ~0x8000000000000000ULL;
    if (EFI_ERROR(s)) return c && c < ARRAY_SIZE(err) ? err[c] : "ERROR(?)";
    return c < ARRAY_SIZE(warn) ? warn[c] : "WARN(?)";
}

WEAK UINT32 crc32(const void *data, UINTN len)
{
    UINT32 c = 0xffffffff;
    for (UINTN i = 0; i < len; i++) {
        c ^= ((const UINT8 *)data)[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xedb88320 & -(c & 1));
    }
    return ~c;
}
WEAK void table_crc(EFI_TABLE_HEADER *h, UINTN size) { h->CRC32 = 0; h->CRC32 = crc32(h, size); }

WEAK UINTN dp_size(const EFI_DEVICE_PATH *dp)
{
    const EFI_DEVICE_PATH *n = dp;
    while (!dp_is_end(n)) {
        if (dp_len(n) < 4) { fprintf(stderr, "dp_size: bad node\n"); abort(); }
        n = dp_next(n);
    }
    return (UINTN)((const UINT8 *)n - (const UINT8 *)dp) + dp_len(n);
}

/* --------------------------------------------------------- TSC, misc ---- */
WEAK void tsc_calibrate(UINT64 mhz, UINT64 known_hz) { (void)known_hz; if (mhz) g_tsc_hz = mhz * 1000000; }
WEAK UINT64 tsc_us(UINT64 us) { return us * (g_tsc_hz / 1000000); }
WEAK void udelay(UINT64 us) { (void)us; }
WEAK UINT32 pci_cfg_read32(UINT32 b, UINT32 d, UINT32 f, UINT32 r) { (void)b; (void)d; (void)f; (void)r; return ~0u; }
WEAK NORETURN void halt_forever(void) { fprintf(stderr, "halt_forever\n"); abort(); }
WEAK NORETURN void rt_reset(UINT32 type) { fprintf(stderr, "rt_reset(%u)\n", type); abort(); }
WEAK void ps4_emc_reset(UINT32 type) { (void)type; }
WEAK void events_poll(void) {}
WEAK void con_poll(void) {}
WEAK void signal_group(const EFI_GUID *g) { (void)g; }
WEAK const char *image_name_for(UINT64 addr, UINT64 *off) { (void)addr; if (off) *off = 0; return NULL; }

UNEXP(void isr_spurious(void))
UNEXP(void mm_init(const e820_entry_t *e, UINTN n, UINT64 limit))
UNEXP(void mm_reserve(UINT64 s, UINT64 e, UINT32 t))
UNEXP(void mm_dump(void))
UNEXP(EFI_STATUS EFIAPI efi_get_memory_map(UINTN *s, EFI_MEMORY_DESCRIPTOR *m, UINTN *k, UINTN *d, UINT32 *v))
UNEXP(void bs_init(void))
UNEXP(EFI_STATUS EFIAPI efi_install_config_table(EFI_GUID *g, void *t))
UNEXP(EFI_STATUS EFIAPI efi_load_image(BOOLEAN p, EFI_HANDLE par, EFI_DEVICE_PATH *dp, void *src, UINTN sz, EFI_HANDLE *ih))
UNEXP(EFI_STATUS EFIAPI efi_start_image(EFI_HANDLE ih, UINTN *es, CHAR16 **ed))
UNEXP(EFI_STATUS EFIAPI efi_exit(EFI_HANDLE ih, EFI_STATUS st, UINTN sz, CHAR16 *d))
UNEXP(EFI_STATUS EFIAPI efi_unload_image(EFI_HANDLE ih))
UNEXP(EFI_HANDLE image_init_self(void))
UNEXP(void con_init(void))
UNEXP(EFI_STATUS fs_init(const UINT8 *cpio, UINT64 size))
UNEXP(EFI_STATUS fs_add_file(const char *path, const UINT8 *data, UINT64 size))
UNEXP(int fs_exists(const char *path))
UNEXP(EFI_STATUS fatfs_load_wim(blkdev_t *dev, const char *const *paths, UINT8 **out_buf, UINT64 *out_size, const char **out_matched_path))
UNEXP(EFI_STATUS fat_sfs_install(EFI_HANDLE h, EFI_BLOCK_IO_PROTOCOL *b, EFI_DISK_IO_PROTOCOL *d))
UNEXP(EFI_STATUS fat_sfs_uninstall(EFI_HANDLE h))
UNEXP(EFI_STATUS storage_init(EFI_HANDLE h))
UNEXP(EFI_STATUS storage_connect_all(void))
UNEXP(UINTN usb_xhci_list(const xhci_ctrl_t **out))
UNEXP(EFI_STATUS usbboot_load_wim(const char *wim_path))
UNEXP(EFI_STATUS usbboot_load_image(const char *path, int ramimg))
UNEXP(EFI_STATUS usbboot_shutdown(void))
UNEXP(void rt_init(void))
UNEXP(void rt_exit_boot_services(void))

/* --------------------------------------------------------- pool/pages ---- */
static UINTN pool_live;
UINTN unit_pool_outstanding(void) { return pool_live; }

WEAK EFI_STATUS mm_alloc_pool(UINT32 type, UINTN size, void **buf)
{
    (void)type;
    if (!buf) return EFI_INVALID_PARAMETER;
    *buf = malloc(size ? size : 1);
    if (!*buf) return EFI_OUT_OF_RESOURCES;
    pool_live++;
    return EFI_SUCCESS;
}
WEAK EFI_STATUS mm_free_pool(void *buf)
{
    if (!buf) return EFI_INVALID_PARAMETER;
    pool_live--;
    free(buf);
    return EFI_SUCCESS;
}
WEAK EFI_STATUS EFIAPI efi_free_pool(void *buf) { return mm_free_pool(buf); }
WEAK void *bs_alloc(UINTN size)
{
    void *p;
    if (mm_alloc_pool(EfiBootServicesData, size, &p)) return NULL;
    memset(p, 0, size);
    return p;
}

WEAK EFI_STATUS mm_alloc_pages(UINT32 how, UINT32 type, UINTN pages, EFI_PHYSICAL_ADDRESS *addr)
{
    (void)type;
    if (!addr || !pages) return EFI_INVALID_PARAMETER;
    size_t len = pages * EFI_PAGE_SIZE;
    int fl = MAP_PRIVATE | MAP_ANONYMOUS;
    void *hint = NULL;
    if (how == AllocateAddress) { hint = (void *)*addr; fl |= MAP_FIXED_NOREPLACE; }
    else if (how == AllocateMaxAddress && *addr < 0x100000000ULL) fl |= MAP_32BIT;
    void *p = mmap(hint, len, PROT_READ | PROT_WRITE | PROT_EXEC, fl, -1, 0);
    if (p == MAP_FAILED) return how == AllocateAddress ? EFI_NOT_FOUND : EFI_OUT_OF_RESOURCES;
    if (how == AllocateAddress && p != hint) { munmap(p, len); return EFI_NOT_FOUND; }
    if (how == AllocateMaxAddress && (UINT64)p + len - 1 > *addr) { munmap(p, len); return EFI_OUT_OF_RESOURCES; }
    *addr = (EFI_PHYSICAL_ADDRESS)p;
    return EFI_SUCCESS;
}
WEAK EFI_STATUS mm_alloc_pages_high(UINT32 type, UINTN pages, EFI_PHYSICAL_ADDRESS *addr)
{ return mm_alloc_pages(AllocateAnyPages, type, pages, addr); }
WEAK EFI_STATUS mm_free_pages(EFI_PHYSICAL_ADDRESS addr, UINTN pages)
{
    if (addr & (EFI_PAGE_SIZE - 1)) return EFI_INVALID_PARAMETER;
    return munmap((void *)addr, pages * EFI_PAGE_SIZE) ? EFI_NOT_FOUND : EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_alloc_pages(UINT32 how, UINT32 type, UINTN pages, EFI_PHYSICAL_ADDRESS *a)
{ return mm_alloc_pages(how, type, pages, a); }
static EFI_STATUS EFIAPI f_free_pages(EFI_PHYSICAL_ADDRESS a, UINTN pages) { return mm_free_pages(a, pages); }
static EFI_STATUS EFIAPI f_alloc_pool(UINT32 type, UINTN size, void **buf) { return mm_alloc_pool(type, size, buf); }

/* ---------------------------------------------------------- handle DB ---- */
#define H_MAGIC 0x48414e444c45ULL
#define H_PROTS 24
struct uhandle {
    UINT64 magic;
    struct uhandle *next;
    UINTN n;
    struct { EFI_GUID g; void *iface; } p[H_PROTS];
};
static struct uhandle *handles;

WEAK int handle_valid(EFI_HANDLE h)
{
    for (struct uhandle *u = handles; u; u = u->next)
        if (u == h) return 1;
    return 0;
}

WEAK void close_protocols_for_agent(EFI_HANDLE agent) { (void)agent; }

WEAK void *handle_find(EFI_HANDLE h, const EFI_GUID *g)
{
    if (!handle_valid(h)) return NULL;
    struct uhandle *u = h;
    for (UINTN i = 0; i < u->n; i++)
        if (guid_eq(&u->p[i].g, g)) return u->p[i].iface;
    return NULL;
}

static int has_prot(struct uhandle *u, const EFI_GUID *g)
{
    for (UINTN i = 0; i < u->n; i++)
        if (guid_eq(&u->p[i].g, g)) return 1;
    return 0;
}

WEAK EFI_STATUS EFIAPI efi_install_protocol(EFI_HANDLE *h, EFI_GUID *g, UINT32 type, void *iface)
{
    if (!h || !g || type) return EFI_INVALID_PARAMETER;
    struct uhandle *u = *h;
    if (u && !handle_valid(u)) return EFI_INVALID_PARAMETER;
    if (u && has_prot(u, g)) return EFI_INVALID_PARAMETER;
    if (!u) {
        u = calloc(1, sizeof *u);
        u->magic = H_MAGIC;
        u->next = handles;
        handles = u;
    }
    if (u->n == H_PROTS) return EFI_OUT_OF_RESOURCES;
    u->p[u->n].g = *g;
    u->p[u->n++].iface = iface;
    *h = u;
    return EFI_SUCCESS;
}

WEAK EFI_STATUS EFIAPI efi_uninstall_protocol(EFI_HANDLE h, EFI_GUID *g, void *iface)
{
    if (!handle_valid(h) || !g) return EFI_INVALID_PARAMETER;
    struct uhandle *u = h;
    for (UINTN i = 0; i < u->n; i++)
        if (guid_eq(&u->p[i].g, g) && u->p[i].iface == iface) {
            u->p[i] = u->p[--u->n];
            if (!u->n) {
                struct uhandle **pp = &handles;
                while (*pp != u) pp = &(*pp)->next;
                *pp = u->next;
                free(u);
            }
            return EFI_SUCCESS;
        }
    return EFI_NOT_FOUND;
}

WEAK EFI_STATUS EFIAPI efi_handle_protocol(EFI_HANDLE h, EFI_GUID *g, void **iface)
{
    if (!g || !iface) return EFI_INVALID_PARAMETER;
    *iface = NULL;
    if (!handle_valid(h)) return EFI_INVALID_PARAMETER;
    if (!has_prot(h, g)) return EFI_UNSUPPORTED;
    *iface = handle_find(h, g);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_open_protocol(EFI_HANDLE h, EFI_GUID *g, void **iface, EFI_HANDLE agent,
                                         EFI_HANDLE ctrl, UINT32 attr)
{
    (void)agent; (void)ctrl;
    if (attr == EFI_OPEN_PROTOCOL_TEST_PROTOCOL) {
        if (!handle_valid(h) || !g) return EFI_INVALID_PARAMETER;
        return has_prot(h, g) ? EFI_SUCCESS : EFI_UNSUPPORTED;
    }
    return efi_handle_protocol(h, g, iface);
}
static EFI_STATUS EFIAPI f_close_protocol(EFI_HANDLE h, EFI_GUID *g, EFI_HANDLE a, EFI_HANDLE c)
{
    (void)a; (void)c;
    return handle_valid(h) && g && has_prot(h, g) ? EFI_SUCCESS : EFI_NOT_FOUND;
}

static UINTN collect(UINT32 type, EFI_GUID *g, EFI_HANDLE *out)
{
    UINTN n = 0;
    for (struct uhandle *u = handles; u; u = u->next)
        if (type == AllHandles || has_prot(u, g)) {
            if (out) out[n] = u;
            n++;
        }
    return n;
}

static EFI_STATUS EFIAPI f_locate_handle(UINT32 type, EFI_GUID *g, void *key, UINTN *size, EFI_HANDLE *buf)
{
    (void)key;
    if (!size || (type == ByProtocol && !g) || type == ByRegisterNotify) return EFI_INVALID_PARAMETER;
    UINTN n = collect(type, g, NULL);
    if (!n) return EFI_NOT_FOUND;
    if (*size < n * sizeof(EFI_HANDLE)) { *size = n * sizeof(EFI_HANDLE); return EFI_BUFFER_TOO_SMALL; }
    if (!buf) return EFI_INVALID_PARAMETER;
    *size = collect(type, g, buf) * sizeof(EFI_HANDLE);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_locate_handle_buffer(UINT32 type, EFI_GUID *g, void *key, UINTN *count, EFI_HANDLE **buf)
{
    (void)key;
    if (!count || !buf || (type == ByProtocol && !g) || type == ByRegisterNotify) return EFI_INVALID_PARAMETER;
    *buf = NULL;
    *count = collect(type, g, NULL);
    if (!*count) return EFI_NOT_FOUND;
    if (mm_alloc_pool(EfiBootServicesData, *count * sizeof(EFI_HANDLE), (void **)buf)) return EFI_OUT_OF_RESOURCES;
    collect(type, g, *buf);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_locate_protocol(EFI_GUID *g, void *reg, void **iface)
{
    (void)reg;
    if (!g || !iface) return EFI_INVALID_PARAMETER;
    *iface = NULL;
    for (struct uhandle *u = handles; u; u = u->next)
        if (has_prot(u, g)) { *iface = handle_find(u, g); return EFI_SUCCESS; }
    return EFI_NOT_FOUND;
}

/* Longest device-path prefix among handles that carry protocol g. */
WEAK EFI_STATUS EFIAPI efi_locate_device_path(EFI_GUID *g, EFI_DEVICE_PATH **dp, EFI_HANDLE *dev)
{
    if (!g || !dp || !*dp || !dev) return EFI_INVALID_PARAMETER;
    const EFI_GUID dpg = GUID_DEVICE_PATH;
    struct uhandle *best = NULL;
    UINTN best_len = 0;
    int found = 0;
    for (struct uhandle *u = handles; u; u = u->next) {
        EFI_DEVICE_PATH *hdp = handle_find(u, &dpg);
        if (!hdp || !has_prot(u, g)) continue;
        UINTN plen = dp_size(hdp) - 4;
        if (plen > dp_size(*dp) - 4 || memcmp(hdp, *dp, plen)) continue;
        /* the prefix must end at a node boundary of *dp */
        const EFI_DEVICE_PATH *n = *dp;
        while ((UINTN)((const UINT8 *)n - (const UINT8 *)*dp) < plen) n = dp_next(n);
        if ((UINTN)((const UINT8 *)n - (const UINT8 *)*dp) != plen) continue;
        if (!found || plen > best_len) { best = u; best_len = plen; found = 1; }
    }
    if (!found) return EFI_NOT_FOUND;
    *dev = best;
    *dp = (EFI_DEVICE_PATH *)((UINT8 *)*dp + best_len);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_install_multi(EFI_HANDLE *h, ...)
{
    __builtin_ms_va_list ap;
    __builtin_ms_va_start(ap, h);
    EFI_STATUS st = EFI_SUCCESS;
    for (;;) {
        EFI_GUID *g = __builtin_va_arg(ap, EFI_GUID *);
        if (!g) break;
        void *iface = __builtin_va_arg(ap, void *);
        if ((st = efi_install_protocol(h, g, 0, iface))) break;
    }
    __builtin_ms_va_end(ap);
    return st;
}

static EFI_STATUS EFIAPI f_uninstall_multi(EFI_HANDLE h, ...)
{
    __builtin_ms_va_list ap;
    __builtin_ms_va_start(ap, h);
    EFI_STATUS st = EFI_SUCCESS;
    for (;;) {
        EFI_GUID *g = __builtin_va_arg(ap, EFI_GUID *);
        if (!g) break;
        void *iface = __builtin_va_arg(ap, void *);
        if ((st = efi_uninstall_protocol(h, g, iface))) break;
    }
    __builtin_ms_va_end(ap);
    return st;
}

static EFI_STATUS EFIAPI f_reinstall(EFI_HANDLE h, EFI_GUID *g, void *old, void *new)
{
    EFI_STATUS st = efi_uninstall_protocol(h, g, old);
    return st ? st : efi_install_protocol(&h, g, 0, new);
}

static EFI_STATUS EFIAPI f_connect(EFI_HANDLE c, EFI_HANDLE *d, EFI_DEVICE_PATH *r, BOOLEAN rec)
{
    (void)d; (void)r; (void)rec;
    return handle_valid(c) ? EFI_SUCCESS : EFI_INVALID_PARAMETER;
}

/* ------------------------------------------------------------- events ---- */
#define E_MAGIC 0x4556454e54ULL
struct uevent {
    UINT64 magic;
    UINT32 type;
    EFI_TPL tpl;
    EFI_EVENT_NOTIFY fn;
    void *ctx;
    int signaled;
    UINT64 deadline, period;   /* TSC ticks, 0 = no timer */
};

static void ev_timer(struct uevent *e)
{
    if (e->deadline && rdtsc() >= e->deadline) {
        e->deadline = e->period ? rdtsc() + e->period : 0;
        efi_signal_event(e);
    }
}

WEAK EFI_STATUS EFIAPI efi_create_event(UINT32 type, EFI_TPL tpl, EFI_EVENT_NOTIFY fn, void *ctx, EFI_EVENT *ev)
{
    if (!ev) return EFI_INVALID_PARAMETER;
    if ((type & (EVT_NOTIFY_WAIT | EVT_NOTIFY_SIGNAL)) && !fn) return EFI_INVALID_PARAMETER;
    struct uevent *e = calloc(1, sizeof *e);
    *e = (struct uevent){ .magic = E_MAGIC, .type = type, .tpl = tpl, .fn = fn, .ctx = ctx };
    *ev = e;
    return EFI_SUCCESS;
}

static struct uevent *ev_ok(EFI_EVENT ev)
{
    struct uevent *e = ev;
    return e && e->magic == E_MAGIC ? e : NULL;
}

WEAK EFI_STATUS EFIAPI efi_signal_event(EFI_EVENT ev)
{
    struct uevent *e = ev_ok(ev);
    if (!e) return EFI_INVALID_PARAMETER;
    if (!e->signaled) {
        e->signaled = 1;
        if ((e->type & EVT_NOTIFY_SIGNAL) && e->fn) e->fn(e, e->ctx);
    }
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_check_event(EFI_EVENT ev)
{
    struct uevent *e = ev_ok(ev);
    if (!e || (e->type & EVT_NOTIFY_SIGNAL)) return EFI_INVALID_PARAMETER;
    ev_timer(e);
    if (!e->signaled && (e->type & EVT_NOTIFY_WAIT)) e->fn(e, e->ctx);
    if (e->signaled) { e->signaled = 0; return EFI_SUCCESS; }
    return EFI_NOT_READY;
}

static EFI_STATUS EFIAPI f_wait_for_event(UINTN n, EFI_EVENT *evs, UINTN *index)
{
    if (!n || !evs || !index) return EFI_INVALID_PARAMETER;
    UINT64 limit = rdtsc() + 5 * g_tsc_hz;
    for (;;) {
        con_poll();
        events_poll();
        for (UINTN i = 0; i < n; i++) {
            EFI_STATUS st = f_check_event(evs[i]);
            if (st == EFI_SUCCESS) { *index = i; return EFI_SUCCESS; }
            if (st != EFI_NOT_READY) { *index = i; return st; }
        }
        if (rdtsc() > limit) { fprintf(stderr, "WaitForEvent: nothing signaled within 5 s\n"); abort(); }
    }
}

static EFI_STATUS EFIAPI f_set_timer(EFI_EVENT ev, UINT32 type, UINT64 t100ns)
{
    struct uevent *e = ev_ok(ev);
    if (!e || !(e->type & EVT_TIMER)) return EFI_INVALID_PARAMETER;
    UINT64 ticks = t100ns * (g_tsc_hz / 10000000);
    e->deadline = type == TimerCancel ? 0 : rdtsc() + ticks;
    e->period = type == TimerPeriodic ? (ticks ? ticks : 1) : 0;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_close_event(EFI_EVENT ev)
{
    struct uevent *e = ev_ok(ev);
    if (!e) return EFI_INVALID_PARAMETER;
    e->magic = 0;
    free(e);
    return EFI_SUCCESS;
}

static EFI_TPL EFIAPI f_raise_tpl(EFI_TPL t) { EFI_TPL o = g_tpl; g_tpl = t; return o; }
static void EFIAPI f_restore_tpl(EFI_TPL t) { g_tpl = t; }
static EFI_STATUS EFIAPI f_stall(UINTN us) { (void)us; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI f_watchdog(UINTN t, UINT64 c, UINTN s, CHAR16 *d) { (void)t; (void)c; (void)s; (void)d; return EFI_SUCCESS; }
static EFI_STATUS EFIAPI f_crc32(void *d, UINTN n, UINT32 *c) { if (!d || !c) return EFI_INVALID_PARAMETER; *c = crc32(d, n); return EFI_SUCCESS; }
static void EFIAPI f_copy_mem(void *d, void *s, UINTN n) { memmove(d, s, n); }
static void EFIAPI f_set_mem(void *b, UINTN n, UINT8 v) { memset(b, v, n); }

static EFI_STATUS EFIAPI f_unexpected(void)
{
    fprintf(stderr, "unexpected call through a g_bs slot without a fake\n");
    abort();
}

void unit_setup_bs(void)
{
    void **slot = (void **)((UINT8 *)&g_bs + sizeof(EFI_TABLE_HEADER));
    void **end = (void **)((UINT8 *)&g_bs + sizeof g_bs);
    for (; slot < end; slot++) *slot = (void *)f_unexpected;
    g_bs.Hdr = (EFI_TABLE_HEADER){ .Signature = EFI_BOOT_SERVICES_SIGNATURE, .Revision = 0x20046,
                                   .HeaderSize = sizeof g_bs };
    g_bs.Reserved = NULL;
    g_bs.RaiseTPL = f_raise_tpl;
    g_bs.RestoreTPL = f_restore_tpl;
    g_bs.AllocatePages = f_alloc_pages;
    g_bs.FreePages = f_free_pages;
    g_bs.AllocatePool = f_alloc_pool;
    g_bs.FreePool = efi_free_pool;
    g_bs.CreateEvent = efi_create_event;
    g_bs.SetTimer = f_set_timer;
    g_bs.WaitForEvent = f_wait_for_event;
    g_bs.SignalEvent = efi_signal_event;
    g_bs.CloseEvent = f_close_event;
    g_bs.CheckEvent = f_check_event;
    g_bs.InstallProtocolInterface = efi_install_protocol;
    g_bs.ReinstallProtocolInterface = f_reinstall;
    g_bs.UninstallProtocolInterface = efi_uninstall_protocol;
    g_bs.HandleProtocol = efi_handle_protocol;
    g_bs.LocateHandle = f_locate_handle;
    g_bs.LocateDevicePath = efi_locate_device_path;
    g_bs.LoadImage = efi_load_image;
    g_bs.StartImage = efi_start_image;
    g_bs.Exit = efi_exit;
    g_bs.UnloadImage = efi_unload_image;
    g_bs.Stall = f_stall;
    g_bs.SetWatchdogTimer = f_watchdog;
    g_bs.ConnectController = f_connect;
    g_bs.OpenProtocol = f_open_protocol;
    g_bs.CloseProtocol = f_close_protocol;
    g_bs.LocateHandleBuffer = f_locate_handle_buffer;
    g_bs.LocateProtocol = f_locate_protocol;
    g_bs.InstallMultipleProtocolInterfaces = f_install_multi;
    g_bs.UninstallMultipleProtocolInterfaces = f_uninstall_multi;
    g_bs.CalculateCrc32 = f_crc32;
    g_bs.CopyMem = f_copy_mem;
    g_bs.SetMem = f_set_mem;
    g_st.Hdr = (EFI_TABLE_HEADER){ .Signature = EFI_SYSTEM_TABLE_SIGNATURE, .Revision = 0x20046,
                                   .HeaderSize = sizeof g_st };
    g_st.BootServices = &g_bs;
    g_st.RuntimeServices = &g_rt;
    g_bs_active = 1;
}
