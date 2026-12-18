/* SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Ahmed ARIF <arif193@gmail.com>
 */
#include "dxgkrnl_private.h"
#include "presenttrace.h"
#include <ps4/rxgkvidmmtransfer.h>
#include <debug.h>
#include <stdlib.h>
DPT_BANK g_DxgPresentTrace;

#define DXGK_TRACE_PACKET_CAPACITY 8192
static struct
{
    ULONGLONG Admit, Dispatch, Retire;
    ULONGLONG Visit, Claim, RootTicks;
    ULONG Node, Fence;
    BOOLEAN Complete;
} PacketSamples[DXGK_TRACE_PACKET_CAPACITY];
static ULONGLONG PacketScratch[DXGK_TRACE_PACKET_CAPACITY];
static volatile LONG PacketCount, PacketReadyEpoch, PacketControl;
static ULONG PacketPid;
#define DXGK_TRACE_PRODUCER_CAPACITY 64
static KSPIN_LOCK ProducerLock;
static ULONG ProducerCount, ProducerOverflow;
enum { UploadWithoutDirectBacking, UploadWithDirectBacking, UploadKindCount };
static struct
{
    ULONG Pid, Context, Node;
    DPT_COUNTER Counter[DxgTraceProducerStageCount];
    ULONGLONG SystemReadStreamedBytes, SystemWriteStreamedBytes;
    struct { ULONGLONG Count, Bytes; } Upload[UploadKindCount];
} ProducerTimings[DXGK_TRACE_PRODUCER_CAPACITY];

#define DXGK_TRACE_PIN_FAILURE_CAPACITY 64
static volatile LONG PinFailureCount;
static struct
{
    DXGK_TRACE_PIN_FAILURE Failure;
    ULONG Pid, Tid, Attempts;
    NTSTATUS Status;
    ULONGLONG Start, End;
} PinFailures[DXGK_TRACE_PIN_FAILURE_CAPACITY];

static volatile LONG PinLayoutClaimed;
static struct
{
    ULONG Pid, Tid, Allocation, Segment;
    ULONGLONG Bytes, Alignment;
    DXGMMS2_VIDMM_PRESSURE_V1 Pressure;
    DXGMMS2_VIDMM_LAYOUT_V1 Layout;
    UCHAR AfterTransient[DXGMMS2_VIDMM_LAYOUT_CAPACITY];
} PinLayout;

PDXGMMS2_VIDMM_LAYOUT_V1 DxgPresentTraceBeginPinLayout(LONG Epoch, UCHAR **AfterTransient)
{
    if (!Epoch || DPT_READ(&PacketReadyEpoch) != Epoch)
        return NULL;
    InterlockedIncrement(&g_DxgPresentTrace.Writers);
    if (DPT_READ(&g_DxgPresentTrace.Epoch) == Epoch &&
        DPT_READ(&PacketReadyEpoch) == Epoch &&
        InterlockedCompareExchange(&PinLayoutClaimed, 1, 0) == 0)
    {
        *AfterTransient = PinLayout.AfterTransient;
        return &PinLayout.Layout;
    }
    InterlockedDecrement(&g_DxgPresentTrace.Writers);
    return NULL;
}

VOID DxgPresentTraceEndPinLayout(const DXGMMS2_VIDMM_PRESSURE_V1 *Pressure,
                                ULONG Allocation, ULONG Segment, ULONGLONG Bytes,
                                ULONGLONG Alignment)
{
    ASSERT(DPT_READ(&PinLayoutClaimed) == 1);
    if (Pressure->Limit != 0)
    {
        PinLayout.Pid = HandleToUlong(PsGetCurrentProcessId());
        PinLayout.Tid = HandleToUlong(PsGetCurrentThreadId());
        PinLayout.Allocation = Allocation;
        PinLayout.Segment = Segment;
        PinLayout.Bytes = Bytes;
        PinLayout.Alignment = max(Alignment, 1);
        PinLayout.Pressure = *Pressure;
    }
    else
        InterlockedExchange(&PinLayoutClaimed, 0);
    InterlockedDecrement(&g_DxgPresentTrace.Writers);
}

