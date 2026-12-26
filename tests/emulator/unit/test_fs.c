/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: fs.c unxz.c xz/xz_crc32.c xz/xz_dec_stream.c xz/xz_dec_lzma2.c xz/xz_dec_bcj.c
/*
 * test_fs.c - fs.c: the initramfs cpio as an in-memory SimpleFileSystem.
 * Real images (build/boot*.cpio, compared byte-exactly with $ISO), a
 * synthetic cpio (hardlinks, duplicates, concatenated archives, symlinks,
 * compressed magics, corruption), and fuzzing (truncations + byte flips).
 */
#define _GNU_SOURCE
#include "shim.h"

#define W(s) ((CHAR16 *)u"" s)
#define RW  (EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE)
#define RWC (EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE)

static UINT64 rng_state = 0x9E3779B97F4A7C15ULL;
static UINT64 rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return rng_state;
}

static int log_has(const char *s) { return strstr(unit_log, s) != NULL; }

static EFI_FILE_PROTOCOL *vol_root(void)
{
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *sfs = NULL;
    EFI_FILE_PROTOCOL *r = NULL;
    CHECK_ST(efi_handle_protocol(g_vol_handle, (EFI_GUID *)&gSfsGuid, (void **)&sfs), EFI_SUCCESS);
    if (!sfs) return NULL;
    CHECK_ST(sfs->OpenVolume(sfs, &r), EFI_SUCCESS);
    return r;
}

/* Open read-only; NULL (and *NewHandle checked to be NULL) on failure. */
static EFI_FILE_PROTOCOL *op_st(EFI_FILE_PROTOCOL *d, CHAR16 *path, EFI_STATUS *pst)
{
    EFI_FILE_PROTOCOL *f = (EFI_FILE_PROTOCOL *)(UINTN)1;
    EFI_STATUS st = d->Open(d, &f, path, EFI_FILE_MODE_READ, 0);
    if (pst) *pst = st;
    if (st) { CHECK(f == NULL); return NULL; }
    return f;
}
static EFI_FILE_PROTOCOL *op(EFI_FILE_PROTOCOL *d, CHAR16 *path) { return op_st(d, path, NULL); }

static EFI_STATUS open_st(EFI_FILE_PROTOCOL *d, CHAR16 *path, UINT64 mode)
{
    EFI_FILE_PROTOCOL *f = (EFI_FILE_PROTOCOL *)(UINTN)1;
    EFI_STATUS st = d->Open(d, &f, path, mode, 0);
    if (st) CHECK(f == NULL);
    else f->Close(f);
    return st;
}

static UINT64 info_buf[1024];
static EFI_FILE_INFO *get_info(EFI_FILE_PROTOCOL *f)
{
    UINTN n = 0;
    CHECK_ST(f->GetInfo(f, (EFI_GUID *)&gFileInfoGuid, &n, NULL), EFI_BUFFER_TOO_SMALL);
    CHECK(n > 80 && n <= sizeof info_buf);
    UINTN need = n;
    n = sizeof info_buf;
    memset(info_buf, 0xAA, sizeof info_buf);
    CHECK_ST(f->GetInfo(f, (EFI_GUID *)&gFileInfoGuid, &n, info_buf), EFI_SUCCESS);
    CHECK_EQ(n, need);
    CHECK_EQ(((EFI_FILE_INFO *)info_buf)->Size, need);
    return (EFI_FILE_INFO *)info_buf;
}

/* not wcslen(): ASan's wchar_t (32-bit) interceptor overrides the shim's */
static size_t w16len(const CHAR16 *w)
{
    size_t n = 0;
    while (w[n]) n++;
    return n;
}

static void w2a(const CHAR16 *w, char *a, size_t cap)
{
    size_t i = 0;
    for (; w[i] && i + 1 < cap; i++) a[i] = w[i] < 0x80 ? (char)w[i] : '?';
    a[i] = 0;
}

/* Reads a whole file in random chunk sizes; returns malloc'd data. */
static UINT8 *slurp(EFI_FILE_PROTOCOL *d, CHAR16 *path, UINT64 *size, UINTN maxchunk)
{
    EFI_FILE_PROTOCOL *f = op(d, path);
    if (!f) return NULL;
    UINT64 fsz = get_info(f)->FileSize, pos = 0;
    UINT8 *out = malloc(fsz + 1);
    for (;;) {
        UINTN want = 1 + rnd() % maxchunk, n = want;
        EFI_STATUS st = f->Read(f, &n, out + pos);
        CHECK_ST(st, EFI_SUCCESS);
        if (st || !n) break;
        CHECK(n <= want && pos + n <= fsz);
        pos += n;
        if (pos > fsz) break;
    }
    CHECK_EQ(pos, fsz);
    CHECK_ST(f->Close(f), EFI_SUCCESS);
    *size = pos;
    return out;
}

static int file_is(EFI_FILE_PROTOCOL *root, CHAR16 *path, const char *want)
{
    UINT64 n = 0;
    UINT8 *d = slurp(root, path, &n, 3);
    int ok = d && n == strlen(want) && !memcmp(d, want, n);
    if (!ok) {
        char a[256];
        w2a(path, a, sizeof a);
        fprintf(stderr, "file_is(%s): got %s'%.*s'\n", a, d ? "" : "(open failed) ", d ? (int)n : 0,
                d ? (const char *)d : "");
    }
    free(d);
    return ok;
}

/* Compares a volume file with the $ISO original, reading random chunks. */
static void check_file(EFI_FILE_PROTOCOL *d, CHAR16 *path, const char *iso_rel, UINTN maxchunk)
{
    const char *p = unit_path("ISO", iso_rel);
    char a[256];
    w2a(path, a, sizeof a);
    if (!unit_exists(p)) { fprintf(stderr, "missing %s\n", p); CHECK(!"ISO file missing"); return; }
    UINTN osz;
    UINT8 *orig = unit_read_file(p, &osz);
    EFI_FILE_PROTOCOL *f = op(d, path);
    CHECK(f != NULL);
    if (!f) { fprintf(stderr, "cannot open %s\n", a); free(orig); return; }
    CHECK_EQ(get_info(f)->FileSize, osz);
    UINT8 *buf = malloc(maxchunk);
    UINT64 pos = 0;
    for (;;) {
        UINTN want = 1 + rnd() % maxchunk, n = want;
        EFI_STATUS st = f->Read(f, &n, buf);
        CHECK_ST(st, EFI_SUCCESS);
        if (st || !n) break;
        CHECK(n <= want);
        if (n > osz - pos || memcmp(buf, orig + pos, n)) {
            fprintf(stderr, "%s: data mismatch at %lu\n", a, pos);
            CHECK(!"data mismatch");
            break;
        }
        pos += n;
    }
    CHECK_EQ(pos, osz);
    UINT64 gp = 0;
    CHECK_ST(f->GetPosition(f, &gp), EFI_SUCCESS);
    CHECK_EQ(gp, osz);
    CHECK_ST(f->Close(f), EFI_SUCCESS);
    free(buf);
    free(orig);
}

