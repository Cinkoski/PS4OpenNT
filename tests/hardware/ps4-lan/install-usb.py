#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import hashlib
import json
import os
from pathlib import Path
import pwd
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import time

from gi.repository import Gio, GLib


DISK = None
DISK_SERIAL = None
DISK_BYTES = 1024209543168
SECTOR_BYTES = 512
NTFS_START = 133120
MBR_SIGNATURE = b"UTNL"
SERVICE = "org.freedesktop.UDisks2"
BLOCK = SERVICE + ".Block"
OBJECTS = "/org/freedesktop/UDisks2/block_devices/"
CHUNK = 4 * 1024 * 1024
METADATA_WIPE_BYTES = 4 * 1024 * 1024
MAX_PARTITION_ALIGNMENT_BYTES = 16 * 1024 * 1024
UDEV_TIMEOUT = 30
DBUS_TIMEOUT = 20


def target():
    disk = DISK.resolve(strict=True)
    devices = json.loads(subprocess.check_output([
        "lsblk", "--json", "--bytes", "--output",
        "NAME,PATH,TRAN,SERIAL,SIZE,TYPE,LOG-SEC,RO,FSTYPE,LABEL,MOUNTPOINTS", disk,
    ]))["blockdevices"]
    (device,) = devices
    expected = ("disk", "usb", DISK_SERIAL, DISK_BYTES, SECTOR_BYTES, False)
    if tuple(device[k] for k in ("type", "tran", "serial", "size", "log-sec", "ro")) != expected:
        raise RuntimeError("target is not the expected writable USB disk: check --serial and --bytes")
    parts = device.get("children", [])
    return disk, parts


def partitions(parts):
    result = []
    for part in parts:
        result.append(part)
        result.extend(partitions(part.get("children", [])))
    return result


def mounted_parts(parts):
    return [part for part in partitions(parts) if any(part.get("mountpoints", []))]


def is_libernt_layout(disk, parts):
    if len(parts) != 2:
        return False
    for (number, fstype, label), part in zip(
        ((1, "vfat", "LIBERNTBOOT"), (2, "ntfs", "LiberNT")), parts, strict=True
    ):
        expected_path = Path(f"{disk}{number}")
        if (
            Path(part["path"]).resolve(strict=False) != expected_path.resolve(strict=False)
            or part["fstype"] != fstype
            or part["label"] != label
        ):
            return False
    return True


def require_libernt_layout(expected_disk):
    disk, parts = target()
    if disk != expected_disk:
        raise RuntimeError("target disk changed")
    if not is_libernt_layout(disk, parts):
        raise RuntimeError("target does not have the expected LiberNT partitions")
    return parts


def sha256(stream, size):
    sha = hashlib.sha256()
    while size:
        data = stream.read(min(size, CHUNK))
        if not data:
            raise OSError("unexpected end of image or disk")
        sha.update(data)
        size -= len(data)
    return sha.hexdigest()


def mbr_ntfs_size(mbr):
    if len(mbr) != SECTOR_BYTES or mbr[510:] != b"\x55\xaa":
        raise RuntimeError("missing DOS partition table")
    fat_start, fat_size = struct.unpack_from("<II", mbr, 454)
    ntfs_start, ntfs_size = struct.unpack_from("<II", mbr, 470)
    if ((mbr[446], mbr[450], fat_start, fat_size, mbr[466], ntfs_start)
            != (0x80, 0x0C, 2048, 131072, 0x07, NTFS_START)
            or any(mbr[478:510]) or not ntfs_size
            or (ntfs_start + ntfs_size) * SECTOR_BYTES > DISK_BYTES):
        raise RuntimeError("unexpected LiberNT partition layout")
    return ntfs_size * SECTOR_BYTES


def validate_image(source, image):
    size = os.fstat(source.fileno()).st_size
    mbr = source.read(SECTOR_BYTES)
    if mbr_ntfs_size(mbr) + NTFS_START * SECTOR_BYTES != size or mbr[440:444] != MBR_SIGNATURE:
        raise RuntimeError("unexpected LiberNT image size or disk signature")
    manifest = (image.parent / "SHA256SUMS.txt").read_text(encoding="ascii")
    matches = []
    for line in manifest.splitlines():
        if not line.strip():
            continue
        fields = line.split(maxsplit=1)
        if len(fields) == 2 and fields[1].lstrip("*") == image.name:
            matches.append(fields[0])
    if len(matches) != 1:
        raise RuntimeError("image manifest must contain exactly one entry for this image")
    expected = matches[0].lower()
    if len(expected) != 64 or any(ch not in "0123456789abcdef" for ch in expected):
        raise RuntimeError("image manifest contains an invalid SHA-256")
    source.seek(0)
    if sha256(source, size) != expected:
        raise RuntimeError("image SHA-256 does not match the manifest")
    source.seek(0)
    return size, expected


