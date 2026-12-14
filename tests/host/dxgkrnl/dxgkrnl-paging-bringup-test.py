#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     The paging process gets its address space before the paging engine can run a buffer
# COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
import argparse
import pathlib
import re
import subprocess
import sys
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
directory = pathlib.Path(args.root) / 'drivers/directx/dxgkrnl'
adapter = (directory / 'adapter.c').read_text()
d3dkmt = (directory / 'd3dkmt.c').read_text()
context = (directory / 'context.c').read_text()
paging = (directory / 'paging.c').read_text()
vidsch = (directory / 'vidsch.c').read_text()
gpuva = (directory / 'gpuva.c').read_text()
core = (directory / 'gpuva_core.c').read_text()
header = (directory / 'gpuva_core.h').read_text()
lifetime = (directory / 'process_lifetime_core.h').read_text()
vidmm = (directory / 'vidmm.c').read_text()
softgpu_directory = pathlib.Path(args.root) / 'drivers/directx/ps4softgpu'
softgpu = (softgpu_directory / 'softgpu.c').read_text()
softgpu_wddm2 = (softgpu_directory / 'wddm2.c').read_text()
failures = 0


def check(condition, what):
    global failures
    if not condition:
        print('FAIL ' + what)
        failures += 1


def extract(source, prefix, name):
    match = re.search(r'(?ms)^' + prefix + r'\n' + name + r'\(.*?^\}\n', source)
    if not match:
        raise RuntimeError(name + ' not found')
    return match.group(0) + '\n'


start = extract(adapter, 'NTSTATUS', 'DxgkAdapterStart')
complete = extract(adapter, 'static VOID', 'DxgkpCompleteAdapterStart')
bringup = 'DxgkGpuVaInitializePageTablePool(Adapter)'
gate = 'InterlockedExchange(&Adapter->SubmitDmaStopping, 0);'
check(start.count(bringup) == 1, 'adapter start brings the paging process address space up once')
check(start.count(gate) == 1, 'adapter start opens tracked submission once')
check(bringup not in complete, 'the address space is not left to the end of adapter start')
if start.count(bringup) == 1 and start.count(gate) == 1:
    position = start.index(bringup)
    check(start.index('DxgkCreatePagingSystemContext(Adapter)') < position, 'the paging context exists first')
    check(start.index(gate) < position, 'the bring-up runs once the scheduler takes packets')
    between = start[start.index(gate):position]
    check(re.fullmatch(r'[^;]*;\s*InterlockedExchange\(&Adapter->VidSchStopping, 0\);\s*\(VOID\)', between) is not None,
          'nothing else runs between opening the scheduler and the bring-up')
    check(position < start.index('DxgkPresentResume(Adapter)'), 'presents resume after the bring-up')
    check(position < start.index('DxgkDisplayRegister(Adapter)'), 'the display registers after the bring-up')

submits = [match.start() for match in re.finditer(r'VidSchSubmitCommandTracked\(', paging)]
check(len(submits) == 3, 'three paging submit sites')
for position in submits:
    line = paging.rfind('\n', 0, paging.rfind('\n', 0, position)) + 1
    check('ASSERT(!Adapter->GpuMmuCapsValid || DxgkGpuVaCorePagingBufferReachable(' in paging[line:position],
          'a paging submit asserts its buffer is reachable')
    call = ' '.join(paging[position:paging.index(';', position)].split())
    check(', Adapter->PagingSystemContext->hMiniportContext, 0, &TrackArgs,' in call,
          'paging packets retain the paging context even on non-MultiEngineAware adapters')

kick = extract(vidsch, 'static BOOLEAN', 'VidSchpKickEngine')
check('VirtualArgs.hContext = Packet->MiniportContextHandle;' in kick,
      'virtual paging uses the paging context, not the physical submission device')
destroy_match = re.search(r'(?ms)^(?:VOID|NTSTATUS)\nDxgkGpuVaDestroyProcess\(.*?^\}\n', gpuva)
destroy = destroy_match.group(0)
check(re.search(r'DxgkDdiDestroyProcess\)\(.*?if \(Status != STATUS_SUCCESS\)'
                r'\s*return Status;.*?DxgkGpuVaReleaseProcessAddressSpace\(Process, FALSE\);',
                destroy, re.S) is not None,
      'a failed process DDI cannot release the address space')
check('GpuVaFreeRange(' not in destroy and 'GpuVaPinFreeAll(' not in destroy,
      'the process DDI runs before dropping range and pin ownership')
destroy_paging_context = extract(context, 'NTSTATUS', 'DxgkDestroyPagingSystemContext')
check('DxgkGpuVaReleasePageTablePool' not in destroy_paging_context,
      'closing the paging context does not release its still-addressable pool')
check('DxgkPagingReleaseAperturePool' not in destroy_paging_context,
      'closing the paging context does not release physical aperture paging buffers')
check(re.search(r'if \(!Adapter->MiniportDeviceStopped &&\s*'
                r'InterlockedCompareExchange\(&Adapter->VidMmPlacementHoldCount, 0, 0\) != 0\)'
                r'\s*\{[^}]*return STATUS_DEVICE_NOT_READY;', destroy_paging_context) is not None,
      'closing the paging context refuses to discard quarantined scratch before hardware stop')
create_tracked = extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmCreateAllocationTracked')
rollback = create_tracked[create_tracked.index('FailMiniportAllocation:'):]
check(rollback.index('Alloc->PagingContentUncertain ? Status :') <
      rollback.index('DxgkpVidMmActivateUnpublishedDestroyBatch(') <
      rollback.index('DxgkpVidMmReleaseSegmentPlacement(Alloc);'),
      'unpublished fill with uncertain DMA reaches quarantine, not miniport rollback')
paging_execute = extract(paging, 'static NTSTATUS', 'DxgkpPagingExecute')
check('BuildStatus != STATUS_SUCCESS' in paging_execute and 'Complete = BuildStatus == STATUS_SUCCESS;' in paging_execute,
      'an informational BuildPagingBuffer response cannot complete an aperture operation')
paging_batch = extract(paging, 'NTSTATUS', 'DxgkPagingExecuteBatch')
check('Complete = NT_SUCCESS(BuildStatus)' not in paging_batch and
      paging_batch.count('Status = NT_SUCCESS(BuildStatus) ? STATUS_DEVICE_NOT_READY : BuildStatus;') == 2,
      'neither batched paging nor its GPU fence signal accepts informational build results')
reset_fn = extract(vidsch, 'NTSTATUS', 'VidSchResetEngine')
retire_fn = extract(vidsch, 'static ULONG', 'VidSchpDrainRetirements')
check(reset_fn.index('InterlockedExchange(&Packet->PagingResetAborted, 1);') <
      reset_fn.index('Status = Sched->NotifyCompletion(') and
      retire_fn.index('VidSchpFinalizeDequeuedPacket(Packet, STATUS_GRAPHICS_ADAPTER_WAS_RESET);') <
      retire_fn.index('VidSchpCompletePagingResult(Packet, STATUS_SUCCESS);'),
      'the synthetic reset watermark cannot turn an aborted paging packet into success')
admit_fn = vidsch[vidsch.index('Packet->PagingResult = TrackArgs->PagingResult;'):]
check(admit_fn.index('VidSchpCompletePagingResult(Packet, STATUS_SUCCESS);') <
      admit_fn.index('*OutFenceId = FenceId;'),
      'rejected admission drops the tentative result without replacing the admission error')
for stop_path in ('DxgkpAdapterStopInternal', 'DxgkpRollbackAdapterStart'):
    definition = adapter.rindex('\n' + stop_path + '(')
    stop_fn = adapter[definition:adapter.index('\n}\n', definition)]
    stop = stop_fn.rindex('DxgkpStopMiniportForTeardown(Adapter)')
    release = stop_fn.find('DxgkGpuVaReleasePageTablePool(Adapter, TRUE)', stop)
    check(release > stop and 'if (!NT_SUCCESS(' in stop_fn[stop:release],
          stop_path + ' keeps the pool when StopDevice fails')
    if stop_path == 'DxgkpAdapterStopInternal':
        check(stop_fn.index('VidMmPlacementHoldCount') <
              stop_fn.index('DxgkpStopMiniportForTeardown(Adapter)') <
              stop_fn.index('DxgkDestroyPagingSystemContext(Adapter)'),
              'quarantined placements request StopDevice before paging context teardown')
        context_teardown = stop_fn.index('DxgkDestroyPagingSystemContext(Adapter)')
        drained = stop_fn.index('DxgkWaitForAdapterRundown(Adapter)')
        check('VidMmPlacementHoldCount' in stop_fn[drained:context_teardown] and
              'DxgkpStopMiniportForTeardown(Adapter)' in stop_fn[drained:context_teardown],
              'stop rechecks placement holds after producers drain, before paging context teardown')
remove = extract(adapter, 'VOID', 'DxgkAdapterRemove')
check('DxgkGpuVaReleasePageTablePool(Adapter, HardwareStopped)' in remove and
      'HardwareStopped |= (RemoveStatus == STATUS_SUCCESS);' in remove,
      'final removal uses the real callback outcome for pool retirement')
check(re.search(r'if \(!HardwareStopped\)\s*DxgkpBugCheckMms2Lifecycle\(', remove) is not None and
      remove.index('if (!HardwareStopped)') < remove.index('DxgkpReleaseMapMemory(Adapter)'),
      'failed final removal cannot free memory without a hardware stop boundary')
dispatch = d3dkmt[d3dkmt.rindex('\nDxgkpDispatchBufferedIoctlWorker('):]
map_ioctl = dispatch[dispatch.index('case IOCTL_DXGKRNL_PREPAREMAPGPUVIRTUALADDRESS:'):
                     dispatch.index('case IOCTL_DXGKRNL_PREPARERESERVEGPUVIRTUALADDRESS:')]
check(re.search(r'if \(!DxgkGpuVaCpuUpdatable\(Adapter\)\)\s*Status = STATUS_NOT_SUPPORTED;\s*else\s*\{'
                r'.*DxgkVidMmEnsureAllocationApertureMapped\(Allocation\).*DxgkGpuVaFlushPageTableUpdates\(',
                map_ioctl, re.S) is not None,
      'unsupported GPUVA map reaches neither aperture placement nor page-table flush')
recovery = extract(vidmm, 'NTSTATUS', 'DxgkVidMmRecoverFromTimeout')
reap = recovery.index('DxgkpVidMmTrySegmentTransfer(Adapter, NULL, FALSE, TRUE)')
check(reap < recovery.index('DxgkpVidMmCaptureAdapterAllocations') and
      'return Status;' in recovery[reap:recovery.index('DxgkpVidMmCaptureAdapterAllocations')],
      'reset requires pending DMA retirement before touching placements')
force_batches = extract(vidmm, 'static ULONG', 'DxgkpVidMmForceQuarantinedDestroyBatches')
check('DxgkpVidMmCanForceDestroyBatch(Batch)' in force_batches,
      'closing device queues does not release an uncertain aperture detach')
destroy_worker = extract(vidmm, 'static VOID\\nNTAPI', 'DxgkpVidMmDestroyBatchWorker')
check(destroy_worker.index('DxgkpVidMmDetachDestroyAllocationAperture(') <
      destroy_worker.index('if (Status == STATUS_SUCCESS && !Batch->ForceLocalRelease') <
      destroy_worker.index('DxgkDdiDestroyAllocation)(Adapter->MiniportDeviceContext'),
      'the destroy worker cannot call the miniport after host detach failed')
evict_batch = extract(vidmm, 'NTSTATUS', 'DxgkVidMmEvictBatch')
check(evict_batch.index('DxgkpVidMmPrepareEvictionOwned(') <
      evict_batch.index('DxgkpVidMmReleaseDeviceResidencyReferenceLocked(') <
      evict_batch.index('DxgkpVidMmCommitPreparedEvictionOwned('),
      'batch eviction detaches host mappings before dropping references or placement')
softgpu_stop = extract(softgpu, 'NTSTATUS\\nAPIENTRY', 'SoftGpuDdiStopDevice')
check(re.search(r'Status = SoftGpuPlatformStopScanout\(Device\);\s*'
                r'if \(Status != STATUS_SUCCESS\)\s*return [^;]*;\s*'
                r'#if[^\n]*\s*SoftGpuRetireStoppedProcesses\(Device\);', softgpu_stop) is not None,
      'SoftGPU only retires orphan process cookies after successful platform stop')

