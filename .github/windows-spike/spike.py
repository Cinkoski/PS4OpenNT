#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Throwaway trial of a native Windows build. See windows-spike.yml.

Usage: spike.py toolchain | ccache JOB | stub | ntfsimg | sdk-amd64 | sdk-i386 | system | lxgpu
"""

from __future__ import annotations

import collections
import concurrent.futures
import hashlib
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LOGS = ROOT / "spike-logs"
PIN = (ROOT / "integration/libernt/LIBERNT_REVISION").read_text(encoding="ascii").strip()
LIBERNT = "https://github.com/LiberNT/LiberNT.git"

ROSBE_VERSION = "20261015"
ROSBE_NAME = f"rosbe-{ROSBE_VERSION}-win-x64.zip"
ROSBE_URL = ("https://github.com/LiberNT/libernt-build-toolchain/releases/download/"
             f"v{ROSBE_VERSION}/{ROSBE_NAME}")
ROSBE_SHA256 = "81c4cc2750303e1e4bcacec048955d713dd09ac8d0db494aa9625b9272105578"
ROSBE_PARTS = ("llvm", r"mingw-gcc\x86_64-w64-mingw32", "cmake-3.31.6", "ninja-1.12.1",
               "win_flex_bison-2.5.25", "rosbe-components.json")
CCACHE_NAME = "ccache-4.14.4-windows-x86_64"
CCACHE_URL = f"https://github.com/ccache/ccache/releases/download/v4.14.4/{CCACHE_NAME}.zip"
CCACHE_SHA256 = "e3084bd3660319dd27d561edb95e33a926b11ca1617985ea50ed8a2ec24fe80e"

SECONDS_FOR_BUILD = 290 * 60
LIMIT = 3600  # The runner cuts an annotation at 4096 characters.
ERROR_LINE = re.compile(
    r"(\berror\b|undefined symbol|undefined reference|No such file|not recognized|"
    r"cannot find|Traceback|Error:|\bfatal\b|Assertion|Access is denied|too long)", re.I)

failed = False


# ------------------------------------------------------------ reporting ----


def annotate(kind: str, title: str, text: str) -> None:
    global failed
    failed |= kind == "error"
    text = text.replace("\r", "").encode("ascii", "replace").decode()[:LIMIT]
    LOGS.mkdir(exist_ok=True)
    with (LOGS / "annotations.txt").open("a", encoding="utf-8") as stream:
        stream.write(f"[{kind}] {title}\n{text}\n\n")
    text = text.replace("%", "%25").replace("\n", "%0A")
    title = title.replace("%", "%25").replace(":", "%3A").replace(",", "%2C")
    print(f"::{kind} title={title}::{text}", flush=True)


def tail(log: Path, lines: int = 45) -> str:
    text = log.read_text(encoding="utf-8", errors="replace").splitlines()
    return "\n".join(line[:260] for line in text[-lines:])[-LIMIT + 80:]


def run(title: str, args: list, *, cwd: Path = ROOT, env: dict | None = None,
        timeout: float = 3600, kind: str = "error", quiet: bool = False) -> int:
    """Run a command with a log. A failure becomes an annotation unless quiet."""
    LOGS.mkdir(exist_ok=True)
    log = LOGS / (re.sub(r"\W+", "-", title.lower()).strip("-") + ".log")
    args = [program(str(args[0])), *(str(arg) for arg in args[1:])]
    print(f"::group::{title}\n{subprocess.list2cmdline(args)[:3000]}", flush=True)
    start = time.monotonic()
    timed_out = threading.Event()
    with log.open("w", encoding="utf-8", errors="replace") as stream:
        stream.write(subprocess.list2cmdline(args) + "\n")
        try:
            process = subprocess.Popen(args, cwd=cwd, env=env, stdin=subprocess.DEVNULL,
                                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                       encoding="utf-8", errors="replace")
        except OSError as exc:
            print("::endgroup::")
            stream.write(str(exc))
            annotate(kind, title, f"cannot start: {exc}")
            return 127

        def stop() -> None:
            timed_out.set()
            if os.name == "nt":
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)], check=False)
            else:
                process.kill()

        timer = threading.Timer(timeout, stop)
        timer.start()
        for line in process.stdout:
            stream.write(line)
            # The console is only for watching; a failed step shows up in the summary.
            print(line[:500].rstrip("\n"), flush=True)
        code = process.wait()
        timer.cancel()
    print("::endgroup::", flush=True)
    minutes = (time.monotonic() - start) / 60
    if timed_out.is_set():
        code = code or 124
        annotate("error", title, f"stopped after {minutes:.0f} min\n{tail(log, 10)}")
    elif code and not quiet:
        annotate(kind, title, f"exit code {code} after {minutes:.1f} min\n{tail(log)}")
    else:
        print(f"{title}: exit code {code} after {minutes:.1f} min", flush=True)
    return code


def ninja(title: str, build: Path, targets: list[str], env: dict, timeout: float,
          parts: int = 3, details: int = 5) -> int:
    """Run Ninja to the end and report every failed step, grouped by cause."""
    start = time.monotonic()
    code = run(title, ["ninja", "-k", "0", "-C", build, *targets], env=env,
               timeout=timeout, quiet=True)
    minutes = (time.monotonic() - start) / 60
    log = LOGS / (re.sub(r"\W+", "-", title.lower()).strip("-") + ".log")
    lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
    progress = [m.group(0) for line in lines if (m := re.match(r"\[\d+/\d+\]", line))]
    summary = f"exit code {code}, {minutes:.0f} min, last step {progress[-1] if progress else 'none'}"

    blocks: list[tuple[str, list[str]]] = []
    for line in lines:
        if line.startswith("FAILED: "):
            blocks.append((line[8:], []))
        elif blocks and len(blocks[-1][1]) < 400:
            if re.match(r"\[\d+/\d+\]", line):
                blocks[-1][1].append("\0")
            elif "\0" not in blocks[-1][1]:
                blocks[-1][1].append(line)
    if not blocks:
        if code:
            annotate("error", title, f"{summary}\n{tail(log)}")
        else:
            annotate("notice", title, summary)
        return code

    groups: dict[str, list[tuple[str, list[str]]]] = collections.defaultdict(list)
    for target, body in blocks:
        body = [line for line in body if line != "\0"]
        # body[0] is the command line.
        cause = next((line for line in body[1:] if ERROR_LINE.search(line)),
                     body[1] if len(body) > 1 else "no output")
        cause = re.sub(r"^\S*?[^\s:]+\.\w+:\d+(:\d+)?: ", "", cause.strip())
        groups[cause[:200]].append((target, body))
    ranked = sorted(groups.items(), key=lambda item: -len(item[1]))
    report = [f"{summary}, {len(blocks)} failed steps, {len(ranked)} causes", ""]
    for cause, members in ranked:
        report.append(f"{len(members)}x {cause}")
        report += [f"    {target[:140]}" for target, _ in members[:3]]
    full = [f"==== {target}\n" + "\n".join(body) + "\n" for target, body in blocks]
    log.with_suffix(".failures.txt").write_text(
        "\n".join(report) + "\n\n" + "\n".join(full), encoding="utf-8")

    # A step shows at most ten errors and ten warnings, so the details are warnings.
    text, part = "\n".join(report), 0
    while text and part < parts:
        annotate("error", f"{title}: failures {part + 1}", text[:LIMIT])
        text, part = text[LIMIT:], part + 1
    for cause, members in ranked[:details]:
        target, body = members[0]
        annotate("warning", f"{title}: {len(members)}x",
                 "\n".join([target[:300], *(line[:500] for line in body[:1]),
                            *(line[:300] for line in body[1:40])]))
    return code


# ----------------------------------------------------------- environment ----


def work_dir() -> Path:
    """A short directory on the drive with the most free space."""
    override = os.environ.get("SPIKE_WORK")
    if override:
        return Path(override)
    drives = [f"{letter}:\\" for letter in "CD" if Path(f"{letter}:\\").is_dir()]
    return Path(max(drives, key=lambda drive: shutil.disk_usage(drive).free)) / "w"


def rosbe() -> Path:
    return work_dir() / "rosbe"


def slash(path: Path) -> str:
    return path.as_posix()


def mingw_dlls() -> Path:
    """The GCC programs need libwinpthread-1.dll, which RosBE keeps only here."""
    base = rosbe() / "mingw-gcc/x86_64-w64-mingw32/x86_64-w64-mingw32"
    return base / "sysroot/usr/x86_64-w64-mingw32/bin"


def program(name: str) -> str:
    """Windows appends .exe only to a name without a dot, which ld.lld has."""
    return shutil.which(name) or name


def git_root() -> Path:
    git = shutil.which("git")
    if not git:
        raise SystemExit("git not found")
    for parent in Path(git).parents:
        if (parent / "bin/bash.exe").is_file():
            return parent
    raise SystemExit(f"no bash.exe near {git}")


def build_env() -> dict[str, str]:
    """The PATH of a plain PC: Windows, Git, Python and RosBE, nothing of the runner."""
    env = {key: value for key, value in os.environ.items()
           if key.upper() not in {"PATH", "CC", "CXX", "CFLAGS", "CXXFLAGS", "CPPFLAGS",
                                  "LDFLAGS", "CPATH", "LIBRARY_PATH", "INCLUDE", "LIB",
                                  "VCINSTALLDIR", "ROS_ARCH", "C_INCLUDE_PATH",
                                  "CPLUS_INCLUDE_PATH"}}
    python = Path(sys.executable).parent
    git = git_root()
    windows = Path(os.environ["SystemRoot"])
    base = rosbe()
    paths = [python, python / "Scripts", base / "llvm/bin", base / "cmake-3.31.6/bin",
             base / "ninja-1.12.1", base / "win_flex_bison-2.5.25",
             base / "mingw-gcc/x86_64-w64-mingw32/bin", mingw_dlls(), work_dir() / CCACHE_NAME,
             windows / "System32", windows, windows / "System32/Wbem",
             windows / "System32/WindowsPowerShell/v1.0", git / "cmd", git / "bin",
             git / "usr/bin"]  # last, for patch; its find and sort must not win
    env["PATH"] = os.pathsep.join(str(path) for path in paths)
    env["ROSBE_ROOT"] = str(base)
    os.environ["PATH"] = env["PATH"]  # subprocess looks programs up in our own PATH
    if (work_dir() / CCACHE_NAME / "ccache.exe").is_file():
        env.update(CCACHE_DIR=str(ROOT / "spike-ccache"), CCACHE_BASEDIR=str(work_dir()),
                   CCACHE_MAXSIZE="1500M", CCACHE_COMPRESSLEVEL="10",
                   CMAKE_C_COMPILER_LAUNCHER="ccache", CMAKE_CXX_COMPILER_LAUNCHER="ccache")
    return env


def download(url: str, target: Path, sha256: str) -> None:
    for attempt in range(1, 5):
        if subprocess.run(["curl.exe", "-fsSL", "--retry", "5", "-o", str(target), url]).returncode == 0:
            break
        if attempt == 4:
            annotate("error", "Download", f"cannot download {url}")
            raise SystemExit(1)
        time.sleep(15 * attempt)
    digest = hashlib.sha256()
    with target.open("rb") as stream:
        while chunk := stream.read(1 << 22):
            digest.update(chunk)
    if digest.hexdigest() != sha256:
        annotate("error", "Download", f"{url}: SHA-256 is {digest.hexdigest()}, expected {sha256}")
        raise SystemExit(1)


def seven_zip() -> str:
    found = shutil.which("7z")
    return found or str(Path(os.environ["ProgramFiles"]) / "7-Zip/7z.exe")


def toolchain() -> None:
    work = work_dir()
    work.mkdir(parents=True, exist_ok=True)
    start = time.monotonic()
    archive = work / "rosbe.zip"
    download(ROSBE_URL, archive, ROSBE_SHA256)
    fetched = time.monotonic()
    code = run("Unpack RosBE", [seven_zip(), "x", "-y", "-bso0", "-bsp0", f"-o{rosbe()}",
                                archive, *ROSBE_PARTS])
    archive.unlink()
    if code:
        raise SystemExit(1)
    unpacked = time.monotonic()
    run("Install Python packages",
        [sys.executable, "-m", "pip", "install", "mako", "pyyaml", "packaging"])
    env = build_env()
    versions = [f"work directory {work}, unpacked in {unpacked - fetched:.0f} s after a "
                f"{fetched - start:.0f} s download, "
                f"{shutil.disk_usage(work).free >> 30} GiB free, {os.cpu_count()} CPUs"]
    for tool in ("clang", "ld.lld", "llvm-objcopy", "llvm-readelf", "llvm-windres", "llvm-ar",
                 "x86_64-w64-mingw32-g++", "gcc", "cmake", "ninja", "flex", "bison", "python",
                 "python3", "sh", "bash", "git", "cat", "patch"):
        path = shutil.which(tool)
        if not path:
            versions.append(f"{tool}: not found")
            continue
        flag = "-?" if tool == "llvm-windres" else "--version"
        out = subprocess.run([path, flag], env=env, stdin=subprocess.DEVNULL,
                             capture_output=True, text=True, errors="replace")
        first = (out.stdout + out.stderr).strip().splitlines()
        versions.append(f"{tool}: {path}: {first[0][:90] if first else out.returncode}")
    long_paths = subprocess.run(
        ["reg", "query", r"HKLM\SYSTEM\CurrentControlSet\Control\FileSystem", "/v",
         "LongPathsEnabled"], capture_output=True, text=True).stdout.split()
    versions.append(f"LongPathsEnabled: {long_paths[-1] if long_paths else 'unset'}")
    annotate("notice", "Toolchain", "\n".join(versions))


def ccache(job: str) -> None:
    archive = work_dir() / "ccache.zip"
    download(CCACHE_URL, archive, CCACHE_SHA256)
    if run("Unpack ccache", [seven_zip(), "x", "-y", "-bso0", "-bsp0", f"-o{work_dir()}", archive]):
        raise SystemExit(1)
    store = ROOT / "spike-ccache"
    store.mkdir(exist_ok=True)
    repository = os.environ["GITHUB_REPOSITORY"]
    # An earlier run of this branch may have left its compiler results.
    for name in dict.fromkeys((job, "system")):
        query = (f'[.artifacts[] | select((.expired | not) and .size_in_bytes > 1000000 and '
                 f'.workflow_run.head_branch == "{os.environ["GITHUB_REF_NAME"]}")] '
                 '| .[0].workflow_run.id // empty')
        found = subprocess.run(
            ["gh", "api", f"repos/{repository}/actions/artifacts?name=ccache-{name}&per_page=50",
             "--jq", query], capture_output=True, text=True).stdout.strip()
        if found and run("Restore ccache", ["gh", "run", "download", found, "--repo", repository,
                                            "--name", f"ccache-{name}", "--dir", store],
                         kind="warning") == 0:
            break
    subprocess.run([str(work_dir() / CCACHE_NAME / "ccache.exe"), "--zero-stats"],
                   env={**os.environ, "CCACHE_DIR": str(store)}, check=False)


# --------------------------------------------------------------- LiberNT ----


def fetch_libernt(target: Path, sparse: list[str] | None = None) -> None:
    target.mkdir(parents=True)
    git = ["git", "-C", target]
    commands = [["init", "--quiet"], ["remote", "add", "origin", LIBERNT]]
    if sparse:
        commands.append(["sparse-checkout", "set", "--no-cone", *sparse])
    for command in commands:
        subprocess.run([str(arg) for arg in git + command], check=True)
    options = ["--filter=blob:none"] if sparse else []
    for attempt in range(1, 5):
        if run("Fetch LiberNT", [*git, "fetch", "--quiet", "--depth", "1", *options,
                                 "origin", PIN], quiet=attempt < 4) == 0:
            break
        if attempt == 4:
            raise SystemExit(1)
        time.sleep(15 * attempt)
    if run("Check out LiberNT", [*git, "checkout", "--quiet", "--detach", PIN]):
        raise SystemExit(1)
    status = subprocess.run([*map(str, git), "status", "--porcelain"], capture_output=True, text=True)
    if status.stdout.strip():
        annotate("error", "Check out LiberNT", "not clean:\n" + status.stdout)


def compilers() -> list[str]:
    base = rosbe() / "mingw-gcc/x86_64-w64-mingw32/bin"
    return [f"-DHOST_TOOLS_C_COMPILER={slash(base)}/x86_64-w64-mingw32-gcc.exe",
            f"-DHOST_TOOLS_CXX_COMPILER={slash(base)}/x86_64-w64-mingw32-g++.exe",
            f"-DHOST_TOOLS_PATH_DIRS={slash(mingw_dlls())}"]


def configure(tree: Path, arch: str, options: list[str], env: dict) -> Path:
    build = tree / f"output-Clang-{arch}-release"
    # configure.cmd returns 0 for most errors, so its results are checked instead.
    code = run(f"Configure {arch}", ["cmd", "/c", "configure.cmd", "/clang", "/release",
                                     f"/arch={arch}", *options, *compilers()],
               cwd=tree, env=env, timeout=5400, quiet=True)
    log = LOGS / f"configure-{arch}.log"
    for name in ("CMakeCache.txt", "CMakeFiles/CMakeConfigureLog.yaml", "build.ninja",
                 f"{arch}-cxx-runtime/reactos-runtime.json"):
        if (build / name).is_file():
            if not name.endswith("ninja"):
                shutil.copy2(build / name, LOGS / f"{arch}-{Path(name).name}")
        elif not name.endswith("yaml"):
            code = code or 1
            annotate("error", f"Configure {arch}", f"missing result: {name}")
    text = log.read_text(encoding="utf-8", errors="replace")
    warnings = [line for line in text.splitlines()
                if re.search(r"warning|not found|disabled|skipp", line, re.I)]
    if warnings:
        annotate("warning", f"Configure {arch}: warnings", "\n".join(warnings[:40]))
    if code:
        at = text.find("CMake Error")
        if at >= 0:
            annotate("error", f"Configure {arch}: first CMake error", text[at:at + LIMIT])
        annotate("error", f"Configure {arch}", f"exit code {code}\n{tail(log)}")
    if not (build / "build.ninja").is_file():
        raise SystemExit(1)
    # Without the runtimes much of the build fails, but the rest still tells something.
    return build


def host_tools(build: Path, env: dict) -> None:
    code = ninja("Host tools", build, ["host-tools"], env, 3600, 1, 1)
    inner = build / "host-tools/bin"
    if code and (inner / "build.ninja").is_file():
        # The outer build stops at the first broken tool; the inner one shows them all.
        ninja("Host tools, inner build", inner, [], env, 3600, 2, 3)
    tools = sorted(path.name for path in inner.glob("*.exe"))
    annotate("notice", "Host tools built", f"{len(tools)}: " + ", ".join(tools))


def load_tool(name: str):
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), ROOT / f"tools/{name}.py")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def import_targets(build: Path, imports: tuple[str, ...], env: dict) -> list[str]:
    """prepare-libernt-sdk.py's search, for targets that may start with C:/."""
    graph = subprocess.run(["ninja", "-C", str(build), "-t", "targets", "all"], env=env,
                           capture_output=True, text=True, errors="replace").stdout
    wanted = {f"lib{name}{end}.a" for name in imports for end in ("", "_thunks")}
    targets: dict[str, str] = {}
    for line in graph.splitlines():
        target = line.rpartition(": ")[0]
        if re.match(r"/|[A-Za-z]:", target) or "_wow64_" in target or "host-tools/" in target:
            continue
        name = target.replace("\\", "/").rpartition("/")[2]
        if name in wanted:
            targets.setdefault(name, target)
    if missing := sorted(wanted - targets.keys()):
        annotate("error", "Import libraries", "no target for: " + ", ".join(missing))
    return sorted(targets.values())


