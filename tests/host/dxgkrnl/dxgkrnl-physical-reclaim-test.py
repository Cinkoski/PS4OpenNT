#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import pathlib
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
root = pathlib.Path(args.root)
source = (root / 'drivers/directx/dxgkrnl/vidmm.c').read_text()
softgpu_source = (root / 'drivers/directx/ps4softgpu/softgpu.c').read_text()
interface = (root / 'sdk/include/libernt/drivers/directx/dxgmms2.h').read_text()
block_reasons = re.search(r'(?ms)^typedef enum _DXGMMS2_VIDMM_BLOCK_REASON\n.*?^\} DXGMMS2_VIDMM_BLOCK_REASON;',
                          interface)[0]
physical_access = re.findall(r'^\s*pInfo->Flags\.AccessedPhysically\s*=\s*([01])\s*;',
                             softgpu_source, re.M)
if physical_access != ['1']:
    raise RuntimeError('physical D3DKMTRender allocations must stay physically accessed '
                       'even when virtual command submission is enabled')
page_in_policy = re.findall(
    r'^\s*PageIn\s*=\s*(KeGetCurrentIrql\(\)\s*<=\s*APC_LEVEL)\s*;',
    source, re.M)
if page_in_policy != ['KeGetCurrentIrql() <= APC_LEVEL']:
    raise RuntimeError('submission residency must page in through APC_LEVEL independently '
                       'of the allocation AccessedPhysically declaration')

fixture = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define _In_
#define _Inout_opt_
#define _Out_
#define _Out_opt_
#define _Out_writes_(n)
#define _In_reads_(n)
#define PAGED_CODE()
#define ASSERT assert
#define C_ASSERT(x) _Static_assert(x, #x)
#define RTL_NUMBER_OF(x) (sizeof(x) / sizeof((x)[0]))
#define DXGKRNL_WARN(...) ((void)0)
#define TAG_VIDMM_ALLOC 0
#define NonPagedPool 0
#define TRUE true
#define FALSE false
#define NT_SUCCESS(s) ((s) >= 0)
#define MAXULONG_PTR SIZE_MAX
#define STATUS_SUCCESS 0
#define PASSIVE_LEVEL 0
#define STATUS_NO_MEMORY (-1)
#define STATUS_DEVICE_BUSY (-2)
#define STATUS_IO_TIMEOUT (-3)
#define STATUS_INVALID_PARAMETER (-4)
#define STATUS_INVALID_DEVICE_STATE (-5)
#define STATUS_INTEGER_OVERFLOW (-6)
#define STATUS_INSUFFICIENT_RESOURCES (-7)
#define STATUS_DELETE_PENDING (-8)
#define STATUS_DEVICE_NOT_READY (-9)
#define APC_LEVEL 1
#define DXGMMS2_VIDMM_RANGE_OFFERED 1
#define DXGMMS2_VIDMM_RANGE_PINNED 2
#define DXGMMS2_VIDMM_RANGE_RESIDENCY_REFERENCED 4
#define DXGMMS2_VIDMM_RANGE_MOVABLE 8
#define DXGMMS2_VIDMM_RANGE_IDLE 16
#define TEST_NOW 50000000ULL
#define KeQueryInterruptTime() TEST_NOW
#define DXGMMS2_VIDMM_RANGE_BLOCK_SHIFT 8
#define DXGK_TRACE_PIN_POLICY_UNOBSERVED 0xff
#define D3DDDI_ID_UNINITIALIZED ((ULONG)-1)