static VOID DxgDumpPinLayout(ULONG Session)
{
    ULONG Index;

    if (!PinLayoutClaimed)
        return;
    ASSERT(PinLayout.Layout.Count <= RTL_NUMBER_OF(PinLayout.Layout.Ranges));
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL,
               "DXGK_PIN_LAYOUT_BEGIN session=%lu pid=%lu tid=%lu allocation=%08lx segment=%lu bytes=%llu alignment=%llu limit=%llu used=%llu free=%llu held=%llu largest_free=%llu largest_reclaimable=%llu ranges=%lu omitted=%lu\n",
               Session, PinLayout.Pid, PinLayout.Tid, PinLayout.Allocation, PinLayout.Segment,
               PinLayout.Bytes, PinLayout.Alignment, PinLayout.Pressure.Limit, PinLayout.Pressure.Used,
               PinLayout.Pressure.Free, PinLayout.Pressure.Held, PinLayout.Pressure.LargestFree,
               PinLayout.Pressure.LargestReclaimable, PinLayout.Layout.Count, PinLayout.Layout.Omitted);
    for (Index = 0; Index < PinLayout.Layout.Count; ++Index)
        DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL,
                   "DXGK_PIN_LAYOUT_RANGE session=%lu index=%lu offset=%llu bytes=%llu kind=%lu after_transient=%lu\n",
                   Session, Index, PinLayout.Layout.Ranges[Index].Offset,
                   PinLayout.Layout.Ranges[Index].Size, PinLayout.Layout.Ranges[Index].Kind,
                   (ULONG)PinLayout.AfterTransient[Index]);
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, "DXGK_PIN_LAYOUT_END session=%lu\n", Session);
}

VOID DxgPresentTracePinFailure(DPT_SCOPE Scope, const DXGK_TRACE_PIN_FAILURE *Failure,
                              NTSTATUS Status, ULONG Attempts)
{
    LONG Slot;

    if (!Scope.Epoch || DPT_READ(&PacketReadyEpoch) != Scope.Epoch)
        return;
    ASSERT(!NT_SUCCESS(Status) && Failure->Stage < DxgTracePinStageCount);
    InterlockedIncrement(&g_DxgPresentTrace.Writers);
    if (DPT_READ(&g_DxgPresentTrace.Epoch) == Scope.Epoch &&
        DPT_READ(&PacketReadyEpoch) == Scope.Epoch)
    {
        Slot = InterlockedIncrement(&PinFailureCount) - 1;
        if ((ULONG)Slot < ARRAYSIZE(PinFailures))
        {
            PinFailures[Slot].Failure = *Failure;
            PinFailures[Slot].Pid = HandleToUlong(PsGetCurrentProcessId());
            PinFailures[Slot].Tid = HandleToUlong(PsGetCurrentThreadId());
            PinFailures[Slot].Attempts = Attempts;
            PinFailures[Slot].Status = Status;
            PinFailures[Slot].Start = Scope.Start;
            PinFailures[Slot].End = DptNow();
        }
    }
    InterlockedDecrement(&g_DxgPresentTrace.Writers);
}

