#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify standalone PS4 GPU package hashing and tamper detection."""

import hashlib
import json
from pathlib import Path
import subprocess
import tempfile


script = Path(__file__).resolve().parents[2] / "tools/ps4gpu-package-manifest.py"
components = (
    ("ps4gpu", "amd64", "ps4gpu.sys", "Windows/System32/drivers"),
    ("ps4d3d9", "amd64", "ps4d3d9.dll", "Windows/System32"),
    ("ps4d3d11", "amd64", "ps4d3d11.dll", "Windows/System32"),
    ("ps4ogl", "amd64", "ps4ogl.dll", "Windows/System32"),
    ("ps4mft", "amd64", "ps4mft.dll", "Windows/System32"),
    ("ps4d3d9", "i386", "ps4d3d9.dll", "Windows/SysWOW64"),
    ("ps4d3d11", "i386", "ps4d3d11.dll", "Windows/SysWOW64"),
    ("ps4ogl", "i386", "ps4ogl.dll", "Windows/SysWOW64"),
    ("ps4mft", "i386", "ps4mft.dll", "Windows/SysWOW64"),
)


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    repo = root / "repo"
    package = root / "package"
    firmware = package / "firmware"
    (repo / "integration/libernt").mkdir(parents=True)
    (repo / "sdk/include/ps4").mkdir(parents=True)
    (repo / "integration/libernt/LIBERNT_REVISION").write_text(
        "1ade5009aa9b3f3d5735a828e712846a5befcaf9\n"
    )
    (repo / "sdk/include/ps4/ps4gpu_model.h").write_text(
        "#define PS4GPU_CORE_MODEL_ABI_VERSION 1u\n"
        "#define PS4GPU_CORE_WDDM_LEVEL 3200u\n"
        "#define PS4GPU_CORE_WDDM_DDI_VERSION 0x11007u\n"
    )

    records = []
    for index, (component_id, architecture, name, install) in enumerate(components):
        path = package / install / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(bytes((index, architecture == "i386")) * 64)
        records.append(
            {
                "id": component_id,
                "arch": architecture,
                "install": install,
                "artifacts": [
                    {
                        "name": name,
                        "path": f"{component_id}-{architecture}/{name}",
                        "sha256": sha256(path),
                    }
                ],
            }
        )
    firmware.mkdir()
    firmware_file = firmware / "liverpool_refresh_uvd.bin"
    firmware_file.write_bytes(b"firmware")
    component_manifest = root / "components.json"
    component_manifest.write_text(json.dumps({"components": records}))
    manifest = root / "manifest.json"

    subprocess.run(
        [
            str(script),
            "write",
            "--repo",
            str(repo),
            "--model",
            "9923",
            "--components-manifest",
            str(component_manifest),
            "--package-root",
            str(package),
            "--firmware-root",
            str(firmware),
            "--firmware",
            str(firmware_file),
            "--require-firmware",
            "--output",
            str(manifest),
        ],
        check=True,
    )
    data = json.loads(manifest.read_text())
    assert data["target"] == "PS4OpenNT" and data["wddm_level"] == "3200"
    assert len(data["artifacts"]) == 9 and len(data["firmware"]) == 1
    subprocess.run(
        [
            str(script),
            "verify",
            "--manifest",
            str(manifest),
            "--package-root",
            str(package),
        ],
        check=True,
    )

    opengl = package / "Windows/System32/ps4ogl.dll"
    original_opengl = opengl.read_bytes()
    opengl.write_bytes(b"tampered")
    result = subprocess.run(
        [
            str(script),
            "verify",
            "--manifest",
            str(manifest),
            "--package-root",
            str(package),
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert result.returncode != 0 and "mismatch" in result.stderr
    opengl.write_bytes(original_opengl)

    safe_link = package / "Windows/System32/drivers/ps4gpu-link.sys"
    safe_link.symlink_to(package / "Windows/System32/drivers/ps4gpu.sys")
    safe = json.loads(manifest.read_text())
    safe["artifacts"][0]["path"] = (
        "Windows/System32/drivers/ps4gpu-link.sys"
    )
    safe_manifest = root / "safe-link.json"
    safe_manifest.write_text(json.dumps(safe))
    subprocess.run(
        [
            str(script),
            "verify",
            "--manifest",
            str(safe_manifest),
            "--package-root",
            str(package),
        ],
        check=True,
    )

    outside = root / "outside.sys"
    outside.write_bytes(
        (package / "Windows/System32/drivers/ps4gpu.sys").read_bytes()
    )
    escaping_link = package / "Windows/System32/drivers/ps4gpu-escape.sys"
    escaping_link.symlink_to(outside)
    hostile = json.loads(manifest.read_text())
    hostile["artifacts"][0]["path"] = (
        "Windows/System32/drivers/ps4gpu-escape.sys"
    )
    hostile_manifest = root / "escaping-link.json"
    hostile_manifest.write_text(json.dumps(hostile))
    result = subprocess.run(
        [
            str(script),
            "verify",
            "--manifest",
            str(hostile_manifest),
            "--package-root",
            str(package),
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert result.returncode != 0 and "escapes package root" in result.stderr

    hostile = json.loads(manifest.read_text())
    hostile["artifacts"][0]["path"] = "../outside.sys"
    hostile_manifest = root / "hostile.json"
    hostile_manifest.write_text(json.dumps(hostile))
    result = subprocess.run(
        [
            str(script),
            "verify",
            "--manifest",
            str(hostile_manifest),
            "--package-root",
            str(package),
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert result.returncode != 0 and "invalid artifacts path" in result.stderr

print("PASS: standalone PS4 GPU package detects byte changes")