def sdk(arch: str) -> None:
    env = build_env()
    tree = work_dir() / "sdk"
    fetch_libernt(tree)
    prepare = load_tool("prepare-libernt-sdk")
    options = [option for option in prepare.SDK_CONFIGURE_OPTIONS if option.startswith("-D")]
    build = configure(tree, arch, options, env)
    host_tools(build, env)
    targets = list(prepare.COMMON_SDK_TARGETS)
    imports = prepare.COMMON_IMPORTS
    if arch == "amd64":
        targets += prepare.AMD64_SDK_TARGETS
        imports += prepare.AMD64_IMPORTS
    else:
        targets += prepare.I386_SDK_TARGETS
    code = ninja(f"SDK targets {arch}", build, targets, env, SECONDS_FOR_BUILD)
    code |= ninja(f"SDK import libraries {arch}", build, import_targets(build, imports, env),
                  env, SECONDS_FOR_BUILD)
    if code == 0:
        # Known gaps (section 3.4 of the plan) may show here, so this only warns.
        output = work_dir() / "sdk-export"
        if run(f"Export the SDK {arch}", [sys.executable, ROOT / "tools/export-libernt-sdk.py",
                                          "--build-dir", build, "--output", output],
               env=env, kind="warning") == 0:
            shutil.copy2(output / "manifest.json", LOGS / f"sdk-{arch}-manifest.json")
            annotate("notice", f"Export the SDK {arch}", "exported by the unchanged script")


