#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from contextlib import contextmanager
from decimal import Decimal
import fcntl
import importlib.util
from ipaddress import IPv4Address
import json
from pathlib import Path
import re
import selectors
import subprocess
import sys
import time
from uuid import uuid4

HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("animation", HERE / "vidmm-animation-probe.py")
animation = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(animation)
CHROME = "chrome.exe"
STEAM = "steam.exe"
WEBHELPER = "steamwebhelper.exe"
APPS = {CHROME, STEAM, WEBHELPER}
WINDOW_SECONDS = 35


def now():
    return Decimal(time.monotonic_ns()) / 1_000_000_000


def window_state(metrics, complete):
    count, gap, pixels, advances, _ = metrics
    if gap > animation.MAX_GAP or pixels or not advances:
        return "fail"
    if complete:
        return "pass" if count >= 2 else "fail"
    return "pending"


def gpu_processes(text):
    names = {int(pid): name.lower() for pid, name in
             re.findall(r"^pid=(\d+) parent=\d+ name=(\S+)$", text, re.M)}
    accelerated = {int(pid) for pid in
                   re.findall(r"^pid=(\d+) module=.*\\ps4d3d11\.dll$", text, re.M | re.I)}
    return names, {name: {pid for pid in accelerated if names.get(pid) == name}
                   for name in (CHROME, WEBHELPER)}


def capture_session(text, status):
    ids = re.findall(r"^DWM_CAPTURE_BEGIN version=\d+ session=(\d+) ", text, re.M)
    domains = re.findall(r"^DWM_CAPTURE_DOMAIN id=(\d+) status=([a-fA-F0-9]{8}) ", text, re.M)
    if (len(ids) != 1 or len(domains) != 3 or status not in (0, 2) or
            dict(domains) != {"0": "00000000", "1": "80004001" if status else "00000000",
                              "2": "00000000"} or
            re.findall(r"^DWM_CAPTURE_END result=(\d+)$", text, re.M) != [str(status)]):
        raise RuntimeError(f"bad DWM capture: exit={status}")
    return ids[0]


def kernel_group(text, session):
    group = []
    groups = []
    lines = text.split("\x00", 1)[0].splitlines()
    for index, line in enumerate(lines):
        if "DXGK_PRODUCER_COUNTS " in line:
            group = [line]
        elif group and ("DXGK_PRODUCER_TIMING " in line or "DXGK_CPU_UPLOAD " in line):
            group.append(line)
        elif "DXGK_PIN_COUNTS " in line:
            marker = re.search(rf"\bDXGK_PIN_COUNTS session={session} samples=(\d+) lost=\d+$", line)
            if marker and group:
                pins = []
                for record in lines[index + 1:]:
                    if "DXGK_PRODUCER_COUNTS " in record or "DXGK_PIN_COUNTS " in record:
                        break
                    if re.search(r"\bDXGK_PIN_(?:FAILURE|PRESSURE|BARRIERS) ", record):
                        pins.append(record)
                if sum("DXGK_PIN_FAILURE " in record for record in pins) == int(marker[1]):
                    groups.append([*group, line, *pins])
            group = []
    if len(groups) == 1:
        return "\n".join(groups[0]) + "\n"
    return None


def kernel_layout(text, session):
    records = []
    count = None
    ranges = 0
    for line in text.split("\x00", 1)[0].splitlines():
        record = re.search(rf"\bDXGK_PIN_LAYOUT_(BEGIN|RANGE|END) session={session}(?: |$)", line)
        if record is None:
            continue
        if record[1] == "BEGIN":
            match = re.search(r" ranges=(\d+) omitted=\d+$", line)
            if records or match is None:
                return None
            count = int(match[1])
        elif record[1] == "RANGE":
            match = re.search(r" index=(\d+) offset=\d+ bytes=\d+ kind=\d+(?: after_transient=\d+)?$", line)
            if count is None or match is None or int(match[1]) != ranges:
                return None
            ranges += 1
        elif ranges != count:
            return None
        records.append(line)
    if count is not None and len(records) == count + 2 and "DXGK_PIN_LAYOUT_END " in records[-1]:
        return "\n".join(records) + "\n"
    return None


