#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the contents of two PS4 disk images made from the same LiberNT build.

Everything a boot can see must match: the MBR, the boot sectors, and for each file
its name, short name, attributes, streams and security descriptor. Accepted are:

  - time stamps, volume serial numbers and the placement of files on the volumes
  - registry hives (BCD, SYSTEM) with other bytes but the same keys and values
  - an NTFS partition that is 1 MiB larger or smaller because of the hive sizes

The images are read without LiberNT's tools, so a fault in those also shows here.
Damaged filesystem structures are not looked for; ntfsimg --check does that.
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import subprocess
import sys
import tempfile
from collections.abc import Iterator
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import regf  # noqa: E402

SECTOR = 512
CHUNK = 4 * 1024 * 1024
SHOWN = 40
HIVES = ("/windows/system32/config/system", "/efi/libernt/boot/bcd")
# These record where files are and when they changed.
PLACEMENT = {"/$mft", "/$mftmirr", "/$logfile", "/$bitmap", "/$badclus", "/$secure"}
STANDARD_INFORMATION, FILE_NAME, SECURITY_DESCRIPTOR, DATA = 0x10, 0x30, 0x50, 0x80
# Volume name and information, reparse point, extended attributes.
OTHER = {0x60, 0x70, 0xC0, 0xD0, 0xE0}
Runs = list[tuple[int, int]]  # (byte offset in the image or -1 for zeros, length)


def require(condition: object, message: str) -> None:
    if not condition:
        raise ValueError(message)


@dataclass
class Entry:
    """A file or folder. properties must match, streams may be equivalent."""
    properties: dict[str, object] = field(default_factory=dict)
    streams: dict[str, tuple[int, Runs]] = field(default_factory=dict)


class Image:
    def __init__(self, path: Path):
        self.path = path
        self.stream = path.open("rb")
        self.size = self.stream.seek(0, 2)
        self.mbr = self.at(0, SECTOR)
        require(self.mbr[510:] == b"\x55\xAA", f"{path} has no MBR")
        self.partitions = [struct.unpack_from("<II", self.mbr, 446 + 16 * index + 8)
                           for index in range(4) if self.mbr[446 + 16 * index + 4]]
        require(len(self.partitions) == 2, f"{path} does not have two partitions")

    def at(self, offset: int, size: int) -> bytes:
        self.stream.seek(offset)
        data = self.stream.read(size)
        require(len(data) == size, f"{self.path} ends early")
        return data

    def chunks(self, content: tuple[int, Runs]) -> Iterator[bytes]:
        left, runs = content
        for offset, length in runs:
            position = 0
            while position < length and left:
                size = min(CHUNK, length - position, left)
                yield bytes(size) if offset < 0 else self.at(offset + position, size)
                position += size
                left -= size
        require(not left, f"{self.path}: a file is shorter than its size")

    def read(self, content: tuple[int, Runs]) -> bytes:
        return b"".join(self.chunks(content))

    def digest(self, content: tuple[int, Runs]) -> str:
        digest = hashlib.sha256()
        for chunk in self.chunks(content):
            digest.update(chunk)
        return digest.hexdigest()