typedef int NTSTATUS, LONG;
typedef unsigned ULONG;
typedef size_t SIZE_T;
typedef int DPT_SCOPE;
typedef uint64_t ULONGLONG;
typedef uintptr_t ULONG_PTR;
typedef bool BOOLEAN, *PBOOLEAN;
typedef uint8_t UCHAR;
typedef void VOID;
''' + block_reasons + r'''
typedef struct { ULONGLONG Limit; } DXGMMS2_VIDMM_PRESSURE_V1, *PDXGMMS2_VIDMM_PRESSURE_V1;
typedef struct {
    ULONG Count;
    struct { ULONGLONG Offset, Size; ULONG Kind; } Ranges[4];
} DXGMMS2_VIDMM_LAYOUT_V1, *PDXGMMS2_VIDMM_LAYOUT_V1;
typedef struct list { struct list *Flink; } LIST_ENTRY, *PLIST_ENTRY;
#define CONTAINING_RECORD(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
typedef struct
{
    ULONG SegmentId, Lock;
    LIST_ENTRY AllocationList;
    BOOLEAN Aperture;
    struct { BOOLEAN PopulatedFromSystemMemory; } Flags;
} *PDXGKRNL_SEGMENT;
typedef struct
{
    void *KmdTransactionOwnerThread;
    PDXGKRNL_SEGMENT Segments;
    ULONG SegmentCount;
} DXGKRNL_ADAPTER, *PDXGKRNL_ADAPTER;
typedef struct { ULONG SegmentId; } DXGK_ALLOCATIONLIST;
typedef struct
{
    ULONG Stage, SupportedSegments;
    LONG Epoch;
    DXGMMS2_VIDMM_PRESSURE_V1 Pressure;
} DXGK_TRACE_PIN_FAILURE;
enum { DxgTracePinPageInTransaction, DxgTracePinPageIn };
typedef struct
{
    LIST_ENTRY SegmentEntry;
    ULONGLONG SegmentOffset, Alignment, Size, LastUseTime;
    ULONG SegmentId, SupportedWriteSegmentSet, Handle;
    ULONG Offered, OfferPriority, AllocationPriority;
    ULONG SubmissionResidencyPinCount, ResidencyReferenceCount;
    ULONG UserModeMappingCount, Destroying, PrimaryVidPnSourceId, RedirectionSurfaceHandle;
    void *ResidencyTransactionOwner, *Device, *Resource;
    BOOLEAN Resident;
    BOOLEAN Initializing, PendingPlacement, ExplicitResidencyNotification, AccessedPhysically;
    BOOLEAN PagingContentUncertain, HostApertureMappingUncertain;
    BOOLEAN Unmoveable, Capture, Swizzled, PersistentCpuMapping, ImplicitResidencyReference;
    DXGKRNL_ADAPTER *Adapter;
} DXGKVMM_ALLOCATION, *PDXGKVMM_ALLOCATION;
typedef struct { ULONGLONG Size, Alignment, OwnerCookie; } DXGMMS2_VIDMM_RESERVE_INFO_V1;
typedef struct
{
    void *VidMmHandle;
    NTSTATUS (*SetPlacementState)(void *, ULONG, ULONGLONG, LONG, ULONG);
    NTSTATUS (*BeginReclaim)(void *, ULONG, const DXGMMS2_VIDMM_RESERVE_INFO_V1 *, ULONGLONG *);
    NTSTATUS (*EndReclaim)(void *, ULONG, ULONGLONG, BOOLEAN);
    NTSTATUS (*BeginReclaimWithPressure)(void *, ULONG, const DXGMMS2_VIDMM_RESERVE_INFO_V1 *,
                                       ULONGLONG *, PDXGMMS2_VIDMM_PRESSURE_V1);
    NTSTATUS (*BeginReclaimWithLayout)(void *, ULONG, const DXGMMS2_VIDMM_RESERVE_INFO_V1 *,
                                     ULONGLONG *, PDXGMMS2_VIDMM_PRESSURE_V1, PDXGMMS2_VIDMM_LAYOUT_V1);
} *PDXGMMS2_VIDMM_INTERFACE_V1;

