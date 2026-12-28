/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: hpet.c
/*
 * test_hpet.c - the ACPI tables that describe the PS4 southbridge HPET, and
 * that none are published for hardware that does not count correctly.
 */
#include "shim.h"
#include "acpi.h"

#define RSDP_PA 0x100U
#define RSDT_PA 0x200U
#define XSDT_PA 0x300U
#define FADT_PA 0x400U
#define PAGE_PA 0x1000U
#define HPET_BASE 0xC8909000UL
#define HPET_CAP_ID 0x00002301U
#define BAIKAL_OFFSET 0x109000U

const UINT8 *acpi_add_hpet(struct acpi_map map, const UINT8 *rsdp, UINT64 base, UINT32 cap, UINT8 *page);
long hpet_error_ppm(UINT32 ticks, UINT32 period, UINT64 tsc, UINT64 tsc_hz);

UINT64 g_map_limit = ~0UL;
UINT32 g_ps4_sb;
int g_tsc_emc;

static UINT8 image[0x3000] __attribute__((aligned(4096)));
static UINT8 before[PAGE_PA];
static UINT8 sb_bar[BAIKAL_OFFSET + 0x1000] __attribute__((aligned(4096)));
static UINT32 allocations;

UINT32 pci_cfg_read32(UINT32 bus, UINT32 dev, UINT32 fn, UINT32 reg)
{
    UINT64 bar = (UINTN)sb_bar;

    CHECK(bus == 0 && dev == 0x14 && fn == 4);
    return reg == 4 ? 2 : reg == 0x18 ? (UINT32)bar | 4 : reg == 0x1C ? (UINT32)(bar >> 32) : 0;
}

EFI_STATUS mm_alloc_pages(UINT32 how, UINT32 type, UINTN pages, EFI_PHYSICAL_ADDRESS *addr)
{
    (void)how; (void)type; (void)pages; (void)addr;
    allocations++;
    return EFI_OUT_OF_RESOURCES;
}

EFI_STATUS mm_free_pages(EFI_PHYSICAL_ADDRESS addr, UINTN pages)
{
    (void)addr; (void)pages;
    return EFI_SUCCESS;
}

UINT64 ps4_emc_tsc_hz(void) { return 0; }

static void seal(UINT8 *t, UINT32 len, UINT32 at)
{
    t[at] = 0;
    t[at] = (UINT8)-acpi_sum(t, len);
}

static void table(UINT32 pa, const char *sig, UINT32 len)
{
    memcpy(image + pa, sig, 4);
    memcpy(image + pa + 4, &len, 4);
    memcpy(image + pa + 10, "OEMID TABLE_ID", 14);
}

static void firmware(UINT8 revision, UINT32 entries)
{
    UINT32 rsdt = RSDT_PA, len = 36, fadt = FADT_PA;
    UINT64 xsdt = XSDT_PA, fadt64 = FADT_PA;

    memset(image, 0xA5, sizeof(image));
    memset(image, 0, PAGE_PA);
    memcpy(image + RSDP_PA, "RSD PTR \0OEMID", 14);
    image[RSDP_PA + 15] = revision;
    memcpy(image + RSDP_PA + 16, &rsdt, 4);
    if (revision >= 2) {
        memcpy(image + RSDP_PA + 20, &len, 4);
        memcpy(image + RSDP_PA + 24, &xsdt, 8);
    }
    seal(image + RSDP_PA, 20, 8);
    if (revision >= 2)
        seal(image + RSDP_PA, 36, 32);
    table(FADT_PA, "FACP", 244);
    seal(image + FADT_PA, 244, 9);
    table(RSDT_PA, "RSDT", 36 + 4 * entries);
    table(XSDT_PA, "XSDT", 36 + 8 * entries);
    for (UINT32 i = 0; i < entries; i++) {
        memcpy(image + RSDT_PA + 36 + 4 * i, &fadt, 4);
        memcpy(image + XSDT_PA + 36 + 8 * i, &fadt64, 8);
    }
    seal(image + RSDT_PA, 36 + 4 * entries, 9);
    seal(image + XSDT_PA, 36 + 8 * entries, 9);
    memcpy(before, image, sizeof(before));
}

static const UINT8 *add(void)
{
    const struct acpi_map map = { .limit = sizeof(image), .alias = (UINTN)image };
    const UINT8 *r = acpi_add_hpet(map, image + RSDP_PA, HPET_BASE, HPET_CAP_ID, image + PAGE_PA);

    CHECK(!memcmp(before, image, sizeof(before)));      /* firmware tables untouched */
    CHECK_EQ(image[PAGE_PA + 4096], 0xA5);              /* nothing written past the page */
    return r;
}

static void check_root(struct acpi_root root, UINT32 stride, UINT32 count)
{
    const struct acpi_map map = { .limit = sizeof(image), .alias = (UINTN)image };
    const UINT8 *h;

    CHECK(root.table != NULL);
    if (!root.table)
        return;
    CHECK_EQ(root.stride, stride);
    CHECK_EQ(root.count, count);
    CHECK(root.table >= image + PAGE_PA);
    CHECK(!memcmp(root.table + 10, "OEMID TABLE_ID", 14));
    CHECK(acpi_find(map, root, "FACP") == image + FADT_PA);
    h = acpi_find(map, root, "HPET");                   /* checks its checksum */
    CHECK(h != NULL);
    if (!h)
        return;
    CHECK_EQ(acpi_rd32(h + 4), 56);
    CHECK_EQ(acpi_rd32(h + 36), HPET_CAP_ID);
    CHECK_EQ(h[40], 0);                                 /* system memory */
    CHECK_EQ(acpi_rd64(h + 44), HPET_BASE);
}

