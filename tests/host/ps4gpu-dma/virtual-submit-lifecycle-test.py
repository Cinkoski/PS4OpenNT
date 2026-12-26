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

ps4 = (args.root / "drivers/directx/ps4gpu/ps4_wddm_dma.c").read_text()
softgpu = (args.root / "drivers/directx/ps4softgpu/wddm2.c").read_text()
softgpu_dma = (args.root / "drivers/directx/ps4softgpu/dma.c").read_text()
state_core = (args.root / "drivers/directx/ps4gpu/ps4_wddm_state_core.h").read_text()

def extract(pattern, source, name):
    match = re.search(pattern, source, re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"could not extract {name}")
    return match.group()

release = extract(
    r"^static VOID\nPs4WddmReleaseVirtualDmaCopyLocked\(.*?^\}",
    ps4, "virtual copy release")
submit = extract(
    r"^NTSTATUS\nPs4WddmDmaSubmitCommandVirtual\(.*?^\}",
    ps4, "PS4 virtual submit")
enqueue = extract(
    r"^static BOOLEAN\nPs4WddmEnqueueToSoftGpuLocked\(.*?^\}",
    ps4, "SoftGpu handoff")
cancel = extract(
    r"^NTSTATUS\nPs4WddmDmaCancelCommand\(.*?^\}",
    ps4, "PS4 cancel command")
ddi = extract(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiSubmitCommandVirtual\(.*?^\}",
    softgpu, "SoftGpu virtual submit DDI")
softgpu_cancel = extract(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiCancelCommand\(.*?^\}",
    softgpu_dma, "SoftGpu cancel DDI")
claim_take = "\n".join(
    extract(pattern, state_core, name)
    for pattern, name in (
        (r"^static __inline VOID\nPs4WddmClaimVirtualDmaCopy\(.*?^\}", "copy claim"),
        (r"^static __inline PVOID\nPs4WddmTakeVirtualDmaCopy\(.*?^\}", "copy take"),
    )
)

dma_fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef void VOID;
typedef void *PVOID;
typedef unsigned char *PUCHAR;
typedef void *HANDLE;
typedef size_t SIZE_T, *PSIZE_T;
typedef uint8_t BOOLEAN;
typedef uint8_t UCHAR;
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef int NTSTATUS, KIRQL;
typedef int LONG;
typedef LONG *PLONG;
typedef struct { int64_t QuadPart; } PHYSICAL_ADDRESS;
typedef PHYSICAL_ADDRESS PHYSICAL_ADDRESS_A;
#define TRUE 1
#define FALSE 0
#ifndef NULL
#define NULL ((void *)0)
#endif
#define PS4_WDDM_PENDING_RING_SIZE 8
#define SOFTGPU_NODE_3D 0
#define MmCached 0
#define Ps4GpuLogError 1
#define Ps4GpuLogProbe 2
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define STATUS_INVALID_PARAMETER (-2)
#define STATUS_INVALID_ADDRESS (-3)
#define STATUS_INSUFFICIENT_RESOURCES (-4)
#define STATUS_DEVICE_BUSY (-5)
#define STATUS_NOT_FOUND (-6)
#define STATUS_INVALID_HANDLE (-7)
#define SOFTGPU_CONTEXT_MAGIC 0x43504753UL
#define SOFTGPU_PROCESS_MAGIC 0x50504753UL
#define SOFTGPU_PLATFORM_CANCEL_COMMAND 1
#define NT_SUCCESS(s) ((s) >= 0)
#define MAXLONGLONG INT64_MAX
#define _In_
#define _In_opt_
#define _Inout_
#define _Out_
#define __inline inline
#define InterlockedIncrement64(p) (++*(p))
#define RtlZeroMemory(p, n) memset((p), 0, (n))