static DXGKVMM_ALLOCATION Victims[2], Outside, Target;
static DXGKRNL_ADAPTER Adapter;
static ULONG DxgkVidMmPolicyLock, References, Saved, Evicted;
static ULONG PlaceAttempts, ReclaimAttempts;
static NTSTATUS SaveStatus, ReserveStatus;
static BOOLEAN Reserved;
static ULONG LayoutCaptures, LayoutFinished;
static DXGMMS2_VIDMM_LAYOUT_V1 Layout;
static UCHAR AfterTransient[RTL_NUMBER_OF(Layout.Ranges)];

static PDXGMMS2_VIDMM_LAYOUT_V1 DxgPresentTraceBeginPinLayout(LONG epoch, UCHAR **after)
{
    assert(epoch == 3 && DxgkVidMmPolicyLock == 1);
    *after = AfterTransient;
    return &Layout;
}
static void DxgPresentTraceEndPinLayout(const DXGMMS2_VIDMM_PRESSURE_V1 *pressure,
                                      ULONG allocation, ULONG segment, ULONGLONG size, ULONGLONG alignment)
{
    assert(DxgkVidMmPolicyLock == 1 && Layout.Count == 4 && pressure->Limit == 4);
    assert(allocation == 0x1234 && segment == 2 && size == 2 && alignment == 1);
    assert(AfterTransient[0] == Dxgmms2VidMmBlockCount);
    assert(AfterTransient[1] == Dxgmms2VidMmBlockNoDevice);
    assert(AfterTransient[2] == DXGK_TRACE_PIN_POLICY_UNOBSERVED);
    assert(AfterTransient[3] == DXGK_TRACE_PIN_POLICY_UNOBSERVED);
    ++LayoutFinished;
}

