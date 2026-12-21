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

dma = (args.root / "drivers/directx/ps4softgpu/dma.c").read_text()
softgpu = (args.root / "drivers/directx/ps4softgpu/softgpu.c").read_text()

contiguous = re.search(
    r"^BOOLEAN\nSoftGpuResolveGpuVaContiguousRange\(.*?^\}$",
    dma,
    re.MULTILINE | re.DOTALL,
)
render = re.search(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiRenderGdi\(.*?^\}$",
    dma,
    re.MULTILINE | re.DOTALL,
)
render_km_surface = re.search(
    r"^static NTSTATUS\nSoftGpuRenderKmGdiSurface\(.*?^\}$",
    dma,
    re.MULTILINE | re.DOTALL,
)
render_km = re.search(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiRenderKm\(.*?^\}$",
    dma,
    re.MULTILINE | re.DOTALL,
)
render_gdi_rect = re.search(
    r"^static NTSTATUS\nSoftGpuResolveRenderGdiRect\(.*?^\}$",
    dma,
    re.MULTILINE | re.DOTALL,
)
if not contiguous or not render or not render_gdi_rect or not render_km_surface or not render_km:
    raise RuntimeError("Could not extract GDI GPUVA translation")

registration = re.search(
    r"#if \(PS4GPU_WDDM_TARGET_LEVEL >= 2000\).*?"
    r"InitData\.DxgkDdiRenderGdi\s*=\s*SoftGpuDdiRenderGdi;",
    softgpu,
    re.DOTALL,
)
if not registration or "SOFTGPU_PLATFORM_VIRTUAL_SUBMIT" not in registration.group():
    raise RuntimeError("RenderGdi must be registered only for virtual submit")

fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef uint32_t ULONG, UINT, *PULONG, *PUINT;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef int32_t LONG;
typedef int NTSTATUS, BOOLEAN;
typedef size_t SIZE_T, *PSIZE_T;
typedef uintptr_t ULONG_PTR;
typedef void VOID, *PVOID;
typedef unsigned char UCHAR, *PUCHAR;
typedef uint8_t KIRQL;

#define TRUE 1
#define FALSE 0
#define APIENTRY
#define _In_
#define _Inout_
#define _Out_
#define _Out_opt_
#define CONST const
#define PS4GPU_WDDM_TARGET_LEVEL 3200
#define SOFTGPU_PLATFORM_VIRTUAL_SUBMIT 1
#define PAGE_SIZE 4096ULL
#define SOFTGPU_GPUVA_LIMIT (1ULL << 30)
#define MAXULONGLONG UINT64_MAX
#define MAXULONG_PTR UINTPTR_MAX
#define MAXUINT UINT32_MAX
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_INVALID_HANDLE (-2)
#define STATUS_DELETE_PENDING (-3)
#define STATUS_NOT_SUPPORTED (-4)
#define STATUS_INTEGER_OVERFLOW (-5)
#define STATUS_INVALID_USER_BUFFER (-6)
#define STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER (-7)
#define STATUS_GRAPHICS_ALLOCATION_BUSY (-8)
#define NT_SUCCESS(status) ((status) >= 0)
#define SOFTGPU_CONTEXT_MAGIC 0x43544753UL
#define SOFTGPU_KMD_DEVICE_MAGIC 0x444b4753UL
#define SOFTGPU_DEVICE_MAGIC 0x44564753UL
#define SOFTGPU_CMD_MAGIC 0x434D4753UL
#define SOFTGPU_CMD_OP_BLT 2
#define SOFTGPU_CMD_OP_FILL 3
#define min(a, b) ((a) < (b) ? (a) : (b))
#define RtlZeroMemory(ptr, size) memset((ptr), 0, (size))

typedef struct { LONG left, top, right, bottom; } RECT;

typedef struct {
    ULONGLONG PhysicalAddress;
    ULONG EntryCount;
} SOFTGPU_GPUVA_ROOT;

typedef enum {
    SoftGpuGpuVaRead = 1,
    SoftGpuGpuVaWrite = 2
} SOFTGPU_GPUVA_ACCESS;

