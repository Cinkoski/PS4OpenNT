#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Verify PS4 PCI views share physical command bits safely

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/bus/pci/ps4.c").read_text()
pci_header = (args.root / "drivers/bus/pci/pci.h").read_text()
fdo_source = (args.root / "drivers/bus/pci/fdo.c").read_text()

assert "PciPs4ScanFunctions" in source
assert "PciPs4ScanFunctions(" in pci_header
assert "PciPs4ScanFunctions(Bus, SlotNumber.u.AsULONG)" in fdo_source
filter_read = source.index("PciPs4FilterRead(")
filter_read_end = source.index("\nBOOLEAN\nPciPs4FilterWrite(", filter_read)
assert "Size = HalGetBusDataByOffset" in source[filter_read:filter_read_end]


def extract(name):
    match = re.search(rf"^static USHORT\n{name}\(.*?^\}}", source,
                      re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"could not find {name}")
    return match.group()


read_start = pci_header.index("static __inline ULONG\nPciHalReadConfig(")
read_end = pci_header.index("\nstatic __inline ULONG\nPciHalWriteConfig(", read_start)
read_implementation = pci_header[read_start:read_end]

read_fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint16_t USHORT;
typedef uint32_t ULONG;
typedef void *PVOID;

#define _In_
#define _Out_writes_bytes_(x)
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define PCIConfiguration 0

static ULONG HalReadLength;
static unsigned HalReads;
static unsigned FilterReads;
static ULONG FilterBus;
static ULONG FilterSlot;
static ULONG FilterSize;

static ULONG
HalGetBusDataByOffset(int type, ULONG bus, ULONG slot, PVOID buffer,
                      ULONG offset, ULONG length)
{
    (void)type;
    (void)bus;
    (void)slot;
    (void)offset;
    ++HalReads;
    assert(length == 4);
    memset(buffer, 0xA5, length);
    return HalReadLength;
}

static ULONG
PciPs4FilterRead(ULONG bus, ULONG slot, PVOID buffer, ULONG offset, ULONG size)
{
    (void)offset;
    ++FilterReads;
    FilterBus = bus;
    FilterSlot = slot;
    FilterSize = size;
    assert(size <= 4);
    if (size)
        assert(*(uint8_t *)buffer == 0xA5);
    memset(buffer, 0x5A, size);
    return size;
}

/* READ_IMPLEMENTATION */

int main(void)
{
    uint32_t value = 0;

    HalReadLength = 4;
    assert(PciHalReadConfig(1, 7, 11, &value, 16, sizeof(value)) == 4);
    assert(HalReads == 1 && FilterReads == 1);
    assert(FilterBus == 7 && FilterSlot == 11 && FilterSize == 4);
    assert(value == 0x5A5A5A5A);

    HalReadLength = 2;
    assert(PciHalReadConfig(0, 9, 13, &value, 20, sizeof(value)) == 2);
    assert(HalReads == 2 && FilterReads == 2);
    assert(FilterBus == 9 && FilterSlot == 13 && FilterSize == 2);

    HalReadLength = 0;
    assert(PciHalReadConfig(0, 0, 1, &value, 0, sizeof(value)) == 0);
    assert(HalReads == 3 && FilterReads == 3 && FilterSize == 0);
    return 0;
}
'''

fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>

typedef uint16_t USHORT;
typedef uint32_t ULONG;
typedef int32_t LONG;
typedef int BOOLEAN;
typedef void VOID;
typedef struct { USHORT Command; } PCI_COMMON_CONFIG;

#define _In_
#define PS4_VIEW_XHCI0 1
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define PCIConfiguration 0
#define FIELD_OFFSET(type, member) offsetof(type, member)

static volatile LONG PciPs4CommandState[3] = {-1, -1, -1};
static USHORT InitialPhysical;
static USHORT WrittenPhysical;

static LONG InterlockedCompareExchange(volatile LONG *value, LONG exchange, LONG compare)
{
    LONG old = *value;
    if (old == compare)
        *value = exchange;
    return old;
}

static LONG InterlockedExchange(volatile LONG *value, LONG replacement)
{
    LONG old = *value;
    *value = replacement;
    return old;
}

static ULONG HalGetBusDataByOffset(int type, ULONG bus, ULONG slot, void *buffer,
                                   ULONG offset, ULONG length)
{
    (void)type;
    (void)bus;
    (void)slot;
    (void)offset;
    assert(length == sizeof(USHORT));
    *(USHORT *)buffer = InitialPhysical;
    return length;
}

static ULONG HalSetBusDataByOffset(int type, ULONG bus, ULONG slot, const void *buffer,
                                   ULONG offset, ULONG length)
{
    (void)type;
    (void)bus;
    (void)slot;
    (void)offset;
    assert(length == sizeof(USHORT));
    WrittenPhysical = *(const USHORT *)buffer;
    return length;
}

/* IMPLEMENTATION */

int main(void)
{
    InitialPhysical = 0x0006;
    assert(PciPs4GetCommand(PS4_VIEW_XHCI0, 0) == 0x0006);
    assert(PciPs4GetCommand(2, 0) == 0x0006);
    assert(PciPs4GetCommand(3, 0) == 0x0006);

    for (int View = PS4_VIEW_XHCI0; View <= 3; ++View)
        PciPs4CommandState[View - 1] = -1;

    assert(PciPs4SetCommand(PS4_VIEW_XHCI0, 0, 0) == 0);
    assert(WrittenPhysical == 0);

    assert(PciPs4SetCommand(2, 0, 0x0002) == 0x0002);
    assert(PciPs4SetCommand(3, 0, 0x0004) == 0x0006);
    assert(PciPs4SetCommand(2, 0, 0) == 0x0004);
    assert(PciPs4SetCommand(3, 0, 0) == 0);
    return 0;
}
'''

implementation = "\n\n".join((extract("PciPs4GetCommand"),
                              extract("PciPs4SetCommand")))
with tempfile.TemporaryDirectory() as directory:
    read_path = Path(directory) / "pci-config-read.c"
    read_binary = Path(directory) / "pci-config-read"
    read_path.write_text(
        read_fixture.replace("/* READ_IMPLEMENTATION */", read_implementation)
    )
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(read_path), "-o", str(read_binary)],
        check=True,
    )
    subprocess.run([str(read_binary)], check=True)

    source_path = Path(directory) / "pci-command-shadow.c"
    binary_path = Path(directory) / "pci-command-shadow"
    source_path.write_text(fixture.replace("/* IMPLEMENTATION */", implementation))
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(source_path), "-o", str(binary_path)],
        check=True,
    )
    subprocess.run([str(binary_path)], check=True)

assert "Value |= PCI_ENABLE_MEMORY_SPACE | PCI_ENABLE_BUS_MASTER" not in source
print("PASS: PCI reads pass through HAL and virtual commands share active views")
