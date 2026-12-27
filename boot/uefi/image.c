/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * image.c - UEFI image services: PE32+ loader, LoadImage, StartImage, Exit,
 * UnloadImage, the stub's own LoadedImage and address -> image lookup.
 *
 * Images run on the stub's stack. StartImage saves a jmp_buf per image so
 * that Exit() can unwind nested images (bootmgr -> winload). The PE parser
 * bounds-checks everything against the file and SizeOfImage.
 */
#include "stub.h"

#define IMAGE_MAGIC     0x21474d49u      /* "IMG!" */
#define MAX_WALK        4096             /* list walk limit, in case the list is corrupted */
#define MAX_IMAGE_SIZE  (1ULL << 30)
#define MAX_FILE_SIZE   (1ULL << 30)
#define MAX_EXIT_DATA   (1ULL << 20)
#define MAX_DP_SIZE     (1ULL << 20)
#define MAX_PATH_CHARS  32764            /* one FILEPATH node: 4 + 2 * (32764 + 1) <= 0xFFFF */
#define MAX_LOAD_OPTIONS (1ULL << 20)
#define MAX_SECTIONS    96
#define MAX_SECT_ALIGN  (2ULL << 20)
#define SIZE_SLACK      (16ULL << 20)    /* SizeOfImage beyond the last section */

#define PE_MACHINE_X64     0x8664
#define PE_MAGIC_PE32P     0x20b
#define PE_RELOCS_STRIPPED 0x0001
#define PE_DIR_RELOC       5
#define REL_ABSOLUTE       0
#define REL_DIR64          10
#define SUBSYS_APP         10
#define SUBSYS_BS_DRIVER   11
#define SUBSYS_RT_DRIVER   12

/* Packed copies of the on-disk headers: the file buffer may be unaligned. */
typedef struct {
    UINT16 e_magic;
    UINT8 pad[58];
    UINT32 e_lfanew;
} __attribute__((packed)) dos_hdr_t;

typedef struct {
    UINT32 Signature;
    UINT16 Machine, NumberOfSections;
    UINT32 TimeDateStamp, PointerToSymbolTable, NumberOfSymbols;
    UINT16 SizeOfOptionalHeader, Characteristics;
} __attribute__((packed)) pe_hdr_t;

typedef struct {
    UINT16 Magic;
    UINT8 MajorLinkerVersion, MinorLinkerVersion;
    UINT32 SizeOfCode, SizeOfInitializedData, SizeOfUninitializedData, AddressOfEntryPoint, BaseOfCode;
    UINT64 ImageBase;
    UINT32 SectionAlignment, FileAlignment;
    UINT16 MajorOsVersion, MinorOsVersion, MajorImageVersion, MinorImageVersion;
    UINT16 MajorSubsystemVersion, MinorSubsystemVersion;
    UINT32 Win32VersionValue, SizeOfImage, SizeOfHeaders, CheckSum;
    UINT16 Subsystem, DllCharacteristics;
    UINT64 SizeOfStackReserve, SizeOfStackCommit, SizeOfHeapReserve, SizeOfHeapCommit;
    UINT32 LoaderFlags, NumberOfRvaAndSizes;
    struct { UINT32 rva, size; } __attribute__((packed)) dir[16];
} __attribute__((packed)) opt_hdr_t;

typedef struct {
    char Name[8];
    UINT32 VirtualSize, VirtualAddress, SizeOfRawData, PointerToRawData;
    UINT32 PointerToRelocations, PointerToLinenumbers;
    UINT16 NumberOfRelocations, NumberOfLinenumbers;
    UINT32 Characteristics;
} __attribute__((packed)) sect_hdr_t;

_Static_assert(sizeof(dos_hdr_t) == 64 && sizeof(pe_hdr_t) == 24, "PE header layout");
_Static_assert(sizeof(opt_hdr_t) == 240 && sizeof(sect_hdr_t) == 40, "PE header layout");

typedef struct {
    opt_hdr_t oh;               /* zero-extended optional header */
    UINT64 nt, sect_off;        /* file offsets of "PE\0\0" and the section table */
    UINT32 nsect, ndirs;
    UINT16 chars;
    UINT64 align;               /* effective section alignment, >= EFI_PAGE_SIZE */
} pe_info_t;