static VOID DxgDumpPinFailures(const DPT_DOMAIN *Output)
{
    static const char *Names[] = {"aperture", "paging_fence", "residency_lock",
                                 "page_in_transaction", "page_in", "placement", "cache_clean"};
    ULONG Count = min((ULONG)PinFailureCount, ARRAYSIZE(PinFailures));
    ULONG Index;
    ULONGLONG Frequency = Output->Frequency;

    C_ASSERT(ARRAYSIZE(Names) == DxgTracePinStageCount);
    if (!Frequency)
        return;
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL,
            "DXGK_PIN_COUNTS session=%lu samples=%lu lost=%lu\n",
            Output->Session, Count, (ULONG)PinFailureCount - Count);
    for (Index = 0; Index < Count; ++Index)
    {
        const DXGK_TRACE_PIN_FAILURE *Failure = &PinFailures[Index].Failure;
        DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL,
                 "DXGK_PIN_FAILURE pid=%lu tid=%lu allocation=%08lx stage=%s status=%08lx attempts=%lu start_us=%llu elapsed_us=%llu bytes=%llu alignment=%llu segment=%lu supported=%08lx tried=%08lx fence=%lu reclaim_segment=%lu reclaim_status=%08lx irql=%lu page_in=%lu resident=%lu accessed_physically=%lu pending=%lu\n",
                 PinFailures[Index].Pid, PinFailures[Index].Tid, Failure->Allocation,
                 Names[Failure->Stage], PinFailures[Index].Status, PinFailures[Index].Attempts,
                 (PinFailures[Index].Start - Output->Start) * 1000000 / Frequency,
                 (PinFailures[Index].End - PinFailures[Index].Start) * 1000000 / Frequency,
                 Failure->Size, Failure->Alignment, Failure->Segment, Failure->SupportedSegments,
                 Failure->TriedSegments, Failure->Fence, Failure->ReclaimSegment, Failure->ReclaimStatus,
                 Failure->Irql, Failure->PageIn, Failure->Resident,
                 Failure->AccessedPhysically, Failure->PendingPlacement);
        DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL,
                   "DXGK_PIN_STATE pid=%lu allocation=%08lx irql=%lu page_in=%lu "
                   "resident=%lu segment=%lu accessed_physically=%lu pending=%lu\n",
                   PinFailures[Index].Pid, Failure->Allocation, Failure->Irql,
                   Failure->PageIn, Failure->Resident, Failure->Segment,
                   Failure->AccessedPhysically, Failure->PendingPlacement);
        if (Failure->Pressure.Limit != 0)
        {
            const DXGMMS2_VIDMM_PRESSURE_V1 *Pressure = &Failure->Pressure;

            DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL,
                     "DXGK_PIN_PRESSURE pid=%lu tid=%lu allocation=%08lx segment=%lu limit=%llu used=%llu free=%llu held=%llu largest_free=%llu largest_reclaimable=%llu submission=%llu transaction=%llu reference=%llu mapping=%llu priority=%llu other=%llu\n",
                     PinFailures[Index].Pid, PinFailures[Index].Tid, Failure->Allocation,
                     Failure->ReclaimSegment, Pressure->Limit, Pressure->Used, Pressure->Free,
                     Pressure->Held, Pressure->LargestFree, Pressure->LargestReclaimable,
                     Pressure->Blocked[Dxgmms2VidMmBlockSubmission],
                     Pressure->Blocked[Dxgmms2VidMmBlockTransaction],
                     Pressure->Blocked[Dxgmms2VidMmBlockReference],
                     Pressure->Blocked[Dxgmms2VidMmBlockMapping],
                     Pressure->Blocked[Dxgmms2VidMmBlockPriority],
                     Pressure->Blocked[Dxgmms2VidMmBlockOther]);
            DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL,
                     "DXGK_PIN_BARRIERS pid=%lu tid=%lu allocation=%08lx segment=%lu lifecycle=%llu missing_owner=%llu notification=%llu layout=%llu display=%llu no_device=%llu no_resource=%llu\n",
                     PinFailures[Index].Pid, PinFailures[Index].Tid, Failure->Allocation,
                     Failure->ReclaimSegment,
                     Pressure->Blocked[Dxgmms2VidMmBlockLifecycle],
                     Pressure->Blocked[Dxgmms2VidMmBlockMissingOwner],
                     Pressure->Blocked[Dxgmms2VidMmBlockNotification],
                     Pressure->Blocked[Dxgmms2VidMmBlockLayout],
                     Pressure->Blocked[Dxgmms2VidMmBlockDisplay],
                     Pressure->Blocked[Dxgmms2VidMmBlockNoDevice],
                     Pressure->Blocked[Dxgmms2VidMmBlockNoResource]);
        }
    }
}

/* Context handles include their generation. Keep only scalar identities, not
 * object pointers, so teardown cannot invalidate an active/frozen capture.
 * No allocation or printing occurs on the submission path. */
