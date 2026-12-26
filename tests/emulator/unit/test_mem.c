/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: mem.c
/*
 * test_mem.c - memory map, page allocator and pool allocator (mem.c).
 *
 * The fake "physical" memory below 4 GiB that pool allocations touch is a
 * real mmap()ed region at a fixed host address; memory above 4 GiB is only
 * bookkept (page allocations there are never dereferenced).
 */
#include "shim.h"

#define MiB     0x100000ULL
#define GiB     0x40000000ULL
#define REG     (32 * MiB)              /* the RAM region pool memory comes from */
#define HI      0x100000000ULL          /* RAM above 4 GiB: [HI, HI + 512 MiB) after clipping */
#define LIMIT   (HI + 512 * MiB)
#define WORLD   (HI + 2 * GiB)          /* descriptors above this belong to the host image */

static UINT64 base;

static UINT64 map_region(void)
{
    for (UINT64 a = 0x10000000; a + REG + MiB < 0x70000000; a += 0x8000000) {
        void *p = mmap((void *)a, REG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (p == (void *)a)
            return a;
        if (p != MAP_FAILED)
            munmap(p, REG);
    }
    fprintf(stderr, "cannot map the test region\n");
    abort();
}

static EFI_MEMORY_DESCRIPTOR map[2048];
static UINTN nmap;

/* Fetch the map, keep the "test world" part and check its invariants. */
static void get_map(void)
{
    UINTN size = sizeof(map), key = 0, dsize = 0, n = 0;
    UINT32 ver = 0;

    CHECK_ST(efi_get_memory_map(&size, map, &key, &dsize, &ver), EFI_SUCCESS);
    CHECK_EQ(dsize, sizeof(EFI_MEMORY_DESCRIPTOR));
    CHECK_EQ(ver, 1);
    CHECK_EQ(key, g_map_key);
    CHECK_EQ(size % sizeof(EFI_MEMORY_DESCRIPTOR), 0);
    CHECK(size / sizeof(EFI_MEMORY_DESCRIPTOR) <= 1024);
    for (UINTN i = 0; i < size / sizeof(EFI_MEMORY_DESCRIPTOR); i++) {
        EFI_MEMORY_DESCRIPTOR *d = &map[i];
        CHECK_EQ(d->PhysicalStart & 0xFFF, 0);
        CHECK(d->NumberOfPages > 0);
        CHECK(d->Attribute & EFI_MEMORY_WB);
        CHECK_EQ(!!(d->Attribute & EFI_MEMORY_RUNTIME),
                 d->Type == EfiRuntimeServicesCode || d->Type == EfiRuntimeServicesData);
        if (i)
            CHECK(map[i - 1].PhysicalStart + map[i - 1].NumberOfPages * 4096 <= d->PhysicalStart);
        if (d->PhysicalStart < WORLD)
            map[n++] = *d;
    }
    nmap = n;
}

/* Descriptor containing addr, or NULL. */
static EFI_MEMORY_DESCRIPTOR *desc(UINT64 addr)
{
    for (UINTN i = 0; i < nmap; i++)
        if (addr >= map[i].PhysicalStart && addr < map[i].PhysicalStart + map[i].NumberOfPages * 4096)
            return &map[i];
    return NULL;
}

#define CHECK_DESC(addr, type, start, pages) do { EFI_MEMORY_DESCRIPTOR *_d = desc(addr); CHECK(_d); \
    if (_d) { CHECK_EQ(_d->Type, type); CHECK_EQ(_d->PhysicalStart, start); CHECK_EQ(_d->NumberOfPages, pages); } } while (0)
#define CHECK_TYPE(addr, type) do { EFI_MEMORY_DESCRIPTOR *_d = desc(addr); CHECK(_d); \
    if (_d) CHECK_EQ(_d->Type, type); } while (0)