typedef enum _PS4_WDDM_SLOT_STATE {
    Ps4WddmSlotFree, Ps4WddmSlotHwInFlight,
    Ps4WddmSlotQueuedHw, Ps4WddmSlotQueuedSoftGpu
} PS4_WDDM_SLOT_STATE;
typedef struct _SOFTGPU_GPUVA_ROOT {
    ULONGLONG PhysicalAddress;
    ULONG EntryCount;
} SOFTGPU_GPUVA_ROOT;
static inline void SoftGpuGpuVaRootSnapshot(
    const SOFTGPU_GPUVA_ROOT *source, SOFTGPU_GPUVA_ROOT *target)
{ *target = *source; }
typedef struct _PS4_WDDM_PENDING_SLOT {
    PS4_WDDM_SLOT_STATE State;
    ULONG WddmFenceId, StartOffset, NextOffset, EndOffset;
    PHYSICAL_ADDRESS DmaPhys;
    ULONGLONG DmaGpuVa;
    BOOLEAN VirtualAddressing, NullRendering;
    PVOID VirtualDmaCopy;
    SIZE_T VirtualDmaCopySize;
    HANDLE DxgkProcessHandle;
    SOFTGPU_GPUVA_ROOT Root;
} PS4_WDDM_PENDING_SLOT, *PPS4_WDDM_PENDING_SLOT;
typedef struct _PS4_WDDM_DMA_STATE {
    ULONG PendingHead, PendingTail;
    PPS4_WDDM_PENDING_SLOT PendingRing;
    int Lock;
    int64_t VirtualSubmits;
} PS4_WDDM_DMA_STATE, *PPS4_WDDM_DMA_STATE;
typedef struct _SOFTGPU_DEVICE { int FenceLock; } SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef struct _SOFTGPU_PROCESS {
    ULONG Magic;
    HANDLE hDxgkProcess;
} SOFTGPU_PROCESS, *PSOFTGPU_PROCESS;
typedef struct _SOFTGPU_CONTEXT {
    ULONG Magic;
    PSOFTGPU_DEVICE Device;
    PSOFTGPU_PROCESS Process;
} SOFTGPU_CONTEXT, *PSOFTGPU_CONTEXT;
typedef struct _DXGK_SUBMIT_FLAGS { unsigned NullRendering : 1; } DXGK_SUBMIT_FLAGS;
typedef struct _DXGKARG_SUBMITCOMMANDVIRTUAL {
    ULONGLONG DmaBufferVirtualAddress;
    ULONG DmaBufferSize, DmaBufferPrivateDataSize;
    ULONG SubmissionFenceId, VidPnSourceId, FlipInterval, NodeOrdinal, EngineOrdinal;
    PVOID pDmaBufferPrivateData;
    DXGK_SUBMIT_FLAGS Flags;
} DXGKARG_SUBMITCOMMANDVIRTUAL;
typedef struct _DXGKARG_SUBMITCOMMAND {
    PSOFTGPU_CONTEXT hContext;
    PHYSICAL_ADDRESS DmaBufferPhysicalAddress;
    ULONG DmaBufferSize, DmaBufferSubmissionStartOffset, DmaBufferSubmissionEndOffset;
    PVOID pDmaBufferPrivateData;
    ULONG DmaBufferPrivateDataSize, DmaBufferPrivateDataSubmissionStartOffset;
    ULONG DmaBufferPrivateDataSubmissionEndOffset, SubmissionFenceId, VidPnSourceId;
    ULONG FlipInterval, NodeOrdinal, EngineOrdinal;
    ULONGLONG DmaBufferVirtualAddress;
    DXGK_SUBMIT_FLAGS Flags;
} DXGKARG_SUBMITCOMMAND;
typedef struct _DXGKARG_CANCELCOMMAND {
    PSOFTGPU_CONTEXT hContext;
    PVOID pDmaBuffer;
    ULONG DmaBufferSubmissionStartOffset, DmaBufferSubmissionEndOffset;
    ULONGLONG DmaBufferVirtualAddress;
} DXGKARG_CANCELCOMMAND;

static unsigned lock_depth, allocations, frees, read_calls, submit_calls;
static unsigned retire_kicks;
static NTSTATUS read_status, submit_status;
static PPS4_WDDM_DMA_STATE active;
static PS4_WDDM_PENDING_SLOT ring[PS4_WDDM_PENDING_RING_SIZE];
static PVOID allocated;

