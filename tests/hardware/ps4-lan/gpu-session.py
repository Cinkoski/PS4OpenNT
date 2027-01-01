#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test one GPU driver build on a PS4 without touching the console.

Installs the driver package over SSH and runs scenarios. Each one sets driver gates and registry
values, restarts LiberNT warm, runs the test programs as x64 and x86, and checks the logs. During
the tests the previous drivers are queued for the next boot, so the console returns to them.
See docs/testing/gpu-automation.md.
"""

import argparse
import datetime
import hashlib
import importlib.util
import json
import math
from pathlib import Path, PurePosixPath, PureWindowsPath
import re
import shutil
import subprocess
import sys
import time
import zipfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SPEC = importlib.util.spec_from_file_location("console", HERE / "console.py")
CONSOLE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(CONSOLE)
require = CONSOLE.require

# ps4liveupdate accepts only sources below a folder with this prefix.
STAGE = r"C:\PS4-Tests\LiberNTLiveDeploy-gpu-session"
SERVICES = r"HKLM\SYSTEM\CurrentControlSet\Services"
# The original ImagePath values, on the console, so that any later session can restore them.
# In the SYSTEM hive, which "ps4d3d11test -gates off" flushes to the disk.
SAVED = r"HKLM\SYSTEM\CurrentControlSet\Control\PS4OpenNTGpuSession"
# The registry values that a scenario replaced, in the same way.
SAVED_VALUES = SAVED + "Values"
PARAMETERS = SERVICES + r"\ps4gpu\Parameters"
RENAMES = (r"HKLM\SYSTEM\CurrentControlSet\Control\Session Manager",
           "PendingFileRenameOperations")
# The statistics of the user-mode drivers, with UmdStatsPresents.
UMD_LOGS = (r"C:\Windows\Temp", "ps4umd-*.log")
LEFT_BEHIND = ("NEEDS A START BY HAND, and has the tested drivers. Then use --restore with the "
               "folder 'previous' of this session")
# ps4ctl shares the escape ABI of ps4gpu.sys, and the warm restart depends on it.
EXTRA_COMPONENTS = ("ps4ctl", "ps4videocaps", "ps4d3d9test", "ps4d3d11test")
SYSTEM32, SYSWOW64 = "Windows/System32", "Windows/SysWOW64"
D3D11TEST = SYSTEM32 + "/ps4d3d11test.exe"
# Every program of a package with such a name is a test; see docs/testing/gpu-automation.md.
PROGRAM = re.compile(r"ps4[a-z0-9]{1,24}test")
PROGRAM_PATH = re.compile(rf"Windows/(System32|SysWOW64)/({PROGRAM.pattern})\.exe")
ARCHITECTURES = {"System32": "x64", "SysWOW64": "x86"}
# What the output of a program must have, or another implementation ran the cases.
DRIVER_IN_USE = {"ps4d3d9test": r"ps4d3d9\.dll loaded",
                 "ps4d3d11test": r"ps4d3d11\.dll: [A-Za-z]:\\",
                 "ps4wined3d11test": r"ps4d3d11\.dll: [A-Za-z]:\\",
                 "ps4memtest": r"ps4d3d11\.dll: [A-Za-z]:\\", "ps4ogltest": r"ps4ogl\.dll loaded"}
# A hang ends a scenario, so the longest and riskiest programs run last. They know -skip.
LAST = ("ps4d3d11test", "ps4wined3d11test")
SCENARIOS = "tests/hardware/ps4-lan/scenarios"
# Every session starts with these two, in this order.
BASE = ({"name": "default-gates"}, {"name": "gates-on", "gates": "on"})
# Counters of "ps4ctl gpu state" that no test may raise.
COUNTER_NAMES = ("faults", "tdrs", "vm_faults")
COUNTERS = re.compile(rf"\b({'|'.join(COUNTER_NAMES)})=(\d+)")
HANG = re.compile(r"^FAIL .*(?:: hang, no progress|: GPU timeout)|^Stopped after two GPU timeouts",
                  re.M)
# The programs stop a hung case after 60 s themselves; no output for longer means they cannot.
SILENCE_LIMIT, PROGRAM_LIMIT = 180, 45 * 60
# From the worst to the best.
VERDICTS = ("lost", "hang", "error", "fail", "pass")
SEARCH_LIMIT = 60
SEARCH = """
import json, re, sys
patterns, text = json.load(sys.stdin)
lines = text.splitlines()
print(json.dumps({pattern: [(line[:300].strip(), (match.groups() or (None,))[0])
                            for line in lines
                            for match in [re.search(pattern, line[:2000])] if match]
                  for pattern in patterns}))