def open_device(bus, device, mode):
    flags = os.O_CLOEXEC | os.O_EXCL
    if mode == "rb":
        flags |= os.O_RDONLY
    elif mode in ("wb", "r+b"):
        flags |= os.O_RDWR
    else:
        raise ValueError(f"unsupported device mode: {mode}")
    if os.geteuid() == 0:
        fd = os.open(device, flags)
        entry = os.fstat(fd)
        if not stat.S_ISBLK(entry.st_mode) or entry.st_rdev != device.stat().st_rdev:
            os.close(fd)
            raise RuntimeError("opened a different block device")
        return os.fdopen(fd, mode)

    access = {"rb": "r", "wb": "w", "r+b": "rw"}[mode]
    reply, fds = bus.call_with_unix_fd_list_sync(
        SERVICE, OBJECTS + device.name, BLOCK, "OpenDevice",
        GLib.Variant("(sa{sv})", (access, {})),
        GLib.VariantType.new("(h)"), Gio.DBusCallFlags.NONE, 180_000,
    )
    fd = fds.get(reply.unpack()[0])
    entry = os.fstat(fd)
    if not stat.S_ISBLK(entry.st_mode) or entry.st_rdev != device.stat().st_rdev:
        os.close(fd)
        raise RuntimeError("UDisks returned a different device")
    return os.fdopen(fd, mode)


def unmounted_target(expected_disk, require_layout=False):
    disk, parts = target()
    if disk != expected_disk:
        raise RuntimeError("target disk changed")
    if require_layout and not is_libernt_layout(disk, parts):
        raise RuntimeError("target does not have the expected LiberNT partitions")
    if mounted_parts(parts):
        raise RuntimeError("target changed or is still mounted")
    return parts


def udisks_call(bus, device, interface, method, args, timeout=30_000):
    deadline = time.monotonic() + DBUS_TIMEOUT
    last = None
    while time.monotonic() < deadline:
        try:
            return bus.call_sync(
                SERVICE, OBJECTS + device.name, SERVICE + "." + interface,
                method, args, None, Gio.DBusCallFlags.NONE, timeout,
            )
        except GLib.Error as error:
            last = error
            time.sleep(0.5)
    raise last


def wait_for_libernt_layout(expected_disk, timeout=UDEV_TIMEOUT):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        try:
            return require_libernt_layout(expected_disk)
        except (OSError, RuntimeError) as error:
            last = error
            time.sleep(0.5)
    raise RuntimeError(f"timed out waiting for LiberNT partitions: {last}")


def rescan(bus, disk):
    udisks_call(bus, disk, "Block", "Rescan", GLib.Variant("(a{sv})", ({},)))
    subprocess.run(["udevadm", "settle", f"--timeout={UDEV_TIMEOUT}"], check=True)


def restore_mbr_signature(bus, disk):
    parts = unmounted_target(disk, require_layout=True)
    with open_device(bus, disk, "r+b") as device:
        sector = device.read(SECTOR_BYTES)
        if mbr_ntfs_size(sector) != parts[1]["size"]:
            raise RuntimeError("on-disk NTFS partition size differs from the kernel's view")
        # libparted can regenerate the disk ID on resize; winload matches it against the BCD.
        if sector[440:444] != MBR_SIGNATURE:
            repaired = sector[:440] + MBR_SIGNATURE + sector[444:]
            device.seek(0)
            device.write(repaired)
            device.flush()
            os.fsync(device.fileno())
            os.posix_fadvise(device.fileno(), 0, SECTOR_BYTES, os.POSIX_FADV_DONTNEED)
            device.seek(0)
            if device.read(SECTOR_BYTES) != repaired:
                raise OSError("MBR signature repair failed read-back")
    rescan(bus, disk)
    wait_for_libernt_layout(disk)
    unmounted_target(disk, require_layout=True)


