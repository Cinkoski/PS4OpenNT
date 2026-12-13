#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate the standalone MSAA probe's checksummed SM5 fixtures to stdout."""

from math import sin
from struct import pack, unpack


def words(*values):
    return pack(f"<{len(values)}I", *values)


def dxbc_checksum(data):
    # DXBC uses the RFC 1321 compression function with different final blocks.
    length = len(data)
    split = length & ~63
    body, tail = data[:split], data[split:] + b"\x80"
    prefix, suffix = words(length * 8), words(length * 2 + 1)
    if length % 64 >= 56:
        body, tail = body + tail.ljust(64, b"\0"), b""
    body += prefix + tail.ljust(56, b"\0") + suffix
    mask = (1 << 32) - 1
    shifts = ((7, 12, 17, 22), (5, 9, 14, 20), (4, 11, 16, 23), (6, 10, 15, 21))
    state = (0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476)
    for i in range(0, len(body), 64):
        block = unpack("<16I", body[i:i + 64])
        a, b, c, d = state
        for j in range(64):
            group = j // 16
            f, k = (((b & c) | (~b & d), j),
                    ((d & b) | (~d & c), 5 * j + 1),
                    (b ^ c ^ d, 3 * j + 5),
                    (c ^ (b | ~d), 7 * j))[group]
            value = (a + f + block[k % 16] + int(abs(sin(j + 1)) * (1 << 32))) & mask
            shift = shifts[group][j % 4]
            a, b, c, d = d, (b + ((value << shift) | (value >> (32 - shift)))) & mask, b, c
        state = tuple((x + y) & mask for x, y in zip(state, (a, b, c, d)))
    return words(*state)


def signature(entries, output=False):
    table = words(len(entries), 8)
    strings = b""
    for name, index, system, kind, reg, mask in entries:
        used = 0 if output else mask
        table += words(8 + 24 * len(entries) + len(strings), index, system, kind, reg, mask | used << 8)
        strings += name.encode("ascii") + b"\0"
    return table + strings + b"\0" * (-len(strings) % 4)


def shader(stage, inputs, outputs, *instructions):
    sm = sum(instructions, ()) + ins(0x3e)
    chunks = [(b"ISGN", signature(inputs)), (b"OSGN", signature(outputs, True)),
              (b"SHEX", words(stage << 16 | 0x50, len(sm) + 2, *sm))]
    header = []
    body = b""
    for tag, data in chunks:
        header.append(32 + 4 * len(chunks) + len(body))
        body += tag + words(len(data)) + data
    payload = words(1, 32 + 4 * len(chunks) + len(body), len(chunks), *header) + body
    return b"DXBC" + dxbc_checksum(payload) + payload


def ins(op, *args):
    args = sum(args, ())
    return (op | (len(args) + 1) << 24, *args)


def dst(kind, number, mask):
    return (0x100002 | kind << 12 | mask << 4, number)


def src(kind, number, swizzle=0xe4):
    return (0x100006 | kind << 12 | swizzle << 4, number)


def imm(value):
    return (0x4001, value)


def cb(component):
    return (0x208006 | (component * 0x55) << 4, 0, 0)


out = [("SV_Target", 0, 0, 3, 0, 15)]
uv = [("TEXCOORD", i, 0, 3, i + 1, 1) for i in range(3)]
pos_in = ("POSITION", 0, 0, 3, 0, 7)
pos_out = ("SV_Position", 0, 1, 3, 0, 15)
one, half, bucket = 0x3f800000, 0x3f000000, 0x3b808081
color = dst(2, 0, 15)
vertex = shader(1, [pos_in], [pos_out] + uv,
                ins(0x5f, dst(1, 0, 7)), ins(0x67, dst(2, 0, 15), (1,)),
                *(ins(0x65, dst(2, i + 1, 1)) for i in range(3)),
                ins(0x36, dst(2, 0, 7), src(1, 0)),
                ins(0x36, dst(2, 0, 8), imm(one)),
                *(ins(0x32, dst(2, i + 1, 1), src(1, 0, 0), imm(half), imm(half))
                  for i in range(3)))


def interp(sample):
    modes = (4, 7, 6) if sample else (4, 4, 2)
    return shader(0, uv, out,
                  *(ins(0x62 | mode << 11, dst(1, i + 1, 1)) for i, mode in enumerate(modes)),
                  ins(0x65, color),
                  *(ins(0x36, dst(2, 0, 1 << i), src(1, i + 1, 0)) for i in range(3)),
                  ins(0x36, dst(2, 0, 8), imm(one)))


