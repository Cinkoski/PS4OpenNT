/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * hpet.c - describe the HPET of a PS4 southbridge in ACPI.
 *
 * The firmware has no HPET table, and the OS HAL finds no other timer on the
 * console that it can calibrate the TSC against. The table is published only
 * after the counter was seen to run at its advertised rate. Baikal BAR2 +
 * 0x109000 is confirmed on a console. Aeolia/Belize BAR4 + 0x182000 is not:
 * the same check decides there, and the HAL keeps its own fallback for them.
 */
#include "stub.h"
#include "acpi.h"

#define HPET_CAP            0x00
#define HPET_PERIOD         0x04    /* femtoseconds per tick */
#define HPET_CONFIG         0x10
#define HPET_COUNTER        0xF0
#define HPET_ENABLE         1U
/* The range that the HAL accepts, both ends included. */
#define HPET_MIN_PERIOD     1000000U
#define HPET_MAX_PERIOD     100000000U

/* The HPET may be 500 ppm off by its specification. Slow MMIO reads around a
 * 10 ms sample and the EMC reference add up to about 200 ppm. */
#define SAMPLE_US           10000U
#define SAMPLE_TRIES        3
#define MAX_PPM             1000

#define HPET_TABLE_SIZE     56U
#define HPET_TABLE_OFFSET   64U     /* after the RSDP */

static void put32(UINT8 *p, UINT32 v) { memcpy(p, &v, sizeof(v)); }
static void put64(UINT8 *p, UINT64 v) { memcpy(p, &v, sizeof(v)); }

static void seal(UINT8 *table, UINT32 len)
{
    table[9] = 0;
    table[9] = (UINT8)-acpi_sum(table, len);
}

/* Copy a root table with one more entry to *offset of the page; its physical address, 0 = no valid table or room. */
static UINT64 extend_root(struct acpi_map map, UINT64 addr, UINT32 stride, UINT64 entry,
                          UINT8 *page, UINT32 *offset)
{
    struct acpi_root root = acpi_root_at(map, addr, stride);
    UINT8 *copy = page + *offset;
    UINT64 pa = (UINT64)(UINTN)copy - map.alias;
    UINT32 len;

    if (!root.table || (stride == 4 && (pa | entry) >> 32))
        return 0;
    len = ACPI_HEADER_SIZE + root.count * stride;
    if (len + stride > 4096 - *offset)
        return 0;
    memcpy(copy, root.table, len);
    memcpy(copy + len, &entry, stride);
    len += stride;
    put32(copy + 4, len);
    seal(copy, len);
    *offset += ALIGN_UP(len, 16);
    return pa;
}

/*
 * Fill one page with an RSDP, root tables and an HPET table; the other tables
 * stay where the firmware put them, and nothing of the firmware is modified.
 * Returns the new RSDP, or NULL if the page must not be used.
 */
const UINT8 *acpi_add_hpet(struct acpi_map map, const UINT8 *rsdp, UINT64 base, UINT32 cap, UINT8 *page)
{
    struct acpi_root root = acpi_root(map, rsdp);
    UINT8 *hpet = page + HPET_TABLE_OFFSET;
    UINT64 hpet_pa = (UINT64)(UINTN)hpet - map.alias, rsdt, xsdt = 0;
    UINT32 offset = HPET_TABLE_OFFSET + ALIGN_UP(HPET_TABLE_SIZE, 16);

    if (!root.table || acpi_find(map, root, "HPET"))
        return NULL;
    memset(page, 0, 4096);

    memcpy(hpet, "HPET", 4);
    put32(hpet + 4, HPET_TABLE_SIZE);
    hpet[8] = 1;
    memcpy(hpet + 10, root.table + 10, 26);     /* OEM and creator fields */
    put32(hpet + 36, cap);                      /* event timer block ID */
    hpet[41] = 64;                              /* register width; address space 0: memory */
    put64(hpet + 44, base);
    seal(hpet, HPET_TABLE_SIZE);

    rsdt = extend_root(map, acpi_rd32(rsdp + 16), 4, hpet_pa, page, &offset);
    if (rsdp[15] >= 2)
        xsdt = extend_root(map, acpi_rd64(rsdp + 24), 8, hpet_pa, page, &offset);
    /* The table that the firmware's RSDP leads to must be there: no downgrade. */
    if (root.stride == 8 ? !xsdt : !rsdt)
        return NULL;

    memcpy(page, rsdp, 20);
    if (!xsdt)
        page[15] = 0;       /* winload takes the XSDT of every later revision */
    put32(page + 16, (UINT32)rsdt);
    page[8] = 0;
    page[8] = (UINT8)-acpi_sum(page, 20);
    if (xsdt) {
        put32(page + 20, 36);
        put64(page + 24, xsdt);
        page[32] = (UINT8)-acpi_sum(page, 36);
    }
    return page;
}

/* How much faster than the TSC time the HPET ran, in ppm. */
long hpet_error_ppm(UINT32 ticks, UINT32 period, UINT64 tsc, UINT64 tsc_hz)
{
    UINT64 hpet_ns = (UINT64)ticks * period / 1000000;
    UINT64 tsc_ns = tsc * 1000000 / (tsc_hz / 1000);

    return tsc_ns ? ((long)hpet_ns - (long)tsc_ns) * 1000000 / (long)tsc_ns : 1000000;
}

static UINT64 southbridge_bar(UINT32 reg)
{
    UINT32 low = pci_cfg_read32(0, 0x14, 4, reg);
    UINT64 bar = low & ~0xFU;

    if (low & 1)
        return 0;
    if (((low >> 1) & 3) == 2)
        bar |= (UINT64)pci_cfg_read32(0, 0x14, 4, reg + 4) << 32;
    return bar;
}