typedef struct image {
    UINT32 magic;
    UINT8 self, started, running;
    struct image *next;         /* all images */
    struct image *caller;       /* image that was running when this one was started */
    EFI_HANDLE handle;
    EFI_LOADED_IMAGE_PROTOCOL li;
    EFI_DEVICE_PATH *dp;        /* LoadedImageDevicePath (copy of the whole path) or NULL */
    EFI_DEVICE_PATH *file;      /* li.FilePath copy or NULL */
    UINT64 alloc_base, alloc_pages;
    UINT64 base, size, entry;
    UINT16 subsystem;
    EFI_TPL start_tpl;
    EFI_STATUS exit_status;
    UINTN exit_size;
    CHAR16 *exit_data;
    UINT32 load_options_size;
    void *load_options;
    jmp_buf_t jb;
    char name[64];
} image_t;

typedef EFI_STATUS (EFIAPI *image_entry_t)(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable);

static image_t *g_images;       /* every loaded image, including the stub itself */
static image_t *g_running;      /* top of the StartImage stack */
static image_t g_self;

/* ------------------------------------------------------------ helpers ---- */

UINTN dp_size(const EFI_DEVICE_PATH *dp)
{
    UINTN total = 0;

    if (!dp)
        return 0;
    for (;;) {
        const EFI_DEVICE_PATH *n = (const EFI_DEVICE_PATH *)((const UINT8 *)dp + total);
        UINTN len = dp_len(n);
        if (len < 4 || total + len > MAX_DP_SIZE)
            return 0;
        total += len;
        if (dp_is_end(n))
            return total;
    }
}

static image_t *find_image(EFI_HANDLE h)
{
    UINTN n = 0;

    if (!h)
        return NULL;
    for (image_t *i = g_images; i && i->magic == IMAGE_MAGIC && n < MAX_WALK; i = i->next, n++)
        if (i->handle == h)
            return i;
    return NULL;
}

static const char *img_name(EFI_HANDLE h)
{
    image_t *i = find_image(h);
    return i ? i->name : "?";
}

static void *dup_pool(const void *p, UINTN n)
{
    void *d = NULL;

    if (mm_alloc_pool(EfiBootServicesData, n, &d))
        return NULL;
    memcpy(d, p, n);
    return d;
}

static void free_pool(void *p)
{
    if (p)
        mm_free_pool(p);
}

static void set_mem_name(char *d, UINT64 v)
{
    static const char hex[] = "0123456789abcdef";
    int k = 0, on = 0;

    memcpy(d, "mem@0x", 6);
    d += 6;
    for (int sh = 60; sh >= 0; sh -= 4) {
        UINT8 nib = (v >> sh) & 15;
        if (nib || on || !sh) {
            d[k++] = hex[nib];
            on = 1;
        }
    }
    d[k] = 0;
}

/* ASCII copy of a path; keeps the tail if it is too long. */
static void set_path_name(char *d, UINTN cap, const CHAR16 *p, UINTN n)
{
    UINTN skip = n > cap - 1 ? n - (cap - 1) : 0, k = 0;

    for (UINTN i = skip; i < n; i++)
        d[k++] = p[i] >= 0x20 && p[i] < 0x7F ? (char)p[i] : '?';
    d[k] = 0;
}

/*
 * Concatenates the MEDIA/FILEPATH nodes of dp (a valid path) into out (cap
 * CHAR16s including the NUL) with exactly one '\' between components.
 * Returns the length, or -1 if dp has other nodes or the path is too long.
 */
static INTN merge_path(const EFI_DEVICE_PATH *dp, CHAR16 *out, UINTN cap)
{
    UINTN n = 0, max = MIN(cap - 1, (UINTN)MAX_PATH_CHARS);

    for (; !dp_is_end(dp); dp = dp_next(dp)) {
        const UINT8 *p = (const UINT8 *)dp + 4;
        UINTN chars = (dp_len(dp) - 4) / 2;

        if (dp->Type != DP_MEDIA || dp->SubType != DP_MEDIA_FILEPATH)
            return -1;
        for (UINTN i = 0; i < chars; i++) {
            CHAR16 c = (CHAR16)(p[2 * i] | p[2 * i + 1] << 8);
            if (!c)
                break;
            if (!i && n) {
                if (out[n - 1] == '\\' && c == '\\')
                    continue;
                if (out[n - 1] != '\\' && c != '\\') {
                    if (n >= max)
                        return -1;
                    out[n++] = '\\';
                }
            }
            if (n >= max)
                return -1;
            out[n++] = c;
        }
    }
    out[n] = 0;
    return (INTN)n;
}