/* LiberNT FwReadDeviceFile: GetInfo into 80+520 bytes, AllocatePages, 8 MiB Reads. */
static void check_like_libernt(EFI_FILE_PROTOCOL *root, CHAR16 *path, const char *iso_rel)
{
    UINT64 ib[(80 + 520) / 8];
    UINTN n = sizeof ib, osz;
    EFI_FILE_PROTOCOL *f = op(root, path);
    CHECK(f != NULL);
    if (!f) return;
    CHECK_ST(f->GetInfo(f, (EFI_GUID *)&gFileInfoGuid, &n, ib), EFI_SUCCESS);
    UINT64 size = ((EFI_FILE_INFO *)ib)->FileSize, done = 0;
    UINT8 *data = malloc(size), *orig = unit_read_file(unit_path("ISO", iso_rel), &osz);
    CHECK_EQ(size, osz);
    while (done < size) {
        UINTN chunk = size - done > (8u << 20) ? (8u << 20) : size - done;
        CHECK_ST(f->Read(f, &chunk, data + done), EFI_SUCCESS);
        if (!chunk) break;
        done += chunk;
    }
    CHECK_EQ(done, size);
    CHECK(done == osz && !memcmp(data, orig, osz));
    CHECK_ST(f->Close(f), EFI_SUCCESS);
    free(data);
    free(orig);
}

/* Lists a directory checking the BUFFER_TOO_SMALL protocol; returns count. */
static int list_dir(EFI_FILE_PROTOCOL *d, char names[][64], UINT64 *attr, UINT64 *size, int max)
{
    int cnt = 0;
    for (;;) {
        UINTN n = 0, need;
        EFI_STATUS st = d->Read(d, &n, NULL);
        if (!st) { CHECK_EQ(n, 0); break; }
        CHECK_ST(st, EFI_BUFFER_TOO_SMALL);
        if (st != EFI_BUFFER_TOO_SMALL || n <= 80 || n > sizeof info_buf) break;
        need = n;
        n = need - 1;
        CHECK_ST(d->Read(d, &n, info_buf), EFI_BUFFER_TOO_SMALL);
        CHECK_EQ(n, need);
        UINT8 *exact = malloc(need);     /* exact size: ASan catches overruns */
        n = need;
        CHECK_ST(d->Read(d, &n, exact), EFI_SUCCESS);
        CHECK_EQ(n, need);
        EFI_FILE_INFO *fi = (EFI_FILE_INFO *)exact;
        CHECK_EQ(fi->Size, need);
        CHECK_EQ(80 + (w16len(fi->FileName) + 1) * 2, need);
        if (cnt < max) {
            w2a(fi->FileName, names[cnt], 64);
            if (attr) attr[cnt] = fi->Attribute;
            if (size) size[cnt] = fi->FileSize;
        }
        free(exact);
        cnt++;
    }
    return cnt;
}

static int find_name(char names[][64], int n, const char *s)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(names[i], s)) return i;
    return -1;
}

/* ------------------------------------------------------------ real images */

