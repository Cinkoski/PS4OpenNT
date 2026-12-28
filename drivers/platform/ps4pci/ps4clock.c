/*
 * PROJECT:     LiberNT PCI bus driver
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     PlayStation 4 start date
 *
 * The console has no CMOS RTC and the boot stub says so in the FADT, so
 * HalQueryRealTimeClock fails and the kernel counts from 1601. The boot bus
 * extenders start before any volume is mounted: a date set here is there
 * before files get timestamps and certificates are checked. Nothing keeps the
 * time while the console is off, so every boot starts at this date.
 */

#include "pci.h"

#define NDEBUG
#include <debug.h>

/* 2026-01-01 00:00:00 UTC, as the runtime services of the stub count */
#define PS4_START_DATE 134116992000000000LL

CODE_SEG("INIT")
VOID
PciPs4SetStartDate(VOID)
{
    LARGE_INTEGER Time;
    NTSTATUS Status;

    if (PciPs4SouthbridgeId() == 0)
        return;

    /* Any later time came from a clock that knows better */
    KeQuerySystemTime(&Time);
    if (Time.QuadPart >= PS4_START_DATE)
        return;

    Time.QuadPart = PS4_START_DATE;
    Status = ZwSetSystemTime(&Time, NULL);
    DPRINT1("PCI: PS4 without a real-time clock, date set to 2026-01-01 (0x%08lx)\n", Status);
}
