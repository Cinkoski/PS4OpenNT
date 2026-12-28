/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "stub.h"
#include "xz/xz.h"

#define WB_PAGE 4096ULL
#define WB_4G (1ULL << 32)
#define WB_TABLE_PAGES 9
#define WB_LIMIT (16ULL << 20)
#define APIC_BASE_MSR 0x1B
#define APIC_BSP (1U << 8)
#define APIC_X2_MODE (1U << 10)
#define APIC_ENABLED (1U << 11)
#define APIC_ICR_LOW 0x300
#define X2APIC_ICR_MSR 0x830
#define APIC_INIT (5U << 8)
#define APIC_PENDING (1U << 12)
#define APIC_ASSERT (1U << 14)
#define APIC_LEVEL (1U << 15)
#define APIC_ALL_OTHERS (3U << 18)
#define APIC_ESR 0x280
#define APIC_SEND_ERROR_MASK ((1U << 2) | (1U << 4))

const EFI_GUID warmboot_guid = { 0x6bab65d1, 0xf7ab, 0x4d7a,
                               { 0xb2, 0x6a, 0x6d, 0x38, 0x14, 0x5e, 0xc3, 0x97 } };

extern char warmboot_entry[], warmboot_physical[], __data_start[], __data_snapshot[];
NORETURN void warmboot_jump(UINT64 cr3, UINT64 handoff, UINT64 physical);

typedef struct {
    UINT64 data, snapshot, data_size, pat, bp, entry;   /* read by entry.S */
    UINT64 tsc_hz;                              /* 0 = not measured against the EMC timer */
    UINT64 size;                                /* from the boot parameters to the end */
    /* not in the checksum, filled in later: */
    UINT64 usb_disks[MAX_XHCI_CONTROLLERS];     /* ports with a disk, bit 0 = port 1 */
    UINT32 crc;
} warm_handoff_t;

static warm_handoff_t previous;     /* left by the boot that restarted into this one */

static struct {
    UINT64 cr3, handoff, physical;
    int ready;
} warm RTDATA;

UINT64 warmboot_jump_address(void)
{
    return (UINT64)(UINTN)warmboot_jump;
}

void warmboot_enter(const UINT8 *bp)
{
    /* warmboot_prepare() puts the handoff two pages after the boot parameters. */
    memcpy(&previous, bp + 2 * WB_PAGE, sizeof(previous));
}

/* Everything the next boot reads, except the page tables, which warmboot_map() changes. */
static UINT32 block_crc(const UINT8 *bp, const warm_handoff_t *handoff)
{
    const UINT64 data = 3 * WB_PAGE;            /* boot parameters, command line, handoff */
    UINT32 crc;

    xz_crc32_init();
    crc = xz_crc32(bp, 2 * WB_PAGE, 0);
    crc = xz_crc32((const UINT8 *)handoff, __builtin_offsetof(warm_handoff_t, usb_disks), crc);
    return xz_crc32(bp + data, handoff->size - data, crc);
}

/* Call it once DMA is off and before anything allocates memory. */
int warmboot_intact(const UINT8 *bp)
{
    return previous.size > 3 * WB_PAGE && previous.size <= 2 * WB_LIMIT &&
           block_crc(bp, &previous) == previous.crc;
}

UINT64 warmboot_tsc_hz(void)
{
    return previous.tsc_hz;
}

UINT64 warmboot_usb_disks(UINTN controller)
{
    return previous.usb_disks[controller];
}

/* For the next warm entry: this boot found disks on these ports of a controller. */
void warmboot_save_usb_disks(UINTN controller, UINT64 ports)
{
    if (warm.handoff)
        ((warm_handoff_t *)(UINTN)warm.handoff)->usb_disks[controller] = ports;
}

/* Returns NULL, or why a warm restart will not be available. */
const char *warmboot_prepare(const UINT8 *bp, const char *cmd, UINT64 rd, UINT64 rd_size)
{
    UINT64 pa = WB_4G - 1, *pt, cr4, data_size = (UINTN)_pm_end - (UINTN)__data_start;
    UINT64 params_off = WB_TABLE_PAGES * WB_PAGE, cmd_off = params_off + WB_PAGE;
    UINT64 snap_off = cmd_off + WB_PAGE, rd_off = ALIGN_UP(snap_off + WB_PAGE + data_size, WB_PAGE);
    UINT64 pages;
    warm_handoff_t *handoff;
    UINT8 *saved;
    UINT32 fields[2];

    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    if (cr4 & (1ULL << 12))
        return "5-level paging is on";
    if (!rd_size || rd_size > WB_LIMIT)
        return "the initramfs is larger than 16 MiB";
    if (strlen(cmd) >= WB_PAGE)
        return "the command line is too long";
    if ((UINT64)(UINTN)__bss_end >= WB_4G)
        return "the stub is above 4 GiB";

    pages = ALIGN_UP(rd_off + rd_size, WB_PAGE) / WB_PAGE;
    if (EFI_ERROR(mm_alloc_pages(AllocateMaxAddress, EfiReservedMemoryType, pages, &pa)))
        return "no memory below 4 GiB";

    pt = (UINT64 *)(UINTN)pa;
    memset(pt, 0, params_off);
    pt[0] = (pa + WB_PAGE) | 3;
    for (UINT64 i = 0; i < 4; i++)
        pt[512 + i] = (pa + (2 + i) * WB_PAGE) | 3;
    for (UINT64 i = 0; i < 2048; i++)
        pt[1024 + i] = (i << 21) | 0x83;

    saved = (UINT8 *)(UINTN)(pa + params_off);
    memcpy(saved, bp, WB_PAGE);
    fields[0] = (UINT32)(pa + rd_off);
    fields[1] = (UINT32)rd_size;
    memcpy(saved + 0x218, fields, sizeof(fields));
    memset(saved + 0xC0, 0, 12);     /* high 32 bits of initrd address, size, command line */
    fields[0] = (UINT32)(pa + cmd_off);
    memcpy(saved + 0x228, fields, sizeof(fields[0]));
    memcpy((void *)(UINTN)(pa + cmd_off), cmd, strlen(cmd) + 1);
    memcpy((void *)(UINTN)(pa + snap_off + WB_PAGE), __data_snapshot, data_size);
    memcpy((void *)(UINTN)(pa + rd_off), (const void *)(UINTN)rd, rd_size);

    handoff = (warm_handoff_t *)(UINTN)(pa + snap_off);
    *handoff = (warm_handoff_t) {
        (UINT64)(UINTN)__data_start, pa + snap_off + WB_PAGE, data_size,
        rdmsr(0x277), pa + params_off, (UINT64)(UINTN)warmboot_entry, g_tsc_emc ? g_tsc_hz : 0,
        rd_off + rd_size - params_off, { 0 }, 0
    };
    handoff->crc = block_crc(saved, handoff);
    warm.cr3 = pa;
    warm.handoff = pa + snap_off;
    warm.physical = (UINT64)(UINTN)warmboot_physical;
    return NULL;
}

