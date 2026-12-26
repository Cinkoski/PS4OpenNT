/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * fs.c - the initramfs (one or more concatenated newc cpio archives) as a
 * writable-in-memory UEFI SimpleFileSystem volume.
 *
 * LiberNT's bootmgr/winload read every file (BCD, winload.efi, \boot.wim)
 * through SimpleFileSystem on the boot volume (LoadedImage->DeviceHandle, or
 * the parent image's for buffer-loaded images) and never touch raw blocks
 * when osdevice is ramdisk=[boot]\path. So the volume handle carries only
 * SimpleFileSystem + DevicePath (HW/Vendor GUID_PS4_CPIO + End); no BlockIo,
 * which would make LiberNT's own MBR/GPT/FAT code parse the cpio as a disk.
 *
 * Zero-copy: names, file data and symlink targets point into the cpio
 * buffer, which must stay reserved while boot services run (boot.wim is
 * ~200 MB). xz data where an archive would start (the whole rest of the
 * initramfs) is decompressed by unxz.c and parsed from that buffer.
 * Semantics follow Linux init/initramfs.c: archives end with
 * TRAILER!!!, zero padding between archives is skipped, later entries
 * override earlier ones, hardlinks (nlink > 1, same ino/dev) share the data
 * of the member that carries it, hardlink state is reset per archive.
 * Lookups are ASCII case-insensitive (like FAT) and accept '\' and '/'.
 */
#include "stub.h"

#define CPIO_HDR     110
#define NAME_MAX_LEN 4096
#define LINK_MAX_LEN 4096
#define LINK_NEST    8       /* symlink nesting depth */
#define LINK_TOTAL   40      /* symlinks followed per lookup (Linux MAXSYMLINKS) */
#define ALIGN4(x)    (((x) + 3) & ~(UINT64)3)
#define FILE_REV     0x00010000ULL
#define FH_MAGIC     0x48465343u   /* "CSFH" */
#define INFO_HDR     ((UINTN)offsetof(EFI_FILE_INFO, FileName))
#define FSINFO_HDR   ((UINTN)offsetof(EFI_FILE_SYSTEM_INFO, VolumeLabel))

enum { N_DIR = 1, N_REG, N_LNK };

typedef struct node node_t;
struct node {
    node_t *parent, *child, *last, *next;
    const UINT8 *name;      /* last path component, not NUL-terminated */
    const char *path;       /* full cpio name of the defining entry (for messages) */
    const UINT8 *data;      /* file data / symlink target */
    UINT8 *owned_data;      /* copied-on-write file data */
    UINT64 size;
    UINT64 capacity;
    UINT64 seq;             /* entry number, orders hardlink members */
    UINT32 name_len, mtime;
    UINT32 ino, dmaj, dmin, link_arch;  /* link_arch != 0: hardlink member of that archive */
    UINT32 open_count;
    UINT8 type, read_only;
};

#define CHUNK_NODES 128
typedef struct chunk {
    struct chunk *next;
    UINT32 used;
    node_t n[CHUNK_NODES];
} chunk_t;

typedef struct pathbuf {
    struct pathbuf *next;
    char s[];
} pathbuf_t;

typedef struct {
    EFI_FILE_PROTOCOL p;    /* must be first */
    UINT32 magic;
    UINT32 dots;            /* directory read: 0 ".", 1 "..", 2 children */
    node_t *node;           /* resolved: directory or regular file */
    const node_t *named;    /* node whose name GetInfo reports (symlink or node) */
    node_t *cursor;         /* directory read: next child */
    UINT64 pos;
    UINT64 mode;
} fh_t;

typedef struct { int left; } wctx_t;

EFI_HANDLE g_vol_handle;
EFI_DEVICE_PATH *g_vol_dp;

static struct __attribute__((packed)) {
    EFI_DEVICE_PATH vendor;
    EFI_GUID guid;
    EFI_DEVICE_PATH end;
} g_dp = {
    { DP_HARDWARE, DP_HW_VENDOR, { 20, 0 } },
    GUID_PS4_CPIO,
    { DP_END, DP_END_ENTIRE, { 4, 0 } },
};
_Static_assert(sizeof(g_dp) == 24, "volume device path");

static const char g_label[] = "INITRAMFS";
static node_t g_root = { .type = N_DIR, .path = "" };
static chunk_t *g_chunks;
static pathbuf_t *g_paths;
static UINT64 g_seq, g_vol_size;

static EFI_STATUS EFIAPI sfs_open_volume(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This, EFI_FILE_PROTOCOL **Root);
static EFI_STATUS lookup16(fh_t *f, const CHAR16 *p, node_t **out, const node_t **named);
static EFI_SIMPLE_FILE_SYSTEM_PROTOCOL g_sfs = { 0x00010000ULL, sfs_open_volume };

/* ---------------------------------------------------------------- helpers */

static int issep(UINT32 c) { return c == '/' || c == '\\'; }
static UINT32 fold(UINT32 c) { return c < 0x80 ? (UINT32)tolower_a((int)c) : c; }

/* UTF-8 name -> UTF-16 code units; invalid sequences map bytes 1:1 (Latin-1). */
typedef struct { const UINT8 *s; UINT64 n, i; UINT32 low; } u8it_t;

static int u8_next(u8it_t *it)
{
    UINT32 c, cp, need, k;
    if (it->low) { c = it->low; it->low = 0; return (int)c; }
    if (it->i >= it->n) return -1;
    c = it->s[it->i];
    if (c < 0x80) { it->i++; return (int)c; }
    if (c >= 0xC2 && c <= 0xDF) need = 1, cp = c & 0x1F;
    else if (c >= 0xE0 && c <= 0xEF) need = 2, cp = c & 0x0F;
    else if (c >= 0xF0 && c <= 0xF4) need = 3, cp = c & 0x07;
    else goto latin1;
    if (need >= it->n - it->i) goto latin1;
    for (k = 1; k <= need; k++) {
        UINT32 b = it->s[it->i + k];
        if ((b & 0xC0) != 0x80) goto latin1;
        cp = cp << 6 | (b & 0x3F);
    }
    if ((need == 2 && cp < 0x800) || (need == 3 && cp < 0x10000) || cp > 0x10FFFF ||
        (cp >= 0xD800 && cp <= 0xDFFF))
        goto latin1;
    it->i += need + 1;
    if (cp >= 0x10000) {
        cp -= 0x10000;
        it->low = 0xDC00 | (cp & 0x3FF);
        return (int)(0xD800 | (cp >> 10));
    }
    return (int)cp;
latin1:
    it->i++;
    return (int)c;
}

static UINTN u16_units(const UINT8 *s, UINT64 n)
{
    u8it_t it = { s, n, 0, 0 };
    UINTN k = 0;
    while (u8_next(&it) >= 0) k++;
    return k;
}

static void put16(UINT8 *d, UINT32 v) { d[0] = (UINT8)v; d[1] = (UINT8)(v >> 8); }

static void put_name(UINT8 *d, const UINT8 *s, UINT64 n)
{
    u8it_t it = { s, n, 0, 0 };
    int u;
    while ((u = u8_next(&it)) >= 0) { put16(d, (UINT32)u); d += 2; }
    put16(d, 0);
}

static int name_eq8(const node_t *n, const UINT8 *s, UINT64 len)
{
    if (n->name_len != len) return 0;
    for (UINT64 i = 0; i < len; i++)
        if (fold(n->name[i]) != fold(s[i])) return 0;
    return 1;
}

static int name_eq16(const node_t *n, const CHAR16 *s, UINTN len)
{
    u8it_t it = { n->name, n->name_len, 0, 0 };
    for (UINTN k = 0; k < len; k++) {
        int u = u8_next(&it);
        if (u < 0 || fold((UINT32)u) != fold(s[k])) return 0;
    }
    return u8_next(&it) < 0;
}

static node_t *find8(node_t *dir, const UINT8 *s, UINT64 len)
{
    for (node_t *c = dir->child; c; c = c->next)
        if (name_eq8(c, s, len)) return c;
    return NULL;
}

static node_t *find16(node_t *dir, const CHAR16 *s, UINTN len)
{
    for (node_t *c = dir->child; c; c = c->next)
        if (name_eq16(c, s, len)) return c;
    return NULL;
}

static node_t *up(node_t *n) { return n->parent ? n->parent : &g_root; }

static node_t *walk8(node_t *cur, const UINT8 *p, UINT64 n, wctx_t *c, int depth);

static node_t *follow(node_t *n, wctx_t *c, int depth)
{
    while (n && n->type == N_LNK) {
        if (depth >= LINK_NEST || c->left <= 0 || !n->size) return NULL;
        c->left--;
        n = walk8(up(n), n->data, n->size, c, depth + 1);
    }
    return n;
}

static node_t *resolve(node_t *n)
{
    wctx_t c = { LINK_TOTAL };
    return follow(n, &c, 0);
}

/* Resolves a byte path (absolute if it starts with a separator). */
static node_t *walk8(node_t *cur, const UINT8 *p, UINT64 n, wctx_t *c, int depth)
{
    UINT64 i = 0, s, len;
    if (n && issep(p[0])) cur = &g_root;
    for (;;) {
        while (i < n && issep(p[i])) i++;
        if (i >= n) break;
        for (s = i; i < n && !issep(p[i]); i++) {}
        len = i - s;
        if (cur->type != N_DIR) return NULL;
        if (len == 1 && p[s] == '.') continue;
        if (len == 2 && p[s] == '.' && p[s + 1] == '.') { cur = up(cur); continue; }
        if (!(cur = follow(find8(cur, p + s, len), c, depth))) return NULL;
    }
    if (n && issep(p[n - 1]) && cur->type != N_DIR) return NULL;
    return cur;
}

/* ------------------------------------------------------------------ tree */

static void fs_reset(void)
{
    for (chunk_t *c = g_chunks; c; c = c->next)
        for (UINT32 i = 0; i < c->used; i++)
            if (c->n[i].owned_data)
                efi_free_pool(c->n[i].owned_data);
    while (g_chunks) {
        chunk_t *c = g_chunks;
        g_chunks = c->next;
        efi_free_pool(c);
    }
    while (g_paths) {
        pathbuf_t *p = g_paths;
        g_paths = p->next;
        efi_free_pool(p);
    }
    g_root.child = g_root.last = NULL;
    g_root.mtime = 0;
    g_seq = g_vol_size = 0;
}

static node_t *node_new(node_t *parent, const UINT8 *name, UINT32 len)
{
    node_t *n;
    if (!g_chunks || g_chunks->used == CHUNK_NODES) {
        chunk_t *c = bs_alloc(sizeof *c);
        if (!c) return NULL;
        c->next = g_chunks;
        g_chunks = c;
    }
    n = &g_chunks->n[g_chunks->used++];
    memset(n, 0, sizeof *n);
    n->parent = parent;
    n->name = name;
    n->name_len = len;
    if (parent->last) parent->last->next = n; else parent->child = n;
    parent->last = n;
    return n;
}

/* Is there another component (other than ".") after offset i? */
static int more_components(const UINT8 *p, UINT32 n, UINT32 i)
{
    for (;;) {
        UINT32 s;
        while (i < n && issep(p[i])) i++;
        if (i >= n) return 0;
        for (s = i; i < n && !issep(p[i]); i++) {}
        if (!(i - s == 1 && p[s] == '.')) return 1;
    }
}

enum { INS_OK, INS_SKIP, INS_NOMEM };

/* Creates or reuses the node for path p (implicit parent dirs). */
static int tree_insert(const UINT8 *p, UINT32 n, UINT8 type, node_t **out)
{
    node_t *cur = &g_root, *ch;
    UINT32 i = 0, s, len;
    *out = NULL;
    for (;;) {
        while (i < n && issep(p[i])) i++;
        if (i >= n) break;
        for (s = i; i < n && !issep(p[i]); i++) {}
        len = i - s;
        if (len == 1 && p[s] == '.') continue;
        if (len == 2 && p[s] == '.' && p[s + 1] == '.') { cur = up(cur); continue; }
        ch = find8(cur, p + s, len);
        if (more_components(p, n, i)) {
            if (!ch) {
                if (!(ch = node_new(cur, p + s, len))) return INS_NOMEM;
                ch->type = N_DIR;
                ch->path = (const char *)p;
            } else if (!(ch = resolve(ch)) || ch->type != N_DIR) {
                return INS_SKIP;            /* a component is a file */
            }
            cur = ch;
            continue;
        }
        if (!ch) {
            if (!(ch = node_new(cur, p + s, len))) return INS_NOMEM;
        } else if (type != N_DIR && ch->type == N_DIR && ch->child) {
            return INS_SKIP;                /* file over a non-empty directory */
        } else {
            ch->name = p + s;               /* latest spelling wins */
        }
        *out = ch;
        return INS_OK;
    }
    if (type != N_DIR) return INS_SKIP;     /* "." / ".." as a file */
    *out = cur;
    return INS_OK;
}

static int link_cmp(const node_t *a, const node_t *b)
{
    if (a->ino != b->ino) return a->ino < b->ino ? -1 : 1;
    if (a->dmaj != b->dmaj) return a->dmaj < b->dmaj ? -1 : 1;
    if (a->dmin != b->dmin) return a->dmin < b->dmin ? -1 : 1;
    return 0;
}

/* End of archive arch: every hardlink group gets the data of its last
 * member that carries data (GNU cpio stores it with the last link). */
static int resolve_links(UINT32 arch)
{
    UINTN cnt = 0, k = 0, i, j, gap;
    node_t **v;
    chunk_t *c;
    for (c = g_chunks; c; c = c->next)
        for (i = 0; i < c->used; i++)
            cnt += c->n[i].link_arch == arch;
    if (!cnt) return 1;
    if (cnt > 1) {
        if (!(v = bs_alloc(cnt * sizeof *v))) return 0;
        for (c = g_chunks; c; c = c->next)
            for (i = 0; i < c->used; i++)
                if (c->n[i].link_arch == arch) v[k++] = &c->n[i];
        for (gap = cnt / 2; gap; gap /= 2)          /* shell sort by (key, seq) */
            for (i = gap; i < cnt; i++) {
                node_t *t = v[i];
                for (j = i; j >= gap; j -= gap) {
                    int r = link_cmp(v[j - gap], t);
                    if (r < 0 || (r == 0 && v[j - gap]->seq < t->seq)) break;
                    v[j] = v[j - gap];
                }
                v[j] = t;
            }
        for (i = 0; i < cnt; i = j) {
            node_t *donor = NULL;
            for (j = i; j < cnt && !link_cmp(v[i], v[j]); j++)
                if (v[j]->size) donor = v[j];
            if (donor)
                for (k = i; k < j; k++) { v[k]->data = donor->data; v[k]->size = donor->size; }
        }
        efi_free_pool(v);
    }
    for (c = g_chunks; c; c = c->next)
        for (i = 0; i < c->used; i++)
            if (c->n[i].link_arch == arch) c->n[i].link_arch = 0;
    return 1;
}

/* ---------------------------------------------------------------- parser */

static int hex8(const UINT8 *p, UINT32 *v)
{
    UINT32 r = 0;
    for (int i = 0; i < 8; i++) {
        UINT32 c = p[i], d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') d = (c | 0x20) - 'a' + 10;
        else return 0;
        r = r << 4 | d;
    }
    *v = r;
    return 1;
}

static int is_newc(const UINT8 *p, UINT64 n)
{
    return n >= 6 && !memcmp(p, "07070", 5) && (p[5] == '1' || p[5] == '2');
}

static const char *compressed(const UINT8 *p, UINT64 n)
{
    if (n >= 2 && p[0] == 0x1F && (p[1] == 0x8B || p[1] == 0x9E)) return "gzip";
    if (n >= 6 && !memcmp(p, "\xFD" "7zXZ\0", 6)) return "xz";
    if (n >= 4 && !memcmp(p, "\x28\xB5\x2F\xFD", 4)) return "zstd";
    if (n >= 4 && p[0] == 'B' && p[1] == 'Z' && p[2] == 'h' && p[3] >= '1' && p[3] <= '9') return "bzip2";
    if (n >= 3 && p[0] == 0x5D && p[1] == 0 && p[2] == 0) return "lzma";
    if (n >= 4 && !memcmp(p, "\x02\x21\x4C\x18", 4)) return "lz4";
    if (n >= 4 && !memcmp(p, "\x89LZO", 4)) return "lzo";
    return NULL;
}

enum { E_OK, E_TRAILER, E_BAD, E_NOMEM };

static int parse_entry(const UINT8 *b, UINT64 size, UINT64 *poff, UINT32 arch, const char **why)
{
    UINT64 off = *poff, noff, doff;
    UINT32 f[13], ino, mode, nlink, mtime, fsize, nsize, nlen;
    const UINT8 *h = b + off, *name;
    UINT8 type;
    node_t *nd;
    int r;

    if (size - off < CPIO_HDR) { *why = "truncated header"; return E_BAD; }
    if (!is_newc(h, CPIO_HDR)) { *why = "bad magic"; return E_BAD; }
    for (int k = 0; k < 13; k++)
        if (!hex8(h + 6 + 8 * k, &f[k])) { *why = "bad header field"; return E_BAD; }
    ino = f[0], mode = f[1], nlink = f[4], mtime = f[5], fsize = f[6], nsize = f[11];
    if (!nsize || nsize > NAME_MAX_LEN) { *why = "bad name size"; return E_BAD; }
    noff = off + CPIO_HDR;
    if (nsize > size - noff) { *why = "truncated name"; return E_BAD; }
    name = b + noff;
    if (name[nsize - 1]) { *why = "name not terminated"; return E_BAD; }
    doff = ALIGN4(noff + nsize);
    if (fsize && (doff > size || fsize > size - doff)) { *why = "truncated data"; return E_BAD; }
    *poff = ALIGN4(doff + fsize);
    for (nlen = 0; name[nlen]; nlen++) {}
    if (nlen == 10 && !memcmp(name, "TRAILER!!!", 10)) return E_TRAILER;

    switch (mode & 0170000) {
    case 0040000: type = N_DIR; break;
    case 0100000: type = N_REG; break;
    case 0120000: type = N_LNK; break;
    default:
        DBG("fs: skipping special file %s (mode 0x%x)\n", (const char *)name, mode);
        return E_OK;
    }
    if (type == N_LNK && (!fsize || fsize > LINK_MAX_LEN)) {
        DBG("fs: skipping symlink %s (target length %u)\n", (const char *)name, fsize);
        return E_OK;
    }
    r = tree_insert(name, nlen, type, &nd);
    if (r == INS_NOMEM) return E_NOMEM;
    if (r == INS_SKIP) {
        DBG("fs: skipping %s (conflicts with an earlier entry)\n", (const char *)name);
        return E_OK;
    }
    nd->type = type;
    nd->path = (const char *)name;
    nd->mtime = mtime;
    nd->seq = ++g_seq;
    nd->data = type == N_DIR ? NULL : b + doff;
    nd->size = type == N_DIR ? 0 : fsize;
    nd->link_arch = 0;
    if (type == N_REG && nlink > 1) {
        nd->ino = ino, nd->dmaj = f[7], nd->dmin = f[8];
        nd->link_arch = arch;
    }
    return E_OK;
}

EFI_STATUS fs_init(const UINT8 *cpio, UINT64 size)
{
    UINT64 off = 0, files = 0, dirs = 0, links = 0, bytes = 0;
    UINT32 arch = 0;
    int in = 0, r;
    const char *why = NULL, *z;
    EFI_STATUS st;
    chunk_t *c;

    fs_reset();
    g_vol_dp = &g_dp.vendor;
    if (!cpio || !size) {
        kprintf("fs: no initramfs\n");
        return EFI_NOT_FOUND;
    }
    for (;;) {
        if (!in) {
            while (off < size && !cpio[off]) off++;     /* padding between archives */
            if (off >= size) break;
            if ((z = compressed(cpio + off, size - off))) {
                UINT8 *x;
                UINT64 xn;
                if (!memcmp(z, "xz", 3)) {
                    /* the rest of the initramfs is xz data: continue in the decompressed cpio */
                    if ((st = unxz(cpio + off, size - off, &x, &xn)))
                        goto fail;
                    cpio = x, size = xn, off = 0;
                    continue;
                }
                kprintf("fs: initramfs is compressed - use an uncompressed or xz-compressed newc cpio "
                        "(%s data at offset %lu)\n", z, off);
                st = EFI_UNSUPPORTED;
                goto fail;
            }
            if ((off & 3) || !is_newc(cpio + off, size - off)) {
                if (size - off >= 6 && !memcmp(cpio + off, "070707", 6))
                    kprintf("fs: initramfs uses the old cpio format - use cpio -H newc\n");
                if (!arch) {
                    kprintf("fs: no newc cpio archive in the initramfs (%lu bytes)\n", size);
                    st = EFI_LOAD_ERROR;
                    goto fail;
                }
                kprintf("fs: warning: ignoring %lu bytes of junk at initramfs offset %lu\n", size - off, off);
                break;
            }
            in = 1;
            arch++;
        }
        if (off >= size) {
            kprintf("fs: warning: initramfs truncated (archive %u has no TRAILER!!!)\n", arch);
            break;
        }
        r = parse_entry(cpio, size, &off, arch, &why);
        if (r == E_NOMEM) goto nomem;
        if (r == E_BAD) {
            kprintf("fs: warning: %s in cpio entry at initramfs offset %lu - ignoring the rest\n", why, off);
            break;
        }
        if (r == E_TRAILER) {
            if (!resolve_links(arch)) goto nomem;
            in = 0;
        }
    }
    if (in && !resolve_links(arch)) goto nomem;
    if (!arch) {
        kprintf("fs: no newc cpio archive in the initramfs (%lu zero bytes)\n", size);
        st = EFI_LOAD_ERROR;
        goto fail;
    }

    for (c = g_chunks; c; c = c->next)
        for (UINT32 i = 0; i < c->used; i++) {
            node_t *n = &c->n[i];
            if (n->type == N_DIR) dirs++;
            else if (n->type == N_LNK) links++;
            else { files++; bytes += n->size; }
        }
    g_vol_size = size;
    if (!g_vol_handle) {
        EFI_HANDLE h = NULL;
        if ((st = efi_install_protocol(&h, (EFI_GUID *)&gSfsGuid, 0, &g_sfs)) ||
            (st = efi_install_protocol(&h, (EFI_GUID *)&gDevicePathGuid, 0, g_vol_dp))) {
            kprintf("fs: cannot install the volume protocols: %s\n", st_str(st));
            goto fail;
        }
        g_vol_handle = h;
    }
    if (!g_quiet_uart || g_debug) {
        kprintf("fs: %lu files, %lu dirs, %lu bytes", files, dirs, bytes);
        if (links) kprintf(", %lu symlinks", links);
        kprintf(" (%u archive%s)\n", arch, arch == 1 ? "" : "s");
    }
    return EFI_SUCCESS;

nomem:
    kprintf("fs: out of memory while indexing the initramfs\n");
    st = EFI_OUT_OF_RESOURCES;
fail:
    fs_reset();
    return st;
}

EFI_STATUS fs_add_file(const char *path, const UINT8 *data, UINT64 size)
{
    UINTN len;
    pathbuf_t *pb;
    node_t *n = NULL;
    int r;

    if (!path || !*path || (!data && size))
        return EFI_INVALID_PARAMETER;
    len = strlen(path);
    if (!len || len > NAME_MAX_LEN)
        return EFI_INVALID_PARAMETER;
    pb = bs_alloc(sizeof *pb + len + 1);
    if (!pb)
        return EFI_OUT_OF_RESOURCES;
    memcpy(pb->s, path, len);
    pb->s[len] = 0;
    r = tree_insert((const UINT8 *)pb->s, (UINT32)len, N_REG, &n);
    if (r != INS_OK || !n) {
        efi_free_pool(pb);
        return r == INS_NOMEM ? EFI_OUT_OF_RESOURCES : EFI_INVALID_PARAMETER;
    }
    pb->next = g_paths;
    g_paths = pb;
    if (n->type == N_REG && g_vol_size >= n->size)
        g_vol_size -= n->size;
    if (n->owned_data)
        efi_free_pool(n->owned_data);
    n->owned_data = NULL;
    n->capacity = 0;
    n->type = N_REG;
    n->path = pb->s;
    n->data = data;
    n->size = size;
    n->mtime = 0;
    n->seq = ++g_seq;
    n->link_arch = 0;
    g_vol_size += size;
    return EFI_SUCCESS;
}

int fs_exists(const char *path)
{
    wctx_t c = { LINK_TOTAL };
    return path && walk8(&g_root, (const UINT8 *)path, strlen(path), &c, 0) != NULL;
}

/* ------------------------------------------------------- file protocol */

static fh_t *FH(EFI_FILE_PROTOCOL *p)
{
    fh_t *f = (fh_t *)p;
    return f && f->magic == FH_MAGIC ? f : NULL;
}

static EFI_STATUS EFIAPI f_open(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **NewHandle, CHAR16 *FileName,
                                UINT64 OpenMode, UINT64 Attributes);
static EFI_STATUS EFIAPI f_close(EFI_FILE_PROTOCOL *This);
static EFI_STATUS EFIAPI f_delete(EFI_FILE_PROTOCOL *This);
static EFI_STATUS EFIAPI f_read(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer);
static EFI_STATUS EFIAPI f_write(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer);
static EFI_STATUS EFIAPI f_getpos(EFI_FILE_PROTOCOL *This, UINT64 *Position);
static EFI_STATUS EFIAPI f_setpos(EFI_FILE_PROTOCOL *This, UINT64 Position);
static EFI_STATUS EFIAPI f_getinfo(EFI_FILE_PROTOCOL *This, EFI_GUID *Type, UINTN *BufferSize, void *Buffer);
static EFI_STATUS EFIAPI f_setinfo(EFI_FILE_PROTOCOL *This, EFI_GUID *Type, UINTN BufferSize, void *Buffer);
static EFI_STATUS EFIAPI f_flush(EFI_FILE_PROTOCOL *This);

static fh_t *fh_new(node_t *node, const node_t *named)
{
    fh_t *f = bs_alloc(sizeof *f);
    if (!f) return NULL;
    f->p.Revision = FILE_REV;
    f->p.Open = f_open;
    f->p.Close = f_close;
    f->p.Delete = f_delete;
    f->p.Read = f_read;
    f->p.Write = f_write;
    f->p.GetPosition = f_getpos;
    f->p.SetPosition = f_setpos;
    f->p.GetInfo = f_getinfo;
    f->p.SetInfo = f_setinfo;
    f->p.Flush = f_flush;
    f->magic = FH_MAGIC;
    f->node = node;
    f->named = named;
    node->open_count++;
    f->cursor = node->child;
    f->dots = node == &g_root ? 2 : 0;
    f->mode = EFI_FILE_MODE_READ;
    return f;
}

static EFI_STATUS EFIAPI sfs_open_volume(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This, EFI_FILE_PROTOCOL **Root)
{
    fh_t *f;
    (void)This;
    if (!Root) return EFI_INVALID_PARAMETER;
    *Root = NULL;
    if (!(f = fh_new(&g_root, &g_root))) return EFI_OUT_OF_RESOURCES;
    *Root = &f->p;
    DBG2("fs: OpenVolume\n");
    return EFI_SUCCESS;
}

static int name_code16(const CHAR16 **pp, UINT32 *cp)
{
    const CHAR16 *p = *pp;
    UINT32 a = *p++;

    if (a >= 0xD800 && a <= 0xDBFF && *p >= 0xDC00 && *p <= 0xDFFF) {
        a = 0x10000 + ((a - 0xD800) << 10) + (*p++ - 0xDC00);
    } else if (a >= 0xD800 && a <= 0xDFFF) {
        return 0;
    }
    *pp = p;
    *cp = a;
    return 1;
}

static EFI_STATUS copy_name8(const CHAR16 *name, UINTN length, pathbuf_t **out)
{
    const CHAR16 *p = name, *end = name + length;
    pathbuf_t *path;
    UINT8 *d;
    UINTN need = 1;

    while (p < end) {
        UINT32 cp;
        if (!name_code16(&p, &cp))
            return EFI_INVALID_PARAMETER;
        need += cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
        if (need > NAME_MAX_LEN)
            return EFI_INVALID_PARAMETER;
    }
    path = bs_alloc(sizeof(*path) + need);
    if (!path)
        return EFI_OUT_OF_RESOURCES;
    d = (UINT8 *)path->s;
    p = name;
    while (p < end) {
        UINT32 cp;
        name_code16(&p, &cp);
        if (cp < 0x80) {
            *d++ = (UINT8)cp;
        } else if (cp < 0x800) {
            *d++ = (UINT8)(0xC0 | cp >> 6);
            *d++ = (UINT8)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            *d++ = (UINT8)(0xE0 | cp >> 12);
            *d++ = (UINT8)(0x80 | (cp >> 6 & 0x3F));
            *d++ = (UINT8)(0x80 | (cp & 0x3F));
        } else {
            *d++ = (UINT8)(0xF0 | cp >> 18);
            *d++ = (UINT8)(0x80 | (cp >> 12 & 0x3F));
            *d++ = (UINT8)(0x80 | (cp >> 6 & 0x3F));
            *d++ = (UINT8)(0x80 | (cp & 0x3F));
        }
    }
    *d = 0;
    *out = path;
    return EFI_SUCCESS;
}

static EFI_STATUS create16(fh_t *parent, CHAR16 *name, UINT64 attributes, node_t **out)
{
    CHAR16 *prefix = NULL;
    UINTN length = wcslen(name), last = length;
    node_t *dir = parent->node;
    const node_t *named;
    node_t *node;
    pathbuf_t *saved;
    EFI_STATUS st = EFI_SUCCESS;

    while (last && !issep(name[last - 1]))
        last--;
    if (!length || issep(name[length - 1]))
        return EFI_INVALID_PARAMETER;
    if (last) {
        if (mm_alloc_pool(EfiBootServicesData, (last + 1) * sizeof(CHAR16), (void **)&prefix))
            return EFI_OUT_OF_RESOURCES;
        memcpy(prefix, name, last * sizeof(CHAR16));
        prefix[last] = 0;
        st = lookup16(parent, prefix, &dir, &named);
        efi_free_pool(prefix);
        if (EFI_ERROR(st))
            return st;
    }
    if (dir->type != N_DIR)
        return EFI_INVALID_PARAMETER;
    if (length - last == 1 && name[last] == '.')
        return EFI_INVALID_PARAMETER;
    if (length - last == 2 && name[last] == '.' && name[last + 1] == '.')
        return EFI_INVALID_PARAMETER;
    if (find16(dir, name + last, length - last))
        return EFI_ALREADY_STARTED;
    st = copy_name8(name + last, length - last, &saved);
    if (EFI_ERROR(st))
        return st;
    node = node_new(dir, (const UINT8 *)saved->s, (UINT32)strlen(saved->s));
    if (!node) {
        efi_free_pool(saved);
        return EFI_OUT_OF_RESOURCES;
    }
    saved->next = g_paths;
    g_paths = saved;
    node->type = attributes & EFI_FILE_DIRECTORY ? N_DIR : N_REG;
    node->path = saved->s;
    node->read_only = (attributes & EFI_FILE_READ_ONLY) != 0;
    node->seq = ++g_seq;
    *out = node;
    return EFI_SUCCESS;
}

static EFI_STATUS lookup16(fh_t *f, const CHAR16 *p, node_t **out, const node_t **named)
{
    node_t *cur = f->node, *ch;
    const node_t *nm = f->named;
    wctx_t c = { LINK_TOTAL };
    UINTN i = 0, s, len;
    if (issep(p[0])) cur = &g_root, nm = &g_root;
    for (;;) {
        while (issep(p[i])) i++;
        if (!p[i]) break;
        for (s = i; p[i] && !issep(p[i]); i++) {}
        len = i - s;
        if (cur->type != N_DIR) return EFI_NOT_FOUND;
        if (len == 1 && p[s] == '.') { nm = cur; continue; }
        if (len == 2 && p[s] == '.' && p[s + 1] == '.') { cur = up(cur); nm = cur; continue; }
        if (!(ch = find16(cur, p + s, len)) || !(cur = follow(ch, &c, 0))) return EFI_NOT_FOUND;
        nm = ch;
    }
    if (i && issep(p[i - 1]) && cur->type != N_DIR) return EFI_NOT_FOUND;
    *out = cur;
    *named = nm;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_open(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **NewHandle, CHAR16 *FileName,
                                UINT64 OpenMode, UINT64 Attributes)
{
    fh_t *f = FH(This), *nf;
    node_t *node = NULL;
    const node_t *named = NULL;
    EFI_STATUS st;
    (void)Attributes;
    if (NewHandle) *NewHandle = NULL;
    if (!f || !NewHandle || !FileName) {
        DBG("fs: Open(%p) = Invalid Parameter\n", (void *)FileName);
        return EFI_INVALID_PARAMETER;
    }
    if (OpenMode != EFI_FILE_MODE_READ && OpenMode != (EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE) &&
        OpenMode != (EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE))
        st = EFI_INVALID_PARAMETER;
    else {
        st = lookup16(f, FileName, &node, &named);
        if (st == EFI_NOT_FOUND && (OpenMode & EFI_FILE_MODE_CREATE)) {
            st = create16(f, FileName, Attributes, &node);
            named = node;
        }
        if (!st) {
            if ((nf = fh_new(node, named))) {
                nf->mode = OpenMode;
                *NewHandle = &nf->p;
            } else {
                st = EFI_OUT_OF_RESOURCES;
            }
        }
    }
    if (!st && node->type == N_REG)
        DBG("fs: Open(%pW) = %s, %lu bytes\n", FileName, st_str(st), node->size);
    else
        DBG("fs: Open(%pW, mode %lx) = %s\n", FileName, OpenMode, st_str(st));
    return st;
}

static EFI_STATUS EFIAPI f_close(EFI_FILE_PROTOCOL *This)
{
    fh_t *f = FH(This);
    if (!f) return EFI_INVALID_PARAMETER;
    if (f->node->open_count)
        f->node->open_count--;
    if (!f->node->open_count && f->node->type == 0 && f->node->owned_data) {
        efi_free_pool(f->node->owned_data);
        f->node->owned_data = NULL;
        f->node->capacity = 0;
    }
    f->magic = 0;
    efi_free_pool(f);
    return EFI_SUCCESS;
}

static void detach_node(node_t *node)
{
    node_t **link = &node->parent->child;

    while (*link && *link != node)
        link = &(*link)->next;
    if (*link)
        *link = node->next;
    if (node->parent->last == node) {
        node_t *last = node->parent->child;
        if (last)
            while (last->next)
                last = last->next;
        node->parent->last = last;
    }
    node->next = NULL;
}

static EFI_STATUS EFIAPI f_delete(EFI_FILE_PROTOCOL *This)
{
    fh_t *f = FH(This);
    node_t *node;
    EFI_STATUS st = EFI_SUCCESS;

    if (!f)
        return EFI_INVALID_PARAMETER;
    node = f->node;
    if (node == &g_root || !(f->mode & EFI_FILE_MODE_WRITE) || node->read_only ||
        (node->type == N_DIR && node->child) ||
        node->open_count > 1) {
        st = EFI_WARN_DELETE_FAILURE;
        goto close;
    }
    detach_node(node);
    if (g_vol_size >= node->size)
        g_vol_size -= node->size;
    node->type = 0;
    node->size = 0;
close:
    {
        EFI_STATUS close = f_close(This);
        if (EFI_ERROR(close) && !EFI_ERROR(st))
            st = close;
    }
    DBG("fs: Delete(%s) = %s\n", node->path ? node->path : "", st_str(st));
    return st;
}

static void unix_to_efi(UINT32 t, EFI_TIME *e)
{
    /* civil_from_days (H. Hinnant), days since 1970-01-01 */
    UINT64 days = t / 86400, rem = t % 86400;
    UINT64 z = days + 719468, era = z / 146097, doe = z - era * 146097;
    UINT64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    UINT64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    UINT64 d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    memset(e, 0, sizeof *e);
    e->Year = (UINT16)(yoe + era * 400 + (m <= 2));
    e->Month = (UINT8)m;
    e->Day = (UINT8)d;
    e->Hour = (UINT8)(rem / 3600);
    e->Minute = (UINT8)(rem / 60 % 60);
    e->Second = (UINT8)(rem % 60);
    e->TimeZone = 0x07FF;       /* EFI_UNSPECIFIED_TIMEZONE */
}

static EFI_STATUS put_info(const node_t *n, const UINT8 *name, UINT64 nlen, UINTN *bs, void *buf)
{
    EFI_FILE_INFO h;
    UINTN need = INFO_HDR + (u16_units(name, nlen) + 1) * 2;
    if (*bs < need) { *bs = need; return EFI_BUFFER_TOO_SMALL; }
    if (!buf) return EFI_INVALID_PARAMETER;
    memset(&h, 0, sizeof h);
    h.Size = need;
    h.FileSize = n->type == N_DIR ? 0 : n->size;
    h.PhysicalSize = (h.FileSize + 511) & ~(UINT64)511;
    unix_to_efi(n->mtime, &h.ModificationTime);
    h.CreateTime = h.LastAccessTime = h.ModificationTime;
    h.Attribute = (n->type == N_DIR ? EFI_FILE_DIRECTORY : 0) |
                  (n->read_only ? EFI_FILE_READ_ONLY : 0);
    memcpy(buf, &h, INFO_HDR);
    put_name((UINT8 *)buf + INFO_HDR, name, nlen);
    *bs = need;
    return EFI_SUCCESS;
}

static EFI_STATUS read_dir(fh_t *f, UINTN *bs, void *buf)
{
    for (;;) {
        node_t *c, *r;
        if (f->dots < 2) {
            EFI_STATUS st = put_info(f->dots ? up(f->node) : f->node, (const UINT8 *)"..", f->dots + 1, bs, buf);
            if (!st) f->dots++;
            return st;
        }
        if (!(c = f->cursor)) { *bs = 0; return EFI_SUCCESS; }
        if (!(r = resolve(c))) { f->cursor = c->next; continue; }   /* dangling symlink */
        EFI_STATUS st = put_info(r, c->name, c->name_len, bs, buf);
        if (!st) f->cursor = c->next;
        return st;
    }
}

static EFI_STATUS own_file_data(node_t *node, UINT64 needed);

static EFI_STATUS EFIAPI f_read(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer)
{
    fh_t *f = FH(This);
    UINT64 n;
    if (!f || !BufferSize) return EFI_INVALID_PARAMETER;
    if (f->node->type == N_DIR) {
        UINTN req = *BufferSize;
        EFI_STATUS st = read_dir(f, BufferSize, Buffer);
        DBG2("fs: Read(dir %s, %lu) = %s, %lu\n", f->node->path, req, st_str(st), *BufferSize);
        return st;
    }
    if (f->pos > f->node->size) {
        DBG("fs: Read(%s) past end of file (pos %lu > %lu)\n", f->node->path, f->pos, f->node->size);
        return EFI_DEVICE_ERROR;
    }
    n = f->node->size - f->pos;
    if (n > *BufferSize) n = *BufferSize;
    if (n && !Buffer) return EFI_INVALID_PARAMETER;
    if (n) memcpy(Buffer, f->node->data + f->pos, n);
    DBG2("fs: Read(%s, pos %lu, %lu) = %lu\n", f->node->path, f->pos, *BufferSize, n);
    f->pos += n;
    *BufferSize = n;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_write(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer)
{
    fh_t *f = FH(This);
    node_t *node;
    UINT64 end;
    EFI_STATUS st;

    if (!f || !BufferSize || (*BufferSize && !Buffer))
        return EFI_INVALID_PARAMETER;
    node = f->node;
    if (node->type == N_DIR)
        return EFI_UNSUPPORTED;
    if (!(f->mode & EFI_FILE_MODE_WRITE) || node->read_only)
        return EFI_WRITE_PROTECTED;
    if (!*BufferSize)
        return EFI_SUCCESS;
    end = f->pos + *BufferSize;
    if (end < f->pos)
        return EFI_VOLUME_FULL;
    if (end > node->size && end - node->size > ~0ULL - g_vol_size)
        return EFI_VOLUME_FULL;
    st = own_file_data(node, MAX(node->size, end));
    if (EFI_ERROR(st))
        return st;
    if (f->pos > node->size)
        memset(node->owned_data + node->size, 0, (UINTN)(f->pos - node->size));
    if (*BufferSize)
        memcpy(node->owned_data + f->pos, Buffer, *BufferSize);
    if (end > node->size) {
        g_vol_size += end - node->size;
        node->size = end;
    }
    f->pos += *BufferSize;
    DBG2("fs: Write(%s, pos %lu, %lu) = Success\n", node->path,
         f->pos - *BufferSize, *BufferSize);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_getpos(EFI_FILE_PROTOCOL *This, UINT64 *Position)
{
    fh_t *f = FH(This);
    if (!f || !Position) return EFI_INVALID_PARAMETER;
    if (f->node->type == N_DIR) return EFI_UNSUPPORTED;
    *Position = f->pos;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_setpos(EFI_FILE_PROTOCOL *This, UINT64 Position)
{
    fh_t *f = FH(This);
    if (!f) return EFI_INVALID_PARAMETER;
    if (f->node->type == N_DIR) {
        if (Position) return EFI_UNSUPPORTED;
        f->cursor = f->node->child;
        f->dots = f->node == &g_root ? 2 : 0;
        return EFI_SUCCESS;
    }
    f->pos = Position == ~0ULL ? f->node->size : Position;
    DBG2("fs: SetPosition(%s, %lu)\n", f->node->path, f->pos);
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI f_getinfo(EFI_FILE_PROTOCOL *This, EFI_GUID *Type, UINTN *BufferSize, void *Buffer)
{
    fh_t *f = FH(This);
    UINTN lab = sizeof(g_label) - 1, need;
    EFI_STATUS st;
    if (!f || !Type || !BufferSize) return EFI_INVALID_PARAMETER;
    if (guid_eq(Type, &gFileInfoGuid)) {
        st = put_info(f->node, f->named->name, f->named->name_len, BufferSize, Buffer);
    } else if (guid_eq(Type, &gFsInfoGuid)) {
        EFI_FILE_SYSTEM_INFO h;
        need = FSINFO_HDR + (lab + 1) * 2;
        if (*BufferSize < need) { *BufferSize = need; st = EFI_BUFFER_TOO_SMALL; }
        else if (!Buffer) st = EFI_INVALID_PARAMETER;
        else {
            memset(&h, 0, sizeof h);
            h.Size = need;
            h.ReadOnly = 0;
            h.VolumeSize = g_vol_size;
            h.FreeSpace = ~0ULL - g_vol_size;
            h.BlockSize = 512;
            memcpy(Buffer, &h, FSINFO_HDR);
            put_name((UINT8 *)Buffer + FSINFO_HDR, (const UINT8 *)g_label, lab);
            *BufferSize = need;
            st = EFI_SUCCESS;
        }
    } else if (guid_eq(Type, &gFsLabelGuid)) {
        need = (lab + 1) * 2;
        if (*BufferSize < need) { *BufferSize = need; st = EFI_BUFFER_TOO_SMALL; }
        else if (!Buffer) st = EFI_INVALID_PARAMETER;
        else { put_name(Buffer, (const UINT8 *)g_label, lab); *BufferSize = need; st = EFI_SUCCESS; }
    } else {
        st = EFI_UNSUPPORTED;
    }
    DBG2("fs: GetInfo(%s, %pG) = %s\n", f->node->path, Type, st_str(st));
    return st;
}

static EFI_STATUS own_file_data(node_t *node, UINT64 needed)
{
    UINT8 *data;
    UINT64 cap, copy_size = MIN(node->size, needed);

    if (node->owned_data && needed <= node->capacity)
        return EFI_SUCCESS;
    cap = node->owned_data ? node->capacity : MAX((UINT64)64, MAX(needed, node->size));
    while (cap < needed) {
        if (cap > ~(UINT64)0 / 2) {
            cap = needed;
            break;
        }
        cap *= 2;
    }
    if (cap > ~(UINTN)0)
        return EFI_OUT_OF_RESOURCES;

    if (EFI_ERROR(mm_alloc_pool(EfiBootServicesData, (UINTN)cap, (void **)&data)))
        return EFI_OUT_OF_RESOURCES;
    memset(data, 0, (UINTN)cap);
    if (copy_size)
        memcpy(data, node->data, (UINTN)copy_size);
    if (node->owned_data)
        efi_free_pool(node->owned_data);
    node->owned_data = data;
    node->data = data;
    node->capacity = cap;
    return EFI_SUCCESS;
}

static EFI_STATUS resize_file(node_t *node, UINT64 size)
{
    EFI_STATUS st;
    UINT64 old = node->size;

    st = own_file_data(node, size);
    if (EFI_ERROR(st))
        return st;
    if (size > old && size - old > ~0ULL - g_vol_size)
        return EFI_VOLUME_FULL;
    if (size > old)
        memset(node->owned_data + old, 0, (UINTN)(size - old));
    node->size = size;
    if (size >= old)
        g_vol_size += size - old;
    else if (g_vol_size >= old - size)
        g_vol_size -= old - size;
    return EFI_SUCCESS;
}

static EFI_STATUS prepare_node_name(node_t *node, const CHAR16 *name, UINTN length,
                                    pathbuf_t **saved)
{
    if (node == &g_root || !length)
        return EFI_INVALID_PARAMETER;
    for (UINTN i = 0; i < length; i++)
        if (issep(name[i]))
            return EFI_INVALID_PARAMETER;
    if (length == 1 && name[0] == '.')
        return EFI_INVALID_PARAMETER;
    if (length == 2 && name[0] == '.' && name[1] == '.')
        return EFI_INVALID_PARAMETER;
    node_t *collision = find16(node->parent, name, length);
    if (collision && collision != node)
        return EFI_ALREADY_STARTED;
    return copy_name8(name, length, saved);
}

static void commit_node_name(node_t *node, pathbuf_t *saved)
{
    saved->next = g_paths;
    g_paths = saved;
    node->name = (const UINT8 *)saved->s;
    node->name_len = (UINT32)strlen(saved->s);
    node->path = saved->s;
}

static EFI_STATUS EFIAPI f_setinfo(EFI_FILE_PROTOCOL *This, EFI_GUID *Type, UINTN BufferSize, void *Buffer)
{
    fh_t *f = FH(This);
    EFI_FILE_INFO *info = Buffer;
    UINTN available, length = 0;
    pathbuf_t *saved = NULL;
    EFI_STATUS st = EFI_SUCCESS;

    if (!f || !Type || !Buffer || BufferSize < INFO_HDR)
        return EFI_INVALID_PARAMETER;
    if (!guid_eq(Type, &gFileInfoGuid))
        return EFI_UNSUPPORTED;
    if (!(f->mode & EFI_FILE_MODE_WRITE))
        return EFI_WRITE_PROTECTED;
    if (info->Size < INFO_HDR + sizeof(CHAR16) || info->Size > BufferSize)
        return EFI_INVALID_PARAMETER;
    if (((info->Attribute & EFI_FILE_DIRECTORY) != 0) != (f->node->type == N_DIR))
        return EFI_INVALID_PARAMETER;
    available = (info->Size - INFO_HDR) / sizeof(CHAR16);
    while (length < available && info->FileName[length])
        length++;
    if (length == available)
        return EFI_INVALID_PARAMETER;
    if (length &&
        (length != u16_units(f->node->name, f->node->name_len) ||
         !name_eq16(f->node, info->FileName, length))) {
        st = prepare_node_name(f->node, info->FileName, length, &saved);
        if (EFI_ERROR(st))
            return st;
    }
    if (f->node->type != N_DIR && info->FileSize != f->node->size) {
        st = resize_file(f->node, info->FileSize);
        if (EFI_ERROR(st)) {
            if (saved)
                efi_free_pool(saved);
            return st;
        }
    }
    if (saved)
        commit_node_name(f->node, saved);
    if (!EFI_ERROR(st))
        f->node->read_only = (info->Attribute & EFI_FILE_READ_ONLY) != 0;
    return st;
}

static EFI_STATUS EFIAPI f_flush(EFI_FILE_PROTOCOL *This)
{
    return FH(This) ? EFI_SUCCESS : EFI_INVALID_PARAMETER;
}