MIXED_TEXTURES = 88


def pressure_passed(text, status, textures):
    readback = re.search(r"^page_in index=(\d+) Map=00000000 pixel=([0-9a-f]{8}) expected=\2$",
                         text, re.I | re.M)
    layers = all(re.search(rf"^{marker}=8/8(?: |$)", text, re.M) for marker in ("before", "after"))
    before = re.search(rf"^held=(\d{{1,3}})/{textures} low=1$", text, re.M)
    during = re.search(rf"^during=8/8 held=(\d{{1,3}})/{textures}$", text, re.M)
    return (status == 0 and readback is not None and int(readback[1]) < textures and layers
            and before is not None and during is not None and int(during[1]) < int(before[1]) <= textures)


class Run:
    def __init__(self, args):
        self.args = args
        self.root = args.output
        self.ssh = ["ssh", "-F", str(args.ssh_config), "-o", f"HostName={args.console}",
                    "-o", "BatchMode=yes", "-o", "ConnectTimeout=5", "ps4-libernt"]
        self.status = {}

    @contextmanager
    def phase(self, name):
        start = now()
        try:
            yield
        finally:
            self.record_timing(name, now() - start)

    def record_timing(self, name, elapsed):
        with (self.root / "timing.jsonl").open("a", encoding="utf-8") as log:
            print(json.dumps({"phase": name, "seconds": float(elapsed)}), file=log)

    def remote(self, name, command, *, timeout=25, ok=(0,), on_line=None):
        argv = [*self.ssh, command]
        with self.phase(name), (self.root / f"{name}.log").open("wb") as log:
            if on_line is None:
                rc = subprocess.run(argv, stdout=log, stderr=subprocess.STDOUT, timeout=timeout).returncode
            else:
                deadline = time.monotonic() + timeout
                with subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as process:
                    try:
                        with selectors.DefaultSelector() as selector:
                            selector.register(process.stdout, selectors.EVENT_READ)
                            pending = b""
                            while selector.select(max(0, deadline - time.monotonic())):
                                chunk = process.stdout.read1(65536)
                                if not chunk:
                                    break
                                log.write(chunk)
                                *lines, pending = (pending + chunk).split(b"\n")
                                for line in lines:
                                    on_line(line.rstrip(b"\r"))
                                if time.monotonic() >= deadline:
                                    raise subprocess.TimeoutExpired(argv, timeout)
                            rc = process.wait(timeout=max(0, deadline - time.monotonic()))
                    finally:
                        if process.poll() is None:
                            process.kill()
            if rc not in ok:
                raise RuntimeError(f"{name}: SSH/command exit {rc}")
        return (self.root / f"{name}.log").read_text(encoding="utf-8", errors="replace"), rc

    def modules(self, name):
        text, _ = self.remote(name, self.args.remote_dir + r"\vidmm-gpu-modules.exe")
        return gpu_processes(text)

    def require_idle_apps(self, name):
        processes, _ = self.modules(name)
        if APPS.intersection(processes.values()):
            raise RuntimeError(f"{name}: Chrome or Steam is already running")

    def stop_apps(self, started):
        # A browser can spawn one more child between the snapshot and taskkill.
        for attempt in range(1, 5):
            processes, _ = self.modules(f"cleanup-processes-{attempt}")
            targets = {pid: name for pid, name in processes.items() if name in started}
            if not targets:
                break
            phase = f"cleanup-{attempt}"
            args = " ".join(f"/PID {pid}" for pid in targets)
            _, status = self.remote(phase, "taskkill /F " + args, ok=(0, 1, 128))
            if status == 1:
                # A listed child can exit on its own before TerminateProcess reaches it.
                remaining, _ = self.modules(f"{phase}-verify")
                survivors = [str(pid) for pid, name in targets.items() if remaining.get(pid) == name]
                if survivors:
                    raise RuntimeError(f"{phase}: taskkill exit 1; still running: {', '.join(survivors)}")
        self.require_idle_apps("apps-final")

    def wait_gpu(self, name, expected, ready=lambda: True):
        deadline = now() + 25
        attempt = 0
        while now() < deadline:
            attempt += 1
            _, gpu = self.modules(f"{name}-{attempt}")
            if all(gpu[image] for image in expected) and ready():
                return gpu
            time.sleep(0.5)
        raise RuntimeError(f"{name}: no working GPU process or browser sample")

    def window(self, name, path, *, fail_fast):
        start = now()
        deadline = start + WINDOW_SECONDS
        with self.phase(name):
            while True:
                end = min(now(), deadline)
                metrics = animation.window_metrics(path, start, end, live=True)
                state = window_state(metrics, end == deadline)
                if end == deadline or (fail_fast and state == "fail"):
                    self.record_window(name, start, end, end == deadline, metrics)
                    return
                time.sleep(min(0.125, max(0, float(deadline - now()))))

    def record_window(self, name, start, end, complete, metrics):
        count, gap, pixels, advances, gap_detail = metrics
        self.status[name] = state = window_state(metrics, complete)
        with (self.root / "windows.jsonl").open("a", encoding="utf-8") as log:
            print(json.dumps({"name": name, "start": str(start), "end": str(end),
                              "complete": complete, "result": state, "samples": count,
                              "max_gap_s": str(gap), "pixel_failures": pixels,
                              "frames_in_order": advances, "max_gap_detail": gap_detail}), file=log)

    def physical(self):
        active, finished = {}, set()

        def timer(line):
            match = re.fullmatch(rb"VIDMM_TIMER name=(\w+) event=(start|end)(?: .*)?", line)
            if match is None:
                return
            name = match[1].decode("ascii")
            instant = now()
            if match[2] == b"start" and name not in active and name not in finished:
                active[name] = instant
            elif match[2] == b"end" and name in active:
                self.record_timing(f"physical/{name}", instant - active.pop(name))
                finished.add(name)
            else:
                raise RuntimeError(f"invalid physical timing markers: {name}")

        expected_vram = (f'D3DFEAT_PS4_VRAM_MIB={self.args.vram_mib}'
                         if self.args.vram_mib is not None else 'D3DFEAT_PS4_VRAM_MIB=')
        command = (f'set "{expected_vram}" && ' +
                   self.args.remote_dir + rf"\vidmm-qualification.cmd {self.args.profile}")
        reclaim = "local_reclaim"
        if self.args.owned_reclaim:
            command += " owned"
            reclaim = "local_reclaim_owned"
        text, result = self.remote("physical", command,
                                   timeout=240, ok=(0, 1), on_line=timer)
        expected = {"vsync"}
        if self.args.profile == "full":
            expected.update(("ram_evict", "vram_evict", reclaim, "ram_fallback",
                             "pressure_discard", "gpustats", "damageprobe", "glprimaryprobe",
                             "blurprobe", "overlapprobe"))
        passed = (result == 0 and text.splitlines().count("VIDMM_QUALIFICATION failed=0") == 1
                  and finished == expected and not active)
        self.status["physical"] = "pass" if passed else "fail"

    def pressure(self, name, animation_path=None):
        textures = 120 if animation_path is None and self.args.vram_mib is not None \
            and self.args.vram_mib >= 32 else MIXED_TEXTURES
        start = now()
        text, rc = self.remote(name, f"{self.args.pressure} {textures} low", timeout=65, ok=(0, 1, 2, 3))
        end = now()
        self.status[name] = "pass" if pressure_passed(text, rc, textures) else "fail"
        if animation_path is not None:
            self.record_window("chrome-steam-dcomp", start, end, True,
                               animation.window_metrics(animation_path, start, end, live=True))

    @contextmanager
    def capture_kernel(self, prefix=""):
        text, _ = self.remote(f"{prefix}dwm-start", "dwmprof start")
        sessions = re.findall(r"^DWM_CAPTURE_STARTED session=(\d+);", text, re.M)
        if len(sessions) != 1:
            raise RuntimeError("dwm-start did not return exactly one capture session")
        session = sessions[0]
        try:
            yield
        finally:
            text, rc = self.remote(f"{prefix}dwm-stop", f"dwmprof stop {session}", ok=(0, 2))
        if capture_session(text, rc) != session:
            raise RuntimeError("dwm-stop returned a different capture session")
        for attempt in range(1, 6):
            text, _ = self.remote(f"{prefix}kernel-{attempt}", "boot-log", timeout=10)
            group = kernel_group(text, session)
            layout = kernel_layout(text, session)
            saw_layout = re.search(rf"\bDXGK_PIN_LAYOUT_(?:BEGIN|RANGE|END) session={session}(?: |$)",
                                   text, re.M)
            if group is not None and (not saw_layout or layout is not None):
                (self.root / f"{prefix}kernel-session.log").write_text(group, encoding="utf-8")
                if layout is not None:
                    (self.root / f"{prefix}kernel-layout.log").write_text(layout, encoding="utf-8")
                return
            time.sleep(0.5)
        raise RuntimeError(f"kernel trace for DWM session {session} was not flushed")

    def apps(self):
        self.require_idle_apps("apps-initial")
        path = self.root / "animation.log"
        profile = rf"{self.args.remote_dir}\Chrome-{uuid4().hex}"
        started = []
        with path.open("wb") as log, subprocess.Popen(
            [sys.executable, str(HERE / "vidmm-animation-probe.py"), "--bind", str(self.args.bind),
             "--client", str(self.args.console), "--port", "0", str(HERE / "vidmm-animation.html")],
            stdout=log, stderr=subprocess.STDOUT,
        ) as server:
            try:
                for _ in range(40):
                    port = re.match(rb"ready [^:]+:(\d+)\n", path.read_bytes())
                    if port or server.poll() is not None:
                        break
                    time.sleep(0.125)
                if not port:
                    raise RuntimeError("animation HTTP probe failed to start")
                started.append(CHROME)
                self.remote("start-chrome",
                            r'start "" "C:\Program Files\Google\Chrome\Application\chrome.exe" '
                            rf'--user-data-dir="{profile}" --no-first-run --no-default-browser-check '
                            f'--window-size=1500,800 http://{self.args.bind}:{int(port[1])}/vidmm-animation.html '
                            '> NUL 2>&1')
                before = self.wait_gpu("chrome-ready", {CHROME}, lambda: b"pixel_ok=1" in path.read_bytes())
                self.window("chrome-only", path, fail_fast=False)
                if not before[CHROME] & self.modules("chrome-after")[1][CHROME]:
                    self.status["chrome-only"] = "fail"
                if self.status["chrome-only"] == "fail" and not self.args.keep_going:
                    return
                started.extend([STEAM, WEBHELPER])
                self.remote("start-steam",
                            r'start "" "C:\Program Files (x86)\Steam\steam.exe" '
                            '-noverifyfiles -nobootstrapupdate -skipinitialbootstrap -norepairfiles '
                            '-offline > NUL 2>&1')
                before = self.wait_gpu("mixed-ready", {CHROME, WEBHELPER})
                with self.capture_kernel():
                    self.window("chrome-steam", path, fail_fast=not self.args.keep_going)
                _, after = self.modules("mixed-after")
                if any(not before[image] & after[image] for image in (CHROME, WEBHELPER)):
                    self.status["chrome-steam"] = "fail"
                if self.status["chrome-steam"] == "pass" or self.args.keep_going:
                    with self.capture_kernel("dcomp-"):
                        self.pressure("dcomp-mixed", path)
                    _, after = self.modules("mixed-pressure-after")
                    if any(not before[image] & after[image] for image in (CHROME, WEBHELPER)):
                        self.status["chrome-steam-dcomp"] = "fail"
                else:
                    self.status["dcomp-mixed"] = "skipped-after-failure"
            finally:
                if server.poll() is None:
                    server.terminate()
                if started:
                    self.stop_apps(started)
        self.pressure("dcomp-only")


