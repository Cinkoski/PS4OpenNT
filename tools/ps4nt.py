#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and deploy PS4OpenNT drivers and complete LiberNT systems.

  build-drivers    build one, several or all drivers
  build-system     build LiberNT with the chosen drivers as IMG and/or ISO
  deploy-drivers   copy drivers onto an existing LiberNT NTFS volume (offline)
  restore-drivers  undo a deploy-drivers run from its backup
  deploy-system    write a complete LiberNT IMG to a whole disk (/dev/sdX)

On Windows only deploy-system with --image works; the rest needs Linux.
See docs/build-and-deploy.md.
"""

from __future__ import annotations

import argparse
import contextlib
import ctypes
import datetime
import hashlib
import json
import lzma
import mmap
import os
import re
import shlex
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
import zlib
from pathlib import Path, PurePosixPath

WINDOWS = os.name == "nt"
if not WINDOWS:
    import fcntl
    import pwd


ROOT = Path(__file__).resolve().parents[1]
COMPONENTS = ROOT / "package/components.json"
PIN = (ROOT / "integration/libernt/LIBERNT_REVISION").read_text(encoding="ascii").strip()
# The same as in export-libernt-sdk.py.
SDK_FORMAT = 2
LIBERNT_URL = "https://github.com/LiberNT/LiberNT.git"
BUILD_NAME = "output-Clang-amd64-release"
# Test builds that must never be selected by "all".
TEST_ONLY = {"ps4pci-qemutest"}
# LiberNT writes its file inventory here; a Windows installation has no such file.
LIBERNT_MARKER = "Windows/servicing/LiberNT.files"
# Mount points below these belong to removable media and may be unmounted.
MEDIA_ROOTS = ("/media", "/run/media", "/mnt")
SECTOR = 512
CHUNK = 4 * 1024 * 1024
FAT_START, FAT_SECTORS, NTFS_START = 2048, 131072, 133120
MBR_SIGNATURE = bytes.fromhex("55544e4c")
MBR_NTFS_ENTRY = 446 + 16
BLKRRPART = 0x125F
ACL_NAMES = ("system.ntfs_acl", "system.ntfs_security")
IMG_TOOLS = ("clang", "ld.lld", "llvm-objcopy", "make", "cpio", "wimlib-imagex", "hivexsh")


class Error(RuntimeError):
    """A failure reported to the user without a traceback."""


def require(condition: object, message: str) -> None:
    if not condition:
        raise Error(message)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(CHUNK), b""):
            digest.update(chunk)
    return digest.hexdigest()


class Runner:
    """Run commands, or only print them with --dry-run."""

    def __init__(self, dry_run: bool):
        self.dry_run = dry_run

    def __call__(self, args: list[object], cwd: Path = ROOT,
                 env: dict[str, str] | None = None) -> None:
        command = [str(arg) for arg in args]
        print("+ " + shlex.join(command), flush=True)
        if not self.dry_run:
            subprocess.run(command, cwd=cwd, check=True, env={**os.environ, **(env or {})})


def build_as_user(args: argparse.Namespace, command: str, *extra: object,
                  dry_run: bool) -> None:
    """Build in a child process that gives up the root rights a deployment needs.

    The compiler, its cache and the images then stay with the user who called sudo.
    """
    child: list[object] = [
        sys.executable, Path(__file__).resolve(), command, *extra,
        "--work-dir", args.work_dir.resolve(), "--sdk-root", args.sdk_root.resolve(),
        "--libernt-source", args.libernt_source]
    child += ["--fresh"] * args.fresh + ["--dry-run"] * dry_run
    options: dict[str, object] = {}
    if os.geteuid() == 0 and int(os.environ.get("SUDO_UID", 0)):
        user = pwd.getpwuid(int(os.environ["SUDO_UID"]))
        options = {"user": user.pw_uid, "group": user.pw_gid,
                   "extra_groups": os.getgrouplist(user.pw_name, user.pw_gid),
                   "env": {**os.environ, "HOME": user.pw_dir, "USER": user.pw_name,
                           "LOGNAME": user.pw_name}}
        for name in ("SUDO_UID", "SUDO_GID", "SUDO_USER"):
            options["env"].pop(name, None)
    subprocess.run([str(item) for item in child], check=True, **options)


def confirm(question: str, expected: str, assume_yes: bool) -> None:
    if assume_yes:
        return
    require(sys.stdin.isatty(), "confirmation needed: run interactively or pass --yes")
    answer = input(f"{question}\nType {expected} to continue: ")
    require(answer.strip() == expected, "cancelled")


# ------------------------------------------------------------- selection ----


class Selection:
    """The packages and components behind the names given on the command line."""

    def __init__(self, names: list[str], *, exact: bool, boot: bool = False,
                 path: Path = COMPONENTS):
        data = json.loads(path.read_text(encoding="utf-8"))
        self.packages = {item["id"]: item for item in data["driver_packages"]}
        self.components = {item["id"]: item for item in data["components"]}
        names = [name for value in names for name in value.split(",") if name]
        require(names, "name at least one driver, or use: all")
        unknown = sorted(set(names) - {"all"} - set(self.packages) - set(self.components))
        require(not unknown, "unknown drivers: " + ", ".join(unknown)
                + " (see: tools/ps4nt.py list)")

        self.ids: set[str] = set()
        self.selected_packages: set[str] = set()
        self.added: set[str] = set()
        self.exact = exact
        for name in names:
            if name == "all":
                for package in self.packages:
                    self.add_package(package)
                self.ids.update(
                    key for key, item in self.components.items()
                    if key not in TEST_ONLY and self.installs(item))
            elif name in self.packages:
                self.add_package(name)
            else:
                self.ids.add(name)
        if boot and not exact:
            for name, package in self.packages.items():
                if package.get("boot_critical") and name not in self.selected_packages:
                    self.added.add(name)
                    self.add_package(name)

    @staticmethod
    def installs(component: dict) -> bool:
        return any(component.get(key) for key in ("install", "install_amd64", "install_i386"))

    def add_package(self, name: str) -> None:
        if name in self.selected_packages:
            return
        self.selected_packages.add(name)
        self.ids.update(item["component"] for item in self.packages[name]["files"])
        if not self.exact:
            for dependency in self.packages[name].get("requires", ()):
                if dependency not in self.selected_packages:
                    self.added.add(dependency)
                    self.add_package(dependency)

    def ordered(self) -> list[str]:
        return [key for key in self.components if key in self.ids]

    def architectures(self) -> list[str]:
        found = {arch for key in self.ids for arch in self.components[key]["architectures"]}
        return [arch for arch in ("amd64", "i386") if arch in found]

    def describe(self) -> None:
        print("components: " + ", ".join(self.ordered()))
        if self.added:
            print("added as dependencies: " + ", ".join(sorted(self.added))
                  + " (--exact leaves them out)")


# -------------------------------------------------------------- building ----


class Builder:
    def __init__(self, args: argparse.Namespace, run: Runner):
        self.args = args
        self.run = run
        self.work = args.work_dir.resolve()
        self.sdk = args.sdk_root.resolve()
        self.source = args.libernt_source
        self.components = self.work / "components"
        self.stage = self.work / "ps4nt"
        self.package = self.stage / "package"
        self.env: dict[str, str] = {}
        llvm = Path.home() / ".local/opt/rosbe/llvm"
        if "LIBERNT_CLANG_ROOT" not in os.environ and (llvm / "bin/clang").exists():
            self.env["LIBERNT_CLANG_ROOT"] = str(llvm)

    def sdk_current(self, arch: str) -> bool:
        try:
            manifest = json.loads((self.sdk / arch / "manifest.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return False
        return (manifest.get("format") == SDK_FORMAT and manifest.get("revision") == PIN
                and manifest.get("arch") == arch)

    def build(self, selection: Selection) -> None:
        """Build the selected components and stage only those as a package."""
        chosen: list[object] = []
        for component in selection.ordered():
            chosen += ["--component", component]
        if not getattr(self.args, "no_build", False):
            self.compile(selection, chosen)
        self.run([sys.executable, ROOT / "tools/package-ps4-components.py",
                  "--components-root", self.components, "--output", self.package,
                  "--force", *chosen])

    def compile(self, selection: Selection, chosen: list[object]) -> None:
        arches = selection.architectures()
        missing = [arch for arch in arches if not self.sdk_current(arch)]
        if missing:
            command: list[object] = [
                sys.executable, ROOT / "tools/prepare-libernt-sdk.py",
                "--libernt-source", self.source,
                "--work-dir", self.work / "sdk-work", "--output", self.sdk]
            for arch in missing:
                command += ["--arch", arch]
            self.run(command)
        command = [sys.executable, ROOT / "tools/build-ps4-components.py",
                   "--sdk-root", self.sdk, "--output-root", self.components]
        for arch in arches:
            command += ["--arch", arch]
        command += chosen
        if self.args.fresh:
            command.append("--fresh")
        self.run(command, env=self.env)

    def installed_files(self) -> list[tuple[Path, str]]:
        """Return (host file, path on the system volume) from the staged package."""
        manifest = self.package / "manifest.json"
        if not manifest.is_file():
            require(self.run.dry_run, f"missing package: {manifest}")
            return []
        result = []
        for record in json.loads(manifest.read_text(encoding="utf-8"))["files"]:
            # Drivers/ holds the per-driver folders for installation on a live system.
            if not record["path"].startswith("Windows/"):
                continue
            source = self.package / record["path"]
            require(sha256(source) == record["sha256"], f"package hash mismatch: {source}")
            result.append((source, record["path"]))
        return result

    def system(self, selection: Selection, formats: set[str], output: Path) -> None:
        """Build LiberNT with the selection in it and publish the requested images."""
        require(" " not in str(self.work), "--work-dir must not contain spaces")
        if "img" in formats and not self.run.dry_run:
            missing = [tool for tool in IMG_TOOLS if not shutil.which(tool)]
            require(not missing, "missing host tools for the IMG: " + ", ".join(missing))
        self.build(selection)
        self.run([ROOT / "tools/build-libernt-ps4.sh", "--prepare-only",
                  "--work-dir", self.work, "--libernt-source", self.source])
        tree = self.work / "residual/LiberNT"
        build = tree / BUILD_NAME
        files = self.installed_files()
        overlay = self.stage / "overlay.lst"
        if not self.run.dry_run:
            write_if_changed(overlay, overlay_list(files))
        # The kernel's catalog only matters to user-mode images; see the documentation.
        catalog = ";".join(str(source) for source, _ in files
                           if source.suffix.lower() in {".dll", ".exe"})
        ci_include = ROOT / "integration/libernt/cmake/ps4-ci-catalog.cmake"
        self.run(["./configure.sh", "-a", "amd64", "--release",
                  "-DMESA_GALLIUM_FROM_SOURCE=OFF",
                  "-DBOOTLOADER_WIM_RAMDISK=ON",
                  f"-DPREINSTALL_EXTRA_FILE_LIST={overlay}",
                  f"-DLIVECD_EXTRA_FILE_LIST={overlay}",
                  f"-DCMAKE_PROJECT_REACTOS_INCLUDE={ci_include}",
                  f"-DPS4OPENNT_CI_SYSTEM_FILES={catalog}",
                  *self.args.configure_arg], cwd=tree)
        self.run(["ninja", "-C", build, "host-tools", "liberntiso"])

        if "iso" in formats:
            self.publish(build / "LiberNT.iso", output / "LiberNT-ps4.iso")
        if "img" in formats:
            self.publish(self.usb_image(selection, tree, build, files),
                         output / "LiberNT-ps4.img")

    def usb_image(self, selection: Selection, tree: Path, build: Path,
                  files: list[tuple[Path, str]]) -> Path:
        media = self.stage / "media"
        iso = self.stage / "iso"
        if not self.run.dry_run:
            for path in (media, iso):
                shutil.rmtree(path, ignore_errors=True)
                path.mkdir(parents=True)
            collect_boot_files(build / "boot/bootcd.effective.lst", iso)
        groups: dict[str, list[str]] = {"USB_SYS": [], "PS4_BIN": [], "PS4_BIN32": [],
                                        "PS4_INF": [str(ROOT / "platform/ps4/ps4sb.inf")]}
        for source, destination in files:
            folder = PurePosixPath(destination).parent.as_posix().lower()
            groups[{"windows/system32/drivers": "USB_SYS", "windows/system32": "PS4_BIN",
                    "windows/syswow64": "PS4_BIN32", "windows/inf": "PS4_INF"}[folder]
                   ].append(str(source))
        command: list[object] = [
            "make", "-C", ROOT / "boot/uefi", "ps4-usb-persist", f"B={media}", f"ISO={iso}",
            f"LIBERNT_SRC={tree}", f"LIBERNT_BUILD={build}",
            *(f"{key}={' '.join(value)}" for key, value in groups.items())]
        if "ps4gpu" not in selection.ids:
            command.append("USBIMG_DRVDB=--native-drvdb")
        # The staging trees need several GiB, more than a tmpfs /tmp may have.
        self.run(command, env={"TMPDIR": str(media)})
        return media / "ps4-usb-persist/LiberNT-usb.img"

    def publish(self, source: Path, destination: Path) -> None:
        print(f"+ copy {source} -> {destination}")
        if self.run.dry_run:
            return
        require(source.is_file(), f"build did not produce {source}")
        destination.parent.mkdir(parents=True, exist_ok=True)
        temporary = destination.with_name(destination.name + ".tmp")
        shutil.copyfile(source, temporary)
        temporary.replace(destination)
        print(f"{destination}: {destination.stat().st_size} bytes, sha256 {sha256(destination)}")


def write_if_changed(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.is_file() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8")


def overlay_list(files: list[tuple[Path, str]]) -> str:
    """Name the files the way LiberNT's own image lists do, so they replace its copies."""
    folders = {"windows/system32/drivers": "reactos/system32/drivers",
               "windows/system32": "reactos/system32",
               "windows/syswow64": "reactos/SysWOW64", "windows/inf": "reactos/inf"}
    lines = [f"reactos/inf/ps4sb.inf={ROOT / 'platform/ps4/ps4sb.inf'}"]
    for source, destination in files:
        path = PurePosixPath(destination)
        lines.append(f"{folders[path.parent.as_posix().lower()]}/{path.name}={source}")
    return "\n".join(lines) + "\n"


