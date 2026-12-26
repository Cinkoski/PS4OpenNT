/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * emc_tsc.c - TSC frequency of a PS4, measured against the 32768 Hz counter
 * of the southbridge. Runs before any delay helper works, so every time limit
 * here is a number of raw TSC ticks.
 */
#include "stub.h"

#define COUNTER_HZ          32768U
#define STABLE_READ_TRIES   10000

#define REG_ENABLE          0x00    /* bit 0 */
#define REG_RUN             0x84    /* bit 0 */

#define TSC_300US           630000ULL       /* at 2.1 GHz */
#define TSC_TICK_LIMIT      159400000ULL    /* 0.1 s at 1.594 GHz */

typedef struct {
    UINT64 count;       /* address of the counter register */
    UINT32 window;      /* measuring time, counter ticks */
    UINT64 limit;       /* twice the window at 2.1 GHz, TSC ticks */
} emc_timer_t;

/* The counter runs asynchronously to the bus: trust two equal reads only. */
static int counter_read(const emc_timer_t *t, UINT32 *value)
{
    UINT32 prev = mmio_read32(t->count), cur;
    int i;

    for (i = 0; i < STABLE_READ_TRIES; i++) {
        cur = mmio_read32(t->count);
        if (cur == prev) {
            *value = cur;
            return 1;
        }
        prev = cur;
    }
    return 0;
}

/* Wait until the counter is at least `ticks` past `from`. Returns 1 with the
 * value and the TSC at that moment, 0 on a timeout or read failure. */
static int counter_wait(const emc_timer_t *t, UINT32 from, UINT32 ticks, UINT64 limit,
                        UINT32 *value, UINT64 *tsc)
{
    UINT64 begin = rdtsc();

    for (;;) {
        if (!counter_read(t, value))
            return 0;
        *tsc = rdtsc();
        if ((UINT32)(*value - from) >= ticks)
            return 1;
        if (*tsc - begin > limit)
            return 0;
        cpu_relax();
    }
}

static void timer_start(UINT64 base)
{
    UINT64 begin;

    mmio_write32(base + REG_RUN, mmio_read32(base + REG_RUN) & ~1U);
    begin = rdtsc();
    while (rdtsc() - begin < TSC_300US)
        cpu_relax();
    mmio_write32(base + REG_ENABLE, mmio_read32(base + REG_ENABLE) | 1U);
    mmio_write32(base + REG_RUN, mmio_read32(base + REG_RUN) | 1U);
}

/* Identify the southbridge and get its counter going; 0 if there is none. */
static int timer_open(emc_timer_t *t)
{
    UINT64 base;

    switch (pci_cfg_read32(0, 0x14, 4, 0)) {
    case 0x90A1104D:    /* Aeolia */
    case 0x90CC104D:    /* Belize */
        base = 0xD0281000ULL;
        t->count = base + 0x28;
        t->window = 1024;
        t->limit = 131250000ULL;
        timer_start(base);
        return 1;
    case 0x90DB104D:    /* Baikal: always running */
        base = (UINT64)(pci_cfg_read32(0, 0x14, 4, 0x20) & ~0xFU) + 0x9000;
        /* Unassigned BAR, or outside the loader's 4 GiB identity map. */
        if (base < 0x10000 || base > 0xFFFFF000ULL)
            return 0;
        t->count = base + 0x18;
        t->window = 8192;
        t->limit = 1050000000ULL;
        return 1;
    }
    return 0;
}

UINT64 ps4_emc_tsc_hz(void)
{
    emc_timer_t t;
    UINT32 first, start, end;
    UINT64 tsc_start, tsc_end;

    if (!timer_open(&t) || !counter_read(&t, &first))
        return 0;
    /* The first change shows that it counts, the second one is a clean edge. */
    if (!counter_wait(&t, first, 1, TSC_TICK_LIMIT, &start, &tsc_start) ||
        !counter_wait(&t, start, 1, TSC_TICK_LIMIT, &start, &tsc_start) ||
        !counter_wait(&t, start, t.window, t.limit, &end, &tsc_end))
        return 0;
    return (tsc_end - tsc_start) * COUNTER_HZ / (UINT32)(end - start);
}