def fat32_files(image: Image, start: int) -> dict[str, Entry]:
    base = start * SECTOR
    boot = image.at(base, SECTOR)
    sector_size, per_cluster, reserved, fats = struct.unpack_from("<HBHB", boot, 11)
    fat_sectors, = struct.unpack_from("<I", boot, 36)
    root, = struct.unpack_from("<I", boot, 44)
    require(sector_size == SECTOR and fat_sectors, "partition 1 is not FAT32")
    copies = [image.at(base + (reserved + index * fat_sectors) * SECTOR, fat_sectors * SECTOR)
              for index in range(fats)]
    require(len(set(copies)) == 1, f"{image.path}: the FATs differ")
    table = struct.unpack(f"<{fat_sectors * SECTOR // 4}I", copies[0])
    data = base + (reserved + fats * fat_sectors) * SECTOR
    cluster_size = per_cluster * SECTOR

    def chain(cluster: int) -> Runs:
        runs: Runs = []
        while 2 <= cluster < 0x0FFFFFF8:
            require(len(runs) < len(table), f"{image.path}: a FAT chain has a loop")
            runs.append((data + (cluster - 2) * cluster_size, cluster_size))
            cluster = table[cluster] & 0x0FFFFFFF
        return runs

    # Volume serial number, which comes from the clock.
    masked = boot[:67] + bytes(4) + boot[71:]
    backup = image.at(base + struct.unpack_from("<H", boot, 50)[0] * SECTOR, SECTOR)
    require(backup == boot, f"{image.path}: the backup boot sector of partition 1 differs")
    result = {"": Entry({"boot sector": masked})}

    def walk(cluster: int, parent: str) -> None:
        runs = chain(cluster)
        content = image.read((sum(length for _, length in runs), runs))
        long_name = ""
        for offset in range(0, len(content), 32):
            record = content[offset:offset + 32]
            if not record[0]:
                break
            attributes = record[11]
            if record[0] == 0xE5:
                continue
            if attributes == 0x0F:
                part = (record[1:11] + record[14:26] + record[28:32]).decode("utf-16-le")
                long_name = part.partition("\0")[0] + long_name
                continue
            short = record[:11].decode("latin-1")
            name, long_name = long_name, ""
            if record[0] == ord("."):
                continue
            if not name:
                # Bits 3 and 4 of byte 12: base name and extension are lower case.
                stem = short[:8].rstrip().lower() if record[12] & 8 else short[:8].rstrip()
                extension = (short[8:].rstrip().lower() if record[12] & 16
                             else short[8:].rstrip())
                name = stem + ("." + extension if extension else "")
            path = f"{parent}/{name}"
            require(path not in result, f"{image.path}: {path} exists twice")
            entry = result[path] = Entry({"attributes": attributes, "short name": short})
            high, low, size = struct.unpack_from("<H4xHI", record, 20)
            first = high << 16 | low
            if attributes & 0x10:
                walk(first, path)
            elif not attributes & 0x08:
                entry.streams[""] = (size, chain(first))

    walk(root, "")
    return result