DPT_SCOPE DxgPresentTraceProducerBegin(PDXGKRNL_CONTEXT Context, ULONG Stage)
{
    DPT_SCOPE Scope = {0};
    ULONG Pid, Handle, Node, Index;
    LONG Epoch = DPT_READ(&PacketReadyEpoch);
    KIRQL Irql;

    if (!Epoch || DPT_READ(&g_DxgPresentTrace.Epoch) != Epoch ||
        Stage >= DxgTraceProducerStageCount)
        return Scope;
    Pid = Context && Context->Device && Context->Device->OwnerProcess ?
        HandleToUlong(PsGetProcessId(Context->Device->OwnerProcess)) :
        HandleToUlong(PsGetCurrentProcessId());
    Handle = Context ? Context->Handle : 0;
    Node = Context ? Context->NodeOrdinal : MAXULONG;
    InterlockedIncrement(&g_DxgPresentTrace.Writers);
    if (DPT_READ(&g_DxgPresentTrace.Epoch) == Epoch &&
        DPT_READ(&PacketReadyEpoch) == Epoch)
    {
        KeAcquireSpinLock(&ProducerLock, &Irql);
        for (Index = 0; Index < ProducerCount; ++Index)
            if (ProducerTimings[Index].Pid == Pid &&
                ProducerTimings[Index].Context == Handle &&
                ProducerTimings[Index].Node == Node)
                break;
        if (Index < DXGK_TRACE_PRODUCER_CAPACITY)
        {
            if (Index == ProducerCount)
            {
                ProducerTimings[Index].Pid = Pid;
                ProducerTimings[Index].Context = Handle;
                ProducerTimings[Index].Node = Node;
                ++ProducerCount;
            }
            ++ProducerTimings[Index].Counter[Stage].Entered;
            Scope.Epoch = Epoch;
            Scope.Metric = Index * DxgTraceProducerStageCount + Stage;
            Scope.Start = DptNow();
        }
        else
            ++ProducerOverflow;
        KeReleaseSpinLock(&ProducerLock, Irql);
    }
    InterlockedDecrement(&g_DxgPresentTrace.Writers);
    return Scope;
}

static VOID DxgPresentTraceEndCopy(DPT_SCOPE Scope, NTSTATUS Status,
                                   ULONGLONG Bytes, ULONGLONG StreamedBytes, BOOLEAN DirectBacking)
{
    DPT_COUNTER *Counter;
    ULONGLONG Ticks;
    ULONG Index = Scope.Metric / DxgTraceProducerStageCount;
    ULONG Stage = Scope.Metric % DxgTraceProducerStageCount;
    KIRQL Irql;

    if (!Scope.Epoch || DPT_READ(&g_DxgPresentTrace.Epoch) != Scope.Epoch)
        return;
    ASSERT(StreamedBytes <= Bytes &&
           (StreamedBytes == 0 || Stage == DxgTraceCpuReadSystemSegment ||
            Stage == DxgTraceCpuWriteSystemSegment));
    Ticks = DptNow() - Scope.Start;
    InterlockedIncrement(&g_DxgPresentTrace.Writers);
    if (DPT_READ(&g_DxgPresentTrace.Epoch) == Scope.Epoch &&
        DPT_READ(&PacketReadyEpoch) == Scope.Epoch)
    {
        KeAcquireSpinLock(&ProducerLock, &Irql);
        Counter = &ProducerTimings[Index].Counter[Stage];
        ++Counter->Completed;
        Counter->Failed += !NT_SUCCESS(Status);
        if (NT_SUCCESS(Status))
        {
            Counter->Bytes += Bytes;
            if (Stage == DxgTraceCpuReadSystemSegment)
                ProducerTimings[Index].SystemReadStreamedBytes += StreamedBytes;
            else if (Stage == DxgTraceCpuWriteSystemSegment)
            {
                ULONG Kind = DirectBacking ? UploadWithDirectBacking : UploadWithoutDirectBacking;

                ProducerTimings[Index].SystemWriteStreamedBytes += StreamedBytes;
                ++ProducerTimings[Index].Upload[Kind].Count;
                ProducerTimings[Index].Upload[Kind].Bytes += Bytes;
            }
        }
        Counter->Ticks += Ticks;
        Counter->MaxTicks = max(Counter->MaxTicks, Ticks);
        KeReleaseSpinLock(&ProducerLock, Irql);
    }
    InterlockedDecrement(&g_DxgPresentTrace.Writers);
}

VOID DxgPresentTraceProducerEndCopy(DPT_SCOPE Scope, NTSTATUS Status,
                                   ULONGLONG Bytes, ULONGLONG StreamedBytes)
{
    DxgPresentTraceEndCopy(Scope, Status, Bytes, StreamedBytes, FALSE);
}

VOID DxgPresentTraceProducerEndCpuUpload(DPT_SCOPE Scope, ULONGLONG Bytes,
                                        ULONGLONG StreamedBytes, BOOLEAN DirectBacking)
{
    DxgPresentTraceEndCopy(Scope, STATUS_SUCCESS, Bytes, StreamedBytes, DirectBacking);
}

