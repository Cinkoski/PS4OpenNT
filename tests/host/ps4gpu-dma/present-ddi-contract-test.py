#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the PS4 DMA flip contract in SoftGpuDdiPresent."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

dma = (args.root / "drivers/directx/ps4softgpu/dma.c").read_text()
core = (args.root / "drivers/directx/ps4softgpu/softgpu_2d_core.h").read_text()
present = re.search(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiPresent\(.*?^\}",
    dma,
    re.MULTILINE | re.DOTALL,
)
policy = re.search(
    r"^FORCEINLINE SOFTGPU_2D_PRESENT_POLICY\n"
    r"SoftGpu2dPresentEvaluate\(.*?^\}",
    core,
    re.MULTILINE | re.DOTALL,
)
if not present or not policy:
    raise RuntimeError("Could not extract the SoftGPU present contract")

fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef int NTSTATUS, BOOLEAN;
typedef int32_t LONG;
typedef uint32_t UINT, ULONG;
typedef ULONG *PULONG;
typedef uint64_t ULONGLONG;
typedef size_t SIZE_T;
typedef void *PVOID;
typedef unsigned char *PUCHAR;

#define TRUE 1
#define FALSE 0
#define _In_
#define _Inout_
#define APIENTRY
#define FORCEINLINE static inline
#define NT_SUCCESS(status) ((status) >= 0)
#define RtlZeroMemory(pointer, size) memset((pointer), 0, (size))
#define FIELD_OFFSET(type, field) offsetof(type, field)
#define MAXULONG UINT32_MAX

#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_INVALID_HANDLE (-2)
#define STATUS_DELETE_PENDING (-3)
#define STATUS_NOT_SUPPORTED (-4)
#define STATUS_INTEGER_OVERFLOW (-5)
#define STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER (-6)

#define D3DDDI_FLIPINTERVAL_FOUR 4
#define DXGK_PRESENT_SOURCE_INDEX 1
#define DXGK_PRESENT_DESTINATION_INDEX 2
#define SOFTGPU_CMD_MAGIC 0x434D4753UL
#define SOFTGPU_CMD_OP_NOP 0
#define SOFTGPU_CMD_OP_BLT 2
#define SOFTGPU_CMD_OP_FILL 3

typedef struct {
    LONG left, top, right, bottom;
} RECT;

typedef struct {
    UINT Flip : 1;
    UINT Blt : 1;
    UINT ColorFill : 1;
} DXGK_PRESENTFLAGS;

typedef struct {
    PVOID hDeviceSpecificAllocation;
} DXGK_ALLOCATIONLIST, *PDXGK_ALLOCATIONLIST;

typedef struct {
    UINT AllocationIndex;
    ULONGLONG PatchOffset;
} D3DDDI_PATCHLOCATIONLIST, *PD3DDDI_PATCHLOCATIONLIST;

typedef struct {
    PVOID pDmaBuffer;
    UINT DmaSize;
    PDXGK_ALLOCATIONLIST pAllocationList;
    PD3DDDI_PATCHLOCATIONLIST pPatchLocationListOut;
    UINT PatchLocationListOutSize;
    UINT MultipassOffset;
    UINT Color;
    RECT DstRect;
    RECT SrcRect;
    UINT SubRectCnt;
    const RECT *pDstSubRects;
    UINT FlipInterval;
    DXGK_PRESENTFLAGS Flags;
    UINT NumSrcAllocations;
    UINT NumDstAllocations;
} DXGKARG_PRESENT, *PDXGKARG_PRESENT;

