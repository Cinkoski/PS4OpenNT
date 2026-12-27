#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Verify TDR clears SoftGpu submit state to the aborted fence
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/directx/ps4softgpu/dma.c").read_text()
reset = re.search(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiResetEngine\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
if not reset:
    raise RuntimeError("Could not extract SoftGpuDdiResetEngine")
preempt = re.search(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiPreemptCommand\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
if not preempt:
    raise RuntimeError("Could not extract SoftGpuDdiPreemptCommand")

gfx_source = (args.root / "drivers/directx/ps4gpu/ps4_gfx3d.c").read_text()
copy_branch = re.search(
    r"case PS4_3D_OP_BLT_VOLUME_SLICE:\n"
    r"\s*case PS4_3D_OP_BLT_CONVERT:\n"
    r"\s*case PS4_3D_OP_COPY_2D:\n"
    r"\s*\{(.*?)Ps4Gfx7EmitRectDma",
    gfx_source,
    re.DOTALL,
)
if not copy_branch:
    raise RuntimeError("Could not extract the 2D copy routing branch")
if ("!PS4_WDDM_3D_CMD_COPY_2D_RAW_DMA" in copy_branch.group(1) and
        "return STATUS_BUFFER_TOO_SMALL" in copy_branch.group(1)):
    raise RuntimeError("Legacy raw 2D copy must fall back instead of faulting")
if "PS4_WDDM_3D_CMD_COPY_2D_RAW_DMA(Cmd)" not in copy_branch.group(1):
    raise RuntimeError("Qualified raw 2D copy must retain the RectDma path")

fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef int NTSTATUS;
typedef int32_t LONG;
typedef uint32_t ULONG, BOOLEAN, KIRQL;
typedef void *PVOID;
typedef struct { int unused; } DXGK_INTERFACE;
typedef struct { ULONG LastAbortedFenceId; } DXGKARG_RESETENGINE;
typedef struct { ULONG NodeOrdinal, EngineOrdinal, PreemptionFenceId; } DXGKARG_PREEMPTCOMMAND;
typedef struct
{
    int InterruptType;
    struct
    {
        ULONG PreemptionFenceId, LastCompletedFenceId, NodeOrdinal, EngineOrdinal;
    } DmaPreempted;
} DXGKARGCB_NOTIFY_INTERRUPT_DATA;
#define DXGK_INTERRUPT_DMA_PREEMPTED 7
#define DISPATCH_LEVEL 2
#define CONST const
#define RtlZeroMemory(data, size) memset((data), 0, (size))
#define APIENTRY
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_DEVICE_NOT_READY (-1)
#define STATUS_INVALID_PARAMETER (-2)
#define STATUS_NOT_SUPPORTED (-3)
#define SOFTGPU_NODE_3D 0
#define SOFTGPU_SUBMIT_RING_SIZE 4
#define SOFTGPU_DEVICE_MAGIC 0x534F4654UL
#define SOFTGPU_ENGINE_COUNT 2
#define SOFTGPU_PLATFORM_PREEMPT_COMMAND 1
#define NT_SUCCESS(status) ((status) >= 0)
#define _In_
#define _Inout_

typedef struct SOFTGPU_ENGINE
{
    BOOLEAN DpcInitialized, EngineActive;
    ULONG DpcObject, SubmitRingHead, SubmitRingTail;
    ULONG CompletedFence, NotifiedFence, CurrentFence;
    struct { ULONG Fence; } SubmitRing[SOFTGPU_SUBMIT_RING_SIZE];
} SOFTGPU_ENGINE, *PSOFTGPU_ENGINE;

typedef struct SOFTGPU_DEVICE
{
    ULONG Magic, FenceLock;
    BOOLEAN Stopped, Resetting;
    SOFTGPU_ENGINE Engines[SOFTGPU_ENGINE_COUNT];
    struct
    {
        void (*DxgkCbQueueDpc)(void *);
        void (*DxgkCbNotifyInterrupt)(void *, DXGKARGCB_NOTIFY_INTERRUPT_DATA *);
        void *DeviceHandle;
    } DxgkInterface;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;

static NTSTATUS PlatformStatus;
static int DpcRemoved, DpcFlushed, DpcQueued, Notified;
static KIRQL CurrentIrql;

static void KeAcquireSpinLock(ULONG *lock, KIRQL *irql)
{
    assert(*lock == 0);
    *lock = 1;
    *irql = 0;
}

static void KeReleaseSpinLock(ULONG *lock, KIRQL irql)
{
    assert(irql == 0 && *lock == 1);
    *lock = 0;
}

static void KeRemoveQueueDpc(ULONG *dpc)
{
    assert(*dpc);
    ++DpcRemoved;
}

static void KeFlushQueuedDpcs(void)
{
    DpcFlushed = 1;
}

static NTSTATUS SoftGpuPlatformResetEngine(
    PSOFTGPU_DEVICE device,
    DXGKARG_RESETENGINE *reset)
{
    assert(device->Resetting);
    assert(DpcRemoved == SOFTGPU_ENGINE_COUNT);
    assert(DpcFlushed);
    reset->LastAbortedFenceId = 63;
    return PlatformStatus;
}

static NTSTATUS SoftGpuPlatformPreemptCommand(
    PSOFTGPU_DEVICE device,
    const DXGKARG_PREEMPTCOMMAND *preempt)
{
    assert(device->Resetting && DpcFlushed && preempt->PreemptionFenceId == 9);
    return PlatformStatus;
}

static void KeRaiseIrql(KIRQL irql, KIRQL *old)
{
    *old = CurrentIrql;
    CurrentIrql = irql;
}

static void KeLowerIrql(KIRQL irql)
{
    CurrentIrql = irql;
}

static void QueueDpc(void *unused)
{
    (void)unused;
    ++DpcQueued;
}

/* dxgkrnl may replay packets at once, so the ring must be ready by now. */
static void NotifyInterrupt(void *handle, DXGKARGCB_NOTIFY_INTERRUPT_DATA *data)
{
    PSOFTGPU_DEVICE device = handle;

    assert(CurrentIrql == DISPATCH_LEVEL && device->FenceLock == 0 && !device->Resetting);
    assert(device->Engines[0].SubmitRingHead == device->Engines[0].SubmitRingTail);
    assert(DpcQueued == 0);
    assert(data->InterruptType == DXGK_INTERRUPT_DMA_PREEMPTED);
    assert(data->DmaPreempted.PreemptionFenceId == 9);
    assert(data->DmaPreempted.LastCompletedFenceId == 40);
    assert(data->DmaPreempted.NodeOrdinal == 0 && data->DmaPreempted.EngineOrdinal == 0);
    ++Notified;
}
"""
fixture += reset.group() + "\n\n" + preempt.group()
fixture += r"""

static void Initialize(PSOFTGPU_DEVICE device)
{
    *device = (SOFTGPU_DEVICE) {
        .Magic = SOFTGPU_DEVICE_MAGIC,
        .DxgkInterface.DxgkCbQueueDpc = QueueDpc,
        .DxgkInterface.DxgkCbNotifyInterrupt = NotifyInterrupt,
        .DxgkInterface.DeviceHandle = device,
    };
    for (ULONG index = 0; index < SOFTGPU_ENGINE_COUNT; ++index)
    {
        PSOFTGPU_ENGINE engine = &device->Engines[index];
        engine->DpcInitialized = TRUE;
        engine->DpcObject = index + 1;
        engine->SubmitRingHead = 5;
        engine->SubmitRingTail = 7;
        engine->CompletedFence = 40;
        engine->NotifiedFence = 39;
        engine->CurrentFence = 63;
        engine->EngineActive = TRUE;
        engine->SubmitRing[5 % SOFTGPU_SUBMIT_RING_SIZE].Fence = 62;
        engine->SubmitRing[6 % SOFTGPU_SUBMIT_RING_SIZE].Fence = 63;
    }
    PlatformStatus = STATUS_SUCCESS;
    DpcRemoved = DpcFlushed = DpcQueued = Notified = 0;
}

int main(void)
{
    SOFTGPU_DEVICE device;
    DXGKARG_RESETENGINE reset = {0};
    DXGKARG_PREEMPTCOMMAND preempt = { .PreemptionFenceId = 9 };

    Initialize(&device);
    assert(SoftGpuDdiResetEngine(&device, &reset) == STATUS_SUCCESS);
    assert(reset.LastAbortedFenceId == 63);
    assert(!device.Resetting && DpcQueued == 1 && DpcRemoved == SOFTGPU_ENGINE_COUNT);
    for (ULONG index = 0; index < SOFTGPU_ENGINE_COUNT; ++index)
    {
        PSOFTGPU_ENGINE engine = &device.Engines[index];
        assert(engine->SubmitRingHead == engine->SubmitRingTail);
        assert(engine->CompletedFence == 63 && engine->NotifiedFence == 63);
        assert(engine->CurrentFence == 63 && !engine->EngineActive);
    }

    Initialize(&device);
    PlatformStatus = STATUS_DEVICE_NOT_READY;
    assert(SoftGpuDdiResetEngine(&device, &reset) == STATUS_DEVICE_NOT_READY);
    assert(device.Resetting && DpcQueued == 0);
    assert(device.Engines[0].SubmitRingHead == 5);

    /* Software queue: only the packet at the head is aborted. */
    Initialize(&device);
    PlatformStatus = STATUS_NOT_SUPPORTED;
    assert(SoftGpuDdiResetEngine(&device, &reset) == STATUS_SUCCESS);
    assert(reset.LastAbortedFenceId == 62 && !device.Resetting && DpcQueued == 1);
    assert(device.Engines[0].CompletedFence == 62 && device.Engines[0].NotifiedFence == 62);
    assert(device.Engines[0].SubmitRingHead == 7);

    /* An empty software ring aborts nothing. */
    Initialize(&device);
    PlatformStatus = STATUS_NOT_SUPPORTED;
    device.Engines[0].SubmitRingHead = 7;
    assert(SoftGpuDdiResetEngine(&device, &reset) == STATUS_SUCCESS);
    assert(reset.LastAbortedFenceId == 40);

    /* Software queue: preemption is reported here, after the ring is empty. */
    Initialize(&device);
    PlatformStatus = STATUS_NOT_SUPPORTED;
    assert(SoftGpuDdiPreemptCommand(&device, &preempt) == STATUS_SUCCESS);
    assert(Notified == 1 && DpcQueued == 1 && CurrentIrql == 0);
    assert(device.Engines[0].CompletedFence == 40 && device.Engines[0].NotifiedFence == 40);
    assert(device.Engines[0].CurrentFence == 40 && !device.Engines[0].EngineActive);

    /* Hardware queue: the platform has already reported it. */
    Initialize(&device);
    assert(SoftGpuDdiPreemptCommand(&device, &preempt) == STATUS_SUCCESS);
    assert(Notified == 0 && DpcQueued == 1);
    assert(device.Engines[0].NotifiedFence == 39);

    Initialize(&device);
    PlatformStatus = STATUS_DEVICE_NOT_READY;
    assert(SoftGpuDdiPreemptCommand(&device, &preempt) == STATUS_DEVICE_NOT_READY);
    assert(device.Resetting && Notified == 0);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    source_path = Path(directory) / "tdr-softgpu-ring-reset.c"
    executable = source_path.with_suffix("")
    source_path.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(source_path), "-o", str(executable)],
        check=True,
    )
    subprocess.run([str(executable)], check=True)