void warmboot_map(UINT64 virtual_jump)
{
    UINT64 *pt, i;

    if (!warm.cr3 || !virtual_jump || ((virtual_jump ^ warmboot_jump_address()) & (WB_PAGE - 1)))
        return;
    i = (virtual_jump >> 39) & 511;
    if (virtual_jump != warmboot_jump_address()) {
        if (!i)
            return;                 /* do not replace any part of the identity map */
        pt = (UINT64 *)(UINTN)warm.cr3;
        pt[i] = (warm.cr3 + 6 * WB_PAGE) | 3;
        pt[6 * 512 + ((virtual_jump >> 30) & 511)] = (warm.cr3 + 7 * WB_PAGE) | 3;
        pt[7 * 512 + ((virtual_jump >> 21) & 511)] = (warm.cr3 + 8 * WB_PAGE) | 3;
        pt[8 * 512 + ((virtual_jump >> 12) & 511)] = (warmboot_jump_address() & ~(WB_PAGE - 1)) | 3;
    }
    warm.ready = 1;
}

int warmboot_ready(void)
{
    return warm.ready;
}

int warmboot_reset(EFI_STATUS status, UINTN size, const void *data)
{
    UINT64 cr4;

    static const UINT8 request[] = { 0, 0 }; /* empty CHAR16 string, then the platform GUID */

    if (!data || size != sizeof(request) + sizeof(warmboot_guid) ||
        memcmp(data, request, sizeof(request)) ||
        memcmp((const UINT8 *)data + sizeof(request), &warmboot_guid, sizeof(warmboot_guid)))
        return 0;

    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    if (status != EFI_SUCCESS || !warm.ready ||
        (cr4 & (1ULL << 12)) || !(rdmsr(APIC_BASE_MSR) & APIC_BSP))
        return 1;
    warmboot_jump(warm.cr3, warm.handoff, warm.physical);
}

static int wait_apic(volatile UINT32 *icr)
{
    UINT64 start = rdtsc();

    while (*icr & APIC_PENDING) {
        if (rdtsc() - start >= tsc_us(100000))
            return 0;
        cpu_relax();
    }
    return 1;
}

int warmboot_park_aps(void)
{
    UINT64 apic = rdmsr(APIC_BASE_MSR), base = apic & 0x000FFFFFFFFFF000ULL;
    volatile UINT32 *icr;

    if (!(apic & APIC_ENABLED))
        return 0;
    if (apic & APIC_X2_MODE) {
        UINT32 init = APIC_ALL_OTHERS | APIC_INIT;
        /* x2APIC encodes INIT as an edge-triggered IPI; level/assert are reserved. */
        __asm__ volatile("wrmsr" : : "c"(X2APIC_ICR_MSR), "a"(init), "d"(0));
        udelay(10000);
        return 1;
    }
    if (!base || base > g_map_limit - WB_PAGE)
        return 0;
    icr = (volatile UINT32 *)(UINTN)(g_uc_alias + base + APIC_ICR_LOW);
    *(volatile UINT32 *)(UINTN)(g_uc_alias + base + APIC_ESR) = 0;
    if (!wait_apic(icr))
        return 0;
    *icr = APIC_ALL_OTHERS | APIC_INIT | APIC_LEVEL | APIC_ASSERT;
    if (!wait_apic(icr))
        return 0;
    udelay(10000);
    *icr = APIC_ALL_OTHERS | APIC_INIT | APIC_LEVEL;
    if (!wait_apic(icr))
        return 0;
    /* A write latches the errors accumulated since the previous one. */
    *(volatile UINT32 *)(UINTN)(g_uc_alias + base + APIC_ESR) = 0;
    return !(*(volatile UINT32 *)(UINTN)(g_uc_alias + base + APIC_ESR) & APIC_SEND_ERROR_MASK);
}
