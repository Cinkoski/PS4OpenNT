/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * fault.c - EFI application for the on-screen panic test (test/screen.sh).
 *
 * Says hello on ConOut, then crashes:
 *  - default: a #GP (write through a non-canonical pointer) while boot
 *    services are still running;
 *  - -DAFTER_EBS: after ExitBootServices(), on page tables of its own that map
 *    only the first 2 GiB (like an OS loader that has already switched to the
 *    kernel's page tables, so the framebuffer is not mapped), a #UD.
 * The stub's exception handler must paint the report on the screen either way.
 *
 * Self-contained (built for x86_64-unknown-windows, where long is 32 bits, so
 * the stub's efi.h does not fit): only the few table offsets it needs.
 */
typedef unsigned long long u64;
typedef unsigned short c16;
#define EFIAPI __attribute__((ms_abi))

typedef struct con {
    void *Reset;
    u64 (EFIAPI *OutputString)(struct con *This, const c16 *s);
} con_t;

typedef struct {
    char Hdr[24];
    void *RaiseTPL, *RestoreTPL;
    u64 (EFIAPI *AllocatePages)(int Type, int MemoryType, u64 Pages, u64 *Memory);
    void *FreePages;
    u64 (EFIAPI *GetMemoryMap)(u64 *Size, void *Map, u64 *Key, u64 *DescSize, unsigned *DescVersion);
    void *Other[21];                    /* AllocatePool .. UnloadImage */
    u64 (EFIAPI *ExitBootServices)(void *Image, u64 Key);
} bs_t;

typedef struct {
    char Hdr[24];
    void *FirmwareVendor;
    u64 FirmwareRevision;
    void *ConsoleInHandle, *ConIn, *ConsoleOutHandle;
    con_t *ConOut;
    void *StandardErrorHandle, *StdErr, *RuntimeServices;
    bs_t *BootServices;
} st_t;

_Static_assert(__builtin_offsetof(st_t, ConOut) == 64, "ST");
_Static_assert(__builtin_offsetof(st_t, BootServices) == 96, "ST");
_Static_assert(__builtin_offsetof(bs_t, GetMemoryMap) == 56, "BS");
_Static_assert(__builtin_offsetof(bs_t, ExitBootServices) == 232, "BS");

u64 EFIAPI efi_main(void *image, st_t *st);
u64 EFIAPI efi_main(void *image, st_t *st)
{
#ifdef AFTER_EBS
    static unsigned char map[65536];
    u64 pt, size, key, dsize, *p;
    unsigned dver;

    st->ConOut->OutputString(st->ConOut, u"fault test: page tables without the framebuffer, "
                                         u"ExitBootServices, then #UD\r\n");
    if (st->BootServices->AllocatePages(0, 2, 4, &pt))     /* AllocateAnyPages, EfiLoaderData */
        return 1;
    p = (u64 *)pt;
    for (int i = 0; i < 4 * 512; i++)
        p[i] = 0;
    p[0] = (pt + 0x1000) | 3;                               /* PML4[0] -> PDPT */
    p[512] = (pt + 0x2000) | 3;                             /* PDPT[0..1] -> 2 page directories */
    p[513] = (pt + 0x3000) | 3;
    for (u64 i = 0; i < 1024; i++)
        p[1024 + i] = i << 21 | 0x83;                       /* 0-2 GiB in 2 MiB pages */
    for (int tries = 0; tries < 4; tries++) {
        size = sizeof(map);
        if (st->BootServices->GetMemoryMap(&size, map, &key, &dsize, &dver) == 0 &&
            st->BootServices->ExitBootServices(image, key) == 0)
            break;
    }
    __asm__ volatile("mov %0, %%cr3; ud2" : : "r"(pt) : "memory");
#else
    (void)image;
    st->ConOut->OutputString(st->ConOut, u"fault test: #GP before ExitBootServices\r\n");
    *(volatile u64 *)0x8000000000001000ull = 0x1234;
#endif
    for (;;)
        ;
}
