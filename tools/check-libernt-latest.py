#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject stale integration targets after moving to current LiberNT."""

from __future__ import annotations

from pathlib import Path
import argparse
import re
import subprocess
import sys


REMOVED_DESTINATIONS = (
    "dll/directx/softgpuum/",
    "dll/win32/fusion/",
)

STALE_REFERENCES = (
    re.compile(r"\bsoftgpuum\.dll\b"),
    re.compile(r"dll/directx/softgpuum/"),
    re.compile(r"dll/win32/fusion/"),
)


def main() -> int:
    root = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser()
    parser.add_argument("tree", type=Path, help="integrated LiberNT checkout")
    args = parser.parse_args()
    tree = args.tree.resolve()

    failures: list[str] = []
    residual_map = root / "integration/libernt/residual-source-map.tsv"
    for line in residual_map.read_text().splitlines():
        if not line:
            continue
        source, destination = line.split("\t", 1)
        if any(destination.startswith(prefix) for prefix in REMOVED_DESTINATIONS):
            failures.append(
                f"residual-source-map still targets removed LiberNT path: {destination}"
            )
        if not (root / source).exists():
            failures.append(f"missing residual source: {source}")

    for patch_path in sorted(
        (root / "integration/libernt/patches").glob("*.patch")
    ):
        patch = patch_path.read_text()
        for prefix in REMOVED_DESTINATIONS:
            if f"diff --git a/{prefix}" in patch:
                failures.append(
                    f"{patch_path.name} still modifies removed LiberNT path: {prefix}"
                )

    active_files = (
        root / "drivers/gpu/ps4gpu/ps4gpu.inf",
        root / "drivers/gpu/ps4gpu/platform_ps4gpu.c",
        residual_map,
    )
    for path in active_files:
        text = path.read_text(errors="replace")
        for pattern in STALE_REFERENCES:
            if pattern.search(text):
                failures.append(f"{path.relative_to(root)}: stale reference {pattern.pattern}")
                break

    revision = (root / "integration/libernt/LIBERNT_REVISION").read_text().strip()
    actual = subprocess.run(
        ["git", "-C", str(tree), "rev-parse", "HEAD"],
        check=True,
        stdout=subprocess.PIPE,
        text=True,
    ).stdout.strip()
    if actual != revision:
        failures.append(f"checkout HEAD {actual} does not match pinned revision {revision}")

    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
