#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the newc cpio archives and the disk image parts of the PS4 USB install.

They replace `cpio` and LiberNT's `mkdiskimg`, which the Windows image build
cannot use: there is no cpio there, and mkdiskimg keeps sizes in a 32-bit long.
"""

from __future__ import annotations

import os
import struct
from collections.abc import Iterable
from pathlib import Path

SECTOR = 512
CHUNK = 1024 * 1024


def cpio_archive(files: dict[str, Path]) -> bytes:
    """Archive {name in the archive: host file}, adding the parent directories.

    The result matches `cpio -o -H newc -R 0:0 --reproducible` on a sorted tree
    with 0755 directories and 0644 files, except that every time stamp is zero.
    """
    entries: dict[str, Path | None] = {}
    for name, source in files.items():
        parts = name.split("/")
        for depth in range(1, len(parts)):
            entries.setdefault("/".join(parts[:depth]), None)
        entries[name] = source
    archive = bytearray()

    def add(name: str, inode: int, mode: int, links: int, data: bytes) -> None:
        encoded = name.encode() + b"\0"
        fields = (inode, mode, 0, 0, links, 0, len(data), 0, 0, 0, 0, len(encoded), 0)
        archive.extend(b"070701" + b"".join(b"%08X" % value for value in fields) + encoded)
        archive.extend(bytes(-len(archive) % 4))
        archive.extend(data)
        archive.extend(bytes(-len(archive) % 4))

    for inode, name in enumerate(sorted(entries, key=str.encode)):
        source = entries[name]
        if source is None:
            add(name, inode, 0o040755, 2, b"")
        else:
            add(name, inode, 0o100644, 1, Path(source).read_bytes())
    add("TRAILER!!!", 0, 0, 1, b"")
    archive.extend(bytes(-len(archive) % SECTOR))
    return bytes(archive)


def ntfs_partition_mb(sizes: Iterable[int], directories: int, free_mb: int) -> int:
    """Return the partition size for files of these sizes and 4 KiB clusters."""
    cluster = 4096
    used = sum(-(-size // cluster) * cluster + 1024 for size in sizes)
    return (used + directories * 8192) // (1024 * 1024) + 64 + free_mb


def _chs(lba: int) -> bytes:
    cylinder, rest = divmod(lba, 255 * 63)
    head, sector = divmod(rest, 63)
    sector += 1
    if cylinder > 1023:
        cylinder, head, sector = 1023, 254, 63
    return bytes((head, sector | ((cylinder >> 2) & 0xC0), cylinder & 0xFF))


def _patch(stream, offset: int, data: bytes) -> None:
    stream.seek(offset)
    stream.write(data)


def _patch_boot_record(stream, boot: bytes, start: int, size: int) -> None:
    """Record where the partition landed, as mkdiskimg does."""
    base = start * SECTOR
    if boot[3:11] == b"NTFS    ":
        # Sectors per track, heads and hidden sectors, in the boot sector and its backup.
        for offset in (base, base + size - SECTOR):
            _patch(stream, offset + 24, struct.pack("<HHI", 63, 255, start))
        return
    sector_size, reserved, fats = struct.unpack_from("<HxHB", boot, 11)
    fat_sectors, = struct.unpack_from("<I", boot, 36)
    backup, = struct.unpack_from("<H", boot, 50)
    if (sector_size != SECTOR or boot[22:24] != b"\0\0" or not reserved or not fats
            or not fat_sectors):
        raise ValueError("the partition holds neither NTFS nor FAT32")
    for offset in [base] + ([base + backup * SECTOR] if backup not in (0, 0xFFFF) else []):
        _patch(stream, offset + 28, struct.pack("<I", start))
        _patch(stream, offset + 21, b"\xF8")
        _patch(stream, offset + 64, b"\xFF")
    for index in range(fats):
        _patch(stream, base + (reserved + index * fat_sectors) * SECTOR,
               bytes.fromhex("f8ffff0fffffff0f"))


def write_mbr_image(output: Path, signature: int,
                    partitions: list[tuple[Path, int, int]]) -> None:
    """Assemble a sparse disk image from (partition file, start sector, type)."""
    mbr = bytearray(SECTOR)
    struct.pack_into("<I", mbr, 440, signature)
    mbr[510:] = b"\x55\xAA"
    layout = []
    end = 1
    for index, (path, start, kind) in enumerate(partitions):
        size = os.path.getsize(path)
        sectors = (size + SECTOR - 1) // SECTOR
        if index >= 4 or start < end or not sectors or start + sectors > 0xFFFFFFFF:
            raise ValueError(f"partition {index + 1} does not fit the MBR")
        end = start + sectors
        struct.pack_into("<B3sB3sII", mbr, 446 + 16 * index, 0x80 if index == 0 else 0,
                         _chs(start), kind, _chs(end - 1), start, sectors)
        layout.append((path, start, size))
    temporary = output.with_name(output.name + ".tmp")
    with temporary.open("w+b") as stream:
        stream.truncate(end * SECTOR)
        stream.write(mbr)
        for path, start, size in layout:
            with open(path, "rb") as source:
                position = start * SECTOR
                for chunk in iter(lambda: source.read(CHUNK), b""):
                    # Skipping zeros keeps the free space of the volume sparse.
                    if chunk.count(0) != len(chunk):
                        _patch(stream, position, chunk)
                    position += len(chunk)
            with open(path, "rb") as source:
                boot = source.read(SECTOR)
            _patch_boot_record(stream, boot, start, size)
    temporary.replace(output)