static void test_init(void)
{
    e820_entry_t e[] = {
        { 0, 0x9fc00, 1 },
        { 0x9fc00, 0x400, 2 },
        { 0xf0000, 0x10000, 2 },
        { base, REG, 1 },
        { base + REG, 0x10000, 3 },
        { base + REG + 0x10000, 0x800, 4 },
        { HI, GiB, 1 },
        { HI + GiB, GiB, 1 },           /* entirely above the limit */
    };
    UINTN size = 0, dsize = 0, key = 0;
    UINT32 ver = 0;

    mm_init(e, ARRAY_SIZE(e), LIMIT);
    CHECK(IMAGE_START >= WORLD);        /* the shim's image symbols must not overlap the test world */

    CHECK_ST(efi_get_memory_map(NULL, map, &key, &dsize, &ver), EFI_INVALID_PARAMETER);
    CHECK_ST(efi_get_memory_map(&size, NULL, &key, &dsize, &ver), EFI_BUFFER_TOO_SMALL);
    CHECK(size >= 8 * sizeof(EFI_MEMORY_DESCRIPTOR));
    CHECK_EQ(dsize, 40);
    CHECK_EQ(ver, 1);
    size -= 1;
    CHECK_ST(efi_get_memory_map(&size, map, &key, &dsize, &ver), EFI_SUCCESS);   /* slack included */

    get_map();
    CHECK_EQ(nmap, 8);
    CHECK_DESC(0, EfiBootServicesData, 0, 1);                 /* page 0 is never handed out */
    CHECK_DESC(0x1000, EfiConventionalMemory, 0x1000, 0x9e);  /* RAM shrinks inward ... */
    CHECK_DESC(0x9f000, EfiReservedMemoryType, 0x9f000, 1);   /* ... reserved grows outward */
    CHECK(!desc(0xa0000));                                    /* holes stay holes */
    CHECK_DESC(0xf0000, EfiReservedMemoryType, 0xf0000, 16);
    CHECK(!desc(0x100000));
    CHECK_DESC(base, EfiConventionalMemory, base, REG >> 12);
    CHECK_DESC(base + REG, EfiACPIReclaimMemory, base + REG, 16);
    CHECK_DESC(base + REG + 0x10000, EfiACPIMemoryNVS, base + REG + 0x10000, 1);
    CHECK_DESC(HI, EfiConventionalMemory, HI, (LIMIT - HI) >> 12);
    CHECK(!desc(LIMIT));
}

