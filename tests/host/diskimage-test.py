#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test the cpio and MBR writers, against cpio and mkdiskimg where available."""

from __future__ import annotations

import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import diskimage  # noqa: E402


def without_mtimes(archive: bytes) -> bytes:
    result = bytearray(archive)
    offset = archive.find(b"070701")
    while offset >= 0:
        result[offset + 46:offset + 54] = b"0" * 8
        offset = archive.find(b"070701", offset + 110)
    return bytes(result)


def fat32_partition() -> bytes:
    data = bytearray(2048 * 512)
    struct.pack_into("<HBHB", data, 11, 512, 1, 32, 2)
    data[21] = 0xF0
    struct.pack_into("<I", data, 36, 16)
    struct.pack_into("<H", data, 50, 6)
    data[510:512] = b"\x55\xAA"
    data[6 * 512:7 * 512] = data[:512]
    data[100 * 512:101 * 512] = b"x" * 512
    return bytes(data)


def ntfs_partition() -> bytes:
    data = bytearray(4096 * 512)
    data[3:11] = b"NTFS    "
    struct.pack_into("<H", data, 11, 512)
    data[510:512] = b"\x55\xAA"
    data[-512:] = data[:512]
    return bytes(data)


def main() -> None:
    with tempfile.TemporaryDirectory() as temporary:
        work = Path(temporary)
        tree = work / "tree"
        files = {}
        for name, content in {"EFI/BOOT/BOOTX64.EFI": b"boot", "EFI/LiberNT/Boot/BCD": b"",
                              "a.txt": b"12345", "Z": b"z" * 700}.items():
            path = tree / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(content)
            files[name] = path
        archive = diskimage.cpio_archive(files)
        assert len(archive) % 512 == 0 and archive.startswith(b"070701")
        assert archive.index(b"EFI/LiberNT\0") < archive.index(b"Z\0") < archive.index(b"a.txt\0")

        if os.name != "nt" and shutil.which("cpio"):
            for path in [tree, *tree.rglob("*")]:
                path.chmod(0o755 if path.is_dir() else 0o644)
            names = sorted(path.relative_to(tree).as_posix() for path in tree.rglob("*"))
            expected = subprocess.run(
                ["cpio", "-o", "-H", "newc", "-R", "0:0", "--reproducible", "--quiet"],
                cwd=tree, input="\n".join(names).encode() + b"\n",
                stdout=subprocess.PIPE, check=True).stdout
            assert without_mtimes(archive) == without_mtimes(expected)

        parts = [(work / "fat", 2048, 0x0C), (work / "ntfs", 4096, 0x07)]
        parts[0][0].write_bytes(fat32_partition())
        parts[1][0].write_bytes(ntfs_partition())
        image = work / "disk.img"
        diskimage.write_mbr_image(image, 0x4C4E5455, parts)
        data = image.read_bytes()
        assert len(data) == 8192 * 512 and data[440:444] == b"UTNL" and data[510:512] == b"\x55\xAA"
        assert data[446] == 0x80 and data[462] == 0
        assert struct.unpack_from("<II", data, 462 + 8) == (4096, 4096)
        assert struct.unpack_from("<I", data, 2048 * 512 + 28)[0] == 2048
        assert struct.unpack_from("<I", data, len(data) - 512 + 28)[0] == 4096

        # mkdiskimg comes with LiberNT; build it when the test view has its source.
        source = Path(sys.argv[1] if len(sys.argv) > 1 else "") / "sdk/tools/mkdiskimg/mkdiskimg.c"
        compiler = shutil.which("cc") or shutil.which("clang")
        if os.name != "nt" and compiler and source.is_file():
            tool = work / "mkdiskimg"
            subprocess.run([compiler, "-O1", "-o", str(tool), str(source)], check=True)
            reference = work / "reference.img"
            command = [str(tool), "-o", str(reference), "-signature", "4c4e5455"]
            for path, start, kind in parts:
                command += ["-partition", str(path), "-start", str(start), "-type", f"{kind:02x}"]
            subprocess.run(command, check=True, stdout=subprocess.DEVNULL)
            assert data == reference.read_bytes()
            print("matches mkdiskimg")
    print("diskimage tests passed")


if __name__ == "__main__":
    main()