#define DxgPresentTraceProducerBegin(context, stage) 0
#define DxgPresentTraceProducerEnd(scope, status) ((void)(scope))
#define DxgPresentTraceProducerEndBytes(scope, status, bytes) ((void)(scope))
#define ADAPTER_SEGMENTS(adapter) ((adapter)->Segments)
static void ExAcquireFastMutex(ULONG *lock) { assert((*lock)++ == 0); }
static void ExReleaseFastMutex(ULONG *lock) { assert((*lock)-- == 1); }
#define ExAllocatePoolWithTag(pool, size, tag) malloc(size)
#define ExFreePoolWithTag(ptr, tag) free(ptr)
#define InterlockedCompareExchange(p, n, e) (*(p))
#define InterlockedCompareExchangePointer(p, n, e) (*(p))
#define DxgkSubmissionResidencyPinIsHeld(p) (*(p) != 0)
#define VidMmAllocationSizeForSegment(a, s) 1
static BOOLEAN VidMmAlignUp(ULONGLONG size, ULONGLONG align, ULONGLONG *out)
{
    assert(align == 1);
    *out = size;
    return TRUE;
}
static BOOLEAN DxgkpVidMmTryReferencePhysicalAllocation(PDXGKVMM_ALLOCATION a)
{
    assert(a != &Outside && a->Resident);
    ++References;
    return TRUE;
}
static void DxgkVidMmDereferenceAllocation(PDXGKVMM_ALLOCATION a)
{
    assert(a != &Outside && References-- != 0);
}
static NTSTATUS DxgkpVidMmTryBeginResidencyTransaction(PDXGKVMM_ALLOCATION a, void *owner)
{
    if (a->ResidencyTransactionOwner)
        return STATUS_DEVICE_BUSY;
    a->ResidencyTransactionOwner = owner;
    return STATUS_SUCCESS;
}
static void DxgkpVidMmEndResidencyTransaction(PDXGKVMM_ALLOCATION a, void *owner)
{
    assert(a->ResidencyTransactionOwner == owner);
    a->ResidencyTransactionOwner = NULL;
}
static NTSTATUS DxgkpVidMmPrepareEvictionOwned(PDXGKVMM_ALLOCATION a, PBOOLEAN aperture)
{
    assert(Reserved && References == 2 && Victims[0].Resident && Victims[1].Resident);
    assert(Victims[0].ResidencyTransactionOwner && Victims[1].ResidencyTransactionOwner);
    assert(a == &Victims[Saved]);
    *aperture = FALSE;
    return ++Saved == 2 ? SaveStatus : STATUS_SUCCESS;
}
static void DxgkpVidMmCommitPreparedEvictionOwned(PDXGKVMM_ALLOCATION a)
{
    assert(Saved == 2 && SaveStatus == STATUS_SUCCESS && a == &Victims[Evicted]);
    ++Evicted;
    a->Resident = FALSE;
}
static void DxgkpVidMmCompleteOfferedEvictionOwned(PDXGKVMM_ALLOCATION a) { assert(!a->Resident); }
static void DxgkpVidMmPublishPlacement(PDXGKRNL_SEGMENT s, PDXGKVMM_ALLOCATION a, ULONGLONG offset)
{
    assert(s->SegmentId == 2 && offset == 0 && !Reserved && Evicted == 2 && a == &Target);
    a->Resident = TRUE;
}
static NTSTATUS SetState(void *ctx, ULONG seg, ULONGLONG cookie, LONG priority, ULONG flags)
{
    DXGKVMM_ALLOCATION *a = (DXGKVMM_ALLOCATION *)(ULONG_PTR)cookie;

    /* One victim is exactly one second old, everything else is newer. */
    assert(((flags & DXGMMS2_VIDMM_RANGE_IDLE) != 0) == (a == &Victims[1]));
    flags &= ~DXGMMS2_VIDMM_RANGE_IDLE;
    if (a->SubmissionResidencyPinCount)
        assert(flags == (DXGMMS2_VIDMM_RANGE_PINNED |
                         (Dxgmms2VidMmBlockSubmission << DXGMMS2_VIDMM_RANGE_BLOCK_SHIFT)));
    else if (a->ResidencyTransactionOwner)
        assert(flags == (DXGMMS2_VIDMM_RANGE_PINNED |
                         (Dxgmms2VidMmBlockTransaction << DXGMMS2_VIDMM_RANGE_BLOCK_SHIFT)));
    else if (!a->Device)
        assert(flags == (Dxgmms2VidMmBlockNoDevice << DXGMMS2_VIDMM_RANGE_BLOCK_SHIFT));
    else if (!a->Resource)
        assert(flags == (Dxgmms2VidMmBlockNoResource << DXGMMS2_VIDMM_RANGE_BLOCK_SHIFT));
    else
        assert(flags == DXGMMS2_VIDMM_RANGE_MOVABLE);
    return STATUS_SUCCESS;
}
static NTSTATUS Begin(void *ctx, ULONG seg, const DXGMMS2_VIDMM_RESERVE_INFO_V1 *info, ULONGLONG *out)
{
    assert(!Reserved && seg == 1 && info->Size == 2);
    ++ReclaimAttempts;
    Reserved = NT_SUCCESS(ReserveStatus);
    *out = 0;
    return ReserveStatus;
}
static NTSTATUS BeginWithPressure(void *ctx, ULONG seg, const DXGMMS2_VIDMM_RESERVE_INFO_V1 *info,
                                 ULONGLONG *out, PDXGMMS2_VIDMM_PRESSURE_V1 pressure)
{
    assert(pressure->Limit == 0);
    pressure->Limit = ReserveStatus == STATUS_NO_MEMORY ? 4 : 0;
    return Begin(ctx, seg, info, out);
}
static NTSTATUS BeginWithLayout(void *ctx, ULONG seg, const DXGMMS2_VIDMM_RESERVE_INFO_V1 *info,
                                ULONGLONG *out, PDXGMMS2_VIDMM_PRESSURE_V1 pressure,
                                PDXGMMS2_VIDMM_LAYOUT_V1 layout)
{
    assert(layout == &Layout);
    *layout = (DXGMMS2_VIDMM_LAYOUT_V1){ .Count = 4, .Ranges = {
        {0, 1, Dxgmms2VidMmBlockSubmission}, {1, 1, Dxgmms2VidMmBlockTransaction},
        {2, 1, Dxgmms2VidMmBlockNoResource}, {3, 1, Dxgmms2VidMmBlockSubmission}
    }};
    ++LayoutCaptures;
    return BeginWithPressure(ctx, seg, info, out, pressure);
}
static NTSTATUS End(void *ctx, ULONG seg, ULONGLONG cookie, BOOLEAN commit)
{
    assert(Reserved && seg == 1 && cookie == (ULONG_PTR)&Target);
    assert(commit ? Evicted == 2 : Evicted == 0);
    Reserved = FALSE;
    return STATUS_SUCCESS;
}
static void *PsGetCurrentThread(void) { return &Outside; }
static NTSTATUS DxgkVidMmTryPlaceInSegment(PDXGKRNL_SEGMENT s, PDXGKVMM_ALLOCATION a)
{
    assert(a == &Target && !Reserved && !References);
    ++PlaceAttempts;
    return STATUS_NO_MEMORY;
}
static PDXGMMS2_VIDMM_INTERFACE_V1 DxgkpVidMmOwner(DXGKRNL_ADAPTER *a)
{
    static typeof(*((PDXGMMS2_VIDMM_INTERFACE_V1)0)) mm = {
        NULL, SetState, Begin, End, BeginWithPressure, BeginWithLayout
    };
    assert(a == &Adapter);
    return &mm;
}
static void DxgkpVidMmInitializePlacementInfo(PDXGKRNL_SEGMENT s, PDXGKVMM_ALLOCATION a,
                                             DXGMMS2_VIDMM_RESERVE_INFO_V1 *info)
{
    *info = (DXGMMS2_VIDMM_RESERVE_INFO_V1){ 2, 1, (ULONG_PTR)a };
}