def residual_tree(env: dict) -> Path:
    """The patched tree of ps4nt.py build-system, else the unpatched one."""
    source = work_dir() / "source.git"
    git = git_root() / "bin/bash.exe"
    fetch = (f'git init --quiet --bare "{slash(source)}" && cd "{slash(source)}" && '
             f'git fetch --quiet --depth 1 {LIBERNT} {PIN} && '
             f'git update-ref refs/heads/pin {PIN} && git symbolic-ref HEAD refs/heads/pin')
    if run("Fetch LiberNT", [git, "-c", fetch], env=env) == 0:
        python3 = Path(sys.executable).with_name("python3.exe")
        if not python3.exists():
            annotate("warning", "python3", f"{python3} does not exist; copied python.exe")
            shutil.copy2(sys.executable, python3)
        if run("Prepare the residual tree",
               [git, slash(ROOT / "tools/build-libernt-ps4.sh"), "--prepare-only",
                "--work-dir", slash(work_dir()), "--libernt-source", slash(source)], env=env) == 0:
            return work_dir() / "residual/LiberNT"
    annotate("warning", "Residual tree", "building the unpatched LiberNT instead")
    tree = work_dir() / "plain"
    fetch_libernt(tree)
    return tree


def system(lxgpu_only: bool = False) -> None:
    env = build_env()
    tree = residual_tree(env)
    run("Fetch the Zydis feed",
        [git_root() / "bin/sh.exe", "scripts/feeds", "update", "--paths",
         "External/zydis,External/zydis/dependencies/zycore", "fex-arm64ec"], cwd=tree, env=env)
    # The options of ps4nt.py, with empty lists because no driver package exists here.
    overlay = work_dir() / "overlay.lst"
    overlay.write_text("", encoding="ascii")
    build = configure(tree, "amd64", [
        "-DMESA_GALLIUM_FROM_SOURCE=OFF", "-DBOOTLOADER_WIM_RAMDISK=ON",
        f"-DPREINSTALL_EXTRA_FILE_LIST={slash(overlay)}",
        f"-DLIVECD_EXTRA_FILE_LIST={slash(overlay)}", "-DPS4OPENNT_CI_SYSTEM_FILES="], env)
    if lxgpu_only:
        lxgpu(build, env)
        return
    graph = (build / "build.ninja").read_text(encoding="utf-8", errors="replace")
    kdbg = "kdbg" in graph.lower() and "zydis" in graph.lower()
    annotate("notice" if kdbg else "error", "KDBG",
             f"KDBG with Zydis is {'part of' if kdbg else 'missing from'} the build")
    longest = max((path for path in re.findall(r"^build ([^ |:]+)", graph, re.M)), key=len, default="")
    annotate("notice", "Longest output path",
             f"{len(str(build)) + 1 + len(longest)} characters: {build}\\{longest}")
    host_tools(build, env)
    ninja("LiberNT ISO", build, ["host-tools", "liberntiso"], env, SECONDS_FOR_BUILD)
    iso = build / "LiberNT.iso"
    usage = shutil.disk_usage(work_dir())
    if iso.is_file():
        (ROOT / "spike-iso").mkdir(exist_ok=True)
        shutil.copy2(iso, ROOT / "spike-iso/LiberNT.iso")
        annotate("notice", "LiberNT ISO built", f"{iso.stat().st_size} bytes")
    annotate("notice", "Disk", f"{usage.used >> 30} GiB used, {usage.free >> 30} GiB free")


