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
ddi = extract(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiSubmitCommandVirtual\(.*?^\}",
    softgpu, "SoftGpu virtual submit DDI")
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
#define NULL ((void *)0)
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
#define NT_SUCCESS(s) ((s) >= 0)
#define MAXLONGLONG INT64_MAX
#define _In_
#define _In_opt_
#define _Inout_
#define _Out_
#define __inline inline
#define InterlockedIncrement64(p) (++*(p))
#define RtlZeroMemory(p, n) memset((p), 0, (n))

typedef struct _PS4_WDDM_PENDING_SLOT {
    ULONG WddmFenceId, StartOffset, NextOffset, EndOffset;
    PHYSICAL_ADDRESS DmaPhys;
    PVOID VirtualDmaCopy;
    SIZE_T VirtualDmaCopySize;
} PS4_WDDM_PENDING_SLOT, *PPS4_WDDM_PENDING_SLOT;
typedef struct _PS4_WDDM_DMA_STATE {
    ULONG PendingHead, PendingTail;
    PPS4_WDDM_PENDING_SLOT PendingRing;
    int Lock;
    int64_t VirtualSubmits;
} PS4_WDDM_DMA_STATE, *PPS4_WDDM_DMA_STATE;
typedef struct _SOFTGPU_DEVICE { int FenceLock; } SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef struct _SOFTGPU_CONTEXT { PSOFTGPU_DEVICE Device; } SOFTGPU_CONTEXT, *PSOFTGPU_CONTEXT;
typedef struct _SOFTGPU_GPUVA_ROOT {
    ULONGLONG PhysicalAddress;
    ULONG EntryCount;
} SOFTGPU_GPUVA_ROOT;
typedef struct _DXGK_SUBMIT_FLAGS { unsigned NullRendering : 1; } DXGK_SUBMIT_FLAGS;
typedef struct _DXGKARG_SUBMITCOMMANDVIRTUAL {
    ULONGLONG DmaBufferVirtualAddress;
    ULONG DmaBufferSize, DmaBufferPrivateDataSize;
    ULONG SubmissionFenceId, VidPnSourceId, FlipInterval, NodeOrdinal, EngineOrdinal;
    PVOID pDmaBufferPrivateData;
    DXGK_SUBMIT_FLAGS Flags;
} DXGKARG_SUBMITCOMMANDVIRTUAL;
typedef struct _DXGKARG_SUBMITCOMMAND {
    PSOFTGPU_DEVICE hDevice;
    PHYSICAL_ADDRESS DmaBufferPhysicalAddress;
    ULONG DmaBufferSize, DmaBufferSubmissionStartOffset, DmaBufferSubmissionEndOffset;
    PVOID pDmaBufferPrivateData;
    ULONG DmaBufferPrivateDataSize, DmaBufferPrivateDataSubmissionStartOffset;
    ULONG DmaBufferPrivateDataSubmissionEndOffset, SubmissionFenceId, VidPnSourceId;
    ULONG FlipInterval, NodeOrdinal, EngineOrdinal;
    ULONGLONG DmaBufferVirtualAddress;
    DXGK_SUBMIT_FLAGS Flags;
} DXGKARG_SUBMITCOMMAND;

static unsigned lock_depth, allocations, frees, read_calls, submit_calls;
static NTSTATUS read_status, submit_status;
static PPS4_WDDM_DMA_STATE active;
static PS4_WDDM_PENDING_SLOT ring[PS4_WDDM_PENDING_RING_SIZE];
static PVOID allocated;

static void KeAcquireSpinLock(int *lock, KIRQL *old)
{
    assert((lock_depth == 0 && lock == &((PSOFTGPU_DEVICE)lock)->FenceLock) ||
           (lock_depth == 1 && lock == &active->Lock));
    *old = lock_depth++;
}
static void KeReleaseSpinLock(int *lock, KIRQL old)
{
    (void)lock;
    assert((int)lock_depth == old + 1);
    lock_depth = old;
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
    allocated = NULL;
    read_status = submit_status = STATUS_SUCCESS;
}

int main(void)
{
    PS4_WDDM_DMA_STATE wddm;
    SOFTGPU_DEVICE device = {0};
    SOFTGPU_CONTEXT context = {.Device = &device};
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
typedef uint8_t BOOLEAN;
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG;
typedef int NTSTATUS, KIRQL;
typedef void *HANDLE;
typedef long LONG;
#define TRUE 1
#define FALSE 0
#define NULL ((void *)0)
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define STATUS_INVALID_PARAMETER (-2)
#define STATUS_INVALID_ADDRESS (-3)
#define STATUS_INVALID_HANDLE (-4)
#define STATUS_DELETE_PENDING (-5)
#define STATUS_DEVICE_BUSY (-6)
#define STATUS_INVALID_DEVICE_STATE (-7)
#define MAXULONGLONG UINT64_MAX
#define SOFTGPU_DEVICE_MAGIC 0x44504753UL
#define SOFTGPU_CONTEXT_MAGIC 0x43504753UL
#define SOFTGPU_KMD_DEVICE_MAGIC 0x44304753UL
#define SOFTGPU_PROCESS_MAGIC 0x50504753UL
#define SOFTGPU_ENGINE_COUNT 1
#define SOFTGPU_SUBMIT_RING_SIZE 8
#define SOFTGPU_PLATFORM_VIRTUAL_SUBMIT 1
#define APIENTRY
#define CONST const
#define _In_
#define _Inout_
#define NT_SUCCESS(s) ((s) >= 0)
#define InterlockedCompareExchange(p, c, e) ((*(p) == (e)) ? (*(p) = (c), (e)) : *(p))
#define KeInsertQueueDpc(d, a, b) ((void)0)
#define RtlZeroMemory(p,n) memset((p),0,(n))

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
    return 0;
}
"""

with tempfile.TemporaryDirectory(dir=args.root) as directory:
    directory = Path(directory)
    dma_source = directory / "virtual-submit-lifecycle.c"
    dma_binary = directory / "virtual-submit-lifecycle"
    dma_source.write_text(dma_fixture
        .replace("/* OWNERSHIP HELPERS */", claim_take)
        .replace("/* DMA IMPLEMENTATION */", release + "\n" + submit))
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(dma_source), "-o", str(dma_binary)], check=True)
    subprocess.run([str(dma_binary)], check=True)

    ddi_source = directory / "virtual-submit-ddi.c"
    ddi_binary = directory / "virtual-submit-ddi"
    ddi_source.write_text(ddi_fixture.replace("/* DDI IMPLEMENTATION */", ddi))
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(ddi_source), "-o", str(ddi_binary)], check=True)
    subprocess.run([str(ddi_binary)], check=True)

print("PASS: virtual-submit lock balance, root snapshot, buffer ownership and fault retire")