fixture = r'''
#include <assert.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned char BOOLEAN;
typedef unsigned int ULONG;
typedef int32_t LONG;
typedef struct { void *hMiniportDevice; struct _DXGKRNL_PROCESS *ProcessRecord; } TEST_PAGING_DEVICE;
typedef struct list { struct list *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef struct { ULONG SizeOfBitMap; ULONG *Buffer; } RTL_BITMAP;
#define DXGK_MAX_TRACKED_NODES 4
typedef struct {
    ULONG NodeCount;
    BOOLEAN PhysicalAdapterCapsValid;
    struct { BOOLEAN NoExecuteMemorySupported; } GpuMmuCaps;
    struct { ULONG PagingNodeIndex; } PhysicalAdapterCaps;
    ULONG NodeLastCompletedFenceId[DXGK_MAX_TRACKED_NODES];
    ULONG NodeLastSubmittedFenceId[DXGK_MAX_TRACKED_NODES];
    ULONG NodeLastTerminalFenceId[DXGK_MAX_TRACKED_NODES];
    ULONG LastCompletedSubmissionFenceId;
    void *KmdExclusiveOwnerThread, *MiniportDeviceContext;
    LONG SubmitDmaStopping, VidMmTransferPendingSegment;
    LONG VidMmPlacementHoldCount;
    LONG SubmittedFenceIdentityEpoch;
    BOOLEAN MiniportDeviceStopped;
    ULONG SegmentCount;
    void *Segments;
    unsigned SubmitDmaLock;
    unsigned VidMmTransferMutex;
    void *PagingSystemContext;
    TEST_PAGING_DEVICE *PagingSystemDevice;
    RTL_BITMAP PageTablePoolBitmap;
    ULONG *PageTablePoolBitmapBuffer, PageTablePoolSegmentId;
    uint64_t PageTablePoolVa, PageTablePoolOffset, PageTablePoolSize;
    LONG PagingVirtualReady;
    LONG PagingApertureReady, PagingAperturePoolCount;
    BOOLEAN PagingVirtualPoolRetained;
    unsigned PagingBufferPoolLock;
    LIST_ENTRY PagingBufferPoolList;
    BOOLEAN ProcessGateOpen;
    LONG (*DestroyProcess)(void *, void *);
} *PDXGKRNL_ADAPTER;
static LONG InterlockedCompareExchange(volatile LONG *Value, LONG New, LONG Expected)
{
    LONG Previous = *Value;
    if (Previous == Expected)
        *Value = New;
    return Previous;
}
#define TRUE 1
#define FALSE 0
#define _In_
#define _In_opt_
typedef LONG NTSTATUS;
typedef uint64_t ULONGLONG;
typedef uintptr_t ULONG_PTR;
typedef struct { int64_t QuadPart; } LARGE_INTEGER;
typedef LARGE_INTEGER PHYSICAL_ADDRESS;
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define STATUS_INSUFFICIENT_RESOURCES (-13)
#define STATUS_GRAPHICS_ALLOCATION_BUSY (-14)
#define STATUS_REVISION_MISMATCH (-3)
#define STATUS_IO_TIMEOUT (-4)
#define STATUS_DEVICE_BUSY (-9)
#define STATUS_NO_MORE_ENTRIES (-12)
#define STATUS_PENDING 1
#define NT_SUCCESS(x) ((x) >= 0)
#define ASSERT(x) assert(x)
#define DPRINT1(...) ((void)0)
#define DXGKRNL_VERBOSE(...) ((void)0)
#define RtlZeroMemory(p, n) memset(p, 0, n)
typedef size_t (*PRXGK_VIDMM_COPY_FROM_BACKING)(void *, const void *, size_t);
typedef struct {
    struct { size_t Size; int Version; void *Context; void (*InterfaceDereference)(void *); } Header;
    BOOLEAN (*Retire)(void *);
    NTSTATUS (*Transfer)(void *, ULONG, ULONGLONG, void *, size_t, BOOLEAN,
                         PRXGK_VIDMM_COPY_FROM_BACKING, BOOLEAN *);
} RXGK_VIDMM_TRANSFER_INTERFACE;
typedef struct {
    RXGK_VIDMM_TRANSFER_INTERFACE Staging;
    NTSTATUS (*UploadFromMdl)(void *, ULONG, ULONGLONG, void *, size_t, BOOLEAN *);
} RXGK_VIDMM_DIRECT_TRANSFER_INTERFACE;
typedef struct {
    const int *InterfaceType;
    size_t Size;
    int Version;
    void *Interface;
    int DeviceUid;
} QUERY_INTERFACE;
typedef struct {
    void *VidMmHandle;
    NTSTATUS (*EndReclaim)(void *, ULONG, ULONGLONG, BOOLEAN);
    NTSTATUS (*HoldPlacement)(void *, ULONG, ULONGLONG, ULONGLONG);
    NTSTATUS (*ReleasePlacement)(void *, ULONG, ULONGLONG);
} *PDXGMMS2_VIDMM_INTERFACE_V1;
static NTSTATUS TestReleasePlacement(void *, ULONG, ULONGLONG);
typedef struct _DXGKVMM_ALLOCATION {
    ULONG SegmentId;
    ULONG Handle;
    ULONGLONG SegmentOffset;
    void *SystemMemory;
    size_t Size;
    BOOLEAN Cached, SysMemContiguousWc;
    void *SysMemPagesMdl;
    PDXGKRNL_ADAPTER Adapter;
    BOOLEAN Resident, ApertureMapped, ApertureMappingUncertain, PendingPlacement;
    BOOLEAN PagingContentUncertain;
    BOOLEAN HostApertureMappingUncertain, PersistentCpuMapping, ContentLost;
    BOOLEAN Offered, OfferDiscarded;
    ULONG HostApertureFirstPage, HostAperturePageCount, ResidencyLock;
    LONG SubmissionResidencyPinCount, GpuVaMappingPinCount, GpuVaCommandPinCount;
    void *ResidencyTransactionOwner;
    LONG UserModeMappingCount;
    void *HostApertureVa, *CpuAddress, *MiniportHandle, *RedirectionSurfaceHandle;
    PHYSICAL_ADDRESS PhysicalAddress;
    void *ApertureMdl, *PagingTransferMdl;
    ULONG PagingFenceId;
    struct _DXGKRNL_PAGING_RESULT *PlacementPagingResult;
    LONG Destroying, ReferenceCount, LastRefEpoch;
    ULONG LastRefFenceId[DXGK_MAX_TRACKED_NODES];
    struct _DXGKVMM_ALLOCATION *BackingAllocation;
    struct { struct _DXGKRNL_PROCESS *ProcessRecord; } *Device;
} DXGKVMM_ALLOCATION, *PDXGKVMM_ALLOCATION;
typedef NTSTATUS (*PDXGKDDI_QUERY_INTERFACE)(void *, QUERY_INTERFACE *);
enum { RXGK_VIDMM_TRANSFER_VERSION = 3, RXGK_VIDMM_DIRECT_TRANSFER_VERSION = 4,
       DISPLAY_ADAPTER_HW_ID = 1, Executive = 0, KernelMode = 0, PASSIVE_LEVEL = 0 };
static const int g_RxgkVidMmTransferGuid = 0;
static unsigned Thread, KmdCalls, Retires, Releases, Requests, Holds;
static BOOLEAN Retired, ReportPending, NoInterface;
static BOOLEAN DirectSupported, DirectPending;
static NTSTATUS DirectStatus;
static unsigned DirectQueries, DirectUploads, StagedTransfers;
static PDXGKVMM_ALLOCATION TestAllocation;
static PDXGKRNL_ADAPTER TestAdapter;
static ULONG ExpectedTransferSegment;
static BOOLEAN ExpectUpload, ExpectStreaming;
#define InterlockedCompareExchangePointer(p, n, e) (*(p))
static void DxgkpVidMmHoldPagingContent(PDXGKVMM_ALLOCATION, void *, NTSTATUS);
static size_t DxgkpVidMmCopyFromWriteCombined(void *destination, const void *source, size_t length)
{
    memcpy(destination, source, length);
    return length;
}
static void *PsGetCurrentThread(void) { return &Thread; }
static int KeGetCurrentIrql(void) { return PASSIVE_LEVEL; }
static BOOLEAN DxgkAcquireKmdCall(PDXGKRNL_ADAPTER adapter)
{
    assert(adapter == TestAdapter && !KmdCalls++);
    return TRUE;
}
static void DxgkReleaseKmdCall(PDXGKRNL_ADAPTER adapter)
{
    assert(adapter == TestAdapter && KmdCalls-- == 1);
}
static void DxgkpRequestAdapterTimeoutRecovery(PDXGKRNL_ADAPTER adapter)
{
    assert(adapter == TestAdapter && KmdCalls && !adapter->VidMmTransferMutex);
    assert((ULONG)adapter->VidMmTransferPendingSegment == ExpectedTransferSegment &&
           Releases == 0 && Holds == 1);
    ++Requests;
}
static LONG InterlockedExchange(LONG *value, LONG next)
{
    LONG previous = *value;
    *value = next;
    return previous;
}
static void KeWaitForSingleObject(unsigned *mutex, int reason, int mode, BOOLEAN alert, void *timeout)
{
    assert(KmdCalls && !(*mutex)++);
}
static void KeReleaseMutex(unsigned *mutex, BOOLEAN wait) { assert((*mutex)-- == 1); }
static BOOLEAN Retire(void *context)
{
    assert(context == TestAdapter && TestAdapter->VidMmTransferMutex);
    ++Retires;
    return Retired;
}
static NTSTATUS EndReclaim(void *context, ULONG segment, ULONGLONG cookie, BOOLEAN commit)
{
    assert((Retired || TestAllocation) && context == TestAdapter && TestAdapter->VidMmTransferMutex);
    assert(segment + 1 == ExpectedTransferSegment && cookie == ((ULONG_PTR)TestAdapter | 1ULL) && !commit);
    ++Releases;
    return STATUS_SUCCESS;
}
static NTSTATUS HoldPlacement(void *context, ULONG segment, ULONGLONG owner, ULONGLONG cookie)
{
    assert(TestAllocation && context == TestAdapter && TestAdapter->VidMmTransferMutex);
    assert(segment + 1 == ExpectedTransferSegment && owner == (ULONG_PTR)TestAllocation &&
           cookie == ((ULONG_PTR)TestAdapter | 1ULL));
    ++Holds;
    return STATUS_SUCCESS;
}
static NTSTATUS Transfer(void *context, ULONG segment, ULONGLONG offset, void *backing,
                         size_t size, BOOLEAN toSegment,
                         PRXGK_VIDMM_COPY_FROM_BACKING copy, BOOLEAN *pending)
{
    assert(Holds && TestAllocation && context == TestAdapter && TestAdapter->VidMmTransferMutex);
    assert(segment == ExpectedTransferSegment && offset == TestAllocation->SegmentOffset &&
           backing == TestAllocation->SystemMemory && size == TestAllocation->Size && toSegment == ExpectUpload);
    assert(copy == (ExpectStreaming ? DxgkpVidMmCopyFromWriteCombined : NULL));
    ++StagedTransfers;
    *pending = ReportPending;
    return ReportPending ? STATUS_IO_TIMEOUT : STATUS_NOT_SUPPORTED;
}
static NTSTATUS UploadFromMdl(void *context, ULONG segment, ULONGLONG offset, void *mdl,
                              size_t size, BOOLEAN *pending)
{
    assert(Holds && TestAllocation && context == TestAdapter && TestAdapter->VidMmTransferMutex);
    assert(segment == ExpectedTransferSegment && offset == TestAllocation->SegmentOffset &&
           mdl == TestAllocation->SysMemPagesMdl && size == TestAllocation->Size);
    ++DirectUploads;
    *pending = DirectPending;
    return DirectStatus;
}
static void Dereference(void *context)
{
    assert(context == TestAdapter && KmdCalls && !TestAdapter->VidMmTransferMutex);
}
static NTSTATUS QueryTransfer(void *context, QUERY_INTERFACE *query)
{
    BOOLEAN direct = query->Version == RXGK_VIDMM_DIRECT_TRANSFER_VERSION;

    assert(KmdCalls && context == TestAdapter && query->InterfaceType == &g_RxgkVidMmTransferGuid);
    if (NoInterface)
        return STATUS_NOT_SUPPORTED;
    if (direct)
    {
        ++DirectQueries;
        if (!DirectSupported)
            return STATUS_REVISION_MISMATCH;
        assert(query->Size == sizeof(RXGK_VIDMM_DIRECT_TRANSFER_INTERFACE));
        ((RXGK_VIDMM_DIRECT_TRANSFER_INTERFACE *)query->Interface)->UploadFromMdl = UploadFromMdl;
    }
    else
        assert(query->Version == RXGK_VIDMM_TRANSFER_VERSION &&
               query->Size == sizeof(RXGK_VIDMM_TRANSFER_INTERFACE));
    *(RXGK_VIDMM_TRANSFER_INTERFACE *)query->Interface = (RXGK_VIDMM_TRANSFER_INTERFACE){
        .Header = {query->Size, query->Version, context, Dereference},
        .Retire = Retire, .Transfer = Transfer
    };
    return STATUS_SUCCESS;
}
#define DXGK_CB_FULL(adapter, callback) QueryTransfer
static PDXGMMS2_VIDMM_INTERFACE_V1 DxgkpVidMmOwner(PDXGKRNL_ADAPTER adapter)
{
    static typeof(*((PDXGMMS2_VIDMM_INTERFACE_V1)0)) interface;
    interface = (typeof(interface)){adapter, EndReclaim, HoldPlacement, TestReleasePlacement};
    return &interface;
}
'''
fixture += ''.join(line + '\n' for line in header.splitlines() if re.match(r'#define DXGK_GPUVA_CORE_UPDATE_\w+\s+\d+$', line))

