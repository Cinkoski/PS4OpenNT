#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the standalone Windows PS4 GPU driver package boundary."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools/package-ps4-gpu-driver.py"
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
    return hashlib.sha256(path.read_bytes()).hexdigest()


with tempfile.TemporaryDirectory() as temporary:
    root = Path(temporary)
    components_root = root / "components"
    output = root / "driver-package"
    components_root.mkdir()
    clang = shutil.which("clang")
    assert clang is not None
    fixture_source = root / "fixture.c"
    fixture_source.write_text("void Entry(void) {}\n")
    pe_images = {}
    for arch, target in (
        ("amd64", "x86_64-w64-mingw32"),
        ("i386", "i686-w64-mingw32"),
    ):
        image = root / f"fixture-{arch}.dll"
        subprocess.run(
            [
                clang,
                f"--target={target}",
                "-nostdlib",
                "-shared",
                "-Wl,--entry,Entry",
                "-Wl,--subsystem,console",
                str(fixture_source),
                "-o",
                str(image),
            ],
            check=True,
            stderr=subprocess.DEVNULL,
        )
        pe_images[arch] = image.read_bytes()
    components = []
    for component, arch, artifact_name, package_name in REQUIRED:
        build = components_root / f"{component}-{arch}"
        build.mkdir()
        artifact = build / artifact_name
        artifact.write_bytes(pe_images[arch])
        components.append(
            {
                "id": component,
                "arch": arch,
                **(
                    {
                        "runtime_binding": "windows-wdk",
                        "wdk_displib_sha256": "0" * 64,
                    }
                    if component == "ps4gpu"
                    else {}
                ),
                "artifacts": [
                    {
                        "name": artifact_name,
                        "path": artifact.relative_to(components_root).as_posix(),
                        "sha256": sha256(artifact),
                        "machine": (
                            "pei-x86-64"
                            if arch == "amd64"
                            else "pei-i386"
                        ),
                    }
                ],
            }
        )
    (components_root / "manifest.json").write_text(
        json.dumps({"format": 1, "components": components})
    )

    subprocess.run(
        [
            sys.executable,
            str(SCRIPT),
            "--components-root",
            str(components_root),
            "--output",
            str(output),
        ],
        check=True,
    )
    package_manifest = json.loads((output / "manifest.json").read_text())
    assert package_manifest["target"] == "Windows 11 x64"
    assert package_manifest["os_graphics_replacements"] == []
    assert package_manifest["catalog_present"] is False
    assert package_manifest["files"][0]["runtime_binding"] == "windows-wdk"
    assert package_manifest["files"][0]["wdk_displib_sha256"] == "0" * 64
    assert sorted(path.name for path in output.iterdir()) == sorted(
        ["manifest.json", "ps4gpu.inf", *[item[3] for item in REQUIRED]]
    )

    before_mtimes = {
        path: path.stat().st_mtime_ns
        for path in output.iterdir()
        if path.is_file()
    }
    subprocess.run(
        [
            sys.executable,
            str(SCRIPT),
            "--components-root",
            str(components_root),
            "--output",
            str(output),
        ],
        check=True,
    )
    after_mtimes = {
        path: path.stat().st_mtime_ns
        for path in output.iterdir()
        if path.is_file()
    }
    assert after_mtimes == before_mtimes

    inf = (output / "ps4gpu.inf").read_text()
    assert "DriverPackageType=PlugAndPlay" in inf
    assert "CatalogFile.NTamd64=ps4gpu.cat" in inf
    assert (
        "CopyFiles=Ps4Gpu_Miniport.Copy,Ps4Gpu_UserMode.Copy,"
        "Ps4Gpu_UserMode.Wow.Copy"
    ) in inf
    for _, _, _, package_name in REQUIRED[1:]:
        assert package_name in inf
    assert "ps4d3d9.dll,ps4d3d9-amd64.dll" in inf
    assert "ps4d3d9.dll,ps4d3d9-i386.dll" in inf
    assert "dxgkrnl" not in inf.lower()
    assert "dxgmms2" not in inf.lower()
    for component in ("ps4d3d9", "ps4d3d11", "ps4ogl", "ps4mft"):
        cmake = (
            ROOT / "drivers/gpu" / component / "CMakeLists.txt"
        ).read_text()
        assert "ps4_add_win32_dll" in cmake
        assert "ENTRYPOINT DllMain" in cmake
        assert "HOSTBOUND" not in cmake
    builder = (ROOT / "tools/build-ps4-components.py").read_text()
    assert '"-DPS4GPU_USE_WDK_DISPLIB=ON"' in builder
    assert '"-DPS4GPU_USE_WDK_DISPLIB=OFF"' in builder
    kmd_cmake = (ROOT / "drivers/gpu/ps4gpu/CMakeLists.txt").read_text()
    assert "--section:_guard_c,IR" in kmd_cmake
    assert "--section:_guard_d,IR" in kmd_cmake

    for component in components:
        if component["id"] == "ps4gpu":
            component.pop("runtime_binding", None)
    (components_root / "manifest.json").write_text(
        json.dumps({"format": 1, "components": components})
    )
    rejected = subprocess.run(
        [
            sys.executable,
            str(SCRIPT),
            "--components-root",
            str(components_root),
            "--output",
            str(root / "rejected-package"),
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert rejected.returncode != 0
    assert "requires ps4gpu built with --wdk-displib" in rejected.stderr

    for component in components:
        if component["id"] == "ps4gpu":
            component["runtime_binding"] = "windows-wdk"
            component.pop("wdk_displib_sha256")
    (components_root / "manifest.json").write_text(
        json.dumps({"format": 1, "components": components})
    )
    rejected = subprocess.run(
        [
            sys.executable,
            str(SCRIPT),
            "--components-root",
            str(components_root),
            "--output",
            str(root / "missing-provenance"),
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert rejected.returncode != 0
    assert "requires the WDK displib SHA-256" in rejected.stderr

    for component in components:
        if component["id"] == "ps4gpu":
            component["wdk_displib_sha256"] = "0" * 64
        else:
            component["artifacts"][0]["machine"] = ""
            break
    (components_root / "manifest.json").write_text(
        json.dumps({"format": 1, "components": components})
    )
    rejected = subprocess.run(
        [
            sys.executable,
            str(SCRIPT),
            "--components-root",
            str(components_root),
            "--output",
            str(root / "missing-machine"),
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert rejected.returncode != 0
    assert "missing or invalid PE machine metadata" in rejected.stderr

    for component in components:
        if component["id"] != "ps4gpu":
            artifact = component["artifacts"][0]
            component["artifacts"][0]["machine"] = (
                "pei-x86-64"
                if component["arch"] == "amd64"
                else "pei-i386"
            )
            image = components_root / artifact["path"]
            data = bytearray(image.read_bytes())
            pe_offset = int.from_bytes(data[0x3C:0x40], "little")
            sections = int.from_bytes(
                data[pe_offset + 6:pe_offset + 8], "little"
            )
            optional = int.from_bytes(
                data[pe_offset + 20:pe_offset + 22], "little"
            )
            section = pe_offset + 24 + optional
            characteristics = section + (sections - 1) * 40 + 36
            data[characteristics:characteristics + 4] = (
                int.from_bytes(
                    data[characteristics:characteristics + 4], "little"
                ) & ~0xE0000000
            ).to_bytes(4, "little")
            image.write_bytes(data)
            artifact["sha256"] = sha256(image)
            break
    (components_root / "manifest.json").write_text(
        json.dumps({"format": 1, "components": components})
    )
    rejected = subprocess.run(
        [
            sys.executable,
            str(SCRIPT),
            "--components-root",
            str(components_root),
            "--output",
            str(root / "unreadable-section"),
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert rejected.returncode != 0
    assert "has no memory access flag" in rejected.stderr

print("PASS: Windows PS4 GPU package contains only KMD/UMD/MFT payloads")
