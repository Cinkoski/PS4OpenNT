/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * mem.c - UEFI memory map, page allocator and pool allocator.
 *
 * The map is a sorted array of non-overlapping ranges; holes are not
 * reported. Every change bumps the map key.
 */
#include "stub.h"

#define MAX_RANGES  1024        /* LiberNT winload copies at most 2048 descriptors */
#define ATTR_WB     (EFI_MEMORY_UC | EFI_MEMORY_WC | EFI_MEMORY_WT | EFI_MEMORY_WB)

typedef struct {
    UINT64 start, end;
    UINT32 type;
    UINT32 fw;          /* firmware-owned: FreePages() must not release it */
} range_t;

static range_t g_map[MAX_RANGES], g_tmp[MAX_RANGES + 2];
static UINTN g_nmap;
UINT64 g_map_key = 1;

static UINT64 attr_of(UINT32 type)
{
    return type == EfiRuntimeServicesCode || type == EfiRuntimeServicesData ? ATTR_WB | EFI_MEMORY_RUNTIME : ATTR_WB;
}

/*
 * Make [s, e) one range of the given type, splitting and merging neighbours.
 * Fails (map unchanged) only if the result would not fit.
 */
static int set_range(UINT64 s, UINT64 e, UINT32 type, UINT32 fw)
{
    range_t nr = { s, e, type, fw };
    UINTN n = 0, m = 0;
    int done = 0;

    if (s >= e)
        return 0;
    /* At most one old range is split in two, plus the new one: n <= g_nmap + 2. */
    for (UINTN i = 0; i < g_nmap; i++) {
        range_t r = g_map[i];
        if (r.end <= s) {
            g_tmp[n++] = r;
            continue;
        }
        if (r.start >= e) {
            if (!done)
                g_tmp[n++] = nr, done = 1;
            g_tmp[n++] = r;
            continue;
        }
        if (r.start < s) {
            g_tmp[n] = r;
            g_tmp[n++].end = s;
        }
        if (!done)
            g_tmp[n++] = nr, done = 1;
        if (r.end > e) {
            g_tmp[n] = r;
            g_tmp[n++].start = e;
        }
    }
    if (!done)
        g_tmp[n++] = nr;
    for (UINTN i = 0; i < n; i++) {
        range_t *p = m ? &g_tmp[m - 1] : NULL;
        if (p && p->end == g_tmp[i].start && p->type == g_tmp[i].type && p->fw == g_tmp[i].fw)
            p->end = g_tmp[i].end;
        else
            g_tmp[m++] = g_tmp[i];
    }
    if (m > MAX_RANGES)
        return -1;
    memcpy(g_map, g_tmp, m * sizeof(range_t));
    g_nmap = m;
    g_map_key++;
    return 0;
}

/* Is [s, e) completely covered by ranges that are free (want_free) or freeable? */
static int covered(UINT64 s, UINT64 e, int want_free)
{
    UINT64 cur = s;

    for (UINTN i = 0; i < g_nmap && cur < e; i++) {
        const range_t *r = &g_map[i];
        if (r->end <= cur)
            continue;
        if (r->start > cur)
            return 0;                   /* hole */
        if (want_free ? r->type != EfiConventionalMemory : (r->type == EfiConventionalMemory || r->fw))
            return 0;
        cur = r->end;
    }
    return cur >= e;
}

void mm_init(const e820_entry_t *e, UINTN n, UINT64 limit)
{
    for (int pass = 0; pass < 2; pass++) {
        for (UINTN i = 0; i < n; i++) {
            UINT64 s = e[i].addr, end = MIN(e[i].addr + e[i].size, limit);
            UINT32 t;
            if (s >= end || (pass == 0) != (e[i].type == 1))
                continue;
            if (pass == 0) {
                set_range(ALIGN_UP(s, 4096), end & ~0xFFFULL, EfiConventionalMemory, 0);
                continue;
            }
            t = e[i].type == 3 ? EfiACPIReclaimMemory : e[i].type == 4 ? EfiACPIMemoryNVS :
                e[i].type == 5 ? EfiUnusableMemory : EfiReservedMemoryType;
            set_range(s & ~0xFFFULL, ALIGN_UP(end, 4096), t, 1);
        }
    }
    if (covered(0, 4096, 1))
        set_range(0, 4096, EfiBootServicesData, 1);     /* never hand out page 0 */
    set_range(IMAGE_START & ~0xFFFULL, ALIGN_UP((UINT64)(UINTN)_pm_end, 4096), EfiRuntimeServicesCode, 1);
    set_range((UINT64)(UINTN)__bss_start & ~0xFFFULL, ALIGN_UP((UINT64)(UINTN)__bss_end, 4096),
              EfiRuntimeServicesData, 1);
}