/* Single FILEPATH node + end node. */
static EFI_DEVICE_PATH *make_file_dp(const CHAR16 *path, UINTN n)
{
    UINTN nl = 4 + (n + 1) * 2;
    UINT8 *p = bs_alloc(nl + 4);

    if (!p)
        return NULL;
    p[0] = DP_MEDIA;
    p[1] = DP_MEDIA_FILEPATH;
    p[2] = (UINT8)nl;
    p[3] = (UINT8)(nl >> 8);
    memcpy(p + 4, path, (n + 1) * 2);
    p[nl] = DP_END;
    p[nl + 1] = DP_END_ENTIRE;
    p[nl + 2] = 4;
    return (EFI_DEVICE_PATH *)p;
}

/* ---------------------------------------------------------- file load ---- */

static EFI_STATUS read_file(EFI_HANDLE dev, CHAR16 *path, void **out, UINTN *out_size)
{
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *sfs = NULL;
    EFI_FILE_PROTOCOL *root = NULL, *f = NULL;
    UINT64 info_buf[(sizeof(EFI_FILE_INFO) + 512) / 8];
    EFI_FILE_INFO *info = (EFI_FILE_INFO *)info_buf;
    void *big = NULL, *data = NULL;
    UINTN isz = sizeof(info_buf), got = 0;
    UINT64 fsz;
    EFI_STATUS st;

    if (efi_handle_protocol(dev, (EFI_GUID *)&gSfsGuid, (void **)&sfs) || !sfs || !sfs->OpenVolume)
        return EFI_NOT_FOUND;
    st = sfs->OpenVolume(sfs, &root);
    if (st || !root)
        return st == EFI_DEVICE_ERROR ? st : EFI_NOT_FOUND;
    st = root->Open(root, &f, path, EFI_FILE_MODE_READ, 0);
    if (st || !f) {
        DBG("IMG: Open(%pW) -> %s\n", path, st_str(st));
        root->Close(root);
        return st == EFI_DEVICE_ERROR ? st : EFI_NOT_FOUND;
    }
    st = f->GetInfo(f, (EFI_GUID *)&gFileInfoGuid, &isz, info);
    if (st == EFI_BUFFER_TOO_SMALL && isz > sizeof(info_buf) && isz <= MAX_DP_SIZE &&
        !mm_alloc_pool(EfiBootServicesData, isz, &big)) {
        info = big;
        st = f->GetInfo(f, (EFI_GUID *)&gFileInfoGuid, &isz, info);
    }
    if (st || isz < sizeof(EFI_FILE_INFO)) {
        st = st == EFI_DEVICE_ERROR ? st : EFI_LOAD_ERROR;
    } else if (info->Attribute & EFI_FILE_DIRECTORY) {
        st = EFI_LOAD_ERROR;
    } else {
        fsz = info->FileSize;
        if (!fsz || fsz > MAX_FILE_SIZE)
            st = EFI_LOAD_ERROR;
        else if (mm_alloc_pool(EfiBootServicesData, fsz, &data))
            st = EFI_OUT_OF_RESOURCES;
        while (!st && got < fsz) {
            UINTN n = fsz - got;
            st = f->Read(f, &n, (UINT8 *)data + got);
            if (!st && !n)
                st = EFI_LOAD_ERROR;     /* the file is shorter than its FileInfo says */
            got += n;
        }
        if (st && st != EFI_DEVICE_ERROR && st != EFI_OUT_OF_RESOURCES)
            st = EFI_LOAD_ERROR;
    }
    free_pool(big);
    f->Close(f);
    root->Close(root);
    if (st) {
        free_pool(data);
        return st;
    }
    *out = data;
    *out_size = got;
    return EFI_SUCCESS;
}

/* --------------------------------------------------------- PE parsing ---- */

