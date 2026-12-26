/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: fatfs.c
/*
 * test_fatfs.c - Unit tests for GPT/MBR/superfloppy + FAT32 & exFAT WIM loader.
 */
#include "shim.h"

typedef struct {
    UINT8 *img;
    UINT64 blocks;
    UINT32 blk_size;
    UINT32 gpt_reads;       /* reads that start at LBA 2, the partition table */
} memdisk_t;

static int mem_read(blkdev_t *dev, UINT64 lba, UINT32 count, void *buf)
{
    memdisk_t *d = (memdisk_t *)dev->ctx;
    if (lba + count > d->blocks)
        return -1;
    d->gpt_reads += lba == 2;
    memcpy(buf, d->img + lba * d->blk_size, (size_t)count * d->blk_size);
    return 0;
}

static void wr16(UINT8 *p, UINT16 v) { p[0] = (UINT8)v; p[1] = (UINT8)(v >> 8); }
static void wr32(UINT8 *p, UINT32 v) { wr16(p, (UINT16)v); wr16(p + 2, (UINT16)(v >> 16)); }
static void wr64(UINT8 *p, UINT64 v) { wr32(p, (UINT32)v); wr32(p + 4, (UINT32)(v >> 32)); }

static UINT8 lfn_chksum(const UINT8 sfn[11])
{
    UINT8 s = 0;
    for (int i = 0; i < 11; i++)
        s = (UINT8)(((s & 1) << 7) + (s >> 1) + sfn[i]);
    return s;
}

static void put_lfn(UINT8 *ent, UINT8 seq, const char *chars13, UINT8 csum)
{
    static const int pos[13] = { 1,3,5,7,9, 14,16,18,20,22,24, 28,30 };
    memset(ent, 0xFF, 32);
    ent[0] = seq;
    ent[11] = 0x0F;
    ent[12] = 0;
    ent[13] = csum;
    ent[26] = 0; ent[27] = 0;
    int ended = 0;
    for (int i = 0; i < 13; i++) {
        UINT16 ch;
        if (ended) {
            ch = 0xFFFF;
        } else if (chars13[i] == '\0') {
            ch = 0x0000;
            ended = 1;
        } else {
            ch = (UINT8)chars13[i];
        }
        wr16(ent + pos[i], ch);
    }
}

static void put_sfn(UINT8 *ent, const char sfn[11], UINT8 attr, UINT32 clus, UINT32 size)
{
    memset(ent, 0, 32);
    memcpy(ent, sfn, 11);
    ent[11] = attr;
    wr16(ent + 20, (UINT16)(clus >> 16));
    wr16(ent + 26, (UINT16)(clus & 0xFFFF));
    wr32(ent + 28, size);
}

static void make_wim_payload(UINT8 *buf, UINTN len, UINT8 seed)
{
    static const UINT8 magic[8] = { 'M','S','W','I','M',0,0,0 };
    for (UINTN i = 0; i < len; i++)
        buf[i] = (UINT8)((i * 131 + seed) & 0xFF);
    if (len >= 8)
        memcpy(buf, magic, 8);
}

