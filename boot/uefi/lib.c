/*
 * lib.c - freestanding helpers: memory/string functions, UART driver,
 * printf, TSC calibration, PCI config access.
 *
 * memcpy/memset/... are also used by the runtime services, so everything
 * here is position independent and touches no absolute addresses.
 */
#include "stub.h"

int g_debug;
int g_ascii;
int g_bs_active;
UINT64 g_tsc_hz;
UINT64 g_uart_base = 0x3F8;
int g_uart_mmio;
int g_quiet_uart;
void (*g_uart_tx)(UINT8 c);
static int uart_dead;

void *memcpy(void *d, const void *s, UINTN n)
{
    void *r = d;
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
    return r;
}

void *memmove(void *d, const void *s, UINTN n)
{
    if ((UINTN)d <= (UINTN)s || (UINTN)d >= (UINTN)s + n)
        return memcpy(d, s, n);
    void *r = d;
    d = (UINT8 *)d + n - 1;
    s = (const UINT8 *)s + n - 1;
    __asm__ volatile("std; rep movsb; cld" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
    return r;
}

void *memset(void *d, int c, UINTN n)
{
    void *r = d;
    __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
    return r;
}

int memcmp(const void *a, const void *b, UINTN n)
{
    const UINT8 *x = a, *y = b;
    for (; n; n--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}

UINTN strlen(const char *s)
{
    UINTN n = 0;
    while (s[n])
        n++;
    return n;
}

UINTN wcslen(const CHAR16 *s)
{
    UINTN n = 0;
    while (s[n])
        n++;
    return n;
}

int guid_eq(const EFI_GUID *a, const EFI_GUID *b)
{
    return memcmp(a, b, sizeof(EFI_GUID)) == 0;
}

int tolower_a(int c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

NORETURN void halt_forever(void)
{
    scr_alert();
    kputs("System halted.\n");
    for (;;)
        __asm__ volatile("cli; hlt");
}

/* ---------------------------------------------------------------- PCI ---- */

UINT32 pci_cfg_read32(UINT32 bus, UINT32 dev, UINT32 fn, UINT32 reg)
{
    outl(0xCF8, 0x80000000U | bus << 16 | dev << 11 | fn << 8 | (reg & 0xFC));
    return inl(0xCFC);
}

void pci_cfg_write32(UINT32 bus, UINT32 dev, UINT32 fn, UINT32 reg, UINT32 val)
{
    outl(0xCF8, 0x80000000U | bus << 16 | dev << 11 | fn << 8 | (reg & 0xFC));
    outl(0xCFC, val);
}

/* --------------------------------------------------------------- UART ---- */

static UINT8 uart_rd(int reg)
{
    return g_uart_mmio ? (UINT8)mmio_read32(g_uart_base + reg * 4) : inb((UINT16)(g_uart_base + reg));
}

static void uart_wr(int reg, UINT8 v)
{
    if (g_uart_mmio)
        mmio_write32(g_uart_base + reg * 4, v);
    else
        outb((UINT16)(g_uart_base + reg), v);
}

void uart_set_baud(UINT64 baud)
{
    UINT16 div = (UINT16)(115200 / baud);
    if (g_uart_mmio || !baud || baud > 115200 || 115200 % baud)
        return;     /* PS4 MMIO UART: keep the firmware's settings */
    uart_wr(3, 0x80);                   /* DLAB */
    uart_wr(0, (UINT8)div);
    uart_wr(1, (UINT8)(div >> 8));
    uart_wr(3, 0x03);                   /* 8N1 */
}

void uart_init(void)
{
    if (g_uart_mmio)
        return;
    uart_wr(1, 0x00);                   /* no interrupts */
    uart_set_baud(115200);
    uart_wr(2, 0xC7);                   /* FIFO on, cleared */
    uart_wr(4, 0x03);                   /* DTR | RTS */
}

int uart_tx_empty(void)
{
    if (g_uart_tx)
        return 1;       /* ps4/disp uart.c waits for TEMT after every character */
    return (uart_rd(5) & 0x20) != 0;
}

int g_mon_on;
volatile UINT32 g_mon_lock;

static void uart_out(UINT8 c);

/* With the ps4mon.c monitor CPU printing too: whole lines, one CPU at a time. */
void uart_putc(UINT8 c)
{
    static int held;

    scr_putc(c);
    if (g_mon_on && !held) {
        UINT64 t0 = rdtsc(), limit = g_tsc_hz ? g_tsc_hz / 10 : 200000000;
        while ((held = !__atomic_exchange_n(&g_mon_lock, 1, __ATOMIC_ACQUIRE)) == 0 && rdtsc() - t0 < limit)
            cpu_relax();
        if (!held)
            g_mon_on = 0;   /* the monitor CPU died holding it */
    }
    uart_out(c);
    if (held && c == '\n') {
        held = 0;
        __atomic_store_n(&g_mon_lock, 0, __ATOMIC_RELEASE);
    }
}

static void uart_out(UINT8 c)
{
    UINT64 t0 = rdtsc(), limit = g_tsc_hz ? g_tsc_hz / 50 : 40000000;   /* ~20 ms */

    if (g_uart_tx) {
        g_uart_tx(c);
        return;
    }
    while (!uart_dead && !(uart_rd(5) & 0x20)) {
        if (rdtsc() - t0 > limit) {
            uart_dead = 1;      /* stuck transmitter: stop waiting from now on */
            break;
        }
        cpu_relax();
    }
    if (uart_dead && (uart_rd(5) & 0x20))
        uart_dead = 0;
    uart_wr(0, c);
}

int uart_getc(void)
{
    UINT8 lsr = uart_rd(5);
    if (lsr == 0xFF || !(lsr & 1))
        return -1;
    return uart_rd(0);
}

void kputs(const char *s)
{
    for (; *s; s++) {
        if (*s == '\n')
            uart_putc('\r');
        uart_putc((UINT8)*s);
    }
}

/* ------------------------------------------------------------- printf ---- */

static void put_utf8(UINT32 c)
{
    if (c < 0x80) {
        if (c == '\n')
            uart_putc('\r');
        uart_putc((UINT8)c);
    } else if (c < 0x800) {
        uart_putc((UINT8)(0xC0 | c >> 6));
        uart_putc((UINT8)(0x80 | (c & 0x3F)));
    } else {
        uart_putc((UINT8)(0xE0 | c >> 12));
        uart_putc((UINT8)(0x80 | ((c >> 6) & 0x3F)));
        uart_putc((UINT8)(0x80 | (c & 0x3F)));
    }
}

static void put_num(UINT64 v, int base, int neg, int width, int zero, int left, int upper)
{
    char buf[24];
    int n = 0, len;
    const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    do {
        buf[n++] = dig[v % base];
        v /= base;
    } while (v);
    len = n + neg;
    if (neg && zero)
        uart_putc('-');
    for (; !left && width > len; width--)
        uart_putc(zero ? '0' : ' ');
    if (neg && !zero)
        uart_putc('-');
    while (n)
        uart_putc((UINT8)buf[--n]);
    for (; left && width > len; width--)
        uart_putc(' ');
}

static void put_guid(const EFI_GUID *g)
{
    put_num(g->Data1, 16, 0, 8, 1, 0, 0);
    uart_putc('-');
    put_num(g->Data2, 16, 0, 4, 1, 0, 0);
    uart_putc('-');
    put_num(g->Data3, 16, 0, 4, 1, 0, 0);
    uart_putc('-');
    for (int i = 0; i < 8; i++) {
        if (i == 2)
            uart_putc('-');
        put_num(g->Data4[i], 16, 0, 2, 1, 0, 0);
    }
}

/*
 * Supported: %[-][0][width|*][hh|h|l|ll|z]{d,i,u,x,X,c,s,p,%}; extensions:
 * %pG = EFI_GUID *, %pW = CHAR16 string (NULL-safe).
 */
void kvprintf(const char *fmt, va_list ap)
{
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            if (*fmt == '\n')
                uart_putc('\r');
            uart_putc((UINT8)*fmt);
            continue;
        }
        int left = 0, zero = 0, width = 0, lng = 0;
        fmt++;
        for (;; fmt++) {
            if (*fmt == '-')
                left = 1;
            else if (*fmt == '0')
                zero = 1;
            else
                break;
        }
        if (*fmt == '*') {
            width = va_arg(ap, int);
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');
        while (*fmt == 'l' || *fmt == 'z' || *fmt == 'h') {
            if (*fmt != 'h')
                lng = 1;
            fmt++;
        }
        switch (*fmt) {
        case 'd':
        case 'i': {
            INT64 v = lng ? va_arg(ap, INT64) : va_arg(ap, int);
            put_num(v < 0 ? -(UINT64)v : (UINT64)v, 10, v < 0, width, zero, left, 0);
            break;
        }
        case 'u':
        case 'x':
        case 'X': {
            UINT64 v = lng ? va_arg(ap, UINT64) : va_arg(ap, unsigned);
            put_num(v, *fmt == 'u' ? 10 : 16, 0, width, zero, left, *fmt == 'X');
            break;
        }
        case 'c':
            uart_putc((UINT8)va_arg(ap, int));
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            int n = 0;
            if (!s)
                s = "(null)";
            for (; *s; s++, n++)
                put_utf8((UINT8)*s);
            for (; width > n; width--)
                uart_putc(' ');
            break;
        }
        case 'p':
            if (fmt[1] == 'G') {
                const EFI_GUID *g = va_arg(ap, const EFI_GUID *);
                if (g)
                    put_guid(g);
                else
                    kputs("(null)");
                fmt++;
            } else if (fmt[1] == 'W') {
                const CHAR16 *s = va_arg(ap, const CHAR16 *);
                int n = 0;
                if (!s)
                    kputs("(null)");
                for (; s && *s; s++, n++)
                    put_utf8(*s);
                for (; width > n; width--)
                    uart_putc(' ');
                fmt++;
            } else {
                kputs("0x");
                put_num((UINT64)va_arg(ap, void *), 16, 0, width ? width : 1, 1, 0, 0);
            }
            break;
        case '%':
            uart_putc('%');
            break;
        default:
            uart_putc('%');
            if (!*fmt)
                return;
            uart_putc((UINT8)*fmt);
        }
    }
}

void kprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    kvprintf(fmt, ap);
    va_end(ap);
}

