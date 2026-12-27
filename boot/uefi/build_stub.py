#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile, link and check the PS4 fake-UEFI stub (stub.elf and stub.bin).

The Makefile and the Windows image build both use this file, so the compiler
flags exist only here. Every source is compiled on each run; stub.bin is
replaced only when its contents change.
"""

from __future__ import annotations

import argparse
import os
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SOURCE = Path(__file__).resolve().parent
# PS4 display and UART drivers (ps4/disp), used at run time only on a PS4 (ps4.c).
DISP_C = ("icc.c", "icc_i2c.c", "util.c", "atom.c", "gpu.c", "atomdisp.c", "dce8.c", "dp.c",
          "disp.c", "bridge.c", "uart.c")
# xz-compressed initramfs (unxz.c): Linux lib/xz decoder.
XZ_C = ("xz_crc32.c", "xz_dec_stream.c", "xz_dec_lzma2.c", "xz_dec_bcj.c")

TARGET = "--target=x86_64-unknown-none-elf"
CFLAGS = [TARGET, "-ffreestanding", "-fno-stack-protector", "-mno-red-zone",
          "-mgeneral-regs-only", "-fPIE", "-fno-builtin", "-nostdlib", "-Os",
          "-ffunction-sections", "-fdata-sections", "-g",
          "-fno-asynchronous-unwind-tables", "-fno-unwind-tables", "-fvisibility=hidden",
          "-Wall", "-Wextra", "-Werror", "-std=gnu11", "-MMD", "-MP"]
ASFLAGS = [TARGET, "-fPIE", "-g", "-Wall", "-Werror", "-MMD", "-MP"]
LDFLAGS = ["-T", "linker.ld", "--no-pie", "-static", "--build-id=none", "-z", "noexecstack",
           "--gc-sections"]
ENTRY = 0x6000200


def sources() -> list[tuple[str, str, list[str]]]:
    """Return (source, object name, flags) in link order."""
    names = lambda pattern: sorted(path.name for path in SOURCE.glob(pattern))
    result = [(name, name[:-2] + ".o", CFLAGS) for name in names("*.c")]
    result += [(name, name[:-2] + ".o", ASFLAGS) for name in names("*.S")]
    # ps4disp.h renames the ps4/disp UART symbols that clash with uart.c.
    result += [(f"ps4/disp/{name}", f"disp/{name[:-2]}.o", [*CFLAGS, "-include", "ps4disp.h"])
               for name in DISP_C]
    result += [(f"xz/{name}", f"xz/{name[:-2]}.o", CFLAGS) for name in XZ_C]
    return result


def check_bzimage(image: bytes, elf: bytes) -> None:
    """Check the image the way ps4-kexec reads it (see tools/check-bzimage.sh)."""
    def require(condition: object, message: str) -> None:
        if not condition:
            raise RuntimeError(f"stub.bin: {message}")

    def field(offset: int, size: int) -> int:
        return int.from_bytes(image[offset:offset + size], "little")

    require(image[0x202:0x206] == b"HdrS", "no HdrS at 0x202")
    require(field(0x1FE, 2) == 0xAA55, "no 0xAA55 boot flag")
    payload = ((field(0x1F1, 1) or 4) + 1) * 512
    require(len(image) - payload <= field(0x1F4, 4) * 16, "syssize*16 < payload")
    require(field(0x260, 4) >= len(image) - payload, "init_size smaller than payload")
    require(field(payload + 0x200, 1), "no code at pm+0x200 (0x6000200)")
    require(field(0x211, 1) == 1, "loadflags != LOADED_HIGH")
    require(len(image) <= 256 * 1024,
            f"{len(image)} bytes > 256 KiB (ps4-kexec <4 GiB contig alloc risk)")

    require(elf[:6] == b"\x7fELF\x02\x01", "stub.elf is not a little-endian ELF64 file")
    entry, _, table = struct.unpack_from("<QQQ", elf, 24)
    size, count, names_index = struct.unpack_from("<HHH", elf, 58)
    # name, type, flags, address, offset, size, link, info, alignment, entry size
    sections = [struct.unpack_from("<IIQQQQIIQQ", elf, table + size * index)
                for index in range(count)]

    def string(section: int, offset: int) -> str:
        start = sections[section][4] + offset
        return elf[start:elf.index(b"\0", start)].decode("ascii", "replace")

    bad = []
    entry64 = entry == ENTRY
    for section in sections:
        name = string(names_index, section[0])
        if section[5] and (name in {".got", ".got.plt", ".plt", ".dynamic", ".interp", ".dynsym"}
                           or name.startswith((".rel.", ".rela."))):
            bad.append(name)
        if section[1] == 2:  # SHT_SYMTAB
            for offset in range(section[4], section[4] + section[5], section[9]):
                symbol, _, _, _, value, _ = struct.unpack_from("<IBBHQQ", elf, offset)
                entry64 |= value == ENTRY and string(section[6], symbol) == "entry64"
    require(entry64, f"ELF entry {entry:#x} / entry64 not at {ENTRY:#x}")
    require(not bad, "unexpected dynamic/relocation sections: " + ", ".join(bad))


def build(out: Path, cc: str, ld: str, objcopy: str, jobs: int) -> Path:
    out = out.resolve()
    units = sources()
    for _, name, _ in units:
        (out / "obj" / name).parent.mkdir(parents=True, exist_ok=True)

    def relative(path: Path) -> str:
        """Name outputs as the Makefile did: relative inside this folder."""
        try:
            return path.relative_to(SOURCE).as_posix()
        except ValueError:
            return str(path)

    objects = [relative(out / "obj" / name) for _, name, _ in units]

    def compile_one(unit: tuple[str, str, list[str]]) -> None:
        source, name, flags = unit
        subprocess.run([cc, *flags, "-c", "-o", relative(out / "obj" / name), source],
                       cwd=SOURCE, check=True)

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        list(pool.map(compile_one, units))
    # tests/emulator/variants.sh links variants from this list.
    (out / "obj/objlist").write_text(" ".join(objects) + "\n", encoding="utf-8")

    elf, image, temporary = out / "stub.elf", out / "stub.bin", out / "stub.bin.tmp"
    subprocess.run([ld, *LDFLAGS, "-o", relative(elf), *objects], cwd=SOURCE, check=True)
    subprocess.run([objcopy, "-O", "binary", relative(elf), relative(temporary)],
                   cwd=SOURCE, check=True)
    data = temporary.read_bytes()
    check_bzimage(data, elf.read_bytes())
    if image.is_file() and image.read_bytes() == data:
        temporary.unlink()
    else:
        temporary.replace(image)
    print(f"{image}: {len(data)} bytes")
    return image


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, default=SOURCE / "build")
    parser.add_argument("--cc", default="clang")
    parser.add_argument("--ld", default="ld.lld")
    parser.add_argument("--objcopy", default="llvm-objcopy")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    parser.add_argument("--print-cflags", action="store_true",
                        help="print the C flags for tests/emulator/variants.sh and exit")
    args = parser.parse_args()
    if args.print_cflags:
        print(" ".join(CFLAGS))
        return 0
    try:
        build(args.out, args.cc, args.ld, args.objcopy, args.jobs)
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
