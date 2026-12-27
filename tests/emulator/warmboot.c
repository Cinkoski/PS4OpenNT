/* SPDX-License-Identifier: GPL-3.0-or-later */
typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned char u8;

#define HIGH_ALIAS 0xffff800000000000ull
#define EFIAPI __attribute__((ms_abi))
#define EFI_NOT_FOUND 0x800000000000000eull
#define EFI_NV_BS_RT 7

typedef struct {
    u32 type, padding;
    u64 phys, virt, pages, attr;
} desc_t;

typedef struct {
    u8 hdr[24];
    void *other[4];
    u64 (EFIAPI *get_map)(u64 *, void *, u64 *, u64 *, u32 *);
    void *more[21];
    u64 (EFIAPI *exit)(void *, u64);
} bs_t;

typedef struct {
    u8 hdr[24];
    void *other[4];
    u64 (EFIAPI *set_map)(u64, u64, u32, void *);
    void *convert_pointer;
    u64 (EFIAPI *get_variable)(const unsigned short *, void *, u32 *, u64 *, void *);
    void *get_next_variable;
    u64 (EFIAPI *set_variable)(const unsigned short *, void *, u32, u64, void *);
    void *monotonic_count;
    void (EFIAPI *reset)(u32, u64, u64, void *);
} rt_t;

typedef struct {
    u8 hdr[24];
    void *other[8];
    rt_t *rt;
    bs_t *bs;
} st_t;

_Static_assert(__builtin_offsetof(bs_t, get_map) == 56, "GetMemoryMap");
_Static_assert(__builtin_offsetof(bs_t, exit) == 232, "ExitBootServices");
_Static_assert(__builtin_offsetof(rt_t, reset) == 104, "ResetSystem");
_Static_assert(__builtin_offsetof(st_t, rt) == 88, "RuntimeServices");

static void report(const char *msg)
{
    for (; *msg; ++msg) {
        u8 ready;

        do {
            __asm__ volatile("inb %w1, %0" : "=a"(ready) : "d"(0x3fd));
        } while (!(ready & 0x20));
        __asm__ volatile("outb %b0, %w1" : : "a"(*msg), "d"(0x3f8));
    }
}

u64 EFIAPI efi_main(void *image, st_t *st)
{
    static u8 map[65536];
    u8 request[] = {0, 0, 0xd1, 0x65, 0xab, 0x6b, 0xab, 0xf7, 0x7a, 0x4d,
                    0xb2, 0x6a, 0x6d, 0x38, 0x14, 0x5e, 0xc3, 0x97};
    rt_t *rt = st->rt;
    u64 size = sizeof(map), key, stride, cr3;
    u64 value_size = 1, status;
    u8 value = 0, guid[16] __attribute__((aligned(4)));
    u32 ver, attrs;
    u32 arm[] = {1, 42, 43}, readback[3];

    if (st->bs->get_map(&size, map, &key, &stride, &ver) || stride < sizeof(desc_t) ||
        st->bs->exit(image, key))
        return 1;
    for (u64 i = 0; i + stride <= size; i += stride) {
        desc_t *d = (desc_t *)(map + i);
        if (d->attr >> 63)
            d->virt = HIGH_ALIAS + d->phys;
    }

#ifdef CORRUPT
    /* The staged environment starts with its own page tables: damage its last page. */
    u8 *last = 0;
    for (u64 i = 0; i + stride <= size; i += stride) {
        desc_t *d = (desc_t *)(map + i);
        if (d->type == 0 && d->pages > 12 && d->phys < 1ull << 32 &&
            *(u64 *)d->phys == ((d->phys + 4096) | 3))
            last = (u8 *)d->phys + (d->pages - 1) * 4096;
    }
    if (!last)
        goto failed;
    *last ^= 1;
#endif

    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    volatile u64 *pml4 = (void *)(cr3 & ~4095ull);
    pml4[256] = pml4[0];
    __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
    if (rt->set_map(size, stride, ver, map))
        goto failed;

    for (u32 i = 0; i < sizeof(guid); ++i)
        guid[i] = request[2 + i];
    status = rt->get_variable(u"LiberNTWarmBoot", guid, 0, &value_size, &value);
    if (status == EFI_NOT_FOUND) {
        report("warmboot test: capability absent\n");
        goto halt;
    }
    if (status || value != 1 || value_size != 1)
        goto failed;

    if (rt->set_variable(u"LiberNTWarmBootKernel", guid, EFI_NV_BS_RT, sizeof(value), &value) ||
        rt->set_variable(u"LiberNTWarmBootRequest", guid, EFI_NV_BS_RT, sizeof(arm), arm))
        goto failed;
    value_size = sizeof(readback);
    if (rt->get_variable(u"LiberNTWarmBootRequest", guid, &attrs, &value_size, readback) ||
        value_size != sizeof(arm) || attrs != EFI_NV_BS_RT ||
        readback[0] != arm[0] || readback[1] != arm[1] || readback[2] != arm[2] ||
        rt->set_variable(u"LiberNTWarmBootRequest", guid, EFI_NV_BS_RT, 0, 0) ||
        rt->get_variable(u"LiberNTWarmBootRequest", guid, 0, &value_size, readback) != EFI_NOT_FOUND)
        goto failed;

    rt->reset(3, 1, sizeof(request), request);
    report("warmboot test: refused invalid reset status\n");
    rt->reset(3, 0, sizeof(request), request);
failed:
    report("warmboot test: failed\n");
halt:
    for (;;)
        __asm__ volatile("cli; hlt");
}
