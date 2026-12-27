/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * unxz.c - xz-compressed initramfs: ps4-kexec can only pass an initramfs it
 * gets as one physically contiguous Orbis kernel allocation, which fails for
 * ~220 MB (boot.wim). An xz stream (after the GPU-firmware cpio that the
 * loader prepends) is decompressed here into boot-services pages and parsed
 * by fs.c like an uncompressed cpio. Decoder: Linux lib/xz (xz/, 0BSD),
 * single-call mode, LZMA2 + x86 BCJ, CRC32 or no check (xz --check=crc32).
 */
#include "stub.h"
#include "xz/xz.h"

void *xz_alloc(size_t size);
void xz_free(void *p);

void *xz_alloc(size_t size) { return bs_alloc(size); }
void xz_free(void *p) { if (p) mm_free_pool(p); }

static UINT32 le32(const UINT8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (UINT32)p[3] << 24; }

static int varint(const UINT8 **p, const UINT8 *end, UINT64 *v)
{
    *v = 0;
    for (UINT32 i = 0; i < 9 && *p < end; i++) {
        UINT8 b = *(*p)++;
        *v |= (UINT64)(b & 0x7F) << (7 * i);
        if (!(b & 0x80))
            return 1;
    }
    return 0;
}

/* Uncompressed size of the concatenated xz streams that exactly fill in[0..n)
 * (stream padding allowed), from their indexes; 0 if the data is not that. */
UINT64 unxz_size(const UINT8 *in, UINT64 n)
{
    UINT64 end = n, total = 0;

    while (end) {
        while (end >= 4 && !(in[end - 1] | in[end - 2] | in[end - 3] | in[end - 4]))
            end -= 4;
        if (end < 32)
            return 0;
        const UINT8 *f = in + end - 12, *p, *ix;
        if (f[10] != 'Y' || f[11] != 'Z')
            return 0;
        UINT64 isz = ((UINT64)le32(f + 4) + 1) * 4, recs, blocks = 0, unp, unc;
        if (isz > end - 24)
            return 0;
        ix = p = f - isz;
        if (*p++ || !varint(&p, f, &recs))
            return 0;
        for (UINT64 i = 0; i < recs; i++) {
            if (!varint(&p, f, &unp) || !varint(&p, f, &unc) || unp > n || unc > (1ULL << 40))
                return 0;
            blocks += (unp + 3) & ~3ULL;
            total += unc;
        }
        UINT64 ssz = 12 + blocks + isz + 12;
        if (ssz > end || (UINT64)(ix - in) != end - 12 - isz || blocks > end)
            return 0;
        end -= ssz;
        if (memcmp(in + end, "\xFD" "7zXZ\0", 6))
            return 0;
    }
    return total;
}

static const char *xz_err(enum xz_ret r)
{
    switch (r) {
    case XZ_MEM_ERROR: return "out of memory";
    case XZ_OPTIONS_ERROR: return "unsupported options (use xz --check=crc32, LZMA2 and at most the x86 filter)";
    case XZ_FORMAT_ERROR: return "not xz data";
    case XZ_DATA_ERROR: return "corrupt data";
    case XZ_BUF_ERROR: return "truncated data";
    case XZ_UNSUPPORTED_CHECK: return "unsupported integrity check (use xz --check=crc32)";
    default: return "error";
    }
}

/* Decompress in[0..n) (see unxz_size) into new EfiBootServicesData pages. */
EFI_STATUS unxz(const UINT8 *in, UINT64 n, UINT8 **out, UINT64 *out_size)
{
    UINT64 size = unxz_size(in, n), t0 = rdtsc(), ms;
    EFI_PHYSICAL_ADDRESS a = 0;
    struct xz_dec *s;
    struct xz_buf b;
    enum xz_ret r = XZ_OK;

    if (!size) {
        kprintf("unxz: not complete xz streams (%lu bytes)\n", n);
        return EFI_LOAD_ERROR;
    }
    kprintf("unxz: %lu -> %lu bytes, decompressing (may take half a minute)...\n", n, size);
    uart_flush();       /* nothing below polls the UART */
    if (mm_alloc_pages(AllocateAnyPages, EfiBootServicesData, ALIGN_UP(size, 4096) >> 12, &a)) {
        kprintf("unxz: no room for %lu MiB\n", size >> 20);
        return EFI_OUT_OF_RESOURCES;
    }
    xz_crc32_init();
    if (!(s = xz_dec_init(XZ_SINGLE, 0))) {
        mm_free_pages(a, ALIGN_UP(size, 4096) >> 12);
        return EFI_OUT_OF_RESOURCES;
    }
    b.in = in, b.in_pos = 0, b.in_size = n;
    b.out = (UINT8 *)a, b.out_pos = 0, b.out_size = size;
    while (b.in_pos < n) {
        xz_dec_reset(s);
        if ((r = xz_dec_run(s, &b)) != XZ_STREAM_END)
            break;
        while (b.in_pos < n && !in[b.in_pos])
            b.in_pos++;
    }
    xz_dec_end(s);
    if (r != XZ_STREAM_END || b.out_pos != size) {
        kprintf("unxz: %s at input offset %lu, output %lu of %lu bytes\n", xz_err(r), (UINT64)b.in_pos,
                (UINT64)b.out_pos, size);
        mm_free_pages(a, ALIGN_UP(size, 4096) >> 12);
        return EFI_LOAD_ERROR;
    }
    ms = g_tsc_hz ? (rdtsc() - t0) / (g_tsc_hz / 1000) : 0;
    kprintf("unxz: done in %lu ms\n", ms);
    *out = (UINT8 *)a;
    *out_size = size;
    return EFI_SUCCESS;
}