static void KeAcquireSpinLock(int *lock, KIRQL *old)
{
    assert((lock_depth == 0 &&
            (lock == &((PSOFTGPU_DEVICE)lock)->FenceLock ||
             lock == &active->Lock)) ||
           (lock_depth == 1 && lock == &active->Lock));
    *old = lock_depth++;
}
static void KeReleaseSpinLock(int *lock, KIRQL old)
{
    (void)lock;
    assert((int)lock_depth == old + 1);
    lock_depth = old;
}
static void Ps4WddmDmaKickRetire(PPS4_WDDM_DMA_STATE wddm)
{
    assert(wddm == active && !lock_depth);
    ++retire_kicks;
}
static void *MmAllocateContiguousMemorySpecifyCache(SIZE_T size, PHYSICAL_ADDRESS low,
        PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS boundary, int cache)
{
    (void)low; (void)high; (void)boundary; (void)cache;
    ++allocations;
    return allocated = malloc(size);
}
static void MmFreeContiguousMemory(PVOID memory)
{
    assert(memory != NULL);
    ++frees;
    free(memory);
    if (allocated == memory) allocated = NULL;
}
static PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID memory)
{
    PHYSICAL_ADDRESS value = {(int64_t)(uintptr_t)memory};
    return value;
}
static int SoftGpuReadGpuVa(PSOFTGPU_DEVICE device, const SOFTGPU_GPUVA_ROOT *root,
        ULONGLONG va, PVOID buffer, SIZE_T size, PULONGLONG fault_va, PULONG fault_level)
{
    (void)device; (void)root; (void)va;
    ++read_calls;
    if (fault_va) *fault_va = va;
    if (fault_level) *fault_level = 1;
    if (read_status == STATUS_SUCCESS)
        memset(buffer, 0xA5, size);
    return read_status == STATUS_SUCCESS;
}
static void Ps4GpuLog(int level, const char *format, ...)
{ (void)level; (void)format; }
static NTSTATUS Ps4WddmDmaSubmitCommand(PPS4_WDDM_DMA_STATE wddm,
        PSOFTGPU_DEVICE device, const DXGKARG_SUBMITCOMMAND *submit)
{
    PPS4_WDDM_PENDING_SLOT slot;
    (void)device;
    assert(lock_depth == 1);
    ++submit_calls;
    if (!NT_SUCCESS(submit_status)) return submit_status;
    slot = &wddm->PendingRing[wddm->PendingTail++ % PS4_WDDM_PENDING_RING_SIZE];
    memset(slot, 0, sizeof(*slot));
    assert(submit->hContext && submit->hContext->Magic == SOFTGPU_CONTEXT_MAGIC);
    slot->WddmFenceId = submit->SubmissionFenceId;
    slot->DmaPhys = submit->DmaBufferPhysicalAddress;
    slot->StartOffset = submit->DmaBufferSubmissionStartOffset;
    slot->EndOffset = submit->DmaBufferSubmissionEndOffset;
    return STATUS_SUCCESS;
}

/* OWNERSHIP HELPERS */
/* DMA IMPLEMENTATION */

static void Reset(PPS4_WDDM_DMA_STATE wddm, PSOFTGPU_DEVICE device,
        PSOFTGPU_CONTEXT context)
{
    (void)device; (void)context;
    memset(wddm, 0, sizeof(*wddm));
    memset(ring, 0, sizeof(ring));
    wddm->PendingRing = ring;
    active = wddm;
    lock_depth = allocations = frees = read_calls = submit_calls = 0;
    retire_kicks = 0;
    allocated = NULL;
    read_status = submit_status = STATUS_SUCCESS;
}

