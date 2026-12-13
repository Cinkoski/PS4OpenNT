#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
from pathlib import Path
import struct
import sys
import zlib


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
args = parser.parse_args()

root = args.root
firmware = root / "sources/linux/extra_firmware/amdgpu"
if not firmware.is_dir():
    firmware = root / "../linux/extra_firmware/amdgpu"
if not firmware.is_dir():
    print("SKIP: external AMDGPU firmware directory is not supplied")
    sys.exit(77)


def read_identity(path):
    data = path.read_bytes()
    fields = struct.unpack_from("<IIHHHHIIII", data)
    size, header_size, _, _, ip_major, ip_minor, ucode, ucode_size, offset, crc = fields
    assert size == len(data)
    assert header_size >= 32 and offset >= header_size and offset + ucode_size <= len(data)
    return {
        "ip": (ip_major, ip_minor),
        "ucode": ucode,
        "header_size": header_size,
        "crc_ok": zlib.crc32(data[offset:offset + ucode_size]) & 0xFFFFFFFF == crc,
    }


expected = {
    "liverpool_pfp.bin": ((7, 4), 0xE5),
    "gladius_a_pfp.bin": ((7, 4), 0xE5),
    "gladius_b_pfp.bin": ((7, 4), 0xE5),
    "liverpool_ce.bin": ((7, 4), 0x7A),
    "gladius_a_ce.bin": ((7, 4), 0x7A),
    "gladius_b_ce.bin": ((7, 4), 0x7A),
    "liverpool_me.bin": ((7, 4), 0xBB),
    "gladius_a_me.bin": ((7, 4), 0xBB),
    "gladius_b_me.bin": ((7, 4), 0xBB),
    "liverpool_mec.bin": ((7, 2), 0x1A5),
    "gladius_a_mec.bin": ((7, 2), 0x1A5),
    "gladius_b_mec.bin": ((7, 2), 0x1A5),
    "liverpool_mec2.bin": ((7, 2), 0x1A5),
    "gladius_a_mec2.bin": ((7, 2), 0x1A5),
    "gladius_b_mec2.bin": ((7, 2), 0x1A5),
    "liverpool_rlc.bin": ((7, 2), 0x10),
    "gladius_rlc.bin": ((7, 2), 0x10),
    "liverpool_sdma.bin": ((2, 1), 0x4C),
    "liverpool_sdma1.bin": ((2, 1), 0x4C),
    "gladius_sdma.bin": ((2, 1), 0x4C),
    "gladius_sdma1.bin": ((2, 1), 0x4C),
    "liverpool_refresh_uvd.bin": ((5, 0), 0x01005C2B),
}

for name, (ip, ucode) in expected.items():
    identity = read_identity(firmware / name)
    if identity["ip"] != ip or identity["ucode"] != ucode:
        raise RuntimeError(f"{name}: unexpected firmware identity {identity}")
    if identity["header_size"] == 32 and not identity["crc_ok"]:
        raise RuntimeError(f"{name}: invalid 32-byte-header payload CRC")

gfx = (root / "drivers/directx/ps4gpu/ps4_gfx7.c").read_text()
sdma = (root / "drivers/directx/ps4gpu/ps4_sdma.c").read_text()
uvd = (root / "drivers/directx/ps4gpu/ps4_uvd.c").read_text()
fw = (root / "drivers/directx/ps4gpu/ps4_fw.c").read_text()

required = (
    "Ps4FwLoadExpected(FwName, 7, 2, 0x10UL, &Fw)",
    "ExpectedIpVersionMajor,",
    "ExpectedIpVersionMinor,",
    "ExpectedUcodeVersion,",
)
for text in required:
    if text not in gfx:
        raise RuntimeError(f"GFX firmware expected-version check missing: {text}")
if "Ps4FwLoadExpected(FwName, 2, 1, 0x4cUL, Image)" not in sdma:
    raise RuntimeError("SDMA firmware expected identity is missing")
if "PS4_UVD_LIVERPOOL_UCODE_VER" not in uvd:
    raise RuntimeError("UVD firmware expected ucode version is missing")
if "RtlComputeCrc32(0, RawBuffer + Hdr->UcodeArrayOffsetBytes" not in fw:
    raise RuntimeError("32-byte firmware header CRC validation is missing")
