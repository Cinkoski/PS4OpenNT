#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
import io
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch


SCRIPT = Path(__file__).with_name("install-usb.py")
SPEC = importlib.util.spec_from_file_location("install_usb", SCRIPT)
install_usb = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(install_usb)


def libernt_mbr():
    mbr = bytearray(install_usb.SECTOR_BYTES)
    mbr[446] = 0x80
    mbr[450] = 0x0C
    struct.pack_into("<II", mbr, 454, 2048, 131072)
    mbr[466] = 0x07
    struct.pack_into("<II", mbr, 470, install_usb.NTFS_START, 1)
    mbr[510:] = b"\x55\xaa"
    mbr[440:444] = install_usb.MBR_SIGNATURE
    return bytes(mbr)


def ntfs_boot_sector(total_sectors=1000):
    sector = bytearray(install_usb.SECTOR_BYTES)
    sector[3:11] = b"NTFS    "
    struct.pack_into("<H", sector, 11, install_usb.SECTOR_BYTES)
    sector[13] = 8
    struct.pack_into("<Q", sector, 40, total_sectors)
    return bytes(sector)


class InstallUsbTest(unittest.TestCase):
    def test_accepts_exact_libernt_layout(self):
        disk = Path("/dev/sdb")
        parts = [
            {"path": "/dev/sdb1", "fstype": "vfat", "label": "LIBERNTBOOT"},
            {"path": "/dev/sdb2", "fstype": "ntfs", "label": "LiberNT"},
        ]

        self.assertTrue(install_usb.is_libernt_layout(disk, parts))
        parts[1]["label"] = "Other"
        self.assertFalse(install_usb.is_libernt_layout(disk, parts))

    def test_rejects_non_libernt_mbr(self):
        self.assertEqual(
            install_usb.mbr_ntfs_size(libernt_mbr()),
            install_usb.SECTOR_BYTES,
        )
        invalid = bytearray(libernt_mbr())
        invalid[466] = 0x83
        with self.assertRaisesRegex(RuntimeError, "partition layout"):
            install_usb.mbr_ntfs_size(bytes(invalid))

    def test_validates_single_manifest_entry(self):
        expected = "a" * 64
        with tempfile.TemporaryDirectory() as temp:
            image = Path(temp) / "LiberNT-usb.img"
            image.write_bytes(libernt_mbr())
            Path(temp, "SHA256SUMS.txt").write_text(
                f"{expected}  {image.name}\n",
                encoding="ascii",
            )
            with image.open("r+b") as stream:
                stream.truncate(
                    install_usb.NTFS_START * install_usb.SECTOR_BYTES
                    + install_usb.SECTOR_BYTES
                )
                stream.seek(0)
                stream.write(libernt_mbr())
                stream.seek(0)
                with patch.object(install_usb, "sha256", return_value=expected):
                    size, checksum = install_usb.validate_image(stream, image)
            self.assertEqual(
                size,
                install_usb.NTFS_START * install_usb.SECTOR_BYTES
                + install_usb.SECTOR_BYTES,
            )
            self.assertEqual(checksum, expected)

    def test_rejects_duplicate_manifest_entries(self):
        with tempfile.TemporaryDirectory() as temp:
            image = Path(temp) / "LiberNT-usb.img"
            image.write_bytes(libernt_mbr())
            Path(temp, "SHA256SUMS.txt").write_text(
                f"{'a' * 64}  {image.name}\n"
                f"{'b' * 64}  {image.name}\n",
                encoding="ascii",
            )
            with image.open("r+b") as stream:
                stream.truncate(
                    install_usb.NTFS_START * install_usb.SECTOR_BYTES
                    + install_usb.SECTOR_BYTES
                )
                stream.seek(0)
                stream.write(libernt_mbr())
                stream.seek(0)
                with self.assertRaisesRegex(RuntimeError, "exactly one entry"):
                    install_usb.validate_image(stream, image)

    def test_zero_range_replaces_only_requested_area(self):
        stream = io.BytesIO(b"X" * 32)
        install_usb.zero_range(stream, 8, 12)
        self.assertEqual(stream.getvalue(), b"X" * 8 + b"\0" * 12 + b"X" * 12)

    def test_reads_ntfs_volume_size_from_boot_sector(self):
        self.assertEqual(
            install_usb.read_ntfs_size(io.BytesIO(ntfs_boot_sector(2048))),
            2048 * install_usb.SECTOR_BYTES,
        )
        with self.assertRaisesRegex(RuntimeError, "invalid boot sector"):
            install_usb.read_ntfs_size(io.BytesIO(b"\0" * install_usb.SECTOR_BYTES))

    def test_force_resizes_ntfs_scheduled_for_check(self):
        error = install_usb.GLib.Error("Volume is scheduled for check")
        with patch.object(install_usb, "udisks_call", side_effect=error), \
                patch.object(install_usb.os, "geteuid", return_value=0), \
                patch.object(install_usb.subprocess, "run") as run:
            install_usb.resize_ntfs(None, Path("/dev/sdb2"), None)
        run.assert_called_once_with(["ntfsresize", "--force", "/dev/sdb2"], check=True)

    def test_matching_state_identifies_resumable_install(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "state"
            old_serial = install_usb.DISK_SERIAL
            install_usb.DISK_SERIAL = "serial"
            try:
                with patch.object(install_usb, "invoking_user", return_value=(1000, 1000)), \
                        patch.object(install_usb.os, "chown"):
                    install_usb.save_install_state(path, "a" * 64, 123)
                parts = [
                    {"path": "/dev/sdb1", "fstype": "vfat", "label": "LIBERNTBOOT"},
                    {"path": "/dev/sdb2", "fstype": "ntfs", "label": "LiberNT"},
                ]
                self.assertTrue(
                    install_usb.has_matching_install_state(
                        path, "a" * 64, 123, Path("/dev/sdb"), parts
                    )
                )
            finally:
                install_usb.DISK_SERIAL = old_serial


if __name__ == "__main__":
    unittest.main()