static VOID DxgDumpProducers(ULONGLONG Frequency)
{
    static const char *Names[] = {"command_admission", "context_room", "transaction_reacquire",
                                 "device_idle", "page_in_transaction", "page_in",
                                 "reclaim_plan", "reclaim_save", "page_in_restore",
                                 "cpu_read_system_segment", "cpu_read_device_segment", "cpu_read_flush",
                                 "kmd_read_system_segment", "kmd_write_system_segment",
                                 "cpu_write_system_segment"};
    ULONG Index, Stage;

    C_ASSERT(ARRAYSIZE(Names) == DxgTraceProducerStageCount);
    if (!Frequency)
        return;
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL,
               "DXGK_PRODUCER_COUNTS contexts=%lu overflow=%lu\n", ProducerCount, ProducerOverflow);
    for (Index = 0; Index < ProducerCount; ++Index)
        for (Stage = 0; Stage < DxgTraceProducerStageCount; ++Stage)
        {
            DPT_COUNTER *Counter = &ProducerTimings[Index].Counter[Stage];
            if (!Counter->Entered)
                continue;
            DbgPrintEx(DPFLTR_IHVVIDEO_ID,
                     Stage >= DxgTraceDeviceIdle ? DPFLTR_ERROR_LEVEL : DPFLTR_INFO_LEVEL,
                     "DXGK_PRODUCER_TIMING pid=%lu context=%08lx node=%lu phase=%s entered=%llu completed=%llu unfinished=%llu failed=%llu total_us=%llu avg_us=%llu max_us=%llu bytes=%llu wc_stream_bytes=%llu\n",
                     ProducerTimings[Index].Pid, ProducerTimings[Index].Context,
                     ProducerTimings[Index].Node, Names[Stage], Counter->Entered,
                     Counter->Completed, Counter->Entered - Counter->Completed,
                     Counter->Failed, Counter->Ticks * 1000000 / Frequency,
                     Counter->Completed ? Counter->Ticks * 1000000 / Frequency / Counter->Completed : 0,
                     Counter->MaxTicks * 1000000 / Frequency, Counter->Bytes,
                     Stage == DxgTraceCpuReadSystemSegment ? ProducerTimings[Index].SystemReadStreamedBytes :
                     Stage == DxgTraceCpuWriteSystemSegment ? ProducerTimings[Index].SystemWriteStreamedBytes : 0);
            if (Stage == DxgTraceCpuWriteSystemSegment)
                DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL,
                           "DXGK_CPU_UPLOAD pid=%lu context=%08lx node=%lu "
                           "no_direct_backing_count=%llu no_direct_backing_bytes=%llu direct_backing_count=%llu direct_backing_bytes=%llu\n",
                           ProducerTimings[Index].Pid, ProducerTimings[Index].Context, ProducerTimings[Index].Node,
                           ProducerTimings[Index].Upload[UploadWithoutDirectBacking].Count,
                           ProducerTimings[Index].Upload[UploadWithoutDirectBacking].Bytes,
                           ProducerTimings[Index].Upload[UploadWithDirectBacking].Count,
                           ProducerTimings[Index].Upload[UploadWithDirectBacking].Bytes);
        }
}
static struct
{
    volatile LONG64 Total, Maximum;
    volatile LONG Count;
} ContextTimings[32][3];

DPT_SCOPE DxgPresentTraceContextBegin(ULONG Pid)
{
    DPT_SCOPE Scope = {0};
    LONG Epoch = DPT_READ(&PacketReadyEpoch);
    if (Epoch && DPT_READ(&g_DxgPresentTrace.Epoch) == Epoch && Pid == PacketPid)
    {
        Scope.Epoch = Epoch;
        Scope.Start = DptNow();
    }
    return Scope;
}

VOID DxgPresentTraceContextEnd(DPT_SCOPE Scope, ULONG Node, ULONG Kind)
{
    LONG64 Ticks, Maximum;
    if (!Scope.Epoch || Node >= 32 || Kind >= 3 ||
        DPT_READ(&g_DxgPresentTrace.Epoch) != Scope.Epoch)
        return;
    Ticks = DptNow() - Scope.Start;
    InterlockedIncrement(&g_DxgPresentTrace.Writers);
    if (DPT_READ(&g_DxgPresentTrace.Epoch) == Scope.Epoch &&
        DPT_READ(&PacketReadyEpoch) == Scope.Epoch)
    {
        InterlockedExchangeAdd64(&ContextTimings[Node][Kind].Total, Ticks);
        InterlockedIncrement(&ContextTimings[Node][Kind].Count);
        Maximum = DPT_READ64(&ContextTimings[Node][Kind].Maximum);
        while (Ticks > Maximum)
        {
            LONG64 Previous = InterlockedCompareExchange64(&ContextTimings[Node][Kind].Maximum, Ticks, Maximum);
            if (Previous == Maximum)
                break;
            Maximum = Previous;
        }
    }
    InterlockedDecrement(&g_DxgPresentTrace.Writers);
}

