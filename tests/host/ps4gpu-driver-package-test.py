#!/usr/bin/env python3
"""Verify the standalone Windows PS4 GPU driver package boundary."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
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
    components = []
    for index, (component, arch, artifact_name, package_name) in enumerate(REQUIRED):
        build = components_root / f"{component}-{arch}"
        build.mkdir()
        artifact = build / artifact_name
        artifact.write_bytes(bytes((index, 0x5A, 0xA5)) * 32)
        components.append(
            {
                "id": component,
                "arch": arch,
                "artifacts": [
                    {
                        "name": artifact_name,
                        "path": artifact.relative_to(components_root).as_posix(),
                        "sha256": sha256(artifact),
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
    assert sorted(path.name for path in output.iterdir()) == sorted(
        ["manifest.json", "ps4gpu.inf", *[item[3] for item in REQUIRED]]
    )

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

print("PASS: Windows PS4 GPU package contains only KMD/UMD/MFT payloads")
