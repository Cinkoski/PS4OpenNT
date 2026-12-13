#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     See COPYING in the top-level directory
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


def extract(name):
    match = re.search(rf"^static USHORT\n{name}\(.*?^\}}", source,
                      re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"could not find {name}")
    return match.group()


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
print("PASS: virtual PCI command states publish the union of active views")
