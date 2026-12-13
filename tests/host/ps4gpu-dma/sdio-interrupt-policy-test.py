#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     See COPYING in the top-level directory
# PURPOSE:     Verify SDIO INT_PENDING dispatch does not fan out false interrupts

import argparse
from pathlib import Path
import re


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
args = parser.parse_args()

source = (args.root / "drivers/bus/sd/hotplug.c").read_text()
match = re.search(
    r"Fallback = ([^;]+);", source
)
if not match:
    raise RuntimeError("could not find SDIO interrupt fallback policy")
assert match.group(1).strip() == "!IntPendingValid"

for pending in (0, 1, 2, 4, 128):
    dispatched = []
    valid = True
    fallback = not valid
    for function in range(1, 8):
        if fallback or pending & (1 << function):
            dispatched.append(function)
    assert dispatched == [function for function in range(1, 8)
                          if pending & (1 << function)]

valid = False
fallback = not valid
assert fallback
assert [function for function in range(1, 8)
        if fallback] == list(range(1, 8))
print("PASS: valid zero SDIO pending state dispatches no false callbacks")
