/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * probe.c - one-shot report of the legacy timer hardware an NT HAL relies on
 * (CMOS RTC, ACPI PM timer, PIT, local APIC timer features), printed before
 * the OS loader starts. On the PS4 none of the PC legacy timers exist, which
 * is what a HAL stuck after ExitBootServices typically waits for.
 */
#include "stub.h"
#include "acpi.h"

#define FADT_BOOT_ARCH      109U    /* IAPC_BOOT_ARCH, 16 bits */
#define FADT_NO_CMOS_RTC    0x20U
#define FADT_FLAGS_HIGH     113U    /* bits 8 to 15 of the feature flags */
#define FADT_RESET_REG_SUP  0x04U   /* bit 10 */
#define FADT_RESET_REG      116U    /* Generic Address Structure */
#define FADT_RESET_VALUE    128U

/* Renames the \_S5 sleep-type package (NameOp, optional root prefix, "_S5_")
 * so that the OS finds no S5 and leaves the power-off to pci.sys. */
static int aml_hide_s5(UINT8 *t)
{
    UINT32 len = acpi_rd32(t + 4), n = 0;

    for (UINT32 i = ACPI_HEADER_SIZE + 1; i + 4 <= len; i++) {
        if (memcmp(t + i, "_S5_", 4) ||
            !(t[i - 1] == 0x08 || (i > ACPI_HEADER_SIZE + 1 && t[i - 1] == '\\' && t[i - 2] == 0x08)))
            continue;
        t[i] = 'X';
        n++;
    }
    if (n)
        t[9] -= acpi_sum(t, len);
    return (int)n;
}

int acpi_hide_s5(const UINT8 *rsdp)
{
    struct acpi_map map = { .limit = g_map_limit };
    struct acpi_root root = acpi_root(map, rsdp);
    const UINT8 *f = acpi_find(map, root, "FACP"), *t = NULL;
    UINT32 len = f ? acpi_rd32(f + 4) : 0, i = 0;
    int n = 0;

    if (len >= 148)
        t = acpi_sdt(map, acpi_rd64(f + 140), "DSDT");
    if (!t && len >= 44)
        t = acpi_sdt(map, acpi_rd32(f + 40), "DSDT");
    if (t)
        n += aml_hide_s5((UINT8 *)t);
    while ((t = acpi_next(map, root, "SSDT", &i)))
        n += aml_hide_s5((UINT8 *)t);
    return n;
}

/* The next FADT of at least len bytes, for a change in place. Out of line: the
 * image has to stay small. */
static __attribute__((noinline)) UINT8 *next_fadt(const UINT8 *rsdp, UINT32 len, UINT32 *i)
{
    struct acpi_map map = { .limit = g_map_limit };
    struct acpi_root root = acpi_root(map, rsdp);
    const UINT8 *f;

    while ((f = acpi_next(map, root, "FACP", i)) && acpi_rd32(f + 4) < len)
        ;
    return (UINT8 *)f;
}

/*
 * Sets "CMOS RTC Not Present" in IAPC_BOOT_ARCH, so that the HAL neither reads
 * the clock nor waits for its interrupts. Only for a console whose ports 0x70
 * and 0x71 float (cmos_rtc_absent): the firmware does not set the bit itself. The table is changed in place, so every root table that leads
 * to it agrees, and a warm restart finds it done already. The revision stays:
 * the HAL goes by the length, and ACPI 1.0 only calls the bytes reserved.
 * Returns how many FADTs are marked.
 */
int acpi_mark_no_rtc(const UINT8 *rsdp)
{
    UINT32 i = 0;
    UINT8 *t;
    int n = 0;

    while ((t = next_fadt(rsdp, FADT_BOOT_ARCH + 2, &i))) {
        if (!(t[FADT_BOOT_ARCH] & FADT_NO_CMOS_RTC)) {
            t[FADT_BOOT_ARCH] |= FADT_NO_CMOS_RTC;
            t[9] -= FADT_NO_CMOS_RTC;
        }
        n++;
    }
    return n;
}

/*
 * Describes a reset register: one byte in memory. The PS4 firmware gives none.
 * The HAL writes it when it is to restart the system. Changed in place like the
 * flag above. Returns how many FADTs have it.
 */
int acpi_set_reset_register(const UINT8 *rsdp, UINT64 address, UINT8 value)
{
    static const UINT8 reg[4] = { 0, 8, 0, 1 };    /* memory, 8 bits wide, offset 0, byte access */
    UINT32 i = 0;
    UINT8 *t;
    int n = 0;

    while ((t = next_fadt(rsdp, FADT_RESET_VALUE + 1, &i))) {
        t[FADT_FLAGS_HIGH] |= FADT_RESET_REG_SUP;
        memcpy(t + FADT_RESET_REG, reg, sizeof(reg));
        memcpy(t + FADT_RESET_REG + 4, &address, sizeof(address));
        t[FADT_RESET_VALUE] = value;
        t[9] -= acpi_sum(t, acpi_rd32(t + 4));
        n++;
    }
    return n;
}

static UINT8 cmos(UINT8 r)
{
    outb(0x70, r);
    return inb(0x71);
}

/* A floating bus reads all ones, or one constant, from every register. */
int cmos_rtc_absent(void)
{
    UINT8 a = cmos(0x0A), b = cmos(0x0B), c = cmos(0x0C), d = cmos(0x0D);

    BOOT_INFO("ACPI: PS4: CMOS A %02x B %02x C %02x D %02x\n", a, b, c, d);
    return a == 0xFF || d == 0xFF || (a == b && b == c && c == d);
}