void mm_reserve(UINT64 start, UINT64 end, UINT32 type)
{
    set_range(start, end, type, 1);
}

/* Mark only the EfiConventionalMemory parts of [start, end) as type. */
void mm_claim(UINT64 start, UINT64 end, UINT32 type)
{
    for (UINTN i = 0; i < g_nmap; i++) {
        UINT64 s = MAX(g_map[i].start, start), e = MIN(g_map[i].end, end);
        if (g_map[i].type == EfiConventionalMemory && s < e) {
            set_range(s, e, type, 1);
            i = (UINTN)-1;      /* the map changed: rescan */
        }
    }
}

UINT64 mm_conventional_bytes(UINT64 start, UINT64 end)
{
    UINT64 n = 0;

    for (UINTN i = 0; i < g_nmap; i++)
        if (g_map[i].type == EfiConventionalMemory && g_map[i].start < end && g_map[i].end > start)
            n += MIN(g_map[i].end, end) - MAX(g_map[i].start, start);
    return n;
}

static int type_ok(UINT32 t)
{
    if (t >= 0x70000000)
        return 1;
    return t < EfiMaxMemoryType && t != EfiConventionalMemory && t != EfiPersistentMemory &&
           t != EfiUnacceptedMemoryType;
}

/* Highest free block of `size` bytes inside [lo, hi), 0 if none. */
static UINT64 find_free(UINT64 size, UINT64 lo, UINT64 hi)
{
    for (UINTN i = g_nmap; i-- > 0;) {
        const range_t *r = &g_map[i];
        UINT64 s = MAX(r->start, lo), e = MIN(r->end, hi);
        if (r->type == EfiConventionalMemory && e > s && e - s >= size)
            return e - size;
    }
    return 0;
}

