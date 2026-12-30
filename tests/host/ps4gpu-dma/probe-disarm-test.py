#!/usr/bin/env python3
# PROJECT:     PS4OpenNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     A startup probe that hangs must be off at the next start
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

SOURCE = (args.root / "drivers/directx/ps4gpu/platform_ps4gpu.c").read_text()


def extract(name):
    match = re.search(rf"^static \w+\n{name}\(.*?^\}}", SOURCE, re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"could not find {name}")
    return match.group()


begun = re.findall(r'Ps4GpuBegin(?:Validated)?Probe\(Context, Device->PhysicalDeviceObject, L"(\w+)"\)', SOURCE)
ended = re.findall(r'Ps4GpuEndProbe\(Context, Device->PhysicalDeviceObject, L"(\w+)"\);', SOURCE)
assert begun and begun == ended and len(set(begun)) == len(begun), (begun, ended)
validated = re.findall(r'Ps4GpuBeginValidatedProbe\(Context, Device->PhysicalDeviceObject, L"(\w+)"\)', SOURCE)
assert validated == ["GfxMsaaResolveProbe", "GfxMsaaSrgbResolveProbe", "GfxMsaaDepthSrvProbe", "GfxMsaaD16SrvProbe",
                     "GfxMsaaD32S8SrvsProbe", "GfxMsaaIntegerClearProbe", "GfxMsaaFormatsProbe",
                     "GfxMsaaOpaqueFormatsProbe", "GfxConditionalExecProbe", "GfxPipelineStatsProbe"], validated

HARNESS = r"""
#include <assert.h>
#include <stdio.h>
#include <wchar.h>
#define _In_
#define _Inout_
#define VOID void
#define TRUE 1
#define FALSE 0
#define NT_SUCCESS(Status) ((Status) >= 0)
#define Ps4GpuLog(...) ((void)0)
typedef int BOOLEAN, NTSTATUS;
typedef unsigned long ULONG;
typedef unsigned long long ULONGLONG;
typedef const wchar_t *PCWSTR;
typedef void *PDEVICE_OBJECT;
typedef struct { struct { ULONGLONG NextFence; } GfxRing; ULONGLONG Completed; } GFX;
typedef struct { struct { GFX Gfx; struct { BOOLEAN AdvancedProbePending; } Gfx3d; } Hw; ULONG PciVendorId, PciDeviceId; }
    PS4GPU_CONTEXT, *PPS4GPU_CONTEXT;
#define PS4GPU_PCI_VENDOR_AMD 0x1002
#define PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH 0x9923
#define ABSENT 99UL
#define STATUS_OBJECT_NAME_NOT_FOUND (-2)

static ULONG Disk;
static NTSTATUS WriteStatus;
static ULONGLONG Ps4Gfx7QueryCompletedFence(GFX *Gfx, BOOLEAN IsCompute) { assert(!IsCompute); return Gfx->Completed; }
static BOOLEAN Ps4GpuProbeEnabled(PDEVICE_OBJECT Object, PCWSTR Name) { (void)Object; (void)Name; return Disk == 1; }
static NTSTATUS Ps4GpuReadDriverDword(PDEVICE_OBJECT Object, PCWSTR Name, ULONG *Value)
{
    (void)Object; (void)Name;
    *Value = Disk;
    return Disk == ABSENT ? STATUS_OBJECT_NAME_NOT_FOUND : 0;
}
static NTSTATUS Ps4GpuWriteDriverDword(PDEVICE_OBJECT Object, PCWSTR Name, ULONG Value)
{
    (void)Object; (void)Name;
    if (NT_SUCCESS(WriteStatus))
        Disk = Value;
    return WriteStatus;
}

@functions@

int main(void)
{
    PS4GPU_CONTEXT Context = {0};

    /* Off by default. */
    assert(!Ps4GpuBeginProbe(&Context, NULL, L"Probe") && Disk == 0);

    /* The value is off while the probe runs, and back when it leaves the ring idle. */
    Disk = 1;
    assert(Ps4GpuBeginProbe(&Context, NULL, L"Probe") && Disk == 0);
    Context.Hw.Gfx.GfxRing.NextFence = Context.Hw.Gfx.Completed = 3;
    Ps4GpuEndProbe(&Context, NULL, L"Probe");
    assert(Disk == 1 && !Context.Hw.Gfx3d.AdvancedProbePending);

    /* Without a write to the disk there is no probe. */
    WriteStatus = -1;
    assert(!Ps4GpuBeginProbe(&Context, NULL, L"Probe"));
    WriteStatus = 0;

    /* A stalled probe stays off and keeps the others from starting. */
    assert(Ps4GpuBeginProbe(&Context, NULL, L"Probe"));
    Context.Hw.Gfx.GfxRing.NextFence = 4;
    Ps4GpuEndProbe(&Context, NULL, L"Probe");
    assert(Disk == 0 && Context.Hw.Gfx3d.AdvancedProbePending);
    Disk = 1;
    assert(!Ps4GpuBeginProbe(&Context, NULL, L"Other") && Disk == 1);

    /* A fence that arrives late does not make a pending probe good. */
    Disk = 0;
    Context.Hw.Gfx.Completed = 4;
    Ps4GpuEndProbe(&Context, NULL, L"Probe");
    assert(Disk == 0);

    /* Somebody else owns the ring: do not start, and leave the value alone. */
    Disk = 1;
    Context.Hw.Gfx3d.AdvancedProbePending = FALSE;
    Context.Hw.Gfx.Completed = 3;
    assert(!Ps4GpuBeginProbe(&Context, NULL, L"Probe") && Disk == 1);

    /* A validated probe also runs without a value, but only on the console that passed it. */
    Context.Hw.Gfx.Completed = Context.Hw.Gfx.GfxRing.NextFence;
    Disk = ABSENT;
    assert(!Ps4GpuBeginValidatedProbe(&Context, NULL, L"Probe") && Disk == ABSENT);
    Context.PciVendorId = PS4GPU_PCI_VENDOR_AMD;
    Context.PciDeviceId = PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH;
    assert(!Ps4GpuBeginProbe(&Context, NULL, L"Probe") && Disk == ABSENT);
    assert(Ps4GpuBeginValidatedProbe(&Context, NULL, L"Probe") && Disk == 0);
    /* The console hung: the value stays 0, as after an explicit 0. */
    assert(!Ps4GpuBeginValidatedProbe(&Context, NULL, L"Probe") && Disk == 0);
    Disk = 1;
    assert(Ps4GpuBeginValidatedProbe(&Context, NULL, L"Probe") && Disk == 0);
    Ps4GpuEndProbe(&Context, NULL, L"Probe");
    assert(Disk == 1);
    WriteStatus = -1;
    assert(!Ps4GpuBeginValidatedProbe(&Context, NULL, L"Probe"));
    puts("self-disarming probes: ok");
    return 0;
}
"""

functions = "\n\n".join(
    extract(name)
    for name in ("Ps4GpuHoldProbeOff", "Ps4GpuDisarmProbe", "Ps4GpuGfxRingIdle", "Ps4GpuBeginProbe", "Ps4GpuEndProbe",
                 "Ps4GpuValidatedGate", "Ps4GpuBeginValidatedProbe")
)
with tempfile.TemporaryDirectory() as directory:
    source = Path(directory) / "probe-disarm.c"
    source.write_text(HARNESS.replace("@functions@", functions))
    binary = source.with_suffix("")
    subprocess.run([args.cc, "-std=gnu99", "-Wall", "-Werror", str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