gpuva_fixture = r'''
typedef ULONGLONG D3DGPU_VIRTUAL_ADDRESS, *PULONGLONG;
typedef ULONG UINT;
typedef void VOID;
typedef void *HANDLE;
typedef void *PVOID, *PMDL;
typedef size_t SIZE_T;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef uint16_t WORD;
typedef unsigned char *PUCHAR;
typedef int64_t LONGLONG;
typedef BOOLEAN *PBOOLEAN;
#define CONST const
#define _Out_
#define _Out_opt_
#define _In_reads_(n)
#define _Inout_
#define PAGED_CODE()
#define MAXULONG UINT32_MAX
#define MAXULONGLONG UINT64_MAX
#define GPUVA_PAGE_MASK 4095
#define GPUVA_MAX_PROCESS_RANGES 8
#define GPUVA_MAX_TRANSIENT_RANGES 32
#define STATUS_INVALID_PARAMETER (-5)
#define STATUS_INTERNAL_ERROR (-6)
#define STATUS_QUOTA_EXCEEDED (-7)
#define STATUS_CONFLICTING_ADDRESSES (-8)
#define STATUS_INVALID_DEVICE_STATE (-15)
#define STATUS_NO_MEMORY (-16)
#define DXGKRNL_ERR(...) ((void)0)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define InitializeListHead(p) ((p)->Flink = (p)->Blink = (p))
#define CONTAINING_RECORD(ptr, type, field) ((type *)((char *)(ptr) - offsetof(type, field)))
static void InsertTailList(PLIST_ENTRY Head, PLIST_ENTRY Entry)
{
    Entry->Flink = Head;
    Entry->Blink = Head->Blink;
    Head->Blink->Flink = Entry;
    Head->Blink = Entry;
}
static void RemoveEntryList(PLIST_ENTRY Entry)
{
    Entry->Blink->Flink = Entry->Flink;
    Entry->Flink->Blink = Entry->Blink;
}
#define ExAllocatePoolWithTag(pool, size, tag) malloc(size)
#define ExFreePoolWithTag(ptr, tag) free(ptr)
typedef struct {
    LIST_ENTRY PinListEntry;
    ULONG Count;
    BOOLEAN TrackAllocation;
    ULONGLONG GpuVirtualAddress, SizeInBytes;
} DXGKRNL_GPUVA_PIN, *PDXGKRNL_GPUVA_PIN;
typedef struct {
    ULONG Handle;
    PDXGKVMM_ALLOCATION LogicalAllocation, BackingAllocation;
    LONG References;
} DXGKRNL_GPUVA_BINDING, *PDXGKRNL_GPUVA_BINDING;
typedef struct {
    LIST_ENTRY RangeListEntry;
    ULONG State;
    ULONGLONG SizeInBytes, GpuVirtualAddress, AllocationOffset;
    BOOLEAN PagingScratch;
    struct { BOOLEAN SystemUseOnly, Zero, NoAccess, Write; } Protection;
    void *hAllocation;
    PDXGKRNL_GPUVA_BINDING Binding;
} DXGKRNL_GPUVA_RANGE, *PDXGKRNL_GPUVA_RANGE;
enum { GpuVaStateMapped, GpuVaStateReserved };
typedef struct _DXGKRNL_PROCESS {
    PDXGKRNL_ADAPTER Adapter;
    LIST_ENTRY GpuVaPinList, GpuVaRangeList;
    ULONG GpuVaLock, GpuVaRangeCount, PageTableFlushMutex;
    BOOLEAN PageTableUpdatePending;
    ULONGLONG PageTableUpdateStart, PageTableUpdateEnd;
    ULONGLONG GpuVaTotalMapped, GpuVaTotalReserved;
    HANDLE hMiniportProcess;
    BOOLEAN MiniportProcessCreated;
    LIST_ENTRY GpuVaPageTableList;
    ULONG GpuVaPageTableCount, RootPageTableEntries;
    ULONGLONG GpuVaPageTableBytes, RootPageTableAddress;
    HANDLE hRootPageTable;
    BOOLEAN RootPageTableProgrammed;
} *PDXGKRNL_PROCESS;
typedef struct {
    ULONG SubmittedFenceId[DXGK_MAX_TRACKED_NODES];
    LONG SubmittedEpoch;
} DXGKVMM_RETIRE_SNAPSHOT;
typedef ULONG KIRQL;
typedef ULONG KSPIN_LOCK;
typedef BOOLEAN KEVENT;
typedef int64_t LONGLONG;
#define _Inout_opt_
#define NotificationEvent 0
#define IO_NO_INCREMENT 0
#define STATUS_TIMEOUT 2
#define STATUS_CANCELLED (-11)
static unsigned PagingResultFrees;
#define TAG_DXGK_SUBMITDMA 1
static void TestFreePool(void *Pointer, ULONG Tag)
{
    if (Tag == TAG_DXGK_SUBMITDMA)
        PagingResultFrees++;
    free(Pointer);
}
#undef ExFreePoolWithTag
#define ExFreePoolWithTag(ptr, tag) TestFreePool(ptr, tag)
#define TAG_DXGK_GPUVA_PIN 2
#define TAG_DXGK_GPUVA_PT 3
#define TAG_DXGK_GPUVA 4
#define InterlockedIncrement(value) (++*(value))
#define InterlockedDecrement(value) (--*(value))
static void KeInitializeSpinLock(KSPIN_LOCK *Lock) { *Lock = 0; }
static void KeInitializeEvent(KEVENT *Event, ULONG Type, BOOLEAN State) { *Event = State; }
static void KeClearEvent(KEVENT *Event) { *Event = FALSE; }
static void KeSetEvent(KEVENT *Event, ULONG Increment, BOOLEAN Wait) { *Event = TRUE; }
static NTSTATUS TestWaitForPagingEvent(KEVENT *Event, ULONG Reason, ULONG Mode,
                                       BOOLEAN Alertable, LARGE_INTEGER *Timeout)
{
    return *Event ? STATUS_SUCCESS : STATUS_TIMEOUT;
}
#define STATUS_DEVICE_REMOVED (-10)
#define DXGKRNL_WARN(...) ((void)0)
#define RtlCopyMemory(dst, src, n) memcpy(dst, src, n)
#define REACTOS_WDDM_TARGET_LEVEL 2000
#define DXGKP_VIDMM_DESTROY_SUBMITTED_WORK_TIMEOUT_MS 250
static void DxgkRetireCompletedDmaBuffers(PDXGKRNL_ADAPTER adapter) {}
static ULONGLONG KeQueryInterruptTime(void) { return 0; }
static void KeAcquireSpinLock(unsigned *lock, KIRQL *irql)
{
    assert((*lock)++ == 0);
    *irql = 0;
}
static void KeReleaseSpinLock(unsigned *lock, KIRQL irql) { assert((*lock)-- == 1); }
typedef struct {
    LIST_ENTRY CacheListEntry;
    BOOLEAN PagingPoolOwned, PagingPoolQuarantined;
    D3DGPU_VIRTUAL_ADDRESS GpuVirtualAddress;
    PDXGKRNL_ADAPTER OwnerAdapter;
    ULONG SegmentId, Capacity, SubmissionStartOffset, SubmissionEndOffset;
    ULONG PrivateDataUsed, PrivateDataSize;
    PVOID PrivateData, VirtualAddress;
    PMDL PagingApertureMdl;
    LARGE_INTEGER SegmentAddress;
} DXGKRNL_DMA_BUFFER, *PDXGKRNL_DMA_BUFFER;
#define IsListEmpty(head) ((head)->Flink == (head))
#define InterlockedExchange(value, new_value) (*(value) = (new_value))
#define InterlockedDecrement(value) (--*(value))
#define KeMemoryBarrier() ((void)0)
static PLIST_ENTRY RemoveHeadList(PLIST_ENTRY head)
{
    PLIST_ENTRY entry = head->Flink;
    RemoveEntryList(entry);
    return entry;
}
static BOOLEAN RtlAreBitsClear(RTL_BITMAP *bitmap, ULONG start, ULONG count)
{
    assert(start == 0 && count == bitmap->SizeOfBitMap && count == 32);
    return *bitmap->Buffer == 0;
}
static ULONG ReleasedPoolBuffers, ReleasedPoolPlacements;
static void DxgkFreeDmaBuffer(PDXGKRNL_DMA_BUFFER buffer)
{
    if (buffer->PagingPoolOwned)
    {
        assert(buffer->OwnerAdapter != NULL);
        InsertTailList(&buffer->OwnerAdapter->PagingBufferPoolList, &buffer->CacheListEntry);
        return;
    }
    assert(!buffer->PagingPoolQuarantined && buffer->GpuVirtualAddress == 0);
    ++ReleasedPoolBuffers;
}
static NTSTATUS DxgkVidMmReleaseSegmentRange(PDXGKRNL_ADAPTER adapter, ULONG segment, ULONGLONG cookie)
{
    if (cookie == (ULONG_PTR)&adapter->PageTablePoolBitmap)
    {
        assert(segment == adapter->PageTablePoolSegmentId);
        ++ReleasedPoolPlacements;
        return STATUS_SUCCESS;
    }
    return TestReleasePlacement(adapter, segment - 1, cookie);
}
#undef DXGK_CB_FULL
#define DXGK_CB_FULL(adapter, field) ((adapter)->DestroyProcess)
#define STATUS_DELETE_PENDING (-11)
#define FORCEINLINE static inline
static BOOLEAN DxgkpGpuVaProcessDdiTableAvailable(PDXGKRNL_ADAPTER adapter) { return TRUE; }
static BOOLEAN DxgkAcquireMiniportCallback(PDXGKRNL_ADAPTER adapter) { return adapter->ProcessGateOpen; }
static void DxgkReleaseMiniportCallback(PDXGKRNL_ADAPTER adapter) {}
static ULONG DestroyProcessCalls;
static NTSTATUS DestroyProcessStatus;
static NTSTATUS TestDestroyProcessCallback(void *adapter, void *process)
{
    assert(process == NULL);
    ++DestroyProcessCalls;
    return DestroyProcessStatus;
}
typedef struct {
    ULONG FirstPage, PageCount;
    PVOID Va;
} DXGKVMM_HOST_APERTURE_RUN, *PDXGKVMM_HOST_APERTURE_RUN;
typedef struct _DXGK_HOST_APERTURE_RUN_RECORD {
    LIST_ENTRY ListEntry;
    ULONG FirstPage, PageCount;
    ULONGLONG FirstSegmentPage;
    HANDLE hAllocation;
} DXGK_HOST_APERTURE_RUN_RECORD, *PDXGK_HOST_APERTURE_RUN_RECORD;
typedef struct {
    LIST_ENTRY Runs;
    ULONG RunCount;
} DXGK_HOST_APERTURE_REGISTRY, *PDXGK_HOST_APERTURE_REGISTRY;
typedef struct {
    BOOLEAN Valid, Zero;
    ULONG Segment;
    ULONGLONG PageAddress;
} DXGK_PTE;
typedef struct {
    ULONG SegmentId, HostApertureLock, HostAperturePageSize, HostAperturePages;
    ULONG DummyPage;
    BOOLEAN HostAperture;
    LARGE_INTEGER HostApertureBase;
    RTL_BITMAP HostApertureMap;
    DXGK_HOST_APERTURE_REGISTRY HostApertureRuns;
    struct { BOOLEAN PitchAlignment, SupportsCachedCpuHostAperture; } Flags;
} DXGKRNL_SEGMENT, *PDXGKRNL_SEGMENT;
typedef struct {
    LIST_ENTRY PageTableListEntry;
    ULONG SegmentId, Bytes, CacheType;
    ULONGLONG PagingVa, SegmentOffset;
    BOOLEAN PlacementPending, InitialUpdatePending;
    PMDL SegmentMdl;
    DXGKVMM_HOST_APERTURE_RUN HostApertureRun;
    PVOID Children, KernelVa, ShadowVa;
    DXGK_PTE *Entries;
} DXGKRNL_GPUVA_PAGE_TABLE, *PDXGKRNL_GPUVA_PAGE_TABLE;
enum { DxgkPagingOpUnmapAperture, DxgkPagingOpMapAperture };
typedef struct {
    ULONG Type, DestinationSegmentId, DummyPage;
    HANDLE hMiniportDevice;
    SIZE_T OffsetInPages, NumberOfPages;
    PMDL SourceMdl;
} DXGKRNL_PAGING_OP;
#define PAGE_SIZE 4096
#define ADAPTER_SEGMENTS(Adapter) ((PDXGKRNL_SEGMENT)(Adapter)->Segments)
#define DXGKP_HOST_APERTURE_UNMAP_CHUNK 2
#define STATUS_GRAPHICS_NO_VIDEO_MEMORY (-17)
#define TAG_VIDMM_SEGMENT 0
static NTSTATUS PagingMapStatus, PagingUnmapStatus, ReleasePlacementStatus;
static ULONG PagingMapCalls, PagingUnmapCalls, PlacementReleaseCalls, FreedMdls, FreedPages;
static ULONG HostMapCalls, HostUnmapCalls, HostUnmapFailAt, HostVaUnmaps, HostAliasDrops;
static NTSTATUS HostMapStatus;
static BOOLEAN HostVaMapFails, HostAlias;
static unsigned char HostWindow[4 * PAGE_SIZE];
static void DxgkHostApertureCoreInsert(PDXGK_HOST_APERTURE_REGISTRY Registry,
                                       PDXGK_HOST_APERTURE_RUN_RECORD Record)
{
    if (Registry->Runs.Flink == NULL)
        InitializeListHead(&Registry->Runs);
    InsertTailList(&Registry->Runs, &Record->ListEntry);
    Registry->RunCount++;
}
static PDXGK_HOST_APERTURE_RUN_RECORD
DxgkHostApertureCoreRemove(PDXGK_HOST_APERTURE_REGISTRY Registry, ULONG FirstPage)
{
    PLIST_ENTRY Entry, Next;

    if (Registry->Runs.Flink == NULL || IsListEmpty(&Registry->Runs))
        return NULL;
    for (Entry = Registry->Runs.Flink; Entry != &Registry->Runs; Entry = Next)
    {
        PDXGK_HOST_APERTURE_RUN_RECORD Record =
            CONTAINING_RECORD(Entry, DXGK_HOST_APERTURE_RUN_RECORD, ListEntry);
        Next = Entry->Flink;
        if (Record->FirstPage == FirstPage)
        {
            RemoveEntryList(Entry);
            Registry->RunCount--;
            return Record;
        }
    }
    return NULL;
}
static NTSTATUS DxgkVidMmReserveApertureRange(PDXGKRNL_ADAPTER adapter, ULONG segment, PVOID va,
                                               ULONG size, ULONG alignment, ULONGLONG cookie,
                                               PULONGLONG offset, PMDL *mdl)
{
    assert(segment == 1 && size == PAGE_SIZE && va != NULL && cookie != 0);
    *offset = 4 * PAGE_SIZE;
    *mdl = malloc(1);
    assert(*mdl != NULL);
    return STATUS_SUCCESS;
}
static NTSTATUS DxgkPagingExecuteSynchronous(PDXGKRNL_ADAPTER adapter, void *device,
                                              const DXGKRNL_PAGING_OP *op)
{
    assert(op->DestinationSegmentId == 1);
    assert(op->hMiniportDevice == adapter->PagingSystemDevice->hMiniportDevice);
    assert(op->OffsetInPages == 4 && op->NumberOfPages == 1);
    if (op->Type == DxgkPagingOpMapAperture)
    {
        assert(op->SourceMdl != NULL);
        ++PagingMapCalls;
        return PagingMapStatus;
    }
    assert(op->Type == DxgkPagingOpUnmapAperture);
    ++PagingUnmapCalls;
    return PagingUnmapStatus;
}
static NTSTATUS TestReleasePlacement(void *adapter, ULONG segment, ULONGLONG cookie)
{
    assert(segment == 0 && cookie != 0);
    ++PlacementReleaseCalls;
    return ReleasePlacementStatus;
}
static void IoFreeMdl(PMDL mdl) { ++FreedMdls; free(mdl); }
static NTSTATUS DxgkpVidMmFillAperturePagingOperation(PDXGKVMM_ALLOCATION allocation,
                                                       BOOLEAN map, DXGKRNL_PAGING_OP *op)
{
    assert(!map && allocation->Resident && allocation->ApertureMdl != NULL);
    *op = (DXGKRNL_PAGING_OP){
        .Type = DxgkPagingOpUnmapAperture, .DestinationSegmentId = 1,
        .hMiniportDevice = allocation->Adapter->PagingSystemDevice->hMiniportDevice,
        .OffsetInPages = 4, .NumberOfPages = 1
    };
    return STATUS_SUCCESS;
}
static LARGE_INTEGER MmGetPhysicalAddress(PVOID va) { return (LARGE_INTEGER){0}; }
static void MmFreeContiguousMemorySpecifyCache(PVOID va, ULONG size, ULONG cache)
{
    ++FreedPages;
    free(va);
}
static void MmUnmapIoSpace(PVOID va, SIZE_T size) { ++HostVaUnmaps; }
#define MmCached 0
#define MmWriteCombined 1
static PVOID MmMapIoSpace(LARGE_INTEGER address, SIZE_T size, ULONG cache)
{
    assert(address.QuadPart == PAGE_SIZE && size == sizeof(HostWindow));
    return HostVaMapFails ? NULL : HostWindow;
}
static NTSTATUS DxgkDetachBootScreen(LARGE_INTEGER base, ULONG pageSize, ULONG first, ULONG count)
{
    assert(base.QuadPart == PAGE_SIZE && pageSize == PAGE_SIZE && first == 0 && count == 4);
    return STATUS_SUCCESS;
}
static NTSTATUS DxgkGpuVaMapCpuHostAperture(PDXGKRNL_ADAPTER adapter, HANDLE allocation, WORD segment,
                                           UINT64 count, UINT32 *pages, UINT64 *segmentPages)
{
    assert(allocation != NULL && count == 4 && segment == 1);
    for (UINT32 i = 0; i < count; ++i)
        assert(pages[i] == i && segmentPages[i] == i + 2);
    ++HostMapCalls;
    return HostMapStatus;
}
static void GpuVaPoolFree(PDXGKRNL_ADAPTER adapter, ULONGLONG offset, ULONG size)
{
    assert(!"test does not allocate a virtual pool slot");
}
static VOID GpuVaFreeRange(PDXGKRNL_GPUVA_RANGE Range) { free(Range); }
static NTSTATUS DxgkGpuVaUnmapCpuHostAperture(PDXGKRNL_ADAPTER adapter, UINT32 count,
                                            UINT32 *pages, WORD segment)
{
    assert(!HostAlias && (count == 2 || count == 4) && segment == 1);
    return ++HostUnmapCalls == HostUnmapFailAt ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
}
static ULONG RtlFindClearBitsAndSet(RTL_BITMAP *bitmap, ULONG count, ULONG hint)
{
    const ULONG mask = (1u << count) - 1;
    for (ULONG first = hint; first + count <= bitmap->SizeOfBitMap; ++first)
    {
        if ((*bitmap->Buffer & (mask << first)) == 0)
        {
            *bitmap->Buffer |= mask << first;
            return first;
        }
    }
    return MAXULONG;
}
static VOID RtlClearBits(RTL_BITMAP *bitmap, ULONG first, ULONG count)
{
    *bitmap->Buffer &= ~(((1u << count) - 1) << first);
}
static NTSTATUS DxgkpVidMmUnmapUserMappings(PDXGKVMM_ALLOCATION allocation, BOOLEAN includeActive)
{
    if (HostAlias)
    {
        assert(includeActive || allocation->UserModeMappingCount == 0);
        HostAlias = FALSE;
        ++HostAliasDrops;
    }
    return STATUS_SUCCESS;
}
static void TestWaitForHostApertureLock(ULONG *lock, int reason, int mode, BOOLEAN alert, PVOID timeout)
{
    assert((*lock)++ == 0);
}
static void KeDelayExecutionThread(int mode, BOOLEAN alertable, LARGE_INTEGER *interval)
{
    assert(!"test uses an expired timeout");
}
enum {
    D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP, D3DDDI_UPDATEGPUVIRTUALADDRESS_UNMAP,
    D3DDDI_UPDATEGPUVIRTUALADDRESS_COPY, D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP_PROTECT
};
typedef struct {
    ULONG OperationType;
    struct { ULONGLONG BaseAddress, SizeInBytes; ULONG hAllocation; } Map, MapProtect;
    struct { ULONGLONG BaseAddress, SizeInBytes; } Unmap;
    struct { ULONGLONG DestAddress, SourceAddress, SizeInBytes; } Copy;
} D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION;
static ULONG PteWrites;
static void ExAcquireFastMutex(ULONG *lock) { assert((*lock)++ == 0); }
static void ExReleaseFastMutex(ULONG *lock) { assert((*lock)-- == 1); }
static BOOLEAN DxgkGpuVaPageTableReady(PDXGKRNL_ADAPTER adapter, PDXGKRNL_PROCESS process)
{
    return process->Adapter == adapter;
}
typedef ULONG DXGKRNL_GPUVA_STATE;
#define GpuVaListAllowsExecute(...) TRUE
static BOOLEAN DxgkGpuVaCpuUpdatable(PDXGKRNL_ADAPTER adapter) { return TRUE; }
static NTSTATUS GpuVaEnsureRootPageTable(PDXGKRNL_PROCESS process) { return STATUS_SUCCESS; }
static BOOLEAN GpuVaCountList(PLIST_ENTRY head, ULONG limit, ULONG *count) { *count = 0; return TRUE; }
static NTSTATUS GpuVaCloneList(PLIST_ENTRY source, PLIST_ENTRY clone)
{
    InitializeListHead(clone);
    return STATUS_SUCCESS;
}
static void GpuVaMoveList(PLIST_ENTRY dest, PLIST_ENTRY source)
{
    assert(source->Flink == source);
    InitializeListHead(dest);
}
static void GpuVaFreeList(PLIST_ENTRY head) { assert(head->Flink == head); }
static BOOLEAN GpuVaGetReservationForRange(PLIST_ENTRY head, ULONGLONG address, ULONGLONG size, BOOLEAN release,
                                           ULONGLONG *base, ULONGLONG *reserved)
{
    *base = 0x1000;
    *reserved = 0x3000;
    return address >= *base && address < *base + *reserved && size <= *base + *reserved - address;
}
#define GpuVaApplyMapOperation(...) STATUS_SUCCESS
#define GpuVaApplyUnmapOperation(...) STATUS_SUCCESS
#define GpuVaApplyCopyOperation(...) STATUS_SUCCESS
#define DxgkGpuVaRecordEvent(...) ((void)0)
static NTSTATUS GpuVaRewriteSpanPtes(PDXGKRNL_ADAPTER adapter, PDXGKRNL_PROCESS process,
                                    ULONGLONG address, ULONGLONG size)
{
    assert(process->GpuVaLock == 1);
    ++PteWrites;
    return STATUS_SUCCESS;
}
'''

softgpu_fixture = r'''
#define APIENTRY
#define DPRINT(...) ((void)0)
#define SOFTGPU_DEVICE_MAGIC 0x44504753
#define SOFTGPU_PROCESS_MAGIC 0x32475053
typedef struct {
    ULONG Magic;
    unsigned FenceLock;
    LONG Stopped;
    LIST_ENTRY ProcessList;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef struct {
    LIST_ENTRY AdapterProcessEntry;
    ULONG Magic;
    HANDLE hDxgkProcess;
    PSOFTGPU_DEVICE Adapter;
    ULONG Root;
} SOFTGPU_PROCESS, *PSOFTGPU_PROCESS;
typedef struct {
    HANDLE hDxgkProcess, hKmdProcess;
    struct { BOOLEAN SystemProcess; ULONG Value; } Flags;
} DXGKARG_CREATEPROCESS;
static void SoftGpuGpuVaRootClear(ULONG *root) { *root = 0; }
static ULONG SoftGpuProcessAllocations, SoftGpuProcessFrees;
static void *SoftGpuTestAllocate(SIZE_T Size) { ++SoftGpuProcessAllocations; return malloc(Size); }
static void SoftGpuTestFree(PVOID Ptr) { ++SoftGpuProcessFrees; free(Ptr); }
#undef ExAllocatePoolWithTag
#undef ExFreePoolWithTag
#define ExAllocatePoolWithTag(pool, size, tag) SoftGpuTestAllocate(size)
#define ExFreePoolWithTag(ptr, tag) SoftGpuTestFree(ptr)
'''