static void test_pages(void)
{
    EFI_MEMORY_DESCRIPTOR before[2048];
    UINTN nbefore;
    EFI_PHYSICAL_ADDRESS a, a2, low, mid, big, oem;
    UINT64 key;

    get_map();
    memcpy(before, map, sizeof(map));
    nbefore = nmap;

    /* AnyPages: top-down, below 4 GiB first; adjacent same-type blocks merge. */
    key = g_map_key;
    CHECK_ST(mm_alloc_pages(AllocateAnyPages, EfiLoaderData, 4, &a), EFI_SUCCESS);
    CHECK_EQ(a, base + REG - 4 * 4096);
    CHECK(g_map_key != key);
    CHECK_ST(mm_alloc_pages(AllocateAnyPages, EfiLoaderData, 1, &a2), EFI_SUCCESS);
    CHECK_EQ(a2, a - 4096);
    get_map();
    CHECK_DESC(a, EfiLoaderData, a2, 5);

    /* MaxAddress: below 1 MiB and at an arbitrary limit (inclusive, may be unaligned). */
    low = 0xFFFFF;
    CHECK_ST(mm_alloc_pages(AllocateMaxAddress, EfiBootServicesData, 2, &low), EFI_SUCCESS);
    CHECK_EQ(low, 0x9f000 - 0x2000);
    mid = base + MiB - 1;
    CHECK_ST(mm_alloc_pages(AllocateMaxAddress, EfiBootServicesCode, 1, &mid), EFI_SUCCESS);
    CHECK_EQ(mid, base + MiB - 4096);
    a = 0xFFF;
    CHECK_ST(mm_alloc_pages(AllocateMaxAddress, EfiBootServicesData, 1, &a), EFI_OUT_OF_RESOURCES);

    /* Address. */
    a = base;
    CHECK_ST(mm_alloc_pages(AllocateAddress, EfiLoaderCode, 2, &a), EFI_SUCCESS);
    CHECK_EQ(a, base);
    key = g_map_key;
    CHECK_ST(mm_alloc_pages(AllocateAddress, EfiLoaderCode, 1, &a), EFI_NOT_FOUND);
    CHECK_EQ(g_map_key, key);           /* failures leave the map alone */
    a = base + 1;
    CHECK_ST(mm_alloc_pages(AllocateAddress, EfiLoaderCode, 1, &a), EFI_INVALID_PARAMETER);
    a = 0xa0000;
    CHECK_ST(mm_alloc_pages(AllocateAddress, EfiLoaderCode, 1, &a), EFI_NOT_FOUND);
    a = 0x9f000;
    CHECK_ST(mm_alloc_pages(AllocateAddress, EfiLoaderCode, 1, &a), EFI_NOT_FOUND);
    a = LIMIT - 4096;                   /* runs past the end of RAM */
    CHECK_ST(mm_alloc_pages(AllocateAddress, EfiLoaderCode, 2, &a), EFI_NOT_FOUND);

    /* Bad arguments. */
    a = 0;
    CHECK_ST(mm_alloc_pages(AllocateAnyPages, EfiConventionalMemory, 1, &a), EFI_INVALID_PARAMETER);
    CHECK_ST(mm_alloc_pages(AllocateAnyPages, EfiMaxMemoryType, 1, &a), EFI_INVALID_PARAMETER);
    CHECK_ST(mm_alloc_pages(AllocateAddress + 1, EfiLoaderData, 1, &a), EFI_INVALID_PARAMETER);
    CHECK_ST(mm_alloc_pages(AllocateAnyPages, EfiLoaderData, 1, NULL), EFI_INVALID_PARAMETER);

    /* Too big for low RAM -> above 4 GiB; too big for anything -> out of resources. */
    CHECK_ST(mm_alloc_pages(AllocateAnyPages, EfiLoaderData, (64 * MiB) >> 12, &big), EFI_SUCCESS);
    CHECK_EQ(big, LIMIT - 64 * MiB);
    a = 0xFFFFFFFF;
    CHECK_ST(mm_alloc_pages(AllocateMaxAddress, EfiLoaderData, (64 * MiB) >> 12, &a), EFI_OUT_OF_RESOURCES);
    CHECK_ST(mm_alloc_pages(AllocateAnyPages, EfiLoaderData, GiB >> 12, &a), EFI_OUT_OF_RESOURCES);

    /* OS/OEM memory types are allowed. */
    CHECK_ST(mm_alloc_pages(AllocateAnyPages, 0x80000001, 3, &oem), EFI_SUCCESS);
    get_map();
    CHECK_DESC(oem, 0x80000001, oem, 3);

    /* Free: partial frees split, full frees coalesce back into conventional memory. */
    CHECK_ST(mm_free_pages(a2, 1), EFI_SUCCESS);
    get_map();
    CHECK_DESC(a2 + 4096, EfiLoaderData, a2 + 4096, 4);
    CHECK_TYPE(a2, EfiConventionalMemory);
    CHECK_ST(mm_free_pages(a2, 1), EFI_NOT_FOUND);              /* already free */
    CHECK_ST(mm_free_pages(a2, 5), EFI_NOT_FOUND);              /* partly free */
    CHECK_ST(mm_free_pages(0, 1), EFI_NOT_FOUND);               /* firmware-owned page 0 */
    CHECK_ST(mm_free_pages(0x9f000, 1), EFI_NOT_FOUND);         /* reserved */
    CHECK_ST(mm_free_pages(0xa0000, 1), EFI_NOT_FOUND);         /* hole */
    CHECK_ST(mm_free_pages(base + 4096 + 8, 1), EFI_INVALID_PARAMETER);
    CHECK_ST(mm_free_pages(base, 0), EFI_INVALID_PARAMETER);
    CHECK_ST(mm_free_pages(a2 + 4096, 4), EFI_SUCCESS);
    CHECK_ST(mm_free_pages(base + 4096, 1), EFI_SUCCESS);       /* second page of the 2-page block */
    CHECK_ST(mm_free_pages(base, 1), EFI_SUCCESS);
    CHECK_ST(mm_free_pages(low, 2), EFI_SUCCESS);
    CHECK_ST(mm_free_pages(mid, 1), EFI_SUCCESS);
    CHECK_ST(mm_free_pages(big, (64 * MiB) >> 12), EFI_SUCCESS);
    CHECK_ST(mm_free_pages(oem, 3), EFI_SUCCESS);
    get_map();
    CHECK_EQ(nmap, nbefore);
    CHECK(!memcmp(map, before, nbefore * sizeof(map[0])));
}

/* The usual caller pattern: size query, pool allocation (which may grow the map), fetch. */
static void test_map_pattern(void)
{
    UINTN size = 0, key, dsize;
    UINT32 ver;
    void *buf;

    CHECK_ST(efi_get_memory_map(&size, NULL, &key, &dsize, &ver), EFI_BUFFER_TOO_SMALL);
    CHECK_ST(mm_alloc_pool(EfiRuntimeServicesData, size, &buf), EFI_SUCCESS);   /* new arena: new descriptor */
    CHECK_ST(efi_get_memory_map(&size, buf, &key, &dsize, &ver), EFI_SUCCESS);
    CHECK_EQ(key, g_map_key);
    CHECK_ST(mm_free_pool(buf), EFI_SUCCESS);
}

