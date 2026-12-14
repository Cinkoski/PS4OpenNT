#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fault-injection tests for the production Present GPUVA lifetime code."""
import argparse
import pathlib
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True, type=pathlib.Path)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
directory = args.root / 'drivers/directx/dxgkrnl'
gpuva = (directory / 'gpuva.c').read_text()
vidmm = (directory / 'vidmm.c').read_text()
header = (directory / 'dxgkrnl_private.h').read_text()


def extract(source, name):
    match = re.search(r'(?ms)^(?:static )?\w+\n' + name + r'\(.*?^\}\n', source)
    if not match:
        raise RuntimeError(name + ' not found')
    return match.group(0)


def structure(source, name):
    return re.search(r'(?ms)^typedef (?:struct|enum) _' + name + r'\b.*?^\}.*?;\n', source).group(0)


program = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define REACTOS_WDDM_TARGET_LEVEL 2000
#define _In_
#define _In_opt_
#define _Inout_
#define _Out_
#define VOID void
#define CONST const
#define TRUE 1
#define FALSE 0
#define GPUVA_PAGE_MASK 0xfff
#define GPUVA_RESERVATION_ALIGNMENT 0x1000
#define GPUVA_START_ADDRESS 0x1000
#define GPUVA_MAX_PROCESS_RANGES 16
#define TAG_DXGK_GPUVA 0
#define TAG_DXGK_GPUVA_PIN 0
#define TAG_VIDMM_ALLOC 0
#define Executive 0
#define KernelMode 0
#define MAXULONG UINT32_MAX
#define MAXLONG INT32_MAX
#define PAGED_CODE()
#define ASSERT assert
#define NT_SUCCESS(x) ((x) >= 0)
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define DXGKRNL_WARN(...) ((void)0)
#define DPRINT1(...) ((void)0)
#define min(a,b) ((a) < (b) ? (a) : (b))
#define CONTAINING_RECORD(p,t,f) ((t *)((char *)(p) - offsetof(t, f)))

typedef int LONG, BOOLEAN, NTSTATUS, FAST_MUTEX;
typedef unsigned int ULONG, UINT, D3DKMT_HANDLE;
typedef uintptr_t ULONG_PTR;
typedef uint64_t ULONGLONG, UINT64, D3DGPU_VIRTUAL_ADDRESS;
typedef void *HANDLE, *PVOID;
typedef int64_t LARGE_INTEGER;
enum { STATUS_SUCCESS, STATUS_PENDING, STATUS_IO_TIMEOUT = -1,
       STATUS_INVALID_PARAMETER = -2, STATUS_INTERNAL_ERROR = -3,
       STATUS_DEVICE_BUSY = -4, STATUS_INTEGER_OVERFLOW = -5,
       STATUS_QUOTA_EXCEEDED = -6, STATUS_DEVICE_NOT_READY = -7,
       STATUS_NOT_SUPPORTED = -8, STATUS_INSUFFICIENT_RESOURCES = -9,
       STATUS_DELETE_PENDING = -10, STATUS_NO_MEMORY = -11,
       STATUS_INVALID_HANDLE = -12, STATUS_INVALID_DEVICE_STATE = -13,
       STATUS_TIMEOUT = 2 };
