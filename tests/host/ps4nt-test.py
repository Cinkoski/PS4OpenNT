#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check tools/ps4nt.py with temporary folders and regular files, never real disks."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock
import zipfile


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools/ps4nt.py"
SPEC = importlib.util.spec_from_file_location("ps4nt", SCRIPT)
ps4nt = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ps4nt)

USB_DISK = {
    "name": "sdz", "path": "/dev/sdz", "type": "disk", "tran": "usb", "size": 32 * 10**9,
    "ro": False, "model": "Stick", "serial": "S1", "log-sec": 512, "maj:min": "8:240",
    "mountpoints": [None], "children": [
        {"path": "/dev/sdz1", "type": "part", "mountpoints": ["/media/user/USB"],
         "maj:min": "8:241", "fstype": "ntfs"},
    ],
}


def disk(**changes):
    return {**json.loads(json.dumps(USB_DISK)), **changes}


def mbr(ntfs_sectors):
    sector = bytearray(512)
    sector[440:444] = ps4nt.MBR_SIGNATURE
    sector[450] = 0x0C
    struct.pack_into("<II", sector, 454, ps4nt.FAT_START, ps4nt.FAT_SECTORS)
    sector[466] = 0x07
    struct.pack_into("<II", sector, 470, ps4nt.NTFS_START, ntfs_sectors)
    sector[510:] = b"\x55\xaa"
    return bytes(sector)


def dry_run(*args):
    return subprocess.run(
        [sys.executable, str(SCRIPT), *args, "--dry-run"], check=True, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT).stdout


class SelectionTest(unittest.TestCase):
    def test_package_brings_its_files_and_dependencies(self):
        selection = ps4nt.Selection(["ps4gpu"], exact=False)
        self.assertLessEqual({"ps4gpu", "ps4d3d9", "ps4mft", "dxgkrnl", "dxgmms2", "ps4icc"},
                             selection.ids)
        self.assertEqual(selection.architectures(), ["amd64", "i386"])
        exact = ps4nt.Selection(["ps4gpu"], exact=True)
        self.assertNotIn("dxgkrnl", exact.ids)

    def test_all_excludes_test_builds_and_static_libraries(self):
        selection = ps4nt.Selection(["all"], exact=False)
        self.assertEqual(selection.selected_packages, set(selection.packages))
        self.assertIn("ps4ctl", selection.ids)
        self.assertFalse(selection.ids & {"ps4pci-qemutest", "ps4kmt", "ps4softgpu"})

    def test_ps4_images_get_the_boot_drivers(self):
        boot = {"ps4pci", "usbxhci", "usbport", "usbhub", "usbstor", "storport"}
        self.assertLessEqual(boot, ps4nt.Selection(["ps4icc"], exact=False, boot=True).ids)
        self.assertEqual(ps4nt.Selection(["ps4icc"], exact=True, boot=True).ids, {"ps4icc"})

    def test_names_may_be_components_and_comma_separated(self):
        self.assertEqual(ps4nt.Selection(["ps4d3d11,ps4ctl"], exact=False).ordered(),
                         ["ps4ctl", "ps4d3d11"])
        with self.assertRaisesRegex(ps4nt.Error, "unknown drivers: nope"):
            ps4nt.Selection(["nope"], exact=False)


