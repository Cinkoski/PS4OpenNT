/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * fatfs.c - read-only GPT / MBR / superfloppy + FAT32 & exFAT WIM loader.
 *
 * Scans partitions on a block device (USB Mass Storage or in-memory test disk)
 * for a valid WIM file ("MSWIM\0\0\0") matching a list of candidate paths.
 * Uses coalesced contiguous cluster runs so sequential reads stream at full
 * USB 3.0 speed, and allocates the destination buffer from high RAM when
 * available (mm_alloc_pages_high) to preserve < 2 GiB DMA memory on PS4.
 */
#include "stub.h"

#define MAX_PARTS       32
#define FAT_CACHE_BYTES 32768U
#define RUN_MAX_BYTES   (1024ULL * 1024ULL)
#define WIM_MAGIC_LEN   8

static const UINT8 WIM_MAGIC[WIM_MAGIC_LEN] = { 'M', 'S', 'W', 'I', 'M', 0, 0, 0 };

static UINT16 le16(const UINT8 *p) { return (UINT16)p[0] | ((UINT16)p[1] << 8); }
static UINT32 le32(const UINT8 *p)
{
    return (UINT32)p[0] | ((UINT32)p[1] << 8) | ((UINT32)p[2] << 16) | ((UINT32)p[3] << 24);
}
static UINT64 le64(const UINT8 *p) { return (UINT64)le32(p) | ((UINT64)le32(p + 4) << 32); }

static int is_pow2(UINT32 x) { return x != 0 && (x & (x - 1)) == 0; }
static int is_sep(char c) { return c == '/' || c == '\\'; }

/* ---- block & byte-range I/O ---- */

static int blk_read(blkdev_t *dev, UINT64 lba, UINT32 cnt, void *buf)
{
    UINT32 maxb = dev->max_blocks ? dev->max_blocks : 1;
    UINT8 *dst = buf;

    if (!cnt)
        return 0;
    if (lba >= dev->block_count || cnt > dev->block_count - lba)
        return -1;
    while (cnt) {
        UINT32 n = MIN(cnt, maxb);
        if (dev->read_blocks(dev, lba, n, dst) != 0)
            return -1;
        lba += n;
        cnt -= n;
        dst += (UINT64)n * dev->block_size;
    }
    return 0;
}

/* Read arbitrary byte range from disk; aligned whole-block spans read zero-copy. */
static int dev_read_bytes(blkdev_t *dev, UINT64 byte_off, UINT64 len, void *buf)
{
    UINT32 bs = dev->block_size;
    UINT8 *dst = buf;
    UINT8 tmp[4096];

    if (!len)
        return 0;
    if (bs < 512 || bs > sizeof(tmp) || !is_pow2(bs))
        return -1;

    while (len) {
        UINT64 lba = byte_off / bs;
        UINT32 off = (UINT32)(byte_off % bs);

        if (off == 0 && len >= bs) {
            UINT64 nblk = len / bs;
            UINT32 chunk = nblk > 0xFFFFU ? 0xFFFFU : (UINT32)nblk;
            UINT64 bytes = (UINT64)chunk * bs;
            if (blk_read(dev, lba, chunk, dst) != 0)
                return -1;
            byte_off += bytes;
            dst += bytes;
            len -= bytes;
        } else {
            UINT32 take = bs - off;
            if (take > len)
                take = (UINT32)len;
            if (blk_read(dev, lba, 1, tmp) != 0)
                return -1;
            memcpy(dst, tmp + off, take);
            byte_off += take;
            dst += take;
            len -= take;
        }
    }
    return 0;
}

/* ---- name comparison helpers ---- */

static int cmp_u16_ascii(const UINT16 *u16, UINTN u16_len, const char *comp, UINTN comp_len)
{
    if (u16_len != comp_len)
        return 0;
    for (UINTN i = 0; i < comp_len; i++) {
        UINT16 a = u16[i];
        UINT8 b = (UINT8)comp[i];
        if (a >= 0x80 || tolower_a((int)a) != tolower_a((int)b))
            return 0;
    }
    return 1;
}

static int cmp_ascii(const char *a, UINTN alen, const char *b, UINTN blen)
{
    if (alen != blen)
        return 0;
    for (UINTN i = 0; i < alen; i++)
        if (tolower_a((UINT8)a[i]) != tolower_a((UINT8)b[i]))
            return 0;
    return 1;
}

/* Extract next path component; returns component length (0 at end of path). */
static UINTN next_component(const char **pp, const char **start_out)
{
    const char *p = *pp, *s;
    while (*p && is_sep(*p))
        p++;
    s = p;
    while (*p && !is_sep(*p))
        p++;
    *start_out = s;
    *pp = p;
    return (UINTN)(p - s);
}

