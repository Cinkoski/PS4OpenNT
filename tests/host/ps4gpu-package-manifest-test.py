#!/usr/bin/env python3
"""Verify deterministic PS4 GPU package hashing and tamper detection."""

import json
from pathlib import Path
import subprocess
import tempfile


script = Path(__file__).resolve().parents[2] / "tools/ps4gpu-package-manifest.py"
components = (
    "drivers/directx/ps4gpu/ps4gpu.sys",
    "dll/directx/ps4d3d9/ps4d3d9.dll",
    "dll/directx/ps4d3d11/ps4d3d11.dll",
    "dll/opengl/ps4ogl/ps4ogl.dll",
    "dll/directx/ps4mft/ps4mft.dll",
)


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    repo = root / "repo"
    amd64 = root / "package/amd64"
    i386 = root / "package/i386"
    package = root / "package"
    firmware = root / "firmware"
    (repo / "integration/libernt").mkdir(parents=True)
    (repo / "drivers/gpu/include").mkdir(parents=True)
    (repo / "integration/libernt/LIBERNT_REVISION").write_text(
        "1ade5009aa9b3f3d5735a828e712846a5befcaf9\n"
    )
    (repo / "drivers/gpu/include/ps4gpu_model.h").write_text(
        "#define PS4GPU_CORE_MODEL_ABI_VERSION 1u\n"
        "#define PS4GPU_CORE_LIBERNT_WDDM_LEVEL 3200u\n"
        "#define PS4GPU_CORE_LIBERNT_WDDM_DDI_VERSION 0x11007u\n"
    )
    for index, relative in enumerate(components):
        for architecture, base in (("amd64", amd64), ("i386", i386)):
            if relative == "drivers/directx/ps4gpu/ps4gpu.sys":
                if architecture == "i386":
                    continue
            path = base / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(bytes((index, architecture == "i386")) * 64)
    firmware.mkdir()
    firmware_file = firmware / "liverpool_refresh_uvd.bin"
    firmware_file.write_bytes(b"firmware")
    manifest = root / "manifest.json"

    subprocess.run(
        [
            str(script),
            "write",
            "--repo",
            str(repo),
            "--model",
            "9923",
            "--amd64-build",
            str(amd64),
            "--i386-build",
            str(i386),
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
    assert data["target"] == "LiberNT" and data["wddm_level"] == "3200"
    assert len(data["artifacts"]) == 9 and len(data["firmware"]) == 1
    staged_firmware = package / "firmware"
    staged_firmware.mkdir(parents=True)
    (staged_firmware / firmware_file.name).write_bytes(firmware_file.read_bytes())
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

    (amd64 / "dll/opengl/ps4ogl/ps4ogl.dll").write_bytes(b"tampered")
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

print("PASS: PS4 GPU package manifest records and detects byte changes")