def drivers() -> None:
    """Run the drivers branch the way windows-build.yml does, before it has a pull request."""
    tree = ROOT.parent / "PS4OpenNT-drivers"
    url = f"https://github.com/{os.environ['GITHUB_REPOSITORY']}.git"
    for command in (["init", "--quiet", tree], ["-C", tree, "config", "core.autocrlf", "true"],
                    ["-C", tree, "fetch", "--quiet", "--depth", "1", url,
                     "claude/project-thread-cvjjiw-drivers"],
                    ["-C", tree, "checkout", "--quiet", "--detach", "FETCH_HEAD"]):
        if run("Check out the drivers branch", ["git", *command]):
            return
    env = {key: value for key, value in os.environ.items() if not key.startswith("GIT_CONFIG_")}
    env["ROSBE_ROOT"] = str(rosbe())
    work = tree / "out"
    for title, command in (
            ("hostenv test", ["tests/host/hostenv-test.py"]),
            ("doctor", ["tools/ps4nt.py", "doctor"]),
            ("build-drivers all", ["tools/ps4nt.py", "build-drivers", "all"]),
            ("build-drivers all again", ["tools/ps4nt.py", "build-drivers", "all"])):
        code = run(title, [sys.executable, *command], cwd=tree, env=env, timeout=SECONDS_FOR_BUILD)
        log = LOGS / (re.sub(r"\W+", "-", title.lower()).strip("-") + ".log")
        if code:
            text = log.read_text(encoding="utf-8", errors="replace")
            for match in [*re.finditer(r"CMake Error|error:|FAILED:", text)][:3]:
                annotate("warning", f"{title}: error", text[match.start():match.start() + 2000])
            return
        annotate("notice", title, f"passed\n{tail(log, 6)}")
    components = next(work.glob("l-*/components"))
    if run("Require every driver package",
           [sys.executable, "tools/package-ps4-components.py", "--components-root", components,
            "--output", work / "package", "--require-all-drivers"], cwd=tree, env=env) == 0:
        size = sum(path.stat().st_size for path in work.rglob("*") if path.is_file())
        annotate("notice", "Driver packages", f"{size / 1e9:.1f} GB in out\n"
                 + tail(LOGS / "require-every-driver-package.log", 2))


