#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage, activate, verify or revert an approved in-place LiberNT SSD refresh."""

import argparse
import ctypes
import errno
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import stat
import struct
import subprocess
import sys
import tempfile


KERNEL = "windows/system32/ntoskrnl.exe"
BOOT = {"bzimage", "bootargs.txt", "initramfs.cpio.gz", "efi/boot/bootx64.efi",
        "efi/libernt/boot/bcd", "efi/libernt/boot/bootmgfw.efi", "efi/libernt/boot/winload.efi"}
ATTR = "system.ntfs_attrib"
ACL = "system.ntfs_acl"
XATTRS = {ATTR, ACL, "system.ntfs_dos_name", "system.ntfs_streams"}
CATALOG = Path(__file__).resolve().parents[2] / "support/catalog.py"
RECORD = struct.Struct("<Q32s")
LIBC = ctypes.CDLL(None, use_errno=True)
LIBC.getxattr.argtypes = (ctypes.c_char_p, ctypes.c_char_p, ctypes.c_void_p, ctypes.c_size_t)
LIBC.getxattr.restype = ctypes.c_ssize_t


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(value):
    return isinstance(value, str) and re.fullmatch(r"[0-9a-f]{64}", value)


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, f"Duplicate JSON key: {key}")
        result[key] = value
    return result


def allowed_path(volume, path):
    require(isinstance(path, str), "Destination must be a string")
    parts = path.split("/")
    for part in parts:
        require(re.fullmatch(r"[A-Za-z0-9_ .()+,-]+", part) and part.strip(" .") == part
                and not re.fullmatch(r"(?i)(con|prn|aux|nul|com[0-9]|lpt[0-9])",
                                     part.split(".", 1)[0].rstrip()),
                f"Unsafe Windows destination: {path}")
    key = path.lower()
    if volume == "fat":
        require(key in BOOT, f"Unapproved boot path: {path}")
    else:
        require(volume == "ssd" and key.startswith(
            ("windows/", "amd64/", "program files/internet explorer/", "program files/windows nt/"))
            and not any(key == item or key.startswith(item + "/") for item in
                        ("windows/system32/config", "windows/syswow64/config", "windows/repair",
                         "windows/system32/drivers/etc", "windows/unattend.inf")),
            f"Not an in-place system file: {path}")
    return key


def load_manifest(raw, approved):
    require(digest(approved) and hashlib.sha256(raw).hexdigest() == approved,
            "Manifest SHA-256 does not match the separately approved digest")
    manifest = json.loads(raw, object_pairs_hook=unique_object)
    require(isinstance(manifest, dict)
            and set(manifest) == {"version", "volumes", "catalog_table", "catalog_audit", "files"}
            and type(manifest["version"]) is int and manifest["version"] == 1,
            "Expected a version 1 deployment manifest")
    require(digest(manifest["catalog_table"]) and digest(manifest["catalog_audit"]),
            "Missing catalog evidence digests")
    volumes = manifest["volumes"]
    require(isinstance(volumes, dict) and set(volumes) == {"ssd", "fat", "serial"}
            and all(isinstance(value, str) for value in volumes.values())
            and re.fullmatch(r"[0-9A-Fa-f]{16}", volumes["ssd"])
            and re.fullmatch(r"[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}", volumes["fat"])
            and volumes["serial"].strip() == volumes["serial"] and volumes["serial"],
            "Expected NTFS and FAT UUIDs and the disk serial")
    files = manifest["files"]
    require(isinstance(files, list) and files, "Empty release manifest")
    paths, prefixes, catalog = set(), {}, set()
    for item in files:
        require(isinstance(item, dict)
                and set(item) == {"volume", "path", "before", "after", "origin", "catalog"}
                and digest(item["before"]) and digest(item["after"])
                and isinstance(item["origin"], str) and item["origin"].strip()
                and type(item["catalog"]) is bool, f"Invalid manifest entry: {item}")
        volume, path = item["volume"], item["path"]
        key = allowed_path(volume, path)
        require((volume, key) not in paths, f"Duplicate destination: {path}")
        paths.add((volume, key))
        parts = path.split("/")
        for i in range(1, len(parts) + 1):
            prefix = "/".join(parts[:i])
            require(prefixes.setdefault((volume, prefix.lower()), prefix) == prefix,
                    f"Inconsistent Windows path spelling: {path}")
        if item["catalog"]:
            require(volume == "ssd", f"Invalid catalog member: {path}")
            catalog.add(key)
    require(not any((volume, key.rsplit("/", 1)[0]) in paths
                    for volume, key in prefixes if "/" in key), "A file is also a parent directory")
    require(("ssd", KERNEL) in paths and "windows/system32/ntdll.dll" in catalog
            and any(re.fullmatch(r"windows/winsxs/amd64_microsoft\.windows\.common-controls_"
                                 r"[^/]+_6\.[^/]+/comctl32\.dll", key) for key in catalog),
            "The AMD64 kernel, cataloged ntdll and cataloged WinSxS Common Controls v6 are required")
    return manifest