static BOOLEAN PeerPageIn;
static ULONG Restores;
static int KeGetCurrentIrql(void) { return PASSIVE_LEVEL; }
#define VidMmSegmentIsAperture(segment) ((segment)->Aperture)
static NTSTATUS DxgkpVidMmBeginReferencedResidencyTransaction(PDXGKVMM_ALLOCATION a, void *owner)
{
    assert(a == &Target && !a->Resident);
    /* Another pager finished between observing nonresidency and acquiring ownership. */
    a->Resident = PeerPageIn;
    return DxgkpVidMmTryBeginResidencyTransaction(a, owner);
}
static NTSTATUS DxgkpVidMmMakeResidentOwned(PDXGKVMM_ALLOCATION a, PDXGKRNL_ADAPTER adapter,
                                           BOOLEAN defer, PBOOLEAN aperture, DXGK_TRACE_PIN_FAILURE *failure)
{
    assert(!a->Resident && a->ResidencyTransactionOwner && !defer);
    a->Resident = TRUE;
    ++Restores;
    return STATUS_SUCCESS;
}
static NTSTATUS DxgkpVidMmPinSubmissionPlacement(PDXGKVMM_ALLOCATION a, PDXGKRNL_ADAPTER adapter,
                                                 DXGK_ALLOCATIONLIST *entry, BOOLEAN dirty,
                                                 DXGK_TRACE_PIN_FAILURE *failure)
{
    assert(a->Resident && a->ResidencyTransactionOwner && dirty);
    ++a->SubmissionResidencyPinCount;
    entry->SegmentId = a->SegmentId;
    return STATUS_SUCCESS;
}
'''

harness = r'''
static void Test(NTSTATUS reserve, BOOLEAN contend, NTSTATUS save, NTSTATUS expected,
                 BOOLEAN other, BOOLEAN traceRam)
{
    typeof(*((PDXGKRNL_SEGMENT)0)) seg = { .SegmentId = 2 };
    BOOLEAN tryOther = !other;
    BOOLEAN placed = NT_SUCCESS(expected);
    DXGK_TRACE_PIN_FAILURE failure = { .Epoch = 3, .Pressure = { .Limit = 42 } };

    seg.Flags.PopulatedFromSystemMemory = traceRam;
    seg.AllocationList.Flink = &Victims[0].SegmentEntry;
    const DXGKVMM_ALLOCATION candidate = {
        .Alignment = 1, .LastUseTime = TEST_NOW - 10000000 + 1, .Resident = TRUE, .AccessedPhysically = TRUE,
        .PrimaryVidPnSourceId = D3DDDI_ID_UNINITIALIZED, .Device = &Adapter, .Resource = &Adapter
    };
    Victims[0] = Victims[1] = Outside = candidate;
    Victims[0].SegmentEntry.Flink = &Victims[1].SegmentEntry;
    Victims[1].SegmentEntry.Flink = &Outside.SegmentEntry;
    Victims[1].SegmentOffset = 1;
    Victims[1].LastUseTime--;
    Outside.LastUseTime = TEST_NOW + 1; /* Used after the plan read the clock. */
    Outside.SegmentEntry.Flink = &seg.AllocationList;
    Outside.SegmentOffset = 2;
    if (reserve == STATUS_NO_MEMORY)
    {
        Victims[1].Device = Victims[1].Resource = NULL;
        Outside.Resource = NULL;
    }
    if (traceRam)
        Victims[0].SubmissionResidencyPinCount = 1;
    if (contend || traceRam)
        Victims[1].ResidencyTransactionOwner = &Outside;
    Target = (DXGKVMM_ALLOCATION){ .Adapter = &Adapter, .Handle = 0x1234 };
    ReserveStatus = reserve;
    SaveStatus = save;
    Saved = Evicted = PlaceAttempts = ReclaimAttempts = 0;
    LayoutCaptures = LayoutFinished = 0;

    assert(DxgkpVidMmPlaceWithPhysicalEviction(&seg, &Target, &tryOther, &failure) == expected);
    assert(failure.Pressure.Limit == (reserve == STATUS_NO_MEMORY ? 4 : 0));
    assert(LayoutCaptures == (ULONG)traceRam && LayoutFinished == LayoutCaptures);
    assert(PlaceAttempts == (contend ? 2 : 1) && ReclaimAttempts == PlaceAttempts);
    assert(tryOther == other && Target.Resident == placed);
    assert(Victims[0].Resident == !placed && Victims[1].Resident == !placed && Outside.Resident);
    assert(!Reserved && References == 0 && seg.Lock == 0 && DxgkVidMmPolicyLock == 0);
    assert(!Victims[0].ResidencyTransactionOwner);
    assert(Victims[1].ResidencyTransactionOwner == ((contend || traceRam) ? &Outside : NULL));
    assert(Saved == (reserve == STATUS_SUCCESS && !contend ? 2 : 0));
}

