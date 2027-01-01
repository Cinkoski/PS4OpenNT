#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import tempfile
import types
import unittest


HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location(
    "deploy_live_system", HERE / "deploy-live-system.py")
DEPLOY = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(DEPLOY)


class LiveDeploymentTest(unittest.TestCase):
    def deployment(self, recovery):
        args = types.SimpleNamespace(
            recovery=recovery,
            approve="a" * 64,
            ssh_config=Path("/tmp/build-config"),
            console="192.0.2.1",
            helper=Path("/tmp/ps4liveupdate.exe"),
        )
        return DEPLOY.LiveDeployment(args)

    def test_windows_and_sftp_paths(self):
        with tempfile.TemporaryDirectory() as directory:
            deployment = self.deployment(Path(directory) / "recovery")
            ssd = {"volume": "ssd", "path": "Windows/System32/drivers/ps4gpu.sys"}
            fat = {"volume": "fat", "path": "bootargs.txt"}
            self.assertEqual(
                deployment.drive(ssd, None),
                r"C:\Windows\System32\drivers\ps4gpu.sys")
            self.assertEqual(
                deployment.sftp_path(deployment.drive(fat, None)),
                "/D:/bootargs.txt")
            self.assertIn(
                r"\after\Windows\System32\drivers\ps4gpu.sys",
                deployment.remote_stage_path(ssd))
            deployment.path_overrides[
                "windows/system32/drivers/ps4gpu.sys"
            ] = r"C:\Windows\system32\drivers\GpuVaRootWalkerV14-20261211\ps4gpu.sys"
            self.assertEqual(
                deployment.drive(ssd, None),
                r"C:\Windows\system32\drivers\GpuVaRootWalkerV14-20261211\ps4gpu.sys")
            self.assertEqual(
                DEPLOY.normalize_service_image_path(
                    r"system32\drivers\dxgkrnl.sys"),
                r"C:\Windows\system32\drivers\dxgkrnl.sys")
            self.assertEqual(
                DEPLOY.normalize_service_image_path(
                    r"\SystemRoot\system32\drivers\dxgmms2.sys"),
                r"C:\Windows\system32\drivers\dxgmms2.sys")
            self.assertEqual(
                DEPLOY.normalize_service_image_path(
                    r"\??\C:\Windows\system32\drivers\ps4gpu.sys"),
                r"C:\Windows\system32\drivers\ps4gpu.sys")
            self.assertEqual(
                DEPLOY.normalize_service_image_path(
                    r"%SystemRoot%\system32\drivers\dxgkrnl.sys"),
                r"C:\Windows\system32\drivers\dxgkrnl.sys")

    def test_remote_hashes_require_complete_exact_report(self):
        manifest = {"files": [
            {"volume": "ssd", "path": "one", "before": "1" * 64, "after": "2" * 64},
            {"volume": "ssd", "path": "two", "before": "3" * 64, "after": "4" * 64},
        ]}
        with tempfile.TemporaryDirectory() as directory:
            deployment = self.deployment(Path(directory) / "recovery")
            deployment.remote_cmd = lambda *_args, **_kwargs: (
                f"@@0\r\n{'1' * 64}\r\n@@1\r\n")
            with self.assertRaisesRegex(ValueError, "Incomplete remote hash report"):
                deployment.remote_hashes(manifest, "before")
            deployment.remote_cmd = lambda *_args, **_kwargs: (
                f"@@0\r\n{'1' * 64}\r\n@@1\r\n{'3' * 64}\r\n")
            self.assertEqual(len(deployment.remote_hashes(manifest, "before")), 2)

    def test_live_volume_identity_is_checked(self):
        manifest = {"volumes": {
            "ssd": "1C83702A3ABB7DFF",
            "fat": "C0DD-48C7",
        }}
        with tempfile.TemporaryDirectory() as directory:
            deployment = self.deployment(Path(directory) / "recovery")
            replies = {
                "vol C:": "Volume Serial Number is 1C83-702A-3ABB-7DFF\n",
                "vol D:": "Volume Serial Number is C0DD-48C7\n",
            }
            deployment.remote_cmd = lambda command, **_kwargs: replies[command]
            deployment.check_volumes(manifest)
            replies["vol D:"] = "Volume Serial Number is DEAD-BEEF\n"
            with self.assertRaisesRegex(ValueError, "Wrong live fat"):
                deployment.check_volumes(manifest)

    def test_activate_allows_missing_boot_log(self):
        manifest = {"files": [
            {"volume": "ssd", "path": "Windows/system32/test.sys",
             "before": "1" * 64, "after": "2" * 64},
        ]}
        with tempfile.TemporaryDirectory() as directory:
            recovery = Path(directory) / "recovery"
            recovery.mkdir()
            deployment = self.deployment(recovery)
            deployment.check_recovery = lambda: manifest
            deployment.remote_hashes = lambda *_args, **_kwargs: {}

            def remote_cmd(command, **_kwargs):
                if command == "boot-log":
                    raise ValueError("missing lastboot.log")
                if command == "gpu-log":
                    return "GPU_OK\n"
                if "ps4liveupdate.exe queue" in command:
                    return "QUEUE_READY entries=1\n"
                raise AssertionError(command)

            deployment.remote_cmd = remote_cmd
            deployment.activate()
            self.assertIn("boot-log unavailable", (
                recovery / "boot-before.log").read_text())

    def test_activate_reboots_once_and_restores_shadow_service(self):
        manifest = {"files": [
            {"volume": "ssd", "path": "Windows/System32/drivers/ps4gpu.sys",
             "before": "1" * 64, "after": "2" * 64},
        ]}
        with tempfile.TemporaryDirectory() as directory:
            recovery = Path(directory) / "recovery"
            recovery.mkdir()
            deployment = self.deployment(recovery)
            deployment.check_recovery = lambda: manifest
            deployment.remote_hashes = lambda *_args, **_kwargs: {}
            deployment.service_registry = {
                "ps4gpu": {
                    "type": "REG_EXPAND_SZ",
                    "value": r"\SystemRoot\system32\drivers\ps4gpu.sys",
                    "normalized": r"C:\Windows\system32\drivers\ps4gpu.sys",
                },
            }
            warmboot_calls = []
            deployment.warmboot = lambda: warmboot_calls.append(True)
            commands = []

            def remote_cmd(command, **_kwargs):
                commands.append(command)
                if command == "boot-log":
                    raise ValueError("missing lastboot.log")
                if command == "gpu-log":
                    return "GPU_OK\n"
                if "ps4liveupdate.exe queue" in command:
                    return "QUEUE_READY entries=1\n"
                if command.startswith("reg add"):
                    return "The operation completed successfully.\n"
                raise AssertionError(command)

            deployment.remote_cmd = remote_cmd
            deployment.activate(reboot=True)
            self.assertEqual(warmboot_calls, [True])
            self.assertTrue(any(
                command.startswith("reg add")
                and r'/d "\??\C:\PS4-Tests\LiberNTLiveDeploy-' in command
                for command in commands))
            self.assertTrue(any(
                r"\SystemRoot\system32\drivers\ps4gpu.sys" in command
                for command in commands))
            self.assertEqual(deployment.shadowed_services, [])

    def test_activate_reboot_blocks_boot_critical_files(self):
        manifest = {"files": [
            {"volume": "ssd", "path": "Windows/System32/ntoskrnl.exe",
             "before": "1" * 64, "after": "2" * 64},
        ]}
        with tempfile.TemporaryDirectory() as directory:
            recovery = Path(directory) / "recovery"
            recovery.mkdir()
            deployment = self.deployment(recovery)
            deployment.check_recovery = lambda: manifest
            with self.assertRaisesRegex(
                    ValueError, "boot-critical|offline deployment"):
                deployment.activate(reboot=True)

    def test_activate_reboot_blocks_boot_start_drivers(self):
        with tempfile.TemporaryDirectory() as directory:
            recovery = Path(directory) / "recovery"
            recovery.mkdir()
            deployment = self.deployment(recovery)
            for name in ("pci.sys", "storport.sys", "usbstor.sys"):
                deployment.check_recovery = lambda: {"files": [
                    {"volume": "ssd", "path": "Windows/System32/drivers/" + name,
                     "before": "1" * 64, "after": "2" * 64},
                ]}
                with self.assertRaisesRegex(ValueError, name):
                    deployment.activate(reboot=True)

    def test_rollback_reboots_once_and_restores_shadow_service(self):
        manifest = {"files": [
            {"volume": "ssd", "path": "Windows/System32/drivers/ps4gpu.sys",
             "before": "1" * 64, "after": "2" * 64},
        ]}
        with tempfile.TemporaryDirectory() as directory:
            recovery = Path(directory) / "recovery"
            recovery.mkdir()
            deployment = self.deployment(recovery)
            deployment.check_recovery = lambda: manifest
            deployment.remote_hashes = lambda *_args, **_kwargs: {}
            deployment.sftp_batch = lambda *_args, **_kwargs: ""
            deployment.service_registry = {
                "ps4gpu": {
                    "type": "REG_EXPAND_SZ",
                    "value": r"\SystemRoot\system32\drivers\ps4gpu.sys",
                    "normalized": r"C:\Windows\system32\drivers\ps4gpu.sys",
                },
            }
            warmboot_calls = []
            deployment.warmboot = lambda: warmboot_calls.append(True)
            commands = []

            def remote_cmd(command, **_kwargs):
                commands.append(command)
                if "ps4liveupdate.exe queue" in command:
                    return "QUEUE_READY entries=1\n"
                if command.startswith("reg add"):
                    return "The operation completed successfully.\n"
                if "mkdir " in command:
                    return ""
                raise AssertionError(command)

            deployment.remote_cmd = remote_cmd
            deployment.rollback(reboot=True)
            self.assertEqual(warmboot_calls, [True])
            self.assertTrue(any(
                r"LiberNTLiveDeploy-rollback-" in command
                for command in commands))

    def run_with(self, run, action):
        """Run an action against a fake subprocess.run and a clock that only sleeps move."""
        clock = [0.0]
        saved = DEPLOY.subprocess.run, DEPLOY.CONSOLE.time.sleep, DEPLOY.CONSOLE.time.monotonic

        def sleep(seconds):
            clock[0] += seconds

        DEPLOY.subprocess.run, DEPLOY.CONSOLE.time.sleep = run, sleep
        DEPLOY.CONSOLE.time.monotonic = lambda: clock[0]
        try:
            action()
        finally:
            DEPLOY.subprocess.run, DEPLOY.CONSOLE.time.sleep, DEPLOY.CONSOLE.time.monotonic = saved

    def warmboot(self, restart, reboots):
        """Run warmboot() on a fake console; restart is its ps4ctl result."""
        registry = {}
        with tempfile.TemporaryDirectory() as directory:
            deployment = self.deployment(Path(directory) / "recovery")

            def run(argv, **kwargs):
                command = argv[-1]
                code, output = 0, ""
                if command == "ps4ctl warmboot status":
                    output = "PS4 warm restart available (protocol 1)\r\n"
                elif command.startswith("reg add"):
                    registry["marker"] = command.split(" /d ")[1].split()[0]
                elif command.startswith("reg query"):
                    output = "HKEY_LOCAL_MACHINE\\HARDWARE\r\n" + registry.get("marker", "")
                elif command == "ps4ctl warmboot restart":
                    self.assertGreaterEqual(kwargs["timeout"], 60)
                    if reboots:
                        registry.clear()
                    if isinstance(restart, Exception):
                        raise restart
                    code, output = restart
                else:
                    self.assertEqual(command, "gpu-log")
                return DEPLOY.subprocess.CompletedProcess(argv, code, stdout=output)

            self.run_with(run, deployment.warmboot)

    def test_warmboot_accepts_a_new_boot(self):
        self.warmboot((255, "Requested a software restart of LiberNT.\r\n"), True)
        self.warmboot(DEPLOY.subprocess.TimeoutExpired(
            "ssh", 120, output=b"Requested a software restart of LiberNT.\r\n"), True)

    def test_warmboot_rejects_a_refused_restart(self):
        refused = ("Requested a software restart of LiberNT.\r\n"
                   "ps4ctl: restart returned unexpectedly (NTSTATUS 0x80000011)\r\n")
        for code in (1, 255):
            with self.assertRaisesRegex(ValueError, "Warmboot refused"):
                self.warmboot((code, refused), False)
        with self.assertRaisesRegex(ValueError, "Warmboot refused"):
            self.warmboot((1, "ps4ctl: warm restart blocked\r\n"), False)

    def test_warmboot_rejects_the_same_boot(self):
        with self.assertRaisesRegex(ValueError, "still runs the boot"):
            self.warmboot((255, "Requested a software restart of LiberNT.\r\n"), False)

    def test_wait_for_reboot_bounds_hung_attempts(self):
        with tempfile.TemporaryDirectory() as directory:
            deployment = self.deployment(Path(directory) / "recovery")
            calls = []

            def run(argv, **kwargs):
                calls.append((argv, kwargs))
                if len(calls) == 1:
                    raise DEPLOY.subprocess.TimeoutExpired(argv, kwargs["timeout"])
                # The old boot can still answer while it goes down.
                return DEPLOY.subprocess.CompletedProcess(
                    argv, 0, stdout="old-boot\r\n" if len(calls) == 2 else "\r\n")

            self.run_with(run, lambda: deployment.wait_for_reboot("old-boot"))

            self.assertEqual(len(calls), 3)
            self.assertEqual(calls[0][1]["timeout"], 6)
            self.assertIs(calls[0][1]["stdin"], DEPLOY.subprocess.DEVNULL)
            self.assertIn("ConnectionAttempts=1", calls[0][0])
            self.assertIn("ServerAliveInterval=2", calls[0][0])
            self.assertIn("ServerAliveCountMax=1", calls[0][0])


if __name__ == "__main__":
    unittest.main()
