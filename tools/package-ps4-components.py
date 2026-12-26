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


def driver_packages(
    components_root: Path,
    built: list[dict[str, object]],
    require_all: bool,
) -> list[tuple[str, Path | bytes]]:
    """Return (path, source file or content) for every per-driver folder."""
    definitions = json.loads(
        (ROOT / "package/components.json").read_text(encoding="utf-8")
    ).get("driver_packages", [])
    artifacts = {
        (component["id"], component["arch"], artifact["name"]): artifact
        for component in built
        for artifact in component["artifacts"]
    }
    result: list[tuple[str, Path | bytes]] = []
    for package in definitions:
        missing = [
            f"{item['component']}-{item['arch']}"
            for item in package["files"]
            if (item["component"], item["arch"], item["artifact"]) not in artifacts
        ]
        if missing:
            message = f"driver package {package['id']}: not built: " + ", ".join(missing)
            if require_all:
                raise RuntimeError(message)
            if len(missing) < len(package["files"]):
                print(f"warning: skipped {message}", file=sys.stderr)
            continue
        folder = f"Drivers/{package['id']}"
        source_inf = ROOT / package["inf"]
        payload = hashlib.sha256(source_inf.read_bytes())
        for item in package["files"]:
            artifact = artifacts[
                (item["component"], item["arch"], item["artifact"])
            ]
            source = components_root / artifact["path"]
            digest = sha256(source)
            if artifact["sha256"] != digest:
                raise RuntimeError(f"component artifact hash mismatch: {source}")
            payload.update(digest.encode("ascii"))
            result.append((f"{folder}/{item.get('as', item['artifact'])}", source))
        # LiberNT's driver store is keyed by INF content. Without this line a
        # rebuilt binary behind an unchanged INF would not be staged again.
        stamped = source_inf.read_bytes().rstrip() + (
            f"\r\n\r\n; payload-sha256: {payload.hexdigest()}\r\n".encode("ascii")
        )
        result.append((f"{folder}/{source_inf.name}", stamped))
        result.append((f"{folder}/README.txt", readme(package, source_inf.name)))
    return result


def readme(package: dict[str, object], inf: str) -> bytes:
    rundll = f"rundll32 setupapi.dll,InstallHinfSection DefaultInstall 128 {inf}"
    lines = [
        f"Driver: {package['id']}",
        "Copy this folder to a path without spaces and open an elevated prompt in it.",
        "",
    ]
    if package["install"] == "pnp":
        lines += ["Install:", f"  pnputil /add-driver {inf} /install"]
        if package["id"] != "ps4gpu":
            lines += [
                "Force the files to be replaced (same version, or no device present):",
                "  " + rundll.replace(inf, f"%CD%\\{inf}"),
            ]
    else:
        lines += ["Install:", "  " + rundll.replace(inf, f"%CD%\\{inf}")]
    lines.append("")
    if package.get("requires"):
        lines.append("Install these first: " + ", ".join(package["requires"]))
    lines.append("Reboot after installing.")
    if package.get("boot_critical"):
        lines.append(
            "Boot-critical: keep the old .sys and a way to restore it offline."
        )
    return ("\r\n".join(lines) + "\r\n").encode("ascii")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--components-root", type=Path, default=ROOT / "out/components"
    )
    parser.add_argument(
        "--output", type=Path, default=ROOT / "out/package"
    )
    parser.add_argument("--force", action="store_true")
    parser.add_argument(
        "--component",
        action="append",
        help="package only this built component id; repeatable (default: all)",
    )
    parser.add_argument(
        "--require-all-drivers",
        action="store_true",
        help="fail when any per-driver folder cannot be produced",
    )
    args = parser.parse_args()

    components_root = args.components_root.resolve()
    output = args.output.resolve()
    manifest_path = components_root / "manifest.json"
    if not manifest_path.is_file():
        parser.error(f"missing component manifest: {manifest_path}")
    source_manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if args.component:
        # The component manifest is cumulative over every earlier build.
        selected = set(args.component)
        missing = selected - {item["id"] for item in source_manifest["components"]}
        if missing:
            parser.error("components not built: " + ", ".join(sorted(missing)))
        source_manifest["components"] = [
            item for item in source_manifest["components"] if item["id"] in selected
        ]

    operations: list[tuple[Path | bytes, Path, dict[str, object]]] = []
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

    for key, source in driver_packages(
        components_root,
        source_manifest["components"],
        args.require_all_drivers,
    ):
        digest = (
            hashlib.sha256(source).hexdigest()
            if isinstance(source, bytes)
            else sha256(source)
        )
        record = {"path": key, "sha256": digest}
        files.append(record)
        operations.append((source, Path(key), record))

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
        if isinstance(source, bytes):
            destination.write_bytes(source)
        else:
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
