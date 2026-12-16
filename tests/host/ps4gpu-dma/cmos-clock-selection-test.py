#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later
# PURPOSE:     Do not select an RTC that the hardware probe found absent

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "hal/halx86/acpi/halacpi.c").read_text()
match = re.search(r"(?ms)^BOOLEAN\nNTAPI\nHalpIsCmosRtcPresent\(VOID\)\n\{.*?^\}", source)
if not match:
    raise RuntimeError("could not find HalpIsCmosRtcPresent")

fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>

typedef int BOOLEAN;
typedef struct {
    struct { uint32_t Length; } Header;
    uint16_t boot_arch;
} FADT, *PFADT;

#define VOID void
#define NTAPI
#define TRUE 1
#define FALSE 0
#define CMOS_RTC_NOT_PRESENT 0x20
#define RTL_SIZEOF_THROUGH_FIELD(type, field) \
    (offsetof(type, field) + sizeof(((type *)0)->field))

FADT HalpFixedAcpiDescTable;
BOOLEAN HalpCmosAbsent;

/* IMPLEMENTATION */

int main(void)
{
    HalpFixedAcpiDescTable.Header.Length = RTL_SIZEOF_THROUGH_FIELD(FADT, boot_arch);
    HalpFixedAcpiDescTable.boot_arch = 0;
    assert(HalpIsCmosRtcPresent());
    HalpCmosAbsent = TRUE;
    assert(!HalpIsCmosRtcPresent());
    HalpFixedAcpiDescTable.Header.Length = 0;
    assert(!HalpIsCmosRtcPresent());
    HalpCmosAbsent = FALSE;
    assert(HalpIsCmosRtcPresent());
    HalpFixedAcpiDescTable.Header.Length = RTL_SIZEOF_THROUGH_FIELD(FADT, boot_arch);
    HalpFixedAcpiDescTable.boot_arch = CMOS_RTC_NOT_PRESENT;
    assert(!HalpIsCmosRtcPresent());
    return 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    source_path = Path(directory) / "cmos-clock-selection.c"
    binary_path = Path(directory) / "cmos-clock-selection"
    source_path.write_text(fixture.replace("/* IMPLEMENTATION */", match.group(0)))
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(source_path), "-o", str(binary_path)], check=True)
    subprocess.run([str(binary_path)], check=True)

print("PASS: RTC selection respects both the hardware probe and the FADT")
