/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * scatter.c - initramfs data left scattered in RAM by the loader (cmdline scatter=<set id>).
 *
 * ps4-kexec allocates the initramfs as one physically contiguous Orbis kernel
 * buffer (kmem_alloc_contig with M_WAITOK, retried forever), so a big one never
 * gets through. The Linux loaders however read the whole bootargs.txt into
 * user memory, and only its first line becomes the command line. bundle/mkscatter
 * appends the xz-compressed boot.wim cpio to bootargs.txt in 4 KiB pages:
 *
 * Data page ("PS4SCAT1"):
 *   0  "PS4SCAT1"   16  count        28  reserved
 *   8  set id       20  length (<= 4064, all but the last are full)
 *   12 index        24  CRC32 of bytes 0-23 + the data
 *   32 data
 *
 * Interleaved XOR parity page ("PS4SCAP1", optional, ~3.1% overhead):
 *   0  "PS4SCAP1"   16  count        28  (stride << 16) | span (64, 32)
 *   8  set id       20  xor_len      32  XOR of the stripe's 4064-byte payloads
 *   12 p_idx        24  CRC32 of bytes 0-23 + bytes 28-4095
 *
 * The pages stay in RAM across kexec (anonymous memory, page cache) at random
 * physical addresses. Here they are found by scanning RAM, checked, any lost
 * pages (up to 64 contiguous = 256 KiB per 2048-page block) are reconstructed
 * from XOR parity and verified against set id, and appended in order to the
 * initramfs, which fs_init() then decompresses as usual.
 */
#include "stub.h"
#include "xz/xz.h"

#define SC_MAGIC      0x3154414353345350ULL       /* "PS4SCAT1" */
#define SC_PMAGIC     0x3150414353345350ULL       /* "PS4SCAP1" */
#define SC_HDR        32
#define SC_DATA       (4096 - SC_HDR)
#define SC_MAX        65536                       /* 254 MiB of data */
#define SC_PAR_SPAN   32u
#define SC_PAR_STRIDE 64u
#define SC_PAR_BLOCK  (SC_PAR_SPAN * SC_PAR_STRIDE)
#define SC_PAR_PARAMS ((SC_PAR_STRIDE << 16) | SC_PAR_SPAN)
#define SC_PAR_MAX    (((SC_MAX + SC_PAR_BLOCK - 1) / SC_PAR_BLOCK) * SC_PAR_STRIDE)
#define SC_SHOW       16

UINT32 g_scatter_id;
int g_scatter;

static UINT32 g_pfn[SC_MAX];         /* page of data chunk i, 0 = not found */
static UINT32 g_par_pfn[SC_PAR_MAX]; /* page of parity chunk p, 0 = not found */
static UINT8  g_need_par[SC_PAR_MAX];
static UINT32 g_sorted[SC_MAX];
static UINT8  g_rec_buf[SC_DATA];

static int chunk_ok(const UINT8 *p, UINT32 *idx, UINT32 *cnt)
{
    const UINT32 *h = (const UINT32 *)p;
    UINT32 crc;

    if (*(const UINT64 *)p != SC_MAGIC || h[2] != g_scatter_id)
        return 0;
    if (!h[4] || h[4] > SC_MAX || h[3] >= h[4] || h[5] > SC_DATA || (h[3] + 1 < h[4] && h[5] != SC_DATA))
        return 0;
    crc = xz_crc32(p, 24, 0);
    if (xz_crc32(p + SC_HDR, h[5], crc) != h[6])
        return 0;
    *idx = h[3];
    *cnt = h[4];
    return 1;
}

static int parity_ok(const UINT8 *p, UINT32 *pidx, UINT32 *cnt)
{
    const UINT32 *h = (const UINT32 *)p;
    UINT32 crc;

    if (*(const UINT64 *)p != SC_PMAGIC || h[2] != g_scatter_id)
        return 0;
    if (!h[4] || h[4] > SC_MAX || h[3] >= SC_PAR_MAX || h[7] != SC_PAR_PARAMS)
        return 0;
    crc = xz_crc32(p, 24, 0);
    if (xz_crc32(p + 28, 4096 - 28, crc) != h[6])
        return 0;
    *pidx = h[3];
    *cnt = h[4];
    return 1;
}

