/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: image.c
/*
 * test_image.c - PE32+ loader and LoadImage/StartImage/Exit/UnloadImage.
 * Real boot files are loaded from memory and through a fake SimpleFileSystem;
 * synthetic PEs carry hand-assembled entry code that runs natively (the
 * shim's pages are RWX). Malformed and fuzzed images must fail cleanly.
 */
#include "shim.h"

static EFI_HANDLE self;

/* ------------------------------------------------------------ helpers ---- */

static UINT16 rd16(const UINT8 *p) { UINT16 v; memcpy(&v, p, 2); return v; }
static UINT32 rd32(const UINT8 *p) { UINT32 v; memcpy(&v, p, 4); return v; }
static UINT64 rd64(const UINT8 *p) { UINT64 v; memcpy(&v, p, 8); return v; }
static void wr16(UINT8 *p, UINT16 v) { memcpy(p, &v, 2); }
static void wr32(UINT8 *p, UINT32 v) { memcpy(p, &v, 4); }
static void wr64(UINT8 *p, UINT64 v) { memcpy(p, &v, 8); }

static UINT64 rng = 0x9E3779B97F4A7C15ULL;
static UINT64 rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

static EFI_LOADED_IMAGE_PROTOCOL *li_of(EFI_HANDLE h)
{
    void *p = NULL;
    return efi_handle_protocol(h, (EFI_GUID *)&gLoadedImageGuid, &p) ? NULL : p;
}

static int handle_gone(EFI_HANDLE h)
{
    void *p;
    return efi_handle_protocol(h, (EFI_GUID *)&gLoadedImageGuid, &p) == EFI_INVALID_PARAMETER;
}

static int mapped(UINT64 addr)
{
    return msync((void *)(addr & ~0xFFFULL), 4096, MS_ASYNC) == 0;
}

/* Loads a copy of f[0..len) in an exact-size heap buffer, so ASan catches over-reads. */
static EFI_STATUS load_copy(const UINT8 *f, UINTN len, EFI_HANDLE *h)
{
    UINT8 *c = malloc(len ? len : 1);
    EFI_STATUS st;

    memcpy(c, f, len);
    *h = NULL;
    st = efi_load_image(FALSE, self, NULL, c, len, h);
    free(c);
    return st;
}

/*
 * Independent model of the loaded image: headers + sections + DIR64 relocs,
 * with OptionalHeader.ImageBase replaced by the actual base.
 */
static UINT8 *expected_image(const UINT8 *f, UINT64 base, UINTN *nrel)
{
    UINT32 nt = rd32(f + 0x3c);
    const UINT8 *oh = f + nt + 24, *s;
    UINT16 nsect = rd16(f + nt + 6), soh = rd16(f + nt + 20);
    UINT32 soi = rd32(oh + 56), hdrs = rd32(oh + 60), rrva = rd32(oh + 152), rsz = rd32(oh + 156);
    UINT64 delta = base - rd64(oh + 24);
    UINT8 *e = calloc(1, soi);

    *nrel = 0;
    memcpy(e, f, hdrs);
    s = oh + soh;
    for (UINT16 i = 0; i < nsect; i++, s += 40) {
        UINT32 vs = rd32(s + 8), va = rd32(s + 12), raw = rd32(s + 16), ptr = rd32(s + 20);
        memcpy(e + va, f + ptr, vs && vs < raw ? vs : raw);
    }
    for (UINT32 off = 0, bsz; off + 8 <= rsz; off += bsz) {
        UINT32 page = rd32(e + rrva + off);
        bsz = rd32(e + rrva + off + 4);
        for (UINT32 i = 8; i + 2 <= bsz; i += 2) {
            UINT16 ent = rd16(e + rrva + off + i);
            if (ent >> 12 == 10) {
                UINT8 *t = e + page + (ent & 0xFFF);
                wr64(t, rd64(t) + delta);
                (*nrel)++;
            }
        }
    }
    wr64(e + nt + 24 + 24, base);
    return e;
}

/* Checks the LoadedImage protocol and the whole mapped image against the model. */
static EFI_LOADED_IMAGE_PROTOCOL *check_loaded(EFI_HANDLE h, const UINT8 *f, UINT32 code_type, UINTN *nrel)
{
    EFI_LOADED_IMAGE_PROTOCOL *li = li_of(h);
    UINT32 nt = rd32(f + 0x3c), soi = rd32(f + nt + 24 + 56);
    UINTN dummy;
    UINT8 *e;

    CHECK(li != NULL);
    if (!li)
        return NULL;
    CHECK_EQ(li->Revision, 0x1000);
    CHECK(li->ParentHandle == self);
    CHECK(li->SystemTable == &g_st);
    CHECK_EQ(li->ImageSize, soi);
    CHECK_EQ(li->ImageCodeType, code_type);
    CHECK_EQ(li->ImageDataType, code_type + 1);
    CHECK(li->Unload == NULL);
    CHECK_EQ((UINT64)li->ImageBase & 0xFFF, 0);
    e = expected_image(f, (UINT64)li->ImageBase, nrel ? nrel : &dummy);
    CHECK(memcmp(li->ImageBase, e, soi) == 0);
    free(e);
    return li;
}

/* ------------------------------------------------------ synthetic PEs ---- */

#define F_LEN     0x60C
#define NT        0x40
#define OH        (NT + 24)
#define SECT      (OH + 240)
#define OH_ENTRY  (OH + 16)
#define OH_BASE   (OH + 24)
#define OH_SALIGN (OH + 32)
#define OH_SOI    (OH + 56)
#define OH_SOH    (OH + 60)
#define OH_SUBSYS (OH + 68)
#define OH_NRVA   (OH + 108)
#define OH_RELOC  (OH + 152)
#define S_VS      8
#define S_VA      12
#define S_RAW     16
#define S_PTR     20
#define TEXT_PTR  0x200
#define REL_PTR   0x600
#define PE_BASE   0x140000000ULL

static void sect(UINT8 *f, int i, const char *name, UINT32 vs, UINT32 va, UINT32 raw, UINT32 ptr, UINT32 ch)
{
    UINT8 *s = f + SECT + i * 40;
    memcpy(s, name, strlen(name));
    wr32(s + S_VS, vs);
    wr32(s + S_VA, va);
    wr32(s + S_RAW, raw);
    wr32(s + S_PTR, ptr);
    wr32(s + 36, ch);
}

/*
 * Three sections: .text (0x1000, code), .data (0x2000, VS > raw: BSS tail;
 * qword at +0x10 = pointer to .data, relocated), .reloc (0x3000). The file
 * ends exactly at the end of the last needed byte (F_LEN).
 */