static EFI_STATUS pe_bad(const char *why)
{
    kprintf("image: bad PE image: %s\n", why);
    return EFI_LOAD_ERROR;
}

static EFI_STATUS pe_parse(const UINT8 *f, UINT64 len, pe_info_t *pe)
{
    const opt_hdr_t *oh = &pe->oh;
    dos_hdr_t dos;
    pe_hdr_t ph;
    UINT16 magic;
    UINT64 soh, end, max_end, a;

    memset(pe, 0, sizeof(*pe));
    if (len < sizeof(dos))
        return pe_bad("truncated DOS header");
    memcpy(&dos, f, sizeof(dos));
    if (dos.e_magic != 0x5A4D)
        return pe_bad("no MZ signature");
    pe->nt = dos.e_lfanew;
    if (pe->nt + sizeof(ph) + 2 > len)
        return pe_bad("e_lfanew beyond the file");
    memcpy(&ph, f + pe->nt, sizeof(ph));
    if (ph.Signature != 0x00004550)
        return pe_bad("no PE signature");
    memcpy(&magic, f + pe->nt + sizeof(ph), 2);
    if (ph.Machine != PE_MACHINE_X64 || magic != PE_MAGIC_PE32P) {
        kprintf("image: unsupported PE machine 0x%x / magic 0x%x (need x64 PE32+)\n", ph.Machine, magic);
        return EFI_UNSUPPORTED;
    }
    soh = ph.SizeOfOptionalHeader;
    if (soh < offsetof(opt_hdr_t, dir))
        return pe_bad("optional header too small");
    if (pe->nt + sizeof(ph) + soh > len)
        return pe_bad("optional header beyond the file");
    memcpy(&pe->oh, f + pe->nt + sizeof(ph), MIN(soh, sizeof(pe->oh)));
    if (oh->Subsystem < SUBSYS_APP || oh->Subsystem > SUBSYS_RT_DRIVER) {
        kprintf("image: unsupported PE subsystem %u\n", oh->Subsystem);
        return EFI_UNSUPPORTED;
    }
    pe->ndirs = (UINT32)MIN(MIN(oh->NumberOfRvaAndSizes, 16u), (soh - offsetof(opt_hdr_t, dir)) / 8);
    memset(&pe->oh.dir[pe->ndirs], 0, (16 - pe->ndirs) * sizeof(oh->dir[0]));

    pe->nsect = ph.NumberOfSections;
    pe->chars = ph.Characteristics;
    pe->sect_off = pe->nt + sizeof(ph) + soh;
    end = pe->sect_off + (UINT64)pe->nsect * sizeof(sect_hdr_t);
    if (pe->nsect > MAX_SECTIONS)
        return pe_bad("too many sections");
    if (end > len)
        return pe_bad("section table beyond the file");
    if (end > oh->SizeOfHeaders)
        return pe_bad("section table beyond SizeOfHeaders");
    if (!oh->SizeOfImage || oh->SizeOfImage > MAX_IMAGE_SIZE)
        return pe_bad("bad SizeOfImage");
    if (oh->SizeOfHeaders > len || oh->SizeOfHeaders > oh->SizeOfImage)
        return pe_bad("bad SizeOfHeaders");
    a = oh->SectionAlignment;
    if (!a || (a & (a - 1)) || a > MAX_SECT_ALIGN)
        return pe_bad("bad SectionAlignment");
    pe->align = MAX(a, EFI_PAGE_SIZE);
    if (!oh->AddressOfEntryPoint || oh->AddressOfEntryPoint >= oh->SizeOfImage)
        return pe_bad("entry point outside the image");

    max_end = oh->SizeOfHeaders;
    for (UINT32 i = 0; i < pe->nsect; i++) {
        sect_hdr_t s;
        UINT64 copy, span;

        memcpy(&s, f + pe->sect_off + (UINT64)i * sizeof(s), sizeof(s));
        copy = s.SizeOfRawData ? MIN(s.SizeOfRawData, s.VirtualSize ? s.VirtualSize : s.SizeOfRawData) : 0;
        span = MAX((UINT64)s.VirtualSize, copy);
        if ((UINT64)s.VirtualAddress + span > oh->SizeOfImage)
            return pe_bad("section outside SizeOfImage");
        if (copy && (UINT64)s.PointerToRawData + copy > len)
            return pe_bad("section raw data beyond the file");
        max_end = MAX(max_end, (UINT64)s.VirtualAddress + span);
    }
    if (oh->SizeOfImage > ALIGN_UP(max_end, pe->align) + SIZE_SLACK)
        return pe_bad("SizeOfImage far beyond the last section");
    if ((UINT64)oh->dir[PE_DIR_RELOC].rva + oh->dir[PE_DIR_RELOC].size > oh->SizeOfImage)
        return pe_bad("relocation directory outside the image");
    return EFI_SUCCESS;
}