static void test_api(EFI_FILE_PROTOCOL *root, const UINT8 *cpio, UINTN cpio_size)
{
    EFI_FILE_PROTOCOL *f, *d, *h;
    UINT8 *orig;
    UINTN osz, n;
    UINT64 pos;
    UINT8 buf[64];

    /* write/create modes, invalid modes, missing files */
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\BOOTX64.EFI"), RW), EFI_SUCCESS);
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\new.txt"), RWC), EFI_SUCCESS);
    CHECK_ST(open_st(root, W("\\bootlog.txt"), RWC), EFI_SUCCESS);
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\BOOTX64.EFI"), EFI_FILE_MODE_WRITE), EFI_INVALID_PARAMETER);
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\BOOTX64.EFI"), EFI_FILE_MODE_READ | EFI_FILE_MODE_CREATE),
             EFI_INVALID_PARAMETER);
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\BOOTX64.EFI"), 0), EFI_INVALID_PARAMETER);
    h = (EFI_FILE_PROTOCOL *)(UINTN)1;
    CHECK_ST(root->Open(root, &h, NULL, EFI_FILE_MODE_READ, 0), EFI_INVALID_PARAMETER);
    CHECK(h == NULL);
    CHECK_ST(root->Open(root, NULL, W("\\EFI"), EFI_FILE_MODE_READ, 0), EFI_INVALID_PARAMETER);
    CHECK_ST(open_st(root, W("\\nope"), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\BOOTX64.EF"), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\BOOTX64.EFIX"), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\BOOTX64.EFI\\"), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\BOOTX64.EFI\\x"), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\BOOTX64.EFI\\."), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
    CHECK_ST(open_st(root, W("\\EFI\\Microsoft\\Boot\\bootmgfw.efi"), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
    CHECK_ST(open_st(root, W("\\EFI\\LiberNT\\Boot\\BCD.LOG1"), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
    CHECK_ST(open_st(root, W("\\EFI\\BOOT\\"), EFI_FILE_MODE_READ), EFI_SUCCESS);
    CHECK_ST(open_st(root, W(""), EFI_FILE_MODE_READ), EFI_SUCCESS);
    CHECK_ST(open_st(root, W("\\"), EFI_FILE_MODE_READ), EFI_SUCCESS);
    CHECK_ST(open_st(root, W(".."), EFI_FILE_MODE_READ), EFI_SUCCESS);

    /* Copy-on-write, rename, truncate and delete in the in-memory volume. */
    h = NULL;
    CHECK_ST(root->Open(root, &h, W("\\EFI\\BOOT\\new.txt"), RW, 0), EFI_SUCCESS);
    if (h) {
        UINT64 raw[20] = { 0 };
        EFI_FILE_INFO *info = (EFI_FILE_INFO *)raw;
        static const CHAR16 renamed[] = u"renamed.txt";
        n = 5;
        CHECK_ST(h->Write(h, &n, "hello"), EFI_SUCCESS);
        CHECK_EQ(n, 5);
        CHECK_ST(h->SetPosition(h, 0), EFI_SUCCESS);
        n = sizeof buf;
        CHECK_ST(h->Read(h, &n, buf), EFI_SUCCESS);
        CHECK(n == 5 && !memcmp(buf, "hello", 5));
        info->Size = 80 + ARRAY_SIZE(renamed) * 2;
        info->FileSize = 3;
        memcpy(info->FileName, renamed, ARRAY_SIZE(renamed) * 2);
        CHECK_ST(h->SetInfo(h, (EFI_GUID *)&gFileInfoGuid, info->Size, info), EFI_SUCCESS);
        CHECK_ST(h->Close(h), EFI_SUCCESS);
        h = op(root, W("\\EFI\\BOOT\\renamed.txt"));
        CHECK(h != NULL);
        if (h) {
            n = sizeof buf;
            CHECK_ST(h->Read(h, &n, buf), EFI_SUCCESS);
            CHECK(n == 3 && !memcmp(buf, "hel", 3));
            CHECK_ST(h->Close(h), EFI_SUCCESS);
        }
        CHECK_ST(root->Open(root, &h, W("\\EFI\\BOOT\\renamed.txt"), RW, 0), EFI_SUCCESS);
        CHECK_ST(h->Delete(h), EFI_SUCCESS);
        CHECK_ST(open_st(root, W("\\EFI\\BOOT\\renamed.txt"), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
    }

    /* file handle: Write/SetInfo/Flush/positions/GetInfo */
    orig = unit_read_file(unit_path("ISO", "efi/boot/bootx64.efi"), &osz);
    f = op(root, W("\\EFI\\BOOT\\BOOTX64.EFI"));
    CHECK(f != NULL);
    if (f) {
        n = 4;
        CHECK_ST(f->Write(f, &n, buf), EFI_WRITE_PROTECTED);
        CHECK_ST(f->SetInfo(f, (EFI_GUID *)&gFileInfoGuid, 0, buf), EFI_INVALID_PARAMETER);
        CHECK_ST(f->Flush(f), EFI_SUCCESS);
        EFI_FILE_INFO *fi = get_info(f);
        char a[64];
        w2a(fi->FileName, a, sizeof a);
        CHECK(!strcmp(a, "BOOTX64.EFI"));
        CHECK_EQ(fi->FileSize, osz);
        CHECK_EQ(fi->PhysicalSize, (osz + 511) & ~511ULL);
        CHECK_EQ(fi->Attribute, 0);
        CHECK(fi->ModificationTime.Year >= 2024 && fi->ModificationTime.Month >= 1 &&
              fi->ModificationTime.Month <= 12);
        n = 10;
        CHECK_ST(f->GetInfo(f, (EFI_GUID *)&gFileInfoGuid, &n, buf), EFI_BUFFER_TOO_SMALL);
        CHECK_EQ(n, 80 + 12 * 2);
        n = 100;
        CHECK_ST(f->GetInfo(f, (EFI_GUID *)&gTextInGuid, &n, buf), EFI_UNSUPPORTED);
        CHECK_ST(f->GetInfo(f, NULL, &n, buf), EFI_INVALID_PARAMETER);
        CHECK_ST(f->GetPosition(f, NULL), EFI_INVALID_PARAMETER);

        CHECK_ST(f->SetPosition(f, 10), EFI_SUCCESS);
        n = 16;
        CHECK_ST(f->Read(f, &n, buf), EFI_SUCCESS);
        CHECK(n == 16 && !memcmp(buf, orig + 10, 16));
        CHECK_ST(f->GetPosition(f, &pos), EFI_SUCCESS);
        CHECK_EQ(pos, 26);
        n = 5;
        CHECK_ST(f->Read(f, &n, NULL), EFI_INVALID_PARAMETER);
        CHECK_ST(f->Read(f, NULL, buf), EFI_INVALID_PARAMETER);
        CHECK_ST(f->SetPosition(f, ~0ULL), EFI_SUCCESS);
        CHECK_ST(f->GetPosition(f, &pos), EFI_SUCCESS);
        CHECK_EQ(pos, osz);
        n = sizeof buf;
        CHECK_ST(f->Read(f, &n, buf), EFI_SUCCESS);
        CHECK_EQ(n, 0);
        CHECK_ST(f->SetPosition(f, osz - 3), EFI_SUCCESS);
        n = sizeof buf;
        CHECK_ST(f->Read(f, &n, buf), EFI_SUCCESS);
        CHECK(n == 3 && !memcmp(buf, orig + osz - 3, 3));
        CHECK_ST(f->SetPosition(f, osz + 1), EFI_SUCCESS);
        n = sizeof buf;
        CHECK_ST(f->Read(f, &n, buf), EFI_DEVICE_ERROR);

        /* Open relative to a file handle: "" duplicates, names fail, absolute works */
        h = op(f, W(""));
        CHECK(h != NULL);
        if (h) { CHECK_EQ(get_info(h)->FileSize, osz); h->Close(h); }
        CHECK_ST(open_st(f, W("x"), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
        CHECK_ST(open_st(f, W("\\EFI\\LiberNT"), EFI_FILE_MODE_READ), EFI_SUCCESS);
        CHECK_ST(f->Close(f), EFI_SUCCESS);
    }
    free(orig);

    /* Delete: closes the handle, warns */
    f = op(root, W("\\EFI\\LiberNT\\Boot\\BCD"));
    CHECK(f != NULL);
    if (f) CHECK_ST(f->Delete(f), EFI_WARN_DELETE_FAILURE);

    /* directory handle */
    d = op(root, W("\\efi\\libernt\\boot"));
    CHECK(d != NULL);
    if (d) {
        char names[16][64];
        UINT64 attr[16], size[16];
        int cnt = list_dir(d, names, attr, size, 16);
        CHECK_EQ(cnt, 4);
        int i;
        CHECK((i = find_name(names, cnt, ".")) >= 0 && attr[i] == EFI_FILE_DIRECTORY);
        CHECK((i = find_name(names, cnt, "..")) >= 0 && attr[i] == EFI_FILE_DIRECTORY);
        CHECK((i = find_name(names, cnt, "BCD")) >= 0 && attr[i] == 0 && size[i] == 16384);
        CHECK(find_name(names, cnt, "winload.efi") >= 0);
        n = sizeof buf;
        CHECK_ST(d->Read(d, &n, buf), EFI_SUCCESS);     /* still at the end */
        CHECK_EQ(n, 0);
        CHECK_ST(d->SetPosition(d, 1), EFI_UNSUPPORTED);
        CHECK_ST(d->GetPosition(d, &pos), EFI_UNSUPPORTED);
        CHECK_ST(d->SetPosition(d, 0), EFI_SUCCESS);
        CHECK_EQ(list_dir(d, names, NULL, NULL, 16), 4);
        n = 4;
        CHECK_ST(d->Write(d, &n, buf), EFI_UNSUPPORTED);
        EFI_FILE_INFO *fi = get_info(d);
        char a[64];
        w2a(fi->FileName, a, sizeof a);
        CHECK(!strcmp(a, "Boot"));
        CHECK_EQ(fi->Attribute, EFI_FILE_DIRECTORY);
        /* ".." from here */
        h = op(d, W(".."));
        CHECK(h != NULL);
        if (h) {
            w2a(get_info(h)->FileName, a, sizeof a);
            CHECK(!strcmp(a, "LiberNT"));
            h->Close(h);
        }
        CHECK_ST(d->Close(d), EFI_SUCCESS);
    }

    /* root: name "", no "."/".." entries */
    {
        char names[16][64];
        UINT64 attr[16];
        EFI_FILE_INFO *fi = get_info(root);
        CHECK_EQ(fi->FileName[0], 0);
        CHECK_EQ(fi->Size, 82);
        CHECK_EQ(fi->Attribute, EFI_FILE_DIRECTORY);
        CHECK_ST(root->SetPosition(root, 0), EFI_SUCCESS);
        int cnt = list_dir(root, names, attr, NULL, 16);
        int i = find_name(names, cnt, "EFI");
        CHECK(i >= 0 && attr[i] == EFI_FILE_DIRECTORY);
        CHECK(find_name(names, cnt, ".") < 0 && find_name(names, cnt, "..") < 0);
        CHECK_ST(root->SetPosition(root, 0), EFI_SUCCESS);
    }

    /* file system info + label */
    {
        UINT64 fb[16];
        n = 0;
        CHECK_ST(root->GetInfo(root, (EFI_GUID *)&gFsInfoGuid, &n, NULL), EFI_BUFFER_TOO_SMALL);
        CHECK_EQ(n, 36 + 10 * 2);
        n = sizeof fb;
        CHECK_ST(root->GetInfo(root, (EFI_GUID *)&gFsInfoGuid, &n, fb), EFI_SUCCESS);
        EFI_FILE_SYSTEM_INFO *fs = (EFI_FILE_SYSTEM_INFO *)fb;
        char a[64];
        CHECK_EQ(fs->Size, n);
        CHECK_EQ(fs->ReadOnly, 0);
        if (!memmem(cpio, cpio_size, "\xFD" "7zXZ", 5))   /* xz: the decompressed size */
            CHECK_EQ(fs->VolumeSize, cpio_size);
        CHECK(fs->FreeSpace > 0);
        CHECK_EQ(fs->BlockSize, 512);
        w2a(fs->VolumeLabel, a, sizeof a);
        CHECK(!strcmp(a, "INITRAMFS"));
        n = 3;
        CHECK_ST(root->GetInfo(root, (EFI_GUID *)&gFsLabelGuid, &n, fb), EFI_BUFFER_TOO_SMALL);
        CHECK_EQ(n, 20);
        CHECK_ST(root->GetInfo(root, (EFI_GUID *)&gFsLabelGuid, &n, fb), EFI_SUCCESS);
        w2a((CHAR16 *)fb, a, sizeof a);
        CHECK(!strcmp(a, "INITRAMFS"));
        CHECK_ST(root->SetInfo(root, (EFI_GUID *)&gFsLabelGuid, n, fb), EFI_UNSUPPORTED);
    }
    (void)cpio;
}

static void test_image(const char *file)
{
    const char *p = unit_path("BUILD", file);
    if (!unit_exists(p)) { printf("skip %s (missing; make images build/boot_wim.cpio)\n", file); return; }
    UINTN sz;
    UINT8 *cpio = unit_read_file(p, &sz);
    unit_log_reset();
    CHECK_ST(fs_init(cpio, sz), EFI_SUCCESS);
    CHECK(log_has("fs: ") && log_has(" files, ") && log_has(" dirs, "));
    int wim = fs_exists("\\boot.wim");
    CHECK_EQ(wim, !strcmp(file, "boot_wim.cpio"));
    CHECK(fs_exists("\\EFI\\BOOT\\BOOTX64.EFI"));
    CHECK(fs_exists("/efi/boot/bootx64.efi"));
    CHECK(fs_exists("EFI/LiberNT/Boot/BCD"));
    CHECK(fs_exists("\\EFI\\LiberNT\\Boot\\"));
    CHECK(fs_exists("\\"));
    CHECK(!fs_exists("\\EFI\\LiberNT\\Boot\\bootmgfw.efi"));
    CHECK(!fs_exists("\\EFI\\BOOT\\BOOTX64.EFI\\"));
    CHECK(!fs_exists(NULL));
    CHECK_EQ(fs_exists("\\lib\\firmware\\radeon\\dummy.bin"), !strncmp(file, "boot_fw", 7));

    /* volume handle: SFS + DevicePath = HW/Vendor(GUID_PS4_CPIO) + End */
    EFI_DEVICE_PATH *dp = NULL;
    const EFI_GUID cg = GUID_PS4_CPIO;
    CHECK_ST(efi_handle_protocol(g_vol_handle, (EFI_GUID *)&gDevicePathGuid, (void **)&dp), EFI_SUCCESS);
    CHECK(dp == g_vol_dp);
    CHECK(g_vol_dp->Type == DP_HARDWARE && g_vol_dp->SubType == DP_HW_VENDOR && dp_len(g_vol_dp) == 20);
    CHECK(guid_eq((const EFI_GUID *)(g_vol_dp + 1), &cg));
    CHECK(dp_is_end(dp_next(g_vol_dp)) && dp_len(dp_next(g_vol_dp)) == 4);
    {   /* stub.c's file_dp(): <volume dp> FILEPATH End -> LocateDevicePath(SFS) */
        static const char fp[] = "\\EFI\\BOOT\\BOOTX64.EFI";
        UINT8 fdp[20 + 4 + sizeof fp * 2 + 4];
        UINTN fl = 4 + sizeof fp * 2;
        memcpy(fdp, g_vol_dp, 20);
        fdp[20] = DP_MEDIA, fdp[21] = DP_MEDIA_FILEPATH, fdp[22] = (UINT8)fl, fdp[23] = (UINT8)(fl >> 8);
        for (size_t i = 0; i < sizeof fp; i++) fdp[24 + 2 * i] = (UINT8)fp[i], fdp[25 + 2 * i] = 0;
        memcpy(fdp + 20 + fl, (UINT8[]){ DP_END, DP_END_ENTIRE, 4, 0 }, 4);
        EFI_DEVICE_PATH *rem = (EFI_DEVICE_PATH *)fdp;
        EFI_HANDLE dev = NULL;
        CHECK_ST(g_bs.LocateDevicePath((EFI_GUID *)&gSfsGuid, &rem, &dev), EFI_SUCCESS);
        CHECK(dev == g_vol_handle && (UINT8 *)rem == fdp + 20);
    }

    UINTN pool0 = unit_pool_outstanding();
    EFI_FILE_PROTOCOL *root = vol_root();
    CHECK(root != NULL);
    if (!root) { free(cpio); return; }

    /* Debug trace */
    g_debug = 2;
    unit_log_reset();
    EFI_FILE_PROTOCOL *t = op(root, W("\\EFI\\BOOT\\BOOTX64.EFI"));
    CHECK_ST(open_st(root, W("\\EFI\\nope"), EFI_FILE_MODE_READ), EFI_NOT_FOUND);
    if (t) { UINTN n = 16; UINT8 b[16]; t->Read(t, &n, b); t->Close(t); }
    g_debug = 0;
    {
        char want[128];
        snprintf(want, sizeof want, "fs: Open(\\EFI\\BOOT\\BOOTX64.EFI) = %s, ", st_str(EFI_SUCCESS));
        CHECK(log_has(want));
        snprintf(want, sizeof want, "fs: Open(\\EFI\\nope, mode 1) = %s", st_str(EFI_NOT_FOUND));
        CHECK(log_has(want));
    }
    CHECK(log_has("fs: Read(EFI/BOOT/BOOTX64.EFI, pos 0, 16) = 16"));

    /* byte-exact contents through many path spellings */
    check_file(root, W("\\EFI\\BOOT\\BOOTX64.EFI"), "efi/boot/bootx64.efi", 65536);
    check_file(root, W("\\efi\\boot\\bootx64.efi"), "efi/boot/bootx64.efi", 1 << 20);
    check_file(root, W("/EFI/LiberNT/Boot/BCD"), "efi/LiberNT/Boot/BCD", 3000);
    check_file(root, W("EFI\\\\LIBERNT\\.\\boot\\\\winload.EFI"), "efi/LiberNT/Boot/winload.efi", 100000);
    check_file(root, W("\\EFI\\BOOT\\..\\LiberNT/Boot\\BCD"), "efi/LiberNT/Boot/BCD", 1);
    check_like_libernt(root, W("\\EFI\\LiberNT\\Boot\\BCD"), "efi/LiberNT/Boot/BCD");
    check_like_libernt(root, W("\\EFI\\LiberNT\\Boot\\winload.efi"), "efi/LiberNT/Boot/winload.efi");
    EFI_FILE_PROTOCOL *efi = op(root, W("\\EFI"));
    EFI_FILE_PROTOCOL *boot = efi ? op(efi, W("LiberNT\\Boot")) : NULL;
    CHECK(efi && boot);
    if (efi && boot) {
        check_file(efi, W("BOOT\\BOOTX64.EFI"), "efi/boot/bootx64.efi", 300000);
        check_file(efi, W("./boot/./bootx64.efi"), "efi/boot/bootx64.efi", 300000);
        check_file(boot, W("winload.efi"), "efi/LiberNT/Boot/winload.efi", 200000);
        check_file(boot, W("..\\..\\BOOT\\BOOTX64.EFI"), "efi/boot/bootx64.efi", 300000);
        check_file(boot, W("..\\..\\..\\..\\EFI\\BOOT\\BOOTX64.EFI"), "efi/boot/bootx64.efi", 300000);
        check_file(boot, W("\\EFI\\LiberNT\\Boot\\BCD"), "efi/LiberNT/Boot/BCD", 4096);
        if (wim) {
            check_file(boot, W("\\boot.wim"), "boot.wim", 16u << 20);
            check_like_libernt(root, W("\\BOOT.WIM"), "boot.wim");
        }
        boot->Close(boot);
    }
    if (efi) efi->Close(efi);

    test_api(root, cpio, sz);
    __typeof__(root->Close) close_fn = root->Close;
    CHECK_ST(root->Close(root), EFI_SUCCESS);
    CHECK_ST(close_fn(NULL), EFI_INVALID_PARAMETER);
    CHECK_EQ(unit_pool_outstanding(), pool0);
    printf("%s: ok (%lu bytes%s)\n", file, sz, wim ? ", boot.wim compared" : "");
    fs_init(NULL, 0);
    free(cpio);
}

/* ---------------------------------------------------------- synthetic cpio */

typedef struct { UINT8 *b; size_t n, cap; } cbuf_t;

static void cb_put(cbuf_t *o, const void *p, size_t n)
{
    if (o->n + n > o->cap) {
        o->cap = (o->n + n) * 2 + 256;
        o->b = realloc(o->b, o->cap);
    }
    memcpy(o->b + o->n, p, n);
    o->n += n;
}
static void cb_pad(cbuf_t *o, size_t a) { while (o->n % a) cb_put(o, "", 1); }

static void cb_ent(cbuf_t *o, const char *magic, const char *name, UINT32 mode, UINT32 ino, UINT32 nlink,
                   UINT32 mtime, const void *data, UINT32 size)
{
    char h[112];
    snprintf(h, sizeof h, "%s%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X", magic, ino, mode, 0, 0,
             nlink, mtime, size, 0, 0, 0, 0, (UINT32)strlen(name) + 1, 0);
    cb_put(o, h, 110);
    cb_put(o, name, strlen(name) + 1);
    cb_pad(o, 4);
    if (size) cb_put(o, data, size);
    cb_pad(o, 4);
}
static UINT32 g_ino = 100;
static void F(cbuf_t *o, const char *name, const char *s)
{
    cb_ent(o, "070701", name, 0100644, g_ino++, 1, 1600000000, s, (UINT32)strlen(s));
}
static void HL(cbuf_t *o, const char *name, UINT32 ino, UINT32 nlink, const char *s)
{
    cb_ent(o, "070701", name, 0100644, ino, nlink, 1600000000, s, (UINT32)strlen(s));
}
static void D(cbuf_t *o, const char *name) { cb_ent(o, "070701", name, 040755, g_ino++, 2, 1600000000, NULL, 0); }
static void L(cbuf_t *o, const char *name, const char *target)
{
    cb_ent(o, "070701", name, 0120777, g_ino++, 1, 1600000000, target, (UINT32)strlen(target));
}
static void T(cbuf_t *o) { cb_ent(o, "070701", "TRAILER!!!", 0, 0, 1, 0, NULL, 0); }

static UINT8 big[5000];

static cbuf_t make_features(void)
{
    cbuf_t o = { 0 };
    for (size_t i = 0; i < sizeof big; i++) big[i] = (UINT8)(i * 7 + (i >> 8));
    cb_ent(&o, "070701", ".", 040755, 1, 3, 1700000000, NULL, 0);
    F(&o, "dup.txt", "old");
    HL(&o, "a/x", 5, 3, "");
    HL(&o, "b/y", 5, 3, "");
    HL(&o, "c/z", 5, 3, "HELLO");
    HL(&o, "h1", 6, 2, "FIRST");
    HL(&o, "h2", 6, 2, "");
    HL(&o, "single", 7, 2, "ONLYONE");
    F(&o, "DUP.TXT", "new!");
    D(&o, "d");
    F(&o, "d", "file-over-empty-dir");
    F(&o, "e/f", "ef");
    F(&o, "e", "file-over-non-empty-dir");
    F(&o, "g", "gfile");
    D(&o, "g");
    F(&o, "g/inner", "in");
    F(&o, "e/f/sub", "under-a-file");
    F(&o, "p/q/r.txt", "deep");
    L(&o, "lnk", "p/q/r.txt");
    L(&o, "dl", "p/q");
    L(&o, "abs", "/c/z");
    L(&o, "bad", "nope");
    L(&o, "l1", "l2");
    L(&o, "l2", "l1");
    L(&o, "self", "self/x");
    L(&o, "dotdot", "../../p");
    L(&o, "dl/rel", "../../h1");
    cb_ent(&o, "070701", "dev/null", 020666, g_ino++, 1, 0, NULL, 0);
    cb_ent(&o, "070701", "fifo", 010644, g_ino++, 1, 0, NULL, 0);
    F(&o, "\xC3\xA4\xC3\xB6.txt", "umlaut");
    F(&o, "bad\xFFutf8\xC3", "latin1");
    cb_ent(&o, "070701", "time.txt", 0100644, g_ino++, 1, 1700000000, "t", 1);
    F(&o, "./dot/./x//y", "norm");
    F(&o, "../../up/../top", "clamped");
    T(&o);
    cb_pad(&o, 512);
    /* second archive (070702), after zero padding */
    cb_ent(&o, "070702", "dup.txt", 0100644, g_ino++, 1, 0, "second", 6);
    HL(&o, "a/x", 5, 2, "");        /* hardlink state is per archive: stays empty */
    cb_ent(&o, "070702", "big", 0100644, g_ino++, 1, 0, big, sizeof big);
    cb_ent(&o, "070702", "TRAILER!!!", 0, 0, 1, 0, NULL, 0);
    cb_pad(&o, 512);
    return o;
}

static void test_features(void)
{
    cbuf_t o = make_features();
    UINT8 *img = malloc(o.n);
    memcpy(img, o.b, o.n);
    unit_log_reset();
    CHECK_ST(fs_init(img, o.n), EFI_SUCCESS);
    CHECK(log_has("(2 archives)"));
    CHECK(log_has(" symlinks"));
    UINTN pool0 = unit_pool_outstanding();
    EFI_FILE_PROTOCOL *root = vol_root();
    if (!root) goto out;

    CHECK(file_is(root, W("\\dup.txt"), "second"));
    CHECK(file_is(root, W("\\a\\x"), ""));
    CHECK(file_is(root, W("\\b\\y"), "HELLO"));
    CHECK(file_is(root, W("\\c\\z"), "HELLO"));
    CHECK(file_is(root, W("\\h1"), "FIRST"));
    CHECK(file_is(root, W("\\h2"), "FIRST"));
    CHECK(file_is(root, W("\\single"), "ONLYONE"));
    CHECK(file_is(root, W("\\d"), "file-over-empty-dir"));
    CHECK(file_is(root, W("\\e\\f"), "ef"));
    CHECK(file_is(root, W("\\g\\inner"), "in"));
    CHECK(file_is(root, W("\\p\\q\\r.txt"), "deep"));
    CHECK(file_is(root, W("\\lnk"), "deep"));
    CHECK(file_is(root, W("\\dl\\r.txt"), "deep"));
    CHECK(file_is(root, W("\\DL\\R.TXT"), "deep"));
    CHECK(file_is(root, W("\\abs"), "HELLO"));
    CHECK(file_is(root, W("\\dotdot\\q\\r.txt"), "deep"));
    CHECK(file_is(root, W("\\p\\q\\rel"), "FIRST"));
    CHECK(file_is(root, W("\\\u00e4\u00f6.txt"), "umlaut"));
    CHECK(file_is(root, W("\\bad\u00ffutf8\u00c3"), "latin1"));
    CHECK(file_is(root, W("\\dot\\x\\y"), "norm"));
    CHECK(file_is(root, W("\\top"), "clamped"));
    {
        UINT64 n;
        UINT8 *d = slurp(root, W("big"), &n, 777);
        CHECK(d && n == sizeof big && !memcmp(d, big, n));
        free(d);
    }
    {
        UINT8 raw[128] = { 0 };
        EFI_FILE_INFO *info = (EFI_FILE_INFO *)raw;
        EFI_FILE_PROTOCOL *file = NULL;
        UINTN n = 1;
        static const CHAR16 name[] = u"big";

        CHECK_ST(root->Open(root, &file, W("big"), RW, 0), EFI_SUCCESS);
        if (file) {
            CHECK_ST(file->Write(file, &n, "X"), EFI_SUCCESS);
            CHECK_EQ(n, 1);
            CHECK_ST(file->SetPosition(file, 0), EFI_SUCCESS);
            UINT8 check[5000];
            n = sizeof(check);
            CHECK_ST(file->Read(file, &n, check), EFI_SUCCESS);
            CHECK(n == sizeof(check) && check[0] == 'X' &&
                  !memcmp(check + 1, big + 1, sizeof(big) - 1));
            static const CHAR16 duplicate[] = u"dup.txt";
            memset(raw, 0, sizeof(raw));
            info->Size = offsetof(EFI_FILE_INFO, FileName) + ARRAY_SIZE(duplicate) *
                                                               sizeof(CHAR16);
            info->FileSize = 3;
            memcpy(info->FileName, duplicate, sizeof(duplicate));
            CHECK_ST(file->SetInfo(file, (EFI_GUID *)&gFileInfoGuid, info->Size, info),
                     EFI_ALREADY_STARTED);
            CHECK_ST(file->GetInfo(file, (EFI_GUID *)&gFileInfoGuid, &n, raw), EFI_SUCCESS);
            CHECK_EQ(((EFI_FILE_INFO *)raw)->FileSize, sizeof(big));
            memset(raw, 0, sizeof(raw));
            info->Size = offsetof(EFI_FILE_INFO, FileName) + ARRAY_SIZE(name) * sizeof(CHAR16);
            info->FileSize = 3;
            memcpy(info->FileName, name, sizeof(name));
            CHECK_ST(file->SetInfo(file, (EFI_GUID *)&gFileInfoGuid, info->Size, info),
                     EFI_SUCCESS);
            CHECK_ST(file->Close(file), EFI_SUCCESS);
            file = op(root, W("big"));
            CHECK(file != NULL);
            if (file) {
                n = 16;
                CHECK_ST(file->Read(file, &n, check), EFI_SUCCESS);
                CHECK(n == 3 && !memcmp(check, "X", 1) && !memcmp(check + 1, big + 1, 2));
                CHECK_ST(file->Close(file), EFI_SUCCESS);
            }
        }
    }
    EFI_STATUS st;
    op_st(root, W("\\e\\f\\sub"), &st);
    CHECK_ST(st, EFI_NOT_FOUND);
    op_st(root, W("\\bad"), &st);
    CHECK_ST(st, EFI_NOT_FOUND);
    op_st(root, W("\\l1"), &st);
    CHECK_ST(st, EFI_NOT_FOUND);
    op_st(root, W("\\self"), &st);
    CHECK_ST(st, EFI_NOT_FOUND);
    op_st(root, W("\\dev\\null"), &st);
    CHECK_ST(st, EFI_NOT_FOUND);
    op_st(root, W("\\fifo"), &st);
    CHECK_ST(st, EFI_NOT_FOUND);
    CHECK(!fs_exists("\\dev"));
    CHECK(fs_exists("\\p\\q"));
    CHECK(fs_exists("/dl/r.txt"));
    CHECK(!fs_exists("/l2"));

    /* types after overrides */
    EFI_FILE_PROTOCOL *f = op(root, W("\\g"));
    if (f) { CHECK(get_info(f)->Attribute & EFI_FILE_DIRECTORY); f->Close(f); }
    f = op(root, W("\\e"));
    if (f) { CHECK(get_info(f)->Attribute & EFI_FILE_DIRECTORY); f->Close(f); }
    f = op(root, W("\\p\\q"));
    CHECK(f != NULL);
    if (f) { CHECK(get_info(f)->Attribute & EFI_FILE_DIRECTORY); f->Close(f); }
    /* GetInfo name: latest spelling; symlinks report their own name */
    f = op(root, W("\\DUP.txt"));
    if (f) {
        char a[64];
        w2a(get_info(f)->FileName, a, sizeof a);
        CHECK(!strcmp(a, "dup.txt"));
        f->Close(f);
    }
    f = op(root, W("\\dl"));
    CHECK(f != NULL);
    if (f) {
        char a[64];
        EFI_FILE_INFO *fi = get_info(f);
        w2a(fi->FileName, a, sizeof a);
        CHECK(!strcmp(a, "dl") && (fi->Attribute & EFI_FILE_DIRECTORY));
        char names[8][64];
        int cnt = list_dir(f, names, NULL, NULL, 8);
        CHECK(cnt == 4 && find_name(names, cnt, "r.txt") >= 0 && find_name(names, cnt, "rel") >= 0);
        f->Close(f);
    }
    /* mtime 1700000000 = 2023-11-14 22:13:20 UTC */
    f = op(root, W("\\time.txt"));
    if (f) {
        EFI_TIME *t = &get_info(f)->ModificationTime;
        CHECK(t->Year == 2023 && t->Month == 11 && t->Day == 14 && t->Hour == 22 && t->Minute == 13 &&
              t->Second == 20 && t->TimeZone == 0x07FF);
        f->Close(f);
    }
    /* root listing: dangling/looping symlinks hidden, unicode name round-trips */
    {
        char names[64][64];
        UINT64 attr[64], size[64];
        int cnt = list_dir(root, names, attr, size, 64), i;
        CHECK(find_name(names, cnt, "bad") < 0 && find_name(names, cnt, "l1") < 0 &&
              find_name(names, cnt, "self") < 0 && find_name(names, cnt, "fifo") < 0);
        CHECK((i = find_name(names, cnt, "lnk")) >= 0 && size[i] == 4 && attr[i] == 0);
        CHECK((i = find_name(names, cnt, "dl")) >= 0 && (attr[i] & EFI_FILE_DIRECTORY));
        CHECK(find_name(names, cnt, "??.txt") >= 0);
        CHECK(find_name(names, cnt, "dup.txt") >= 0 && find_name(names, cnt, "DUP.TXT") < 0);
        CHECK(find_name(names, cnt, "up") >= 0 && find_name(names, cnt, "top") >= 0);   /* "up" implicit */
        CHECK_EQ(cnt, 22);
    }
    root->Close(root);
    CHECK_EQ(unit_pool_outstanding(), pool0 + 1);
out:
    fs_init(NULL, 0);
    CHECK_EQ(unit_pool_outstanding(), 0);
    free(img);
    free(o.b);
}

static EFI_STATUS init_bytes(const void *p, size_t n)
{
    UINT8 *b = malloc(n ? n : 1);
    memcpy(b, p, n);
    unit_log_reset();
    EFI_STATUS st = fs_init(b, n);
    fs_init(NULL, 0);
    free(b);
    return st;
}

static void test_errors(void)
{
    static const UINT8 gz[] = { 0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 3 };
    static const UINT8 xz[] = { 0xFD, '7', 'z', 'X', 'Z', 0, 0, 4 };
    static const UINT8 zs[] = { 0x28, 0xB5, 0x2F, 0xFD, 0, 0 };
    static const UINT8 lz[] = { 0x5D, 0, 0, 0x80, 0 };
    static const UINT8 l4[] = { 0x02, 0x21, 0x4C, 0x18, 0 };
    cbuf_t o = { 0 };

    CHECK_ST(init_bytes(gz, sizeof gz), EFI_UNSUPPORTED);
    CHECK(log_has("initramfs is compressed - use an uncompressed or xz-compressed newc cpio"));
    CHECK_ST(init_bytes(xz, sizeof xz), EFI_LOAD_ERROR);    /* truncated xz */
    CHECK(log_has("unxz: not complete xz streams"));
    CHECK_ST(init_bytes(zs, sizeof zs), EFI_UNSUPPORTED);
    CHECK_ST(init_bytes(lz, sizeof lz), EFI_UNSUPPORTED);
    CHECK_ST(init_bytes(l4, sizeof l4), EFI_UNSUPPORTED);
    CHECK_ST(init_bytes("BZh91AY&SY", 10), EFI_UNSUPPORTED);
    CHECK_ST(init_bytes("070707000000", 12), EFI_LOAD_ERROR);
    CHECK(log_has("old cpio format"));
    CHECK_ST(init_bytes("hello world", 11), EFI_LOAD_ERROR);
    CHECK(log_has("no newc cpio archive"));
    CHECK_ST(init_bytes("", 0), EFI_NOT_FOUND);
    CHECK_ST(fs_init(NULL, 100), EFI_NOT_FOUND);
    {
        UINT8 *z = calloc(1, 4096);
        CHECK_ST(init_bytes(z, 4096), EFI_LOAD_ERROR);
        free(z);
    }

    /* valid archive followed by a compressed one (microcode + gzip'd main) */
    D(&o, "EFI");
    F(&o, "EFI/a.txt", "A");
    T(&o);
    cb_pad(&o, 512);
    size_t one = o.n;
    cb_put(&o, gz, sizeof gz);
    CHECK_ST(init_bytes(o.b, o.n), EFI_UNSUPPORTED);
    CHECK(log_has("compressed") && log_has("gzip data at offset 512"));
    CHECK(!fs_exists("\\EFI\\a.txt"));          /* failure leaves an empty tree */

    /* junk after an archive, archive at a misaligned offset */
    o.n = one;
    cb_put(&o, "junk", 4);
    unit_log_reset();
    CHECK_ST(fs_init(o.b, o.n), EFI_SUCCESS);
    CHECK(fs_exists("\\EFI\\a.txt") && log_has("junk at initramfs offset 512"));
    o.n = one;
    cb_put(&o, "\0", 1);
    F(&o, "late.txt", "late");
    CHECK_ST(fs_init(o.b, o.n), EFI_SUCCESS);
    CHECK(fs_exists("\\EFI\\a.txt") && !fs_exists("\\late.txt"));

    /* truncated inside the 2nd entry: keep the 1st; missing trailer: keep all */
    o.n = 0;
    D(&o, "EFI");
    size_t e1 = o.n;
    F(&o, "EFI/a.txt", "AAAAAAAA");
    size_t e2 = o.n;
    F(&o, "EFI/b.txt", "B");
    unit_log_reset();
    CHECK_ST(fs_init(o.b, e2 - 3), EFI_SUCCESS);
    CHECK(fs_exists("\\EFI") && !fs_exists("\\EFI\\a.txt") && log_has("truncated data"));
    CHECK_ST(fs_init(o.b, e1 + 50), EFI_SUCCESS);
    CHECK(log_has("truncated header"));
    unit_log_reset();
    CHECK_ST(fs_init(o.b, o.n), EFI_SUCCESS);
    CHECK(fs_exists("\\EFI\\b.txt") && log_has("no TRAILER!!!"));
    /* corrupt header field */
    o.b[e1 + 20] = 'G';
    unit_log_reset();
    CHECK_ST(fs_init(o.b, o.n), EFI_SUCCESS);
    CHECK(fs_exists("\\EFI") && !fs_exists("\\EFI\\a.txt") && log_has("bad header field"));
    fs_init(NULL, 0);
    free(o.b);
}

/* ------------------------------------------------------------------ fuzz */

static int g_budget;
static unsigned long g_fuzz_ok, g_fuzz_files;

static void walk(EFI_FILE_PROTOCOL *d, int depth)
{
    for (;;) {
        if (--g_budget < 0) return;
        UINTN n = 0;
        EFI_STATUS st = d->Read(d, &n, NULL);
        if (st == EFI_SUCCESS) { CHECK_EQ(n, 0); return; }
        CHECK_ST(st, EFI_BUFFER_TOO_SMALL);
        if (st != EFI_BUFFER_TOO_SMALL) return;
        EFI_FILE_INFO *fi = malloc(n);
        UINTN need = n;
        CHECK_ST(d->Read(d, &n, fi), EFI_SUCCESS);
        CHECK_EQ(n, need);
        int dots = (fi->FileName[0] == '.' && !fi->FileName[1]) ||
                   (fi->FileName[0] == '.' && fi->FileName[1] == '.' && !fi->FileName[2]);
        EFI_FILE_PROTOCOL *c = dots ? NULL : op_st(d, fi->FileName, &st);
        if (!dots) CHECK(st == EFI_SUCCESS || st == EFI_NOT_FOUND);
        if (c) {
            EFI_FILE_INFO *ci = get_info(c);
            if (ci->Attribute & EFI_FILE_DIRECTORY) {
                if (depth < 6) walk(c, depth + 1);
            } else {
                UINT64 fsz = ci->FileSize, pos = 0;
                for (;;) {
                    UINTN want = 1 + rnd() % 700, k = want;
                    UINT8 *b = malloc(want);
                    st = c->Read(c, &k, b);
                    free(b);
                    CHECK_ST(st, EFI_SUCCESS);
                    if (st || !k) break;
                    pos += k;
                }
                CHECK_EQ(pos, fsz);
                g_fuzz_files++;
            }
            c->Close(c);
        }
        free(fi);
    }
}

static void exercise(const UINT8 *img, size_t n)
{
    UINT8 *b = malloc(n ? n : 1);     /* exact size: ASan catches over-reads */
    memcpy(b, img, n);
    unit_log_reset();
    EFI_STATUS st = fs_init(b, n);
    CHECK(st == EFI_SUCCESS || st == EFI_LOAD_ERROR || st == EFI_UNSUPPORTED || st == EFI_NOT_FOUND);
    if (!st) {
        g_fuzz_ok++;
        UINTN pool0 = unit_pool_outstanding();
        EFI_FILE_PROTOCOL *root = vol_root();
        g_budget = 400;
        if (root) {
            walk(root, 0);
            static CHAR16 *paths[] = { W("\\EFI\\BOOT\\BOOTX64.EFI"), W("..\\x\\..\\.\\EFI"), W("lnk"),
                                       W("\\dl\\rel"), W("/self/self/x/"), W("\\\\\\") };
            for (size_t i = 0; i < sizeof paths / sizeof *paths; i++) {
                EFI_FILE_PROTOCOL *f = op_st(root, paths[i], &st);
                CHECK(st == EFI_SUCCESS || st == EFI_NOT_FOUND);
                if (f) f->Close(f);
            }
            root->Close(root);
        }
        fs_exists("\\EFI\\BOOT\\BOOTX64.EFI");
        fs_exists("dl/../dotdot/q/r.txt");
        if (unit_pool_outstanding() != pool0) CHECK_EQ(unit_pool_outstanding(), pool0);
    }
    fs_init(NULL, 0);
    free(b);
}

/* firmware cpio + xz(boot.cpio) with a flipped byte in the xz data: CRC or LZMA error, no crash */
static void test_xz_corrupt(void)
{
    const char *p = unit_path("BUILD", "boot_fw_xz.cpio");
    if (!unit_exists(p)) { printf("skip boot_fw_xz.cpio (missing; make images)\n"); return; }
    UINTN sz;
    UINT8 *b = unit_read_file(p, &sz);
    b[sz / 2] ^= 0x55;
    unit_log_reset();
    CHECK_ST(fs_init(b, sz), EFI_LOAD_ERROR);
    CHECK(log_has("unxz: corrupt data") || log_has("unxz: not complete"));
    fs_init(NULL, 0);
    free(b);
}

static void test_fuzz(void)
{
    cbuf_t feat = make_features();
    UINT8 head[4096];
    size_t hn = 0;
    const char *p = unit_path("BUILD", "boot_fw.cpio");
    if (unit_exists(p)) {
        UINTN sz;
        UINT8 *c = unit_read_file(p, &sz);
        hn = sz < sizeof head ? sz : sizeof head;
        memcpy(head, c, hn);
        free(c);
    }
    const char *seed = getenv("UNIT_SEED");
    rng_state = seed ? strtoull(seed, NULL, 0) | 1 : 0x2545F4914F6CDD1DULL;
    setenv("UNIT_QUIET", "1", 1);
    int before = unit_failures;

    for (size_t len = 0; len <= hn; len++) exercise(head, len);
    for (size_t len = 0; len <= feat.n && len <= 4096; len++) exercise(feat.b, len);

    UINT8 *m = malloc(feat.n > hn ? feat.n : hn);
    for (int it = 0; it < 24000 && unit_failures == before; it++) {
        const UINT8 *base = (it & 1) && hn ? head : feat.b;
        size_t n = (it & 1) && hn ? hn : feat.n;
        memcpy(m, base, n);
        int flips = 1 + (int)(rnd() % 6);
        for (int k = 0; k < flips; k++) {
            size_t at = rnd() % n;
            switch (rnd() % 6) {
            case 0: m[at] = (UINT8)rnd(); break;
            case 1: m[at] = "0123456789abcdefABCDEF"[rnd() % 22]; break;
            case 2: m[at] ^= (UINT8)(1u << (rnd() % 8)); break;
            case 3: m[at] = 0; break;
            case 4: m[at] = "/\\.\0"[rnd() % 4]; break;
            default: {  /* rewrite a hex digit inside a header (namesize/filesize/mode) */
                size_t h = at & ~(size_t)3;
                if (h + 110 <= n && !memcmp(m + h, "07070", 5))
                    m[h + 6 + 8 * (rnd() % 13) + rnd() % 8] = "0123456789ABCDEF"[rnd() % 16];
                else m[at] = (UINT8)rnd();
            }
            }
        }
        if (rnd() % 8 == 0) n = rnd() % (n + 1);
        exercise(m, n);
    }
    unsetenv("UNIT_QUIET");
    printf("fuzz: %zu + %zu truncations, 24000 mutations, %lu mounted, %lu files read (seed 0x%lx)\n", hn + 1,
           (feat.n < 4096 ? feat.n : 4096) + 1, g_fuzz_ok, g_fuzz_files, (unsigned long)(seed ? strtoull(seed, NULL, 0) | 1 : 0x2545F4914F6CDD1DULL));
    free(m);
    free(feat.b);
}

static void test_add_file(void)
{
    cbuf_t o = { 0 };
    D(&o, "EFI");
    F(&o, "EFI/a.txt", "hello");
    T(&o);

    UINTN pool0 = unit_pool_outstanding();
    CHECK_ST(fs_init(o.b, o.n), EFI_SUCCESS);

    static const UINT8 wim1[] = "MSWIM\0\0\0payload-one";
    static const UINT8 wim2[] = "MSWIM\0\0\0payload-two-longer";
    static const UINT8 sub[]  = "nested-data";

    CHECK(!fs_exists("\\boot.wim"));
    CHECK_ST(fs_add_file("boot.wim", wim1, sizeof wim1), EFI_SUCCESS);
    CHECK(fs_exists("\\boot.wim"));
    CHECK(fs_exists("\\BOOT.WIM"));

    EFI_FILE_PROTOCOL *root = vol_root();
    CHECK(root != NULL);
    if (root) {
        EFI_STATUS st;
        EFI_FILE_PROTOCOL *f = op_st(root, W("\\boot.wim"), &st);
        CHECK_ST(st, EFI_SUCCESS);
        if (f) {
            UINT8 buf[64] = { 0 };
            UINTN rd = sizeof buf;
            CHECK_ST(f->Read(f, &rd, buf), EFI_SUCCESS);
            CHECK_EQ(rd, sizeof wim1);
            CHECK(!memcmp(buf, wim1, sizeof wim1));
            f->Close(f);
        }

        /* Override existing file with larger zero-copy buffer */
        CHECK_ST(fs_add_file("\\BOOT.WIM", wim2, sizeof wim2), EFI_SUCCESS);
        f = op_st(root, W("boot.wim"), &st);
        CHECK_ST(st, EFI_SUCCESS);
        if (f) {
            UINT8 buf[64] = { 0 };
            UINTN rd = sizeof buf;
            CHECK_ST(f->Read(f, &rd, buf), EFI_SUCCESS);
            CHECK_EQ(rd, sizeof wim2);
            CHECK(!memcmp(buf, wim2, sizeof wim2));
            f->Close(f);
        }

        /* Nested path creates implicit parent directories */
        CHECK_ST(fs_add_file("/2-libernt/sub/test.bin", sub, sizeof sub), EFI_SUCCESS);
        CHECK(fs_exists("\\2-libernt"));
        CHECK(fs_exists("\\2-libernt\\sub\\test.bin"));
        f = op_st(root, W("\\2-LIBERNT\\SUB\\TEST.BIN"), &st);
        CHECK_ST(st, EFI_SUCCESS);
        if (f) {
            UINT8 buf[32] = { 0 };
            UINTN rd = sizeof buf;
            CHECK_ST(f->Read(f, &rd, buf), EFI_SUCCESS);
            CHECK_EQ(rd, sizeof sub);
            CHECK(!memcmp(buf, sub, sizeof sub));
            f->Close(f);
        }

        /* Invalid arguments */
        CHECK_ST(fs_add_file(NULL, wim1, sizeof wim1), EFI_INVALID_PARAMETER);
        CHECK_ST(fs_add_file("", wim1, sizeof wim1), EFI_INVALID_PARAMETER);
        CHECK_ST(fs_add_file("///", wim1, sizeof wim1), EFI_INVALID_PARAMETER);

        root->Close(root);
    }

    fs_init(NULL, 0);
    CHECK_EQ(unit_pool_outstanding(), pool0);
    free(o.b);
}

int main(void)
{
    unit_setup_bs();
    UINTN pool_start = unit_pool_outstanding();
    test_errors();
    test_features();
    test_add_file();
    test_image("boot.cpio");
    test_image("boot_fw.cpio");
    test_image("boot_fw_xz.cpio");
    test_xz_corrupt();
    test_image("boot_wim.cpio");
    test_fuzz();
    fs_init(NULL, 0);
    CHECK_EQ(unit_pool_outstanding(), pool_start);
    return unit_report();
}
