#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual WDDM initialization failure and ownership paths."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
source = (args.root / "drivers/directx/ps4gpu/ps4_wddm_dma.c").read_text()
function = re.search(r"^NTSTATUS\nPs4WddmDmaInit\(.*?^\}", source, re.M | re.S).group()

fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef int NTSTATUS, BOOLEAN;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef size_t SIZE_T;
#define _In_
#define _In_opt_
#define _Inout_
#define _Out_
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define STATUS_INSUFFICIENT_RESOURCES (-3)
#define STATUS_IO_TIMEOUT (-4)
#define NT_SUCCESS(s) ((s) >= 0)
#define NonPagedPool 0
#define PS4_WDDM_POOL_TAG 0
#define PS4_WDDM_PENDING_RING_SIZE 4
#define PS4_WDDM_BOUNCE_VRAM_SIZE 8192
#define PS4_WDDM_BOUNCE_FALLBACK 4096
#define PS4_WDDM_GFX_IB_SLOTS 4
#define PS4_WDDM_GFX_IB_FALLBACK 2
#define PS4_WDDM_GFX_IB_SLOT_SIZE 4096
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define Ps4GpuLog(...) ((void)0)
#define KeInitializeSpinLock(p) (*(p) = 0)
#define KeInitializeMutex(p, n) ((void)(n), *(p) = 0)
#define KeInitializeTimer(p) (*(p) = 0)
#define KeInitializeDpc(p, callback, context) ((void)(p), (void)(callback), (void)(context))
#define InterlockedExchange(p, v) (*(p) = (v))
typedef struct { ULONGLONG Size, GpuMcAddr; void *CpuVa; } PS4_GPU_ALLOC;
typedef struct { int unused; } PS4_WDDM_PENDING_SLOT, *PPS4_WDDM_PENDING_SLOT;
typedef struct { BOOLEAN Initialized, GartMdlInvalidationFailed; } PS4_GMC7_STATE, *PPS4_GMC7_STATE;
typedef struct { BOOLEAN Initialized; struct { BOOLEAN Ready; } Engine[1]; } PS4_SDMA_STATE, *PPS4_SDMA_STATE;
typedef struct { BOOLEAN Initialized; struct { BOOLEAN Ready; } GfxRing; } PS4_GFX7_STATE, *PPS4_GFX7_STATE;
typedef struct { BOOLEAN Initialized; } PS4_GFX3D_STATE, *PPS4_GFX3D_STATE;
typedef void *PPS4_IH_STATE;
typedef struct {
    struct { ULONGLONG QuadPart; } FrameBufferPhys;
    SIZE_T FrameBufferSize;
    void *FrameBuffer;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef struct {
    PSOFTGPU_DEVICE Device;
    PPS4_GMC7_STATE Gmc;
    PPS4_SDMA_STATE Sdma;
    PPS4_GFX7_STATE Gfx;
    PPS4_GFX3D_STATE Gfx3d;
    PPS4_IH_STATE Ih;
    int Lock, VidMmTransferLock, WatchdogTimer, WatchdogDpc, RetireDpc;
    BOOLEAN TimerInitialized, Initialized, Enabled, SlabMapUncertain, BounceAllocated, Gfx3dReady, ClockRaised;
    PPS4_WDDM_PENDING_SLOT PendingRing;
    PS4_GPU_ALLOC SlabGart, BounceVram, GfxIbPool;
    ULONGLONG SlabPhysBase, GfxIbSlotFence[PS4_WDDM_GFX_IB_SLOTS];
    SIZE_T SlabSize;
    void *SlabCpuVa;
    ULONG GfxIbSlotCount, GfxIbNextSlot;
    int PreemptionProbeArmed;
} PS4_WDDM_DMA_STATE, *PPS4_WDDM_DMA_STATE;
static int MapMode, PoolMode, PoolCalls, RingFrees;
static void Ps4WddmRaiseClock(PPS4_WDDM_DMA_STATE wddm, BOOLEAN raise) { wddm->ClockRaised = raise; }
static void Ps4WddmWatchdogDpcRoutine(void) {}
static void Ps4WddmRetireDpcRoutine(void) {}
static void *ExAllocatePoolWithTag(int pool, SIZE_T size, int tag)
{
    (void)pool; (void)tag;
    return malloc(size);
}
static void ExFreePoolWithTag(void *pointer, int tag)
{
    (void)tag;
    ++RingFrees;
    free(pointer);
}
static NTSTATUS Ps4Gmc7GartMapExternalContiguous(
    PPS4_GMC7_STATE gmc, ULONGLONG phys, SIZE_T size, PS4_GPU_ALLOC *alloc, BOOLEAN *retain)
{
    assert(phys && size);
    *retain = FALSE;
    if (MapMode == 1)
        return STATUS_INVALID_PARAMETER;
    if (MapMode == 2)
    {
        *retain = TRUE;
        gmc->GartMdlInvalidationFailed = TRUE;
        return STATUS_IO_TIMEOUT;
    }
    alloc->GpuMcAddr = 0xf40000000ULL;
    alloc->Size = size;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4Gmc7VramAlloc(
    PPS4_GMC7_STATE gmc, ULONGLONG size, ULONGLONG align, BOOLEAN map, PS4_GPU_ALLOC *alloc)
{
    (void)gmc; (void)align; (void)map;
    alloc->Size = size;
    alloc->GpuMcAddr = 0xf30000000ULL;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4Gmc7GttAlloc(PPS4_GMC7_STATE gmc, SIZE_T size, BOOLEAN zero, PS4_GPU_ALLOC *alloc)
{
    assert(zero);
    ++PoolCalls;
    if (PoolMode == 1 && PoolCalls == 1)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (PoolMode == 2)
    {
        gmc->GartMdlInvalidationFailed = TRUE;
        return STATUS_IO_TIMEOUT;
    }
    alloc->Size = size;
    alloc->GpuMcAddr = 0xf41000000ULL;
    alloc->CpuVa = alloc;
    return STATUS_SUCCESS;
}
""" + function + r"""
int main(void)
{
    char backing;
    SOFTGPU_DEVICE device = {{0x12000}, 4096, &backing};
    PS4_GMC7_STATE gmc;
    PS4_SDMA_STATE sdma = {TRUE, {{TRUE}}};
    PS4_GFX7_STATE gfx = {TRUE, {TRUE}};
    PS4_GFX3D_STATE gfx3d = {TRUE};
    PS4_WDDM_DMA_STATE wddm;

    for (int trial = 0; trial < 5; ++trial)
    {
        gmc = (PS4_GMC7_STATE){TRUE, FALSE};
        MapMode = trial == 1 ? 1 : trial == 2 ? 2 : 0;
        PoolMode = trial == 3 ? 1 : trial == 4 ? 2 : 0;
        PoolCalls = RingFrees = 0;
        NTSTATUS status = Ps4WddmDmaInit(&wddm, &device, &gmc, &sdma, &gfx, &gfx3d, NULL);
        if (trial == 0 || trial == 3)
        {
            assert(status == STATUS_SUCCESS && wddm.Initialized && wddm.Enabled && wddm.ClockRaised &&
                   wddm.Gfx3dReady && !wddm.SlabMapUncertain);
            assert(wddm.GfxIbSlotCount == (trial == 3 ? PS4_WDDM_GFX_IB_FALLBACK : PS4_WDDM_GFX_IB_SLOTS));
            assert(PoolCalls == (trial == 3 ? 2 : 1));
            free(wddm.PendingRing);
        }
        else if (trial == 1 || trial == 2)
        {
            assert(status == (trial == 1 ? STATUS_INVALID_PARAMETER : STATUS_IO_TIMEOUT));
            assert(!wddm.Initialized && !wddm.Enabled && !wddm.ClockRaised && !wddm.PendingRing && RingFrees == 1);
            assert(wddm.SlabMapUncertain == (trial == 2) &&
                   gmc.GartMdlInvalidationFailed == (trial == 2) && PoolCalls == 0);
        }
        else
        {
            assert(status == STATUS_DEVICE_NOT_READY && !wddm.Initialized && !wddm.Enabled);
            assert(gmc.GartMdlInvalidationFailed && !wddm.SlabMapUncertain &&
                   wddm.SlabGart.Size && wddm.PendingRing && PoolCalls == 1);
            free(wddm.PendingRing);
        }
    }
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    c_file = Path(directory) / "wddm-init.c"
    executable = Path(directory) / "wddm-init"
    c_file.write_text(fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(c_file), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