typedef struct {
    ULONG Magic;
    int FenceLock;
    BOOLEAN Stopped;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;

typedef struct {
    ULONG Magic;
    PSOFTGPU_DEVICE Adapter;
} SOFTGPU_KMD_DEVICE, *PSOFTGPU_KMD_DEVICE;

typedef struct {
    ULONG Magic;
    PSOFTGPU_KMD_DEVICE Device;
    SOFTGPU_GPUVA_ROOT Root;
} SOFTGPU_CONTEXT, *PSOFTGPU_CONTEXT;

typedef struct {
    ULONG Magic;
    PSOFTGPU_KMD_DEVICE Device;
    SIZE_T Size;
    ULONG Width;
    ULONG Height;
    ULONG Pitch;
} SOFTGPU_OPENALLOC, *PSOFTGPU_OPENALLOC;

typedef struct {
    PVOID hDeviceSpecificAllocation;
    UINT WriteOperation : 1;
    ULONGLONG VirtualAddress;
    union {
        ULONGLONG QuadPart;
    } PhysicalAddress;
} DXGK_ALLOCATIONLIST;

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

typedef enum {
    DXGK_GDIOP_BITBLT = 1,
    DXGK_GDIOP_COLORFILL = 2
} DXGK_RENDERKM_OPERATION;

typedef enum {
    DXGK_GDIROP_INVALID = 0,
    DXGK_GDIROP_SRCCOPY = 1
} DXGK_GDIROP_BITBLT;

typedef enum {
    DXGK_GDIROPCF_PATCOPY = 1
} DXGK_GDIROP_COLORFILL;

typedef struct {
    RECT SrcRect;
    RECT DstRect;
    UINT SrcAllocationIndex;
    UINT DstAllocationIndex;
    UINT NumSubRects;
    RECT *pSubRects;
    uint16_t Rop;
    uint16_t Rop3;
    UINT SrcPitch;
    UINT DstPitch;
} DXGK_GDIARG_BITBLT;

typedef struct {
    RECT DstRect;
    UINT DstAllocationIndex;
    UINT NumSubRects;
    RECT *pSubRects;
    UINT Color;
    uint16_t Rop;
    uint16_t Rop3;
} DXGK_GDIARG_COLORFILL;

typedef struct {
    DXGK_RENDERKM_OPERATION OpCode;
    UINT CommandSize;
    union {
        DXGK_GDIARG_BITBLT BitBlt;
        DXGK_GDIARG_COLORFILL ColorFill;
    } Command;
} DXGK_RENDERKM_COMMAND;

typedef struct {
    const void *const pCommand;
    const UINT CommandLength;
    void *pDmaBuffer;
    ULONGLONG DmaBufferGpuVirtualAddress;
    UINT DmaSize;
    void *pDmaBufferPrivateData;
    UINT DmaBufferPrivateDataSize;
    DXGK_ALLOCATIONLIST *pAllocationList;
    UINT AllocationListSize;
    UINT MultipassOffset;
} DXGKARG_RENDERGDI;

typedef struct {
    const void *pCommand;
    UINT CommandLength;
    void *pDmaBuffer;
    UINT DmaSize;
    DXGK_ALLOCATIONLIST *pAllocationList;
    UINT AllocationListSize;
    UINT MultipassOffset;
} DXGKARG_RENDER, *PDXGKARG_RENDER;

static ULONGLONG SourceGpuVa = 0x100000;
static ULONGLONG DestinationGpuVa = 0x200000;
static ULONGLONG DiscontinuousVa;

static BOOLEAN SoftGpuWalkGpuVaPage(
    PSOFTGPU_DEVICE Device, ULONGLONG RootPhysical, ULONG RootEntryCount,
    ULONGLONG Va, SOFTGPU_GPUVA_ACCESS Access,
    PULONGLONG PhysicalAddress, BOOLEAN *ZeroPage, PULONG FaultLevel)
{
    ULONGLONG Delta;
    (void)Device; (void)RootPhysical; (void)RootEntryCount;
    (void)Access; (void)FaultLevel;
    *ZeroPage = FALSE;
    if (Va >= SourceGpuVa && Va < SourceGpuVa + 0x4000)
    {
        Delta = Va - SourceGpuVa;
        *PhysicalAddress = 0x40000000 + Delta;
    }
    else if (Va >= DestinationGpuVa && Va < DestinationGpuVa + 0x4000)
    {
        Delta = Va - DestinationGpuVa;
        *PhysicalAddress = 0x50000000 + Delta;
    }
    else
        return FALSE;
    if (Va == DiscontinuousVa)
        *PhysicalAddress += PAGE_SIZE;
    return TRUE;
}
"""

fixture += contiguous.group()

fixture += r"""

static void KeAcquireSpinLock(int *Lock, KIRQL *OldIrql)
{
    (void)Lock;
    *OldIrql = 0;
}

static void KeReleaseSpinLock(int *Lock, KIRQL OldIrql)
{
    (void)Lock; (void)OldIrql;
}

static void SoftGpuGpuVaRootSnapshot(const SOFTGPU_GPUVA_ROOT *Root,
                                     SOFTGPU_GPUVA_ROOT *Snapshot)
{
    *Snapshot = *Root;
}

static NTSTATUS SoftGpuResolveDmaOwner(
    PVOID Handle, PSOFTGPU_KMD_DEVICE *KmdDevice, PSOFTGPU_DEVICE *Device)
{
    PSOFTGPU_CONTEXT Context = (PSOFTGPU_CONTEXT)Handle;
    if (!Context || Context->Magic != SOFTGPU_CONTEXT_MAGIC ||
        !Context->Device || Context->Device->Adapter == NULL)
        return STATUS_INVALID_HANDLE;
    *KmdDevice = Context->Device;
    *Device = Context->Device->Adapter;
    return STATUS_SUCCESS;
}

static NTSTATUS SoftGpuValidateSurfaceOpen(
    PSOFTGPU_KMD_DEVICE Device, PSOFTGPU_OPENALLOC Open)
{
    return Open && Open->Device == Device &&
           Open->Magic == 0x4f504753 ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
}

static NTSTATUS SoftGpu2dRectRange(
    SIZE_T BufferSize, ULONG Pitch, const RECT *Rect,
    PSIZE_T Offset, PSIZE_T RowBytes, PSIZE_T Span)
{
    SIZE_T LeftBytes, TopBytes;
    LONG Width, Height;
    if (!Rect || !Offset || !RowBytes || !Span ||
        Rect->left < 0 || Rect->top < 0 ||
        Rect->left >= Rect->right || Rect->top >= Rect->bottom)
        return STATUS_INVALID_PARAMETER;
    Width = Rect->right - Rect->left;
    Height = Rect->bottom - Rect->top;
    *RowBytes = (SIZE_T)Width * 4;
    LeftBytes = (SIZE_T)Rect->left * 4;
    if (Pitch < *RowBytes ||
        LeftBytes > Pitch - *RowBytes ||
        (SIZE_T)Rect->top > (SIZE_MAX - LeftBytes) / Pitch)
        return STATUS_INVALID_PARAMETER;
    TopBytes = (SIZE_T)Rect->top * Pitch;
    *Offset = TopBytes + LeftBytes;
    *Span = (SIZE_T)(Height - 1) * Pitch + *RowBytes;
    return *Offset <= BufferSize && *Span <= BufferSize - *Offset
        ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}
"""

fixture += render_km_surface.group()
fixture += render_km.group()
fixture += render_gdi_rect.group()
fixture += render.group()

fixture += r"""

typedef struct {
    DXGK_RENDERKM_COMMAND Command;
    RECT SubRects[2];
} GDI_BUFFER;

static void PrepareCommand(GDI_BUFFER *Buffer)
{
    memset(Buffer, 0, sizeof(*Buffer));
    Buffer->Command.OpCode = DXGK_GDIOP_BITBLT;
    Buffer->Command.CommandSize = sizeof(*Buffer);
    Buffer->Command.Command.BitBlt.SrcRect = (RECT){10, 10, 20, 20};
    Buffer->Command.Command.BitBlt.DstRect = (RECT){30, 20, 40, 30};
    Buffer->Command.Command.BitBlt.SrcAllocationIndex = 1;
    Buffer->Command.Command.BitBlt.DstAllocationIndex = 2;
    Buffer->Command.Command.BitBlt.NumSubRects = 2;
    Buffer->Command.Command.BitBlt.pSubRects = Buffer->SubRects;
    Buffer->Command.Command.BitBlt.Rop = DXGK_GDIROP_SRCCOPY;
    Buffer->Command.Command.BitBlt.SrcPitch = 256;
    Buffer->Command.Command.BitBlt.DstPitch = 256;
    Buffer->SubRects[0] = (RECT){30, 20, 35, 30};
    Buffer->SubRects[1] = (RECT){35, 25, 40, 30};
}

static void PrepareColorFill(GDI_BUFFER *Buffer)
{
    memset(Buffer, 0, sizeof(*Buffer));
    Buffer->Command.OpCode = DXGK_GDIOP_COLORFILL;
    Buffer->Command.CommandSize = sizeof(*Buffer);
    Buffer->Command.Command.ColorFill.DstRect =
        (RECT){30, 20, 40, 30};
    Buffer->Command.Command.ColorFill.DstAllocationIndex = 2;
    Buffer->Command.Command.ColorFill.NumSubRects = 2;
    Buffer->Command.Command.ColorFill.pSubRects = Buffer->SubRects;
    Buffer->Command.Command.ColorFill.Color = 0xa1b2c3d4;
    Buffer->Command.Command.ColorFill.Rop = DXGK_GDIROPCF_PATCOPY;
    Buffer->SubRects[0] = (RECT){30, 20, 35, 30};
    Buffer->SubRects[1] = (RECT){35, 25, 40, 30};
}

static void ResetArgs(
    DXGKARG_RENDERGDI *Args, void *Dma, UINT DmaSize)
{
    Args->pDmaBuffer = Dma;
    Args->DmaSize = DmaSize;
    Args->MultipassOffset = 0;
}

int main(void)
{
    SOFTGPU_DEVICE Device = {SOFTGPU_DEVICE_MAGIC, 0, FALSE};
    SOFTGPU_KMD_DEVICE KmdDevice = {SOFTGPU_KMD_DEVICE_MAGIC, &Device};
    SOFTGPU_CONTEXT Context = {
        SOFTGPU_CONTEXT_MAGIC, &KmdDevice, {0x80000000, 512}
    };
    SOFTGPU_OPENALLOC Source = {
        0x4f504753, &KmdDevice, 64 * 256, 64, 64, 256
    };
    SOFTGPU_OPENALLOC Destination = {
        0x4f504753, &KmdDevice, 64 * 256, 64, 64, 256
    };
    DXGK_ALLOCATIONLIST Allocations[3] = {
        {0},
        {
            .hDeviceSpecificAllocation = &Source,
            .VirtualAddress = SourceGpuVa,
        },
        {
            .hDeviceSpecificAllocation = &Destination,
            .WriteOperation = 1,
            .VirtualAddress = DestinationGpuVa,
        },
    };
    GDI_BUFFER Buffer;
    SOFTGPU_CMD FirstPass, SecondPass;
    NTSTATUS Status;

    PrepareCommand(&Buffer);
    DXGKARG_RENDERGDI Args = {
        &Buffer, sizeof(Buffer), &FirstPass, 0x300000, sizeof(FirstPass),
        NULL, 0, Allocations, 3, 0
    };
    Status = SoftGpuDdiRenderGdi(&Context, &Args);
    assert(Status == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
    assert(Args.MultipassOffset == 1);
    assert(Args.pDmaBuffer == (unsigned char *)&FirstPass + sizeof(FirstPass));
    assert(FirstPass.Op == SOFTGPU_CMD_OP_BLT);
    assert(FirstPass.SrcAddress == 0x40000a28);
    assert(FirstPass.DstAddress == 0x50001478);
    assert(FirstPass.SrcRect.left == 0 && FirstPass.SrcRect.top == 0);
    assert(FirstPass.SrcRect.right == 5 && FirstPass.SrcRect.bottom == 10);
    assert(FirstPass.DstRect.left == 0 && FirstPass.DstRect.top == 0);
    assert(FirstPass.DstRect.right == 5 && FirstPass.DstRect.bottom == 10);

    Args.pDmaBuffer = &SecondPass;
    Args.DmaSize = sizeof(SecondPass);
    Status = SoftGpuDdiRenderGdi(&Context, &Args);
    assert(Status == STATUS_SUCCESS);
    assert(Args.MultipassOffset == 0);
    assert(SecondPass.SrcAddress == 0x40000f3c);
    assert(SecondPass.DstAddress == 0x5000198c);
    assert(SecondPass.SrcRect.left == 0 && SecondPass.SrcRect.top == 0);
    assert(SecondPass.SrcRect.right == 5 && SecondPass.SrcRect.bottom == 5);
    assert(SecondPass.DstRect.left == 0 && SecondPass.DstRect.top == 0);
    assert(SecondPass.DstRect.right == 5 && SecondPass.DstRect.bottom == 5);

    ResetArgs(&Args, &FirstPass, sizeof(FirstPass));
    Buffer.Command.Command.BitBlt.Rop = DXGK_GDIROP_INVALID;
    assert(SoftGpuDdiRenderGdi(&Context, &Args) == STATUS_INVALID_PARAMETER);

    PrepareCommand(&Buffer);
    ResetArgs(&Args, &FirstPass, sizeof(FirstPass));
    Allocations[2].WriteOperation = 0;
    assert(SoftGpuDdiRenderGdi(&Context, &Args) == STATUS_INVALID_PARAMETER);
    Allocations[2].WriteOperation = 1;

    ResetArgs(&Args, &FirstPass, sizeof(FirstPass));
    DiscontinuousVa = SourceGpuVa + 3 * PAGE_SIZE;
    assert(SoftGpuDdiRenderGdi(&Context, &Args) ==
           STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);

    ResetArgs(&Args, &FirstPass, sizeof(FirstPass));
    DiscontinuousVa = SourceGpuVa + PAGE_SIZE;
    assert(SoftGpuDdiRenderGdi(&Context, &Args) ==
           STATUS_GRAPHICS_ALLOCATION_BUSY);

    DiscontinuousVa = 0;
    PrepareColorFill(&Buffer);
    ResetArgs(&Args, &FirstPass, sizeof(FirstPass));
    Status = SoftGpuDdiRenderGdi(&Context, &Args);
    assert(Status == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
    assert(Args.MultipassOffset == 1);
    assert(FirstPass.Op == SOFTGPU_CMD_OP_FILL);
    assert(FirstPass.Color == 0xa1b2c3d4);
    assert(FirstPass.DstAddress == 0x50001478);
    assert(FirstPass.DstRect.left == 0 &&
           FirstPass.DstRect.top == 0);
    assert(FirstPass.DstRect.right == 5 &&
           FirstPass.DstRect.bottom == 10);

    Args.pDmaBuffer = &SecondPass;
    Args.DmaSize = sizeof(SecondPass);
    Status = SoftGpuDdiRenderGdi(&Context, &Args);
    assert(Status == STATUS_SUCCESS);
    assert(Args.MultipassOffset == 0);
    assert(SecondPass.Op == SOFTGPU_CMD_OP_FILL);
    assert(SecondPass.DstAddress == 0x5000198c);
    assert(SecondPass.DstRect.left == 0 &&
           SecondPass.DstRect.top == 0);
    assert(SecondPass.DstRect.right == 5 &&
           SecondPass.DstRect.bottom == 5);

    Buffer.Command.Command.ColorFill.Rop = DXGK_GDIROP_INVALID;
    ResetArgs(&Args, &FirstPass, sizeof(FirstPass));
    assert(SoftGpuDdiRenderGdi(&Context, &Args) ==
           STATUS_INVALID_PARAMETER);

    PrepareColorFill(&Buffer);
    Allocations[2].WriteOperation = 0;
    ResetArgs(&Args, &FirstPass, sizeof(FirstPass));
    assert(SoftGpuDdiRenderGdi(&Context, &Args) ==
           STATUS_INVALID_PARAMETER);

    PrepareCommand(&Buffer);
    Allocations[1].PhysicalAddress.QuadPart = 0x40000000;
    Allocations[2].PhysicalAddress.QuadPart = 0x50000000;
    Allocations[2].WriteOperation = 1;
    DXGKARG_RENDER KmArgs = {
        .pCommand = &Buffer,
        .CommandLength = sizeof(Buffer),
        .pDmaBuffer = &FirstPass,
        .DmaSize = sizeof(FirstPass),
        .pAllocationList = Allocations,
        .AllocationListSize = 3,
        .MultipassOffset = 0,
    };
    Status = SoftGpuDdiRenderKm(&Context, &KmArgs);
    assert(Status == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
    assert(KmArgs.MultipassOffset == 1);
    assert(FirstPass.Op == SOFTGPU_CMD_OP_BLT);
    assert(FirstPass.SrcRect.left == 10 &&
           FirstPass.SrcRect.top == 10);

    KmArgs.pDmaBuffer = &SecondPass;
    KmArgs.DmaSize = sizeof(SecondPass);
    assert(SoftGpuDdiRenderKm(&Context, &KmArgs) == STATUS_SUCCESS);
    assert(SecondPass.SrcRect.left == 15 &&
           SecondPass.SrcRect.top == 15);

    PrepareCommand(&Buffer);
    Buffer.Command.Command.BitBlt.SrcRect.right = 19;
    KmArgs.pDmaBuffer = &FirstPass;
    KmArgs.DmaSize = sizeof(FirstPass);
    KmArgs.MultipassOffset = 0;
    assert(SoftGpuDdiRenderKm(&Context, &KmArgs) ==
           STATUS_INVALID_PARAMETER);

    PrepareCommand(&Buffer);
    Buffer.Command.Command.BitBlt.SrcRect.left = -1;
    assert(SoftGpuDdiRenderKm(&Context, &KmArgs) ==
           STATUS_INVALID_PARAMETER);

    PrepareCommand(&Buffer);
    Allocations[2].WriteOperation = 0;
    assert(SoftGpuDdiRenderKm(&Context, &KmArgs) ==
           STATUS_INVALID_PARAMETER);

    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "gdi-render.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run(
        [
            args.cc,
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            str(path),
            "-o",
            str(binary),
        ],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