/* Physical address of the HPET registers, 0 = none known or not decoded. */
static UINT64 hpet_locate(void)
{
    UINT64 bar, offset;

    switch (g_ps4_sb) {
    case 0x90DB104D:    /* Baikal */
        bar = southbridge_bar(0x18);
        offset = 0x109000;
        break;
    case 0x90A1104D:    /* Aeolia */
    case 0x90CC104D:    /* Belize */
        bar = southbridge_bar(0x20);
        offset = 0x182000;
        break;
    default:
        return 0;
    }
    if (!bar || bar >= g_map_limit || offset + 0x1000 > g_map_limit - bar ||
        !(pci_cfg_read32(0, 0x14, 4, 4) & 2))
        return 0;
    return bar + offset;
}

/* Does the counter run at the rate that the period register promises? */
static int hpet_check(UINT64 base, UINT32 period)
{
    /* The TSC rate has to come from the EMC timer, an independent clock. */
    UINT64 tsc_hz = g_tsc_emc ? g_tsc_hz : ps4_emc_tsc_hz(), t0, t1;
    UINT32 c0, c1;
    long ppm;

    if (!tsc_hz) {
        kputs("hpet: no EMC timer to compare with\n");
        return 0;
    }
    /* An SMI can stretch one sample. */
    for (int i = 0; i < SAMPLE_TRIES; i++) {
        c0 = mmio_read32(base + HPET_COUNTER);
        t0 = rdtsc();
        udelay(SAMPLE_US);
        c1 = mmio_read32(base + HPET_COUNTER);
        t1 = rdtsc();
        ppm = hpet_error_ppm(c1 - c0, period, t1 - t0, tsc_hz);
        BOOT_INFO("hpet: counter %08x -> %08x, %s%lu ppm off the EMC timer\n", c0, c1,
                  ppm < 0 ? "-" : "+", (UINT64)(ppm < 0 ? -ppm : ppm));
        if (ppm >= -MAX_PPM && ppm <= MAX_PPM)
            return 1;
    }
    return 0;
}

static void report_tables(struct acpi_map map, const UINT8 *rsdp)
{
    struct acpi_root root = acpi_root(map, rsdp);

    kprintf("hpet: firmware %s tables:", root.stride == 8 ? "XSDT" : "RSDT");
    for (UINT32 i = 0; i < root.count; i++) {
        const UINT8 *e = root.table + ACPI_HEADER_SIZE + (UINT64)i * root.stride;
        const UINT8 *t = acpi_at(map, root.stride == 8 ? acpi_rd64(e) : acpi_rd32(e),
                                 ACPI_HEADER_SIZE);

        if (t)
            kprintf(" %c%c%c%c", t[0], t[1], t[2], t[3]);
    }
    kputs("\n");
}

/* The new RSDP, NULL if there is no HPET that the OS can rely on. */
static const UINT8 *publish(struct acpi_map map, const UINT8 *rsdp)
{
    EFI_PHYSICAL_ADDRESS page = 0xFFFFFFFF;     /* the RSDT has 32-bit addresses */
    UINT64 base = hpet_locate();
    UINT32 cap, period, config;
    const UINT8 *table = NULL;

    if (!base) {
        kputs("hpet: no usable southbridge BAR\n");
        return NULL;
    }
    cap = mmio_read32(base + HPET_CAP);
    period = mmio_read32(base + HPET_PERIOD);
    config = mmio_read32(base + HPET_CONFIG);
    BOOT_INFO("hpet: at %lx: cap %08x, period %u fs, config %08x\n", base, cap, period, config);
    /* The revision ID must not be 0. */
    if (!(cap & 0xFF) || period < HPET_MIN_PERIOD || period > HPET_MAX_PERIOD) {
        kputs("hpet: no HPET at this address\n");
        return NULL;
    }

    if (!(config & HPET_ENABLE))
        mmio_write32(base + HPET_CONFIG, config | HPET_ENABLE);
    /* ACPI reclaim memory: LiberNT never reuses it, and maps tables from it. */
    if (hpet_check(base, period) &&
        !EFI_ERROR(mm_alloc_pages(AllocateMaxAddress, EfiACPIReclaimMemory, 1, &page))) {
        table = acpi_add_hpet(map, rsdp, base, cap, (UINT8 *)(UINTN)page);
        if (!table)
            mm_free_pages(page, 1);
    }
    if (!table && !(config & HPET_ENABLE))
        mmio_write32(base + HPET_CONFIG, config);
    return table;
}

/*
 * Returns the RSDP to hand to the OS: a new one with an HPET table, or the
 * firmware's. A warm restart starts from the firmware's again, so it does not
 * matter what the previous OS did with the page.
 */
const UINT8 *platform_publish_hpet(const UINT8 *rsdp)
{
    struct acpi_map map = { .limit = g_map_limit };
    const UINT8 *table;

    if (g_debug)
        report_tables(map, rsdp);
    if (acpi_find(map, acpi_root(map, rsdp), "HPET")) {
        BOOT_INFO("hpet: the firmware has an HPET table\n");
        return rsdp;
    }
    table = publish(map, rsdp);
    if (!table) {
        kputs("hpet: WARNING: no HPET table published, the OS may be unable to calibrate the TSC\n");
        return rsdp;
    }
    BOOT_INFO("hpet: ACPI table published, new RSDP at %p\n", table);
    return table;
}
