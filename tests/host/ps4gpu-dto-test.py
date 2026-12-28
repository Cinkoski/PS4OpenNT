#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Check the PS4 DisplayPort DTO clock and VBIOS input validation
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
parser.add_argument("--cc", default="cc")
args = parser.parse_args()
source = (args.root / "drivers/directx/ps4gpu/ps4_dce8.c").read_text()
code = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define _In_
#define _In_reads_bytes_(size)
#define UNALIGNED __attribute__((aligned(1)))
#define MAXULONG UINT32_MAX
#define RtlCompareMemory(a,b,n) (memcmp(a,b,n) == 0 ? (n) : 0)
typedef uint8_t UCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
"""
model = (Path(__file__).resolve().parents[2] / "sdk/include/ps4/ps4gpu_model.h").read_text()
header = (args.root / "drivers/directx/ps4gpu/ps4_dce8.h").read_text()
code += "\n".join(re.findall(r"(?m)^#define PS4GPU_PCI_DEVICE_.*$", model)) + "\n"
code += "\n".join(re.findall(r"(?m)^#define PS4_DCE8_MAX_AUDIO_SPREAD_PPM.*$", header)) + "\n"
code += "\n".join(re.findall(
    r"(?m)^#define PS4_DCE8_(?:VBIOS_SHADOW_SIZE|ATOM_\w+|DENTIST_DPREFCLK_DIV_\w+).*$", source)) + "\n"
for name in ("Ps4Dce8FindVbiosTable", "Ps4Dce8ParseGpuPllVco", "Ps4Dce8FindDpRefSpread",
             "Ps4Dce8SpreadToPpm", "Ps4Dce8DtoModuleFromReference"):
    code += "static ULONG\n" + re.search(rf"(?m)^{name}\(\n[^{{]+\{{.*?^\}}", source, re.S).group() + "\n"
code += r"""
int main(void)
{
    UCHAR Rom[PS4_DCE8_VBIOS_SHADOW_SIZE] = {
        [0] = 0x55, [1] = 0xaa, [2] = 1, [0x18] = 0x50, [0x48] = 0x60,
        [0x50] = 'P', 'C', 'I', 'R', 0x02, 0x10, 0x23, 0x99,
        [0x64] = 'A', 'T', 'O', 'M', [0x80] = 0x90,
        [0x90] = 0x0e, [0x9c] = 0xa0,
        [0xa0] = 24, [0xa2] = 2, 2, [0xb4] = 0x00, 0xe2, 0x04
    };
    ULONG Vco = Ps4Dce8ParseGpuPllVco(Rom);

    assert(Vco == 320000);
    assert(Ps4Dce8DtoModuleFromReference(Vco, 0x16191313, 0) == 5818182);
    assert(Ps4Dce8DtoModuleFromReference(Vco, 64UL << 24, 0) == 2000000);
    assert(Ps4Dce8DtoModuleFromReference(Vco, 96UL << 24, 0) == 1000000);
    assert(Ps4Dce8DtoModuleFromReference(Vco, 7UL << 24, 0) == 0);
    assert(Ps4Dce8DtoModuleFromReference(Vco, MAXULONG, 0) == 0);
    assert(Ps4Dce8DtoModuleFromReference(MAXULONG, 0x16191313, 0) == 0);

    /* 0.5% down spread lowers the average by 2500 ppm. */
    assert(Ps4Dce8SpreadToPpm(50, 0) == 2500);
    assert(Ps4Dce8SpreadToPpm(500, 0x10) == 2500);
    assert(Ps4Dce8SpreadToPpm(50, 0x01) == 0);
    assert(Ps4Dce8DtoModuleFromReference(Vco, 0x16191313, 2500) == 5803637);
    assert(Ps4Dce8DtoModuleFromReference(Vco, 0x16191313, PS4_DCE8_MAX_AUDIO_SPREAD_PPM + 1) == 0);

    /* The master list ends before ASIC_InternalSS_Info. */
    assert(!Ps4Dce8FindDpRefSpread(Rom));
    Rom[0x90] = 0x4a;
    assert(!Ps4Dce8FindDpRefSpread(Rom));
    Rom[0xc8] = 0x00;
    Rom[0xc9] = 0x01;
    Rom[0x100] = 4 + 3 * 12;
    Rom[0x102] = 3;
    Rom[0x103] = 1;
    Rom[0x104 + 4] = 30;
    Rom[0x104 + 8] = 7;
    Rom[0x110 + 4] = 40;
    Rom[0x110 + 8] = 2;
    Rom[0x11c + 8] = 11;
    assert(Ps4Dce8FindDpRefSpread(Rom) == 0x104);
    Rom[0x11c + 4] = 50;
    assert(Ps4Dce8FindDpRefSpread(Rom) == 0x11c);
    Rom[0x100] -= 1;
    assert(Ps4Dce8FindDpRefSpread(Rom) == 0x104);
    Rom[0x102] = 2;
    assert(!Ps4Dce8FindDpRefSpread(Rom));
    assert(Ps4Dce8ParseGpuPllVco(Rom) == Vco);

    Rom[0xa3] = 1;
    assert(!Ps4Dce8ParseGpuPllVco(Rom));
    Rom[0xa3] = 2;
    Rom[0x9c] = 0xf0;
    Rom[0x9d] = 1;
    assert(!Ps4Dce8ParseGpuPllVco(Rom));
    Rom[0x9c] = 0xa0;
    Rom[0x9d] = 0;
    Rom[0x56] = 0xff;
    assert(!Ps4Dce8ParseGpuPllVco(Rom));
}
"""
with tempfile.TemporaryDirectory() as directory:
    output = Path(directory) / "ps4gpu-dto-test"
    subprocess.run([args.cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-x", "c",
                    "-", "-o", str(output)], input=code, text=True, check=True)
    subprocess.run([str(output)], check=True)
