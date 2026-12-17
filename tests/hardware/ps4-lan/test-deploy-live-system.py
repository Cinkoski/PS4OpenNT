#!/usr/bin/env python3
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


if __name__ == "__main__":
    unittest.main()
