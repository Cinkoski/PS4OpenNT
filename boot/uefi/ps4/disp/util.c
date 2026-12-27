/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * util.c - ps4/disp freestanding helpers: delays, logging, command line,
 * PCI config access and a small allocator.
 */
#include "dint.h"

int disp_verbose = 1;

u64 disp_va;
u64 disp_map_limit = 1UL << 32;
const char *disp_cmdline;
void (*disp_log_hook)(const char *s);
void (*disp_idle_hook)(void);

void d_udelay(u64 us)
{
    u64 t = d_rdtsc(), n = us * (DISP_TSC_MS / 1000);
    while (d_rdtsc() - t < n) {
        if (disp_idle_hook)
            disp_idle_hook();
        __asm__ volatile("pause");
    }
}

void d_mdelay(u64 ms)
{
    d_udelay(ms * 1000);
}

u64 d_msec(void)
{
    return d_rdtsc() / DISP_TSC_MS;
}

void d_memcpy(void *d, const void *s, u64 n)
{
    u8 *dp = d;
    const u8 *sp = s;
    while (n--)
        *dp++ = *sp++;
}

void d_memset(void *d, int c, u64 n)
{
    u8 *p = d;
    while (n--)
        *p++ = (u8)c;
}

int d_memcmp(const void *a, const void *b, u64 n)
{
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}

u64 d_strlen(const char *s)
{
    u64 n = 0;
    while (s[n])
        n++;
    return n;
}

/* ---------------------------------------------------------------- log ---- */

void dlog(const char *s)
{
    if (disp_log_hook)
        disp_log_hook(s);
}

static char *fmt_num(char *end, unsigned long long v, int base, int upper)
{
    const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    *--end = 0;
    do {
        *--end = dig[v % (unsigned)base];
        v /= (unsigned)base;
    } while (v);
    return end;
}

u32 d_vsnprintf(char *out, u32 size, const char *fmt, __builtin_va_list ap)
{
    char nb[24];
    u32 o = 0;

    if (!size)
        return 0;
    for (const char *p = fmt; *p; p++) {
        int zero = 0, width = 0, lng = 0, neg = 0, alt = 0, left = 0;
        unsigned long long v;
        const char *s;

        if (*p != '%') {
            if (o + 1 < size)
                out[o++] = *p;
            continue;
        }
        p++;
        if (*p == '-')
            left = 1, p++;
        if (*p == '#')
            alt = 1, p++;
        if (*p == '0')
            zero = 1, p++;
        while (*p >= '0' && *p <= '9')
            width = width * 10 + (*p++ - '0');
        while (*p == 'l' || *p == 'h' || *p == 'z')
            lng += *p == 'l' || *p == 'z', p++;
        switch (*p) {
        case 'd': case 'i':
            {
                long long sv = lng ? __builtin_va_arg(ap, long) : __builtin_va_arg(ap, int);
                neg = sv < 0;
                v = neg ? (unsigned long long)-sv : (unsigned long long)sv;
            }
            s = fmt_num(nb + sizeof(nb), v, 10, 0);
            break;
        case 'u': case 'x': case 'X': case 'p':
            v = lng || *p == 'p' ? __builtin_va_arg(ap, unsigned long) : __builtin_va_arg(ap, unsigned int);
            s = fmt_num(nb + sizeof(nb), v, *p == 'u' ? 10 : 16, *p == 'X');
            if ((alt || *p == 'p') && *p != 'u' && o + 2 < size)
                out[o++] = '0', out[o++] = 'x';
            break;
        case 's':
            s = __builtin_va_arg(ap, const char *);
            if (!s)
                s = "(null)";
            break;
        case 'c':
            nb[0] = (char)__builtin_va_arg(ap, int);
            nb[1] = 0;
            s = nb;
            break;
        case '%':
            s = "%";
            break;
        default:
            s = "?";
            if (!*p)
                p--;
            break;
        }
        {
            int len = (int)d_strlen(s) + neg;
            if (neg && zero && o + 1 < size)
                out[o++] = '-', neg = 0;
            for (; !left && len < width && o + 1 < size; len++)
                out[o++] = zero ? '0' : ' ';
            if (neg && o + 1 < size)
                out[o++] = '-';
            for (; *s && o + 1 < size; s++)
                out[o++] = *s;
            for (; left && len < width && o + 1 < size; len++)
                out[o++] = ' ';
        }
    }
    out[o] = 0;
    return o;
}

