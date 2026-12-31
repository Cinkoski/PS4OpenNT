#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""DxgkRender waits for outstanding GPU work when an allocation does not fit."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

driver = args.root / "drivers/directx/dxgkrnl"
dma = (driver / "dma.c").read_text()
adapter = (driver / "adapter.c").read_text()


def extract(source: str, name: str) -> str:
    match = re.search(
        rf"^(?:static )?(?:NTSTATUS|ULONG|BOOLEAN)\n(?:NTAPI\n)?{name}\(\n[^;{{]*?\)\n\{{.*?^\}}",
        source, re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"Could not extract {name}")
    return match.group().replace("PAGED_CODE();", "")


def section(source: str, begin: str, end: str) -> str:
    start = source.index(begin)
    return source[start:source.index(end, start)]


render = section(dma, "NTSTATUS\nNTAPI\nDxgkRender(", "\n}\n")
loop = section(render, "    while (VisitedAllocations < pRender->AllocationCount)",
               "    if (!DxgkBeginKmdTransactionPastMonitorPower(Adapter))")
worker = section(adapter, "DxgkpRetireSubmittedDmaBuffersWorker(\n    _In_ PVOID Context)\n{", "\n}\n")
if not (worker.index("DxgkpFreeTrackedDmaBufferEntry(") <
        worker.index("InterlockedIncrement(&Adapter->SubmitDmaRetiredCount)") <
        worker.index("KeSetEvent(&Adapter->SubmitDmaRetiredEvent")):
    raise RuntimeError("Retirement must be signalled after the pins are released")

fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>

#define _In_
#define _Out_
#define _Inout_
#define NTAPI
#define VOID void
#define TRUE 1
#define FALSE 0
#define UINT unsigned
#define max(a, b) ((a) > (b) ? (a) : (b))
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_DEVICE_BUSY (-1)
#define STATUS_DEVICE_REMOVED (-2)
#define STATUS_DELETE_PENDING (-3)
#define STATUS_INVALID_PARAMETER (-4)
#define D3DKMT_DEVICEEXECUTION_ACTIVE 1
#define Executive 0
#define KernelMode 0

typedef int NTSTATUS, BOOLEAN, KIRQL;
typedef int32_t LONG, *PLONG;
typedef uint32_t ULONG;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG;
typedef void *HANDLE;
typedef uintptr_t ULONG_PTR;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef struct { int Id, Pins, References; unsigned Need; } DXGKVMM_ALLOCATION, *PDXGKVMM_ALLOCATION;
typedef struct {
    int SubmitDmaLock, SubmitDmaRetiredEvent;
    LIST_ENTRY SubmitDmaListHead, SubmitDmaRetireListHead;
    volatile LONG SubmitDmaRetiredCount, SubmitDmaRetireActiveWorkers, SubmitDmaStopping;
} DXGKRNL_ADAPTER, *PDXGKRNL_ADAPTER;
typedef struct { volatile LONG ExecutionState; } DXGKRNL_DEVICE, *PDXGKRNL_DEVICE;
typedef struct { volatile LONG Destroying; } DXGKRNL_CONTEXT, *PDXGKRNL_CONTEXT;
typedef struct { ULONG hAllocation; ULONG WriteOperation; } D3DDDI_ALLOCATIONLIST;
typedef struct { ULONG WriteOperation; HANDLE hDeviceSpecificAllocation; } DXGK_ALLOCATIONLIST;
typedef struct { UINT AllocationCount; } D3DKMT_RENDER;

#define COUNT 3
static ULONGLONG Now = 1;
static unsigned Capacity, Foreign, Held, SlicesPerRetire, Slices, Waits, Restarts;
static BOOLEAN Refill, RemoveDevice;
static LIST_ENTRY Work[512];
static unsigned WorkCount;
static DXGKRNL_ADAPTER Adapter;
static DXGKRNL_DEVICE Device;
static DXGKRNL_CONTEXT Context;
static DXGKVMM_ALLOCATION Allocations[COUNT];

