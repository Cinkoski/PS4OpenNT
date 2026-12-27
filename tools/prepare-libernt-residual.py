#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare the residual LiberNT tree.

This is the pinned checkout with the PS4 patches and sources applied.
tools/ps4nt.py build-system calls this; to build drivers or systems, use
tools/ps4nt.py.
"""

from __future__ import annotations

import argparse
import filecmp
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
INTEGRATION = ROOT / "integration/libernt"
SOURCE_MAP = INTEGRATION / "residual-source-map.tsv"
PIN = (INTEGRATION / "LIBERNT_REVISION").read_text(encoding="utf-8").strip()
MARKER = ".ps4opennt-residual-cache.json"
FILE_RECORD = ".ps4opennt-residual-files.json"


def git(tree: Path, *args: str) -> None:
    subprocess.run(["git", "-C", str(tree), *args], check=True)


def git_output(tree: Path, *args: str) -> bytes:
    return subprocess.check_output(["git", "-C", str(tree), *args])


def head(tree: Path) -> str:
    """Return the checked out revision, or nothing if this is no checkout."""
    result = subprocess.run(
        ["git", "-C", str(tree), "rev-parse", "HEAD"],
        stdout=subprocess.PIPE,
        text=True,
    )
    return result.stdout.strip()


def patches() -> list[Path]:
    return sorted((INTEGRATION / "patches").glob("*.patch"))


def source_map() -> list[tuple[str, str]]:
    entries = []
    for line in SOURCE_MAP.read_text(encoding="utf-8").splitlines():
        if line:
            source, destination = line.split("\t", 1)
            entries.append((source, destination))
    return entries


def residual_fingerprint() -> str:
    paths = [*patches(), SOURCE_MAP]
    for source, _destination in source_map():
        entry = ROOT / source
        if entry.is_dir():
            # Path sorts without case on Windows; the parts do not.
            paths.extend(sorted(
                (path for path in entry.rglob("*") if path.is_file()),
                key=lambda path: path.parts,
            ))
        else:
            paths.append(entry)

    digest = hashlib.sha256()
    for path in paths:
        if not path.is_file():
            raise RuntimeError(f"Missing residual build input: {path}")
        relative = path.relative_to(ROOT).as_posix().encode("utf-8")
        digest.update(len(relative).to_bytes(4, "big"))
        digest.update(relative)
        data = path.read_bytes()
        digest.update(len(data).to_bytes(8, "big"))
        digest.update(data)
    return digest.hexdigest()


def marker_current(tree: Path, fingerprint: str) -> bool:
    try:
        data = json.loads((tree / MARKER).read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return False
    return (
        data.get("revision") == PIN and data.get("fingerprint") == fingerprint
    )


def remove(path: Path) -> None:
    if path.is_symlink() or path.is_file():
        path.unlink()
    elif path.exists():
        shutil.rmtree(path)


def copy_sources(tree: Path) -> None:
    for source, destination in source_map():
        src = ROOT / source
        dst = tree / destination
        if not src.exists():
            raise RuntimeError(f"Missing residual source: {src}")
        remove(dst)
        dst.parent.mkdir(parents=True, exist_ok=True)
        if src.is_dir() and not src.is_symlink():
            shutil.copytree(src, dst, symlinks=True)
        else:
            shutil.copy2(src, dst, follow_symlinks=False)


def present(path: Path) -> bool:
    return path.is_symlink() or path.is_file()


def same(first: Path, second: Path) -> bool:
    if first.is_symlink() or second.is_symlink():
        return (
            first.is_symlink()
            and second.is_symlink()
            and os.readlink(first) == os.readlink(second)
        )
    return (
        second.is_file()
        and first.stat().st_mode == second.stat().st_mode
        and filecmp.cmp(first, second, shallow=False)
    )


def listed(tree: Path, *options: str) -> list[str]:
    output = git_output(tree, "ls-files", "-z", *options)
    return [os.fsdecode(name) for name in output.split(b"\0") if name]


def touch(path: Path) -> None:
    # Windows cannot set the times of a symlink itself.
    os.utime(path, follow_symlinks=os.utime not in os.supports_follow_symlinks)


def update_cache(new: Path, cache: Path, tracked: list[str],
                 added: list[str]) -> None:
    """Copy only what differs from the new tree into the cached one."""
    record = cache / FILE_RECORD
    (cache / MARKER).unlink(missing_ok=True)
    previous = (
        json.loads(record.read_text(encoding="utf-8"))
        if record.is_file()
        else []
    )
    # Recorded before copying, so an interrupted refresh can be repeated.
    record.write_text(
        json.dumps(sorted(set(previous) | set(added))), encoding="utf-8"
    )
    for name in set(previous) | set(tracked):
        if not present(new / name) and present(cache / name):
            (cache / name).unlink()
    changed = 0
    for name in tracked + added:
        source, destination = new / name, cache / name
        if not present(source) or same(source, destination):
            continue
        remove(destination)
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination, follow_symlinks=False)
        touch(destination)
        changed += 1
    print(f"updated {changed} files in the cached tree", flush=True)


def prepare_residual_tree(work: Path, libernt_source: str) -> Path:
    tree = work / "residual/LiberNT"
    fingerprint = residual_fingerprint()
    if tree.exists():
        revision = head(tree)
        if revision == PIN and marker_current(tree, fingerprint):
            print(f"Reusing residual LiberNT cache: {tree}", flush=True)
            return tree
        print(f"Refreshing residual LiberNT cache: {tree}", flush=True)
        if revision != PIN:
            remove(tree)

    # Patch a second checkout, then copy only what differs into the cached tree.
    # Unchanged files keep their timestamps, so Ninja keeps what it has built.
    cached = tree.exists()
    new = tree
    if cached:
        libernt_source = str(tree)
        new = tree.with_name(tree.name + ".new")
        remove(new)
    new.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        ["git", "clone", "--no-checkout", libernt_source, str(new)], check=True
    )
    git(new, "checkout", "--detach", PIN)
    if git_output(new, "status", "--porcelain").strip():
        raise RuntimeError("LiberNT checkout is not clean")
    for patch in patches():
        git(new, "apply", "--check", str(patch))
    for patch in patches():
        git(new, "apply", str(patch))
    copy_sources(new)

    tracked = listed(new)
    added = listed(new, "--others")
    if cached:
        update_cache(new, tree, tracked, added)
        remove(new)
    (tree / FILE_RECORD).write_text(
        json.dumps(sorted(added)), encoding="utf-8"
    )
    (tree / MARKER).write_text(
        json.dumps(
            {"revision": PIN, "fingerprint": fingerprint},
            indent=2,
            sort_keys=True,
        )
        + "\n",
        encoding="utf-8",
    )
    return tree


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument(
        "--work-dir",
        type=Path,
        default=ROOT / f"out/libernt-{PIN}",
        help="pin-keyed cache (default: out/libernt-<revision>)",
    )
    parser.add_argument(
        "--libernt-source",
        default=os.environ.get("LIBERNT_SOURCE")
        or "https://github.com/LiberNT/LiberNT.git",
        help="LiberNT checkout or Git URL",
    )
    parser.add_argument(
        "--prepare-only",
        action="store_true",
        help="accepted for compatibility; this is all the script does",
    )
    args = parser.parse_args()
    work = Path(os.path.abspath(args.work_dir))
    work.mkdir(parents=True, exist_ok=True)
    tree = prepare_residual_tree(work, args.libernt_source)
    print(f"Residual LiberNT tree: {tree}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