def image_branch() -> tuple[Path, dict]:
    """The drivers branch with image.patch, and the environment that a user has."""
    tree = ROOT.parent / "PS4OpenNT-image"
    url = f"https://github.com/{os.environ['GITHUB_REPOSITORY']}.git"
    for command in (["init", "--quiet", tree], ["-C", tree, "config", "core.autocrlf", "true"],
                    ["-C", tree, "fetch", "--quiet", "--depth", "1", url,
                     "claude/project-thread-cvjjiw-drivers"],
                    ["-C", tree, "checkout", "--quiet", "--detach", "FETCH_HEAD"],
                    ["-C", tree, "apply", HERE / "image.patch"]):
        if run("Check out the image branch", ["git", *command]):
            raise SystemExit(1)
    env = {key: value for key, value in os.environ.items() if not key.startswith("GIT_CONFIG_")}
    env["ROSBE_ROOT"] = str(rosbe())
    return tree, env


def image_tools() -> None:
    """The parts of build-system that need no LiberNT build."""
    tree, env = image_branch()
    for test in ("hostenv-test", "ps4image-test", "diskimage-test"):
        if run(test, [sys.executable, f"tests/host/{test}.py"], cwd=tree, env=env) == 0:
            annotate("notice", test, "passed")
    script = tree / "trial.py"
    script.write_text(r"""
import subprocess, sys, types
from pathlib import Path
sys.path[:0] = ["tools", "boot/uefi"]
import hostenv, ps4nt, build_stub
work = Path(sys.argv[1]); work.mkdir(parents=True, exist_ok=True)
print("warnings", hostenv.activate(work))
mirror = hostenv.mirror_llvm(work); hostenv.mirror_llvm(work)
for name in hostenv.LLVM_TOOLS:
    for tool in (mirror / "bin" / name, mirror / "bin" / (name + ".exe")):
        for command in ([str(tool), "--version"], ["cmd", "/d", "/c", str(tool), "--version"]):
            done = subprocess.run(command, capture_output=True, text=True)
            if done.returncode:
                print("BAD", command, done.returncode, (done.stdout + done.stderr)[:200])
print(subprocess.run([str(mirror / "bin/clang"), "-print-resource-dir"], capture_output=True, text=True).stdout)
build_stub.build(work / "stub", "clang", "ld.lld", "llvm-objcopy", 4)
subprocess.run([sys.executable, "tools/prepare-libernt-residual.py", "--work-dir", str(work),
                "--libernt-source", ps4nt.LIBERNT_URL], check=True)
builder = types.SimpleNamespace(work=work, run=ps4nt.Runner(False))
print("ntfsimg", ps4nt.Builder.windows_ntfsimg(builder, hostenv.residual_tree(work)))
hostenv.remove_tree(hostenv.residual_tree(work))
print("removed")
""")
    work = Path("D:/t/work")
    if run("Mirror, stub and ntfsimg", [sys.executable, script, work], cwd=tree, env=env):
        return
    annotate("notice", "Mirror, stub and ntfsimg", "\n".join(
        line for line in (LOGS / "mirror-stub-and-ntfsimg.log").read_text(
            encoding="utf-8", errors="replace").splitlines()
        if re.match(r"BAD|warnings|ntfsimg|removed|D:|C:", line)))
    if run("ntfsimg test", [sys.executable, "tests/host/ntfsimg-windows-test.py",
                            work / "ntfsimg/ntfsimg.exe"], cwd=tree, env=env) == 0:
        annotate("notice", "ntfsimg test", tail(LOGS / "ntfsimg-test.log", 8))