int main(void)
{
    PS4_WDDM_DMA_STATE wddm;
    SOFTGPU_DEVICE device = {0};
    SOFTGPU_PROCESS process = {
        .Magic = SOFTGPU_PROCESS_MAGIC,
        .hDxgkProcess = (HANDLE)(uintptr_t)0x7788
    };
    SOFTGPU_CONTEXT context = {
        .Magic = SOFTGPU_CONTEXT_MAGIC, .Device = &device, .Process = &process
    };
    SOFTGPU_GPUVA_ROOT root = {0x120000000ULL, 512};
    DXGKARG_SUBMITCOMMANDVIRTUAL args = {
        .DmaBufferVirtualAddress = 0x310000, .DmaBufferSize = 120,
        .SubmissionFenceId = 77
    };
    NTSTATUS status;

    Reset(&wddm, &device, &context);
    status = Ps4WddmDmaSubmitCommandVirtual(&wddm, &device, &context, &root, &args);
    assert(status == STATUS_SUCCESS);
    assert(lock_depth == 0 && allocations == 1 && frees == 0 && read_calls == 1);
    assert(wddm.PendingTail == 1 && wddm.VirtualSubmits == 1);
    assert(ring[0].VirtualDmaCopy != NULL && ring[0].VirtualDmaCopySize == 120);
    assert(ring[0].Root.PhysicalAddress == root.PhysicalAddress &&
           ring[0].Root.EntryCount == root.EntryCount &&
           ring[0].DxgkProcessHandle == process.hDxgkProcess);
    Ps4WddmReleaseVirtualDmaCopyLocked(&ring[0]);
    Ps4WddmReleaseVirtualDmaCopyLocked(&ring[0]);
    assert(frees == 1 && ring[0].VirtualDmaCopy == NULL && ring[0].VirtualDmaCopySize == 0);

    Reset(&wddm, &device, &context);
    read_status = STATUS_INVALID_ADDRESS;
    assert(Ps4WddmDmaSubmitCommandVirtual(&wddm, &device, &context, &root, &args)
           == STATUS_INVALID_ADDRESS);
    assert(lock_depth == 0 && allocations == 1 && frees == 1 && submit_calls == 0);
    assert(wddm.PendingTail == 0 && wddm.VirtualSubmits == 0);

    Reset(&wddm, &device, &context);
    submit_status = STATUS_DEVICE_BUSY;
    assert(Ps4WddmDmaSubmitCommandVirtual(&wddm, &device, &context, &root, &args)
           == STATUS_DEVICE_BUSY);
    assert(lock_depth == 0 && frees == 1 && wddm.PendingTail == 0);

    Reset(&wddm, &device, &context);
    args.Flags.NullRendering = TRUE;
    assert(Ps4WddmDmaSubmitCommandVirtual(&wddm, &device, &context, &root, &args)
           == STATUS_SUCCESS);
    assert(allocations == 0 && frees == 0 && wddm.PendingTail == 1);
    assert(ring[0].VirtualDmaCopy == NULL && ring[0].DmaPhys.QuadPart == 0);

    Reset(&wddm, &device, &context);
    SOFTGPU_GPUVA_ROOT empty_root = {0};
    assert(Ps4WddmDmaSubmitCommandVirtual(
               &wddm, &device, &context, &empty_root, &args) == STATUS_SUCCESS);
    assert(wddm.PendingTail == 1 && ring[0].Root.PhysicalAddress == 0);

    Reset(&wddm, &device, &context);
    ring[0] = (PS4_WDDM_PENDING_SLOT){
        .State = Ps4WddmSlotQueuedHw,
        .WddmFenceId = 88,
        .StartOffset = 0,
        .EndOffset = 120,
        .DmaGpuVa = 0xf12345000ULL,
        .VirtualAddressing = TRUE,
        .DxgkProcessHandle = process.hDxgkProcess
    };
    wddm.PendingTail = 1;
    DXGKARG_CANCELCOMMAND cancel_virtual = {
        .hContext = &context,
        .DmaBufferSubmissionStartOffset = 0,
        .DmaBufferSubmissionEndOffset = 120,
        .DmaBufferVirtualAddress = 0xf12345000ULL
    };
    assert(Ps4WddmDmaCancelCommand(&wddm, &cancel_virtual) == STATUS_SUCCESS);
    assert(ring[0].NullRendering && lock_depth == 0 && retire_kicks == 1);

    context.Process = NULL;
    ring[0].NullRendering = FALSE;
    assert(Ps4WddmDmaCancelCommand(&wddm, &cancel_virtual) ==
           STATUS_INVALID_HANDLE);
    assert(!ring[0].NullRendering && lock_depth == 0);
    return 0;
}
"""

ddi_fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef void VOID;
typedef void *PVOID;
typedef unsigned char *PUCHAR;
typedef uint8_t BOOLEAN;
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG;
typedef int NTSTATUS, KIRQL;
typedef void *HANDLE;
typedef long LONG;
typedef int64_t LONG64;
typedef struct { int64_t QuadPart; } PHYSICAL_ADDRESS;
#define TRUE 1
#define FALSE 0
#ifndef NULL
#define NULL ((void *)0)
#endif
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define STATUS_INVALID_PARAMETER (-2)
#define STATUS_INVALID_ADDRESS (-3)
#define STATUS_INVALID_HANDLE (-4)
#define STATUS_DELETE_PENDING (-5)
#define STATUS_DEVICE_BUSY (-6)
#define STATUS_INVALID_DEVICE_STATE (-7)
#define STATUS_NOT_FOUND (-8)
#define MAXULONGLONG UINT64_MAX
#define SOFTGPU_DEVICE_MAGIC 0x44504753UL
#define SOFTGPU_CONTEXT_MAGIC 0x43504753UL
#define SOFTGPU_KMD_DEVICE_MAGIC 0x44304753UL
#define SOFTGPU_PROCESS_MAGIC 0x50504753UL
#define SOFTGPU_ENGINE_COUNT 1
#define SOFTGPU_SUBMIT_RING_SIZE 8
#define SOFTGPU_NODE_3D 0
#define SOFTGPU_PLATFORM_VIRTUAL_SUBMIT 1
#define SOFTGPU_PLATFORM_CANCEL_COMMAND 1
#define APIENTRY
#define CONST const
#define _In_
#define _Inout_
#define NT_SUCCESS(s) ((s) >= 0)
#define InterlockedCompareExchange(p, c, e) ((*(p) == (e)) ? (*(p) = (c), (e)) : *(p))
#define KeInsertQueueDpc(d, a, b) ((void)0)
#define RtlZeroMemory(p,n) memset((p),0,(n))
#define PAGED_CODE() ((void)0)

typedef struct _SOFTGPU_GPUVA_ROOT { ULONGLONG PhysicalAddress; ULONG EntryCount; }
    SOFTGPU_GPUVA_ROOT, *PSOFTGPU_GPUVA_ROOT;
static HANDLE seen_process;
static inline void SoftGpuGpuVaSubmissionSnapshot(const SOFTGPU_GPUVA_ROOT *source,
        HANDLE process, PSOFTGPU_GPUVA_ROOT root, HANDLE *out)
{ *root = *source; *out = process; seen_process = process; }
static inline void SoftGpuGpuVaRootSnapshot(const SOFTGPU_GPUVA_ROOT *source,
        PSOFTGPU_GPUVA_ROOT out) { *out = *source; }
static inline void DPRINT(const char *f, ...) { (void)f; }

typedef struct _SOFTGPU_SUBMIT {
    PHYSICAL_ADDRESS DmaPhys;
    ULONG Fence;
    BOOLEAN NullRendering;
    BOOLEAN VirtualAddressing;
    ULONGLONG DmaGpuVa;
    ULONG StartOffset, EndOffset;
    SOFTGPU_GPUVA_ROOT Root;
    HANDLE DxgkProcessHandle;
} SOFTGPU_SUBMIT, *PSOFTGPU_SUBMIT;
typedef struct _SOFTGPU_ENGINE {
    ULONG SubmitRingHead, SubmitRingTail, CurrentFence;
    SOFTGPU_SUBMIT SubmitRing[SOFTGPU_SUBMIT_RING_SIZE];
    void *DpcObject;
} SOFTGPU_ENGINE, *PSOFTGPU_ENGINE;
typedef struct _SOFTGPU_PROCESS {
    ULONG Magic;
    struct _SOFTGPU_DEVICE *Adapter;
    HANDLE hDxgkProcess;
} SOFTGPU_PROCESS, *PSOFTGPU_PROCESS;
typedef struct _SOFTGPU_KMD_DEVICE {
    ULONG Magic;
    struct _SOFTGPU_DEVICE *Adapter;
    SOFTGPU_PROCESS *Process;
} SOFTGPU_KMD_DEVICE, *PSOFTGPU_KMD_DEVICE;
typedef struct _SOFTGPU_CONTEXT {
    ULONG Magic;
    SOFTGPU_KMD_DEVICE *Device;
    SOFTGPU_PROCESS *Process;
    SOFTGPU_GPUVA_ROOT Root;
} SOFTGPU_CONTEXT, *PSOFTGPU_CONTEXT;
typedef struct _SOFTGPU_DEVICE {
    ULONG Magic;
    BOOLEAN Stopped;
    int FenceLock;
    SOFTGPU_ENGINE Engines[SOFTGPU_ENGINE_COUNT];
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef struct _SUBMIT_FLAGS { unsigned NullRendering : 1; } SUBMIT_FLAGS;
typedef struct _DXGKARG_SUBMITCOMMANDVIRTUAL {
    PVOID hContext;
    ULONGLONG DmaBufferVirtualAddress;
    ULONG DmaBufferSize, SubmissionFenceId, NodeOrdinal, EngineOrdinal;
    SUBMIT_FLAGS Flags;
} DXGKARG_SUBMITCOMMANDVIRTUAL;
typedef struct _DXGKARG_CANCELCOMMAND {
    PVOID hContext;
    PVOID pDmaBuffer;
    ULONG DmaBufferSubmissionStartOffset, DmaBufferSubmissionEndOffset;
    ULONGLONG DmaBufferVirtualAddress;
} DXGKARG_CANCELCOMMAND;

static int lock_depth;
static SOFTGPU_GPUVA_ROOT seen_root;
static NTSTATUS platform_status;
static BOOLEAN platform_called;
static PSOFTGPU_DEVICE active_device;

static void KeAcquireSpinLock(int *lock, KIRQL *old)
{
    assert(lock_depth == 0 && lock == &active_device->FenceLock);
    *old = lock_depth++;
}
static void KeReleaseSpinLock(int *lock, KIRQL old)
{
    (void)lock;
    assert(lock_depth == old + 1);
    lock_depth = old;
}
static NTSTATUS SoftGpuPlatformSubmitCommandVirtual(PSOFTGPU_DEVICE device,
        PSOFTGPU_CONTEXT context, const SOFTGPU_GPUVA_ROOT *root,
        const DXGKARG_SUBMITCOMMANDVIRTUAL *submit)
{
    (void)device; (void)context; (void)submit;
    assert(lock_depth == 0);
    platform_called = TRUE;
    seen_root = *root;
    return platform_status;
}
static NTSTATUS SoftGpuPlatformCancelCommand(PSOFTGPU_DEVICE device,
        const DXGKARG_CANCELCOMMAND *cancel)
{
    (void)device; (void)cancel;
    return STATUS_NOT_FOUND;
}
static PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID address)
{ PHYSICAL_ADDRESS result = {(LONG64)(uintptr_t)address}; return result; }

/* DDI IMPLEMENTATION */

int main(void)
{
    SOFTGPU_DEVICE device = {.Magic = SOFTGPU_DEVICE_MAGIC};
    SOFTGPU_PROCESS process = {
        .Magic = SOFTGPU_PROCESS_MAGIC, .Adapter = &device,
        .hDxgkProcess = (HANDLE)(uintptr_t)0x3344
    };
    SOFTGPU_KMD_DEVICE kmd = {
        .Magic = SOFTGPU_KMD_DEVICE_MAGIC, .Adapter = &device, .Process = &process
    };
    SOFTGPU_CONTEXT context = {
        .Magic = SOFTGPU_CONTEXT_MAGIC, .Device = &kmd, .Process = &process,
        .Root = {.PhysicalAddress = 0x12c000000ULL, .EntryCount = 512}
    };
    DXGKARG_SUBMITCOMMANDVIRTUAL args = {
        .hContext = &context, .DmaBufferVirtualAddress = 0x310000,
        .DmaBufferSize = 120, .SubmissionFenceId = 9
    };

    active_device = &device;
    platform_status = STATUS_INVALID_ADDRESS;
    assert(SoftGpuDdiSubmitCommandVirtual(&device, &args) == STATUS_INVALID_ADDRESS);
    assert(platform_called && lock_depth == 0);
    assert(seen_root.PhysicalAddress == context.Root.PhysicalAddress &&
           seen_root.EntryCount == context.Root.EntryCount);
    assert(seen_process == process.hDxgkProcess);

    platform_called = FALSE;
    platform_status = STATUS_NOT_SUPPORTED;
    args.Flags.NullRendering = TRUE;
    assert(SoftGpuDdiSubmitCommandVirtual(&device, &args) == STATUS_SUCCESS);
    assert(platform_called && lock_depth == 0);
    assert(device.Engines[0].SubmitRingTail == 1);
    assert(device.Engines[0].SubmitRing[0].NullRendering);
    assert(device.Engines[0].CurrentFence == 9);

    device.Engines[0].SubmitRing[0].VirtualAddressing = TRUE;
    device.Engines[0].SubmitRing[0].DmaGpuVa = 0x120000ULL;
    device.Engines[0].SubmitRing[0].StartOffset = 0;
    device.Engines[0].SubmitRing[0].EndOffset = 120;
    device.Engines[0].SubmitRing[0].NullRendering = FALSE;
    DXGKARG_CANCELCOMMAND cancel = {
        .hContext = &context,
        .DmaBufferSubmissionStartOffset = 0,
        .DmaBufferSubmissionEndOffset = 120,
        .DmaBufferVirtualAddress = 0x120000ULL
    };
    assert(SoftGpuDdiCancelCommand(&device, &cancel) == STATUS_SUCCESS);
    assert(device.Engines[0].SubmitRing[0].NullRendering);

    device.Engines[0].SubmitRing[0].NullRendering = FALSE;
    context.Process = NULL;
    assert(SoftGpuDdiCancelCommand(&device, &cancel) ==
           STATUS_INVALID_HANDLE);
    assert(!device.Engines[0].SubmitRing[0].NullRendering);
    return 0;
}
"""