/* ---- FAT cache shared by FAT32 and exFAT ---- */

typedef struct {
    blkdev_t *dev;
    UINT64 fat_byte_off;
    UINT64 fat_byte_len;
    UINT8 *buf;
    UINT64 win_off;     /* offset within FAT currently loaded in buf */
    UINT32 win_len;     /* valid bytes in buf (0 = empty) */
} fat_cache_t;

static int fat_cache_read32(fat_cache_t *fc, UINT32 idx, UINT32 *out)
{
    UINT64 off = (UINT64)idx * 4ULL;

    if (off + 4ULL > fc->fat_byte_len)
        return -1;
    if (!fc->win_len || off < fc->win_off || off + 4ULL > fc->win_off + fc->win_len) {
        UINT64 aligned = off & ~((UINT64)FAT_CACHE_BYTES - 1ULL);
        UINT64 rem = fc->fat_byte_len - aligned;
        UINT32 take = rem > FAT_CACHE_BYTES ? FAT_CACHE_BYTES : (UINT32)rem;
        if (dev_read_bytes(fc->dev, fc->fat_byte_off + aligned, take, fc->buf) != 0) {
            fc->win_len = 0;
            return -1;
        }
        fc->win_off = aligned;
        fc->win_len = take;
    }
    *out = le32(fc->buf + (off - fc->win_off));
    return 0;
}

/* ================================================================ FAT32 == */

typedef struct {
    blkdev_t *dev;
    fat_cache_t fat;
    UINT64 data_byte_off;
    UINT64 clus_bytes;
    UINT32 clus_cnt;
    UINT32 root_clus;
} fat32_t;

static int fat32_probe(blkdev_t *dev, UINT64 part_byte_off, UINT64 part_bytes, fat32_t *v)
{
    UINT8 vbr[512];
    UINT32 bps, spc, rsvd, nfats, root_ent, fat16, fat32_sz, root_clus;
    UINT32 ext_flags, active_fat = 0;
    UINT64 tot_sec, data_start_sec, data_sec, clus_cnt;

    if (part_bytes < 512 || dev_read_bytes(dev, part_byte_off, 512, vbr) != 0)
        return 0;
    if (vbr[510] != 0x55 || vbr[511] != 0xAA)
        return 0;
    if (memcmp(vbr + 3, "EXFAT   ", 8) == 0)
        return 0;
    if (vbr[0] != 0xEB && vbr[0] != 0xE9)
        return 0;

    bps = le16(vbr + 11);
    spc = vbr[13];
    rsvd = le16(vbr + 14);
    nfats = vbr[16];
    root_ent = le16(vbr + 17);
    fat16 = le16(vbr + 22);
    fat32_sz = le32(vbr + 36);
    ext_flags = le16(vbr + 40);
    root_clus = le32(vbr + 44);
    tot_sec = le16(vbr + 19);
    if (!tot_sec)
        tot_sec = le32(vbr + 32);

    if (bps < 512 || bps > 4096 || !is_pow2(bps))
        return 0;
    if (spc < 1 || spc > 128 || !is_pow2(spc))
        return 0;
    if (!rsvd || !nfats || nfats > 4 || root_ent != 0 || fat16 != 0 || !fat32_sz)
        return 0;
    if (ext_flags & 0x80) {
        active_fat = ext_flags & 0x0F;
        if (active_fat >= nfats) {
            kprintf("usbboot: FAT32 active FAT %u is outside the %u FAT copies\n", active_fat, nfats);
            return 0;
        }
    }
    data_start_sec = (UINT64)rsvd + (UINT64)nfats * fat32_sz;
    if (tot_sec <= data_start_sec)
        return 0;
    if (tot_sec * bps > part_bytes)
        return 0;
    data_sec = tot_sec - data_start_sec;
    clus_cnt = data_sec / spc;
    if (clus_cnt < 2 || clus_cnt > 0x0FFFFFF5ULL)
        return 0;
    if (clus_cnt < 65525ULL && memcmp(vbr + 82, "FAT32   ", 8) != 0)
        return 0;
    if (root_clus < 2 || root_clus >= clus_cnt + 2)
        return 0;

    memset(v, 0, sizeof(*v));
    v->dev = dev;
    v->fat.dev = dev;
    v->fat.fat_byte_off = part_byte_off + (rsvd + (UINT64)active_fat * fat32_sz) * bps;
    v->fat.fat_byte_len = (UINT64)fat32_sz * bps;
    v->data_byte_off = part_byte_off + data_start_sec * bps;
    v->clus_bytes = (UINT64)bps * spc;
    v->clus_cnt = (UINT32)clus_cnt;
    v->root_clus = root_clus;
    return 1;
}

