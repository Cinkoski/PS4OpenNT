# SPDX-License-Identifier: GPL-3.0-or-later
from contextlib import ExitStack
import hashlib
import importlib.util
import json
import os
from pathlib import Path
from runpy import run_path
import shutil
import struct
import tempfile
import unittest
from unittest.mock import patch


spec = importlib.util.spec_from_file_location("deploy_system", Path(__file__).with_name("deploy-system.py"))
deploy = importlib.util.module_from_spec(spec)
spec.loader.exec_module(deploy)
KERNEL = "Windows/system32/ntoskrnl.exe"
NTDLL = "Windows/system32/ntdll.dll"
COMCTL = ("Windows/winsxs/amd64_microsoft.windows.common-controls_6595b64144ccf1df_"
          "6.0.2600.2982_none_deadbeef/comctl32.dll")


def write(root, name, data):
    path = root / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return path


def pe(rdata):
    image = bytearray(512)
    image[:2] = b"MZ"
    struct.pack_into("<I", image, 60, 64)
    struct.pack_into("<4sHH12xH", image, 64, b"PE\0\0", 0x8664, 1, 240)
    struct.pack_into("<H", image, 88, 0x20b)
    struct.pack_into("<I", image, 88 + 108, 16)
    struct.pack_into("<8s4I", image, 88 + 240, b".rdata\0\0", len(rdata), 4096, len(rdata), 512)
    return bytes(image) + rdata


class VolumeIdentityTest(unittest.TestCase):
    def test_accepts_direct_kernel_ntfs3_mount(self):
        root = Path("/run/media/user/LiberNT")
        findmnt = json.dumps({
            "filesystems": [{
                "target": str(root),
                "source": "/dev/sdb2",
                "fstype": "ntfs3",
                "options": "rw,nosuid,nodev",
            }]
        })
        with patch.object(
                deploy.subprocess, "check_output",
                side_effect=(findmnt, "0123456789ABCDEF ntfs sdb part\n")):
            self.assertEqual(
                deploy.volume_identity(root, "ssd"),
                ("0123456789ABCDEF", "sdb"))