const char *st_str(EFI_STATUS s)
{
    static char buf[20];
    switch (s) {
    case EFI_SUCCESS: return "Success";
    case EFI_LOAD_ERROR: return "Load Error";
    case EFI_INVALID_PARAMETER: return "Invalid Parameter";
    case EFI_UNSUPPORTED: return "Unsupported";
    case EFI_BUFFER_TOO_SMALL: return "Buffer Too Small";
    case EFI_NOT_READY: return "Not Ready";
    case EFI_DEVICE_ERROR: return "Device Error";
    case EFI_WRITE_PROTECTED: return "Write Protected";
    case EFI_OUT_OF_RESOURCES: return "Out of Resources";
    case EFI_NOT_FOUND: return "Not Found";
    case EFI_ACCESS_DENIED: return "Access Denied";
    case EFI_TIMEOUT: return "Timeout";
    case EFI_ALREADY_STARTED: return "Already Started";
    case EFI_ABORTED: return "Aborted";
    case EFI_SECURITY_VIOLATION: return "Security Violation";
    case EFI_WARN_DELETE_FAILURE: return "Warning Delete Failure";
    }
    char *p = buf + sizeof(buf) - 1;
    *p = 0;
    do {
        *--p = "0123456789abcdef"[s & 15];
        s >>= 4;
    } while (s && p > buf + 2);
    *--p = 'x';
    *--p = '0';
    return p;
}