def collect_boot_files(listing: Path, iso: Path) -> None:
    """Lay out the ISO files boot/uefi needs without extracting the ISO."""
    wanted = {"boot.wim": "boot.wim", "efi/boot/bootx64.efi": "efi/boot/bootx64.efi",
              "efi/libernt/boot/bcd": "efi/LiberNT/Boot/BCD",
              "efi/libernt/boot/winload.efi": "efi/LiberNT/Boot/winload.efi"}
    for line in listing.read_text(encoding="utf-8").splitlines():
        name, separator, source = line.partition("=")
        destination = wanted.pop(name.strip("/").lower(), None) if separator else None
        if destination:
            (iso / destination).parent.mkdir(parents=True, exist_ok=True)
            (iso / destination).symlink_to(source)
    require(not wanted, f"{listing} does not name: " + ", ".join(sorted(wanted)))


# ----------------------------------------------------------------- disks ----


def lsblk(device: Path | None = None) -> list[dict]:
    command = ["lsblk", "--json", "--bytes", "--output",
               "NAME,PATH,TYPE,TRAN,SIZE,RO,MODEL,SERIAL,FSTYPE,LABEL,UUID,LOG-SEC,"
               "MOUNTPOINTS,MAJ:MIN"]
    if device:
        command.append(str(device))
    return json.loads(subprocess.check_output(command, text=True))["blockdevices"]


