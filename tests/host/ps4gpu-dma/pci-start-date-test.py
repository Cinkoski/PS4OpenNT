#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     A PS4 without a clock starts at a sane date, and no other date changes

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

bridge = (args.root / "drivers/bus/pci/ps4.c").read_text()
clock = (args.root / "drivers/bus/pci/ps4clock.c").read_text()


def extract(source, name):
    match = re.search(rf"^(?:static )?(?:ULONG|VOID)\n{name}\(.*?^\}}", source,
                      re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"could not find {name}")
    return match.group()


fixture = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>

typedef uint32_t ULONG;
typedef int32_t NTSTATUS;
typedef union { int64_t QuadPart; } LARGE_INTEGER;
typedef struct
{
    union
    {
        struct { ULONG DeviceNumber : 5, FunctionNumber : 3, Reserved : 24; } bits;
        ULONG AsULONG;
    } u;
} PCI_SLOT_NUMBER;

#define VOID void
#define MAXULONG 0xFFFFFFFFU
#define _In_
#define PCIConfiguration 4

static void DPRINT1(const char *Format, ...) { (void)Format; }

static ULONG BridgeId;
static LARGE_INTEGER Now;
static unsigned Sets;

static ULONG HalGetBusDataByOffset(int Type, ULONG Bus, ULONG Slot, void *Buffer, ULONG Offset, ULONG Length)
{
    assert(Type == PCIConfiguration && Bus == 0 && Slot == (0x14 | 4 << 5) && Offset == 0 && Length == 4);
    if (BridgeId == 0)
        return 2;                       /* what the HAL returns for an absent device */
    memcpy(Buffer, &BridgeId, Length);
    return Length;
}

static void KeQuerySystemTime(LARGE_INTEGER *Time)
{
    *Time = Now;
}

static NTSTATUS ZwSetSystemTime(LARGE_INTEGER *Time, LARGE_INTEGER *Previous)
{
    assert(!Previous);
    Now = *Time;
    ++Sets;
    return 0;
}

/* IMPLEMENTATION */

int main(void)
{
    static const ULONG Consoles[] = { 0x90DB104D, 0x90A1104D, 0x90CC104D };
    static const ULONG Others[] = { 0, 0xFFFFFFFF, 0x90DB1022, 0x90D7104D };
    const int64_t Day = 864000000000LL;
    const int64_t Start = (425LL * 365 + 103) * Day;    /* 1601 to 2026: 103 leap days */
    unsigned Index;

    for (Index = 0; Index < 4; ++Index)
    {
        BridgeId = Others[Index];
        Now.QuadPart = 30000000;
        PciPs4SetStartDate();
        assert(Sets == 0 && Now.QuadPart == 30000000);
    }

    for (Index = 0; Index < 3; ++Index)
    {
        BridgeId = Consoles[Index];
        Now.QuadPart = 30000000;        /* 3 s of uptime since 1601 */
        PciPs4SetStartDate();
        assert(Sets == Index + 1 && Now.QuadPart == Start);
    }

    Now.QuadPart = Start - 1;
    PciPs4SetStartDate();
    assert(Sets == 4 && Now.QuadPart == Start);
    PciPs4SetStartDate();
    Now.QuadPart = Start + 200 * Day;
    PciPs4SetStartDate();
    assert(Sets == 4 && Now.QuadPart == Start + 200 * Day);
    return 0;
}
'''

implementation = "\n\n".join(
    re.findall(r"^#define PS4_(?:SB|AEOLIA|BELIZE)_\w+ .*$", bridge, re.MULTILINE)
    + re.findall(r"^#define PS4_START_DATE .*$", clock, re.MULTILINE)
    + [extract(bridge, "PciPs4RawId"), extract(bridge, "PciPs4Slot"),
       extract(bridge, "PciPs4SouthbridgeId"), extract(clock, "PciPs4SetStartDate")]
)

with tempfile.TemporaryDirectory() as directory:
    source_path = Path(directory) / "pci-start-date.c"
    binary_path = Path(directory) / "pci-start-date"
    source_path.write_text(fixture.replace("/* IMPLEMENTATION */", implementation))
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(source_path), "-o", str(binary_path)], check=True)
    subprocess.run([str(binary_path)], check=True)

print("PASS: only a PS4 with an unset clock gets the start date")