/* ---------------------------------------------------------------- TSC ---- */

UINT64 tsc_us(UINT64 us)
{
    return us * (g_tsc_hz / 1000000);
}

void udelay(UINT64 us)
{
    UINT64 t0 = rdtsc(), n = tsc_us(us);
    while (rdtsc() - t0 < n)
        cpu_relax();
}

/* Port of linux arch/x86/platform/ps4/calibrate.c (EMC timer, 32768 Hz). */
#define PS4_DEFAULT_TSC_FREQ 1594000000ULL
#define PS4_PRO_TSC_FREQ     2100000000ULL
#define EMC_TIMER_HZ         32768

static UINT64 emc_base;
static UINT32 emc_reg;

static int emc_read(UINT32 *value)
{
    UINT32 t1 = mmio_read32(emc_base + emc_reg), t2;
    for (int tries = 0; tries < 10000; tries++) {
        t2 = mmio_read32(emc_base + emc_reg);
        if (t1 == t2) {
            *value = t1;
            return 1;
        }
        t1 = t2;
    }
    return 0;
}

static UINT64 emc_calibrate(void)
{
    UINT32 id = pci_cfg_read32(0, 0x14, 4, 0), ticks, t1, t2, now;
    UINT64 tsc1, tsc2, deadline;

    if ((id & 0xFFFF) != 0x104D)
        return 0;
    if (id >> 16 == 0x90DB) {                     /* Baikal */
        emc_base = (pci_cfg_read32(0, 0x14, 4, 0x20) & ~0xFULL) + 0x9000;
        emc_reg = 0x18;
        ticks = 8192;
    } else if (id >> 16 == 0x90A1 || id >> 16 == 0x90CC) {   /* Aeolia, Belize */
        emc_base = 0xD0281000;
        emc_reg = 0x28;
        ticks = 1024;
        mmio_write32(emc_base + 0x84, mmio_read32(emc_base + 0x84) & ~1U);
        deadline = rdtsc() + (PS4_PRO_TSC_FREQ / 1000000) * 300;
        while (rdtsc() < deadline)
            cpu_relax();
        mmio_write32(emc_base, mmio_read32(emc_base) | 1);
        mmio_write32(emc_base + 0x84, mmio_read32(emc_base + 0x84) | 1);
    } else {
        return 0;
    }
    if (emc_base < 0x10000 || !emc_read(&t1))
        return 0;
    tsc1 = rdtsc();
    do {                                    /* wait until it runs (0.1 s) */
        if (!emc_read(&now) || rdtsc() - tsc1 > PS4_DEFAULT_TSC_FREQ / 10)
            return 0;
    } while (now == t1);
    if (!emc_read(&t1))
        return 0;
    tsc2 = rdtsc();
    do {                                    /* align to a tick boundary */
        if (!emc_read(&t2) || rdtsc() - tsc2 > PS4_DEFAULT_TSC_FREQ / 10)
            return 0;
    } while (t2 == t1);
    tsc1 = rdtsc();
    deadline = tsc1 + PS4_PRO_TSC_FREQ * ticks / EMC_TIMER_HZ * 2;
    do {
        if (!emc_read(&now) || rdtsc() > deadline)
            return 0;
    } while (now - t2 < ticks);
    tsc2 = rdtsc();
    return (tsc2 - tsc1) * (EMC_TIMER_HZ / ticks);
}