def descendants(device: dict) -> list[dict]:
    found = []
    for child in device.get("children", []):
        found += [child, *descendants(child)]
    return found


def mounts(device: dict) -> list[str]:
    return [point for item in [device, *descendants(device)]
            for point in item.get("mountpoints") or [] if point]


def device_path(value: Path) -> Path:
    require(str(value).startswith("/dev/"), f"not a device path: {value}")
    try:
        path = value.resolve(strict=True)
    except OSError as error:
        raise Error(f"no such device: {value}") from error
    require(stat.S_ISBLK(path.stat().st_mode), f"not a block device: {value}")
    return path


def check_disk(disk: dict, allow_internal: bool) -> None:
    """Refuse a disk this machine runs from, and by default every non-USB disk."""
    name = disk["path"]
    require(not disk.get("blocked"), f"{name} {disk.get('blocked')}; refusing")
    # Windows gives every volume a drive letter, so there a mount says nothing about its use.
    for point in [] if WINDOWS else mounts(disk):
        require(any(point == root or point.startswith(root + "/") for root in MEDIA_ROOTS),
                f"{name} is in use by this system ({point}); refusing")
    require(all(item["type"] == "part" for item in descendants(disk)),
            f"{name} backs an active LVM, RAID or encrypted volume; refusing")
    require(disk.get("tran") == "usb" or allow_internal,
            f"{name} is not a USB disk (transport: {disk.get('tran') or 'unknown'}); "
            "pass --allow-internal only if this really is the target")


def disk_summary(disk: dict) -> str:
    return (f"{disk['path']}: {(disk.get('model') or 'unknown model').strip()}, "
            f"serial {disk.get('serial') or 'unknown'}, {disk['size'] / 1e9:.1f} GB, "
            f"transport {disk.get('tran') or 'unknown'}")


# --------------------------------------------------------- Windows disks ----


WINDOWS_QUERY = """
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Console]::OutputEncoding = New-Object Text.UTF8Encoding $false
@{
  disks = @(Get-Disk | Select-Object Number, FriendlyName, SerialNumber, UniqueId, Size,
    LogicalSectorSize, Signature, IsBoot, IsSystem, IsOffline, IsReadOnly,
    @{ Name = 'Bus'; Expression = { [string]$_.BusType } })
  volumes = @(Get-CimInstance Win32_Volume | Select-Object DeviceID, Name, Label, FileSystem)
  pagefiles = @(Get-CimInstance Win32_PageFileUsage | ForEach-Object { $_.Name })
} | ConvertTo-Json -Depth 4 -Compress
"""
GENERIC_READ, GENERIC_WRITE = 0x80000000, 0x40000000
FSCTL_LOCK_VOLUME = 0x90018
FSCTL_DISMOUNT_VOLUME = 0x90020
FSCTL_EXTEND_VOLUME = 0x900F0
IOCTL_DISK_UPDATE_PROPERTIES = 0x70140
IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS = 0x560000
# ERROR_INVALID_FUNCTION, ERROR_NOT_READY and ERROR_NO_MEDIA_IN_DRIVE: an optical
# drive, a RAM disk or an empty card reader.
NO_DISK_ERRORS = {1, 21, 1112}


def windows_query() -> dict:
    # PowerShell 7 leaves a module path behind that breaks Windows PowerShell's own modules.
    env = {key: value for key, value in os.environ.items() if key.upper() != "PSMODULEPATH"}
    shell = Path(os.environ["SystemRoot"], "System32/WindowsPowerShell/v1.0/powershell.exe")
    result = subprocess.run(
        [str(shell), "-NoProfile", "-NonInteractive", "-Command", WINDOWS_QUERY],
        env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE)
    require(result.returncode == 0, "PowerShell could not list the disks")
    return json.loads(result.stdout)


@contextlib.contextmanager
def windows_handle(path: str, access: int):
    """Open a disk or volume device. Access 0 allows queries without Administrator."""
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateFileW.restype = ctypes.c_void_p
    kernel32.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32,
                                     ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32,
                                     ctypes.c_void_p]
    # FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING; a volume path must not end in "\\".
    handle = kernel32.CreateFileW(path.rstrip("\\"), access, 3, None, 3, 0, None)
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        yield handle
    finally:
        kernel32.CloseHandle(ctypes.c_void_p(handle))


def windows_ioctl(handle: int, code: int, data: bytes = b"", size: int = 0) -> bytes:
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.DeviceIoControl.argtypes = [
        ctypes.c_void_p, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_void_p,
        ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.c_void_p]
    result, returned = ctypes.create_string_buffer(size or 1), ctypes.c_uint32()
    if not kernel32.DeviceIoControl(handle, code, data or None, len(data),
                                    result if size else None, size,
                                    ctypes.byref(returned), None):
        raise ctypes.WinError(ctypes.get_last_error())
    return result.raw[:returned.value]