u32 d_snprintf(char *out, u32 size, const char *fmt, ...)
{
    __builtin_va_list ap;
    u32 n;

    __builtin_va_start(ap, fmt);
    n = d_vsnprintf(out, size, fmt, ap);
    __builtin_va_end(ap);
    return n;
}

void dprintf(const char *fmt, ...)
{
    char out[256];
    __builtin_va_list ap;

    __builtin_va_start(ap, fmt);
    d_vsnprintf(out, sizeof(out), fmt, ap);
    __builtin_va_end(ap);
    dlog(out);
}

/* ------------------------------------------------------------ cmdline ---- */

int d_opt(const char *name, const char **val)
{
    for (const char *p = disp_cmdline; p && *p; ) {
        while (*p == ' ')
            p++;
        const char *w = p, *n = name;
        while (*n && *w == *n)
            w++, n++;
        if (!*n && (*w == ' ' || *w == 0 || *w == '=')) {
            if (val)
                *val = *w == '=' ? w + 1 : 0;
            return 1;
        }
        while (*p && *p != ' ')
            p++;
    }
    return 0;
}

int d_opt_num(const char *name, u64 *v)
{
    const char *s;
    u64 r = 0;
    int base = 10, any = 0;

    if (!d_opt(name, &s) || !s)
        return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        base = 16, s += 2;
    for (; *s && *s != ' '; s++) {
        int d;
        if (*s >= '0' && *s <= '9')
            d = *s - '0';
        else if (base == 16 && *s >= 'a' && *s <= 'f')
            d = *s - 'a' + 10;
        else if (base == 16 && *s >= 'A' && *s <= 'F')
            d = *s - 'A' + 10;
        else
            return 0;
        r = r * (u64)base + (u64)d;
        any = 1;
    }
    if (any)
        *v = r;
    return any;
}

/* ---------------------------------------------------------------- PCI ---- */

u32 d_pci_rd(u32 b, u32 d, u32 f, u32 r)
{
    d_outl(0xCF8, 0x80000000u | b << 16 | d << 11 | f << 8 | (r & 0xFC));
    return d_inl(0xCFC);
}

void d_pci_wr(u32 b, u32 d, u32 f, u32 r, u32 v)
{
    d_outl(0xCF8, 0x80000000u | b << 16 | d << 11 | f << 8 | (r & 0xFC));
    d_outl(0xCFC, v);
}

u32 d_ecam_rd(u32 b, u32 d, u32 f, u32 r)
{
    return d_rd32p(PS4_ECAM + (b << 20 | d << 15 | f << 12 | (r & 0xFFC)));
}

void d_ecam_wr(u32 b, u32 d, u32 f, u32 r, u32 v)
{
    d_wr32p(PS4_ECAM + (b << 20 | d << 15 | f << 12 | (r & 0xFFC)), v);
}

/* ---------------------------------------------------------- allocator ---- */

static u64 heap[64 * 1024 / 8];
static u64 heap_top, heap_last[64];
static int heap_n;

void *d_zalloc(u64 n)
{
    u64 words = (n + 7) / 8;
    void *p;

    if (heap_top + words > ARRAY_SIZE(heap) || heap_n >= (int)ARRAY_SIZE(heap_last)) {
        dlog("disp: out of heap\n");
        return 0;
    }
    heap_last[heap_n++] = heap_top;
    p = &heap[heap_top];
    heap_top += words;
    d_memset(p, 0, words * 8);
    return p;
}

/* Only the most recent allocation is really released (enough for atom). */
void d_free(void *p)
{
    if (p && heap_n && p == &heap[heap_last[heap_n - 1]])
        heap_top = heap_last[--heap_n];
}

void d_heap_reset(void)
{
    heap_top = 0;
    heap_n = 0;
}

/* Fallbacks for compiler-emitted calls; the host's own versions win. */
__attribute__((weak)) void *memcpy(void *d, const void *s, unsigned long n)
{
    d_memcpy(d, s, n);
    return d;
}

__attribute__((weak)) void *memset(void *d, int c, unsigned long n)
{
    d_memset(d, c, n);
    return d;
}