/* Validates the base relocations and, if delta != 0, applies them. */
static EFI_STATUS pe_relocate(UINT8 *b, const pe_info_t *pe, UINT64 delta)
{
    UINT64 rva = pe->oh.dir[PE_DIR_RELOC].rva, sz = pe->oh.dir[PE_DIR_RELOC].size, off = 0;
    UINT64 limit = pe->oh.SizeOfImage;

    if (delta && (pe->chars & PE_RELOCS_STRIPPED))
        return pe_bad("relocations stripped, cannot load at another address");
    while (sz - off >= 8) {
        UINT32 page, bsize;

        memcpy(&page, b + rva + off, 4);
        memcpy(&bsize, b + rva + off + 4, 4);
        if (bsize < 8 || bsize > sz - off)
            return pe_bad("bad relocation block size");
        for (UINT64 i = 8; i + 2 <= bsize; i += 2) {
            UINT16 e;
            UINT64 t, v;

            memcpy(&e, b + rva + off + i, 2);
            t = (UINT64)page + (e & 0xFFF);
            switch (e >> 12) {
            case REL_ABSOLUTE:
                break;
            case REL_DIR64:
                if (t + 8 > limit)
                    return pe_bad("relocation target outside the image");
                if (delta) {
                    memcpy(&v, b + t, 8);
                    v += delta;
                    memcpy(b + t, &v, 8);
                }
                break;
            default:
                return pe_bad("unsupported relocation type");
            }
        }
        off += bsize;
    }
    return EFI_SUCCESS;
}

/* Allocates, copies and relocates the image described by pe. */
static EFI_STATUS pe_map(image_t *img, const UINT8 *f, const pe_info_t *pe)
{
    const opt_hdr_t *oh = &pe->oh;
    UINT32 code = oh->Subsystem == SUBSYS_APP ? EfiLoaderCode :
                  oh->Subsystem == SUBSYS_BS_DRIVER ? EfiBootServicesCode : EfiRuntimeServicesCode;
    UINT64 pages = ALIGN_UP(oh->SizeOfImage, EFI_PAGE_SIZE) / EFI_PAGE_SIZE;
    EFI_PHYSICAL_ADDRESS base = oh->ImageBase;
    EFI_STATUS st;
    UINT8 *b;

    if (base && !(base & (pe->align - 1)) && base + pages * EFI_PAGE_SIZE > base &&
        !mm_alloc_pages(AllocateAddress, code, pages, &base)) {
        img->alloc_pages = pages;
    } else {
        UINT64 extra = pe->align / EFI_PAGE_SIZE - 1;
        base = 0;
        if (mm_alloc_pages(AllocateAnyPages, code, pages + extra, &base))
            return EFI_OUT_OF_RESOURCES;
        img->alloc_pages = pages + extra;
    }
    img->alloc_base = base;
    base = ALIGN_UP(base, pe->align);
    b = (UINT8 *)(UINTN)base;

    memset(b, 0, pages * EFI_PAGE_SIZE);
    memcpy(b, f, oh->SizeOfHeaders);
    for (UINT32 i = 0; i < pe->nsect; i++) {
        sect_hdr_t s;
        UINT64 copy;

        memcpy(&s, f + pe->sect_off + (UINT64)i * sizeof(s), sizeof(s));
        copy = s.SizeOfRawData ? MIN(s.SizeOfRawData, s.VirtualSize ? s.VirtualSize : s.SizeOfRawData) : 0;
        if (copy)
            memcpy(b + s.VirtualAddress, f + s.PointerToRawData, copy);
    }
    st = pe_relocate(b, pe, base - oh->ImageBase);
    if (st) {
        mm_free_pages(img->alloc_base, img->alloc_pages);
        img->alloc_pages = 0;
        return st;
    }
    /* Like EDK2, record the actual load address in the in-memory header. */
    memcpy(b + pe->nt + sizeof(pe_hdr_t) + offsetof(opt_hdr_t, ImageBase), &base, 8);

    img->base = base;
    img->size = oh->SizeOfImage;
    img->entry = base + oh->AddressOfEntryPoint;
    img->subsystem = oh->Subsystem;
    img->li.ImageBase = (void *)(UINTN)base;
    img->li.ImageSize = oh->SizeOfImage;
    img->li.ImageCodeType = code;
    img->li.ImageDataType = code + 1;
    return EFI_SUCCESS;
}