def expand_ntfs(bus, disk):
    parts = wait_for_libernt_layout(disk)
    unmounted_target(disk, require_layout=True)
    part = Path(parts[1]["path"]).resolve(strict=True)
    sysfs = Path("/sys/class/block") / part.name
    if int((sysfs / "start").read_text()) != NTFS_START:
        raise RuntimeError("unexpected NTFS partition offset")
    max_bytes = DISK_BYTES - NTFS_START * SECTOR_BYTES
    resize = GLib.Variant("(ta{sv})", (0, {}))
    udisks_call(bus, part, "Partition", "Resize", resize)
    subprocess.run(["udevadm", "settle", f"--timeout={UDEV_TIMEOUT}"], check=True)
    restore_mbr_signature(bus, disk)
    parts = wait_for_libernt_layout(disk)
    part = Path(parts[1]["path"]).resolve(strict=True)
    sysfs = Path("/sys/class/block") / part.name
    part_bytes = int((sysfs / "size").read_text()) * SECTOR_BYTES
    if not max_bytes - MAX_PARTITION_ALIGNMENT_BYTES <= part_bytes <= max_bytes:
        raise RuntimeError("the NTFS partition did not grow to the end of the disk")
    resize_ntfs(bus, part, resize)
    wait_for_ntfs_size(bus, part, part_bytes)
    print(f"LiberNT NTFS expanded on {part} ({part_bytes} bytes).", flush=True)


def resize_ntfs(bus, part, resize):
    try:
        udisks_call(bus, part, "Filesystem", "Resize", resize, timeout=180_000)
    except GLib.Error as error:
        if "Volume is scheduled for check" not in str(error):
            raise
        if os.geteuid() != 0:
            raise RuntimeError(
                "NTFS is scheduled for check; run the installer with sudo"
            ) from error
        subprocess.run(["ntfsresize", "--force", str(part)], check=True)


def read_ntfs_size(stream):
    boot_sector = stream.read(SECTOR_BYTES)
    if len(boot_sector) != SECTOR_BYTES or boot_sector[3:11] != b"NTFS    ":
        raise RuntimeError("target NTFS partition has an invalid boot sector")
    bytes_per_sector = struct.unpack_from("<H", boot_sector, 11)[0]
    sectors_per_cluster = boot_sector[13]
    total_sectors = struct.unpack_from("<Q", boot_sector, 40)[0]
    if bytes_per_sector != SECTOR_BYTES or sectors_per_cluster == 0 or total_sectors == 0:
        raise RuntimeError("target NTFS partition has invalid geometry")
    return total_sectors * bytes_per_sector


def wait_for_ntfs_size(bus, part, part_bytes, timeout=UDEV_TIMEOUT):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        try:
            with open_device(bus, part, "rb") as stream:
                filesystem_bytes = read_ntfs_size(stream)
            if part_bytes - 1024**2 <= filesystem_bytes <= part_bytes:
                return
            last = f"filesystem reports {filesystem_bytes} bytes"
        except (OSError, RuntimeError, ValueError) as error:
            last = str(error)
        time.sleep(0.5)
    raise RuntimeError(f"timed out waiting for NTFS resize: {last}")


def load_host_pin(image):
    path = image.parent / "build-known_hosts"
    pin = path.read_bytes()
    if len(pin.splitlines()) != 1 or not pin.startswith(b"libernt-ps4-ssh-build ssh-ed25519 "):
        raise RuntimeError("expected a single LiberNT build SSH host key")
    subprocess.run(["ssh-keygen", "-l", "-f", path], check=True, stdout=subprocess.DEVNULL)
    return pin


def update_host_pin(pin, path):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as out:
        pending = Path(out.name)
        try:
            out.write(pin)
            out.flush()
            os.fsync(out.fileno())
            os.fchmod(out.fileno(), 0o600)
            pending.replace(path)
            uid, gid = invoking_user()
            os.chown(path, uid, gid)
        finally:
            pending.unlink(missing_ok=True)


def invoking_user():
    if os.geteuid() == 0 and os.environ.get("SUDO_UID"):
        uid = int(os.environ["SUDO_UID"])
        return uid, pwd.getpwuid(uid).pw_gid
    return os.getuid(), os.getgid()


def invoker_home():
    uid, _ = invoking_user()
    return Path(pwd.getpwuid(uid).pw_dir)


def image_on_target(image, disk, parts):
    image_device = image.stat().st_dev
    for part in partitions(parts):
        part_path = Path(part["path"])
        try:
            if image_device == part_path.stat().st_rdev:
                return True
        except OSError:
            pass
    return False


def zero_range(device, offset, size):
    device.seek(offset)
    zero = b"\0" * CHUNK
    while size:
        count = min(size, len(zero))
        written = device.write(zero[:count])
        if written != count:
            raise OSError("short write while clearing stale disk metadata")
        size -= count


def clear_disk_metadata(bus, disk):
    size = DISK_BYTES
    if size <= 2 * METADATA_WIPE_BYTES:
        raise RuntimeError("target disk is unexpectedly small")
    with open_device(bus, disk, "r+b") as device:
        zero_range(device, 0, METADATA_WIPE_BYTES)
        zero_range(device, size - METADATA_WIPE_BYTES, METADATA_WIPE_BYTES)
        device.flush()
        os.fsync(device.fileno())