static void build_pe(UINT8 *f, UINT16 subsystem, const UINT8 *code, UINTN clen)
{
    memset(f, 0, F_LEN);
    f[0] = 'M';
    f[1] = 'Z';
    wr32(f + 0x3c, NT);
    memcpy(f + NT, "PE\0\0", 4);
    wr16(f + NT + 4, 0x8664);
    wr16(f + NT + 6, 3);
    wr16(f + NT + 20, 240);
    wr16(f + NT + 22, 0x22);
    wr16(f + OH, 0x20b);
    wr32(f + OH_ENTRY, 0x1000);
    wr64(f + OH_BASE, PE_BASE);
    wr32(f + OH_SALIGN, 0x1000);
    wr32(f + OH + 36, 0x200);
    wr32(f + OH_SOI, 0x4000);
    wr32(f + OH_SOH, 0x200);
    wr16(f + OH_SUBSYS, subsystem);
    wr32(f + OH_NRVA, 16);
    wr32(f + OH_RELOC, 0x3000);
    wr32(f + OH_RELOC + 4, 12);
    sect(f, 0, ".text", 0x100, 0x1000, 0x200, TEXT_PTR, 0x60000020);
    sect(f, 1, ".data", 0x800, 0x2000, 0x200, 0x400, 0xC0000040);
    sect(f, 2, ".reloc", 12, 0x3000, 12, REL_PTR, 0x42000040);
    memset(f + TEXT_PTR, 0xCC, 0x100);
    if (code)
        memcpy(f + TEXT_PTR, code, clen);
    for (int i = 0; i < 0x200; i++)
        f[0x400 + i] = (UINT8)(i * 7 + 1);
    wr64(f + 0x410, PE_BASE + 0x2000);
    wr64(f + 0x418, 0x1122334455667788ULL);
    wr32(f + REL_PTR, 0x2000);
    wr32(f + REL_PTR + 4, 12);
    wr16(f + REL_PTR + 8, 0xA010);
    wr16(f + REL_PTR + 10, 0);
}

/* ------------------------------------------------- hand-assembled code ---- */

typedef struct { UINT8 b[0x100]; UINTN n; } code_t;

static void emit(code_t *c, const void *p, UINTN k) { memcpy(c->b + c->n, p, k); c->n += k; }
#define E(c, ...) do { const UINT8 _b[] = { __VA_ARGS__ }; emit(c, _b, sizeof _b); } while (0)
#define E32(c, v) do { UINT32 _v = (UINT32)(v); emit(c, &_v, 4); } while (0)
#define E64(c, v) do { UINT64 _v = (UINT64)(v); emit(c, &_v, 8); } while (0)

#define OFF_BS     offsetof(EFI_SYSTEM_TABLE, BootServices)
#define OFF_EXIT   offsetof(EFI_BOOT_SERVICES, Exit)
#define OFF_START  offsetof(EFI_BOOT_SERVICES, StartImage)
#define OFF_RAISE  offsetof(EFI_BOOT_SERVICES, RaiseTPL)
#define SENTINEL   0x5E5E5E5EULL

/* mov rax, imm64; ret */
static code_t code_ret(UINT64 v)
{
    code_t c = { .n = 0 };
    E(&c, 0x48, 0xB8); E64(&c, v); E(&c, 0xC3);
    return c;
}

/* SystemTable->BootServices->Exit(ImageHandle, st, size, data); return SENTINEL */
static code_t code_exit(UINT64 st, UINT64 size, const void *data)
{
    code_t c = { .n = 0 };
    E(&c, 0x48, 0x83, 0xEC, 0x28);                  /* sub rsp, 0x28 */
    E(&c, 0x48, 0x8B, 0x82); E32(&c, OFF_BS);       /* mov rax, [rdx + BootServices] */
    E(&c, 0x48, 0xBA); E64(&c, st);                 /* mov rdx, st (rcx = ImageHandle) */
    E(&c, 0x49, 0xB8); E64(&c, size);               /* mov r8, size */
    E(&c, 0x49, 0xB9); E64(&c, (UINTN)data);        /* mov r9, data */
    E(&c, 0xFF, 0x90); E32(&c, OFF_EXIT);           /* call [rax + Exit] */
    E(&c, 0x48, 0x83, 0xC4, 0x28);                  /* add rsp, 0x28 */
    E(&c, 0x48, 0xB8); E64(&c, SENTINEL);           /* mov rax, SENTINEL */
    E(&c, 0xC3);
    return c;
}

/* st = BS->StartImage(child, NULL, NULL); BS->Exit(ImageHandle, st + 1, 0, NULL); return SENTINEL */
static code_t code_nested(EFI_HANDLE child)
{
    code_t c = { .n = 0 };
    E(&c, 0x53, 0x56);                              /* push rbx; push rsi */
    E(&c, 0x48, 0x83, 0xEC, 0x28);                  /* sub rsp, 0x28 */
    E(&c, 0x48, 0x89, 0xCB);                        /* mov rbx, rcx */
    E(&c, 0x48, 0x8B, 0xB2); E32(&c, OFF_BS);       /* mov rsi, [rdx + BootServices] */
    E(&c, 0x48, 0xB9); E64(&c, (UINTN)child);       /* mov rcx, child */
    E(&c, 0x31, 0xD2);                              /* xor edx, edx */
    E(&c, 0x45, 0x31, 0xC0);                        /* xor r8d, r8d */
    E(&c, 0xFF, 0x96); E32(&c, OFF_START);          /* call [rsi + StartImage] */
    E(&c, 0x48, 0x8D, 0x50, 0x01);                  /* lea rdx, [rax + 1] */
    E(&c, 0x48, 0x89, 0xD9);                        /* mov rcx, rbx */
    E(&c, 0x45, 0x31, 0xC0);                        /* xor r8d, r8d */
    E(&c, 0x45, 0x31, 0xC9);                        /* xor r9d, r9d */
    E(&c, 0xFF, 0x96); E32(&c, OFF_EXIT);           /* call [rsi + Exit] */
    E(&c, 0x48, 0x83, 0xC4, 0x28);                  /* add rsp, 0x28 */
    E(&c, 0x5E, 0x5B);                              /* pop rsi; pop rbx */
    E(&c, 0x48, 0xB8); E64(&c, SENTINEL);           /* mov rax, SENTINEL */
    E(&c, 0xC3);
    return c;
}

/* BS->RaiseTPL(TPL_NOTIFY); return 0 */
static code_t code_raise_tpl(void)
{
    code_t c = { .n = 0 };
    E(&c, 0x48, 0x83, 0xEC, 0x28);
    E(&c, 0x48, 0x8B, 0x82); E32(&c, OFF_BS);
    E(&c, 0xB9); E32(&c, TPL_NOTIFY);               /* mov ecx, TPL_NOTIFY */
    E(&c, 0xFF, 0x90); E32(&c, OFF_RAISE);
    E(&c, 0x48, 0x83, 0xC4, 0x28);
    E(&c, 0x31, 0xC0);                              /* xor eax, eax */
    E(&c, 0xC3);
    return c;
}

static code_t code_bytes(const UINT8 *b, UINTN n)
{
    code_t c = { .n = 0 };
    emit(&c, b, n);
    return c;
}

static EFI_HANDLE load_code(UINT16 subsystem, code_t c)
{
    UINT8 f[F_LEN];
    EFI_HANDLE h = NULL;

    build_pe(f, subsystem, c.b, c.n);
    CHECK_ST(load_copy(f, F_LEN, &h), EFI_SUCCESS);
    return h;
}

/* ------------------------------------------------------- fake SFS -------- */

struct ffile { const char *name; const void *data; UINT64 size, info_size; int dir; };
typedef struct { EFI_FILE_PROTOCOL p; const struct ffile *f; UINT64 pos; } fh_t;