harness = r'''
static int Failures;

static void Check(int Condition, const char *What)
{
    if (!Condition)
    {
        printf("FAIL %s\n", What);
        Failures++;
    }
}

static void TestRetireAfterReset(ULONG Segment)
{
    typeof(*TestAdapter) Adapter = {
        .KmdExclusiveOwnerThread = &Thread, .SubmitDmaStopping = 1,
        .VidMmTransferPendingSegment = Segment,
    };
    ExpectedTransferSegment = Segment;
    Retired = FALSE;
    Retires = Releases = 0;
    Adapter.MiniportDeviceContext = TestAdapter = &Adapter;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, NULL, FALSE, FALSE) == STATUS_NOT_SUPPORTED &&
          Retires == 0, "ordinary transfer remains blocked during reset");
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, NULL, FALSE, TRUE) == STATUS_DEVICE_NOT_READY &&
          Retires == 1 && Releases == 0 && (ULONG)Adapter.VidMmTransferPendingSegment == Segment,
          "reset without fence confirmation retains the hold");
    Retired = TRUE;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, NULL, FALSE, TRUE) == STATUS_SUCCESS &&
          Retires == 2 && Releases == 1 && Adapter.VidMmTransferPendingSegment == 0 &&
          KmdCalls == 0 && Adapter.VidMmTransferMutex == 0,
          "a late fence releases only its hold under KMD exclusivity");
}

static void TestPendingTransferRequestsReset(ULONG Segment)
{
    typeof(*TestAdapter) Adapter = {0};
    ULONG Backing;
    typeof(*TestAllocation) Allocation = {
        .SegmentId = Segment, .SegmentOffset = 4096, .SystemMemory = &Backing, .Size = sizeof(Backing),
    };
    TestAllocation = &Allocation;
    Adapter.MiniportDeviceContext = TestAdapter = &Adapter;
    ExpectedTransferSegment = Segment;
    Retired = ReportPending = FALSE;
    Releases = Holds = Requests = 0;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, FALSE, FALSE) == STATUS_NOT_SUPPORTED &&
          Holds == 1 && Releases == 1 && Requests == 0 && Adapter.VidMmTransferPendingSegment == 0,
          "an unsubmitted copy releases the hold and does not queue TDR");
    ExpectUpload = TRUE;
    Allocation.Cached = TRUE;
    Allocation.SysMemPagesMdl = &Backing;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, TRUE, FALSE) == STATUS_NOT_SUPPORTED,
          "an upload from cached MDL memory needs no special copy");
    Allocation.Cached = FALSE;
    ExpectStreaming = TRUE;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, TRUE, FALSE) == STATUS_NOT_SUPPORTED,
          "an upload from WC MDL memory requests streaming");
    Allocation.SysMemPagesMdl = NULL;
    Allocation.SysMemContiguousWc = TRUE;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, TRUE, FALSE) == STATUS_NOT_SUPPORTED,
          "an upload from contiguous WC memory requests streaming");
    ExpectUpload = ExpectStreaming = FALSE;
    Holds = Releases = 0;
    ReportPending = TRUE;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, FALSE, FALSE) == STATUS_IO_TIMEOUT &&
          Holds == 1 && Releases == 0 && Requests == 1 &&
          (ULONG)Adapter.VidMmTransferPendingSegment == Segment &&
          KmdCalls == 0 && Adapter.VidMmTransferMutex == 0,
          "an unretired copy queues TDR with its hold intact and without another WDDM submission");
    Retires = 0;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, FALSE, FALSE) == STATUS_DEVICE_BUSY &&
          Retires == 1 && Holds == 1 && Releases == 0,
          "a retry in the pending segment cannot fall back to a CPU copy");
    Adapter.SubmitDmaStopping = 1;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, FALSE, FALSE) == STATUS_DEVICE_BUSY &&
          Retires == 1 && Holds == 1 && Releases == 0,
          "closing KMD submission does not permit a CPU copy in the held segment");
    Adapter.SubmitDmaStopping = 0;
    NoInterface = TRUE;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, FALSE, FALSE) == STATUS_DEVICE_BUSY &&
          Retires == 1 && Holds == 1 && Releases == 0,
          "losing access to the optional interface does not permit a CPU copy in the held segment");
    NoInterface = FALSE;
    Allocation.SegmentId = 3 - Segment;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, TRUE, FALSE) == STATUS_NOT_SUPPORTED &&
          Retires == 2 && Holds == 1 && Releases == 0,
          "a copy in a different segment can still fall back to the CPU");
    Allocation.SegmentId = Segment;
    Retired = TRUE;
    ReportPending = FALSE;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, FALSE, FALSE) == STATUS_NOT_SUPPORTED &&
          Retires == 3 && Holds == 2 && Releases == 2 && Requests == 1 &&
          Adapter.VidMmTransferPendingSegment == 0,
          "after retirement, an unsubmitted copy may fall back in the original segment");
    TestAllocation = NULL;
}

static void TestDirectUploadQuarantine(void)
{
    typeof(*TestAdapter) Adapter = {0};
    ULONG Backing, Mdl, Owner;
    typeof(*TestAllocation) Allocation = {
        .Adapter = &Adapter, .SegmentId = 1, .SegmentOffset = 4096,
        .SystemMemory = &Backing, .Size = sizeof(Backing),
        .SysMemPagesMdl = &Mdl, .ResidencyTransactionOwner = &Owner,
    };
    TestAllocation = &Allocation;
    Adapter.MiniportDeviceContext = TestAdapter = &Adapter;
    ExpectedTransferSegment = 1;
    ExpectUpload = ExpectStreaming = TRUE;
    ReportPending = DirectPending = DirectSupported = FALSE;
    DirectQueries = DirectUploads = StagedTransfers = 0;
    Releases = Holds = Requests = 0;

    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, TRUE, FALSE) == STATUS_NOT_SUPPORTED &&
          DirectQueries == 1 && DirectUploads == 0 && StagedTransfers == 1,
          "v3 is negotiated when the miniport does not implement v4");
    DirectSupported = TRUE;
    Allocation.UserModeMappingCount = 1;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, TRUE, FALSE) == STATUS_NOT_SUPPORTED &&
          DirectQueries == 1 && StagedTransfers == 2, "no GPU access to backing with a user mapping");
    Allocation.UserModeMappingCount = 0;
    DirectStatus = STATUS_SUCCESS;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, TRUE, FALSE) == STATUS_SUCCESS &&
          DirectUploads == 1 && StagedTransfers == 2 && Holds == Releases,
          "completed direct upload releases its placement hold without staging");
    DirectStatus = STATUS_NOT_SUPPORTED;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, TRUE, FALSE) == STATUS_NOT_SUPPORTED &&
          DirectUploads == 2 && StagedTransfers == 3 && Holds == Releases,
          "safely declined direct upload may fall back");

    Releases = Holds = 0;
    DirectPending = TRUE;
    Check(DxgkpVidMmTrySegmentTransfer(&Adapter, &Allocation, TRUE, FALSE) == STATUS_IO_TIMEOUT &&
          Allocation.PagingContentUncertain && Adapter.VidMmPlacementHoldCount == 1 &&
          !Allocation.PagingTransferMdl && Allocation.SysMemPagesMdl == &Mdl &&
          Holds == 1 && !Releases && Requests == 1 && StagedTransfers == 3,
          "pending v4 upload cannot fall back and retains the allocation-owned MDL once");
    Check(DxgkpVidMmForgetPagingContent(&Allocation) == STATUS_DEVICE_NOT_READY &&
          Allocation.SysMemPagesMdl == &Mdl,
          "paging cleanup cannot release the borrowed source while the adapter is alive");
    Adapter.MiniportDeviceStopped = TRUE;
    Check(DxgkpVidMmForgetPagingContent(&Allocation) == STATUS_SUCCESS &&
          !Allocation.PagingContentUncertain && !Adapter.VidMmPlacementHoldCount &&
          Allocation.SysMemPagesMdl == &Mdl,
          "confirmed stop clears quarantine without freeing the allocation-owned MDL");
    TestAllocation = NULL;
    ExpectUpload = ExpectStreaming = DirectSupported = DirectPending = FALSE;
}

static void TestUpdateWhilePinned(void)
{
    typeof(*TestAdapter) Adapter = {0};
    typeof(*((PDXGKRNL_PROCESS)0)) Process = {.Adapter = &Adapter};
    DXGKRNL_GPUVA_PIN Pin = {
        .PinListEntry = {&Process.GpuVaPinList},
        .Count = 1, .GpuVirtualAddress = 0x2080, .SizeInBytes = 4,
    };
    D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION Operations[] = {
        {.OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_COPY, .Copy = {0x1000, 0x2000, 0x1000}},
        {.OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_UNMAP, .Unmap = {0x2000, 0x1000}},
    };
    const D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION Overlaps[] = {
        {.OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP, .Map = {0x2000, 0x1000}},
        {.OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_UNMAP, .Unmap = {0x2000, 0x1000}},
        {.OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_COPY, .Copy = {0x2000, 0x1000, 0x1000}},
        {.OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_MAP_PROTECT, .MapProtect = {0x2000, 0x1000}},
    };

    InitializeListHead(&Process.GpuVaRangeList);
    Process.GpuVaPinList.Flink = &Pin.PinListEntry;
    for (UINT i = 0; i < sizeof(Overlaps) / sizeof(Overlaps[0]); ++i)
    {
        PteWrites = 0;
        Check(DxgkpGpuVaUpdateWorker(&Adapter, &Process, &Overlaps[i], 1, TRUE) == STATUS_DEVICE_BUSY &&
              PteWrites == 0 && Process.GpuVaLock == 0, "a pinned destination survives every update kind");
    }
    PteWrites = 0;
    Check(DxgkpGpuVaUpdateWorker(&Adapter, &Process, Operations, 2, TRUE) == STATUS_DEVICE_BUSY &&
          PteWrites == 0, "a conflict in the second operation prevents the entire batch from updating PTEs");
    PteWrites = 0;
    Check(DxgkpGpuVaUpdateWorker(&Adapter, &Process, Operations, 1, TRUE) == STATUS_SUCCESS &&
          PteWrites == 1, "copy can read a pinned source into an unpinned destination");
    InitializeListHead(&Process.GpuVaPinList);
    Check(DxgkpGpuVaUpdateWorker(&Adapter, &Process, Operations, 2, TRUE) == STATUS_SUCCESS &&
          PteWrites == 3, "the rejected batch succeeds after unpin");
}

static void TestCommandMappingSpan(void)
{
    typeof(*TestAdapter) Adapter = {0};
    typeof(*((PDXGKRNL_PROCESS)0)) Process = {.Adapter = &Adapter};
    DXGKRNL_GPUVA_RANGE Ranges[] = {
        {.GpuVirtualAddress = 0x1000, .SizeInBytes = 0x1000, .State = GpuVaStateMapped,
         .Protection.SystemUseOnly = TRUE},
        {.GpuVirtualAddress = 0x2000, .SizeInBytes = 0x1000, .State = GpuVaStateMapped,
         .Protection.SystemUseOnly = TRUE},
    };
    D3DDDI_UPDATEGPUVIRTUALADDRESS_OPERATION Unmap = {
        .OperationType = D3DDDI_UPDATEGPUVIRTUALADDRESS_UNMAP, .Unmap = {0x2000, 0x1000},
    };
    BOOLEAN Pinned = FALSE;

    InitializeListHead(&Process.GpuVaPinList);
    Process.GpuVaRangeList.Flink = &Ranges[0].RangeListEntry;
    Ranges[0].RangeListEntry.Flink = &Ranges[1].RangeListEntry;
    Ranges[1].RangeListEntry.Flink = &Process.GpuVaRangeList;
    Check(DxgkGpuVaPinCommandRange(&Adapter, &Process, 0x1ff0, 0x20, &Pinned) && Pinned,
          "a command spanning two consecutive mappings can be pinned");
    InitializeListHead(&Process.GpuVaRangeList);
    PteWrites = 0;
    Check(DxgkpGpuVaUpdateWorker(&Adapter, &Process, &Unmap, 1, TRUE) == STATUS_DEVICE_BUSY &&
          PteWrites == 0, "the command tail blocks changes to the second page");

    DxgkGpuVaUnpinTrackedRange(&Process, 0x1ff0, 0x20);
    Process.GpuVaRangeList.Flink = &Ranges[0].RangeListEntry;
    Ranges[0].RangeListEntry.Flink = &Process.GpuVaRangeList;
    Check(!DxgkGpuVaPinCommandRange(&Adapter, &Process, 0x1ff0, 0x20, &Pinned) && !Pinned,
          "a command beginning in VidMm cannot cross an unmapped page");
    Check(!DxgkGpuVaPinCommandRange(&Adapter, &Process, 0xff0, 0x20, &Pinned) && !Pinned,
          "a command beginning in a hole cannot enter a VidMm mapping as private");

    Ranges[0].Protection.SystemUseOnly = FALSE;
    typeof(*Ranges[0].Binding) Binding = {.Handle = 1};
    typeof(*Binding.LogicalAllocation) Logical = {.Destroying = 1};
    typeof(*Binding.BackingAllocation) Backing = {.ReferenceCount = 1};
    Binding.LogicalAllocation = &Logical;
    Binding.BackingAllocation = &Backing;
    Ranges[0].hAllocation = (HANDLE)(uintptr_t)Binding.Handle;
    Ranges[0].Binding = &Binding;
    Check(!DxgkGpuVaPinCommandRange(&Adapter, &Process, 0x1100, 0x20, &Pinned) && !Pinned,
          "a destroying mapping cannot be reinterpreted as a private command");
    Ranges[0].State = GpuVaStateReserved;
    Ranges[0].Binding = NULL;
    Check(!DxgkGpuVaPinCommandRange(&Adapter, &Process, 0x1100, 0x20, &Pinned) && !Pinned,
          "a VidMm reservation with no backing cannot masquerade as a private command");
    Check(!DxgkGpuVaPinCommandRange(&Adapter, &Process, 0xff0, 0x20, &Pinned) && !Pinned,
          "a private command cannot overlap a VidMm reservation");
    Check(DxgkGpuVaPinCommandRange(&Adapter, &Process, 0xff0, 0x10, &Pinned) && !Pinned,
          "a private command ending before a VidMm reservation is still valid");

    InitializeListHead(&Process.GpuVaPinList);
    Check(DxgkGpuVaPinCommandRange(&Adapter, &Process, 0x5000, 0x20, &Pinned) && !Pinned,
          "a wholly private command still needs no VidMm pin");
    Check(!DxgkGpuVaPinCommandRange(&Adapter, &Process, MAXULONGLONG - 15, 0x20, &Pinned) && !Pinned,
          "an overflowing command span cannot be accepted as private");
}

static void TestCommandPinsDuringDestroy(void)
{
    typeof(*TestAdapter) Adapter = {0};
    typeof(*((PDXGKRNL_PROCESS)0)) Process = {.Adapter = &Adapter};
    DXGKVMM_ALLOCATION Backing = {.ReferenceCount = 1};
    DXGKVMM_ALLOCATION Aliases[3] = {{0}};
    typeof(*Aliases[0].Device) Device = {.ProcessRecord = &Process};
    DXGKVMM_RETIRE_SNAPSHOT Snapshot = {0};
    typeof(*((PDXGKRNL_GPUVA_RANGE)0)->Binding) Bindings[] = {
        {1, &Aliases[0], &Backing, 1},
        {2, &Aliases[1], &Backing, 1},
        {3, &Aliases[2], &Backing, 1},
    };
    DXGKRNL_GPUVA_RANGE Ranges[3] = {0};
    BOOLEAN Pinned = FALSE;

    InitializeListHead(&Process.GpuVaRangeList);
    InitializeListHead(&Process.GpuVaPinList);
    for (UINT i = 0; i < 3; ++i)
    {
        Aliases[i].BackingAllocation = &Backing;
        Aliases[i].Device = &Device;
        Ranges[i].State = GpuVaStateMapped;
        Ranges[i].GpuVirtualAddress = (i + 1) * 0x1000;
        Ranges[i].SizeInBytes = 0x1000;
        Ranges[i].hAllocation = (HANDLE)(uintptr_t)Bindings[i].Handle;
        Ranges[i].Binding = &Bindings[i];
        InsertTailList(&Process.GpuVaRangeList, &Ranges[i].RangeListEntry);
    }
    Check(DxgkpGpuVaPinRange(&Adapter, &Process, 0x1ff0, 0x20, FALSE, FALSE, NULL),
          "a non-command owner can pin exactly the same span");
    Check(DxgkGpuVaPinCommandRange(&Adapter, &Process, 0x1ff0, 0x20, &Pinned) && Pinned &&
          DxgkGpuVaPinCommandRange(&Adapter, &Process, 0x1ff0, 0x20, &Pinned) && Pinned,
          "two packets each take a command pin before dispatch");
    Aliases[1].Destroying = TRUE;
    Check(DxgkGpuVaAllocationHasTrackedPins(&Process, &Aliases[0]) &&
          DxgkGpuVaAllocationHasTrackedPins(&Process, &Aliases[1]) &&
          !DxgkGpuVaAllocationHasTrackedPins(&Process, &Aliases[2]),
          "destroy sees both mappings of a queued command, not unrelated aliases of the same backing");
    Check(DxgkpVidMmWaitForAllocationReferences(&Adapter, &Aliases[1], 0, &Snapshot) == STATUS_IO_TIMEOUT,
          "an empty hardware fence snapshot is not proof of retirement for a queued command");
    DxgkGpuVaUnpinTrackedRange(&Process, 0x1ff0, 0x20);
    Check(DxgkGpuVaAllocationHasTrackedPins(&Process, &Aliases[1]),
          "retiring the first packet does not release the second packet's mapping");
    DxgkGpuVaUnpinTrackedRange(&Process, 0x1ff0, 0x20);
    Check(!DxgkGpuVaAllocationHasTrackedPins(&Process, &Aliases[1]) &&
          GpuVaRangeIsPinned(&Process, 0x2000, 0x1000) &&
          DxgkpVidMmWaitForAllocationReferences(&Adapter, &Aliases[1], 0, &Snapshot) == STATUS_SUCCESS,
          "destroy no longer waits after the last command, but the non-command pin remains");
    DxgkGpuVaUnpinRange(&Process, 0x1ff0, 0x20);
    Check(Process.GpuVaPinList.Flink == &Process.GpuVaPinList,
          "all pin bookkeeping is released");
}

static void TestCommandBackingPins(void)
{
    typeof(*TestAdapter) Adapter = {0};
    typeof(*((PDXGKRNL_PROCESS)0)) Process = {.Adapter = &Adapter, .RootPageTableProgrammed = TRUE};
    DXGKVMM_ALLOCATION A = {.Resident = TRUE, .SegmentId = 2, .SegmentOffset = 0x4000,
                         .Size = 0x3000, .Adapter = &Adapter};
    DXGKVMM_ALLOCATION B = {.SegmentId = 0, .SegmentOffset = 0x8000, .Size = 0x3000};
    DXGKRNL_GPUVA_BINDING Bindings[] = {
        {1, &A, &A, 1}, {2, &B, &B, 1}
    };
    DXGKRNL_GPUVA_RANGE Ranges[] = {
        {.GpuVirtualAddress = 0x1000, .SizeInBytes = 0x1000, .State = GpuVaStateMapped,
         .AllocationOffset = 0x1000, .Binding = &Bindings[0], .hAllocation = (HANDLE)1},
        {.GpuVirtualAddress = 0x2000, .SizeInBytes = 0x1000, .State = GpuVaStateMapped,
         .Binding = &Bindings[1], .hAllocation = (HANDLE)2},
    };
    PDXGKRNL_GPUVA_COMMAND_BACKING Pin = NULL;
    BOOLEAN Pinned = FALSE;

    InitializeListHead(&Process.GpuVaRangeList);
    InitializeListHead(&Process.GpuVaPinList);
    InsertTailList(&Process.GpuVaRangeList, &Ranges[0].RangeListEntry);
    InsertTailList(&Process.GpuVaRangeList, &Ranges[1].RangeListEntry);
    A.ReferenceCount = B.ReferenceCount = 1;
    CommandPtes[1] = (DXGK_PTE){TRUE, FALSE, 2, 0x5000};
    CommandPtes[2] = (DXGK_PTE){TRUE, FALSE, 0, 0x8000};
    Check(DxgkGpuVaPinCommandRange(&Adapter, &Process, 0x1ff0, 0x20, &Pinned) && Pinned,
          "placement check starts with a tracked command mapping");
    Check(DxgkGpuVaPinCommandBacking(&Process, 0x1ff0, 0x20, &Pin) == STATUS_SUCCESS &&
          Pin && A.SubmissionResidencyPinCount == 1 && B.SubmissionResidencyPinCount == 1,
          "straddling local and system mappings retains both physical placements");
    Check(DxgkpVidMmRecoverAllocationOwned(&A) == STATUS_SUCCESS && A.Resident &&
          A.SegmentId == 2 && A.SegmentOffset == 0x4000,
          "reset cannot recycle the placement of a command still owned by the scheduler");
    DxgkGpuVaUnpinCommandBacking(Pin);
    Check(!A.SubmissionResidencyPinCount && !B.SubmissionResidencyPinCount &&
          !A.GpuVaCommandPinCount && !B.GpuVaCommandPinCount &&
          Bindings[0].References == 1 && Bindings[1].References == 1,
          "retirement returns both placement pins and binding references");

    A.SubmissionResidencyPinCount = A.GpuVaMappingPinCount = 1;
    Check(DxgkpVidMmRecoverAllocationOwned(&A) == STATUS_SUCCESS && A.Resident &&
          A.SegmentId == 2 && A.SegmentOffset == 0x4000,
          "reset cannot recycle the placement of an unconfirmed mapping detach");
    A.SubmissionResidencyPinCount = A.GpuVaMappingPinCount = 0;

    B.SegmentOffset += PAGE_SIZE;
    Check(DxgkGpuVaPinCommandBacking(&Process, 0x1ff0, 0x20, &Pin) == STATUS_GRAPHICS_INVALID_ALLOCATION_USAGE &&
          !Pin && !A.SubmissionResidencyPinCount && !B.SubmissionResidencyPinCount &&
          Bindings[0].References == 1 && Bindings[1].References == 1,
          "stale PTE in the second range rejects admission and unwinds the first pin");
    B.SegmentOffset -= PAGE_SIZE;
    B.ResidencyTransactionOwner = &B;
    Check(DxgkGpuVaPinCommandBacking(&Process, 0x1ff0, 0x20, &Pin) == STATUS_DEVICE_BUSY &&
          !Pin && !A.SubmissionResidencyPinCount && !B.SubmissionResidencyPinCount,
          "an active transfer cannot be waited on or pinned under the GPUVA lock");
    B.ResidencyTransactionOwner = NULL;
    Process.PageTableUpdatePending = TRUE;
    Process.PageTableUpdateStart = 0x2000;
    Process.PageTableUpdateEnd = 0x3000;
    Check(DxgkGpuVaPinCommandBacking(&Process, 0x1ff0, 0x20, &Pin) == STATUS_DEVICE_NOT_READY &&
          !Pin && !A.SubmissionResidencyPinCount && !B.SubmissionResidencyPinCount,
          "a matching but unpublished PTE may not execute");
    Process.PageTableUpdatePending = FALSE;
    Process.PageTableFlushMutex = 1;
    Check(DxgkGpuVaPinCommandBacking(&Process, 0x1ff0, 0x20, &Pin) == STATUS_DEVICE_BUSY && !Pin,
          "a flush in flight may not be mistaken for clean hardware PTEs");
    DxgkGpuVaUnpinTrackedRange(&Process, 0x1ff0, 0x20);
}

static void TestPresentMappingPins(void)
{
    typeof(*TestAdapter) Adapter = {0};
    typeof(*((PDXGKRNL_PROCESS)0)) Process = {.Adapter = &Adapter};
    DXGKVMM_ALLOCATION Logical = {.Handle = 1};
    DXGKVMM_ALLOCATION Alias = {.Handle = 1};
    DXGKVMM_ALLOCATION Backing = {.Size = 0x2000};
    DXGKVMM_ALLOCATION OtherBacking = {.Size = 0x2000};
    typeof(*((PDXGKRNL_GPUVA_RANGE)0)->Binding) Bindings[] = {
        {1, &Logical, &Backing},
        {1, &Alias, &Backing},
        {1, &Logical, &OtherBacking},
    };
    DXGKRNL_GPUVA_RANGE Ranges[] = {
        {.GpuVirtualAddress = 0x1000, .SizeInBytes = 0x1000,
         .State = GpuVaStateMapped, .Binding = &Bindings[0],
         .hAllocation = (HANDLE)(uintptr_t)1, .Protection.Write = TRUE},
        {.GpuVirtualAddress = 0x2000, .SizeInBytes = 0x1000, .AllocationOffset = 0x1000,
         .State = GpuVaStateMapped, .Binding = &Bindings[0],
         .hAllocation = (HANDLE)(uintptr_t)1},
    };
    D3DGPU_VIRTUAL_ADDRESS Address;

    InitializeListHead(&Process.GpuVaRangeList);
    InitializeListHead(&Process.GpuVaPinList);
    InsertTailList(&Process.GpuVaRangeList, &Ranges[0].RangeListEntry);
    InsertTailList(&Process.GpuVaRangeList, &Ranges[1].RangeListEntry);
    Check(!DxgkGpuVaPinPresentMapping(&Adapter, &Process, 0, 0, &Logical, &Backing, TRUE, &Address) &&
          Address == 0 && IsListEmpty(&Process.GpuVaPinList),
          "a destination may not borrow a span with a read-only tail");
    Check(DxgkGpuVaPinPresentMapping(&Adapter, &Process, 0, 0, &Logical, &Backing, FALSE, &Address) &&
          Address == 0x1000 && DxgkGpuVaAllocationHasTrackedPins(&Process, &Logical),
          "a source can borrow a contiguous split mapping and retains its logical identity");
    DxgkGpuVaUnpinTrackedRange(&Process, Address, Backing.Size);
    Ranges[1].Protection.Write = TRUE;
    Ranges[1].Binding = &Bindings[1];
    Check(!DxgkGpuVaPinPresentMapping(&Adapter, &Process, 0x1000, 0, &Logical, &Backing, TRUE, &Address),
          "a cached address cannot mix logical aliases even with the same handle and backing");
    Ranges[1].Binding = &Bindings[2];
    Check(!DxgkGpuVaPinPresentMapping(&Adapter, &Process, 0x1000, 0, &Logical, &Backing, TRUE, &Address),
          "a cached address cannot include a slice remapped onto another backing");
    Ranges[1].Binding = &Bindings[0];
    Ranges[1].AllocationOffset = 0;
    Check(!DxgkGpuVaPinPresentMapping(&Adapter, &Process, 0x1000, 0, &Logical, &Backing, TRUE, &Address) &&
          IsListEmpty(&Process.GpuVaPinList),
          "a repeating offset is not a linear mapping and failure leaves no partial pins");
    Ranges[1].AllocationOffset = 0x1000;
    Check(DxgkGpuVaPinPresentMapping(&Adapter, &Process, 0x1000, 0, &Logical, &Backing, TRUE, &Address),
          "a complete writable mapping is accepted at the cached address");
    Logical.Destroying = TRUE;
    Check(!DxgkGpuVaPinPresentMapping(&Adapter, &Process, 0x1000, 0, &Logical, &Backing, TRUE, &Address) &&
          DxgkGpuVaAllocationHasTrackedPins(&Process, &Logical),
          "destruction blocks new Present pins but observes the pending pass");
    DxgkGpuVaUnpinTrackedRange(&Process, 0x1000, Backing.Size);
    Check(IsListEmpty(&Process.GpuVaPinList), "Present retirement drops exactly one pin");
}

static void TestPagingPacketResults(void)
{
    PDXGKRNL_PAGING_RESULT Result = DxgkPagingCreateResult();
    VIDSCH_DMA_PACKET First = {.PagingResult = Result};
    VIDSCH_DMA_PACKET Second = {.PagingResult = Result};
    unsigned Frees = PagingResultFrees;

    Check(Result != NULL, "paging result can be allocated");
    Check(DxgkPagingWaitForResult(Result, 0) == STATUS_SUCCESS,
          "a synchronous no-work operation does not need a fence");
    DxgkPagingReferencePacketResult(Result);
    VidSchpCompletePagingResult(&First, STATUS_CANCELLED);
    DxgkPagingReferencePacketResult(Result);
    Check(DxgkPagingWaitForResult(Result, 0) == STATUS_IO_TIMEOUT,
          "a new pass reopens the wait even after an earlier pass aborted");
    VidSchpCompletePagingResult(&Second, STATUS_SUCCESS);
    VidSchpCompletePagingResult(&Second, STATUS_CANCELLED);
    Check(DxgkPagingWaitForResult(Result, 0) == STATUS_CANCELLED,
          "a later completion and duplicate cleanup cannot overwrite an aborted pass");
    DxgkPagingDereferenceResult(Result);
    Check(PagingResultFrees == Frees + 1, "the aggregate is freed once");

    Result = DxgkPagingCreateResult();
    First.PagingResult = Result;
    DxgkPagingReferencePacketResult(Result);
    Check(DxgkPagingWaitForResult(Result, 0) == STATUS_IO_TIMEOUT,
          "a missing retirement is not success");
    DxgkPagingDereferenceResult(Result);
    Check(PagingResultFrees == Frees + 1, "late packets keep the result alive after timeout");
    VidSchpCompletePagingResult(&First, STATUS_SUCCESS);
    Check(PagingResultFrees == Frees + 2, "the last late packet releases the result");

    Result = DxgkPagingCreateResult();
    First.PagingResult = Result;
    DxgkPagingReferencePacketResult(Result);
    VidSchpCompletePagingResult(&First, STATUS_PENDING);
    Check(DxgkPagingWaitForResult(Result, 0) == STATUS_DEVICE_NOT_READY,
          "an informational terminal response is not successful paging");
    DxgkPagingDereferenceResult(Result);
}

static void TestScratchRetirement(void)
{
    typeof(*TestAdapter) Adapter = {0};
    struct _DXGKRNL_PROCESS Process = {.Adapter = &Adapter};
    TEST_PAGING_DEVICE Device = {.ProcessRecord = &Process};
    D3DGPU_VIRTUAL_ADDRESS Va, Table;
    BOOLEAN Uncertain = FALSE;

    Adapter.PagingSystemDevice = &Device;
    InitializeListHead(&Process.GpuVaRangeList);
    ScratchMapStatus = STATUS_INSUFFICIENT_RESOURCES;
    ScratchNotifyStatus = STATUS_SUCCESS;
    ScratchFlushStatus = STATUS_SUCCESS;
    Check(DxgkGpuVaMapPagingScratch(&Adapter, 1, 0, NULL, PAGE_SIZE, &Va, &Table) ==
          STATUS_INSUFFICIENT_RESOURCES && Va == 0 && IsListEmpty(&Process.GpuVaRangeList),
          "a partially built scratch map permits fallback only after confirmed cleanup");

    ScratchFlushStatus = STATUS_IO_TIMEOUT;
    Check(DxgkGpuVaMapPagingScratch(&Adapter, 1, 0, NULL, PAGE_SIZE, &Va, &Table) ==
          STATUS_IO_TIMEOUT && Va == ScratchBase && Process.GpuVaRangeCount == 1 &&
          Process.GpuVaTotalReserved == GPUVA_RESERVATION_ALIGNMENT,
          "unconfirmed rollback keeps the scratch address reserved");
    ScratchFlushStatus = STATUS_SUCCESS;
    Check(DxgkGpuVaUnmapPagingScratch(&Adapter, Va) == STATUS_SUCCESS &&
          Process.GpuVaRangeCount == 0 && Process.GpuVaTotalReserved == 0,
          "an exact clear and flush releases one scratch reservation");

    ScratchMapStatus = STATUS_SUCCESS;
    ScratchFlushStatus = STATUS_IO_TIMEOUT;
    ULONG Clears = ScratchClears;
    Check(DxgkGpuVaMapPagingScratch(&Adapter, 1, 0, NULL, PAGE_SIZE, &Va, &Table) ==
          STATUS_IO_TIMEOUT && Va == ScratchBase && ScratchClears == Clears,
          "a timed-out map publication is not immediately replaced with a detach");
    ScratchFlushStatus = STATUS_NOT_SUPPORTED;
    Check(DxgkpVidMmFinishScratchPaging(&Adapter, Va, 0, STATUS_NOT_SUPPORTED, &Uncertain) ==
          STATUS_DEVICE_NOT_READY && Uncertain && Process.GpuVaRangeCount == 1,
          "failed detach after unsupported virtual transfer prohibits physical fallback");
    Clears = ScratchClears;
    Check(DxgkpVidMmFinishScratchPaging(&Adapter, Va, 0, STATUS_IO_TIMEOUT, &Uncertain) ==
          STATUS_IO_TIMEOUT && ScratchClears == Clears,
          "uncertain operands are not detached by the transfer caller");
    ScratchFlushStatus = STATUS_SUCCESS;
    ScratchNotifyStatus = STATUS_INVALID_DEVICE_STATE;
    ULONG Flushes = ScratchFlushes;
    Check(DxgkGpuVaUnmapPagingScratch(&Adapter, Va) == STATUS_INVALID_DEVICE_STATE &&
          Process.GpuVaRangeCount == 1 && ScratchFlushes == Flushes,
          "PTE dirty-notification failure cannot confirm detach");
    ScratchNotifyStatus = STATUS_SUCCESS;
    Check(DxgkGpuVaUnmapPagingScratch(&Adapter, Va) == STATUS_SUCCESS &&
          DxgkGpuVaUnmapPagingScratch(&Adapter, Va) == STATUS_INVALID_DEVICE_STATE &&
          Process.GpuVaRangeCount == 0,
          "scratch release does not decrement accounting twice");
}

static void TestContentPagingRetirement(void)
{
    typeof(*TestAdapter) Adapter = {.NodeCount = 1, .NodeLastCompletedFenceId = { 500 }};
    DXGKVMM_ALLOCATION Allocation = {.Adapter = &Adapter, .Resident = TRUE,
                                     .SystemMemory = &Adapter};
    PDXGKVMM_ALLOCATION Allocations[] = { &Allocation };
    DXGKVMM_DESTROY_BATCH Batch = {.Adapter = &Adapter, .AllocationCount = 1,
                                  .Allocations = Allocations};
    DXGKRNL_PAGING_OP Op = {0};
    BOOLEAN Uncertain = TRUE;
    PMDL Mdl = malloc(1);
    ULONG Frees = FreedMdls;
    NTSTATUS Status;

    ContentBuildStatus = STATUS_NOT_SUPPORTED;
    ContentAdmit = FALSE;
    Check(DxgkPagingExecuteSynchronousWithRetirement(&Adapter, NULL, &Op, &Uncertain) ==
          STATUS_NOT_SUPPORTED && !Uncertain,
          "a build that admits nothing may take the unsupported-operation fallback");

    ContentBuildStatus = STATUS_SUCCESS;
    ContentAdmit = TRUE;
    Status = DxgkPagingExecuteSynchronousWithRetirement(&Adapter, NULL, &Op, &Uncertain);
    Check(Status == STATUS_IO_TIMEOUT && Uncertain, "a transfer timeout retains its operands");
    DxgkpVidMmHoldPagingContent(&Allocation, Mdl, Status);
    Check(DxgkPagingWaitForPlacement(&Allocation, 0) == STATUS_DEVICE_NOT_READY &&
          !DxgkpVidMmCanForceDestroyBatch(&Batch) && Adapter.VidMmPlacementHoldCount == 1,
          "a held placement is neither usable nor forcibly destroyable");
    VidSchpCompletePagingResult(&LateContentPacket, STATUS_SUCCESS);
    Check(DxgkpVidMmForgetPagingContent(&Allocation) == STATUS_DEVICE_NOT_READY &&
          FreedMdls == Frees && Allocation.PagingTransferMdl == Mdl &&
          Allocation.Resident && Allocation.SystemMemory == &Adapter,
          "late retirement does not undo an already failed transfer or scratch detach");
    Adapter.MiniportDeviceStopped = TRUE;
    Check(DxgkpVidMmCanForceDestroyBatch(&Batch) &&
          DxgkpVidMmForgetPagingContent(&Allocation) == STATUS_SUCCESS &&
          DxgkpVidMmForgetPagingContent(&Allocation) == STATUS_SUCCESS &&
          FreedMdls == Frees + 1 && Adapter.VidMmPlacementHoldCount == 0 &&
          !Allocation.PagingContentUncertain && Allocation.PagingTransferMdl == NULL,
          "confirmed hardware stop retires the transient MDL exactly once");
}

static void TestApertureMapPlacement(void)
{
    typeof(*TestAdapter) Adapter = {.NodeCount = 1, .NodeLastCompletedFenceId = { 500 }};
    DXGKVMM_ALLOCATION First = {.Adapter = &Adapter, .Resident = TRUE,
                                .ApertureMdl = &First};
    DXGKVMM_ALLOCATION Second = {.Adapter = &Adapter, .Resident = TRUE,
                                 .ApertureMdl = &Second};
    PDXGKRNL_PAGING_RESULT Result = DxgkPagingCreateResult();
    VIDSCH_DMA_PACKET Packet = {.PagingResult = Result};
    ULONG Frees = PagingResultFrees;

    Check(Result != NULL, "shared map result can be allocated");
    DxgkPagingReferencePacketResult(Result);
    DxgkPagingBeginPlacement(&First, 40, Result);
    DxgkPagingBeginPlacement(&Second, 40, Result);
    DxgkPagingDereferenceResult(Result);
    Check(DxgkPagingWaitForPlacement(&First, 0) == STATUS_GRAPHICS_ALLOCATION_BUSY &&
          !First.ApertureMapped && First.PendingPlacement,
          "a higher node watermark cannot publish a pending aperture map");
    VidSchpCompletePagingResult(&Packet, STATUS_CANCELLED);
    Check(DxgkPagingWaitForPlacement(&First, 1) == STATUS_CANCELLED &&
          First.ApertureMappingUncertain && !First.ApertureMapped && First.ApertureMdl == &First &&
          PagingResultFrees == Frees,
          "cancelled map retains backing and cannot publish the mapping");
    Check(DxgkPagingWaitForPlacement(&Second, 1) == STATUS_CANCELLED &&
          Second.ApertureMappingUncertain && PagingResultFrees == Frees + 1,
          "each member sees the shared terminal error and drops one result reference");

    Result = DxgkPagingCreateResult();
    Packet.PagingResult = Result;
    DxgkPagingReferencePacketResult(Result);
    VidSchpCompletePagingResult(&Packet, STATUS_SUCCESS);
    First.ApertureMappingUncertain = FALSE;
    DxgkPagingBeginPlacement(&First, 501, Result);
    DxgkPagingDereferenceResult(Result);
    Check(DxgkPagingWaitForPlacement(&First, 0) == STATUS_SUCCESS &&
          First.ApertureMapped && !First.PendingPlacement && PagingResultFrees == Frees + 2,
          "early exact completion can publish the map even before the node watermark advances");
}

static void TestApertureEvictionUnmap(void)
{
    typeof(*TestAdapter) Adapter = { .NodeLastCompletedFenceId = { 500 } };
    DXGKVMM_ALLOCATION First = {.Adapter = &Adapter, .Resident = TRUE,
                                .ApertureMapped = TRUE, .ApertureMdl = &First};
    DXGKVMM_ALLOCATION Second = {.Adapter = &Adapter, .Resident = TRUE,
                                 .ApertureMapped = TRUE, .ApertureMdl = &Second};
    PDXGKVMM_ALLOCATION Allocations[] = {&First, &Second};
    DXGKVMM_DESTROY_BATCH Batch = {.Adapter = &Adapter, .AllocationCount = 2,
                                  .Allocations = Allocations};
    DXGKRNL_PAGING_OP Ops[2] = {{.Type = DxgkPagingOpUnmapAperture},
                               {.Type = DxgkPagingOpUnmapAperture}};

    BatchRetireStatus = STATUS_SUCCESS;
    Check(DxgkpVidMmUnmapApertureForEviction(&Adapter, NULL, Ops, Allocations, 2) == STATUS_SUCCESS &&
          !First.ApertureMappingUncertain && !Second.ApertureMappingUncertain,
          "exactly retired unmaps can commit eviction");
    BatchRetireStatus = STATUS_CANCELLED;
    Check(DxgkpVidMmUnmapApertureForEviction(&Adapter, NULL, Ops, Allocations, 2) == STATUS_CANCELLED &&
          First.ApertureMappingUncertain && Second.ApertureMappingUncertain &&
          First.Resident && Second.Resident && First.ApertureMdl == &First &&
          Second.ApertureMdl == &Second,
          "an aborted batch retains every affected placement despite a later fence");
    Check(!DxgkpVidMmCanForceDestroyBatch(&Batch),
          "retired or closed software queues do not authorize releasing an uncertain aperture");
    Adapter.MiniportDeviceStopped = TRUE;
    Check(DxgkpVidMmCanForceDestroyBatch(&Batch),
          "confirmed miniport stop authorizes release of the retained batch");

    First.ApertureMappingUncertain = Second.ApertureMappingUncertain = FALSE;
    BatchRetireStatus = STATUS_PENDING;
    Check(DxgkpVidMmUnmapApertureForEviction(&Adapter, NULL, Ops, Allocations, 2) == STATUS_IO_TIMEOUT &&
          First.ApertureMappingUncertain && Second.ApertureMappingUncertain,
          "timed-out eviction retains all placements");
    VidSchpCompletePagingResult(&LateEvictionPacket, STATUS_SUCCESS);
    Check(First.ApertureMappingUncertain && Second.ApertureMappingUncertain,
          "late retirement does not publish a failed eviction transaction");
}

static void TestDestroyApertureDetach(void)
{
    TEST_PAGING_DEVICE Device = {.hMiniportDevice = &Device};
    typeof(*TestAdapter) Adapter = {.PagingSystemDevice = &Device};
    DXGKVMM_ALLOCATION Allocation = {.Adapter = &Adapter, .Resident = TRUE,
                                   .ApertureMapped = TRUE, .ApertureMdl = malloc(1)};
    PMDL Mdl = Allocation.ApertureMdl;
    ULONG Unmaps = PagingUnmapCalls;
    ULONG Frees = FreedMdls;

    Check(Mdl != NULL, "destroy test MDL can be allocated");
    PagingUnmapStatus = STATUS_IO_TIMEOUT;
    Check(DxgkpVidMmDetachDestroyAllocationAperture(&Allocation) == STATUS_IO_TIMEOUT &&
          Allocation.ApertureMappingUncertain && Allocation.ApertureMapped &&
          Allocation.ApertureMdl == Mdl && FreedMdls == Frees,
          "timeout preserves the aperture state and MDL");
    PagingUnmapStatus = STATUS_SUCCESS;
    Check(DxgkpVidMmDetachDestroyAllocationAperture(&Allocation) == STATUS_DEVICE_NOT_READY &&
          Allocation.ApertureMdl == Mdl && PagingUnmapCalls == Unmaps + 1,
          "destroy does not retry an unmap with uncertain hardware ownership");
    Adapter.MiniportDeviceStopped = TRUE;
    Check(DxgkpVidMmDetachDestroyAllocationAperture(&Allocation) == STATUS_SUCCESS &&
          Allocation.ApertureMdl == NULL && FreedMdls == Frees + 1 &&
          PagingUnmapCalls == Unmaps + 1,
          "hardware stop permits releasing the retained MDL without another DDI");
    Adapter.MiniportDeviceStopped = FALSE;
    Allocation.ApertureMdl = malloc(1);
    Allocation.ApertureMapped = FALSE;
    Check(DxgkpVidMmDetachDestroyAllocationAperture(&Allocation) == STATUS_SUCCESS &&
          Allocation.ApertureMdl == NULL && FreedMdls == Frees + 2 &&
          PagingUnmapCalls == Unmaps + 2,
          "an unconfirmed map still requires detach before releasing its MDL");
    Check(DxgkpVidMmDetachDestroyAllocationAperture(&Allocation) == STATUS_SUCCESS &&
          PagingUnmapCalls == Unmaps + 2 && FreedMdls == Frees + 2,
          "retrying destroy after confirmed detach does not detach again");
}

static void TestPagingPoolRetirement(void)
{
    typeof(*((PDXGKRNL_ADAPTER)0)) Adapter = {
        .PageTablePoolSegmentId = 2, .PagingVirtualReady = 1, .PageTablePoolVa = 0x10000,
    };
    DXGKRNL_DMA_BUFFER Buffer = { .PagingPoolOwned = TRUE, .GpuVirtualAddress = 0x20000 };
    ULONG *BitmapStorage = malloc(sizeof(*BitmapStorage));

    assert(BitmapStorage != NULL);
    *BitmapStorage = 1;
    Adapter.PageTablePoolBitmap = (RTL_BITMAP){ 32, BitmapStorage };
    Adapter.PageTablePoolBitmapBuffer = BitmapStorage;
    InitializeListHead(&Adapter.PagingBufferPoolList);
    InsertTailList(&Adapter.PagingBufferPoolList, &Buffer.CacheListEntry);

    Check(DxgkGpuVaReleasePageTablePool(&Adapter, FALSE) == STATUS_DEVICE_NOT_READY &&
          Buffer.PagingPoolOwned && Adapter.PagingVirtualReady &&
          !ReleasedPoolPlacements && !ReleasedPoolBuffers, "failed hardware stop leaves the pool intact");
    Check(DxgkGpuVaReleasePageTablePool(&Adapter, TRUE) == STATUS_DEVICE_BUSY &&
          Adapter.PageTablePoolBitmapBuffer == BitmapStorage &&
          !ReleasedPoolPlacements && !ReleasedPoolBuffers, "stop cannot discard an owned table slot");

    *BitmapStorage = 0;
    TEST_PAGING_DEVICE PagingDevice = {0};
    Adapter.PagingSystemDevice = &PagingDevice;
    Check(DxgkGpuVaReleasePageTablePool(&Adapter, TRUE) == STATUS_DEVICE_BUSY &&
          !ReleasedPoolPlacements && !ReleasedPoolBuffers, "the paging device still owns the pool");
    Adapter.PagingSystemDevice = NULL;
    Check(DxgkGpuVaReleasePageTablePool(&Adapter, TRUE) == STATUS_SUCCESS &&
          !Adapter.PagingVirtualReady && Adapter.PageTablePoolBitmapBuffer == NULL &&
          ReleasedPoolPlacements == 1 && ReleasedPoolBuffers == 1, "retired paging storage is released");
    Check(DxgkGpuVaReleasePageTablePool(&Adapter, TRUE) == STATUS_SUCCESS &&
          ReleasedPoolPlacements == 1 && ReleasedPoolBuffers == 1, "repeated cleanup does not release twice");

    Adapter.PagingVirtualPoolRetained = TRUE;
    Buffer.PagingPoolOwned = Buffer.PagingPoolQuarantined = TRUE;
    Buffer.GpuVirtualAddress = 0x20000;
    InsertTailList(&Adapter.PagingBufferPoolList, &Buffer.CacheListEntry);
    Check(DxgkGpuVaReleasePageTablePool(&Adapter, FALSE) == STATUS_DEVICE_NOT_READY &&
          Buffer.PagingPoolOwned && ReleasedPoolBuffers == 1,
          "a failed bootstrap can leave buffer mappings even without a ready pool or bitmap");
    Check(DxgkGpuVaReleasePageTablePool(&Adapter, TRUE) == STATUS_SUCCESS &&
          !Adapter.PagingVirtualPoolRetained && ReleasedPoolBuffers == 2,
          "verified stop retires a partial virtual pool even if it was never ready");
}

static void TestFailedProcessDestroy(void)
{
    typeof(*((PDXGKRNL_ADAPTER)0)) Adapter = { .ProcessGateOpen = TRUE };
    struct _DXGKRNL_PROCESS Process = { .MiniportProcessCreated = TRUE };
    DXGK_PROCESS_LIFETIME_CORE Core;
    void *Owner = &Core, *Waiter = &Process;

    InitializeListHead(&Process.GpuVaPageTableList);
    InitializeListHead(&Process.GpuVaRangeList);
    InitializeListHead(&Process.GpuVaPinList);
    DXGKRNL_GPUVA_RANGE *Range = calloc(1, sizeof(*Range));
    assert(Range != NULL);
    InsertTailList(&Process.GpuVaRangeList, &Range->RangeListEntry);

    Check(DxgkGpuVaDestroyProcess(&Adapter, &Process) == STATUS_NOT_SUPPORTED &&
          Process.MiniportProcessCreated && !DestroyProcessCalls && !IsListEmpty(&Process.GpuVaRangeList),
          "missing callback retains ownership");
    Adapter.DestroyProcess = TestDestroyProcessCallback;
    Adapter.ProcessGateOpen = FALSE;
    Check(DxgkGpuVaDestroyProcess(&Adapter, &Process) == STATUS_DELETE_PENDING &&
          Process.MiniportProcessCreated && !DestroyProcessCalls && !IsListEmpty(&Process.GpuVaRangeList),
          "closed callback admission retains ownership");
    Adapter.ProcessGateOpen = TRUE;
    Adapter.MiniportDeviceStopped = TRUE;
    Check(DxgkGpuVaDestroyProcess(&Adapter, &Process) == STATUS_DELETE_PENDING &&
          Process.MiniportProcessCreated && !DestroyProcessCalls && !IsListEmpty(&Process.GpuVaRangeList),
          "a stopped miniport does not receive DestroyProcess");
    Adapter.MiniportDeviceStopped = FALSE;
    DestroyProcessStatus = STATUS_DEVICE_BUSY;
    Check(DxgkGpuVaDestroyProcess(&Adapter, &Process) == STATUS_DEVICE_BUSY &&
          Process.MiniportProcessCreated && DestroyProcessCalls == 1 && !IsListEmpty(&Process.GpuVaRangeList),
          "a failed DDI retains the address space even with a null miniport cookie");

    DxgkProcessLifetimeInitialize(&Core, Owner);
    DxgkProcessLifetimeCompleteCreate(&Core, Owner, STATUS_SUCCESS);
    Check(DxgkProcessLifetimeRelease(&Core, Owner) == DxgkProcessLifetimeBeginDestroy &&
          DxgkProcessLifetimeAcquire(&Core, Waiter) == DxgkProcessLifetimeWaitForDestroy,
          "a concurrent opener owns a wait reference during the DDI");
    DxgkProcessLifetimeQuarantine(&Core, Owner);
    Check(DxgkProcessLifetimeRelease(&Core, Waiter) == DxgkProcessLifetimeReleaseNone &&
          DxgkProcessLifetimeAcquire(&Core, Waiter) == DxgkProcessLifetimeRejectQuarantined,
          "the last waiter cannot free or reopen an undetached record");
    DxgkProcessLifetimeClaimQuarantine(&Core, Owner);
    Check(DxgkProcessLifetimeAcquire(&Core, Waiter) == DxgkProcessLifetimeWaitForDestroy,
          "retirement stays keyed while the address space is being released");
    DxgkProcessLifetimeQuarantine(&Core, Owner);
    Check(DxgkProcessLifetimeRelease(&Core, Owner) == DxgkProcessLifetimeReleaseNone &&
          DxgkProcessLifetimeRelease(&Core, Waiter) == DxgkProcessLifetimeReleaseNone,
          "a failed retirement keeps the record after the last waiter");
    DxgkProcessLifetimeClaimQuarantine(&Core, Owner);
    (void)DxgkProcessLifetimeCompleteDestroy(&Core, Owner);
    Check(DxgkProcessLifetimeRelease(&Core, Owner) == DxgkProcessLifetimeFree,
          "the final retirement claim permits one last free");

    DestroyProcessStatus = STATUS_SUCCESS;
    Check(DxgkGpuVaDestroyProcess(&Adapter, &Process) == STATUS_SUCCESS &&
          !Process.MiniportProcessCreated && DestroyProcessCalls == 2 && IsListEmpty(&Process.GpuVaRangeList),
          "successful DDI detaches before releasing the address space");
}

static void TestPageTableRetirement(void)
{
    TEST_PAGING_DEVICE PagingDevice = { &PagingDevice };
    DXGKRNL_SEGMENT Segment = { .SegmentId = 1 };
    typeof(*((PDXGKRNL_ADAPTER)0)) Adapter = {
        .PagingSystemDevice = &PagingDevice, .Segments = &Segment, .SegmentCount = 1
    };
    struct _DXGKRNL_PROCESS Process = { .Adapter = &Adapter };
    PDXGKRNL_GPUVA_PAGE_TABLE Table = calloc(1, sizeof(*Table));
    DXGKRNL_GPUVA_RANGE *Range = calloc(1, sizeof(*Range));
    DXGKRNL_GPUVA_PIN *Pin = calloc(1, sizeof(*Pin));

    assert(Table != NULL && Range != NULL && Pin != NULL);
    Table->SegmentId = 1;
    Table->Bytes = PAGE_SIZE;
    Table->KernelVa = malloc(PAGE_SIZE);
    assert(Table->KernelVa != NULL);
    PagingMapStatus = STATUS_IO_TIMEOUT;
    Check(DxgkVidMmMapPageTableSegment(&Adapter, 1, Table->KernelVa, PAGE_SIZE, PAGE_SIZE,
                                     (ULONG_PTR)Table, &Table->SegmentOffset, &Table->SegmentMdl) ==
          STATUS_IO_TIMEOUT && Table->SegmentMdl != NULL && Table->SegmentOffset == 4 * PAGE_SIZE &&
          PagingMapCalls == 1 && FreedMdls == 0 && PlacementReleaseCalls == 0,
          "a failed paging map returns the retained MDL and placement to its owner");
    InitializeListHead(&Process.GpuVaPageTableList);
    InitializeListHead(&Process.GpuVaRangeList);
    InitializeListHead(&Process.GpuVaPinList);
    InsertTailList(&Process.GpuVaPageTableList, &Table->PageTableListEntry);
    InsertTailList(&Process.GpuVaRangeList, &Range->RangeListEntry);
    InsertTailList(&Process.GpuVaPinList, &Pin->PinListEntry);
    Process.hRootPageTable = Table;
    Process.GpuVaPageTableBytes = PAGE_SIZE;
    Process.GpuVaPageTableCount = Process.GpuVaRangeCount = 1;

    Table->PlacementPending = TRUE;
    Check(DxgkGpuVaReleaseProcessAddressSpace(&Process, FALSE) == STATUS_DEVICE_NOT_READY &&
          PagingUnmapCalls == 0 && Process.hRootPageTable == Table && FreedPages == 0,
          "a submitted but unconfirmed aperture map is not retried or freed live");

    Table->PlacementPending = FALSE;
    PagingUnmapStatus = STATUS_IO_TIMEOUT;
    Check(DxgkGpuVaReleaseProcessAddressSpace(&Process, FALSE) == STATUS_IO_TIMEOUT &&
          PagingUnmapCalls == 1 && PlacementReleaseCalls == 0 && FreedMdls == 0 && FreedPages == 0 &&
          !IsListEmpty(&Process.GpuVaPageTableList) && !IsListEmpty(&Process.GpuVaRangeList) &&
          !IsListEmpty(&Process.GpuVaPinList),
          "an unconfirmed unmap retains table storage, placement, bindings, and pins");

    Adapter.PagingSystemDevice = NULL;
    ReleasePlacementStatus = STATUS_DEVICE_BUSY;
    Check(DxgkGpuVaReleaseProcessAddressSpace(&Process, TRUE) == STATUS_DEVICE_BUSY &&
          PagingUnmapCalls == 1 && PlacementReleaseCalls == 1 && FreedMdls == 0 && FreedPages == 0,
          "after stop, failed placement retirement still retains ownership without paging");
    ReleasePlacementStatus = STATUS_SUCCESS;
    Check(DxgkGpuVaReleaseProcessAddressSpace(&Process, TRUE) == STATUS_SUCCESS &&
          PagingUnmapCalls == 1 && PlacementReleaseCalls == 2 && FreedMdls == 1 && FreedPages == 1 &&
          Process.hRootPageTable == NULL && Process.GpuVaPageTableCount == 0 &&
          IsListEmpty(&Process.GpuVaRangeList) && IsListEmpty(&Process.GpuVaPinList),
          "verified stop retires the backing exactly once without submitting to the dead paging device");
    Check(DxgkGpuVaReleaseProcessAddressSpace(&Process, TRUE) == STATUS_SUCCESS &&
          PlacementReleaseCalls == 2 && FreedPages == 1, "repeated teardown does not release twice");
}

static void TestHostApertureRetirement(void)
{
    DXGKVMM_HOST_APERTURE_RUN Run = { .FirstPage = 2, .PageCount = 4, .Va = &Run };
    ULONG Map = 0x3c;
    DXGKRNL_SEGMENT Segment = {
        .SegmentId = 1, .HostAperturePageSize = PAGE_SIZE, .HostApertureMap = { 32, &Map }
    };

    HostUnmapFailAt = 2;
    Check(DxgkpVidMmUnmapHostApertureRun(NULL, &Segment, &Run, FALSE, TRUE) == STATUS_IO_TIMEOUT &&
          Run.PageCount == 4 && Run.Va == &Run && HostVaUnmaps == 0 && Map == 0x3c,
          "a failed later host-aperture chunk does not release any slots or virtual mapping");
    Check(DxgkpVidMmUnmapHostApertureRun(NULL, &Segment, &Run, TRUE, TRUE) == STATUS_SUCCESS &&
          HostUnmapCalls == 2 && HostVaUnmaps == 1 && Run.PageCount == 0 && Map == 0,
          "verified stop clears the host aperture without any new unmap DDI");
}

static void TestAllocationHostApertureRetirement(void)
{
    ULONG Map = 0;
    DXGKRNL_SEGMENT Segment = {
        .SegmentId = 1, .HostAperture = TRUE, .HostAperturePages = 4,
        .HostAperturePageSize = PAGE_SIZE, .HostApertureBase = { PAGE_SIZE },
        .HostApertureMap = { 4, &Map }
    };
    typeof(*((PDXGKRNL_ADAPTER)0)) Adapter = {
        .SegmentCount = 1, .Segments = &Segment, .VidMmPlacementHoldCount = 1
    };
    void *Backing = &Segment;
    DXGKVMM_ALLOCATION Allocation = {
        .Adapter = &Adapter, .Resident = TRUE, .SegmentId = 1, .SegmentOffset = 2 * PAGE_SIZE,
        .Size = sizeof(HostWindow), .SystemMemory = Backing, .MiniportHandle = &Allocation
    };
    PDXGKVMM_ALLOCATION AllocationList[] = { &Allocation };
    DXGKVMM_DESTROY_BATCH Batch = { &Adapter, 1, AllocationList };
    ULONG Unmaps = HostUnmapCalls, VaUnmaps = HostVaUnmaps;
    BOOLEAN ApertureUnmapRequired;

    Check(DxgkpVidMmMapHostAperture(&Allocation, &Segment) == STATUS_SUCCESS &&
          Map == 0xf && Allocation.HostApertureVa == HostWindow &&
          !DxgkpVidMmCanForceDestroyBatch(&Batch),
          "a live host aperture must detach even when its map confirmed");
    HostAlias = TRUE;
    Allocation.CpuAddress = HostWindow;
    HostUnmapFailAt = Unmaps + 2;
    Check(DxgkpVidMmPrepareEvictionOwned(&Allocation, &ApertureUnmapRequired) == STATUS_IO_TIMEOUT &&
          !ApertureUnmapRequired && HostAliasDrops == 1 && Allocation.CpuAddress == NULL &&
          Map == 0xf && Allocation.HostApertureVa == HostWindow && HostVaUnmaps == VaUnmaps &&
          HostUnmapCalls == Unmaps + 2 && Allocation.HostApertureMappingUncertain &&
          Adapter.VidMmPlacementHoldCount == 2 &&
          Allocation.Resident && Allocation.SegmentOffset == 2 * PAGE_SIZE &&
          Allocation.SystemMemory == Backing,
          "failed detach after a successful chunk aborts eviction and keeps the whole run and backing");
    Check(DxgkpVidMmDetachDestroyAllocationAperture(&Allocation) == STATUS_DEVICE_NOT_READY &&
          !DxgkpVidMmCanForceDestroyBatch(&Batch) &&
          DxgkpVidMmMapHostAperture(&Allocation, &Segment) == STATUS_DEVICE_NOT_READY &&
          HostMapCalls == 1 && HostUnmapCalls == Unmaps + 2 && Adapter.VidMmPlacementHoldCount == 2,
          "uncertain hardware state forbids map reuse, live destroy and duplicate detach");
    Adapter.MiniportDeviceStopped = TRUE;
    Check(DxgkpVidMmCanForceDestroyBatch(&Batch) &&
          DxgkpVidMmDetachDestroyAllocationAperture(&Allocation) == STATUS_SUCCESS &&
          Map == 0 && Allocation.HostApertureVa == NULL && Allocation.HostAperturePageCount == 0 &&
          !Allocation.HostApertureMappingUncertain && Adapter.VidMmPlacementHoldCount == 1 &&
          HostUnmapCalls == Unmaps + 2 && HostVaUnmaps == VaUnmaps + 1,
          "confirmed stop retires only this run without invoking the dead miniport");
    Check(DxgkpVidMmDetachDestroyAllocationAperture(&Allocation) == STATUS_SUCCESS &&
          Adapter.VidMmPlacementHoldCount == 1 && HostVaUnmaps == VaUnmaps + 1,
          "repeated stopped finalization does not double-release the run or another hold");

    Adapter.MiniportDeviceStopped = FALSE;
    HostMapStatus = STATUS_PENDING;
    Check(DxgkpVidMmMapHostAperture(&Allocation, &Segment) == STATUS_DEVICE_NOT_READY &&
          Allocation.HostApertureMappingUncertain && Allocation.HostApertureVa == NULL &&
          Map == 0xf && Allocation.HostAperturePageCount == 4 && Adapter.VidMmPlacementHoldCount == 2,
          "an unconfirmed map publishes a retained run but no usable CPU address");
    Adapter.MiniportDeviceStopped = TRUE;
    Check(DxgkpVidMmDetachDestroyAllocationAperture(&Allocation) == STATUS_SUCCESS &&
          Map == 0 && Adapter.VidMmPlacementHoldCount == 1 && HostVaUnmaps == VaUnmaps + 1 &&
          HostUnmapCalls == Unmaps + 2,
          "stopped cleanup returns a failed-map run with no VA to unmap");

    Adapter.MiniportDeviceStopped = FALSE;
    HostMapStatus = STATUS_SUCCESS;
    HostVaMapFails = TRUE;
    HostUnmapFailAt = HostUnmapCalls + 1;
    Check(DxgkpVidMmMapHostAperture(&Allocation, &Segment) == STATUS_NO_MEMORY &&
          Allocation.HostApertureMappingUncertain && Map == 0xf && Adapter.VidMmPlacementHoldCount == 2,
          "failed kernel mapping with an unconfirmed rollback also retains its slots");
    Adapter.MiniportDeviceStopped = TRUE;
    Check(DxgkpVidMmUnmapHostAperture(&Allocation, TRUE) == STATUS_SUCCESS &&
          Map == 0 && Adapter.VidMmPlacementHoldCount == 1,
          "verified stop releases the retained rollback run");
    Adapter.MiniportDeviceStopped = FALSE;
    Check(DxgkpVidMmMapHostAperture(&Allocation, &Segment) == STATUS_NO_MEMORY &&
          !Allocation.HostApertureMappingUncertain && Map == 0 && Adapter.VidMmPlacementHoldCount == 1,
          "confirmed map rollback leaves no run or placement hold");
    HostVaMapFails = FALSE;
    Check(DxgkpVidMmMapHostAperture(&Allocation, &Segment) == STATUS_SUCCESS &&
          DxgkpVidMmDetachDestroyAllocationAperture(&Allocation) == STATUS_SUCCESS &&
          Map == 0 && !Allocation.HostApertureMappingUncertain && HostVaUnmaps == VaUnmaps + 2 &&
          Adapter.VidMmPlacementHoldCount == 1,
          "confirmed live detach releases the run before destroy without creating a hold");

    Check(DxgkpVidMmMapHostAperture(&Allocation, &Segment) == STATUS_SUCCESS,
          "recovery starts with an attached aperture");
    Unmaps = HostUnmapCalls;
    HostUnmapFailAt = Unmaps + 1;
    Check(DxgkpVidMmRecoverAllocationOwned(&Allocation) == STATUS_SUCCESS &&
          Allocation.Resident && !Allocation.ContentLost &&
          Allocation.HostApertureMappingUncertain && Map == 0xf && HostUnmapCalls == Unmaps + 1,
          "if reset cannot confirm detach it leaves the allocation and run quarantined");
    Check(DxgkpVidMmRecoverAllocationOwned(&Allocation) == STATUS_SUCCESS &&
          Allocation.Resident && Map == 0xf && HostUnmapCalls == Unmaps + 1,
          "reset is not an ownership boundary and does not retry a quarantined run");
    Adapter.MiniportDeviceStopped = TRUE;
    Check(DxgkpVidMmRecoverAllocationOwned(&Allocation) == STATUS_SUCCESS &&
          !Allocation.Resident && Allocation.ContentLost && Map == 0 &&
          HostUnmapCalls == Unmaps + 1 && Adapter.VidMmPlacementHoldCount == 1,
          "recovery with a verified stop retires the run before releasing the placement");
}

static void TestPhysicalPagingPoolRetirement(void)
{
    typeof(*((PDXGKRNL_ADAPTER)0)) Adapter = {
        .PagingApertureReady = 1, .PagingAperturePoolCount = 2
    };
    DXGKRNL_DMA_BUFFER Uncertain = {
        .OwnerAdapter = &Adapter, .PagingPoolOwned = TRUE, .PagingPoolQuarantined = TRUE,
        .PagingApertureMdl = malloc(1), .SegmentId = 1, .Capacity = PAGE_SIZE
    };
    DXGKRNL_DMA_BUFFER CheckedOut = {
        .OwnerAdapter = &Adapter, .PagingPoolOwned = TRUE,
        .PagingApertureMdl = malloc(1), .SegmentId = 1, .Capacity = PAGE_SIZE
    };
    PDXGKRNL_DMA_BUFFER Taken = NULL;
    ULONG Released = ReleasedPoolBuffers, Mdls = FreedMdls;

    assert(Uncertain.PagingApertureMdl != NULL && CheckedOut.PagingApertureMdl != NULL);
    InitializeListHead(&Adapter.PagingBufferPoolList);
    InsertTailList(&Adapter.PagingBufferPoolList, &Uncertain.CacheListEntry);
    InsertTailList(&Adapter.PagingBufferPoolList, &CheckedOut.CacheListEntry);
    Check(DxgkTakePagingDmaBufferAtLeast(&Adapter, PAGE_SIZE, &Taken) == STATUS_SUCCESS &&
          Taken == &CheckedOut, "an uncertain aperture mapping cannot supply a paging command buffer");
    Check(DxgkPagingReleaseAperturePool(&Adapter, FALSE) == STATUS_DEVICE_NOT_READY &&
          Adapter.PagingApertureReady && FreedMdls == Mdls, "unconfirmed stop keeps all physical paging buffers");
    ReleasePlacementStatus = STATUS_DEVICE_BUSY;
    Check(DxgkPagingReleaseAperturePool(&Adapter, TRUE) == STATUS_DEVICE_BUSY &&
          Adapter.PagingAperturePoolCount == 2 && FreedMdls == Mdls,
          "a failed placement release retains the mapped buffer");
    ReleasePlacementStatus = STATUS_SUCCESS;
    Check(DxgkPagingReleaseAperturePool(&Adapter, TRUE) == STATUS_DEVICE_BUSY &&
          Adapter.PagingAperturePoolCount == 1 && ReleasedPoolBuffers == Released + 1 &&
          FreedMdls == Mdls + 1, "a checked-out buffer prevents completing stop");
    DxgkFreeDmaBuffer(&CheckedOut);
    Check(DxgkPagingReleaseAperturePool(&Adapter, TRUE) == STATUS_SUCCESS &&
          Adapter.PagingAperturePoolCount == 0 && ReleasedPoolBuffers == Released + 2 &&
          FreedMdls == Mdls + 2, "the returned buffer retires after the verified stop");
}

static void TestSoftGpuProcessRetirement(void)
{
    SOFTGPU_DEVICE Device = { .Magic = SOFTGPU_DEVICE_MAGIC };
    DXGKARG_CREATEPROCESS First = { .hDxgkProcess = &First };
    DXGKARG_CREATEPROCESS Second = { .hDxgkProcess = &Second };
    DXGKARG_CREATEPROCESS Rejected = { .hDxgkProcess = &Rejected };

    InitializeListHead(&Device.ProcessList);
    Check(SoftGpuDdiCreateProcess(&Device, &First) == STATUS_SUCCESS &&
          SoftGpuDdiCreateProcess(&Device, &Second) == STATUS_SUCCESS,
          "SoftGPU owns each successful process creation");
    Check(SoftGpuDdiDestroyProcess(&Device, First.hKmdProcess) == STATUS_SUCCESS &&
          SoftGpuProcessFrees == 1 && !IsListEmpty(&Device.ProcessList),
          "normal destroy releases only its cookie");
    Device.Stopped = 1;
    Check(SoftGpuDdiCreateProcess(&Device, &Rejected) == STATUS_DEVICE_NOT_READY &&
          Rejected.hKmdProcess == NULL && SoftGpuProcessAllocations == 3 && SoftGpuProcessFrees == 2,
          "stopping rejects new process cookies without leaking them");
    Check(SoftGpuDdiDestroyProcess(&Device, Second.hKmdProcess) == STATUS_DEVICE_NOT_READY &&
          SoftGpuProcessFrees == 2, "the stopped submission gate alone does not retire a cookie");
    SoftGpuRetireStoppedProcesses(&Device);
    Check(SoftGpuProcessFrees == 3 && IsListEmpty(&Device.ProcessList),
          "verified platform stop reclaims orphan SoftGPU process cookies");
    SoftGpuRetireStoppedProcesses(&Device);
    Check(SoftGpuProcessFrees == 3, "a repeated stop does not retire cookies twice");
}

int main(void)
{
    TestPagingPoolRetirement();
    TestFailedProcessDestroy();
    TestPageTableRetirement();
    TestHostApertureRetirement();
    TestAllocationHostApertureRetirement();
    TestPhysicalPagingPoolRetirement();
    TestSoftGpuProcessRetirement();
    TestUpdateWhilePinned();
    TestCommandMappingSpan();
    TestCommandPinsDuringDestroy();
    TestCommandBackingPins();
    TestPresentMappingPins();
    TestPagingPacketResults();
    TestScratchRetirement();
    TestContentPagingRetirement();
    TestDestroyApertureDetach();
    TestApertureMapPlacement();
    TestApertureEvictionUnmap();
    for (ULONG Segment = 1; Segment <= 2; ++Segment)
    {
        TestRetireAfterReset(Segment);
        TestPendingTransferRequestsReset(Segment);
    }
    TestDirectUploadQuarantine();
    typeof(*((PDXGKRNL_ADAPTER)0)) Adapter = {
        .NodeCount = 2, .PhysicalAdapterCapsValid = TRUE,
        .PhysicalAdapterCaps.PagingNodeIndex = 1,
        .NodeLastCompletedFenceId = { 42, 15 }, .LastCompletedSubmissionFenceId = 42,
    };
    Check(!DxgkpPagingNodeFenceCompleted(&Adapter, DxgkpPagingNode(&Adapter, 0), 19), "another node cannot finish a paging fence");
    Adapter.NodeLastCompletedFenceId[1] = 19;
    Check(DxgkpPagingNodeFenceCompleted(&Adapter, DxgkpPagingNode(&Adapter, 0), 19), "the paging node completes its own fence");
    Adapter.NodeLastCompletedFenceId[1] = 0;
    Check(!DxgkpPagingNodeFenceCompleted(&Adapter, DxgkpPagingNode(&Adapter, 0), UINT32_MAX - 1), "an unset watermark never completes a nonzero fence");
    Adapter.NodeLastCompletedFenceId[1] = 2;
    Check(DxgkpPagingNodeFenceCompleted(&Adapter, DxgkpPagingNode(&Adapter, 0), UINT32_MAX - 1), "an actual watermark can wrap");
    Check(!DxgkpPagingNodeFenceCompleted(&Adapter, 2, 1), "an inactive node cannot complete a fence");
    Check(DxgkGpuVaCorePagingBufferReachable(DXGK_GPUVA_CORE_UPDATE_CPU_VIRTUAL, FALSE, FALSE), "CPU-written tables place no demand on the paging buffer");
    Check(DxgkGpuVaCorePagingBufferReachable(DXGK_GPUVA_CORE_UPDATE_GPU_VIRTUAL, FALSE, FALSE), "GPU_VIRTUAL tables can still be written with the CPU");
    Check(!DxgkGpuVaCorePagingBufferReachable(DXGK_GPUVA_CORE_UPDATE_GPU_PHYSICAL, FALSE, FALSE), "a GPU_PHYSICAL adapter cannot run a paging buffer without an address in the paging process");
    Check(DxgkGpuVaCorePagingBufferReachable(DXGK_GPUVA_CORE_UPDATE_GPU_PHYSICAL, TRUE, FALSE), "the paging process's own initialization is completed with the CPU");
    Check(DxgkGpuVaCorePagingBufferReachable(DXGK_GPUVA_CORE_UPDATE_GPU_PHYSICAL, FALSE, TRUE), "a buffer mapped in the paging process runs there");
    return Failures != 0;
}
'''