def directory(path):
    path = path.absolute()
    require(path.resolve(strict=True) == path and path.is_dir(), f"Not a real directory: {path}")
    return path


def volume_identity(root, volume):
    data = json.loads(subprocess.check_output(
        ["findmnt", "--json", "--submounts", "--mountpoint", str(root),
         "--output", "TARGET,SOURCE,FSTYPE,OPTIONS"], text=True))
    (entry,) = data["filesystems"]
    require(entry["target"] == str(root) and not entry.get("children")
            and entry["fstype"] in (
                {"fuseblk", "ntfs-3g", "ntfs3"}
                if volume == "ssd" else {"vfat"})
            and "rw" in entry["options"].split(",") and entry["source"].startswith("/dev/"),
            f"Expected a writable direct {volume} mount without nested mounts: {root}")
    uuid, fstype, parent, kind = subprocess.check_output(
        ["lsblk", "-dnro", "UUID,FSTYPE,PKNAME,TYPE", entry["source"]], text=True).split()
    require(fstype == ("ntfs" if volume == "ssd" else "vfat") and kind == "part",
            f"Unexpected partition type: {entry['source']}")
    return uuid.upper(), parent


def checked_file(root, relative, *, single_link=False):
    path = root
    device = root.stat().st_dev
    parts = Path(relative).parts
    for part in parts[:-1]:
        path = path / part
        info = path.lstat()
        require(stat.S_ISDIR(info.st_mode) and info.st_dev == device, f"Unsafe parent: {path}")
    path = path / parts[-1]
    info = path.lstat()
    require(stat.S_ISREG(info.st_mode) and info.st_dev == device
            and (not single_link or info.st_nlink == 1), f"Unsafe or hard-linked file: {path}")
    return path


def sha(path):
    with path.open("rb") as stream:
        result = hashlib.sha256()
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(chunk)
        return result.hexdigest()


def verify(path, expected):
    require(sha(path) == expected, f"SHA-256 mismatch: {path}")
    return path


def sync(*paths):
    subprocess.run(["sync", "-f", *map(str, paths)], check=True)