def histogram(sample=False, filtered=False):
    coverage = (0x2300a,)
    mask_out = (0xf001,)
    index = [("SV_SampleIndex", 0, 10, 1, 0, 1)] if sample else []
    outputs = out + ([("SV_Coverage", 0, 0, 1, 0xffffffff, 1)] if filtered else [])
    code = [ins(0x59, (0x208e46, 0, 1)), ins(0x62 | 1 << 11, (0x23012,))]
    if sample:
        code += [ins(0x63 | 1 << 11, dst(1, 0, 1), (10,))]
    code += [ins(0x65, color)]
    if filtered:
        code += [ins(0x65, mask_out)]
    code += [ins(0x68, (3,)), ins(0x36, dst(0, 0, 1), coverage)]
    if sample:
        code += [ins(0x50, dst(0, 1, 1), src(1, 0, 0), imm(4)),
                 ins(0x0d | 1 << 18, src(0, 1, 0))]
    if filtered:
        code += [ins(0x01, mask_out, src(0, 0, 0), imm(5))]
    for channel in range(4):
        code += [ins(0x1e, dst(0, 1, 1), cb(0), imm(channel)),
                 ins(0x20, dst(0, 2, 1), src(0, 1, 0), src(0, 0, 0)),
                 ins(0x37, dst(2, 0, 1 << channel), src(0, 2, 0), imm(bucket), imm(0))]
    return shader(0, index, outputs, *code)


def readback(samples):
    return shader(0, [("SV_Position", 0, 1, 3, 0, 3)], out,
                  ins(0x58 | 4 << 11 | samples << 16, (0x107000, 0), (0x5555,)),
                  ins(0x59, (0x208e46, 0, 1)), ins(0x64 | 4 << 11, dst(1, 0, 3), (1,)),
                  ins(0x65, color), ins(0x68, (1,)),
                  ins(0x1b, dst(0, 0, 3), src(1, 0, 0x44)),
                  ins(0x2e, color, src(0, 0, 0x44), src(7, 0), cb(1)))


# Eval probe: POSITION.z supplies W and POSITION.xy supplies projected NDC.
eval_vertex = shader(1, [pos_in], [pos_out] + uv,
                     ins(0x5f, dst(1, 0, 7)), ins(0x67, dst(2, 0, 15), (1,)),
                     *(ins(0x65, dst(2, i + 1, 1)) for i in range(3)),
                     ins(0x38, dst(2, 0, 3), src(1, 0), src(1, 0, 0xaa)),
                     ins(0x38, dst(2, 0, 4), src(1, 0, 0xaa), imm(half)),
                     ins(0x36, dst(2, 0, 8), src(1, 0, 0xaa)),
                     *(ins(0x32, dst(2, i + 1, 1), src(1, 0, 0x55 if i == 2 else 0),
                           imm(half), imm(half)) for i in range(3)))

# Select (pixel X + 1) & (samples - 1), not the invocation's sample.
eval_pixel = shader(0, [("SV_Position", 0, 1, 3, 0, 1)] + uv, out,
                    ins(0x59, (0x208e46, 0, 1)), ins(0x64 | 4 << 11, dst(1, 0, 1), (1,)),
                    *(ins(0x62 | mode << 11, dst(1, i + 1, 1)) for i, mode in enumerate((4, 2, 4))),
                    ins(0x65, color), ins(0x68, (1,)),
                    ins(0x1c, dst(0, 0, 1), src(1, 0, 0)),
                    ins(0x1e, dst(0, 0, 1), src(0, 0, 0), imm(1)),
                    ins(0x01, dst(0, 0, 1), src(0, 0, 0), cb(0)),
                    *(ins(0xcc, dst(2, 0, 1 << i), src(1, i + 1, 0), src(0, 0, 0)) for i in range(3)),
                    ins(0x36, dst(2, 0, 8), imm(one)))


def centroid_pixel(linear):
    center_mode = 4 if linear else 2
    return shader(0, uv[:2], out,
                  ins(0x62 | center_mode << 11, dst(1, 1, 1)),
                  ins(0x62 | (center_mode + 1) << 11, dst(1, 2, 1)),
                  ins(0x65, color),
                  ins(0x36, dst(2, 0, 1), src(1, 1, 0)),
                  ins(0x36, dst(2, 0, 2), src(1, 2, 0)),
                  ins(0xcd, dst(2, 0, 4), src(1, 1, 0)),
                  ins(0x36, dst(2, 0, 8), imm(one)))


fixtures = {
    "vertexDxbc": vertex, "pixelDxbc": interp(False), "perSampleDxbc": interp(True),
    "readbackDxbc": readback(4), "pixelMaskDxbc": histogram(), "sampleMaskDxbc": histogram(sample=True),
    "filteredMaskDxbc": histogram(filtered=True), "readback8Dxbc": readback(8),
    "evalVertexDxbc": eval_vertex, "evalPixelDxbc": eval_pixel,
    "linearCentroidDxbc": centroid_pixel(True), "perspCentroidDxbc": centroid_pixel(False),
}

if __name__ == "__main__":
    print("/* Generated by gen_msaa_clipper_dxbc.py; do not edit. */\n#pragma once\n")
    print("#include <stdint.h>\n")
    for name, blob in fixtures.items():
        print(f"static constexpr uint32_t {name}[] = {{")
        for offset in range(0, len(blob), 24):
            chunk = blob[offset:offset + 24]
            print("    " + ", ".join(f"0x{n:08x}" for n in unpack(f"<{len(chunk) // 4}I", chunk)) + ",")
        print("};\n", end="\n")
