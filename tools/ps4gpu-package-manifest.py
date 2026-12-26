#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write and verify the deterministic PS4OpenNT GPU package manifest."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys


DEFAULT_COMPONENTS = {
    "kmd-amd64": ("ps4gpu", "amd64"),
    "d3d9-amd64": ("ps4d3d9", "amd64"),
    "d3d11-amd64": ("ps4d3d11", "amd64"),
    "opengl-amd64": ("ps4ogl", "amd64"),
    "video-mft-amd64": ("ps4mft", "amd64"),
    "d3d9-i386": ("ps4d3d9", "i386"),
    "d3d11-i386": ("ps4d3d11", "i386"),
    "opengl-i386": ("ps4ogl", "i386"),
    "video-mft-i386": ("ps4mft", "i386"),
}


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def require_define(header: str, name: str) -> str:
    match = re.search(
        rf"^#define\s+{re.escape(name)}\s+(0x[0-9A-Fa-f]+|\d+)(?:u|UL)?\s*$",
        header,
        re.MULTILINE,
    )
    if not match:
        raise ValueError(f"missing {name} in ps4gpu_model.h")
    return match.group(1)


def repository_metadata(root: Path) -> dict[str, str]:
    pin = (root / "integration/libernt/LIBERNT_REVISION").read_text().strip()
    model = (root / "sdk/include/ps4/ps4gpu_model.h").read_text()
    return {
        "libernt_revision": pin,
        "wddm_level": require_define(model, "PS4GPU_CORE_WDDM_LEVEL"),
        "wddm_ddi_version": require_define(
            model, "PS4GPU_CORE_WDDM_DDI_VERSION"
        ),
        "model_abi_version": require_define(model, "PS4GPU_CORE_MODEL_ABI_VERSION"),
    }


def component(
    components: list[dict[str, object]],
    package_root: Path,
    role: str,
    component_id: str,
    architecture: str,
) -> dict[str, object]:
    matches = [
        item
        for item in components
        if item.get("id") == component_id and item.get("arch") == architecture
    ]
    if len(matches) != 1:
        raise ValueError(
            f"expected one {component_id}-{architecture} component, found {len(matches)}"
        )
    record = matches[0]
    install = record.get("install")
    artifacts = record.get("artifacts")
    if not install or not isinstance(artifacts, list) or len(artifacts) != 1:
        raise ValueError(f"invalid package component {component_id}-{architecture}")
    relative = Path(str(install)) / str(artifacts[0]["name"])
    path = package_root / relative
    if not path.is_file():
        raise ValueError(f"missing {role}: {path}")
    return {
        "role": role,
        "architecture": architecture,
        "path": relative.as_posix(),
        "size": path.stat().st_size,
        "sha256": sha256(path),
        "component_sha256": artifacts[0]["sha256"],
    }


def firmware_component(path: Path, firmware_root: Path) -> dict[str, object]:
    resolved = path.resolve()
    root = firmware_root.resolve()
    try:
        relative = resolved.relative_to(root)
    except ValueError as error:
        raise ValueError(
            f"firmware must be inside {firmware_root}: {resolved}"
        ) from error
    if not resolved.is_file():
        raise ValueError(f"missing firmware: {resolved}")
    return {
        "path": str(Path("firmware") / relative),
        "size": resolved.stat().st_size,
        "sha256": sha256(resolved),
    }


def build_manifest(args: argparse.Namespace) -> dict[str, object]:
    root = args.repo.resolve()
    package_root = args.package_root.resolve()
    components = json.loads(args.components_manifest.read_text())["components"]
    metadata = repository_metadata(root)
    artifacts = [
        component(components, package_root, role, component_id, architecture)
        for role, (component_id, architecture) in DEFAULT_COMPONENTS.items()
    ]

    firmware = []
    if args.firmware:
        if args.firmware_root is None:
            raise ValueError("--firmware-root is required with --firmware")
        firmware = [
            firmware_component(path, args.firmware_root.resolve())
            for path in args.firmware
        ]
    elif args.require_firmware:
        raise ValueError("at least one --firmware is required")

    return {
        "schema": 2,
        "model": args.model,
        "target": "PS4OpenNT",
        **metadata,
        "artifacts": artifacts,
        "firmware": firmware,
    }


def verify_manifest(manifest_path: Path, base: Path) -> list[str]:
    try:
        manifest = json.loads(manifest_path.read_text())
    except (OSError, json.JSONDecodeError) as error:
        return [f"cannot read manifest: {error}"]

    try:
        package_root = base.resolve()
    except (OSError, RuntimeError, ValueError) as error:
        return [f"cannot resolve package root: {error}"]

    failures = []
    if manifest.get("schema") != 2 or manifest.get("target") != "PS4OpenNT":
        failures.append("manifest schema or target is unsupported")
    for group in ("artifacts", "firmware"):
        entries = manifest.get(group)
        if not isinstance(entries, list):
            failures.append(f"missing {group} array")
            continue
        for entry in entries:
            if not isinstance(entry, dict):
                failures.append(f"invalid {group} entry")
                continue
            relative = Path(entry.get("path", ""))
            if (not entry.get("path") or relative.is_absolute() or
                    ".." in relative.parts):
                failures.append(f"invalid {group} path: {relative}")
                continue
            path = package_root / relative
            try:
                resolved = path.resolve()
            except (OSError, RuntimeError, ValueError) as error:
                failures.append(
                    f"cannot resolve {group} path {relative}: {error}"
                )
                continue
            try:
                resolved.relative_to(package_root)
            except ValueError:
                failures.append(f"{group} path escapes package root: {relative}")
                continue
            path = resolved
            if not path.is_file():
                failures.append(f"missing {group} file: {path}")
                continue
            if path.stat().st_size != entry.get("size"):
                failures.append(f"size mismatch: {path}")
            if sha256(path) != entry.get("sha256"):
                failures.append(f"sha256 mismatch: {path}")
    return failures


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    subcommands = parser.add_subparsers(dest="command", required=True)

    write = subcommands.add_parser("write")
    write.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1])
    write.add_argument("--model", choices=("9923", "9924"), required=True)
    write.add_argument("--components-manifest", type=Path, required=True)
    write.add_argument("--package-root", type=Path, required=True)
    write.add_argument("--firmware-root", type=Path)
    write.add_argument("--firmware", type=Path, action="append", default=[])
    write.add_argument("--require-firmware", action="store_true")
    write.add_argument("--output", type=Path, required=True)

    verify = subcommands.add_parser("verify")
    verify.add_argument("--manifest", type=Path, required=True)
    verify.add_argument("--package-root", type=Path, required=True)
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    if args.command == "write":
        try:
            manifest = build_manifest(args)
        except (OSError, ValueError, json.JSONDecodeError) as error:
            print(error, file=sys.stderr)
            return 1
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(
            json.dumps(manifest, indent=2, sort_keys=True) + "\n"
        )
        return 0

    failures = verify_manifest(args.manifest, args.package_root)
    if failures:
        print("\n".join(failures), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