program = fixture + extract(core, 'BOOLEAN', 'DxgkGpuVaCorePagingBufferReachable')
program += extract(paging, 'static ULONG', 'DxgkpPagingNode')
program += extract(paging, 'static BOOLEAN', 'DxgkpPagingNodeFenceCompleted')
program += extract(vidmm, 'static BOOLEAN', 'DxgkpVidMmUsesWcBacking')
program += extract(vidmm, 'static BOOLEAN', 'DxgkpVidMmHasDirectTransferBacking')
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmTrySegmentTransfer')
program += gpuva_fixture + extract(core, 'BOOLEAN', 'DxgkGpuVaCoreRangeEnd')
program += 'typedef ' + paging[paging.index('struct _DXGKRNL_PAGING_RESULT\n'):paging.index('\n\nPDXGKRNL_PAGING_RESULT\n')] \
           .replace('\n};', '\n} DXGKRNL_PAGING_RESULT, *PDXGKRNL_PAGING_RESULT;') + '\n'
program += 'typedef struct { PDXGKRNL_PAGING_RESULT PagingResult; } VIDSCH_DMA_PACKET, *PVIDSCH_DMA_PACKET;\n'
program += extract(paging, 'PDXGKRNL_PAGING_RESULT', 'DxgkPagingCreateResult')
program += extract(paging, 'VOID', 'DxgkPagingReferencePacketResult')
program += extract(paging, 'VOID', 'DxgkPagingDereferenceResult')
program += extract(paging, 'VOID', 'DxgkPagingCompletePacketResult')
program += '#define KeWaitForSingleObject TestWaitForPagingEvent\n'
program += extract(paging, 'NTSTATUS', 'DxgkPagingWaitForResult')
program += '#undef KeWaitForSingleObject\n'
program += extract(paging, 'VOID', 'DxgkPagingBeginPlacement')
program += extract(paging, 'VOID', 'DxgkPagingAbandonPlacement')
program += extract(paging, 'NTSTATUS', 'DxgkPagingWaitForPlacement')
program += extract(vidsch, 'static VOID', 'VidSchpCompletePagingResult')
program += r'''
typedef void *PDXGKRNL_DEVICE;
typedef struct {
    PDXGKRNL_ADAPTER Adapter;
    UINT AllocationCount;
    PDXGKVMM_ALLOCATION *Allocations;
} DXGKVMM_DESTROY_BATCH;
#define DXGKP_PAGING_SYNC_TIMEOUT_MS 250
#define DXGKP_VIDMM_PAGING_ADMISSION_TIMEOUT_MS 250
static NTSTATUS ContentBuildStatus;
static BOOLEAN ContentAdmit;
static VIDSCH_DMA_PACKET LateContentPacket;
static NTSTATUS DxgkpPagingExecute(PDXGKRNL_ADAPTER adapter, PDXGKRNL_DEVICE device,
                                   const DXGKRNL_PAGING_OP *op, PDXGKRNL_PAGING_RESULT result)
{
    if (ContentAdmit)
    {
        assert(LateContentPacket.PagingResult == NULL);
        DxgkPagingReferencePacketResult(result);
        LateContentPacket.PagingResult = result;
    }
    return ContentBuildStatus;
}
static NTSTATUS BatchRetireStatus;
static VIDSCH_DMA_PACKET LateEvictionPacket;
static NTSTATUS DxgkPagingExecuteBatch(PDXGKRNL_ADAPTER adapter, PDXGKRNL_DEVICE device,
                                        const DXGKRNL_PAGING_OP *ops, ULONG count,
                                        PDXGKVMM_ALLOCATION const *allocations, UINT refs,
                                        ULONG fence, ULONGLONG value, ULONG *outFence,
                                        PBOOLEAN outQueued, PDXGKRNL_PAGING_RESULT result)
{
    assert(count == refs && count != 0 && allocations != NULL && result != NULL);
    DxgkPagingReferencePacketResult(result);
    LateEvictionPacket.PagingResult = result;
    if (BatchRetireStatus != STATUS_PENDING)
        VidSchpCompletePagingResult(&LateEvictionPacket, BatchRetireStatus);
    return STATUS_SUCCESS;
}
'''
program += extract(paging, 'NTSTATUS', 'DxgkPagingExecuteSynchronousWithRetirement')
program += extract(vidmm, 'static VOID', 'DxgkpVidMmHoldPagingContent')
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmForgetPagingContent')
program += extract(vidmm, 'static VOID', 'DxgkpVidMmForgetApertureMapping')
program += extract(vidmm, 'static PVOID', 'DxgkpVidMmHostApertureAddress')
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmMapHostApertureRun')
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmUnmapHostApertureRun')
program += '#define KeWaitForSingleObject TestWaitForHostApertureLock\n'
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmMapHostAperture')
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmUnmapHostAperture')
program += '#undef KeWaitForSingleObject\n'
program += r'''
#define DxgkSubmissionResidencyPinIsHeld(p) (*(p) != 0)
#define STATUS_INTEGER_OVERFLOW (-18)
#define DPRINT(...) ((void)0)
static BOOLEAN VidMmSegmentIsAperture(PDXGKRNL_SEGMENT segment) { return FALSE; }
static void DxgkpVidMmFlushCpuCache(PVOID backing, SIZE_T size)
{
    assert(!"test supplies existing system backing");
}
static BOOLEAN DxgkpVidMmRoundUpPageSize(SIZE_T size, SIZE_T *rounded)
{
    assert(!"test supplies existing system backing");
    return FALSE;
}
static PVOID DxgkpVidMmAllocateBacking(PDXGKVMM_ALLOCATION allocation, SIZE_T size)
{
    return NULL;
}
static VOID DxgkpVidMmPrepareBacking(PDXGKVMM_ALLOCATION allocation, SIZE_T size)
{
    (void)allocation;
    (void)size;
}
static NTSTATUS DxgkpVidMmTransferAllocationContent(PDXGKRNL_ADAPTER adapter,
                                                    PDXGKVMM_ALLOCATION allocation, BOOLEAN upload)
{
    assert(!upload && allocation->SystemMemory != NULL && allocation->Resident);
    return STATUS_SUCCESS;
}
static void DxgkVidMmUnmapAllocationCpu(PDXGKVMM_ALLOCATION allocation)
{
    allocation->CpuAddress = NULL;
}
static void DxgkpVidMmReleaseSegmentPlacement(PDXGKVMM_ALLOCATION allocation)
{
    assert(allocation->Resident && allocation->HostAperturePageCount == 0);
    allocation->Resident = FALSE;
}
'''
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmPrepareEvictionOwned')
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmRecoverAllocationOwned')
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmDetachDestroyAllocationAperture')
program += extract(vidmm, 'static BOOLEAN', 'DxgkpVidMmCanForceDestroyBatch')
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmUnmapApertureForEviction')
program += extract(gpuva, 'static BOOLEAN', 'GpuVaGetRangeEnd')
program += extract(core, 'BOOLEAN', 'DxgkGpuVaCoreRangesOverlap')
program += extract(gpuva, 'BOOLEAN', 'GpuVaRangesOverlap')
program += extract(gpuva, 'static PDXGKRNL_GPUVA_RANGE', 'GpuVaFindOverlapping')
program += r'''
#define GPUVA_PAGE_SIZE PAGE_SIZE
#define GPUVA_RESERVATION_ALIGNMENT (16 * PAGE_SIZE)
static const D3DGPU_VIRTUAL_ADDRESS ScratchBase = GPUVA_RESERVATION_ALIGNMENT;
static NTSTATUS ScratchMapStatus, ScratchFlushStatus, ScratchNotifyStatus;
static ULONG ScratchClears, ScratchFlushes;
static BOOLEAN DxgkGpuVaPagingScratchAvailable(PDXGKRNL_ADAPTER Adapter)
{
    return Adapter->PagingSystemDevice != NULL;
}
static NTSTATUS GpuVaMapSegmentWindow(PDXGKRNL_PROCESS Process, ULONG Segment, ULONGLONG Offset,
                                      ULONGLONG MapBytes, ULONGLONG Reserve, BOOLEAN Scratch,
                                      D3DGPU_VIRTUAL_ADDRESS *Out)
{
    assert(Scratch && MapBytes == PAGE_SIZE && Reserve == GPUVA_RESERVATION_ALIGNMENT);
    assert(IsListEmpty(&Process->GpuVaRangeList));
    PDXGKRNL_GPUVA_RANGE Range = calloc(1, sizeof(*Range));
    assert(Range != NULL);
    Range->GpuVirtualAddress = ScratchBase;
    Range->SizeInBytes = Reserve;
    Range->PagingScratch = TRUE;
    InsertTailList(&Process->GpuVaRangeList, &Range->RangeListEntry);
    Process->GpuVaRangeCount++;
    Process->GpuVaTotalReserved += Reserve;
    *Out = ScratchBase;
    return ScratchMapStatus;
}
static NTSTATUS GpuVaMapPageList(PDXGKRNL_PROCESS Process, PMDL Mdl, ULONGLONG MapBytes,
                                 ULONGLONG Reserve, D3DGPU_VIRTUAL_ADDRESS *Out)
{
    return GpuVaMapSegmentWindow(Process, 0, 0, MapBytes, Reserve, TRUE, Out);
}
static NTSTATUS GpuVaClearPteSpan(PDXGKRNL_PROCESS Process, ULONGLONG Address, ULONGLONG Size)
{
    assert(Process->GpuVaLock && Address == ScratchBase && Size == GPUVA_RESERVATION_ALIGNMENT);
    ScratchClears++;
    return ScratchNotifyStatus;
}
static NTSTATUS DxgkGpuVaFlushPageTableUpdatesForDeviceNoResetWait(PDXGKRNL_PROCESS Process,
                                                                  TEST_PAGING_DEVICE *Device)
{
    assert(!Process->GpuVaLock && Process == Device->ProcessRecord);
    assert(GpuVaFindOverlapping(Process, ScratchBase, PAGE_SIZE) != NULL);
    ScratchFlushes++;
    return ScratchFlushStatus;
}
static DXGK_PTE CommandPtes[3];
static ULONG GpuVaPteIndexFor(PDXGKRNL_ADAPTER Adapter, ULONGLONG Address, ULONG Level)
{
    assert(Level == 0 && Address / PAGE_SIZE < 3);
    return Address / PAGE_SIZE;
}
static PDXGKRNL_GPUVA_PAGE_TABLE GpuVaGetLeafTable(PDXGKRNL_PROCESS Process,
                                                   ULONGLONG Address, BOOLEAN Allocate)
{
    static DXGKRNL_GPUVA_PAGE_TABLE Leaf = {.PagingVa = 0x1000};
    static DXGKRNL_GPUVA_PAGE_TABLE CommandLeaf = {.Entries = CommandPtes};
    assert(Process->GpuVaLock && !Allocate);
    if (Address == 0x1000 || Address == 0x2000)
        return &CommandLeaf;
    assert(Address == ScratchBase);
    return &Leaf;
}
static BOOLEAN GpuVaAllocationPageAddress(PDXGKVMM_ALLOCATION Allocation, ULONGLONG Offset,
                                           ULONG *SegmentId, ULONGLONG *PageAddress)
{
    assert(Allocation->SubmissionResidencyPinCount > 0);
    *SegmentId = Allocation->SegmentId;
    *PageAddress = Allocation->SegmentOffset + Offset;
    return Offset < Allocation->Size;
}
static BOOLEAN GpuVaReferenceBinding(PDXGKRNL_GPUVA_BINDING Binding)
{
    ++Binding->References;
    return TRUE;
}
static void GpuVaDereferenceBinding(PDXGKRNL_GPUVA_BINDING Binding)
{
    assert(Binding->References-- > 1);
}
static NTSTATUS TestTryMutex(ULONG *Lock, int Reason, int Mode,
                             BOOLEAN Alertable, LARGE_INTEGER *Timeout)
{
    assert(Timeout != NULL && Timeout->QuadPart == 0);
    if (*Lock)
        return STATUS_TIMEOUT;
    *Lock = 1;
    return STATUS_SUCCESS;
}
#define STATUS_GRAPHICS_INVALID_ALLOCATION_USAGE (-20)
static BOOLEAN DxgkSubmissionResidencyPinTryAcquire(LONG *Count) { ++*Count; return TRUE; }
static void DxgkVidMmReleaseSubmissionResidencyPin(PDXGKVMM_ALLOCATION Allocation)
{
    assert(Allocation->SubmissionResidencyPinCount-- > 0);
}
'''
program += extract(gpuva, 'NTSTATUS', 'DxgkGpuVaUnmapPagingScratch')
program += extract(gpuva, 'NTSTATUS', 'DxgkGpuVaMapPagingScratch')
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmFinishScratchPaging')
program += extract(gpuva, 'static BOOLEAN', 'GpuVaListCoversRange')
program += extract(gpuva, 'static BOOLEAN', 'GpuVaPinAcquire')
program += extract(gpuva, 'static VOID', 'GpuVaPinRelease')
program += extract(gpuva, 'static BOOLEAN', 'GpuVaRangeHasPin')
program += extract(gpuva, 'static BOOLEAN', 'GpuVaRangeIsPinned')
program += extract(gpuva, 'static BOOLEAN', 'DxgkpGpuVaPinRange')
program += extract(gpuva, 'BOOLEAN', 'DxgkGpuVaPinCommandRange')
program += re.search(r'typedef struct _DXGKRNL_GPUVA_COMMAND_BACKING\n\{[^}]+\}[^;]+;', gpuva).group()
program += '\n#define KeWaitForSingleObject TestTryMutex\n'
program += extract(vidmm, 'NTSTATUS', 'DxgkVidMmTryPinGpuVaPlacement')
program += extract(vidmm, 'VOID', 'DxgkVidMmUnpinGpuVaPlacement')
program += extract(gpuva, 'VOID', 'DxgkGpuVaUnpinCommandBacking')
program += extract(gpuva, 'static BOOLEAN', 'GpuVaCommandPtesMatch')
program += extract(gpuva, 'NTSTATUS', 'DxgkGpuVaPinCommandBacking')
program += '#undef KeWaitForSingleObject\n'
program += extract(gpuva, 'static BOOLEAN', 'GpuVaPresentMappingMatches')
program += extract(gpuva, 'BOOLEAN', 'DxgkGpuVaPinPresentMapping')
program += extract(gpuva, 'static VOID', 'DxgkpGpuVaUnpinRange')
program += extract(gpuva, 'VOID', 'DxgkGpuVaUnpinRange')
program += extract(gpuva, 'VOID', 'DxgkGpuVaUnpinTrackedRange')
program += extract(gpuva, 'BOOLEAN', 'DxgkGpuVaAllocationHasTrackedPins')
program += extract(vidmm, 'static NTSTATUS', 'DxgkpVidMmWaitForAllocationReferences')
program += extract(gpuva, 'static BOOLEAN', 'GpuVaOperationSpan')
program += extract(gpuva, 'static NTSTATUS', 'DxgkpGpuVaUpdateWorker')
program += extract(gpuva, 'NTSTATUS', 'DxgkGpuVaReleasePageTablePool')
program += extract(adapter, 'NTSTATUS', 'DxgkTakePagingDmaBufferAtLeast')
program += extract(paging, 'static NTSTATUS', 'DxgkpPagingReleaseApertureBuffer')
program += extract(paging, 'NTSTATUS', 'DxgkPagingReleaseAperturePool')
program += extract(vidmm, 'NTSTATUS', 'DxgkVidMmUnmapPageTableHostAperture')
program += extract(vidmm, 'NTSTATUS', 'DxgkVidMmMapPageTableSegment')
program += extract(vidmm, 'NTSTATUS', 'DxgkVidMmUnmapPageTableSegment')
program += extract(gpuva, 'static NTSTATUS', 'GpuVaFreePageTables')
program += extract(gpuva, 'static VOID', 'GpuVaPinFreeAll')
program += extract(gpuva, 'NTSTATUS', 'DxgkGpuVaReleaseProcessAddressSpace')
program += extract(gpuva, 'NTSTATUS', 'DxgkGpuVaDestroyProcess') + lifetime + softgpu_fixture
program += extract(softgpu_wddm2, 'NTSTATUS\\nAPIENTRY', 'SoftGpuDdiCreateProcess')
program += extract(softgpu_wddm2, 'NTSTATUS\\nAPIENTRY', 'SoftGpuDdiDestroyProcess')
program += extract(softgpu_wddm2, 'VOID', 'SoftGpuRetireStoppedProcesses') + harness
with tempfile.TemporaryDirectory() as temp:
    path = pathlib.Path(temp) / 'test.c'
    binary = pathlib.Path(temp) / 'test'
    path.write_text(program)
    subprocess.run([args.cc, '-std=gnu11', '-Wall', '-Wno-unused-function', '-o', str(binary), str(path)], check=True)
    failures += subprocess.run([str(binary)]).returncode
print('%s: %d failure(s)' % ('FAIL' if failures else 'PASS', failures))
sys.exit(failures != 0)