/* AMD family 16h (Jaguar): TSC runs at the P0 frequency. */
static UINT64 amd_pstate0_hz(void)
{
    UINT32 r[4];
    cpuid(0, 0, r);
    if (r[1] != 0x68747541 || r[3] != 0x69746e65 || r[2] != 0x444d4163)   /* "AuthenticAMD" */
        return 0;
    cpuid(1, 0, r);
    UINT32 fam = (r[0] >> 8) & 0xF;
    if (fam == 0xF)
        fam += (r[0] >> 20) & 0xFF;
    if (fam != 0x16)
        return 0;
    UINT64 p0 = rdmsr(0xC0010064);
    if (!(p0 >> 63))
        return 0;
    return 100000000ULL * ((p0 & 0x3F) + 0x10) >> ((p0 >> 6) & 7);
}

/* PIT channel 2, 50 ms one-shot gated through port 0x61. */
static UINT64 pit_calibrate(void)
{
    const UINT32 count = 59659;     /* 1193182 Hz * 50 ms */
    UINT64 t0, t1, limit;

    outb(0x61, (inb(0x61) & ~0x02) | 0x01);
    outb(0x43, 0xB0);               /* ch2, lo/hi, mode 0 */
    outb(0x42, count & 0xFF);
    outb(0x42, count >> 8);
    t0 = rdtsc();
    limit = t0 + 10 * PS4_PRO_TSC_FREQ;
    if (inb(0x61) & 0x20)           /* OUT2 already high: no PIT */
        return 0;
    while (!(inb(0x61) & 0x20))
        if (rdtsc() > limit)
            return 0;
    t1 = rdtsc();
    return (t1 - t0) * 20;
}

void tsc_calibrate(UINT64 mhz)
{
    const char *how = "cmdline";
    UINT64 hz = mhz * 1000000;

    if (!hz && (hz = emc_calibrate()))
        how = "EMC timer";
    if (!hz && (hz = amd_pstate0_hz()))
        how = "AMD P0 MSR";
    if (!hz && (hz = pit_calibrate()))
        how = "PIT";
    if (!hz || hz < 100000000 || hz > 10000000000ULL) {
        hz = PS4_DEFAULT_TSC_FREQ;
        how = "default";
    }
    g_tsc_hz = hz;
    BOOT_INFO("TSC: %lu.%03lu MHz (%s)\n", hz / 1000000, hz / 1000 % 1000, how);
}