static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG c)
{ LONG o = *p; if (o == c) *p = v; return o; }
static ULONGLONG KeQueryInterruptTime(void) { return Now; }
static void KeAcquireSpinLock(int *l, KIRQL *i) { assert(!*l); *l = 1; *i = 0; }
static void KeReleaseSpinLock(int *l, KIRQL i) { (void)i; assert(*l); *l = 0; }
static void KeClearEvent(int *e) { *e = 0; }
static void DxgkRetireCompletedDmaBuffers(PDXGKRNL_ADAPTER a) { (void)a; }
static void Submit(void)
{
    LIST_ENTRY *head = &Adapter.SubmitDmaListHead, *e = &Work[WorkCount++];
    assert(WorkCount < 512);
    e->Flink = head; e->Blink = head->Blink; head->Blink->Flink = e; head->Blink = e;
}
/* One outstanding submission retires after SlicesPerRetire waits and frees one unit. */
static NTSTATUS KeWaitForSingleObject(int *e, int r, int m, int a, LARGE_INTEGER *t)
{
    LIST_ENTRY *first = Adapter.SubmitDmaListHead.Flink;
    (void)r; (void)m; (void)a;
    assert(Held == 0 && !Adapter.SubmitDmaLock);
    ++Waits;
    Now += (ULONGLONG)-t->QuadPart;
    if (++Slices < SlicesPerRetire)
        return 0;
    Slices = 0;
    assert(first != &Adapter.SubmitDmaListHead);
    first->Flink->Blink = first->Blink; first->Blink->Flink = first->Flink;
    ++Adapter.SubmitDmaRetiredCount;
    *e = 1;
    if (Refill)
        Submit();
    else
        --Foreign;
    if (RemoveDevice)
        Device.ExecutionState = 0;
    return 0;
}
static void KeDelayExecutionThread(int m, int a, LARGE_INTEGER *t)
{ (void)m; (void)a; assert(Held == 0); ++Restarts; Now += (ULONGLONG)-t->QuadPart; }

static NTSTATUS DxgkVidMmReferenceAllocation(HANDLE h, PDXGKRNL_ADAPTER a, PDXGKRNL_DEVICE d, PDXGKVMM_ALLOCATION *out)
{ (void)a; (void)d; *out = &Allocations[(uintptr_t)h - 1]; ++(*out)->References; return STATUS_SUCCESS; }
static void DxgkVidMmDereferenceAllocation(PDXGKVMM_ALLOCATION x) { assert(x->References-- > 0); }
static NTSTATUS DxgkVidMmAcquireSubmissionResidencyPinEx(PDXGKVMM_ALLOCATION x, PDXGKRNL_ADAPTER a, DXGK_ALLOCATIONLIST *l, BOOLEAN c)
{
    (void)a; (void)l; (void)c;
    if (Foreign + Held + x->Need > Capacity)
        return STATUS_DEVICE_BUSY;
    ++x->Pins; Held += x->Need;
    return STATUS_SUCCESS;
}
static void DxgkVidMmReleaseSubmissionResidencyPin(PDXGKVMM_ALLOCATION x)
{ assert(x->Pins-- > 0); Held -= x->Need; }
static NTSTATUS DxgkVidMmReferenceOpenBinding(HANDLE h, PDXGKRNL_ADAPTER a, PDXGKRNL_DEVICE d, HANDLE *s, PDXGKVMM_ALLOCATION *out)
{ (void)h; (void)a; (void)d; *s = 0; *out = 0; return STATUS_SUCCESS; }
static void DxgkpRenderReleaseAllocations(PDXGKVMM_ALLOCATION *r, PDXGKVMM_ALLOCATION *b, UINT n)
{
    for (UINT i = 0; i < n; ++i) {
        if (r[i]) { DxgkVidMmReleaseSubmissionResidencyPin(r[i]); DxgkVidMmDereferenceAllocation(r[i]); }
        r[i] = b[i] = 0;
    }
}
"""
fixture += "\n".join(re.findall(r"^#define DXGKP_SUBMIT_DMA_RETIRE_BATCH .*$", adapter, re.MULTILINE)) + "\n"
fixture += extract(adapter, "DxgkQueryTrackedDmaRetirement") + "\n"
fixture += extract(adapter, "DxgkWaitForTrackedDmaRetirement") + "\n"
fixture += re.search(r"^#define DXGKP_RENDER_BACKPRESSURE_MS .*$", dma, re.MULTILINE).group() + "\n"
fixture += re.search(r"^#define DXGKP_RENDER_BUSY_IDLE_RETRIES .*$", dma, re.MULTILINE).group() + "\n"
fixture += section(dma, "typedef struct _DXGKP_RENDER_BUSY_WAIT", "\n/* An allocation does not fit") + "\n"
fixture += extract(dma, "DxgkpRenderWaitForResidency") + "\n"
fixture += r"""
/* Runs the pin loop of DxgkRender and returns with the pins still held on success. */
static NTSTATUS Pin(void)
{
    D3DKMT_RENDER Render = {COUNT}, *pRender = &Render;
    D3DDDI_ALLOCATIONLIST CapturedAllocations[COUNT] = {{1, 0}, {2, 1}, {3, 0}};
    DXGK_ALLOCATIONLIST KernelAllocations[COUNT] = {{0, 0}};
    PDXGKVMM_ALLOCATION AllocationReferences[COUNT] = {0}, OpenBindings[COUNT] = {0};
    PDXGKVMM_ALLOCATION TrackReferences[COUNT] = {0}, TrackBindings[COUNT] = {0};
    BOOLEAN TrackWrites[COUNT] = {0};
    UINT Index, NextAllocation = 0, VisitedAllocations = 0, ReferencedCount = 0;
    UINT TrackCount = 0, PlacementRestarts = 0;
    DXGKP_RENDER_BUSY_WAIT BusyWait = {0};
    NTSTATUS Status = STATUS_SUCCESS;
#define Adapter (&Adapter)
#define Device (&Device)
#define Context (&Context)
"""
fixture += loop
fixture += r"""
#undef Adapter
#undef Device
#undef Context
    assert(TrackCount == COUNT);
    for (Index = 0; Index < COUNT; ++Index)
        assert(AllocationReferences[Index] == &Allocations[Index] && Allocations[Index].Pins == 1);
Cleanup:
    DxgkpRenderReleaseAllocations(AllocationReferences, OpenBindings, ReferencedCount);
    for (Index = 0; Index < COUNT; ++Index)
        assert(Allocations[Index].Pins == 0 && Allocations[Index].References == 0);
    assert(Held == 0);
    (void)TrackReferences; (void)TrackBindings; (void)TrackWrites;
    return Status;
}