static struct ffile ffiles[8];
static int nffiles, fs_open_handles, fs_volume_error;
static char fs_last_open[1024];
static char long_name[400];

static EFI_STATUS EFIAPI fs_close(EFI_FILE_PROTOCOL *This)
{
    fs_open_handles--;
    free(This);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI fs_read(EFI_FILE_PROTOCOL *This, UINTN *n, void *buf)
{
    fh_t *fh = (fh_t *)This;
    UINT64 left = fh->f->size - fh->pos, k = MIN(MIN(*n, left), 0x10000ULL);

    memcpy(buf, (const UINT8 *)fh->f->data + fh->pos, k);
    fh->pos += k;
    *n = k;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI fs_get_info(EFI_FILE_PROTOCOL *This, EFI_GUID *g, UINTN *n, void *buf)
{
    fh_t *fh = (fh_t *)This;
    UINTN len = strlen(fh->f->name), need = sizeof(EFI_FILE_INFO) + (len + 1) * 2;
    EFI_FILE_INFO *info = buf;

    if (!guid_eq(g, &gFileInfoGuid))
        return EFI_UNSUPPORTED;
    if (*n < need) {
        *n = need;
        return EFI_BUFFER_TOO_SMALL;
    }
    memset(info, 0, need);
    info->Size = need;
    info->FileSize = fh->f->info_size;
    info->PhysicalSize = fh->f->info_size;
    info->Attribute = fh->f->dir ? EFI_FILE_DIRECTORY : EFI_FILE_READ_ONLY;
    for (UINTN i = 0; i < len; i++)
        info->FileName[i] = (CHAR16)fh->f->name[i];
    *n = need;
    return EFI_SUCCESS;
}

static fh_t *fs_new(const struct ffile *f);

static EFI_STATUS EFIAPI fs_open(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **out, CHAR16 *name, UINT64 mode,
                                 UINT64 attr)
{
    UINTN i = 0;

    (void)This;
    (void)attr;
    for (; name[i] && i < sizeof(fs_last_open) - 1; i++)
        fs_last_open[i] = name[i] < 0x80 ? (char)name[i] : '?';
    fs_last_open[i] = 0;
    if (mode != EFI_FILE_MODE_READ)
        return EFI_WRITE_PROTECTED;
    for (int k = 0; k < nffiles; k++)
        if (!strcmp(ffiles[k].name, fs_last_open)) {
            *out = &fs_new(&ffiles[k])->p;
            return EFI_SUCCESS;
        }
    return EFI_NOT_FOUND;
}

static fh_t *fs_new(const struct ffile *f)
{
    fh_t *fh = calloc(1, sizeof(*fh));
    fh->p.Revision = 0x10000;
    fh->p.Open = fs_open;
    fh->p.Close = fs_close;
    fh->p.Read = fs_read;
    fh->p.GetInfo = fs_get_info;
    fh->f = f;
    fs_open_handles++;
    return fh;
}

static EFI_STATUS EFIAPI fs_open_volume(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This, EFI_FILE_PROTOCOL **root)
{
    static const struct ffile rootf = { "\\", NULL, 0, 0, 1 };
    (void)This;
    if (fs_volume_error)
        return EFI_DEVICE_ERROR;
    *root = &fs_new(&rootf)->p;
    return EFI_SUCCESS;
}

static EFI_SIMPLE_FILE_SYSTEM_PROTOCOL fake_sfs = { 0x10000, fs_open_volume };

static void add_file(const char *name, const void *data, UINT64 size, UINT64 info_size, int dir)
{
    ffiles[nffiles++] = (struct ffile){ name, data, size, info_size, dir };
}

/* Device path builders. */
static UINTN dp_vendor(UINT8 *p, UINT8 tag)
{
    p[0] = DP_HARDWARE; p[1] = DP_HW_VENDOR; p[2] = 20; p[3] = 0;
    memset(p + 4, tag, 16);
    return 20;
}

static UINTN dp_file(UINT8 *p, const char *s)
{
    UINTN n = strlen(s), len = 4 + 2 * (n + 1);
    p[0] = DP_MEDIA; p[1] = DP_MEDIA_FILEPATH; p[2] = (UINT8)len; p[3] = (UINT8)(len >> 8);
    for (UINTN i = 0; i <= n; i++) {
        p[4 + 2 * i] = (UINT8)s[i];
        p[5 + 2 * i] = 0;
    }
    return len;
}

static UINTN dp_end(UINT8 *p)
{
    p[0] = DP_END; p[1] = DP_END_ENTIRE; p[2] = 4; p[3] = 0;
    return 4;
}

/* --------------------------------------------------------------- tests ---- */

static UINT8 *g_boot, *g_winload;
static UINTN g_boot_len, g_winload_len;

static void test_real_from_buffer(void)
{
    UINTN base_pool = unit_pool_outstanding(), nrel = 0;
    EFI_HANDLE hb = NULL, hw = NULL;
    EFI_LOADED_IMAGE_PROTOCOL *lb, *lw;
    void *dp = (void *)1;
    char line[256];
    UINT64 off = 0, bbase, wbase;
    UINT32 bentry = rd32(g_boot + rd32(g_boot + 0x3c) + 24 + 16);
    UINT32 bsoi = rd32(g_boot + rd32(g_boot + 0x3c) + 24 + 56);

    unit_log_reset();
    CHECK_ST(efi_load_image(FALSE, self, NULL, g_boot, g_boot_len, &hb), EFI_SUCCESS);
    CHECK_ST(efi_load_image(TRUE, self, NULL, g_winload, g_winload_len, &hw), EFI_SUCCESS);
    CHECK(hb && hw && hb != hw);
    lb = check_loaded(hb, g_boot, EfiLoaderCode, &nrel);
    CHECK(nrel > 100);
    lw = check_loaded(hw, g_winload, EfiLoaderCode, &nrel);
    CHECK(nrel > 50);
    if (!lb || !lw)
        return;
    bbase = (UINT64)lb->ImageBase;
    wbase = (UINT64)lw->ImageBase;
#if defined(__SANITIZE_ADDRESS__)
    CHECK(bbase != PE_BASE);        /* 0x140000000 is in ASan's shadow gap: the reloc path ran */
#endif
    CHECK(lb->DeviceHandle == NULL && lb->FilePath == NULL);
    CHECK_ST(efi_handle_protocol(hb, (EFI_GUID *)&gLoadedImageDpGuid, &dp), EFI_SUCCESS);
    CHECK(dp == NULL);

    snprintf(line, sizeof(line), "image: mem@0x%lx base 0x%lx size 0x%x entry 0x%lx\n", (UINT64)g_boot, bbase,
             bsoi, bbase + bentry);
    CHECK(strstr(unit_log, line) != NULL);

    CHECK(image_name_for(bbase + bentry, &off) != NULL);
    CHECK(!strncmp(image_name_for(bbase + bentry, &off), "mem@0x", 6));
    CHECK_EQ(off, bentry);
    CHECK(image_name_for(wbase + 0x123, &off) == image_name_for(wbase, NULL));
    CHECK(image_name_for(wbase + 0x123, NULL) != image_name_for(bbase, NULL));
    CHECK_EQ(off, 0x123);
    CHECK(image_name_for(1, &off) == NULL);

    CHECK_ST(efi_unload_image(hb), EFI_SUCCESS);
    CHECK(handle_gone(hb));
    CHECK(!mapped(bbase) && !mapped(bbase + bsoi - 1));
    CHECK(mapped(wbase));
    CHECK_ST(efi_unload_image(hw), EFI_SUCCESS);
    CHECK(handle_gone(hw));
    CHECK(!mapped(wbase));
    CHECK_ST(efi_unload_image(hw), EFI_INVALID_PARAMETER);
    CHECK_EQ(unit_pool_outstanding(), base_pool);
}

static void test_real_truncated(void)
{
    UINTN base_pool = unit_pool_outstanding();
    UINT32 nt = rd32(g_boot + 0x3c);
    const UINT8 *oh = g_boot + nt + 24, *s = oh + rd16(g_boot + nt + 20);
    UINT64 need = rd32(oh + 60);
    EFI_HANDLE h;
    int bad = 0;

    for (UINT16 i = 0; i < rd16(g_boot + nt + 6); i++, s += 40) {
        UINT32 vs = rd32(s + 8), raw = rd32(s + 16), ptr = rd32(s + 20);
        UINT64 copy = raw ? (vs && vs < raw ? vs : raw) : 0;
        if (copy)
            need = MAX(need, ptr + copy);
    }
    CHECK(need <= g_boot_len);
    for (UINTN len = 0; len < 0x1000; len++)
        bad += load_copy(g_boot, len, &h) != EFI_LOAD_ERROR;
    for (int i = 0; i < 64; i++)
        bad += load_copy(g_boot, rnd() % need, &h) != EFI_LOAD_ERROR;
    bad += load_copy(g_boot, need - 1, &h) != EFI_LOAD_ERROR;
    CHECK_EQ(bad, 0);
    CHECK_ST(load_copy(g_boot, need, &h), EFI_SUCCESS);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
    CHECK_EQ(unit_pool_outstanding(), base_pool);
}

static void test_file_path(void)
{
    UINTN base_pool = unit_pool_outstanding(), n;
    UINT8 vdp[64], dp[512], want[256], *odd;
    EFI_HANDLE dev = NULL, h = NULL;
    EFI_LOADED_IMAGE_PROTOCOL *li;
    EFI_DEVICE_PATH *ldp = NULL;
    UINT8 pe[F_LEN];
    code_t c = code_ret(0);

    build_pe(pe, 10, c.b, c.n);
    memset(long_name, 'a', 300);
    memcpy(long_name, "\\L", 2);
    memcpy(long_name + 300, ".EFI", 5);
    add_file("\\EFI\\BOOT\\BOOTX64.EFI", g_boot, g_boot_len, g_boot_len, 0);
    add_file("\\pe.efi", pe, F_LEN, F_LEN, 0);
    add_file(long_name, pe, F_LEN, F_LEN, 0);
    add_file("\\dir", NULL, 0, 0, 1);
    add_file("\\short.efi", pe, 0x300, F_LEN, 0);
    add_file("\\empty.efi", pe, 0, 0, 0);
    add_file("\\junk.efi", g_boot + 0x1000, 0x2000, 0x2000, 0);

    n = dp_vendor(vdp, 0xA5);
    dp_end(vdp + n);
    CHECK_ST(efi_install_protocol(&dev, (EFI_GUID *)&gDevicePathGuid, 0, vdp), EFI_SUCCESS);
    CHECK_ST(efi_install_protocol(&dev, (EFI_GUID *)&gSfsGuid, 0, &fake_sfs), EFI_SUCCESS);

    /* vendor + "\EFI" + "BOOT\" + "\BOOTX64.EFI": merged into one FILEPATH node. */
    n = dp_vendor(dp, 0xA5);
    n += dp_file(dp + n, "\\EFI");
    n += dp_file(dp + n, "BOOT\\");
    n += dp_file(dp + n, "\\BOOTX64.EFI");
    n += dp_end(dp + n);
    CHECK_EQ(dp_size((EFI_DEVICE_PATH *)dp), n);
    unit_log_reset();
    CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)dp, NULL, 0, &h), EFI_SUCCESS);
    CHECK(!strcmp(fs_last_open, "\\EFI\\BOOT\\BOOTX64.EFI"));
    CHECK_EQ(fs_open_handles, 0);
    li = check_loaded(h, g_boot, EfiLoaderCode, NULL);
    if (li) {
        UINTN wn = dp_file(want, "\\EFI\\BOOT\\BOOTX64.EFI");
        wn += dp_end(want + wn);
        CHECK(li->DeviceHandle == dev);
        CHECK(li->FilePath != NULL && dp_size(li->FilePath) == wn && !memcmp(li->FilePath, want, wn));
        CHECK_ST(efi_handle_protocol(h, (EFI_GUID *)&gLoadedImageDpGuid, (void **)&ldp), EFI_SUCCESS);
        CHECK(ldp && (UINT8 *)ldp != dp && dp_size(ldp) == n && !memcmp(ldp, dp, n));
        CHECK(strstr(unit_log, "image: \\EFI\\BOOT\\BOOTX64.EFI base 0x") != NULL);
        CHECK(!strcmp(image_name_for((UINT64)li->ImageBase + 0x2000, NULL), "\\EFI\\BOOT\\BOOTX64.EFI"));
    }
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);

    /* Unaligned device path; the GetInfo buffer must grow for a long name; the name keeps the tail. */
    odd = malloc(1024);
    n = dp_vendor(odd + 1, 0xA5);
    n += dp_file(odd + 1 + n, long_name);
    n += dp_end(odd + 1 + n);
    unit_log_reset();
    CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)(odd + 1), NULL, 0, &h), EFI_SUCCESS);
    CHECK(!strcmp(fs_last_open, long_name));
    CHECK(check_loaded(h, pe, EfiLoaderCode, NULL) != NULL);
    CHECK(strstr(unit_log, "aaaa.EFI base 0x") != NULL);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);

    /* Buffer load with a device path: FilePath is still recorded. */
    n = dp_vendor(dp, 0xA5);
    n += dp_file(dp + n, "\\pe.efi");
    n += dp_end(dp + n);
    CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)dp, pe, F_LEN, &h), EFI_SUCCESS);
    li = li_of(h);
    CHECK(li && li->DeviceHandle == dev && li->FilePath && dp_size(li->FilePath) == n - 20);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);

    /* FILEPATH only (no device), from a buffer: DeviceHandle NULL, FilePath kept. */
    CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)(dp + 20), pe, F_LEN, &h), EFI_SUCCESS);
    li = li_of(h);
    CHECK(li && li->DeviceHandle == NULL && li->FilePath && !memcmp(li->FilePath, dp + 20, n - 20));
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
    /* ... but it cannot be loaded from the file system. */
    CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)(dp + 20), NULL, 0, &h), EFI_NOT_FOUND);

    /* Device + non-FILEPATH remainder from a buffer: FilePath is a copy of the remainder. */
    n = dp_vendor(dp, 0xA5);
    n += dp_vendor(dp + n, 0x11);
    n += dp_end(dp + n);
    CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)dp, pe, F_LEN, &h), EFI_SUCCESS);
    li = li_of(h);
    CHECK(li && li->DeviceHandle == dev && li->FilePath && dp_size(li->FilePath) == 24 &&
          !memcmp(li->FilePath, dp + 20, 24));
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
    CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)dp, NULL, 0, &h), EFI_NOT_FOUND);

    /* Device only, no file name. */
    CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)vdp, NULL, 0, &h), EFI_NOT_FOUND);

    /* File errors. */
    static const struct { const char *path; EFI_STATUS st; } errs[] = {
        { "\\missing.efi", EFI_NOT_FOUND }, { "\\dir", EFI_LOAD_ERROR }, { "\\short.efi", EFI_LOAD_ERROR },
        { "\\empty.efi", EFI_LOAD_ERROR }, { "\\junk.efi", EFI_LOAD_ERROR },
    };
    for (UINTN i = 0; i < sizeof(errs) / sizeof(errs[0]); i++) {
        n = dp_vendor(dp, 0xA5);
        n += dp_file(dp + n, errs[i].path);
        n += dp_end(dp + n);
        h = (EFI_HANDLE)0x1234;
        CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)dp, NULL, 0, &h), errs[i].st);
        CHECK(!strcmp(fs_last_open, errs[i].path));
        CHECK(h == (EFI_HANDLE)0x1234);
        CHECK_EQ(fs_open_handles, 0);
    }
    fs_volume_error = 1;
    n = dp_vendor(dp, 0xA5);
    n += dp_file(dp + n, "\\pe.efi");
    n += dp_end(dp + n);
    CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)dp, NULL, 0, &h), EFI_DEVICE_ERROR);
    fs_volume_error = 0;
    CHECK_EQ(fs_open_handles, 0);

    /* A path too long for one FILEPATH node. */
    {
        UINTN nodes = 40, k = 0;
        UINT8 *big = malloc(20 + nodes * 2048 + 4);
        char comp[1000];
        memset(comp, 'x', sizeof(comp) - 1);
        comp[sizeof(comp) - 1] = 0;
        k = dp_vendor(big, 0xA5);
        for (UINTN i = 0; i < nodes; i++)
            k += dp_file(big + k, comp);
        k += dp_end(big + k);
        CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)big, NULL, 0, &h), EFI_NOT_FOUND);
        free(big);
    }

    free(odd);
    CHECK_ST(efi_uninstall_protocol(dev, (EFI_GUID *)&gSfsGuid, &fake_sfs), EFI_SUCCESS);
    CHECK_ST(efi_uninstall_protocol(dev, (EFI_GUID *)&gDevicePathGuid, vdp), EFI_SUCCESS);
    CHECK_EQ(unit_pool_outstanding(), base_pool);
}