def copy_new(source, dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    with source.open("rb") as src, dest.open("xb") as dst:
        shutil.copyfileobj(src, dst)


def ntfs_metadata(path):
    values = {}
    for name in sorted(set(os.listxattr(path)) | XATTRS):
        try:
            if name == ACL:
                # NTFS-3G rejects Python's initial zero-length size probe.
                buf = ctypes.create_string_buffer(65536)
                size = LIBC.getxattr(os.fsencode(path), name.encode(), buf, len(buf))
                if size < 0:
                    raise OSError(ctypes.get_errno(), "Cannot read NTFS descriptor", str(path))
                raw = buf.raw[:size]
            else:
                raw = os.getxattr(path, name)
        except OSError as error:
            if error.errno != errno.ENODATA or name in {ATTR, ACL}:
                raise
        else:
            values[name] = raw.hex()
    attrib = bytes.fromhex(values.get(ATTR, ""))
    require(values.get(ACL) and len(attrib) == 4
            and not int.from_bytes(attrib, sys.byteorder) & 0x400, f"No usable NTFS metadata: {path}")
    return values


def approve_catalog(evidence_root, manifest, kernel, members):
    table = verify(checked_file(evidence_root, "catalog-table.bin"), manifest["catalog_table"]).read_bytes()
    audit = verify(checked_file(evidence_root, "catalog-audit.txt"), manifest["catalog_audit"])
    require(audit.stat().st_size > 0 and table and len(table) % RECORD.size == 0,
            "Empty audit or invalid catalog table length")
    records = list(RECORD.iter_unpack(table))
    require(records == sorted(set(records)) and records[0][0] > 0, "Invalid catalog table order")
    image = kernel.read_bytes()
    nt, = struct.unpack_from("<I", image, 0x3c)
    require(image[:2] == b"MZ" and image[nt:nt + 6] == b"PE\0\0\x64\x86", "Not an AMD64 kernel")
    sections, = struct.unpack_from("<H", image, nt + 6)
    optional, = struct.unpack_from("<H", image, nt + 20)
    header = nt + 24 + optional
    require(header + 40 * sections <= len(image), "Kernel has an invalid section table")
    rdata = []
    for offset in range(header, header + 40 * sections, 40):
        if image[offset:offset + 8] == b".rdata\0\0":
            virtual, _, raw, start = struct.unpack_from("<4I", image, offset + 8)
            require(0 < start < start + raw <= len(image), "Bad kernel .rdata bounds")
            rdata.append(image[start:start + min(virtual, raw)])
    require(len(rdata) == 1 and rdata[0].count(table) == 1,
            "Approved catalog table not found exactly once in kernel .rdata")
    identity = runpy.run_path(str(CATALOG))["catalog_identity"]
    record_set = set(records)
    for path in members:
        data = path.read_bytes()
        nt, = struct.unpack_from("<I", data, 0x3c)
        require(data[nt:nt + 6] == b"PE\0\0\x64\x86" and identity(path, data) in record_set,
                f"Approved AMD64 member absent from the kernel catalog: {path}")


class Deployment:
    def __init__(self, roots, recovery, approved):
        self.roots = {key: directory(path) for key, path in roots.items()}
        self.parent = directory(recovery.absolute().parent)
        self.recovery = self.parent / recovery.name
        require(not any(self.recovery.is_relative_to(root) for root in self.roots.values())
                and all(self.parent.stat().st_dev != root.stat().st_dev for root in self.roots.values()),
                "Recovery must be off both SSD partitions")
        key = "LiberNTDeploy-" + approved[:20]
        self.stages = {"ssd": self.roots["ssd"] / "PS4-Tests" / key, "fat": self.roots["fat"] / key}
        self.approved = approved

    def set_manifest(self, raw):
        self.raw = raw
        self.manifest = load_manifest(raw, self.approved)
        devices = {}
        for volume, root in self.roots.items():
            uuid, devices[volume] = volume_identity(root, volume)
            require(uuid == self.manifest["volumes"][volume].upper(), f"Wrong {volume} UUID: {root}")
        require(devices["ssd"] == devices["fat"], "The two partitions are not on the same SSD")
        serial = subprocess.check_output(["lsblk", "-dnro", "SERIAL", "/dev/" + devices["ssd"]],
                                         text=True).strip()
        require(serial == self.manifest["volumes"]["serial"], "Physical disk serial does not match")
        self.entries = sorted(self.manifest["files"], key=lambda item: item["volume"] == "fat")
        self.changed_indices = {i for i, item in enumerate(self.entries) if item["before"] != item["after"]}
        self.changed = [item for item in self.entries if item["before"] != item["after"]]
        require(self.changed, "Nothing to deploy")

    def live(self, item):
        return checked_file(self.roots[item["volume"]], item["path"],
                            single_link=item["before"] != item["after"])

    def stage_path(self, volume):
        path = self.stages[volume]
        require(directory(path).stat().st_dev == self.roots[volume].stat().st_dev,
                f"Stage is on the wrong filesystem: {path}")
        return path

    def check_files(self, state, inflight=None):
        for index, item in enumerate(self.entries):
            path = self.live(item)
            expected = {item[state]} if state != "mixed" else {item["before"], item["after"]}
            if index != inflight:
                require(sha(path) in expected, f"Unexpected {state} SHA-256: {path}")
            if item["volume"] == "ssd" and index in self.changed_indices:
                self.check_metadata(item, path, allow_archive=index == inflight)

    def check_metadata(self, item, path, *, allow_archive):
        actual = ntfs_metadata(path)
        expected = self.metadata[item["path"]]
        if allow_archive and actual[ATTR] != expected[ATTR]:
            old = int.from_bytes(bytes.fromhex(expected[ATTR]), sys.byteorder)
            if actual[ATTR] == (old | 0x20).to_bytes(4, sys.byteorder).hex():
                actual[ATTR] = expected[ATTR]
        require(actual == expected, f"NTFS metadata differs: {path}")

    def stage(self, bundle):
        bundle = directory(bundle)
        targets = {}
        for index, item in enumerate(self.entries):
            path = self.live(item)
            verify(path, item["before"])
            targets[item["path"]] = (verify(checked_file(bundle, self.relative(item, "payload")), item["after"])
                                     if index in self.changed_indices else path)
        kernel, = [targets[item["path"]] for item in self.entries if item["path"].lower() == KERNEL]
        approve_catalog(bundle, self.manifest, kernel,
                        (targets[item["path"]] for item in self.entries if item["catalog"]))
        self.metadata = {item["path"]: ntfs_metadata(self.live(item))
                         for item in self.changed if item["volume"] == "ssd"}
        for path in (self.recovery, *self.stages.values()):
            require(not os.path.lexists(path), f"Would overwrite existing recovery/stage: {path}")
        tests = self.roots["ssd"] / "PS4-Tests"
        tests.mkdir(exist_ok=True)
        require(directory(tests).stat().st_dev == self.roots["ssd"].stat().st_dev,
                f"Invalid stage parent: {tests}")
        self.recovery.mkdir(mode=0o700)
        for path in self.stages.values():
            path.mkdir()
        receipt = json.dumps(self.metadata, sort_keys=True).encode()
        for path in (self.recovery, *self.stages.values()):
            (path / "manifest.json").write_bytes(self.raw)
            (path / "metadata.json").write_bytes(receipt)
        for item in self.changed:
            stage = self.stage_path(item["volume"])
            copy_new(self.live(item), self.recovery / self.relative(item, "before"))
            copy_new(self.live(item), stage / "before" / item["path"])
            copy_new(targets[item["path"]], stage / "after" / item["path"])
        sync(self.recovery, *self.stages.values())
        self.check_files("before")
        self.check_copies(staged=True)
        with (self.recovery / "ready").open("xb") as out:
            out.write(self.approved.encode("ascii"))
        sync(self.recovery)

    @staticmethod
    def relative(item, group):
        return Path(group) / item["volume"] / item["path"]

    def check_copies(self, *, staged):
        for item in self.changed:
            verify(checked_file(self.recovery, self.relative(item, "before")), item["before"])
            if staged:
                stage = self.stage_path(item["volume"])
                for state in ("before", "after"):
                    verify(checked_file(stage, Path(state) / item["path"]), item[state])

    def load_recovery(self, *, staged):
        directory(self.recovery)
        require(checked_file(self.recovery, "ready").read_bytes() == self.approved.encode("ascii"),
                "Staging did not finish")
        self.set_manifest(checked_file(self.recovery, "manifest.json").read_bytes())
        receipt = checked_file(self.recovery, "metadata.json").read_bytes()
        self.metadata = json.loads(receipt, object_pairs_hook=unique_object)
        expected = {item["path"] for item in self.changed if item["volume"] == "ssd"}
        require(isinstance(self.metadata, dict) and set(self.metadata) == expected, "Invalid metadata receipt")
        if staged:
            for volume in self.roots:
                stage = self.stage_path(volume)
                require(checked_file(stage, "manifest.json").read_bytes() == self.raw
                        and checked_file(stage, "metadata.json").read_bytes() == receipt,
                        f"SSD receipts differ from off-disk recovery: {stage}")
        self.check_copies(staged=staged)

    def pending(self):
        name = self.recovery / "inflight"
        if not os.path.lexists(name):
            return None
        index = int(checked_file(self.recovery, "inflight").read_text(encoding="ascii"))
        require(index in self.changed_indices, "Invalid interrupted-write record")
        return index

    def write(self, index, item, source, state):
        verify(source, item[state])
        dest = self.live(item)
        journal = self.recovery / "inflight"
        previous = self.pending()
        if previous is None:
            with tempfile.NamedTemporaryFile(mode="w", encoding="ascii", dir=self.recovery) as log:
                log.write(str(index))
                log.flush()
                os.fsync(log.fileno())
                os.link(log.name, journal)
                sync(self.recovery)
        else:
            require(previous == index, "Resolve the interrupted file before writing another")
        # Do not replace the NTFS file record, short name, ACL or alternate streams.
        flags = os.O_WRONLY | os.O_NOFOLLOW
        with source.open("rb") as src, os.fdopen(os.open(dest, flags), "wb") as dst:
            info = os.fstat(dst.fileno())
            require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1, f"Unsafe write: {dest}")
            shutil.copyfileobj(src, dst)
            dst.truncate()
            dst.flush()
            if item["volume"] == "ssd":
                attrib = bytes.fromhex(self.metadata[item["path"]][ATTR])
                if os.getxattr(dest, ATTR) != attrib:
                    os.setxattr(dest, ATTR, attrib)
            os.fsync(dst.fileno())
        verify(dest, item[state])
        if item["volume"] == "ssd":
            self.check_metadata(item, dest, allow_archive=False)
        journal.unlink()
        sync(self.recovery)

    def activate(self):
        require(self.pending() is None, "Interrupted write: use rollback, not activate")
        self.check_files("before")
        for index in sorted(self.changed_indices):
            item = self.entries[index]
            source = checked_file(self.stage_path(item["volume"]), Path("after") / item["path"])
            self.write(index, item, source, "after")
        self.check_files("after")

    def rollback(self):
        pending = self.pending()
        self.check_files("mixed", pending)
        order = sorted(self.changed_indices, reverse=True)
        if pending is not None:
            order.remove(pending)
            order.insert(0, pending)
        for index in order:
            item = self.entries[index]
            if index == pending or sha(self.live(item)) != item["before"]:
                source = checked_file(self.recovery, self.relative(item, "before"))
                self.write(index, item, source, "before")
        self.check_files("before")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("stage", "activate", "verify", "rollback"))
    parser.add_argument("--ssd", required=True, type=Path, help="offline NTFS mount point")
    parser.add_argument("--fat", required=True, type=Path, help="offline FAT mount point")
    parser.add_argument("--recovery", required=True, type=Path, help="off-SSD recovery directory")
    parser.add_argument("--approve", required=True, help="independently approved manifest SHA-256")
    parser.add_argument("--bundle", type=Path, help="approved bundle directory (stage only)")
    args = parser.parse_args()
    require(digest(args.approve), "Expected a lowercase SHA-256 approval digest")
    require((args.action == "stage") == (args.bundle is not None), "--bundle is required only for stage")
    deployment = Deployment({"ssd": args.ssd, "fat": args.fat}, args.recovery, args.approve)
    fd = os.open(deployment.roots["ssd"], os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if args.action == "stage":
            bundle = directory(args.bundle)
            deployment.set_manifest(checked_file(bundle, "manifest.json").read_bytes())
            deployment.stage(bundle)
        else:
            deployment.load_recovery(staged=args.action != "rollback")
            if args.action == "verify":
                require(deployment.pending() is None, "Interrupted write: use rollback")
                deployment.check_files("after")
            else:
                getattr(deployment, args.action)()
    finally:
        os.close(fd)
    print(f"{args.action}: verified {len(deployment.entries)} paths; "
          f"{len(deployment.changed)} changes; recovery: {deployment.recovery}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, struct.error, subprocess.CalledProcessError) as error:
        sys.exit(f"Deployment blocked: {error}. Do not boot an unverified SSD.")
