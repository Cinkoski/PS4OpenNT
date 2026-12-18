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

wait_vblank = re.search(
    r"^BOOLEAN\nPs4Dce8WaitForVBlank\(.*?^\}", source,
    re.MULTILINE | re.DOTALL
)
if not wait_vblank:
    raise RuntimeError("Could not extract VBlank wait function")
wait = wait_vblank.group()
if wait.count("PS4_DCE8_CRTC_STATUS_V_BLANK") < 3:
    raise RuntimeError("VBlank wait must qualify interrupt and polling returns by phase")
if "CurFrame != StartFrame" in wait:
    raise RuntimeError("Frame count is not a VBlank-edge qualification signal")
if "Interval.QuadPart = -1000LL;" not in wait:
    raise RuntimeError("Fallback VBlank polling must not skip a short blank interval")

query_scanline = re.search(
    r"^NTSTATUS\nPs4Dce8QueryScanLine\(.*?^\}", source,
    re.MULTILINE | re.DOTALL
)
if not query_scanline:
    raise RuntimeError("Could not extract DCE scanline query")
if "(PosReg >> 16) & PS4_DCE8_CRTC_VERT_COUNT_MASK" not in query_scanline.group():
    raise RuntimeError("CRTC status position must read V-count from bits 16:28")

vsync = (args.root / "drivers/directx/ps4softgpu/vsync_policy_core.h").read_text()
assert "SoftGpuVsyncInPublishedBlank" in vsync
assert "SOFTGPU_VSYNC_SCANLINE_GRACE_100NS 20000ULL" in vsync

platform = (args.root / "drivers/directx/ps4gpu/platform_ps4gpu.c").read_text()
scan_line = re.search(
    r"^NTSTATUS\nSoftGpuPlatformQueryScanLine\(.*?^\}", platform,
    re.MULTILINE | re.DOTALL
)
if not scan_line:
    raise RuntimeError("Could not extract platform scanline query")
if "SoftGpuVsyncInPublishedBlank(LastHardwareVsync, Now)" not in scan_line.group():
    raise RuntimeError("Published VBlank phase must qualify scanline reads")
notify = re.search(
    r"^VOID\nSoftGpuPlatformNotifyVsync\(.*?^\}", platform,
    re.MULTILINE | re.DOTALL
)
if not notify:
    raise RuntimeError("Could not extract platform VSync notification")
if "if (Status == STATUS_UNSUCCESSFUL)" not in notify.group():
    raise RuntimeError("Hardware VSync must use direct publication when synchronization is unavailable")
softgpu = (args.root / "drivers/directx/ps4softgpu/softgpu.c").read_text()
control3 = re.search(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiControlInterrupt3\(.*?^\}", softgpu,
    re.MULTILINE | re.DOTALL
)
if not control3:
    raise RuntimeError("Could not extract ControlInterrupt3")
if ("InterruptControl->VidPnSourceId != D3DDDI_ID_ALL" not in
        control3.group()):
    raise RuntimeError("Single-source VSync must accept D3DDDI_ID_ALL")
set_vsync = re.search(
    r"^static NTSTATUS\nSoftGpuSetVsyncState\(.*?^\}", softgpu,
    re.MULTILINE | re.DOTALL
)
if not set_vsync:
    raise RuntimeError("Could not extract VSync state control")
timer_guard = set_vsync.group().index(
    "if (!Device->VsyncTimerInitialized)")
if "SOFTGPU_PLATFORM_VSYNC" not in set_vsync.group() or (
        set_vsync.group().index("#if !defined(SOFTGPU_PLATFORM_VSYNC)") >
        timer_guard):
    raise RuntimeError("Hardware VSync must not depend on the software timer")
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
