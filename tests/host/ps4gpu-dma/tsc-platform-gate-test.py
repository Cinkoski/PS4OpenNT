#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Only PS4 bridges without a confirmed HPET use the EMC timer in the HAL

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "hal/halx86/apic/tsc.c").read_text()


def extract(name):
    match = re.search(rf"^static\n(?:BOOLEAN|ULONG)\n{name}\([^;{{]*\)\n\{{",
                      source, re.MULTILINE)
    if not match:
        raise RuntimeError(f"could not find {name}")
    start = match.start()
    depth = 0
    for index in range(match.end() - 1, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise RuntimeError(f"unterminated {name}")


fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>

typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONG64, *PULONG64;
typedef uint8_t BOOLEAN;
typedef void *PVOID;
typedef union { int64_t QuadPart; } PHYSICAL_ADDRESS;
typedef struct { int CacheDisable, WriteThrough; } HARDWARE_PTE, *PHARDWARE_PTE;

#define VOID void
#define TRUE 1
#define FALSE 0
#define _In_
#define _Out_

static ULONG Ps4PciId, Registers[0x1000 / 4], Mapped, Unmapped;
static ULONG64 Tsc, ReferenceHz;
static HARDWARE_PTE Pte0;
static BOOLEAN MapFails;

/* Every TSC read costs 100 cycles and advances the simulated EMC counter. */
static ULONG64 TestRdtsc(void)
{
    Tsc += 100;
    if (ReferenceHz)
        Registers[0x28 / 4] = (ULONG)(Tsc * 32768 / ReferenceHz);
    return Tsc;
}

static PVOID TestMap(PHYSICAL_ADDRESS address, ULONG pages)
{
    assert(address.QuadPart == 0xD0281000LL && pages == 1);
    ++Mapped;
    return MapFails ? NULL : Registers;
}

#define __rdtsc TestRdtsc
#define HalpReadOrderedTsc TestRdtsc
#define YieldProcessor() ((void)0)
#define HalpMapPhysicalMemory64 TestMap
#define HalpUnmapVirtualAddress(address, pages) (assert((address) == Registers), ++Unmapped)
#define HalAddressToPte(address) ((void)(address), &Pte0)
#define HalpFlushTLB() ((void)0)
#define WRITE_PORT_ULONG(address, value) assert((uintptr_t)(address) == 0xCF8 && (value) == 0x8000A400)
#define READ_PORT_ULONG(address) ((void)(address), Ps4PciId)

/* IMPLEMENTATION */

int main(void)
{
    static const ULONG Others[] = { 0x90DB104D, 0x12341022, 0x90A11022, 0xFFFFFFFF };
    static const ULONG Bridges[] = { 0x90A1104D, 0x90CC104D };
    ULONG64 Frequency;
    ULONG Index;

    /* Baikal gets its frequency from the ACPI HPET; nothing else is a PS4. */
    for (Index = 0; Index < 4; ++Index)
    {
        Ps4PciId = Others[Index];
        assert(!HalpCalibrateTscWithPs4Emc(&Frequency));
    }
    assert(Mapped == 0);

    for (Index = 0; Index < 2; ++Index)
    {
        Ps4PciId = Bridges[Index];
        ReferenceHz = 1594000000ULL;
        assert(HalpCalibrateTscWithPs4Emc(&Frequency));
        assert(Frequency > 1593000000ULL && Frequency < 1595000000ULL);

        ReferenceHz = 0;    /* the counter stands still */
        assert(HalpCalibrateTscWithPs4Emc(&Frequency));
        assert(Frequency == 1600000000ULL);
    }
    assert(Mapped == 4 && Unmapped == 4);

    MapFails = TRUE;
    assert(HalpCalibrateTscWithPs4Emc(&Frequency));
    assert(Frequency == 1600000000ULL && Unmapped == 4);
    return 0;
}
'''

implementation = "\n\n".join(
    re.findall(r"^#define PS4_(?:EMC|TSC)_\w+ .*$", source, re.MULTILINE)
    + [extract("HalpReadPs4EmcTimer"), extract("HalpCalibrateTscWithPs4Emc")]
)

with tempfile.TemporaryDirectory() as directory:
    source_path = Path(directory) / "tsc-platform-gate.c"
    binary_path = Path(directory) / "tsc-platform-gate"
    source_path.write_text(fixture.replace("/* IMPLEMENTATION */", implementation))
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(source_path), "-o", str(binary_path)],
        check=True,
    )
    subprocess.run([str(binary_path)], check=True)

print("PASS: the EMC timer calibrates the TSC on Aeolia and Belize only")
