/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: probe.c
/*
 * test_acpi.c - acpi_hide_s5() (probe.c): the PS4 \_S5 rename in the DSDT
 * and SSDTs, only NameOp definitions, with valid checksums afterwards.
 */
#include "shim.h"
#include "acpi.h"

static UINT8 rsdp[36], xsdt[36 + 16], fadt[244], dsdt[64], ssdt[64];
UINT64 g_map_limit = ~0UL;

static void table(UINT8 *t, const char *sig, UINT32 len)
{
    memcpy(t, sig, 4);
    memcpy(t + 4, &len, 4);
}

static void seal(UINT8 *t, UINT32 len)
{
    UINT8 s = 0;

    t[9] = 0;
    for (UINT32 i = 0; i < len; i++)
        s += t[i];
    t[9] = (UINT8)-s;
}

static void test_table_bounds(void)
{
    UINT8 image[256] = { 0 };
    UINT8 *r = image + 16, *x = image + 64, *s = image + 112, *f = image + 160;
    const struct acpi_map map = { .limit = sizeof(image), .alias = (UINTN)image };
    UINT32 len = 36, rsdt_addr = 112, fadt_addr = 160;
    UINT64 xsdt_addr = 64;

    memcpy(r, "RSD PTR ", 8);
    r[15] = 2;
    memcpy(r + 16, &rsdt_addr, 4);
    memcpy(r + 20, &len, 4);
    memcpy(r + 24, &xsdt_addr, 8);
    r[8] = (UINT8)-acpi_sum(r, 20);
    r[32] = (UINT8)-acpi_sum(r, 36);
    CHECK(acpi_rsdp_at(map, 16, 36) == r);
    CHECK(acpi_rsdp_at(map, 16, 35) == NULL);
    r[32]++;
    CHECK(acpi_rsdp_at(map, 16, 36) == NULL);
    r[32]--;

    table(x, "XSDT", 35);
    seal(x, 35);
    table(s, "RSDT", 40);
    memcpy(s + 36, &fadt_addr, 4);
    seal(s, 40);
    table(f, "FACP", 96);
    seal(f, 96);
    CHECK(acpi_find(map, acpi_root(map, r), "FACP") == f);
    f[9]++;
    CHECK(acpi_find(map, acpi_root(map, r), "FACP") == NULL);
    table(f, "FACP", 97); /* valid header, but table ends beyond the mapped range */
    CHECK(acpi_find(map, acpi_root(map, r), "FACP") == NULL);
    CHECK(acpi_sdt(map, ~0UL - 15, "FACP") == NULL);
}

int main(void)
{
    static const UINT8 s5[] = { 0x08, '_', 'S', '5', '_', 0x12, 0x06, 0x04, 0x0A, 0x05 };
    static const UINT8 root_s5[] = { 0x08, '\\', '_', 'S', '5', '_', 0x12 };
    static const UINT8 str_s5[] = { 0x0D, '_', 'S', '5', '_', 0x00 };
    UINT64 a;

    memcpy(rsdp, "RSD PTR ", 8);
    rsdp[15] = 2;
    a = (UINTN)xsdt;
    memcpy(rsdp + 24, &a, 8);
    table(xsdt, "XSDT", sizeof(xsdt));
    a = (UINTN)fadt;
    memcpy(xsdt + 36, &a, 8);
    a = (UINTN)ssdt;
    memcpy(xsdt + 44, &a, 8);
    table(fadt, "FACP", sizeof(fadt));
    a = (UINTN)dsdt;
    memcpy(fadt + 140, &a, 8);
    table(dsdt, "DSDT", sizeof(dsdt));
    memcpy(dsdt + 40, s5, sizeof(s5));
    memcpy(dsdt + 52, str_s5, sizeof(str_s5));
    table(ssdt, "SSDT", sizeof(ssdt));
    memcpy(ssdt + 40, root_s5, sizeof(root_s5));
    seal(xsdt, sizeof(xsdt));
    seal(fadt, sizeof(fadt));
    seal(dsdt, sizeof(dsdt));
    seal(ssdt, sizeof(ssdt));

    CHECK_EQ(acpi_hide_s5(rsdp), 2);
    CHECK(!memcmp(dsdt + 41, "XS5_", 4));
    CHECK(!memcmp(dsdt + 53, "_S5_", 4));
    CHECK(!memcmp(ssdt + 42, "XS5_", 4));
    CHECK_EQ(acpi_sum(dsdt, sizeof(dsdt)), 0);
    CHECK_EQ(acpi_sum(ssdt, sizeof(ssdt)), 0);

    /* Nothing left to rename: tables untouched */
    CHECK_EQ(acpi_hide_s5(rsdp), 0);
    CHECK_EQ(acpi_sum(dsdt, sizeof(dsdt)), 0);

    memcpy(dsdt + 40, s5, sizeof(s5));  /* broken checksum: do not modify it */
    CHECK_EQ(acpi_hide_s5(rsdp), 0);
    CHECK(!memcmp(dsdt + 41, "_S5_", 4));
    test_table_bounds();
    return unit_report();
}