static void test_params(void)
{
    UINTN base_pool = unit_pool_outstanding();
    UINT8 pe[F_LEN], dp[64];
    EFI_HANDLE h = NULL;
    EFI_LOADED_IMAGE_PROTOCOL *li;
    static const CHAR16 options[] = u"kernel.efi --unit";

    build_pe(pe, 10, NULL, 0);
    CHECK_ST(efi_load_image(FALSE, self, NULL, pe, F_LEN, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_load_image(FALSE, NULL, NULL, pe, F_LEN, &h), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_load_image(FALSE, (EFI_HANDLE)pe, NULL, pe, F_LEN, &h), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_load_image(FALSE, self, NULL, NULL, 0, &h), EFI_NOT_FOUND);
    CHECK_ST(efi_load_image(FALSE, self, NULL, pe, 0, &h), EFI_LOAD_ERROR);
    /* Malformed device paths. */
    memset(dp, 0, sizeof(dp));
    dp[0] = DP_MEDIA; dp[1] = DP_MEDIA_FILEPATH; dp[2] = 2;
    CHECK_ST(efi_load_image(FALSE, self, (EFI_DEVICE_PATH *)dp, pe, F_LEN, &h), EFI_INVALID_PARAMETER);
    CHECK_EQ(dp_size((EFI_DEVICE_PATH *)dp), 0);
    CHECK_EQ(dp_size(NULL), 0);
    dp_end(dp);
    CHECK_EQ(dp_size((EFI_DEVICE_PATH *)dp), 4);
    /* Self and bogus handles. */
    CHECK_ST(efi_start_image(self, NULL, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_start_image(NULL, NULL, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_start_image((EFI_HANDLE)pe, NULL, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_unload_image(self), EFI_UNSUPPORTED);
    CHECK_ST(efi_unload_image((EFI_HANDLE)pe), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_exit(self, EFI_SUCCESS, 0, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_exit((EFI_HANDLE)pe, EFI_SUCCESS, 0, NULL), EFI_INVALID_PARAMETER);
    CHECK(image_init_self() == self);
    CHECK(li_of(self) && li_of(self)->Revision == 0x1000 && li_of(self)->SystemTable == &g_st);
    CHECK_EQ(unit_pool_outstanding(), base_pool);

    CHECK_ST(load_copy(pe, F_LEN, &h), EFI_SUCCESS);
    li = li_of(h);
    CHECK(li != NULL);
    CHECK_ST(image_set_load_options(h, options, sizeof(options)), EFI_SUCCESS);
    CHECK_EQ(li->LoadOptionsSize, sizeof(options));
    CHECK(li->LoadOptions != options && li->LoadOptions != NULL);
    CHECK(!memcmp(li->LoadOptions, options, sizeof(options)));
    CHECK_ST(image_set_load_options(h, NULL, 1), EFI_INVALID_PARAMETER);
    CHECK_ST(image_set_load_options(h, NULL, 0), EFI_SUCCESS);
    CHECK(li->LoadOptions == NULL && li->LoadOptionsSize == 0);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
}

/* One field change on the synthetic PE; returns the LoadImage status (image unloaded). */
static EFI_STATUS try_mod(UINTN off, UINTN width, UINT64 v)
{
    UINT8 f[F_LEN];
    EFI_HANDLE h = NULL;
    EFI_STATUS st;

    build_pe(f, 10, NULL, 0);
    memcpy(f + off, &v, width);
    st = load_copy(f, F_LEN, &h);
    if (!st)
        CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
    return st;
}

static void test_malformed(void)
{
    UINTN base_pool = unit_pool_outstanding(), bad = 0;
    UINT8 f[F_LEN];
    EFI_HANDLE h;

    build_pe(f, 10, NULL, 0);
    for (UINTN len = 0; len < F_LEN; len++)
        bad += load_copy(f, len, &h) != EFI_LOAD_ERROR;
    CHECK_EQ(bad, 0);
    CHECK_ST(load_copy(f, F_LEN, &h), EFI_SUCCESS);
    CHECK(check_loaded(h, f, EfiLoaderCode, &bad) != NULL);
    CHECK_EQ(bad, 1);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);

    /* DOS / PE headers */
    CHECK_ST(try_mod(0, 2, 0x4D5A), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(0x3c, 4, 0xFFFFFFF0), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(0x3c, 4, F_LEN - 25), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(0x3c, 4, 0), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(NT, 4, 0x01004550), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(NT + 4, 2, 0x14c), EFI_UNSUPPORTED);
    CHECK_ST(try_mod(NT + 4, 2, 0xAA64), EFI_UNSUPPORTED);
    CHECK_ST(try_mod(OH, 2, 0x10b), EFI_UNSUPPORTED);
    CHECK_ST(try_mod(OH_SUBSYS, 2, 1), EFI_UNSUPPORTED);
    CHECK_ST(try_mod(OH_SUBSYS, 2, 9), EFI_UNSUPPORTED);
    CHECK_ST(try_mod(OH_SUBSYS, 2, 13), EFI_UNSUPPORTED);
    CHECK_ST(try_mod(NT + 20, 2, 100), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(NT + 20, 2, 0xFFFF), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(NT + 6, 2, 0xFFFF), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(NT + 6, 2, 97), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(NT + 6, 2, 12), EFI_LOAD_ERROR);    /* table beyond SizeOfHeaders */
    CHECK_ST(try_mod(NT + 6, 2, 0), EFI_LOAD_ERROR);     /* reloc dir points at zeros */
    /* Optional header values */
    CHECK_ST(try_mod(OH_SOI, 4, 0), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_SOI, 4, 0x40000001), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_SOI, 4, 0xFFFFFFFF), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_SOI, 4, 0x4000 + (32 << 20)), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_SOI, 4, 0x3008), EFI_LOAD_ERROR);  /* .reloc ends at 0x300C */
    CHECK_ST(try_mod(OH_SOI, 4, 0x300C), EFI_SUCCESS);
    CHECK_ST(try_mod(OH_SOH, 4, 0x700), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_SOH, 4, 0x100), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_SALIGN, 4, 0), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_SALIGN, 4, 0x3000), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_SALIGN, 4, 0x400000), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_SALIGN, 4, 0x200), EFI_SUCCESS);
    CHECK_ST(try_mod(OH_ENTRY, 4, 0), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_ENTRY, 4, 0x4000), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_ENTRY, 4, 0x3FFF), EFI_SUCCESS);
    /* Sections */
    CHECK_ST(try_mod(SECT + 40 + S_VS, 4, 0x2001), EFI_LOAD_ERROR);    /* beyond SizeOfImage */
    CHECK_ST(try_mod(SECT + 40 + S_VA, 4, 0xFFFFFFFF), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(SECT + S_PTR, 4, 0x700), EFI_LOAD_ERROR);         /* raw data beyond the file */
    CHECK_ST(try_mod(SECT + S_PTR, 4, 0xFFFFFFFF), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(SECT + S_RAW, 4, 0x1000), EFI_SUCCESS);           /* raw > VS: VS bytes copied */
    CHECK_ST(try_mod(SECT + 40 + S_RAW, 4, 0x1000), EFI_LOAD_ERROR);   /* VS 0x800 bytes not in the file */
    CHECK_ST(try_mod(SECT + 40 + S_VS, 4, 0), EFI_SUCCESS);            /* VS 0: raw size used */
    {
        UINT8 g[F_LEN];
        build_pe(g, 10, NULL, 0);
        wr32(g + SECT + 40 + S_VS, 0);
        wr32(g + SECT + 40 + S_RAW, 0x1000);
        CHECK_ST(load_copy(g, F_LEN, &h), EFI_LOAD_ERROR);               /* VS 0, raw beyond the file */
    }
    /* Relocations */
    CHECK_ST(try_mod(REL_PTR + 4, 4, 0), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(REL_PTR + 4, 4, 4), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(REL_PTR + 4, 4, 0x100), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(REL_PTR + 4, 4, 0xFFFFFFFF), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(REL_PTR + 8, 2, 0x3010), EFI_LOAD_ERROR);         /* HIGHLOW */
    CHECK_ST(try_mod(REL_PTR + 8, 2, 0xB010), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(REL_PTR + 10, 2, 0xAFFC), EFI_SUCCESS);           /* 0x2FFC + 8 <= SizeOfImage */
    CHECK_ST(try_mod(REL_PTR, 4, 0x3000), EFI_SUCCESS);
    CHECK_ST(try_mod(REL_PTR, 4, 0x3FF8), EFI_LOAD_ERROR);             /* 0x4008 + 8 > SizeOfImage */
    CHECK_ST(try_mod(REL_PTR, 4, 0xFFFFF000), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_RELOC, 4, 0x3FFC), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_RELOC + 4, 4, 0xFFFFFFFF), EFI_LOAD_ERROR);
    CHECK_ST(try_mod(OH_RELOC + 4, 4, 14), EFI_SUCCESS);               /* trailing bytes ignored */
    CHECK_ST(try_mod(OH_RELOC + 4, 4, 0), EFI_SUCCESS);
