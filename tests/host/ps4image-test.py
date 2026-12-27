#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the parts of ps4image.py and compare-images.py that need no LiberNT build."""

from __future__ import annotations

import importlib.util
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import diskimage  # noqa: E402
import ps4image  # noqa: E402
import regf  # noqa: E402


def load(path: Path):
    spec = importlib.util.spec_from_file_location(path.stem.replace("-", "_"), path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


compare = load(ROOT / "tests/tools/compare-images.py")
regf_test = load(ROOT / "tests/host/regf-test.py")


def bcd(application: int = 5, winpe: bool = True) -> bytes:
    hive = regf.Hive(regf_test.empty_hive(5))
    device = struct.pack("<16xI", application).ljust(88, b"\0")
    elements = {ps4image.BCD_LOADER: {"11000001": device, "12000030": b"\0\0",
                                      "21000001": device},
                ps4image.BCD_BOOTMGR: {"16000010": b"\0", "25000004": bytes([30] + [0] * 7)}}
    if winpe:
        elements[ps4image.BCD_LOADER]["26000022"] = b"\1"
    for path, values in elements.items():
        key = hive.root
        for name in path.split("\\"):
            child = hive.child(key, name)
            key = hive.add_key(key, name) if child is None else child
        for name, value in values.items():
            hive.set_values(hive.add_key(key, name), [("Element", regf.REG_BINARY, value)])
    return hive.save()


class BcdTest(unittest.TestCase):
    def test_changes(self) -> None:
        hive = regf.Hive(ps4image.patch_bcd(bcd(), debug=False))

        def element(folder: str, name: str) -> bytes:
            return hive.get_value(hive.key(f"{folder}\\{name}"), "Element")[1]

        device = element(ps4image.BCD_LOADER, "21000001")
        self.assertEqual(len(device), 88)
        self.assertEqual(struct.unpack_from("<Q", device, 32)[0], 133120 * 512)
        self.assertEqual(device[56:60], b"UTNL")
        self.assertEqual(element(ps4image.BCD_LOADER, "26000022"), b"\0")
        self.assertEqual(element(ps4image.BCD_BOOTMGR, "25000004"), bytes(8))
        self.assertEqual(element(ps4image.BCD_BOOTMGR, "16000010"), b"\0")

    def test_unexpected_loader_device(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "boot volume"):
            ps4image.patch_bcd(bcd(application=6), debug=False)

    @unittest.skipUnless(shutil.which("hivexsh"), "hivexsh is not installed")
    def test_same_as_the_script(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            source, target = Path(directory, "in"), Path(directory, "out")
            for winpe in (False, True):
                source.write_bytes(bcd(winpe=winpe))
                for debug in (False, True):
                    subprocess.run(["bash", str(ps4image.BUNDLE / "bcd-usbroot.sh"),
                                    *["--debug"] * debug, str(source), str(target)], check=True)
                    actual = ps4image.patch_bcd(source.read_bytes(), debug)
                    self.assertIsNone(
                        compare.compare_hives(actual, target.read_bytes(), hivex=False))


class FilesTest(unittest.TestCase):
    def test_overlay_keeps_the_wim_spelling(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory, "stage")
            (root / "Windows/system32/drivers").mkdir(parents=True)
            (root / "Windows/Temp").mkdir()
            (root / "Windows/system32/drivers/Pci.sys").write_bytes(b"old")
            tree = ps4image.VolumeTree(root)
            tree.add("Windows/System32/drivers/pci.sys", Path("/new/pci.sys"))
            tree.add("Windows/System32/a.dll", Path("/new/a.dll"))
            tree.add("FW/README.txt", Path("/new/README"))
            listing = Path(directory, "list")
            self.assertEqual(tree.write_list(listing), 5)
            self.assertEqual(listing.read_text(encoding="utf-8").splitlines(), [
                "FW/README.txt=/new/README",
                "Windows/system32/a.dll=/new/a.dll",
                "Windows/system32/drivers/Pci.sys=/new/pci.sys",
                f"Windows/Temp={root}"])

    def test_boot_files(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            listing = Path(directory, "bootcd.lst")
            names = ["boot.wim", "efi/boot/bootx64.efi", "efi/LiberNT/Boot/BCD",
                     "/efi/LiberNT/Boot/winload.efi"]
            listing.write_text("/empty\nother=/x\n" + "".join(f"{name}=/{index}\n" for index, name
                                                             in enumerate(names)))
            self.assertEqual(ps4image.boot_files(listing), {
                "boot.wim": Path("/0"), "efi/boot/bootx64.efi": Path("/1"),
                "efi/libernt/boot/bcd": Path("/2"), "efi/libernt/boot/winload.efi": Path("/3")})
            listing.write_text("boot.wim=/0\n")
            with self.assertRaisesRegex(RuntimeError, "winload"):
                ps4image.boot_files(listing)


class CompareTest(unittest.TestCase):
    def archive(self, bcd_data: bytes, loader: bytes = b"loader") -> bytes:
        with tempfile.TemporaryDirectory() as directory:
            files = {"EFI/LiberNT/Boot/BCD": Path(directory, "BCD"),
                     "EFI/LiberNT/Boot/winload.efi": Path(directory, "winload")}
            for path, data in zip(files.values(), (bcd_data, loader)):
                path.write_bytes(data)
            return diskimage.cpio_archive(files)

    def test_archives(self) -> None:
        original = self.archive(bcd())
        resaved = self.archive(regf.Hive(bcd()).save())
        self.assertNotEqual(original, resaved)
        self.assertIsNone(compare.compare_archives(original, resaved, False))
        for other, problem in ((self.archive(bcd(winpe=False)), "registry keys differ"),
                               (self.archive(bcd(), b"LOADER"), "other content"),
                               (original.replace(b"000081A4", b"000081ED"), "modes")):
            self.assertIn(problem, compare.compare_archives(original, other, False))


if __name__ == "__main__":
    unittest.main()
