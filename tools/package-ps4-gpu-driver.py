#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Create a Windows PnP driver-package payload without replacing OS graphics."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import struct
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
REQUIRED = (
    ("ps4gpu", "amd64", "ps4gpu.sys", "ps4gpu.sys"),
    ("ps4d3d9", "amd64", "ps4d3d9.dll", "ps4d3d9-amd64.dll"),
    ("ps4d3d11", "amd64", "ps4d3d11.dll", "ps4d3d11-amd64.dll"),
    ("ps4ogl", "amd64", "ps4ogl.dll", "ps4ogl-amd64.dll"),
    ("ps4mft", "amd64", "ps4mft.dll", "ps4mft-amd64.dll"),
    ("ps4d3d9", "i386", "ps4d3d9.dll", "ps4d3d9-i386.dll"),
    ("ps4d3d11", "i386", "ps4d3d11.dll", "ps4d3d11-i386.dll"),
    ("ps4ogl", "i386", "ps4ogl.dll", "ps4ogl-i386.dll"),
    ("ps4mft", "i386", "ps4mft.dll", "ps4mft-i386.dll"),
)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def verify_pe(path: Path, component: str, architecture: str) -> None:
    forbidden_markers = (
        b"__libernt_host",
        b"DisplibConnectDxgkrnl",
        b"IOCTL_DXGKRNL_GET_FULL_INIT_ENTRY",
        b"d3dumdrt.dll",
        b"Ps4D3d11SetLinkageSignatureV1",
        b"Ps4D3d9CreateRuntime",
    )
    data = path.read_bytes()
    for marker in forbidden_markers:
        if marker in data:
            raise RuntimeError(f"{path}: forbidden runtime marker {marker!r}")
    if len(data) < 0x40:
        raise RuntimeError(f"{path}: truncated PE image")
    pe_offset, = struct.unpack_from("<I", data, 0x3C)
    if (
        pe_offset > len(data) - 24
        or data[pe_offset:pe_offset + 4] != b"PE\0\0"
    ):
        raise RuntimeError(f"{path}: invalid PE header")
    section_count, optional_size = struct.unpack_from(
        "<H", data, pe_offset + 6
    )[0], struct.unpack_from("<H", data, pe_offset + 20)[0]
    section_table = pe_offset + 24 + optional_size
    if section_table + section_count * 40 > len(data):
        raise RuntimeError(f"{path}: truncated PE section table")
    memory_access = 0xE0000000
    for index in range(section_count):
        section = data[
            section_table + index * 40:
            section_table + (index + 1) * 40
        ]
        name = section[:8].split(b"\0", 1)[0].decode(
            "ascii", errors="replace"
        )
        virtual_size, raw_size, characteristics = (
            struct.unpack_from("<I", section, 8)[0],
            struct.unpack_from("<I", section, 16)[0],
            struct.unpack_from("<I", section, 36)[0],
        )
        if (
            virtual_size != 0
            and raw_size != 0
            and characteristics & memory_access == 0
        ):
            raise RuntimeError(
                f"{path}: section {name!r} has no memory access flag"
            )

    objdump = shutil.which("objdump")
    if objdump is None:
        raise RuntimeError("objdump is required to verify PS4 GPU PE imports")
    expected_machine = (
        "pei-x86-64" if architecture == "amd64" else "pei-i386"
    )
    headers = subprocess.run(
        [objdump, "-f", str(path)],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    ).stdout
    if f"file format {expected_machine}" not in headers:
        raise RuntimeError(
            f"{path} is not a {architecture} PE image"
        )
    output = subprocess.run(
        [objdump, "-p", str(path)],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    ).stdout
    imports = {
        line.split(":", 1)[1].strip().lower()
        for line in output.splitlines()
        if line.strip().startswith("DLL Name:")
    }
    forbidden_imports = {"dxgkrnl.sys", "dxgmms2.sys", "d3dumdrt.dll"}
    collision = imports & forbidden_imports
    if collision:
        raise RuntimeError(
            f"{path}: forbidden operating-system imports: {sorted(collision)}"
        )
    if component == "ps4gpu" and not imports <= {"ntoskrnl.exe", "hal.dll"}:
        raise RuntimeError(
            f"{path}: non-portable KMD imports: {sorted(imports)}"
        )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--components-root", type=Path, default=ROOT / "out/components"
    )
    parser.add_argument("--output", type=Path, default=ROOT / "out/ps4-gpu-driver")
    parser.add_argument(
        "--catalog",
        type=Path,
        help="optional signed ps4gpu.cat copied into the driver package",
    )
    parser.add_argument("--force", action="store_true")
    args = parser.parse_args()

    components_root = args.components_root.resolve()
    output = args.output.resolve()
    manifest_path = components_root / "manifest.json"
    if not manifest_path.is_file():
        parser.error(f"missing component manifest: {manifest_path}")

    source_manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    records = {
        (component["id"], component["arch"]): component
        for component in source_manifest["components"]
    }
    files = []
    operations: list[tuple[Path, Path]] = []
    for component_id, architecture, artifact_name, package_name in REQUIRED:
        component = records.get((component_id, architecture))
        if component is None:
            raise RuntimeError(
                f"missing required component {component_id}-{architecture}"
            )
        if component_id == "ps4gpu" and (
            component.get("runtime_binding") != "windows-wdk"
        ):
            raise RuntimeError(
                "Windows package requires ps4gpu built with --wdk-displib; "
                "the LiberNT-private DxgkInitialize binding is not portable"
            )
        if component_id == "ps4gpu":
            displib_sha256 = component.get("wdk_displib_sha256")
            if (
                not isinstance(displib_sha256, str)
                or len(displib_sha256) != 64
                or any(
                    character not in "0123456789abcdef"
                    for character in displib_sha256
                )
            ):
                raise RuntimeError(
                    "Windows package requires the WDK displib SHA-256 "
                    "recorded by the component build"
                )
        artifact = next(
            (
                item
                for item in component["artifacts"]
                if item["name"] == artifact_name
            ),
            None,
        )
        if artifact is None:
            raise RuntimeError(
                f"{component_id}-{architecture} did not produce {artifact_name}"
            )
        source = components_root / artifact["path"]
        if not source.is_file() or sha256(source) != artifact["sha256"]:
            raise RuntimeError(f"component artifact hash mismatch: {source}")
        expected_machine = (
            "pei-x86-64" if architecture == "amd64" else "pei-i386"
        )
        if artifact.get("machine") != expected_machine:
            raise RuntimeError(
                f"{component_id}-{architecture}: missing or invalid "
                "PE machine metadata"
            )
        verify_pe(source, component_id, architecture)
        packaged_file = {
            "component": component_id,
            "arch": architecture,
            "source": package_name,
            "sha256": sha256(source),
            "installed_name": artifact_name,
        }
        if component_id == "ps4gpu":
            packaged_file["runtime_binding"] = component["runtime_binding"]
            packaged_file["wdk_displib_sha256"] = component[
                "wdk_displib_sha256"
            ]
        files.append(packaged_file)
        operations.append((source, Path(package_name)))

    inf_source = ROOT / "drivers/gpu/ps4gpu/ps4gpu.inf"
    files.append(
        {
            "component": "ps4gpu",
            "arch": "amd64",
            "source": "ps4gpu.inf",
            "sha256": sha256(inf_source),
        }
    )
    operations.append((inf_source, Path("ps4gpu.inf")))

    catalog_present = args.catalog is not None
    if args.catalog is not None:
        catalog = args.catalog.resolve()
        if not catalog.is_file() or catalog.name.lower() != "ps4gpu.cat":
            raise RuntimeError("--catalog must name an existing ps4gpu.cat")
        files.append(
            {
                "component": "ps4gpu",
                "arch": "amd64",
                "source": "ps4gpu.cat",
                "sha256": sha256(catalog),
            }
        )
        operations.append((catalog, Path("ps4gpu.cat")))

    payload = {
        "format": 1,
        "target": "Windows 11 x64",
        "os_graphics_replacements": [],
        "catalog_present": catalog_present,
        "files": files,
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
        if existing != payload:
            return False
        desired_files = {
            "manifest.json",
            *(str(record["source"]) for record in files),
        }
        actual_files = {
            path.relative_to(output).as_posix()
            for path in output.rglob("*")
            if path.is_file()
        }
        if actual_files != desired_files:
            return False
        for record in files:
            destination = output / str(record["source"])
            if not destination.is_file():
                return False
            if sha256(destination) != record["sha256"]:
                return False
        return True

    if output.exists():
        if package_current():
            print(
                f"reused unchanged PS4 GPU driver package at {output}"
            )
            return 0
        if not args.force:
            parser.error(f"refusing to reuse stale output directory: {output}")
        if output in {Path("/"), Path.home(), ROOT}:
            raise RuntimeError(f"unsafe package output: {output}")
        shutil.rmtree(output)
    output.mkdir(parents=True)

    for source, destination_relative in operations:
        destination = output / destination_relative
        shutil.copy2(source, destination)
    (output / "manifest.json").write_text(
        json.dumps(payload, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
    )
    print(
        f"created PS4 GPU driver package in {output}"
        + ("" if catalog_present else " (unsigned: ps4gpu.cat not supplied)")
    )
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.CalledProcessError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
