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
model = (args.root / "sdk/include/ps4/ps4gpu_model.h").read_text()
code += "\n".join(re.findall(r"(?m)^#define PS4GPU_PCI_DEVICE_\w+.*$", model)) + "\n"
code += "\n".join(re.findall(r"(?m)^#define PS4_DCE8_(?:VBIOS_SHADOW_SIZE|DENTIST_DPREFCLK_DIV_\w+).*$", source)) + "\n"
for name in ("Ps4Dce8ParseGpuPllVco", "Ps4Dce8DtoModuleFromReference"):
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
    assert(Ps4Dce8DtoModuleFromReference(Vco, 0x16191313) == 5818182);
    assert(Ps4Dce8DtoModuleFromReference(Vco, 64UL << 24) == 2000000);
    assert(Ps4Dce8DtoModuleFromReference(Vco, 96UL << 24) == 1000000);
    assert(Ps4Dce8DtoModuleFromReference(Vco, 7UL << 24) == 0);
    assert(Ps4Dce8DtoModuleFromReference(Vco, MAXULONG) == 0);
    assert(Ps4Dce8DtoModuleFromReference(MAXULONG, 0x16191313) == 0);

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