enqueue_fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef void VOID;
typedef void *PVOID;
typedef void *HANDLE;
typedef uint8_t BOOLEAN;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
#define TRUE 1
#define FALSE 0
#define SOFTGPU_NODE_3D 0
#define SOFTGPU_SUBMIT_RING_SIZE 2
#define RtlZeroMemory(p, n) memset((p), 0, (n))
#define _In_
#define _Inout_
typedef struct { int64_t QuadPart; } PHYSICAL_ADDRESS;
typedef struct { ULONGLONG PhysicalAddress; ULONG EntryCount; } SOFTGPU_GPUVA_ROOT;
static inline void SoftGpuGpuVaRootSnapshot(
    const SOFTGPU_GPUVA_ROOT *source, SOFTGPU_GPUVA_ROOT *target)
{ *target = *source; }
typedef struct _SOFTGPU_SUBMIT {
    PHYSICAL_ADDRESS DmaPhys;
    ULONGLONG DmaGpuVa;
    BOOLEAN VirtualAddressing, NullRendering;
    ULONG StartOffset, EndOffset, Fence;
    HANDLE DxgkProcessHandle;
    SOFTGPU_GPUVA_ROOT Root;
} SOFTGPU_SUBMIT, *PSOFTGPU_SUBMIT;
typedef struct _SOFTGPU_ENGINE {
    ULONG SubmitRingHead, SubmitRingTail;
    SOFTGPU_SUBMIT SubmitRing[SOFTGPU_SUBMIT_RING_SIZE];
    PVOID DpcObject;
} SOFTGPU_ENGINE, *PSOFTGPU_ENGINE;
typedef struct _SOFTGPU_DEVICE {
    SOFTGPU_ENGINE Engines[1];
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef struct _PS4_WDDM_PENDING_SLOT {
    PHYSICAL_ADDRESS DmaPhys;
    ULONGLONG DmaGpuVa;
    BOOLEAN VirtualAddressing, NullRendering;
    ULONG StartOffset, EndOffset, WddmFenceId;
    HANDLE DxgkProcessHandle;
    SOFTGPU_GPUVA_ROOT Root;
} PS4_WDDM_PENDING_SLOT, *PPS4_WDDM_PENDING_SLOT;
typedef struct _PS4_WDDM_DMA_STATE {
    BOOLEAN SwHandoffActive;
    ULONG SwHandoffFence;
} PS4_WDDM_DMA_STATE, *PPS4_WDDM_DMA_STATE;
static ULONG DpcCalls;
static void KeInsertQueueDpc(PVOID dpc, PVOID a, PVOID b)
{ (void)dpc; (void)a; (void)b; ++DpcCalls; }

/* ENQUEUE IMPLEMENTATION */

int main(void)
{
    PS4_WDDM_DMA_STATE wddm = {0};
    SOFTGPU_DEVICE device = {0};
    PS4_WDDM_PENDING_SLOT physical = {
        .DmaPhys = {.QuadPart = 0x12000}, .DmaGpuVa = 0x99887766ULL,
        .StartOffset = 8, .EndOffset = 80, .WddmFenceId = 10,
        .DxgkProcessHandle = (HANDLE)(uintptr_t)1,
        .Root = {.PhysicalAddress = 0x100000ULL, .EntryCount = 256}
    };
    PS4_WDDM_PENDING_SLOT virtual = physical;

    assert(Ps4WddmEnqueueToSoftGpuLocked(&wddm, &device, &physical));
    assert(!device.Engines[0].SubmitRing[0].VirtualAddressing);
    assert(device.Engines[0].SubmitRing[0].DmaPhys.QuadPart == 0x12000);

    virtual.VirtualAddressing = TRUE;
    virtual.DmaGpuVa = 0xf12345000ULL;
    virtual.WddmFenceId = 11;
    assert(Ps4WddmEnqueueToSoftGpuLocked(&wddm, &device, &virtual));
    assert(device.Engines[0].SubmitRing[1].VirtualAddressing);
    assert(device.Engines[0].SubmitRing[1].DmaGpuVa == virtual.DmaGpuVa);
    assert(device.Engines[0].SubmitRing[1].DmaPhys.QuadPart == 0);
    assert(device.Engines[0].SubmitRing[1].Root.PhysicalAddress == virtual.Root.PhysicalAddress);
    assert(wddm.SwHandoffFence == 11 && DpcCalls == 2);
    return 0;
}
"""

with tempfile.TemporaryDirectory(dir=args.root) as directory:
    directory = Path(directory)
    dma_source = directory / "virtual-submit-lifecycle.c"
    dma_binary = directory / "virtual-submit-lifecycle"
    dma_source.write_text(dma_fixture
        .replace("/* OWNERSHIP HELPERS */", claim_take)
        .replace("/* DMA IMPLEMENTATION */", release + "\n" + submit + "\n" + cancel))
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(dma_source), "-o", str(dma_binary)], check=True)
    subprocess.run([str(dma_binary)], check=True)

    ddi_source = directory / "virtual-submit-ddi.c"
    ddi_binary = directory / "virtual-submit-ddi"
    ddi_source.write_text(ddi_fixture.replace(
        "/* DDI IMPLEMENTATION */", ddi + "\n" + softgpu_cancel))
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(ddi_source), "-o", str(ddi_binary)], check=True)
    subprocess.run([str(ddi_binary)], check=True)

    enqueue_source = directory / "virtual-handoff.c"
    enqueue_binary = directory / "virtual-handoff"
    enqueue_source.write_text(
        enqueue_fixture.replace("/* ENQUEUE IMPLEMENTATION */", enqueue))
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(enqueue_source), "-o", str(enqueue_binary)], check=True)
    subprocess.run([str(enqueue_binary)], check=True)

print("PASS: virtual-submit lock balance, root snapshot, buffer ownership and fault retire")