/* ----------------------------------------------------- image records ---- */

/* Frees an image record and everything it owns (also partially built ones). */
static void free_image(image_t *img)
{
    image_t **pp = &g_images;
    UINTN n = 0;

    close_protocols_for_agent(img->handle);
    if (img->handle) {
        efi_uninstall_protocol(img->handle, (EFI_GUID *)&gLoadedImageGuid, &img->li);
        efi_uninstall_protocol(img->handle, (EFI_GUID *)&gLoadedImageDpGuid, img->dp);
    }
    if (img->alloc_pages)
        mm_free_pages(img->alloc_base, img->alloc_pages);
    free_pool(img->dp);
    free_pool(img->file);
    free_pool(img->exit_data);
    free_pool(img->load_options);
    while (*pp && *pp != img && n++ < MAX_WALK)
        pp = &(*pp)->next;
    if (*pp == img)
        *pp = img->next;
    img->magic = 0;
    mm_free_pool(img);
}

static EFI_STATUS load_image(EFI_HANDLE parent, EFI_DEVICE_PATH *dp, void *src, UINTN size, EFI_HANDLE *ih)
{
    EFI_DEVICE_PATH *rem = dp;
    EFI_HANDLE dev = NULL, h = NULL;
    CHAR16 *path = NULL;
    INTN plen = -1;
    void *file = NULL;
    image_t *img = NULL;
    pe_info_t pe;
    EFI_STATUS st;

    if (!ih || !find_image(parent))
        return EFI_INVALID_PARAMETER;
    if (!dp && !src)
        return EFI_NOT_FOUND;
    if (dp && !dp_size(dp))
        return EFI_INVALID_PARAMETER;
    if (src && !size)
        return EFI_LOAD_ERROR;

    if (dp) {
        EFI_DEVICE_PATH *r = dp;
        UINTN cap;
        if (!efi_locate_device_path((EFI_GUID *)&gSfsGuid, &r, &dev) && dev)
            rem = r;
        else
            dev = NULL;
        cap = dp_size(rem) / 2 + 1;
        if (mm_alloc_pool(EfiBootServicesData, cap * sizeof(CHAR16), (void **)&path))
            return EFI_OUT_OF_RESOURCES;
        plen = merge_path(rem, path, cap);
    }
    if (!src) {
        if (!dev || plen <= 0) {
            st = EFI_NOT_FOUND;
            goto out;
        }
        st = read_file(dev, path, &file, &size);
        if (st)
            goto out;
        src = file;
    }

    st = EFI_OUT_OF_RESOURCES;
    img = bs_alloc(sizeof(*img));
    if (!img)
        goto out;
    if (plen > 0)
        set_path_name(img->name, sizeof(img->name), path, (UINTN)plen);
    else
        set_mem_name(img->name, (UINTN)src);

    st = pe_parse(src, size, &pe);
    if (!st)
        st = pe_map(img, src, &pe);
    if (st) {
        kprintf("image: %s: load failed: %s\n", img->name, st_str(st));
        goto out;
    }

    st = EFI_OUT_OF_RESOURCES;
    if (dp) {
        img->dp = dup_pool(dp, dp_size(dp));
        img->file = plen > 0 ? make_file_dp(path, (UINTN)plen) : dup_pool(rem, dp_size(rem));
        if (!img->dp || !img->file)
            goto out;
    }
    img->li.Revision = 0x1000;
    img->li.ParentHandle = parent;
    img->li.SystemTable = &g_st;
    img->li.DeviceHandle = dev;
    img->li.FilePath = img->file;

    st = efi_install_protocol(&h, (EFI_GUID *)&gLoadedImageGuid, 0, &img->li);
    if (st)
        goto out;
    img->handle = h;
    st = efi_install_protocol(&h, (EFI_GUID *)&gLoadedImageDpGuid, 0, img->dp);
    if (st) {
        efi_uninstall_protocol(h, (EFI_GUID *)&gLoadedImageGuid, &img->li);
        img->handle = NULL;
        goto out;
    }
    img->magic = IMAGE_MAGIC;
    img->next = g_images;
    g_images = img;
    *ih = h;
    BOOT_INFO("image: %s base 0x%lx size 0x%lx entry 0x%lx\n", img->name, img->base, img->size, img->entry);
out:
    if (st && img)
        free_image(img);
    free_pool(path);
    free_pool(file);
    return st;
}