class Ntfs:
    def __init__(self, image: Image, start: int, sectors: int):
        self.image = image
        self.base = start * SECTOR
        boot = image.at(self.base, SECTOR)
        require(boot[3:11] == b"NTFS    ", "partition 2 is not NTFS")
        require(image.at(self.base + (sectors - 1) * SECTOR, SECTOR) == boot,
                f"{image.path}: the backup boot sector of partition 2 differs")
        sector_size, per_cluster = struct.unpack_from("<HB", boot, 11)
        require(sector_size == SECTOR and per_cluster <= 128, "unsupported NTFS geometry")
        self.cluster = per_cluster * SECTOR
        size, = struct.unpack_from("<b", boot, 64)
        self.record = 1 << -size if size < 0 else size * self.cluster
        first = self.base + struct.unpack_from("<Q", boot, 48)[0] * self.cluster

        # Attributes of each file: base record number: {(type, name): [(start VCN, header)]}
        self.files: dict[int, dict[tuple[int, str], list[tuple[int, bytes]]]] = {}
        self.folders: set[int] = set()
        self._load(image.at(first, self.record), 0)
        table = self.content(self.files.pop(0)[DATA, ""])
        number = 0
        rest = b""
        for chunk in image.chunks(table):
            rest += chunk
            whole = len(rest) // self.record * self.record
            for offset in range(0, whole, self.record):
                self._load(rest[offset:offset + self.record], number)
                number += 1
            rest = rest[whole:]

    def _load(self, data: bytes, number: int) -> None:
        if data[:4] != b"FILE":
            return
        record = bytearray(data)
        offset, count = struct.unpack_from("<HH", record, 4)
        for index in range(1, count):
            end = index * SECTOR
            require(record[end - 2:end] == record[offset:offset + 2],
                    f"{self.image.path}: torn MFT record {number}")
            record[end - 2:end] = record[offset + 2 * index:offset + 2 * index + 2]
        position, flags, used = struct.unpack_from("<HHI", record, 20)
        base = struct.unpack_from("<Q", record, 32)[0] & 0xFFFFFFFFFFFF
        if not flags & 1:
            return
        if not base and flags & 2:
            self.folders.add(number)
        attributes = self.files.setdefault(base or number, {})
        while position < used:
            kind, length = struct.unpack_from("<II", record, position)
            if kind == 0xFFFFFFFF:
                break
            require(length, f"{self.image.path}: damaged MFT record {number}")
            header = bytes(record[position:position + length])
            name = header[struct.unpack_from("<H", header, 10)[0]:][:2 * header[9]]
            vcn = struct.unpack_from("<Q", header, 16)[0] if header[8] else 0
            attributes.setdefault((kind, name.decode("utf-16-le")), []).append((vcn, header))
            position += length

    @staticmethod
    def resident(header: bytes) -> bytes:
        require(not header[8], "unexpected nonresident attribute")
        size, offset = struct.unpack_from("<IH", header, 16)
        return header[offset:offset + size]

    def content(self, pieces: list[tuple[int, bytes]]) -> tuple[int, Runs]:
        """Return the size and the runs of a nonresident attribute."""
        pieces = sorted(pieces)
        require(not struct.unpack_from("<H", pieces[0][1], 12)[0] & 0x40FF,
                "compressed or encrypted files are not supported")
        size, initialized = struct.unpack_from("<QQ", pieces[0][1], 48)
        runs: Runs = []
        position = 0
        for vcn, header in pieces:
            require(vcn * self.cluster == position, "an attribute lacks a part")
            offset = struct.unpack_from("<H", header, 32)[0]
            lcn = 0
            while header[offset]:
                lengths, offsets = header[offset] & 15, header[offset] >> 4
                offset += 1
                length = int.from_bytes(header[offset:offset + lengths], "little") * self.cluster
                offset += lengths
                lcn += int.from_bytes(header[offset:offset + offsets], "little", signed=True)
                offset += offsets
                runs.append((self.base + lcn * self.cluster if offsets else -1, length))
                position += length
        # Clusters behind the initialized size hold old data and read as zeros.
        if initialized < size:
            kept, left = [], initialized
            for start, length in runs:
                valid = min(length, left)
                kept += [(start, valid)] * bool(valid)
                kept += [(-1, length - valid)] * (length > valid)
                left -= valid
            runs = kept
        return size, runs

    def descriptors(self) -> dict[int, bytes]:
        """Read the shared security descriptors from $Secure:$SDS."""
        data = self.image.read(self.content(self.files[9][DATA, "$SDS"]))
        result = {}
        block = 0x40000
        # Every second block repeats the one before it.
        for start in range(0, len(data), 2 * block):
            position, end = start, min(start + block, len(data))
            while position + 20 <= end:
                _, number, offset, size = struct.unpack_from("<IIQI", data, position)
                if size < 20 or offset != position:
                    break
                result[number] = data[position + 20:position + size]
                position += (size + 15) & ~15
        return result

    def entries(self) -> dict[str, Entry]:
        descriptors = self.descriptors()
        links: dict[int, list[tuple[int, str]]] = {}
        short: dict[int, list[str]] = {}
        for number, attributes in self.files.items():
            for _, header in attributes.get((FILE_NAME, ""), []):
                value = self.resident(header)
                parent = struct.unpack_from("<Q", value)[0] & 0xFFFFFFFFFFFF
                name = value[66:66 + 2 * value[64]].decode("utf-16-le", "surrogatepass")
                # Namespace 2 is a short name that belongs to a long one.
                if value[65] == 2:
                    short.setdefault(number, []).append(name)
                else:
                    links.setdefault(number, []).append((parent, name))

        paths: dict[int, str] = {5: ""}

        def folder(number: int, depth: int = 0) -> str:
            if number not in paths:
                require(number in links and depth < 256,
                        f"{self.image.path}: MFT record {number} has no path")
                parent, name = links[number][0]
                paths[number] = f"{folder(parent, depth + 1)}/{name}"
            return paths[number]

        result = {}
        for number, attributes in self.files.items():
            if number not in links:
                # Records 12 to 15 are reserved and have no name.
                require(number < 24, f"{self.image.path}: MFT record {number} has no name")
                continue
            standard = self.resident(attributes[STANDARD_INFORMATION, ""][0][1])
            entry = Entry({"folder": number in self.folders,
                           "attributes": struct.unpack_from("<I", standard, 32)[0],
                           "short names": sorted(short.get(number, [])),
                           "links": len(links[number])})
            private = attributes.get((SECURITY_DESCRIPTOR, ""))
            if private:
                header = private[0][1]
                entry.properties["security"] = (self.image.read(self.content(private))
                                                if header[8] else self.resident(header))
            elif len(standard) >= 56:
                identifier, = struct.unpack_from("<I", standard, 52)
                require(not identifier or identifier in descriptors,
                        f"{self.image.path}: unknown security ID {identifier}")
                entry.properties["security"] = descriptors.get(identifier)
            for (kind, name), pieces in attributes.items():
                header = pieces[0][1]
                if kind == DATA:
                    if header[8]:
                        entry.streams[name] = self.content(pieces)
                    else:
                        value = self.resident(header)
                        entry.properties[f"resident stream {name}".rstrip()] = value
                elif kind in OTHER:
                    entry.properties[f"attribute {kind:#x} {name}".rstrip()] = (
                        self.image.read(self.content(pieces)) if header[8]
                        else self.resident(header))
            for parent, name in links[number]:
                path = "" if number == 5 else f"{folder(parent)}/{name}"
                require(path not in result, f"{self.image.path}: {path} exists twice")
                result[path] = entry
        return result


