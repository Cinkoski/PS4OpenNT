#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write a system image with tools/ps4nt.py on real Windows, to virtual disks only.

Needs Administrator. It attaches VHDs made in a temporary folder, so it is meant for a
disposable machine such as a CI runner and runs only with PS4NT_VHD_TEST=1.
"""

from __future__ import annotations

import hashlib
import importlib.util
import os
from pathlib import Path
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools/ps4nt.py"
SPEC = importlib.util.spec_from_file_location("ps4nt", SCRIPT)
ps4nt = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ps4nt)

MIB = 2**20
FAT_DATA = random.Random(1).randbytes(ps4nt.FAT_SECTORS * 512)
MARKER = random.Random(2).randbytes(5 * MIB)


def diskpart(folder: Path, *lines: str) -> None:
    script = folder / "diskpart.txt"
    script.write_text("\n".join(lines) + "\n", encoding="ascii")
    result = subprocess.run(["diskpart", "/s", str(script)], text=True, errors="replace",
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        raise AssertionError(f"diskpart failed: {lines}\n{result.stdout}")


def attach(test: unittest.TestCase, vhd: Path, megabytes: int, *lines: str,
           kind: str = "expandable") -> int:
    """Create and attach a virtual disk and return its number."""
    select = f'select vdisk file="{vhd}"'
    diskpart(vhd.parent, f'create vdisk file="{vhd}" maximum={megabytes} type={kind}',
             select, "attach vdisk", *lines)
    test.addCleanup(diskpart, vhd.parent, select, "detach vdisk")
    return int(subprocess.check_output(
        ["powershell", "-NoProfile", "-Command", f"(Get-DiskImage '{vhd}').Number"], text=True))


def volumes(number: int) -> list[dict]:
    (disk,) = [disk for disk in ps4nt.windows_disks() if disk["number"] == number]
    return disk["children"]


def raw(number: int, offset: int, size: int) -> bytes:
    with open(rf"\\.\PhysicalDrive{number}", "rb", buffering=0) as stream:
        stream.seek(offset)
        data = b""
        while len(data) < size:
            data += stream.read(min(size - len(data), 4 * MIB))
        return data


@unittest.skipUnless(os.environ.get("PS4NT_VHD_TEST") == "1", "set PS4NT_VHD_TEST=1 to run")
class VirtualDiskTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        directory = tempfile.TemporaryDirectory(prefix="vhd-")
        cls.addClassCleanup(directory.cleanup)
        cls.root = Path(directory.name).resolve()
        cls.zip = cls.root / "artifact" / "LiberNT-ps4.zip"
        cls.zip.parent.mkdir()
        cls.make_image(cls.zip)

    @classmethod
    def make_image(cls, target: Path) -> None:
        """Pack an image with the PS4 layout, whose NTFS partition Windows formatted."""
        folder = cls.root / "source"
        folder.mkdir()
        vhd, select = folder / "source.vhd", f'select vdisk file="{folder / "source.vhd"}"'
        diskpart(folder, f'create vdisk file="{vhd}" maximum=200 type=fixed', select,
                 "attach vdisk", "convert mbr",
                 f"create partition primary offset={ps4nt.NTFS_START // 2}",
                 "format fs=ntfs label=LIBERNT quick", "assign letter=T")
        try:
            Path("T:/marker.bin").write_bytes(MARKER)
        finally:
            diskpart(folder, select, "detach vdisk")
        # A fixed VHD is the plain disk followed by a footer.
        data = vhd.read_bytes()
        start, sectors = struct.unpack_from("<II", data, 446 + 8)
        assert start == ps4nt.NTFS_START, start
        sector = bytearray(512)
        sector[440:444] = ps4nt.MBR_SIGNATURE
        sector[450], sector[466] = 0x0C, 0x07
        struct.pack_into("<II", sector, 454, ps4nt.FAT_START, ps4nt.FAT_SECTORS)
        struct.pack_into("<II", sector, 470, start, sectors)
        sector[510:] = b"\x55\xaa"
        gap = bytes((ps4nt.FAT_START - 1) * 512)
        with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED, compresslevel=1) as archive:
            archive.writestr("LiberNT-ps4.img", bytes(sector) + gap + FAT_DATA
                             + data[start * 512:(start + sectors) * 512])
        shutil.rmtree(folder)

    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="target-", dir=self.root)
        self.addCleanup(directory.cleanup)
        self.folder = Path(directory.name)

    def deploy(self, number: int, *extra: str, image: Path | None = None,
               fails: str | None = None) -> str:
        result = subprocess.run(
            [sys.executable, str(SCRIPT), "deploy-system", "--image", str(image or self.zip),
             "--disk", str(number), "--yes", *extra],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        print(f"--- disk {number} {extra}\n{result.stdout}", flush=True)
        self.assertEqual(result.returncode, 1 if fails else 0, result.stdout)
        self.assertNotIn("Traceback", result.stdout)
        if fails:
            self.assertRegex(result.stdout, fails)
        # The extracted image is gone in every case.
        self.assertEqual(list(self.zip.parent.iterdir()), [self.zip])
        return result.stdout

    def check_deployed(self, number: int, disk_size: int) -> None:
        sector = raw(number, 0, 512)
        self.assertEqual(sector[440:444], ps4nt.MBR_SIGNATURE)
        start, sectors = struct.unpack_from("<II", sector, 470)
        self.assertEqual(start, ps4nt.NTFS_START)
        self.assertEqual((start + sectors) * 512, min(disk_size, 2**32 * 512 - MIB))
        self.assertEqual(raw(number, ps4nt.FAT_START * 512, len(FAT_DATA)), FAT_DATA)
        (ntfs,) = [volume for volume in volumes(number) if volume["fstype"] == "NTFS"]
        self.assertEqual(ntfs["extents"], [(number, start * 512, sectors * 512)])
        total = shutil.disk_usage(ntfs["path"]).total
        self.assertLessEqual(0, sectors * 512 - total, total)
        self.assertLess(sectors * 512 - total, 65536 + 512)
        marker = Path(ntfs["path"] + "marker.bin").read_bytes()
        self.assertEqual(hashlib.sha256(marker).digest(), hashlib.sha256(MARKER).digest())
        result = subprocess.run(["chkdsk", ntfs["path"].rstrip("\\")], text=True,
                                errors="replace", stdout=subprocess.PIPE)
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_deploy(self):
        number = attach(self, self.folder / "target.vhd", 600, "convert gpt",
                        "create partition primary size=300", "format fs=ntfs label=OLD quick",
                        "assign letter=S")
        old = Path("S:/old.txt")
        old.write_text("still here")

        def edges():
            return raw(number, 0, MIB), raw(number, 599 * MIB, MIB)

        before = edges()
        self.deploy(number, fails="is not a USB disk")
        self.deploy(number, "--allow-internal", "--serial", "wrong", fails="not wrong")
        self.assertRegex(self.deploy(number, "--allow-internal", "--dry-run"),
                         r"S:\\ NTFS OLD\s+dry run: would erase")
        shutil.copyfile(self.zip, "S:/copy.zip")
        self.deploy(number, "--allow-internal", image=Path("S:/copy.zip"),
                    fails="stored on the target disk")
        with old.open("rb"):
            self.deploy(number, "--allow-internal", fails="is in use")
        self.assertEqual(old.read_text(), "still here")
        self.assertEqual(edges(), before)

        # The second run replaces a deployed system whose volumes are mounted.
        for _ in range(2):
            self.assertIn("read-back verified", self.deploy(number, "--allow-internal"))
            self.check_deployed(number, 600 * MIB)

        other = attach(self, self.folder / "other.vhd", 600)
        self.deploy(other, "--allow-internal", fails="another LiberNT disk")

    def test_keep_partition_size_on_a_blank_disk(self):
        number = attach(self, self.folder / "blank.vhd", 600)
        self.deploy(number, "--allow-internal", "--no-expand")
        with zipfile.ZipFile(self.zip) as archive, archive.open("LiberNT-ps4.img") as stream:
            self.assertEqual(raw(number, 0, 512), stream.read(512))

    def test_disk_larger_than_an_mbr_can_describe(self):
        number = attach(self, self.folder / "large.vhdx", 3 * MIB)
        self.deploy(number, "--allow-internal")
        self.check_deployed(number, 3 * 2**40)

    def test_running_windows_is_refused(self):
        (number,) = [disk["number"] for disk in ps4nt.windows_disks()
                     if "running Windows" in (disk["blocked"] or "")]
        self.deploy(number, "--allow-internal", "--dry-run", fails="holds the running Windows")


if __name__ == "__main__":
    unittest.main()