static void TestPageIn(BOOLEAN peer, BOOLEAN aperture)
{
    typeof(*((PDXGKRNL_SEGMENT)0)) segment = { .SegmentId = 1, .Aperture = aperture };
    DXGK_ALLOCATIONLIST entry = {0};
    BOOLEAN pinned = FALSE;

    Adapter.Segments = &segment;
    Adapter.SegmentCount = 1;
    Target = (DXGKVMM_ALLOCATION){
        .Adapter = &Adapter, .Device = &Adapter, .Resource = &Adapter,
        .SegmentId = 1, .AccessedPhysically = TRUE,
        .PrimaryVidPnSourceId = D3DDDI_ID_UNINITIALIZED
    };
    PeerPageIn = peer;
    Restores = 0;
    assert(DxgkpVidMmPageInForSubmission(&Target, &Adapter, &entry, TRUE, &pinned, NULL) ==
           STATUS_SUCCESS);
    assert(!Target.ResidencyTransactionOwner && Target.Resident);
    assert(Restores == (peer ? 0u : 1u));
    if (aperture)
    {
        assert(!pinned && Target.SubmissionResidencyPinCount == 0 && entry.SegmentId == 0);
        return;
    }

    /* Reclaim can run as soon as the page-in transaction wakes waiters. */
    assert(DxgkpVidMmPhysicalEvictionBlock(&Target, Target.AllocationPriority, FALSE) ==
           Dxgmms2VidMmBlockSubmission);
    assert(pinned && Target.SubmissionResidencyPinCount == 1 && entry.SegmentId == 1);
}

