#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Test one GPU driver build on a PS4 without touching the console.

Installs the driver package over SSH, opens the driver gates, restarts LiberNT warm, runs
ps4d3d9test and ps4d3d11test as x64 and x86, and collects the logs. Before the first test the
previous drivers are queued for the next boot, so the console returns to them whatever happens.
See docs/testing/gpu-automation.md.
"""

import argparse
import datetime
import hashlib
import importlib.util
import json
from pathlib import Path, PurePosixPath, PureWindowsPath
import re
import shutil
import subprocess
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
RENAMES = (r"HKLM\SYSTEM\CurrentControlSet\Control\Session Manager",
           "PendingFileRenameOperations")
# ps4ctl shares the escape ABI of ps4gpu.sys, and the warm restart depends on it.
EXTRA_COMPONENTS = ("ps4ctl", "ps4videocaps", "ps4d3d9test", "ps4d3d11test")
SYSTEM32, SYSWOW64 = "Windows/System32", "Windows/SysWOW64"
D3D11TEST = SYSTEM32 + "/ps4d3d11test.exe"
PROGRAMS = [(name, arch, f"{folder}/{name}.exe") for name in ("ps4d3d9test", "ps4d3d11test")
            for arch, folder in (("x64", SYSTEM32), ("x86", SYSWOW64))]
# docs/testing/hardware.md asks to run these one by one: wide hull shaders have hung a PS4 Slim,
# and no console has confirmed the fix.
RISKY_CASES = ("tess_scratch", "tess_scratch_hs", "tess_hs_128", "tess_hs_192", "tess_hs_224",
               "tess_hs_240", "tess_hs_252", "tess_hs_wide", "tess_hs_wide_scratch")
HANG = re.compile(r"^FAIL .*(?:: hang, no progress|: GPU timeout)|^Stopped after two GPU timeouts",
                  re.M)
# The programs stop a hung case after 60 s themselves; no output for longer means they cannot.
SILENCE_LIMIT, PROGRAM_LIMIT = 180, 45 * 60
EXIT_CODES = {"pass": 0, "fail": 1, "blocked": 2, "error": 2, "hang": 3, "lost": 3}
# With the gates open this case has to run: its skip means that GPU timestamps silently fell back
# to the clock of the CPU.
GATED_CASE, GATED_REASON = "query_timestamps_gpu", "the gates are open, but GfxTimestampProbe did not run"
FAILURES = (OSError, ValueError, subprocess.SubprocessError)


class Blocked(ValueError):
    """The console is not ready. Nothing was changed on it."""


def digest(data):
    return hashlib.sha256(data).hexdigest()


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


def load_package(source, destination):
    """Copy the GPU files of a package folder, or of a ZIP from GitHub, to destination."""
    if source.is_dir():
        read = lambda name: (source / name).read_bytes()
    else:
        archive = zipfile.ZipFile(source)
        manifests = [name for name in archive.namelist()
                     if PurePosixPath(name).name == "manifest.json"]
        require(len(manifests) == 1, f"{source} is not a driver package")
        prefix = manifests[0].removesuffix("manifest.json")
        read = lambda name: archive.read(prefix + name)
    hashes = {item["path"]: item["sha256"] for item in json.loads(read("manifest.json"))["files"]}
    files = {}
    for path in gpu_files():
        require(path in hashes, f"the driver package has no {path}")
        data = read(path)
        require(digest(data) == hashes[path], f"damaged driver package: {path}")
        files[path] = destination / path
        files[path].parent.mkdir(parents=True, exist_ok=True)
        files[path].write_bytes(data)
    return files


# --------------------------------------------------------------- results ----


def parse_cases(text):
    return {name: state for state, name in re.findall(r"^(PASS|FAIL|SKIP) ([\w*-]+)", text, re.M)}


def failure_lines(text):
    return {name: line.strip() for line, name in re.findall(r"^(FAIL ([\w*-]+).*)$", text, re.M)}


def skip_lines(text):
    """Skips that no closed driver gate explains, such as a missing desktop."""
    return [line.strip() for line in re.findall(r"^SKIP .*$", text, re.M)
            if "driver gate off" not in line]


def judge(programs, baseline):
    """Return (verdict, reason, problems, known failures).

    With a baseline, only what got worse counts: some feature level 11_0 cases fail by design.
    """
    problems, known, reason = [], [], ""
    verdict = "pass"
    for program in programs:
        name, cases = program["name"], program["cases"]
        before = (baseline or {}).get(name, {})
        if program["outcome"] != "finished":
            if verdict == "pass":
                verdict = program["outcome"] if program["outcome"] in EXIT_CODES else "fail"
                reason = f"{name}: {program['detail']}"
            problems.append(f"{name}: {program['detail']}")
        elif "PASS" not in cases.values():
            problems.append(f"{name}: no case passed")
        for case, state in cases.items():
            line = f"{name}: " + program["failures"].get(case, f"{state} {case}")
            if state == "FAIL" and before.get(case) == "FAIL":
                known.append(line)
            elif state == "FAIL":
                problems.append(line)
            elif state == "SKIP" and before.get(case) == "PASS":
                problems.append(line + " (passed in the baseline)")
    if problems and verdict == "pass":
        verdict, reason = "fail", f"{len(problems)} problems"
    if not programs:
        verdict, reason = "error", "no test ran"
    return verdict, reason or "no new failure", problems, known


def summary(result):
    lines = [f"PS4 GPU tests: {result['verdict'].upper()} - {result['reason']}",
             f"Console: {result['console']}", ""]
    for program in result["programs"]:
        states = list(program["cases"].values())
        lines.append(f"{program['name']:17} {states.count('PASS'):4} passed "
                     f"{states.count('FAIL'):4} failed {states.count('SKIP'):4} skipped  "
                     f"{program['detail']}")
    for title, key in (("Problems", "problems"), ("Failures that the baseline has too", "known")):
        if result[key]:
            lines += ["", f"{title}:", *(f"  {line}" for line in result[key])]
    skips = [f"  {program['name']}: {line}" for program in result["programs"]
             for line in program.get("skips", [])]
    if skips:
        lines += ["", "Skipped for another reason than a closed gate:", *skips]
    if result["left_out"]:
        lines += ["", "Left out: " + " ".join(result["left_out"])]
    if not result["compared"]:
        lines += ["", "No baseline: every failure counts."]
    return "\n".join(lines) + "\n"


# --------------------------------------------------------------- session ----


class Session:
    def __init__(self, console, files, output, *, skip=(), gates=True, keep=False):
        self.console = console
        self.new = files
        self.output = output
        self.skip = list(skip)
        self.gates = gates
        self.keep = keep
        self.targets = {}
        self.changed = []
        self.old = {}
        self.returning = False
        self.boot = None
        self.programs = []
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
                re.findall(r"^\s+(\S+)\s+(REG_(?:EXPAND_)?SZ)\s+(.+?)\s*$", output or "", re.M)}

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
        pairs.write_bytes("".join(f"{queued[path]}\t{self.targets[path]}\r\n"
                                  for path in changed).encode("ascii"))
        self.put([(pairs, folder + r"\pairs.txt")])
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

    def restore_image_paths(self):
        saved = self.query(SAVED)
        if saved is None:
            return
        for service, (kind, value) in self.values(saved).items():
            self.console.remote_cmd(f'reg add "{SERVICES}\\{service}" /v ImagePath /t {kind} '
                                    f'/d "{value}" /f')
        self.console.remote_cmd(f'reg delete "{SAVED}" /f')

    def set_gates(self, state):
        """Open the driver gates for one boot, or close them. This also flushes the registry."""
        output = self.console.remote_cmd(f'"{STAGE}\\gates.exe" -gates {state}')
        require("error" not in output.lower(), f"cannot switch the driver gates:\n{output}")

    def disarm(self):
        """Undo arm() on a console that did not restart."""
        self.restore_image_paths()
        if self.query(*RENAMES) is not None:
            self.console.remote_cmd(f'reg delete "{RENAMES[0]}" /v {RENAMES[1]} /f')
        self.set_gates("off")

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

    def activate(self):
        try:
            self.arm("new", self.new)
            if self.gates:
                self.set_gates("on")
            self.console.warmboot()
        except CONSOLE.ConsoleLost:
            raise
        except FAILURES as error:
            try:
                self.disarm()
            except FAILURES as second:
                raise CONSOLE.ConsoleLost(
                    f"{describe(error)}\nUndoing the update failed: {describe(second)}") from error
            raise
        self.boot = self.console.mark_boot()

    def prepare_return(self):
        """From here on every boot, also one after a crash, has the old drivers."""
        self.restore_image_paths()
        try:
            if not self.keep:
                self.arm("old", self.old)
            self.set_gates("off")
        except FAILURES:
            self.disarm()  # rather the tested drivers than a mixture
            raise
        self.returning = True

    def run_program(self, name, arch, path):
        """Run one test program and stop it when it stays silent."""
        label = f"{name}-{arch}"
        remote_log = f"C:\\PS4-Tests\\{label}.log"
        # The programs append. Their own log survives a lost connection, unlike the output.
        self.console.remote_cmd(
            f'if exist "{remote_log}" move /y "{remote_log}" "{remote_log}.old"')
        command = "C:\\" + path.replace("/", "\\")
        if name == "ps4d3d11test":
            command += "".join(f" -skip {case}" for case in self.skip)
        output = self.output / f"{label}.log"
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
                self.get([(remote_log, self.output / f"{label}-console.log")])
                own = (self.output / f"{label}-console.log").read_text(
                    encoding="utf-8", errors="replace")
                text = own if len(own) > len(text) else text
            except FAILURES:
                pass  # finish() finds out what became of the console
        running = re.findall(r"^RUN\s+(\S+)", text, re.M)
        cases = parse_cases(text)
        where = f" in {running[-1]}" if running and running[-1] not in cases else ""
        if detail:
            outcome = "hang"
        elif code == 255:
            outcome, detail = "lost", "the connection broke"
        elif code == 3 or HANG.search(text):
            outcome, detail = "hang", "the GPU hung"
            last_failure = [line for line in failure_lines(text).values() if HANG.search(line)]
            where = f" ({last_failure[-1]})" if last_failure else where
        elif code not in (0, 1):
            outcome, detail = "fail", f"exit code {code}"
        elif not re.search(r"ps4d3d9\.dll loaded|ps4d3d11\.dll: [A-Za-z]:\\", text):
            outcome, detail = "fail", "the PS4 driver was not in use"
        else:
            outcome, detail, where = "finished", f"exit code {code}", ""
        failures = failure_lines(text)
        if self.gates and cases.get(GATED_CASE) == "SKIP":
            cases[GATED_CASE] = "FAIL"
            failures[GATED_CASE] = f"FAIL {GATED_CASE}: {GATED_REASON}"
        return {"name": label, "exit_code": code, "outcome": outcome, "detail": detail + where,
                "cases": cases, "failures": failures, "skips": skip_lines(text)}

    def test(self):
        installed = self.hashes([self.targets[path] for path in self.changed])
        wrong = [path for path in self.changed
                 if installed[self.targets[path]] != self.after[path]]
        require(not wrong, "the restart did not install: " + ", ".join(wrong))
        self.save_log("gpu-log", "gpu-before-tests.log")
        self.save_log("boot-log", "boot-before-tests.log")
        for program in PROGRAMS:
            print(f"running {program[0]}-{program[1]}", flush=True)
            self.programs.append(self.run_program(*program))
            if self.programs[-1]["outcome"] in ("hang", "lost"):
                break  # more hangs within a minute end in a blue screen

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
        """Collect the logs and return the console to its previous state."""
        try:
            restarted = self.restarted()
            self.save_log("gpu-log", "gpu-after-tests.log")
            self.save_log("boot-log", "boot-after-tests.log")
            if not restarted:
                self.console.warmboot()
            self.restore_image_paths()
            final = self.after if self.keep or not self.returning else self.before
            installed = self.hashes([self.targets[path] for path in self.changed])
            wrong = [path for path in self.changed if installed[self.targets[path]] != final[path]]
            require(not wrong, "unexpected files after the last restart: " + ", ".join(wrong))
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
        self.compare()
        try:
            self.arm("new", self.new)
            if D3D11TEST in self.new:
                self.set_gates("off")
        except FAILURES:
            self.disarm()
            raise
        self.keep = True
        self.boot = self.console.mark_boot()
        self.finish()

    def run(self):
        """Return (verdict, reason) for a session that could not test, else None."""
        try:
            self.preflight()
        except Blocked as error:
            return "blocked", str(error)
        try:
            self.compare()
            self.activate()
        except CONSOLE.ConsoleLost as error:
            self.state = ("NEEDS A START BY HAND, and has the tested drivers. Then use "
                          "--restore with the folder 'previous' of this session")
            return "lost", describe(error)
        except FAILURES as error:
            return "error", describe(error)
        failure = None
        try:
            self.prepare_return()
            self.test()
        except FAILURES as error:
            failure = "error", describe(error)
        self.finish()
        return failure


def run_session(address, package, output, *, ssh_config, baseline=None, skip=(), risky=False,
                gates=True, keep=False):
    """Run a session, write results.json and summary.txt to output, and return the results."""
    output.mkdir(parents=True)
    left_out = [*skip, *(() if risky else RISKY_CASES)]
    for case in left_out:
        require(re.fullmatch(r"\w+\*?", case), f"not a case name: {case}")
    session = Session(CONSOLE.Console(address, ssh_config),
                      load_package(package, output / "package"), output,
                      skip=left_out, gates=gates, keep=keep)
    failure = session.run()
    verdict, reason, problems, known = judge(session.programs, baseline)
    if failure:
        verdict, reason = failure
    result = {"verdict": verdict, "reason": reason, "console": session.state,
              "programs": session.programs, "problems": problems, "known": known,
              "left_out": left_out, "compared": baseline is not None,
              "files": {path: digest(local.read_bytes()) for path, local in session.new.items()}}
    (output / "results.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    (output / "summary.txt").write_text(summary(result), encoding="utf-8")
    shutil.rmtree(output / "package")
    return result


def restore_session(address, previous, output, *, ssh_config):
    """Return the state of the console after installing the files saved in previous."""
    output.mkdir(parents=True)
    files = {path: previous / path for path in gpu_files() if (previous / path).is_file()}
    require(files, f"no saved drivers in {previous}")
    session = Session(CONSOLE.Console(address, ssh_config), files, output)
    session.restore()
    return session.state


def read_baseline(path):
    """Return the cases of an earlier results.json by program."""
    return {program["name"]: program["cases"]
            for program in json.loads(path.read_text(encoding="utf-8"))["programs"]}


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
                        help="leave out a case, suite or prefix* of ps4d3d11test; repeatable")
    parser.add_argument("--risky", action="store_true",
                        help="also run: " + " ".join(RISKY_CASES))
    parser.add_argument("--default-gates", action="store_true",
                        help="keep the gates that are off by default closed")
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
        skip=args.skip, risky=args.risky, gates=not args.default_gates, keep=args.keep)
    print(summary(result), end="")
    print(f"logs: {output}")
    return EXIT_CODES[result["verdict"]]


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (*FAILURES, KeyError, zipfile.BadZipFile) as error:
        raise SystemExit(f"error: {describe(error)}")