VOID DxgPresentTracePacket(ULONG Pid, ULONG Node, ULONG Fence,
                          DPT_SCOPE Queue, DPT_SCOPE Dispatch, BOOLEAN Complete,
                          ULONGLONG Visit, ULONGLONG Claim, ULONGLONG RootTicks)
{
    ULONGLONG End;
    LONG Slot;
    if (!Dispatch.Epoch || DPT_READ(&PacketReadyEpoch) != Dispatch.Epoch ||
        DPT_READ(&g_DxgPresentTrace.Epoch) != Dispatch.Epoch)
        return;
    End = DptNow();
    InterlockedIncrement(&g_DxgPresentTrace.Writers);
    if (DPT_READ(&g_DxgPresentTrace.Epoch) == Dispatch.Epoch &&
        DPT_READ(&PacketReadyEpoch) == Dispatch.Epoch && Pid == PacketPid &&
        Queue.Start >= g_DxgPresentTrace.Data.Start && Dispatch.Start >= Queue.Start)
    {
        Slot = InterlockedIncrement(&PacketCount) - 1;
        if ((ULONG)Slot < DXGK_TRACE_PACKET_CAPACITY)
        {
            PacketSamples[Slot].Admit = Queue.Start;
            PacketSamples[Slot].Dispatch = Dispatch.Start;
            PacketSamples[Slot].Retire = End;
            PacketSamples[Slot].Visit = Visit;
            PacketSamples[Slot].Claim = Claim;
            PacketSamples[Slot].RootTicks = RootTicks;
            PacketSamples[Slot].Node = Node;
            PacketSamples[Slot].Fence = Fence;
            PacketSamples[Slot].Complete = Complete;
        }
    }
    InterlockedDecrement(&g_DxgPresentTrace.Writers);
}

static int __cdecl DxgComparePacketTicks(const void *Left, const void *Right)
{
    ULONGLONG A = *(const ULONGLONG *)Left, B = *(const ULONGLONG *)Right;
    return (A > B) - (A < B);
}

