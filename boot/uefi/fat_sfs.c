/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * fat_sfs.c - FAT12/16/32 UEFI SimpleFileSystem over BlockIo + DiskIo.
 *
 * The cpio filesystem remains the in-memory boot volume. This provider is
 * installed by the storage driver on FAT partitions discovered on USB disks.
 * File data, FAT chains and directory entries are written through the UEFI
 * block stack; no host allocation assumptions survive ExitBootServices.
 */
#include "stub.h"

#define FAT_ATTR_READ_ONLY 0x01
#define FAT_ATTR_HIDDEN    0x02
#define FAT_ATTR_SYSTEM    0x04
#define FAT_ATTR_VOLUME    0x08
#define FAT_ATTR_DIRECTORY 0x10
#define FAT_ATTR_ARCHIVE   0x20
#define FAT_ATTR_LFN       0x0F
#define FAT_MAX_CHAIN      0x100000U
#define FAT_MAX_DIR_BYTES  0x200000U      /* 65536 slots */
#define FAT_MAX_NAME       255U
#define FAT_FILE_REVISION  0x00010000ULL
#define FAT_CACHE_BYTES    16384U

typedef struct fat_volume fat_volume_t;

typedef struct {
    UINT32 cluster;
    UINT64 size;
    UINT32 parent_cluster;
    UINT64 slot;
    UINT64 lfn_slot;
    UINT64 cursor_index;
    UINT32 cursor_cluster;
    UINT8 attr;
    BOOLEAN directory;
    BOOLEAN fixed_root;
    CHAR16 name[FAT_MAX_NAME + 1];
    UINTN name_len;
} fat_entry_t;

/* One per open file or directory, shared by all its handles. */
typedef struct fat_node {
    struct fat_node *next;
    UINTN refs;
    fat_entry_t entry;
} fat_node_t;

struct fat_volume {
    fat_volume_t *next;
    EFI_HANDLE handle;
    EFI_BLOCK_IO_PROTOCOL *block;
    EFI_DISK_IO_PROTOCOL *disk;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL sfs;
    UINT32 media_id;
    UINT32 bytes_per_sector, reserved_sectors, fat_count;
    UINT32 fat_sectors, root_cluster, fat_bits, active_fat;
    UINT32 fsinfo_sector;           /* 0: none, or its free count is already unknown */
    UINT64 fat_bytes, data_sector, root_sector, root_bytes;
    UINT64 cluster_bytes, cluster_count, max_cluster;
    UINT64 next_free, free_clusters;        /* free_clusters: ~0 until counted */
    fat_node_t *nodes;
    UINT64 fat_cache_offset, sector_cache_lba;
    UINT32 fat_cache_size, fat_dirty_start, fat_dirty_end;    /* dirty: end != 0 */
    BOOLEAN mirror_fats, read_only, sector_cache_valid;
    CHAR16 label[12];
    UINTN label_len;
    UINT8 fat_cache[FAT_CACHE_BYTES];
    UINT8 sector_cache[4096];
};

typedef struct {
    EFI_FILE_PROTOCOL protocol;
    UINT32 magic;
    fat_volume_t *volume;
    fat_node_t *node;
    UINT64 position;
    UINT64 open_mode;
} fat_file_t;

#define FAT_FILE_MAGIC 0x46534648U

static fat_volume_t *g_fat_volumes;
static UINT8 g_zeros[4096];         /* never written; not const, so it stays in .bss */
#ifdef UNIT_TEST
UINT64 fat_unit_chain_steps, fat_unit_fat_cache_misses;
#endif

static UINT16 rd16(const UINT8 *p) { return (UINT16)p[0] | (UINT16)p[1] << 8; }
static UINT32 rd32(const UINT8 *p)
{
    return (UINT32)p[0] | (UINT32)p[1] << 8 | (UINT32)p[2] << 16 | (UINT32)p[3] << 24;
}
static void wr16(UINT8 *p, UINT16 v) { p[0] = (UINT8)v; p[1] = (UINT8)(v >> 8); }
static void wr32(UINT8 *p, UINT32 v)
{
    p[0] = (UINT8)v;
    p[1] = (UINT8)(v >> 8);
    p[2] = (UINT8)(v >> 16);
    p[3] = (UINT8)(v >> 24);
}
static int pow2_u32(UINT32 n) { return n && !(n & (n - 1)); }
static CHAR16 fold16(CHAR16 c)
{
    return c >= 'A' && c <= 'Z' ? (CHAR16)(c - 'A' + 'a') : c;
}
static UINT64 div_up_u64(UINT64 n, UINT64 d) { return n / d + (n % d != 0); }

static fat_volume_t *volume_of(EFI_HANDLE handle)
{
    for (fat_volume_t *v = g_fat_volumes; v; v = v->next)
        if (v->handle == handle)
            return v;
    return NULL;
}

static EFI_STATUS disk_read(fat_volume_t *v, UINT64 off, UINTN size, void *buffer)
{
    UINT64 sector;
    UINT32 inside;
    EFI_STATUS st;

    if (!size)
        return EFI_SUCCESS;
    if (size <= v->bytes_per_sector) {
        sector = off / v->bytes_per_sector;
        inside = (UINT32)(off % v->bytes_per_sector);
        if (inside + size <= v->bytes_per_sector) {
            if (!v->sector_cache_valid || v->sector_cache_lba != sector) {
                st = v->disk->ReadDisk(v->disk, v->media_id,
                                       sector * v->bytes_per_sector, v->bytes_per_sector,
                                       v->sector_cache);
                if (EFI_ERROR(st))
                    return st;
                v->sector_cache_lba = sector;
                v->sector_cache_valid = TRUE;
            }
            memcpy(buffer, v->sector_cache + inside, size);
            return EFI_SUCCESS;
        }
    }
    return v->disk->ReadDisk(v->disk, v->media_id, off, size, buffer);
}

static EFI_STATUS disk_write(fat_volume_t *v, UINT64 off, UINTN size, const void *buffer)
{
    if (!size)
        return EFI_SUCCESS;
    if (v->read_only)
        return EFI_WRITE_PROTECTED;
    if (off < (v->sector_cache_lba + 1) * v->bytes_per_sector &&
        off + size > v->sector_cache_lba * v->bytes_per_sector)
        v->sector_cache_valid = FALSE;
    return v->disk->WriteDisk(v->disk, v->media_id, off, size, (void *)buffer);
}

static UINT64 fat_entry_relative_offset(fat_volume_t *v, UINT32 cluster, UINTN *size)
{
    if (v->fat_bits == 12) {
        *size = 2;
        return (UINT64)cluster + cluster / 2;
    } else if (v->fat_bits == 16) {
        *size = 2;
        return (UINT64)cluster * 2;
    }
    *size = 4;
    return (UINT64)cluster * 4;
}

static UINT64 fat_absolute_offset(fat_volume_t *v, UINT32 fat, UINT64 relative)
{
    return v->reserved_sectors * (UINT64)v->bytes_per_sector +
           fat * (UINT64)v->fat_sectors * v->bytes_per_sector + relative;
}

/* Writes the dirty sectors of the FAT window to every copy. Directory entries are
 * written directly, so this runs before an entry starts to use new clusters, and
 * after an entry or link stopped using freed ones (see fat_finish). A window that
 * could not be written stays dirty and is tried again. */
static EFI_STATUS fat_sync(fat_volume_t *v)
{
    UINT32 mask = v->bytes_per_sector - 1;
    UINT32 start = v->fat_dirty_start & ~mask, end = (v->fat_dirty_end + mask) & ~mask;

    if (end && v->fsinfo_sector) {
        /* The free count on the disk stops being right with the first change. */
        UINT64 info = (UINT64)v->fsinfo_sector * v->bytes_per_sector;
        UINT8 raw[8];
        EFI_STATUS st = disk_read(v, info + 484, sizeof(raw), raw);
        if (!EFI_ERROR(st) && rd32(raw) == 0x61417272U && rd32(raw + 4) != 0xFFFFFFFFU) {
            wr32(raw + 4, 0xFFFFFFFFU);
            st = disk_write(v, info + 488, 4, raw + 4);
        }
        if (EFI_ERROR(st))
            return st;
        v->fsinfo_sector = 0;
    }
    for (UINT32 i = 0; end && i < v->fat_count; i++) {
        EFI_STATUS st;
        if (!v->mirror_fats && i != v->active_fat)
            continue;
        st = disk_write(v, fat_absolute_offset(v, i, v->fat_cache_offset + start), end - start,
                        v->fat_cache + start);
        if (EFI_ERROR(st))
            return st;
    }
    v->fat_dirty_end = 0;
    return EFI_SUCCESS;
}

/* Every operation that may have changed the FAT returns through this. */
static EFI_STATUS fat_finish(fat_volume_t *v, EFI_STATUS st)
{
    EFI_STATUS sync = fat_sync(v);
    return EFI_ERROR(sync) && !EFI_ERROR(st) ? sync : st;
}

