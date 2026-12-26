#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import types
import unittest


HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("run_umd_live", HERE / "run-umd-live.py")
RUNNER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(RUNNER)


class RunUmdLiveTest(unittest.TestCase):
    def test_remote_directory_is_limited_to_test_area(self):
        self.assertEqual(
            RUNNER.safe_remote_dir(r"C:\PS4-Tests\Probe-123"),
            r"C:\PS4-Tests\Probe-123")
        for path in (
                r"C:\Windows\System32\Probe",
                r"D:\PS4-Tests\Probe",
                r"C:\PS4-Tests\..\Windows",
                r"C:\PS4-Tests"):
            with self.subTest(path=path):
                with self.assertRaises(ValueError):
                    RUNNER.safe_remote_dir(path)

    def test_sftp_path(self):
        self.assertEqual(
            RUNNER.sftp_path(r"C:\PS4-Tests\Probe-123\ps4d3d11.dll"),
            "/C:/PS4-Tests/Probe-123/ps4d3d11.dll")

    def test_certutil_hash_parser(self):
        output = (
            "SHA256 hash of file:\r\n"
            f"{'a' * 64}\r\n"
            "CertUtil: -hashfile command completed successfully.\r\n")
        self.assertEqual(RUNNER.parse_certutil_sha(output), "a" * 64)
        with self.assertRaises(ValueError):
            RUNNER.parse_certutil_sha("no hash")

    def test_timeout_stops_only_exact_probe_pids(self):
        runner = object.__new__(RUNNER.UmdLiveRunner)
        commands = []
        def remote(command, **_kwargs):
            commands.append(command)
            if command == "tasklist":
                return (
                    "msaa-linkage.exe                 123           1\n"
                    "unrelated.exe                    456           1\n"
                    "msaa-linkage.exe                 789           1\n")
            return ""
        runner.remote_cmd = remote
        runner.stop_probe_processes("msaa-linkage.exe")
        self.assertEqual(
            commands,
            ["tasklist", "taskkill /PID 123 /F", "taskkill /PID 789 /F"])

    def test_remote_file_layout_and_evidence_hashes(self):
        args = types.SimpleNamespace(
            console="192.0.2.1",
            ssh_config=Path("/tmp/build-config"),
            umd=Path(__file__),
            probe=Path(__file__),
            dependency=[],
            remote_dir=r"C:\PS4-Tests\Probe",
            test_arg=[],
            environment=[],
            loaded_path=None,
            require_loaded_umd=False,
            evidence=None,
            timeout=1,
        )
        runner = RUNNER.UmdLiveRunner(args)
        self.assertEqual(runner.files[0][1].name, "ps4d3d11.dll")
        self.assertTrue(all(len(expected) == 64
                            for _local, _remote, expected in runner.files))


if __name__ == "__main__":
    unittest.main()