def volume_extents(volume: str) -> list[tuple[int, int, int]]:
    """Return (disk number, start, length) for each part of a volume."""
    try:
        with windows_handle(volume, 0) as handle:
            data = windows_ioctl(handle, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, size=8 + 24 * 128)
    except OSError as error:
        # Skipping a disk volume would also skip its pagefile check and its lock.
        if getattr(error, "winerror", None) in NO_DISK_ERRORS:
            return []
        raise Error(f"cannot tell which disk holds {volume}: {error}") from error
    return [struct.unpack_from("<I4xqq", data, 8 + 24 * index)
            for index in range(struct.unpack_from("<I", data)[0])]


def windows_disks() -> list[dict]:
    """Describe the disks in the form lsblk() returns."""
    data = windows_query()
    volumes = [{"path": item["DeviceID"], "type": "part", "fstype": item["FileSystem"],
                "label": item["Label"], "extents": volume_extents(item["DeviceID"]),
                "mountpoints": [] if item["Name"] == item["DeviceID"] else [item["Name"]]}
               for item in data["volumes"]]
    disks = []
    for item in data["disks"]:
        number = item["Number"]
        own = [volume for volume in volumes
               if number in {extent[0] for extent in volume["extents"]}]
        paged = [name for name in data["pagefiles"] for volume in own
                 for point in volume["mountpoints"] if name.lower().startswith(point.lower())]
        blocked = ("holds the running Windows" if item["IsBoot"] or item["IsSystem"]
                   else f"holds {paged[0]}" if paged
                   else "holds a volume that spans several disks"
                   if any(len({extent[0] for extent in volume["extents"]}) > 1 for volume in own)
                   else "is offline; bring it online in Disk Management first"
                   if item["IsOffline"] else None)
        disks.append({
            "path": rf"\\.\PhysicalDrive{number}", "number": number, "type": "disk",
            "tran": item["Bus"].lower(), "size": item["Size"], "ro": item["IsReadOnly"],
            "model": item["FriendlyName"], "serial": (item["SerialNumber"] or "").strip() or None,
            "log-sec": item["LogicalSectorSize"], "maj:min": item["UniqueId"],
            "signature": item["Signature"], "blocked": blocked, "children": own})
    return disks


def windows_disk(value: Path) -> dict:
    match = re.fullmatch(r"(?:[\\/]{2}[.?][\\/]PhysicalDrive)?(\d+)[\\/]?", str(value), re.I)
    require(match, f"not a disk: {value}; use its number from Get-Disk or \\\\.\\PhysicalDriveN")
    number = int(match[1])
    disks = windows_disks()
    found = [disk for disk in disks if disk["number"] == number]
    require(found, f"no such disk: {value}")
    # Windows resolves a collision by rewriting one signature, which the BCD then misses.
    for other in disks:
        require(other["number"] == number
                or other["signature"] != int.from_bytes(MBR_SIGNATURE, "little"),
                f"{other['path']} is another LiberNT disk with the same disk signature; "
                "disconnect it first")
    return found[0]


def windows_volume_of(path: Path) -> str:
    """Return the volume GUID path that holds a file, or "" for a network share."""
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    point, name = ctypes.create_unicode_buffer(32768), ctypes.create_unicode_buffer(64)
    if not kernel32.GetVolumePathNameW(str(path), point, len(point)):
        raise ctypes.WinError(ctypes.get_last_error())
    kernel32.GetVolumeNameForVolumeMountPointW(point, name, len(name))
    return name.value


@contextlib.contextmanager
def locked_volumes(disk: dict):
    """Keep Windows off the disk. Works for removable disks too, which cannot go offline."""
    with contextlib.ExitStack() as handles:
        for volume in disk["children"]:
            name = (volume["mountpoints"] or [volume["path"]])[0]
            handle = handles.enter_context(
                windows_handle(volume["path"], GENERIC_READ | GENERIC_WRITE))
            for attempt in range(20):
                try:
                    windows_ioctl(handle, FSCTL_LOCK_VOLUME)
                    break
                except PermissionError as error:
                    require(attempt < 19, f"{name} is in use ({error.strerror}); close the "
                            "programs and windows that use it. Nothing was written")
                    time.sleep(0.5)
            windows_ioctl(handle, FSCTL_DISMOUNT_VOLUME)
        yield


def refresh_windows_disk(device: str) -> None:
    with windows_handle(device, GENERIC_READ | GENERIC_WRITE) as handle:
        windows_ioctl(handle, IOCTL_DISK_UPDATE_PROPERTIES)


def grow_windows_ntfs(number: int, sectors: int) -> None:
    """Grow the filesystem to the size its partition already has."""
    wanted = [(number, NTFS_START * SECTOR, sectors * SECTOR)]
    for _ in range(30):
        found = [item["DeviceID"] for item in windows_query()["volumes"]
                 if item["FileSystem"] == "NTFS" and volume_extents(item["DeviceID"]) == wanted]
        if found:
            break
        time.sleep(1)
    require(found, "the image was written and verified, but Windows does not show its NTFS "
            "partition, so it was not grown; retry, or pass --no-expand")
    with windows_handle(found[0], GENERIC_READ | GENERIC_WRITE) as handle:
        windows_ioctl(handle, FSCTL_EXTEND_VOLUME, struct.pack("<q", sectors))


def write_windows_disk(image: Path, disk: dict, expand: bool) -> None:
    device = disk["path"]
    with locked_volumes(disk):
        # Drop the old partitions before their volumes are unlocked, also after a failure.
        try:
            sector = write_image(image, device, disk["size"], expand)
        except BaseException:
            with contextlib.suppress(OSError):
                refresh_windows_disk(device)
            raise
        refresh_windows_disk(device)
    if expand:
        grow_windows_ntfs(disk["number"],
                          struct.unpack_from("<I", sector, MBR_NTFS_ENTRY + 12)[0])
    # Raw disks need aligned memory, hence mmap.
    with open(device, "rb", buffering=0) as stream, mmap.mmap(-1, SECTOR) as current:
        require(stream.readinto(current) == SECTOR and current[:] == sector,
                f"Windows changed the MBR of {device}, probably its disk signature, so LiberNT "
                "would not boot; disconnect other LiberNT disks and deploy again")
    print(f"LiberNT is on {device}. Eject it in Windows before you disconnect it.")


# -------------------------------------------------------- driver deploy ----


def find(root: Path, relative: str) -> tuple[Path, bool]:
    """Resolve a Windows path regardless of case; ntfs-3g itself is case-sensitive.

    Returns the path and whether it exists. Without this, copying System32 next to
    an existing system32 would create a second folder that LiberNT never reads.
    """
    path = root
    parts = PurePosixPath(relative).parts
    for index, part in enumerate(parts):
        matches = []
        if path.is_dir():
            matches = [name for name in os.listdir(path) if name.lower() == part.lower()]
        require(len(matches) <= 1, f"{path} has several entries named {part}: {matches}; "
                "remove the wrong copy first")
        if not matches:
            return path.joinpath(*parts[index:]), False
        path /= matches[0]
        require(not path.is_symlink(), f"refusing to follow a link: {path}")
    return path, True