def hive_content(data: bytes) -> dict[str, dict[str, tuple[int, bytes]]]:
    hive = regf.Hive(data)
    result = {}

    def walk(key: int, path: str) -> None:
        result[path] = {name: (kind, value) for name, kind, value in hive.values(key)}
        for child in hive.subkeys(key):
            walk(child, f"{path}\\{hive.name(child)}")

    walk(hive.root, "")
    return result


def hivex_content(data: bytes) -> bytes:
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory, "hive")
        path.write_bytes(data)
        return subprocess.run(["hivexregedit", "--export", "--prefix", "HIVE", str(path), "\\"],
                              check=True, stdout=subprocess.PIPE).stdout


def compare_hives(first: bytes, second: bytes, hivex: bool) -> str | None:
    """Return how two hives differ, or None if they hold the same."""
    one, two = hive_content(first), hive_content(second)
    if one != two:
        keys = [key for key in sorted(one.keys() | two.keys()) if one.get(key) != two.get(key)]
        return f"{len(keys)} registry keys differ, first: {keys[0]}"
    if hivex and hivex_content(first) != hivex_content(second):
        return "hivexregedit finds different contents"
    return None


def cpio_entries(data: bytes) -> list[tuple[str, tuple[int, ...], bytes]]:
    """Return (name, header without the time stamp and sizes, content) in file order."""
    result = []
    position = 0
    while True:
        require(data[position:position + 6] == b"070701", "damaged cpio archive")
        fields = [int(data[position + 6 + 8 * index:position + 14 + 8 * index], 16)
                  for index in range(13)]
        size, name_size = fields[6], fields[11]
        start = position + 110
        name = data[start:start + name_size - 1].decode()
        start = (start + name_size + 3) & ~3
        if name == "TRAILER!!!":
            return result
        result.append((name, (*fields[:5], *fields[7:11]), data[start:start + size]))
        position = (start + size + 3) & ~3


def compare_archives(first: bytes, second: bytes, hivex: bool) -> str | None:
    one, two = cpio_entries(first), cpio_entries(second)
    if [entry[:2] for entry in one] != [entry[:2] for entry in two]:
        return "the archives have other entries, order, modes or owners"
    for (name, _, data), (_, _, other) in zip(one, two):
        if data != other:
            hive = f"/{name}".lower() in HIVES
            problem = compare_hives(data, other, hivex) if hive else "other content"
            if problem:
                return f"{name} in the archive: {problem}"
    return None