/* Build MBR + FAT32 partition with fragmented LFN file \2-libernt\boot.wim */
static void test_mbr_fat32_lfn_fragmented(void)
{
    const UINT32 bps = 512, spc = 2; /* 1024-byte clusters */
    const UINT32 part_lba = 32;
    const UINT32 rsvd = 32, nfats = 2, fatsz = 16;
    const UINT32 total_sec = 2048;
    UINT8 *img = calloc(total_sec, bps);

    /* MBR entry 0 -> FAT32 LBA (0x0C) at part_lba */
    img[510] = 0x55; img[511] = 0xAA;
    UINT8 *pe = img + 446;
    pe[4] = 0x0C;
    wr32(pe + 8, part_lba);
    wr32(pe + 12, total_sec - part_lba);

    /* FAT32 VBR at part_lba */
    UINT8 *vbr = img + part_lba * bps;
    vbr[0] = 0xEB; vbr[1] = 0x58; vbr[2] = 0x90;
    memcpy(vbr + 3, "MSDOS5.0", 8);
    wr16(vbr + 11, bps);
    vbr[13] = (UINT8)spc;
    wr16(vbr + 14, rsvd);
    vbr[16] = (UINT8)nfats;
    wr32(vbr + 32, total_sec - part_lba);
    wr32(vbr + 36, fatsz);
    wr32(vbr + 44, 2); /* RootClus = 2 */
    memcpy(vbr + 82, "FAT32   ", 8);
    vbr[510] = 0x55; vbr[511] = 0xAA;

    UINT8 *fat = vbr + rsvd * bps;
    UINT8 *data = vbr + (rsvd + nfats * fatsz) * bps;
    UINT32 clus_bytes = bps * spc;

    /* FAT entries: 0,1 reserved; 2=root(EOC); 3=dir(EOC); file chain: 5 -> 9 -> 6 -> 7 -> EOC */
    wr32(fat + 0 * 4, 0x0FFFFFF8);
    wr32(fat + 1 * 4, 0x0FFFFFFF);
    wr32(fat + 2 * 4, 0x0FFFFFFF);
    wr32(fat + 3 * 4, 0x0FFFFFFF);
    wr32(fat + 5 * 4, 9);
    wr32(fat + 9 * 4, 6);
    wr32(fat + 6 * 4, 7);
    wr32(fat + 7 * 4, 0x0FFFFFFF);

    /* Root dir (cluster 2): LFN "2-libernt" + SFN "2-LIBE~1   " -> cluster 3 */
    UINT8 *root = data + (2 - 2) * clus_bytes;
    static const UINT8 sfn_dir[11] = { '2','-','L','I','B','E','~','1',' ',' ',' ' };
    put_lfn(root + 0, 0x41, "2-libernt", lfn_chksum(sfn_dir));
    put_sfn(root + 32, (const char *)sfn_dir, 0x10, 3, 0);

    /* Subdir (cluster 3): SFN "BOOT    WIM" -> cluster 5, size 3500 bytes (4 clusters) */
    const UINT32 fsize = 3500;
    UINT8 *subdir = data + (3 - 2) * clus_bytes;
    put_sfn(subdir + 0, "BOOT    WIM", 0x20, 5, fsize);

    UINT8 expected[3500];
    make_wim_payload(expected, fsize, 0x17);
    memcpy(data + (5 - 2) * clus_bytes, expected + 0 * clus_bytes, clus_bytes);
    memcpy(data + (9 - 2) * clus_bytes, expected + 1 * clus_bytes, clus_bytes);
    memcpy(data + (6 - 2) * clus_bytes, expected + 2 * clus_bytes, clus_bytes);
    memcpy(data + (7 - 2) * clus_bytes, expected + 3 * clus_bytes, fsize - 3 * clus_bytes);

    memdisk_t md = { .img = img, .blocks = total_sec, .blk_size = bps };
    blkdev_t blk = { .ctx = &md, .read_blocks = mem_read, .block_size = bps, .block_count = total_sec, .max_blocks = 128 };
    static const char *const paths[] = { "\\boot.wim", "\\2-libernt\\boot.wim", NULL };

    UINT8 *out = NULL;
    UINT64 out_sz = 0;
    const char *loaded = NULL;
    CHECK_ST(fatfs_load_wim(&blk, paths, &out, &out_sz, &loaded), EFI_SUCCESS);
    CHECK_EQ(out_sz, fsize);
    CHECK(loaded && !strcmp(loaded, "\\2-libernt\\boot.wim"));
    CHECK(out && !memcmp(out, expected, fsize));

    if (out)
        mm_free_pages((UINT64)(uintptr_t)out, (out_sz + 4095) / 4096);

    memcpy(fat + fatsz * bps, fat, fatsz * bps);
    wr32(fat + 5 * 4, 0x0FFFFFFF); /* inactive copy cannot load the whole file */
    wr16(vbr + 40, 0x81);        /* mirroring off, FAT 1 active */
    CHECK_ST(fatfs_load_wim(&blk, paths, &out, &out_sz, &loaded), EFI_SUCCESS);
    CHECK_EQ(out_sz, fsize);
    CHECK(out && !memcmp(out, expected, fsize));
    if (out)
        mm_free_pages((UINT64)(uintptr_t)out, (out_sz + 4095) / 4096);

    wr32(fat + 5 * 4, 9);
    wr16(vbr + 40, 0x82);        /* neither of the two FAT copies can be selected */
    CHECK_ST(fatfs_load_wim(&blk, paths, &out, &out_sz, &loaded), EFI_NOT_FOUND);
    CHECK(out == NULL);
    free(img);
}

/* exFAT checksum helper for entry set (excluding bytes 2..3 of primary entry) */
static UINT16 exfat_set_checksum(const UINT8 *entries, UINTN count)
{
    UINT16 sum = 0;
    for (UINTN i = 0; i < count * 32; i++) {
        if (i == 2 || i == 3) continue;
        sum = (UINT16)(((sum & 1) ? 0x8000 : 0) + (sum >> 1) + entries[i]);
    }
    return sum;
}