def disk_prefix_matches(bus, disk, expected_size, expected):
    with open_device(bus, disk, "rb") as saved:
        return sha256(saved, expected_size) == expected


def unmount_all(parts):
    for part in reversed(mounted_parts(parts)):
        subprocess.run(
            ["udisksctl", "unmount", "--block-device", part["path"]],
            check=True,
        )


def install_state_path(image):
    return image.parent / f".{image.name}.install-state"


def save_install_state(path, expected, size):
    uid, gid = invoking_user()
    data = {
        "version": 1,
        "serial": DISK_SERIAL,
        "image_size": size,
        "image_sha256": expected,
    }
    with tempfile.NamedTemporaryFile(dir=path.parent, mode="w", encoding="ascii", delete=False) as out:
        pending = Path(out.name)
        try:
            json.dump(data, out, sort_keys=True)
            out.write("\n")
            out.flush()
            os.fsync(out.fileno())
            os.fchmod(out.fileno(), 0o600)
            pending.replace(path)
            os.chown(path, uid, gid)
        finally:
            pending.unlink(missing_ok=True)


def has_matching_install_state(path, expected, size, disk, parts):
    if not is_libernt_layout(disk, parts):
        return False
    try:
        state = json.loads(path.read_text(encoding="ascii"))
    except (OSError, ValueError):
        return False
    return state == {
        "version": 1,
        "serial": DISK_SERIAL,
        "image_size": size,
        "image_sha256": expected,
    }


def main():
    global DISK, DISK_SERIAL, DISK_BYTES
    parser = argparse.ArgumentParser(description="Replace a verified LiberNT system on an unmounted USB SSD.")
    parser.add_argument("image", type=Path, help="USB image next to SHA256SUMS.txt and build-known_hosts")
    parser.add_argument("--disk", required=True, type=Path,
                        help="specific /dev/disk/by-id path for the target whole disk")
    parser.add_argument("--serial", required=True,
                        help="expected physical disk serial reported by lsblk")
    parser.add_argument("--bytes", type=int, default=DISK_BYTES,
                        help="expected disk size in bytes reported by lsblk --bytes "
                             "(default: %(default)s, the 1 TB qualification SSD)")
    parser.add_argument("--dry-run", action="store_true", help="validate the image and USB SSD without changing them")
    args = parser.parse_args()
    DISK = args.disk
    DISK_SERIAL = args.serial
    DISK_BYTES = args.bytes
    image = args.image.resolve(strict=True)
    if not image.is_file():
        raise RuntimeError("image must be a regular file")
    pin_path = invoker_home() / ".ssh/ps4-libernt/build-known_hosts"
    if not pin_path.parent.is_dir():
        raise RuntimeError("the local PS4 SSH configuration directory is missing")
    pin = load_host_pin(image)
    with image.open("rb") as source:
        size, expected = validate_image(source, image)
        disk, parts = target()
        if image_on_target(image, disk, parts):
            raise RuntimeError("the image must not be stored on the target SSD")
        print(f"Verified image {image.name} and target {disk} (SSD serial {DISK_SERIAL}).", flush=True)
        if args.dry_run:
            return
        bus = Gio.bus_get_sync(Gio.BusType.SYSTEM)
        unmount_all(parts)
        unmounted_target(disk)

        state_path = install_state_path(image)
        resume = disk_prefix_matches(bus, disk, size, expected) or has_matching_install_state(
            state_path, expected, size, disk, parts
        )
        if resume:
            print("USB already contains the verified image; resuming finalization.", flush=True)
        else:
            print("Replacing both partitions and clearing stale partition metadata.", flush=True)
            clear_disk_metadata(bus, disk)
            source.seek(0)
            with open_device(bus, disk, "r+b") as output:
                unmounted_target(disk)
                shutil.copyfileobj(source, output, CHUNK)
                output.flush()
                os.fsync(output.fileno())
                os.posix_fadvise(output.fileno(), 0, size, os.POSIX_FADV_DONTNEED)
            with open_device(bus, disk, "rb") as saved:
                actual = sha256(saved, size)
            if actual != expected:
                raise OSError(f"USB read-back SHA-256 mismatch: {actual}")
            print(f"USB read-back SHA-256: {actual}", flush=True)
            save_install_state(state_path, expected, size)

        rescan(bus, disk)
        wait_for_libernt_layout(disk)
        expand_ntfs(bus, disk)
        update_host_pin(pin, pin_path)
        state_path.unlink(missing_ok=True)
        print("Both partitions are unmounted; the USB SSD can be disconnected.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, GLib.Error, subprocess.CalledProcessError) as error:
        sys.exit(f"USB installation stopped: {error}")
