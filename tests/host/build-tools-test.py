#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify build cache and media staging entry points."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    components = root / "components"
    output = root / "package"
    artifact = components / "fixture-amd64" / "fixture.sys"
    artifact.parent.mkdir(parents=True)
    artifact.write_bytes(b"fixture-v1")
    components_manifest = {
        "format": 1,
        "components": [
            {
                "id": "fixture",
                "arch": "amd64",
                "install": "Windows/System32/drivers",
                "artifacts": [
                    {
                        "name": "fixture.sys",
                        "path": "fixture-amd64/fixture.sys",
                        "sha256": sha256(artifact),
                        "machine": "pei-x86-64",
                    }
                ],
            }
        ],
    }
    components.mkdir(exist_ok=True)
    (components / "manifest.json").write_text(
        json.dumps(components_manifest),
        encoding="utf-8",
    )

    package_script = ROOT / "tools/package-ps4-components.py"
    subprocess.run(
        [
            sys.executable,
            str(package_script),
            "--components-root",
            str(components),
            "--output",
            str(output),
        ],
        check=True,
    )
    before = {
        path: path.stat().st_mtime_ns
        for path in output.rglob("*")
        if path.is_file()
    }
    reused = subprocess.run(
        [
            sys.executable,
            str(package_script),
            "--components-root",
            str(components),
            "--output",
            str(output),
        ],
        check=True,
        stdout=subprocess.PIPE,
        text=True,
    )
    assert "reused unchanged package" in reused.stdout
    after = {
        path: path.stat().st_mtime_ns
        for path in output.rglob("*")
        if path.is_file()
    }
    assert after == before

    artifact.write_bytes(b"fixture-v2")
    components_manifest["components"][0]["artifacts"][0]["sha256"] = sha256(artifact)
    (components / "manifest.json").write_text(
        json.dumps(components_manifest),
        encoding="utf-8",
    )
    subprocess.run(
        [
            sys.executable,
            str(package_script),
            "--components-root",
            str(components),
            "--output",
            str(output),
            "--force",
        ],
        check=True,
    )
    packaged = output / "Windows/System32/drivers/fixture.sys"
    assert packaged.read_bytes() == b"fixture-v2"

    stage = root / "stage"
    stage.mkdir()
    (stage / "one.bin").write_bytes(b"123456789")
    (stage / "empty").mkdir()
    filelist = root / "files.lst"
    size_result = subprocess.run(
        [
            sys.executable,
            str(ROOT / "tools/calculate-ntfs-image-size.py"),
            str(stage),
            str(filelist),
            "16",
        ],
        check=True,
        stdout=subprocess.PIPE,
        text=True,
    )
    assert int(size_result.stdout.strip()) >= 80
    filelist_text = filelist.read_text(encoding="utf-8")
    assert "one.bin=/" in filelist_text
    assert "empty=" in filelist_text

build_script = (ROOT / "tools/build-libernt-ps4.sh").read_text(encoding="utf-8")
assert "out/libernt-$PIN" in build_script
assert "residual/LiberNT" in build_script
assert "base_image_current" in build_script

component_script = (
    ROOT / "tools/build-ps4-components.py"
).read_text(encoding="utf-8")
assert ".ps4opennt-build.json" in component_script

prepare_script = (
    ROOT / "tools/prepare-libernt-sdk.py"
).read_text(encoding="utf-8")
assert "out/libernt-{PIN}" in prepare_script

ram_script = (
    ROOT / "boot/uefi/bundle/build-ramimg.sh"
).read_text(encoding="utf-8")
usb_script = (
    ROOT / "boot/uefi/bundle/build-usbimg.sh"
).read_text(encoding="utf-8")
assert "stage-wim-overlay.sh" in ram_script
assert "stage-wim-overlay.sh" in usb_script
assert "wimlib-imagex extract" not in ram_script
assert "wimlib-imagex extract" not in usb_script

print("PASS: build caches and staged package/media helpers are incremental")
