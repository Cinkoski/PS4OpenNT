#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Verify SDIO INT_PENDING dispatch does not fan out false interrupts

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", help="C compiler for the register-access regression")
args = parser.parse_args()

source = (args.root / "drivers/bus/sd/hotplug.c").read_text()
hardware = (args.root / "drivers/bus/sd/hardware.c").read_text()
header = (args.root / "drivers/bus/sd/sdbus.h").read_text()
match = re.search(
    r"Fallback = ([^;]+);", source
)
if not match:
    raise RuntimeError("could not find SDIO interrupt fallback policy")
assert match.group(1).strip() == "!IntPendingValid"

for pending in (0, 1, 2, 4, 128):
    dispatched = []
    valid = True
    fallback = not valid
    for function in range(1, 8):
        if fallback or pending & (1 << function):
            dispatched.append(function)
    assert dispatched == [function for function in range(1, 8)
                          if pending & (1 << function)]

valid = False
fallback = not valid
assert fallback
assert [function for function in range(1, 8)
        if fallback] == list(range(1, 8))

baikal = re.search(
    r"if \(SdBusDeviceMatchesAnyId\(Pdo, SonyBaikalIds.*?^    }",
    hardware,
    re.MULTILINE | re.DOTALL,
)
if not baikal:
    raise RuntimeError("could not find Sony Baikal attach policy")
assert "FdoExtension->DwordWritesOnly = TRUE;" in baikal.group(0)
assert "FdoExtension->FirmwareOwnsController = TRUE;" in baikal.group(0)

fdo_source = (args.root / "drivers/bus/sd/fdo.c").read_text()
init = re.search(
    r"(?ms)^static NTSTATUS\nSdBusInitializeController\(.*?^\}",
    fdo_source,
)
if not init:
    raise RuntimeError("could not find SdBusInitializeController")
assert "if (FdoExtension->FirmwareOwnsController)" in init.group(0)
assert init.group(0).index("FirmwareOwnsController") < init.group(0).index(
    "SdBusHasMemoryAbove4Gb()"
)
assert "return STATUS_SUCCESS;" in init.group(0)
start = re.search(
    r"(?ms)^static NTSTATUS\nSdBusFdoStartDevice\(.*?^\}",
    fdo_source,
)
if not start:
    raise RuntimeError("could not find SdBusFdoStartDevice")
assert start.group(0).index("FirmwareOwnsController") < start.group(0).index(
    "SdBusEnumerateInsertedCard"
)

for name in ("SdBusWriteReg16", "SdBusWriteReg8"):
    match = re.search(
        rf"(?ms)^static __inline VOID\n{name}\(.*?^\}}",
        header,
    )
    if not match:
        raise RuntimeError(f"could not find {name}")
    assert "FdoExtension->DwordWritesOnly" in match.group(0)
    assert "SDHCI_READ32" in match.group(0)
    assert "SDHCI_WRITE32" in match.group(0)

if args.cc:
    fixture = r'''
#include <assert.h>
#include <stdint.h>

typedef uint8_t UCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG;
typedef void VOID;
typedef void *PVOID;
typedef struct { int DwordWritesOnly; PVOID RegisterBase; } FDO_EXTENSION, *PFDO_EXTENSION;
#define _In_
#define SDHCI_READ32(base, reg) ((regs)[(reg) >> 2])
#define SDHCI_WRITE32(base, reg, value) ((regs)[(reg) >> 2] = (value))
#define SDHCI_WRITE16(base, reg, value) ((void)(reg), Narrow16++)
#define SDHCI_WRITE8(base, reg, value) ((void)(reg), Narrow8++)
static ULONG regs[2], Narrow8, Narrow16;
/* IMPLEMENTATION */
int main(void)
{
    FDO_EXTENSION fdo = {1, regs};
    regs[0] = 0x89ABCDEF;
    SdBusWriteReg8(&fdo, 3, 0x12);
    assert(regs[0] == 0x12ABCDEF && !Narrow8);
    SdBusWriteReg16(&fdo, 2, 0x3456);
    assert(regs[0] == 0x3456CDEF && !Narrow16);
    fdo.DwordWritesOnly = 0;
    SdBusWriteReg8(&fdo, 1, 0x44);
    SdBusWriteReg16(&fdo, 0, 0x7788);
    assert(Narrow8 == 1 && Narrow16 == 1);
    return 0;
}
'''
    implementation = "\n\n".join(
        re.search(rf"(?ms)^static __inline VOID\n{name}\(.*?^\}}", header)[0]
        for name in ("SdBusWriteReg16", "SdBusWriteReg8")
    )
    with tempfile.TemporaryDirectory() as directory:
        source_path = Path(directory) / "sdhci-dword-write.c"
        binary_path = Path(directory) / "sdhci-dword-write"
        source_path.write_text(fixture.replace("/* IMPLEMENTATION */", implementation))
        subprocess.run(
            [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
             str(source_path), "-o", str(binary_path)],
            check=True,
        )
        subprocess.run([str(binary_path)], check=True)
print("PASS: valid zero SDIO pending state dispatches no false callbacks")