class Comparison:
    def __init__(self, first: Image, second: Image, hivex: bool):
        self.images = first, second
        self.hivex = hivex
        self.problems: list[str] = []
        self.accepted: list[str] = []
        self.hive_sizes_differ = False

    def content(self, path: str, one: tuple[int, Runs], two: tuple[int, Runs]) -> str | None:
        """Compare a stream; return the problem, if there is one."""
        first, second = self.images
        if one[0] == two[0] and first.digest(one) == second.digest(two):
            return None
        name = path.lower()
        if name in HIVES:
            problem = compare_hives(first.read(one), second.read(two), self.hivex)
            kind = "same keys and values"
            self.hive_sizes_differ |= one[0] != two[0]
        elif name.endswith("/initramfs.cpio.gz"):
            problem = compare_archives(first.read(one), second.read(two), self.hivex)
            kind = "same archive members"
        else:
            problem = f"other content ({one[0]} and {two[0]} bytes)"
        if not problem:
            self.accepted.append(f"{path}: {kind}, {one[0]} and {two[0]} bytes")
        return problem

    def volumes(self, title: str, one: dict[str, Entry], two: dict[str, Entry],
                skipped: set[str] = frozenset()) -> None:
        for index, only in enumerate((one.keys() - two.keys(), two.keys() - one.keys())):
            self.problems += [f"{title}{path} is only in {self.images[index].path}"
                              for path in sorted(only)]
        size = 0
        for path in sorted(one.keys() & two.keys()):
            first, second = one[path], two[path]
            if path.lower() in skipped:
                continue
            for name in sorted(first.properties.keys() | second.properties.keys()):
                if first.properties.get(name) != second.properties.get(name):
                    self.problems.append(f"{title}{path}: other {name}")
            if first.streams.keys() != second.streams.keys():
                self.problems.append(f"{title}{path}: other streams")
                continue
            for name, content in first.streams.items():
                size += content[0]
                full = f"{path}:{name}" if name else path
                problem = self.content(full, content, second.streams[name])
                if problem:
                    self.problems.append(f"{title}{full}: {problem}")
        print(f"{title} {len(one)} and {len(two)} entries, {size} bytes compared")

    def run(self) -> None:
        first, second = self.images
        starts = [[start for start, _ in image.partitions] for image in self.images]
        require(starts[0] == starts[1], "the partitions start at different sectors")
        gap = starts[0][0] * SECTOR - SECTOR
        if first.at(SECTOR, gap) != second.at(SECTOR, gap):
            self.problems.append("the sectors before partition 1 differ")
        self.volumes("FAT", *(fat32_files(image, image.partitions[0][0])
                              for image in self.images))
        volumes = [Ntfs(image, *image.partitions[1]).entries() for image in self.images]
        sizes = [image.partitions[1][1] for image in self.images]
        mbrs = [bytearray(image.mbr) for image in self.images]
        boots = [bytearray(image.read(volume["/$Boot"].streams.pop("")))
                 for image, volume in zip(self.images, volumes)]
        self.volumes("NTFS", *volumes, PLACEMENT)

        for boot in boots:
            boot[72:80] = bytes(8)  # serial number, from the clock
        if sizes[0] != sizes[1]:
            note = f"the NTFS partitions have {sizes[0]} and {sizes[1]} sectors"
            if self.hive_sizes_differ and abs(sizes[0] - sizes[1]) == 2048:
                self.accepted.append(note + ", because of the hive sizes")
                for mbr, boot in zip(mbrs, boots):
                    mbr[446 + 16 + 5:446 + 16 + 8] = bytes(3)    # last sector as CHS
                    mbr[446 + 16 + 12:446 + 16 + 16] = bytes(4)   # sectors
                    boot[40:48] = bytes(8)    # sectors
                    boot[48:64] = bytes(16)   # places of $MFT and $MFTMirr
            else:
                self.problems.append(note)
        if mbrs[0] != mbrs[1]:
            self.problems.append("the MBRs differ")
        if boots[0] != boots[1]:
            self.problems.append("NTFS/$Boot: other content")
        for image in self.images:
            if image.size != sum(image.partitions[1]) * SECTOR:
                self.problems.append(f"{image.path} does not end with partition 2")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("first", type=Path)
    parser.add_argument("second", type=Path)
    parser.add_argument("--hivex", action="store_true",
                        help="also compare the hives as hivexregedit reads them")
    args = parser.parse_args()
    try:
        comparison = Comparison(Image(args.first), Image(args.second), args.hivex)
        comparison.run()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    for line in comparison.accepted:
        print(f"accepted: {line}")
    for line in comparison.problems[:SHOWN]:
        print(f"DIFFERENT: {line}")
    if comparison.problems:
        print(f"{len(comparison.problems)} differences")
        return 1
    print("The images have the same contents.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