int main(void)
{
    Test(STATUS_NO_MEMORY, FALSE, STATUS_SUCCESS, STATUS_NO_MEMORY, TRUE, FALSE);
    Test(STATUS_NO_MEMORY, FALSE, STATUS_SUCCESS, STATUS_NO_MEMORY, TRUE, TRUE);
    Test(STATUS_SUCCESS, TRUE, STATUS_SUCCESS, STATUS_DEVICE_BUSY, TRUE, FALSE);
    Test(STATUS_SUCCESS, FALSE, STATUS_NO_MEMORY, STATUS_NO_MEMORY, FALSE, FALSE);
    Test(STATUS_SUCCESS, FALSE, STATUS_DEVICE_BUSY, STATUS_DEVICE_BUSY, FALSE, FALSE);
    Test(STATUS_SUCCESS, FALSE, STATUS_IO_TIMEOUT, STATUS_IO_TIMEOUT, FALSE, FALSE);
    Test(STATUS_SUCCESS, FALSE, STATUS_SUCCESS, STATUS_SUCCESS, FALSE, FALSE);
    TestPageIn(FALSE, FALSE);
    TestPageIn(TRUE, FALSE);
    TestPageIn(TRUE, TRUE);
    return 0;
}
'''

def extract(name, result='NTSTATUS'):
    match = re.search(rf'(?ms)^static {result}\n{name}\(.*?^\}}\n', source)
    if not match:
        raise RuntimeError(f'Could not extract {name}')
    return match[0]


resident_source = extract('DxgkpVidMmMakeResidentOwned')
if '!Adapter->GpuMmuCapsValid' in resident_source:
    raise RuntimeError('physically accessed allocations must retain multi-victim '
                       'reclaim when GPU MMU caps are present')

idle_age = re.search(r'^#define DXGKP_VIDMM_IDLE_AGE .*$', source, re.M)[0] + '\n'
if not re.search(r'(?s)DxgkVidMmReleaseSubmissionResidencyPin\([^)]*\)\n\{[^}]*'
                 r'LastUseTime = KeQueryInterruptTime\(\);\s*'
                 r'Released = DxgkSubmissionResidencyPinRelease', source):
    raise RuntimeError('last use must be recorded before the submission pin is dropped')

with tempfile.TemporaryDirectory() as directory:
    test = pathlib.Path(directory) / 'test.c'
    binary = test.with_suffix('')
    test.write_text(fixture + idle_age + extract('DxgkpVidMmPhysicalEvictionBlock', 'DXGMMS2_VIDMM_BLOCK_REASON') +
                    extract('DxgkpVidMmAnnotatePinLayout', 'VOID') +
                    extract('DxgkpVidMmEvictPhysicalVictims') +
                    extract('DxgkpVidMmApplyPhysicalEvictionPlan') +
                    extract('DxgkpVidMmPlaceWithPhysicalEviction') +
                    extract('DxgkpVidMmPageInForSubmission') + harness)
    subprocess.run([args.cc, '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-parameter', '-o', str(binary), str(test)], check=True)
    subprocess.run([str(binary)], cwd=directory, check=True)
