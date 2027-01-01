#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check add-ssh.py with a folder in place of the disk."""

import importlib.util
from pathlib import Path
import tempfile
import unittest
from unittest import mock


HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("add_ssh", HERE / "add-ssh.py")
ADD = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ADD)


class AddSshTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.keys, self.disk = (Path(temporary.name) / name for name in ("keys", "disk"))

    def prepare(self):
        def run(command, **_options):
            if command[0] == "ssh-keygen":
                name = Path(command[-1])
                name.write_text(f"private {name.name}")
                Path(f"{name}.pub").write_text(f"ssh-ed25519 {name.name}\n")
            else:
                (self.keys / ADD.SERVER).write_text("server")

        with mock.patch.object(ADD.subprocess, "run", side_effect=run) as called:
            ADD.prepare(self.keys)
        return [call.args[0][0] for call in called.call_args_list]

    def test_keys_are_kept_for_the_next_disk(self):
        self.assertEqual(self.prepare(), ["ssh-keygen", "ssh-keygen", "go"])
        self.assertEqual(self.prepare(), ["go"])
        self.assertEqual((self.keys / "build-known_hosts").read_text(),
                         f"{ADD.ALIAS} ssh-ed25519 host_key\n")
        config = (self.keys / "build-config").read_text()
        self.assertIn(f"HostKeyAlias {ADD.ALIAS}", config)
        self.assertIn(f'IdentityFile "{self.keys.as_posix()}/client"', config)

    def test_install_uses_existing_folders_and_no_client_key(self):
        self.prepare()
        for path in ("WINDOWS/System32/ntoskrnl.exe", "WINDOWS/System32/config/SOFTWARE",
                     "WINDOWS/servicing/LiberNT.files", "fw/README.txt"):
            (self.disk / path).parent.mkdir(parents=True, exist_ok=True)
            (self.disk / path).touch()
        firmware = self.keys.parent / "firmware"
        firmware.mkdir()
        (firmware / "liverpool_me.bin").write_text("firmware")
        with mock.patch.object(ADD, "protect") as protect, \
                mock.patch.object(ADD, "add_startup") as startup:
            ADD.install(self.disk, self.keys, firmware)
        lan = self.disk / ADD.LAN
        protect.assert_called_once_with(lan)
        startup.assert_called_once_with(self.disk / "WINDOWS/System32/config/SOFTWARE")
        self.assertEqual({path.name: path.read_text() for path in lan.iterdir()}, {
            ADD.SERVER: "server", "host_key": "private host_key",
            "allowed_key.pub": "ssh-ed25519 client\n", "full-access": ""})
        self.assertTrue((self.disk / "fw/liverpool_me.bin").is_file())

    def test_windows_leaves_the_security_of_new_files_to_ntfs(self):
        # Windows has no os.setxattr.
        with mock.patch.object(ADD.PS4NT, "WINDOWS", True), \
                mock.patch.object(ADD.PS4NT.os, "setxattr", create=True) as setxattr:
            ADD.PS4NT.copy_in_place(HERE / "add-ssh.py", self.keys.parent / "new.bin")
        setxattr.assert_not_called()

    def test_other_disks_are_refused(self):
        self.disk.mkdir()
        with self.assertRaisesRegex(ADD.PS4NT.Error, "installed system"):
            ADD.install(self.disk, self.keys, None)

    def test_security_descriptor(self):
        # Checked with ntfssecaudit: owner Administrators, full access for them and SYSTEM only.
        self.assertEqual(ADD.private_security(False).hex(), (
            "010004901400000024000000000000003000000001020000000000052000000020020000"
            "010100000000000512000000020034000200000000001400ff011f00010100000000000512000000"
            "00001800ff011f0001020000000000052000000020020000"))


if __name__ == "__main__":
    unittest.main()
