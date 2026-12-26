#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit the separation between PS4 components and the LiberNT SDK."""

from __future__ import annotations

import csv
import json
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
FORBIDDEN_CMAKE = (
    "REACTOS_SOURCE_DIR",
    "add_cd_file(",
    "add_importlibs(",
    "set_module_type(",
)


def main() -> int:
    failures: list[str] = []
    components = json.loads(
        (ROOT / "package/components.json").read_text(encoding="utf-8")
    )["components"]
    for component in components:
        source = ROOT / component["source"]
        cmake = source / "CMakeLists.txt"
        makefile = source / "Makefile"
        if not cmake.is_file() and not makefile.is_file():
            failures.append(f"{component['id']}: no local build entrypoint")
            continue
        if cmake.is_file():
            contents = cmake.read_text(encoding="utf-8")
            if "Ps4OpenNTBootstrap.cmake" not in contents:
                failures.append(f"{component['id']}: missing PS4OpenNT bootstrap")
            for token in FORBIDDEN_CMAKE:
                if token in contents:
                    failures.append(f"{component['id']}: forbidden {token}")
        for name in component.get("artifacts", []):
            if not name:
                failures.append(f"{component['id']}: empty artifact name")

    extracted = ROOT / "integration/libernt/extracted-modules.tsv"
    with extracted.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream, delimiter="\t"):
            local = ROOT / row["ps4opennt_path"]
            if not local.exists():
                failures.append(
                    f"extracted source missing: {row['ps4opennt_path']}"
                )

    if (ROOT / "integration/libernt/overlay").exists():
        failures.append("legacy integration overlay still exists")
    if (ROOT / "integration/libernt/source-map.tsv").exists():
        failures.append("legacy source-map still exists")
    if (ROOT / "integration/libernt/untracked-overlay-files.txt").exists():
        failures.append("legacy overlay manifest still exists")

    residual = ROOT / "integration/libernt/residual-source-map.tsv"
    for line in residual.read_text(encoding="utf-8").splitlines():
        source, _destination = line.split("\t", 1)
        if not (ROOT / source).exists():
            failures.append(f"missing residual source: {source}")

    for command in (
        ("python3", "tools/filter-libernt-patch.py", "--check"),
        ("python3", "tools/audit-libernt-patch.py", "--check"),
    ):
        result = subprocess.run(command, cwd=ROOT)
        if result.returncode:
            failures.append("failed command: " + " ".join(command))

    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    print(
        f"standalone boundary ok: {len(components)} component build entrypoints"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