class CommandTest(unittest.TestCase):
    def test_dry_run_build_plans(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            common = ("--work-dir", str(root / "work"), "--sdk-root", str(root / "sdk"))
            one = dry_run("build-drivers", "storahci", *common)
            self.assertIn("--component storahci", one)
            self.assertNotIn("--arch i386", one)
            self.assertIn("prepare-libernt-sdk.py", one)
            iso = dry_run("build-system", "all", "--format", "iso", *common)
            self.assertIn("LiberNT-ps4.iso", iso)
            self.assertIn("A PS4 cannot boot an ISO", iso)
            self.assertNotIn("ps4-usb-persist", iso)
            img = dry_run("build-system", "ps4icc", *common)
            self.assertIn("ps4-usb-persist", img)
            self.assertIn("USBIMG_DRVDB=--native-drvdb", img)
            self.assertNotIn("USBIMG_DRVDB", dry_run("build-system", "ps4gpu", *common))
            self.assertEqual(list(root.iterdir()), [])

    def test_current_sdk_is_reused(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "sdk/amd64").mkdir(parents=True)
            (root / "sdk/amd64/manifest.json").write_text(
                json.dumps({"format": ps4nt.SDK_FORMAT, "revision": ps4nt.PIN, "arch": "amd64"}))
            arguments = ("build-drivers", "ps4icc", "--work-dir", str(root / "work"),
                         "--sdk-root", str(root / "sdk"))
            self.assertNotIn("prepare-libernt-sdk.py", dry_run(*arguments))
            (root / "sdk/amd64/manifest.json").write_text(
                json.dumps({"format": 1, "revision": ps4nt.PIN, "arch": "amd64"}))
            self.assertIn("prepare-libernt-sdk.py", dry_run(*arguments))

    def test_overlay_uses_the_names_libernt_uses(self):
        text = ps4nt.overlay_list([
            (Path("/p/pci.sys"), "Windows/System32/drivers/pci.sys"),
            (Path("/p/ps4d3d9.dll"), "Windows/SysWOW64/ps4d3d9.dll")])
        self.assertIn("reactos/system32/drivers/pci.sys=/p/pci.sys\n", text)
        self.assertIn("reactos/SysWOW64/ps4d3d9.dll=/p/ps4d3d9.dll\n", text)

    def test_boot_files_come_from_the_iso_list(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            listing = root / "bootcd.lst"
            entries = ["boot.wim", "efi/boot/bootx64.efi", "efi/LiberNT/Boot/BCD",
                       "efi/LiberNT/Boot/winload.efi"]
            listing.write_text("/empty\n" + "".join(f"{name}={listing}\n" for name in entries))
            ps4nt.collect_boot_files(listing, root / "iso")
            for name in entries:
                self.assertTrue((root / "iso" / name).is_file(), name)
            listing.write_text(f"boot.wim={listing}\n")
            with self.assertRaisesRegex(ps4nt.Error, "winload"):
                ps4nt.collect_boot_files(listing, root / "other")

    def test_sudo_builds_as_the_calling_user(self):
        user = types.SimpleNamespace(pw_uid=1234, pw_gid=1234, pw_name="dev", pw_dir="/home/dev")
        args = types.SimpleNamespace(work_dir=Path("w"), sdk_root=Path("s"), fresh=False,
                                     libernt_source="x")
        with mock.patch.object(ps4nt.os, "geteuid", return_value=0), \
                mock.patch.dict(ps4nt.os.environ, {"SUDO_UID": "1234"}), \
                mock.patch.object(ps4nt.pwd, "getpwuid", return_value=user), \
                mock.patch.object(ps4nt.os, "getgrouplist", return_value=[1234]), \
                mock.patch.object(ps4nt.subprocess, "run") as run:
            ps4nt.build_as_user(args, "build-drivers", "ps4icc", dry_run=False)
        self.assertEqual(run.call_args.kwargs["user"], 1234)
        self.assertEqual(run.call_args.kwargs["env"]["HOME"], "/home/dev")
        self.assertNotIn("SUDO_UID", run.call_args.kwargs["env"])


class DriverDeployTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.base = Path(directory.name)
        # The installed tree uses LiberNT's spelling, the package uses System32.
        self.root = self.base / "volume"
        self.drivers = self.root / "Windows/system32/drivers"
        self.drivers.mkdir(parents=True)
        (self.root / "Windows/servicing").mkdir()
        (self.root / "Windows/servicing/LiberNT.files").touch()
        (self.root / "Windows/system32/ntoskrnl.exe").touch()
        (self.drivers / "PCI.SYS").write_bytes(b"old pci, longer than the new one")
        self.files = []
        for name in ("pci.sys", "ps4icc.sys"):
            source = self.base / name
            source.write_bytes(b"new " + name.encode())
            self.files.append((source, "Windows/System32/drivers/" + name))

    def deploy(self, **options):
        with mock.patch.object(ps4nt, "same_filesystem", return_value=False), \
                contextlib.redirect_stdout(io.StringIO()) as output:
            result = ps4nt.deploy_files(self.root, self.files, self.base / "backups",
                                        options.get("dry_run", False), True)
        return result, output.getvalue()

    def test_deploy_keeps_the_file_and_restore_undoes_it(self):
        inode = (self.drivers / "PCI.SYS").stat().st_ino
        backup, _ = self.deploy()
        self.assertEqual((self.drivers / "PCI.SYS").read_bytes(), b"new pci.sys")
        self.assertEqual((self.drivers / "PCI.SYS").stat().st_ino, inode)
        self.assertFalse((self.root / "Windows/System32").exists())
        self.assertEqual(self.deploy()[0], None)
        with contextlib.redirect_stdout(io.StringIO()):
            ps4nt.restore_files(self.root, backup, force=False)
        self.assertEqual((self.drivers / "PCI.SYS").read_bytes(),
                         b"old pci, longer than the new one")
        self.assertFalse((self.drivers / "ps4icc.sys").exists())

    def test_dry_run_changes_nothing(self):
        backup, output = self.deploy(dry_run=True)
        self.assertIsNone(backup)
        self.assertIn("replace Windows/system32/drivers/PCI.SYS", output)
        self.assertIn("create  Windows/system32/drivers/ps4icc.sys", output)
        self.assertFalse((self.drivers / "ps4icc.sys").exists())
        self.assertFalse((self.base / "backups").exists())

    def test_backup_must_leave_the_target_volume(self):
        with contextlib.redirect_stdout(io.StringIO()), \
                self.assertRaisesRegex(ps4nt.Error, "backup-dir"):
            ps4nt.deploy_files(self.root, self.files, self.base / "backups", False, True)

    def test_failed_copy_restores_the_previous_files(self):
        original = ps4nt.copy_in_place
        failed = []

        def copy(source, destination):
            if destination.name == "ps4icc.sys" and not failed:
                failed.append(True)
                raise OSError("disk full")
            original(source, destination)

        with mock.patch.object(ps4nt, "copy_in_place", copy), \
                contextlib.redirect_stderr(io.StringIO()), \
                self.assertRaisesRegex(OSError, "disk full"):
            self.deploy()
        self.assertEqual((self.drivers / "PCI.SYS").read_bytes(),
                         b"old pci, longer than the new one")

    def test_restore_refuses_files_changed_later(self):
        backup, _ = self.deploy()
        (self.drivers / "PCI.SYS").write_bytes(b"something newer")
        with self.assertRaisesRegex(ps4nt.Error, "changed after"):
            ps4nt.restore_files(self.root, backup, force=False)

    def test_target_checks(self):
        ps4nt.check_libernt(self.root, False)
        (self.root / "Windows/servicing/LiberNT.files").unlink()
        with self.assertRaisesRegex(ps4nt.Error, "Windows installation"):
            ps4nt.check_libernt(self.root, False)
        ps4nt.check_libernt(self.root, True)
        (self.root / "windows").mkdir()
        with self.assertRaisesRegex(ps4nt.Error, "several entries"):
            ps4nt.find(self.root, "Windows/system32")
        with self.assertRaisesRegex(ps4nt.Error, "running system"):
            with ps4nt.volume(Path("/"), write=False, allow_internal=False):
                pass


class DiskTest(unittest.TestCase):
    def test_refuses_unsafe_disks(self):
        ps4nt.check_disk(disk(), False)
        with self.assertRaisesRegex(ps4nt.Error, "not a USB disk"):
            ps4nt.check_disk(disk(tran="sata"), False)
        ps4nt.check_disk(disk(tran="sata"), True)
        for point in ("/", "/boot/efi", "/home", "[SWAP]", "/mediaserver"):
            busy = disk()
            busy["children"][0]["mountpoints"] = [point]
            with self.assertRaisesRegex(ps4nt.Error, "in use by this system"):
                ps4nt.check_disk(busy, True)
        mapped = disk()
        mapped["children"][0]["children"] = [
            {"path": "/dev/dm-0", "type": "crypt", "mountpoints": [None]}]
        with self.assertRaisesRegex(ps4nt.Error, "encrypted"):
            ps4nt.check_disk(mapped, True)

    def test_confirmation_needs_a_terminal_or_yes(self):
        ps4nt.confirm("erase?", "/dev/sdz", True)
        with mock.patch.object(ps4nt.sys, "stdin", io.StringIO("/dev/sdz\n")):
            with self.assertRaisesRegex(ps4nt.Error, "--yes"):
                ps4nt.confirm("erase?", "/dev/sdz", False)
        terminal = mock.Mock(isatty=lambda: True)
        with mock.patch.object(ps4nt.sys, "stdin", terminal), \
                mock.patch("builtins.input", return_value="yes"):
            with self.assertRaisesRegex(ps4nt.Error, "cancelled"):
                ps4nt.confirm("erase?", "/dev/sdz", False)

    def test_image_and_disk_identity(self):
        with tempfile.TemporaryDirectory() as directory:
            image = Path(directory) / "image"
            with image.open("wb") as stream:
                stream.write(mbr(2048))
                stream.truncate((ps4nt.NTFS_START + 2048) * 512)
            args = types.SimpleNamespace(allow_internal=False, dry_run=True)
            target = Path("/dev/sdz")
            with mock.patch.object(ps4nt, "device_path", return_value=target), \
                    mock.patch.object(ps4nt, "write_image") as write, \
                    contextlib.redirect_stdout(io.StringIO()) as output:
                with mock.patch.object(ps4nt, "lsblk", return_value=[disk()]):
                    ps4nt.deploy_image(image, target, disk(), args)
                self.assertIn("would erase /dev/sdz", output.getvalue())
                with mock.patch.object(ps4nt, "lsblk", return_value=[disk(serial="S2")]), \
                        self.assertRaisesRegex(ps4nt.Error, "different disk"):
                    ps4nt.deploy_image(image, target, disk(), args)
                with mock.patch.object(ps4nt, "lsblk", return_value=[disk(type="part")]), \
                        self.assertRaisesRegex(ps4nt.Error, "not a whole disk"):
                    ps4nt.identify(target, False)
                write.assert_not_called()
            with self.assertRaisesRegex(ps4nt.Error, "not the ISO"):
                ps4nt.image_layout(bytes(512), 512)
            with self.assertRaisesRegex(ps4nt.Error, "truncated"):
                ps4nt.image_layout(mbr(4096), image.stat().st_size)

    def test_deploy_system_refuses_another_serial(self):
        args = ps4nt.parse_args(["deploy-system", "--disk", "/dev/sdz", "--image", "x",
                                 "--serial", "S2", "--dry-run"])
        with mock.patch.object(ps4nt, "identify", return_value=(Path("/dev/sdz"), disk())), \
                mock.patch.object(ps4nt, "deploy_image") as write, \
                self.assertRaisesRegex(ps4nt.Error, "not S2"):
            args.run(args, ps4nt.Runner(True))
        write.assert_not_called()

    def test_zip_must_hold_one_intact_image(self):
        size = (ps4nt.NTFS_START + 2048) * 512
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            archive = root / "LiberNT-ps4.ZIP"

            def pack(*names, content=mbr(2048) + bytes(size - 512)):
                with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=1) as out:
                    out.writestr("readme.txt", "x")
                    for name in names:
                        out.writestr(name, content)

            pack("../../LiberNT-ps4.img")
            self.assertEqual(ps4nt.image_size(archive), size)
            with contextlib.redirect_stdout(io.StringIO()):
                with ps4nt.unpacked_image(archive, True) as image:
                    self.assertEqual((image, list(root.iterdir())), (archive, [archive]))
                with ps4nt.unpacked_image(archive, False) as image:
                    self.assertEqual(image.parent.parent, root)
                    self.assertEqual(ps4nt.image_size(image), size)
                self.assertEqual(list(root.iterdir()), [archive])
                with mock.patch.object(ps4nt.shutil, "disk_usage",
                                       return_value=types.SimpleNamespace(free=size)), \
                        self.assertRaisesRegex(ps4nt.Error, "GB free"):
                    with ps4nt.unpacked_image(archive, False):
                        pass
                # Damage the stored CRC in the central directory.
                data = archive.read_bytes()
                entry = data.rindex(b"PK\1\2") + 16
                archive.write_bytes(data[:entry] + b"\0\0\0\0" + data[entry + 4:])
                for check_only in (True, False):
                    with self.assertRaisesRegex(ps4nt.Error, "damaged"):
                        with ps4nt.unpacked_image(archive, check_only):
                            self.fail("a damaged image was accepted")
                self.assertEqual(list(root.iterdir()), [archive])
            for names in ((), ("a.img", "b.img")):
                pack(*names, content=b"")
                with self.assertRaisesRegex(ps4nt.Error, "exactly one"):
                    ps4nt.image_size(archive)
            pack("LiberNT.img", content=bytes(1024))
            with self.assertRaisesRegex(ps4nt.Error, "no MBR"):
                ps4nt.image_size(archive)
            with zipfile.ZipFile(archive, "w", zipfile.ZIP_LZMA) as out:
                out.writestr("LiberNT.img", mbr(2048))
            data = bytearray(archive.read_bytes())
            # The LZMA filter properties follow the local header, the name and 4 bytes.
            data[30 + len("LiberNT.img") + 4] = 0xFF
            archive.write_bytes(data)
            with self.assertRaisesRegex(ps4nt.Error, "damaged"):
                ps4nt.image_size(archive)
            archive.write_bytes(b"not a ZIP")
            with self.assertRaisesRegex(ps4nt.Error, "damaged"):
                ps4nt.image_size(archive)

    def test_write_grows_the_partition_and_keeps_the_signature(self):
        with tempfile.TemporaryDirectory() as directory:
            image, target = Path(directory) / "image", Path(directory) / "disk"
            size = (ps4nt.NTFS_START + 2048) * 512
            with image.open("wb") as stream:
                stream.write(mbr(2048))
                stream.truncate(size)
                stream.seek(ps4nt.NTFS_START * 512)
                stream.write(b"NTFS data")
            total = size + 32 * 1024 * 1024 + 512
            with target.open("wb") as stream:
                stream.write(b"\xff" * 4096)
                stream.truncate(total)
                stream.seek(total - 512)
                stream.write(b"EFI PART")
            with contextlib.redirect_stdout(io.StringIO()):
                ps4nt.write_image(image, target, total, True)
            with target.open("rb") as stream:
                sector = stream.read(512)
                self.assertEqual(stream.read(512), bytes(512))
                stream.seek(ps4nt.NTFS_START * 512)
                self.assertEqual(stream.read(9), b"NTFS data")
                stream.seek(total - 512)
                self.assertEqual(stream.read(8), bytes(8))
            self.assertEqual(sector[440:444], ps4nt.MBR_SIGNATURE)
            grown = struct.unpack_from("<I", sector, 474)[0]
            self.assertEqual(grown, 2048 + 32 * 2048)
            huge = struct.unpack_from("<I", ps4nt.expanded_mbr(mbr(1), 8 * 10**12), 474)[0]
            self.assertLess(ps4nt.NTFS_START + huge, 2**32)


# WindowsTest replaces this for its fake disks.
REAL_VOLUME_EXTENTS = ps4nt.volume_extents


class WindowsTest(unittest.TestCase):
    """The decisions made on Windows; ps4nt-windows-test.py covers the actual writing."""

    def setUp(self):
        base = {"UniqueId": "U", "LogicalSectorSize": 512, "Signature": None, "IsBoot": False,
                "IsSystem": False, "IsOffline": False, "IsReadOnly": False}
        self.system = {**base, "Number": 0, "FriendlyName": "SSD", "SerialNumber": "A",
                       "Size": 10**12, "Bus": "NVMe", "IsBoot": True, "IsSystem": True}
        self.stick = {**base, "Number": 2, "FriendlyName": "Stick", "SerialNumber": " S1 ",
                      "Size": 32 * 10**9, "Bus": "USB", "Signature": 1}
        self.volumes = {"C": [(0, 2**20, 2**30)], "E": [(2, 2**20, 2**30)]}
        self.pagefiles = ["C:\\pagefile.sys"]
        for name, value in (("WINDOWS", True), ("windows_query", self.query),
                            ("volume_extents", lambda path: self.volumes[path[11]])):
            patch = mock.patch.object(ps4nt, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def query(self):
        return {"disks": [self.system, self.stick], "pagefiles": self.pagefiles, "volumes": [
            {"DeviceID": f"\\\\?\\Volume{{{letter}}}\\", "Name": f"{letter}:\\", "Label": None,
             "FileSystem": "NTFS"} for letter in self.volumes]}

    def test_accepts_a_usb_disk_by_number_or_path(self):
        for value in ("2", r"\\.\PhysicalDrive2", r"\\.\physicaldrive2" + "\\"):
            device, found = ps4nt.identify(Path(value), False)
            self.assertEqual(device, r"\\.\PhysicalDrive2")
            self.assertEqual((found["serial"], found["tran"]), ("S1", "usb"))
            self.assertEqual(ps4nt.mounts(found), ["E:\\"])
        for value, message in (("3", "no such disk"), ("E:", "not a disk"), ("/dev/sdb", "not a")):
            with self.assertRaisesRegex(ps4nt.Error, message):
                ps4nt.identify(Path(value), False)

    def refused(self, message, number="2"):
        with self.assertRaisesRegex(ps4nt.Error, message):
            ps4nt.identify(Path(number), True)

    def test_refuses_unsafe_disks(self):
        self.refused("running Windows", "0")
        self.pagefiles.append("e:\\pagefile.sys")
        self.refused("holds e:")
        self.pagefiles.pop()
        self.volumes["E"].append((3, 0, 2**30))
        self.refused("spans several disks")
        self.volumes["E"].pop()
        for key, value, message in (("IsOffline", True, "offline"),
                                    ("IsReadOnly", True, "read-only"),
                                    ("LogicalSectorSize", 4096, "512-byte")):
            with mock.patch.dict(self.stick, {key: value}):
                self.refused(message)
        with mock.patch.dict(self.system, {"Signature": 0x4C4E5455}):
            self.refused("PhysicalDrive0 is another LiberNT disk")
        self.stick["Signature"] = 0x4C4E5455
        ps4nt.identify(Path("2"), False)
        self.stick["Bus"] = "SATA"
        with self.assertRaisesRegex(ps4nt.Error, "not a USB disk"):
            ps4nt.identify(Path("2"), False)

    def test_disk_swapped_at_the_prompt_is_not_written(self):
        args = types.SimpleNamespace(allow_internal=False, dry_run=False, yes=False,
                                     no_expand=False)
        _, identity = ps4nt.identify(Path("2"), False)

        def swap(*_):
            self.stick["SerialNumber"] = "S2"

        with mock.patch.object(ps4nt, "check_image"), \
                mock.patch.object(ps4nt, "confirm", swap), \
                mock.patch.object(ps4nt, "write_windows_disk") as write, \
                contextlib.redirect_stdout(io.StringIO()), \
                self.assertRaisesRegex(ps4nt.Error, "different disk"):
            ps4nt.deploy_image(Path("image"), Path("2"), identity, args)
        write.assert_not_called()

    def test_only_a_volume_without_a_disk_is_skipped(self):
        def failing(winerror):
            error = OSError("query failed")
            error.winerror = winerror
            return mock.patch.object(ps4nt, "windows_ioctl", side_effect=error)

        with mock.patch.object(ps4nt, "windows_handle", return_value=contextlib.nullcontext()):
            for winerror in (1, 21, 1112):
                with failing(winerror):
                    self.assertEqual(REAL_VOLUME_EXTENTS("volume"), [])
            for winerror in (5, 234, 1117):
                with failing(winerror), self.assertRaisesRegex(ps4nt.Error, "which disk"):
                    REAL_VOLUME_EXTENTS("volume")

    def test_other_commands_need_linux(self):
        for command in (["build-drivers", "all"], ["deploy-system", "all", "--disk", "2"]):
            with self.assertRaisesRegex(ps4nt.Error, "use Linux"):
                ps4nt.main(command)


if __name__ == "__main__":
    unittest.main()