def image() -> None:
    """build-system on Windows, in a folder as long as in a clone at C:\\src\\PS4OpenNT."""
    tree, env = image_branch()
    work = Path("D:/src/PS4OpenNT/out/l-8620efc2")
    env["PATH"] = str(work_dir() / CCACHE_NAME) + os.pathsep + env["PATH"]
    env.update(CCACHE_DIR=str(ROOT / "spike-ccache"), CCACHE_BASEDIR=str(work),
               CCACHE_MAXSIZE="1500M", CCACHE_COMPRESSLEVEL="10",
               CMAKE_C_COMPILER_LAUNCHER="ccache", CMAKE_CXX_COMPILER_LAUNCHER="ccache")
    start = time.monotonic()
    title = "build-system"
    code = run(title, [sys.executable, "tools/ps4nt.py", "build-system", "all", "--format", "both",
                       "--work-dir", work], cwd=tree, env=env, timeout=SECONDS_FOR_BUILD)
    log = (LOGS / "build-system.log").read_text(encoding="utf-8", errors="replace")
    usage = shutil.disk_usage("D:")
    annotate("notice", "Disk", f"{usage.used >> 30} GiB used, {usage.free >> 30} GiB free")
    if code:
        for match in [*re.finditer(r"CMake Error|error:|FAILED:|Traceback", log)][:4]:
            annotate("warning", f"{title}: error", log[match.start():match.start() + 2500])
        return
    annotate("notice", title, f"passed after {(time.monotonic() - start) / 60:.0f} min\n"
             + tail(LOGS / "build-system.log", 14))
    windows = tree / "out/images/LiberNT-ps4.img"
    run("ntfsimg test", [sys.executable, "tests/host/ntfsimg-windows-test.py",
                         work / "ntfsimg/ntfsimg.exe"], cwd=tree, env=env)
    # The newest image that Linux built from the same LiberNT sources.
    repository = os.environ["GITHUB_REPOSITORY"]
    query = ('[.artifacts[] | select((.expired | not) and (.name | startswith("LiberNT-ps4-img-")) '
             'and (.workflow_run.head_branch | startswith("claude/project-thread-cvjjiw-")))] '
             '| .[0] | "\\(.workflow_run.id) \\(.name)"')
    found = subprocess.run(["gh", "api", f"repos/{repository}/actions/artifacts?per_page=100",
                            "--jq", query], capture_output=True, text=True).stdout.split()
    if len(found) != 2 or run("Download the Linux image", [
            "gh", "run", "download", found[0], "--repo", repository, "--name", found[1],
            "--dir", tree / "out/linux"]):
        annotate("error", "Compare", f"no Linux image: {found}")
        return
    code = run("Compare", [sys.executable, "tests/tools/compare-images.py", "--separate-builds",
                           tree / "out/linux/LiberNT-ps4.img", windows], cwd=tree, env=env)
    if not code:
        annotate("notice", "Compare", found[1] + "\n" + tail(LOGS / "compare.log", 25))
    else:
        text = (LOGS / "compare.log").read_text(encoding="utf-8", errors="replace")
        for part in range(3):
            if text[part * LIMIT:]:
                annotate("warning", f"Compare {part + 1}", text[part * LIMIT:])


