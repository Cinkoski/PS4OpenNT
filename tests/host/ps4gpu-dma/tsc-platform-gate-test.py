#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     See COPYING in the top-level directory
# PURPOSE:     Verify the AMD Family 16h PS4 fallback requires a Sony bridge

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
#include <stdint.h>

typedef uint32_t ULONG;
typedef uint64_t ULONG64;
typedef ULONG64 *PULONG64;
typedef uint8_t BOOLEAN;
typedef int32_t INT;

#define VOID void
#define OUT
#define TRUE 1
#define FALSE 0

static ULONG Ps4PciId;
static ULONG64 Pstate;

static void TestCpuid(INT result[4], INT leaf)
{
    if (leaf == 0)
    {
        result[1] = 0x68747541;
        result[3] = 0x69746e65;
        result[2] = 0x444d4163;
    }
    else
    {
        result[0] = (0x7u << 20) | (0xfu << 8);
        result[1] = result[2] = result[3] = 0;
    }
}

static ULONG64 TestReadMsr(ULONG address)
{
    (void)address;
    return Pstate;
}

#define __cpuid TestCpuid
#define __readmsr TestReadMsr
#define PULONG ULONG *
#define WRITE_PORT_ULONG(address, value) ((void)(address), (void)(value))
#define READ_PORT_ULONG(address) ((void)(address), Ps4PciId)

/* IMPLEMENTATION */

int main(void)
{
    ULONG64 frequency;

    Pstate = 0;
    Ps4PciId = 0x12341022;
    assert(!HalpReadAmdPstateFrequency(&frequency));

    Ps4PciId = 0x90A1104D;
    assert(HalpReadAmdPstateFrequency(&frequency));
    assert(frequency == 1600000000ULL);

    Ps4PciId = 0x90CC104D;
    assert(HalpReadAmdPstateFrequency(&frequency));
    Ps4PciId = 0x90DB104D;
    assert(HalpReadAmdPstateFrequency(&frequency));

    Pstate = (1ULL << 63);
    Ps4PciId = 0x12341022;
    assert(HalpReadAmdPstateFrequency(&frequency));
    assert(frequency == 1600000000ULL);
    return 0;
}
'''

implementation = "\n\n".join(
    (
        "static BOOLEAN HalpIsPs4Southbridge(VOID);",
        extract("HalpReadAmdPstateFrequency"),
        extract("HalpPs4PciRead"),
        extract("HalpIsPs4Southbridge"),
    )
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

print("PASS: Family 16h Jaguar fallback requires an identified PS4 bridge")
