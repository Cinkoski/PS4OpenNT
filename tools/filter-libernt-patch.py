#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Remove patches for materialized modules and excluded UI subsystems."""

from __future__ import annotations

import argparse
import csv
import re
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
DIFF_HEADER = re.compile(r"^diff --git a/(.+?) b/(.+?)$")
EXCLUDED_UI_PATHS = (
    "base/system/dwm/",
    "subsystems/win/win32k/",
)


def extracted_paths(manifest: Path) -> list[str]:
    paths: list[str] = []
    with manifest.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream, delimiter="\t"):
            paths.append(row["libernt_path"])
    return paths


def is_extracted(path: str, rules: list[str]) -> bool:
    return any(
        path == rule if not rule.endswith("/") else path.startswith(rule)
        for rule in rules
    )


def filter_patch(contents: str, rules: list[str]) -> tuple[str, list[str]]:
    sections: list[list[str]] = []
    current: list[str] = []
    for line in contents.splitlines(keepends=True):
        if line.startswith("diff --git "):
            if current:
                sections.append(current)
            current = [line]
        elif current:
            current.append(line)
    if current:
        sections.append(current)

    kept: list[str] = []
    removed: list[str] = []
    for section in sections:
        match = DIFF_HEADER.match(section[0].rstrip("\n"))
        if not match:
            raise RuntimeError(f"invalid diff header: {section[0].rstrip()}")
        path = match.group(1)
        if is_extracted(path, rules):
            removed.append(path)
        else:
            kept.extend(section)
    return "".join(kept), removed


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--patch",
        type=Path,
        default=ROOT / "integration/libernt/patches/001-libernt-ps4.patch",
    )
    parser.add_argument(
        "--manifest",
        type=Path,
        default=ROOT / "integration/libernt/extracted-modules.tsv",
    )
    parser.add_argument("--output", type=Path)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()

    filtered, removed = filter_patch(
        args.patch.read_text(encoding="utf-8"),
        extracted_paths(args.manifest) + list(EXCLUDED_UI_PATHS),
    )
    if args.check:
        if removed:
            print(
                f"patch still contains {len(removed)} excluded files",
                file=sys.stderr,
            )
            return 1
        return 0
    output = args.output or args.patch
    output.write_text(filtered, encoding="utf-8")
    print(f"removed {len(removed)} excluded files from {output}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
