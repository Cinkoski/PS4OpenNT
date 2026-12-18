#!/usr/bin/env python3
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
    if output.exists():
        if not args.force:
            parser.error(f"refusing to reuse output directory: {output}")
        if output == Path("/") or output == Path.home() or output == ROOT:
            raise RuntimeError(f"unsafe package output: {output}")
        shutil.rmtree(output)
    output.mkdir(parents=True)

    source_manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    files: list[dict[str, object]] = []
    destinations: dict[str, str] = {}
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
            destination = output / destination_relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, destination)
            files.append(
                {
                    "component": component["id"],
                    "arch": component["arch"],
                    "path": key,
                    "sha256": sha256(destination),
                }
            )
        inf = component.get("inf")
        if inf and install:
            source_inf = ROOT / inf
            destination_relative = Path("Windows/INF") / source_inf.name
            key = destination_relative.as_posix()
            previous = destinations.get(key)
            if previous is not None and previous != component["id"]:
                raise RuntimeError(f"INF collision at {key}")
            destination = output / destination_relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source_inf, destination)
            destinations[key] = component["id"]
            files.append(
                {
                    "component": component["id"],
                    "arch": component["arch"],
                    "path": key,
                    "sha256": sha256(destination),
                }
            )

    package_manifest = {
        "format": 1,
        "files": files,
        "component_manifest_sha256": sha256(manifest_path),
    }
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
