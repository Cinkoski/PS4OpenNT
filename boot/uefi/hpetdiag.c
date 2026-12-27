/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * hpetdiag.c - report the southbridge HPET of a PS4 (debug boots only).
 *
 * The OS HAL has no timer it can calibrate the TSC against on the console. If
 * this HPET counts at its advertised rate, the stub can describe it in an ACPI
 * HPET table instead of patching the HAL. The offsets are candidates: Baikal
 * BAR2 + 0x109000 is the PS4 Linux one, Aeolia/Belize BAR4 + 0x182000 is not
 * verified, so the report has to be read before anything relies on it.
 */
#include "stub.h"
#include "acpi.h"

#define HPET_CAP            0x00
#define HPET_PERIOD         0x04    /* femtoseconds per tick */
#define HPET_CONFIG         0x10
#define HPET_COUNTER        0xF0
#define HPET_ENABLE         1U
#define HPET_MAX_PERIOD     100000000U
#define SAMPLE_US           100000U

static void report_tables(const UINT8 *rsdp)
{
    struct acpi_map map = { .limit = g_map_limit };
    struct acpi_root root = acpi_root(map, rsdp);

    if (!root.table)
        return;
    kprintf("hpet: %s tables:", root.stride == 8 ? "XSDT" : "RSDT");
    for (UINT32 i = 0; i < root.count; i++) {
        const UINT8 *e = root.table + ACPI_HEADER_SIZE + (UINT64)i * root.stride;
        const UINT8 *t = acpi_at(map, root.stride == 8 ? acpi_rd64(e) : acpi_rd32(e),
                                 ACPI_HEADER_SIZE);

        if (t)
            kprintf(" %c%c%c%c", t[0], t[1], t[2], t[3]);
    }
    kputs("\n");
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

void platform_hpet_report(const UINT8 *rsdp)
{
    UINT32 cap, period, config, c0, c1, device = g_ps4_sb >> 16;
    UINT64 base, offset, t0, t1, emc_hz, hpet_ns, tsc_ns;

    report_tables(rsdp);
    if (device == 0x90DB) {
        base = southbridge_bar(0x18);
        offset = 0x109000;
    } else if (device == 0x90A1 || device == 0x90CC) {
        base = southbridge_bar(0x20);
        offset = 0x182000;
    } else {
        return;
    }
    if (!base || base + offset + 0x1000 > g_map_limit ||
        !(pci_cfg_read32(0, 0x14, 4, 4) & 2)) {
        kprintf("hpet: southbridge BAR %lx not usable\n", base);
        return;
    }
    base += offset;

    cap = mmio_read32(base + HPET_CAP);
    period = mmio_read32(base + HPET_PERIOD);
    config = mmio_read32(base + HPET_CONFIG);
    kprintf("hpet: at %lx: cap %08x, period %u fs, config %08x\n", base, cap, period, config);
    if (!period || period > HPET_MAX_PERIOD) {
        kputs("hpet: no HPET at this address\n");
        return;
    }

    if (!(config & HPET_ENABLE))
        mmio_write32(base + HPET_CONFIG, config | HPET_ENABLE);
    c0 = mmio_read32(base + HPET_COUNTER);
    t0 = rdtsc();
    udelay(SAMPLE_US);
    c1 = mmio_read32(base + HPET_COUNTER);
    t1 = rdtsc();
    if (!(config & HPET_ENABLE))
        mmio_write32(base + HPET_CONFIG, config);

    /* The TSC rate comes from the EMC timer, an independent clock. */
    emc_hz = ps4_emc_tsc_hz();
    if (!emc_hz) {
        kprintf("hpet: counter %08x -> %08x, no EMC timer to compare with\n", c0, c1);
        return;
    }
    hpet_ns = (UINT64)(c1 - c0) * period / 1000000;
    tsc_ns = (t1 - t0) * 1000000 / (emc_hz / 1000);
    kprintf("hpet: counter %08x -> %08x = %lu ns, EMC timer says %lu ns (%s%lu ppm)\n",
            c0, c1, hpet_ns, tsc_ns, hpet_ns < tsc_ns ? "-" : "+",
            (hpet_ns < tsc_ns ? tsc_ns - hpet_ns : hpet_ns - tsc_ns) * 1000000 / (tsc_ns ? tsc_ns : 1));
}