static void xor_data(UINT8 *dst, const UINT8 *src)
{
    UINT64 *d = (UINT64 *)dst;
    const UINT64 *s = (const UINT64 *)src;
    for (UINTN i = 0; i < SC_DATA / sizeof(UINT64); i++)
        d[i] ^= s[i];
}

static void sort_u32(UINT32 *a, UINTN n)
{
    static const UINTN gaps[] = { 1750, 701, 301, 132, 57, 23, 10, 4, 1 };
    for (UINTN g = 0; g < sizeof(gaps) / sizeof(gaps[0]); g++)
        for (UINTN i = gaps[g]; i < n; i++) {
            UINT32 v = a[i];
            UINTN j = i;
            for (; j >= gaps[g] && a[j - gaps[g]] > v; j -= gaps[g])
                a[j] = a[j - gaps[g]];
            a[j] = v;
        }
}

void scatter_gather(const e820_entry_t *e820, UINTN n820, UINT64 *rd, UINT64 *rd_size)
{
    UINT64 t0 = rdtsc(), pages = 0, size, total, a;
    UINT32 count = 0, found = 0, pfound = 0, dups = 0, bad = 0, idx, cnt;
    UINT32 rec_count = 0, unrec = 0, last_len = 0, nsorted = 0;

    xz_crc32_init();
    for (UINTN i = 0; i < n820; i++) {
        /* RAM, and on a PS4 the VRAM carve-out at 4 GiB (Orbis RAM before kexec). */
        if (e820[i].type != 1 && !(e820[i].type == 2 && e820[i].addr >= 0x100000000ULL))
            continue;
        UINT64 s = ALIGN_UP(e820[i].addr, 4096), e = MIN(e820[i].addr + e820[i].size, g_map_limit) & ~0xFFFULL;
        for (UINT64 p = s; p < e; p += 4096) {
            UINT64 magic;
            pages++;
            magic = *(const UINT64 *)(UINTN)p;
            if (magic == SC_MAGIC) {
                if (!chunk_ok((const UINT8 *)(UINTN)p, &idx, &cnt) || (count && cnt != count)) {
                    bad++;
                    continue;
                }
                count = cnt;
                if (g_pfn[idx]) {
                    dups++;
                    continue;
                }
                g_pfn[idx] = (UINT32)(p >> 12);
                found++;
            } else if (magic == SC_PMAGIC) {
                if (!parity_ok((const UINT8 *)(UINTN)p, &idx, &cnt) || (count && cnt != count)) {
                    bad++;
                    continue;
                }
                count = cnt;
                if (g_par_pfn[idx]) {
                    dups++;
                    continue;
                }
                g_par_pfn[idx] = (UINT32)(p >> 12);
                pfound++;
            }
        }
    }
    kprintf("scatter: set %08x: %u/%u chunks + %u parity (%u duplicates, %u bad) in %lu MiB of RAM, %lu ms\n",
            g_scatter_id, found, count, pfound, dups, bad, pages >> 8, (rdtsc() - t0) * 1000 / g_tsc_hz);
    if (!count) {
        kputs("PANIC: scatter: no data pages found in RAM. Is bootargs.txt the one from this bundle?\n");
        halt_forever();
    }

    if (found != count) {
        UINT32 shown = 0;
        for (UINT32 i = 0; i < count; i++) {
            UINT32 b, s, base, pidx, miss = 0;
            if (g_pfn[i])
                continue;
            b = i / SC_PAR_BLOCK;
            s = i % SC_PAR_STRIDE;
            base = b * SC_PAR_BLOCK + s;
            pidx = b * SC_PAR_STRIDE + s;
            if (pidx < SC_PAR_MAX && g_par_pfn[pidx]) {
                for (UINT32 k = 0; k < SC_PAR_SPAN; k++) {
                    UINT32 j = base + k * SC_PAR_STRIDE;
                    if (j >= count)
                        break;
                    if (!g_pfn[j])
                        miss++;
                }
            } else {
                miss = 2;
            }
            if (miss == 1) {
                if (i == count - 1) {
                    const UINT32 *par = (const UINT32 *)((UINTN)g_par_pfn[pidx] << 12);
                    UINT32 xl = par[5];
                    for (UINT32 k = 0; k < SC_PAR_SPAN; k++) {
                        UINT32 j = base + k * SC_PAR_STRIDE;
                        if (j >= count)
                            break;
                        if (j != i)
                            xl ^= ((const UINT32 *)((UINTN)g_pfn[j] << 12))[5];
                    }
                    if (!xl || xl > SC_DATA) {
                        miss = 2;
                    } else {
                        last_len = xl;
                    }
                }
            }
            if (miss == 1) {
                g_need_par[pidx] = 1;
                rec_count++;
            } else {
                if (!unrec)
                    kputs("scatter: unrecoverable:");
                if (shown < SC_SHOW) {
                    kprintf(" %u", i);
                    shown++;
                }
                unrec++;
            }
        }
        if (unrec) {
            kprintf("%s\nPANIC: scatter: %u of %u data pages were lost (%u unrecoverable, %u parity found)\n",
                    unrec > SC_SHOW ? " ..." : "", count - found, count, unrec, pfound);
            halt_forever();
        }
    }

    if (g_pfn[count - 1])
        last_len = ((const UINT32 *)((UINTN)g_pfn[count - 1] << 12))[5];
    size = (UINT64)(count - 1) * SC_DATA + last_len;
    total = ALIGN_UP(*rd_size, 512) + ALIGN_UP(size, 4);

    /* Protect all found data PFNs and all parity PFNs required for recovery (nsorted == count <= SC_MAX). */
    for (UINT32 i = 0; i < count; i++)
        if (g_pfn[i])
            g_sorted[nsorted++] = g_pfn[i];
    for (UINT32 p = 0; p < SC_PAR_MAX; p++)
        if (g_need_par[p])
            g_sorted[nsorted++] = g_par_pfn[p];
    sort_u32(g_sorted, nsorted);
    a = mm_find_free_avoiding(ALIGN_UP(total, 4096), g_sorted, nsorted);
    if (!a || mm_alloc_pages(AllocateAddress, EfiBootServicesData, ALIGN_UP(total, 4096) >> 12, &a)) {
        kprintf("PANIC: scatter: no free %lu MiB block between the data pages\n", total >> 20);
        halt_forever();
    }

    UINT8 *d = (UINT8 *)(UINTN)a;
    memmove(d, (const void *)(UINTN)*rd, *rd_size);
    memset(d + *rd_size, 0, total - *rd_size);
    d += ALIGN_UP(*rd_size, 512);
    for (UINT32 i = 0; i < count; i++) {
        if (g_pfn[i]) {
            const UINT8 *p = (const UINT8 *)((UINTN)g_pfn[i] << 12);
            memcpy(d + (UINT64)i * SC_DATA, p + SC_HDR, ((const UINT32 *)p)[5]);
        } else {
            UINT32 b = i / SC_PAR_BLOCK;
            UINT32 s = i % SC_PAR_STRIDE;
            UINT32 base = b * SC_PAR_BLOCK + s;
            UINT32 pidx = b * SC_PAR_STRIDE + s;
            const UINT8 *par = (const UINT8 *)((UINTN)g_par_pfn[pidx] << 12);
            UINT32 len = (i + 1 < count) ? SC_DATA : last_len;

            memcpy(g_rec_buf, par + SC_HDR, SC_DATA);
            for (UINT32 k = 0; k < SC_PAR_SPAN; k++) {
                UINT32 j = base + k * SC_PAR_STRIDE;
                if (j >= count)
                    break;
                if (j != i) {
                    const UINT8 *q = (const UINT8 *)((UINTN)g_pfn[j] << 12);
                    xor_data(g_rec_buf, q + SC_HDR);
                }
            }
            memcpy(d + (UINT64)i * SC_DATA, g_rec_buf, len);
        }
    }
    if (rec_count) {
        if (xz_crc32(d, size, 0) != g_scatter_id) {
            kprintf("PANIC: scatter: recovered %u pages but CRC32 mismatch\n", rec_count);
            halt_forever();
        }
        kprintf("scatter: recovered %u missing pages via XOR parity (CRC32 OK)\n", rec_count);
    }
    kprintf("scatter: %lu bytes appended, initramfs now 0x%lx, %lu bytes\n", size, a, total);
    *rd = a;
    *rd_size = total;
}