static UINT32 fat32_next(fat32_t *v, UINT32 clus)
{
    UINT32 val = 0;
    if (clus < 2 || clus >= v->clus_cnt + 2)
        return 0;
    if (fat_cache_read32(&v->fat, clus, &val) != 0)
        return 0;
    val &= 0x0FFFFFFFU;
    if (val >= 0x0FFFFFF8U || val < 2 || val >= v->clus_cnt + 2)
        return 0;
    return val;
}

static UINT8 fat_sfn_checksum(const UINT8 sfn[11])
{
    UINT8 sum = 0;
    for (int i = 0; i < 11; i++)
        sum = (UINT8)(((sum & 1U) ? 0x80U : 0U) + (sum >> 1) + sfn[i]);
    return sum;
}

static UINTN fat_format_sfn(const UINT8 sfn[11], char out[13])
{
    UINTN nlen = 8, elen = 3, pos = 0;
    while (nlen > 0 && sfn[nlen - 1] == ' ')
        nlen--;
    while (elen > 0 && sfn[8 + elen - 1] == ' ')
        elen--;
    for (UINTN i = 0; i < nlen; i++)
        out[pos++] = (char)sfn[i];
    if (elen > 0) {
        out[pos++] = '.';
        for (UINTN i = 0; i < elen; i++)
            out[pos++] = (char)sfn[8 + i];
    }
    out[pos] = 0;
    return pos;
}