def lxgpu(build: Path, env: dict) -> None:
    """Build only the nested lxgpu project, first as it is and then with a workaround."""
    def attempt(title: str, kind: str) -> int:
        code = run(title, ["ninja", "-C", build, "lxgpu"], env=env, timeout=SECONDS_FOR_BUILD,
                   quiet=True)
        log = LOGS / (re.sub(r"\W+", "-", title.lower()).strip("-") + ".log")
        if code:
            # The nested steps own the console, so their output comes before FAILED.
            text = log.read_text(encoding="utf-8", errors="replace")
            for index, match in enumerate(re.finditer(r"CMake Error|error:", text)):
                if index == 3:
                    break
                annotate(kind, f"{title}: error {index + 1}", text[match.start():match.start() + 1500])
            annotate(kind, f"{title}: end of the log", tail(log, 60))
        else:
            annotate("notice", title, f"exit code 0\n{tail(log, 5)}")
        return code

    if attempt("lxgpu unchanged", "warning") == 0:
        return
    # submodules/reactos-sdk.cmake names bin/clang, bin/llvm-ar and so on without
    # .exe, and CMake wants an absolute compiler path to exist exactly as written.
    tools = rosbe() / "llvm/bin"
    for name in ("clang", "clang++", "ld.lld", "llvm-ar", "llvm-ranlib", "llvm-windres",
                 "llvm-dlltool", "llvm-nm", "llvm-objcopy", "llvm-strip"):
        source, link = tools / f"{name}.exe", tools / name
        if not source.is_file():
            annotate("warning", "Tool names", f"{source} does not exist")
        elif not link.exists():
            os.link(source, link)
    # Ninja made this folder in an earlier step and does not make it again.
    nested = build / "submodules/lxgpu/build"
    shutil.rmtree(nested, ignore_errors=True)
    nested.mkdir(parents=True, exist_ok=True)
    attempt("lxgpu with tool names without exe", "error")


# ---------------------------------------------------------- stub, ntfsimg ----


def compile_all(title: str, commands: list[tuple[Path, list]], env: dict, cwd: Path) -> bool:
    def one(item):
        output, command = item
        output.parent.mkdir(parents=True, exist_ok=True)
        done = subprocess.run([program(str(command[0])), *map(str, command[1:])], cwd=cwd, env=env,
                              capture_output=True, text=True, errors="replace")
        return output, done.returncode, done.stdout + done.stderr

    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        results = list(pool.map(one, commands))
    LOGS.mkdir(exist_ok=True)
    (LOGS / (re.sub(r"\W+", "-", title.lower()) + ".log")).write_text(
        "".join(f"==== {output} {code}\n{text}\n" for output, code, text in results),
        encoding="utf-8")
    bad = [(output, text) for output, code, text in results if code]
    for output, text in bad[:5]:
        errors = [line for line in text.splitlines() if ERROR_LINE.search(line)]
        annotate("error", f"{title}: {output.name}", "\n".join(errors[:20]) or text or "no output")
    annotate("error" if bad else "notice", title, f"{len(results) - len(bad)} of {len(results)} files compiled")
    return not bad


def stub() -> None:
    env = build_env()
    source = ROOT / "boot/uefi"
    out = work_dir() / "stub"
    # Same lists and flags as boot/uefi/Makefile.
    makefile = (source / "Makefile").read_text(encoding="utf-8").replace("\\\n", " ")
    variable = {name: value.split() for name, value in
                re.findall(r"^(\w+)\s*:=[ \t]*(.*)$", makefile, re.M)}
    cflags = [flag for flag in variable["STUB_CFLAGS"] if flag not in ("-MMD", "-MP")]
    asflags = [flag for flag in variable["STUB_ASFLAGS"] if flag not in ("-MMD", "-MP")]
    commands = []
    for path in sorted(source.glob("*.c")):
        commands.append((out / f"{path.stem}.c.o", [*cflags, path.name]))
    for path in sorted(source.glob("*.S")):
        commands.append((out / f"{path.stem}.S.o", [*asflags, path.name]))
    for name in variable["DISP_C"]:
        commands.append((out / f"disp/{name}.o", [*cflags, "-include", "ps4disp.h", f"ps4/disp/{name}"]))
    for name in variable["XZ_C"]:
        commands.append((out / f"xz/{name}.o", [*cflags, f"xz/{name}"]))
    if not compile_all("Stub", [(output, ["clang", *flags[:-1], "-c", "-o", output, flags[-1]])
                                for output, flags in commands], env, source):
        return
    if run("Link the stub", ["ld.lld", *variable["STUB_LDFLAGS"], "-o", out / "stub.elf",
                             *(output for output, _ in commands)], cwd=source, env=env):
        return
    if run("Convert the stub", ["llvm-objcopy", "-O", "binary", out / "stub.elf", out / "stub.bin"], env=env):
        return
    if run("Check the stub", [git_root() / "bin/bash.exe", "tools/check-bzimage.sh",
                              slash(out / "stub.bin")], cwd=source, env=env) == 0:
        data = (out / "stub.bin").read_bytes()
        annotate("notice", "Check the stub",
                 tail(LOGS / "check-the-stub.log", 1) + f"\nsha256 {hashlib.sha256(data).hexdigest()}")
    # The ELF part of the check needs llvm-readelf, which RosBE may lack.
    run("Check the stub ELF", [git_root() / "bin/bash.exe", "tools/check-bzimage.sh",
                               slash(out / "stub.bin"), slash(out / "stub.elf")],
        cwd=source, env=env, kind="warning")
    for name in ("stub.bin", "stub.elf"):
        shutil.copy2(out / name, LOGS / name)


