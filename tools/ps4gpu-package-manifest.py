#!/usr/bin/env python3
"""Write and verify a deterministic LiberNT PS4 GPU package manifest."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys


DEFAULT_COMPONENTS = {
    "kmd-amd64": ("amd64", "drivers/directx/ps4gpu/ps4gpu.sys"),
    "d3d9-amd64": ("amd64", "dll/directx/ps4d3d9/ps4d3d9.dll"),
    "d3d11-amd64": ("amd64", "dll/directx/ps4d3d11/ps4d3d11.dll"),
    "opengl-amd64": ("amd64", "dll/opengl/ps4ogl/ps4ogl.dll"),
    "video-mft-amd64": ("amd64", "dll/directx/ps4mft/ps4mft.dll"),
    "d3d9-i386": ("i386", "dll/directx/ps4d3d9/ps4d3d9.dll"),
    "d3d11-i386": ("i386", "dll/directx/ps4d3d11/ps4d3d11.dll"),
    "opengl-i386": ("i386", "dll/opengl/ps4ogl/ps4ogl.dll"),
    "video-mft-i386": ("i386", "dll/directx/ps4mft/ps4mft.dll"),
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
    model = (root / "drivers/gpu/include/ps4gpu_model.h").read_text()
    return {
        "libernt_revision": pin,
        "wddm_level": require_define(model, "PS4GPU_CORE_LIBERNT_WDDM_LEVEL"),
        "wddm_ddi_version": require_define(
            model, "PS4GPU_CORE_LIBERNT_WDDM_DDI_VERSION"
        ),
        "model_abi_version": require_define(model, "PS4GPU_CORE_MODEL_ABI_VERSION"),
    }


def component(
    root: Path, role: str, architecture: str, relative: str
) -> dict[str, object]:
    path = root / relative
    if not path.is_file():
        raise ValueError(f"missing {role}: {path}")
    return {
        "role": role,
        "architecture": architecture,
        "path": f"{architecture}/{relative}",
        "size": path.stat().st_size,
        "sha256": sha256(path),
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
    amd64 = args.amd64_build.resolve()
    i386 = args.i386_build.resolve()
    metadata = repository_metadata(root)
    artifacts = []
    for role, (architecture, relative) in DEFAULT_COMPONENTS.items():
        base = amd64 if architecture == "amd64" else i386
        artifacts.append(component(base, role, architecture, relative))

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
        "schema": 1,
        "model": args.model,
        "target": "LiberNT",
        **metadata,
        "artifacts": artifacts,
        "firmware": firmware,
    }


def verify_manifest(manifest_path: Path, base: Path) -> list[str]:
    try:
        manifest = json.loads(manifest_path.read_text())
    except (OSError, json.JSONDecodeError) as error:
        return [f"cannot read manifest: {error}"]

    failures = []
    if manifest.get("schema") != 1 or manifest.get("target") != "LiberNT":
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
            path = base / relative
            if not path.is_file():
                failures.append(f"missing {group} file: {path}")
                continue
            actual_size = path.stat().st_size
            actual_hash = sha256(path)
            if actual_size != entry.get("size"):
                failures.append(f"size mismatch: {path}")
            if actual_hash != entry.get("sha256"):
                failures.append(f"sha256 mismatch: {path}")
    return failures


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    subcommands = parser.add_subparsers(dest="command", required=True)

    write = subcommands.add_parser("write")
    write.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1])
    write.add_argument("--model", choices=("9923", "9924"), required=True)
    write.add_argument("--amd64-build", type=Path, required=True)
    write.add_argument("--i386-build", type=Path, required=True)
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
        except (OSError, ValueError) as error:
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