void platform_probe(const UINT8 *rsdp)
{
    UINT32 r[4], max;
    UINT64 t0;
    int ticks;

    cpuid(0, 0, r);
    max = r[0];
    cpuid(1, 0, r);
    kprintf("probe: CPUID 1 eax %08x ecx %08x (hypervisor %u, x2apic %u, tsc-deadline %u)", r[0], r[2],
            r[2] >> 31, (r[2] >> 21) & 1, (r[2] >> 24) & 1);
    if (max >= 6) {
        cpuid(6, 0, r);
        kprintf(", ARAT %u", (r[0] >> 2) & 1);
    }
    cpuid(0x80000000, 0, r);
    if (r[0] >= 0x80000007) {
        cpuid(0x80000007, 0, r);
        kprintf(", invariant TSC %u", (r[3] >> 8) & 1);
    }
    kprintf(", APIC base MSR %lx\n", rdmsr(0x1B));

    r[0] = cmos(0x0A);
    r[1] = cmos(0x0B);
    r[2] = cmos(0x0C);
    r[3] = cmos(0x0D);
    kprintf("probe: CMOS A %02x B %02x C %02x D %02x, sec %02x\n", r[0], r[1], r[2], r[3], cmos(0x00));
    /* A floating bus reads 0xFF, and its "UIP" bit with it: no RTC. A live
     * one sets UIP once a second and clears it again under 2 ms later. */
    if (r[0] == 0xFF || r[3] == 0xFF || (r[0] == r[1] && r[1] == r[2] && r[2] == r[3])) {
        kprintf("probe: CMOS absent (registers read %02x)\n", r[0]);
    } else {
        ticks = 0;
        for (t0 = rdtsc(); rdtsc() - t0 < tsc_us(1200000) && ticks < 2;)
            if (!!(cmos(0x0A) & 0x80) == !ticks)
                ticks++;
        kprintf("probe: CMOS UIP %s\n", ticks == 2 ? "toggles (RTC running)" : ticks ? "stuck set (no RTC)" : "never set (no RTC)");
    }

    /* PIT channel 0 latch twice */
    outb(0x43, 0x00);
    r[0] = inb(0x40);
    r[0] |= inb(0x40) << 8;
    udelay(2000);
    outb(0x43, 0x00);
    r[1] = inb(0x40);
    r[1] |= inb(0x40) << 8;
    kprintf("probe: PIT ch0 %04x -> %04x (%s), port 0x61 %02x\n", r[0], r[1],
            r[0] != r[1] ? "counting" : "static", inb(0x61));

    if (!rsdp)
        return;
    struct acpi_map map = { .limit = g_map_limit };
    struct acpi_root root = acpi_root(map, rsdp);
    const UINT8 *f = acpi_find(map, root, "FACP");
    if (f && acpi_rd32(f + 4) >= 116) {
        UINT32 len = acpi_rd32(f + 4), blk = acpi_rd32(f + 76);
        UINT64 xblk = len >= 220 ? acpi_rd64(f + 212) : 0;
        kprintf("probe: FADT rev %u len %u: PM_TMR_BLK %x len %u, X_PM_TMR %u:%lx, flags %08x, "
                "IAPC_BOOT_ARCH %04x, century %02x, SCI %u\n",
                f[8], len, blk, f[91], len >= 220 ? f[208] : 0, xblk, acpi_rd32(f + 112),
                acpi_rd16(f + 109), f[108], acpi_rd16(f + 46));
        if (!blk && xblk && xblk <= 0xfffc && f[208] == 1)
            blk = (UINT32)xblk;
        if (blk && blk <= 0xfffc && f[91] == 4) {
            UINT32 a = inl((UINT16)blk) & 0xFFFFFF, b;
            udelay(2000);
            b = inl((UINT16)blk) & 0xFFFFFF;
            kprintf("probe: PM timer %06x -> %06x in 2 ms (%s, expect ~0x1bf8)\n", a, b,
                    a != b ? "ticking" : "DEAD");
        }
    } else {
        kputs("probe: no usable FADT\n");
    }
    const UINT8 *m = acpi_find(map, root, "APIC");
    if (m && acpi_rd32(m + 4) >= 44) {
        UINT32 len = acpi_rd32(m + 4), cpus = 0;
        kprintf("probe: MADT LAPIC %x flags %x:", acpi_rd32(m + 36), acpi_rd32(m + 40));
        for (UINT32 o = 44; o < len;) {
            const UINT8 *e = m + o;
            static const UINT8 min_entry[] = { 8, 12, 10, 8, 6 };
            if (len - o < 2 || e[1] < (e[0] < sizeof(min_entry) ? min_entry[e[0]] : 2) || e[1] > len - o) {
                kputs(" malformed entry;");
                break;
            }
            if (e[0] == 0)
                cpus += (e[4] & 1);
            else if (e[0] == 1)
                kprintf(" IOAPIC id %u @%x gsi %u;", e[2], acpi_rd32(e + 4), acpi_rd32(e + 8));
            else if (e[0] == 2)
                kprintf(" ISO irq %u->gsi %u fl %x;", e[3], acpi_rd32(e + 4), acpi_rd16(e + 8));
            else if (e[0] == 4)
                kprintf(" NMI;");
            else
                kprintf(" type%u;", e[0]);
            o += e[1];
        }
        kprintf(" %u CPUs enabled\n", cpus);
    }
    kprintf("probe: HPET table %s\n", acpi_find(map, root, "HPET") ? "present" : "absent");
}