def ntfsimg() -> None:
    env = build_env()
    tree = work_dir() / "ntfs-source"
    fetch_libernt(tree, ["/sdk/lib/fslib/ntfslib_new/", "/sdk/lib/libwim/", "/sdk/include/libernt/",
                         "/base/applications/cmdutils/lntexpandstorage/",
                         "/image/data/*.txt"])
    out = work_dir() / "ntfsimg"
    lib = tree / "sdk/lib/fslib/ntfslib_new"
    wim = tree / "sdk/lib/libwim"
    expand = tree / "base/applications/cmdutils/lntexpandstorage"
    # Same files as LiberNT's submodules/host-tests/ntfswim/CMakeLists.txt.
    sources = [path for path in sorted((lib / "src").rglob("*.cpp"))
               if path.relative_to(lib).as_posix() != "src/btree/directory/dbg.cpp"]
    sources += [lib / "env/linux/linux.cpp", lib / "linux/fuse/ntfslib_fuse.cpp",
                *(wim / f"{name}.c" for name in ("lzx", "sha1", "wimboot", "wimcore", "xpress_huff")),
                expand / "expandcore.c", HERE / "shim/posix_compat.cpp"]
    includes = [HERE / "shim", lib / "include/public", lib / "include/internal", lib / "env/linux",
                lib / "src/format", tree / "sdk/include/libernt/libs/libwim", expand]
    flags = ["-O2", "-fshort-wchar", "-Wno-multichar", "-DNTFSLIB_PORTABLE=1", "-DNTFSLIB_HAVE_FUSE=0",
             "-D_FILE_OFFSET_BITS=64", "-include", "posix_compat.h",
             *(f"-I{slash(path)}" for path in includes)]
    commands = []
    for index, path in enumerate(sources):
        output = out / f"{index:03}-{path.name}.o"
        compiler = ["x86_64-w64-mingw32-gcc"] if path.suffix == ".c" else ["x86_64-w64-mingw32-g++", "-std=c++17"]
        extra = ["-DEXPAND_VOLUME_ONLY"] if path.name == "expandcore.c" else []
        commands.append((output, [*compiler, *flags, *extra, "-c", slash(path), "-o", output]))
    if not compile_all("Compile ntfsimg", commands, env, ROOT):
        return
    tool = out / "ntfsimg.exe"
    if run("Link ntfsimg", ["x86_64-w64-mingw32-g++", "-static", "-o", tool,
                            *(output for output, _ in commands)], env=env):
        return
    shutil.copy2(tool, LOGS)
    small = [("Windows/System32/one.bin", b"x" * 5), ("Windows/empty.txt", b""),
             ("Windows/System32/drivers/etc/hosts", b"127.0.0.1\r\n\x1a after ctrl-z\n"),
             ("Users/random.bin", os.urandom(3 * 1024 * 1024 + 17)),
             *((f"many/file-{index:04}.txt", f"{index}\n".encode() * index) for index in range(400))]
    if not round_trip("Small volume", tool, tree, small, 256, env):
        return
    # 700 MiB blocks push the data past 4 GiB, where a 32-bit offset would wrap.
    block = os.urandom(1024 * 1024)
    big = [(f"big/{index}.bin", bytes([index]) + block * 700) for index in range(7)]
    round_trip("Volume over 4 GiB", tool, tree, big, 6 * 1024, env)


def round_trip(title: str, tool: Path, tree: Path, files: list, mib: int, env: dict) -> bool:
    stage = work_dir() / ("stage-" + title.split()[0].lower())
    image = work_dir() / "volume.ntfs"
    listing = []
    for name, data in files:
        path = stage / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        listing.append(f"{name}={slash(path)}\n")
    (stage / "files.lst").write_text("".join(listing), encoding="utf-8", newline="\n")
    security = tree / "image/data/filesecurity.txt"
    start = time.monotonic()
    for step, arguments in (
            ("format", ["--format", image, mib * 2048, 133120, 8, "LiberNT"]),
            ("add files", ["--addfiles", image, stage / "files.lst"]),
            ("apply security", ["--apply-security", image, slash(security)]),
            ("check", ["--check", image])):
        # The real policy may name files that this volume lacks.
        kind = "warning" if step == "apply security" else "error"
        if run(f"{title}: {step}", [tool, *arguments], env=env) and kind == "error":
            return False
    sample = files[:4] + files[-2:]
    for name, data in sample:
        done = subprocess.run([str(tool), "--cat", str(image), name], env=env, capture_output=True)
        if done.returncode or done.stdout != data:
            annotate("error", f"{title}: read back", f"{name}: exit code {done.returncode}, "
                     f"{len(done.stdout)} of {len(data)} bytes\n{done.stderr.decode(errors='replace')[:500]}")
            return False
    annotate("notice", title, f"{len(files)} files written, {len(sample)} read back identical, "
             f"image {image.stat().st_size} bytes, {time.monotonic() - start:.0f} s\n"
             + tail(LOGS / (re.sub(r"\W+", "-", f"{title}: check".lower()) + ".log"), 8))
    image.unlink()
    return True


def main() -> int:
    job = sys.argv[1]
    if job == "ccache":
        ccache(sys.argv[2])
    elif job.startswith("sdk-"):
        sdk(job[4:])
    else:
        {"toolchain": toolchain, "stub": stub, "ntfsimg": ntfsimg, "drivers": drivers, "system": system,
         "image-tools": image_tools,
         "image": image, "lxgpu": lambda: system(lxgpu_only=True)}[job]()
    if (work_dir() / CCACHE_NAME).is_dir() and job in ("sdk-amd64", "sdk-i386", "system", "lxgpu", "image"):
        stats = subprocess.run(["ccache", "--show-stats"], env=build_env(), capture_output=True, text=True)
        annotate("notice", "ccache", stats.stdout)
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