/* ------------------------------------------------------ boot services ---- */

EFI_STATUS EFIAPI efi_load_image(BOOLEAN policy, EFI_HANDLE parent, EFI_DEVICE_PATH *dp, void *src, UINTN size,
                                 EFI_HANDLE *ih)
{
    EFI_STATUS st = load_image(parent, dp, src, size, ih);

    DBG("IMG: LoadImage(%u, parent %s, dp %p, src %p, 0x%lx) -> %p %s\n", policy, img_name(parent), dp, src,
        size, !st ? *ih : NULL, st_str(st));
    return st;
}

EFI_STATUS image_set_load_options(EFI_HANDLE ih, const void *data, UINTN size)
{
    image_t *img = find_image(ih);
    void *copy = NULL;

    if (!img || img->self || img->started)
        return EFI_INVALID_PARAMETER;
    if (!size) {
        free_pool(img->load_options);
        img->load_options = NULL;
        img->load_options_size = 0;
        img->li.LoadOptions = NULL;
        img->li.LoadOptionsSize = 0;
        return EFI_SUCCESS;
    }
    if (!data || size > MAX_LOAD_OPTIONS || size > 0xFFFFFFFFULL)
        return EFI_INVALID_PARAMETER;
    copy = dup_pool(data, size);
    if (!copy)
        return EFI_OUT_OF_RESOURCES;
    free_pool(img->load_options);
    img->load_options = copy;
    img->load_options_size = (UINT32)size;
    img->li.LoadOptions = copy;
    img->li.LoadOptionsSize = img->load_options_size;
    return EFI_SUCCESS;
}

EFI_STATUS EFIAPI efi_start_image(EFI_HANDLE ih, UINTN *exit_size, CHAR16 **exit_data)
{
    image_t *volatile img = find_image(ih);
    volatile int sync;
    EFI_STATUS st;

    if (!img || img->self || img->started) {
        DBG("IMG: StartImage(%p) -> %s\n", ih, st_str(EFI_INVALID_PARAMETER));
        return EFI_INVALID_PARAMETER;
    }
    DBG("IMG: StartImage(%s) entry 0x%lx\n", img->name, img->entry);
    img->started = 1;
    img->running = 1;
    img->caller = g_running;
    img->start_tpl = g_tpl;
    g_running = img;
    sync = uart_set_sync(1);    /* the image may never come back */
    if (!stub_setjmp(&img->jb)) {
        st = ((image_entry_t)(UINTN)img->entry)(img->handle, &g_st);
        img->exit_status = st;
    }
    /* Normal return, or Exit() longjmp'ed here with exit_status/exit_data set. */
    if (g_bs_active)
        uart_set_sync(sync);
    g_running = img->caller;
    img->caller = NULL;
    img->running = 0;
    if (g_tpl != img->start_tpl) {
        DBG("IMG: %s left TPL %lu, restoring %lu\n", img->name, g_tpl, img->start_tpl);
        if (g_tpl > img->start_tpl && g_bs.RestoreTPL)
            g_bs.RestoreTPL(img->start_tpl);
        else
            g_tpl = img->start_tpl;
    }
    st = img->exit_status;
    if (exit_size && exit_data) {
        *exit_size = img->exit_size;
        *exit_data = img->exit_data;
    } else {
        free_pool(img->exit_data);
        if (exit_size)
            *exit_size = 0;
        if (exit_data)
            *exit_data = NULL;
    }
    img->exit_data = NULL;
    img->exit_size = 0;
    DBG("IMG: StartImage(%s) -> %s\n", img->name, st_str(st));
    /* As EDK2: applications, and images that failed, are unloaded. */
    if (img->subsystem == SUBSYS_APP || EFI_ERROR(st))
        free_image(img);
    return st;
}

