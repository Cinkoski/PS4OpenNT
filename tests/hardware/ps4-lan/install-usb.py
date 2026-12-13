#!/usr/bin/env python3
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import tempfile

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


def target():
    disk = DISK.resolve(strict=True)
    devices = json.loads(subprocess.check_output([
        "lsblk", "--json", "--bytes", "--output",
        "NAME,PATH,TRAN,SERIAL,SIZE,TYPE,LOG-SEC,RO,FSTYPE,LABEL,MOUNTPOINTS", disk,
    ]))["blockdevices"]
    (device,) = devices
    expected = ("disk", "usb", DISK_SERIAL, DISK_BYTES, SECTOR_BYTES, False)
    if tuple(device[k] for k in ("type", "tran", "serial", "size", "log-sec", "ro")) != expected:
        raise RuntimeError("target is not the expected writable 1 TB USB SSD")
    parts = device.get("children", [])
    for (number, fstype, label), part in zip(
        ((1, "vfat", "LIBERNTBOOT"), (2, "ntfs", "LiberNT")), parts, strict=True
    ):
        expected_path = Path(f"{DISK}-part{number}").resolve(strict=True)
        if (part["path"], part["fstype"], part["label"]) != (str(expected_path), fstype, label):
            raise RuntimeError("target partitions do not match the existing LiberNT disk")
    if any(device["mountpoints"]):
        raise RuntimeError("the whole target disk is mounted")
    return disk, parts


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
    (expected,) = [checksum for checksum, name in (
        line.split(maxsplit=1) for line in manifest.splitlines() if line.strip()
    ) if name.lstrip("*") == image.name]
    source.seek(0)
    if sha256(source, size) != expected:
        raise RuntimeError("image SHA-256 does not match the manifest")
    source.seek(0)
    return size, expected


def open_device(bus, device, mode):
    access = {"rb": "r", "wb": "w", "r+b": "rw"}[mode]
    flags = GLib.Variant("i", os.O_EXCL | os.O_CLOEXEC)
    reply, fds = bus.call_with_unix_fd_list_sync(
        SERVICE, OBJECTS + device.name, BLOCK, "OpenDevice",
        GLib.Variant("(sa{sv})", (access, {"flags": flags})),
        GLib.VariantType.new("(h)"), Gio.DBusCallFlags.NONE, 180_000,
    )
    fd = fds.get(reply.unpack()[0])
    entry = os.fstat(fd)
    if not stat.S_ISBLK(entry.st_mode) or entry.st_rdev != device.stat().st_rdev:
        os.close(fd)
        raise RuntimeError("UDisks returned a different device")
    return os.fdopen(fd, mode)


def unmounted_target(expected_disk):
    disk, parts = target()
    if disk != expected_disk or any(any(part["mountpoints"]) for part in parts):
        raise RuntimeError("target changed or is still mounted")
    return parts


def udisks_call(bus, device, interface, method, args, timeout=30_000):
    return bus.call_sync(SERVICE, OBJECTS + device.name, SERVICE + "." + interface,
                         method, args, None, Gio.DBusCallFlags.NONE, timeout)


def rescan(bus, disk):
    udisks_call(bus, disk, "Block", "Rescan", GLib.Variant("(a{sv})", ({},)))
    subprocess.run(["udevadm", "settle", "--timeout=15"], check=True)


def restore_mbr_signature(bus, disk):
    parts = unmounted_target(disk)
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
    unmounted_target(disk)


def expand_ntfs(bus, disk):
    part = Path(unmounted_target(disk)[1]["path"])
    sysfs = Path("/sys/class/block") / part.name
    if int((sysfs / "start").read_text()) != NTFS_START:
        raise RuntimeError("unexpected NTFS partition offset")
    max_bytes = DISK_BYTES - NTFS_START * SECTOR_BYTES
    resize = GLib.Variant("(ta{sv})", (0, {}))
    udisks_call(bus, part, "Partition", "Resize", resize)
    subprocess.run(["udevadm", "settle", "--timeout=15"], check=True)
    restore_mbr_signature(bus, disk)
    part_bytes = int((sysfs / "size").read_text()) * SECTOR_BYTES
    if not max_bytes - 1024**2 <= part_bytes <= max_bytes:
        raise RuntimeError("the NTFS partition did not grow to the end of the disk")
    udisks_call(bus, part, "Filesystem", "Resize", resize, timeout=180_000)
    print(f"LiberNT NTFS expanded on {part} ({part_bytes} bytes).", flush=True)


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
            pending.replace(path)
        finally:
            pending.unlink(missing_ok=True)


def main():
    global DISK, DISK_SERIAL
    parser = argparse.ArgumentParser(description="Replace a verified LiberNT system on an unmounted USB SSD.")
    parser.add_argument("image", type=Path, help="USB image next to SHA256SUMS.txt and build-known_hosts")
    parser.add_argument("--disk", required=True, type=Path,
                        help="specific /dev/disk/by-id path for the target whole disk")
    parser.add_argument("--serial", required=True,
                        help="expected physical disk serial reported by lsblk")
    parser.add_argument("--dry-run", action="store_true", help="validate the image and USB SSD without changing them")
    args = parser.parse_args()
    DISK = args.disk
    DISK_SERIAL = args.serial
    image = args.image.resolve(strict=True)
    if not image.is_file():
        raise RuntimeError("image must be a regular file")
    pin_path = Path.home() / ".ssh/ps4-libernt/build-known_hosts"
    if not pin_path.parent.is_dir():
        raise RuntimeError("the local PS4 SSH configuration directory is missing")
    pin = load_host_pin(image)
    with image.open("rb") as source:
        size, expected = validate_image(source, image)
        disk, parts = target()
        print(f"Verified image {image.name} and target {disk} (SSD serial {DISK_SERIAL}).", flush=True)
        if args.dry_run:
            return
        bus = Gio.bus_get_sync(Gio.BusType.SYSTEM)
        for part in reversed(parts):
            if any(part["mountpoints"]):
                subprocess.run(["udisksctl", "unmount", "--block-device", part["path"]], check=True)
        unmounted_target(disk)
        print("Replacing both partitions. Authorize the write in the system dialog.", flush=True)
        with open_device(bus, disk, "wb") as output:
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
        update_host_pin(pin, pin_path)
        rescan(bus, disk)
        expand_ntfs(bus, disk)
        print("Both partitions are unmounted; the USB SSD can be disconnected.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, GLib.Error, subprocess.CalledProcessError) as error:
        sys.exit(f"USB installation stopped: {error}")