static EFI_STATUS active_fat_bytes(fat_volume_t *v, UINT64 relative, UINTN size, UINT8 **bytes)
{
    UINT64 start, end;
    UINTN take;
    EFI_STATUS st;

    if (relative > v->fat_bytes || size > v->fat_bytes - relative)
        return EFI_VOLUME_CORRUPTED;
    if (v->fat_cache_size && relative >= v->fat_cache_offset &&
        relative + size <= v->fat_cache_offset + v->fat_cache_size) {
        *bytes = v->fat_cache + (relative - v->fat_cache_offset);
        return EFI_SUCCESS;
    }
    start = relative & ~((UINT64)FAT_CACHE_BYTES - 1);
    if (relative + size > start + FAT_CACHE_BYTES)
        start = relative - relative % v->bytes_per_sector;
    st = fat_sync(v);
    if (EFI_ERROR(st))
        return st;
    v->fat_cache_size = 0;
    end = MIN(v->fat_bytes, start + FAT_CACHE_BYTES);
    take = (UINTN)(end - start);
    st = disk_read(v, fat_absolute_offset(v, v->active_fat, start), take, v->fat_cache);
    if (EFI_ERROR(st))
        return st;
    v->fat_cache_offset = start;
    v->fat_cache_size = take;
#ifdef UNIT_TEST
    fat_unit_fat_cache_misses++;
#endif
    *bytes = v->fat_cache + (relative - start);
    return EFI_SUCCESS;
}