EFI_STATUS EFIAPI efi_exit(EFI_HANDLE ih, EFI_STATUS st, UINTN size, CHAR16 *data)
{
    image_t *img = find_image(ih);

    DBG("IMG: Exit(%s, %s, %lu bytes of exit data)\n", img ? img->name : "?", st_str(st), size);
    if (!img || img->self)
        return EFI_INVALID_PARAMETER;
    if (!img->started) {
        free_image(img);
        return EFI_SUCCESS;
    }
    if (img != g_running)
        return EFI_INVALID_PARAMETER;
    img->exit_status = st;
    free_pool(img->exit_data);
    img->exit_data = NULL;
    img->exit_size = 0;
    if (data && size) {
        /* The caller of StartImage owns a copy, like EDK2. */
        size = MIN(size, (UINTN)MAX_EXIT_DATA);
        img->exit_data = dup_pool(data, size);
        img->exit_size = img->exit_data ? size : 0;
    }
    stub_longjmp(&img->jb, 1);
}

EFI_STATUS EFIAPI efi_unload_image(EFI_HANDLE ih)
{
    image_t *img = find_image(ih);
    EFI_STATUS st = EFI_SUCCESS;

    if (!img)
        st = EFI_INVALID_PARAMETER;
    else if (img->self)
        st = EFI_UNSUPPORTED;
    else if (img->running)
        st = EFI_ACCESS_DENIED;
    else if (img->started)
        st = img->li.Unload ? img->li.Unload(ih) : EFI_UNSUPPORTED;
    DBG("IMG: UnloadImage(%s) -> %s\n", img ? img->name : "?", st_str(st));
    if (!st)
        free_image(img);
    return st;
}

/* ------------------------------------------------------- stub support ---- */

EFI_HANDLE image_init_self(void)
{
    image_t *img = &g_self;
    EFI_HANDLE h = NULL;
    UINT64 base = IMAGE_START, end = (UINT64)(UINTN)__bss_end;

    if (img->magic == IMAGE_MAGIC)
        return img->handle;
    memcpy(img->name, "stub", 5);
    img->self = img->started = img->running = 1;
    img->base = base;
    img->size = end > base ? end - base : 0;
    img->entry = (UINT64)(UINTN)entry64;
    img->li.Revision = 0x1000;
    img->li.SystemTable = &g_st;
    img->li.ImageBase = (void *)(UINTN)base;
    img->li.ImageSize = img->size;
    img->li.ImageCodeType = EfiRuntimeServicesCode;
    img->li.ImageDataType = EfiRuntimeServicesData;
    if (efi_install_protocol(&h, (EFI_GUID *)&gLoadedImageGuid, 0, &img->li)) {
        kputs("image: cannot install the stub's LoadedImage protocol\n");
        return NULL;
    }
    img->handle = h;
    img->magic = IMAGE_MAGIC;
    img->next = g_images;
    g_images = img;
    g_running = img;
    DBG("IMG: stub image %p base 0x%lx size 0x%lx\n", h, img->base, img->size);
    return h;
}

const char *image_name_for(UINT64 addr, UINT64 *off)
{
    UINTN n = 0;

    for (image_t *i = g_images; i && i->magic == IMAGE_MAGIC && n < MAX_WALK; i = i->next, n++) {
        if (addr - i->base < i->size) {
            if (off)
                *off = addr - i->base;
            return i->name;
        }
    }
    if ((UINT64)(UINTN)__bss_end > IMAGE_START && addr - IMAGE_START < (UINT64)(UINTN)__bss_end - IMAGE_START) {
        if (off)
            *off = addr - IMAGE_START;
        return "stub";
    }
    return NULL;
}