static void test_tables(void)
{
    const struct acpi_map map = { .limit = sizeof(image), .alias = (UINTN)image };
    const UINT8 *r;

    firmware(2, 3);
    r = add();
    CHECK(r == image + PAGE_PA);
    CHECK(acpi_rsdp_at(map, PAGE_PA, 4096) == r);
    CHECK_EQ(r[15], 2);
    check_root(acpi_root(map, r), 8, 4);
    check_root(acpi_root_at(map, acpi_rd32(r + 16), 4), 4, 4);

    firmware(0, 1);                                     /* ACPI 1.0: RSDT only */
    r = add();
    CHECK(acpi_rsdp_at(map, PAGE_PA, 20) == image + PAGE_PA);
    check_root(acpi_root(map, r), 4, 2);

    firmware(2, 1);                                     /* invalid XSDT: the RSDT has to be used */
    image[XSDT_PA + 9]++;
    memcpy(before, image, sizeof(before));
    r = add();
    CHECK(r != NULL && r[15] == 0);
    check_root(acpi_root(map, r), 4, 2);

    firmware(2, 1);                                     /* invalid RSDT: XSDT only */
    image[RSDT_PA + 9]++;
    memcpy(before, image, sizeof(before));
    r = add();
    CHECK(r != NULL && acpi_rd32(r + 16) == 0);
    check_root(acpi_root(map, r), 8, 2);

    firmware(2, 1);                                     /* the firmware has its own HPET table */
    memcpy(image + FADT_PA, "HPET", 4);
    seal(image + FADT_PA, 244, 9);
    memcpy(before, image, sizeof(before));
    CHECK(add() == NULL);
}

/* An XSDT that does not fit in the page with one more entry. */
static void test_too_big(void)
{
    static UINT8 big[0x3000];
    const struct acpi_map map = { .limit = sizeof(big), .alias = (UINTN)big };
    UINT32 len = 36 + 8 * 500;

    firmware(2, 1);
    memcpy(big, image, PAGE_PA);
    memcpy(big + 0x1000, image + XSDT_PA, 44);
    memcpy(big + 0x1004, &len, 4);
    seal(big + 0x1000, len, 9);
    big[RSDP_PA + 25] = 0x10;                           /* XSDT at 0x1000 */
    seal(big + RSDP_PA, 36, 32);
    CHECK(acpi_add_hpet(map, big + RSDP_PA, HPET_BASE, HPET_CAP_ID, big + 0x2000) == NULL);
}

static void test_rate(void)
{
    /* The Baikal console: 100 ns ticks. */
    CHECK_EQ(hpet_error_ppm(1000020, 100000000, 160000000, 1600000000), 20);
    CHECK_EQ(hpet_error_ppm(998000, 100000000, 160000000, 1600000000), -2000L);
    CHECK_EQ(hpet_error_ppm(0, 100000000, 160000000, 1600000000), -1000000L);
    CHECK_EQ(hpet_error_ppm(5, 100000000, 0, 1600000000), 1000000);
}

static void set_hpet(UINT32 cap, UINT32 period, UINT32 config)
{
    memcpy(sb_bar + BAIKAL_OFFSET, &cap, 4);
    memcpy(sb_bar + BAIKAL_OFFSET + 4, &period, 4);
    memcpy(sb_bar + BAIKAL_OFFSET + 0x10, &config, 4);
}

static void test_never_published(void)
{
    static const struct { UINT32 sb, cap, period; int emc; } bad[] = {
        { 0x90DB104D, HPET_CAP_ID, 100000000, 1 },      /* the counter stands still */
        { 0x90DB104D, HPET_CAP_ID, 100000000, 0 },      /* nothing to compare with */
        { 0x90DB104D, HPET_CAP_ID, 100000001, 1 },      /* the HAL would refuse it */
        { 0x90DB104D, HPET_CAP_ID, 0, 1 },
        { 0x90DB104D, 0, 100000000, 1 },
        { 0x90DB104D, ~0U, ~0U, 1 },
        { 0x90CC104D, HPET_CAP_ID, 100000000, 1 },      /* BAR4 is not assigned */
        { 0x12341022, HPET_CAP_ID, 100000000, 1 },
    };
    UINT64 xsdt, fadt;

    firmware(2, 1);
    xsdt = (UINTN)image + XSDT_PA;                      /* the stub is identity mapped */
    fadt = (UINTN)image + FADT_PA;
    memcpy(image + RSDP_PA + 24, &xsdt, 8);
    seal(image + RSDP_PA, 36, 32);
    memcpy(image + XSDT_PA + 36, &fadt, 8);
    seal(image + XSDT_PA, 44, 9);
    for (UINTN i = 0; i < ARRAY_SIZE(bad); i++) {
        g_ps4_sb = bad[i].sb;
        g_tsc_emc = bad[i].emc;
        set_hpet(bad[i].cap, bad[i].period, 0);
        unit_log_reset();
        CHECK(platform_publish_hpet(image + RSDP_PA) == image + RSDP_PA);
        CHECK(strstr(unit_log, "WARNING") != NULL);
        CHECK_EQ(sb_bar[BAIKAL_OFFSET + 0x10], 0);      /* configuration restored */
    }
    CHECK_EQ(allocations, 0);
}

int main(void)
{
    test_tables();
    test_too_big();
    test_rate();
    test_never_published();
    return unit_report();
}
