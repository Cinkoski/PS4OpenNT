#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage PS4OpenNT artifacts without modifying a LiberNT source tree."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--components-root", type=Path, default=ROOT / "out/components"
    )
    parser.add_argument(
        "--output", type=Path, default=ROOT / "out/package"
    )
    parser.add_argument("--force", action="store_true")
    args = parser.parse_args()

    components_root = args.components_root.resolve()
    output = args.output.resolve()
    manifest_path = components_root / "manifest.json"
    if not manifest_path.is_file():
        parser.error(f"missing component manifest: {manifest_path}")
    source_manifest = json.loads(manifest_path.read_text(encoding="utf-8"))

    operations: list[tuple[Path, Path, dict[str, object]]] = []
    destinations: dict[str, str] = {}
    files: list[dict[str, object]] = []
    for component in source_manifest["components"]:
        install = component.get("install")
        for artifact in component["artifacts"]:
            source = components_root / artifact["path"]
            if artifact["sha256"] != sha256(source):
                raise RuntimeError(f"component artifact hash mismatch: {source}")
            if not install:
                continue
            destination_relative = Path(install) / artifact["name"]
            key = destination_relative.as_posix()
            previous = destinations.get(key)
            if previous is not None:
                raise RuntimeError(
                    f"artifact collision at {key}: {previous} and {component['id']}"
                )
            destinations[key] = component["id"]
            record = {
                "component": component["id"],
                "arch": component["arch"],
                "path": key,
                "sha256": sha256(source),
            }
            files.append(record)
            operations.append((source, destination_relative, record))
        inf = component.get("inf")
        if inf and install:
            source_inf = ROOT / inf
            destination_relative = Path("Windows/INF") / source_inf.name
            key = destination_relative.as_posix()
            previous = destinations.get(key)
            if previous is not None and previous != component["id"]:
                raise RuntimeError(f"INF collision at {key}")
            destination_key = key
            destinations[destination_key] = component["id"]
            record = {
                "component": component["id"],
                "arch": component["arch"],
                "path": key,
                "sha256": sha256(source_inf),
            }
            files.append(record)
            operations.append((source_inf, destination_relative, record))

    package_manifest = {
        "format": 1,
        "files": files,
        "component_manifest_sha256": sha256(manifest_path),
    }

    def package_current() -> bool:
        if not output.is_dir():
            return False
        existing_manifest = output / "manifest.json"
        if not existing_manifest.is_file():
            return False
        try:
            existing = json.loads(
                existing_manifest.read_text(encoding="utf-8")
            )
        except (OSError, json.JSONDecodeError):
            return False
        if existing != package_manifest:
            return False
        desired_files = {
            "manifest.json",
            *(record["path"] for record in files),
        }
        actual_files = {
            path.relative_to(output).as_posix()
            for path in output.rglob("*")
            if path.is_file()
        }
        if actual_files != desired_files:
            return False
        for record in files:
            destination = output / str(record["path"])
            if not destination.is_file():
                return False
            if sha256(destination) != record["sha256"]:
                return False
        return True

    if output.exists():
        if not args.force:
            if package_current():
                print(f"reused unchanged package at {output}")
                return 0
            parser.error(f"refusing to reuse stale output directory: {output}")
        if package_current():
            print(f"reused unchanged package at {output}")
            return 0
        if output in {Path("/"), Path.home(), ROOT}:
            raise RuntimeError(f"unsafe package output: {output}")
        shutil.rmtree(output)
    output.mkdir(parents=True)

    for source, destination_relative, _record in operations:
        destination = output / destination_relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)
    (output / "manifest.json").write_text(
        json.dumps(package_manifest, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
    )
    print(f"staged {len(files)} files in {output}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
