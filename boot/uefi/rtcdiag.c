/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * rtcdiag.c - report the RTC seconds counter of a PS4 southbridge (debug boots
 * only, read only).
 *
 * The console has no CMOS RTC, so the OS starts at a fixed date. A third-party
 * driver reads a seconds counter with a 2012 epoch at 0:20.4 BAR2 + 0x130 on
 * Aeolia/Belize. Nothing confirms it here, least of all on Baikal, so print the
 * words around it twice and see which one counts seconds.
 */
#include "stub.h"

#define RTC_WINDOW      0x120U
#define RTC_WORDS       8       /* 0x120..0x13C */
#define SAMPLE_US       1100000U

void platform_rtc_report(void)
{
    UINT32 low = pci_cfg_read32(0, 0x14, 4, 0x18), first[RTC_WORDS];
    UINT64 bar = low & ~0xFU;

    if (((low >> 1) & 3) == 2)
        bar |= (UINT64)pci_cfg_read32(0, 0x14, 4, 0x1C) << 32;
    if ((low & 1) || !bar || bar >= g_map_limit || g_map_limit - bar < 0x1000 ||
        !(pci_cfg_read32(0, 0x14, 4, 4) & 2)) {
        kputs("rtc: no usable southbridge BAR2\n");
        return;
    }

    for (int i = 0; i < RTC_WORDS; i++)
        first[i] = mmio_read32(bar + RTC_WINDOW + i * 4);
    udelay(SAMPLE_US);
    for (int i = 0; i < RTC_WORDS; i++)
        kprintf("rtc: BAR2+%x: %08x -> %08x\n", RTC_WINDOW + i * 4, first[i],
                mmio_read32(bar + RTC_WINDOW + i * 4));
}
