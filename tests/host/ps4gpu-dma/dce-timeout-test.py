#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
from pathlib import Path
import re


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
args = parser.parse_args()

source = (args.root / "drivers/directx/ps4gpu/ps4_dce8.c").read_text()
set_mode = re.search(
    r"^NTSTATUS\nPs4Dce8SetMode\(.*?^\}", source, re.MULTILINE | re.DOTALL
)
set_power = re.search(
    r"^NTSTATUS\nPs4Dce8SetPower\(.*?^\}", source, re.MULTILINE | re.DOTALL
)
if not set_mode or not set_power:
    raise RuntimeError("Could not extract DCE mode/power functions")

mode = set_mode.group()
power = set_power.group()
if re.search(
    r"\(VOID\)\s*Ps4Dce8WaitForMasterState\(State,\s*Pipe,\s*TRUE,", mode + power
):
    raise RuntimeError("A DCE MASTER_EN enable wait result is still discarded")
if mode.count("if (!Ps4Dce8WaitForMasterState(State, Pipe, TRUE, 10UL))") != 2:
    raise RuntimeError("DCE mode-set must propagate both MASTER_EN enable waits")
if power.count("if (!Ps4Dce8WaitForMasterState(State, Pipe, TRUE, 10UL))") != 1:
    raise RuntimeError("DCE power-on must verify current MASTER_EN state")
if "return STATUS_IO_TIMEOUT;" not in mode or "return STATUS_IO_TIMEOUT;" not in power:
    raise RuntimeError("DCE enable timeout is not surfaced to the caller")

platform = (args.root / "drivers/directx/ps4gpu/platform_ps4gpu.c").read_text()
initialize_timing = re.search(
    r"^VOID\nSoftGpuPlatformInitializeTiming\(.*?^\}", platform, re.MULTILINE | re.DOTALL
)
if not initialize_timing:
    raise RuntimeError("Could not extract platform timing initialization")
if not re.search(
    r"if \(!Ps4IhHasDeliveredVblankIrqs\(Context->Dce8.Ih\)\).*?return;",
    initialize_timing.group(),
    re.DOTALL,
):
    raise RuntimeError("VBlank polling must fall back when no IRQ cadence exists")

mode_call = re.search(
    r"Status = Ps4Dce8SetMode\(&Context->Dce8,.*?if \(!NT_SUCCESS\(Status\)\)",
    platform,
    re.DOTALL,
)
if not mode_call:
    raise RuntimeError("Platform mode-set call no longer propagates DCE status")

hdmi = (args.root / "drivers/directx/ps4gpu/ps4_hdmi.c").read_text()
match_vic = re.search(
    r"^static BOOLEAN\nPs4HdmiVicMatchesMode\(.*?^\}", hdmi,
    re.MULTILINE | re.DOTALL)
configure_hdmi = re.search(
    r"^NTSTATUS\nPs4HdmiConfigureMode\(.*?^\}", hdmi,
    re.MULTILINE | re.DOTALL)
if not match_vic or not configure_hdmi:
    raise RuntimeError("Could not extract HDMI VIC validation")
if "Ps4HdmiInferVic(Width, Height, RefreshHz)" not in match_vic.group():
    raise RuntimeError("Explicit HDMI VIC is not checked against the requested timing")
configure = configure_hdmi.group()
vic_check = configure.index("Ps4HdmiVicMatchesMode(Vic, Width, Height, RefreshHz)")
mode_allowed = configure.index("Ps4HdmiIsModeAllowed(EffectiveVic, PixelClockKhz)")
if vic_check > mode_allowed or "return STATUS_INVALID_PARAMETER;" not in configure[vic_check:mode_allowed]:
    raise RuntimeError("HDMI VIC mismatch must fail before bridge programming")
