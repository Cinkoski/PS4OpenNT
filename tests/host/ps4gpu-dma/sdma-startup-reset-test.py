#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Guard SDMA warmboot reset before firmware and ring startup
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import argparse
from pathlib import Path
import re


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
args = parser.parse_args()

source = (args.root / "drivers/directx/ps4gpu/ps4_sdma.c").read_text()


def function(name):
    match = re.search(
        rf"^(?:static )?(?:VOID|NTSTATUS|PCWSTR|PVOID|ULONG)\n{name}\([^;]*\)\n\{{.*?^\}}",
        source,
        re.MULTILINE | re.DOTALL,
    )
    if not match:
        raise RuntimeError(f"Could not extract {name}")
    return match.group()


start = function("Ps4SdmaStartInstance")
reset = function("Ps4SdmaResetInstance")
stop = function("Ps4SdmaStopQueue")

load = start.index("Ps4SdmaLoadMicrocode")
startup_reset = start.index("Ps4SdmaResetInstance")
ucode = start.index("Ps4SdmaProgramMicrocode")
if not load < startup_reset < ucode:
    raise RuntimeError("SDMA must reset retained hardware state before uploading microcode")

required_reset_steps = (
    "Ps4SdmaHaltInstance",
    "PS4_REG_SRBM_SOFT_RESET",
    "Asserted = Original | ResetMask",
    "Original =",
    "Ps4SdmaCheckQueueStopped",
)
for step in required_reset_steps:
    if reset.count(step) == 0:
        raise RuntimeError(f"SDMA startup reset is missing {step}")
if reset.count("Ps4RegWrite32") < 2 or reset.count("KeStallExecutionProcessor(50)") < 2:
    raise RuntimeError("SDMA startup reset must assert, delay, release, and delay")
if reset.index("Ps4SdmaHaltInstance") > reset.index("Asserted = Original | ResetMask"):
    raise RuntimeError("SDMA ring and F32 must halt before asserting soft reset")
if "Status = Ps4SdmaResetInstance(Gmc, Instance, &Stage)" not in stop:
    raise RuntimeError("Recovery stop and startup reset must share the same helper")

print("PASS: SDMA startup resets hardware before microcode upload")
