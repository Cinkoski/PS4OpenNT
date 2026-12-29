#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Verify the handwritten CIK ISA of the tessellation probes

import argparse
from pathlib import Path
import re
import struct
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--llvm-mc", required=True)
parser.add_argument("--llvm-objcopy", required=True)
args = parser.parse_args()
source = args.root / "drivers/directx/ps4gpu/ps4_gfx7_tess_tri_probe.s"
backing = source.with_name("ps4_gfx7_tess_tri_backing.h").read_text()

# Little-endian instruction encodings for the three independently loaded stages.
expected = {
    "ls": "000081bf",
    "hs": ("ff020436 ff1f0000 8004a47d 0b0088bf"
           "ff02047e 00000080 004070e0 00020005"
           "f202047e f202067e f202087e f2020a7e"
           "044078e0 00020005 700f8cbf 000081bf"),
    "ds": "f1000006 f1020206 f002047e f202067e cf0800f8 00010203 000081bf",
}

with tempfile.TemporaryDirectory() as temp:
    obj = Path(temp) / "tess-tri.o"
    subprocess.run([args.llvm_mc, "-triple=amdgcn--", "-mcpu=bonaire",
                    "-filetype=obj", str(source), "-o", str(obj)], check=True)
    for stage, encoding in expected.items():
        blob = Path(temp) / f"{stage}.bin"
        subprocess.run([args.llvm_objcopy, "--dump-section", f".text.{stage}={blob}",
                        str(obj), str(Path(temp) / "copy.o")], check=True)
        actual = blob.read_bytes()
        if actual != bytes.fromhex(encoding):
            raise SystemExit(f"{stage}: incorrect CIK encoding: {actual.hex(' ')}")
        uploaded = re.search(rf"\b{stage.capitalize()}Code\[\] = \{{([^}}]+)\}};", backing)
        if not uploaded:
            raise SystemExit(f"{stage}: backing shader array not found")
        words = [int(word, 16) for word in re.findall(r"0x[0-9a-f]+", uploaded[1])]
        if actual != struct.pack(f"<{len(words)}I", *words):
            raise SystemExit(f"{stage}: VRAM upload differs from assembled ISA")
    # The register dump of the general probe.
    dump = source.with_name("ps4_gfx7_tess_dump_probe.s")
    blob = Path(temp) / "dump.bin"
    subprocess.run([args.llvm_mc, "-triple=amdgcn--", "-mcpu=bonaire",
                    "-filetype=obj", str(dump), "-o", str(obj)], check=True)
    subprocess.run([args.llvm_objcopy, "--dump-section", f".text.ds={blob}",
                    str(obj), str(Path(temp) / "copy.o")], check=True)
    uploaded = re.search(r"Ps4TessProbeDumpDsCode\[\] =\s*\{([^}]+)\};",
                         source.with_name("ps4_gfx7_tess_probe.h").read_text())
    if not uploaded:
        raise SystemExit("Register dump shader array not found")
    words = [int(word, 16) for word in re.findall(r"0x[0-9a-f]+", uploaded[1])]
    if blob.read_bytes() != struct.pack(f"<{len(words)}I", *words):
        raise SystemExit("Register dump differs from the assembled ISA")
print("PASS: CIK ISA of the triangle probe and of the register dump")
