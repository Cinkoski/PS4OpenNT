#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The present workers run above normal programs and give the pool thread its priority back."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

present = (args.root / "drivers/directx/dxgkrnl/present.c").read_text()
vidpn = (args.root / "drivers/directx/ps4softgpu/vidpn.c").read_text()


def extract(source: str, name: str) -> str:
    match = re.search(rf"^static VOID\nNTAPI\n{name}\(\n[^;{{]*?\)\n\{{.*?^\}}", source, re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"Could not extract {name}")
    return match.group()


for source, item, count in ((present, "&Work->WorkItem", 2), (present, "&Queue->MmioFlipWorkItem", 1),
                            (vidpn, "&Device->ScanoutWorkItem", 1)):
    queues = re.findall(rf"ExQueueWorkItem\({re.escape(item)},\s*(\w+)\)", source)
    if queues != ["CriticalWorkQueue"] * count:
        raise RuntimeError(f"{item} is queued to {queues}")

fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define _In_
#define NTAPI
#define VOID void
#define TRUE 1
#define FALSE 0
#define ASSERT assert
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_PENDING 0x103
#define STATUS_NO_MORE_ENTRIES (-1)
#define STATUS_DELETE_PENDING (-2)
#define STATUS_CANCELLED (-3)
#define STATUS_GRAPHICS_PRESENT_OCCLUDED (-4)
#define LOW_REALTIME_PRIORITY 16
#define TAG_DXGK_PRESENT 0
#define CONTAINING_RECORD(p, t, f) ((t *)((char *)(p) - offsetof(t, f)))
#define DXGKRNL_WARN(...) ((void)0)
#define KeMemoryBarrier() ((void)0)

typedef void *PVOID;
typedef int NTSTATUS, BOOLEAN, KIRQL, KPRIORITY;
typedef int32_t LONG;
typedef uint32_t ULONG;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef struct { int Unused; } DXGKRNL_ADAPTER, *PDXGKRNL_ADAPTER;
typedef struct {
    PDXGKRNL_ADAPTER Adapter;
    int MmioFlipLock, VidPnSourceId;
    LIST_ENTRY MmioFlipList;
    volatile LONG MmioFlipWorkQueued, PendingVBlanks, VSyncWorkQueued;
} DXGKRNL_PRESENT_QUEUE, *PDXGKRNL_PRESENT_QUEUE;
typedef struct { LIST_ENTRY MmioFlipEntry; void *Device, *DeviceWork; uint64_t PresentId; }
    DXGKRNL_PRESENT_ENTRY, *PDXGKRNL_PRESENT_ENTRY;
typedef struct { PDXGKRNL_PRESENT_QUEUE Queue; } DXGKRNL_VSYNC_WORK, *PDXGKRNL_VSYNC_WORK;
typedef struct {
    int ScanoutLock, ScanoutRundown;
    volatile LONG Stopped, ScanoutWorkQueued;
    ULONG ScanoutPresentedGeneration, ScanoutGeneration;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;

/* Not the default, so that a hard-coded restore fails. */
#define POOL_PRIORITY 13
static KPRIORITY Priority = POOL_PRIORITY;
static LONG DxgkpMmioFlipWorkerStage;
static unsigned Worked, Released;

static void *KeGetCurrentThread(void) { return 0; }
static KPRIORITY KeSetPriorityThread(void *t, KPRIORITY p) { KPRIORITY o = Priority; (void)t; Priority = p; return o; }
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG c) { LONG o = *p; if (o == c) *p = v; return o; }
static void KeAcquireSpinLock(int *l, KIRQL *i) { assert(!*l); *l = 1; *i = 0; }
static void KeReleaseSpinLock(int *l, KIRQL i) { (void)i; assert(*l); *l = 0; }
static BOOLEAN IsListEmpty(LIST_ENTRY *h) { return h->Flink == h; }
static PLIST_ENTRY RemoveHeadList(LIST_ENTRY *h)
{ PLIST_ENTRY e = h->Flink; h->Flink = e->Flink; e->Flink->Blink = h; return e; }
static void ExFreePoolWithTag(void *p, int t) { (void)t; free(p); }
static NTSTATUS Work(void) { assert(Priority == LOW_REALTIME_PRIORITY); ++Worked; return STATUS_SUCCESS; }

static void DxgkpReleasePresentQueues(PDXGKRNL_ADAPTER a) { (void)a; ++Released; }
static NTSTATUS DxgkpExecuteMmioFlip(PDXGKRNL_ADAPTER a, PDXGKRNL_PRESENT_QUEUE q, PDXGKRNL_PRESENT_ENTRY e)
{ (void)a; (void)q; (void)e; return Work(); }
static void DxgkDeviceCompletePresent(void *d, void *w, NTSTATUS s) { (void)d; (void)w; (void)s; }
static void DxgkpDereferenceOrderedMmioFlip(PDXGKRNL_PRESENT_ENTRY e) { (void)e; }
static void DxgkpDeliverMpoPostPresent(PDXGKRNL_ADAPTER a, PDXGKRNL_PRESENT_QUEUE q) { (void)a; (void)q; }
static void DxgkSyncAdvancePeriodicFences(PDXGKRNL_ADAPTER a, int s) { (void)a; (void)s; }
static NTSTATUS DxgkpProcessPresentQueue(PDXGKRNL_ADAPTER a, int s)
{ (void)a; (void)s; Work(); return STATUS_NO_MORE_ENTRIES; }
static NTSTATUS SoftGpuCopyCurrentPrimaryToScanout(PSOFTGPU_DEVICE d)
{ ++d->ScanoutPresentedGeneration; return Work(); }
/* The device can go away once the rundown is released. */
static void ExReleaseRundownProtection(int *r) { (void)r; assert(Priority == POOL_PRIORITY); ++Released; }
"""
fixture += extract(present, "DxgkpMmioFlipWorker") + "\n"
fixture += extract(present, "DxgkpVSyncWorker") + "\n"
fixture += extract(vidpn, "SoftGpuScanoutWorker") + "\n"
fixture += r"""
int main(void)
{
    DXGKRNL_ADAPTER Adapter = {0};
    DXGKRNL_PRESENT_QUEUE Queue = {.Adapter = &Adapter, .PendingVBlanks = 2, .VSyncWorkQueued = 1, .MmioFlipWorkQueued = 1};
    DXGKRNL_PRESENT_ENTRY Entries[2] = {0};
    PDXGKRNL_VSYNC_WORK VSync = malloc(sizeof(*VSync));
    SOFTGPU_DEVICE Device = {.ScanoutGeneration = 3, .ScanoutWorkQueued = 1};

    Queue.MmioFlipList.Flink = &Entries[0].MmioFlipEntry;
    Entries[0].MmioFlipEntry.Flink = &Entries[1].MmioFlipEntry;
    Entries[1].MmioFlipEntry.Flink = &Queue.MmioFlipList;
    DxgkpMmioFlipWorker(&Queue);
    assert(Worked == 2 && Released == 2 && Priority == POOL_PRIORITY && !Queue.MmioFlipWorkQueued);

    Worked = Released = 0;
    VSync->Queue = &Queue;
    DxgkpVSyncWorker(VSync);
    assert(Worked == 2 && Released == 1 && Priority == POOL_PRIORITY && !Queue.VSyncWorkQueued);

    Worked = Released = 0;
    SoftGpuScanoutWorker(&Device);
    assert(Worked == 3 && Released == 1 && Priority == POOL_PRIORITY && !Device.ScanoutWorkQueued);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "present-worker-priority.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("present worker priority: PASS")
