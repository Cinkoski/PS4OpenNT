#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
r"""Verify the C:\FW folder of an IMG, with and without firmware."""

from __future__ import annotations

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
BUNDLE = ROOT / "boot/uefi/bundle"
sys.path.insert(0, str(ROOT / "tools"))
import ps4image  # noqa: E402

README = BUNDLE / "FW-README.txt"
NAME = r"[A-Za-z0-9_]+\.bin"
# The pin exists, but no code loads this file yet.
UNUSED = {"gladius_uvd.bin"}


def driver_names() -> set[str]:
    names: set[str] = set()
    for folder in ("drivers/gpu/ps4gpu", "drivers/wifi/mt7668",
                   "drivers/bluetooth/btmtksdio"):
        for path in (ROOT / folder).glob("*.[ch]"):
            for literal in re.findall(r'L"([^"]*\.bin)"',
                                      path.read_text(encoding="utf-8")):
                names.add(literal.rsplit("\\", 1)[-1])
    return names - UNUSED


def stage(root: Path, mt7668: str, amdgpu: str) -> set[str]:
    tools = root / "tools"
    tools.mkdir(parents=True)
    for name, body in (
        ("wimlib-imagex", 'for a; do case "$a" in --dest-dir=*) '
                          'mkdir -p "${a#*=}/Windows/system32/config";; esac; done'),
        ("hivexsh", "cat > /dev/null"),
    ):
        (tools / name).write_text(f"#!/bin/sh\n{body}\n", encoding="utf-8")
        (tools / name).chmod(0o755)
    for name in ("boot.wim", "hal.dll"):
        (root / name).write_bytes(b"fixture")
    environment = dict(os.environ, PATH=f"{tools}:{os.environ['PATH']}",
                       PS4_WIM_CACHE_ROOT=str(root / "cache"))
    subprocess.run(
        ["bash", str(BUNDLE / "stage-wim-overlay.sh"),
         "--wim", str(root / "boot.wim"), "--stage", str(root / "stage"),
         "--hal", str(root / "hal.dll"),
         "--drvdb", str(BUNDLE / "ps4gpu-drvdb.hivexsh"),
         "--mt7668", mt7668, "--amdgpu", amdgpu],
        check=True, env=environment, stdout=subprocess.DEVNULL)
    subprocess.run(
        [sys.executable, str(ROOT / "tools/calculate-ntfs-image-size.py"),
         str(root / "stage"), str(root / "files.lst"), "16"],
        check=True, stdout=subprocess.DEVNULL)
    listed = (root / "files.lst").read_text(encoding="utf-8").splitlines()
    return {line.split("=", 1)[0] for line in listed}


readme_names = set(re.findall(NAME, README.read_text(encoding="utf-8")))
makefile = (ROOT / "boot/uefi/Makefile").read_text(encoding="utf-8")
makefile_names = set(re.findall(NAME, "".join(
    re.findall(r"^(?:MT7668|AMDGPU)_BIN := .*$", makefile, re.M))))
assert readme_names == driver_names(), readme_names ^ driver_names()
assert makefile_names == driver_names(), makefile_names ^ driver_names()
image_names = {name for _, _, names in ps4image.FIRMWARE for name in names}
assert image_names == driver_names(), image_names ^ driver_names()

with tempfile.TemporaryDirectory() as directory:
    base = Path(directory)
    files = stage(base / "empty", "", "")
    assert {name for name in files if name.startswith("FW/")} == {"FW/README.txt"}

    wifi = base / "EEPROM_MT7668.bin"
    gpu = base / "liverpool_rlc.bin"
    wifi.write_bytes(b"wifi")
    gpu.write_bytes(b"gpu")
    files = stage(base / "full", str(wifi), str(gpu))
    assert {name for name in files if name.startswith("FW/")} == {
        "FW/README.txt", "FW/EEPROM_MT7668.bin", "FW/liverpool_rlc.bin"}
    assert not any(name.endswith(".bin") and not name.startswith("FW/")
                   for name in files)

print(r"PASS: an IMG has C:\FW with and without firmware")