"""
EXIT_CODES = {"pass": 0, "fail": 1, "blocked": 2, "error": 2, "hang": 3, "lost": 3}
FAILURES = (OSError, ValueError, subprocess.SubprocessError)


class Blocked(ValueError):
    """The console is not ready. Nothing was changed on it."""


def digest(data):
    return hashlib.sha256(data).hexdigest()


def search_lines(patterns, text):
    """Return {pattern: [(line, first group)]} for the lines of a log.

    An expression of a scenario can take forever, and only a process can be stopped everywhere.
    """
    if not patterns:
        return {}
    try:
        result = subprocess.run([sys.executable, "-I", "-c", SEARCH], timeout=SEARCH_LIMIT,
                                input=json.dumps([list(patterns), text]).encode("ascii"),
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    except subprocess.TimeoutExpired as error:
        raise ValueError("the regular expressions take too long: "
                         + ", ".join(patterns)[:500]) from error
    require(result.returncode == 0, "the search of a log failed: "
            + result.stderr.decode(errors="replace").strip()[-300:])
    return json.loads(result.stdout)


def describe(error):
    # The text of a timeout holds the whole SSH command line.
    if isinstance(error, subprocess.TimeoutExpired):
        return f"no answer within {error.timeout:.0f} s: {error.cmd[-1]}"
    return str(error).strip()


# --------------------------------------------------------------- package ----


def gpu_components():
    """The components of the ps4gpu package, of those it requires, and the test programs."""
    data = json.loads((ROOT / "package/components.json").read_text(encoding="utf-8"))
    packages = {item["id"]: item for item in data["driver_packages"]}
    pending, seen, names = ["ps4gpu"], set(), set(EXTRA_COMPONENTS)
    while pending:
        package = packages[pending.pop()]
        if package["id"] not in seen:
            seen.add(package["id"])
            pending += package.get("requires", [])
            names |= {item["component"] for item in package["files"]}
    return [item for item in data["components"] if item["id"] in names]


def gpu_files():
    """Paths on the system volume. No other file of a package is ever read or installed."""
    result = []
    for component in gpu_components():
        for arch in component["architectures"]:
            folder = component.get(f"install_{arch}") or component["install"]
            result += [f"{folder}/{name}" for name in component["artifacts"]]
    return sorted(result)


def open_package(source):
    """Return (read, names) for a package folder, or for a ZIP from GitHub.

    The ZIP also has the scenarios of its commit. A folder was built on this PC, so the
    scenarios of this checkout belong to it.
    """
    if source.is_dir():
        scenarios = {path.name: path for path in (ROOT / SCENARIOS).glob("*.json")}
        return lambda name: (source / name).read_bytes(), {
            name: path.read_bytes() for name, path in scenarios.items()}
    archive = zipfile.ZipFile(source)
    names = archive.namelist()
    manifests = [name for name in names if PurePosixPath(name).name == "manifest.json"]
    require(len(manifests) == 1, f"{source} is not a driver package")
    prefix = manifests[0].removesuffix("manifest.json")
    return lambda name: archive.read(prefix + name), {
        PurePosixPath(name).name: archive.read(name) for name in names
        if name.endswith(".json") and str(PurePosixPath(name).parent).endswith(SCENARIOS)}


def load_package(source, destination):
    """Copy the GPU files and tests of a package to destination. Also return its scenarios."""
    read, scenarios = open_package(source)
    hashes = {item["path"]: item["sha256"] for item in json.loads(read("manifest.json"))["files"]}
    files = {}
    for path in sorted({*gpu_files(), *filter(PROGRAM_PATH.fullmatch, hashes)}):
        require(path in hashes, f"the driver package has no {path}")
        data = read(path)
        require(digest(data) == hashes[path], f"damaged driver package: {path}")
        files[path] = destination / path
        files[path].parent.mkdir(parents=True, exist_ok=True)
        files[path].write_bytes(data)
    return files, scenarios


def test_programs(files):
    """Return {program: {architecture: path}} in the order of the runs."""
    found = {}
    for path in files:
        match = PROGRAM_PATH.fullmatch(path)
        if match:
            found.setdefault(match[2], {})[ARCHITECTURES[match[1]]] = path
    return {name: dict(sorted(found[name].items()))
            for name in sorted(found, key=lambda name: (name in LAST, name))}


# ------------------------------------------------------------- scenarios ----


def check_scenario(item):
    """Return a scenario with all keys. It may come from a pull request: trust nothing."""
    def text_list(value, limit, pattern):
        return (isinstance(value, list) and len(value) <= limit and
                all(isinstance(text, str) and re.fullmatch(pattern, text) for text in value))

    defaults = {"gates": "default", "registry": {}, "run": None, "expect": [], "forbid": [],
                "expect_output": [], "report": [], "repeat": 1, "after": None, "wait": 0,
                "allow_reset": False, "stable": []}
    require(isinstance(item, dict) and isinstance(item.get("name"), str) and
            re.fullmatch(r"[A-Za-z0-9][ -~]{0,79}", item["name"]), "a scenario has no valid name")
    name = item["name"]
    unknown = set(item) - set(defaults) - {"name", "comment"}
    require(not unknown, f"{name}: unknown keys: {sorted(unknown)}")
    result = {"name": name, **defaults, **item}
    result.pop("comment", None)
    require(result["gates"] in ("default", "on", "off"), f"{name}: wrong gates")
    for key, least, most in (("repeat", 1, 10), ("wait", 0, 600)):
        require(type(result[key]) is int and least <= result[key] <= most,
                f"{name}: {key} must be a number from {least} to {most}")
    require(type(result["allow_reset"]) is bool, f"{name}: allow_reset must be true or false")
    require(result["after"] is None or isinstance(result["after"], str), f"{name}: wrong after")
    registry = result["registry"]
    require(isinstance(registry, dict) and set(registry) <= {"service", "class"},
            f"{name}: registry may have only service and class")
    for values in registry.values():
        require(isinstance(values, dict), f"{name}: wrong registry")
        for value, data in values.items():
            require(re.fullmatch(r"[A-Za-z][A-Za-z0-9_]{0,63}", value),
                    f"{name}: not a registry value name: {value!r}")
            require(type(data) is int and 0 <= data <= 0xffffffff, f"{name}: {value} is no DWORD")
    stable = result["stable"]
    require(isinstance(stable, list) and all(
        isinstance(rule, dict) and set(rule) == {"pattern", "tolerance"} and
        type(rule["tolerance"]) in (int, float) and 0 <= rule["tolerance"] <= 1
        for rule in stable), f"{name}: stable needs a pattern and a tolerance from 0 to 1")
    require(not stable or result["repeat"] > 1, f"{name}: stable needs repeat")
    patterns = {key: result[key] for key in ("expect", "forbid", "expect_output", "report")}
    patterns["stable"] = [rule["pattern"] for rule in stable]
    for key, items in patterns.items():
        require(text_list(items, 50, r"[^\r\n]{1,300}"), f"{name}: wrong {key}")
        for pattern in items:
            try:
                groups = re.compile(pattern).groups
                require(key != "stable" or groups == 1, f"{name}: {pattern} needs one group")
            except (re.error, OverflowError, RecursionError) as error:
                raise ValueError(f"{name}: wrong regular expression {pattern}: {error}") from error
    if result["run"] is not None:
        require(isinstance(result["run"], list) and len(result["run"]) <= 20, f"{name}: wrong run")
        for run in result["run"]:
            require(isinstance(run, dict) and set(run) <= {"program", "args", "arch"} and
                    isinstance(run.get("program"), str) and PROGRAM.fullmatch(run["program"]),
                    f"{name}: run needs the name of a test program")
            require(run.get("arch") in (None, "x64", "x86"), f"{name}: wrong arch")
            # They go to cmd.exe. No character here is special to it.
            require(text_list(run.get("args", []), 60, r"-?[A-Za-z0-9_][\w.*-]{0,63}") and
                    all(text.isascii() for text in run.get("args", [])), f"{name}: unsafe args")
            require(not {"-gates", "-log", "-list", "-help", "-warp", "-ref"}
                    & set(run.get("args", [])), f"{name}: option not allowed")
    return result


def load_scenarios(sources, *, changed=None, only=()):
    """Return the scenarios to run, in order, from the contents of JSON files by file name.

    With a list of changed files, a file that names "paths" counts only if one of them changed.
    """
    plan = {item["name"]: check_scenario(item) for item in BASE}
    selected = set(plan)
    for file, data in sorted(sources.items()):
        try:
            require(len(data) < 1 << 18, "too large")
            content = json.loads(data.decode("utf-8"))
            require(isinstance(content, dict) and set(content) <= {"scenarios", "paths", "comment"}
                    and isinstance(content.get("scenarios"), list), "no list of scenarios")
            paths = content.get("paths")
            require(paths is None or isinstance(paths, list) and paths and
                    all(isinstance(path, str) and path for path in paths), "wrong paths")
            wanted = not paths or changed is None or any(
                # A list of changes may end with a folder that stands for everything below it.
                name.startswith(path) or name.endswith("/") and path.startswith(name)
                for name in changed for path in [*paths, f"{SCENARIOS}/{file}"])
            for item in map(check_scenario, content["scenarios"]):
                require(item["name"].lower() not in {name.lower() for name in plan},
                        f"two scenarios have the name {item['name']}")
                plan[item["name"]] = item
                if wanted:
                    selected.add(item["name"])
        except (ValueError, RecursionError) as error:
            raise ValueError(f"{file}: {error}") from error
    if only:
        require(set(only) <= set(plan), "no such scenario; there are: " + ", ".join(plan))
        selected = set(only)
    for item in plan.values():
        require(item["after"] is None or item["after"] in plan,
                f"{item['name']}: no scenario {item['after']}")
    ordered, waiting = [], list(plan.values())
    while waiting:
        item = next((item for item in waiting
                     if item["after"] in (None, *(before["name"] for before in ordered))), None)
        require(item, "scenarios wait for each other")
        ordered.append(item)
        waiting.remove(item)
    for item in reversed(ordered):
        if item["name"] in selected and item["after"]:
            selected.add(item["after"])
    return [item for item in ordered if item["name"] in selected]


# --------------------------------------------------------------- results ----


def parse_cases(text):
    return {name: state for state, name in re.findall(r"^(PASS|FAIL|SKIP) ([\w*-]+)", text, re.M)}


def case_lines(text):
    return {name: line.strip()
            for line, name in re.findall(r"^((?:FAIL|SKIP) ([\w*-]+).*)$", text, re.M)}


def worst_cases(scenario):
    """Return {program: {case: state}}. One program can run several times."""
    result = {}
    for program in scenario["programs"]:
        cases = result.setdefault(program["name"], {})
        for case, state in program["cases"].items():
            cases[case] = min(state, cases.get(case, state), key=("FAIL", "SKIP", "PASS").index)
    return result


def judge(scenario, baseline):
    """Set the verdict, the reason, the problems and the known failures of a scenario.

    With a baseline, only what got worse counts: some feature level 11_0 cases fail by design.
    """
    baseline = baseline or {}
    empty = {"findings": [], "cases": {}}
    before = baseline.get(scenario["name"], empty)
    # For what the baseline did not run in this scenario: a case that fails with the same gates
    # and without the values of the scenario is not new.
    base = baseline.get("gates-on" if scenario["gates"] == "on" else "default-gates", empty)
    problems, known = [], []
    verdict, reason = "pass", "no new failure"
    for finding, detail in scenario["findings"].items():
        (known if finding in before["findings"] else problems).append(finding + detail)
    for program in scenario["programs"]:
        name, cases = program["name"], program["cases"]
        if program["outcome"] != "finished":
            if verdict == "pass":
                verdict = program["outcome"] if program["outcome"] in EXIT_CODES else "fail"
                reason = f"{name}: {program['detail']}"
            problems.append(f"{name}: {program['detail']}")
        elif "PASS" not in cases.values():
            problems.append(f"{name}: no case passed")
        for case, state in cases.items():
            line = f"{name}: " + program["lines"].get(case, f"{state} {case}")
            old = before["cases"].get(name, {}).get(case)
            if old is None and base["cases"].get(name, {}).get(case) == "FAIL":
                old = "FAIL"
            if state == "FAIL" and old == "FAIL":
                known.append(line)
            elif state == "FAIL":
                problems.append(line)
            elif state == "SKIP" and old == "PASS":
                problems.append(line + " (passed in the baseline)")
            elif state == "SKIP" and case in program["args"]:
                (known if old == "SKIP" else problems).append(
                    line + " (the scenario names this case)")
    if problems and verdict == "pass":
        verdict, reason = "fail", f"{len(problems)} problems"
    scenario.update(verdict=verdict, reason=reason, problems=problems, known=known)


def overall(scenarios):
    ran = [item for item in scenarios if item["verdict"] != "not run"]
    bad = [item for item in ran if item["verdict"] != "pass"]
    if not ran:
        return "error", "no test ran"
    if not bad:
        return "pass", f"no new failure in {len(ran)} scenarios"
    worst = min(bad, key=lambda item: VERDICTS.index(item["verdict"]))
    return worst["verdict"], (f"{len(bad)} of {len(scenarios)} scenarios failed: "
                              f"{worst['name']}: {worst['reason']}")


def summary(result):
    lines = [f"PS4 GPU tests: {result['verdict'].upper()} - {result['reason']}",
             f"Console: {result['console']}"]
    for scenario in result["scenarios"]:
        lines += ["", f"{scenario['verdict'].upper()} {scenario['name']}: {scenario['reason']}"]
        for program in scenario["programs"]:
            states = list(program["cases"].values())
            lines.append(f"  {program['name']:17} {states.count('PASS'):4} passed "
                         f"{states.count('FAIL'):4} failed {states.count('SKIP'):4} skipped  "
                         f"{program['detail']}")
        for title, key in (("Problems", "problems"),
                           ("Failures that the baseline has too", "known"),
                           ("Reported lines", "notes")):
            if scenario[key]:
                lines += [f"  {title}:", *(f"    {line}" for line in scenario[key])]
        skips = {f"{program['name']}: {line}": None for program in scenario["programs"]
                 for line in program["lines"].values()
                 if line.startswith("SKIP ") and "driver gate off" not in line}
        if skips:
            lines += ["  Skipped, and not because of a driver gate:",
                      *(f"    {line}" for line in skips)]
    if result["left_out"]:
        lines += ["", "Left out: " + " ".join(result["left_out"])]
    if not result["compared"]:
        lines += ["", "No baseline: every failure counts."]
    return "\n".join(lines) + "\n"


# --------------------------------------------------------------- session ----


class Session:
    def __init__(self, console, files, output, *, skip=(), keep=False, baseline=None):
        self.console = console
        self.new = files
        self.output = output
        self.skip = list(skip)
        self.keep = keep
        self.baseline = baseline
        self.programs = test_programs(files)
        self.targets = {}
        self.changed = []
        self.old = {}
        self.uploaded = set()
        self.booted = False     # the console has run the tested drivers
        self.returning = False  # the next boot has the previous drivers
        self.boot = ""
        self.boot_log = ""      # of the time before the last restart
        self.state = "not changed"

    # ---- small remote operations

    def query(self, key, value=None):
        """Return the output of reg query, or None if the key or value does not exist."""
        command = f'reg query "{key}"' + (f" /v {value}" if value else "")
        # An echo tells a missing value from a broken connection.
        output = self.console.remote_cmd(f"{command} 2>nul || echo @@missing")
        return None if "@@missing" in output else output

    @staticmethod
    def values(output):
        return {name.lower(): (kind.upper(), data.strip()) for name, kind, data in
                re.findall(r"^\s+(\S+)\s+(REG_(?:(?:EXPAND_)?SZ|DWORD))\s+(.+?)\s*$",
                           output or "", re.M)}

    def hashes(self, paths):
        """Hash remote files; None stands for a missing file."""
        script = self.output / "hash.cmd"
        lines = ["@echo off"]
        for index, path in enumerate(paths):
            lines += [f"echo @@{index}", f'if exist "{path}" certutil -hashfile "{path}" SHA256']
        script.write_bytes(("\r\n".join([*lines, "echo @@end"]) + "\r\n").encode("ascii"))
        self.console.remote_cmd(f'if not exist "{STAGE}" mkdir "{STAGE}"')
        self.put([(script, STAGE + r"\hash.cmd")])
        output = self.console.remote_cmd(f'"{STAGE}\\hash.cmd"', timeout=600)
        require("@@end" in output, "the console did not finish hashing its files")
        parts = re.split(r"^@@(\d+)\s*$", output, flags=re.M)
        found = {}
        for index, text in zip(parts[1::2], parts[2::2]):
            match = re.search(r"^\s*([0-9a-fA-F]{64})\s*$", text, re.M)
            found[paths[int(index)]] = match[1].lower() if match else None
        require(set(found) == set(paths), "incomplete hash report from the console")
        return found

    def put(self, pairs):
        self.console.sftp_batch(
            [f"put {CONSOLE.quote_sftp(local.as_posix())} "
             f"{CONSOLE.quote_sftp(self.console.sftp_path(remote))}" for local, remote in pairs])

    def get(self, pairs):
        self.console.sftp_batch(
            [f"get {CONSOLE.quote_sftp(self.console.sftp_path(remote))} "
             f"{CONSOLE.quote_sftp(local.as_posix())}" for remote, local in pairs], timeout=1800)

    def save_log(self, command, name):
        try:
            text = self.console.remote_cmd(command, timeout=180)
        except FAILURES as error:
            text = f"{command} unavailable: {describe(error)}\n"
        (self.output / name).write_text(text, encoding="utf-8")
        return text

    # ---- driver exchange

    def arm(self, name, files):
        """Make files the ones that the next boot uses.

        The kernel loads drivers before the queued renames run, so their ImagePath points to a
        second copy until restore_image_paths(). Unlike the queued file that copy stays, so the
        set is complete on every boot, not only on the first.
        """
        changed = [path for path in self.changed if path in files]
        if not changed:
            return
        folder = f"{STAGE}\\{name}"
        queued = {path: folder + "\\queue\\" + path.replace("/", "\\") for path in changed}
        drivers = {}
        if any(path.endswith(".sys") for path in changed):
            # All of them, because one driver may import another from its own folder.
            drivers = {path: f"{folder}\\load\\{PurePosixPath(path).name}"
                       for path in files if path.endswith(".sys")}
        if name not in self.uploaded:
            self.upload(name, files, queued, drivers)
        output = self.console.remote_cmd(f'ps4liveupdate queue "{folder}\\pairs.txt"')
        require(f"QUEUE_READY entries={len(changed)}" in output,
                f"the console did not queue the files:\n{output}")
        for path, remote in drivers.items():
            service = PurePosixPath(path).stem.lower()
            original = self.values(self.query(f"{SERVICES}\\{service}", "ImagePath"))
            if "imagepath" not in original:
                continue  # loaded by the import of another driver
            kind, value = original["imagepath"]
            if "%" in value:  # cmd.exe would expand it
                value = CONSOLE.nt_image_path(CONSOLE.normalize_service_image_path(value))
            self.console.remote_cmd(f'reg add "{SAVED}" /v {service} /t {kind} /d "{value}" /f')
            self.console.remote_cmd(f'reg add "{SERVICES}\\{service}" /v ImagePath /t {kind} '
                                    f'/d "{CONSOLE.nt_image_path(remote)}" /f')

    def upload(self, name, files, queued, drivers):
        folder = f"{STAGE}\\{name}"
        folders = sorted({str(PureWindowsPath(path).parent)
                          for path in [*queued.values(), *drivers.values()]})
        self.console.remote_cmd(f'if exist "{folder}" rd /s /q "{folder}"')
        self.console.remote_cmd(" && ".join(f'mkdir "{path}"' for path in folders))
        copies = [(files[path], remote) for path, remote in [*queued.items(), *drivers.items()]]
        self.put(copies)
        hashes = self.hashes([remote for _, remote in copies])
        for local, remote in copies:
            require(hashes[remote] == digest(local.read_bytes()), f"damaged upload: {remote}")
        pairs = self.output / f"pairs-{name}.txt"
        pairs.write_bytes("".join(f"{remote}\t{self.targets[path]}\r\n"
                                  for path, remote in queued.items()).encode("ascii"))
        self.put([(pairs, folder + r"\pairs.txt")])
        self.uploaded.add(name)

    def restore_image_paths(self):
        saved = self.query(SAVED)
        if saved is None:
            return
        for service, (kind, value) in self.values(saved).items():
            self.console.remote_cmd(f'reg add "{SERVICES}\\{service}" /v ImagePath /t {kind} '
                                    f'/d "{value}" /f')
        self.console.remote_cmd(f'reg delete "{SAVED}" /f')

    def set_gates(self, state):
        """Open the gates for one boot ("on") or close them ("off"). Always flush the registry."""
        output = self.console.remote_cmd(f'"{STAGE}\\gates.exe" -gates {state}'.rstrip())
        require("error" not in output.lower(), f"cannot switch the driver gates:\n{output}")
        return output

    def cancel_queue(self):
        """Keep the installed files at the next boot."""
        self.restore_image_paths()
        if self.query(*RENAMES) is not None:
            self.console.remote_cmd(f'reg delete "{RENAMES[0]}" /v {RENAMES[1]} /f')

    def disarm(self):
        """Undo arm() and set_values() on a console that did not restart."""
        self.cancel_queue()
        self.close_gates()

    def close_gates(self, *, user_mode=True):
        """Also undo set_values(), and only then: closing deletes the values of all gates."""
        self.set_gates("off")
        self.restore_values(user_mode=user_mode)
        self.set_gates("")  # flushes

    # ---- registry values of a scenario

    def set_values(self, scenario):
        """Set the gates and values for the next boot, and save what they replace."""
        keys = {"service": PARAMETERS}
        if scenario["registry"].get("class"):
            # The program finds the key of the display adapter and prints it.
            output = self.set_gates("")
            match = re.search(r"^Driver key: (HKLM\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
                              r"\{[0-9A-Fa-f-]+\}\\\d{4})\s*$", output, re.M)
            require(match, f"no key of the display driver:\n{output}")
            keys["class"] = match[1]
            scenario["class_key"] = match[1]
        values = [(scope, keys[scope], name, data)
                  for scope, items in scenario["registry"].items() for name, data in items.items()]
        for scope, key, name, _ in values:
            present, data = self.query(key, name), "absent"
            if present is not None:
                kind, data = self.values(present).get(name.lower(), ("", ""))
                require(kind == "REG_DWORD", f"{name} is no REG_DWORD on the console")
                data = int(data, 0)
            self.console.remote_cmd(
                f'reg add "{SAVED_VALUES}" /v {scope}.{name} /t REG_SZ '
                f'/d "{data} {key}" /f')
        # "off" keeps a 0 that the driver left behind for a probe that hung. Going through
        # "on" removes it too, so that an earlier build cannot close a path of this one.
        for state in {"default": ("on", "off")}.get(scenario["gates"], (scenario["gates"],)):
            self.set_gates(state)
        for _, key, name, data in values:
            self.console.remote_cmd(f'reg add "{key}" /v {name} /t REG_DWORD /d {data} /f')

    def restore_values(self, *, user_mode=True):
        """Undo set_values(), but not the gates. Programs read Umd* values when they start."""
        for entry, (_, saved) in self.values(self.query(SAVED_VALUES)).items():
            name = entry.split(".")[-1]
            if name.startswith("umd") and not user_mode:
                continue
            match = re.fullmatch(r"(absent|\d+) (HKLM\\SYSTEM\\CurrentControlSet\\.+)", saved)
            require(match, f"damaged {SAVED_VALUES}")
            if match[1] != "absent":
                self.console.remote_cmd(
                    f'reg add "{match[2]}" /v {name} /t REG_DWORD /d {match[1]} /f')
            elif self.query(match[2], name) is not None:  # the driver deletes some values itself
                self.console.remote_cmd(f'reg delete "{match[2]}" /v {name} /f')
            self.console.remote_cmd(f'reg delete "{SAVED_VALUES}" /v {entry} /f')

    def save_driver_key(self):
        """Keep what the driver wrote to its key, such as WddmGpuVaProbeLast, after a lost start."""
        for _, saved in self.values(self.query(SAVED_VALUES)).values():
            key = saved.split(" ", 1)[-1]
            if "\\Control\\Class\\" in key:
                print("driver key after the lost start:\n"
                      + self.save_log(f'reg query "{key}"', "driver-key.txt"), flush=True)
                return

    # ---- the steps of a session

    def preflight(self):
        """Raise Blocked unless the console can restart warm from a clean state."""
        try:
            self.console.check_help()
            pending = self.query(*RENAMES)
            if pending is not None:
                require(STAGE.lower() in pending.lower(),
                        "another update waits for a restart of the console")
                # An earlier session was cut off here. Its restart brings the old drivers back.
                self.console.warmboot()
            self.restore_image_paths()
            self.save_driver_key()
            self.restore_values()
            self.console.check_no_pending_gpu()
            self.console.check_warmboot()
        except FAILURES as error:
            raise Blocked(describe(error)) from error

    def compare(self):
        """Compare the package with the installed files, and save a copy of these."""
        for path in self.new:
            self.targets[path] = "C:\\" + path.replace("/", "\\")
            if path.endswith(".sys"):
                service = PurePosixPath(path).stem
                value = self.values(self.query(f"{SERVICES}\\{service}", "ImagePath"))
                if "imagepath" in value:
                    self.targets[path] = CONSOLE.normalize_service_image_path(
                        value["imagepath"][1])
        installed = self.hashes(list(self.targets.values()))
        self.before = {path: installed[self.targets[path]] for path in self.new}
        self.after = {path: digest(local.read_bytes()) for path, local in self.new.items()}
        missing = [path for path, value in self.before.items() if value is None]
        # An older image may lack a test program. Nothing can have an absent file open.
        require(all(path.endswith("test.exe") for path in missing),
                "the console lacks files that its image should have: " + ", ".join(missing))
        self.changed = [path for path in self.new
                        if self.before[path] and self.before[path] != self.after[path]]
        self.old = {path: self.output / "previous" / path
                    for path in self.new if self.before[path]}
        for local in self.old.values():
            local.parent.mkdir(parents=True, exist_ok=True)
        self.get([(self.targets[path], local) for path, local in self.old.items()])
        for path, local in self.old.items():
            require(digest(local.read_bytes()) == self.before[path],
                    f"damaged copy of the installed {path}")
        uploads = [(self.new[path], self.targets[path]) for path in missing]
        if D3D11TEST in self.new:
            # RunOnce closes the gates with this copy at the logon, so it must not be queued.
            uploads.append((self.new[D3D11TEST], STAGE + r"\gates.exe"))
        self.put(uploads)

    def start(self, scenario):
        """Restart the console with the tested drivers and the registry of a scenario."""
        try:
            if self.booted:
                self.returning = False
                self.cancel_queue()
            else:
                self.arm("new", self.new)
            self.set_values(scenario)
            self.console.remote_cmd(f'del /q "{UMD_LOGS[0]}\\{UMD_LOGS[1]}" 2>nul & exit /b 0')
            self.boot_log = self.save_log("boot-log", "lastboot-before-restart.log")
            self.console.warmboot()
        except CONSOLE.ConsoleLost:
            self.booted = True
            raise
        except FAILURES as error:
            try:
                if self.booted:
                    self.prepare_return()
                else:
                    self.disarm()
            except FAILURES as second:
                raise CONSOLE.ConsoleLost(
                    f"{describe(error)}\nUndoing the update failed: {describe(second)}") from error
            raise
        self.booted, self.boot = True, ""
        self.boot = self.console.mark_boot()

    def prepare_return(self):
        """From here on every boot, also one after a crash, has the old drivers."""
        self.restore_image_paths()
        try:
            if not self.keep:
                self.arm("old", self.old)
            self.close_gates(user_mode=False)
        except FAILURES:
            self.disarm()  # rather the tested drivers than a mixture
            raise
        self.returning = True

    def run_program(self, folder, name, arch, args):
        """Run one test program and stop it when it stays silent."""
        label = f"{name}-{arch}"
        number = 1 + len(list(folder.glob(f"{label}*.log")))
        output = folder / (f"{label}-{number}.log" if number > 1 else f"{label}.log")
        remote_log = f"C:\\PS4-Tests\\{label}.log"
        # The programs append. Their own log survives a lost connection, unlike the output.
        self.console.remote_cmd(
            f'if exist "{remote_log}" move /y "{remote_log}" "{remote_log}.old"')
        command = " ".join(["C:\\" + self.programs[name][arch].replace("/", "\\"), *args])
        if name in LAST:
            command += "".join(f" -skip {case}" for case in self.skip)
        detail = None
        # The first value of an option wins, and a busy console may answer late.
        ssh = ["ssh", "-o", "ServerAliveInterval=10", "-o", "ServerAliveCountMax=6",
               *self.console.ssh[1:], command]
        with output.open("wb") as stream, subprocess.Popen(
                ssh, stdin=subprocess.DEVNULL, stdout=stream,
                stderr=subprocess.STDOUT) as process:
            start = last = time.monotonic()
            size = 0
            while process.poll() is None:
                time.sleep(1)
                now = time.monotonic()
                if output.stat().st_size != size:
                    size, last = output.stat().st_size, now
                if now - last > SILENCE_LIMIT:
                    detail = f"no output for {SILENCE_LIMIT} s"
                elif now - start > PROGRAM_LIMIT:
                    detail = f"not finished after {PROGRAM_LIMIT // 60} minutes"
                if detail:
                    process.kill()
                    break
        code = process.returncode
        text = output.read_text(encoding="utf-8", errors="replace")
        if detail or code == 255:
            try:
                self.console.remote_cmd(f"taskkill /f /im {name}.exe 2>nul & exit /b 0")
                own = output.with_name(f"{output.stem}-console.log")
                self.get([(remote_log, own)])
                own = own.read_text(encoding="utf-8", errors="replace")
                text = own if len(own) > len(text) else text
            except FAILURES:
                pass  # finish() finds out what became of the console
        # An old disk has a d3d11.dll without class linkage; those cases then test nothing.
        text = re.sub(r"^SKIP (?=\S+ .*has no class linkage)", "FAIL ", text, flags=re.M)
        running = re.findall(r"^RUN\s+(\S+)", text, re.M)
        cases = parse_cases(text)
        where = f" in {running[-1]}" if running and running[-1] not in cases else ""
        if detail:
            outcome = "hang"
        elif code == 255:
            outcome, detail = "lost", "the connection broke"
        elif code == 3 or HANG.search(text):
            outcome, detail = "hang", "the GPU hung"
            last_failure = [line for line in case_lines(text).values() if HANG.search(line)]
            where = f" ({last_failure[-1]})" if last_failure else where
        elif code not in (0, 1):
            outcome, detail = "fail", f"exit code {code}"
        elif not re.search(DRIVER_IN_USE.get(name, ""), text):
            outcome, detail = "fail", "the PS4 driver was not in use"
        else:
            outcome, detail, where = "finished", f"exit code {code}", ""
        return {"name": label, "args": args, "exit_code": code, "outcome": outcome,
                "detail": detail + where, "cases": cases, "lines": case_lines(text)}

    def check_installed(self, expected, when):
        installed = self.hashes([self.targets[path] for path in self.changed])
        wrong = [path for path in self.changed if installed[self.targets[path]] != expected[path]]
        require(not wrong, f"unexpected files after {when}: " + ", ".join(wrong))

    def test(self, scenario, folder):
        """Run the programs of a scenario and check the logs of this boot."""
        name = folder.relative_to(self.output).as_posix()
        before = self.save_log("ps4ctl gpu state", f"{name}/gpu-state-before.txt")
        runs = scenario["run"]
        if runs is None:
            runs = [{"program": program} for program in self.programs]
        if scenario["wait"]:
            time.sleep(scenario["wait"])
        findings = scenario["findings"]
        for program, arch, args in [(run["program"], arch, run.get("args", [])) for run in runs
                                    for arch in self.programs[run["program"]]
                                    if (run.get("arch") or arch) == arch]:
            print(f"  {program}-{arch} {' '.join(args)}", flush=True)
            scenario["programs"].append(self.run_program(folder, program, arch, args))
            if scenario["programs"][-1]["outcome"] in ("hang", "lost"):
                break  # more hangs within a minute end in a blue screen
        outputs = "\n".join(path.read_text(encoding="utf-8", errors="replace")
                            for path in sorted(folder.glob("*.log")))
        after = self.save_log("ps4ctl gpu state", f"{name}/gpu-state-after.txt")
        log = self.save_log("gpu-log", f"{name}/ps4gpu.log")
        boot_log = self.save_log("boot-log", f"{name}/lastboot.log")
        if self.boot_log and boot_log.startswith(self.boot_log):
            boot_log = boot_log[len(self.boot_log):]  # the kernel went on with the same file
        if scenario.get("class_key"):
            self.save_log(f'reg query "{scenario["class_key"]}"', f"{name}/driver-key.txt")
        self.get_user_mode_logs(folder)
        expect, forbid, report = scenario["expect"], scenario["forbid"], scenario["report"]
        stable = [rule["pattern"] for rule in scenario["stable"]]
        gpu_lines = search_lines([*expect, *forbid, *report, *stable], log)
        boot_lines = search_lines([*forbid, *report], boot_log)
        output_lines = search_lines(scenario["expect_output"], outputs)
        for source, lines, patterns in (("ps4gpu.log", gpu_lines, expect),
                                        ("the output", output_lines, scenario["expect_output"])):
            for pattern in patterns:
                if not lines[pattern]:
                    findings[f"{source} has no line with {pattern}"] = ""
        for source, lines in (("ps4gpu.log", gpu_lines), ("lastboot.log", boot_lines)):
            for pattern in forbid:
                if lines[pattern]:
                    findings[f"{source} has a line with {pattern}"] = f": {lines[pattern][0][0]}"
            for pattern in report:
                found = lines[pattern]
                scenario["notes"] += [f"{source}: {line}" for line, _ in found[:10]]
                if len(found) > 10:
                    scenario["notes"].append(f"{source}: {len(found) - 10} more with {pattern}")
        for rule in scenario["stable"]:
            self.compare_repetitions(scenario, rule, gpu_lines[rule["pattern"]])
        if not scenario["allow_reset"]:
            old, new = (dict(COUNTERS.findall(state)) for state in (before, after))
            for counter in COUNTER_NAMES:
                if counter not in old or counter not in new:
                    findings[f"'ps4ctl gpu state' did not show {counter}="] = ""
                elif int(new[counter]) > int(old[counter]):
                    findings[f"{counter}= of 'ps4ctl gpu state' grew"] = f" to {new[counter]}"

    @staticmethod
    def compare_repetitions(scenario, rule, lines):
        """Compare the number in the last matching line with those of the earlier repetitions."""
        pattern = rule["pattern"]
        try:
            number = float(lines[-1][1])
            require(math.isfinite(number), "no number")
        except (IndexError, TypeError, ValueError):
            scenario["findings"][f"ps4gpu.log has no number for {pattern}"] = ""
            return
        numbers = scenario["numbers"].setdefault(pattern, [])
        numbers.append(number)
        if max(numbers) - min(numbers) > rule["tolerance"] * max(map(abs, numbers)):
            scenario["findings"][f"the number of {pattern} changes between repetitions"] = \
                ": " + ", ".join(f"{number:.15g}" for number in numbers)

    def get_user_mode_logs(self, folder):
        try:
            names = self.console.remote_cmd(
                f'dir /b "{UMD_LOGS[0]}\\{UMD_LOGS[1]}" 2>nul & exit /b 0').split()
            names = [name for name in names if re.fullmatch(r"ps4umd-[\w-]+\.log", name)]
            if names:
                self.get([(f"{UMD_LOGS[0]}\\{name}", folder / name) for name in names])
        except FAILURES as error:
            print(f"no ps4umd logs: {describe(error)}", flush=True)

    def run_scenario(self, scenario, number):
        """Run all repetitions. Return why no other scenario can follow, or None."""
        folder = re.sub(r"[^A-Za-z0-9]+", "-", scenario["name"])[:40].strip("-")
        for repetition in range(1, scenario["repeat"] + 1):
            print(f"scenario {scenario['name']}, run {repetition} of {scenario['repeat']}",
                  flush=True)
            path = self.output / f"{number:02}-{folder}"
            if scenario["repeat"] > 1:
                path /= str(repetition)
            path.mkdir(parents=True)
            try:
                self.console.check_no_pending_gpu()
                self.console.check_warmboot()
            except FAILURES as error:
                scenario["reason"] = "the console cannot restart warm: " \
                    + describe(error).splitlines()[0]
                if repetition > 1:
                    scenario["verdict"] = "error"
                return scenario["reason"]
            stop = None
            try:
                self.start(scenario)
                self.prepare_return()
                self.check_installed(self.after, "the restart")
                self.test(scenario, path)
                if self.restarted():
                    stop = "the console restarted by itself"
                    scenario["findings"][stop] = ""
                else:
                    self.restore_values()
            except CONSOLE.ConsoleLost:
                raise
            except FAILURES as error:
                stop = describe(error)
            judge(scenario, self.baseline)
            if stop and scenario["verdict"] in ("pass", "fail"):
                scenario.update(verdict="error", reason=stop)
            if stop or scenario["verdict"] != "pass":
                return stop
        return None

    def restarted(self):
        """Tell if the console restarted by itself. Waits for a short network failure."""
        for attempt in range(12):
            try:
                return self.boot not in (self.query(CONSOLE.BOOT_KEY) or "")
            except FAILURES:
                if attempt == 11:
                    raise
                time.sleep(5)

    def finish(self):
        """Return the console to its previous state."""
        try:
            restarted = self.restarted()
            self.restore_values()
            if not restarted:
                if not self.returning and not self.keep:
                    try:
                        self.prepare_return()
                    except FAILURES:
                        pass  # the tested drivers stay
                self.console.warmboot()
            self.restore_image_paths()
            final = self.after if self.keep or not self.returning else self.before
            self.check_installed(final, "the last restart")
            self.console.remote_cmd(f'rd /s /q "{STAGE}"')
            self.state = ("ready, with the tested drivers" if final is self.after
                          else "ready, with its previous drivers")
            if restarted:
                self.state += "; it had restarted by itself during the tests"
        except FAILURES as error:
            self.state = "NEEDS A START BY HAND: " + describe(error)
            if self.returning and not self.keep:
                self.state += "\nThat start brings the previous drivers back."

    def restore(self):
        """Install files that an earlier session replaced. The GPU may be out of order."""
        self.console.check_help()
        require(self.query(*RENAMES) is None, "start the console by hand first")
        self.restore_image_paths()
        self.save_driver_key()
        self.compare()
        try:
            self.arm("new", self.new)
            if D3D11TEST in self.new:
                self.close_gates()
            else:
                self.restore_values()
        except FAILURES:
            self.disarm()
            raise
        self.keep = True
        self.boot = self.console.mark_boot()
        self.finish()

    def run(self, plan):
        """Run the scenarios. Return (verdict, reason) if that could not even start, else None."""
        try:
            self.preflight()
        except Blocked as error:
            return "blocked", str(error)
        try:
            self.compare()
        except FAILURES as error:
            return "error", describe(error)
        stop, verdicts = None, {}
        for number, scenario in enumerate(plan, 1):
            absent = [f"{run['program']} {run.get('arch') or ''}".strip()
                      for run in scenario["run"] or ()
                      if run["program"] not in self.programs or
                      run.get("arch") not in (None, *self.programs[run["program"]])]
            if stop:
                scenario["reason"] = stop
            elif scenario["after"] and verdicts[scenario["after"]] != "pass":
                scenario["reason"] = f"{scenario['after']} did not pass"
            elif absent:
                scenario["reason"] = f"this build has no {absent[0]}"
            else:
                try:
                    stop = self.run_scenario(scenario, number)
                except CONSOLE.ConsoleLost as error:
                    stop = describe(error)
                    scenario.update(verdict="lost", reason=stop)
                    self.state = LEFT_BEHIND
                if stop and not self.booted and self.state != LEFT_BEHIND:
                    return "error", stop
            verdicts[scenario["name"]] = scenario["verdict"]
        if self.booted and self.state != LEFT_BEHIND:
            self.finish()
        if overall(plan)[0] == "pass" and (stop or not self.state.startswith("ready")):
            return "error", stop or self.state  # the tests passed, but the driver did not stop
        return None


def run_session(address, package, output, *, ssh_config, baseline=None, skip=(),
                only=(), changed=None, scenarios=None, keep=False):
    """Run a session, write results.json and summary.txt to output, and return the results."""
    output.mkdir(parents=True)
    left_out = list(skip)
    for case in left_out:
        require(re.fullmatch(r"\w+\*?", case), f"not a case name: {case}")
    files, sources = load_package(package, output / "package")
    if scenarios:
        sources = {path.name: path.read_bytes() for path in scenarios.glob("*.json")}
    plan = load_scenarios(sources, changed=changed, only=only)
    for scenario in plan:
        scenario.update(verdict="not run", reason="", programs=[], findings={}, problems=[],
                        known=[], notes=[], numbers={})
    print("scenarios: " + ", ".join(scenario["name"] for scenario in plan), flush=True)
    session = Session(CONSOLE.Console(address, ssh_config), files, output,
                      skip=left_out, keep=keep, baseline=baseline)
    verdict, reason = session.run(plan) or overall(plan)
    result = {"verdict": verdict, "reason": reason, "console": session.state,
              "left_behind": session.state == LEFT_BEHIND or (
                  session.booted and not session.returning and not keep),
              "scenarios": plan,
              "left_out": left_out, "compared": baseline is not None,
              "files": {path: digest(local.read_bytes()) for path, local in session.new.items()}}
    (output / "results.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    (output / "summary.txt").write_text(summary(result), encoding="utf-8")
    shutil.rmtree(output / "package")
    return result


def restore_session(address, previous, output, *, ssh_config):
    """Return the state of the console after installing the files saved in previous."""
    output.mkdir(parents=True)
    found = [path.relative_to(previous).as_posix() for path in previous.rglob("*.*")]
    files = {path: previous / path for path in sorted(found)
             if path in gpu_files() or PROGRAM_PATH.fullmatch(path)}
    require(files, f"no saved drivers in {previous}")
    session = Session(CONSOLE.Console(address, ssh_config), files, output)
    session.restore()
    return session.state


def read_baseline(path):
    """Return the cases and findings of an earlier results.json by scenario."""
    result = {}
    for item in json.loads(path.read_text(encoding="utf-8"))["scenarios"]:
        if item["verdict"] != "not run":
            # A program that broke off, or ran without the driver, says nothing about its cases.
            finished = [program for program in item["programs"]
                        if program["outcome"] == "finished"]
            result[item["name"]] = {"cases": worst_cases({"programs": finished}),
                                    "findings": list(item["findings"])}
    return result


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="Exit code: 0 pass, 1 failures, 2 not tested, 3 hang or lost console.")
    parser.add_argument("--console", required=True, help="PS4 IPv4 address")
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--restore", type=Path, metavar="PREVIOUS",
                        help="only install the files of this folder of an earlier session")
    source.add_argument("--package", type=Path,
                        help="ps4-drivers-<commit> ZIP, or the folder that ps4nt.py build-drivers prints")
    parser.add_argument("--ssh-config", type=Path,
                        default=Path("~/.ssh/ps4-libernt/build-config").expanduser())
    parser.add_argument("--output", type=Path, help="new folder for logs and results")
    parser.add_argument("--baseline", type=Path,
                        help="results.json of an earlier run; its failures do not count")
    parser.add_argument("--skip", action="append", default=[], metavar="CASE",
                        help="leave out a case, suite or prefix* of "
                             + " or ".join(LAST) + "; repeatable")
    parser.add_argument("--only", action="append", default=[], metavar="SCENARIO",
                        help="run only this scenario and those that it comes after; repeatable")
    parser.add_argument("--scenarios", type=Path, metavar="FOLDER",
                        help="use the scenario files of this folder instead of the package's")
    parser.add_argument("--keep", action="store_true",
                        help="leave the tested drivers installed")
    args = parser.parse_args()
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    output = (args.output or ROOT / "out/gpu-sessions" / stamp).resolve()
    if args.restore:
        state = restore_session(args.console, args.restore, output, ssh_config=args.ssh_config)
        print(state)
        return 0 if state.startswith("ready") else 3
    result = run_session(
        args.console, args.package, output, ssh_config=args.ssh_config,
        baseline=read_baseline(args.baseline) if args.baseline else None,
        skip=args.skip, only=args.only, scenarios=args.scenarios,
        keep=args.keep)
    print(summary(result), end="")
    print(f"logs: {output}")
    return EXIT_CODES[result["verdict"]]


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (*FAILURES, KeyError, zipfile.BadZipFile) as error:
        raise SystemExit(f"error: {describe(error)}")