UINT64 mm_find_free_avoiding(UINT64 size, const UINT32 *pfn, UINTN n)
{
    for (UINTN i = g_nmap; i-- > 0;) {
        const range_t *r = &g_map[i];
        UINT64 e = r->end;
        if (r->type != EfiConventionalMemory)
            continue;
        while (e - r->start >= size) {
            UINTN lo = 0, hi = n;
            while (lo < hi) {           /* first page at or above e */
                UINTN mid = (lo + hi) / 2;
                if (((UINT64)pfn[mid] << 12) < e)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            if (!lo || ((UINT64)pfn[lo - 1] << 12) < e - size)
                return e - size;
            e = (UINT64)pfn[lo - 1] << 12;
            if (e < r->start)
                break;
        }
    }
    return 0;
}

static UINT64 find_below(UINT64 size, UINT64 hi)
{
    UINT64 a = find_free(size, 0x100000, MIN(hi, 0x100000000ULL));
    if (!a && hi > 0x100000000ULL)
        a = find_free(size, 0x100000000ULL, hi);
    if (!a)
        a = find_free(size, 0x1000, MIN(hi, 0x100000));
    return a;
}

EFI_STATUS mm_alloc_pages(UINT32 how, UINT32 type, UINTN pages, EFI_PHYSICAL_ADDRESS *addr)
{
    UINT64 size = (UINT64)pages << 12, a = 0;

    if (!addr || !type_ok(type) || how > AllocateAddress)
        return EFI_INVALID_PARAMETER;
    if (!pages || pages > (1ULL << 40))
        return how == AllocateAddress ? EFI_NOT_FOUND : EFI_OUT_OF_RESOURCES;
    if (how == AllocateAddress) {
        if (*addr & 0xFFF)
            return EFI_INVALID_PARAMETER;
        if (*addr + size < *addr || !covered(*addr, *addr + size, 1))
            return EFI_NOT_FOUND;
        a = *addr;
    } else {
        UINT64 hi = how == AllocateMaxAddress ? (*addr >= ~0xFFFULL ? ~0xFFFULL : (*addr + 1) & ~0xFFFULL) : ~0xFFFULL;
        /* Keep large unconstrained allocations (e.g. winload RAM disk images)
         * above 4 GiB when possible so < 2 GiB Baikal DMA RAM stays free. */
        if (how == AllocateAnyPages && size >= (128ULL << 20))
            a = find_free(size, 0x100000000ULL, hi);
        if (!a)
            a = find_below(size, hi);
        if (!a)
            return EFI_OUT_OF_RESOURCES;
    }
    if (set_range(a, a + size, type, 0))
        return EFI_OUT_OF_RESOURCES;
    *addr = a;
    return EFI_SUCCESS;
}

EFI_STATUS mm_alloc_pages_high(UINT32 type, UINTN pages, EFI_PHYSICAL_ADDRESS *addr)
{
    UINT64 size = (UINT64)pages << 12, a;

    if (!addr || !type_ok(type))
        return EFI_INVALID_PARAMETER;
    if (!pages || pages > (1ULL << 40))
        return EFI_OUT_OF_RESOURCES;
    /* Prefer >= 2 GiB so < 2 GiB DMA memory stays free for Baikal hardware. */
    a = find_free(size, 0x80000000ULL, ~0xFFFULL);
    if (a) {
        if (set_range(a, a + size, type, 0))
            return EFI_OUT_OF_RESOURCES;
        *addr = a;
        return EFI_SUCCESS;
    }
    return mm_alloc_pages(AllocateAnyPages, type, pages, addr);
}

EFI_STATUS mm_free_pages(EFI_PHYSICAL_ADDRESS addr, UINTN pages)
{
    UINT64 size = (UINT64)pages << 12;

    if (addr & 0xFFF || !pages)
        return EFI_INVALID_PARAMETER;
    if (addr + size < addr || !covered(addr, addr + size, 0))
        return EFI_NOT_FOUND;
    return set_range(addr, addr + size, EfiConventionalMemory, 0) ? EFI_OUT_OF_RESOURCES : EFI_SUCCESS;
}

/*
 * Pool: power-of-two chunks (32..4096 bytes incl. a 16-byte header) carved
 * from 64 KiB arenas of the requested memory type; bigger requests and
 * OEM/OS memory types get whole pages.
 */
#define POOL_MAGIC  0x6C6F6F50U       /* "Pool" */
#define POOL_FREE   0x65657246U       /* "Free" */
#define NCLASS      8
#define BIG         0xFF

typedef struct {
    UINT32 magic, type, cls, pages;
} pool_hdr_t;

static void *g_free[EfiMaxMemoryType][NCLASS];

EFI_STATUS mm_alloc_pool(UINT32 type, UINTN size, void **buf)
{
    UINT32 cls = 0;
    pool_hdr_t *h;
    EFI_PHYSICAL_ADDRESS a;
    EFI_STATUS st;

    if (!buf || !type_ok(type))
        return EFI_INVALID_PARAMETER;
    *buf = NULL;
    if (size > (1ULL << 40))
        return EFI_OUT_OF_RESOURCES;
    while (cls < NCLASS && (32U << cls) < size + sizeof(pool_hdr_t))
        cls++;
    if (cls == NCLASS || type >= EfiMaxMemoryType) {
        UINTN pages = (size + sizeof(pool_hdr_t) + 4095) >> 12;
        st = mm_alloc_pages(AllocateAnyPages, type, pages, &a);
        if (EFI_ERROR(st))
            return st;
        h = (pool_hdr_t *)a;
        h->cls = BIG;
        h->pages = (UINT32)pages;
    } else {
        if (!g_free[type][cls]) {
            UINT32 csize = 32U << cls;
            st = mm_alloc_pages(AllocateAnyPages, type, 16, &a);
            if (EFI_ERROR(st))
                return st;
            for (UINT64 p = a + 16 * 4096 - csize; p >= a; p -= csize) {
                ((pool_hdr_t *)p)->magic = POOL_FREE;
                *(void **)(p + sizeof(pool_hdr_t)) = g_free[type][cls];
                g_free[type][cls] = (void *)p;
            }
        }
        h = g_free[type][cls];
        g_free[type][cls] = *(void **)(h + 1);
        h->cls = cls;
        h->pages = 0;
    }
    h->magic = POOL_MAGIC;
    h->type = type;
    *buf = h + 1;
    return EFI_SUCCESS;
}

EFI_STATUS mm_free_pool(void *buf)
{
    pool_hdr_t *h;

    if (!buf || ((UINTN)buf & 15))
        return EFI_INVALID_PARAMETER;
    h = (pool_hdr_t *)buf - 1;
    if (h->magic != POOL_MAGIC)
        return EFI_INVALID_PARAMETER;
    if (h->cls == BIG) {
        EFI_STATUS st;
        h->magic = 0;
        st = mm_free_pages((EFI_PHYSICAL_ADDRESS)(UINTN)h, h->pages);
        if (EFI_ERROR(st))
            h->magic = POOL_MAGIC;
        return st;
    }
    if (h->cls >= NCLASS || h->type >= EfiMaxMemoryType)
        return EFI_INVALID_PARAMETER;
    h->magic = POOL_FREE;
    *(void **)buf = g_free[h->type][h->cls];
    g_free[h->type][h->cls] = h;
    return EFI_SUCCESS;
}

void *bs_alloc(UINTN size)
{
    void *p;
    if (EFI_ERROR(mm_alloc_pool(EfiBootServicesData, size, &p)))
        return NULL;
    return memset(p, 0, size);
}

EFI_STATUS EFIAPI efi_get_memory_map(UINTN *size, EFI_MEMORY_DESCRIPTOR *map, UINTN *key, UINTN *dsize, UINT32 *ver)
{
    UINTN need = g_nmap * sizeof(EFI_MEMORY_DESCRIPTOR);

    DBG2("BS: GetMemoryMap(size=%lu) need %lu, key %lu\n", size ? *size : 0, need, g_map_key);
    if (!size)
        return EFI_INVALID_PARAMETER;
    if (dsize)
        *dsize = sizeof(EFI_MEMORY_DESCRIPTOR);
    if (ver)
        *ver = EFI_MEMORY_DESCRIPTOR_VERSION;
    if (*size < need) {
        /* Callers allocate the map buffer from pool, which may add descriptors: ask for some slack. */
        *size = need + 4 * sizeof(EFI_MEMORY_DESCRIPTOR);
        return EFI_BUFFER_TOO_SMALL;
    }
    if (!map)
        return EFI_INVALID_PARAMETER;
    for (UINTN i = 0; i < g_nmap; i++) {
        map[i].Type = g_map[i].type;
        map[i].PhysicalStart = g_map[i].start;
        map[i].VirtualStart = 0;
        map[i].NumberOfPages = (g_map[i].end - g_map[i].start) >> 12;
        map[i].Attribute = attr_of(g_map[i].type);
    }
    *size = need;
    if (key)
        *key = g_map_key;
    return EFI_SUCCESS;
}

static const char *type_name(UINT32 t)
{
    switch (t) {
    case EfiReservedMemoryType: return "Reserved";
    case EfiLoaderCode: return "LoaderCode";
    case EfiLoaderData: return "LoaderData";
    case EfiBootServicesCode: return "BS_Code";
    case EfiBootServicesData: return "BS_Data";
    case EfiRuntimeServicesCode: return "RT_Code";
    case EfiRuntimeServicesData: return "RT_Data";
    case EfiConventionalMemory: return "Conventional";
    case EfiUnusableMemory: return "Unusable";
    case EfiACPIReclaimMemory: return "ACPI_Reclaim";
    case EfiACPIMemoryNVS: return "ACPI_NVS";
    case EfiMemoryMappedIO: return "MMIO";
    default: return "OEM/OS";
    }
}

void mm_dump(void)
{
    kprintf("UEFI memory map (%lu entries, key %lu):\n", g_nmap, g_map_key);
    for (UINTN i = 0; i < g_nmap; i++)
        kprintf("  %016lx-%016lx %-12s %8lu pages%s\n", g_map[i].start, g_map[i].end - 1, type_name(g_map[i].type),
                (g_map[i].end - g_map[i].start) >> 12, g_map[i].fw ? " (fw)" : "");
}
