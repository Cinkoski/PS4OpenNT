#!/usr/bin/env python3
# PROJECT:     PS4OpenNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Run the GFX7 probes with the real command builder and slot sizes
# COPYRIGHT:   Copyright 2026 PS4OpenNT contributors

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
driver = args.root / "drivers/directx/ps4gpu"

slot_size = re.search(r"^#define PS4_WDDM_GFX_IB_SLOT_SIZE .*$",
                      (driver / "ps4_wddm_dma.h").read_text(), re.MULTILINE)
if not slot_size:
    raise RuntimeError("Could not find PS4_WDDM_GFX_IB_SLOT_SIZE")
with tempfile.TemporaryDirectory() as temp:
    # The fixture declares what the driver takes from these headers.
    for name in ("ntddk.h", "windef.h", "dispmprt.h", "debug.h"):
        (Path(temp) / name).write_text("")
    (Path(temp) / "wddm-slot-size.h").write_text(slot_size.group() + "\n")
    executable = Path(temp) / "gfx3d-probe"
    host = args.root / "submodules/host-tests/ps4d3d11"
    compiler = args.root / "dll/directx/ps4d3d11"
    objects = []
    for source in (Path(__file__).with_name("tess-resources-vm.c"), host / "gcn2-semantic-vm.c", compiler / "dxbc_gcn.c"):
        objects.append(str(Path(temp) / source.with_suffix(".o").name))
        subprocess.run([args.cc, "-std=c99", "-O1", "-c", "-I", str(host), "-I", str(compiler),
                        "-I", str(args.root / "sdk/include"), "-I", str(driver), str(source), "-o", objects[-1]],
                       check=True)
    # Most of the driver file is unreachable here; the linker drops it together
    # with its references to the rest of the driver.
    subprocess.run([args.cc, "-std=gnu11", "-w", "-O1", "-ffunction-sections", "-Wl,--gc-sections",
                    "-I", temp, "-I", str(args.root / "sdk/include"), "-I", str(driver),
                    str(Path(__file__).with_name("gfx3d-probe-test.c")), *objects, "-lm",
                    "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
