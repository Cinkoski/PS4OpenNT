#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Calculate a 4 KiB-cluster NTFS partition size and write an ntfsimg file list."""

from __future__ import annotations

import argparse
import os
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("stage", type=Path)
    parser.add_argument("filelist", type=Path)
    parser.add_argument("free_mb", type=int)
    args = parser.parse_args()

    stage = args.stage.resolve(strict=True)
    if not stage.is_dir():
        parser.error(f"staging directory is not a directory: {stage}")

    cluster = 8 * 512
    entries: list[tuple[str, str]] = []
    dirs: set[str] = set()
    total_bytes = 0

    for root, subdirs, files in os.walk(stage):
        subdirs.sort()
        files.sort()
        rel_root = os.path.relpath(root, stage).replace(os.sep, "/")
        if rel_root != ".":
            dirs.add(rel_root)
        if not subdirs and not files and rel_root != ".":
            entries.append((rel_root, root))
        for name in files:
            full = os.path.join(root, name)
            rel = name if rel_root == "." else f"{rel_root}/{name}"
            size = os.path.getsize(full)
            total_bytes += ((size + cluster - 1) // cluster) * cluster + 1024
            entries.append((rel, full))

    args.filelist.parent.mkdir(parents=True, exist_ok=True)
    with args.filelist.open("w", encoding="utf-8") as output:
        for rel, source in entries:
            output.write(f"{rel}={source}\n")

    partition_mb = (
        (total_bytes + len(dirs) * 8192) // (1024 * 1024)
        + 64
        + args.free_mb
    )
    print(partition_mb)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