def main():
    parser = argparse.ArgumentParser(description="Run serial VidMm probes on a wired PS4 over SSH")
    parser.add_argument("profile", choices=("smoke", "full"))
    parser.add_argument("--only", choices=("physical", "apps"))
    parser.add_argument("--console", required=True, type=IPv4Address)
    parser.add_argument("--bind", type=IPv4Address, help="host LAN address (required for apps)")
    parser.add_argument("--ssh-config", type=Path, default=Path("~/.ssh/ps4-libernt/build-config").expanduser())
    parser.add_argument("--remote-dir", default=r"C:\PS4-Tests\VidMmRunner")
    parser.add_argument("--vram-mib", type=int,
                        help="optional expected local VRAM MiB; by default use the runtime-resolved value")
    parser.add_argument("--owned-reclaim", action="store_true",
                        help="run controlled owned-victim reclaim instead of the natural reclaim probe")
    parser.add_argument("--pressure", default=r"C:\PS4-Tests\PresentRecovery\Trace\Pressure\pressure.exe",
                        help="path to the DirectComposition pressure probe")
    parser.add_argument("--keep-going", action="store_true", help="finish mixed capture even after a decisive failure")
    parser.add_argument("--output", required=True, type=Path, help="new directory for logs")
    args = parser.parse_args()
    if args.profile == "smoke" and args.only == "apps":
        parser.error("apps require full")
    if args.vram_mib is not None and args.vram_mib <= 0:
        parser.error("--vram-mib must be positive")
    if args.owned_reclaim and (args.profile != "full" or args.only == "apps" or args.vram_mib != 32):
        parser.error("--owned-reclaim requires full physical tests with --vram-mib 32")
    apps = args.profile == "full" and args.only != "physical"
    if apps and args.bind is None:
        parser.error("--bind is required for app tests")
    for path in (args.remote_dir, args.pressure):
        if not re.fullmatch(r"C:\\PS4-Tests\\[A-Za-z0-9_.\\-]+", path) or ".." in path:
            parser.error("remote paths must be unquoted paths under C:\\PS4-Tests")
    lock_path = Path.home() / f".cache/vidmm-run-{args.console}.lock"
    lock_path.parent.mkdir(exist_ok=True)
    with lock_path.open("a", encoding="utf-8") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            parser.error("a VidMm run already holds this console's host lock")
        args.output.mkdir()
        run = Run(args)
        try:
            with run.phase("total"):
                info, _ = run.remote("help", "help")
                if "Windows cmd.exe (shell and exec) and SFTP" not in info:
                    raise RuntimeError("PS4 did not advertise full shell access")
                if args.only != "apps":
                    run.physical()
                if apps and run.status.get("physical") != "fail":
                    run.apps()
        except (RuntimeError, subprocess.SubprocessError, OSError, ValueError) as error:
            run.status["error"] = str(error)
        passed = bool(run.status) and all(state == "pass" for state in run.status.values())
        report = {"profile": args.profile, "only": args.only, "vram_mib": args.vram_mib,
                  "owned_reclaim": args.owned_reclaim, "passed": passed, "phases": run.status}
        (args.output / "result.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print(f"{'PASS' if passed else 'FAIL'} {args.output / 'result.json'} {run.status}")
        return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
