#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Create a symlinked source view for tests that use LiberNT-relative paths."""

from __future__ import annotations

import argparse
import shutil
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def replace_with_link(source: Path, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.is_symlink() or destination.is_file():
        destination.unlink()
    elif destination.exists():
        shutil.rmtree(destination)
    destination.symlink_to(source, target_is_directory=source.is_dir())


def mirror_with_links(source: Path, destination: Path) -> None:
    destination.mkdir(parents=True, exist_ok=True)
    for child in source.iterdir():
        target = destination / child.name
        if child.is_dir() and not child.is_symlink():
            mirror_with_links(child, target)
        else:
            target.symlink_to(child.resolve(), target_is_directory=child.is_dir())


def overlay_files(source: Path, destination: Path) -> None:
    destination.mkdir(parents=True, exist_ok=True)
    for child in source.iterdir():
        target = destination / child.name
        if child.is_dir() and not child.is_symlink():
            if target.exists() and not target.is_dir():
                target.unlink()
            overlay_files(child, target)
        else:
            replace_with_link(child, target)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--base-tree", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--force", action="store_true")
    args = parser.parse_args()

    base = args.base_tree.resolve()
    output = args.output.resolve()
    if output.exists():
        if not args.force:
            parser.error(f"refusing to reuse output: {output}")
        if output in {Path("/"), Path.home(), ROOT}:
            raise RuntimeError(f"unsafe output: {output}")
        shutil.rmtree(output)
    output.mkdir(parents=True)
    mirror_with_links(base, output)
    if (base / ".git").exists():
        replace_with_link(base / ".git", output / ".git")

    map_path = ROOT / "tests/host-source-map.tsv"
    for line in map_path.read_text(encoding="utf-8").splitlines():
        if not line:
            continue
        source, destination = line.split("\t", 1)
        replace_with_link(ROOT / source, output / destination)

    test_root = output / "submodules/host-tests"
    for child in (ROOT / "tests/host").iterdir():
        if not child.is_dir():
            continue
        target = test_root / child.name
        if target.exists():
            overlay_files(child, target)
        else:
            replace_with_link(child, target)
    for name in (
        "ps4gpu-package-manifest-test.py",
        "ps4gpu-driver-package-test.py",
        "ps4gpu-dto-test.py",
        "ps4gpu-hpd-test.py",
        "build-tools-test.py",
        "ps4nt-test.py",
        "driver-inf-test.py",
        "skills-sync-test.py",
        "check-libernt-latest-test.py",
    ):
        replace_with_link(ROOT / "tests/host" / name, test_root / name)
    replace_with_link(
        ROOT / "tests/host/CMakeLists.txt",
        test_root / "CMakeLists.txt",
    )
    replace_with_link(ROOT / "package", output / "package")
    print(output)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