static void exfat_put_entry_set(UINT8 *dst, const char *name, UINT16 attr,
                                UINT8 flags, UINT32 first_clus, UINT64 size)
{
    UINTN nlen = strlen(name);
    UINTN name_ents = (nlen + 14) / 15;
    UINTN total_ents = 2 + name_ents;
    memset(dst, 0, total_ents * 32);

    /* 0x85 File */
    dst[0] = 0x85;
    dst[1] = (UINT8)(1 + name_ents);
    wr16(dst + 4, attr);

    /* 0xC0 Stream Extension */
    UINT8 *se = dst + 32;
    se[0] = 0xC0;
    se[1] = flags;
    se[3] = (UINT8)nlen;
    wr64(se + 8, size);
    wr32(se + 20, first_clus);
    wr64(se + 24, size);

    /* 0xC1 File Name */
    for (UINTN e = 0; e < name_ents; e++) {
        UINT8 *ne = dst + (2 + e) * 32;
        ne[0] = 0xC1;
        for (UINTN i = 0; i < 15 && e * 15 + i < nlen; i++)
            wr16(ne + 2 + i * 2, (UINT8)name[e * 15 + i]);
    }

    wr16(dst + 2, exfat_set_checksum(dst, total_ents));
}

/* Build GPT + exFAT (testing both NoFatChain=1 contiguous and NoFatChain=0 fragmented + custom wim=) */
static void test_gpt_exfat_contiguous_and_chained(void)
{
    const UINT32 bps = 512, spc = 2; /* 1024-byte clusters */
    const UINT32 part_lba = 64;
    const UINT32 fat_off = 24, fat_len = 16, heap_off = 48;
    const UINT32 total_sec = 2048;
    UINT8 *img = calloc(total_sec, bps);

    /* Protective MBR */
    img[510] = 0x55; img[511] = 0xAA;
    img[446 + 4] = 0xEE;
    wr32(img + 446 + 8, 1);
    wr32(img + 446 + 12, total_sec - 1);

    /* GPT header at LBA 1 */
    UINT8 *gpt = img + 1 * bps;
    memcpy(gpt, "EFI PART", 8);
    wr32(gpt + 12, 92);  /* HeaderSize = 92 */
    wr64(gpt + 72, 2);   /* PartitionEntryLBA = 2 */
    wr32(gpt + 80, 4);   /* NumberOfPartitionEntries = 4 */
    wr32(gpt + 84, 128); /* SizeOfPartitionEntry = 128 */

    /* GPT entry 0 at LBA 2: Basic Data GUID */
    UINT8 *gpe = img + 2 * bps;
    gpe[0] = 0xA2; /* non-zero type GUID */
    wr64(gpe + 32, part_lba);
    wr64(gpe + 40, total_sec - 1);

    /* exFAT VBR at part_lba */
    UINT8 *vbr = img + part_lba * bps;
    vbr[0] = 0xEB; vbr[1] = 0x76; vbr[2] = 0x90;
    memcpy(vbr + 3, "EXFAT   ", 8);
    wr64(vbr + 72, total_sec - part_lba);
    wr32(vbr + 80, fat_off);
    wr32(vbr + 84, fat_len);
    wr32(vbr + 88, heap_off);
    wr32(vbr + 92, 512); /* ClusterCount */
    wr32(vbr + 96, 2);   /* FirstClusterOfRootDirectory = 2 */
    vbr[108] = 9;        /* 512 bytes/sector */
    vbr[109] = 1;        /* 2 sectors/cluster */
    vbr[110] = 1;        /* NumberOfFats */
    vbr[510] = 0x55; vbr[511] = 0xAA;

    UINT8 *fat = vbr + fat_off * bps;
    UINT8 *heap = vbr + heap_off * bps;
    UINT32 cb = bps * spc;

    /* Root dir at cluster 2 (NoFatChain=0 -> EOC in FAT) */
    wr32(fat + 0 * 4, 0xFFFFFFF8);
    wr32(fat + 1 * 4, 0xFFFFFFFF);
    wr32(fat + 2 * 4, 0xFFFFFFFF); /* root */
    wr32(fat + 3 * 4, 0xFFFFFFFF); /* subdir "custom" */
    /* Fragmented file in subdir: cluster 12 -> 15 -> 13 -> EOC */
    wr32(fat + 12 * 4, 15);
    wr32(fat + 15 * 4, 13);
    wr32(fat + 13 * 4, 0xFFFFFFFF);

    /* File 1 in root: \boot.wim, NoFatChain=1 (flags=0x03), clusters 4..7, 3700 bytes */
    const UINT32 sz1 = 3700;
    UINT8 exp1[3700];
    make_wim_payload(exp1, sz1, 0x42);
    memcpy(heap + (4 - 2) * cb, exp1, sz1);

    /* File 2 in \custom\my_long_test_image.wim, NoFatChain=0 (flags=0x01), clusters 12->15->13, 2800 bytes */
    const UINT32 sz2 = 2800;
    UINT8 exp2[2800];
    make_wim_payload(exp2, sz2, 0x99);
    memcpy(heap + (12 - 2) * cb, exp2 + 0 * cb, cb);
    memcpy(heap + (15 - 2) * cb, exp2 + 1 * cb, cb);
    memcpy(heap + (13 - 2) * cb, exp2 + 2 * cb, sz2 - 2 * cb);

    /* File 3 in root: \bad.wim with invalid WIM magic */
    UINT8 bad[64];
    memset(bad, 'X', sizeof bad);
    memcpy(heap + (20 - 2) * cb, bad, sizeof bad);

    /* Populate root directory (cluster 2) */
    UINT8 *rdir = heap + (2 - 2) * cb;
    exfat_put_entry_set(rdir + 0 * 32, "boot.wim", 0x20, 0x03, 4, sz1);
    exfat_put_entry_set(rdir + 3 * 32, "custom", 0x10, 0x01, 3, cb);
    exfat_put_entry_set(rdir + 6 * 32, "bad.wim", 0x20, 0x03, 20, sizeof bad);

    /* Populate subdir "custom" (cluster 3): 22-char filename (2 Name entries!) */
    UINT8 *sdir = heap + (3 - 2) * cb;
    exfat_put_entry_set(sdir, "my_long_test_image.wim", 0x20, 0x01, 12, sz2);

    memdisk_t md = { .img = img, .blocks = total_sec, .blk_size = bps };
    blkdev_t blk = { .ctx = &md, .read_blocks = mem_read, .block_size = bps, .block_count = total_sec, .max_blocks = 128 };

    /* 1. Default search finds \boot.wim (NoFatChain=1) */
    static const char *const def_paths[] = { "\\boot.wim", "\\2-libernt\\boot.wim", NULL };
    UINT8 *out = NULL;
    UINT64 out_sz = 0;
    const char *loaded = NULL;
    CHECK_ST(fatfs_load_wim(&blk, def_paths, &out, &out_sz, &loaded), EFI_SUCCESS);
    CHECK_EQ(out_sz, sz1);
    CHECK(loaded && !strcmp(loaded, "\\boot.wim"));
    CHECK(out && !memcmp(out, exp1, sz1));
    CHECK_EQ(md.gpt_reads, 1);      /* the four entries of the table in one read */
    if (out) mm_free_pages((UINT64)(uintptr_t)out, (out_sz + 4095) / 4096);

    /* 2. Custom wim= path finds fragmented NoFatChain=0 file with 2-entry UTF-16 name */
    static const char *const cust_paths[] = { "/CUSTOM/MY_LONG_TEST_IMAGE.WIM", "\\boot.wim", NULL };
    out = NULL; out_sz = 0; loaded = NULL;
    CHECK_ST(fatfs_load_wim(&blk, cust_paths, &out, &out_sz, &loaded), EFI_SUCCESS);
    CHECK_EQ(out_sz, sz2);
    CHECK(out && !memcmp(out, exp2, sz2));
    if (out) mm_free_pages((UINT64)(uintptr_t)out, (out_sz + 4095) / 4096);

    /* 3. Bad WIM magic is rejected and falls back cleanly to \boot.wim */
    static const char *const bad_paths[] = { "\\bad.wim", "\\boot.wim", NULL };
    out = NULL; out_sz = 0; loaded = NULL;
    CHECK_ST(fatfs_load_wim(&blk, bad_paths, &out, &out_sz, &loaded), EFI_SUCCESS);
    CHECK(loaded && !strcmp(loaded, "\\boot.wim"));
    CHECK_EQ(out_sz, sz1);
    if (out) mm_free_pages((UINT64)(uintptr_t)out, (out_sz + 4095) / 4096);

    /* 4. Valid .img (MBR 0x55AA + partition) loads; bad .img is rejected and falls back */
    const UINT32 img_sz = 2048;
    UINT8 good_img[2048];
    memset(good_img, 0x5A, sizeof good_img);
    memset(good_img, 0, 512);
    good_img[510] = 0x55;
    good_img[511] = 0xAA;
    good_img[446 + 4] = 0x07;
    wr32(good_img + 446 + 8, 1);
    wr32(good_img + 446 + 12, 3);
    memcpy(heap + (24 - 2) * cb, good_img, img_sz);

    UINT8 bad_img[1024];
    memset(bad_img, 0, sizeof bad_img);
    memcpy(heap + (28 - 2) * cb, bad_img, sizeof bad_img);

    exfat_put_entry_set(rdir + 9 * 32, "bad.img", 0x20, 0x03, 28, sizeof bad_img);
    exfat_put_entry_set(rdir + 12 * 32, "LiberNT-ram.img", 0x20, 0x03, 24, img_sz);

    static const char *const img_paths[] = { "\\bad.img", "\\LiberNT-ram.img", NULL };
    out = NULL; out_sz = 0; loaded = NULL;
    CHECK_ST(fatfs_load_wim(&blk, img_paths, &out, &out_sz, &loaded), EFI_SUCCESS);
    CHECK(loaded && !strcmp(loaded, "\\LiberNT-ram.img"));
    CHECK_EQ(out_sz, img_sz);
    CHECK(out && !memcmp(out, good_img, img_sz));
    if (out) mm_free_pages((UINT64)(uintptr_t)out, (out_sz + 4095) / 4096);

    free(img);
}

