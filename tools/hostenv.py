# SPDX-License-Identifier: GPL-3.0-or-later
"""Differences between Linux and Windows build hosts. On Linux this changes nothing.

On Windows the build uses RosBE, the toolchain of LiberNT, in an environment of its
own, so that neither the user's PATH nor an installed Visual Studio can change it.
"""

from __future__ import annotations

import importlib.util
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path


WINDOWS = os.name == "nt"
ROSBE_VERSION = "20261015"
ROSBE_URL = "https://github.com/LiberNT/libernt-build-toolchain"
# What the build uses of RosBE; the folder names carry the version of the tool.
ROSBE_TOOLS = ("llvm/bin/clang.exe", "mingw-gcc/x86_64-w64-mingw32/bin/x86_64-w64-mingw32-gcc.exe",
               "cmake-*/bin/cmake.exe", "ninja-*/ninja.exe", "win_flex_bison-*/bison.exe")
MINGW = "mingw-gcc/x86_64-w64-mingw32"
# GCC's programs need libwinpthread-1.dll, which RosBE keeps only here.
MINGW_DLLS = f"{MINGW}/x86_64-w64-mingw32/sysroot/usr/x86_64-w64-mingw32/bin"
PYTHON_MODULES = {"mako": "mako", "yaml": "pyyaml", "packaging": "packaging"}
# A compiler, CMake or LiberNT's configure.cmd would take settings from these.
UNWANTED = {"CC", "CXX", "CFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS", "CPATH", "C_INCLUDE_PATH",
            "CPLUS_INCLUDE_PATH", "LIBRARY_PATH", "INCLUDE", "LIB", "VCINSTALLDIR", "ROS_ARCH"}
# LiberNT marks its sources as text, which Git for Windows would check out with CRLF.
GIT_CONFIG = {"core.autocrlf": "false", "core.eol": "lf", "core.longpaths": "true"}
# cmd cuts a command at 8191 characters, and configure.cmd adds some of its own.
MAX_CONFIGURE = 7000
# The length of the work directory in the Windows CI, the longest one tested.
TESTED_WORK_LENGTH = 40
MIN_FREE_GIB = 20


def default_work_dir(root: Path, pin: str) -> Path:
    # Some tools of RosBE fail on paths over 260 characters.
    return root / "out" / (f"l-{pin[:8]}" if WINDOWS else f"libernt-{pin}")


def remove_tree(path: Path) -> None:
    """Remove a folder. Windows refuses while a virus scanner has a file open."""
    for attempt in range(10 if WINDOWS else 1):
        try:
            shutil.rmtree(path)
            return
        except PermissionError:
            if not WINDOWS or attempt == 9:
                raise
            time.sleep(0.5)


# ---------------------------------------------------------------- RosBE ----


def rosbe_missing(root: Path) -> list[str]:
    return [tool for tool in ROSBE_TOOLS if not any(root.glob(tool))]


def find_rosbe() -> Path:
    if root := os.environ.get("ROSBE_ROOT"):
        missing = rosbe_missing(Path(root))
        if missing:
            raise RuntimeError(f"ROSBE_ROOT is {root}, which lacks {', '.join(missing)}")
        return Path(root)
    installed = Path(os.environ.get("LOCALAPPDATA", "")) / "RosBE/pkgs"
    for root in sorted(installed.glob("*"), reverse=True):
        if not rosbe_missing(root):
            return root
    raise RuntimeError(f"RosBE not found in {installed}; install it from {ROSBE_URL} "
                       "or set ROSBE_ROOT to its folder")


def git_root() -> Path:
    """The folder of Git for Windows, whose sh runs LiberNT's feeds script."""
    if git := shutil.which("git"):
        # Asking Git also works for the launchers that package managers put on PATH.
        core = subprocess.run([git, "--exec-path"], capture_output=True, text=True).stdout.strip()
        for parent in Path(core).parents:
            if (parent / "bin/sh.exe").is_file():
                return parent
    raise RuntimeError("Git for Windows not found; install it from https://git-scm.com")


def build_env(rosbe: Path) -> dict[str, str]:
    """The current environment with a PATH of only RosBE, Python, Windows and Git."""
    env = {key: value for key, value in os.environ.items()
           if key.upper() not in UNWANTED | {"PATH"}}
    git, windows = git_root(), Path(os.environ["SystemRoot"])
    paths = [Path(sys.executable).parent, rosbe / "llvm/bin",
             *(path for name in ("cmake-*/bin", "ninja-*", "win_flex_bison-*")
               for path in sorted(rosbe.glob(name))[-1:]),
             rosbe / MINGW / "bin", rosbe / MINGW_DLLS,
             windows / "System32", windows, windows / "System32/Wbem",
             windows / "System32/WindowsPowerShell/v1.0", git / "cmd", git / "bin"]
    if ccache := shutil.which("ccache"):
        paths.append(Path(ccache).parent)
    # For patch. Its find and sort must not hide the ones of Windows, so it is last.
    paths.append(git / "usr/bin")
    env.update(PATH=os.pathsep.join(str(path) for path in paths), ROSBE_ROOT=str(rosbe),
               PYTHONUTF8="1")
    env.setdefault("LIBERNT_CLANG_ROOT", (rosbe / "llvm").as_posix())
    first = int(env.get("GIT_CONFIG_COUNT") or 0)
    # The tools start each other, and each one activates the environment.
    if first < len(GIT_CONFIG) or env.get(f"GIT_CONFIG_KEY_{first - 1}") != [*GIT_CONFIG][-1]:
        for index, (key, value) in enumerate(GIT_CONFIG.items(), first):
            env.update({f"GIT_CONFIG_KEY_{index}": key, f"GIT_CONFIG_VALUE_{index}": value})
        env["GIT_CONFIG_COUNT"] = str(first + len(GIT_CONFIG))
    return env