def holds_ntfs(item: dict) -> bool:
    if item.get("fstype"):
        return item["fstype"].lower() == "ntfs"
    # lsblk takes the type from udev, which containers and rescue systems may lack.
    try:
        with open(item["path"], "rb") as stream:
            return stream.read(11)[3:] == b"NTFS    "
    except OSError:
        return False


@contextlib.contextmanager
def volume(target: Path, *, write: bool, allow_internal: bool):
    """Yield the root of a LiberNT NTFS volume given as a mount point, partition or disk."""
    if target.is_dir():
        root = target.resolve()
        require(root != Path("/"), "refusing to use the running system as the target")
        yield root
        return
    device = device_path(target)
    disks = [disk for disk in lsblk() if str(device) in
             {item["path"] for item in [disk, *descendants(disk)]}]
    require(len(disks) == 1, f"cannot identify the disk of {device}")
    check_disk(disks[0], allow_internal)
    print(disk_summary(disks[0]))
    candidates = [item for item in [disks[0], *descendants(disks[0])]
                  if holds_ntfs(item)
                  and str(device) in {item["path"], disks[0]["path"]}]
    require(candidates, f"no NTFS partition found on {device}")
    require(len(candidates) == 1, "several NTFS partitions; name one of: "
            + ", ".join(item["path"] for item in candidates))
    partition = candidates[0]
    existing = [point for point in partition.get("mountpoints") or [] if point]
    if existing:
        yield Path(existing[0])
        return
    require(os.geteuid() == 0, f"mounting {partition['path']} needs root; use sudo, "
            "or mount it yourself and pass the mount point")
    with tempfile.TemporaryDirectory(prefix="ps4nt-") as directory:
        kind = "ntfs-3g" if shutil.which("ntfs-3g") else "ntfs3"
        subprocess.run(["mount", "-t", kind, "-o", "rw" if write else "ro",
                        partition["path"], directory], check=True)
        try:
            yield Path(directory)
        finally:
            subprocess.run(["sync", "-f", directory], check=False)
            subprocess.run(["umount", directory], check=True)


def check_libernt(root: Path, force: bool) -> None:
    require(find(root, "Windows/system32/ntoskrnl.exe")[1],
            f"{root} does not hold an installed system")
    require(find(root, LIBERNT_MARKER)[1] or force,
            f"{root} has no {LIBERNT_MARKER}: this may be a Windows installation. "
            "Pass --force-target only for an older LiberNT")


def same_filesystem(first: Path, second: Path) -> bool:
    return first.stat().st_dev == second.stat().st_dev


def copy_in_place(source: Path, destination: Path) -> None:
    """Replace contents but keep the file record, ACL and short name of an existing file."""
    created = not destination.exists()
    with source.open("rb") as src, destination.open("wb" if created else "r+b") as dst:
        shutil.copyfileobj(src, dst, CHUNK)
        dst.truncate()
        dst.flush()
        os.fsync(dst.fileno())
    if created:
        inherit_security(destination)
    require(sha256(destination) == sha256(source), f"read-back mismatch: {destination}")


def system_file_security() -> bytes:
    """O:BA G:SY D:(A;;FA;;;SY)(A;;FA;;;BA)(A;;0x1200a9;;;BU), self-relative."""
    def sid(*parts: int) -> bytes:
        return struct.pack("<BB6s", 1, len(parts), b"\0\0\0\0\0\5") + struct.pack(
            f"<{len(parts)}I", *parts)

    system, admins, users = sid(18), sid(32, 544), sid(32, 545)
    aces = b"".join(struct.pack("<BBHI", 0, 0, 8 + len(who), mask) + who
                    for mask, who in ((0x1F01FF, system), (0x1F01FF, admins),
                                      (0x1200A9, users)))
    acl = struct.pack("<BBHHH", 2, 0, 8 + len(aces), 3, 0) + aces
    owner, group = 20, 20 + len(admins)
    return struct.pack("<BBHIIII", 1, 0, 0x8004, owner, group, 0,
                       group + len(system)) + admins + system + acl


def inherit_security(path: Path) -> None:
    """Give a new file the security descriptor of a neighbour of the same type.

    Files in a freshly built image have none that ntfs-3g can read, and its own
    default lets Everyone write, so fall back to an ordinary system-file one.
    Windows gives a new file the entries that its folder passes on.
    """
    if WINDOWS:
        return
    for neighbour in sorted(path.parent.iterdir()):
        if neighbour == path or neighbour.suffix.lower() != path.suffix.lower():
            continue
        for name in ACL_NAMES:
            with contextlib.suppress(OSError):
                os.setxattr(path, name, os.getxattr(neighbour, name))
                return
    for name in ACL_NAMES:
        with contextlib.suppress(OSError):
            os.setxattr(path, name, system_file_security())
            return


def deploy_files(root: Path, files: list[tuple[Path, str]], backup_root: Path,
                 dry_run: bool, assume_yes: bool) -> Path | None:
    """Copy files onto a mounted system volume, backing up what they replace."""
    changes = []
    for source, relative in files:
        path, exists = find(root, relative)
        require(find(root, str(PurePosixPath(relative).parent))[1],
                f"missing folder on the target: {path.parent}")
        before = sha256(path) if exists else None
        after = sha256(source)
        action = "same" if before == after else "replace" if exists else "create"
        print(f"  {action:8}{path.relative_to(root)}")
        if action != "same":
            changes.append({"source": source, "path": path.relative_to(root).as_posix(),
                            "before": before, "after": after})
    if not changes:
        print("target is already up to date")
        return None
    if any(PurePosixPath(item["path"]).suffix.lower() in {".dll", ".exe"} for item in changes):
        print("note: these user-mode files are not in the installed kernel's image catalog. They "
              "load normally, except in processes that accept only Microsoft-signed images.")
    if dry_run:
        print("dry run: nothing was written")
        return None
    confirm(f"Write {len(changes)} files to {root}?", "yes", assume_yes)

    backup_root.mkdir(parents=True, exist_ok=True)
    require(not same_filesystem(backup_root, root),
            "--backup-dir must not be on the target volume")
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S-")
    backup = Path(tempfile.mkdtemp(prefix=stamp, dir=backup_root))
    for item in changes:
        if item["before"]:
            saved = backup / "files" / item["path"]
            saved.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(root / item["path"], saved)
            require(sha256(saved) == item["before"], f"backup mismatch: {saved}")
    (backup / "backup.json").write_text(json.dumps(
        [{key: item[key] for key in ("path", "before", "after")} for item in changes],
        indent=2) + "\n", encoding="utf-8")
    subprocess.run(["sync", "-f", str(backup)], check=True)
    print(f"backup: {backup}")
    try:
        for item in changes:
            copy_in_place(item["source"], root / item["path"])
    except BaseException:
        print("copy failed; restoring the previous files", file=sys.stderr)
        restore_files(root, backup, force=True)
        raise
    print(f"deployed {len(changes)} files. One boot activates them.")
    return backup


