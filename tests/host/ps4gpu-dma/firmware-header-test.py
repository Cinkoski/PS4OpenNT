#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

driver = args.root / "drivers/directx/ps4gpu"
source = (driver / "ps4_fw.c").read_text()
header = (driver / "ps4_fw.h").read_text()
declaration = re.search(
    r"typedef struct _PS4_COMMON_FW_HEADER\s*\{.*?\}\s*"
    r"PS4_COMMON_FW_HEADER,\s*\*PPS4_COMMON_FW_HEADER;",
    header, re.S).group()

start = source.index("if (Hdr->SizeBytes < sizeof(PS4_COMMON_FW_HEADER)")
opening = source.index("(", start)
depth = 1
end = opening + 1
while depth:
    if source[end] == "(":
        depth += 1
    elif source[end] == ")":
        depth -= 1
    end += 1
condition = source[opening + 1:end - 1]

fixture = r"""
#include <assert.h>
#include <stdint.h>
typedef uint32_t ULONG;
typedef uint16_t USHORT;
#define PS4_FW_IP_VERSION_ANY 0xFFFFU
#define PS4_FW_UCODE_VERSION_ANY 0xFFFFFFFFUL
""" + declaration + r"""
static int invalid(const PS4_COMMON_FW_HEADER *Hdr, ULONG RawSize)
{
    USHORT ExpectedIpVersionMajor = 7, ExpectedIpVersionMinor = 4;
    ULONG ExpectedUcodeVersion = 0xe5;
    return (""" + condition + r""");
}
int main(void)
{
    PS4_COMMON_FW_HEADER h = { 64, 32, 1, 0, 7, 4, 0xe5, 32, 32, 0 };
    assert(!invalid(&h, 64));
    h.HeaderSizeBytes = 40; h.UcodeArrayOffsetBytes = 40; h.UcodeSizeBytes = 24;
    assert(!invalid(&h, 64));
    h.UcodeArrayOffsetBytes = 36; assert(invalid(&h, 64));
    h.HeaderSizeBytes = 32; h.UcodeArrayOffsetBytes = 32; h.UcodeSizeBytes = 32;
    h.SizeBytes = 32; assert(invalid(&h, 64)); h.SizeBytes = 64;
    h.SizeBytes = 63; assert(invalid(&h, 64)); h.SizeBytes = 64;
    h.SizeBytes = 65; assert(invalid(&h, 64)); h.SizeBytes = 64;
    h.HeaderSizeBytes = 31; assert(invalid(&h, 64)); h.HeaderSizeBytes = 32;
    h.HeaderSizeBytes = 65; assert(invalid(&h, 64)); h.HeaderSizeBytes = 32;
    h.UcodeArrayOffsetBytes = 65; assert(invalid(&h, 64)); h.UcodeArrayOffsetBytes = 32;
    h.UcodeSizeBytes = 0; assert(invalid(&h, 64)); h.UcodeSizeBytes = 32;
    h.UcodeSizeBytes = 31; assert(invalid(&h, 64)); h.UcodeSizeBytes = 32;
    h.UcodeSizeBytes = 36; assert(invalid(&h, 64)); h.UcodeSizeBytes = 32;
    h.UcodeSizeBytes = 0xfffffffcU; assert(invalid(&h, 64)); h.UcodeSizeBytes = 32;
    h.IpVersionMajor = 8; assert(invalid(&h, 64));
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    source_path = Path(directory) / "firmware-header.c"
    binary_path = Path(directory) / "firmware-header"
    source_path.write_text(fixture)
    subprocess.run([args.cc, "-std=c99", "-Wall", "-Wextra", "-Werror",
                    str(source_path), "-o", str(binary_path)], check=True)
    subprocess.run([str(binary_path)], check=True)
