#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Compare compiled SM5 programs with independent Bonaire assembly

import argparse
from pathlib import Path
import struct
import subprocess
import tempfile


def reference(variant):
    hs_lds_addr = "v_mov_b32_e32 v3, 40" if variant else "v_mul_i32_i24_e32 v3, 20, v2"
    return f"""
.section .text.ls,"ax",@progbits
    v_lshlrev_b32_e32 v2, 4, v0
    buffer_load_dwordx4 v[4:7], v2, s[0:3], 0 offen
    v_mul_i32_i24_e32 v2, 20, v1
    s_mov_b32 m0, -1
    s_waitcnt vmcnt(0)
    ds_write_b32 v2, v4
    ds_write_b32 v2, v5 offset:4
    ds_write_b32 v2, v6 offset:8
    ds_write_b32 v2, v7 offset:12
    s_waitcnt lgkmcnt(0)
    s_endpgm

.section .text.hs,"ax",@progbits
    s_mov_b32 m0, -1
    v_bfe_u32 v2, v1, 8, 5
    {hs_lds_addr}
    ds_read_b32 v4, v3
    ds_read_b32 v5, v3 offset:4
    ds_read_b32 v6, v3 offset:8
    ds_read_b32 v7, v3 offset:12
    v_lshlrev_b32_e32 v3, 4, v2
    s_waitcnt lgkmcnt(0)
    buffer_store_dwordx4 v[4:7], v3, s[4:7], s8 offen glc
    v_cmp_eq_u32_e64 vcc, 0, v2
    s_and_saveexec_b64 s[10:11], vcc
    s_cbranch_execz .Lhs_end
    v_mov_b32_e32 v3, 0
    ds_read_b32 v4, v3 offset:{32 if variant else 12}
    s_waitcnt lgkmcnt(0)
    buffer_store_dword v4, off, s[4:7], s8 offset:48 glc
    v_mov_b32_e32 v4, 0x80000000
    buffer_store_dword v4, off, s[0:3], s9 glc
    v_mov_b32_e32 v4, {8.0 if variant else 2.0}
    v_mov_b32_e32 v5, 3.0
    v_mov_b32_e32 v6, 4.0
    v_mov_b32_e32 v7, 3.0
    buffer_store_dwordx4 v[4:7], off, s[0:3], s9 offset:4 glc
.Lhs_end:
    s_mov_b64 exec, s[10:11]
    s_waitcnt vmcnt(0)
    s_endpgm

.section .text.ds,"ax",@progbits
    buffer_load_dwordx4 v[8:11], off, s[0:3], s4 offset:{32 if variant else 0} glc
    buffer_load_dword v6, off, s[0:3], s4 offset:48 glc
    v_mov_b32_e32 v4, v{1 if variant else 0}
    v_mov_b32_e32 v5, v{0 if variant else 1}
    v_mov_b32_e32 v7, {"1.0" if variant else "0"}
    s_waitcnt vmcnt(0)
    v_add_f32_e32 v4, v4, v8
    v_add_f32_e32 v5, v5, v9
    v_add_f32_e32 v6, v6, v10
    v_add_f32_e32 v7, v7, v11
    exp pos0 v4, v5, v6, v7 done
    s_endpgm
"""


parser = argparse.ArgumentParser()
parser.add_argument("--compiler-test", required=True)
parser.add_argument("--llvm-mc", required=True)
parser.add_argument("--llvm-objcopy", required=True)
args = parser.parse_args()

output = subprocess.check_output([args.compiler_test], text=True).strip().split("\n\n")
variants, stages = (False, True), ("ls", "hs", "ds")
if len(output) != len(variants) * len(stages):
    raise SystemExit("Expected separate compiled LS, HS and DS for each triangle variant")
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    for index, variant in enumerate(variants):
        obj, binary = path / "ref.o", path / "ref.bin"
        subprocess.run([args.llvm_mc, "-triple=amdgcn--", "-mcpu=bonaire", "-filetype=obj",
                        "-o", str(obj)], input=reference(variant), text=True, check=True)
        for slot, stage in enumerate(stages):
            subprocess.run([args.llvm_objcopy, "--dump-section", f".text.{stage}={binary}",
                            str(obj), str(path / "copy.o")], check=True)
            expected = binary.read_bytes()
            words = output[index * len(stages) + slot].splitlines()
            actual = b"".join(struct.pack("<I", int(word, 16)) for word in words)
            if actual != expected:
                raise SystemExit(f"Variant {index}, {stage}: ISA mismatch\n"
                                 f"actual:   {actual.hex(' ', -4)}\n"
                                 f"expected: {expected.hex(' ', -4)}")
print("PASS: SM5 triangle LS/HS/DS lowering is bit-exact with LLVM Bonaire assembly")