typedef struct {
    BOOLEAN Stopped;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;

typedef struct {
    PSOFTGPU_DEVICE Adapter;
} SOFTGPU_KMD_DEVICE, *PSOFTGPU_KMD_DEVICE;

typedef struct {
    UINT Unused;
} SOFTGPU_OPENALLOC, *PSOFTGPU_OPENALLOC;

typedef struct {
    ULONG Magic;
    ULONG Size;
    ULONG Op;
    ULONG Color;
    ULONGLONG SrcAddress;
    ULONGLONG DstAddress;
    RECT SrcRect;
    RECT DstRect;
    ULONG SrcPitch;
    ULONG DstPitch;
} SOFTGPU_CMD, *PSOFTGPU_CMD;

typedef enum _SOFTGPU_2D_PRESENT_POLICY
{
    SoftGpu2dPresentInvalid = 0,
    SoftGpu2dPresentNoOp,
    SoftGpu2dPresentBlt,
    SoftGpu2dPresentFill
} SOFTGPU_2D_PRESENT_POLICY;

static SOFTGPU_DEVICE Device;
static SOFTGPU_KMD_DEVICE KmdDevice;
static SOFTGPU_OPENALLOC ValidSource;

static NTSTATUS
SoftGpuResolveDmaOwner(
    _In_ PVOID Context,
    PSOFTGPU_KMD_DEVICE *OutKmdDevice,
    PSOFTGPU_DEVICE *OutDevice)
{
    (void)Context;
    *OutKmdDevice = &KmdDevice;
    *OutDevice = &Device;
    return STATUS_SUCCESS;
}

static NTSTATUS
SoftGpuValidateSurfaceOpen(
    PSOFTGPU_KMD_DEVICE Owner,
    PSOFTGPU_OPENALLOC Open)
{
    if (Owner != &KmdDevice || Open != &ValidSource)
        return STATUS_INVALID_HANDLE;
    return STATUS_SUCCESS;
}

static NTSTATUS
SoftGpuPresentSurfacePitch(
    PSOFTGPU_KMD_DEVICE Owner,
    const DXGK_ALLOCATIONLIST *AllocationList,
    UINT AllocationIndex,
    const RECT *Rect,
    PULONG Pitch)
{
    (void)Owner;
    (void)AllocationList;
    (void)AllocationIndex;
    (void)Rect;
    *Pitch = 64;
    return STATUS_SUCCESS;
}
"""

cases = r"""
static DXGKARG_PRESENT
ValidFlip(const DXGK_ALLOCATIONLIST *Allocations)
{
    DXGKARG_PRESENT Present = {0};

    Present.Flags.Flip = TRUE;
    Present.FlipInterval = 1;
    Present.NumSrcAllocations = 1;
    Present.pAllocationList = (PDXGK_ALLOCATIONLIST)Allocations;
    return Present;
}

int main(void)
{
    DXGK_ALLOCATIONLIST Allocations[3] = {0};
    DXGKARG_PRESENT Present;
    SOFTGPU_CMD Command = {0};

    KmdDevice.Adapter = &Device;
    Allocations[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation =
        &ValidSource;

    Present = ValidFlip(Allocations);
    assert(SoftGpuDdiPresent(&Device, &Present) ==
           STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
    assert(Present.pDmaBuffer == NULL);

    Allocations[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation = NULL;
    Present = ValidFlip(Allocations);
    Present.pDmaBuffer = &Command;
    Present.DmaSize = sizeof(Command);
    assert(SoftGpuDdiPresent(&Device, &Present) == STATUS_INVALID_HANDLE);

    Allocations[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation =
        &ValidSource;
    Present = ValidFlip(Allocations);
    Present.Flags.Flip = FALSE;
    Present.Flags.Blt = TRUE;
    Present.NumDstAllocations = 0;
    assert(SoftGpuDdiPresent(&Device, &Present) ==
           STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);

    Present = ValidFlip(Allocations);
    Present.pDmaBuffer = &Command;
    Present.DmaSize = sizeof(Command);
    assert(SoftGpuDdiPresent(&Device, &Present) == STATUS_SUCCESS);
    assert(Present.pDmaBuffer ==
           (PVOID)((PUCHAR)&Command + sizeof(Command)));
    assert(Command.Op == SOFTGPU_CMD_OP_NOP);

    Device.Stopped = TRUE;
    Present = ValidFlip(Allocations);
    assert(SoftGpuDdiPresent(&Device, &Present) == STATUS_DELETE_PENDING);
    Device.Stopped = FALSE;
    assert(SoftGpuDdiPresent(&Device, NULL) == STATUS_INVALID_PARAMETER);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    c_file = Path(directory) / "mmio-present.c"
    executable = c_file.with_suffix("")
    c_file.write_text(fixture + policy.group() + "\n" + present.group() + cases)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(c_file), "-o", str(executable)],
        check=True,
    )
    subprocess.run([str(executable)], check=True)