#if defined(__SANITIZE_ADDRESS__)
    CHECK_ST(try_mod(NT + 22, 2, 0x23), EFI_LOAD_ERROR);               /* stripped, forced relocation fails */
#else
    CHECK_ST(try_mod(NT + 22, 2, 0x23), EFI_SUCCESS);                  /* can load at the preferred base */
#endif
    CHECK_EQ(unit_pool_outstanding(), base_pool);
}

static void test_layouts(void)
{
    UINTN base_pool = unit_pool_outstanding(), nrel;
    UINT8 f[F_LEN];
    EFI_HANDLE h = NULL;
    EFI_LOADED_IMAGE_PROTOCOL *li;
    UINT64 base;
    void *p;

    /* Driver types. */
    build_pe(f, 11, NULL, 0);
    CHECK_ST(load_copy(f, F_LEN, &h), EFI_SUCCESS);
    CHECK(check_loaded(h, f, EfiBootServicesCode, NULL) != NULL);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
    build_pe(f, 12, NULL, 0);
    CHECK_ST(load_copy(f, F_LEN, &h), EFI_SUCCESS);
    CHECK(check_loaded(h, f, EfiRuntimeServicesCode, NULL) != NULL);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);

    /* 64 KiB section alignment. */
    build_pe(f, 10, NULL, 0);
    wr32(f + OH_SALIGN, 0x10000);
    CHECK_ST(load_copy(f, F_LEN, &h), EFI_SUCCESS);
    li = check_loaded(h, f, EfiLoaderCode, &nrel);
    base = li ? (UINT64)li->ImageBase : 0;
    CHECK_EQ(base & 0xFFFF, 0);
    CHECK_EQ(nrel, 1);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
    CHECK(!mapped(base));

    /* Unaligned ImageBase: relocated. */
    build_pe(f, 10, NULL, 0);
    wr64(f + OH_BASE, PE_BASE + 0x800);
    CHECK_ST(load_copy(f, F_LEN, &h), EFI_SUCCESS);
    li = check_loaded(h, f, EfiLoaderCode, NULL);
    CHECK(li && rd64((UINT8 *)li->ImageBase + 0x2010) == (UINT64)li->ImageBase + 0x2000 - 0x800);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
    /* ... and if relocations are stripped, it cannot be loaded. */
    wr16(f + NT + 22, 0x23);
    CHECK_ST(load_copy(f, F_LEN, &h), EFI_LOAD_ERROR);

    /* A free preferred address: loaded there, nothing relocated (even if stripped). */
    p = mmap(NULL, 0x10000, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(p != MAP_FAILED);
    munmap(p, 0x10000);
    build_pe(f, 10, NULL, 0);
    wr64(f + OH_BASE, (UINT64)p);
    wr64(f + 0x410, (UINT64)p + 0x2000);
    wr16(f + NT + 22, 0x23);
    CHECK_ST(load_copy(f, F_LEN, &h), EFI_SUCCESS);
    li = check_loaded(h, f, EfiLoaderCode, NULL);
    CHECK(li && li->ImageBase == p);
    CHECK(li && rd64((UINT8 *)p + 0x2010) == (UINT64)p + 0x2000);
    CHECK(li && rd64((UINT8 *)p + 0x2018) == 0x1122334455667788ULL);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);

    /* NumberOfRvaAndSizes 5 hides the reloc directory: loads, nothing relocated. */
    build_pe(f, 10, NULL, 0);
    wr32(f + OH_NRVA, 5);
    CHECK_ST(load_copy(f, F_LEN, &h), EFI_SUCCESS);
    li = li_of(h);
    CHECK(li && rd64((UINT8 *)li->ImageBase + 0x2010) == PE_BASE + 0x2000);
    CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
    CHECK_EQ(unit_pool_outstanding(), base_pool);
}