enum { DxgkPagingOpUpdatePageTable, DxgkPagingOpFlushTlb };
typedef struct ent { struct ent *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef union {
    uint64_t Value;
    struct { unsigned Write:1, Execute:1, Zero:1, NoAccess:1, SystemUseOnly:1; };
} D3DDDIGPUVIRTUALADDRESS_PROTECTION_TYPE;
typedef struct {
    BOOLEAN MiniportDeviceStopped;
    LONG VidMmPlacementHoldCount;
} DXGKRNL_ADAPTER, *PDXGKRNL_ADAPTER;
typedef struct {
    PDXGKRNL_ADAPTER Adapter;
    LIST_ENTRY GpuVaRangeList, GpuVaPinList;
    FAST_MUTEX GpuVaLock;
    ULONG GpuVaRangeCount;
    ULONGLONG GpuVaTotalReserved, GpuVaTotalMapped, GpuVaDetachSequence;
    BOOLEAN MiniportProcessCreated;
} DXGKRNL_PROCESS, *PDXGKRNL_PROCESS;
typedef struct {
    PDXGKRNL_ADAPTER Adapter;
    PDXGKRNL_PROCESS ProcessRecord;
} DXGKRNL_DEVICE, *PDXGKRNL_DEVICE;
typedef struct TestAllocation {
    PDXGKRNL_ADAPTER Adapter;
    PDXGKRNL_DEVICE Device;
    HANDLE MiniportDeviceHandle;
    D3DKMT_HANDLE Handle;
    ULONGLONG Size;
    D3DGPU_VIRTUAL_ADDRESS CreationGpuVirtualAddress;
    FAST_MUTEX ResidencyLock;
    PVOID ResidencyTransactionOwner;
    struct TestAllocation *BackingAllocation;
    LONG ContextAllocation, Destroying, ReferenceCount, LogicalCount,
         GpuVaMappingPinCount, SubmissionResidencyPinCount;
} DXGKVMM_ALLOCATION, *PDXGKVMM_ALLOCATION;
typedef struct {
    BOOLEAN GpuVaDetachMayStillOwnBindings;
    PDXGKRNL_ADAPTER Adapter;
    ULONG AllocationCount;
    PDXGKVMM_ALLOCATION Allocations[2];
} DXGKVMM_DESTROY_BATCH, *PDXGKVMM_DESTROY_BATCH;

static void InitializeListHead(PLIST_ENTRY Head) { Head->Flink = Head->Blink = Head; }
static BOOLEAN IsListEmpty(PLIST_ENTRY Head) { return Head->Flink == Head; }
static void InsertHeadList(PLIST_ENTRY Head, PLIST_ENTRY Entry)
{
    Entry->Flink = Head->Flink; Entry->Blink = Head;
    Head->Flink->Blink = Entry; Head->Flink = Entry;
}
static void InsertTailList(PLIST_ENTRY Head, PLIST_ENTRY Entry) { InsertHeadList(Head->Blink, Entry); }
static void RemoveEntryList(PLIST_ENTRY Entry)
{
    Entry->Blink->Flink = Entry->Flink; Entry->Flink->Blink = Entry->Blink;
}
static PLIST_ENTRY RemoveHeadList(PLIST_ENTRY Head)
{
    PLIST_ENTRY Entry = Head->Flink; RemoveEntryList(Entry); return Entry;
}
static void ExAcquireFastMutex(FAST_MUTEX *Lock) { assert((*Lock)++ == 0); }
static void ExReleaseFastMutex(FAST_MUTEX *Lock) { assert((*Lock)-- == 1); }
static NTSTATUS KeWaitForSingleObject(FAST_MUTEX *Lock, int Reason, int Mode, BOOLEAN Alertable,
    LARGE_INTEGER *Timeout)
{
    assert(*Timeout == 0);
    if (*Lock)
        return STATUS_TIMEOUT;
    ExAcquireFastMutex(Lock);
    return STATUS_SUCCESS;
}
static void KeReleaseMutex(FAST_MUTEX *Lock, BOOLEAN Wait) { ExReleaseFastMutex(Lock); }
static LONG InterlockedCompareExchange(volatile LONG *p, LONG Value, LONG Expected)
{
    LONG Previous = *p;
    if (Previous == Expected) *p = Value;
    return Previous;
}
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static LONG InterlockedDecrement(volatile LONG *p) { return --*p; }
static BOOLEAN DxgkSubmissionResidencyPinTryAcquire(volatile LONG *Count)
{
    if (*Count == MAXLONG)
        return FALSE;
    ++*Count;
    return TRUE;
}
static void KeMemoryBarrier(void) {}
static ULONGLONG KeQueryInterruptTime(void) { return 0; }
static void DxgkGpuVaRecordEvent(char Event, ULONGLONG Address, ULONGLONG Size, ULONG Handle) {}
static void ExFreePoolWithTag(void *Ptr, ULONG Tag) { free(Ptr); }
#define ExAllocatePoolWithTag(Pool, Size, Tag) malloc(Size)
#define GpuVaAddressSpaceEnd(Process) 0x20000
#define DxgkGpuVaCpuUpdatable(Adapter) TRUE
static BOOLEAN DxgkGpuVaPageTableReady(PDXGKRNL_ADAPTER Adapter, PDXGKRNL_PROCESS Process) { return TRUE; }

static DXGKVMM_ALLOCATION Logical, Alias, Physical, Commands;
static NTSTATUS WriteStatus, ClearStatus, FlushStatus, ProcessDetachStatus;
static ULONG ClearCalls, FlushCalls;
static BOOLEAN CheckDuringFlush, CommandQuarantined;
static D3DGPU_VIRTUAL_ADDRESS FlushAddress;
static D3DGPU_VIRTUAL_ADDRESS ClearFailAddress;
static ULONGLONG FlushSize;
static BOOLEAN DxgkPagingOperationSupported(PDXGKRNL_ADAPTER Adapter, int Operation) { return TRUE; }

static NTSTATUS DxgkVidMmAcquireGpuVaBindingReferences(HANDLE Handle, PDXGKRNL_ADAPTER Adapter,
    PDXGKRNL_PROCESS Process, PDXGKVMM_ALLOCATION *OutLogical, PDXGKVMM_ALLOCATION *OutPhysical)
{
    if ((ULONG_PTR)Handle == Logical.Handle)
        *OutLogical = &Logical, *OutPhysical = &Physical;
    else if ((ULONG_PTR)Handle == Alias.Handle)
        *OutLogical = &Alias, *OutPhysical = &Physical;
    else if ((ULONG_PTR)Handle == Commands.Handle)
        *OutLogical = *OutPhysical = &Commands;
    else
        return STATUS_INVALID_HANDLE;
    (*OutLogical)->LogicalCount++;
    (*OutPhysical)->ReferenceCount++;
    return STATUS_SUCCESS;
}
static void DxgkVidMmDereferenceLogicalAllocation(PDXGKVMM_ALLOCATION Allocation) { assert(Allocation->LogicalCount-- > 0); }
static void DxgkVidMmDereferenceAllocation(PDXGKVMM_ALLOCATION Allocation) { assert(Allocation->ReferenceCount-- > 0); }
static NTSTATUS DxgkVidMmAcquireSubmissionResidencyPinEx(PDXGKVMM_ALLOCATION Allocation,
    PDXGKRNL_ADAPTER Adapter, void *Out, BOOLEAN CpuDirty)
{
    Allocation->SubmissionResidencyPinCount++;
    return STATUS_SUCCESS;
}
static void DxgkVidMmReleaseSubmissionResidencyPin(PDXGKVMM_ALLOCATION Allocation)
{
    assert(Allocation->SubmissionResidencyPinCount-- > 0);
}
static NTSTATUS GpuVaFreePageTables(PDXGKRNL_PROCESS Process, BOOLEAN Stopped) { return ProcessDetachStatus; }
static NTSTATUS GpuVaEnsureRootPageTable(PDXGKRNL_PROCESS Process) { return STATUS_SUCCESS; }
static BOOLEAN GpuVaGetRangeEnd(ULONGLONG Address, ULONGLONG Size, ULONGLONG *End)
{
    if (Size == 0 || Size > UINT64_MAX - Address) return FALSE;
    *End = Address + Size; return TRUE;
}
static BOOLEAN GpuVaRangesOverlap(ULONGLONG A, ULONGLONG ASize, ULONGLONG B, ULONGLONG BSize)
{
    return A < B + BSize && B < A + ASize;
}
static NTSTATUS GpuVaClearPteSpan(PDXGKRNL_PROCESS Process, ULONGLONG Address, ULONGLONG Size)
{
    assert(Process->GpuVaLock && !Process->Adapter->MiniportDeviceStopped);
    ClearCalls++;
    return ClearFailAddress == 0 || Address == ClearFailAddress ? ClearStatus : STATUS_SUCCESS;
}
static PVOID DxgkGpuVaCoreOrphanOwner(PVOID Logical, BOOLEAN Context, PVOID Device, PVOID Process)
{
    return Context ? Logical : Device ? Device : Process;
}
static BOOLEAN DxgkGpuVaCoreOrphanReleasable(BOOLEAN MapAllocated, BOOLEAN Mapped,
    BOOLEAN SystemUseOnly, PVOID OrphanOwner, PVOID SweepOwner, ULONGLONG OrphanAge)
{
    return MapAllocated && !Mapped && !SystemUseOnly && OrphanOwner && OrphanOwner == SweepOwner;
}
static void GpuVaReleaseMapReservations(PDXGKRNL_PROCESS Process, PVOID Owner);
static void DxgkDereferenceDevice(PDXGKRNL_DEVICE Device) {}
static void DxgkpVidMmFreeDestroyBatch(PDXGKVMM_DESTROY_BATCH Batch) {}
static NTSTATUS DxgkpVidMmActivateUnpublishedDestroyBatch(PDXGKVMM_DESTROY_BATCH Batch,
    PDXGKVMM_ALLOCATION *Allocation, PVOID Resource, PVOID Open, PVOID Group,
    NTSTATUS Status, BOOLEAN Track, BOOLEAN Quarantine)
{
    assert(Batch->GpuVaDetachMayStillOwnBindings == Quarantine);
    CommandQuarantined = Quarantine;
    return STATUS_SUCCESS;
}
'''

for name in ('DXGKRNL_GPUVA_STATE', 'DXGKRNL_GPUVA_BINDING', 'DXGKRNL_GPUVA_RANGE', 'DXGKRNL_GPUVA_PIN'):
    program += structure(header, name)
program += structure(vidmm, 'DXGKVMM_VIRTUAL_DMA_BACKING')
program += extract(vidmm, 'DxgkVidMmTryPinGpuVaDetach')
for name in ('GpuVaAllocRange', 'GpuVaCreateBinding', 'GpuVaReferenceBinding',
             'GpuVaDereferenceBinding', 'GpuVaPinBindingForDetach', 'GpuVaFreeRange', 'GpuVaFindOverlapping',
             'GpuVaInsertRange', 'GpuVaFreeList', 'GpuVaMoveList', 'GpuVaCloneRange',
             'GpuVaCloneList', 'GpuVaCountList', 'GpuVaGetReservationForRange',
             'GpuVaPinAcquire', 'GpuVaPinRelease', 'GpuVaPinFreeAll', 'GpuVaRangeHasPin', 'GpuVaRangeIsPinned',
             'DxgkpGpuVaUnpinRange', 'DxgkGpuVaUnpinRange', 'DxgkGpuVaUnpinTrackedRange',
             'GpuVaSplitRangeAt', 'GpuVaRetireDetachedBindings', 'DxgkGpuVaRetireStoppedBindings',
             'GpuVaFindPrivateDmaRange'):
    program += extract(gpuva, name)

program += r'''
static ULONGLONG GpuVaFindUserRegion(PDXGKRNL_PROCESS Process, ULONGLONG Start, ULONGLONG End,
    ULONGLONG Size, ULONGLONG Align)
{
    for (; Start < End && Size <= End - Start; Start += Align)
        if (GpuVaFindOverlapping(Process, Start, Size) == NULL)
            return Start;
    return 0;
}
static NTSTATUS GpuVaWritePteSpan(PDXGKRNL_PROCESS Process, ULONGLONG Address, ULONGLONG Size,
    PDXGKVMM_ALLOCATION Allocation, ULONGLONG Offset, D3DDDIGPUVIRTUALADDRESS_PROTECTION_TYPE Protection)
{
    PDXGKRNL_GPUVA_RANGE Range = GpuVaFindOverlapping(Process, Address, Size);
    assert(Process->GpuVaLock && Range && Range->Binding->BackingAllocation == Allocation);
    assert(Range->State == GpuVaStateRetiring && Range->PrivateDma && Protection.SystemUseOnly);
    return WriteStatus;
}
NTSTATUS DxgkGpuVaFree(PDXGKRNL_PROCESS Process, ULONGLONG Address, ULONGLONG Size);
static NTSTATUS DxgkGpuVaFlushPageTableUpdates(PDXGKRNL_PROCESS Process)
{
    assert(!Process->GpuVaLock);
    FlushCalls++;
    if (CheckDuringFlush)
    {
        PDXGKRNL_GPUVA_RANGE Range = GpuVaFindOverlapping(Process, FlushAddress, FlushSize);
        ULONGLONG Base, Size;
        assert(Range && Range->State == GpuVaStateRetiring && Range->Binding);
        assert(!GpuVaGetReservationForRange(&Process->GpuVaRangeList, FlushAddress, FlushSize, FALSE, &Base, &Size));
        assert(DxgkGpuVaFree(Process, FlushAddress, FlushSize) == STATUS_DEVICE_BUSY);
        assert(GpuVaFindUserRegion(Process, FlushAddress, FlushAddress + FlushSize, FlushSize, 0x1000) == 0);
    }
    if (FlushStatus == STATUS_SUCCESS)
        GpuVaRetireDetachedBindings(Process, Process->GpuVaDetachSequence, FALSE);
    return FlushStatus;
}
static NTSTATUS DxgkGpuVaFlushPageTableUpdatesForDeviceNoResetWait(PDXGKRNL_PROCESS Process, PDXGKRNL_DEVICE Device)
{
    return DxgkGpuVaFlushPageTableUpdates(Process);
}
'''
for name in ('GpuVaFreeReservation', 'DxgkGpuVaFree', 'DxgkGpuVaFreePrivateDma',
             'DxgkGpuVaAbandonPrivateDma', 'GpuVaRetryAbandonedPrivateDma',
             'DxgkGpuVaMapPrivateDma', 'GpuVaReleaseMapReservations', 'DxgkGpuVaInvalidateAllocation',
             'GpuVaPresentMappingMatches', 'DxgkGpuVaPinPresentMapping',
             'DxgkGpuVaPinPrivatePresentMapping', 'DxgkGpuVaReleaseProcessAddressSpace'):
    program += extract(gpuva, name)
for name in ('DxgkVidMmUnpinVirtualDmaBufferMappings', 'DxgkpVidMmFreeVirtualDmaBufferMapping',
             'DxgkVidMmResetVirtualDmaBufferMappings', 'DxgkVidMmFreeVirtualDmaBufferBacking',
             'DxgkVidMmMapVirtualPresentAllocation', 'DxgkpVidMmStageDestroyGpuVa'):
    program += extract(vidmm, name)

program += r'''
static DXGKRNL_ADAPTER Adapter;
static DXGKRNL_PROCESS Process;
static DXGKRNL_DEVICE Device = { &Adapter, &Process };

static void Reset(void)
{
    memset(&Adapter, 0, sizeof(Adapter));
    memset(&Process, 0, sizeof(Process));
    Process.Adapter = &Adapter;
    InitializeListHead(&Process.GpuVaRangeList);
    InitializeListHead(&Process.GpuVaPinList);
    Logical = (DXGKVMM_ALLOCATION){ .Handle = 1, .Device = &Device };
    Alias = (DXGKVMM_ALLOCATION){ .Handle = 3, .Device = &Device };
    Physical = (DXGKVMM_ALLOCATION){ .Size = 0x1000, .Adapter = &Adapter };
    Commands = (DXGKVMM_ALLOCATION){ .Handle = 2, .Size = 0x1000, .Device = &Device, .Adapter = &Adapter };
    ClearCalls = FlushCalls = 0;
    ClearFailAddress = 0;
    ClearStatus = FlushStatus = WriteStatus = ProcessDetachStatus = STATUS_SUCCESS;
    CheckDuringFlush = CommandQuarantined = FALSE;
}

static PDXGKRNL_GPUVA_RANGE MakePublic(ULONGLONG Base, ULONGLONG Size, PDXGKVMM_ALLOCATION Owner)
{
    PDXGKRNL_GPUVA_RANGE Range = GpuVaAllocRange();
    assert(Range);
    assert(GpuVaCreateBinding(&Adapter, &Process, Owner->Handle, &Range->Binding) == STATUS_SUCCESS);
    Range->State = GpuVaStateMapped;
    Range->GpuVirtualAddress = Range->ReservationBase = Base;
    Range->SizeInBytes = Range->ReservationSize = Size;
    Range->hAllocation = (HANDLE)(ULONG_PTR)Owner->Handle;
    GpuVaInsertRange(&Process, Range);
    Process.GpuVaRangeCount++;
    Process.GpuVaTotalReserved += Size;
    Process.GpuVaTotalMapped += Size;
    return Range;
}

int main(void)
{
    ULONGLONG Address, Base, Size, FirstSequence;
    PDXGKRNL_GPUVA_RANGE Range;
    DXGKVMM_VIRTUAL_DMA_BACKING Backing;
    PDXGKVMM_VIRTUAL_DMA_BACKING Final;
    DXGKVMM_DESTROY_BATCH Batch;
    ULONGLONG CommandAddress;

    Reset();
    MakePublic(0x2000, 0x3000, &Logical);
    ClearStatus = STATUS_IO_TIMEOUT;
    assert(DxgkGpuVaFree(&Process, 0x3000, 0x1000) == STATUS_IO_TIMEOUT && FlushCalls == 0);
    assert(Process.GpuVaRangeCount == 3 && Process.GpuVaTotalReserved == 0x3000);
    Range = GpuVaFindOverlapping(&Process, 0x3000, 0x1000);
    assert(Range->State == GpuVaStateRetiring && Range->Binding && !Range->DetachSequence);
    ClearStatus = STATUS_SUCCESS;
    FlushStatus = STATUS_PENDING;
    CheckDuringFlush = TRUE;
    FlushAddress = 0x3000; FlushSize = 0x1000;
    assert(DxgkGpuVaFree(&Process, 0x3000, 0x1000) == STATUS_DEVICE_NOT_READY);
    assert(Process.GpuVaTotalReserved == 0x3000 && Process.GpuVaTotalMapped == 0x2000);
    FlushStatus = STATUS_SUCCESS;
    assert(DxgkGpuVaFree(&Process, 0x3000, 0x1000) == STATUS_SUCCESS);
    assert(Process.GpuVaRangeCount == 2 && Process.GpuVaTotalReserved == 0x2000 && Physical.ReferenceCount == 1);
    assert(GpuVaFindOverlapping(&Process, 0x3000, 0x1000) == NULL);
    assert(GpuVaFindOverlapping(&Process, 0x4000, 0x1000)->AllocationOffset == 0x2000);
    assert(DxgkGpuVaReleaseProcessAddressSpace(&Process, FALSE) == STATUS_SUCCESS && !Physical.ReferenceCount);

    Reset();
    Backing = (DXGKVMM_VIRTUAL_DMA_BACKING){ .Device = &Device };
    WriteStatus = STATUS_IO_TIMEOUT;
    FlushStatus = STATUS_IO_TIMEOUT;
    assert(DxgkVidMmMapVirtualPresentAllocation(&Backing, &Logical, &Physical, NULL, TRUE, &Address) == STATUS_IO_TIMEOUT);
    assert(!Address && Backing.DataMappingCount == 1 && Backing.DataMappings[0].Retiring);
    Address = Backing.DataMappings[0].Address;
    Range = GpuVaFindOverlapping(&Process, Address, Physical.Size);
    assert(Range && Range->PrivateDmaOwner == &Backing && Range->Binding->LogicalAllocation == &Logical);
    assert(Physical.ReferenceCount == 1 && Physical.SubmissionResidencyPinCount == 1 && Logical.LogicalCount == 1);
    assert(DxgkGpuVaFree(&Process, Address, Physical.Size) == STATUS_INVALID_PARAMETER);
    assert(DxgkGpuVaFreePrivateDma(&Device, &Process, Address, Physical.Size) == STATUS_INVALID_PARAMETER);
    assert(!GpuVaGetReservationForRange(&Process.GpuVaRangeList, Address, Physical.Size, FALSE, &Base, &Size));
    assert(!DxgkGpuVaPinPrivatePresentMapping(&Device, &Backing, Address, &Logical, &Physical, TRUE));
    assert(DxgkVidMmResetVirtualDmaBufferMappings(&Backing) == STATUS_IO_TIMEOUT && Backing.DataMappingCount == 1);
    assert(DxgkVidMmMapVirtualPresentAllocation(&Backing, &Logical, &Physical, NULL, TRUE, &Address) == STATUS_IO_TIMEOUT);
    assert(!Address && Backing.DataMappingCount == 1);
    FlushStatus = WriteStatus = STATUS_SUCCESS;
    assert(DxgkVidMmMapVirtualPresentAllocation(&Backing, &Logical, &Physical, (HANDLE)1, TRUE, &Address) == STATUS_SUCCESS);
    assert(Backing.DataMappingCount == 1 && !Backing.DataMappings[0].Borrowed && !Backing.DataMappings[0].Retiring);
    assert(!DxgkGpuVaPinPresentMapping(&Adapter, &Process, 0, 0, &Logical, &Physical, TRUE, &Base));
    DxgkVidMmUnpinVirtualDmaBufferMappings(&Backing);
    assert(DxgkGpuVaInvalidateAllocation(&Adapter, &Process, &Logical) == STATUS_SUCCESS);
    FirstSequence = Process.GpuVaDetachSequence;
    GpuVaRetireDetachedBindings(&Process, FirstSequence - 1, FALSE);
    assert(Physical.ReferenceCount == 1 && Physical.SubmissionResidencyPinCount == 1);
    GpuVaRetireDetachedBindings(&Process, FirstSequence, FALSE);
    assert(!Physical.ReferenceCount && !Physical.SubmissionResidencyPinCount && !Logical.LogicalCount);
    assert(GpuVaFindOverlapping(&Process, Address, Physical.Size) != NULL);
    assert(DxgkVidMmResetVirtualDmaBufferMappings(&Backing) == STATUS_SUCCESS && !Backing.DataMappingCount);

    Reset();
    Backing = (DXGKVMM_VIRTUAL_DMA_BACKING){ .Device = &Device };
    MakePublic(0x4000, Physical.Size, &Logical)->Protection.Write = TRUE;
    assert(DxgkVidMmMapVirtualPresentAllocation(&Backing, &Logical, &Physical, (HANDLE)1, TRUE, &Address) == STATUS_SUCCESS);
    assert(Address == 0x4000 && Backing.DataMappingCount == 1 && Backing.DataMappings[0].Borrowed &&
           GpuVaRangeHasPin(&Process, Address, Physical.Size, TRUE));
    assert(DxgkVidMmResetVirtualDmaBufferMappings(&Backing) == STATUS_SUCCESS);
    assert(IsListEmpty(&Process.GpuVaPinList) && !ClearCalls && !Backing.DataMappingCount &&
           Process.GpuVaRangeCount == 1);
    assert(DxgkGpuVaReleaseProcessAddressSpace(&Process, FALSE) == STATUS_SUCCESS);

    Reset();
    Final = calloc(1, sizeof(*Final));
    assert(Final);
    Final->Device = &Device;
    Final->Allocation = &Commands;
    Final->DestroyBatch = &Batch;
    Commands.ReferenceCount = Commands.SubmissionResidencyPinCount = Final->ResidencyPinned = TRUE;
    assert(DxgkGpuVaMapPrivateDma(&Device, Final, &Commands, &Commands, TRUE, TRUE, &Final->Address) == STATUS_SUCCESS);
    CommandAddress = Final->Address;
    assert(DxgkVidMmMapVirtualPresentAllocation(Final, &Logical, &Physical, NULL, TRUE, &Address) == STATUS_SUCCESS);
    FlushStatus = STATUS_IO_TIMEOUT;
    DxgkVidMmFreeVirtualDmaBufferBacking(Final);
    assert(CommandQuarantined && Process.GpuVaRangeCount == 2);
    assert(Commands.ReferenceCount == 1 && Physical.ReferenceCount == 1 && Physical.SubmissionResidencyPinCount == 1);
    Range = GpuVaFindOverlapping(&Process, CommandAddress, Commands.Size);
    assert(Range && Range->State == GpuVaStateRetiring && Range->Binding &&
           Range->Binding->BackingAllocation == &Commands && !Range->PrivateDmaOwner);
    assert(Commands.SubmissionResidencyPinCount == 1 && Commands.GpuVaMappingPinCount == 1);
    assert(!GpuVaFindOverlapping(&Process, Address, Physical.Size)->PrivateDmaOwner);
    DxgkGpuVaRetireStoppedBindings(&Process);
    assert(Process.GpuVaRangeCount == 2);
    ProcessDetachStatus = STATUS_IO_TIMEOUT;
    assert(DxgkGpuVaReleaseProcessAddressSpace(&Process, FALSE) == STATUS_IO_TIMEOUT &&
           Process.GpuVaRangeCount == 2 && Physical.ReferenceCount == 1 &&
           Commands.SubmissionResidencyPinCount == 1 && Commands.GpuVaMappingPinCount == 1);
    Adapter.MiniportDeviceStopped = TRUE;
    DxgkGpuVaRetireStoppedBindings(&Process);
    assert(!Process.GpuVaRangeCount && !Commands.ReferenceCount && !Physical.ReferenceCount &&
           !Physical.SubmissionResidencyPinCount);
    assert(!Commands.SubmissionResidencyPinCount && !Commands.GpuVaMappingPinCount);

    Reset();
    MakePublic(0x2000, Physical.Size, &Logical);
    MakePublic(0x4000, Physical.Size, &Alias);
    assert(DxgkGpuVaPinPresentMapping(&Adapter, &Process, 0x4000, 0, &Alias, &Physical, FALSE, &Address));
    Logical.Destroying = TRUE;
    ClearStatus = STATUS_IO_TIMEOUT;
    assert(DxgkGpuVaInvalidateAllocation(&Adapter, &Process, &Logical) == STATUS_IO_TIMEOUT);
    Range = GpuVaFindOverlapping(&Process, 0x2000, Physical.Size);
    assert(Range->State == GpuVaStateRetiring && Range->Binding &&
           Range->Binding->LogicalAllocation == &Logical && !Range->DetachSequence);
    assert(Physical.ReferenceCount == 2 && Physical.SubmissionResidencyPinCount == 1 &&
           Adapter.VidMmPlacementHoldCount == 1);
    assert(Process.GpuVaTotalReserved == 2 * Physical.Size && Process.GpuVaTotalMapped == Physical.Size);
    assert(!GpuVaGetReservationForRange(&Process.GpuVaRangeList, 0x2000, Physical.Size, FALSE, &Base, &Size));
    assert(GpuVaRangeHasPin(&Process, Address, Physical.Size, TRUE));
    DxgkGpuVaUnpinTrackedRange(&Process, Address, Physical.Size);

    ClearStatus = STATUS_SUCCESS;
    assert(DxgkGpuVaInvalidateAllocation(&Adapter, &Process, &Logical) == STATUS_SUCCESS);
    FirstSequence = Process.GpuVaDetachSequence;
    FlushStatus = STATUS_PENDING;
    assert(DxgkGpuVaFlushPageTableUpdates(&Process) == STATUS_PENDING);
    assert(DxgkGpuVaInvalidateAllocation(&Adapter, &Process, &Logical) == STATUS_SUCCESS && ClearCalls == 2);
    assert(Physical.SubmissionResidencyPinCount == 1 && Process.GpuVaDetachSequence == FirstSequence &&
           Adapter.VidMmPlacementHoldCount == 1);
    assert(!GpuVaGetReservationForRange(&Process.GpuVaRangeList, 0x2000, Physical.Size, FALSE, &Base, &Size));

    Alias.Destroying = TRUE;
    assert(DxgkGpuVaInvalidateAllocation(&Adapter, &Process, &Alias) == STATUS_SUCCESS);
    assert(Physical.SubmissionResidencyPinCount == 2 && Adapter.VidMmPlacementHoldCount == 2);
    GpuVaRetireDetachedBindings(&Process, FirstSequence, FALSE);
    assert(Physical.SubmissionResidencyPinCount == 1 && Physical.ReferenceCount == 1 &&
           !Logical.LogicalCount && Alias.LogicalCount == 1 && Adapter.VidMmPlacementHoldCount == 1);
    assert(GpuVaGetReservationForRange(&Process.GpuVaRangeList, 0x2000, Physical.Size, FALSE, &Base, &Size));
    assert(!GpuVaGetReservationForRange(&Process.GpuVaRangeList, 0x4000, Physical.Size, FALSE, &Base, &Size));
    DxgkGpuVaRetireStoppedBindings(&Process);
    assert(Physical.SubmissionResidencyPinCount == 1);
    Adapter.MiniportDeviceStopped = TRUE;
    DxgkGpuVaRetireStoppedBindings(&Process);
    assert(!Physical.SubmissionResidencyPinCount && !Physical.ReferenceCount && !Alias.LogicalCount &&
           !Adapter.VidMmPlacementHoldCount);
    assert(DxgkGpuVaReleaseProcessAddressSpace(&Process, TRUE) == STATUS_SUCCESS);

    Reset();
    Logical.ContextAllocation = TRUE;
    MakePublic(0x2000, Physical.Size, &Logical)->MapAllocated = TRUE;
    MakePublic(0x4000, Physical.Size, &Alias);
    Logical.Destroying = Alias.Destroying = TRUE;
    Batch = (DXGKVMM_DESTROY_BATCH){ .Adapter = &Adapter, .AllocationCount = 2,
                                   .Allocations = { &Logical, &Alias } };
    Physical.ResidencyTransactionOwner = &Batch;
    assert(DxgkpVidMmStageDestroyGpuVa(&Batch) == STATUS_DEVICE_NOT_READY);
    assert(!ClearCalls && !Physical.GpuVaMappingPinCount && Physical.ReferenceCount == 2 &&
           Adapter.VidMmPlacementHoldCount == 2);
    assert(DxgkGpuVaFree(&Process, 0x2000, Physical.Size) == STATUS_DEVICE_BUSY && !ClearCalls);
    assert(!GpuVaGetReservationForRange(&Process.GpuVaRangeList, 0x2000, Physical.Size, FALSE, &Base, &Size));
    assert(!GpuVaGetReservationForRange(&Process.GpuVaRangeList, 0x4000, Physical.Size, FALSE, &Base, &Size));

    Physical.ResidencyTransactionOwner = NULL;
    ClearStatus = STATUS_IO_TIMEOUT;
    ClearFailAddress = 0x2000;
    assert(DxgkpVidMmStageDestroyGpuVa(&Batch) == STATUS_IO_TIMEOUT && ClearCalls == 2);
    assert(Physical.GpuVaMappingPinCount == 2);
    assert(DxgkGpuVaFlushPageTableUpdates(&Process) == STATUS_SUCCESS);
    assert(Physical.GpuVaMappingPinCount == 1 && Physical.ReferenceCount == 1);
    assert(GpuVaFindOverlapping(&Process, 0x2000, Physical.Size)->State == GpuVaStateRetiring);
    assert(GpuVaFindOverlapping(&Process, 0x4000, Physical.Size)->State == GpuVaStateReserved);
    ClearStatus = STATUS_SUCCESS;
    assert(DxgkpVidMmStageDestroyGpuVa(&Batch) == STATUS_SUCCESS && ClearCalls == 3);
    assert(DxgkGpuVaFlushPageTableUpdates(&Process) == STATUS_SUCCESS && ClearCalls == 3);
    assert(!Physical.GpuVaMappingPinCount && !Physical.ReferenceCount && Process.GpuVaRangeCount == 1);
    assert(GpuVaFindOverlapping(&Process, 0x2000, Physical.Size) == NULL);
    assert(DxgkGpuVaReleaseProcessAddressSpace(&Process, FALSE) == STATUS_SUCCESS);

    Reset();
    MakePublic(0x2000, Physical.Size, &Logical);
    Logical.Destroying = TRUE;
    ClearStatus = STATUS_PENDING;
    assert(DxgkGpuVaInvalidateAllocation(&Adapter, &Process, &Logical) == STATUS_DEVICE_NOT_READY);
    ClearStatus = STATUS_SUCCESS;
    FlushStatus = STATUS_IO_TIMEOUT;
    assert(DxgkGpuVaFree(&Process, 0x2000, Physical.Size) == STATUS_IO_TIMEOUT);
    assert(Physical.GpuVaMappingPinCount == 1 && Physical.ReferenceCount == 1);
    assert(!GpuVaGetReservationForRange(&Process.GpuVaRangeList, 0x2000, Physical.Size, FALSE, &Base, &Size));
    FlushStatus = STATUS_SUCCESS;
    assert(DxgkGpuVaFree(&Process, 0x2000, Physical.Size) == STATUS_SUCCESS);
    assert(!Physical.GpuVaMappingPinCount && !Physical.ReferenceCount && !Process.GpuVaRangeCount);
    assert(GpuVaFindOverlapping(&Process, 0x2000, Physical.Size) == NULL);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    source = pathlib.Path(directory) / 'present-gpuva.c'
    executable = pathlib.Path(directory) / 'present-gpuva'
    source.write_text(program)
    subprocess.run([args.cc, '-std=c11', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-parameter', str(source), '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