static EFI_STATUS fat_get(fat_volume_t *v, UINT32 cluster, UINT32 *value)
{
    UINT8 *bytes;
    UINTN size;
    UINT64 relative = fat_entry_relative_offset(v, cluster, &size);
    EFI_STATUS st;

    if (cluster > v->max_cluster)
        return EFI_VOLUME_CORRUPTED;
    st = active_fat_bytes(v, relative, size, &bytes);
    if (EFI_ERROR(st))
        return st;
    if (v->fat_bits == 12) {
        UINT16 x = rd16(bytes);
        *value = cluster & 1 ? x >> 4 : x & 0x0FFF;
    } else if (v->fat_bits == 16) {
        *value = rd16(bytes);
    } else {
        *value = rd32(bytes) & 0x0FFFFFFFU;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS fat_set(fat_volume_t *v, UINT32 cluster, UINT32 value)
{
    UINT8 *bytes;
    UINTN size;
    UINT64 relative = fat_entry_relative_offset(v, cluster, &size);
    UINT32 at, old;
    EFI_STATUS st;

    if (cluster < 2)
        return EFI_VOLUME_CORRUPTED;
    st = fat_get(v, cluster, &old);
    if (!EFI_ERROR(st))
        st = active_fat_bytes(v, relative, size, &bytes);
    if (EFI_ERROR(st))
        return st;
    if (v->free_clusters != ~0ULL)
        v->free_clusters += (UINT64)!value - !old;
    if (v->fat_bits == 12) {
        UINT16 x = rd16(bytes);
        if (cluster & 1)
            x = (UINT16)((x & 0x000F) | (value << 4));
        else
            x = (UINT16)((x & 0xF000) | (value & 0x0FFF));
        wr16(bytes, x);
    } else if (v->fat_bits == 16) {
        wr16(bytes, (UINT16)value);
    } else {
        wr32(bytes, (rd32(bytes) & 0xF0000000U) | (value & 0x0FFFFFFFU));
    }
    at = (UINT32)(bytes - v->fat_cache);
    if (!v->fat_dirty_end || at < v->fat_dirty_start)
        v->fat_dirty_start = at;
    v->fat_dirty_end = MAX(v->fat_dirty_end, at + (UINT32)size);
    return EFI_SUCCESS;
}

static int fat_eoc(fat_volume_t *v, UINT32 value)
{
    if (v->fat_bits == 12)
        return value >= 0x0FF8;
    if (v->fat_bits == 16)
        return value >= 0xFFF8;
    return value >= 0x0FFFFFF8U;
}

static UINT32 fat_eoc_value(fat_volume_t *v)
{
    return v->fat_bits == 12 ? 0x0FFF : v->fat_bits == 16 ? 0xFFFF : 0x0FFFFFFF;
}

static EFI_STATUS fat_next(fat_volume_t *v, UINT32 cluster, UINT32 *next)
{
    UINT32 value;
    EFI_STATUS st = fat_get(v, cluster, &value);

    if (EFI_ERROR(st))
        return st;
    if (fat_eoc(v, value)) {
        *next = 0;
        return EFI_SUCCESS;
    }
    if (value < 2 || value > v->max_cluster)
        return EFI_VOLUME_CORRUPTED;
    *next = value;
    return EFI_SUCCESS;
}

static UINT64 cluster_offset(fat_volume_t *v, UINT32 cluster)
{
    return v->data_sector * v->bytes_per_sector +
           (UINT64)(cluster - 2) * v->cluster_bytes;
}

static EFI_STATUS fat_cluster_at(fat_volume_t *v, UINT32 first, UINT64 index, UINT32 *out)
{
    UINT32 c = first;

    if (!index && first >= 2 && first <= v->max_cluster) {
        *out = c;
        return EFI_SUCCESS;
    }
    if (first < 2)
        return EFI_VOLUME_CORRUPTED;
    for (UINT64 i = 0; i < index; i++) {
        EFI_STATUS st = fat_next(v, c, &c);
        if (EFI_ERROR(st))
            return st;
        if (!c)
            return EFI_NOT_FOUND;
    }
    if (c < 2 || c > v->max_cluster)
        return EFI_VOLUME_CORRUPTED;
    *out = c;
    return EFI_SUCCESS;
}

static EFI_STATUS fat_alloc(fat_volume_t *v, UINT32 *cluster)
{
    UINT64 start = v->next_free >= 2 && v->next_free <= v->max_cluster ? v->next_free : 2;

    for (UINT64 pass = 0; pass < 2; pass++) {
        UINT64 last = pass ? start - 1 : v->max_cluster;
        for (UINT64 i = pass ? 2 : start; i <= last; i++) {
            UINT32 value;
            EFI_STATUS st = fat_get(v, (UINT32)i, &value);
            if (EFI_ERROR(st))
                return st;
            if (!value) {
                st = fat_set(v, (UINT32)i, fat_eoc_value(v));
                if (EFI_ERROR(st))
                    return st;
                v->next_free = i + 1;
                *cluster = (UINT32)i;
                return EFI_SUCCESS;
            }
        }
    }
    return EFI_VOLUME_FULL;
}

static EFI_STATUS fat_free_chain(fat_volume_t *v, UINT32 first)
{
    UINT32 c = first;

    while (c) {      /* a loop ends at a cluster freed before */
        UINT32 next;
        EFI_STATUS st = fat_next(v, c, &next);
        if (EFI_ERROR(st))
            return st;
        st = fat_set(v, c, 0);
        if (EFI_ERROR(st))
            return st;
        if (c < v->next_free)
            v->next_free = c;
        c = next;
    }
    return EFI_SUCCESS;
}

static void reset_chain_cursor(fat_entry_t *entry)
{
    entry->cursor_cluster = entry->cluster;
    entry->cursor_index = 0;
}

/* Grows the chain to the wanted length; walks from the cursor, not from the start.
 * The new part is on the disk before the old tail links to it. */
static EFI_STATUS fat_ensure_chain(fat_volume_t *v, fat_entry_t *entry, UINT64 wanted)
{
    UINT32 tail = entry->cursor_cluster, next, added, first = 0, last = 0;
    UINT64 have = tail ? entry->cursor_index + 1 : 0;
    EFI_STATUS st = EFI_SUCCESS;

    while (tail && have < wanted) {
        st = fat_next(v, tail, &next);
        if (EFI_ERROR(st))
            return st;
        if (!next)
            break;
        tail = next;
        have++;
    }
    for (; have < wanted && !EFI_ERROR(st); have++) {
        st = fat_alloc(v, &added);
        if (EFI_ERROR(st))
            break;
        if (!first) {
            first = added;
        } else {
            st = fat_set(v, last, added);
            if (EFI_ERROR(st))
                fat_set(v, added, 0);
        }
        last = added;
    }
    if (first && tail && !EFI_ERROR(st)) {
        st = fat_sync(v);
        if (!EFI_ERROR(st))
            st = fat_set(v, tail, first);
    }
    if (EFI_ERROR(st)) {
        if (first)
            fat_free_chain(v, first);
        return st;
    }
    if (!entry->cluster) {
        entry->cluster = first;
        reset_chain_cursor(entry);
    }
    return EFI_SUCCESS;
}

/* Cuts the chain before freeing its tail, so a failure only loses clusters. */
static EFI_STATUS fat_truncate_chain(fat_volume_t *v, UINT32 first, UINT64 wanted)
{
    UINT32 last;
    EFI_STATUS st;

    if (wanted) {
        st = fat_cluster_at(v, first, wanted - 1, &last);
        if (!EFI_ERROR(st))
            st = fat_next(v, last, &first);
        if (EFI_ERROR(st) || !first)
            return st;
        st = fat_set(v, last, fat_eoc_value(v));
        if (!EFI_ERROR(st))
            st = fat_sync(v);
        if (EFI_ERROR(st))
            return st;
    }
    return fat_free_chain(v, first);
}

/* Moves the cursor to the next cluster; *next is 0 and the cursor stays at the end. */
static EFI_STATUS fat_chain_step(fat_volume_t *v, fat_entry_t *entry, UINT32 *next)
{
    EFI_STATUS st = fat_next(v, entry->cursor_cluster, next);

#ifdef UNIT_TEST
    fat_unit_chain_steps++;
#endif
    if (!EFI_ERROR(st) && *next) {
        entry->cursor_cluster = *next;
        entry->cursor_index++;
    }
    return st;
}

/* Contiguous clusters go in one transfer; *size is what was done before an error.
 * The cursor stays on a cluster of the chain in every case. */
static EFI_STATUS fat_chain_io(fat_volume_t *v, fat_entry_t *entry, UINT64 offset, UINTN *size,
                               void *buffer, BOOLEAN write)
{
    UINT8 *data = buffer;
    UINTN left = *size;
    UINT64 target = offset / v->cluster_bytes, inside = offset % v->cluster_bytes;
    UINT32 next;
    EFI_STATUS st = EFI_SUCCESS, io;

    if (entry->cursor_index > target)
        reset_chain_cursor(entry);
    if (entry->cursor_cluster < 2 || entry->cursor_cluster > v->max_cluster)
        return EFI_VOLUME_CORRUPTED;
    while (entry->cursor_index < target) {
        st = fat_chain_step(v, entry, &next);
        if (EFI_ERROR(st))
            return st;
        if (!next)
            return EFI_NOT_FOUND;
    }
    *size = 0;
    while (left && !EFI_ERROR(st)) {
        UINT64 start = cluster_offset(v, entry->cursor_cluster) + inside;
        UINT64 span = v->cluster_bytes - inside;
        UINTN take;

        while (left > span) {
            UINT32 last = entry->cursor_cluster;
            st = fat_chain_step(v, entry, &next);
            if (!EFI_ERROR(st) && !next)
                st = EFI_VOLUME_CORRUPTED;
            if (EFI_ERROR(st) || next != last + 1)
                break;
            span += v->cluster_bytes;
        }
        take = (UINTN)MIN((UINT64)left, span);
        io = write ? disk_write(v, start, take, data) : disk_read(v, start, take, data);
        if (EFI_ERROR(io))
            return io;
        data += take;
        left -= take;
        *size += take;
        inside = 0;
    }
    return st;
}

static EFI_STATUS zero_cluster(fat_volume_t *v, UINT32 cluster)
{
    UINT64 off = 0;

    while (off < v->cluster_bytes) {
        UINTN n = (UINTN)MIN((UINT64)sizeof(g_zeros), v->cluster_bytes - off);
        EFI_STATUS st = disk_write(v, cluster_offset(v, cluster) + off, n, g_zeros);
        if (EFI_ERROR(st))
            return st;
        off += n;
    }
    return EFI_SUCCESS;
}

/* Counts the free clusters once; fat_set keeps the count. */
static EFI_STATUS fat_count_free(fat_volume_t *v)
{
    UINT64 count = 0;

    if (v->free_clusters != ~0ULL)
        return EFI_SUCCESS;
    for (UINT32 c = 2; c <= v->max_cluster; c++) {
        UINT32 x;
        EFI_STATUS st = fat_get(v, c, &x);
        if (EFI_ERROR(st))
            return st;
        count += !x;
    }
    v->free_clusters = count;
    return EFI_SUCCESS;
}

static EFI_STATUS dir_io(fat_volume_t *v, fat_entry_t *dir, UINT64 offset, UINTN size,
                         void *buffer, BOOLEAN write)
{
    EFI_STATUS st;
    UINTN n = size;

    if (!dir->directory)
        return EFI_UNSUPPORTED;
    if (dir->fixed_root) {
        if (offset >= v->root_bytes || size > v->root_bytes - offset)
            return EFI_NOT_FOUND;
        return write ? disk_write(v, v->root_sector * v->bytes_per_sector + offset, size, buffer)
                     : disk_read(v, v->root_sector * v->bytes_per_sector + offset, size, buffer);
    }
    st = fat_chain_io(v, dir, offset, &n, buffer, write);
    if (!EFI_ERROR(st) && n != size)
        return EFI_NOT_FOUND;
    return st;
}

static UINT32 raw_cluster(const fat_volume_t *v, const UINT8 raw[32])
{
    return (v->fat_bits == 32 ? (UINT32)rd16(raw + 20) << 16 : 0) | rd16(raw + 26);
}

static UINT8 fat_sfn_checksum(const UINT8 sfn[11])
{
    UINT8 sum = 0;
    for (int i = 0; i < 11; i++)
        sum = (UINT8)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + sfn[i]);
    return sum;
}

static void lfn_extract(const UINT8 raw[32], CHAR16 out[13])
{
    static const UINT8 pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    for (UINTN i = 0; i < ARRAY_SIZE(pos); i++)
        out[i] = rd16(raw + pos[i]);
}

static void sfn_name(const UINT8 raw[11], CHAR16 out[13], UINTN *out_len)
{
    UINTN base = 8, ext = 3, n = 0;
    while (base && raw[base - 1] == ' ')
        base--;
    while (ext && raw[8 + ext - 1] == ' ')
        ext--;
    for (UINTN i = 0; i < base; i++)
        out[n++] = raw[i] == 0x05 ? 0xE5 : raw[i];
    if (ext) {
        out[n++] = '.';
        for (UINTN i = 0; i < ext; i++)
            out[n++] = raw[8 + i];
    }
    out[n] = 0;
    *out_len = n;
}

static int name_equal16(const fat_entry_t *entry, const CHAR16 *name, UINTN length)
{
    if (entry->name_len != length)
        return 0;
    for (UINTN i = 0; i < length; i++)
        if (fold16(entry->name[i]) != fold16(name[i]))
            return 0;
    return 1;
}

static EFI_STATUS validate_fat_name(const CHAR16 *name, UINTN length)
{
    if (!length || length > FAT_MAX_NAME ||
        (length == 1 && name[0] == '.') ||
        (length == 2 && name[0] == '.' && name[1] == '.') ||
        name[length - 1] == '.' || name[length - 1] == ' ')
        return EFI_INVALID_PARAMETER;
    for (UINTN i = 0; i < length; i++) {
        CHAR16 c = name[i];
        if (!c || c < 0x20 || c == '"' || c == '*' || c == '/' ||
            c == ':' || c == '<' || c == '>' || c == '?' ||
            c == '\\' || c == '|')
            return EFI_INVALID_PARAMETER;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS fat_dir_next(fat_volume_t *v, fat_entry_t *dir, UINT64 *position,
                               fat_entry_t *out)
{
    CHAR16 lfn[FAT_MAX_NAME + 1] = { 0 };
    UINTN lfn_length = 0, sequence = 0;
    UINT8 checksum = 0;
    UINT64 lfn_start = 0;
    BOOLEAN lfn_valid = FALSE;

    for (UINT64 n = 0; n < FAT_MAX_CHAIN * v->cluster_bytes / 32; n++) {
        UINT8 raw[32];
        EFI_STATUS st = dir_io(v, dir, *position, sizeof(raw), raw, FALSE);
        UINT64 this_position = *position;
        UINTN slash;

        if (st == EFI_NOT_FOUND)
            return st;
        if (EFI_ERROR(st))
            return st;
        *position += sizeof(raw);
        if (raw[0] == 0)
            return EFI_NOT_FOUND;
        if (raw[0] == 0xE5) {
            lfn_valid = FALSE;
            continue;
        }
        if (raw[11] == FAT_ATTR_LFN) {
            UINT8 ord = raw[0], seq = ord & 0x3F;
            CHAR16 chars[13];
            if (ord & 0x40) {
                if (seq < 1 || seq > 20) {
                    lfn_valid = FALSE;
                    continue;
                }
                lfn_valid = TRUE;
                sequence = seq;
                checksum = raw[13];
                lfn_start = this_position;
                memset(lfn, 0, sizeof(lfn));
            } else if (!lfn_valid || seq != sequence - 1 || raw[13] != checksum) {
                lfn_valid = FALSE;
                continue;
            } else {
                sequence--;
            }
            lfn_extract(raw, chars);
            for (UINTN i = 0; i < ARRAY_SIZE(chars); i++) {
                UINTN index = (seq - 1) * ARRAY_SIZE(chars) + i;
                if (index <= FAT_MAX_NAME)
                    lfn[index] = chars[i];
            }
            continue;
        }
        if (raw[11] & FAT_ATTR_VOLUME) {
            lfn_valid = FALSE;
            continue;
        }
        memset(out, 0, sizeof(*out));
        out->parent_cluster = dir->cluster;
        out->slot = this_position;
        out->lfn_slot = lfn_valid && sequence == 1 && checksum == fat_sfn_checksum(raw) ?
                        lfn_start : this_position;
        BOOLEAN long_name = lfn_valid && sequence == 1 && checksum == fat_sfn_checksum(raw);
        if (long_name) {
            while (lfn_length <= FAT_MAX_NAME && lfn[lfn_length] && lfn[lfn_length] != 0xFFFF)
                lfn_length++;
            long_name = lfn_length <= FAT_MAX_NAME;   /* longer: malformed, use the short name */
        }
        if (long_name) {
            out->name_len = lfn_length;
            memcpy(out->name, lfn, out->name_len * sizeof(CHAR16));
        } else {
            sfn_name(raw, out->name, &out->name_len);
        }
        out->name[out->name_len] = 0;
        out->cluster = raw_cluster(v, raw);
        reset_chain_cursor(out);
        out->size = rd32(raw + 28);
        out->attr = raw[11];
        out->directory = (raw[11] & FAT_ATTR_DIRECTORY) != 0;
        lfn_valid = FALSE;
        slash = 0;
        for (UINTN i = 0; i < out->name_len; i++)
            slash += out->name[i] == '\\' || out->name[i] == '/';
        if (slash || (out->name_len == 1 && out->name[0] == '.') ||
            (out->name_len == 2 && out->name[0] == '.' && out->name[1] == '.'))
            continue;
        return EFI_SUCCESS;
    }
    return EFI_VOLUME_CORRUPTED;
}

static EFI_STATUS fat_dir_lookup(fat_volume_t *v, fat_entry_t *dir, const CHAR16 *name,
                                 UINTN length, fat_entry_t *out)
{
    UINT64 position = 0;

    for (;;) {
        fat_entry_t entry;
        EFI_STATUS st = fat_dir_next(v, dir, &position, &entry);
        if (st == EFI_NOT_FOUND)
            return st;
        if (EFI_ERROR(st))
            return st;
        if (name_equal16(&entry, name, length)) {
            *out = entry;
            return EFI_SUCCESS;
        }
    }
}

/* Location of a directory; its name and slot are only right for the root (cluster 0). */
static void dir_at(fat_volume_t *v, UINT32 cluster, fat_entry_t *entry)
{
    memset(entry, 0, sizeof(*entry));
    entry->directory = TRUE;
    entry->cluster = cluster ? cluster : v->root_cluster;
    entry->fixed_root = !entry->cluster;
    entry->attr = FAT_ATTR_DIRECTORY;
    entry->slot = ~0ULL;
    reset_chain_cursor(entry);
}

static void root_entry(fat_volume_t *v, fat_entry_t *entry)
{
    dir_at(v, 0, entry);
}

/* Replaces the location in dir with the one its ".." entry names. */
static EFI_STATUS dir_up(fat_volume_t *v, fat_entry_t *dir)
{
    UINT32 cluster = 0;

    if (dir->cluster != v->root_cluster) {
        UINT8 raw[32];
        EFI_STATUS st = dir_io(v, dir, 32, sizeof(raw), raw, FALSE);
        if (EFI_ERROR(st))
            return st;
        if (memcmp(raw, "..         ", 11) || !(raw[11] & FAT_ATTR_DIRECTORY))
            return EFI_VOLUME_CORRUPTED;
        cluster = raw_cluster(v, raw);
    }
    dir_at(v, cluster, dir);     /* 0 is the root */
    return EFI_SUCCESS;
}

/* The full entry, so that all paths to a directory find the same open node. */
static EFI_STATUS parent_entry(fat_volume_t *v, const fat_entry_t *directory, fat_entry_t *parent)
{
    fat_entry_t dir = *directory;
    UINT64 position = 0;
    UINT32 cluster;
    EFI_STATUS st = dir_up(v, &dir);

    cluster = dir.cluster;
    if (!EFI_ERROR(st) && cluster == v->root_cluster) {
        *parent = dir;
        return EFI_SUCCESS;
    }
    if (!EFI_ERROR(st))
        st = dir_up(v, &dir);
    while (!EFI_ERROR(st)) {
        st = fat_dir_next(v, &dir, &position, parent);
        if (!EFI_ERROR(st) && parent->directory && parent->cluster == cluster)
            break;
    }
    return st;
}

static EFI_STATUS commit_entry(fat_volume_t *v, fat_entry_t *entry)
{
    UINT8 raw[32];
    fat_entry_t dir;
    EFI_STATUS st;

    dir_at(v, entry->parent_cluster, &dir);
    st = fat_sync(v);
    if (!EFI_ERROR(st))
        st = dir_io(v, &dir, entry->slot, sizeof(raw), raw, FALSE);
    if (EFI_ERROR(st))
        return st;
    raw[11] = entry->attr;
    wr16(raw + 26, (UINT16)entry->cluster);
    if (v->fat_bits == 32)
        wr16(raw + 20, (UINT16)(entry->cluster >> 16));
    wr32(raw + 28, entry->directory ? 0 : (UINT32)MIN(entry->size, 0xFFFFFFFFULL));
    return dir_io(v, &dir, entry->slot, sizeof(raw), raw, TRUE);
}

static EFI_STATUS mark_entry_deleted(fat_volume_t *v, fat_entry_t *entry)
{
    fat_entry_t dir;
    UINT8 dead = 0xE5;
    EFI_STATUS st;

    dir_at(v, entry->parent_cluster, &dir);
    for (UINT64 off = entry->lfn_slot; off <= entry->slot; off += 32) {
        st = dir_io(v, &dir, off, 1, &dead, TRUE);
        if (EFI_ERROR(st))
            return st;
    }
    return EFI_SUCCESS;
}

static int char_allowed_sfn(CHAR16 c)
{
    if (c >= 'a' && c <= 'z')
        return c - 32;
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
        c == '!' || c == '#' || c == '$' || c == '%' || c == '&' ||
        c == '\'' || c == '(' || c == ')' || c == '-' || c == '@' ||
        c == '^' || c == '_' || c == '`' || c == '{' || c == '}' || c == '~')
        return c;
    return '_';
}

static void make_sfn(const CHAR16 *name, UINTN length, UINT32 serial, UINT8 out[11])
{
    CHAR16 base[16] = { 0 }, ext[8] = { 0 };
    UINTN bn = 0, en = 0, dot = length;
    CHAR16 digit[10];
    UINTN dn = 0;
    UINT32 x = serial ? serial : 1;

    memset(out, ' ', 11);
    for (UINTN i = 0; i < length; i++)
        if (name[i] == '.')
            dot = i;
    for (UINTN i = 0; i < dot && bn < 8; i++)
        if (name[i] && name[i] != '.')
            base[bn++] = char_allowed_sfn(name[i]);
    if (dot < length) {
        for (UINTN i = dot + 1; i < length && en < 3; i++)
            ext[en++] = char_allowed_sfn(name[i]);
    }
    if (!bn)
        base[bn++] = '_';
    while (x) {
        digit[dn++] = (CHAR16)('0' + x % 10);
        x /= 10;
    }
    if (!dn)
        digit[dn++] = '1';
    if (bn > 6 - dn)
        bn = 6 - dn;
    for (UINTN i = 0; i < bn; i++)
        out[i] = (UINT8)base[i];
    out[bn++] = '~';
    while (dn)
        out[bn++] = (UINT8)digit[--dn];
    for (UINTN i = 0; i < en; i++)
        out[8 + i] = (UINT8)ext[i];
}

static EFI_STATUS sfn_available(fat_volume_t *v, fat_entry_t *dir, const UINT8 sfn[11])
{
    UINT64 position = 0;

    for (;;) {
        UINT8 raw[32];
        EFI_STATUS st = dir_io(v, dir, position, sizeof(raw), raw, FALSE);
        if (st == EFI_NOT_FOUND)
            return EFI_SUCCESS;
        if (EFI_ERROR(st))
            return st;
        if (!raw[0])
            return EFI_SUCCESS;
        if (raw[0] != 0xE5 && raw[11] != FAT_ATTR_LFN && !memcmp(raw, sfn, 11))
            return EFI_ALREADY_STARTED;
        position += sizeof(raw);
    }
}

static EFI_STATUS dir_extend(fat_volume_t *v, fat_entry_t *dir)
{
    UINT32 last = dir->cluster, next = 0, added;
    EFI_STATUS st;

    if (dir->fixed_root)
        return EFI_VOLUME_FULL;
    if (!last)
        return EFI_VOLUME_CORRUPTED;
    for (UINTN i = 0; i < FAT_MAX_CHAIN; i++) {
        st = fat_next(v, last, &next);
        if (EFI_ERROR(st))
            return st;
        if (!next)
            break;
        last = next;
    }
    st = fat_alloc(v, &added);
    if (EFI_ERROR(st))
        return st;
    st = zero_cluster(v, added);
    if (!EFI_ERROR(st))
        st = fat_sync(v);
    if (!EFI_ERROR(st))
        st = fat_set(v, last, added);
    if (EFI_ERROR(st))
        fat_set(v, added, 0);
    return st;
}

/* Every slot after the first 0x00 is free, whatever it holds. */
static EFI_STATUS find_free_slots(fat_volume_t *v, fat_entry_t *dir, UINTN slots, UINT64 *start)
{
    UINT64 position = 0;
    UINTN run = 0;
    BOOLEAN end = FALSE;
    UINT8 mark;
    EFI_STATUS st;

    while (run < slots) {
        if (position >= FAT_MAX_DIR_BYTES)
            return EFI_VOLUME_FULL;
        st = dir_io(v, dir, position, 1, &mark, FALSE);
        if (st == EFI_NOT_FOUND) {
            st = dir_extend(v, dir);
            if (EFI_ERROR(st))
                return st;
            continue;
        }
        if (EFI_ERROR(st))
            return st;
        if (!mark)
            end = TRUE;
        run = end || mark == 0xE5 ? run + 1 : 0;
        position += 32;
    }
    *start = position - (UINT64)slots * 32;
    if (!end)
        return EFI_SUCCESS;
    /* The run replaces the end marker: put a new one after it first. */
    st = dir_io(v, dir, position, 1, &mark, FALSE);
    if (!EFI_ERROR(st) && mark) {
        mark = 0;
        st = dir_io(v, dir, position, 1, &mark, TRUE);
    }
    return st == EFI_NOT_FOUND ? EFI_SUCCESS : st;
}

static EFI_STATUS write_dir_slots(fat_volume_t *v, fat_entry_t *parent, UINT64 start,
                                  const CHAR16 *name, UINTN name_len, fat_entry_t *entry,
                                  const UINT8 short_name[11])
{
    UINTN name_slots = (name_len + 12) / 13;
    EFI_STATUS st = fat_sync(v);

    if (EFI_ERROR(st))
        return st;
    for (UINTN seq = name_slots; seq; seq--) {
        static const UINT8 offsets[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
        UINT8 raw[32];
        UINT64 off = start + (UINT64)(name_slots - seq) * 32;
        memset(raw, 0xFF, sizeof(raw));
        raw[0] = (UINT8)(seq | (seq == name_slots ? 0x40 : 0));
        raw[11] = FAT_ATTR_LFN;
        raw[12] = 0;
        raw[13] = fat_sfn_checksum(short_name);
        raw[26] = raw[27] = 0;
        for (UINTN i = 0; i < ARRAY_SIZE(offsets); i++) {
            UINTN index = (seq - 1) * 13 + i;
            CHAR16 c = index < name_len ? name[index] : index == name_len ? 0 : 0xFFFF;
            wr16(raw + offsets[i], c);
        }
        st = dir_io(v, parent, off, sizeof(raw), raw, TRUE);
        if (EFI_ERROR(st))
            return st;
    }
    {
        UINT8 raw[32] = { 0 };
        memcpy(raw, short_name, 11);
        raw[11] = entry->attr;
        wr16(raw + 26, (UINT16)entry->cluster);
        if (v->fat_bits == 32)
            wr16(raw + 20, (UINT16)(entry->cluster >> 16));
        wr32(raw + 28, entry->directory ? 0 : (UINT32)MIN(entry->size, 0xFFFFFFFFULL));
        entry->parent_cluster = parent->cluster;
        entry->lfn_slot = start;
        entry->slot = start + (UINT64)name_slots * 32;
        st = dir_io(v, parent, entry->slot, sizeof(raw), raw, TRUE);
    }
    return st;
}

static EFI_STATUS create_dir_entry(fat_volume_t *v, fat_entry_t *parent, const CHAR16 *name,
                                   UINTN name_len, BOOLEAN directory, fat_entry_t *entry)
{
    UINT8 short_name[11];
    UINT64 start;
    UINTN slots;
    EFI_STATUS st;

    EFI_STATUS name_status = validate_fat_name(name, name_len);
    if (EFI_ERROR(name_status))
        return name_status;
    for (UINTN serial = 1; serial < 10000; serial++) {
        make_sfn(name, name_len, (UINT32)serial, short_name);
        st = sfn_available(v, parent, short_name);
        if (st == EFI_SUCCESS)
            break;
        if (st != EFI_ALREADY_STARTED)
            return st;
        if (serial == 9999)
            return EFI_VOLUME_FULL;
    }
    slots = (name_len + 12) / 13 + 1;
    st = find_free_slots(v, parent, slots, &start);
    if (EFI_ERROR(st))
        return st;
    memset(entry, 0, sizeof(*entry));
    entry->directory = directory;
    entry->attr = directory ? FAT_ATTR_DIRECTORY : FAT_ATTR_ARCHIVE;
    entry->name_len = name_len;
    memcpy(entry->name, name, name_len * sizeof(CHAR16));
    entry->name[name_len] = 0;
    if (directory) {
        UINT8 raw[32] = { 0 };
        st = fat_alloc(v, &entry->cluster);
        if (EFI_ERROR(st))
            return st;
        st = zero_cluster(v, entry->cluster);
        if (!EFI_ERROR(st)) {
            memcpy(raw, ".          ", 11);
            raw[11] = FAT_ATTR_DIRECTORY;
            wr16(raw + 26, (UINT16)entry->cluster);
            if (v->fat_bits == 32)
                wr16(raw + 20, (UINT16)(entry->cluster >> 16));
            st = disk_write(v, cluster_offset(v, entry->cluster), sizeof(raw), raw);
        }
        if (!EFI_ERROR(st)) {
            /* The root is always cluster 0 here. */
            UINT32 up = parent->cluster == v->root_cluster ? 0 : parent->cluster;
            memset(raw, 0, sizeof(raw));
            memcpy(raw, "..         ", 11);
            raw[11] = FAT_ATTR_DIRECTORY;
            wr16(raw + 26, (UINT16)up);
            wr16(raw + 20, (UINT16)(up >> 16));
            st = disk_write(v, cluster_offset(v, entry->cluster) + 32, sizeof(raw), raw);
        }
        if (EFI_ERROR(st)) {
            fat_free_chain(v, entry->cluster);
            return st;
        }
    }
    reset_chain_cursor(entry);
    st = write_dir_slots(v, parent, start, name, name_len, entry, short_name);
    if (EFI_ERROR(st) && directory)
        fat_free_chain(v, entry->cluster);
    return st;
}

static EFI_STATUS set_file_size(fat_volume_t *v, fat_entry_t *entry, UINT64 size, UINT64 zero_to)
{
    UINT64 old_clusters = div_up_u64(entry->size, v->cluster_bytes);
    UINT64 clusters = div_up_u64(size, v->cluster_bytes), old_size = entry->size;
    UINT32 first = entry->cluster;
    EFI_STATUS st;

    if (size > 0xFFFFFFFFULL)
        return EFI_VOLUME_FULL;
    if (clusters < old_clusters) {
        /* The directory entry must stop using the clusters before they are freed. */
        entry->size = size;
        if (!clusters)
            entry->cluster = 0;
        st = commit_entry(v, entry);
        if (EFI_ERROR(st)) {
            entry->size = old_size;
            entry->cluster = first;
            return st;
        }
        reset_chain_cursor(entry);
        return fat_truncate_chain(v, first, clusters);
    }
    if (clusters > old_clusters) {
        st = fat_ensure_chain(v, entry, clusters);
        if (EFI_ERROR(st))
            return st;
    }
    if (entry->size < zero_to) {
        UINT64 gap = entry->size;
        while (gap < zero_to) {
            UINT64 pos = gap;
            UINTN n = (UINTN)MIN((UINT64)sizeof(g_zeros), zero_to - gap);
            st = fat_chain_io(v, entry, pos, &n, g_zeros, TRUE);
            if (EFI_ERROR(st))
                return st;
            gap += n;
            if (!n)
                return EFI_VOLUME_CORRUPTED;
        }
    }
    if (size == old_size)
        return EFI_SUCCESS;
    entry->size = size;
    st = commit_entry(v, entry);
    if (EFI_ERROR(st))
        entry->size = old_size;
    return st;
}

static EFI_STATUS validate_resize(fat_volume_t *v, const fat_entry_t *entry, UINT64 size)
{
    UINT64 old_clusters = div_up_u64(entry->size, v->cluster_bytes);
    UINT64 clusters = div_up_u64(size, v->cluster_bytes);
    UINT32 cluster = entry->cluster;
    UINT64 seen = 0;
    EFI_STATUS st;

    if (size > 0xFFFFFFFFULL || entry->directory)
        return EFI_VOLUME_FULL;
    while (cluster && seen < old_clusters) {
        st = fat_next(v, cluster, &cluster);
        if (EFI_ERROR(st))
            return st;
        seen++;
    }
    if (seen != old_clusters)
        return EFI_VOLUME_CORRUPTED;
    if (clusters > old_clusters) {
        st = fat_count_free(v);
        if (EFI_ERROR(st))
            return st;
        if (clusters - old_clusters > v->free_clusters)
            return EFI_VOLUME_FULL;
    }
    return EFI_SUCCESS;
}

static EFI_STATUS validate_rename(fat_volume_t *v, const fat_entry_t *entry,
                                  const CHAR16 *name, UINTN length)
{
    fat_entry_t parent, existing;
    EFI_STATUS st = validate_fat_name(name, length);

    if (EFI_ERROR(st))
        return st;
    dir_at(v, entry->parent_cluster, &parent);
    st = fat_dir_lookup(v, &parent, name, length, &existing);
    if (st == EFI_NOT_FOUND)
        return EFI_SUCCESS;
    if (EFI_ERROR(st))
        return st;
    return existing.slot == entry->slot ? EFI_SUCCESS : EFI_ALREADY_STARTED;
}

static EFI_STATUS fat_rename(fat_volume_t *v, fat_entry_t *entry, const CHAR16 *name, UINTN length)
{
    fat_entry_t old = *entry, parent, new_entry = *entry;
    UINT8 short_name[11];
    UINT64 start;
    EFI_STATUS st;

    dir_at(v, entry->parent_cluster, &parent);
    for (UINTN serial = 1; serial < 10000; serial++) {
        make_sfn(name, length, (UINT32)serial, short_name);
        st = sfn_available(v, &parent, short_name);
        if (!st)
            break;
        if (st != EFI_ALREADY_STARTED)
            return st;
        if (serial == 9999)
            return EFI_VOLUME_FULL;
    }
    st = find_free_slots(v, &parent, (length + 12) / 13 + 1, &start);
    if (EFI_ERROR(st))
        return st;
    new_entry.name_len = length;
    memcpy(new_entry.name, name, length * sizeof(CHAR16));
    new_entry.name[length] = 0;
    st = write_dir_slots(v, &parent, start, name, length, &new_entry, short_name);
    if (EFI_ERROR(st))
        return st;
    st = mark_entry_deleted(v, &old);
    if (EFI_ERROR(st)) {
        mark_entry_deleted(v, &new_entry);
        return st;
    }
    *entry = new_entry;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI fat_file_open(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **NewHandle,
                                       CHAR16 *FileName, UINT64 OpenMode, UINT64 Attributes);
static EFI_STATUS EFIAPI fat_file_close(EFI_FILE_PROTOCOL *This);
static EFI_STATUS EFIAPI fat_file_delete(EFI_FILE_PROTOCOL *This);
static EFI_STATUS EFIAPI fat_file_read(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer);
static EFI_STATUS EFIAPI fat_file_write(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer);
static EFI_STATUS EFIAPI fat_file_get_position(EFI_FILE_PROTOCOL *This, UINT64 *Position);
static EFI_STATUS EFIAPI fat_file_set_position(EFI_FILE_PROTOCOL *This, UINT64 Position);
static EFI_STATUS EFIAPI fat_file_get_info(EFI_FILE_PROTOCOL *This, EFI_GUID *Type,
                                           UINTN *BufferSize, void *Buffer);
static EFI_STATUS EFIAPI fat_file_set_info(EFI_FILE_PROTOCOL *This, EFI_GUID *Type,
                                           UINTN BufferSize, void *Buffer);
static EFI_STATUS EFIAPI fat_file_flush(EFI_FILE_PROTOCOL *This);

static fat_file_t *fat_file_new(fat_volume_t *v, const fat_entry_t *entry, UINT64 mode)
{
    fat_file_t *file = bs_alloc(sizeof(*file));
    fat_node_t *node = v->nodes;

    if (!file)
        return NULL;
    while (node && (node->entry.parent_cluster != entry->parent_cluster ||
                    node->entry.slot != entry->slot))
        node = node->next;
    if (!node) {
        node = bs_alloc(sizeof(*node));
        if (!node) {
            efi_free_pool(file);
            return NULL;
        }
        node->entry = *entry;
        reset_chain_cursor(&node->entry);
        node->next = v->nodes;
        v->nodes = node;
    }
    node->refs++;
    file->magic = FAT_FILE_MAGIC;
    file->volume = v;
    file->node = node;
    file->open_mode = mode;
    file->protocol = (EFI_FILE_PROTOCOL){
        .Revision = FAT_FILE_REVISION,
        .Open = fat_file_open,
        .Close = fat_file_close,
        .Delete = fat_file_delete,
        .Read = fat_file_read,
        .Write = fat_file_write,
        .GetPosition = fat_file_get_position,
        .SetPosition = fat_file_set_position,
        .GetInfo = fat_file_get_info,
        .SetInfo = fat_file_set_info,
        .Flush = fat_file_flush,
    };
    return file;
}

static fat_file_t *fat_file(EFI_FILE_PROTOCOL *protocol)
{
    fat_file_t *file = (fat_file_t *)protocol;
    return file && file->magic == FAT_FILE_MAGIC ? file : NULL;
}

static EFI_STATUS EFIAPI fat_open_volume(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This,
                                         EFI_FILE_PROTOCOL **Root)
{
    fat_volume_t *v = (fat_volume_t *)((UINT8 *)This - offsetof(fat_volume_t, sfs));
    fat_entry_t entry;
    fat_file_t *file;

    if (!Root || This != &v->sfs)
        return EFI_INVALID_PARAMETER;
    *Root = NULL;
    root_entry(v, &entry);
    file = fat_file_new(v, &entry, EFI_FILE_MODE_READ);
    if (!file)
        return EFI_OUT_OF_RESOURCES;
    *Root = &file->protocol;
    return EFI_SUCCESS;
}

static EFI_STATUS open_component(fat_volume_t *v, fat_entry_t *current, const CHAR16 *name,
                                 UINTN length, fat_entry_t *next)
{
    static const CHAR16 dot[] = u".", dotdot[] = u"..";

    if (length == 1 && name[0] == dot[0]) {
        *next = *current;
        return EFI_SUCCESS;
    }
    if (length == 2 && name[0] == dotdot[0] && name[1] == dotdot[1]) {
        fat_entry_t parent;
        EFI_STATUS st = parent_entry(v, current, &parent);
        if (EFI_ERROR(st))
            return st;
        *next = parent;
        return EFI_SUCCESS;
    }
    return fat_dir_lookup(v, current, name, length, next);
}

static EFI_STATUS EFIAPI fat_file_open(EFI_FILE_PROTOCOL *This, EFI_FILE_PROTOCOL **NewHandle,
                                       CHAR16 *FileName, UINT64 OpenMode, UINT64 Attributes)
{
    fat_file_t *base = fat_file(This), *new_file;
    fat_entry_t current, next, parent;
    UINTN pos = 0, length;
    EFI_STATUS st = EFI_SUCCESS;

    if (NewHandle)
        *NewHandle = NULL;
    if (!base || !NewHandle || !FileName)
        return EFI_INVALID_PARAMETER;
    if (OpenMode != EFI_FILE_MODE_READ &&
        OpenMode != (EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE) &&
        OpenMode != (EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE))
        return EFI_INVALID_PARAMETER;
    if ((OpenMode & EFI_FILE_MODE_WRITE) && base->volume->read_only)
        return EFI_WRITE_PROTECTED;
    if (FileName[0] == '\\' || FileName[0] == '/') {
        root_entry(base->volume, &current);
    } else {
        if (!base->node->entry.directory)
            return EFI_NOT_FOUND;
        current = base->node->entry;
    }
    while (FileName[pos] == '\\' || FileName[pos] == '/')
        pos++;
    if (!FileName[pos]) {
        new_file = fat_file_new(base->volume, &current, OpenMode);
        if (!new_file)
            return EFI_OUT_OF_RESOURCES;
        *NewHandle = &new_file->protocol;
        return EFI_SUCCESS;
    }
    for (;;) {
        UINTN start = pos;
        UINTN component_end;
        BOOLEAN trailing_separator;
        while (FileName[pos] && FileName[pos] != '\\' && FileName[pos] != '/')
            pos++;
        length = pos - start;
        component_end = pos;
        while (FileName[pos] == '\\' || FileName[pos] == '/')
            pos++;
        trailing_separator = !FileName[pos] && pos > component_end;
        if (!current.directory)
            return EFI_NOT_FOUND;
        st = open_component(base->volume, &current, FileName + start, length, &next);
        if (st == EFI_NOT_FOUND && !FileName[pos] &&
            (OpenMode & EFI_FILE_MODE_CREATE)) {
            parent = current;
            st = create_dir_entry(base->volume, &parent, FileName + start, length,
                                  (Attributes & EFI_FILE_DIRECTORY) ||
                                  trailing_separator, &next);
            st = fat_finish(base->volume, st);
        }
        if (EFI_ERROR(st))
            return st;
        current = next;
        if (!FileName[pos]) {
            if (trailing_separator && !current.directory)
                return EFI_NOT_FOUND;
            break;
        }
    }
    new_file = fat_file_new(base->volume, &current, OpenMode);
    if (!new_file)
        return EFI_OUT_OF_RESOURCES;
    *NewHandle = &new_file->protocol;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI fat_file_close(EFI_FILE_PROTOCOL *This)
{
    fat_file_t *file = fat_file(This);
    if (!file)
        return EFI_INVALID_PARAMETER;
    file->magic = 0;
    if (!--file->node->refs) {
        fat_node_t **link = &file->volume->nodes;
        while (*link != file->node)
            link = &(*link)->next;
        *link = file->node->next;
        efi_free_pool(file->node);
    }
    return efi_free_pool(file);
}

static EFI_STATUS EFIAPI fat_file_delete(EFI_FILE_PROTOCOL *This)
{
    fat_file_t *file = fat_file(This);
    EFI_STATUS st;

    if (!file)
        return EFI_INVALID_PARAMETER;
    if (!(file->open_mode & EFI_FILE_MODE_WRITE))
        return EFI_WRITE_PROTECTED;
    if (file->volume->read_only || (file->node->entry.attr & FAT_ATTR_READ_ONLY))
        return EFI_WRITE_PROTECTED;
    if (file->node->refs > 1 || !file->node->entry.name_len) {     /* open elsewhere, or root */
        st = EFI_WARN_DELETE_FAILURE;
        goto close;
    }
    if (file->node->entry.directory) {
        fat_entry_t probe;
        UINT64 position = 0;
        do {
            st = fat_dir_next(file->volume, &file->node->entry, &position, &probe);
            if (!EFI_ERROR(st)) {
                st = EFI_WARN_DELETE_FAILURE;
                goto close;
            }
        } while (0);
        if (st != EFI_NOT_FOUND)
            goto close;
    }
    st = mark_entry_deleted(file->volume, &file->node->entry);
    if (!EFI_ERROR(st) && file->node->entry.cluster)
        st = fat_finish(file->volume, fat_free_chain(file->volume, file->node->entry.cluster));
close:
    fat_file_close(This);
    return st;
}

static EFI_STATUS fat_put_info(const fat_entry_t *entry, UINTN *size, void *buffer)
{
    UINTN need = offsetof(EFI_FILE_INFO, FileName) + (entry->name_len + 1) * sizeof(CHAR16);
    EFI_FILE_INFO info;

    if (*size < need) {
        *size = need;
        return EFI_BUFFER_TOO_SMALL;
    }
    if (!buffer)
        return EFI_INVALID_PARAMETER;
    memset(&info, 0, sizeof(info));
    info.Size = need;
    info.FileSize = entry->directory ? 0 : entry->size;
    info.PhysicalSize = entry->size;
    info.Attribute = entry->attr & (FAT_ATTR_READ_ONLY | FAT_ATTR_HIDDEN | FAT_ATTR_SYSTEM |
                                    FAT_ATTR_DIRECTORY | FAT_ATTR_ARCHIVE);
    memcpy(buffer, &info, offsetof(EFI_FILE_INFO, FileName));
    memcpy((UINT8 *)buffer + offsetof(EFI_FILE_INFO, FileName), entry->name,
           (entry->name_len + 1) * sizeof(CHAR16));
    *size = need;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI fat_file_read(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer)
{
    fat_file_t *file = fat_file(This);
    EFI_STATUS st;

    if (!file || !BufferSize)
        return EFI_INVALID_PARAMETER;
    if (file->node->entry.directory) {
        fat_entry_t entry;
        UINT64 old = file->position;
        st = fat_dir_next(file->volume, &file->node->entry, &file->position, &entry);
        if (st == EFI_NOT_FOUND) {
            *BufferSize = 0;
            return EFI_SUCCESS;
        }
        if (EFI_ERROR(st))
            return st;
        st = fat_put_info(&entry, BufferSize, Buffer);
        if (EFI_ERROR(st))
            file->position = old;
        return st;
    }
    if (file->position > file->node->entry.size)
        return EFI_DEVICE_ERROR;
    UINTN n = (UINTN)MIN(*BufferSize, file->node->entry.size - file->position);
    if (n && !Buffer)
        return EFI_INVALID_PARAMETER;
    st = n ? fat_chain_io(file->volume, &file->node->entry, file->position, &n, Buffer, FALSE)
           : EFI_SUCCESS;
    if (!EFI_ERROR(st)) {
        file->position += n;
        *BufferSize = n;
    }
    return st;
}

static EFI_STATUS EFIAPI fat_file_write(EFI_FILE_PROTOCOL *This, UINTN *BufferSize, void *Buffer)
{
    fat_file_t *file = fat_file(This);
    UINT64 end;
    UINTN n, written = 0;
    EFI_STATUS st;

    if (!file || !BufferSize || (*BufferSize && !Buffer))
        return EFI_INVALID_PARAMETER;
    if (!(file->open_mode & EFI_FILE_MODE_WRITE))
        return EFI_WRITE_PROTECTED;
    if (file->node->entry.directory)
        return EFI_UNSUPPORTED;
    if (file->volume->read_only || (file->node->entry.attr & FAT_ATTR_READ_ONLY))
        return EFI_WRITE_PROTECTED;
    if (!*BufferSize)
        return EFI_SUCCESS;
    end = file->position + *BufferSize;
    if (end < file->position || end > 0xFFFFFFFFULL)
        return EFI_VOLUME_FULL;
    st = set_file_size(file->volume, &file->node->entry, MAX(file->node->entry.size, end),
                       MAX(file->node->entry.size, file->position));
    st = fat_finish(file->volume, st);
    if (EFI_ERROR(st))
        return st;
    n = (UINTN)*BufferSize;
    st = fat_chain_io(file->volume, &file->node->entry, file->position, &n, Buffer, TRUE);
    written = n;
    if (!EFI_ERROR(st)) {
        file->position += written;
    }
    *BufferSize = written;
    return st;
}

static EFI_STATUS EFIAPI fat_file_get_position(EFI_FILE_PROTOCOL *This, UINT64 *Position)
{
    fat_file_t *file = fat_file(This);
    if (!file || !Position)
        return EFI_INVALID_PARAMETER;
    if (file->node->entry.directory)
        return EFI_UNSUPPORTED;
    *Position = file->position;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI fat_file_set_position(EFI_FILE_PROTOCOL *This, UINT64 Position)
{
    fat_file_t *file = fat_file(This);
    if (!file)
        return EFI_INVALID_PARAMETER;
    if (file->node->entry.directory) {
        if (Position)
            return EFI_UNSUPPORTED;
        file->position = 0;
        return EFI_SUCCESS;
    }
    file->position = Position == ~0ULL ? file->node->entry.size : Position;
    return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI fat_file_get_info(EFI_FILE_PROTOCOL *This, EFI_GUID *Type,
                                           UINTN *BufferSize, void *Buffer)
{
    fat_file_t *file = fat_file(This);
    if (!file || !Type || !BufferSize)
        return EFI_INVALID_PARAMETER;
    if (guid_eq(Type, &gFileInfoGuid))
        return fat_put_info(&file->node->entry, BufferSize, Buffer);
    if (guid_eq(Type, &gFsInfoGuid)) {
        EFI_FILE_SYSTEM_INFO info;
        UINTN need = offsetof(EFI_FILE_SYSTEM_INFO, VolumeLabel) +
                     (file->volume->label_len + 1) * sizeof(CHAR16);
        EFI_STATUS st;
        if (*BufferSize < need) {
            *BufferSize = need;
            return EFI_BUFFER_TOO_SMALL;
        }
        if (!Buffer)
            return EFI_INVALID_PARAMETER;
        st = fat_count_free(file->volume);
        if (EFI_ERROR(st))
            return st;
        memset(&info, 0, sizeof(info));
        info.Size = need;
        info.ReadOnly = file->volume->read_only;
        info.VolumeSize = file->volume->cluster_bytes * file->volume->cluster_count;
        info.FreeSpace = file->volume->free_clusters * file->volume->cluster_bytes;
        info.BlockSize = file->volume->cluster_bytes;
        memcpy(Buffer, &info, offsetof(EFI_FILE_SYSTEM_INFO, VolumeLabel));
        memcpy((UINT8 *)Buffer + offsetof(EFI_FILE_SYSTEM_INFO, VolumeLabel), file->volume->label,
               (file->volume->label_len + 1) * sizeof(CHAR16));
        *BufferSize = need;
        return EFI_SUCCESS;
    }
    if (guid_eq(Type, &gFsLabelGuid)) {
        UINTN need = (file->volume->label_len + 1) * sizeof(CHAR16);
        if (*BufferSize < need) {
            *BufferSize = need;
            return EFI_BUFFER_TOO_SMALL;
        }
        if (!Buffer)
            return EFI_INVALID_PARAMETER;
        memcpy(Buffer, file->volume->label, need);
        *BufferSize = need;
        return EFI_SUCCESS;
    }
    return EFI_UNSUPPORTED;
}

static EFI_STATUS EFIAPI fat_file_set_info(EFI_FILE_PROTOCOL *This, EFI_GUID *Type,
                                           UINTN BufferSize, void *Buffer)
{
    fat_file_t *file = fat_file(This);
    EFI_FILE_INFO *info = Buffer;
    UINT64 attrs;
    UINTN available, length = 0;
    BOOLEAN resize, rename;
    EFI_STATUS st;

    if (!file || !Type || !Buffer || BufferSize < offsetof(EFI_FILE_INFO, FileName))
        return EFI_INVALID_PARAMETER;
    if (!guid_eq(Type, &gFileInfoGuid))
        return EFI_UNSUPPORTED;
    if (!(file->open_mode & EFI_FILE_MODE_WRITE) || file->volume->read_only)
        return EFI_WRITE_PROTECTED;
    if (!file->node->entry.name_len)       /* the root has no directory entry */
        return EFI_ACCESS_DENIED;
    if (info->Size < offsetof(EFI_FILE_INFO, FileName) + sizeof(CHAR16) || info->Size > BufferSize)
        return EFI_INVALID_PARAMETER;
    attrs = info->Attribute & (FAT_ATTR_READ_ONLY | FAT_ATTR_HIDDEN |
                               FAT_ATTR_SYSTEM | FAT_ATTR_DIRECTORY |
                               FAT_ATTR_ARCHIVE);
    if ((attrs & FAT_ATTR_DIRECTORY) != (file->node->entry.directory ? FAT_ATTR_DIRECTORY : 0) ||
        (file->node->entry.directory && info->FileSize))
        return EFI_INVALID_PARAMETER;
    available = (info->Size - offsetof(EFI_FILE_INFO, FileName)) / sizeof(CHAR16);
    while (length < available && info->FileName[length])
        length++;
    if (length == available)
        return EFI_INVALID_PARAMETER;
    rename = length && (length != file->node->entry.name_len ||
                        memcmp(info->FileName, file->node->entry.name, length * 2));
    resize = !file->node->entry.directory && info->FileSize != file->node->entry.size;
    if (rename) {
        st = validate_rename(file->volume, &file->node->entry, info->FileName, length);
        if (EFI_ERROR(st))
            return st;
    }
    if (resize) {
        st = validate_resize(file->volume, &file->node->entry, info->FileSize);
        if (EFI_ERROR(st))
            return st;
    }
    if (rename) {
        st = fat_rename(file->volume, &file->node->entry, info->FileName, length);
        st = fat_finish(file->volume, st);
        if (EFI_ERROR(st))
            return st;
    }
    if (resize) {
        st = set_file_size(file->volume, &file->node->entry, info->FileSize, info->FileSize);
        st = fat_finish(file->volume, st);
        if (EFI_ERROR(st))
            return st;
    }
    file->node->entry.attr = (UINT8)attrs;
    st = commit_entry(file->volume, &file->node->entry);
    return st;
}

static EFI_STATUS EFIAPI fat_file_flush(EFI_FILE_PROTOCOL *This)
{
    fat_file_t *file = fat_file(This);
    if (!file)
        return EFI_INVALID_PARAMETER;
    EFI_STATUS st = fat_sync(file->volume);
    return EFI_ERROR(st) ? st : file->volume->block->FlushBlocks(file->volume->block);
}

static void label_from_vbr(const UINT8 *vbr, UINT32 fat_bits, fat_volume_t *v)
{
    const UINT8 *p = vbr + (fat_bits == 32 ? 71 : 43);
    UINTN n = 11;
    while (n && (p[n - 1] == ' ' || !p[n - 1]))
        n--;
    for (UINTN i = 0; i < n; i++)
        v->label[i] = p[i];
    if (!n) {
        static const CHAR16 fat[] = u"FAT";
        memcpy(v->label, fat, sizeof(fat));
        v->label_len = 3;
    } else {
        v->label_len = n;
    }
    v->label[v->label_len] = 0;
}

EFI_STATUS fat_sfs_install(EFI_HANDLE handle, EFI_BLOCK_IO_PROTOCOL *block, EFI_DISK_IO_PROTOCOL *disk)
{
    UINT8 sector[4096];
    fat_volume_t *v;
    UINT32 bytes, spc, reserved, fats, roots, sectors16, fat16, sectors32, fat32;
    UINT64 total, fat_sectors, data_sectors, root_sectors, clusters, data_sector, required;
    UINT16 flags;
    EFI_STATUS st;

    if (!handle_valid(handle) || !block || !block->Media || !disk || volume_of(handle))
        return EFI_INVALID_PARAMETER;
    if (block->Media->BlockSize > sizeof(sector))
        return EFI_UNSUPPORTED;
    st = disk->ReadDisk(disk, block->Media->MediaId, 0, 512, sector);
    if (EFI_ERROR(st))
        return st;
    if (sector[510] != 0x55 || sector[511] != 0xAA ||
        !memcmp(sector + 3, "EXFAT   ", 8))
        return EFI_NOT_FOUND;
    bytes = rd16(sector + 11);
    spc = sector[13];
    reserved = rd16(sector + 14);
    fats = sector[16];
    roots = rd16(sector + 17);
    sectors16 = rd16(sector + 19);
    fat16 = rd16(sector + 22);
    sectors32 = rd32(sector + 32);
    fat32 = rd32(sector + 36);
    total = sectors16 ? sectors16 : sectors32;
    if (bytes < 512 || bytes > sizeof(sector) || !pow2_u32(bytes) ||
        bytes != block->Media->BlockSize || !spc || !pow2_u32(spc) ||
        !reserved || !fats || fats > 4 || !total)
        return EFI_NOT_FOUND;
    fat_sectors = fat16 ? fat16 : fat32;
    if (!fat_sectors)
        return EFI_NOT_FOUND;
    root_sectors = div_up_u64((UINT64)roots * 32, bytes);
    data_sector = reserved + (UINT64)fats * fat_sectors + root_sectors;
    if (data_sector >= total)
        return EFI_NOT_FOUND;
    data_sectors = total - data_sector;
    clusters = data_sectors / spc;
    v = bs_alloc(sizeof(*v));
    if (!v)
        return EFI_OUT_OF_RESOURCES;
    v->handle = handle;
    v->block = block;
    v->disk = disk;
    v->sfs.Revision = 0x00010000ULL;
    v->sfs.OpenVolume = fat_open_volume;
    v->media_id = block->Media->MediaId;
    v->bytes_per_sector = bytes;
    v->reserved_sectors = reserved;
    v->fat_count = fats;
    v->fat_sectors = (UINT32)fat_sectors;
    v->fat_bytes = fat_sectors * bytes;
    v->root_sector = reserved + (UINT64)fats * fat_sectors;
    v->root_bytes = root_sectors * bytes;
    v->data_sector = data_sector;
    v->cluster_bytes = (UINT64)bytes * spc;
    v->cluster_count = clusters;
    v->max_cluster = clusters + 1;
    v->next_free = 2;
    v->free_clusters = ~0ULL;
    v->read_only = block->Media->ReadOnly;
    /* The layout tells FAT32 apart: small FAT32 volumes have few clusters. */
    if (fat16) {
        v->fat_bits = clusters < 4085 ? 12 : 16;
        if (clusters >= 65525)
            goto unsupported;
    } else {
        v->fat_bits = 32;
        v->root_cluster = rd32(sector + 44);
        v->fsinfo_sector = rd16(sector + 48);
        if (v->fsinfo_sector >= reserved)
            v->fsinfo_sector = 0;
        if (v->root_cluster < 2 || v->root_cluster > v->max_cluster)
            goto unsupported;
    }
    if ((v->fat_bits == 32) != !roots)
        goto unsupported;
    if (v->fat_bits == 32) {
        flags = rd16(sector + 40);
        v->active_fat = flags & 0x80 ? flags & 0x0F : 0;
        v->mirror_fats = !(flags & 0x80);
        if (v->active_fat >= fats)
            goto unsupported;
    } else {
        v->active_fat = 0;
        v->mirror_fats = TRUE;
    }
    required = v->fat_bits == 12 ? ((v->cluster_count + 2) * 3 + 1) / 2
                                : (v->cluster_count + 2) * (v->fat_bits / 8);
    if (required > v->fat_bytes)
        goto unsupported;
    if (block->Media->LastBlock == ~0ULL || block->Media->LastBlock + 1 < total)
        goto unsupported;
    label_from_vbr(sector, v->fat_bits, v);
    st = efi_install_protocol(&handle, (EFI_GUID *)&gSfsGuid, 0, &v->sfs);
    if (EFI_ERROR(st)) {
        efi_free_pool(v);
        return st;
    }
    v->handle = handle;
    v->next = g_fat_volumes;
    g_fat_volumes = v;
    BOOT_INFO("fat: mounted %pW on handle %p (%u-bit, %lu MiB, %s)\n",
              v->label, handle, v->fat_bits,
              (v->cluster_bytes * v->cluster_count) >> 20, v->read_only ? "read-only" : "read-write");
    return EFI_SUCCESS;

unsupported:
    efi_free_pool(v);
    return EFI_NOT_FOUND;
}

EFI_STATUS fat_sfs_uninstall(EFI_HANDLE handle)
{
    fat_volume_t **link = &g_fat_volumes;
    fat_volume_t *v;
    EFI_STATUS st;

    while (*link && (*link)->handle != handle)
        link = &(*link)->next;
    if (!(v = *link))
        return EFI_NOT_FOUND;
    if (v->nodes)
        return EFI_ACCESS_DENIED;
    st = efi_uninstall_protocol(handle, (EFI_GUID *)&gSfsGuid, &v->sfs);
    if (EFI_ERROR(st))
        return st;
    *link = v->next;
    return efi_free_pool(v);
}