static VOID DxgDumpPackets(ULONGLONG Frequency, ULONGLONG Start)
{
    static const char *Names[] = {"admit_to_dispatch", "dispatch_to_retire", "admit_to_retire",
                                 "admit_to_visit", "visit_to_claim", "claim_to_dispatch", "root_publish"};
    ULONG Count = min((ULONG)PacketCount, DXGK_TRACE_PACKET_CAPACITY);
    ULONG Index, Node, Phase, MaxNode = 0;
    static const char *ContextNames[] = {"worker_ready", "gpu_wait", "gpu_signal"};
    if (!Frequency)
        return;
    for (Node = 0; Node < 32; ++Node)
        for (Phase = 0; Phase < 3; ++Phase)
            if (ContextTimings[Node][Phase].Count)
                DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_INFO_LEVEL,
                         "DXGK_CONTEXT_TIMING pid=%lu node=%lu phase=%s samples=%ld avg_us=%llu max_us=%llu\n",
                         PacketPid, Node, ContextNames[Phase], ContextTimings[Node][Phase].Count,
                         (ULONGLONG)ContextTimings[Node][Phase].Total * 1000000 / Frequency / ContextTimings[Node][Phase].Count,
                         (ULONGLONG)ContextTimings[Node][Phase].Maximum * 1000000 / Frequency);
    if (!Count)
        return;
    DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_INFO_LEVEL,
               "DXGK_PACKET_COUNTS pid=%lu samples=%lu lost=%lu\n", PacketPid, Count, (ULONG)PacketCount - Count);
    for (Index = 0; Index < Count; ++Index)
        MaxNode = max(MaxNode, PacketSamples[Index].Node);
    for (Node = 0; Node <= MaxNode && Node < 32; ++Node)
    {
        ULONG Worst = MAXULONG;
        for (Phase = 0; Phase < ARRAYSIZE(Names); ++Phase)
        {
            ULONGLONG Sum = 0;
            ULONG Samples = 0, Failed = 0;
            for (Index = 0; Index < Count; ++Index)
            {
                ULONGLONG Ticks;
                if (PacketSamples[Index].Node != Node)
                    continue;
                if (Phase >= 3 && (!PacketSamples[Index].Visit || !PacketSamples[Index].Claim))
                    continue;
                switch (Phase)
                {
                    case 0: Ticks = PacketSamples[Index].Dispatch - PacketSamples[Index].Admit; break;
                    case 1: Ticks = PacketSamples[Index].Retire - PacketSamples[Index].Dispatch; break;
                    case 2: Ticks = PacketSamples[Index].Retire - PacketSamples[Index].Admit; break;
                    case 3: Ticks = PacketSamples[Index].Visit - PacketSamples[Index].Admit; break;
                    case 4: Ticks = PacketSamples[Index].Claim - PacketSamples[Index].Visit; break;
                    case 5: Ticks = PacketSamples[Index].Dispatch - PacketSamples[Index].Claim; break;
                    default: Ticks = PacketSamples[Index].RootTicks; break;
                }
                PacketScratch[Samples++] = Ticks;
                Sum += Ticks;
                Failed += !PacketSamples[Index].Complete;
                if (Phase == 2 && (Worst == MAXULONG || Ticks >
                    PacketSamples[Worst].Retire - PacketSamples[Worst].Admit))
                    Worst = Index;
            }
            if (!Samples)
                continue;
            qsort(PacketScratch, Samples, sizeof(PacketScratch[0]), DxgComparePacketTicks);
            DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_INFO_LEVEL,
                     "DXGK_PACKET_TIMING pid=%lu node=%lu phase=%s samples=%lu failed=%lu avg_us=%llu p50_us=%llu p95_us=%llu p99_us=%llu max_us=%llu\n",
                     PacketPid, Node, Names[Phase], Samples, Failed, Sum * 1000000 / Frequency / Samples,
                     PacketScratch[(Samples - 1) / 2] * 1000000 / Frequency,
                     PacketScratch[(Samples - 1) * 95 / 100] * 1000000 / Frequency,
                     PacketScratch[(Samples - 1) * 99 / 100] * 1000000 / Frequency,
                     PacketScratch[Samples - 1] * 1000000 / Frequency);
        }
        if (Worst != MAXULONG)
            DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_INFO_LEVEL,
                     "DXGK_PACKET_SLOW pid=%lu node=%lu fence=%lu admit_us=%llu dispatch_us=%llu retire_us=%llu\n",
                     PacketPid, Node, PacketSamples[Worst].Fence,
                     (PacketSamples[Worst].Admit - Start) * 1000000 / Frequency,
                     (PacketSamples[Worst].Dispatch - Start) * 1000000 / Frequency,
                     (PacketSamples[Worst].Retire - Start) * 1000000 / Frequency);
    }
}

LONG DxgPresentTraceControl(const DPT_REQUEST *Request, DPT_DOMAIN *Output, ULONG Bytes)
{
    LONG Result;
    if (InterlockedCompareExchange(&PacketControl, 1, 0))
        return (LONG)0x800700aa;
    Result = DptControl(&g_DxgPresentTrace, Request, Output, Bytes, 0);
    if (Result >= 0 && Request->Operation == DPT_START)
    {
        InterlockedExchange(&PacketReadyEpoch, 0);
        PacketCount = 0;
        PinFailureCount = 0;
        PinLayoutClaimed = 0;
        KeInitializeSpinLock(&ProducerLock);
        ProducerCount = ProducerOverflow = 0;
        RtlZeroMemory(ProducerTimings, sizeof(ProducerTimings));
        RtlZeroMemory(ContextTimings, sizeof(ContextTimings));
        PacketPid = HandleToUlong(PsGetCurrentProcessId());
        InterlockedExchange(&PacketReadyEpoch, DPT_READ(&g_DxgPresentTrace.Epoch));
    }
    else if (Result >= 0 && Request->Operation == DPT_STOP &&
             InterlockedExchange(&PacketReadyEpoch, 0) != 0)
    {
        DxgDumpPackets(Output->Frequency, Output->Start);
        DxgDumpProducers(Output->Frequency);
        DxgDumpPinFailures(Output);
        DxgDumpPinLayout(Output->Session);
    }
    InterlockedExchange(&PacketControl, 0);
    return Result;
}