static UINT32 rng = 12345;
static UINT32 rnd(void) { rng = rng * 1103515245 + 12345; return rng >> 8; }

static void test_pool(void)
{
    static const UINTN sizes[] = { 0, 1, 15, 16, 17, 100, 1000, 4080, 4081, 8000, 100000 };
    void *p[ARRAY_SIZE(sizes)], *q, *r;
    enum { N = 1500 };
    static struct { UINT8 *p; UINTN n; } many[N];

    for (UINTN i = 0; i < ARRAY_SIZE(sizes); i++) {
        CHECK_ST(mm_alloc_pool(EfiBootServicesData, sizes[i], &p[i]), EFI_SUCCESS);
        CHECK_EQ((UINTN)p[i] & 15, 0);
        CHECK((UINT64)(UINTN)p[i] >= base && (UINT64)(UINTN)p[i] + sizes[i] <= base + REG);
        memset(p[i], (int)i, sizes[i]);
    }
    for (UINTN i = 0; i < ARRAY_SIZE(sizes); i++)
        for (UINTN j = 0; j < sizes[i]; j++)
            if (((UINT8 *)p[i])[j] != i) {
                CHECK(!"pool blocks overlap");
                break;
            }
    get_map();
    CHECK_TYPE((UINTN)p[5], EfiBootServicesData);
    CHECK_TYPE((UINTN)p[10], EfiBootServicesData);
    for (UINTN i = 0; i < ARRAY_SIZE(sizes); i++)
        CHECK_ST(mm_free_pool(p[i]), EFI_SUCCESS);
    get_map();
    CHECK_TYPE((UINTN)p[10], EfiConventionalMemory);           /* big blocks give their pages back */

    /* Bad frees. */
    CHECK_ST(mm_free_pool(p[5]), EFI_INVALID_PARAMETER);       /* double free */
    CHECK_ST(mm_free_pool(NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(mm_alloc_pool(EfiBootServicesData, 200, &q), EFI_SUCCESS);
    CHECK_ST(mm_free_pool((UINT8 *)q + 8), EFI_INVALID_PARAMETER);
    CHECK_ST(mm_free_pool((UINT8 *)q + 64), EFI_INVALID_PARAMETER);
    CHECK_ST(mm_free_pool(q), EFI_SUCCESS);

    /* Freed chunks are reused; bs_alloc() zeroes. */
    CHECK_ST(mm_alloc_pool(EfiBootServicesData, 64, &q), EFI_SUCCESS);
    memset(q, 0xFF, 64);
    CHECK_ST(mm_free_pool(q), EFI_SUCCESS);
    r = bs_alloc(64);
    CHECK(r == q);
    CHECK(r && !memcmp(r, (UINT8[64]){ 0 }, 64));
    CHECK_ST(mm_free_pool(r), EFI_SUCCESS);

    /* Each memory type has its own pages. */
    CHECK_ST(mm_alloc_pool(EfiLoaderData, 48, &q), EFI_SUCCESS);
    CHECK_ST(mm_alloc_pool(0x80000000, 48, &r), EFI_SUCCESS);
    get_map();
    CHECK_TYPE((UINTN)q, EfiLoaderData);
    CHECK_TYPE((UINTN)r, 0x80000000);
    CHECK_ST(mm_free_pool(q), EFI_SUCCESS);
    CHECK_ST(mm_free_pool(r), EFI_SUCCESS);

    CHECK_ST(mm_alloc_pool(EfiConventionalMemory, 16, &q), EFI_INVALID_PARAMETER);
    CHECK_ST(mm_alloc_pool(EfiBootServicesData, 16, NULL), EFI_INVALID_PARAMETER);
    CHECK_ST(mm_alloc_pool(EfiBootServicesData, 1ULL << 50, &q), EFI_OUT_OF_RESOURCES);
    CHECK(q == NULL);

    /* Random stress: contents survive, nothing overlaps, everything frees. */
    for (UINTN i = 0; i < N; i++) {
        many[i].n = rnd() % 6000;
        CHECK_ST(mm_alloc_pool(rnd() & 1 ? EfiBootServicesData : EfiLoaderData, many[i].n, (void **)&many[i].p),
                 EFI_SUCCESS);
        CHECK_EQ((UINTN)many[i].p & 15, 0);
        memset(many[i].p, (int)(i * 7), many[i].n);
    }
    for (UINTN k = 0; k < N; k++) {
        UINTN i = (k * 1237) % N;       /* 1237 is coprime to N: frees in scrambled order */
        for (UINTN j = 0; j < many[i].n; j++)
            if (many[i].p[j] != (UINT8)(i * 7)) {
                CHECK(!"pool stress: block corrupted");
                break;
            }
        CHECK_ST(mm_free_pool(many[i].p), EFI_SUCCESS);
    }
}

/* Large unconstrained allocations (>= 128 MiB) prefer RAM >= 4 GiB to protect
 * low DMA memory, falling back below 4 GiB when high RAM cannot fit them. */
static void test_large_prefers_high(void)
{
    /* Add a 256 MiB conventional region below 4 GiB alongside [HI, LIMIT). */
    const UINT64 low_base = 0x80000000ULL;
    const UINT64 low_sz = 256 * MiB;
    const UINT64 big_pages = (128 * MiB) >> 12;
    const UINT64 med_pages = (64 * MiB) >> 12;
    EFI_PHYSICAL_ADDRESS a = 0, b = 0;

    e820_entry_t extra_low[] = { { low_base, low_sz, 1 } };
    mm_init(extra_low, ARRAY_SIZE(extra_low), LIMIT);

    CHECK_ST(mm_alloc_pages(AllocateAnyPages, EfiLoaderData, big_pages, &a), EFI_SUCCESS);
    CHECK(a >= HI && a + (big_pages << 12) <= LIMIT);
    CHECK_ST(mm_alloc_pages(AllocateAnyPages, EfiLoaderData, med_pages, &b), EFI_SUCCESS);
    CHECK(b >= low_base && b + (med_pages << 12) <= low_base + low_sz);
    CHECK_ST(mm_free_pages(a, big_pages), EFI_SUCCESS);
    CHECK_ST(mm_free_pages(b, med_pages), EFI_SUCCESS);

    /* When high RAM is exhausted, >= 128 MiB falls back cleanly below 4 GiB. */
    mm_reserve(HI, LIMIT, EfiReservedMemoryType);
    a = 0;
    CHECK_ST(mm_alloc_pages(AllocateAnyPages, EfiLoaderData, big_pages, &a), EFI_SUCCESS);
    CHECK(a >= low_base && a + (big_pages << 12) <= low_base + low_sz);
    CHECK_ST(mm_free_pages(a, big_pages), EFI_SUCCESS);
}

/* Fragment the map until it is full: allocation fails cleanly, frees still work. */
static void test_full_map(void)
{
    enum { N = 1000 };
    EFI_MEMORY_DESCRIPTOR before[2048];
    UINTN nbefore, got = 0, fails = 0;
    EFI_PHYSICAL_ADDRESS a;

    get_map();
    memcpy(before, map, sizeof(map));
    nbefore = nmap;
    for (UINTN i = 0; i < N; i++) {
        a = HI + i * 2 * 4096;
        EFI_STATUS st = mm_alloc_pages(AllocateAddress, EfiLoaderData, 1, &a);
        if (st == EFI_SUCCESS)
            got = i + 1;
        else {
            CHECK_ST(st, EFI_OUT_OF_RESOURCES);
            fails++;
            break;
        }
    }
    CHECK(fails == 1 && got > 450);
    get_map();
    CHECK(desc(HI + (got - 1) * 2 * 4096) && desc(HI + (got - 1) * 2 * 4096)->Type == EfiLoaderData);
    CHECK_TYPE(HI + got * 2 * 4096, EfiConventionalMemory);
    for (UINTN i = got; i-- > 0;)
        CHECK_ST(mm_free_pages(HI + i * 2 * 4096, 1), EFI_SUCCESS);
    get_map();
    CHECK_EQ(nmap, nbefore);
    CHECK(!memcmp(map, before, nbefore * sizeof(map[0])));
}

static void test_reserve(void)
{
    EFI_PHYSICAL_ADDRESS a = base + 4096;

    mm_reserve(base + 4096, base + 3 * 4096, EfiReservedMemoryType);
    get_map();
    CHECK_DESC(base + 4096, EfiReservedMemoryType, base + 4096, 2);
    CHECK_ST(mm_free_pages(base + 4096, 2), EFI_NOT_FOUND);
    CHECK_ST(mm_alloc_pages(AllocateAddress, EfiLoaderData, 1, &a), EFI_NOT_FOUND);
}

int main(void)
{
    CHECK_EQ(sizeof(EFI_MEMORY_DESCRIPTOR), 40);
    base = map_region();
    test_init();
    test_pages();
    test_map_pattern();
    test_pool();
    test_full_map();
    test_reserve();
    test_large_prefers_high();
    return unit_report();
}
