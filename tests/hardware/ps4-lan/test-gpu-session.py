#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run gpu-session.py against a model of the console: files, registry, renames and boots."""

import importlib.util
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest import mock
import zipfile


HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("gpu_session", HERE / "gpu-session.py")
GPU = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(GPU)
CONSOLE = GPU.CONSOLE

D3D9 = "ps4d3d9test, ps4d3d9.dll loaded\r\nRUN  one\r\nPASS one\r\n0 of 1 cases failed\r\n"
D3D11 = ("  ps4d3d11.dll: C:\\Windows\\System32\\ps4d3d11.dll, 5 bytes\r\n"
         "RUN  a\r\nPASS a (1 ms)\r\nRUN  b\r\nSKIP b: gate\r\n")
GOOD = {"ps4d3d9test-x64": (0, D3D9), "ps4d3d9test-x86": (0, D3D9),
        "ps4d3d11test-x64": (0, D3D11), "ps4d3d11test-x86": (0, D3D11)}
FAKE_SSH = """#!{python}
import json, re, sys, time
program = re.search(r"(System32|SysWOW64)\\\\(\\w+)\\.exe", sys.argv[-1])
name = program[2] + ("-x64" if program[1] == "System32" else "-x86")
code, text = json.load(open({outputs!r}))[name]
sys.stdout.write(text)
sys.stdout.flush()
if code == "silent":
    time.sleep(60)
sys.exit(code)
"""


class FakeConsole(CONSOLE.Console):
    """Interprets the few commands of a session. Paths and registry names ignore case."""

    def __init__(self, files):
        super().__init__("192.0.2.1", "config")
        self.files = {path.lower(): data for path, data in files.items()}
        self.registry = {
            f"{GPU.SERVICES}\\{name}".lower(): {
                "imagepath": ("REG_EXPAND_SZ", rf"\SystemRoot\System32\drivers\{name}.sys")}
            for name in ("ps4gpu", "dxgkrnl", "ps4icc")}
        self.gates, self.boots, self.loaded = "off", [], None
        self.refuse = self.dead = self.gpu_broken = False
        self.on_boot = None

    def exists(self, folder):
        return any(path.startswith(folder.lower() + "\\") for path in self.files)

    def remote_cmd(self, command, *, timeout=90):
        if self.dead:
            raise ValueError("Remote command failed (255)")
        if command == "help":
            return "Also available: Windows cmd.exe (shell and exec) and SFTP.\n"
        if command in ("gpu-log", "boot-log"):
            return "quarantined" if self.gpu_broken else "log\n"
        if command == "ps4ctl warmboot status":
            if self.gpu_broken:
                raise ValueError("Remote command failed (1)")
            return "PS4 warm restart available (protocol 1)\r\n"
        if command.startswith(("if not exist", "mkdir", "taskkill")) or " move /y " in command:
            return ""
        if match := re.fullmatch(r'reg query "(.+?)"(?: /v (\S+))? 2>nul \|\| echo @@missing',
                                 command):
            values = self.registry.get(match[1].lower())
            if values is None or match[2] and match[2].lower() not in values:
                return "@@missing\r\n"
            return "".join(f"    {name}    {kind}    {data}\r\n"
                           for name, (kind, data) in values.items())
        if match := re.fullmatch(r'reg query "(.+?)"', command):
            return str(self.registry.get(match[1].lower()))
        if match := re.fullmatch(r'reg add "(.+?)" /v (\S+) /t (\S+) /d "?(.+?)"? /f', command):
            self.registry.setdefault(match[1].lower(), {})[match[2].lower()] = match[3], match[4]
            return ""
        if match := re.fullmatch(r'reg delete "(.+?)"(?: /v (\S+))? /f', command):
            if match[2]:
                del self.registry[match[1].lower()][match[2].lower()]
            else:
                del self.registry[match[1].lower()]
            return ""
        if match := re.fullmatch(r'(?:if exist ".+" )?rd /s /q "(.+?)"', command):
            for path in [path for path in self.files if path.startswith(match[1].lower() + "\\")]:
                del self.files[path]
            return ""
        if match := re.fullmatch(r'ps4liveupdate queue "(.+?)"', command):
            pairs = [line.split("\t") for line in
                     self.files[match[1].lower()].decode().splitlines()]
            key, value = (item.lower() for item in GPU.RENAMES)
            assert value not in self.registry.get(key, {}), "renames were queued already"
            assert all(name.lower() in self.files for pair in pairs for name in pair)
            self.registry.setdefault(key, {})[value] = "REG_MULTI_SZ", json.dumps(pairs)
            return f"QUEUE_READY entries={len(pairs)}\r\n"
        if match := re.fullmatch(r'"(.+?)\\gates.exe" -gates (\w+)', command):
            assert match[1].lower() + "\\gates.exe" in self.files
            self.gates = match[2]
            return "Armed\r\n"
        if command.endswith('hash.cmd"'):
            lines = []
            for line in self.files[command.strip('"').lower()].decode().splitlines():
                if match := re.match(r'if exist "(.+?)" certutil', line):
                    if match[1].lower() in self.files:
                        lines.append(GPU.digest(self.files[match[1].lower()]))
                elif line.startswith("echo "):
                    lines.append(line[5:])
            return "\r\n".join(lines)
        raise AssertionError(command)

    def sftp_batch(self, lines, *, timeout=600):
        if self.dead:
            raise ValueError("SFTP batch failed (255)")
        for line in lines:
            action, first, second = re.fullmatch(r'(put|get) "(.+?)" "(.+?)"', line).groups()
            remote = (second if action == "put" else first)[1:].replace("/", "\\").lower()
            if action == "put":
                self.files[remote] = Path(first).read_bytes()
            else:
                if remote not in self.files:
                    raise ValueError("SFTP batch failed (1)")
                Path(second).write_bytes(self.files[remote])
        return ""

    def warmboot(self):
        self.check_no_pending_gpu()
        self.check_warmboot()
        if self.refuse:
            raise ValueError("Warmboot refused (1)")
        self.start()
        if self.dead:
            raise CONSOLE.ConsoleLost("PS4 did not restore SSH after warmboot")

    def start(self):
        """Boot: drivers load from ImagePath first, then the renames move their sources."""
        self.boots.append(self.gates)
        self.gates = "off"  # RunOnce
        self.registry.pop(CONSOLE.BOOT_KEY.lower(), None)
        value = self.registry[f"{GPU.SERVICES}\\ps4gpu".lower()]["imagepath"][1]
        path = CONSOLE.normalize_service_image_path(value).lower()
        self.loaded = self.files[path]
        renames = self.registry.get(GPU.RENAMES[0].lower(), {}).pop(GPU.RENAMES[1].lower(), None)
        for source, target in json.loads(renames[1]) if renames else ():
            self.files[target.lower()] = self.files.pop(source.lower())
        if self.on_boot:
            self.on_boot(len(self.boots))


class SessionTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.outputs = self.root / "outputs.json"
        fake = self.root / "bin/ssh"
        fake.parent.mkdir()
        fake.write_text(FAKE_SSH.format(python=sys.executable, outputs=str(self.outputs)))
        fake.chmod(0o755)
        self.package = self.root / "package"
        for path in GPU.gpu_files():
            (self.package / path).parent.mkdir(parents=True, exist_ok=True)
            (self.package / path).write_bytes(b"new " + path.encode())
        self.manifest()
        self.console = FakeConsole({"C:\\" + path.replace("/", "\\"): b"old " + path.encode()
                                    for path in GPU.gpu_files()})
        self.installed = dict(self.console.files)
        self.registry = json.dumps(self.console.registry)
        for patch in (mock.patch.object(CONSOLE, "Console", lambda *_args: self.console),
                      mock.patch.object(GPU.time, "sleep", lambda _seconds: None),
                      mock.patch.dict(os.environ, {
                          "PATH": f"{fake.parent}{os.pathsep}{os.environ['PATH']}"})):
            patch.start()
            self.addCleanup(patch.stop)
        self.count = 0

    def manifest(self):
        (self.package / "manifest.json").write_text(json.dumps({"files": [
            {"path": path, "sha256": GPU.digest((self.package / path).read_bytes())}
            for path in GPU.gpu_files()]}))

    def session(self, outputs=GOOD, **options):
        self.outputs.write_text(json.dumps(outputs))
        self.count += 1
        output = self.root / f"session-{self.count}"
        result = GPU.run_session("192.0.2.1", options.pop("package", self.package), output,
                                 ssh_config="config", **options)
        self.assertEqual(json.loads((output / "results.json").read_text()), result)
        return result

    def assert_untouched(self):
        self.assertEqual({path: data for path, data in self.console.files.items()
                          if not path.startswith("c:\\ps4-tests\\")}, self.installed)
        services = {key: value for key, value in self.console.registry.items() if value and
                    key != CONSOLE.BOOT_KEY.lower()}
        self.assertEqual(json.dumps(services), self.registry)
        self.assertFalse(self.console.exists(GPU.STAGE))

    def test_pass_installs_tests_and_returns(self):
        loaded = []
        self.console.on_boot = lambda _count: loaded.append(self.console.loaded[:3])
        result = self.session()
        self.assertEqual((result["verdict"], result["console"]),
                         ("pass", "ready, with its previous drivers"))
        # One warm restart into the new drivers with open gates, and one back.
        self.assertEqual((loaded, self.console.boots), ([b"new", b"old"], ["on", "off"]))
        self.assertEqual([program["name"] for program in result["programs"]], list(GOOD))
        self.assertEqual(result["programs"][2]["cases"], {"a": "PASS", "b": "SKIP"})
        self.assert_untouched()

    def test_keep_leaves_the_tested_drivers(self):
        result = self.session(keep=True)
        self.assertEqual(result["console"], "ready, with the tested drivers")
        self.assertTrue(self.console.files["c:\\windows\\system32\\ps4d3d11.dll"]
                        .startswith(b"new"))
        self.assertNotIn(GPU.SAVED.lower(), self.console.registry)

    def test_baseline_forgives_known_failures_only(self):
        failing = {**GOOD, "ps4d3d11test-x64": (1, D3D11 + "FAIL c: wrong\r\nFAIL d: worse\r\n")}
        self.assertEqual(self.session(failing)["verdict"], "fail")
        baseline = {"ps4d3d11test-x64": {"a": "PASS", "c": "FAIL", "d": "FAIL"}}
        result = self.session(failing, baseline=baseline)
        self.assertEqual((result["verdict"], len(result["known"])), ("pass", 2))
        baseline["ps4d3d11test-x64"].update(b="PASS", d="PASS")
        result = self.session(failing, baseline=baseline)
        self.assertEqual(result["verdict"], "fail")
        self.assertEqual(len(result["problems"]), 2, result["problems"])

    def test_cpu_timestamps_fail_when_the_gates_are_open(self):
        skip = "SKIP query_timestamps_gpu: driver gate off: GfxTimestampProbe\r\n"
        outputs = {**GOOD, "ps4d3d11test-x64": (0, D3D11 + skip)}
        result = self.session(outputs)
        self.assertEqual(result["verdict"], "fail")
        self.assertEqual(len(result["problems"]), 1, result["problems"])
        self.assertIn("GfxTimestampProbe did not run", result["problems"][0])
        self.assertEqual(self.session(outputs, gates=False)["verdict"], "pass")

    def test_unexplained_skips_are_listed(self):
        text = D3D11 + "SKIP c: hr=0x1, driver gate off: tess (x)\r\nSKIP d: no visible desktop\r\n"
        result = self.session({**GOOD, "ps4d3d11test-x64": (0, text)})
        self.assertEqual(result["verdict"], "pass")
        self.assertEqual(result["programs"][2]["skips"],
                         ["SKIP b: gate", "SKIP d: no visible desktop"])
        self.assertIn("ps4d3d11test-x64: SKIP d: no visible desktop", GPU.summary(result))

    def test_other_driver_is_a_failure(self):
        text = D3D9.replace("loaded", "NOT loaded: the results are not those of the PS4 driver")
        self.assertEqual(self.session({**GOOD, "ps4d3d9test-x64": (0, text)})["verdict"], "fail")

    def test_hang_stops_the_remaining_programs(self):
        text = D3D11 + "RUN  c\r\nFAIL c: hang, no progress for 60 s; stopping here\r\n"
        result = self.session({**GOOD, "ps4d3d11test-x64": (3, text)})
        self.assertEqual((result["verdict"], len(result["programs"])), ("hang", 3))
        self.assertIn("FAIL c: hang", result["reason"])
        self.assert_untouched()

    def test_silent_program_is_stopped(self):
        with mock.patch.object(GPU, "SILENCE_LIMIT", 0.5):
            result = self.session({**GOOD, "ps4d3d9test-x64": ("silent", "RUN  one\r\n")})
        self.assertEqual(result["verdict"], "hang")
        self.assertIn("in one", result["reason"])

    def test_hang_that_blocks_the_warm_restart_leaves_the_return_queued(self):
        original = GPU.Session.run_program

        def run_program(session, *program):
            self.console.gpu_broken = True
            return original(session, *program)

        text = "RUN  c\r\nFAIL c: hang, no progress for 60 s\r\n"
        with mock.patch.object(GPU.Session, "run_program", run_program):
            result = self.session({**GOOD, "ps4d3d9test-x64": (3, text)})
        self.assertIn("NEEDS A START BY HAND", result["console"])
        self.assertEqual(len(self.console.boots), 1)
        # Until the user starts the console, a session is refused without a change.
        self.assertEqual(self.session()["verdict"], "blocked")
        self.console.gpu_broken = False
        for _ in range(2):  # the set must be complete on every start
            self.console.start()
            self.assertTrue(self.console.loaded.startswith(b"old"))
        self.assertEqual(self.session()["verdict"], "pass")
        self.assert_untouched()

    def test_console_that_restarts_during_a_test_returns_by_itself(self):
        original = GPU.Session.run_program

        def run_program(session, *program):
            self.console.start()
            return original(session, *program)

        with mock.patch.object(GPU.Session, "run_program", run_program):
            result = self.session({**GOOD, "ps4d3d9test-x64": (255, "RUN  one\r\n")})
        self.assertEqual(result["verdict"], "lost")
        self.assertIn("restarted by itself", result["console"])
        self.assertEqual(self.console.boots, ["on", "off"])
        self.assert_untouched()

    def test_refused_restart_undoes_everything(self):
        self.console.refuse = True
        result = self.session()
        self.assertEqual((result["verdict"], self.console.gates), ("error", "off"))
        self.assertIn("Warmboot refused", result["reason"])
        self.assertEqual(self.console.boots, [])
        self.console.remote_cmd(f'rd /s /q "{GPU.STAGE}"')
        self.assert_untouched()

    def test_new_driver_that_does_not_boot_can_be_replaced(self):
        def die(_count):
            self.console.dead = True

        self.console.on_boot = die
        result = self.session()
        self.assertEqual((result["verdict"], result["programs"]), ("lost", []))
        self.console.dead = False  # started by hand; SSH works, the GPU does not
        self.console.on_boot = None
        self.console.gpu_broken = True
        state = GPU.restore_session("192.0.2.1", self.root / "session-1/previous",
                                    self.root / "restore", ssh_config="config")
        self.assertIn("NEEDS A START BY HAND", state)
        self.console.gpu_broken = False
        self.console.start()
        self.assertTrue(self.console.loaded.startswith(b"old"))
        self.assertEqual(self.session()["verdict"], "pass")
        self.assert_untouched()

    def test_missing_test_program_is_added(self):
        del self.console.files["c:\\windows\\syswow64\\ps4d3d9test.exe"]
        self.assertEqual(self.session()["verdict"], "pass")
        del self.console.files["c:\\windows\\system32\\ps4ogl.dll"]
        self.assertIn("lacks files", self.session()["reason"])

    def test_foreign_renames_block(self):
        self.console.registry[GPU.RENAMES[0].lower()] = {
            GPU.RENAMES[1].lower(): ("REG_MULTI_SZ", "[]")}
        self.assertEqual(self.session()["verdict"], "blocked")
        self.assertEqual(self.console.boots, [])

    def test_zip_package(self):
        archive = self.root / "artifact.zip"
        with zipfile.ZipFile(archive, "w") as stream:
            for path in self.package.rglob("*"):
                stream.write(path, "libernt-1/ps4nt/package/" +
                             path.relative_to(self.package).as_posix())
            stream.writestr("libernt-1/ps4nt/package/../../evil.exe", b"")
        self.assertEqual(self.session(package=archive)["verdict"], "pass")
        (self.package / GPU.D3D11TEST).write_bytes(b"other")
        with self.assertRaisesRegex(ValueError, "damaged"):
            self.session()

    def test_only_gpu_files_are_installed(self):
        files = GPU.gpu_files()
        self.assertIn("Windows/System32/drivers/dxgmms2.sys", files)
        self.assertIn("Windows/SysWOW64/ps4d3d11test.exe", files)
        self.assertFalse([path for path in files if re.search(r"stor|usb|pci|gbe|\.inf|\.a$", path)])

    def test_risky_cases_are_left_out_unless_asked_for(self):
        self.assertIn("tess_hs_wide", self.session()["left_out"])
        self.assertEqual(self.session(risky=True, skip=["cs"])["left_out"], ["cs"])
        with self.assertRaisesRegex(ValueError, "not a case name"):
            self.session(skip=["a & del"])


if __name__ == "__main__":
    unittest.main()