/* Superfloppy 4096-byte sector FAT32 (no MBR/GPT) */
static void test_superfloppy_4k_fat32(void)
{
    const UINT32 bps = 4096, spc = 1;
    const UINT32 rsvd = 4, nfats = 1, fatsz = 4;
    const UINT32 total_sec = 64;
    UINT8 *img = calloc(total_sec, bps);

    UINT8 *vbr = img;
    vbr[0] = 0xEB; vbr[1] = 0x58; vbr[2] = 0x90;
    wr16(vbr + 11, bps);
    vbr[13] = (UINT8)spc;
    wr16(vbr + 14, rsvd);
    vbr[16] = (UINT8)nfats;
    wr32(vbr + 32, total_sec);
    wr32(vbr + 36, fatsz);
    wr32(vbr + 44, 2);
    memcpy(vbr + 82, "FAT32   ", 8);
    vbr[510] = 0x55; vbr[511] = 0xAA;

    UINT8 *fat = vbr + rsvd * bps;
    UINT8 *data = vbr + (rsvd + nfats * fatsz) * bps;
    wr32(fat + 0 * 4, 0x0FFFFFF8);
    wr32(fat + 1 * 4, 0x0FFFFFFF);
    wr32(fat + 2 * 4, 0x0FFFFFFF);
    wr32(fat + 3 * 4, 4);
    wr32(fat + 4 * 4, 0x0FFFFFFF);

    const UINT32 fsize = 5000;
    UINT8 exp[5000];
    make_wim_payload(exp, fsize, 0xC3);
    put_sfn(data + 0, "BOOT    WIM", 0x20, 3, fsize);
    memcpy(data + (3 - 2) * bps, exp, fsize);

    memdisk_t md = { .img = img, .blocks = total_sec, .blk_size = bps };
    blkdev_t blk = { .ctx = &md, .read_blocks = mem_read, .block_size = bps, .block_count = total_sec, .max_blocks = 16 };
    static const char *const paths[] = { "\\boot.wim", NULL };

    UINT8 *out = NULL;
    UINT64 out_sz = 0;
    const char *loaded = NULL;
    CHECK_ST(fatfs_load_wim(&blk, paths, &out, &out_sz, &loaded), EFI_SUCCESS);
    CHECK_EQ(out_sz, fsize);
    CHECK(out && !memcmp(out, exp, fsize));
    if (out) mm_free_pages((UINT64)(uintptr_t)out, (out_sz + 4095) / 4096);
    free(img);
}

int main(void)
{
    unit_setup_bs();
    UINTN pool_start = unit_pool_outstanding();
    test_mbr_fat32_lfn_fragmented();
    test_gpt_exfat_contiguous_and_chained();
    test_superfloppy_4k_fat32();
    CHECK_EQ(unit_pool_outstanding(), pool_start);
    return unit_report();
}
