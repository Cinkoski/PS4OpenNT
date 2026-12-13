#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/directx/ps4gpu/ps4_hw.c").read_text()
wait_fences = re.search(
    r"^static NTSTATUS\nPs4HwWaitFences\(.*?^\}$", source, re.MULTILINE | re.DOTALL
)
release_bo = re.search(
    r"^VOID\nPs4HwReleaseBo\(.*?^\}$", source, re.MULTILINE | re.DOTALL
)
destroy_bo = re.search(
    r"^static NTSTATUS\nPs4HwDestroyBoInternal\(.*?^\}$",
    source,
    re.MULTILINE | re.DOTALL,
)
if not wait_fences or not release_bo or not destroy_bo:
    raise RuntimeError("Could not extract BO retirement functions")

for name, function in (("release", release_bo.group()), ("destroy", destroy_bo.group())):
    for marker in ("Ps4HwWaitFences(", "RtlZeroMemory(Entry, sizeof(*Entry))"):
        if marker not in function:
            raise RuntimeError(f"{name} no longer contains {marker}")
    clear_offsets = [
        match.start()
        for match in re.finditer(r"RtlZeroMemory\(Entry, sizeof\(\*Entry\)\)", function)
    ]
    if not clear_offsets:
        raise RuntimeError(f"{name} has no BO-clear point")
    for clear_offset in clear_offsets:
        prefix = function[:clear_offset]
        if "Ps4HwWaitFences(" not in prefix:
            raise RuntimeError(f"{name} clears a BO entry before checking retirement")

fixture = r"""
#include <assert.h>
#include <stdint.h>

typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int NTSTATUS;
typedef void VOID;
typedef void *PVOID;
typedef int BOOLEAN;

#define FALSE 0
#define TRUE 1
#define STATUS_SUCCESS 0
#define STATUS_DEVICE_NOT_READY (-3)
#define STATUS_IO_TIMEOUT (-5)
#define NT_SUCCESS(status) ((status) >= 0)
#define _Inout_
#define _In_

#define PS4_HW_MAX_WAIT_TIMEOUT_MS 5000UL

typedef struct { BOOLEAN Ready; } PS4_GFX7_RING;
typedef struct {
    BOOLEAN Initialized;
    PS4_GFX7_RING GfxRing;
    PS4_GFX7_RING ComputeRing;
} PS4_GFX7_STATE, *PPS4_GFX7_STATE;
typedef struct { BOOLEAN Ready; } PS4_SDMA_ENGINE;
typedef struct {
    BOOLEAN Initialized;
    PS4_SDMA_ENGINE Engine[1];
} PS4_SDMA_STATE, *PPS4_SDMA_STATE;
typedef struct {
    PS4_GFX7_STATE Gfx;
    PS4_SDMA_STATE Sdma;
} PS4_HW_STATE, *PPS4_HW_STATE;

static ULONGLONG CompletedGfx, CompletedCompute, CompletedSdma;
static NTSTATUS GfxWaitStatus, ComputeWaitStatus, SdmaWaitStatus;
static unsigned GfxWaitCalls, ComputeWaitCalls, SdmaWaitCalls;

static ULONGLONG Ps4Gfx7QueryCompletedFence(PPS4_GFX7_STATE Gfx, BOOLEAN IsCompute)
{
    (void)Gfx;
    return IsCompute ? CompletedCompute : CompletedGfx;
}

static NTSTATUS Ps4Gfx7WaitFence(PPS4_GFX7_STATE Gfx, BOOLEAN IsCompute,
                                 ULONGLONG Fence, ULONG TimeoutMs)
{
    (void)Gfx;
    (void)Fence;
    (void)TimeoutMs;
    if (IsCompute)
    {
        ++ComputeWaitCalls;
        return ComputeWaitStatus;
    }
    ++GfxWaitCalls;
    return GfxWaitStatus;
}

static ULONGLONG Ps4SdmaQueryCompletedFence(PPS4_SDMA_STATE Sdma)
{
    (void)Sdma;
    return CompletedSdma;
}

static NTSTATUS Ps4SdmaWaitFence(PPS4_SDMA_STATE Sdma, ULONGLONG Fence, ULONG TimeoutMs)
{
    (void)Sdma;
    (void)Fence;
    (void)TimeoutMs;
    ++SdmaWaitCalls;
    return SdmaWaitStatus;
}
"""

fixture += wait_fences.group() + r"""

static void Reset(PS4_HW_STATE *Hw)
{
    *Hw = (PS4_HW_STATE){0};
    CompletedGfx = CompletedCompute = CompletedSdma = 0;
    GfxWaitStatus = ComputeWaitStatus = SdmaWaitStatus = STATUS_SUCCESS;
    GfxWaitCalls = ComputeWaitCalls = SdmaWaitCalls = 0;
}

int main(void)
{
    PS4_HW_STATE Hw;
    Reset(&Hw);
    assert(Ps4HwWaitFences(&Hw, 0, 0, 0) == STATUS_SUCCESS);

    Reset(&Hw);
    assert(Ps4HwWaitFences(&Hw, 1, 0, 0) == STATUS_DEVICE_NOT_READY);
    assert(GfxWaitCalls == 0);

    Reset(&Hw);
    Hw.Gfx.Initialized = TRUE;
    Hw.Gfx.GfxRing.Ready = TRUE;
    CompletedGfx = 1;
    assert(Ps4HwWaitFences(&Hw, 1, 0, 0) == STATUS_SUCCESS);
    assert(GfxWaitCalls == 0);

    Reset(&Hw);
    Hw.Gfx.Initialized = TRUE;
    Hw.Gfx.GfxRing.Ready = TRUE;
    GfxWaitStatus = STATUS_IO_TIMEOUT;
    assert(Ps4HwWaitFences(&Hw, 1, 0, 0) == STATUS_IO_TIMEOUT);
    assert(GfxWaitCalls == 1);

    Reset(&Hw);
    Hw.Gfx.Initialized = TRUE;
    Hw.Gfx.GfxRing.Ready = TRUE;
    Hw.Gfx.ComputeRing.Ready = TRUE;
    Hw.Sdma.Initialized = TRUE;
    Hw.Sdma.Engine[0].Ready = TRUE;
    assert(Ps4HwWaitFences(&Hw, 1, 2, 3) == STATUS_SUCCESS);
    assert(GfxWaitCalls == 1 && ComputeWaitCalls == 1 && SdmaWaitCalls == 1);

    Reset(&Hw);
    Hw.Gfx.Initialized = TRUE;
    Hw.Gfx.GfxRing.Ready = TRUE;
    CompletedGfx = 1;
    assert(Ps4HwWaitFences(&Hw, 1, 1, 0) == STATUS_DEVICE_NOT_READY);
    assert(GfxWaitCalls == 0 && ComputeWaitCalls == 0);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "bo-retirement.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(path), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