static EFI_HANDLE unload_arg;
static int unload_calls;
static EFI_STATUS unload_ret;
static EFI_STATUS EFIAPI test_unload(EFI_HANDLE ih)
{
    unload_arg = ih;
    unload_calls++;
    return unload_ret;
}

static void test_start_exit(void)
{
    UINTN base_pool = unit_pool_outstanding(), sz;
    static const CHAR16 bye[] = u"bye";
    static const UINT8 ret_rcx[] = { 0x48, 0x89, 0xC8, 0xC3 };                   /* mov rax, rcx; ret */
    static const UINT8 ret_rdx[] = { 0x48, 0x89, 0xD0, 0xC3 };                   /* mov rax, rdx; ret */
    static const UINT8 ret_align[] = { 0x48, 0x8D, 0x44, 0x24, 0x08, 0x83, 0xE0, 0x0F, 0xC3 };
    EFI_HANDLE h, child;
    EFI_LOADED_IMAGE_PROTOCOL *li;
    CHAR16 *data;
    UINT64 base;

    /* Plain return of a warning status; applications are unloaded afterwards. */
    h = load_code(10, code_ret(0x1234));
    li = li_of(h);
    base = li ? (UINT64)li->ImageBase : 0;
    sz = 99;
    data = (CHAR16 *)bye;
    CHECK_ST(efi_start_image(h, &sz, &data), 0x1234);
    CHECK_EQ(sz, 0);
    CHECK(data == NULL);
    CHECK(handle_gone(h));
    CHECK(!mapped(base));

    /* EFIAPI arguments and stack alignment. */
    h = load_code(10, code_bytes(ret_rcx, sizeof(ret_rcx)));
    CHECK_EQ(efi_start_image(h, NULL, NULL), (UINT64)h);
    h = load_code(10, code_bytes(ret_rdx, sizeof(ret_rdx)));
    CHECK_EQ(efi_start_image(h, NULL, NULL), (UINT64)&g_st);
    h = load_code(10, code_bytes(ret_align, sizeof(ret_align)));
    CHECK_EQ(efi_start_image(h, NULL, NULL), 0);

    /* Exit with exit data: the caller gets a pool copy. */
    h = load_code(10, code_exit(EFI_SUCCESS, sizeof(bye), bye));
    sz = 0;
    data = NULL;
    CHECK_ST(efi_start_image(h, &sz, &data), EFI_SUCCESS);
    CHECK_EQ(sz, sizeof(bye));
    CHECK(data && data != bye && !memcmp(data, bye, sizeof(bye)));
    CHECK(handle_gone(h));
    if (data)
        efi_free_pool(data);
    /* ... dropped if the caller does not want it. */
    h = load_code(10, code_exit(0x77, sizeof(bye), bye));
    CHECK_ST(efi_start_image(h, NULL, NULL), 0x77);
    h = load_code(10, code_exit(0x78, sizeof(bye), bye));
    sz = 5;
    CHECK_ST(efi_start_image(h, &sz, NULL), 0x78);
    CHECK_EQ(sz, 0);
    CHECK_EQ(unit_pool_outstanding(), base_pool);

    /* Driver returning success stays loaded: no restart, no Exit from outside, Unload rules. */
    h = load_code(11, code_ret(EFI_SUCCESS));
    CHECK_ST(efi_start_image(h, NULL, NULL), EFI_SUCCESS);
    li = li_of(h);
    CHECK(li != NULL);
    CHECK_ST(efi_start_image(h, NULL, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_exit(h, EFI_SUCCESS, 0, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_unload_image(h), EFI_UNSUPPORTED);
    if (li) {
        li->Unload = test_unload;
        unload_ret = EFI_ACCESS_DENIED;
        CHECK_ST(efi_unload_image(h), EFI_ACCESS_DENIED);
        CHECK(li_of(h) == li);
        unload_ret = EFI_SUCCESS;
        CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
        CHECK_EQ(unload_calls, 2);
        CHECK(unload_arg == h);
    }
    CHECK(handle_gone(h));

    /* Driver exiting with an error is unloaded; a successful one with exit data keeps none. */
    h = load_code(11, code_exit(EFI_ABORTED, sizeof(bye), bye));
    sz = 0;
    data = NULL;
    CHECK_ST(efi_start_image(h, &sz, &data), EFI_ABORTED);
    CHECK(handle_gone(h));
    CHECK(data && sz == sizeof(bye));
    if (data)
        efi_free_pool(data);

    /* Exit() before StartImage() unloads the image. */
    h = load_code(10, code_ret(0));
    CHECK_ST(efi_exit(h, EFI_SUCCESS, 0, NULL), EFI_SUCCESS);
    CHECK(handle_gone(h));

    /* Nested: parent starts child (child Exit()s with 5), parent Exit()s with child status + 1. */
    child = load_code(10, code_exit(5, 0, NULL));
    h = load_code(10, code_nested(child));
    CHECK_ST(efi_start_image(h, NULL, NULL), 6);
    CHECK(handle_gone(h) && handle_gone(child));
    /* Twice nested, with a child that returns normally. */
    child = load_code(10, code_ret(40));
    child = load_code(10, code_nested(child));
    h = load_code(10, code_nested(child));
    CHECK_ST(efi_start_image(h, NULL, NULL), 42);
    CHECK(handle_gone(h) && handle_gone(child));
    /* A nested start of an image that is already running fails. */
    {
        code_t c = code_nested(NULL);
        UINT8 f[F_LEN];
        EFI_LOADED_IMAGE_PROTOCOL *pl;
        build_pe(f, 10, c.b, c.n);
        CHECK_ST(load_copy(f, F_LEN, &h), EFI_SUCCESS);
        pl = li_of(h);
        if (pl) {
            /* patch the child handle (imm64 of "mov rcx" at code offset 18) to the image itself */
            UINT8 *imm = (UINT8 *)pl->ImageBase + 0x1000 + 18;
            CHECK(imm[-2] == 0x48 && imm[-1] == 0xB9);
            wr64(imm, (UINT64)h);
            CHECK_ST(efi_start_image(h, NULL, NULL), EFI_INVALID_PARAMETER + 1);
        }
        CHECK(handle_gone(h));
    }

    /* TPL raised by an image is restored. */
    h = load_code(10, code_raise_tpl());
    CHECK_EQ(g_tpl, TPL_APPLICATION);
    CHECK_ST(efi_start_image(h, NULL, NULL), EFI_SUCCESS);
    CHECK_EQ(g_tpl, TPL_APPLICATION);

    /* Exit from C after everything returned: the stub image is current again. */
    CHECK_ST(efi_exit(self, EFI_SUCCESS, 0, NULL), EFI_INVALID_PARAMETER);
    CHECK_EQ(unit_pool_outstanding(), base_pool);
}

/* Fuzz: random bit flips and structured field mutations of the synthetic PE and real headers. */
static UINTN fuzz_one(const UINT8 *f, UINTN len, UINTN *ok)
{
    EFI_HANDLE h = NULL;
    EFI_STATUS st = load_copy(f, len, &h);

    if (st == EFI_SUCCESS) {
        EFI_LOADED_IMAGE_PROTOCOL *li = li_of(h);
        volatile UINT8 sum = 0;
        CHECK(li != NULL);
        if (li)
            for (UINT64 i = 0; i < li->ImageSize; i += 512)
                sum += ((volatile UINT8 *)li->ImageBase)[i];
        (void)sum;
        CHECK_ST(efi_unload_image(h), EFI_SUCCESS);
        (*ok)++;
        return 0;
    }
    return st != EFI_LOAD_ERROR && st != EFI_UNSUPPORTED && st != EFI_OUT_OF_RESOURCES;
}

static void test_fuzz(void)
{
    static const struct { UINT16 off, w; } fields[] = {
        { 0x3c, 4 }, { NT + 6, 2 }, { NT + 20, 2 }, { NT + 22, 2 }, { OH, 2 }, { OH_ENTRY, 4 }, { OH_BASE, 8 },
        { OH_SALIGN, 4 }, { OH_SOI, 4 }, { OH_SOH, 4 }, { OH_SUBSYS, 2 }, { OH_NRVA, 4 }, { OH_RELOC, 4 },
        { OH_RELOC + 4, 4 }, { SECT + 8, 4 }, { SECT + 12, 4 }, { SECT + 16, 4 }, { SECT + 20, 4 },
        { SECT + 48, 4 }, { SECT + 52, 4 }, { SECT + 56, 4 }, { SECT + 60, 4 }, { SECT + 88, 4 },
        { SECT + 92, 4 }, { SECT + 96, 4 }, { SECT + 100, 4 }, { REL_PTR, 4 }, { REL_PTR + 4, 4 },
        { REL_PTR + 8, 2 }, { REL_PTR + 10, 2 },
    };
    static const UINT64 vals[] = {
        0, 1, 2, 8, 12, 0x20b, 0x8664, 0xFFF, 0x1000, 0x1FFF, 0x2000, 0x3000, 0x3FF8, 0x4000, 0x7FFF, 0xFFFF,
        0x10000, 0x200000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, F_LEN, F_LEN - 1, 0xA000, 0xAFFF, 0x3010,
    };
    UINTN base_pool = unit_pool_outstanding(), ok = 0, odd = 0, iters = 0;
    UINT8 *f = malloc(F_LEN), *orig = malloc(F_LEN), *rf;
    UINT32 rel_off = 0, rel_size = 0, nt;

    build_pe(orig, 10, NULL, 0);
    g_debug = 0;
    /* 1. bit flips (1-4 bits, mostly in the headers), sometimes truncated */
    for (int it = 0; it < 30000; it++, iters++) {
        UINTN len = F_LEN, nflip = 1 + rnd() % 4;
        memcpy(f, orig, F_LEN);
        for (UINTN k = 0; k < nflip; k++) {
            UINTN pos = rnd() % 4 ? rnd() % 0x200 : rnd() % F_LEN;
            f[pos] ^= (UINT8)(1u << (rnd() % 8));
        }
        if (rnd() % 10 == 0)
            len = rnd() % (F_LEN + 1);
        odd += fuzz_one(f, len, &ok);
    }
    /* 2. structured: 1-3 header/section/reloc fields set to edge or random values */
    for (int it = 0; it < 30000; it++, iters++) {
        UINTN nmut = 1 + rnd() % 3;
        memcpy(f, orig, F_LEN);
        for (UINTN k = 0; k < nmut; k++) {
            UINTN fi = rnd() % (sizeof(fields) / sizeof(fields[0]));
            UINT64 v, cur = 0, r = rnd() % 4;
            memcpy(&cur, f + fields[fi].off, fields[fi].w);
            v = r == 0 ? rnd() : r == 1 ? cur + (rnd() % 17) - 8 : r == 2 ? cur ^ (1ULL << (rnd() % 32))
                                                                           : vals[rnd() % (sizeof(vals) / 8)];
            memcpy(f + fields[fi].off, &v, fields[fi].w);
        }
        odd += fuzz_one(f, F_LEN, &ok);
    }
    /* 3. real bootx64.efi: flips in the headers and in the relocation data */
    nt = rd32(g_boot + 0x3c);
    rf = malloc(g_boot_len);
    memcpy(rf, g_boot, g_boot_len);
    {
        const UINT8 *oh = g_boot + nt + 24, *s = oh + rd16(g_boot + nt + 20);
        UINT32 rrva = rd32(oh + 152);
        for (UINT16 i = 0; i < rd16(g_boot + nt + 6); i++, s += 40)
            if (rd32(s + 12) <= rrva && rrva < rd32(s + 12) + rd32(s + 16)) {
                rel_off = rd32(s + 20) + rrva - rd32(s + 12);
                rel_size = rd32(oh + 156);
            }
    }
    CHECK(rel_size > 0);
    for (int it = 0; it < 400; it++, iters++) {
        UINTN pos = it % 2 || !rel_size ? rnd() % 0x400 : rel_off + rnd() % rel_size;
        UINT8 bit = (UINT8)(1u << (rnd() % 8));
        rf[pos] ^= bit;
        odd += fuzz_one(rf, g_boot_len, &ok);
        rf[pos] ^= bit;
    }
    CHECK(!memcmp(rf, g_boot, g_boot_len));
    free(rf);
    free(f);
    free(orig);
    g_debug = 1;
    fprintf(stderr, "fuzz: %lu iterations, %lu loaded, %lu unexpected statuses\n", iters, ok, odd);
    CHECK_EQ(odd, 0);
    CHECK(ok > 100 && ok < iters);
    CHECK_EQ(unit_pool_outstanding(), base_pool);
}

int main(void)
{
    UINTN base_pool;

    setenv("UNIT_QUIET", "1", 1);
    unit_setup_bs();
    g_debug = 1;
    self = image_init_self();
    CHECK(self != NULL);
    base_pool = unit_pool_outstanding();
    g_boot = unit_read_file(unit_path("ISO", "efi/boot/bootx64.efi"), &g_boot_len);
    g_winload = unit_read_file(unit_path("ISO", "efi/LiberNT/Boot/winload.efi"), &g_winload_len);

    test_params();
    test_real_from_buffer();
    test_real_truncated();
    test_file_path();
    test_malformed();
    test_layouts();
    test_start_exit();
    test_fuzz();

    free(g_boot);
    free(g_winload);
    CHECK_EQ(unit_pool_outstanding(), base_pool);
    return unit_report();
}