static void fat_lfn_extract(const UINT8 e[32], UINT16 *dst)
{
    static const UINT8 offs[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    for (int i = 0; i < 13; i++)
        dst[i] = le16(e + offs[i]);
}

typedef struct {
    int is_dir;
    UINT32 first_clus;
    UINT64 size;
    UINT64 valid_size;
    int no_fat_chain;
} fs_entry_t;

static int fat32_find_in_dir(fat32_t *v, UINT32 dir_clus, const char *comp, UINTN comp_len, fs_entry_t *out)
{
    UINT8 chunk[4096];
    UINT16 lfn[260];
    UINT8 lfn_chk = 0;
    int lfn_seq = 0, lfn_valid = 0;
    UINT32 clus = dir_clus, visited = 0;

    while (clus >= 2 && clus < v->clus_cnt + 2 && visited < 4096) {
        UINT64 cbase = v->data_byte_off + (UINT64)(clus - 2) * v->clus_bytes;
        visited++;
        for (UINT64 off = 0; off < v->clus_bytes; off += sizeof(chunk)) {
            UINT32 take = (UINT32)MIN((UINT64)sizeof(chunk), v->clus_bytes - off);
            if (dev_read_bytes(v->dev, cbase + off, take, chunk) != 0)
                return 0;
            for (UINT32 pos = 0; pos + 32 <= take; pos += 32) {
                const UINT8 *e = chunk + pos;
                if (e[0] == 0x00)
                    return 0;
                if (e[0] == 0xE5) {
                    lfn_valid = 0;
                    continue;
                }
                if (e[11] == 0x0F) {
                    UINT8 ord = e[0];
                    UINT8 seq = ord & 0x3FU;
                    if (ord & 0x40U) {
                        memset(lfn, 0, sizeof(lfn));
                        if (seq >= 1 && seq <= 20) {
                            lfn_seq = seq;
                            lfn_chk = e[13];
                            lfn_valid = 1;
                            fat_lfn_extract(e, lfn + (UINTN)(seq - 1) * 13);
                        } else {
                            lfn_valid = 0;
                        }
                    } else if (lfn_valid && seq == (UINT8)(lfn_seq - 1) && seq >= 1 && e[13] == lfn_chk) {
                        lfn_seq = seq;
                        fat_lfn_extract(e, lfn + (UINTN)(seq - 1) * 13);
                    } else {
                        lfn_valid = 0;
                    }
                    continue;
                }
                if (e[11] & 0x08U) {
                    lfn_valid = 0;
                    continue;
                }

                int matched = 0;
                if (lfn_valid && lfn_seq == 1 && lfn_chk == fat_sfn_checksum(e)) {
                    UINTN llen = 0;
                    while (llen < 260 && lfn[llen] != 0x0000 && lfn[llen] != 0xFFFF)
                        llen++;
                    matched = cmp_u16_ascii(lfn, llen, comp, comp_len);
                }
                lfn_valid = 0;
                if (!matched) {
                    char sfn[13];
                    UINTN slen = fat_format_sfn(e, sfn);
                    matched = cmp_ascii(sfn, slen, comp, comp_len);
                }
                if (matched) {
                    out->is_dir = (e[11] & 0x10U) != 0;
                    out->first_clus = ((UINT32)le16(e + 20) << 16) | le16(e + 26);
                    out->size = le32(e + 28);
                    out->valid_size = out->size;
                    out->no_fat_chain = 0;
                    return 1;
                }
            }
        }
        clus = fat32_next(v, clus);
    }
    return 0;
}

static int fat32_lookup(fat32_t *v, const char *path, fs_entry_t *out)
{
    const char *p = path, *comp;
    UINTN clen;
    UINT32 cur_dir = v->root_clus;
    fs_entry_t ent;

    if (!path || !*path)
        return 0;
    for (;;) {
        clen = next_component(&p, &comp);
        if (!clen)
            return 0;
        if (!fat32_find_in_dir(v, cur_dir, comp, clen, &ent))
            return 0;
        const char *peek = p, *next_c;
        if (!next_component(&peek, &next_c)) {
            if (ent.is_dir)
                return 0;
            *out = ent;
            return 1;
        }
        if (!ent.is_dir || ent.first_clus < 2)
            return 0;
        cur_dir = ent.first_clus;
    }
}

static int fat32_read_file(fat32_t *v, const fs_entry_t *ent, UINT8 *dst, UINT64 len)
{
    UINT32 clus = ent->first_clus;
    UINT64 done = 0, rem = len;
    UINT64 max_clus = (len + v->clus_bytes - 1) / v->clus_bytes + 1;
    UINT64 seen = 0;

    while (rem > 0) {
        UINT32 run_start = clus, run_len = 1, next = 0;
        int have_next = 0;

        if (clus < 2 || clus >= v->clus_cnt + 2)
            return -1;
        while ((UINT64)run_len * v->clus_bytes < rem &&
               (UINT64)(run_len + 1) * v->clus_bytes <= RUN_MAX_BYTES) {
            next = fat32_next(v, run_start + run_len - 1);
            have_next = 1;
            if (next != run_start + run_len)
                break;
            run_len++;
            have_next = 0;
        }
        seen += run_len;
        if (seen > max_clus)
            return -1;

        UINT64 take = MIN(rem, (UINT64)run_len * v->clus_bytes);
        UINT64 boff = v->data_byte_off + (UINT64)(run_start - 2) * v->clus_bytes;
        if (dev_read_bytes(v->dev, boff, take, dst + done) != 0)
            return -1;
        done += take;
        rem -= take;
        if (rem > 0)
            clus = have_next ? next : fat32_next(v, run_start + run_len - 1);
    }
    return 0;
}

/* ================================================================ exFAT == */

typedef struct {
    blkdev_t *dev;
    fat_cache_t fat;
    UINT64 heap_byte_off;
    UINT64 clus_bytes;
    UINT32 clus_cnt;
    UINT32 root_clus;
} exfat_t;

static int exfat_probe(blkdev_t *dev, UINT64 part_byte_off, UINT64 part_bytes, exfat_t *v)
{
    UINT8 vbr[512];
    UINT8 bps_sh, spc_sh, nfats;
    UINT32 bps, fat_off, fat_len, heap_off, clus_cnt, root_clus;
    UINT64 vol_len, clus_bytes;

    if (part_bytes < 512 || dev_read_bytes(dev, part_byte_off, 512, vbr) != 0)
        return 0;
    if (vbr[510] != 0x55 || vbr[511] != 0xAA)
        return 0;
    if (memcmp(vbr + 3, "EXFAT   ", 8) != 0)
        return 0;

    bps_sh = vbr[108];
    spc_sh = vbr[109];
    nfats = vbr[110];
    if (bps_sh < 9 || bps_sh > 12 || spc_sh > 25 - bps_sh || !nfats || nfats > 2)
        return 0;

    bps = 1U << bps_sh;
    clus_bytes = (UINT64)bps << spc_sh;
    vol_len = le64(vbr + 72);
    fat_off = le32(vbr + 80);
    fat_len = le32(vbr + 84);
    heap_off = le32(vbr + 88);
    clus_cnt = le32(vbr + 92);
    root_clus = le32(vbr + 96);

    if (!fat_len || !clus_cnt || clus_cnt > 0xFFFFFFF5U)
        return 0;
    if (root_clus < 2 || root_clus >= clus_cnt + 2)
        return 0;
    if (heap_off < fat_off + fat_len)
        return 0;
    if (vol_len && vol_len > part_bytes / bps)
        return 0;
    if ((UINT64)heap_off > part_bytes / bps)
        return 0;
    if ((UINT64)clus_cnt > (part_bytes - (UINT64)heap_off * bps) / clus_bytes)
        return 0;

    memset(v, 0, sizeof(*v));
    v->dev = dev;
    v->fat.dev = dev;
    v->fat.fat_byte_off = part_byte_off + (UINT64)fat_off * bps;
    v->fat.fat_byte_len = (UINT64)fat_len * bps;
    v->heap_byte_off = part_byte_off + (UINT64)heap_off * bps;
    v->clus_bytes = clus_bytes;
    v->clus_cnt = clus_cnt;
    v->root_clus = root_clus;
    return 1;
}

static UINT32 exfat_next(exfat_t *v, UINT32 clus)
{
    UINT32 val = 0;
    if (clus < 2 || clus >= v->clus_cnt + 2)
        return 0;
    if (fat_cache_read32(&v->fat, clus, &val) != 0)
        return 0;
    if (val >= 0xFFFFFFF8U || val < 2 || val >= v->clus_cnt + 2)
        return 0;
    return val;
}

static int exfat_find_in_dir(exfat_t *v, UINT32 dir_clus, UINT64 dir_size, int no_fat_chain,
                             const char *comp, UINTN comp_len, fs_entry_t *out)
{
    UINT8 chunk[4096];
    UINT16 name_buf[256];
    int state = 0, rem_sec = 0, have_stream = 0;
    UINT16 file_attr = 0;
    UINT8 name_len = 0;
    UINTN name_pos = 0;
    fs_entry_t cand;
    UINT32 clus = dir_clus, visited = 0;
    UINT64 bytes_left = (no_fat_chain && dir_size) ? dir_size : ~0ULL;

    memset(&cand, 0, sizeof(cand));
    while (clus >= 2 && clus < v->clus_cnt + 2 && bytes_left > 0 && visited < 4096) {
        UINT64 cbase = v->heap_byte_off + (UINT64)(clus - 2) * v->clus_bytes;
        UINT64 csize = MIN(v->clus_bytes, bytes_left);
        visited++;

        for (UINT64 off = 0; off < csize; off += sizeof(chunk)) {
            UINT32 take = (UINT32)MIN((UINT64)sizeof(chunk), csize - off);
            if (dev_read_bytes(v->dev, cbase + off, take, chunk) != 0)
                return 0;
            for (UINT32 pos = 0; pos + 32 <= take; pos += 32) {
                const UINT8 *e = chunk + pos;
                UINT8 et = e[0];

                if (et == 0x00)
                    return 0;
                if (et == 0x85) {
                    rem_sec = e[1];
                    file_attr = le16(e + 4);
                    state = (rem_sec >= 2) ? 1 : 0;
                    have_stream = 0;
                    name_len = 0;
                    name_pos = 0;
                    memset(&cand, 0, sizeof(cand));
                    continue;
                }
                if (state && rem_sec > 0 && et == 0xC0 && !have_stream) {
                    cand.is_dir = (file_attr & 0x10U) != 0;
                    cand.no_fat_chain = (e[1] >> 1) & 1;
                    name_len = e[3];
                    cand.valid_size = le64(e + 8);
                    cand.first_clus = le32(e + 20);
                    cand.size = le64(e + 24);
                    if (cand.valid_size > cand.size)
                        cand.valid_size = cand.size;
                    have_stream = 1;
                    rem_sec--;
                    continue;
                }
                if (state && rem_sec > 0 && have_stream && et == 0xC1) {
                    for (int k = 0; k < 15 && name_pos < name_len; k++)
                        name_buf[name_pos++] = le16(e + 2 + k * 2);
                    rem_sec--;
                    if (rem_sec == 0) {
                        state = 0;
                        if (name_len > 0 && name_pos == name_len &&
                            cmp_u16_ascii(name_buf, name_len, comp, comp_len)) {
                            *out = cand;
                            return 1;
                        }
                    }
                    continue;
                }
                if (state && rem_sec > 0 && (et & 0xC0U) == 0xC0U) {
                    rem_sec--;
                    if (rem_sec == 0) {
                        state = 0;
                        if (have_stream && name_len > 0 && name_pos == name_len &&
                            cmp_u16_ascii(name_buf, name_len, comp, comp_len)) {
                            *out = cand;
                            return 1;
                        }
                    }
                    continue;
                }
                state = 0;
            }
        }
        if (bytes_left != ~0ULL)
            bytes_left -= csize;
        if (no_fat_chain)
            clus++;
        else
            clus = exfat_next(v, clus);
    }
    return 0;
}

static int exfat_lookup(exfat_t *v, const char *path, fs_entry_t *out)
{
    const char *p = path, *comp;
    UINTN clen;
    UINT32 cur_dir = v->root_clus;
    UINT64 cur_size = 0;
    int cur_nfc = 0;
    fs_entry_t ent;

    if (!path || !*path)
        return 0;
    for (;;) {
        clen = next_component(&p, &comp);
        if (!clen)
            return 0;
        if (!exfat_find_in_dir(v, cur_dir, cur_size, cur_nfc, comp, clen, &ent))
            return 0;
        const char *peek = p, *next_c;
        if (!next_component(&peek, &next_c)) {
            if (ent.is_dir)
                return 0;
            *out = ent;
            return 1;
        }
        if (!ent.is_dir || ent.first_clus < 2)
            return 0;
        cur_dir = ent.first_clus;
        cur_size = ent.size;
        cur_nfc = ent.no_fat_chain;
    }
}

static int exfat_read_file(exfat_t *v, const fs_entry_t *ent, UINT8 *dst, UINT64 len)
{
    UINT64 to_read = MIN(len, ent->valid_size);
    UINT64 done = 0;

    if (ent->no_fat_chain) {
        UINT64 need_clus = (to_read + v->clus_bytes - 1) / v->clus_bytes;
        if (ent->first_clus < 2 || need_clus > v->clus_cnt ||
            (UINT64)(ent->first_clus - 2) + need_clus > v->clus_cnt)
            return -1;
        UINT64 boff = v->heap_byte_off + (UINT64)(ent->first_clus - 2) * v->clus_bytes;
        while (done < to_read) {
            UINT64 take = MIN(to_read - done, RUN_MAX_BYTES);
            if (dev_read_bytes(v->dev, boff + done, take, dst + done) != 0)
                return -1;
            done += take;
        }
    } else {
        UINT32 clus = ent->first_clus;
        UINT64 rem = to_read;
        UINT64 max_clus = (to_read + v->clus_bytes - 1) / v->clus_bytes + 1;
        UINT64 seen = 0;

        while (rem > 0) {
            UINT32 run_start = clus, run_len = 1, next = 0;
            int have_next = 0;

            if (clus < 2 || clus >= v->clus_cnt + 2)
                return -1;
            while ((UINT64)run_len * v->clus_bytes < rem &&
                   (UINT64)(run_len + 1) * v->clus_bytes <= RUN_MAX_BYTES) {
                next = exfat_next(v, run_start + run_len - 1);
                have_next = 1;
                if (next != run_start + run_len)
                    break;
                run_len++;
                have_next = 0;
            }
            seen += run_len;
            if (seen > max_clus)
                return -1;

            UINT64 take = MIN(rem, (UINT64)run_len * v->clus_bytes);
            UINT64 boff = v->heap_byte_off + (UINT64)(run_start - 2) * v->clus_bytes;
            if (dev_read_bytes(v->dev, boff, take, dst + done) != 0)
                return -1;
            done += take;
            rem -= take;
            if (rem > 0)
                clus = have_next ? next : exfat_next(v, run_start + run_len - 1);
        }
    }
    if (len > to_read)
        memset(dst + to_read, 0, len - to_read);
    return 0;
}

/* =================================================== Partition & Loader == */

typedef struct {
    UINT64 start_lba;
    UINT64 lba_count;
} part_t;

static void add_part(part_t *parts, UINTN *nparts, UINT64 start, UINT64 count, UINT64 total_blocks)
{
    if (*nparts >= MAX_PARTS || !count || start >= total_blocks || count > total_blocks - start)
        return;
    for (UINTN i = 0; i < *nparts; i++)
        if (parts[i].start_lba == start && parts[i].lba_count == count)
            return;
    parts[*nparts].start_lba = start;
    parts[*nparts].lba_count = count;
    (*nparts)++;
}

static int is_zero16(const UINT8 p[16])
{
    for (int i = 0; i < 16; i++)
        if (p[i])
            return 0;
    return 1;
}

static UINTN scan_partitions(blkdev_t *dev, part_t parts[MAX_PARTS])
{
    UINT8 sec[4096];
    UINTN nparts = 0;
    int has_gpt = 0;

    if (dev->block_size < 512 || dev->block_size > sizeof(sec) || !is_pow2(dev->block_size))
        return 0;
    if (blk_read(dev, 0, 1, sec) != 0)
        return 0;

    /* Check GPT at LBA 1 (protective MBR type 0xEE or direct GPT header). */
    if (dev->block_count >= 3) {
        UINT8 gpt[4096];
        if (blk_read(dev, 1, 1, gpt) == 0 && memcmp(gpt, "EFI PART", 8) == 0) {
            UINT32 hdr_sz = le32(gpt + 12);
            UINT64 ent_lba = le64(gpt + 72);
            UINT32 num_ent = le32(gpt + 80);
            UINT32 ent_sz = le32(gpt + 84);
            if (hdr_sz >= 92 && ent_sz >= 128 && ent_sz <= 1024 && num_ent > 0 && ent_lba >= 2) {
                UINT32 lim = MIN(num_ent, 128U);
                UINT64 ent_base = ent_lba * dev->block_size;
                /* One read for the usual 128 x 128 bytes, not a command per entry. */
                UINT8 *table = bs_alloc(lim * ent_sz);
                has_gpt = 1;
                if (!table || dev_read_bytes(dev, ent_base, lim * ent_sz, table) != 0)
                    lim = 0;
                for (UINT32 i = 0; i < lim && nparts < MAX_PARTS; i++) {
                    const UINT8 *ent = table + i * ent_sz;
                    if (is_zero16(ent))
                        continue;
                    UINT64 s = le64(ent + 32), e = le64(ent + 40);
                    if (s >= 2 && e >= s && e < dev->block_count)
                        add_part(parts, &nparts, s, e - s + 1, dev->block_count);
                }
                if (table)
                    efi_free_pool(table);
            }
        }
    }

    /* Check MBR (primary + EBR extended) if not GPT. */
    if (!has_gpt && sec[510] == 0x55 && sec[511] == 0xAA) {
        int looks_superfloppy = (memcmp(sec + 3, "EXFAT   ", 8) == 0) ||
                                (memcmp(sec + 82, "FAT32   ", 8) == 0);
        if (!looks_superfloppy) {
            for (int i = 0; i < 4; i++) {
                const UINT8 *pe = sec + 446 + i * 16;
                UINT8 st = pe[0], ty = pe[4];
                UINT32 lba = le32(pe + 8), cnt = le32(pe + 12);
                if (!ty || ty == 0xEE || !lba || !cnt)
                    continue;
                if (st != 0x00 && st != 0x80)
                    continue;
                if ((UINT64)lba + cnt > dev->block_count)
                    continue;
                if (ty == 0x05 || ty == 0x0F) {
                    UINT64 ext_base = lba, ebr_lba = lba;
                    for (int step = 0; step < 16 && nparts < MAX_PARTS; step++) {
                        UINT8 ebr[4096];
                        if (blk_read(dev, ebr_lba, 1, ebr) != 0 || ebr[510] != 0x55 || ebr[511] != 0xAA)
                            break;
                        const UINT8 *p0 = ebr + 446, *p1 = ebr + 462;
                        if (p0[4] && le32(p0 + 12))
                            add_part(parts, &nparts, ebr_lba + le32(p0 + 8), le32(p0 + 12), dev->block_count);
                        UINT32 nxt = le32(p1 + 8);
                        if (!p1[4] || !nxt || ext_base + nxt <= ebr_lba)
                            break;
                        ebr_lba = ext_base + nxt;
                    }
                } else {
                    add_part(parts, &nparts, lba, cnt, dev->block_count);
                }
            }
        }
    }

    /* Always include LBA 0 as a superfloppy fallback. */
    add_part(parts, &nparts, 0, dev->block_count, dev->block_count);
    return nparts;
}

static int is_img_path(const char *path)
{
    UINTN n = strlen(path);
    return n >= 4 &&
           path[n - 4] == '.' &&
           tolower_a(path[n - 3]) == 'i' &&
           tolower_a(path[n - 2]) == 'm' &&
           tolower_a(path[n - 1]) == 'g';
}

static int valid_mbr_image(const UINT8 *mbr, UINT64 img_size)
{
    if (mbr[510] != 0x55 || mbr[511] != 0xAA)
        return 0;
    for (UINTN i = 0; i < 4; i++) {
        const UINT8 *e = mbr + 446 + i * 16;
        UINT64 start = (UINT64)le32(e + 8) * 512ULL;
        UINT64 len = (UINT64)le32(e + 12) * 512ULL;
        if (e[4] != 0 && len != 0 && start <= img_size && len <= img_size - start)
            return 1;
    }
    return 0;
}

static EFI_STATUS load_matched_entry(const char *fstype, UINTN part_idx, const char *path,
                                     const fs_entry_t *ent,
                                     int (*read_fn)(void *fs, const fs_entry_t *e, UINT8 *dst, UINT64 len),
                                     void *fs, UINT8 **out_buf, UINT64 *out_size)
{
    EFI_PHYSICAL_ADDRESS phys = 0;
    UINTN pages;

    if (is_img_path(path)) {
        UINT8 mbr[512];
        if (ent->size < sizeof(mbr) || ent->size > (3ULL << 30)) {
            kprintf("usbboot:   p%lu (%s) %s: bad size %lu\n", part_idx, fstype, path, ent->size);
            return EFI_UNSUPPORTED;
        }
        if (read_fn(fs, ent, mbr, sizeof(mbr)) != 0) {
            kprintf("usbboot:   p%lu (%s) %s: header read failed\n", part_idx, fstype, path);
            return EFI_DEVICE_ERROR;
        }
        if (!valid_mbr_image(mbr, ent->size)) {
            kprintf("usbboot:   p%lu (%s) %s: invalid MBR image (%02x %02x)\n",
                    part_idx, fstype, path, mbr[510], mbr[511]);
            return EFI_LOAD_ERROR;
        }
    } else {
        UINT8 hdr[WIM_MAGIC_LEN];
        if (ent->size < WIM_MAGIC_LEN || ent->size > (2ULL << 30)) {
            kprintf("usbboot:   p%lu (%s) %s: bad size %lu\n", part_idx, fstype, path, ent->size);
            return EFI_UNSUPPORTED;
        }
        if (read_fn(fs, ent, hdr, WIM_MAGIC_LEN) != 0) {
            kprintf("usbboot:   p%lu (%s) %s: header read failed\n", part_idx, fstype, path);
            return EFI_DEVICE_ERROR;
        }
        if (memcmp(hdr, WIM_MAGIC, WIM_MAGIC_LEN) != 0) {
            kprintf("usbboot:   p%lu (%s) %s: invalid WIM magic (%02x %02x %02x %02x)\n",
                    part_idx, fstype, path, hdr[0], hdr[1], hdr[2], hdr[3]);
            return EFI_LOAD_ERROR;
        }
    }

    pages = (UINTN)((ent->size + 4095ULL) >> 12);
    if (EFI_ERROR(mm_alloc_pages_high(EfiBootServicesData, pages, &phys))) {
        kprintf("usbboot:   out of memory for %s (%lu MiB)\n", path, ent->size >> 20);
        return EFI_OUT_OF_RESOURCES;
    }
    kprintf("usbboot: reading %s from p%lu (%s, %lu MiB)...\n", path, part_idx, fstype, ent->size >> 20);
    if (read_fn(fs, ent, (UINT8 *)(UINTN)phys, ent->size) != 0) {
        mm_free_pages(phys, pages);
        kprintf("usbboot:   read failed for %s\n", path);
        return EFI_DEVICE_ERROR;
    }
    *out_buf = (UINT8 *)(UINTN)phys;
    *out_size = ent->size;
    return EFI_SUCCESS;
}

static int fat32_read_cb(void *fs, const fs_entry_t *e, UINT8 *dst, UINT64 len)
{
    return fat32_read_file((fat32_t *)fs, e, dst, len);
}

static int exfat_read_cb(void *fs, const fs_entry_t *e, UINT8 *dst, UINT64 len)
{
    return exfat_read_file((exfat_t *)fs, e, dst, len);
}

EFI_STATUS fatfs_load_wim(blkdev_t *dev, const char *const *paths,
                          UINT8 **out_buf, UINT64 *out_size,
                          const char **out_matched_path)
{
    part_t parts[MAX_PARTS];
    UINTN nparts;
    UINT8 *fat_cache;
    EFI_STATUS last_err = EFI_NOT_FOUND;

    if (!dev || !dev->read_blocks || !paths || !out_buf || !out_size)
        return EFI_INVALID_PARAMETER;
    *out_buf = NULL;
    *out_size = 0;
    if (out_matched_path)
        *out_matched_path = NULL;

    nparts = scan_partitions(dev, parts);
    if (!nparts)
        return EFI_NOT_FOUND;

    fat_cache = bs_alloc(FAT_CACHE_BYTES);
    if (!fat_cache)
        return EFI_OUT_OF_RESOURCES;

    for (UINTN i = 0; i < nparts; i++) {
        UINT64 p_off = parts[i].start_lba * dev->block_size;
        UINT64 p_bytes = parts[i].lba_count * dev->block_size;
        exfat_t ex;
        fat32_t f32;

        if (exfat_probe(dev, p_off, p_bytes, &ex)) {
            ex.fat.buf = fat_cache;
            for (UINTN k = 0; paths[k]; k++) {
                fs_entry_t ent;
                if (exfat_lookup(&ex, paths[k], &ent)) {
                    EFI_STATUS st = load_matched_entry("exFAT", i + 1, paths[k], &ent,
                                                       exfat_read_cb, &ex, out_buf, out_size);
                    if (!EFI_ERROR(st)) {
                        if (out_matched_path)
                            *out_matched_path = paths[k];
                        efi_free_pool(fat_cache);
                        return EFI_SUCCESS;
                    }
                    last_err = st;
                }
            }
        } else if (fat32_probe(dev, p_off, p_bytes, &f32)) {
            f32.fat.buf = fat_cache;
            for (UINTN k = 0; paths[k]; k++) {
                fs_entry_t ent;
                if (fat32_lookup(&f32, paths[k], &ent)) {
                    EFI_STATUS st = load_matched_entry("FAT32", i + 1, paths[k], &ent,
                                                       fat32_read_cb, &f32, out_buf, out_size);
                    if (!EFI_ERROR(st)) {
                        if (out_matched_path)
                            *out_matched_path = paths[k];
                        efi_free_pool(fat_cache);
                        return EFI_SUCCESS;
                    }
                    last_err = st;
                }
            }
        }
    }

    efi_free_pool(fat_cache);
    return last_err;
}