def restore_files(root: Path, backup: Path, force: bool) -> None:
    items = json.loads((backup / "backup.json").read_text(encoding="utf-8"))
    for item in items:
        relative = PurePosixPath(item["path"])
        require(not relative.is_absolute() and ".." not in relative.parts,
                f"unsafe path in backup: {relative}")
        path, exists = find(root, item["path"])
        current = sha256(path) if exists else None
        require(force or current in (item["before"], item["after"]),
                f"{path} changed after the deployment; pass --force to overwrite it")
        if item["before"]:
            require(sha256(backup / "files" / item["path"]) == item["before"],
                    f"damaged backup: {item['path']}")
    for item in items:
        path, exists = find(root, item["path"])
        if item["before"]:
            copy_in_place(backup / "files" / item["path"], path)
        elif exists:
            path.unlink()
    print(f"restored {len(items)} files from {backup}")


# -------------------------------------------------------- system deploy ----


def image_layout(sector: bytes, image_size: int) -> None:
    """Accept only the two-partition disk image made by boot/uefi/bundle/build-usbimg.sh."""
    require(len(sector) == SECTOR and sector[510:] == b"\x55\xaa",
            "image has no MBR; deploy-system needs the IMG, not the ISO")
    fat_start, fat_size = struct.unpack_from("<II", sector, 446 + 8)
    start, size = struct.unpack_from("<II", sector, MBR_NTFS_ENTRY + 8)
    require((sector[446 + 4], fat_start, fat_size, sector[MBR_NTFS_ENTRY + 4], start)
            == (0x0C, FAT_START, FAT_SECTORS, 0x07, NTFS_START)
            and not any(sector[478:510]) and sector[440:444] == MBR_SIGNATURE,
            "not a PS4 LiberNT disk image; build one with: ps4nt.py build-system --format img")
    require((start + size) * SECTOR == image_size, "image is truncated or has trailing data")


def is_zip(path: Path) -> bool:
    return path.suffix.lower() == ".zip"


@contextlib.contextmanager
def zipped_image(path: Path):
    """Yield the open ZIP and its only IMG, the form in which CI publishes an image."""
    try:
        with zipfile.ZipFile(path) as archive:
            members = [item for item in archive.infolist()
                       if not item.is_dir() and item.filename.lower().endswith(".img")]
            require(len(members) == 1, f"{path} must hold exactly one .img, not {len(members)}")
            require(not members[0].flag_bits & 1, f"{path} is encrypted")
            yield archive, members[0]
    except (zipfile.BadZipFile, zlib.error, lzma.LZMAError, EOFError,
            NotImplementedError) as error:
        raise Error(f"damaged or unsupported ZIP {path}: {error}") from error


def image_size(path: Path) -> int:
    """Check the layout of an IMG, also inside a ZIP, and return its size."""
    if is_zip(path):
        with zipped_image(path) as (archive, member), archive.open(member) as stream:
            sector, size = stream.read(SECTOR), member.file_size
    else:
        with path.open("rb") as stream:
            sector, size = stream.read(SECTOR), path.stat().st_size
    image_layout(sector, size)
    return size


@contextlib.contextmanager
def unpacked_image(path: Path, dry_run: bool):
    """Yield the IMG, extracted from a ZIP for the time it is needed.

    A dry run only reads the ZIP through, which checks its CRC, and yields the ZIP.
    """
    if not is_zip(path):
        yield path
        return
    # The folder of the ZIP is on a real disk; /tmp may be a tmpfs without the space.
    with contextlib.ExitStack() as cleanup:
        with zipped_image(path) as (archive, member):
            if dry_run:
                image, target = path, Path(os.devnull)
            else:
                free = shutil.disk_usage(path.parent).free
                require(free > member.file_size, f"extracting {path} needs "
                        f"{member.file_size / 1e9:.1f} GB in {path.parent}, "
                        f"which has {free / 1e9:.1f} GB free")
                # A fixed name, so the names stored in the ZIP never reach the filesystem.
                image = target = Path(cleanup.enter_context(tempfile.TemporaryDirectory(
                    prefix="ps4nt-", dir=path.parent))) / "LiberNT-ps4.img"
            print(f"{'checking' if dry_run else 'extracting'} {member.filename} from {path}",
                  flush=True)
            # Reading to the end verifies the CRC.
            with archive.open(member) as source, target.open("wb") as destination:
                shutil.copyfileobj(source, destination, CHUNK)
        yield image


