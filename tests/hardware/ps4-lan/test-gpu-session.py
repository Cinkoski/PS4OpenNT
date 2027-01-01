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
open({outputs!r} + ".log", "a").write(sys.argv[-1] + "\\n")
code, text = json.load(open({outputs!r}))[name]
sys.stdout.write(text)
sys.stdout.flush()
if code == "silent":
    time.sleep(60)
sys.exit(code)
"""


ADAPTER = r"HKLM\SYSTEM\CurrentControlSet\Control\Class\{4D36E968-E325-11CE-BFC1-08002BE10318}\0001"
STATE = "PS4_WDDM_FAULT vm_faults=0 ih_overflows=0\r\nPS4_WDDM_COUNTS faults={} tdrs=0\r\n"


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
        self.driver_values = []     # what the driver saw at each start
        self.log, self.boot_log, self.faults = "log\n", "log\n", [0]

    def exists(self, folder):
        return any(path.startswith(folder.lower() + "\\") for path in self.files)

    def remote_cmd(self, command, *, timeout=90):
        if self.dead:
            raise ValueError("Remote command failed (255)")
        if command == "help":
            return "Also available: Windows cmd.exe (shell and exec) and SFTP.\n"
        if command in ("gpu-log", "boot-log"):
            if command == "boot-log":
                return self.boot_log
            return "quarantined" if self.gpu_broken else self.log
        if command == "ps4ctl gpu state":
            return STATE.format(self.faults.pop(0) if len(self.faults) > 1 else self.faults[0])
        if match := re.fullmatch(r'(del /q|dir /b) "(.+)\\ps4umd-\*\.log" 2>nul & exit /b 0', command):
            found = [path for path in self.files if path.startswith(match[2].lower() + "\\ps4umd-")]
            if match[1] == "del /q":
                for path in found:
                    del self.files[path]
                return ""
            return "\r\n".join(path.split("\\")[-1] for path in found)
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
            data = hex(int(match[4])) if match[3] == "REG_DWORD" else match[4]
            self.registry.setdefault(match[1].lower(), {})[match[2].lower()] = match[3], data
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
        if match := re.fullmatch(r'"(.+?)\\gates.exe" -gates ?(\w*)', command):
            assert match[1].lower() + "\\gates.exe" in self.files
            self.gates = match[2] or self.gates
            adapter = self.registry.setdefault(ADAPTER.lower(), {})
            if match[2] == "on":
                adapter["gfxtessprobe"] = "REG_DWORD", "0x1"
            elif match[2] == "off":
                adapter.pop("gfxtessprobe", None)
            return f"Driver key: {ADAPTER}\r\n"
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
        self.driver_values.append({
            name: int(data, 16) for key in (GPU.PARAMETERS, ADAPTER)
            for name, (_, data) in self.registry.get(key.lower(), {}).items()})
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
        self.scenarios = self.root / "scenarios"
        self.scenarios.mkdir()

    def scenario(self, *items, file="area.json", **extra):
        (self.scenarios / file).write_text(json.dumps({"scenarios": items, **extra}))

    def commands(self):
        path = self.root / "outputs.json.log"
        return path.read_text().splitlines() if path.exists() else []

    def outputs_from_boot(self, count, outputs):
        """Use other outputs from the given start of the console on."""
        self.console.on_boot = lambda boots: boots == count and self.outputs.write_text(
            json.dumps(outputs))

    def manifest(self):
        (self.package / "manifest.json").write_text(json.dumps({"files": [
            {"path": path, "sha256": GPU.digest((self.package / path).read_bytes())}
            for path in GPU.gpu_files()]}))

    def session(self, outputs=GOOD, **options):
        self.outputs.write_text(json.dumps(outputs))
        self.count += 1
        output = self.root / f"session-{self.count}"
        result = GPU.run_session("192.0.2.1", options.pop("package", self.package), output,
                                 ssh_config="config", scenarios=self.scenarios, **options)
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
        # A warm restart with the default gates, one with all gates, and one back.
        self.assertEqual((loaded, self.console.boots),
                         ([b"new", b"new", b"old"], ["off", "on", "off"]))
        self.assertEqual([item["name"] for item in result["scenarios"]],
                         ["default-gates", "gates-on"])
        for scenario in result["scenarios"]:
            self.assertEqual([program["name"] for program in scenario["programs"]], list(GOOD))
            self.assertEqual(scenario["programs"][2]["cases"], {"a": "PASS", "b": "SKIP"})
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
        baseline = GPU.read_baseline(self.root / f"session-{self.count}/results.json")
        # A new scenario takes the known failures from the one with the same gates.
        self.scenario({"name": "new", "gates": "on"})
        result = self.session(failing, baseline=baseline)
        self.assertEqual((result["verdict"], [len(item["known"]) for item in result["scenarios"]]),
                         ("pass", [2, 2, 2]))
        for scenario in baseline.values():
            scenario["cases"]["ps4d3d11test-x64"].update(b="PASS", d="PASS")
        result = self.session(failing, baseline=baseline)
        self.assertEqual(result["verdict"], "fail")
        self.assertEqual([len(item["problems"]) for item in result["scenarios"]], [2, 2, 1])

    def test_other_driver_is_a_failure(self):
        text = D3D9.replace("loaded", "NOT loaded: the results are not those of the PS4 driver")
        self.assertEqual(self.session({**GOOD, "ps4d3d9test-x64": (0, text)})["verdict"], "fail")

    def test_hang_stops_the_remaining_programs_of_its_scenario(self):
        text = D3D11 + "RUN  c\r\nFAIL c: hang, no progress for 60 s; stopping here\r\n"
        self.scenario({"name": "later", "after": "default-gates"}, {"name": "other"})
        self.outputs_from_boot(2, GOOD)
        result = self.session({**GOOD, "ps4d3d11test-x64": (3, text)})
        self.assertEqual(
            (result["verdict"], [len(item["programs"]) for item in result["scenarios"]]),
            ("hang", [3, 4, 0, 4]))
        self.assertEqual([item["verdict"] for item in result["scenarios"]],
                         ["hang", "pass", "not run", "pass"])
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
        self.assertEqual(self.console.boots, ["off", "off"])
        self.assertEqual(result["scenarios"][1]["verdict"], "not run")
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
        self.assertEqual((result["verdict"], result["left_behind"]), ("lost", True))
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

    def test_only_the_named_cases_are_left_out(self):
        self.assertEqual(self.session()["left_out"], [])
        self.assertEqual(self.session(skip=["cs"])["left_out"], ["cs"])
        with self.assertRaisesRegex(ValueError, "not a case name"):
            self.session(skip=["a & del"])


    def test_scenario_sets_and_restores_the_registry(self):
        self.console.registry[GPU.PARAMETERS.lower()] = {"umdstatspresents": ("REG_DWORD", "0x5")}
        self.console.registry[ADAPTER.lower()] = {"gfxold": ("REG_DWORD", "0x2")}
        self.registry = json.dumps(self.console.registry)
        during = []
        original = GPU.Session.run_program

        def run_program(session, *program):
            during.append({**self.console.registry[GPU.PARAMETERS.lower()],
                           **self.console.registry[ADAPTER.lower()]})
            return original(session, *program)

        def boot(count):
            if count == 1:  # as the driver does before a probe
                del self.console.registry[ADAPTER.lower()]["wddmgpuvaprobe"]
                self.console.files["c:\\windows\\temp\\ps4umd-d3d9-12.log"] = b"umd"

        self.console.on_boot = boot
        self.console.log = "boot\nprobe PASSED: 7\n"
        self.scenario({
            "name": "values", "gates": "off", "expect": [r"PASSED: \d"], "forbid": ["FAILED"],
            "registry": {"service": {"GfxHiZ": 1, "UmdStatsPresents": 300},
                         "class": {"WddmGpuVaProbe": 22, "GfxOld": 0xffffffff}},
            "run": [{"program": "ps4d3d11test", "args": ["a", "tess_hs_128"], "arch": "x86"}]})
        with mock.patch.object(GPU.Session, "run_program", run_program):
            result = self.session(only=["values"])
        self.assertEqual(result["verdict"], "pass", result)
        self.assertEqual(self.console.driver_values, [
            {"gfxhiz": 1, "umdstatspresents": 300, "wddmgpuvaprobe": 22, "gfxold": 0xffffffff},
            {"umdstatspresents": 5, "gfxold": 2}])
        # A crash during the tests must not start the old driver with the values.
        self.assertEqual(during, [{"umdstatspresents": ("REG_DWORD", "0x12c"),
                                   "gfxold": ("REG_DWORD", "0x2")}])
        command, = self.commands()
        self.assertIn("SysWOW64\\ps4d3d11test.exe a tess_hs_128", command)
        self.assertNotIn("-skip", command)
        folder = self.root / "session-1/01-values"
        self.assertEqual((folder / "ps4umd-d3d9-12.log").read_bytes(), b"umd")
        self.assertIn("tdrs=0", (folder / "gpu-state-after.txt").read_text())
        self.console.files.pop("c:\\windows\\temp\\ps4umd-d3d9-12.log")
        self.assert_untouched()

    def test_original_gate_value_survives(self):
        self.console.registry[ADAPTER.lower()] = {"gfxtessprobe": ("REG_DWORD", "0x1")}
        self.registry = json.dumps(self.console.registry)
        self.scenario({"name": "gate", "registry": {"class": {"GfxTessProbe": 0}}})
        self.assertEqual(self.session(only=["gate"])["verdict"], "pass")
        self.assertEqual([values["gfxtessprobe"] for values in self.console.driver_values], [0, 1])
        self.assert_untouched()

        self.console.on_boot = lambda _count: setattr(self.console, "dead", True)
        self.assertEqual(self.session(only=["gate"])["verdict"], "lost")
        self.console.dead, self.console.on_boot = False, None
        GPU.restore_session("192.0.2.1", self.root / "session-2/previous", self.root / "restore",
                            ssh_config="config")
        self.assert_untouched()

    def test_slow_regular_expression_is_stopped(self):
        self.console.log = "a" * 1000 + "!\n"
        self.scenario({"name": "slow", "run": [], "forbid": ["^(a+)+$"]})
        with mock.patch.object(GPU, "SEARCH_LIMIT", 2):
            result = self.session(only=["slow"])
        self.assertEqual(result["verdict"], "error")
        self.assertIn("take too long: ^(a+)+$", result["reason"])
        self.assert_untouched()

    def test_architecture_of_a_run(self):
        run = {"program": "ps4d3d9test", "arch": None}
        self.scenario({"name": "null", "run": [run]})
        programs = self.session(only=["null"])["scenarios"][0]["programs"]
        self.assertEqual([program["name"] for program in programs],
                         ["ps4d3d9test-x64", "ps4d3d9test-x86"])
        original = GPU.test_programs
        with mock.patch.object(GPU, "test_programs", lambda files: {
                name: {"x64": found["x64"]} for name, found in original(files).items()}):
            self.scenario({"name": "null", "run": [{**run, "arch": "x86"}]})
            result = self.session(only=["null"])
        self.assertEqual((result["verdict"], result["scenarios"][0]["reason"]),
                         ("error", "this build has no ps4d3d9test x86"))

    def test_missing_counters_are_a_problem(self):
        self.scenario({"name": "a", "run": []}, {"name": "b", "run": [], "allow_reset": True})
        with mock.patch.dict(globals(), {"STATE": "faults={} tdrs=0\r\n"}):
            result = self.session(only=["a", "b"])
        self.assertEqual(result["scenarios"][0]["problems"],
                         ["'ps4ctl gpu state' did not show vm_faults="])
        self.assertEqual(result["scenarios"][1]["verdict"], "pass")

    def test_unfinished_program_is_no_baseline(self):
        text = "ps4d3d9.dll NOT loaded\r\nFAIL one: wrong\r\n"
        self.session({**GOOD, "ps4d3d9test-x64": (1, text)})
        baseline = GPU.read_baseline(self.root / "session-1/results.json")
        self.assertNotIn("ps4d3d9test-x64", baseline["gates-on"]["cases"])
        self.assertIn("ps4d3d9test-x86", baseline["gates-on"]["cases"])

    def test_values_of_a_lost_session_are_restored_by_the_next(self):
        def die(_count):
            self.console.dead = True

        self.scenario({"name": "values", "registry": {"class": {"GfxA": 1}}})
        self.console.on_boot = die
        self.assertEqual(self.session(only=["values"])["verdict"], "lost")
        self.assertIn("gfxa", self.console.registry[ADAPTER.lower()])
        self.console.registry[ADAPTER.lower()]["wddmgpuvaprobelast"] = "REG_BINARY", "16000000"
        self.console.dead, self.console.on_boot = False, None
        GPU.restore_session("192.0.2.1", self.root / "session-1/previous", self.root / "restore",
                            ssh_config="config")
        self.assertIn("wddmgpuvaprobelast", (self.root / "restore/driver-key.txt").read_text())
        del self.console.registry[ADAPTER.lower()]["wddmgpuvaprobelast"]
        self.assert_untouched()

    def test_value_of_another_type_is_not_replaced(self):
        self.console.registry[ADAPTER.lower()] = {"gfxa": ("REG_BINARY", "01")}
        self.registry = json.dumps(self.console.registry)
        self.scenario({"name": "values", "registry": {"class": {"GfxA": 1}}})
        result = self.session(only=["values"])
        self.assertIn("no REG_DWORD", result["reason"])
        self.assertEqual(self.console.boots, [])
        self.console.remote_cmd(f'rd /s /q "{GPU.STAGE}"')
        self.assert_untouched()

    def test_refused_restart_between_scenarios_returns(self):
        def refuse(count):
            self.console.refuse = count == 1

        self.console.on_boot = refuse
        original = GPU.Session.finish

        def finish(session):
            self.assertTrue(session.returning)
            self.console.refuse = False
            original(session)

        with mock.patch.object(GPU.Session, "finish", finish):
            result = self.session()
        self.assertEqual([item["verdict"] for item in result["scenarios"]], ["pass", "error"])
        self.assertEqual(result["console"], "ready, with its previous drivers")
        self.assert_untouched()

    def test_logs_and_counters_are_checked(self):
        self.console.faults = [0, 3]
        self.scenario({"name": "logs", "expect": ["^never"], "forbid": ["^lo"], "run": [],
                       "expect_output": ["nothing"]})
        result = self.session(only=["logs"])
        self.assertEqual(result["scenarios"][0]["problems"], [
            "ps4gpu.log has no line with ^never", "the output has no line with nothing",
            "ps4gpu.log has a line with ^lo: log", "faults= of 'ps4ctl gpu state' grew to 3"])
        baseline = GPU.read_baseline(self.root / "session-1/results.json")
        self.console.faults = [0, 4]
        self.assertEqual(self.session(only=["logs"], baseline=baseline)["verdict"], "pass")

    def test_boot_log_and_reported_lines(self):
        def boot(_count):  # the kernel appends
            self.console.boot_log += f"start\nlate {len(self.console.boots)}\n"

        self.console.boot_log = "old BAD\n"
        self.console.on_boot = boot
        self.scenario({"name": "logs", "run": [], "forbid": ["BAD"], "report": ["late", "^lo"]})
        result = self.session(only=["logs"])
        self.assertEqual((result["verdict"], result["scenarios"][0]["notes"]),
                         ("pass", ["ps4gpu.log: log", "lastboot.log: late 1"]))
        self.assertIn("lastboot.log: late 1", GPU.summary(result))
        self.console.on_boot = lambda _count: setattr(self.console, "boot_log", "new BAD\n")
        self.assertEqual(self.session(only=["logs"])["scenarios"][0]["problems"],
                         ["lastboot.log has a line with BAD: new BAD"])

    def test_every_repetition_sets_the_values_and_counts_for_after(self):
        def boot(count):
            if count <= 2:  # as the driver does before a probe
                del self.console.registry[ADAPTER.lower()]["probe"]
            if count == 2:
                self.console.log = "probe failed\n"

        self.console.on_boot = boot
        self.scenario({"name": "probe", "repeat": 2, "run": [], "forbid": ["failed"],
                       "registry": {"class": {"Probe": 22}}}, {"name": "next", "after": "probe"})
        result = self.session(only=["next"])
        self.assertEqual(self.console.driver_values[:2], [{"probe": 22}] * 2)
        self.assertEqual([item["verdict"] for item in result["scenarios"]], ["fail", "not run"])
        self.assert_untouched()

    def test_repetition_that_cannot_start_is_no_pass(self):
        self.scenario({"name": "probe", "repeat": 2, "run": []}, {"name": "next", "after": "probe"})
        original = GPU.Session.test

        def test(session, *arguments):
            original(session, *arguments)
            self.console.gpu_broken = True

        with mock.patch.object(GPU.Session, "test", test):
            result = self.session(only=["next"])
        self.assertEqual([item["verdict"] for item in result["scenarios"]], ["error", "not run"])

    def test_baseline_covers_programs_that_a_scenario_did_not_run(self):
        failing = {**GOOD, "ps4d3d9test-x64": (1, D3D9 + "FAIL old: wrong\r\n")}
        self.scenario({"name": "probe", "run": [{"program": "ps4d3d11test"}]})
        self.session(failing)
        baseline = GPU.read_baseline(self.root / "session-1/results.json")
        self.scenario({"name": "probe"})
        result = self.session(failing, baseline=baseline)
        self.assertEqual((result["verdict"], len(result["scenarios"][2]["known"])), ("pass", 1))

    def test_number_is_compared_between_repetitions(self):
        def boot(count):
            self.console.log = f"early use 1 Hz\nclock use {99762000 + 100000 * count} Hz (measured)\n"

        self.console.on_boot = boot
        rule = {"pattern": r"clock use (\d+) Hz \(measured\)", "tolerance": 0.0015}
        self.scenario({"name": "clock", "repeat": 3, "run": [], "stable": [rule]})
        result = self.session(only=["clock"])
        self.assertEqual(result["scenarios"][0]["problems"], [
            f"the number of {rule['pattern']} changes between repetitions: "
            "99862000, 99962000, 100062000"])
        self.console.boots.clear()
        rule["tolerance"] = 0.01
        self.scenario({"name": "clock", "repeat": 3, "run": [], "stable": [rule]})
        self.assertEqual(self.session(only=["clock"])["verdict"], "pass")
        rule["pattern"] = "no (x)"
        self.scenario({"name": "clock", "repeat": 3, "run": [], "stable": [rule]})
        self.assertEqual(self.session(only=["clock"])["scenarios"][0]["problems"],
                         ["ps4gpu.log has no number for no (x)"])

    def test_skips_without_a_gate_are_listed(self):
        text = D3D11 + "SKIP c: hr=0x80004001, driver gate off: tess (x)\r\n"
        result = self.session({**GOOD, "ps4d3d11test-x64": (0, text)})
        report = GPU.summary(result)
        self.assertEqual(result["verdict"], "pass")
        self.assertIn("because of a driver gate:\n    ps4d3d11test-x64: SKIP b: gate\n", report)
        self.assertNotIn("SKIP c", report)

    def test_repeat_stops_at_the_first_failure(self):
        self.scenario({"name": "often", "repeat": 3})
        self.outputs_from_boot(2, {**GOOD, "ps4d3d9test-x86": (1, D3D9 + "FAIL two: bad\r\n")})
        result = self.session(only=["often"])
        self.assertEqual((result["verdict"], len(self.console.boots)), ("fail", 3))
        self.assertTrue((self.root / "session-1/01-often/2/ps4gpu.log").is_file())

    def test_named_case_must_run(self):
        self.scenario({"name": "one", "run": [{"program": "ps4d3d11test", "args": ["b"]}]})
        result = self.session(only=["one"])
        self.assertIn("SKIP b: gate (the scenario names this case)",
                      result["scenarios"][0]["problems"][0])

    def test_new_test_program_runs_by_itself(self):
        self.scenario({"name": "gl", "run": [{"program": "ps4ogltest"}]})
        self.assertEqual(self.session()["scenarios"][2]["reason"], "this build has no ps4ogltest")
        manifest = json.loads((self.package / "manifest.json").read_text())
        for folder in ("System32", "SysWOW64"):
            path = f"Windows/{folder}/ps4ogltest.exe"
            (self.package / path).write_bytes(b"new gl")
            manifest["files"].append({"path": path, "sha256": GPU.digest(b"new gl")})
        (self.package / "manifest.json").write_text(json.dumps(manifest))
        text = "ps4ogltest x64, ps4ogl.dll loaded\r\nPASS clear\r\n"
        result = self.session({**GOOD, "ps4ogltest-x64": (0, text), "ps4ogltest-x86": (0, text)})
        self.assertEqual(result["verdict"], "pass")
        self.assertEqual([len(item["programs"]) for item in result["scenarios"]], [6, 6, 2])

    def test_wine_tests_run_last_and_need_the_ps4_driver(self):
        manifest = json.loads((self.package / "manifest.json").read_text())
        for folder in ("System32", "SysWOW64"):
            path = f"Windows/{folder}/ps4wined3d11test.exe"
            (self.package / path).write_bytes(b"wine")
            manifest["files"].append({"path": path, "sha256": GPU.digest(b"wine")})
        (self.package / "manifest.json").write_text(json.dumps(manifest))
        # Output of the real program, with the driver of the console.
        text = ("=== ps4wined3d11test x64, 2027-01-01 12:00:00 ===\r\n"
                "  ps4d3d11.dll: C:\\Windows\\System32\\ps4d3d11.dll, 5 bytes\r\n"
                "RUN  test_blend\r\nPASS test_blend (9 ms, 21 checks, 0 parts skipped)\r\n"
                "RUN  test_scissor\r\n  d3d11.c:1: Test failed: Got 0x1.\r\n"
                "FAIL test_scissor: 1 of 30 checks failed; first: d3d11.c:1: Test failed: Got 0x1.\r\n")
        names = ["ps4wined3d11test-x64", "ps4wined3d11test-x86"]
        result = self.session({**GOOD, names[0]: (1, text), names[1]: (1, text)},
                              skip=["test_texture"])
        programs = result["scenarios"][0]["programs"]
        self.assertEqual([program["name"] for program in programs], [*GOOD, *names])
        self.assertEqual(programs[4]["cases"], {"test_blend": "PASS", "test_scissor": "FAIL"})
        self.assertEqual(programs[4]["outcome"], "finished")
        self.assertIn("ps4wined3d11test.exe -skip test_texture", self.commands()[4])
        result = self.session({**GOOD, names[0]: (3, (
            text + "RUN  test_x\r\nFAIL test_x: GPU timeout, the device was lost\r\n"))})
        self.assertEqual((result["verdict"], len(result["scenarios"][0]["programs"])), ("hang", 5))
        text = text.replace("C:\\Windows\\System32\\ps4d3d11.dll", "not loaded")
        result = self.session({**GOOD, names[0]: (0, text), names[1]: (0, text)})
        self.assertIn("the PS4 driver was not in use", json.dumps(result))

    def test_scenarios_come_with_the_zip_of_the_build(self):
        archive = self.root / "artifact.zip"
        with zipfile.ZipFile(archive, "w") as stream:
            stream.writestr("out/a/package/manifest.json", b"{}")
            stream.writestr(f"{GPU.SCENARIOS}/a.json", b"a")
            stream.writestr("other/b.json", b"b")
        self.assertEqual(GPU.open_package(archive)[1], {"a.json": b"a"})

    def test_bad_scenarios_are_refused(self):
        run = lambda **values: {"name": "x", "run": [{"program": "ps4d3d11test", **values}]}
        for item in (
                {}, {"name": "x\n"}, {"name": "x", "surprise": 1}, {"name": "x", "gates": "maybe"},
                {"name": "x", "stable": [{"pattern": "(1)", "tolerance": 0}]},
                {"name": "x", "repeat": 2, "stable": [{"pattern": "1", "tolerance": 0}]},
                {"name": "x", "repeat": 2, "stable": [{"pattern": "(1)", "tolerance": 2}]},
                {"name": "x", "report": "late"}, {"name": "x", "repeat": 0}, {"name": "x", "repeat": True}, {"name": "x", "wait": 601},
                {"name": "x", "registry": {"system": {}}}, {"name": "x", "expect": ["("]},
                {"name": "x", "registry": {"service": {"A B": 1}}},
                {"name": "x", "registry": {"service": {"A": 1 << 32}}},
                {"name": "x", "registry": {"class": {"A": "1"}}},
                {"name": "x", "after": "missing"}, {"name": "x", "after": "x"},
                {"name": "gates-on"}, {"name": "Default-Gates"},
                {"name": "x", "run": [{"program": "cmd"}]}, run(args=["a&b"]), run(args=["%a%"]),
                run(args=["a b"]), run(args=["-gates", "on"]), run(args=["/c"]), run(arch="arm")):
            with self.subTest(item=item), self.assertRaises(ValueError):
                GPU.load_scenarios({"a.json": json.dumps({"scenarios": [item]}).encode()})
        with self.assertRaises(ValueError):
            GPU.load_scenarios({"a.json": b"[" * 100000})

    def test_order_and_choice_of_scenarios(self):
        sources = {
            "a.json": json.dumps({"scenarios": [{"name": "a", "after": "b"}]}).encode(),
            "b.json": json.dumps({"paths": ["drivers/gpu/ps4ogl/"],
                                  "scenarios": [{"name": "b"}, {"name": "c"}]}).encode()}
        names = lambda **options: [
            item["name"] for item in GPU.load_scenarios(sources, **options)]
        everything = ["default-gates", "gates-on", "b", "a", "c"]
        self.assertEqual(names(), everything)
        self.assertEqual(names(changed=["drivers/gpu/ps4ogl/a.c"]), everything)
        self.assertEqual(names(changed=["drivers/gpu/"]), everything)
        self.assertEqual(names(changed=[f"{GPU.SCENARIOS}/b.json"]), everything)
        self.assertEqual(names(changed=["drivers/gpu/ps4gpu/a.c"]), everything[:-1])
        self.assertEqual(names(only=["a"]), ["b", "a"])

    def test_scenarios_of_the_repository_are_valid(self):
        GPU.load_scenarios({path.name: path.read_bytes()
                            for path in (GPU.ROOT / GPU.SCENARIOS).glob("*.json")})


if __name__ == "__main__":
    unittest.main()