def long_paths_enabled() -> bool:
    import winreg

    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                            r"SYSTEM\CurrentControlSet\Control\FileSystem") as key:
            return winreg.QueryValueEx(key, "LongPathsEnabled")[0] == 1
    except OSError:
        return False


def check(work: Path) -> tuple[list[str], list[str]]:
    """Return what prevents a build in this folder on Windows, and what may."""
    errors, warnings = [], []
    try:
        rosbe = find_rosbe()
        components = rosbe / "rosbe-components.json"
        if ROSBE_VERSION not in rosbe.as_posix() and not (
                components.is_file()
                and ROSBE_VERSION in components.read_text(encoding="utf-8", errors="replace")):
            warnings.append(f"{rosbe} is not RosBE {ROSBE_VERSION}, the tested version")
        if " " in str(rosbe):
            errors.append(f"the RosBE folder has a space in its path: {rosbe}; make a link with "
                          f'mklink /J C:\\RosBE "{rosbe}" and set ROSBE_ROOT=C:\\RosBE')
    except RuntimeError as error:
        errors.append(str(error))
    try:
        git_root()
    except RuntimeError as error:
        errors.append(str(error))
    modules = [package for name, package in PYTHON_MODULES.items()
               if not importlib.util.find_spec(name)]
    if modules:
        errors.append(f"missing Python packages; run: {sys.executable} -m pip install "
                      + " ".join(modules))
    if " " in str(work):
        errors.append(f"the build folder has a space in its path: {work}; pass --work-dir")
    if len(str(work)) > TESTED_WORK_LENGTH:
        warnings.append(f"{work} is a long path; if a tool cannot find a file, use a shorter "
                        "one, such as C:\\src\\PS4OpenNT or --work-dir C:\\w")
    if not long_paths_enabled():
        warnings.append("long paths are off; set LongPathsEnabled as docs/build-and-deploy.md says")
    existing = next(path for path in (work, *work.parents) if path.exists())
    free = shutil.disk_usage(existing).free >> 30
    if free < MIN_FREE_GIB:
        warnings.append(f"only {free} GiB free on the drive of {work}")
    return errors, warnings


def activate(work: Path) -> list[str]:
    """Give this process and its children the build environment; return warnings."""
    if not WINDOWS:
        return []
    errors, warnings = check(work)
    if errors:
        raise RuntimeError("; ".join(errors))
    env = build_env(find_rosbe())
    for name in set(os.environ) - set(env):
        del os.environ[name]
    os.environ.update(env)
    return warnings


# -------------------------------------------------------------- LiberNT ----


def configure(tree: Path, arch: str, options: list[str], run) -> None:
    """Configure LiberNT for a Clang release build. run(args, cwd=...) starts a command."""
    if not WINDOWS:
        run(["./configure.sh", "-a", arch, "--release", *options], cwd=tree)
        return
    # configure.cmd fetches no feeds. Without Zydis, CMake leaves KDBG out of the kernel.
    if "--no-feeds-update" not in options:
        run([str(git_root() / "bin/sh.exe"), "scripts/feeds", "update", "--paths",
             "External/zydis,External/zydis/dependencies/zycore", "fex-arm64ec"], cwd=tree)
    rosbe = find_rosbe()
    compiler = (rosbe / MINGW / "bin/x86_64-w64-mingw32-").as_posix()
    options = [option for option in options if option != "--no-feeds-update"]
    options += [f"-DHOST_TOOLS_C_COMPILER={compiler}gcc.exe",
                f"-DHOST_TOOLS_CXX_COMPILER={compiler}g++.exe",
                f"-DHOST_TOOLS_PATH_DIRS={(rosbe / MINGW_DLLS).as_posix()}"]
    wrong = [option for option in options if not option.startswith("-D") or " " in option]
    if wrong:
        raise RuntimeError(f"configure.cmd cannot take these options: {wrong}")
    command = ["cmd", "/d", "/c", ".\\configure.cmd", "/clang", "/release", f"/arch={arch}",
               *options]
    if len(" ".join(command)) > MAX_CONFIGURE:
        raise RuntimeError("the configure command is too long for Windows")
    build = tree / f"output-Clang-{arch}-release"
    cache = build / "CMakeCache.txt"
    cache.unlink(missing_ok=True)
    (build / "build.ninja").unlink(missing_ok=True)
    try:
        run(command, cwd=tree)
        # configure.cmd reports most of its own errors with exit code 0.
        for name in ("CMakeCache.txt", "build.ninja", f"{arch}-cxx-runtime/reactos-runtime.json"):
            if not (build / name).is_file():
                raise RuntimeError(f"configure.cmd did not write {build / name}")
        if not re.search(rf"^ARCH:\w+={arch}$",
                         cache.read_text(encoding="utf-8", errors="replace"), re.M):
            raise RuntimeError(f"{cache} is not for {arch}")
    except BaseException:
        # The next run would take a cache for a configured build.
        cache.unlink(missing_ok=True)
        raise