def expanded_mbr(sector: bytes, disk_size: int) -> bytes:
    """Grow the NTFS entry to the end of the disk, keeping the disk signature BCD refers to."""
    end = min(disk_size // SECTOR, 2**32 - 1) // 2048 * 2048
    result = bytearray(sector)
    struct.pack_into("<I", result, MBR_NTFS_ENTRY + 12, end - NTFS_START)
    return bytes(result)


def open_disk(device: Path | str):
    if WINDOWS:
        return open(device, "r+b", buffering=0)
    # O_EXCL fails while the kernel has a mount, RAID, LVM or btrfs user of the disk.
    return os.fdopen(os.open(device, os.O_RDWR | os.O_EXCL | os.O_CLOEXEC), "r+b", buffering=0)


def write_image(image: Path, device: Path | str, disk_size: int, expand: bool) -> bytes:
    """Write and read back the image. The MBR goes last, so a partial write cannot boot.

    Returns the MBR as written. Windows needs whole sectors for raw disk I/O, which
    image_layout() guarantees also for the last chunk, and aligned memory, hence mmap.
    """
    size = image.stat().st_size
    buffer = memoryview(mmap.mmap(-1, CHUNK))
    with open_disk(device) as disk, image.open("rb") as source:
        def put(offset: int, data: bytes) -> None:
            view = memoryview(data)
            disk.seek(offset)
            while view:
                view = view[disk.write(view):]

        put(0, buffer)
        put(disk_size - CHUNK, buffer)  # backup GPT
        mbr = source.read(SECTOR)
        digest = hashlib.sha256()
        offset, shown = SECTOR, 0
        while count := source.readinto(buffer):
            put(offset, buffer[:count])
            digest.update(buffer[:count])
            offset += count
            if offset * 10 // size > shown:
                shown = offset * 10 // size
                print(f"  written {shown * 10}%", flush=True)
        require(offset == size, "image changed while it was written")
        os.fsync(disk.fileno())
        if not WINDOWS:  # which never caches raw disk access
            os.posix_fadvise(disk.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
        disk.seek(SECTOR)
        actual, left = hashlib.sha256(), size - SECTOR
        while left:
            count = disk.readinto(buffer[:min(left, CHUNK)])
            require(count, "unexpected end of disk during read-back")
            actual.update(buffer[:count])
            left -= count
        require(actual.digest() == digest.digest(), "read-back mismatch: the disk is not usable")
        buffer[:SECTOR] = expanded_mbr(mbr, disk_size) if expand else mbr
        put(0, buffer[:SECTOR])
        os.fsync(disk.fileno())
    print("  read-back verified")
    return bytes(buffer[:SECTOR])


def reread_partitions(device: Path) -> None:
    for attempt in range(20):
        fd = os.open(device, os.O_RDONLY | os.O_CLOEXEC)
        try:
            fcntl.ioctl(fd, BLKRRPART)
            break
        except OSError:
            if attempt == 19:
                raise
            time.sleep(0.5)
        finally:
            os.close(fd)
    if shutil.which("udevadm"):
        subprocess.run(["udevadm", "settle", "--timeout=30"], check=False)


def unmount_disk(device: Path, allow_internal: bool) -> None:
    (disk,) = lsblk(device)
    check_disk(disk, allow_internal)
    for point in sorted(mounts(disk), key=len, reverse=True):
        subprocess.run(["umount", point], check=True)


def write_linux_disk(image: Path, device: Path, disk: dict,
                     args: argparse.Namespace) -> None:
    unmount_disk(device, args.allow_internal)
    write_image(image, device, disk["size"], not args.no_expand)
    reread_partitions(device)
    if not args.no_expand:
        # Desktop automounters may have grabbed the new partitions already.
        unmount_disk(device, args.allow_internal)
        parts = descendants(lsblk(device)[0])
        require(len(parts) == 2, f"{device} does not show the two LiberNT partitions")
        subprocess.run(["ntfsresize", "--force", "--no-progress-bar", parts[1]["path"]],
                       check=True, stdin=subprocess.DEVNULL)
    subprocess.run(["sync"], check=True)
    print(f"LiberNT is on {device}. It is unmounted and can be disconnected.")


def identify(value: Path, allow_internal: bool) -> tuple[Path | str, dict]:
    if WINDOWS:
        disk = windows_disk(value)
        device = disk["path"]
    else:
        device = device_path(value)
        (disk,) = lsblk(device)
    require(disk["type"] in ("disk", "loop"), f"{device} is a {disk['type']}, not a whole disk")
    require(not disk["ro"], f"{device} is read-only")
    require(disk["log-sec"] == SECTOR, f"{device} does not use 512-byte sectors")
    check_disk(disk, allow_internal)
    return device, disk


def identify_again(value: Path, identity: dict, allow_internal: bool) -> tuple[Path | str, dict]:
    device, disk = identify(value, allow_internal)
    for key in ("path", "size", "serial", "model", "maj:min"):
        require(disk[key] == identity[key], f"{value} is a different disk than at the start")
    return device, disk


def check_image(image: Path, disk: dict) -> None:
    """Refuse an image that is not for a PS4, does not fit or lies on the target disk."""
    require(disk["size"] >= image_size(image) + CHUNK, f"{disk['path']} is too small for {image}")
    if WINDOWS:
        on_target = {volume["path"] for volume in disk["children"]}
        where = windows_volume_of(image)
    else:
        on_target = {item["maj:min"] for item in [disk, *descendants(disk)]}
        number = image.stat().st_dev
        where = f"{os.major(number)}:{os.minor(number)}"
    require(where not in on_target, "the image is stored on the target disk")


def check_host(args: argparse.Namespace) -> None:
    """Fail for a missing right or tool before a long build or extraction."""
    if args.dry_run:
        return
    if WINDOWS:
        require(ctypes.windll.shell32.IsUserAnAdmin(),
                "writing a disk needs a terminal started with Run as administrator")
        return
    require(os.geteuid() == 0, "writing a disk needs root; use sudo. "
            "A build still runs as the user who called sudo")
    require(args.no_expand or shutil.which("ntfsresize"),
            "ntfsresize (package ntfs-3g) is missing; install it or pass --no-expand")


def deploy_image(image: Path, value: Path, identity: dict, args: argparse.Namespace) -> None:
    device, disk = identify_again(value, identity, args.allow_internal)
    check_image(image, disk)
    print(disk_summary(disk))
    for part in descendants(disk):
        # On Windows the drive letter says more than the GUID path.
        name = (part["mountpoints"] or [part["path"]])[0] if WINDOWS else part["path"]
        print(f"  {name} {part.get('fstype') or '-'} {part.get('label') or ''}")
    if args.dry_run:
        print(f"dry run: would erase {device} and write {image}")
        return
    confirm(f"This ERASES everything on {device}.", str(device), args.yes)
    if WINDOWS:
        # Numbers are reused, so the prompt may have outlived the disk it named.
        _, disk = identify_again(value, identity, args.allow_internal)
        write_windows_disk(image, disk, not args.no_expand)
    else:
        write_linux_disk(image, device, disk, args)


# ------------------------------------------------------------- commands ----


def command_list(args: argparse.Namespace, run: Runner) -> None:
    selection = Selection(["all"], exact=True)
    print("drivers:")
    for name, package in selection.packages.items():
        notes = []
        if package.get("requires"):
            notes.append("needs " + ", ".join(package["requires"]))
        if package.get("boot_critical"):
            notes.append("boot-critical")
        print(f"  {name:12}" + "; ".join(notes))
    print("components without a driver of their own:")
    print("  " + ", ".join(sorted(set(selection.components) - set(selection.packages))))


def command_build_drivers(args: argparse.Namespace, run: Runner) -> None:
    selection = Selection(args.drivers, exact=True)
    print("components: " + ", ".join(selection.ordered()))
    builder = Builder(args, run)
    builder.build(selection)
    print(f"binaries: {builder.package}")


def command_build_system(args: argparse.Namespace, run: Runner) -> None:
    formats = {"img", "iso"} if args.format == "both" else {args.format}
    # Without the PS4 storage, USB and PCI drivers a PS4 cannot reach its boot disk.
    selection = Selection(args.drivers, exact=args.exact, boot="img" in formats)
    selection.describe()
    if "iso" in formats:
        print("note: the ISO boots PCs and virtual machines. A PS4 cannot boot an ISO; use the IMG.")
    Builder(args, run).system(selection, formats, args.output.resolve())


def command_deploy_drivers(args: argparse.Namespace, run: Runner) -> None:
    selection = Selection(args.drivers, exact=args.exact)
    selection.describe()
    require(all(selection.installs(selection.components[key]) for key in selection.ids),
            "this selection contains a component that is never installed")
    # Check the target before a long build, and stay read-only until the copy.
    with volume(args.target, write=False, allow_internal=args.allow_internal) as root:
        check_libernt(root, args.force_target)
    # Staging the package only touches the build cache, so a dry run may do that.
    plan_only = args.dry_run and not args.no_build
    build_as_user(args, "build-drivers", *selection.ordered(),
                  *["--no-build"] * args.no_build, dry_run=plan_only)
    if plan_only:
        print("dry run: add --no-build to list the file changes for already built drivers")
        return
    files = Builder(args, run).installed_files()
    require(files, "nothing to deploy")
    with volume(args.target, write=not args.dry_run, allow_internal=args.allow_internal) as root:
        check_libernt(root, args.force_target)
        deploy_files(root, files, args.backup_dir.resolve(), args.dry_run, args.yes)


def command_restore_drivers(args: argparse.Namespace, run: Runner) -> None:
    with volume(args.target, write=not args.dry_run, allow_internal=args.allow_internal) as root:
        check_libernt(root, args.force_target)
        if args.dry_run:
            for item in json.loads((args.backup / "backup.json").read_text(encoding="utf-8")):
                print(f"  {'restore' if item['before'] else 'delete':8}{item['path']}")
            return
        confirm(f"Restore {args.backup} to {root}?", "yes", args.yes)
        restore_files(root, args.backup, args.force)


def command_deploy_system(args: argparse.Namespace, run: Runner) -> None:
    require(args.image or args.drivers, "name the drivers to build in (or all), or pass --image")
    require(not (args.image and args.drivers), "--image already contains its drivers")
    _, identity = identify(args.disk, args.allow_internal)
    require(args.serial is None or identity.get("serial") == args.serial,
            f"{args.disk} has serial {identity.get('serial') or 'unknown'}, not {args.serial}")
    print(disk_summary(identity))
    check_host(args)
    if args.image:
        source = args.image.resolve(strict=True)
        check_image(source, identity)
        with unpacked_image(source, args.dry_run) as image:
            deploy_image(image, args.disk, identity, args)
        return
    build_as_user(args, "build-system", *args.drivers, "--format", "img",
                  "--output", args.output.resolve(), *["--exact"] * args.exact,
                  *(f"--configure-arg={value}" for value in args.configure_arg),
                  dry_run=args.dry_run)
    image = args.output.resolve() / "LiberNT-ps4.img"
    if args.dry_run:
        print(f"dry run: would then erase {identity['path']} and write {image}")
        return
    deploy_image(image, args.disk, identity, args)


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)

    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--dry-run", action="store_true",
                        help="show what would happen without building or writing")

    build = argparse.ArgumentParser(add_help=False)
    build.add_argument("--work-dir", type=Path, default=ROOT / f"out/libernt-{PIN}")
    build.add_argument("--sdk-root", type=Path, default=ROOT / "out/libernt-sdk")
    build.add_argument("--libernt-source", default=os.environ.get("LIBERNT_SOURCE", LIBERNT_URL),
                       help="LiberNT checkout or Git URL (default: %(default)s)")
    build.add_argument("--fresh", action="store_true", help="reconfigure the drivers from scratch")

    system = argparse.ArgumentParser(add_help=False)
    system.add_argument("--output", type=Path, default=ROOT / "out/images")
    system.add_argument("--configure-arg", action="append", default=[], metavar="ARG",
                        help="extra argument for LiberNT's configure.sh; repeatable")

    exact = argparse.ArgumentParser(add_help=False)
    exact.add_argument("--exact", action="store_true",
                       help="use only the named drivers, without required or boot drivers")

    target = argparse.ArgumentParser(add_help=False)
    target.add_argument("--yes", action="store_true", help="do not ask for confirmation")
    target.add_argument("--allow-internal", action="store_true",
                        help="accept a disk that is not connected over USB")

    ntfs = argparse.ArgumentParser(add_help=False)
    ntfs.add_argument("--target", type=Path, required=True,
                      help="LiberNT NTFS volume: /dev/sdXN, /dev/sdX or a mount point")
    ntfs.add_argument("--force-target", action="store_true",
                      help=f"accept a system without {LIBERNT_MARKER}")

    names = "driver or component names, or: all"
    sub = commands.add_parser("list", help="list the drivers", parents=[common])
    sub.set_defaults(run=command_list)

    sub = commands.add_parser("build-drivers", parents=[common, build],
                              help="build one, several or all drivers")
    sub.add_argument("drivers", nargs="+", help=names)
    sub.add_argument("--no-build", action="store_true",
                     help="only package the drivers as built before")
    sub.set_defaults(run=command_build_drivers)

    sub = commands.add_parser("build-system", parents=[common, build, system, exact],
                              help="build LiberNT with drivers as IMG or ISO")
    sub.add_argument("drivers", nargs="+", help=names)
    sub.add_argument("--format", choices=("img", "iso", "both"), default="img",
                     help="img: PS4 disk image; iso: PC/VM live and setup medium")
    sub.set_defaults(run=command_build_system)

    sub = commands.add_parser("deploy-drivers", parents=[common, build, exact, target, ntfs],
                              help="copy drivers onto an existing LiberNT volume")
    sub.add_argument("drivers", nargs="+", help=names)
    sub.add_argument("--no-build", action="store_true",
                     help="use the drivers as built before")
    sub.add_argument("--backup-dir", type=Path, default=ROOT / "out/driver-backups")
    sub.set_defaults(run=command_deploy_drivers)

    sub = commands.add_parser("restore-drivers", parents=[common, target, ntfs],
                              help="undo deploy-drivers from its backup")
    sub.add_argument("backup", type=Path, help="backup folder printed by deploy-drivers")
    sub.add_argument("--force", action="store_true", help="overwrite files changed since")
    sub.set_defaults(run=command_restore_drivers)

    sub = commands.add_parser("deploy-system", parents=[common, build, system, exact, target],
                              help="erase a disk and write a complete LiberNT to it")
    sub.add_argument("drivers", nargs="*", help=names + "; leave out with --image")
    sub.add_argument("--disk", type=Path, required=True,
                     help="whole target disk, e.g. /dev/sdb; on Windows its number in Get-Disk")
    sub.add_argument("--image", type=Path,
                     help="write this IMG, or a ZIP holding one, instead of building")
    sub.add_argument("--serial", help="refuse any disk whose serial (lsblk, Get-Disk) differs")
    sub.add_argument("--no-expand", action="store_true",
                     help="keep the image's partition size instead of filling the disk")
    sub.set_defaults(run=command_deploy_system)
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if WINDOWS:
        require(args.command == "list" or getattr(args, "image", None),
                "on Windows this script can only write a ready image "
                "(deploy-system --image); use Linux or WSL for the rest")
        sys.stdout.reconfigure(errors="replace")  # disk names on a legacy code page
    args.run(args, Runner(args.dry_run))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except KeyboardInterrupt:
        raise SystemExit("interrupted")
    except (Error, OSError, ValueError, subprocess.CalledProcessError) as error:
        raise SystemExit(f"error: {error}")