static void Reset(unsigned capacity, unsigned foreign, unsigned slices)
{
    memset(&Adapter, 0, sizeof(Adapter));
    Adapter.SubmitDmaListHead.Flink = Adapter.SubmitDmaListHead.Blink = &Adapter.SubmitDmaListHead;
    Adapter.SubmitDmaRetireListHead.Flink = Adapter.SubmitDmaRetireListHead.Blink = &Adapter.SubmitDmaRetireListHead;
    Adapter.SubmitDmaRetiredCount = 0x7ffffffe; /* the counter wraps */
    Device.ExecutionState = D3DKMT_DEVICEEXECUTION_ACTIVE;
    Context.Destroying = 0;
    Capacity = capacity; Foreign = foreign; SlicesPerRetire = slices;
    Slices = Waits = Restarts = WorkCount = 0;
    Refill = RemoveDevice = FALSE;
    Now = 1;
    for (unsigned i = 0; i < COUNT; ++i) Allocations[i] = (DXGKVMM_ALLOCATION){(int)i, 0, 0, 2};
    for (unsigned i = 0; i < foreign; ++i) Submit();
}

int main(void)
{
    /* It fits: no wait. */
    Reset(6, 0, 1);
    assert(Pin() == STATUS_SUCCESS && Waits == 0 && Restarts == 0);

    /* Four submissions hold memory; the call succeeds as soon as enough have retired. */
    Reset(8, 4, 3);
    assert(Pin() == STATUS_SUCCESS && Waits == 6 && Foreign == 2);

    /* It never fits: the outstanding work retires once, then the call fails as before. */
    Reset(5, 3, 1);
    assert(Pin() == STATUS_DEVICE_BUSY && Waits == 3 && Restarts == DXGKP_RENDER_BUSY_IDLE_RETRIES);

    /* It never fits while others keep submitting: only the first submissions count. */
    Reset(5, 3, 1);
    Refill = TRUE;
    assert(Pin() == STATUS_DEVICE_BUSY && Waits == 3);

    /* A stuck GPU costs one second at most, which is less than TdrDelay. */
    Reset(5, 1, 100000);
    assert(Pin() == STATUS_DEVICE_BUSY);
    assert(Now <= 1 + 1020ull * 10000 && Now >= 1000ull * 10000);

    /* Device removal and adapter stop end the wait. */
    Reset(6, 2, 1);
    RemoveDevice = TRUE;
    assert(Pin() == STATUS_DEVICE_REMOVED);
    Reset(6, 2, 1);
    Adapter.SubmitDmaStopping = 1;
    assert(Pin() == STATUS_DELETE_PENDING && Waits == 0);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "dxgkrnl-render-busy.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("dxgkrnl render busy: PASS")