class DeploymentTest(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.local = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        self.disk = Path(stack.enter_context(tempfile.TemporaryDirectory(dir="/dev/shm")))
        self.bundle, self.recovery = self.local / "bundle", self.local / "recovery"
        self.roots = {key: self.disk / key for key in ("ssd", "fat")}
        volumes = {"ssd": "1234567890ABCDEF", "fat": "1234-ABCD", "serial": "fixture"}
        stack.enter_context(patch.object(deploy, "volume_identity", side_effect=lambda root, vol:
                          (volumes[vol], "test-disk")))
        stack.enter_context(patch.object(deploy.subprocess, "check_output", return_value="fixture\n"))
        stack.enter_context(patch.object(deploy, "ATTR", "user.test_attrib"))
        stack.enter_context(patch.object(deploy, "ntfs_metadata", side_effect=lambda path:
                          {deploy.ATTR: os.getxattr(path, deploy.ATTR).hex(), deploy.ACL: "aabb"}))
        ntdll, comctl = pe(b"ntdll"), pe(b"comctl")
        identity = run_path(str(deploy.CATALOG))["catalog_identity"]
        table = b"".join(deploy.RECORD.pack(*record)
                         for record in sorted({identity(NTDLL, ntdll), identity(COMCTL, comctl)}))
        self.manifest = {"version": 1, "volumes": volumes, "files": [],
                         "catalog_table": deploy.sha(write(self.bundle, "catalog-table.bin", table)),
                         "catalog_audit": deploy.sha(write(self.bundle, "catalog-audit.txt", b"test audit"))}
        for volume, name, before, after, catalog in (
            ("ssd", KERNEL, b"old kernel much longer than previous variant", pe(table), False),
            ("ssd", NTDLL, b"previous ntdll", ntdll, True),
            ("ssd", COMCTL, comctl, comctl, True),
            ("fat", "bootargs.txt", b"old args", b"x", False),
        ):
            live = write(self.roots[volume], name, before)
            if volume == "ssd":
                os.setxattr(live, deploy.ATTR, b"\x20\0\0\0")
            if before != after:
                write(self.bundle, Path("payload") / volume / name, after)
            self.manifest["files"].append({"volume": volume, "path": name,
                                           "before": hashlib.sha256(before).hexdigest(),
                                           "after": hashlib.sha256(after).hexdigest(),
                                           "catalog": catalog, "origin": "fixture"})

    def deployment(self, manifest=None):
        raw = json.dumps(self.manifest if manifest is None else manifest).encode()
        release = deploy.Deployment(self.roots, self.recovery, hashlib.sha256(raw).hexdigest())
        release.set_manifest(raw)
        return release

    def test_activate_and_offline_rollback_without_build_or_stages(self):
        release = self.deployment()
        before = (self.roots["ssd"] / KERNEL).stat().st_ino
        release.stage(self.bundle)
        shutil.rmtree(self.bundle)
        release = self.deployment()
        release.load_recovery(staged=True)
        release.activate()
        release.check_files("after")
        self.assertEqual((self.roots["fat"] / "bootargs.txt").read_bytes(), b"x")
        for stage in release.stages.values():
            shutil.rmtree(stage)
        release = self.deployment()
        release.load_recovery(staged=False)
        release.rollback()
        self.assertEqual((self.roots["fat"] / "bootargs.txt").read_bytes(), b"old args")
        self.assertEqual((self.roots["ssd"] / KERNEL).stat().st_ino, before)

    def test_refuses_stale_baseline_and_bad_win_sxs_bytes(self):
        release = self.deployment()
        file = write(self.roots["ssd"], COMCTL, pe(b"unlisted WinSxS"))
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            release.stage(self.bundle)
        self.manifest["files"][2]["before"] = self.manifest["files"][2]["after"] = deploy.sha(file)
        with self.assertRaisesRegex(ValueError, "absent from the kernel catalog"):
            self.deployment().stage(self.bundle)
        self.assertFalse(self.recovery.exists())

    def test_refuses_changed_hardlink_and_unsafe_paths(self):
        os.link(self.roots["ssd"] / KERNEL, self.roots["ssd"] / "aliased-kernel")
        with self.assertRaisesRegex(ValueError, "hard-linked"):
            self.deployment().stage(self.bundle)
        for path in ("Windows/system32/config/SYSTEM", "Windows/../boot", "Windows/con .dll",
                     "Windows/System32/other.dll"):
            with self.subTest(path=path):
                self.manifest["files"][1]["path"], saved = path, self.manifest["files"][1]["path"]
                with self.assertRaises(ValueError):
                    self.deployment()
                self.manifest["files"][1]["path"] = saved

    def test_activation_refuses_bad_stage_and_interrupted_write_rolls_back(self):
        release = self.deployment()
        release.stage(self.bundle)
        write(release.stages["fat"], "after/bootargs.txt", b"corrupt")
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            release.load_recovery(staged=True)
        release.check_files("before")
        write(self.roots["ssd"], KERNEL, b"torn kernel")
        release.load_recovery(staged=False)
        with self.assertRaisesRegex(ValueError, "Unexpected mixed SHA-256"):
            release.rollback()
        write(self.recovery, "inflight", b"0")
        release.rollback()
        self.assertFalse((self.recovery / "inflight").exists())

    def test_offline_rollback_refuses_corrupt_backup_before_touching_either_volume(self):
        release = self.deployment()
        release.stage(self.bundle)
        release.activate()
        write(self.recovery, Path("before/ssd") / NTDLL, b"corrupt")
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            release.load_recovery(staged=False)
        release.check_files("after")

    def test_refuses_unapproved_manifest_and_wrong_disk(self):
        release = self.deployment()
        with self.assertRaisesRegex(ValueError, "separately approved digest"):
            release.set_manifest(release.raw + b"\n")
        with patch.object(deploy.subprocess, "check_output", return_value="clone\n"):
            with self.assertRaisesRegex(ValueError, "Physical disk serial"):
                self.deployment()
        self.assertFalse(self.recovery.exists())


if __name__ == "__main__":
    unittest.main()
