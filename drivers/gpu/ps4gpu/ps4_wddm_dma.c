/*
 * PROJECT:     LiberNT PlayStation 4 GPU Display Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hardware WDDM Node-0 DMA execution over PS4 sDMA0 + GFX7 + IH MSI
 * COPYRIGHT:   Copyright 2026 LiberNT Contributors
 */

#include "ps4_wddm_dma.h"
#include "ps4_wddm_state_core.h"
#include "softgpu_2d_core.h"
#include "ps4_log.h"

#define PS4_WDDM_POOL_TAG                   'mW4P'
#define PS4_WDDM_SDMA_MAX_PITCH_PIXELS      0x4000UL
#define PS4_WDDM_SDMA_MAX_COORD             0x3FFFUL
#define PS4_WDDM_SDMA_MAX_DIM               0x4000UL
#define PS4_WDDM_SDMA_COPY_SUBWIN_DWORDS    13UL
#define PS4_WDDM_SDMA_CONST_FILL_DWORDS     5UL
#define PS4_WDDM_SDMA_FILL_CHUNK_BYTES      0x1FFFF8ULL
#define PS4_WDDM_BATCH_OVERHEAD_DWORDS      16UL
#define PS4_WDDM_MAX_BATCH_DWORDS           (PS4_SDMA_RING_DWORDS - 64UL)
#define PS4_WDDM_MAX_BATCH_FILL_ROWS        2800UL
#define PS4_WDDM_MAX_3D_SDMA_CMDS_PER_BATCH 64UL
#define PS4_WDDM_WATCHDOG_MS                16UL
#define PS4_WDDM_PUMP_MS                    1UL
#define PS4_WDDM_DPC_MAX_RETIRES            64UL
#define PS4_WDDM_DPC_MAX_STEPS              32UL
#define PS4_WDDM_RESET_FENCE_TIMEOUT_MS     100UL
#define PS4_WDDM_VIDMM_PROBE_BYTES         PS4_WDDM_VIDMM_DIRECT_UPLOAD_MAX_BYTES
#define PS4_WDDM_VIDMM_STAGING_MAX_BYTES   (32UL * 1024 * 1024)
#define PS4_WDDM_VIDMM_PROBE_CANARY        0xa5a5a5a5UL

typedef struct _PS4_WDDM_NOTIFY_CTX
{
    PSOFTGPU_DEVICE Device;
    ULONG           FenceId;
    NTSTATUS        Status;
} PS4_WDDM_NOTIFY_CTX, *PPS4_WDDM_NOTIFY_CTX;

typedef struct _PS4_WDDM_PREEMPT_NOTIFY_CTX
{
    PSOFTGPU_DEVICE Device;
    ULONG           PreemptionFenceId;
    ULONG           LastCompletedFenceId;
} PS4_WDDM_PREEMPT_NOTIFY_CTX, *PPS4_WDDM_PREEMPT_NOTIFY_CTX;

/*
 * Per-slot IsPs43d sidecar array stored immediately after the
 * PS4_WDDM_PENDING_RING_SIZE slot array in Wddm->PendingRing's pool block.
 */
static __inline PBOOLEAN
Ps4WddmSlotIsPs43dPtr(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ ULONG RingIndex)
{
    PBOOLEAN Flags = (PBOOLEAN)(Wddm->PendingRing + PS4_WDDM_PENDING_RING_SIZE);
    return &Flags[RingIndex % PS4_WDDM_PENDING_RING_SIZE];
}

static VOID
Ps4WddmReleaseVirtualDmaCopyLocked(
    _Inout_ PPS4_WDDM_PENDING_SLOT Slot)
{
    PVOID Copy = Ps4WddmTakeVirtualDmaCopy(&Slot->VirtualDmaCopy,
                                             &Slot->VirtualDmaCopySize);

    if (Copy != NULL)
        MmFreeContiguousMemory(Copy);
}

static __inline BOOLEAN
Ps4WddmEngineIrqLive(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ PS4_WDDM_ENGINE Engine)
{
    if (Wddm == NULL || Wddm->Ih == NULL)
        return FALSE;

    if (Engine == Ps4WddmEngineGfx)
        return Ps4IhHasDeliveredGfxEopIrqs(Wddm->Ih);
    if (Engine == Ps4WddmEngineSdma)
        return Ps4IhHasDeliveredSdmaIrqs(Wddm->Ih);

    return Ps4IhHasDeliveredGfxEopIrqs(Wddm->Ih) &&
           Ps4IhHasDeliveredSdmaIrqs(Wddm->Ih);
}

static __inline PS4_WDDM_ENGINE
Ps4WddmHeadEngineLocked(
    _In_ const PS4_WDDM_DMA_STATE *Wddm)
{
    if (Wddm == NULL || Wddm->PendingRing == NULL ||
        Wddm->PendingHead == Wddm->PendingTail)
    {
        return Ps4WddmEngineNone;
    }

    return Wddm->PendingRing[Wddm->PendingHead % PS4_WDDM_PENDING_RING_SIZE].Engine;
}

static __inline ULONG
Ps4WddmInFlightPollDelayMs(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ PS4_WDDM_ENGINE Engine)
{
    return Ps4WddmEngineIrqLive(Wddm, Engine) ? PS4_WDDM_WATCHDOG_MS : PS4_WDDM_PUMP_MS;
}

static VOID
NTAPI
Ps4WddmRetireDpcRoutine(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PPS4_WDDM_DMA_STATE Wddm = (PPS4_WDDM_DMA_STATE)DeferredContext;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (Wddm == NULL || !Wddm->Enabled || Wddm->Device == NULL)
        return;

    Ps4WddmDmaProcessDpc(Wddm, Wddm->Device);
}

VOID
Ps4WddmDmaKickRetire(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    KIRQL OldIrql;
    if (Wddm == NULL || !Wddm->Enabled || !Wddm->TimerInitialized)
        return;

    KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
    if (Wddm->Enabled && !Wddm->Resetting && Wddm->PendingHead != Wddm->PendingTail)
        (VOID)KeInsertQueueDpc(&Wddm->RetireDpc, NULL, NULL);
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
}

VOID
Ps4WddmDmaQueryState(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Out_ PPS4GPU_ESCAPE_QUERY_WDDM_STATE State)
{
    KIRQL OldIrql;
    BOOLEAN LockState;

    if (State == NULL)
        return;

    RtlZeroMemory(State, sizeof(*State));
    State->Version = PS4GPU_WDDM_STATE_VERSION;
    if (Wddm == NULL)
        return;

    LockState = Wddm->Initialized || Wddm->Enabled || Wddm->Resetting ||
                Wddm->RestartReady;
    if (LockState)
        KeAcquireSpinLock(&Wddm->Lock, &OldIrql);

    if (Wddm->Initialized)
        State->StateFlags |= PS4GPU_WDDM_STATE_INITIALIZED;
    if (Wddm->Enabled)
        State->StateFlags |= PS4GPU_WDDM_STATE_ENABLED;
    if (Wddm->Resetting)
        State->StateFlags |= PS4GPU_WDDM_STATE_RESETTING;
    if (Wddm->RestartReady)
        State->StateFlags |= PS4GPU_WDDM_STATE_RESTART_READY;
    if (Wddm->FaultReported)
        State->StateFlags |= PS4GPU_WDDM_STATE_FAULT_REPORTED;
    if (Wddm->SwHandoffActive)
        State->StateFlags |= PS4GPU_WDDM_STATE_SW_HANDOFF;
    if (Wddm->VidMmTransferQualified)
        State->StateFlags |= PS4GPU_WDDM_STATE_VIDMM_QUALIFIED;
    if (Wddm->VidMmTransferCancelled)
        State->StateFlags |= PS4GPU_WDDM_STATE_VIDMM_CANCELLED;
    if (Wddm->VidMmDirectMapUncertain)
        State->StateFlags |= PS4GPU_WDDM_STATE_VIDMM_MAP_UNCERTAIN;

    State->PendingHead = Wddm->PendingHead;
    State->PendingTail = Wddm->PendingTail;
    State->PendingCount = Wddm->PendingTail >= Wddm->PendingHead ?
        Wddm->PendingTail - Wddm->PendingHead : 0;
    State->FaultedFence = Wddm->FaultedFence;
    State->FaultStatus = Wddm->FaultStatus;
    State->SwHandoffFence = Wddm->SwHandoffFence;
    State->LastSdmaFence = Wddm->LastSdmaFence;
    State->LastGfxFence = Wddm->LastGfxFence;
    State->VidMmUnretiredFence = Wddm->VidMmTransferUnretiredFence;
    State->VidMmCompletedDirections = Wddm->VidMmTransferCompletedDirections;

    if (Wddm->PendingRing != NULL && State->PendingCount != 0)
    {
        const PS4_WDDM_PENDING_SLOT *Head =
            &Wddm->PendingRing[Wddm->PendingHead % PS4_WDDM_PENDING_RING_SIZE];

        State->HeadState = (ULONG)Head->State;
        State->HeadEngine = (ULONG)Head->Engine;
        State->HeadWddmFence = Head->WddmFenceId;
        State->HeadHwFence = Head->HwFence;
    }

    if (Wddm->Gfx != NULL)
    {
        State->GfxEngineResets = (ULONG)InterlockedCompareExchange(&Wddm->Gfx->EngineResets, 0, 0);
        State->GfxRingNextFence = Wddm->Gfx->GfxRing.NextFence;
        State->GfxRingCompletedFence = Wddm->Gfx->GfxRing.CompletedFence;
    }
    if (Wddm->Sdma != NULL)
    {
        State->SdmaNextFence = Wddm->Sdma->Engine[0].NextFence;
        State->SdmaCompletedFence = Wddm->Sdma->Engine[0].CompletedFence;
    }

    State->HwSubmits = (ULONGLONG)InterlockedCompareExchange64(
        &Wddm->HwSubmits, 0, 0);
    State->QueuedHwPumps = (ULONGLONG)InterlockedCompareExchange64(
        &Wddm->QueuedHwPumps, 0, 0);
    State->DeferredSoftGpu = (ULONGLONG)InterlockedCompareExchange64(
        &Wddm->DeferredSoftGpu, 0, 0);
    State->VirtualSubmits = (ULONGLONG)InterlockedCompareExchange64(
        &Wddm->VirtualSubmits, 0, 0);
    State->WatchdogTicks = (ULONGLONG)InterlockedCompareExchange64(
        &Wddm->WatchdogTicks, 0, 0);
    State->DmaFaults = (ULONGLONG)InterlockedCompareExchange64(
        &Wddm->DmaFaults, 0, 0);
    State->TdrResets = (ULONGLONG)InterlockedCompareExchange64(
        &Wddm->TdrResets, 0, 0);
    State->PreemptionRequests = (ULONGLONG)InterlockedCompareExchange64(
        &Wddm->PreemptionRequests, 0, 0);
    State->PreemptionsCompleted = (ULONGLONG)InterlockedCompareExchange64(
        &Wddm->PreemptionsCompleted, 0, 0);

    if (LockState)
        KeReleaseSpinLock(&Wddm->Lock, OldIrql);
}

ULONGLONG
Ps4WddmTimesBegin(
    _In_ const PS4_WDDM_DMA_STATE *Wddm)
{
    return Wddm->Times.Enabled != 0 ? (ULONGLONG)KeQueryPerformanceCounter(NULL).QuadPart : 0ULL;
}

/*
 * Close the interval since the last call. It was busy if work is still outstanding. If
 * not, the work completed somewhere in it. A completion interrupt per IB, or per batch
 * of them, keeps the intervals short.
 */
static VOID
Ps4WddmTimesUpdateLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    PPS4_WDDM_TIMES Times = &Wddm->Times;
    ULONGLONG Now;
    BOOLEAN Busy;

    if (Times->Enabled == 0)
        return;

    Busy = Ps4SdmaQueryCompletedFence(Wddm->Sdma) < Wddm->LastSdmaFence ||
           (Wddm->Gfx != NULL && Wddm->Gfx->Initialized &&
            Ps4Gfx7QueryCompletedFence(Wddm->Gfx, FALSE) < Wddm->LastGfxFence);
    Now = Ps4WddmTimesBegin(Wddm);
    if (Times->Busy)
    {
        if (Busy)
            Times->BusyTicks += Now - Times->Since;
        else
            Times->UnsureTicks += Now - Times->Since;
    }
    Times->Busy = Busy;
    Times->Since = Now;
}

/* Call this right before an IB or a copy goes to its ring. */
static VOID
Ps4WddmTimesStartLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    if (Wddm->Times.Enabled == 0)
        return;

    Ps4WddmTimesUpdateLocked(Wddm);
    if (!Wddm->Times.Busy)
    {
        Wddm->Times.Starts++;
        Wddm->Times.Busy = TRUE;
    }
}

/* Count one Ps4WddmTryEmitHwDma that began at Begin. */
static VOID
Ps4WddmTimesEmittedLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONGLONG Begin,
    _In_ BOOLEAN Stalled)
{
    if (Begin == 0ULL)
        return;

    Wddm->Times.EmitTicks += Ps4WddmTimesBegin(Wddm) - Begin;
    if (Stalled)
        Wddm->Times.Stalls[Wddm->Times.StallCause]++;
}

/* Count a submission right after it went to its ring, before its planned wait is committed. */
static VOID
Ps4WddmTimesSubmittedLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ BOOLEAN IsGfx,
    _In_ ULONG Ibs)
{
    PPS4_WDDM_TIMES Times = &Wddm->Times;

    if (Times->Enabled == 0)
        return;

    if (IsGfx)
    {
        Times->GfxIbs += Ibs;
        Times->GfxFences++;
    }
    else
    {
        Times->SdmaFences++;
    }
    if (Times->AnySubmit && Times->LastWasGfx != IsGfx)
        Times->EngineChanges++;
    if (Wddm->NextWait.McAddr != 0ULL)
        Times->EngineWaits++;
    Times->AnySubmit = TRUE;
    Times->LastWasGfx = IsGfx;
}

VOID
Ps4WddmDmaCountPresentCopy(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONGLONG Begin)
{
    if (Begin == 0ULL)
        return;

    InterlockedAdd64(&Wddm->Times.PresentWaitTicks, (LONG64)(Ps4WddmTimesBegin(Wddm) - Begin));
    InterlockedIncrement64(&Wddm->Times.PresentCopies);
}

static ULONGLONG
Ps4WddmTicksToUs(
    _In_ ULONGLONG Ticks)
{
    LARGE_INTEGER Frequency;
    ULONGLONG Hz;

    (VOID)KeQueryPerformanceCounter(&Frequency);
    Hz = (ULONGLONG)Frequency.QuadPart;
    /* The product of the whole tick count would overflow. */
    return Ticks / Hz * 1000000ULL + Ticks % Hz * 1000000ULL / Hz;
}

NTSTATUS
Ps4WddmDmaQueryTimes(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4GPU_ESCAPE_QUERY_WDDM_TIMES Times)
{
    ULONG i;
    KIRQL OldIrql;

    if (!Wddm->Initialized || !Wddm->Enabled)
        return STATUS_DEVICE_NOT_READY;

    KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
    Wddm->Times.Enabled = 1;
    Ps4WddmTimesUpdateLocked(Wddm);
    Times->GpuBusyUs = Wddm->Times.BusyTicks;
    Times->GpuUnsureUs = Wddm->Times.UnsureTicks;
    Times->EmitUs = Wddm->Times.EmitTicks;
    Times->GpuStarts = Wddm->Times.Starts;
    Times->Submits = Wddm->Times.Submits;
    Times->QueuedAhead = Wddm->Times.QueuedAhead;
    Times->Stalls = 0ULL;
    for (i = 0; i < Ps4WddmStallCount; ++i)
        Times->Stalls += Wddm->Times.Stalls[i];
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
    Times->RenderUs = (ULONGLONG)InterlockedCompareExchange64(&Wddm->Times.RenderTicks, 0, 0);

    Times->GpuBusyUs = Ps4WddmTicksToUs(Times->GpuBusyUs);
    Times->GpuUnsureUs = Ps4WddmTicksToUs(Times->GpuUnsureUs);
    Times->EmitUs = Ps4WddmTicksToUs(Times->EmitUs);
    Times->RenderUs = Ps4WddmTicksToUs(Times->RenderUs);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4WddmDmaQueryCounts(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4GPU_ESCAPE_QUERY_WDDM_COUNTS Counts)
{
    const PS4_WDDM_TIMES *Times = &Wddm->Times;
    KIRQL OldIrql;

    if (!Wddm->Initialized || !Wddm->Enabled)
        return STATUS_DEVICE_NOT_READY;

    KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
    Wddm->Times.Enabled = 1;
    Counts->StallsEngine = Times->Stalls[Ps4WddmStallEngine];
    Counts->StallsSlots = Times->Stalls[Ps4WddmStallSlots];
    Counts->StallsRing = Times->Stalls[Ps4WddmStallRing];
    Counts->StallsStream = Times->Stalls[Ps4WddmStallStream];
    Counts->StallsOther = Times->Stalls[Ps4WddmStallOther];
    Counts->GfxIbs = Times->GfxIbs;
    Counts->GfxFences = Times->GfxFences;
    Counts->SdmaFences = Times->SdmaFences;
    Counts->EngineChanges = Times->EngineChanges;
    Counts->EngineWaits = Times->EngineWaits;
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
    Counts->PresentCopies = (ULONGLONG)InterlockedCompareExchange64(&Wddm->Times.PresentCopies, 0, 0);
    Counts->PresentWaitUs = Ps4WddmTicksToUs(
        (ULONGLONG)InterlockedCompareExchange64(&Wddm->Times.PresentWaitTicks, 0, 0));
    return STATUS_SUCCESS;
}

static VOID
Ps4WddmArmTimerLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONG DelayMs)
{
    ULONGLONG Now;
    ULONGLONG NewDeadline;
    LARGE_INTEGER DueTime;

    if (!Wddm->TimerInitialized || !Wddm->Enabled || Wddm->Resetting)
        return;

    Now = KeQueryInterruptTime();
    NewDeadline = Now + (ULONGLONG)DelayMs * 10000ULL;
    if (Wddm->TimerArmed && Wddm->TimerDeadline100ns <= NewDeadline)
        return;

    Wddm->TimerArmed = TRUE;
    Wddm->TimerDeadline100ns = NewDeadline;
    DueTime.QuadPart = -((LONGLONG)DelayMs * 10000LL);
    KeSetTimer(&Wddm->WatchdogTimer, DueTime, &Wddm->WatchdogDpc);
}

/*
 * A timer expires on a clock tick, and the default tick is up to 15.6 ms. Ask for a 1 ms
 * tick while the timer above can run, or PS4_WDDM_PUMP_MS would mean a whole frame.
 */
static VOID
Ps4WddmRaiseClock(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ BOOLEAN Raise)
{
    if (Wddm->ClockRaised == Raise)
        return;

    Wddm->ClockRaised = Raise;
    (VOID)ExSetTimerResolution(Raise ? PS4_WDDM_PUMP_MS * 10000UL : 0UL, Raise);
}

static VOID
NTAPI
Ps4WddmWatchdogDpcRoutine(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PPS4_WDDM_DMA_STATE Wddm = (PPS4_WDDM_DMA_STATE)DeferredContext;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (Wddm == NULL)
        return;

    KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
    Wddm->TimerArmed = FALSE;
    Wddm->TimerDeadline100ns = 0;
    if (!Wddm->Enabled || Wddm->Resetting || Wddm->Device == NULL)
    {
        KeReleaseSpinLock(&Wddm->Lock, OldIrql);
        return;
    }
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);

    InterlockedIncrement64(&Wddm->WatchdogTicks);
    Ps4WddmDmaProcessDpc(Wddm, Wddm->Device);
}

/* The mapping that Render left in the private data of a physical submission. A virtual
 * submission has private data of the UMD instead, which is never used. */
static const UCHAR *
Ps4WddmGetDmaView(
    _In_ const DXGKARG_SUBMITCOMMAND *SubmitCommand)
{
    const PS4_WDDM_DMA_VIEW *View = SubmitCommand->pDmaBufferPrivateData;

    if (View == NULL || SubmitCommand->DmaBufferPrivateDataSize < sizeof(*View) ||
        SubmitCommand->DmaBufferVirtualAddress != 0 || SubmitCommand->Flags.NullRendering ||
        View->Magic != PS4_WDDM_DMA_VIEW_MAGIC ||
        View->Phys.QuadPart != SubmitCommand->DmaBufferPhysicalAddress.QuadPart ||
        View->Bytes < SubmitCommand->DmaBufferSubmissionEndOffset)
    {
        return NULL;
    }
    return View->Va;
}

/* The base through which the bytes from StartOffset to EndOffset can be read. Without a
 * known mapping, only the pages of that range get one. */
static BOOLEAN
Ps4WddmMapDmaBuffer(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ PHYSICAL_ADDRESS DmaPhys,
    _In_opt_ const UCHAR *DmaVa,
    _In_ ULONG StartOffset,
    _In_ ULONG EndOffset,
    _Out_ const UCHAR **OutBaseVa,
    _Out_ PBOOLEAN OutMappedIoSpace)
{
    SIZE_T SlabOffset;
    PVOID MapVa;

    *OutBaseVa = NULL;
    *OutMappedIoSpace = FALSE;

    if (DmaPhys.QuadPart == 0 || EndOffset <= StartOffset)
        return FALSE;

    if (DmaVa != NULL)
    {
        *OutBaseVa = DmaVa;
        return TRUE;
    }

    if (Wddm->SlabCpuVa != NULL &&
        NT_SUCCESS(SoftGpu2dResolveSlabRange(
            Wddm->SlabPhysBase,
            Wddm->SlabSize,
            (ULONGLONG)DmaPhys.QuadPart,
            (ULONGLONG)EndOffset,
            &SlabOffset)))
    {
        *OutBaseVa = (const UCHAR *)Wddm->SlabCpuVa + SlabOffset;
        return TRUE;
    }

    DmaPhys.QuadPart += StartOffset;
    MapVa = MmMapIoSpace(DmaPhys, EndOffset - StartOffset, MmCached);
    if (MapVa == NULL)
        return FALSE;

    *OutBaseVa = (const UCHAR *)((ULONG_PTR)MapVa - StartOffset);
    *OutMappedIoSpace = TRUE;
    return TRUE;
}

static VOID
Ps4WddmUnmapDmaBuffer(
    _In_opt_ const UCHAR *BaseVa,
    _In_ ULONG StartOffset,
    _In_ ULONG EndOffset,
    _In_ BOOLEAN MappedIoSpace)
{
    if (MappedIoSpace && BaseVa != NULL)
        MmUnmapIoSpace((PVOID)(BaseVa + StartOffset), EndOffset - StartOffset);
}

BOOLEAN
Ps4WddmDmaTranslateSlabAddr(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ ULONGLONG PhysAddr,
    _In_ ULONGLONG ByteLength,
    _Out_ PULONGLONG OutMcAddr,
    _Out_opt_ PSIZE_T OutSlabOffset)
{
    SIZE_T Offset;

    if (OutMcAddr != NULL)
        *OutMcAddr = 0;
    if (OutSlabOffset != NULL)
        *OutSlabOffset = 0;

    if (Wddm == NULL || !Wddm->Enabled || Wddm->SlabGart.GpuMcAddr == 0 ||
        OutMcAddr == NULL)
    {
        return FALSE;
    }

    if (!NT_SUCCESS(SoftGpu2dResolveSlabRange(
            Wddm->SlabPhysBase,
            Wddm->SlabSize,
            PhysAddr,
            ByteLength,
            &Offset)))
    {
        return FALSE;
    }

    *OutMcAddr = Wddm->SlabGart.GpuMcAddr + Offset;
    if (OutSlabOffset != NULL)
        *OutSlabOffset = Offset;
    return TRUE;
}

static BOOLEAN
Ps4WddmTranslateResourceAddr(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ ULONGLONG Physical,
    _In_ ULONGLONG Length,
    _Out_ PULONGLONG Mc)
{
    if (Ps4WddmDmaTranslateSlabAddr(Wddm, Physical, Length, Mc, NULL))
        return TRUE;

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    if (Wddm->Device != NULL && Wddm->Device->LocalMemory != NULL && Wddm->Gmc != NULL)
        return Ps4VramTranslateReservation(&Wddm->Gmc->WddmVramReserve, Physical, Length, Mc);
#endif
    return FALSE;
}

static BOOLEAN
Ps4WddmRectFitsSdma2d(
    _In_ const RECT *Rect,
    _In_ ULONG PitchBytes)
{
    ULONG Width;
    ULONG Height;
    ULONG PitchPixels;

    if (Rect->left < 0 || Rect->top < 0 ||
        Rect->left >= Rect->right || Rect->top >= Rect->bottom)
    {
        return FALSE;
    }

    if (PitchBytes == 0 || (PitchBytes & 3UL) != 0)
        return FALSE;

    PitchPixels = PitchBytes / SOFTGPU_DISPLAY_BYTES_PER_PIXEL;
    Width = (ULONG)(Rect->right - Rect->left);
    Height = (ULONG)(Rect->bottom - Rect->top);

    if (PitchPixels == 0 || PitchPixels > PS4_WDDM_SDMA_MAX_PITCH_PIXELS ||
        (ULONG)Rect->left > PS4_WDDM_SDMA_MAX_COORD ||
        (ULONG)Rect->top > PS4_WDDM_SDMA_MAX_COORD ||
        Width == 0 || Width > PS4_WDDM_SDMA_MAX_DIM ||
        Height == 0 || Height > PS4_WDDM_SDMA_MAX_DIM)
    {
        return FALSE;
    }

    return TRUE;
}

/*
 * Pass 1: validate whether the entire [StartOffset, EndOffset) SOFTGPU_CMD
 * stream can execute purely on sDMA0 hardware. Any PAGE / SIGNAL_FENCE /
 * WAIT_FENCE / malformed / out-of-range record returns FALSE so the caller
 * preserves exact WDDM 2.0 software/fault semantics in strict FIFO order.
 */
static BOOLEAN
Ps4WddmCanRunOnHardware(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const UCHAR *DmaBase,
    _In_ ULONG StartOffset,
    _In_ ULONG EndOffset,
    _Out_ PULONG OutTotalFillRows)
{
    ULONG Offset = StartOffset;
    ULONG TotalFillRows = 0;
    ULONG EstimatedDwords = PS4_WDDM_BATCH_OVERHEAD_DWORDS;

    *OutTotalFillRows = 0;

    if (EndOffset < StartOffset ||
        (EndOffset - StartOffset) < sizeof(SOFTGPU_CMD))
    {
        return FALSE;
    }

    while (Offset <= EndOffset - sizeof(SOFTGPU_CMD))
    {
        const SOFTGPU_CMD *Cmd = (const SOFTGPU_CMD *)(DmaBase + Offset);
        SIZE_T SrcSlabOff, DstSlabOff;
        SIZE_T SrcRectOff, SrcRowBytes, SrcSpan;
        SIZE_T DstRectOff, DstRowBytes, DstSpan;

        if (Cmd->Magic != SOFTGPU_CMD_MAGIC ||
            Cmd->Size < sizeof(SOFTGPU_CMD) ||
            Cmd->Size > EndOffset - Offset)
        {
            return FALSE;
        }

        switch (Cmd->Op)
        {
            case SOFTGPU_CMD_OP_NOP:
                break;

            case SOFTGPU_CMD_OP_BLT:
            {
                ULONG SrcW, SrcH, DstW, DstH;
                ULONGLONG SrcStart, SrcEnd, DstStart, DstEnd;
                BOOLEAN Overlaps;

                if (!Ps4WddmRectFitsSdma2d(&Cmd->SrcRect, Cmd->SrcPitch) ||
                    !Ps4WddmRectFitsSdma2d(&Cmd->DstRect, Cmd->DstPitch))
                {
                    return FALSE;
                }

                SrcW = (ULONG)(Cmd->SrcRect.right - Cmd->SrcRect.left);
                SrcH = (ULONG)(Cmd->SrcRect.bottom - Cmd->SrcRect.top);
                DstW = (ULONG)(Cmd->DstRect.right - Cmd->DstRect.left);
                DstH = (ULONG)(Cmd->DstRect.bottom - Cmd->DstRect.top);
                if (SrcW != DstW || SrcH != DstH)
                    return FALSE;

                if ((Cmd->SrcAddress & 3ULL) != 0 ||
                    (Cmd->DstAddress & 3ULL) != 0)
                {
                    return FALSE;
                }

                if (!NT_SUCCESS(SoftGpu2dResolveSlabRange(
                        Wddm->SlabPhysBase, Wddm->SlabSize,
                        Cmd->SrcAddress, SOFTGPU_DISPLAY_BYTES_PER_PIXEL,
                        &SrcSlabOff)) ||
                    !NT_SUCCESS(SoftGpu2dResolveSlabRange(
                        Wddm->SlabPhysBase, Wddm->SlabSize,
                        Cmd->DstAddress, SOFTGPU_DISPLAY_BYTES_PER_PIXEL,
                        &DstSlabOff)))
                {
                    return FALSE;
                }

                if (!NT_SUCCESS(SoftGpu2dRectRange(
                        Wddm->SlabSize - SrcSlabOff, Cmd->SrcPitch,
                        &Cmd->SrcRect, &SrcRectOff, &SrcRowBytes, &SrcSpan)) ||
                    !NT_SUCCESS(SoftGpu2dRectRange(
                        Wddm->SlabSize - DstSlabOff, Cmd->DstPitch,
                        &Cmd->DstRect, &DstRectOff, &DstRowBytes, &DstSpan)))
                {
                    return FALSE;
                }

                SrcStart = (ULONGLONG)SrcSlabOff + SrcRectOff;
                SrcEnd = SrcStart + SrcSpan;
                DstStart = (ULONGLONG)DstSlabOff + DstRectOff;
                DstEnd = DstStart + DstSpan;
                Overlaps = (SrcStart < DstEnd && DstStart < SrcEnd);
                if (Overlaps)
                {
                    ULONG BouncePitch = ((SrcW * SOFTGPU_DISPLAY_BYTES_PER_PIXEL) + 255UL) & ~255UL;
                    ULONGLONG TotalBounceBytes = (ULONGLONG)BouncePitch * (ULONGLONG)SrcH;
                    ULONG MaxStripRows;
                    ULONG StripCount;
                    ULONGLONG OverlapDwords;

                    if (!Wddm->BounceAllocated ||
                        BouncePitch == 0 ||
                        Wddm->BounceVram.Size < (SIZE_T)BouncePitch)
                    {
                        return FALSE;
                    }

                    /* Multi-strip overlap requires identical Src/Dst row stride */
                    if (TotalBounceBytes > (ULONGLONG)Wddm->BounceVram.Size &&
                        Cmd->SrcPitch != Cmd->DstPitch)
                    {
                        return FALSE;
                    }

                    MaxStripRows = (ULONG)(Wddm->BounceVram.Size / BouncePitch);
                    if (MaxStripRows == 0)
                        return FALSE;

                    StripCount = (SrcH + MaxStripRows - 1UL) / MaxStripRows;
                    OverlapDwords = 2ULL * (ULONGLONG)PS4_WDDM_SDMA_COPY_SUBWIN_DWORDS *
                                    (ULONGLONG)StripCount;
                    if (OverlapDwords > (ULONGLONG)(PS4_WDDM_MAX_BATCH_DWORDS - EstimatedDwords))
                        return FALSE;
                    EstimatedDwords += (ULONG)OverlapDwords;
                }
                else
                {
                    if (PS4_WDDM_SDMA_COPY_SUBWIN_DWORDS >
                        PS4_WDDM_MAX_BATCH_DWORDS - EstimatedDwords)
                    {
                        return FALSE;
                    }
                    EstimatedDwords += PS4_WDDM_SDMA_COPY_SUBWIN_DWORDS;
                }
                break;
            }

            case SOFTGPU_CMD_OP_FILL:
            {
                ULONG Width, Height;
                ULONGLONG FillDwords;

                if (!Ps4WddmRectFitsSdma2d(&Cmd->DstRect, Cmd->DstPitch) ||
                    (Cmd->DstAddress & 3ULL) != 0)
                {
                    return FALSE;
                }

                if (!NT_SUCCESS(SoftGpu2dResolveSlabRange(
                        Wddm->SlabPhysBase, Wddm->SlabSize,
                        Cmd->DstAddress, SOFTGPU_DISPLAY_BYTES_PER_PIXEL,
                        &DstSlabOff)))
                {
                    return FALSE;
                }

                if (!NT_SUCCESS(SoftGpu2dRectRange(
                        Wddm->SlabSize - DstSlabOff, Cmd->DstPitch,
                        &Cmd->DstRect, &DstRectOff, &DstRowBytes, &DstSpan)))
                {
                    return FALSE;
                }

                Width = (ULONG)(Cmd->DstRect.right - Cmd->DstRect.left);
                Height = (ULONG)(Cmd->DstRect.bottom - Cmd->DstRect.top);
                if (Cmd->DstRect.left == 0 &&
                    Width * SOFTGPU_DISPLAY_BYTES_PER_PIXEL == Cmd->DstPitch)
                {
                    ULONGLONG FillBytes = (ULONGLONG)Cmd->DstPitch * (ULONGLONG)Height;
                    ULONGLONG FillChunks = (FillBytes + PS4_WDDM_SDMA_FILL_CHUNK_BYTES - 1ULL) /
                                           PS4_WDDM_SDMA_FILL_CHUNK_BYTES;

                    if (FillChunks > (ULONGLONG)(PS4_WDDM_MAX_BATCH_DWORDS /
                                                 PS4_WDDM_SDMA_CONST_FILL_DWORDS))
                    {
                        return FALSE;
                    }
                    FillDwords = (ULONGLONG)PS4_WDDM_SDMA_CONST_FILL_DWORDS * FillChunks;
                }
                else
                {
                    if (Height > PS4_WDDM_MAX_BATCH_FILL_ROWS ||
                        TotalFillRows > PS4_WDDM_MAX_BATCH_FILL_ROWS - Height)
                    {
                        return FALSE;
                    }
                    TotalFillRows += Height;
                    FillDwords = (ULONGLONG)PS4_WDDM_SDMA_CONST_FILL_DWORDS * (ULONGLONG)Height;
                }

                if (FillDwords > (ULONGLONG)(PS4_WDDM_MAX_BATCH_DWORDS - EstimatedDwords))
                    return FALSE;
                EstimatedDwords += (ULONG)FillDwords;
                break;
            }

            case SOFTGPU_CMD_OP_FILL_LINEAR:
            {
                ULONGLONG DstMc;
                ULONGLONG FillChunks;
                ULONGLONG FillDwords;

                if (Cmd->ByteCount == 0 ||
                    (Cmd->SlabAddress & 3ULL) != 0 ||
                    (Cmd->ByteCount & 3ULL) != 0)
                {
                    return FALSE;
                }

                if (!Ps4WddmTranslateResourceAddr(Wddm, Cmd->SlabAddress, Cmd->ByteCount, &DstMc))
                {
                    return FALSE;
                }

                if (Cmd->ByteCount > MAXULONGLONG - (PS4_WDDM_SDMA_FILL_CHUNK_BYTES - 1ULL))
                    return FALSE;
                FillChunks = (Cmd->ByteCount + PS4_WDDM_SDMA_FILL_CHUNK_BYTES - 1ULL) /
                             PS4_WDDM_SDMA_FILL_CHUNK_BYTES;
                if (FillChunks > (ULONGLONG)(PS4_WDDM_MAX_BATCH_DWORDS /
                                             PS4_WDDM_SDMA_CONST_FILL_DWORDS))
                {
                    return FALSE;
                }
                FillDwords = (ULONGLONG)PS4_WDDM_SDMA_CONST_FILL_DWORDS * FillChunks;
                if (FillDwords > (ULONGLONG)(PS4_WDDM_MAX_BATCH_DWORDS - EstimatedDwords))
                    return FALSE;
                EstimatedDwords += (ULONG)FillDwords;
                break;
            }

            default:
                /* PAGE, SIGNAL_FENCE, WAIT_FENCE, unknown opcodes -> SoftGpu DPC */
                return FALSE;
        }

        Offset += Cmd->Size;
    }

    if (Offset != EndOffset)
        return FALSE;

    *OutTotalFillRows = TotalFillRows;
    return TRUE;
}

/*
 * Emit an overlapping same-surface 2D BLT via BounceVram inside an active
 * sDMA0 batch. Fits full-screen 1080p/1440p/4K surfaces in a single pair of
 * LINEAR_SUB_WINDOW packets (Src -> BounceVram -> Dst); for huge >16 MiB
 * overlapping copies, splits into safe-direction horizontal strips.
 */
static NTSTATUS
Ps4WddmEmitOverlapBltBpp(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG BytesPerPixel,
    _In_ BOOLEAN CopyBottomUp)
{
    ULONGLONG RowBytes = (ULONGLONG)WidthPixels * (ULONGLONG)BytesPerPixel;
    ULONG BouncePitch;
    ULONGLONG TotalBounceBytes;
    ULONGLONG BounceMc = Wddm->BounceVram.GpuMcAddr;
    ULONG MaxStripRows;
    ULONG DoneRows = 0;
    NTSTATUS Status;

    if (BytesPerPixel == 0 || RowBytes == 0 || RowBytes > 0x3FFFFFFFULL)
        return STATUS_INVALID_PARAMETER;

    BouncePitch = (ULONG)((RowBytes + 255ULL) & ~255ULL);
    TotalBounceBytes = (ULONGLONG)BouncePitch * (ULONGLONG)HeightPixels;

    if (!Wddm->BounceAllocated || BouncePitch == 0 ||
        Wddm->BounceVram.Size < (SIZE_T)BouncePitch)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (TotalBounceBytes > (ULONGLONG)Wddm->BounceVram.Size &&
        SrcPitchBytes != DstPitchBytes)
    {
        return STATUS_NOT_SUPPORTED;
    }

    MaxStripRows = (ULONG)(Wddm->BounceVram.Size / BouncePitch);
    if (MaxStripRows == 0)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (DoneRows < HeightPixels)
    {
        ULONG ChunkRows = HeightPixels - DoneRows;
        ULONG RowOffset;

        if (ChunkRows > MaxStripRows)
            ChunkRows = MaxStripRows;

        RowOffset = CopyBottomUp
            ? (HeightPixels - DoneRows - ChunkRows)
            : DoneRows;

        /* Step 1: Source -> BounceVram (0, 0) */
        Status = Ps4SdmaBatchCopy2D(
            Batch,
            BounceMc, BouncePitch, 0, 0,
            SrcMcAddr, SrcPitchBytes, SrcX, SrcY + RowOffset,
            WidthPixels, ChunkRows, BytesPerPixel,
            TRUE);
        if (!NT_SUCCESS(Status))
            return Status;

        /* Step 2: BounceVram (0, 0) -> Destination */
        Status = Ps4SdmaBatchCopy2D(
            Batch,
            DstMcAddr, DstPitchBytes, DstX, DstY + RowOffset,
            BounceMc, BouncePitch, 0, 0,
            WidthPixels, ChunkRows, BytesPerPixel,
            TRUE);
        if (!NT_SUCCESS(Status))
            return Status;

        DoneRows += ChunkRows;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4WddmEmitOverlapLinear(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG ByteCount,
    _In_ BOOLEAN CopyBackward)
{
    ULONGLONG BounceMc = Wddm->BounceVram.GpuMcAddr;
    ULONGLONG BounceCap = (ULONGLONG)Wddm->BounceVram.Size;
    ULONGLONG Done = 0ULL;
    NTSTATUS Status;

    if (!Wddm->BounceAllocated || BounceCap == 0ULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    while (Done < ByteCount)
    {
        ULONGLONG Chunk = ByteCount - Done;
        ULONGLONG Offset;

        if (Chunk > BounceCap)
            Chunk = BounceCap;

        Offset = CopyBackward ? (ByteCount - Done - Chunk) : Done;

        Status = Ps4SdmaBatchCopyLinear(Batch, BounceMc, SrcMcAddr + Offset, Chunk, TRUE);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = Ps4SdmaBatchCopyLinear(Batch, DstMcAddr + Offset, BounceMc, Chunk, TRUE);
        if (!NT_SUCCESS(Status))
            return Status;

        Done += Chunk;
    }

    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4WddmTranslateOptAddr(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ ULONGLONG PhysAddr,
    _In_ ULONGLONG MinBytes,
    _Out_ PULONGLONG OutMcAddr)
{
    if (PhysAddr == 0ULL)
    {
        *OutMcAddr = 0ULL;
        return TRUE;
    }

    if (MinBytes == 0ULL)
        MinBytes = 4ULL;

    /* Every address of a GFX record except those of buffer objects comes through here. */
    if (Wddm->ScanoutTrack != NULL)
        Ps4ScanoutTrackUse(Wddm->ScanoutTrack, PhysAddr, MinBytes);

    return Ps4WddmTranslateResourceAddr(Wddm, PhysAddr, MinBytes, OutMcAddr);
}

static ULONGLONG
Ps4WddmSurfaceSpanBytes(
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _In_ ULONG Format,
    _In_ ULONG ExplicitBpp)
{
    ULONG Bpp = (ExplicitBpp != 0UL) ? ExplicitBpp : Ps4Gfx3dFormatBytesPerPixel(Format);
    ULONGLONG LastRowBytes;

    if (PitchBytes == 0UL || Height == 0UL)
        return 4ULL;

    if (Bpp == 0UL)
        Bpp = 4UL;

    LastRowBytes = (Width != 0UL)
        ? ((ULONGLONG)Width * (ULONGLONG)Bpp)
        : (ULONGLONG)PitchBytes;
    if (LastRowBytes > (ULONGLONG)PitchBytes)
        LastRowBytes = (ULONGLONG)PitchBytes;
    if (LastRowBytes < 4ULL)
        LastRowBytes = 4ULL;

    return (ULONGLONG)PitchBytes * (ULONGLONG)(Height - 1UL) + LastRowBytes;
}

static ULONGLONG
Ps4WddmSrvSpanBytes(
    _In_ const PS4_3D_SRV_BINDING *Srv)
{
    ULONG WidthElems = Srv->Width;
    ULONG HeightRows = Srv->Height;
    ULONG Slices = (Srv->DepthOrArray != 0UL) ? Srv->DepthOrArray : 1UL;
    ULONG Bpp = Ps4Gfx3dFormatBytesPerPixel(Srv->Format);
    ULONGLONG SliceSpan;
    ULONGLONG TotalSpan;
    ULONG PitchBytes;

    if ((Srv->Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL)
        return (Srv->ByteSize != 0UL) ? (ULONGLONG)Srv->ByteSize : 4ULL;

    if (Ps4Gfx3dFormatIsBlockCompressed(Srv->Format))
    {
        WidthElems = (WidthElems + 3UL) / 4UL;
        HeightRows = (HeightRows + 3UL) / 4UL;
    }
    else if ((Srv->Flags & PS4_3D_SRV_FLAG_DEPTH_1D_TILED) != 0UL)
    {
        HeightRows = (HeightRows + 7UL) & ~7UL;
    }

    if (WidthElems == 0UL)
        WidthElems = 1UL;
    if (HeightRows == 0UL)
        HeightRows = 1UL;

    /* The image descriptor never uses a pitch below the width. */
    PitchBytes = max(Srv->PitchBytes, WidthElems * Bpp);
    SliceSpan = (ULONGLONG)PitchBytes * (ULONGLONG)Ps4WddmSliceRows(Srv, HeightRows);
    if (Slices > 1UL)
    {
        TotalSpan = SliceSpan * (ULONGLONG)(Slices - 1UL) +
            Ps4WddmSurfaceSpanBytes(WidthElems, HeightRows, PitchBytes, Srv->Format, Bpp);
    }
    else
    {
        TotalSpan = Ps4WddmSurfaceSpanBytes(WidthElems, HeightRows, PitchBytes, Srv->Format, Bpp);
    }

    if ((ULONGLONG)Srv->ByteSize > TotalSpan)
        TotalSpan = (ULONGLONG)Srv->ByteSize;

    return TotalSpan;
}

static ULONGLONG
Ps4WddmDsvSpanBytes(
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _In_ ULONG Format,
    _In_ ULONG StencilOffset)
{
    ULONGLONG HeightAligned;
    ULONGLONG ZBytes;

    if (PitchBytes == 0UL || Height == 0UL)
        return 4ULL;

    HeightAligned = ((ULONGLONG)Height + 7ULL) & ~7ULL;
    ZBytes = (ULONGLONG)PitchBytes * HeightAligned;
    if (Ps4WddmDsvHasStencil(Format))
    {
        ULONGLONG Start = Ps4WddmDsvStencilStart(ZBytes, StencilOffset);
        ULONGLONG StencilPitch = ((ULONGLONG)PitchBytes + 3ULL) / 4ULL;
        if (Start == 0ULL)
            return ~0ULL; /* Never inside an allocation. */
        return Start + StencilPitch * HeightAligned;
    }

    return ZBytes;
}

static BOOLEAN
Ps4WddmRangesOverlap(
    ULONGLONG A,
    ULONGLONG ABytes,
    ULONGLONG B,
    ULONGLONG BBytes)
{
    return A != 0ULL && B != 0ULL && ABytes != 0ULL && BBytes != 0ULL &&
           A < B + BBytes && B < A + ABytes;
}

/* The placed planes of one of several targets with samples. Msaa is what the raster state needs
 * for all of them; the first target also leaves its metadata there. */
static BOOLEAN
Ps4WddmTranslateMsaaTarget(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_3D_RTV_BINDING *Rtv,
    _In_ BOOLEAN First,
    _Out_ PULONGLONG Mc,
    _Inout_ PS4_GFX7_MSAA_DRAW_PROBE *Msaa)
{
    PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
    PS4_GFX7_MSAA_DEPTH_LAYOUT Depth;
    PS4_GFX7_MSAA_DRAW_PROBE Target;
    ULONGLONG Raw;

    if (!Ps4Gfx3dMsaaFormatQualified(Wddm->Gfx3d, Rtv->Format) ||
        !Ps4Gfx7MsaaTargetLayout(Cmd, Rtv->Format, Rtv->Width, Rtv->Height, Rtv->PitchBytes, &Layout) ||
        (Cmd->DsvAddress != 0ULL &&
         (!Ps4Gfx7DsvMsaaLayout(Cmd, &Depth) ||
          Ps4WddmRangesOverlap(Rtv->Address, Layout.AllocationBytes, Cmd->DsvAddress, Depth.AllocationBytes))) ||
        !Ps4WddmTranslateOptAddr(Wddm, Rtv->Address, Layout.AllocationBytes, &Raw) ||
        !Ps4Gfx3dPlaceMsaaColor(Cmd, &Layout, Raw, Mc, &Target))
        return FALSE;
    if (First)
        *Msaa = Target;
    else if (Msaa->Samples == 0UL)
    {
        Msaa->Samples = Target.Samples;
        Msaa->Mask = Target.Mask;
        Msaa->PerSample = Target.PerSample;
        Msaa->Center = Target.Center;
    }
    return TRUE;
}

static BOOLEAN
Ps4WddmTranslateMrt(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Out_ PPS4_WDDM_3D_ADDRS OutAddrs,
    _Out_ PPS4_WDDM_3D_MRT OutMrt,
    _Inout_ PS4_GFX7_MSAA_DRAW_PROBE *Msaa)
{
    const BOOLEAN HasMsaa = PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) != 0;
    ULONG BoundMask = 0UL;
    ULONG ExpectedFp16 = 0UL;
    ULONG Slot;
    const PS4_3D_MRT_DRAW *Mrt = Ps4WddmMrt(Cmd);

    if ((Mrt->Flags & ~(PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) || PS4_WDDM_3D_CMD_HAS_TESS(Cmd) ?
                            0UL : PS4_3D_MRT_VOLUME_MIPS)) != 0UL ||
        Mrt->Reserved != 0UL ||
        (Cmd->DrawFlags & PS4_3D_DRAW_DUAL_SOURCE_BLEND) != 0UL || Cmd->Ps.Mrt0Export != 0UL ||
        (Cmd->Ps.CodeAddress == 0ULL && Mrt->ExportMask != 0UL) ||
        (HasMsaa && (!Wddm->Gfx3d->MsaaResolveProbePassed || !Wddm->Gfx3d->MsaaTargetsEnabled)))
    {
        return FALSE;
    }

    RtlZeroMemory(OutMrt, sizeof(*OutMrt));
    for (Slot = 0UL; Slot < PS4_3D_MAX_RTVS; ++Slot)
    {
        ULONG Bit = 1UL << Slot;
        PS4GPU_MRT_TARGET *Out = Slot != 0UL ? &OutMrt->Rtvs[Slot - 1UL] : NULL;
        const PS4_3D_RTV_BINDING *Rtv = Slot != 0UL ? &Mrt->Rtvs[Slot - 1UL] : NULL;
        ULONGLONG Address = Rtv != NULL ? Rtv->Address : Cmd->RtvAddress;
        ULONG Format = Rtv != NULL ? Rtv->Format : Cmd->RtvFormat;
        ULONG Width = Rtv != NULL ? Rtv->Width : Cmd->RtvWidth;
        ULONG Height = Rtv != NULL ? Rtv->Height : Cmd->RtvHeight;
        ULONG Pitch = Rtv != NULL ? Rtv->PitchBytes : Cmd->RtvPitchBytes;
        ULONG Mask = Rtv != NULL ? Rtv->ColorWriteMask : Cmd->ColorWriteMask;
        ULONG BlendEnable = Rtv != NULL ? Rtv->BlendEnable : ((Cmd->DrawFlags & PS4_3D_DRAW_BLEND_ENABLE) != 0);
        const PS4_3D_BLEND_DESC *Blend = Rtv != NULL ? &Rtv->Blend : &Cmd->Blend;
        PULONGLONG Mc = Out != NULL ? &Out->Address : &OutAddrs->Rtv;
        ULONGLONG Span;

        if (Format == PS4_3D_FMT_UNKNOWN && Address == 0ULL)
            continue;
        if (HasMsaa)
        {
            PS4_3D_RTV_BINDING Target = {0};

            Target.Address = Address;
            Target.Format = Format;
            Target.Width = Width;
            Target.Height = Height;
            Target.PitchBytes = Pitch;
            if (Address == 0ULL || Mask > 0xFUL || BlendEnable > 1UL ||
                !Ps4WddmTranslateMsaaTarget(Wddm, Cmd, &Target, Slot == 0UL, Mc, Msaa))
                return FALSE;
        }
        else if (Address == 0ULL || (Address & 255ULL) != 0ULL ||
            Mask > 0xFUL || BlendEnable > 1UL ||
            !Ps4Gfx3dMrtColorSpan(Format, Width, Height, Pitch, &Span) ||
            !Ps4WddmLayeredSpan(Cmd, Ps4WddmLayerBytes(Pitch, Height, FALSE), &Span) ||
            !Ps4WddmTranslateOptAddr(Wddm, Address, Span, Mc) || (*Mc & 255ULL) != 0ULL)
        {
            return FALSE;
        }

        BoundMask |= Bit;
        if ((Mrt->ExportMask & Bit) != 0UL && BlendEnable)
        {
            if (Mask != 0UL && Ps4WddmUsesSrc1(Blend))
                return FALSE;
            if (Ps4WddmNeedsPackedBlendExport(Format))
                ExpectedFp16 |= Bit;
        }
        if (Out != NULL)
        {
            Out->Format = Format;
            Out->Width = Width;
            Out->Height = Height;
            Out->PitchBytes = Pitch;
            Out->ColorWriteMask = Mask;
            Out->BlendEnable = BlendEnable;
        }
    }

    if ((BoundMask & ~1UL) == 0UL || (Mrt->ExportMask & ~BoundMask) != 0UL ||
        Mrt->Fp16Mask != ExpectedFp16)
    {
        return FALSE;
    }

    OutMrt->ExportMask = Mrt->ExportMask;
    OutAddrs->Mrt = OutMrt;
    return TRUE;
}

static BOOLEAN
Ps4WddmTranslateCsCounters(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Inout_ PPS4_WDDM_3D_ADDRS Addrs)
{
    const PS4_3D_CS_COUNTER_BINDINGS *Counters = &Cmd->CsCounters;

    if ((Counters->Flags & ~PS4_3D_CS_COUNTER_VOLUME_MIPS) != 0 ||
        (Counters->Mask >> PS4_3D_MAX_CS_UAVS) != 0)
    {
        return FALSE;
    }

    for (ULONG i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
    {
        ULONGLONG Phys = Counters->Addresses[i];
        if ((Counters->Mask & (1UL << i)) == 0)
        {
            if (Phys != 0ULL)
                return FALSE;
            continue;
        }
        if (Phys == 0ULL || (Phys & 3ULL) != 0ULL ||
            Addrs->CsUavs[i] == 0ULL ||
            (Cmd->CsUavs[i].Flags & (PS4_3D_SRV_FLAG_BUFFER | PS4_3D_SRV_FLAG_TYPED_BUFFER)) != PS4_3D_SRV_FLAG_BUFFER ||
            !Ps4WddmTranslateOptAddr(Wddm, Phys, PS4_3D_CS_COUNTER_BYTES, &Addrs->CsCounters[i]))
        {
            return FALSE;
        }
    }
    return TRUE;
}

static BOOLEAN
Ps4WddmTranslatePredicate(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Out_ PULONGLONG Address)
{
    ULONGLONG Condition;

    *Address = 0ULL;
    if (!PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd))
        return TRUE;
    Condition = PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd) ? Cmd->ResourcePredicateAddress : Cmd->PredicateAddress;
    return Condition != 0ULL &&
           Ps4WddmTranslateOptAddr(Wddm, Condition, sizeof(ULONG), Address) &&
           (*Address & (sizeof(ULONG) - 1U)) == 0;
}

static BOOLEAN
Ps4WddmTranslateSeparateSrvs(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_3D_SRV_BINDING *Bindings,
    _In_ ULONG Count,
    _Out_writes_(Count) PULONGLONG Addresses)
{
    ULONG i;

    for (i = 0; i < Count; ++i)
    {
        ULONGLONG Span;

        Addresses[i] = 0ULL;
        if (Bindings[i].Address != 0ULL &&
            (!Ps4WddmSeparateSrvSpan(&Bindings[i], &Span) ||
             !Ps4WddmTranslateOptAddr(Wddm, Bindings[i].Address, Span, &Addresses[i]) ||
             (Addresses[i] & 255ULL) != 0ULL))
            return FALSE;
    }
    return TRUE;
}

static BOOLEAN
Ps4WddmTranslateSo(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Out_ PPS4_WDDM_3D_ADDRS Addrs)
{
    ULONGLONG Buffers[4] = {0}, Cursors[4] = {0};
    ULONG BufferSizes[4] = {0};
    ULONG i, j, Version, Count;
    const PS4_3D_SO_TARGET *Targets = NULL;
    PS4_3D_SO_TARGET Legacy = {0};

    if (!Ps4WddmValidSoDraw(Cmd))
        return FALSE;
    Version = PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd);
    if (Version == PS4_WDDM_3D_CMD_VERSION_SO)
    {
        Legacy.BufferAddress = Cmd->So.BufferAddress;
        Legacy.CursorAddress = Cmd->So.CursorAddress;
        Legacy.BufferBytes = Cmd->So.BufferBytes;
        Legacy.Enabled = 1UL;
        Targets = &Legacy;
        Count = 1UL;
    }
    else if (Version == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS)
    {
        Targets = Cmd->SoSlots;
        Count = 4UL;
    }
    else
    {
        Targets = Cmd->GsSo.Targets;
        Count = 4UL;
    }
    for (i = 0; i < Count; ++i)
    {
        const PS4_3D_SO_TARGET *Target = &Targets[i];
        if (!Target->Enabled)
            continue;
        if (!Target->BufferAddress || !Target->CursorAddress ||
            ((Target->BufferAddress | Target->CursorAddress) & 3ULL) ||
            !Ps4WddmTranslateOptAddr(Wddm, Target->BufferAddress, Target->BufferBytes, &Buffers[i]) ||
            !Ps4WddmTranslateOptAddr(Wddm, Target->CursorAddress, sizeof(ULONG), &Cursors[i]) ||
            Cursors[i] >= (1ULL << 40) || Buffers[i] >= (1ULL << 40) ||
            Target->BufferBytes > (1ULL << 40) - Buffers[i] ||
            (Cursors[i] < Buffers[i] + Target->BufferBytes &&
             Buffers[i] < Cursors[i] + sizeof(ULONG)))
            return FALSE;
        BufferSizes[i] = Target->BufferBytes;
        for (j = 0; j < i; ++j)
        {
            if (!Targets[j].Enabled)
                continue;
            if ((Cursors[i] < Buffers[j] + BufferSizes[j] &&
                 Buffers[j] < Cursors[i] + sizeof(ULONG)) ||
                (Buffers[i] < Cursors[j] + sizeof(ULONG) &&
                 Cursors[j] < Buffers[i] + Target->BufferBytes) ||
                (Cursors[i] == Cursors[j]) ||
                (Buffers[i] < Buffers[j] + BufferSizes[j] &&
                 Buffers[j] < Buffers[i] + Target->BufferBytes))
                return FALSE;
        }
    }
    for (i = 0; i < 4UL; ++i)
    {
        Addrs->SoBuffers[i] = Buffers[i];
        Addrs->SoCursors[i] = Cursors[i];
    }
    return TRUE;
}

static BOOLEAN
Ps4WddmTranslateMsaaSrv(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _Out_ PULONGLONG OutMc)
{
    BOOLEAN Split = Ps4WddmIsMsaaD32S8Srv(Srv->Format);
    BOOLEAN Array = (Srv->Flags & PS4_3D_SRV_MSAA_ARRAY) != 0UL;
    ULONGLONG Mc;

    if (Array && !Ps4Gfx3dMsaaArrayEnabled(Wddm->Gfx3d, Srv->Format))
        return FALSE;

    if (Split || ((Srv->Flags & PS4_3D_SRV_MSAA_MASK) && Ps4WddmMsaaDepthSrvBpp(Srv->Format)))
    {
        PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;

        if (!Ps4Gfx3dMsaaSrvFormatQualified(Wddm->Gfx3d, Srv->Format) ||
            Srv->Address == 0ULL || !Ps4Gfx7DepthSrvLayout(Cmd, Srv, &Layout) ||
            !Ps4WddmTranslateOptAddr(Wddm, Srv->Address, Srv->ByteSize, &Mc))
            return FALSE;
        if (Array)
        {
            ULONGLONG First;

            *OutMc = Mc; /* The descriptor needs the first reservation. */
            return Ps4Gfx7PlaceMsaaSlices(Srv, Layout.Bytes, Mc, &First, NULL);
        }
        return (Split ? Ps4Gfx7PlaceD32S8Srv(Mc, &Layout, Srv->Format, OutMc) :
                        Ps4Gfx7PlaceMsaa(Mc, Layout.AllocationBytes, Layout.Z.Bytes, OutMc));
    }
    else
    {
        PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
        ULONGLONG First;

        if (!Wddm->Gfx3d->MsaaResolveProbePassed || !Srv->Address ||
            !Ps4Gfx3dMsaaFormatQualified(Wddm->Gfx3d, Srv->Format) ||
            !Ps4Gfx7Rgba8SrvLayout(Cmd, Srv, &Layout) ||
            !Ps4WddmTranslateOptAddr(Wddm, Srv->Address, Srv->ByteSize, &Mc) ||
            !Ps4Gfx7PlaceColorSrv(Srv, &Layout, Mc, &First, NULL))
            return FALSE;
        *OutMc = Array ? Mc : First;
        return TRUE;
    }
}

/*
 * Writes the tables of the SRV and UAV sections behind the base record straight into
 * the draw slot, so that their addresses never need stack or state storage.
 */
static NTSTATUS
Ps4WddmBuildExtSrvTables(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Inout_updates_bytes_(PS4_3D_TESS_TBL_END) PVOID SlotCpu)
{
    const PS4_3D_EXT_SECTION *Section;

    Ps4Gfx3dResetExtSrvTables(Cmd, SlotCpu);
    for (Section = Ps4WddmFirstExtSection(Cmd); Section != NULL;
         Section = Ps4WddmNextExtSection(Cmd, Section))
    {
        const PS4_3D_SRV_BINDING *Srvs = Ps4WddmExtSrvs(Section);
        ULONG i;

        if (Section->Stage == PS4_3D_EXT_STAGE_SCRATCH)
            continue; /* The record builder has written its descriptors. */
        for (i = 0; i < Section->Count; ++i)
        {
            const PS4_3D_SRV_BINDING *Srv = &Srvs[i];
            BOOLEAN Msaa = Ps4WddmIsMsaaSrv(Srv);
            ULONGLONG Span, Mc = 0ULL;

            if (Srv->Address == 0ULL)
                continue;
            if (Section->Stage == PS4_3D_EXT_STAGE_PS_UAV)
            {
                if (!Ps4WddmValidPsUav(Srv, Srv->Address, &Span) ||
                    !Ps4WddmTranslateOptAddr(Wddm, Srv->Address, Span, &Mc))
                    return STATUS_INVALID_ADDRESS;
                Msaa = FALSE;
            }
            else if (Msaa ? !Ps4WddmTranslateMsaaSrv(Wddm, Cmd, Srv, &Mc) :
                       (!Ps4Gfx3dExtSrvSpan(Cmd, Srv, &Span) ||
                        !Ps4WddmTranslateOptAddr(Wddm, Srv->Address, Span, &Mc)))
                return STATUS_INVALID_ADDRESS;
            if (!Ps4Gfx3dWriteExtSrv(Wddm->Gfx3d, Cmd, Section->Stage, Section->FirstSlot + i,
                                     Srv, Mc, Msaa, SlotCpu))
                return STATUS_INVALID_PARAMETER;
        }
    }
    return STATUS_SUCCESS;
}

/* The ring that the shaders of the record spill registers to, if they do. */
static BOOLEAN
Ps4WddmTranslateScratch(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Inout_ PPS4_WDDM_3D_ADDRS OutAddrs)
{
    const PS4_3D_SRV_BINDING *Ring = Ps4WddmScratchRing(Cmd);

    return Ring == NULL ||
           (Wddm->Gfx3d->ShaderScratchEnabled && Ring->Address != 0ULL &&
            Ps4WddmTranslateOptAddr(Wddm, Ring->Address, Ring->ByteSize, &OutAddrs->Scratch) &&
            (OutAddrs->Scratch & 0xFFULL) == 0ULL);
}

/* HS, DS and ring of a tessellation draw. The LS takes the path of every vertex shader. */
static BOOLEAN
Ps4WddmTranslateTess(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Inout_ PPS4_WDDM_3D_ADDRS OutAddrs)
{
    const PS4_3D_TESS_DRAW *Tess = Ps4WddmTess(Cmd);

    return Ps4WddmTessQualified(Cmd, Wddm->Gfx3d->TessProbePassed, Wddm->Gfx3d->TessGsProbePassed) &&
           Ps4WddmValidTessDraw(Cmd) &&
           Ps4WddmTranslateOptAddr(Wddm, Tess->Hs.CodeAddress, Tess->Hs.CodeSizeBytes,
                                   &OutAddrs->TessHsCode) &&
           Ps4WddmTranslateOptAddr(Wddm, Tess->Ds.CodeAddress, Tess->Ds.CodeSizeBytes,
                                   &OutAddrs->TessDsCode) &&
           Ps4WddmTranslateOptAddr(Wddm, Tess->RingAddress, Tess->RingBytes, &OutAddrs->TessRing) &&
           ((OutAddrs->TessHsCode | OutAddrs->TessDsCode | OutAddrs->TessRing) & 0xFFULL) == 0ULL;
}

/* The UAVs of a dispatch or a clear. */
static BOOLEAN
Ps4WddmTranslateUavs(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Inout_ PPS4_WDDM_3D_ADDRS OutAddrs)
{
    ULONG i;

    for (i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
    {
        const PS4_3D_SRV_BINDING *Uav = &Cmd->CsUavs[i];

        if ((Uav->Address != 0ULL &&
             (Uav->Format == PS4_3D_FMT_B8G8R8X8_SRGB ||
              Ps4WddmIsMsaaD32S8Srv(Uav->Format) || Ps4WddmIsMsaaDepthFormat(Uav->Format) ||
              (Uav->Flags & (PS4_3D_SRV_FLAG_BC_1D | PS4_3D_SRV_FLAG_NATIVE_MIPS |
                             PS4_3D_SRV_MSAA_MASK)) != 0UL)) ||
            !Ps4WddmTranslateOptAddr(Wddm, Uav->Address, Uav->Address != 0ULL ? Ps4WddmSrvSpanBytes(Uav) : 0ULL,
                                     &OutAddrs->CsUavs[i]))
            return FALSE;
    }
    return TRUE;
}

static BOOLEAN
Ps4WddmTranslate3dAddrs(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Out_ PPS4_WDDM_3D_ADDRS OutAddrs,
    _Out_ PPS4_WDDM_3D_MRT OutMrt,
    _Out_ PS4_GFX7_MSAA_DRAW_PROBE *OutMsaa,
    _Out_ PS4_GFX7_MSAA_DEPTH *OutDepth)
{
    ULONGLONG SrcSpan, DstSpan;
    ULONGLONG MsaaColorBase = 0ULL, MsaaColorSpan = 0ULL;
    BOOLEAN Mrt = PS4_WDDM_3D_CMD_HAS_MRT(Cmd);
    BOOLEAN CsCounters = PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd);
    BOOLEAN So = PS4_WDDM_3D_CMD_HAS_SO(Cmd);
    BOOLEAN PointGs = PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd);
    BOOLEAN DrawAuto = PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd);
    BOOLEAN Tess = PS4_WDDM_3D_CMD_HAS_TESS(Cmd);
    ULONG i;

    RtlZeroMemory(OutAddrs, sizeof(*OutAddrs));
    RtlZeroMemory(OutMsaa, sizeof(*OutMsaa));

    if (PointGs &&
        !Ps4WddmGeometryGsQualified(Cmd, Wddm->Gfx3d->PointGsProbePassed,
                                    Wddm->Gfx3d->GeometryGsProbePassed))
        return FALSE;
    if (Tess && !Ps4WddmTranslateTess(Wddm, Cmd, OutAddrs))
        return FALSE;
    if (!Ps4WddmTranslateScratch(Wddm, Cmd, OutAddrs))
        return FALSE;
    if (Ps4WddmDrawUsesGsTable(Cmd) && !Wddm->Gfx3d->GeometryGsProbePassed)
        return FALSE;
    if (Ps4WddmDrawUsesGsStreams(Cmd) && !Wddm->Gfx3d->GsSoProbePassed)
        return FALSE;
    if (So && (!Wddm->Gfx3d->CompiledVsSoProbePassed ||
               ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS ||
                 PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd)) &&
                !Wddm->Gfx3d->MultiSlotSoProbePassed) ||
               (Ps4WddmSoNeedsGsProbe(Cmd) && !Wddm->Gfx3d->GsSoProbePassed) ||
               !Ps4WddmTranslateSo(Wddm, Cmd, OutAddrs)))
        return FALSE;
    if (DrawAuto &&
        (!Wddm->Gfx3d->DrawAutoProbePassed || !Ps4WddmValidDrawAuto(Cmd) ||
         !Ps4WddmTranslateOptAddr(Wddm, Cmd->DrawAuto.CursorAddress, sizeof(ULONG),
                                  &OutAddrs->DrawAutoCursor) ||
         !OutAddrs->DrawAutoCursor || (OutAddrs->DrawAutoCursor & 3ULL)))
        return FALSE;

    if ((Cmd->DrawFlags & PS4_3D_DRAW_SO_STATS) != 0UL &&
        (!PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) || !Wddm->Gfx3d->SoStatsProbePassed || !Cmd->DstAddress))
        return FALSE;

    if (!Ps4WddmTranslatePredicate(Wddm, Cmd, &OutAddrs->Predicate))
        return FALSE;

    if (Cmd->Op == PS4_3D_OP_TIMESTAMP)
    {
        return Cmd->DstAddress != 0ULL &&
               Ps4WddmTranslateOptAddr(Wddm, Cmd->DstAddress, PS4_3D_TIMESTAMP_BYTES, &OutAddrs->Dst) &&
               (OutAddrs->Dst & (PS4_3D_TIMESTAMP_BYTES - 1UL)) == 0ULL;
    }
    if (Cmd->Op == PS4_3D_OP_REDUCE_OCCLUSION)
    {
        return Ps4WddmOcclusionReduceSpans(Cmd->CopyWidth, &SrcSpan, &DstSpan) &&
               Ps4WddmTranslateOptAddr(Wddm, Cmd->SrcAddress, SrcSpan, &OutAddrs->Src) &&
               Ps4WddmTranslateOptAddr(Wddm, Cmd->DstAddress, DstSpan, &OutAddrs->Dst) &&
               Ps4WddmOcclusionReduceAddressesValid(Cmd->CopyWidth, OutAddrs->Src, OutAddrs->Dst);
    }
    if (Cmd->Op == PS4_3D_OP_RESOLVE_RGBA8 || Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8)
    {
        return Wddm->Gfx3d->MsaaResolveProbePassed && Cmd->SrcAddress && Cmd->DstAddress &&
               Ps4Gfx3dMsaaFormatQualified(Wddm->Gfx3d, Cmd->CopyFormat) &&
               (!Ps4WddmIsMsaaDepthFormat(Cmd->CopyFormat) || Wddm->Gfx3d->MsaaDepthProbePassed) &&
               Ps4Gfx7MsaaTransferSpans(Cmd, &SrcSpan, &DstSpan) &&
               Ps4WddmTranslateOptAddr(Wddm, Cmd->SrcAddress, SrcSpan, &OutAddrs->Src) &&
               Ps4WddmTranslateOptAddr(Wddm, Cmd->DstAddress, DstSpan, &OutAddrs->Dst);
    }

    if (Mrt)
    {
        const BOOLEAN Msaa = PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) != 0;

        if ((Cmd->DsvAddress != 0ULL && Msaa != (PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) != 0)) ||
            !Ps4WddmTranslateMrt(Wddm, Cmd, OutAddrs, OutMrt, OutMsaa))
            return FALSE;
        if (Msaa)
            OutAddrs->ProbeMsaa = OutMsaa;
    }
    else if (PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd))
    {
        PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
        if (!Wddm->Gfx3d->MsaaResolveProbePassed || !Cmd->RtvAddress ||
            !Ps4Gfx3dMsaaFormatQualified(Wddm->Gfx3d, Cmd->RtvFormat) ||
            (Cmd->DsvAddress && !PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd)) ||
            !Ps4Gfx7Rgba8TargetLayout(Cmd, &Layout) ||
            !Ps4WddmTranslateOptAddr(Wddm, Cmd->RtvAddress, Layout.AllocationBytes, &MsaaColorBase) ||
            !Ps4Gfx3dPlaceMsaaColor(Cmd, &Layout, MsaaColorBase, &OutAddrs->Rtv, OutMsaa))
            return FALSE;
        MsaaColorSpan = Layout.AllocationBytes;
        OutAddrs->ProbeMsaa = OutMsaa;
    }
    else
    {
        SrcSpan = Ps4WddmSurfaceSpanBytes(Cmd->RtvWidth, Cmd->RtvHeight,
                                          Cmd->RtvPitchBytes, Cmd->RtvFormat, 0UL);
        if ((Cmd->RtvAddress != 0ULL &&
             !Ps4WddmLayeredSpan(Cmd, Ps4WddmLayerBytes(Cmd->RtvPitchBytes, Cmd->RtvHeight, FALSE),
                                 &SrcSpan)) ||
            !Ps4WddmTranslateOptAddr(Wddm, Cmd->RtvAddress, SrcSpan, &OutAddrs->Rtv))
            return FALSE;
    }

    if (PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd))
    {
        PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;
        ULONGLONG Mc;
        if (!Wddm->Gfx3d->MsaaDepthProbePassed || !Cmd->DsvAddress ||
            (Cmd->RtvAddress && ((!Mrt && !MsaaColorBase) || Cmd->DsvWidth != Cmd->RtvWidth || Cmd->DsvHeight != Cmd->RtvHeight)) ||
            !Ps4Gfx7DsvMsaaLayout(Cmd, &Layout) ||
            !Ps4WddmTranslateOptAddr(Wddm, Cmd->DsvAddress, Layout.AllocationBytes, &Mc) ||
            (MsaaColorBase && Mc < MsaaColorBase + MsaaColorSpan && MsaaColorBase < Mc + Layout.AllocationBytes) ||
            !Ps4Gfx3dPlaceMsaaDepth(Wddm->Gfx3d, Cmd, &Layout, Mc, &OutAddrs->Dsv, OutDepth, OutMsaa))
            return FALSE;
        OutAddrs->ProbeMsaa = OutMsaa;
    }
    else
    {
        ULONGLONG HtileOffset = 0ULL, HtileBytes;

        DstSpan = Ps4WddmDsvSpanBytes(Cmd->DsvHeight, Cmd->DsvPitchBytes, Cmd->DsvFormat, Cmd->DsvStencilOffset);
        if (Cmd->DsvAddress != 0ULL && (Cmd->DrawFlags & PS4_3D_DRAW_HTILE) != 0UL)
        {
            if (!Wddm->Gfx3d->HtileEnabled || !Ps4WddmRecordHtile(Cmd, &HtileOffset, &HtileBytes))
                return FALSE;
            DstSpan = HtileOffset + HtileBytes;
        }
        if ((Cmd->DsvAddress != 0ULL &&
             !Ps4WddmLayeredSpan(Cmd, Ps4WddmLayerBytes(Cmd->DsvPitchBytes, Cmd->DsvHeight, TRUE),
                                 &DstSpan)) ||
            !Ps4WddmTranslateOptAddr(Wddm, Cmd->DsvAddress, DstSpan, &OutAddrs->Dsv))
            return FALSE;
        if (HtileOffset != 0ULL)
        {
            OutAddrs->DsvHtile = OutAddrs->Dsv + HtileOffset;
            if ((OutAddrs->DsvHtile & (PS4_3D_HTILE_ALIGN - 1UL)) != 0ULL)
                return FALSE;
        }
    }

    if (Cmd->Op == PS4_3D_OP_COPY_2D &&
        (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) ||
         PS4_WDDM_3D_CMD_COPY_2D_RAW(Cmd)))
    {
        PS4_3D_COPY_RECT Rect;
        if (!Ps4WddmCopyRectLayout(Cmd, &Rect))
            return FALSE;
        SrcSpan = Rect.SrcEnd;
        DstSpan = Rect.DstEnd;
    }
    else if (Cmd->Op == PS4_3D_OP_BLT_VOLUME_SLICE)
    {
        if (!Ps4Gfx3dVolumeBlitSpans(Cmd, &SrcSpan, &DstSpan))
            return FALSE;
    }
    else
    {
        SrcSpan = (Cmd->Op == PS4_3D_OP_COPY_LINEAR)
            ? (ULONGLONG)Cmd->CopyWidth
            : Ps4WddmSurfaceSpanBytes(Cmd->SrcWidth, Cmd->SrcHeight,
                                      Cmd->SrcPitchBytes, Cmd->CopyFormat,
                                      (Cmd->Op == PS4_3D_OP_COPY_2D) ? Cmd->CopyBpp : 0UL);

        if (Cmd->Op == PS4_3D_OP_DRAW && (Cmd->DrawFlags & PS4_3D_DRAW_OCCLUSION) != 0)
            DstSpan = sizeof(PS4_3D_OCCLUSION_RESULT);
        else if (Cmd->Op == PS4_3D_OP_DRAW && (Cmd->DrawFlags & PS4_3D_DRAW_SO_STATS) != 0)
            DstSpan = sizeof(PS4_3D_SO_STATS_RESULT);
        else if (Cmd->Op == PS4_3D_OP_COPY_LINEAR)
            DstSpan = Cmd->CopyWidth;
        else
            DstSpan = Ps4WddmSurfaceSpanBytes(Cmd->DstWidth, Cmd->DstHeight, Cmd->DstPitchBytes,
                                            (Cmd->Op == PS4_3D_OP_BLT_CONVERT) ? Cmd->RtvFormat : Cmd->CopyFormat,
                                            (Cmd->Op == PS4_3D_OP_COPY_2D) ? Cmd->CopyBpp : 0UL);
    }

    if (PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(Cmd))
    {
        if (Cmd->PipelineStatsAddress == 0ULL)
            return FALSE;
        SrcSpan = sizeof(PS4_3D_PIPELINE_RESULT);
    }

    if (!Ps4WddmTranslateOptAddr(Wddm, Cmd->SrcAddress, SrcSpan, &OutAddrs->Src) ||
        !Ps4WddmTranslateOptAddr(Wddm, Cmd->DstAddress, DstSpan, &OutAddrs->Dst))
    {
        return FALSE;
    }

    if (!(PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) && PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd)) &&
        !Ps4WddmTranslateOptAddr(
            Wddm, Cmd->IndexBufferAddress,
            (ULONGLONG)Cmd->IndexBufferByteSize,
            &OutAddrs->Ib))
    {
        return FALSE;
    }

    if (!Ps4WddmTranslateOptAddr(
            Wddm, Cmd->IndirectBufferAddress,
            (Cmd->IndirectBufferByteSize != 0UL) ? (ULONGLONG)Cmd->IndirectBufferByteSize : 12ULL,
            &OutAddrs->Indirect))
    {
        return FALSE;
    }

    if (!CsCounters && !Ps4WddmTranslateOptAddr(
                     Wddm, Cmd->Vs.CodeAddress,
                     (ULONGLONG)Cmd->Vs.CodeSizeBytes,
                     &OutAddrs->VsCode))
        return FALSE;

    if (!Ps4WddmTranslateOptAddr(
            Wddm, Cmd->Ps.CodeAddress,
            (ULONGLONG)Cmd->Ps.CodeSizeBytes,
            &OutAddrs->PsCode))
    {
        return FALSE;
    }

    if (PointGs)
    {
        ULONG EsGsBytes, GsVsBytes, TotalBytes;
        if (Cmd->PointGs.MaxVertices == 0UL ||
            !Ps4WddmGeometryGsRingSizes(Ps4WddmPointGsInputVertices(Cmd),
                                        Cmd->PointGs.EsItemDwords,
                                        Cmd->PointGs.GsVertexDwords,
                                        Cmd->PointGs.MaxVertices,
                                        &EsGsBytes, &GsVsBytes, &TotalBytes) ||
            TotalBytes != Cmd->PointGs.RingBytes ||
            !Ps4WddmTranslateOptAddr(Wddm, Cmd->PointGs.Gs.CodeAddress,
                                     Cmd->PointGs.Gs.CodeSizeBytes, &OutAddrs->GsCode) ||
            !Ps4WddmTranslateOptAddr(Wddm, Cmd->PointGs.GsCopyVs.CodeAddress,
                                     Cmd->PointGs.GsCopyVs.CodeSizeBytes,
                                     &OutAddrs->GsCopyVsCode) ||
            !Ps4WddmTranslateOptAddr(Wddm, Cmd->PointGs.RingAddress,
                                     TotalBytes, &OutAddrs->PointGsRing) ||
            !OutAddrs->GsCode || !OutAddrs->GsCopyVsCode || !OutAddrs->PointGsRing ||
            (OutAddrs->GsCode & 0xFFULL) || (OutAddrs->GsCopyVsCode & 0xFFULL) ||
            (OutAddrs->PointGsRing & 0x1FFULL))
            return FALSE;
    }
    else if (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) && Cmd->GsSo.GeometryPresent)
    {
        ULONG EsGsBytes, GsVsBytes, TotalBytes;
        const PS4_3D_POINT_GS_DRAW *Geometry = &Cmd->GsSo.Geometry;
        if (!Ps4WddmGeometryGsRingSizes(Geometry->InputVertices,
                                        Geometry->EsItemDwords, Geometry->GsVertexDwords,
                                        Geometry->MaxVertices, &EsGsBytes, &GsVsBytes, &TotalBytes) ||
            TotalBytes != Geometry->RingBytes ||
            !Ps4WddmTranslateOptAddr(Wddm, Geometry->Gs.CodeAddress,
                                     Geometry->Gs.CodeSizeBytes, &OutAddrs->GsCode) ||
            !Ps4WddmTranslateOptAddr(Wddm, Geometry->GsCopyVs.CodeAddress,
                                     Geometry->GsCopyVs.CodeSizeBytes,
                                     &OutAddrs->GsCopyVsCode) ||
            !Ps4WddmTranslateOptAddr(Wddm, Geometry->RingAddress,
                                     Geometry->RingBytes, &OutAddrs->PointGsRing) ||
            !OutAddrs->GsCode || !OutAddrs->GsCopyVsCode || !OutAddrs->PointGsRing ||
            (OutAddrs->GsCode & 0xFFULL) || (OutAddrs->GsCopyVsCode & 0xFFULL) ||
            (OutAddrs->PointGsRing & 0x1FFULL))
            return FALSE;
    }

    if (!Mrt && !So && !PointGs && !Tess && !DrawAuto &&
        !PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd) &&
        !Ps4WddmTranslateOptAddr(
            Wddm, Cmd->Cs.CodeAddress,
            (ULONGLONG)Cmd->Cs.CodeSizeBytes,
            &OutAddrs->CsCode))
    {
        return FALSE;
    }

    for (i = 0; i < Ps4WddmVbCount(Cmd); i++)
    {
        const PS4_3D_BUFFER_BINDING *Binding = Ps4WddmVb(Cmd, i);
        if (!Ps4WddmTranslateOptAddr(
                Wddm, Binding->Address,
                (ULONGLONG)Binding->ByteSize,
                &OutAddrs->Vbs[i]))
        {
            return FALSE;
        }
    }

    if (So)
    {
        for (i = 0; i < PS4_3D_SO_SLOTS; ++i)
        {
            ULONGLONG BufferSize;
            ULONG j;
            if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS)
            {
                if (!Cmd->SoSlots[i].Enabled)
                    continue;
                BufferSize = Cmd->SoSlots[i].BufferBytes;
            }
            else if (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd))
            {
                if (!Cmd->GsSo.Targets[i].Enabled)
                    continue;
                BufferSize = Cmd->GsSo.Targets[i].BufferBytes;
            }
            else
            {
                if (i != 0UL)
                    continue;
                BufferSize = Cmd->So.BufferBytes;
            }
            for (j = 0; j < Ps4WddmVbCount(Cmd); ++j)
            {
                const PS4_3D_BUFFER_BINDING *Binding = Ps4WddmVb(Cmd, j);
                if (Ps4WddmRangesOverlap(OutAddrs->SoBuffers[i], BufferSize,
                                        OutAddrs->Vbs[j], Binding->ByteSize) ||
                    Ps4WddmRangesOverlap(OutAddrs->SoCursors[i], sizeof(ULONG),
                                        OutAddrs->Vbs[j], Binding->ByteSize))
                    return FALSE;
            }
            if (Ps4WddmRangesOverlap(OutAddrs->SoBuffers[i], BufferSize,
                                     OutAddrs->VsCode, Cmd->Vs.CodeSizeBytes) ||
                Ps4WddmRangesOverlap(OutAddrs->SoCursors[i], sizeof(ULONG),
                                     OutAddrs->VsCode, Cmd->Vs.CodeSizeBytes))
                return FALSE;
        }
    }
    if (DrawAuto &&
        (Ps4WddmRangesOverlap(OutAddrs->DrawAutoCursor, sizeof(ULONG),
                              OutAddrs->Vbs[0], Ps4WddmVb(Cmd, 0)->ByteSize) ||
         Ps4WddmRangesOverlap(OutAddrs->DrawAutoCursor, sizeof(ULONG),
                              OutAddrs->VsCode, Cmd->Vs.CodeSizeBytes)))
        return FALSE;

    for (i = 0; i < PS4_3D_MAX_VS_CBS; i++)
    {
        if (!Ps4WddmTranslateOptAddr(
                Wddm, Cmd->VsCbs[i].Address,
                (ULONGLONG)Cmd->VsCbs[i].ByteSize,
                &OutAddrs->VsCbs[i]))
        {
            return FALSE;
        }
    }

    for (i = 0; i < PS4_3D_MAX_PS_CBS; i++)
    {
        if (!Ps4WddmTranslateOptAddr(
                Wddm, Cmd->PsCbs[i].Address,
                (ULONGLONG)Cmd->PsCbs[i].ByteSize,
                &OutAddrs->PsCbs[i]))
        {
            return FALSE;
        }
    }

    if (PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd))
        return OutAddrs->Rtv != 0ULL && OutAddrs->VsCode != 0ULL && OutAddrs->PsCode != 0ULL &&
               Ps4WddmTranslateSeparateSrvs(Wddm, Cmd->PsSrvs, PS4_3D_MAX_PS_SRVS, OutAddrs->PsSrvs) &&
               Ps4WddmTranslateSeparateSrvs(Wddm, Cmd->VsSrvs, PS4_3D_MAX_VS_SRVS, OutAddrs->VsSrvs);

    for (i = 0; i < PS4_3D_MAX_PS_SRVS; i++)
    {
        ULONGLONG Span;
        const PS4_3D_SRV_BINDING *Srv = &Cmd->PsSrvs[i];

        if (Ps4WddmIsMsaaSrv(Srv))
        {
            if (!Ps4WddmTranslateMsaaSrv(Wddm, Cmd, Srv, &OutAddrs->PsSrvs[i]))
                return FALSE;
            OutAddrs->MsaaSrvMask |= 1UL << i;
            continue;
        }
        if (!Ps4WddmValidResourceMinLod(&Cmd->PsSrvs[i]))
            return FALSE;
        if (Cmd->PsSrvs[i].Address != 0ULL &&
            Cmd->PsSrvs[i].Format == PS4_3D_FMT_S8_UINT_IN_Y)
        {
            if (!Ps4Gfx3dStencilSrvSpan(&Cmd->PsSrvs[i], &Span))
                return FALSE;
        }
        else if (Cmd->PsSrvs[i].Address != 0ULL &&
            (Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL)
        {
            if (!Ps4Gfx3dNativeMipsSrvSpan(&Cmd->PsSrvs[i], &Span))
                return FALSE;
        }
        else if (Cmd->PsSrvs[i].Address != 0ULL &&
            (Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_BC_1D) != 0UL)
        {
            if (!Ps4Gfx3dBcTiledSrvSpan(Cmd, &Cmd->PsSrvs[i], &Span))
                return FALSE;
        }
        else if (Cmd->PsSrvs[i].Address != 0ULL &&
            (Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_NATIVE_MIP2D) != 0UL)
        {
            if (!Ps4Gfx3dNativeMip2dSrvSpan(&Cmd->PsSrvs[i], &Span))
                return FALSE;
            OutAddrs->NativeMip2dMask |= 1UL << i;
        }
        else if (Cmd->PsSrvs[i].Address != 0ULL && PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(Cmd) &&
            PS4_3D_SRV_IS_VOLUME(Cmd->PsSrvs[i].Flags))
        {
            if (!Ps4Gfx3dVolumeSrvSpan(&Cmd->PsSrvs[i], &Span))
                return FALSE;
        }
        else
        {
            Span = Srv->Address != 0ULL ? Ps4WddmSrvSpanBytes(Srv) : 0ULL;
        }

        if (!Ps4WddmTranslateOptAddr(Wddm, Cmd->PsSrvs[i].Address, Span, &OutAddrs->PsSrvs[i]) ||
            (((Cmd->PsSrvs[i].Flags & (PS4_3D_SRV_FLAG_BC_1D | PS4_3D_SRV_FLAG_NATIVE_MIP2D |
                                       PS4_3D_SRV_FLAG_NATIVE_MIPS)) != 0UL ||
              Cmd->PsSrvs[i].Format == PS4_3D_FMT_S8_UINT_IN_Y) &&
             (OutAddrs->PsSrvs[i] & 255ULL) != 0ULL))
            return FALSE;
    }

    if (!Mrt && !So && !PointGs && !Tess &&
        !Ps4WddmTranslateUavs(Wddm, Cmd, OutAddrs))
        return FALSE;

    return !CsCounters || Ps4WddmTranslateCsCounters(Wddm, Cmd, OutAddrs);
}

static VOID
Ps4WddmCopyDirectBo3dAddrs(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _Out_ PPS4_WDDM_3D_ADDRS OutAddrs)
{
    ULONG i;

    RtlZeroMemory(OutAddrs, sizeof(*OutAddrs));
    OutAddrs->Rtv = Cmd->RtvAddress;
    OutAddrs->Dsv = Cmd->DsvAddress;
    OutAddrs->Ib = Cmd->IndexBufferAddress;
    OutAddrs->VsCode = Cmd->Vs.CodeAddress;
    OutAddrs->PsCode = Cmd->Ps.CodeAddress;
    if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
    {
        OutAddrs->GsCode = Cmd->PointGs.Gs.CodeAddress;
        OutAddrs->GsCopyVsCode = Cmd->PointGs.GsCopyVs.CodeAddress;
        OutAddrs->PointGsRing = Cmd->PointGs.RingAddress;
    }
    if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
    {
        OutAddrs->TessHsCode = Ps4WddmTess(Cmd)->Hs.CodeAddress;
        OutAddrs->TessDsCode = Ps4WddmTess(Cmd)->Ds.CodeAddress;
        OutAddrs->TessRing = Ps4WddmTess(Cmd)->RingAddress;
    }

    for (i = 0; i < Ps4WddmVbCount(Cmd); i++)
        OutAddrs->Vbs[i] = Ps4WddmVb(Cmd, i)->Address;
    for (i = 0; i < PS4_3D_MAX_VS_CBS; i++)
        OutAddrs->VsCbs[i] = Cmd->VsCbs[i].Address;
    for (i = 0; i < PS4_3D_MAX_PS_CBS; i++)
        OutAddrs->PsCbs[i] = Cmd->PsCbs[i].Address;
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; i++)
        OutAddrs->PsSrvs[i] = Cmd->PsSrvs[i].Address;
}

static PS4_WDDM_ENGINE
Ps4Wddm3dCmdTargetEngine(
    _In_ const PS4_WDDM_3D_CMD *Cmd)
{
    switch (Cmd->Op)
    {
        case PS4_3D_OP_COPY_FROM_BO:
        case PS4_3D_OP_BO_COPY_2D:
            return Ps4WddmEngineSdma;
        case PS4_3D_OP_COPY_LINEAR:
        case PS4_3D_OP_COPY_2D:
            return (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) ||
                    PS4_WDDM_3D_CMD_COPY_2D_RAW(Cmd)) ?
                Ps4WddmEngineGfx : Ps4WddmEngineSdma;

        case PS4_3D_OP_CLEAR_RTV:
        case PS4_3D_OP_CLEAR_DSV:
        case PS4_3D_OP_DRAW:
        case PS4_3D_OP_BLT_CONVERT:
        case PS4_3D_OP_BLT_VOLUME_SLICE:
        case PS4_3D_OP_TIMESTAMP:
        case PS4_3D_OP_REDUCE_OCCLUSION:
        case PS4_3D_OP_RESOLVE_RGBA8:
        case PS4_3D_OP_COPY_MSAA_RGBA8:
        case PS4_3D_OP_DISPATCH:
        case PS4_3D_OP_CLEAR_UAV:
        case PS4_3D_OP_BO_CLEAR_RTV:
        case PS4_3D_OP_BO_CLEAR_DSV:
        case PS4_3D_OP_BO_PROG_DRAW:
            return Ps4WddmEngineGfx;

        default:
            return Ps4WddmEngineNone;
    }
}

/* Whether CP DMA can do a buffer copy that SDMA does by default. SDMA keeps large copies,
 * for which a drained ring matters little, and overlapping ones, which need a bounce buffer. */
static BOOLEAN
Ps4WddmBufferCopyFitsGfx(
    _In_ const PS4_WDDM_3D_CMD *Cmd)
{
    const ULONGLONG Src = Cmd->SrcAddress;
    const ULONGLONG Dst = Cmd->DstAddress;
    const ULONG Bytes = Cmd->CopyWidth;

    return Cmd->Op == PS4_3D_OP_COPY_LINEAR && !PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) &&
           Bytes != 0UL && Bytes <= PS4_WDDM_GFX_COPY_MAX_BYTES && Src != 0ULL && Dst != 0ULL &&
           ((Src | Dst | Bytes) & 3ULL) == 0ULL &&
           (Src > Dst ? Src - Dst : Dst - Src) >= Bytes;
}

/* The engine for the record. It must not change between two attempts to emit a record. */
static PS4_WDDM_ENGINE
Ps4WddmRecordEngine(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd)
{
    if (Wddm->Gfx3dReady && Wddm->Gfx3d != NULL && Wddm->Gfx3d->GfxBufferCopies &&
        Ps4WddmBufferCopyFitsGfx(Cmd))
        return Ps4WddmEngineGfx;
    return Ps4Wddm3dCmdTargetEngine(Cmd);
}

/*
 * Decide how work for Engine keeps its order behind the other engine, before any of it is
 * built. Without GfxEngineWait the other engine must be idle. With it, the next submission
 * waits on its ring for the last fence of the other engine. Every such fence is already in
 * a ring, so two waits never form a cycle, and the last fence of a slot still proves that
 * the work of both engines in it is done.
 */
static NTSTATUS
Ps4WddmPrepareEngineLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ PS4_WDDM_ENGINE Engine,
    _In_ PS4_WDDM_ENGINE RequiredEngine)
{
    ULONGLONG Last, Done, Waited, McAddr;

    Wddm->NextWait.McAddr = 0ULL;
    if (!Wddm->GfxEngineWait)
    {
        if (RequiredEngine == Ps4WddmEngineNone || RequiredEngine == Engine)
            return STATUS_SUCCESS;
        Wddm->Times.StallCause = Ps4WddmStallEngine;
        return STATUS_DEVICE_BUSY;
    }

    if (Engine == Ps4WddmEngineGfx)
    {
        Last = Wddm->LastSdmaFence;
        Waited = Wddm->GfxWaitedSdmaFence;
        Done = Ps4SdmaQueryCompletedFence(Wddm->Sdma);
        McAddr = Ps4Gmc7WbGpuAddr(Wddm->Gmc, Wddm->Sdma->Engine[0].FenceWbSlot);
    }
    else
    {
        if (Wddm->Gfx == NULL || !Wddm->Gfx->Initialized)
            return STATUS_SUCCESS;
        Last = Wddm->LastGfxFence;
        Waited = Wddm->SdmaWaitedGfxFence;
        Done = Ps4Gfx7QueryCompletedFence(Wddm->Gfx, FALSE);
        McAddr = Wddm->Gfx->GfxRing.FenceWbGpuAddr;
    }

    switch (Ps4WddmPlanEngineWait(Last, Done, Waited, McAddr))
    {
        case Ps4WddmEngineWaitNone:
            return STATUS_SUCCESS;

        case Ps4WddmEngineWaitGpu:
            Wddm->NextWait.McAddr = McAddr;
            Wddm->NextWait.Fence = Last;
            return STATUS_SUCCESS;

        default:
            Wddm->Times.StallCause = Ps4WddmStallEngine;
            return STATUS_DEVICE_BUSY;
    }
}

/* The submission with HwFence took the planned wait along, if there was one. */
static VOID
Ps4WddmCommitEngineWaitLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ PS4_WDDM_ENGINE Engine,
    _In_ ULONGLONG HwFence)
{
    if (Wddm->NextWait.McAddr == 0ULL)
        return;

    if (Engine == Ps4WddmEngineGfx)
    {
        Wddm->GfxWaitedSdmaFence = Wddm->NextWait.Fence;
        Wddm->WaitingGfxFence = HwFence;
    }
    else
    {
        Wddm->SdmaWaitedGfxFence = Wddm->NextWait.Fence;
        Wddm->WaitingSdmaFence = HwFence;
    }
    Wddm->NextWait.McAddr = 0ULL;
}

/* Begin a batch of copies with the planned wait. After a failure there is no batch. */
static NTSTATUS
Ps4WddmBeginSdmaBatchLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Out_ PPS4_SDMA_BATCH Batch)
{
    NTSTATUS Status = Ps4SdmaBatchBegin(Wddm->Sdma, Batch);

    if (NT_SUCCESS(Status) && Wddm->NextWait.McAddr != 0ULL)
    {
        Status = Ps4SdmaBatchPollMemGe(Batch, Wddm->NextWait.McAddr, (ULONG)Wddm->NextWait.Fence, TRUE);
        if (!NT_SUCCESS(Status))
            Ps4SdmaBatchAbort(Batch);
    }
    return Status;
}

/*
 * Emit a contiguous run of PS4_3D_OP_COPY_2D / PS4_3D_OP_COPY_LINEAR commands
 * from a PS4_WDDM_3D_CMD stream onto sDMA0 in a single atomic batch.
 * Caller holds Wddm->Lock.
 */
static NTSTATUS
Ps4WddmTryEmit3dSdmaRunLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ const UCHAR *DmaBase,
    _In_ ULONG StartOffset,
    _In_ ULONG EndOffset,
    _Out_ PS4_WDDM_ENGINE *OutEngine,
    _Out_ PULONGLONG OutHwFence,
    _Out_ PULONG OutNextOffset)
{
    PS4_SDMA_BATCH Batch;
    ULONG Offset = StartOffset;
    ULONG EmittedCopies = 0;
    ULONG ProcessedCmds = 0;
    NTSTATUS Status;

    *OutEngine = Ps4WddmEngineNone;
    *OutHwFence = 0;
    *OutNextOffset = StartOffset;

    Status = Ps4WddmBeginSdmaBatchLocked(Wddm, &Batch);
    if (!NT_SUCCESS(Status))
        return Status;

    while (Offset <= EndOffset - sizeof(PS4_WDDM_3D_CMD) &&
           ProcessedCmds < PS4_WDDM_MAX_3D_SDMA_CMDS_PER_BATCH)
    {
        const PS4_WDDM_3D_CMD *Cmd = (const PS4_WDDM_3D_CMD *)(DmaBase + Offset);
        ULONG RecordSize;

        if (Cmd->Magic != PS4_WDDM_3D_CMD_MAGIC ||
            !PS4_WDDM_3D_CMD_VALID_VERSION(Cmd) ||
            (RecordSize = Ps4WddmRecordSize(Cmd, EndOffset - Offset)) == 0UL)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Abort;
        }

        if (Ps4WddmRecordEngine(Wddm, Cmd) != Ps4WddmEngineSdma)
            break;

        if (Cmd->Op == PS4_3D_OP_COPY_LINEAR)
        {
            ULONGLONG ByteCount = (ULONGLONG)Cmd->CopyWidth;
            ULONGLONG SrcMc = 0, DstMc = 0;

            if (ByteCount != 0ULL && Cmd->SrcAddress != 0ULL && Cmd->DstAddress != 0ULL &&
                Ps4WddmTranslateResourceAddr(Wddm, Cmd->SrcAddress, ByteCount, &SrcMc) &&
                Ps4WddmTranslateResourceAddr(Wddm, Cmd->DstAddress, ByteCount, &DstMc))
            {
                ULONGLONG SrcEnd = SrcMc + ByteCount;
                ULONGLONG DstEnd = DstMc + ByteCount;

                if (SrcMc == DstMc)
                {
                    /* Identical source & destination: no-op */
                }
                else if (SrcMc < DstEnd && DstMc < SrcEnd)
                {
                    Status = Ps4WddmEmitOverlapLinear(
                        Wddm, &Batch, SrcMc, DstMc, ByteCount,
                        (DstMc > SrcMc) ? TRUE : FALSE);
                    if (!NT_SUCCESS(Status))
                        goto Abort;
                    EmittedCopies++;
                }
                else
                {
                    Status = Ps4SdmaBatchCopyLinear(&Batch, DstMc, SrcMc, ByteCount, TRUE);
                    if (!NT_SUCCESS(Status))
                        goto Abort;
                    EmittedCopies++;
                }
            }
            else if (ByteCount != 0ULL)
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Abort;
            }
        }
        else if (Cmd->Op == PS4_3D_OP_COPY_FROM_BO)
        {
            ULONG Bpp = (Cmd->CopyBpp != 0UL) ? Cmd->CopyBpp : 4UL;
            ULONG Width = Cmd->CopyWidth;
            ULONG Height = Cmd->CopyHeight;

            if (Bpp == 4UL && Width != 0UL && Height != 0UL &&
                Cmd->SrcX >= 0 && Cmd->SrcY >= 0 &&
                Cmd->DstX >= 0 && Cmd->DstY >= 0 &&
                Cmd->SrcPitchBytes != 0UL && Cmd->DstPitchBytes != 0UL &&
                Cmd->SrcAddress != 0ULL && Cmd->DstAddress != 0ULL)
            {
                ULONGLONG SrcMc = Cmd->SrcAddress;
                ULONGLONG DstMc = 0ULL;
                ULONGLONG RowBytes = (ULONGLONG)Width * (ULONGLONG)Bpp;
                ULONGLONG DstRelStart = (ULONGLONG)(ULONG)Cmd->DstY * (ULONGLONG)Cmd->DstPitchBytes +
                                        (ULONGLONG)(ULONG)Cmd->DstX * (ULONGLONG)Bpp;
                ULONGLONG DstSpan = (ULONGLONG)(Height - 1UL) * (ULONGLONG)Cmd->DstPitchBytes + RowBytes;
                ULONGLONG WaitMemGpuAddr =
                    ((ULONGLONG)Cmd->ClearUavUint[1] << 32) | (ULONGLONG)Cmd->ClearUavUint[0];
                ULONG WaitMemRef = Cmd->ClearUavUint[2];

                if (Ps4WddmTranslateResourceAddr(Wddm, Cmd->DstAddress, DstRelStart + DstSpan, &DstMc))
                {
                    if (WaitMemGpuAddr != 0ULL &&
                        Wddm->Gfx != NULL && Wddm->Gfx->Initialized &&
                        WaitMemGpuAddr == Wddm->Gfx->GfxRing.FenceWbGpuAddr)
                    {
                        Status = Ps4SdmaBatchPollMemGe(&Batch, WaitMemGpuAddr, WaitMemRef, TRUE);
                        if (!NT_SUCCESS(Status))
                            goto Abort;
                    }

                    Status = Ps4SdmaBatchCopy2D(
                        &Batch,
                        DstMc, Cmd->DstPitchBytes, (ULONG)Cmd->DstX, (ULONG)Cmd->DstY,
                        SrcMc, Cmd->SrcPitchBytes, (ULONG)Cmd->SrcX, (ULONG)Cmd->SrcY,
                        Width, Height, Bpp,
                        TRUE);
                    if (!NT_SUCCESS(Status))
                        goto Abort;
                    EmittedCopies++;
                }
                else
                {
                    Status = STATUS_INVALID_PARAMETER;
                    goto Abort;
                }
            }
        }
        else if (Cmd->Op == PS4_3D_OP_BO_COPY_2D)
        {
            ULONG Bpp = (Cmd->CopyBpp != 0UL) ? Cmd->CopyBpp : 4UL;
            ULONG Width = Cmd->CopyWidth;
            ULONG Height = Cmd->CopyHeight;

            if (Bpp == 4UL && Width != 0UL && Height != 0UL &&
                Cmd->SrcX >= 0 && Cmd->SrcY >= 0 &&
                Cmd->DstX >= 0 && Cmd->DstY >= 0 &&
                Cmd->SrcPitchBytes != 0UL && Cmd->DstPitchBytes != 0UL &&
                Cmd->SrcAddress != 0ULL && Cmd->DstAddress != 0ULL)
            {
                ULONGLONG SrcMc = Cmd->SrcAddress;
                ULONGLONG DstMc = Cmd->DstAddress;
                ULONGLONG RowBytes = (ULONGLONG)Width * (ULONGLONG)Bpp;
                ULONGLONG SrcRelStart = (ULONGLONG)(ULONG)Cmd->SrcY * (ULONGLONG)Cmd->SrcPitchBytes +
                                        (ULONGLONG)(ULONG)Cmd->SrcX * (ULONGLONG)Bpp;
                ULONGLONG SrcSpan = (ULONGLONG)(Height - 1UL) * (ULONGLONG)Cmd->SrcPitchBytes + RowBytes;
                ULONGLONG DstRelStart = (ULONGLONG)(ULONG)Cmd->DstY * (ULONGLONG)Cmd->DstPitchBytes +
                                        (ULONGLONG)(ULONG)Cmd->DstX * (ULONGLONG)Bpp;
                ULONGLONG DstSpan = (ULONGLONG)(Height - 1UL) * (ULONGLONG)Cmd->DstPitchBytes + RowBytes;
                ULONGLONG SrcStart = SrcMc + SrcRelStart;
                ULONGLONG SrcEnd = SrcStart + SrcSpan;
                ULONGLONG DstStart = DstMc + DstRelStart;
                ULONGLONG DstEnd = DstStart + DstSpan;
                ULONGLONG WaitMemGpuAddr =
                    ((ULONGLONG)Cmd->ClearUavUint[1] << 32) | (ULONGLONG)Cmd->ClearUavUint[0];
                ULONG WaitMemRef = Cmd->ClearUavUint[2];

                if (WaitMemGpuAddr != 0ULL &&
                    Wddm->Gfx != NULL && Wddm->Gfx->Initialized &&
                    WaitMemGpuAddr == Wddm->Gfx->GfxRing.FenceWbGpuAddr)
                {
                    Status = Ps4SdmaBatchPollMemGe(&Batch, WaitMemGpuAddr, WaitMemRef, TRUE);
                    if (!NT_SUCCESS(Status))
                        goto Abort;
                }

                if (SrcStart == DstStart && Cmd->SrcPitchBytes == Cmd->DstPitchBytes)
                {
                    /* Identical region: no-op */
                }
                else if (SrcStart < DstEnd && DstStart < SrcEnd)
                {
                    Status = Ps4WddmEmitOverlapBltBpp(
                        Wddm, &Batch,
                        SrcMc, Cmd->SrcPitchBytes, (ULONG)Cmd->SrcX, (ULONG)Cmd->SrcY,
                        DstMc, Cmd->DstPitchBytes, (ULONG)Cmd->DstX, (ULONG)Cmd->DstY,
                        Width, Height, Bpp,
                        (DstStart > SrcStart) ? TRUE : FALSE);
                    if (!NT_SUCCESS(Status))
                        goto Abort;
                    EmittedCopies++;
                }
                else
                {
                    Status = Ps4SdmaBatchCopy2D(
                        &Batch,
                        DstMc, Cmd->DstPitchBytes, (ULONG)Cmd->DstX, (ULONG)Cmd->DstY,
                        SrcMc, Cmd->SrcPitchBytes, (ULONG)Cmd->SrcX, (ULONG)Cmd->SrcY,
                        Width, Height, Bpp,
                        TRUE);
                    if (!NT_SUCCESS(Status))
                        goto Abort;
                    EmittedCopies++;
                }
            }
        }
        else /* PS4_3D_OP_COPY_2D */
        {
            ULONG Bpp = (Cmd->CopyBpp != 0UL)
                ? Cmd->CopyBpp
                : Ps4Gfx3dFormatBytesPerPixel(Cmd->CopyFormat);
            ULONG Width = Cmd->CopyWidth;
            ULONG Height = Cmd->CopyHeight;

            if (Bpp != 0UL && Width != 0UL && Height != 0UL &&
                Cmd->SrcX >= 0 && Cmd->SrcY >= 0 &&
                Cmd->DstX >= 0 && Cmd->DstY >= 0 &&
                Cmd->SrcPitchBytes != 0UL && Cmd->DstPitchBytes != 0UL &&
                Cmd->SrcAddress != 0ULL && Cmd->DstAddress != 0ULL)
            {
                ULONGLONG SrcMc = 0, DstMc = 0;
                ULONGLONG RowBytes = (ULONGLONG)Width * (ULONGLONG)Bpp;
                ULONGLONG SrcRelStart = (ULONGLONG)(ULONG)Cmd->SrcY * (ULONGLONG)Cmd->SrcPitchBytes +
                                        (ULONGLONG)(ULONG)Cmd->SrcX * (ULONGLONG)Bpp;
                ULONGLONG SrcSpan = (ULONGLONG)(Height - 1UL) * (ULONGLONG)Cmd->SrcPitchBytes + RowBytes;
                ULONGLONG DstRelStart = (ULONGLONG)(ULONG)Cmd->DstY * (ULONGLONG)Cmd->DstPitchBytes +
                                        (ULONGLONG)(ULONG)Cmd->DstX * (ULONGLONG)Bpp;
                ULONGLONG DstSpan = (ULONGLONG)(Height - 1UL) * (ULONGLONG)Cmd->DstPitchBytes + RowBytes;

                if (Ps4WddmTranslateResourceAddr(Wddm, Cmd->SrcAddress, SrcRelStart + SrcSpan, &SrcMc) &&
                    Ps4WddmTranslateResourceAddr(Wddm, Cmd->DstAddress, DstRelStart + DstSpan, &DstMc))
                {
                    ULONGLONG SrcStart = SrcMc + SrcRelStart;
                    ULONGLONG SrcEnd = SrcStart + SrcSpan;
                    ULONGLONG DstStart = DstMc + DstRelStart;
                    ULONGLONG DstEnd = DstStart + DstSpan;

                    if (SrcStart == DstStart && Cmd->SrcPitchBytes == Cmd->DstPitchBytes)
                    {
                        /* Identical region: no-op */
                    }
                    else if (SrcStart < DstEnd && DstStart < SrcEnd)
                    {
                        Status = Ps4WddmEmitOverlapBltBpp(
                            Wddm, &Batch,
                            SrcMc, Cmd->SrcPitchBytes, (ULONG)Cmd->SrcX, (ULONG)Cmd->SrcY,
                            DstMc, Cmd->DstPitchBytes, (ULONG)Cmd->DstX, (ULONG)Cmd->DstY,
                            Width, Height, Bpp,
                            (DstStart > SrcStart) ? TRUE : FALSE);
                        if (!NT_SUCCESS(Status))
                            goto Abort;
                        EmittedCopies++;
                    }
                    else
                    {
                        Status = Ps4SdmaBatchCopy2D(
                            &Batch,
                            DstMc, Cmd->DstPitchBytes, (ULONG)Cmd->DstX, (ULONG)Cmd->DstY,
                            SrcMc, Cmd->SrcPitchBytes, (ULONG)Cmd->SrcX, (ULONG)Cmd->SrcY,
                            Width, Height, Bpp,
                            TRUE);
                        if (!NT_SUCCESS(Status))
                            goto Abort;
                        EmittedCopies++;
                    }
                }
                else
                {
                    Status = STATUS_INVALID_PARAMETER;
                    goto Abort;
                }
            }
        }

        Offset += RecordSize;
        ProcessedCmds++;
    }

    if (EmittedCopies == 0UL)
    {
        Ps4SdmaBatchAbort(&Batch);
        Wddm->Times.StallCause = Ps4WddmStallOther;
        *OutEngine = Ps4WddmEngineNone;
        *OutHwFence = 0ULL;
        *OutNextOffset = Offset;
        return STATUS_SUCCESS;
    }

    Ps4WddmTimesStartLocked(Wddm);
    Status = Ps4SdmaBatchCommit(&Batch, TRUE, OutHwFence);
    if (!NT_SUCCESS(Status))
        goto Abort;

    *OutEngine = Ps4WddmEngineSdma;
    *OutNextOffset = Offset;
    Wddm->LastSdmaFence = *OutHwFence;
    Wddm->Times.StallCause = ProcessedCmds < PS4_WDDM_MAX_3D_SDMA_CMDS_PER_BATCH ?
                             Ps4WddmStallEngine : Ps4WddmStallOther;
    Ps4WddmTimesSubmittedLocked(Wddm, FALSE, 0UL);
    Ps4WddmCommitEngineWaitLocked(Wddm, Ps4WddmEngineSdma, *OutHwFence);
    InterlockedIncrement64(&Wddm->HwSubmits);
    InterlockedAdd64(&Wddm->Hw3dSdmaCopies, (LONG64)EmittedCopies);
    return STATUS_SUCCESS;

Abort:
    Ps4SdmaBatchAbort(&Batch);
    return (Status == STATUS_BUFFER_TOO_SMALL) ? STATUS_DEVICE_BUSY : Status;
}

/*
 * Submit the IBs of the batch with one fence. The batch is empty afterwards in any case;
 * after a failure its records can be built again from StartOffset.
 */
static NTSTATUS
Ps4WddmSubmitGfxBatchLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Out_ PULONGLONG OutHwFence)
{
    PPS4_WDDM_GFX_BATCH Batch = &Wddm->GfxBatch;
    const ULONG Count = Batch->Count;
    NTSTATUS Status;
    ULONG i;

    Batch->Count = 0UL;
    Batch->LastCanOverlap = FALSE;
    KeMemoryBarrier();

    Ps4WddmTimesStartLocked(Wddm);
    Status = Ps4Gfx7SubmitIbsNonBlocking(Wddm->Gfx, Batch->Ibs, Count, Wddm->NextWait.McAddr,
                                         (ULONG)Wddm->NextWait.Fence, OutHwFence);
    if (!NT_SUCCESS(Status))
    {
        /* One of the IBs may have had the CLEAR_STATE. */
        if (Wddm->GfxBatchMode != PS4_WDDM_GFX_BATCH_OFF || Wddm->GfxEngineWait)
            InterlockedExchange(&Wddm->Gfx3d->WddmNeedsClearState, 1);
        return Status;
    }

    /* WDDM 3D IB modified GFX7 context/SH state; force ps4ogl's next draw to CLEAR_STATE + I$ flush */
    InterlockedExchange(&Wddm->Gfx3d->BaseStateInitialized, 0);

    for (i = 0; i < Count; ++i)
    {
        Wddm->GfxIbSlotFence[Wddm->GfxIbNextSlot] = *OutHwFence;
        Wddm->GfxIbNextSlot = (Wddm->GfxIbNextSlot + 1UL) % Wddm->GfxIbSlotCount;
    }
    Wddm->LastGfxFence = *OutHwFence;
    if (Wddm->ScanoutTrack != NULL)
        Ps4ScanoutTrackSubmit(Wddm->ScanoutTrack, *OutHwFence);
    Ps4WddmTimesSubmittedLocked(Wddm, TRUE, Count);
    Ps4WddmCommitEngineWaitLocked(Wddm, Ps4WddmEngineGfx, *OutHwFence);

    if (Batch->Draws + Batch->Dispatches != 0UL)
        InterlockedAdd64(&Wddm->HwGfx3dDraws, (LONG64)Batch->Draws + Batch->Dispatches);
    if (Batch->Clears != 0UL)
        InterlockedAdd64(&Wddm->HwGfx3dClears, (LONG64)Batch->Clears);
    if (Batch->Blts != 0UL)
        InterlockedAdd64(&Wddm->HwGfx3dBlts, (LONG64)Batch->Blts);
    if (Batch->Dispatches != 0UL)
        InterlockedAdd64(&Wddm->Gfx3d->ComputeCount, (LONG64)Batch->Dispatches);
    return STATUS_SUCCESS;
}

/* Add the IB of the record at Offset, which is in the slot behind those of the batch. */
static VOID
Ps4WddmAppendGfxBatchLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ ULONG Op,
    _In_ BOOLEAN Batchable,
    _In_ ULONG Offset,
    _Inout_ PULONG IbCpu,
    _In_ ULONGLONG IbMcAddr,
    _In_ ULONG IbDwords)
{
    PPS4_WDDM_GFX_BATCH Batch = &Wddm->GfxBatch;
    PPS4_GFX7_IB Ib = &Batch->Ibs[Batch->Count];

    if (Batch->Count == 0UL)
    {
        Batch->StartOffset = Offset;
        Batch->Draws = Batch->Clears = Batch->Blts = Batch->Dispatches = 0UL;
        Batch->LastCanOverlap = FALSE;
    }

    Ib->McAddr = IbMcAddr;
    Ib->Dwords = IbDwords;
    Ib->JoinsNext = FALSE;

    if (Batchable && Wddm->GfxBatchMode == PS4_WDDM_GFX_BATCH_FLUSHES)
    {
        BOOLEAN CanOverlap = Ps4Gfx3dGetDrawTargets(Cmd, &Batch->NextTargets);

        if (Batch->LastCanOverlap && CanOverlap &&
            RtlEqualMemory(&Batch->LastTargets, &Batch->NextTargets, sizeof(Batch->LastTargets)))
        {
            PPS4_GFX7_IB Previous = Ib - 1;

            Previous->JoinsNext = Ps4Gfx3dJoinDraws(Batch->LastIb, &Previous->Dwords, IbCpu, IbDwords);
        }
        else if (CanOverlap)
        {
            Batch->LastTargets = Batch->NextTargets;
        }
        Batch->LastCanOverlap = CanOverlap;
        Batch->LastIb = IbCpu;
    }

    if (Op == PS4_3D_OP_DRAW)
        Batch->Draws++;
    else if (Op == PS4_3D_OP_CLEAR_RTV || Op == PS4_3D_OP_CLEAR_DSV || Op == PS4_3D_OP_CLEAR_UAV)
        Batch->Clears++;
    else if (Op == PS4_3D_OP_DISPATCH)
        Batch->Dispatches++;
    else if (Op == PS4_3D_OP_BLT_CONVERT || Op == PS4_3D_OP_BLT_VOLUME_SLICE)
        Batch->Blts++;
    Batch->Count++;
}

/*
 * Emit a contiguous run of GFX7 3D commands (CLEAR_RTV, CLEAR_DSV, DRAW,
 * BLT_CONVERT) from a PS4_WDDM_3D_CMD stream onto GFX Ring 0 using the
 * dedicated circular GTT IB + descriptor-table pool.
 * Caller holds Wddm->Lock. Never blocks at DISPATCH_LEVEL.
 *
 * Every record has its own slot with its IB and tables. GfxBatchMode decides how many
 * consecutive plain records share a submission; without it, that is always one.
 */
static NTSTATUS
Ps4WddmTryEmit3dGfxRunLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ const UCHAR *DmaBase,
    _In_ ULONG StartOffset,
    _In_ ULONG EndOffset,
    _Out_ PS4_WDDM_ENGINE *OutEngine,
    _Out_ PULONGLONG OutHwFence,
    _Out_ PULONG OutNextOffset)
{
    ULONG Offset = StartOffset;
    ULONGLONG DoneGfx;
    ULONGLONG LastFence = 0ULL;
    PPS4_WDDM_GFX_BATCH Batch = &Wddm->GfxBatch;
    ULONG EmittedIbs = 0UL;
    ULONG Limit = 1UL;
    BOOLEAN SubmitNow = FALSE;
    NTSTATUS Status;

    *OutEngine = Ps4WddmEngineNone;
    *OutHwFence = 0ULL;
    *OutNextOffset = StartOffset;

    if (!Wddm->Gfx3dReady || Wddm->Gfx == NULL || Wddm->Gfx3d == NULL ||
        Wddm->GfxIbSlotCount == 0UL || Wddm->GfxIbPool.CpuVa == NULL)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    DoneGfx = Ps4Gfx7QueryCompletedFence(Wddm->Gfx, FALSE);
    Batch->Count = 0UL;

    /* An idle GPU gets the first record at once and the next ones in growing batches. */
    if (Wddm->GfxBatchMode != PS4_WDDM_GFX_BATCH_OFF && DoneGfx < Wddm->LastGfxFence)
        Limit = PS4_GFX7_MAX_BATCH_IBS;

    for (;;)
    {
        const BOOLEAN AtEnd = Offset > EndOffset - sizeof(PS4_WDDM_3D_CMD);

        if (Batch->Count != 0UL && (AtEnd || SubmitNow || Batch->Count >= Limit))
        {
            const ULONG Count = Batch->Count;
            ULONGLONG BatchFence = 0ULL;

            SubmitNow = FALSE;
            if (Count > 1UL &&
                InterlockedCompareExchange(&Wddm->Gfx3d->WddmNeedsClearState, 0, 0) != 0)
            {
                /* ps4ogl used the ring after a record of the batch was built, so its first
                 * record needs the CLEAR_STATE. Build that one again, and submit it alone. */
                Offset = Batch->StartOffset;
                Batch->Count = 0UL;
                Limit = 1UL;
                continue;
            }

            Status = Ps4WddmSubmitGfxBatchLocked(Wddm, &BatchFence);
            if (Status == STATUS_DEVICE_BUSY)
            {
                Wddm->Times.StallCause = Ps4WddmStallRing;
                Offset = Batch->StartOffset;
                if (EmittedIbs != 0UL)
                    break;
                return STATUS_DEVICE_BUSY;
            }
            if (!NT_SUCCESS(Status))
            {
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_3D: SubmitIbsNonBlocking count=%lu failed 0x%08lX\n",
                          Count, (ULONG)Status);
                return Status;
            }
            LastFence = BatchFence;
            EmittedIbs += Count;
            if (Wddm->GfxBatchMode != PS4_WDDM_GFX_BATCH_OFF)
                Limit = min(Limit * 2UL, PS4_GFX7_MAX_BATCH_IBS);
        }
        if (AtEnd)
            break;

        const PS4_WDDM_3D_CMD *Cmd = (const PS4_WDDM_3D_CMD *)(DmaBase + Offset);
        PS4_WDDM_3D_CMD LocalCmd;
        const PS4_WDDM_3D_CMD *BuildCmd = Cmd;
        BOOLEAN IsBoOp = FALSE;
        PS4_WDDM_3D_ADDRS Addrs;
        PS4_WDDM_3D_MRT Mrt;
        PS4_GFX7_MSAA_DRAW_PROBE Msaa;
        PS4_GFX7_MSAA_DEPTH MsaaDepth;
        ULONG RecordSize;
        ULONG SlotIdx;
        PUCHAR SlotCpu;
        ULONGLONG SlotMc;
        ULONGLONG IbMcAddr = 0ULL;
        ULONG IbDwords = 0UL;
        BOOLEAN Batchable;

        if (Cmd->Magic != PS4_WDDM_3D_CMD_MAGIC ||
            !PS4_WDDM_3D_CMD_VALID_VERSION(Cmd) ||
            (RecordSize = Ps4WddmRecordSize(Cmd, EndOffset - Offset)) == 0UL ||
            !Ps4WddmValidExtLayout(Cmd))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Fail;
        }
        if (Ps4WddmHasExtSrvs(Cmd) && !Wddm->Gfx3d->ExperimentalSrvExtEnabled)
        {
            Status = STATUS_NOT_SUPPORTED;
            goto Fail;
        }

        /* Submit the batch before a record that is no part of it, and before a build that
         * would take the CLEAR_STATE from its first record. */
        Batchable = Wddm->GfxBatchMode != PS4_WDDM_GFX_BATCH_OFF && Ps4Gfx3dIsPlainRecord(Cmd);
        if (Batch->Count != 0UL &&
            (!Batchable || InterlockedCompareExchange(&Wddm->Gfx3d->WddmNeedsClearState, 0, 0) != 0))
        {
            SubmitNow = TRUE;
            continue;
        }

        if (Ps4WddmRecordEngine(Wddm, Cmd) != Ps4WddmEngineGfx)
        {
            Wddm->Times.StallCause = EmittedIbs != 0UL ? Ps4WddmStallEngine : Ps4WddmStallOther;
            break;
        }

        /* The append IB reads the cursor written by an earlier IB. Do not
         * issue that read until the previous GFX end-of-pipe write retires. */
        BOOLEAN NeedsPreviousGfx =
              (PS4_WDDM_3D_CMD_HAS_SO(Cmd) &&
              (((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO) &&
                Cmd->So.OffsetBytes == PS4_3D_SO_APPEND) ||
               ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) ==
                 PS4_WDDM_3D_CMD_VERSION_SO_SLOTS) &&
                Ps4WddmSoHasAppend(Cmd)) ||
               (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) &&
                Ps4WddmSoHasAppend(Cmd)))) ||
             PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd);
        if (NeedsPreviousGfx && DoneGfx < Wddm->LastGfxFence)
        {
            DoneGfx = Ps4Gfx7QueryCompletedFence(Wddm->Gfx, FALSE);
            if (DoneGfx < Wddm->LastGfxFence)
            {
                Wddm->Times.StallCause = Ps4WddmStallStream;
                if (EmittedIbs != 0UL)
                    break;
                return STATUS_DEVICE_BUSY;
            }
        }

        /* Ensure the next circular IB+descriptor slot is no longer read by GPU */
        SlotIdx = (Wddm->GfxIbNextSlot + Batch->Count) % Wddm->GfxIbSlotCount;
        if (Wddm->GfxIbSlotFence[SlotIdx] != 0ULL &&
            DoneGfx < Wddm->GfxIbSlotFence[SlotIdx])
        {
            DoneGfx = Ps4Gfx7QueryCompletedFence(Wddm->Gfx, FALSE);
            if (DoneGfx < Wddm->GfxIbSlotFence[SlotIdx])
            {
                if (Batch->Count != 0UL)
                {
                    SubmitNow = TRUE;
                    continue;
                }
                Wddm->Times.StallCause = Ps4WddmStallSlots;
                if (EmittedIbs != 0UL)
                    break;
                return STATUS_DEVICE_BUSY;
            }
        }

        if (Cmd->Op == PS4_3D_OP_BO_CLEAR_RTV ||
            Cmd->Op == PS4_3D_OP_BO_CLEAR_DSV ||
            Cmd->Op == PS4_3D_OP_BO_PROG_DRAW)
        {
            IsBoOp = TRUE;
            LocalCmd = *Cmd;
            if (Cmd->Op == PS4_3D_OP_BO_CLEAR_RTV)
                LocalCmd.Op = PS4_3D_OP_CLEAR_RTV;
            else if (Cmd->Op == PS4_3D_OP_BO_CLEAR_DSV)
                LocalCmd.Op = PS4_3D_OP_CLEAR_DSV;
            else
                LocalCmd.Op = PS4_3D_OP_DRAW;
            BuildCmd = &LocalCmd;
            Ps4WddmCopyDirectBo3dAddrs(&LocalCmd, &Addrs);
            if (Wddm->ScanoutTrack != NULL)
                Ps4ScanoutTrackUseAll(Wddm->ScanoutTrack);
        }
        else if (!Ps4WddmTranslate3dAddrs(Wddm, Cmd, &Addrs, &Mrt, &Msaa, &MsaaDepth))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_3D: address translation failed for op=%lu\n", Cmd->Op);
            Status = STATUS_INVALID_ADDRESS;
            goto Fail;
        }

        SlotCpu = (PUCHAR)Wddm->GfxIbPool.CpuVa + ((SIZE_T)SlotIdx * PS4_WDDM_GFX_IB_SLOT_SIZE);
        SlotMc  = Wddm->GfxIbPool.GpuMcAddr + ((ULONGLONG)SlotIdx * PS4_WDDM_GFX_IB_SLOT_SIZE);

        Status = Ps4Gfx3dBuildWddmCmdIb(
            Wddm->Gfx3d,
            BuildCmd,
            &Addrs,
            Cmd->Op == PS4_3D_OP_DRAW,
            SlotCpu,
            SlotMc,
            PS4_WDDM_GFX_IB_SLOT_SIZE,
            &IbMcAddr,
            &IbDwords);
        if (!NT_SUCCESS(Status))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_3D: BuildWddmCmdIb op=%lu failed 0x%08lX\n",
                      Cmd->Op, (ULONG)Status);
            goto Fail;
        }

        if (IbDwords == 0UL)
        {
            /* Valid no-op (empty scissor, zero vertex count, etc.) */
            Offset += RecordSize;
            continue;
        }

        if (Ps4WddmHasExtSrvs(Cmd) || Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_PS_UAV))
        {
            Status = Ps4WddmBuildExtSrvTables(Wddm, Cmd, SlotCpu);
            if (!NT_SUCCESS(Status))
            {
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_3D: extended tables op=%lu failed 0x%08lX\n",
                          Cmd->Op, (ULONG)Status);
                goto Fail;
            }
        }

        Ps4WddmAppendGfxBatchLocked(Wddm, Cmd, BuildCmd->Op, Batchable, Offset,
                                    (PULONG)(SlotCpu + (SIZE_T)(IbMcAddr - SlotMc)), IbMcAddr, IbDwords);
        SubmitNow = !Batchable;

        if (BuildCmd->Op == PS4_3D_OP_DRAW)
        {
            if (IsBoOp)
            {
                if (InterlockedCompareExchange(&Wddm->LoggedFirstBoGfx3dDraw, 1, 0) == 0)
                {
                    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: WDDM BO GFX7 programmable 3D draw ACTIVE (rtv=%lux%lu fmt=%lu topo=%lu cnt=%lu)\n",
                              BuildCmd->RtvWidth, BuildCmd->RtvHeight, BuildCmd->RtvFormat,
                              BuildCmd->Topology, BuildCmd->VertexOrIndexCount);
                }
            }
            else if (InterlockedCompareExchange(&Wddm->LoggedFirstGfx3dDraw, 1, 0) == 0)
            {
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: WDDM GFX7 programmable 3D draw ACTIVE (rtv=%lux%lu fmt=%lu topo=%lu cnt=%lu)\n",
                          BuildCmd->RtvWidth, BuildCmd->RtvHeight, BuildCmd->RtvFormat,
                      BuildCmd->Topology, BuildCmd->VertexOrIndexCount);
            }
        }

        Offset += RecordSize;
    }

    *OutNextOffset = Offset;
    if (EmittedIbs != 0UL)
    {
        *OutEngine = Ps4WddmEngineGfx;
        *OutHwFence = LastFence;
        InterlockedIncrement64(&Wddm->HwGfx3dSubmits);
    }

    return STATUS_SUCCESS;

Fail:
    /* The records in front of the bad one still run. */
    if (Batch->Count != 0UL)
        (VOID)Ps4WddmSubmitGfxBatchLocked(Wddm, &LastFence);
    return Status;
}

/*
 * Pass 2: emit a validated hardware-capable DMA buffer (NullRendering,
 * SOFTGPU_CMD_MAGIC 2D sDMA0 stream, or PS4_WDDM_3D_CMD_MAGIC GFX7/sDMA0
 * programmable 3D stream) onto hardware.
 *
 * RequiredEngine enforces strict FIFO cross-engine barriers: if another engine
 * is currently in flight on Node 0 and this buffer needs a different engine,
 * returns STATUS_DEVICE_BUSY so the slot stays QueuedHw until prior engine
 * work retires. With GfxEngineWait the submission waits on its ring instead.
 *
 * Returns:
 *   STATUS_SUCCESS          -> committed onto hardware (OutEngine, OutHwFence, OutNextOffset valid)
 *   STATUS_DEVICE_BUSY      -> ring/IB pool full OR cross-engine barrier active
 *   STATUS_NOT_SUPPORTED    -> not hardware-capable (defer to SoftGpu DPC)
 */
static BOOLEAN
Ps4WddmProbeIsPs43dDma(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ PHYSICAL_ADDRESS DmaPhys,
    _In_opt_ const UCHAR *DmaVa,
    _In_ ULONG StartOffset,
    _In_ ULONG EndOffset,
    _In_ BOOLEAN NullRendering)
{
    const UCHAR *DmaBase = NULL;
    BOOLEAN MappedIo = FALSE;
    BOOLEAN IsPs43d = FALSE;

    if (NullRendering || EndOffset < StartOffset ||
        (EndOffset - StartOffset) < sizeof(ULONG))
    {
        return FALSE;
    }

    EndOffset = StartOffset + sizeof(ULONG);
    if (!Ps4WddmMapDmaBuffer(Wddm, DmaPhys, DmaVa, StartOffset, EndOffset, &DmaBase, &MappedIo))
        return FALSE;

    IsPs43d = (*(const ULONG *)(DmaBase + StartOffset) == PS4_WDDM_3D_CMD_MAGIC);
    Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);
    return IsPs43d;
}

static NTSTATUS
Ps4WddmTryEmitHwDma(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ PHYSICAL_ADDRESS DmaPhys,
    _In_opt_ const UCHAR *DmaVa,
    _In_ ULONG StartOffset,
    _In_ ULONG EndOffset,
    _In_ BOOLEAN NullRendering,
    _In_ PS4_WDDM_ENGINE RequiredEngine,
    _Out_ PS4_WDDM_ENGINE *OutEngine,
    _Out_ PULONGLONG OutHwFence,
    _Out_ PULONG OutNextOffset,
    _Out_opt_ PBOOLEAN OutIsPs43d)
{
    PS4_SDMA_BATCH Batch;
    const UCHAR *DmaBase = NULL;
    BOOLEAN MappedIo = FALSE;
    ULONG TotalFillRows = 0;
    ULONG Magic;
    ULONG Offset;
    ULONG BatchBlts = 0, BatchOverlapBlts = 0;
    ULONG BatchFills = 0, BatchLinearFills = 0, BatchNops = 0;
    NTSTATUS Status;

    *OutEngine = Ps4WddmEngineNone;
    *OutHwFence = 0;
    *OutNextOffset = EndOffset;
    /* A stall that names no other cause is a ring without room. */
    Wddm->Times.StallCause = Ps4WddmStallRing;
    if (OutIsPs43d != NULL)
        *OutIsPs43d = FALSE;

    if (NullRendering)
    {
        Status = Ps4WddmPrepareEngineLocked(Wddm, Ps4WddmEngineSdma, RequiredEngine);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = Ps4WddmBeginSdmaBatchLocked(Wddm, &Batch);
        if (!NT_SUCCESS(Status))
            return Status;

        Ps4WddmTimesStartLocked(Wddm);
        Status = Ps4SdmaBatchCommit(&Batch, TRUE, OutHwFence);
        if (!NT_SUCCESS(Status))
        {
            Ps4SdmaBatchAbort(&Batch);
            return Status;
        }

        *OutEngine = Ps4WddmEngineSdma;
        Wddm->LastSdmaFence = *OutHwFence;
        Ps4WddmTimesSubmittedLocked(Wddm, FALSE, 0UL);
        Ps4WddmCommitEngineWaitLocked(Wddm, Ps4WddmEngineSdma, *OutHwFence);
        InterlockedIncrement64(&Wddm->HwSubmits);
        InterlockedIncrement64(&Wddm->HwNops);
        return STATUS_SUCCESS;
    }

    if (EndOffset < StartOffset || (EndOffset - StartOffset) < sizeof(ULONG))
        return STATUS_NOT_SUPPORTED;

    if (!Ps4WddmMapDmaBuffer(Wddm, DmaPhys, DmaVa, StartOffset, EndOffset, &DmaBase, &MappedIo))
        return STATUS_NOT_SUPPORTED;

    Magic = *(const ULONG *)(DmaBase + StartOffset);

    /* ---- PS4 WDDM Programmable 3D Command Stream (GFX7 + sDMA0) ---- */
    if (Magic == PS4_WDDM_3D_CMD_MAGIC)
    {
        const PS4_WDDM_3D_CMD *FirstCmd;
        PS4_WDDM_ENGINE WantEngine;

        if (OutIsPs43d != NULL)
            *OutIsPs43d = TRUE;

        if ((EndOffset - StartOffset) < sizeof(PS4_WDDM_3D_CMD))
        {
            Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);
            return STATUS_INVALID_PARAMETER;
        }

        FirstCmd = (const PS4_WDDM_3D_CMD *)(DmaBase + StartOffset);
        if (!PS4_WDDM_3D_CMD_VALID_VERSION(FirstCmd) ||
            Ps4WddmRecordSize(FirstCmd, EndOffset - StartOffset) == 0UL)
        {
            Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);
            return STATUS_INVALID_PARAMETER;
        }

        WantEngine = Ps4WddmRecordEngine(Wddm, FirstCmd);
        if (WantEngine == Ps4WddmEngineNone)
        {
            Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);
            return STATUS_INVALID_PARAMETER;
        }

        /* Enforce strict FIFO cross-engine barrier on Node 0 */
        Status = Ps4WddmPrepareEngineLocked(Wddm, WantEngine, RequiredEngine);
        if (!NT_SUCCESS(Status))
        {
            Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);
            return Status;
        }

        if (WantEngine == Ps4WddmEngineSdma)
        {
            Status = Ps4WddmTryEmit3dSdmaRunLocked(
                Wddm, DmaBase, StartOffset, EndOffset,
                OutEngine, OutHwFence, OutNextOffset);
        }
        else
        {
            Status = Ps4WddmTryEmit3dGfxRunLocked(
                Wddm, DmaBase, StartOffset, EndOffset,
                OutEngine, OutHwFence, OutNextOffset);
        }

        Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);
        return Status;
    }

    /* ---- Legacy SOFTGPU_CMD_MAGIC 2D / Paging Stream (sDMA0) ---- */
    if (!Ps4WddmCanRunOnHardware(Wddm, DmaBase, StartOffset, EndOffset, &TotalFillRows))
    {
        Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);
        return STATUS_NOT_SUPPORTED;
    }

    Status = Ps4WddmPrepareEngineLocked(Wddm, Ps4WddmEngineSdma, RequiredEngine);
    if (!NT_SUCCESS(Status))
    {
        Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);
        return Status;
    }

    Status = Ps4WddmBeginSdmaBatchLocked(Wddm, &Batch);
    if (!NT_SUCCESS(Status))
    {
        Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);
        return Status;
    }

    Offset = StartOffset;
    while (Offset < EndOffset)
    {
        const SOFTGPU_CMD *Cmd = (const SOFTGPU_CMD *)(DmaBase + Offset);

        switch (Cmd->Op)
        {
            case SOFTGPU_CMD_OP_NOP:
                BatchNops++;
                break;

            case SOFTGPU_CMD_OP_BLT:
            {
                ULONGLONG SrcMc, DstMc;
                SIZE_T SrcSlabOff, DstSlabOff;
                SIZE_T SrcRectOff, SrcRowBytes, SrcSpan;
                SIZE_T DstRectOff, DstRowBytes, DstSpan;
                ULONGLONG SrcStart, SrcEnd, DstStart, DstEnd;
                ULONG Width = (ULONG)(Cmd->DstRect.right - Cmd->DstRect.left);
                ULONG Height = (ULONG)(Cmd->DstRect.bottom - Cmd->DstRect.top);

                if (!Ps4WddmDmaTranslateSlabAddr(
                        Wddm, Cmd->SrcAddress, SOFTGPU_DISPLAY_BYTES_PER_PIXEL,
                        &SrcMc, &SrcSlabOff) ||
                    !Ps4WddmDmaTranslateSlabAddr(
                        Wddm, Cmd->DstAddress, SOFTGPU_DISPLAY_BYTES_PER_PIXEL,
                        &DstMc, &DstSlabOff))
                {
                    Status = STATUS_NOT_SUPPORTED;
                    goto Abort;
                }

                if (!NT_SUCCESS(SoftGpu2dRectRange(Wddm->SlabSize - SrcSlabOff, Cmd->SrcPitch,
                                                   &Cmd->SrcRect, &SrcRectOff, &SrcRowBytes, &SrcSpan)) ||
                    !NT_SUCCESS(SoftGpu2dRectRange(Wddm->SlabSize - DstSlabOff, Cmd->DstPitch,
                                                   &Cmd->DstRect, &DstRectOff, &DstRowBytes, &DstSpan)))
                {
                    Status = STATUS_NOT_SUPPORTED;
                    goto Abort;
                }

                SrcStart = (ULONGLONG)SrcSlabOff + SrcRectOff;
                SrcEnd = SrcStart + SrcSpan;
                DstStart = (ULONGLONG)DstSlabOff + DstRectOff;
                DstEnd = DstStart + DstSpan;

                if (SrcStart < DstEnd && DstStart < SrcEnd)
                {
                    /* Overlapping same-surface BLT: bounce through VRAM */
                    Status = Ps4WddmEmitOverlapBltBpp(
                        Wddm, &Batch,
                        SrcMc, Cmd->SrcPitch,
                        (ULONG)Cmd->SrcRect.left, (ULONG)Cmd->SrcRect.top,
                        DstMc, Cmd->DstPitch,
                        (ULONG)Cmd->DstRect.left, (ULONG)Cmd->DstRect.top,
                        Width, Height, SOFTGPU_DISPLAY_BYTES_PER_PIXEL,
                        (DstStart > SrcStart) ? TRUE : FALSE);
                    if (!NT_SUCCESS(Status))
                        goto Abort;
                    BatchOverlapBlts++;
                }
                else
                {
                    Status = Ps4SdmaBatchCopy2D(
                        &Batch,
                        DstMc, Cmd->DstPitch,
                        (ULONG)Cmd->DstRect.left, (ULONG)Cmd->DstRect.top,
                        SrcMc, Cmd->SrcPitch,
                        (ULONG)Cmd->SrcRect.left, (ULONG)Cmd->SrcRect.top,
                        Width, Height, SOFTGPU_DISPLAY_BYTES_PER_PIXEL,
                        TRUE);
                    if (!NT_SUCCESS(Status))
                        goto Abort;
                    BatchBlts++;
                }
                break;
            }

            case SOFTGPU_CMD_OP_FILL:
            {
                ULONGLONG DstMc;
                ULONG Width = (ULONG)(Cmd->DstRect.right - Cmd->DstRect.left);
                ULONG Height = (ULONG)(Cmd->DstRect.bottom - Cmd->DstRect.top);

                if (!Ps4WddmDmaTranslateSlabAddr(
                        Wddm, Cmd->DstAddress, SOFTGPU_DISPLAY_BYTES_PER_PIXEL,
                        &DstMc, NULL))
                {
                    Status = STATUS_NOT_SUPPORTED;
                    goto Abort;
                }

                Status = Ps4SdmaBatchFill2D(
                    &Batch,
                    DstMc, Cmd->DstPitch,
                    (ULONG)Cmd->DstRect.left, (ULONG)Cmd->DstRect.top,
                    Width, Height,
                    Cmd->Color,
                    TRUE);
                if (!NT_SUCCESS(Status))
                    goto Abort;
                BatchFills++;
                break;
            }

            case SOFTGPU_CMD_OP_FILL_LINEAR:
            {
                ULONGLONG DstMc;

                if (!Ps4WddmTranslateResourceAddr(Wddm, Cmd->SlabAddress, Cmd->ByteCount, &DstMc))
                {
                    Status = STATUS_NOT_SUPPORTED;
                    goto Abort;
                }

                Status = Ps4SdmaBatchFillLinear(
                    &Batch,
                    DstMc,
                    Cmd->Color,
                    Cmd->ByteCount,
                    TRUE);
                if (!NT_SUCCESS(Status))
                    goto Abort;
                BatchLinearFills++;
                break;
            }

            default:
                Status = STATUS_NOT_SUPPORTED;
                goto Abort;
        }

        Offset += Cmd->Size;
    }

    Ps4WddmTimesStartLocked(Wddm);
    Status = Ps4SdmaBatchCommit(&Batch, TRUE, OutHwFence);
    if (!NT_SUCCESS(Status))
        goto Abort;

    Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);

    *OutEngine = Ps4WddmEngineSdma;
    *OutNextOffset = EndOffset;
    Wddm->LastSdmaFence = *OutHwFence;
    Ps4WddmTimesSubmittedLocked(Wddm, FALSE, 0UL);
    Ps4WddmCommitEngineWaitLocked(Wddm, Ps4WddmEngineSdma, *OutHwFence);

    InterlockedIncrement64(&Wddm->HwSubmits);
    if (BatchBlts != 0)
        InterlockedAdd64(&Wddm->HwBlts, (LONG64)BatchBlts);
    if (BatchOverlapBlts != 0)
        InterlockedAdd64(&Wddm->HwOverlapBlts, (LONG64)BatchOverlapBlts);
    if (BatchFills != 0)
        InterlockedAdd64(&Wddm->HwFills, (LONG64)BatchFills);
    if (BatchLinearFills != 0)
        InterlockedAdd64(&Wddm->HwLinearFills, (LONG64)BatchLinearFills);
    if (BatchNops != 0)
        InterlockedAdd64(&Wddm->HwNops, (LONG64)BatchNops);

    return STATUS_SUCCESS;

Abort:
    Ps4SdmaBatchAbort(&Batch);
    Ps4WddmUnmapDmaBuffer(DmaBase, StartOffset, EndOffset, MappedIo);
    if (Status == STATUS_BUFFER_TOO_SMALL)
        return STATUS_NOT_SUPPORTED;
    return Status;
}

static BOOLEAN
NTAPI
Ps4WddmNotifyFenceSynchronized(
    _In_ PVOID SynchronizeContext)
{
    PPS4_WDDM_NOTIFY_CTX Ctx = (PPS4_WDDM_NOTIFY_CTX)SynchronizeContext;
    PSOFTGPU_DEVICE Device = Ctx->Device;
    PSOFTGPU_ENGINE Engine = &Device->Engines[SOFTGPU_NODE_3D];
    ULONG Fence = Ctx->FenceId;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA NotifyData;

    RtlZeroMemory(&NotifyData, sizeof(NotifyData));
    if (!NT_SUCCESS(Ctx->Status))
    {
        NotifyData.InterruptType = DXGK_INTERRUPT_DMA_FAULTED;
        NotifyData.DmaFaulted.FaultedFenceId = Fence;
        NotifyData.DmaFaulted.Status = Ctx->Status;
        NotifyData.DmaFaulted.NodeOrdinal = SOFTGPU_NODE_3D;
        NotifyData.DmaFaulted.EngineOrdinal = 0;
        Device->DxgkInterface.DxgkCbNotifyInterrupt(
            Device->DxgkInterface.DeviceHandle,
            &NotifyData);
        return TRUE;
    }

    if (Engine->NotifiedFence != 0 &&
        (LONG)(Fence - Engine->NotifiedFence) <= 0)
    {
        return TRUE;
    }

    if (Engine->CompletedFence == 0 ||
        (LONG)(Fence - Engine->CompletedFence) > 0)
    {
        Engine->CompletedFence = Fence;
    }
    Engine->NotifiedFence = Fence;

    NotifyData.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
    NotifyData.DmaCompleted.SubmissionFenceId = Fence;
    NotifyData.DmaCompleted.NodeOrdinal = SOFTGPU_NODE_3D;
    NotifyData.DmaCompleted.EngineOrdinal = 0;

    Device->DxgkInterface.DxgkCbNotifyInterrupt(
        Device->DxgkInterface.DeviceHandle,
        &NotifyData);
    return TRUE;
}

/*
 * Publish monotonic Node-0 DMA completion to dxgkrnl.
 * Caller holds Device->FenceLock -> Wddm->Lock.
 * Uses DxgkCbSynchronizeExecution when an interrupt object is connected,
 * matching MSDN WDDM ISR/DPC contract; falls back to direct notification if
 * the adapter runs without a connected interrupt line.
 */
static BOOLEAN
Ps4WddmNotifyFenceLocked(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ ULONG FenceId,
    _In_ NTSTATUS FenceStatus)
{
    PS4_WDDM_NOTIFY_CTX Ctx;
    BOOLEAN Published = FALSE;
    NTSTATUS Status;

    if (Device->DxgkInterface.DxgkCbNotifyInterrupt == NULL)
        return FALSE;

    Ctx.Device = Device;
    Ctx.FenceId = FenceId;
    Ctx.Status = FenceStatus;

    if (Device->DxgkInterface.DxgkCbSynchronizeExecution != NULL)
    {
        Status = Device->DxgkInterface.DxgkCbSynchronizeExecution(
            Device->DxgkInterface.DeviceHandle,
            Ps4WddmNotifyFenceSynchronized,
            &Ctx,
            0,
            &Published);
        if (NT_SUCCESS(Status))
            return Published;

        /* If no interrupt object is registered, fall back directly */
        if (Status != STATUS_UNSUCCESSFUL)
            return FALSE;
    }

    return Ps4WddmNotifyFenceSynchronized(&Ctx);
}

static BOOLEAN
Ps4WddmNotifyRetireLocked(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ ULONG FenceId)
{
    return Ps4WddmNotifyFenceLocked(Device, FenceId, STATUS_SUCCESS);
}

static BOOLEAN NTAPI
Ps4WddmNotifyPreemptionSynchronized(
    _In_ PVOID SynchronizeContext)
{
    const PS4_WDDM_PREEMPT_NOTIFY_CTX *Ctx =
        (const PS4_WDDM_PREEMPT_NOTIFY_CTX *)SynchronizeContext;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA NotifyData;

    RtlZeroMemory(&NotifyData, sizeof(NotifyData));
    NotifyData.InterruptType = DXGK_INTERRUPT_DMA_PREEMPTED;
    NotifyData.DmaPreempted.PreemptionFenceId = Ctx->PreemptionFenceId;
    NotifyData.DmaPreempted.LastCompletedFenceId = Ctx->LastCompletedFenceId;
    NotifyData.DmaPreempted.NodeOrdinal = SOFTGPU_NODE_3D;
    NotifyData.DmaPreempted.EngineOrdinal = 0;
    Ctx->Device->DxgkInterface.DxgkCbNotifyInterrupt(
        Ctx->Device->DxgkInterface.DeviceHandle,
        &NotifyData);
    return TRUE;
}

static BOOLEAN
Ps4WddmNotifyPreemption(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ ULONG PreemptionFenceId,
    _In_ ULONG LastCompletedFenceId)
{
    PS4_WDDM_PREEMPT_NOTIFY_CTX Ctx;
    BOOLEAN Published = FALSE;
    NTSTATUS Status;

    if (Device->DxgkInterface.DxgkCbNotifyInterrupt == NULL)
        return FALSE;

    Ctx.Device = Device;
    Ctx.PreemptionFenceId = PreemptionFenceId;
    Ctx.LastCompletedFenceId = LastCompletedFenceId;
    if (Device->DxgkInterface.DxgkCbSynchronizeExecution != NULL)
    {
        Status = Device->DxgkInterface.DxgkCbSynchronizeExecution(
            Device->DxgkInterface.DeviceHandle,
            Ps4WddmNotifyPreemptionSynchronized,
            &Ctx,
            0,
            &Published);
        if (NT_SUCCESS(Status))
            return Published;
        if (Status != STATUS_UNSUCCESSFUL)
            return FALSE;
    }
    return Ps4WddmNotifyPreemptionSynchronized(&Ctx);
}

static VOID
Ps4WddmFailLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONG FenceId,
    _In_ NTSTATUS Status)
{
    ASSERT(FenceId != 0 && !NT_SUCCESS(Status));
    ASSERT(Wddm->FaultedFence == 0);

    Wddm->FaultedFence = FenceId;
    Wddm->FaultStatus = Status;
    InterlockedIncrement64(&Wddm->DmaFaults);
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: fence %lu faulted with status 0x%08lx\n",
              FenceId, (ULONG)Status);
}

static BOOLEAN
Ps4WddmTransitionSlotLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4_WDDM_PENDING_SLOT Slot,
    _In_ ULONG FenceId,
    _In_ PS4_WDDM_SLOT_STATE Next)
{
    PS4_WDDM_SLOT_STATE Current = Slot->State;

    if (Ps4WddmSetSlotState(&Slot->State, Next))
        return TRUE;

    ASSERT(FALSE);
    Ps4GpuLog(Ps4GpuLogError,
              "ps4gpu: WDDM_DMA: invalid slot transition %lu -> %lu for fence %lu\n",
              (ULONG)Current, (ULONG)Next, FenceId);
    if (Wddm->FaultedFence == 0)
        Ps4WddmFailLocked(Wddm, FenceId, STATUS_INVALID_DEVICE_STATE);
    return FALSE;
}

static BOOLEAN
Ps4WddmFailOnGartQuarantineLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONG FenceId)
{
    if (Wddm->FaultedFence != 0 || Wddm->Gmc == NULL ||
        !Wddm->Gmc->GartMdlInvalidationFailed)
        return FALSE;

    Ps4WddmFailLocked(Wddm, FenceId, STATUS_DEVICE_NOT_READY);
    return TRUE;
}

static BOOLEAN
Ps4WddmSoftGpuEngineBusyLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ const SOFTGPU_DEVICE *Device)
{
    const SOFTGPU_ENGINE *Engine = &Device->Engines[SOFTGPU_NODE_3D];

    if (Engine->SubmitRingHead != Engine->SubmitRingTail ||
        Engine->EngineActive != 0)
    {
        return TRUE;
    }

    if (Wddm->SwHandoffActive)
    {
        if (Engine->NotifiedFence != 0 &&
            (LONG)(Wddm->SwHandoffFence - Engine->NotifiedFence) <= 0)
        {
            Wddm->SwHandoffActive = FALSE;
        }
        else
        {
            return TRUE;
        }
    }

    return FALSE;
}

static BOOLEAN
Ps4WddmEnqueueToSoftGpuLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const PS4_WDDM_PENDING_SLOT *Slot)
{
    PSOFTGPU_ENGINE Engine = &Device->Engines[SOFTGPU_NODE_3D];
    PSOFTGPU_SUBMIT Entry;

    if (Engine->SubmitRingTail - Engine->SubmitRingHead >= SOFTGPU_SUBMIT_RING_SIZE)
        return FALSE;

    Entry = &Engine->SubmitRing[Engine->SubmitRingTail % SOFTGPU_SUBMIT_RING_SIZE];
    RtlZeroMemory(Entry, sizeof(*Entry));
    Entry->VirtualAddressing = Slot->VirtualAddressing;
    if (Entry->VirtualAddressing)
        Entry->DmaGpuVa = Slot->DmaGpuVa;
    else
        Entry->DmaPhys = Slot->DmaPhys;
    Entry->StartOffset = Slot->StartOffset;
    Entry->EndOffset = Slot->EndOffset;
    Entry->Fence = Slot->WddmFenceId;
    Entry->NullRendering = Slot->NullRendering;
    Entry->DxgkProcessHandle = Slot->DxgkProcessHandle;
    SoftGpuGpuVaRootSnapshot(&Slot->Root, &Entry->Root);
    Engine->SubmitRingTail++;

    Wddm->SwHandoffActive = TRUE;
    Wddm->SwHandoffFence = Slot->WddmFenceId;

    KeInsertQueueDpc(&Engine->DpcObject, NULL, NULL);
    return TRUE;
}

static VOID
Ps4WddmSnapshotSubmissionOwner(
    _Out_ PPS4_WDDM_PENDING_SLOT Slot,
    _In_opt_ PSOFTGPU_PROCESS Process)
{
    if (Process == NULL || Process->Magic != SOFTGPU_PROCESS_MAGIC)
        return;

    SoftGpuGpuVaSubmissionSnapshot(
        &Process->Root,
        Process->hDxgkProcess,
        &Slot->Root,
        &Slot->DxgkProcessHandle);
}

static BOOLEAN
Ps4WddmSlotHwDone(
    _In_ const PS4_WDDM_PENDING_SLOT *Slot,
    _In_ ULONGLONG DoneSdma,
    _In_ ULONGLONG DoneGfx)
{
    if (Slot->State != Ps4WddmSlotHwInFlight)
        return FALSE;

    switch (Slot->Engine)
    {
        case Ps4WddmEngineNone:
            return TRUE;

        case Ps4WddmEngineSdma:
            return (DoneSdma >= Slot->HwFence);

        case Ps4WddmEngineGfx:
            return (DoneGfx >= Slot->HwFence);

        default:
            return FALSE;
    }
}

static BOOLEAN
Ps4WddmGetPipelineStateLocked(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _Out_ PS4_WDDM_ENGINE *OutActiveEngine)
{
    ULONG Scan;
    PS4_WDDM_ENGINE Active = Ps4WddmEngineNone;

    *OutActiveEngine = Ps4WddmEngineNone;

    for (Scan = Wddm->PendingHead; Scan != Wddm->PendingTail; Scan++)
    {
        const PS4_WDDM_PENDING_SLOT *Slot =
            &Wddm->PendingRing[Scan % PS4_WDDM_PENDING_RING_SIZE];

        if (Slot->State != Ps4WddmSlotHwInFlight ||
            Slot->NextOffset < Slot->EndOffset)
        {
            return FALSE;
        }

        if (Slot->Engine != Ps4WddmEngineNone)
        {
            if (Active == Ps4WddmEngineNone)
                Active = Slot->Engine;
            else if (Active != Slot->Engine && !Wddm->GfxEngineWait)
                return FALSE;
        }
    }

    *OutActiveEngine = Active;
    return TRUE;
}

static ULONG
Ps4WddmReclaimCompletedHeadLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device)
{
    ULONGLONG DoneSdma = Ps4SdmaQueryCompletedFence(Wddm->Sdma);
    ULONGLONG DoneGfx = (Wddm->Gfx != NULL && Wddm->Gfx->Initialized)
        ? Ps4Gfx7QueryCompletedFence(Wddm->Gfx, FALSE)
        : 0ULL;
    BOOLEAN HaveRetired = FALSE;
    ULONG LastRetiredFence = 0;
    ULONG Scan = Wddm->PendingHead;
    ULONG Reclaimed = 0;

    while (Scan != Wddm->PendingTail)
    {
        PPS4_WDDM_PENDING_SLOT Head =
            &Wddm->PendingRing[Scan % PS4_WDDM_PENDING_RING_SIZE];
        if (!Ps4WddmSlotHwDone(Head, DoneSdma, DoneGfx) ||
            Head->NextOffset < Head->EndOffset)
        {
            break;
        }
        HaveRetired = TRUE;
        LastRetiredFence = Head->WddmFenceId;
        Scan++;
    }

    if (!HaveRetired)
        return 0;

    if (!Ps4WddmNotifyRetireLocked(Device, LastRetiredFence))
        return 0;

    while (Wddm->PendingHead != Scan)
    {
        PPS4_WDDM_PENDING_SLOT Slot =
            &Wddm->PendingRing[Wddm->PendingHead %
                               PS4_WDDM_PENDING_RING_SIZE];
        if (!Ps4WddmTransitionSlotLocked(
                Wddm, Slot, Slot->WddmFenceId, Ps4WddmSlotFree))
            return Reclaimed;
        Ps4WddmReleaseVirtualDmaCopyLocked(Slot);
        *Ps4WddmSlotIsPs43dPtr(Wddm, Wddm->PendingHead) = FALSE;
        Wddm->PendingHead++;
        Reclaimed++;
    }

    InterlockedExchange(&Wddm->PendingNotifyDpc, 1);
    if (Device->DxgkInterface.DxgkCbQueueDpc != NULL)
        Device->DxgkInterface.DxgkCbQueueDpc(Device->DxgkInterface.DeviceHandle);

    return Reclaimed;
}

NTSTATUS
Ps4WddmDmaInit(
    _Out_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ PSOFTGPU_DEVICE Device,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_opt_ PPS4_GFX7_STATE Gfx,
    _In_opt_ PPS4_GFX3D_STATE Gfx3d,
    _In_opt_ PPS4_IH_STATE Ih)
{
    NTSTATUS Status;

    if (Wddm == NULL || Device == NULL || Gmc == NULL || Sdma == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Wddm, sizeof(*Wddm));
    Wddm->Device = Device;
    Wddm->Gmc = Gmc;
    Wddm->Sdma = Sdma;
    Wddm->Gfx = Gfx;
    Wddm->Gfx3d = Gfx3d;
    Wddm->Ih = Ih;

    KeInitializeSpinLock(&Wddm->Lock);
    KeInitializeMutex(&Wddm->VidMmTransferLock, 0);
    KeInitializeTimer(&Wddm->WatchdogTimer);
    KeInitializeDpc(&Wddm->WatchdogDpc, Ps4WddmWatchdogDpcRoutine, Wddm);
    KeInitializeDpc(&Wddm->RetireDpc, Ps4WddmRetireDpcRoutine, Wddm);
    Wddm->TimerInitialized = TRUE;

    if (!Gmc->Initialized || !Sdma->Initialized || !Sdma->Engine[0].Ready ||
        Device->FrameBufferPhys.QuadPart == 0 ||
        Device->FrameBufferSize == 0 ||
        Device->FrameBuffer == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: prerequisites missing (GMC=%u SDMA=%u ready=%u FB=0x%I64x sz=%I64u)\n",
                  Gmc->Initialized, Sdma->Initialized, Sdma->Engine[0].Ready,
                  (ULONGLONG)Device->FrameBufferPhys.QuadPart,
                  (ULONGLONG)Device->FrameBufferSize);
        return STATUS_DEVICE_NOT_READY;
    }

    {
        SIZE_T RingAllocBytes =
            (sizeof(PS4_WDDM_PENDING_SLOT) + sizeof(BOOLEAN)) * PS4_WDDM_PENDING_RING_SIZE;

        Wddm->PendingRing = (PPS4_WDDM_PENDING_SLOT)ExAllocatePoolWithTag(
            NonPagedPool,
            RingAllocBytes,
            PS4_WDDM_POOL_TAG);
        if (Wddm->PendingRing == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        RtlZeroMemory(Wddm->PendingRing, RingAllocBytes);
    }

    /* Map the entire WDDM contiguous allocation slab into VMID 0 GART */
    Status = Ps4Gmc7GartMapExternalContiguous(
        Gmc,
        (ULONGLONG)Device->FrameBufferPhys.QuadPart,
        Device->FrameBufferSize,
        &Wddm->SlabGart,
        &Wddm->SlabMapUncertain);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: GartMapExternalContiguous(phys=0x%I64x sz=%I64u MiB) failed 0x%08lX\n",
                  (ULONGLONG)Device->FrameBufferPhys.QuadPart,
                  (ULONGLONG)(Device->FrameBufferSize / (1024 * 1024)),
                  (ULONG)Status);
        ExFreePoolWithTag(Wddm->PendingRing, PS4_WDDM_POOL_TAG);
        Wddm->PendingRing = NULL;
        return Status;
    }

    Wddm->SlabPhysBase = (ULONGLONG)Device->FrameBufferPhys.QuadPart;
    Wddm->SlabSize = Device->FrameBufferSize;
    Wddm->SlabCpuVa = Device->FrameBuffer;

    /* Allocate VRAM bounce buffer for overlapping same-surface 2D/linear copies */
    Status = Ps4Gmc7VramAlloc(Gmc, PS4_WDDM_BOUNCE_VRAM_SIZE,
                              64 * 1024, FALSE, &Wddm->BounceVram);
    if (!NT_SUCCESS(Status))
    {
        Status = Ps4Gmc7VramAlloc(Gmc, PS4_WDDM_BOUNCE_FALLBACK,
                                  64 * 1024, FALSE, &Wddm->BounceVram);
    }
    if (NT_SUCCESS(Status))
    {
        Wddm->BounceAllocated = TRUE;
    }
    else
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: bounce VRAM alloc failed 0x%08lX (overlap BLTs will defer)\n",
                  (ULONG)Status);
    }

    /* Allocate dedicated circular GTT IB + descriptor-table pool for WDDM GFX7 3D */
    if (Gfx != NULL && Gfx->Initialized && Gfx->GfxRing.Ready &&
        Gfx3d != NULL && Gfx3d->Initialized)
    {
        ULONG PoolSlots = PS4_WDDM_GFX_IB_SLOTS;
        Status = Ps4Gmc7GttAlloc(
            Gmc,
            (SIZE_T)PoolSlots * PS4_WDDM_GFX_IB_SLOT_SIZE,
            TRUE,
            &Wddm->GfxIbPool);
        if (!NT_SUCCESS(Status) && !Gmc->GartMdlInvalidationFailed)
        {
            PoolSlots = PS4_WDDM_GFX_IB_FALLBACK;
            Status = Ps4Gmc7GttAlloc(
                Gmc,
                (SIZE_T)PoolSlots * PS4_WDDM_GFX_IB_SLOT_SIZE,
                TRUE,
                &Wddm->GfxIbPool);
        }

        if (NT_SUCCESS(Status) && Wddm->GfxIbPool.CpuVa != NULL)
        {
            Wddm->GfxIbSlotCount = PoolSlots;
            Wddm->GfxIbNextSlot = 0UL;
            RtlZeroMemory(Wddm->GfxIbSlotFence, sizeof(Wddm->GfxIbSlotFence));
            InterlockedExchange(&Wddm->PreemptionProbeArmed, 0);
            Wddm->Gfx3dReady = TRUE;
        }
        else
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: GFX7 IB pool GTT alloc failed 0x%08lX (WDDM 3D disabled)\n",
                      (ULONG)Status);
        }
    }

    if (Gmc->GartMdlInvalidationFailed)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: initialization blocked by GART quarantine\n");
        return STATUS_DEVICE_NOT_READY;
    }

    Wddm->Initialized = TRUE;
    Wddm->Enabled = TRUE;
    Ps4WddmRaiseClock(Wddm, TRUE);

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: WDDM_DMA: READY slab phys=0x%I64x -> GART MC=0x%I64x (%I64u MiB) "
              "bounce=%u (%I64u MiB MC=0x%I64x) gfx3d=%u (%lu slots x %lu B MC=0x%I64x)\n",
              Wddm->SlabPhysBase,
              Wddm->SlabGart.GpuMcAddr,
              (ULONGLONG)(Wddm->SlabSize / (1024 * 1024)),
              Wddm->BounceAllocated ? 1U : 0U,
              Wddm->BounceAllocated ? (ULONGLONG)(Wddm->BounceVram.Size / (1024 * 1024)) : 0ULL,
              Wddm->BounceAllocated ? Wddm->BounceVram.GpuMcAddr : 0ULL,
              Wddm->Gfx3dReady ? 1U : 0U,
              Wddm->GfxIbSlotCount,
              PS4_WDDM_GFX_IB_SLOT_SIZE,
              Wddm->Gfx3dReady ? Wddm->GfxIbPool.GpuMcAddr : 0ULL);

    return STATUS_SUCCESS;
}

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
NTSTATUS
Ps4WddmDmaArmPreemptionProbe(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    KIRQL OldIrql;

    PAGED_CODE();
    if (Wddm == NULL)
        return STATUS_INVALID_PARAMETER;

    KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
    if (!Wddm->Initialized || !Wddm->Enabled || Wddm->Resetting ||
        Wddm->FaultedFence != 0 || Wddm->PendingHead != Wddm->PendingTail ||
        !Wddm->Gfx3dReady || Wddm->Gfx == NULL ||
        Ps4Gfx7CheckDrained(Wddm->Gfx) != STATUS_SUCCESS ||
        InterlockedCompareExchange(&Wddm->PreemptionProbeArmed, 1, 0) != 0)
    {
        KeReleaseSpinLock(&Wddm->Lock, OldIrql);
        return STATUS_DEVICE_NOT_READY;
    }
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
    return STATUS_SUCCESS;
}
#endif

/* Stop/reset callbacks are KMD-exclusive; the WDDM gate also blocks DPC
 * submissions. These checks don't halt hardware or claim preemption. */
static NTSTATUS
Ps4WddmDrainEngines(
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG TimeoutMs)
{
    ULONGLONG Deadline = KeQueryInterruptTime() + (ULONGLONG)TimeoutMs * 10000ULL;
    LARGE_INTEGER Interval;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    Interval.QuadPart = -10000LL;
    for (;;)
    {
        NTSTATUS GfxStatus = Ps4Gfx7CheckDrained(Gfx);
        NTSTATUS SdmaStatus = Ps4SdmaCheckDrained(Sdma);

        if (GfxStatus == STATUS_SUCCESS && SdmaStatus == STATUS_SUCCESS)
            return STATUS_SUCCESS;
        if ((GfxStatus != STATUS_SUCCESS && GfxStatus != STATUS_DEVICE_BUSY) ||
            (SdmaStatus != STATUS_SUCCESS && SdmaStatus != STATUS_DEVICE_BUSY))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: drain state unavailable (GFX=0x%08lx SDMA=0x%08lx)\n",
                      (ULONG)GfxStatus, (ULONG)SdmaStatus);
            return (GfxStatus != STATUS_SUCCESS && GfxStatus != STATUS_DEVICE_BUSY) ?
                GfxStatus : SdmaStatus;
        }
        if (KeQueryInterruptTime() >= Deadline)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: drain timed out (GFX=0x%08lx SDMA=0x%08lx)\n",
                      (ULONG)GfxStatus, (ULONG)SdmaStatus);
            return STATUS_IO_TIMEOUT;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &Interval);
    }
}

static NTSTATUS
Ps4WddmDmaSubmitVidMmCopy(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONGLONG Destination,
    _In_ ULONGLONG Source,
    _In_ ULONG Size,
    _In_ PS4_SDMA_VIDMM_PROBE Probe,
    _Out_ PULONGLONG Fence)
{
    NTSTATUS Status = STATUS_NOT_SUPPORTED;

    /* Serialize the GART health check and DMA admission with invalidation. */
    KeWaitForSingleObject(&Wddm->Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (Wddm->Gmc->GartReady && !Wddm->Gmc->GartMdlInvalidationFailed)
    {
        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Wddm->Gmc);
        Status = Ps4SdmaCopyLinearOnEngine(Wddm->Sdma, PS4_WDDM_VIDMM_SDMA_INSTANCE,
                                          Destination, Source, Size, Probe, Fence);
    }
    KeReleaseMutex(&Wddm->Gmc->AllocLock, FALSE);
    return Status;
}

static NTSTATUS
Ps4WddmDmaTransferThroughStagingLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONG SegmentId,
    _In_ ULONGLONG Mc,
    _In_ ULONGLONG SegmentOffset,
    _Inout_updates_bytes_(Size) PVOID Backing,
    _In_ SIZE_T Size,
    _In_ BOOLEAN ToSegment,
    _In_opt_ PRXGK_VIDMM_COPY_FROM_BACKING CopyFromBacking,
    _Inout_opt_ PPS4_WDDM_VIDMM_RAM_TIMING Timing,
    _Out_ PBOOLEAN DmaPending);

static ULONGLONG Ps4WddmDmaVidMmTime100ns(VOID);

static NTSTATUS
Ps4WddmDmaCheckVidMmPage(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ SIZE_T Offset,
    _Out_writes_(PAGE_SIZE / sizeof(ULONG)) PULONG Scratch,
    _In_ BOOLEAN SystemRam)
{
    PSOFTGPU_DEVICE Device = Wddm->Device;
    PUCHAR Base = SystemRam ? Wddm->VidMmTransferBacking : Device->LocalMemory;
    volatile ULONG *Page = (volatile ULONG *)(Base + Offset);
    const ULONG SegmentId = SystemRam ? SOFTGPU_SEGMENT_ID : SoftGpuLocalMemorySegmentId(Device);
    const ULONG Words = PAGE_SIZE / sizeof(*Scratch);
    const ULONG Patterns[] = {0x96FE428BUL ^ (ULONG)Offset, 0x28ACD137UL ^ (ULONG)Offset};

    /* Probe only unpublished VRAM or private staging, never the WDDM RAM slab. */
    for (ULONG Index = 0; Index < Words; ++Index)
    {
        Scratch[Index] = Patterns[0] ^ Index;
        Page[Index] = 0;
    }
    for (ULONG Pass = 0; Pass < RTL_NUMBER_OF(Patterns); ++Pass)
    {
        BOOLEAN Upload = Pass == 0;
        BOOLEAN Pending;
        NTSTATUS Status;

        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: WDDM_DMA: VidMm SDMA qualification begin (segment=%lu offset=0x%Ix upload=%u)\n",
                  SegmentId, Offset, Upload);
        if (SystemRam)
        {
            ASSERT(Offset >= PAGE_SIZE && Offset <= Wddm->VidMmTransferSize - PAGE_SIZE);
            KeWaitForSingleObject(&Wddm->VidMmTransferLock, Executive, KernelMode, FALSE, NULL);
            Status = Ps4WddmDmaTransferThroughStagingLocked(Wddm, SegmentId,
                Wddm->VidMmTransferMc + Offset, Offset, Scratch, PAGE_SIZE, Upload, NULL, NULL, &Pending);
            KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
        }
        else
            Status = Ps4WddmDmaTransferPlacement(Wddm, SegmentId, Offset, Scratch,
                                                 PAGE_SIZE, Upload, NULL, &Pending);
        if (!NT_SUCCESS(Status))
            return Status;

        for (ULONG Index = 0; Index < Words; ++Index)
        {
            ULONG Expected = Patterns[Pass] ^ Index;
            ULONG Actual = Upload ? Page[Index] : Scratch[Index];
            if (Actual != Expected)
            {
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: VidMm SDMA qualification mismatch (segment=%lu offset=0x%Ix upload=%u word=%lu expected=%08lx actual=%08lx)\n",
                          SegmentId, Offset, Upload, Index, Expected, Actual);
                return STATUS_DATA_ERROR;
            }
        }
        if (Upload)
        {
            for (ULONG Index = 0; Index < Words; ++Index)
            {
                Page[Index] = Patterns[1] ^ Index;
                Scratch[Index] = 0;
            }
        }
    }
    for (ULONG Index = 0; Index < Words; ++Index)
        Page[Index] = 0;
    Ps4Gmc7FlushHdp(Wddm->Gmc);
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4WddmDmaQualifyVidMmTransfer(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Out_writes_(PAGE_SIZE / sizeof(ULONG)) PULONG Scratch,
    _In_ BOOLEAN QualifySystemRam)
{
    const SIZE_T LastPage = Wddm->Device->LocalMemorySize - PAGE_SIZE;
    NTSTATUS Status;

    ASSERT(Wddm->Device->LocalMemorySize >= PAGE_SIZE);
    Status = Ps4WddmDmaCheckVidMmPage(Wddm, 0, Scratch, FALSE);
    if (NT_SUCCESS(Status) && LastPage != 0)
        Status = Ps4WddmDmaCheckVidMmPage(Wddm, LastPage, Scratch, FALSE);
    if (NT_SUCCESS(Status) && QualifySystemRam)
    {
        /* Both endpoints are protected by the same staging lifetime on timeout. */
        Status = Ps4WddmDmaCheckVidMmPage(Wddm, Wddm->VidMmTransferSize - PAGE_SIZE, Scratch, TRUE);
    }
    return Status;
}

static NTSTATUS
Ps4WddmDmaRunVidMmQualification(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Out_writes_(PAGE_SIZE / sizeof(ULONG)) PULONG Scratch,
    _In_ BOOLEAN QualifySystemRam)
{
    NTSTATUS Status, Recovery;
    BOOLEAN Cancelled;
    ULONGLONG Fence;

    ASSERT(!Wddm->VidMmTransferQualified && Wddm->VidMmTransferUnretiredFence == 0);
    Status = Ps4WddmDmaQualifyVidMmTransfer(Wddm, Scratch, QualifySystemRam);
    Fence = Wddm->VidMmTransferUnretiredFence;
    if (Status != STATUS_IO_TIMEOUT || Fence == 0)
        return Status;

    /* No VidMm placement or transfer interface is published yet. Do not
     * reuse private staging unless the timed-out fence and queues are safe. */
    Recovery = Ps4Gfx7CheckDrained(Wddm->Gfx);
    if (Recovery == STATUS_SUCCESS)
        Recovery = Ps4SdmaRecoverVidMmFence(Wddm->Sdma, PS4_WDDM_VIDMM_SDMA_INSTANCE,
                                          Fence, &Cancelled);
    if (Recovery == STATUS_SUCCESS)
        Recovery = Ps4WddmDrainEngines(Wddm->Gfx, Wddm->Sdma, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
    if (Recovery != STATUS_SUCCESS)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: VidMm SDMA startup retry blocked (0x%08lx)\n", (ULONG)Recovery);
        return Status;
    }

    Wddm->VidMmTransferUnretiredFence = 0;
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: retrying VidMm SDMA qualification after fence=%I64u cancelled=%u\n",
              Fence, Cancelled);
    return Ps4WddmDmaQualifyVidMmTransfer(Wddm, Scratch, QualifySystemRam);
}

static NTSTATUS
Ps4WddmDmaCheckDirectWcPattern(
    _In_reads_(Count) const volatile ULONG *Destination,
    _In_ ULONG Count,
    _In_ const CHAR *Phase,
    _Out_opt_ PULONG FirstMismatch)
{
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        ULONG Expected = Index ^ 0x96FE428BUL;
        ULONG Actual = Destination[Index];

        if (Actual != Expected)
        {
            if (FirstMismatch != NULL)
                *FirstMismatch = Index;
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: VidMm direct WC probe mismatch path=%s word=%lu expected=%08lx actual=%08lx\n",
                      Phase, Index, Expected, Actual);
            return STATUS_DATA_ERROR;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4WddmDmaRunDirectWcCopy(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONGLONG Destination,
    _In_ ULONGLONG Source,
    _In_ ULONG Size,
    _In_ PVOID CpuDestination,
    _Out_ PULONGLONG Fence,
    _Out_ PBOOLEAN Retain)
{
    NTSTATUS Status;

    *Retain = FALSE;
    *Fence = 0;
    Status = Ps4WddmDmaSubmitVidMmCopy(Wddm, Destination, Source, Size,
                                      Ps4SdmaVidMmNoProbe, Fence);
    if (!NT_SUCCESS(Status))
        return Status;

    ASSERT(*Fence != 0);
    Status = Ps4SdmaWaitFenceOnEngine(Wddm->Sdma, PS4_WDDM_VIDMM_SDMA_INSTANCE,
                                     *Fence, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
    if (!NT_SUCCESS(Status))
        Wddm->VidMmTransferUnretiredFence = *Fence;
    else
        Status = Ps4WddmDrainEngines(Wddm->Gfx, Wddm->Sdma, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
    if (!NT_SUCCESS(Status))
    {
        *Retain = TRUE;
        return Status;
    }

    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Wddm->Gmc);
    KeInvalidateRangeAllCaches(CpuDestination, Size);
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4WddmDmaWitnessDirectWcMismatch(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ const volatile ULONG *Source,
    _In_ ULONGLONG SourceMc,
    _In_ ULONG Size,
    _In_ ULONG Mismatch,
    _Inout_ PULONGLONG Fence,
    _Out_ PBOOLEAN Retain)
{
    const ULONG Control = 0x4A33B91CUL;
    const ULONG Expected = Mismatch ^ 0x96FE428BUL;
    const SIZE_T Offset = (SIZE_T)Mismatch * sizeof(ULONG);
    SIZE_T WitnessOffset;
    ULONGLONG WitnessMc, ToFence, FromFence = 0;
    PULONG Destination, Witness;
    ULONG CpuWord, ToWord = 0, FromWord = 0;
    NTSTATUS ToStatus, FromStatus = STATUS_NOT_SUPPORTED;

    *Retain = FALSE;
    if (Wddm->VidMmTransferSize < PAGE_SIZE || Size > Wddm->VidMmTransferSize - PAGE_SIZE)
        return STATUS_NOT_SUPPORTED;

    CpuWord = Source[Mismatch];

    /* Cross-check each half of the failing copy against the already qualified
     * last staging page. These witnesses cannot qualify the bulk transfer. */
    WitnessOffset = Wddm->VidMmTransferSize - PAGE_SIZE;
    WitnessMc = Wddm->VidMmTransferMc + WitnessOffset;
    Witness = (PULONG)((PUCHAR)Wddm->VidMmTransferBacking + WitnessOffset);
    Destination = (PULONG)((PUCHAR)Wddm->VidMmTransferBacking + Offset);
    Witness[0] = Control;
    Witness[1] = ~Expected;
    *Destination = ~Control;
    KeInvalidateRangeAllCaches(Witness, 2 * sizeof(ULONG));
    KeInvalidateRangeAllCaches(Destination, sizeof(ULONG));

    ToStatus = Ps4WddmDmaRunDirectWcCopy(Wddm, Wddm->VidMmTransferMc + Offset, WitnessMc,
                                       sizeof(ULONG), Destination, &ToFence, Retain);
    if (NT_SUCCESS(ToStatus))
        ToWord = ((volatile ULONG *)Destination)[0];
    if (!*Retain)
    {
        FromStatus = Ps4WddmDmaRunDirectWcCopy(Wddm, WitnessMc + sizeof(ULONG), SourceMc + Offset,
                                             sizeof(ULONG), Witness + 1, &FromFence, Retain);
        if (NT_SUCCESS(FromStatus))
            FromWord = ((volatile ULONG *)Witness)[1];
    }
    if (FromFence != 0 || ToFence != 0)
        *Fence = FromFence != 0 ? FromFence : ToFence;
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: VIDMM_DIRECT_WC_WITNESS word=%lu cpu_word=%08lx "
              "to_status=%08lx to_fence=%I64u to_expected=%08lx to_word=%08lx "
              "from_status=%08lx from_fence=%I64u from_expected=%08lx from_word=%08lx\n",
              Mismatch, CpuWord, (ULONG)ToStatus, ToFence, Control, ToWord,
              (ULONG)FromStatus, FromFence, Expected, FromWord);
    return *Retain && FromFence == 0 ? ToStatus : FromStatus;
}

static NTSTATUS
Ps4WddmDmaProbeDirectWc(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONG Size)
{
    const ULONG Words = Size / sizeof(ULONG);
    PHYSICAL_ADDRESS Low, High, Skip;
    PS4_GPU_ALLOC Mapping;
    PULONG Source, Destination = Wddm->VidMmTransferBacking;
    PMDL Mdl;
    ULONG FirstMismatch;
    ULONGLONG Start, CpuTime, MapTime, DmaTime, UnmapTime, SourceMc, Fence = 0;
    BOOLEAN Retain;
    NTSTATUS Status, UnmapStatus;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL && !Wddm->VidMmTransferQualified);
    ASSERT(Wddm->VidMmDirectProbeMdl == NULL && Wddm->VidMmTransferUnretiredFence == 0);
    if (Size < PAGE_SIZE || Size % PAGE_SIZE != 0 ||
        Destination == NULL || Wddm->VidMmTransferMc == 0 || Wddm->VidMmTransferSize < Size)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Low.QuadPart = PAGE_SIZE;
    High.QuadPart = PS4_GMC7_DMA_MAX_ADDR;
    Skip.QuadPart = 0;
    Mdl = MmAllocatePagesForMdlEx(Low, High, Skip, Size, MmWriteCombined,
                                  MM_ALLOCATE_FULLY_REQUIRED | MM_DONT_ZERO_ALLOCATION);
    if (Mdl == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Source = MmMapLockedPagesSpecifyCache(Mdl, KernelMode, MmWriteCombined, NULL, FALSE, NormalPagePriority);
    if (Source == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto FreePages;
    }

    /* Flush old cached lines before writing WC, as for live VidMm backing. */
    KeInvalidateRangeAllCaches(Source, Size);
    for (ULONG Index = 0; Index < Words; ++Index)
        Source[Index] = Index ^ 0x96FE428BUL;
    KeMemoryBarrier();
    Status = Ps4WddmDmaCheckDirectWcPattern(Source, Words, "source-seeded", NULL);
    if (!NT_SUCCESS(Status))
        goto FreePages;

    KeInvalidateRangeAllCaches(Source, Size);
    Status = Ps4WddmDmaCheckDirectWcPattern(Source, Words, "source-flushed", NULL);
    if (!NT_SUCCESS(Status))
        goto FreePages;

    Start = Ps4WddmDmaVidMmTime100ns();
    RtlCopyMemory(Destination, Source, Size);
    KeMemoryBarrier();
    CpuTime = Ps4WddmDmaVidMmTime100ns() - Start;
    Status = Ps4WddmDmaCheckDirectWcPattern(Destination, Words, "cpu-staging", &FirstMismatch);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: VIDMM_DIRECT_WC_CPU_WITNESS word=%lu source_word=%08lx\n",
                  FirstMismatch, ((volatile ULONG *)Source)[FirstMismatch]);
        goto FreePages;
    }

    MmUnmapLockedPages(Source, Mdl);
    Source = MmMapLockedPagesSpecifyCache(Mdl, KernelMode, MmWriteCombined, NULL, FALSE,
                                         NormalPagePriority | MdlMappingNoWrite);
    if (Source == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto FreePages;
    }
    Status = Ps4WddmDmaCheckDirectWcPattern(Source, Words, "cpu-remap", NULL);
    if (!NT_SUCCESS(Status))
        goto FreePages;

    /* Ensure the previous CPU copy cannot satisfy the SDMA comparison. */
    RtlFillMemory(Destination, Size, 0xff);
    KeInvalidateRangeAllCaches(Destination, Size);
    Start = Ps4WddmDmaVidMmTime100ns();
    Status = Ps4Gmc7GartMapExternalMdl(Wddm->Gmc, Mdl, 0, Size, FALSE, &Mapping, &SourceMc, &Retain);
    MapTime = Ps4WddmDmaVidMmTime100ns() - Start;
    if (!NT_SUCCESS(Status))
    {
        if (Retain)
            goto RetainPages;
        goto FreePages;
    }

    KeWaitForSingleObject(&Wddm->VidMmTransferLock, Executive, KernelMode, FALSE, NULL);
    Start = Ps4WddmDmaVidMmTime100ns();
    Status = Ps4WddmDmaRunDirectWcCopy(Wddm, Wddm->VidMmTransferMc, SourceMc, Size,
                                      Destination, &Fence, &Retain);
    DmaTime = Ps4WddmDmaVidMmTime100ns() - Start;
    if (NT_SUCCESS(Status))
    {
        Status = Ps4WddmDmaCheckDirectWcPattern(Destination, Words, "sdma", &FirstMismatch);
        if (Status == STATUS_DATA_ERROR)
        {
            NTSTATUS WitnessStatus = Ps4WddmDmaWitnessDirectWcMismatch(Wddm, Source, SourceMc, Size, FirstMismatch,
                                                                     &Fence, &Retain);
            if (Retain)
                Status = WitnessStatus;
        }
    }
    KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
    if (Retain)
        goto RetainPages;

    Start = Ps4WddmDmaVidMmTime100ns();
    UnmapStatus = Ps4Gmc7GartUnmapExternal(Wddm->Gmc, &Mapping);
    UnmapTime = Ps4WddmDmaVidMmTime100ns() - Start;
    if (!NT_SUCCESS(UnmapStatus))
    {
        Status = UnmapStatus;
        goto RetainPages;
    }
    if (NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: VIDMM_DIRECT_WC bytes=%lu fence=%I64u cpu_100ns=%I64u "
                  "map_100ns=%I64u dma_100ns=%I64u unmap_100ns=%I64u\n",
                  Size, Fence, CpuTime, MapTime, DmaTime, UnmapTime);

FreePages:
    if (Source != NULL)
        MmUnmapLockedPages(Source, Mdl);
    MmFreePagesFromMdl(Mdl);
    ExFreePool(Mdl);
    return Status;

RetainPages:
    /* SDMA uses the independent GART mapping, not this read-only CPU view. */
    MmUnmapLockedPages(Source, Mdl);
    Wddm->VidMmDirectProbeMdl = Mdl;
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: VidMm direct WC probe retained source (fence=%I64u status=0x%08lx)\n",
              Fence, (ULONG)Status);
    return Status;
}

static NTSTATUS
Ps4WddmDmaEnableVidMmTransfer(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ BOOLEAN LateFenceProbe,
    _In_ BOOLEAN QualifiedSystemRam,
    _In_ PS4_SDMA_VIDMM_PROBE PendingFenceProbe,
    _In_ BOOLEAN RamDownloadOnly,
    _In_ ULONG DirectUploadLimit)
{
    NTSTATUS Status;

    ASSERT(!Wddm->VidMmTransferQualified && Wddm->VidMmTransferUnretiredFence == 0);
    Status = Ps4WddmDrainEngines(Wddm->Gfx, Wddm->Sdma, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: post-qualification drain result=0x%08lx\n", (ULONG)Status);
    if (Status != STATUS_SUCCESS)
        return Status;

    Wddm->VidMmRamTransferEnabled = QualifiedSystemRam;
    Wddm->VidMmRamDownloadOnly = RamDownloadOnly;
    Wddm->VidMmDirectUploadLimit = DirectUploadLimit;
    Wddm->VidMmTransferQualified = TRUE;
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: VidMm SDMA%lu full-page upload/download PASSED (first and last page)\n",
              PS4_WDDM_VIDMM_SDMA_INSTANCE);
    if (QualifiedSystemRam)
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: VidMm SDMA%lu GART-to-GART full-page upload/download PASSED\n",
                  PS4_WDDM_VIDMM_SDMA_INSTANCE);
    if (DirectUploadLimit != 0)
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: direct WC uploads enabled for VidMm RAM\n");
    else if (RamDownloadOnly)
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: VidMm RAM policy download=SDMA1 upload=CPU\n");
    if (LateFenceProbe)
    {
        Wddm->VidMmLateFenceProbeArmed = TRUE;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: late-fence probe armed for one 3 MiB VidMm download\n");
    }
    if (PendingFenceProbe != Ps4SdmaVidMmNoProbe)
    {
        Wddm->VidMmPendingFenceProbeArmed = PendingFenceProbe;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: pending-fence probe armed for one 3 MiB VidMm download (prefix=%u)\n",
                  PendingFenceProbe == Ps4SdmaVidMmAfterPrefix);
    }
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4WddmDmaInitializeVidMmTransfer(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ BOOLEAN LateFenceProbe,
    _In_ BOOLEAN QualifySystemRam,
    _In_ PS4_SDMA_VIDMM_PROBE PendingFenceProbe,
    _In_ BOOLEAN RamDownloadOnly,
    _In_ ULONG DirectWcProbeBytes,
    _In_ BOOLEAN EnableDirectWc)
{
    /* A single transfer owns staging until its fence retires. Do not mirror VRAM in GART. */
    const SIZE_T Size = min(Wddm->Device->LocalMemorySize, PS4_WDDM_VIDMM_STAGING_MAX_BYTES);
    PS4_GPU_ALLOC Mapping;
    ULONGLONG Address;
    PVOID Backing;
    PULONG Scratch;
    PMDL Mdl;
    BOOLEAN RetainBacking;
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(Wddm->VidMmTransferBacking == NULL);
    ASSERT(!LateFenceProbe || !QualifySystemRam);
    ASSERT(!PendingFenceProbe || (!LateFenceProbe && !QualifySystemRam));
    ASSERT(!RamDownloadOnly || QualifySystemRam);
    ASSERT(DirectWcProbeBytes == 0 || QualifySystemRam);
    ASSERT(!EnableDirectWc || (DirectWcProbeBytes != 0 && RamDownloadOnly));
    if (!Wddm->Enabled || Size < PAGE_SIZE ||
        !Wddm->Sdma->Engine[PS4_WDDM_VIDMM_SDMA_INSTANCE].Ready)
        return STATUS_NOT_SUPPORTED;
    if ((QualifySystemRam &&
         (Size < 2 * PAGE_SIZE || Wddm->SlabSize == 0 || Wddm->SlabGart.GpuMcAddr == 0 ||
          Wddm->SlabSize > Wddm->SlabGart.Size)) ||
        (DirectWcProbeBytes != 0 && DirectWcProbeBytes > Size - PAGE_SIZE))
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Backing = ExAllocatePoolZero(NonPagedPool, Size, PS4_WDDM_POOL_TAG);
    if (Backing == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: cannot allocate VidMm staging (%Iu bytes)\n", Size);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Scratch = ExAllocatePoolWithTag(NonPagedPool, PAGE_SIZE, PS4_WDDM_POOL_TAG);
    if (Scratch == NULL)
    {
        ExFreePoolWithTag(Backing, PS4_WDDM_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Mdl = IoAllocateMdl(Backing, (ULONG)Size, FALSE, FALSE, NULL);
    if (Mdl == NULL)
    {
        ExFreePoolWithTag(Scratch, PS4_WDDM_POOL_TAG);
        ExFreePoolWithTag(Backing, PS4_WDDM_POOL_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    MmBuildMdlForNonPagedPool(Mdl);
    Status = Ps4Gmc7GartMapExternalMdl(Wddm->Gmc, Mdl, 0, (ULONG)Size, TRUE,
                                      &Mapping, &Address, &RetainBacking);
    IoFreeMdl(Mdl);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: cannot map VidMm staging (%Iu bytes, status=0x%08lx)\n",
                  Size, (ULONG)Status);
        ExFreePoolWithTag(Scratch, PS4_WDDM_POOL_TAG);
        if (RetainBacking)
        {
            ASSERT(Address == 0);
            Wddm->VidMmTransferBacking = Backing;
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: retained VidMm staging after unconfirmed GART map\n");
        }
        else
            ExFreePoolWithTag(Backing, PS4_WDDM_POOL_TAG);
        return Status;
    }

    Wddm->VidMmTransferMc = Address;
    Wddm->VidMmTransferBacking = Backing;
    Wddm->VidMmTransferSize = Size;
    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: WDDM_DMA: VidMm SDMA%lu staging ready (%Iu bytes)\n",
              PS4_WDDM_VIDMM_SDMA_INSTANCE, Size);
    Status = Ps4WddmDmaRunVidMmQualification(Wddm, Scratch, QualifySystemRam);
    ExFreePoolWithTag(Scratch, PS4_WDDM_POOL_TAG);
    if (NT_SUCCESS(Status))
    {
        /* Keep the staging mapping until adapter stop if drain is unconfirmed. */
        if (DirectWcProbeBytes == 0)
            return Ps4WddmDmaEnableVidMmTransfer(Wddm, LateFenceProbe, QualifySystemRam,
                                               PendingFenceProbe, RamDownloadOnly, FALSE);
        Status = Ps4WddmDrainEngines(Wddm->Gfx, Wddm->Sdma, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = Ps4WddmDmaProbeDirectWc(Wddm, DirectWcProbeBytes);
        if (Status == STATUS_SUCCESS && EnableDirectWc)
            return Ps4WddmDmaEnableVidMmTransfer(Wddm, FALSE, TRUE, Ps4SdmaVidMmNoProbe, TRUE,
                                                 DirectWcProbeBytes);
    }
    if (Wddm->VidMmTransferUnretiredFence == 0 && Wddm->VidMmDirectProbeMdl == NULL)
    {
        NTSTATUS UnmapStatus = Ps4Gmc7GartUnmapExternal(Wddm->Gmc, &Mapping);

        if (NT_SUCCESS(UnmapStatus))
        {
            Wddm->VidMmTransferBacking = NULL;
            Wddm->VidMmTransferMc = 0;
            Wddm->VidMmTransferSize = 0;
            ExFreePoolWithTag(Backing, PS4_WDDM_POOL_TAG);
        }
        else
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: retained staging after unconfirmed unmap (0x%08lx)\n",
                      (ULONG)UnmapStatus);
            if (NT_SUCCESS(Status))
                Status = UnmapStatus;
        }
    }
    return Status;
}

VOID
Ps4WddmDmaReleaseVidMmTransfer(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    if (Wddm->VidMmTransferBacking == NULL)
        return;

    /* The mapping lasts until adapter stop; no GART slot can be reused
     * on an unconfirmed per-range invalidate during shutdown. */
    ASSERT(!Wddm->Initialized && !Wddm->Gmc->GartReady &&
           Wddm->VidMmDirectSource.Size == 0 && !Wddm->VidMmDirectMapUncertain);
    if (Wddm->VidMmDirectProbeMdl != NULL)
    {
        MmFreePagesFromMdl(Wddm->VidMmDirectProbeMdl);
        ExFreePool(Wddm->VidMmDirectProbeMdl);
        Wddm->VidMmDirectProbeMdl = NULL;
    }
    Wddm->VidMmTransferQualified = FALSE;
    Wddm->VidMmRamTransferEnabled = FALSE;
    Wddm->VidMmRamDownloadOnly = FALSE;
    Wddm->VidMmDirectUploadLimit = 0;
    ExFreePoolWithTag(Wddm->VidMmTransferBacking, PS4_WDDM_POOL_TAG);
    Wddm->VidMmTransferBacking = NULL;
    Wddm->VidMmTransferMc = 0;
    Wddm->VidMmTransferSize = 0;
}

BOOLEAN
Ps4WddmDmaRetireVidMmTransfer(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    ULONGLONG Fence;
    BOOLEAN Retired;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    KeWaitForSingleObject(&Wddm->VidMmTransferLock, Executive, KernelMode, FALSE, NULL);
    Fence = Wddm->VidMmTransferUnretiredFence;
    if (Wddm->VidMmDirectMapUncertain ||
        (Wddm->VidMmPendingFenceProbeSubmitted == Ps4SdmaVidMmAfterPrefix &&
         !Wddm->VidMmTransferCancelled))
    {
        KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
        return FALSE;
    }
    if (Wddm->VidMmLateFenceProbePending || Wddm->VidMmTransferCancelled)
    {
        KIRQL OldIrql;
        BOOLEAN ResetConfirmed;

        ASSERT(Fence != 0);
        ASSERT(!Wddm->VidMmLateFenceProbePending || !Wddm->VidMmLateFenceProbeArmed);
        KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
        ResetConfirmed = Wddm->Resetting && Wddm->RestartReady;
        KeReleaseSpinLock(&Wddm->Lock, OldIrql);
        if (!ResetConfirmed)
        {
            KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
            return FALSE;
        }
    }
    Retired = Fence == 0 || Wddm->VidMmTransferCancelled ||
        NT_SUCCESS(Ps4SdmaWaitFenceOnEngine(Wddm->Sdma, PS4_WDDM_VIDMM_SDMA_INSTANCE, Fence, 0));
    if (Retired && Fence != 0)
    {
        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Wddm->Gmc);
    }
    if (Retired && Wddm->VidMmDirectSource.Size != 0)
        Retired = Ps4Gmc7GartUnmapExternal(Wddm->Gmc, &Wddm->VidMmDirectSource) == STATUS_SUCCESS;
    if (Retired && Fence != 0)
    {
        if (Wddm->VidMmPendingFenceProbeSubmitted != Ps4SdmaVidMmNoProbe)
        {
            const ULONG *Canary = Wddm->VidMmTransferBacking;
            const SIZE_T Count = PS4_WDDM_VIDMM_PROBE_BYTES / sizeof(*Canary);
            SIZE_T Word = 0;

            while (Word < Count && Canary[Word] == PS4_WDDM_VIDMM_PROBE_CANARY)
                ++Word;
            if (Wddm->VidMmPendingFenceProbeSubmitted == Ps4SdmaVidMmAfterPrefix)
            {
                const SIZE_T PrefixWords = PAGE_SIZE / sizeof(*Canary);
                const PUCHAR Source = (PUCHAR)Wddm->Device->LocalMemory + Wddm->VidMmPendingFenceProbeVramOffset;
                const BOOLEAN PrefixCopied = Word < PrefixWords &&
                    RtlCompareMemory(Canary, Source, PAGE_SIZE) == PAGE_SIZE;

                Word = PrefixWords;
                while (Word < Count && Canary[Word] == PS4_WDDM_VIDMM_PROBE_CANARY)
                    ++Word;
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: partial-fence probe retired fence=%I64u cancelled=%u prefix_copied=%u suffix_untouched=%u\n",
                          Fence, Wddm->VidMmTransferCancelled, PrefixCopied, Word == Count);
            }
            else
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: pending-fence probe retired fence=%I64u cancelled=%u staging_untouched=%u\n",
                          Fence, Wddm->VidMmTransferCancelled, Word == Count);
            Wddm->VidMmPendingFenceProbeSubmitted = Ps4SdmaVidMmNoProbe;
        }
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: retired quarantined VidMm fence=%I64u cancelled=%u\n",
                  Fence, Wddm->VidMmTransferCancelled);
        Wddm->VidMmTransferCancelled = FALSE;
        Wddm->VidMmLateFenceProbePending = FALSE;
        Wddm->VidMmTransferUnretiredFence = 0;
    }
    KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
    return Retired;
}

static ULONGLONG
Ps4WddmDmaVidMmTime100ns(VOID)
{
    ULONGLONG Qpc;
    return KeQueryInterruptTimePrecise(&Qpc);
}

NTSTATUS
Ps4WddmDmaUploadVidMmMdl(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONG SegmentId,
    _In_ ULONGLONG SegmentOffset,
    _In_ PMDL Source,
    _In_ SIZE_T Size,
    _Out_ PBOOLEAN DmaPending)
{
    ULONGLONG Destination, SourceMc, Fence = 0, Start;
    KIRQL OldIrql;
    BOOLEAN AcceptTransfers, RetainBacking;
    NTSTATUS Status, UnmapStatus;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    *DmaPending = FALSE;
    if (SegmentId != SOFTGPU_SEGMENT_ID || Source == NULL || Size == 0 ||
        Size > MmGetMdlByteCount(Source) ||
        ((SegmentOffset | Size | MmGetMdlByteOffset(Source)) & (sizeof(ULONG) - 1)) != 0)
        return STATUS_NOT_SUPPORTED;

    KeWaitForSingleObject(&Wddm->VidMmTransferLock, Executive, KernelMode, FALSE, NULL);
    KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
    AcceptTransfers = Wddm->Enabled && !Wddm->Resetting;
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
    Status = STATUS_NOT_SUPPORTED;
    if (!AcceptTransfers || Size > Wddm->VidMmDirectUploadLimit ||
        Wddm->VidMmTransferUnretiredFence != 0 || Wddm->VidMmDirectSource.Size != 0 ||
        Wddm->VidMmDirectMapUncertain ||
        SegmentOffset > Wddm->SlabSize || Size > Wddm->SlabSize - SegmentOffset ||
        !Ps4WddmDmaTranslateSlabAddr(Wddm, Wddm->SlabPhysBase + SegmentOffset, Size, &Destination, NULL))
        goto Exit;

    Start = Ps4WddmDmaVidMmTime100ns();
    Status = Ps4Gmc7GartMapExternalMdl(Wddm->Gmc, Source, 0, (ULONG)Size, FALSE,
                                      &Wddm->VidMmDirectSource, &SourceMc, &RetainBacking);
    if (Status != STATUS_SUCCESS)
    {
        if (RetainBacking)
        {
            Wddm->VidMmDirectMapUncertain = TRUE;
            goto Pending;
        }
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: VidMm direct upload source not mapped (0x%08lx)\n", (ULONG)Status);
        Status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }

    /* Only the private SDMA1 packet references this temporary GPU address. */
    Status = Ps4WddmDmaSubmitVidMmCopy(Wddm, Destination, SourceMc,
                                      (ULONG)Size, Ps4SdmaVidMmNoProbe, &Fence);
    if (Status == STATUS_SUCCESS)
    {
        ASSERT(Fence != 0);
        Status = Ps4SdmaWaitFenceOnEngine(Wddm->Sdma, PS4_WDDM_VIDMM_SDMA_INSTANCE,
                                         Fence, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
        if (Status != STATUS_SUCCESS)
        {
            Wddm->VidMmTransferUnretiredFence = Fence;
            goto Pending;
        }
        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Wddm->Gmc);
    }

    UnmapStatus = Ps4Gmc7GartUnmapExternal(Wddm->Gmc, &Wddm->VidMmDirectSource);
    if (UnmapStatus != STATUS_SUCCESS)
    {
        Status = UnmapStatus;
        goto Pending;
    }
    if (Status != STATUS_SUCCESS)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: VidMm direct upload not submitted (0x%08lx)\n", (ULONG)Status);
        Status = STATUS_NOT_SUPPORTED; /* No packet was published and the mapping was detached. */
        goto Exit;
    }
    if ((Wddm->VidMmTransferCompletedDirections & 0x10UL) == 0 ||
        Size == PS4_WDDM_VIDMM_PROBE_BYTES || Size == Wddm->VidMmDirectUploadLimit)
    {
        Wddm->VidMmTransferCompletedDirections |= 0x10UL;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: VIDMM_DIRECT_WC_UPLOAD pid=%lu bytes=%Iu fence=%I64u total_100ns=%I64u\n",
                  HandleToUlong(PsGetCurrentProcessId()), Size, Fence, Ps4WddmDmaVidMmTime100ns() - Start);
    }
    goto Exit;

Pending:
    *DmaPending = TRUE;
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: VidMm direct upload retained source (fence=%I64u status=0x%08lx)\n",
              Fence, (ULONG)Status);
Exit:
    KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
    return Status;
}

static NTSTATUS
Ps4WddmDmaTransferThroughStagingLocked(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONG SegmentId,
    _In_ ULONGLONG Mc,
    _In_ ULONGLONG SegmentOffset,
    _Inout_updates_bytes_(Size) PVOID Backing,
    _In_ SIZE_T Size,
    _In_ BOOLEAN ToSegment,
    _In_opt_ PRXGK_VIDMM_COPY_FROM_BACKING CopyFromBacking,
    _Inout_opt_ PPS4_WDDM_VIDMM_RAM_TIMING Timing,
    _Out_ PBOOLEAN DmaPending)
{
    PUCHAR Staging = Wddm->VidMmTransferBacking;
    ULONGLONG StagingMc = Wddm->VidMmTransferMc, Fence = 0;
    ULONGLONG Start;
    ULONG Direction = ToSegment ? 1UL : 2UL;
    BOOLEAN ProbeDownload = SegmentId != SOFTGPU_SEGMENT_ID && !ToSegment &&
                            Size == PS4_WDDM_VIDMM_PROBE_BYTES;
    const PS4_SDMA_VIDMM_PROBE PendingProbe =
        ProbeDownload && (SegmentOffset & (sizeof(ULONG) - 1)) == 0 ?
            Wddm->VidMmPendingFenceProbeArmed : Ps4SdmaVidMmNoProbe;
    NTSTATUS Status;

    ASSERT(Wddm->VidMmTransferUnretiredFence == 0 && Size <= Wddm->VidMmTransferSize && Size <= MAXULONG);
    *DmaPending = FALSE;
    if (ToSegment)
    {
        SIZE_T Streamed = 0;

        Start = Timing ? Ps4WddmDmaVidMmTime100ns() : 0;
        if (CopyFromBacking)
            Streamed = CopyFromBacking(Staging, Backing, Size);
        else
            RtlCopyMemory(Staging, Backing, Size);
        if (Timing)
        {
            Timing->Copy100ns = Ps4WddmDmaVidMmTime100ns() - Start;
            Timing->StreamedBytes = Streamed;
        }
    }
    else if (PendingProbe != Ps4SdmaVidMmNoProbe)
        RtlFillMemory(Staging, Size, (UCHAR)PS4_WDDM_VIDMM_PROBE_CANARY);

    Status = Ps4WddmDmaSubmitVidMmCopy(Wddm, ToSegment ? Mc : StagingMc, ToSegment ? StagingMc : Mc,
                                      (ULONG)Size, PendingProbe, &Fence);
    if (!NT_SUCCESS(Status))
    {
        if (Status != STATUS_NOT_SUPPORTED)
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: VidMm copy not submitted (0x%08lx)\n", (ULONG)Status);
        return STATUS_NOT_SUPPORTED; /* No write pointer was published. */
    }

    ASSERT(Fence != 0);
    if (PendingProbe != Ps4SdmaVidMmNoProbe)
        Wddm->VidMmPendingFenceProbeArmed = Ps4SdmaVidMmNoProbe;
    Start = Timing ? Ps4WddmDmaVidMmTime100ns() : 0;
    Status = Ps4SdmaWaitFenceOnEngine(Wddm->Sdma, PS4_WDDM_VIDMM_SDMA_INSTANCE,
                                     Fence, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
    if (NT_SUCCESS(Status) && PendingProbe == Ps4SdmaVidMmAfterPrefix)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: partial-fence probe unexpectedly reported completion fence=%I64u\n",
                  Fence);
        Status = STATUS_DEVICE_HARDWARE_ERROR;
    }
    if (Timing)
        Timing->Fence100ns = Ps4WddmDmaVidMmTime100ns() - Start;
    if (NT_SUCCESS(Status) && Wddm->VidMmLateFenceProbeArmed && ProbeDownload)
    {
        /* Exercise the real ledger hold without stalling hardware or copying
         * the downloaded bytes back to the caller after the injected failure. */
        Wddm->VidMmLateFenceProbeArmed = FALSE;
        Wddm->VidMmLateFenceProbePending = TRUE;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: late-fence probe deferred completed download fence=%I64u\n",
                  Fence);
        Status = STATUS_IO_TIMEOUT;
    }
    if (!NT_SUCCESS(Status))
    {
        if (PendingProbe != Ps4SdmaVidMmNoProbe)
        {
            Wddm->VidMmPendingFenceProbeSubmitted = PendingProbe;
            Wddm->VidMmPendingFenceProbeVramOffset = SegmentOffset;
        }
        Wddm->VidMmTransferUnretiredFence = Fence;
        *DmaPending = TRUE;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: VidMm staging quarantined (upload=%u fence=%I64u status=0x%08lx)\n",
                  ToSegment, Fence, (ULONG)Status);
        return Status;
    }
    if (PendingProbe == Ps4SdmaVidMmBeforeFetch)
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: pending-fence probe did not stall fence=%I64u\n", Fence);

    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Wddm->Gmc);
    if (!ToSegment)
    {
        Start = Timing ? Ps4WddmDmaVidMmTime100ns() : 0;
        RtlCopyMemory(Backing, Staging, Size);
        if (Timing)
            Timing->Copy100ns = Ps4WddmDmaVidMmTime100ns() - Start;
    }
    if (SegmentId == SOFTGPU_SEGMENT_ID)
        Direction <<= 2;
    if (Wddm->VidMmTransferQualified && (Wddm->VidMmTransferCompletedDirections & Direction) == 0)
    {
        Wddm->VidMmTransferCompletedDirections |= Direction;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: WDDM_DMA: completed first VidMm SDMA %s (%Iu bytes, engine=%lu, fence=%I64u, reset=%I64d segment=%lu)\n",
                  ToSegment ? "upload" : "download", Size, PS4_WDDM_VIDMM_SDMA_INSTANCE,
                  Fence, Wddm->TdrResets, SegmentId);
    }
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4WddmDmaTransferPlacement(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONG SegmentId,
    _In_ ULONGLONG SegmentOffset,
    _Inout_updates_bytes_(Size) PVOID Backing,
    _In_ SIZE_T Size,
    _In_ BOOLEAN ToSegment,
    _In_opt_ PRXGK_VIDMM_COPY_FROM_BACKING CopyFromBacking,
    _Out_ PBOOLEAN DmaPending)
{
    PSOFTGPU_DEVICE Device = Wddm->Device;
    PS4_WDDM_VIDMM_RAM_TIMING Sample = {0}, Report = {0};
    ULONGLONG Mc, Start;
    KIRQL OldIrql;
    BOOLEAN AcceptTransfers, TraceRam;
    NTSTATUS Status = STATUS_NOT_SUPPORTED;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    *DmaPending = FALSE;
    TraceRam = SegmentId == SOFTGPU_SEGMENT_ID && Wddm->VidMmRamTransferEnabled;
    Start = TraceRam ? Ps4WddmDmaVidMmTime100ns() : 0;
    KeWaitForSingleObject(&Wddm->VidMmTransferLock, Executive, KernelMode, FALSE, NULL);
    if (TraceRam)
        Sample.Lock100ns = Ps4WddmDmaVidMmTime100ns() - Start;
    KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
    AcceptTransfers = Wddm->Enabled && !Wddm->Resetting;
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
    if (!AcceptTransfers || Wddm->VidMmTransferBacking == NULL || Wddm->VidMmTransferMc == 0 ||
        Size == 0 || Size > MAXULONG || Size > Wddm->VidMmTransferSize ||
        Wddm->VidMmTransferUnretiredFence != 0 || Wddm->VidMmDirectSource.Size != 0 ||
        Wddm->VidMmDirectMapUncertain)
        goto Exit;

    if (SegmentId == SOFTGPU_SEGMENT_ID)
    {
        if (!Wddm->VidMmRamTransferEnabled || (ToSegment && Wddm->VidMmRamDownloadOnly) ||
            SegmentOffset > Wddm->SlabSize ||
            Size > Wddm->SlabSize - SegmentOffset ||
            !Ps4WddmDmaTranslateSlabAddr(Wddm, Wddm->SlabPhysBase + SegmentOffset, Size, &Mc, NULL))
            goto Exit;
    }
    else
    {
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
        if (SegmentId == 0 || SegmentId != SoftGpuLocalMemorySegmentId(Device) ||
            SegmentOffset > Device->LocalMemorySize || Size > Device->LocalMemorySize - SegmentOffset)
            goto Exit;
        if (!Ps4VramTranslateReservation(&Wddm->Gmc->WddmVramReserve,
                                        (ULONGLONG)Device->LocalMemoryPhysical.QuadPart + SegmentOffset,
                                        Size, &Mc))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Exit;
        }
#else
        UNREFERENCED_PARAMETER(Device);
        goto Exit;
#endif
    }
    Status = Ps4WddmDmaTransferThroughStagingLocked(Wddm, SegmentId, Mc, SegmentOffset,
                                                     Backing, Size, ToSegment, CopyFromBacking,
                                                     TraceRam ? &Sample : NULL, DmaPending);
    if (TraceRam && NT_SUCCESS(Status))
    {
        PPS4_WDDM_VIDMM_RAM_TIMING Totals = &Wddm->VidMmRamTiming[ToSegment ? 1 : 0];

        Totals->Count++;
        Totals->Bytes += Size;
        Totals->StreamedBytes += Sample.StreamedBytes;
        Totals->Lock100ns += Sample.Lock100ns;
        Totals->Copy100ns += Sample.Copy100ns;
        Totals->Fence100ns += Sample.Fence100ns;
        Totals->Total100ns += Ps4WddmDmaVidMmTime100ns() - Start;
        if (Totals->Count == 1 || Totals->Count % 128 == 0)
            Report = *Totals;
    }

Exit:
    KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
    if (Report.Count != 0)
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: VIDMM_RAM_TIMING direction=%s count=%I64u bytes=%I64u wc_stream_bytes=%I64u "
                  "lock_100ns=%I64u copy_100ns=%I64u fence_100ns=%I64u total_100ns=%I64u\n",
                  ToSegment ? "upload" : "download", Report.Count, Report.Bytes, Report.StreamedBytes,
                  Report.Lock100ns, Report.Copy100ns, Report.Fence100ns, Report.Total100ns);
    return Status;
}

static VOID
Ps4WddmWaitForVidMmTransfer(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    /* The gate is closed. Wait for a transfer that passed it to publish its
     * fence (or exit without submitting) before checking the rings. */
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL && (!Wddm->Enabled || Wddm->Resetting));
    KeWaitForSingleObject(&Wddm->VidMmTransferLock, Executive, KernelMode, FALSE, NULL);
    KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
}

static VOID
Ps4WddmDmaCloseAdmission(_Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    KIRQL OldIrql;

    if (Wddm->Initialized)
    {
        KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
        Wddm->Enabled = FALSE;
        Wddm->RestartReady = FALSE;
        Wddm->TimerArmed = FALSE;
        Wddm->TimerDeadline100ns = 0;
        KeReleaseSpinLock(&Wddm->Lock, OldIrql);

        Ps4WddmWaitForVidMmTransfer(Wddm);
        KeCancelTimer(&Wddm->WatchdogTimer);
        KeFlushQueuedDpcs();
    }
    else
        Wddm->RestartReady = FALSE;
}

NTSTATUS
Ps4WddmDmaQuiesceForWarmRestart(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_SDMA_STATE Sdma)
{
    NTSTATUS Status;

    Ps4WddmDmaCloseAdmission(Wddm);
    if (Wddm->SlabMapUncertain ||
        Wddm->VidMmDirectSource.Size != 0 || Wddm->VidMmDirectMapUncertain)
        return STATUS_DEVICE_BUSY;
    if (Wddm->Gmc != NULL && Wddm->Gmc->GartMdlInvalidationFailed)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: warm restart blocked by GART quarantine\n");
        return STATUS_DEVICE_NOT_READY;
    }
    Status = Ps4WddmDrainEngines(Gfx, Sdma, 500UL);
    if (Status == STATUS_SUCCESS && Gfx->ComputeQueuePublished)
        Status = Ps4Gfx7StopComputeQueue(Gfx);
    if (Status == STATUS_SUCCESS && Wddm->Gmc != NULL &&
        Wddm->Gmc->GartMdlInvalidationFailed)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: warm restart blocked by GART quarantine\n");
        Status = STATUS_DEVICE_NOT_READY;
    }

    /* Even on success the stub still needs all ring, writeback and GART backing. */
    return Status;
}

NTSTATUS
Ps4WddmDmaResumeAfterPower(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    KIRQL OldIrql;
    NTSTATUS Status;

    if (Wddm == NULL || !Wddm->Initialized)
        return STATUS_SUCCESS;

    KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
    if (Wddm->Resetting || Wddm->FaultedFence != 0 || Wddm->SlabMapUncertain ||
        Wddm->VidMmDirectMapUncertain ||
        (Wddm->Gmc != NULL && Wddm->Gmc->GartMdlInvalidationFailed) ||
        (Wddm->Gfx != NULL && Wddm->Gfx->ResetQuarantined))
    {
        Status = STATUS_DEVICE_NOT_READY;
    }
    else
    {
        Wddm->Enabled = TRUE;
        Wddm->RestartReady = FALSE;
        Status = STATUS_SUCCESS;
    }
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
    return Status;
}

NTSTATUS
Ps4WddmDmaShutdown(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_SDMA_STATE Sdma)
{
    NTSTATUS Status;

    Ps4WddmDmaCloseAdmission(Wddm);

    /* Retry a failed startup stop or a previous teardown before the general
     * drain check, which deliberately rejects a published, disabled HQD. */
    Status = STATUS_SUCCESS;
    if (Gfx->ComputeQueuePublished && !Gfx->ComputeRing.Ready)
        Status = Ps4Gfx7StopComputeQueue(Gfx);
    if (Status == STATUS_SUCCESS)
        Status = Ps4WddmDrainEngines(Gfx, Sdma, 500UL);
    if (Status == STATUS_SUCCESS && Gfx->ComputeQueuePublished)
        Status = Ps4Gfx7StopComputeQueue(Gfx);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: stop left DMA ownership intact (0x%08lx)\n",
                  (ULONG)Status);
        return Status;
    }
    if (Wddm->Gmc != NULL && Wddm->Gmc->GartMdlInvalidationFailed)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: stop blocked by GART quarantine\n");
        return STATUS_DEVICE_NOT_READY;
    }

    if (Wddm->SlabMapUncertain)
        return STATUS_DEVICE_NOT_READY;
    if (!Wddm->Initialized)
        return STATUS_SUCCESS;

    Ps4WddmRaiseClock(Wddm, FALSE);
    if (Wddm->VidMmDirectMapUncertain)
        return STATUS_DEVICE_NOT_READY;
    if (Wddm->VidMmDirectSource.Size != 0)
    {
        Status = Ps4Gmc7GartUnmapExternal(Wddm->Gmc, &Wddm->VidMmDirectSource);
        if (Status != STATUS_SUCCESS)
            return Status;
    }
    if (Wddm->SlabGart.GpuMcAddr != 0)
    {
        Status = Ps4Gmc7GartUnmapExternal(Wddm->Gmc, &Wddm->SlabGart);
        if (!NT_SUCCESS(Status))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: stop retained the slab (0x%08lx)\n", (ULONG)Status);
            return Status;
        }
    }

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: WDDM_DMA: shutdown stats hwSubmits=%I64d blts=%I64d overlap=%I64d "
              "fills=%I64d linFills=%I64d nops=%I64d gfx3dSubmits=%I64d draws=%I64d "
              "clears=%I64d gfxBlts=%I64d 3dCopies=%I64d pumps=%I64d deferSw=%I64d wd=%I64d "
              "dmaFaults=%I64d tdrResets=%I64d preemptRequests=%I64d preemptions=%I64d\n",
              Wddm->HwSubmits, Wddm->HwBlts, Wddm->HwOverlapBlts,
              Wddm->HwFills, Wddm->HwLinearFills, Wddm->HwNops,
              Wddm->HwGfx3dSubmits, Wddm->HwGfx3dDraws,
              Wddm->HwGfx3dClears, Wddm->HwGfx3dBlts, Wddm->Hw3dSdmaCopies,
              Wddm->QueuedHwPumps, Wddm->DeferredSoftGpu, Wddm->WatchdogTicks,
              Wddm->DmaFaults, Wddm->TdrResets, Wddm->PreemptionRequests,
              Wddm->PreemptionsCompleted);

    if (Wddm->Gfx3dReady && Wddm->Gmc != NULL)
    {
        Ps4Gmc7GttFree(Wddm->Gmc, &Wddm->GfxIbPool);
        if (Wddm->GfxIbPool.Size != 0)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: stop retained the GTT command pool\n");
            return STATUS_DEVICE_NOT_READY;
        }
        Wddm->Gfx3dReady = FALSE;
        Wddm->GfxIbSlotCount = 0;
    }

    if (Wddm->BounceAllocated && Wddm->Gmc != NULL)
    {
        Ps4Gmc7VramFree(Wddm->Gmc, &Wddm->BounceVram);
        Wddm->BounceAllocated = FALSE;
    }

    if (Wddm->PendingRing != NULL)
    {
        ExFreePoolWithTag(Wddm->PendingRing, PS4_WDDM_POOL_TAG);
        Wddm->PendingRing = NULL;
    }

    Wddm->Initialized = FALSE;
    return STATUS_SUCCESS;
}

/* Whether a submission may still wait on its ring for the other engine. */
static BOOLEAN
Ps4WddmEngineWaitOutstanding(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ ULONGLONG DoneSdma,
    _In_ ULONGLONG DoneGfx)
{
    return DoneSdma < Wddm->WaitingSdmaFence || DoneGfx < Wddm->WaitingGfxFence;
}

static NTSTATUS
Ps4WddmDmaResetNode(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ BOOLEAN Preemption,
    _Inout_opt_ PULONG LastCompletedFence)
{
    KIRQL FenceIrql;
    KIRQL WddmIrql;
    ULONG DroppedSlots;
    LONG64 ResetCount;
    BOOLEAN HadHeadSlot = FALSE;
    PS4_WDDM_SLOT_STATE HeadState = Ps4WddmSlotFree;
    PS4_WDDM_ENGINE HeadEngine = Ps4WddmEngineNone;
    ULONG HeadWddmFence = 0;
    ULONGLONG HeadHwFence = 0;
    NTSTATUS Status;
    BOOLEAN ResetGfxForPreemption = FALSE;
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    ULONGLONG RecoveryFence = 0;
#endif

    if (Wddm->Initialized)
    {
        KeAcquireSpinLock(&Wddm->Lock, &WddmIrql);
        Wddm->Resetting = TRUE;
        Wddm->RestartReady = FALSE;
        Wddm->TimerArmed = FALSE;
        Wddm->TimerDeadline100ns = 0;
        KeReleaseSpinLock(&Wddm->Lock, WddmIrql);

        Ps4WddmWaitForVidMmTransfer(Wddm);
        KeCancelTimer(&Wddm->WatchdogTimer);
        KeFlushQueuedDpcs();
    }
    else
        Wddm->RestartReady = FALSE;

    ResetGfxForPreemption = Preemption && Gfx->Initialized &&
        Ps4Gfx7QueryCompletedFence(Gfx, FALSE) < Gfx->GfxRing.NextFence;
    if (ResetGfxForPreemption && Wddm->Initialized)
    {
        /* The recovery fence of a GFX reset also releases the copies that wait for the aborted
         * draws. They would run before the draws are submitted again. Drain the engines
         * instead, and leave a hang to TDR, which does not submit the work again. */
        KeAcquireSpinLock(&Device->FenceLock, &FenceIrql);
        KeAcquireSpinLock(&Wddm->Lock, &WddmIrql);
        if (Ps4WddmEngineWaitOutstanding(Wddm, Ps4SdmaQueryCompletedFence(Sdma),
                                         Ps4Gfx7QueryCompletedFence(Gfx, FALSE)))
            ResetGfxForPreemption = FALSE;
        KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
        KeReleaseSpinLock(&Device->FenceLock, FenceIrql);
    }
    if (ResetGfxForPreemption)
    {
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
        NTSTATUS ResetStatus =
            Ps4Gfx7ResetEngineForWddm(Gfx, &RecoveryFence);

        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: WDDM_DMA: GFX preemption reset result=0x%08lx recovery=%I64u\n",
                  (ULONG)ResetStatus, RecoveryFence);
        Status = ResetStatus;
#else
        Status = STATUS_NOT_SUPPORTED;
#endif
        if (NT_SUCCESS(Status))
            Status = Ps4WddmDrainEngines(Gfx, Sdma, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
    }
    else
    {
        Status = Ps4WddmDrainEngines(Gfx, Sdma, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
    }
    if (!Preemption && Status == STATUS_IO_TIMEOUT && Gfx->Initialized &&
        Ps4Gfx7QueryCompletedFence(Gfx, FALSE) < Gfx->GfxRing.NextFence)
    {
        Ps4Gfx7RecoverFromTimeout(Gfx);
        Status = Ps4WddmDrainEngines(Gfx, Sdma, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
    }
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    if (!Preemption && !NT_SUCCESS(Status) && Gfx->Initialized &&
        Ps4Gfx7CheckDrained(Gfx) != STATUS_SUCCESS)
    {
        NTSTATUS ResetStatus =
            Ps4Gfx7ResetEngineForWddm(Gfx, &RecoveryFence);

        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: WDDM_DMA: GFX engine reset result=0x%08lx recovery=%I64u\n",
                  (ULONG)ResetStatus, RecoveryFence);
        if (NT_SUCCESS(ResetStatus))
            Status = Ps4WddmDrainEngines(Gfx, Sdma, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
    }
#endif
    if (Status == STATUS_IO_TIMEOUT && Wddm->Initialized && Wddm->VidMmTransferQualified &&
        Ps4Gfx7CheckDrained(Gfx) == STATUS_SUCCESS)
    {
        KeWaitForSingleObject(&Wddm->VidMmTransferLock, Executive, KernelMode, FALSE, NULL);
        if (Wddm->VidMmTransferUnretiredFence != 0 &&
            !Wddm->VidMmLateFenceProbePending && !Wddm->VidMmTransferCancelled)
        {
            NTSTATUS RecoverStatus = Ps4SdmaRecoverVidMmFence(Sdma, PS4_WDDM_VIDMM_SDMA_INSTANCE,
                Wddm->VidMmTransferUnretiredFence, &Wddm->VidMmTransferCancelled);

            if (NT_SUCCESS(RecoverStatus))
                Status = Ps4WddmDrainEngines(Gfx, Sdma, PS4_WDDM_RESET_FENCE_TIMEOUT_MS);
            else
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: isolated VidMm recovery unconfirmed (0x%08lx)\n",
                          (ULONG)RecoverStatus);
        }
        KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
    }
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: %s left DMA ownership intact (0x%08lx)\n",
                  Preemption ? "preemption" : "TDR",
                  (ULONG)Status);
        return Status;
    }
    if (!Wddm->Initialized)
    {
        Wddm->RestartReady = TRUE;
        return STATUS_SUCCESS;
    }

    Status = Wddm->Gmc != NULL && Wddm->Gmc->Initialized ?
        Ps4Gmc7ConfirmGartTlb(Wddm->Gmc) : STATUS_DEVICE_NOT_READY;
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: %s left GART-backed submissions intact (0x%08lx)\n",
                  Preemption ? "preemption" : "TDR",
                  (ULONG)Status);
        return Status;
    }

    KeAcquireSpinLock(&Device->FenceLock, &FenceIrql);
    KeAcquireSpinLock(&Wddm->Lock, &WddmIrql);

    if (Preemption && !ResetGfxForPreemption && Wddm->PendingRing != NULL)
    {
        ULONGLONG DoneSdma = Ps4SdmaQueryCompletedFence(Wddm->Sdma);
        ULONGLONG DoneGfx = Wddm->Gfx != NULL && Wddm->Gfx->Initialized ?
            Ps4Gfx7QueryCompletedFence(Wddm->Gfx, FALSE) : 0ULL;
        BOOLEAN CompletionPending = FALSE;

        if (Wddm->PendingHead != Wddm->PendingTail)
        {
            const PS4_WDDM_PENDING_SLOT *Head =
                &Wddm->PendingRing[Wddm->PendingHead %
                                  PS4_WDDM_PENDING_RING_SIZE];
            CompletionPending = Head->NextOffset >= Head->EndOffset &&
                Ps4WddmSlotHwDone(Head, DoneSdma, DoneGfx);
        }
        if (CompletionPending &&
            Ps4WddmReclaimCompletedHeadLocked(Wddm, Device) == 0)
        {
            KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
            KeReleaseSpinLock(&Device->FenceLock, FenceIrql);
            Ps4GpuLog(Ps4GpuLogError,
                      "ps4gpu: WDDM preemption could not publish drained prefix\n");
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
    }
    if (Preemption && LastCompletedFence != NULL)
        *LastCompletedFence = Device->Engines[SOFTGPU_NODE_3D].CompletedFence;

    DroppedSlots = Wddm->PendingTail - Wddm->PendingHead;
    if (DroppedSlots != 0 && Wddm->PendingRing != NULL)
    {
        ULONG HeadIdx = Wddm->PendingHead & (PS4_WDDM_PENDING_RING_SIZE - 1UL);
        HadHeadSlot = TRUE;
        HeadState = Wddm->PendingRing[HeadIdx].State;
        HeadEngine = Wddm->PendingRing[HeadIdx].Engine;
        HeadWddmFence = Wddm->PendingRing[HeadIdx].WddmFenceId;
        HeadHwFence = Wddm->PendingRing[HeadIdx].HwFence;
    }
    if (Wddm->PendingRing != NULL)
    {
        ULONG Index;
        for (Index = 0; Index < PS4_WDDM_PENDING_RING_SIZE; ++Index)
            Ps4WddmReleaseVirtualDmaCopyLocked(&Wddm->PendingRing[Index]);
        SIZE_T RingAllocBytes =
            (sizeof(PS4_WDDM_PENDING_SLOT) + sizeof(BOOLEAN)) * PS4_WDDM_PENDING_RING_SIZE;
        RtlZeroMemory(Wddm->PendingRing, RingAllocBytes);
    }
    Wddm->PendingHead = 0;
    Wddm->PendingTail = 0;
    Wddm->SwHandoffActive = FALSE;
    Wddm->SwHandoffFence = 0;
    Wddm->FaultedFence = 0;
    Wddm->FaultStatus = STATUS_SUCCESS;
    Wddm->FaultReported = FALSE;
    InterlockedExchange(&Wddm->PendingNotifyDpc, 0);
    RtlZeroMemory(Wddm->GfxIbSlotFence, sizeof(Wddm->GfxIbSlotFence));

    if (Wddm->Gfx3d != NULL && Wddm->Gfx3d->Initialized)
    {
        InterlockedExchange(&Wddm->Gfx3d->BaseStateInitialized, 0);
        InterlockedExchange(&Wddm->Gfx3d->WddmNeedsClearState, 1);
    }

    Wddm->VidMmTransferCompletedDirections = 0;
    ResetCount = Preemption ?
        InterlockedCompareExchange64(&Wddm->PreemptionRequests, 0, 0) :
        InterlockedIncrement64(&Wddm->TdrResets);
    Wddm->RestartReady = TRUE;

    KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
    KeReleaseSpinLock(&Device->FenceLock, FenceIrql);

    Ps4GpuLog(Ps4GpuLogError,
              "ps4gpu: WDDM_DMA: %s reset #%I64d cleared %lu pending slots "
              "(head=%u eng=%u state=%u wddmFence=%lu hwFence=%I64u)\n",
              Preemption ? "preemption" : "TDR",
              ResetCount, DroppedSlots,
              HadHeadSlot ? 1U : 0U, (ULONG)HeadEngine, (ULONG)HeadState, HeadWddmFence, HeadHwFence);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4WddmDmaResetFromTimeout(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_SDMA_STATE Sdma)
{
    return Ps4WddmDmaResetNode(Wddm, Device, Gfx, Sdma, FALSE, NULL);
}

NTSTATUS
Ps4WddmDmaRestartFromTimeout(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    KIRQL WddmIrql;

    if (!Wddm->Initialized)
    {
        if (!Wddm->RestartReady)
            return STATUS_INVALID_DEVICE_STATE;
        Wddm->RestartReady = FALSE;
        Wddm->Preempting = FALSE;
        Wddm->PreemptionFenceId = 0;
        return STATUS_SUCCESS;
    }

    KeWaitForSingleObject(&Wddm->VidMmTransferLock, Executive, KernelMode, FALSE, NULL);
    if (Wddm->VidMmTransferUnretiredFence != 0 || Wddm->VidMmDirectSource.Size != 0 ||
        Wddm->VidMmDirectMapUncertain)
    {
        KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: restart blocked by an unreaped VidMm transfer\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    KeAcquireSpinLock(&Wddm->Lock, &WddmIrql);
    if (!Wddm->RestartReady)
    {
        KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
        KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (Wddm->Gmc != NULL && Wddm->Gmc->GartMdlInvalidationFailed)
    {
        KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
        KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: WDDM_DMA: restart blocked by GART quarantine\n");
        return STATUS_DEVICE_NOT_READY;
    }
    Wddm->RestartReady = FALSE;
    Wddm->Resetting = FALSE;
    Wddm->Preempting = FALSE;
    Wddm->PreemptionFenceId = 0;
    KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
    KeReleaseMutex(&Wddm->VidMmTransferLock, FALSE);

    Ps4GpuLog(Ps4GpuLogTrace,
              "ps4gpu: WDDM_DMA: recovery restart complete\n");
    return STATUS_SUCCESS;
}

/*
 * Called from SoftGpuPlatformSubmitCommand at DISPATCH_LEVEL with
 * Device->FenceLock ALREADY HELD.
 *
 * CRITICAL WDDM CONTRACT: LiberNT dxgkrnl bugchecks 0x119(0x2) if
 * DxgkDdiSubmitCommand returns any failure NTSTATUS. When enabled, we NEVER
 * return STATUS_DEVICE_BUSY — temporary ring pressure, IB pool pressure, or
 * cross-engine/mixed SW-HW ordering is absorbed in PendingRing and pumped
 * automatically by Ps4WddmDmaProcessDpc (driven by SDMA0_TRAP & CP_EOP MSI).
 * Permanent failures are reported through the DMA fault interrupt.
 */
NTSTATUS
Ps4WddmDmaSubmitCommand(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGKARG_SUBMITCOMMAND *SubmitCommand)
{
    PSOFTGPU_ENGINE Engine;
    PSOFTGPU_CONTEXT Context;
    PSOFTGPU_PROCESS Process = NULL;
    PPS4_WDDM_PENDING_SLOT Slot;
    BOOLEAN SoftGpuBusy;
    BOOLEAN CanPipeline;
    PS4_WDDM_ENGINE ActiveEngine = Ps4WddmEngineNone;
    BOOLEAN NullRendering;
    const UCHAR *DmaVa;
    PS4_WDDM_ENGINE EmitEngine = Ps4WddmEngineNone;
    ULONGLONG HwFence = 0;
    ULONG NextOffset = 0;
    NTSTATUS EmitStatus;
    ULONG PendingCount;
    ULONGLONG Begin;
    KIRQL OldIrql;

    if (Wddm == NULL || !Wddm->Enabled || Device == NULL || SubmitCommand == NULL)
        return STATUS_NOT_SUPPORTED;

    if (SubmitCommand->NodeOrdinal != SOFTGPU_NODE_3D ||
        SubmitCommand->EngineOrdinal != 0)
    {
        return STATUS_NOT_SUPPORTED;
    }

    Engine = &Device->Engines[SOFTGPU_NODE_3D];
    NullRendering = SubmitCommand->Flags.NullRendering ? TRUE : FALSE;

    if (!NullRendering &&
        (SubmitCommand->DmaBufferPhysicalAddress.QuadPart == 0 ||
         SubmitCommand->DmaBufferSubmissionEndOffset <=
             SubmitCommand->DmaBufferSubmissionStartOffset))
    {
        /* Let softgpu's standard validation handle malformed parameters */
        return STATUS_NOT_SUPPORTED;
    }

    DmaVa = Ps4WddmGetDmaView(SubmitCommand);
    Context = (PSOFTGPU_CONTEXT)SubmitCommand->hContext;
    if (Context != NULL && Context->Magic == SOFTGPU_CONTEXT_MAGIC)
        Process = Context->Process;

    KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
    if (!Wddm->Enabled || Wddm->Resetting)
    {
        KeReleaseSpinLock(&Wddm->Lock, OldIrql);
        return STATUS_NOT_SUPPORTED;
    }

    if (Wddm->FaultedFence != 0)
    {
        Engine->CurrentFence = SubmitCommand->SubmissionFenceId;
        KeReleaseSpinLock(&Wddm->Lock, OldIrql);
        return STATUS_SUCCESS;
    }

    if (Ps4WddmFailOnGartQuarantineLocked(Wddm, SubmitCommand->SubmissionFenceId))
    {
        Engine->CurrentFence = SubmitCommand->SubmissionFenceId;
        Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
        KeReleaseSpinLock(&Wddm->Lock, OldIrql);
        return STATUS_SUCCESS;
    }

    PendingCount = Wddm->PendingTail - Wddm->PendingHead;
    ASSERT(PendingCount <= PS4_WDDM_PENDING_RING_SIZE);
    if (PendingCount >= PS4_WDDM_PENDING_RING_SIZE)
    {
        (VOID)Ps4WddmReclaimCompletedHeadLocked(Wddm, Device);
        if (Wddm->PendingTail - Wddm->PendingHead >= PS4_WDDM_PENDING_RING_SIZE)
        {
            Engine->CurrentFence = SubmitCommand->SubmissionFenceId;
            Ps4WddmFailLocked(Wddm, SubmitCommand->SubmissionFenceId,
                              STATUS_INSUFFICIENT_RESOURCES);
            Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
            KeReleaseSpinLock(&Wddm->Lock, OldIrql);
            return STATUS_SUCCESS;
        }
    }

    if (Wddm->Times.Enabled != 0)
    {
        Wddm->Times.Submits++;
        Wddm->Times.QueuedAhead += Wddm->PendingTail - Wddm->PendingHead;
    }

    SoftGpuBusy = Ps4WddmSoftGpuEngineBusyLocked(Wddm, Device);
    CanPipeline = Ps4WddmGetPipelineStateLocked(Wddm, &ActiveEngine);

    /* Fast path: immediately emit onto active engine (or either engine if idle) */
    if (!SoftGpuBusy && CanPipeline)
    {
        BOOLEAN IsPs43d = FALSE;

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
        if (InterlockedCompareExchange(&Wddm->PreemptionProbeArmed, 0, 1) == 1)
        {
            ULONG SlotIdx = Wddm->GfxIbNextSlot;
            PUCHAR SlotCpu = (PUCHAR)Wddm->GfxIbPool.CpuVa +
                             (SIZE_T)SlotIdx * PS4_WDDM_GFX_IB_SLOT_SIZE;
            ULONGLONG SlotMc = Wddm->GfxIbPool.GpuMcAddr +
                               (ULONGLONG)SlotIdx * PS4_WDDM_GFX_IB_SLOT_SIZE;

            EmitStatus = Ps4Gfx7SubmitPreemptionHold(
                Wddm->Gfx, (PULONG)SlotCpu, SlotMc, &HwFence);
            if (NT_SUCCESS(EmitStatus))
            {
                Slot = &Wddm->PendingRing[Wddm->PendingTail %
                                         PS4_WDDM_PENDING_RING_SIZE];
                RtlZeroMemory(Slot, sizeof(*Slot));
                Slot->WddmFenceId = SubmitCommand->SubmissionFenceId;
                if (!Ps4WddmTransitionSlotLocked(
                        Wddm, Slot, Slot->WddmFenceId, Ps4WddmSlotHwInFlight))
                {
                    Engine->CurrentFence = Slot->WddmFenceId;
                    Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
                    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
                    return STATUS_SUCCESS;
                }
                Slot->Engine = Ps4WddmEngineGfx;
                Slot->HwFence = HwFence;
                Slot->DmaPhys = SubmitCommand->DmaBufferPhysicalAddress;
                Slot->DmaVa = DmaVa;
                Slot->DmaGpuVa = SubmitCommand->DmaBufferVirtualAddress;
                Slot->VirtualAddressing =
                    SubmitCommand->DmaBufferVirtualAddress != 0;
                Slot->StartOffset = SubmitCommand->DmaBufferSubmissionStartOffset;
                Slot->NextOffset = SubmitCommand->DmaBufferSubmissionEndOffset;
                Slot->EndOffset = SubmitCommand->DmaBufferSubmissionEndOffset;
                Slot->NullRendering = NullRendering;
                Ps4WddmSnapshotSubmissionOwner(Slot, Process);
                *Ps4WddmSlotIsPs43dPtr(Wddm, Wddm->PendingTail) = TRUE;
                Wddm->PendingTail++;
                Wddm->GfxIbSlotFence[SlotIdx] = HwFence;
                Wddm->GfxIbNextSlot = (SlotIdx + 1UL) % Wddm->GfxIbSlotCount;
                Wddm->LastGfxFence = HwFence;
                Engine->CurrentFence = SubmitCommand->SubmissionFenceId;
                Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_WATCHDOG_MS);
                Ps4GpuLog(Ps4GpuLogProbe,
                          "ps4gpu: WDDM preemption probe armed on fence=%lu hw=%I64u\n",
                          SubmitCommand->SubmissionFenceId, HwFence);
                KeReleaseSpinLock(&Wddm->Lock, OldIrql);
                return STATUS_SUCCESS;
            }

            Engine->CurrentFence = SubmitCommand->SubmissionFenceId;
            Ps4WddmFailLocked(Wddm, SubmitCommand->SubmissionFenceId, EmitStatus);
            Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
            KeReleaseSpinLock(&Wddm->Lock, OldIrql);
            return STATUS_SUCCESS;
        }
#endif

        Begin = Ps4WddmTimesBegin(Wddm);
        EmitStatus = Ps4WddmTryEmitHwDma(
            Wddm,
            SubmitCommand->DmaBufferPhysicalAddress,
            DmaVa,
            SubmitCommand->DmaBufferSubmissionStartOffset,
            SubmitCommand->DmaBufferSubmissionEndOffset,
            NullRendering,
            ActiveEngine,
            &EmitEngine,
            &HwFence,
            &NextOffset,
            &IsPs43d);
        Ps4WddmTimesEmittedLocked(
            Wddm, Begin, EmitStatus == STATUS_DEVICE_BUSY ||
            (NT_SUCCESS(EmitStatus) && !Wddm->GfxEngineWait &&
             NextOffset < SubmitCommand->DmaBufferSubmissionEndOffset));

        if (NT_SUCCESS(EmitStatus))
        {
            Slot = &Wddm->PendingRing[Wddm->PendingTail % PS4_WDDM_PENDING_RING_SIZE];
            RtlZeroMemory(Slot, sizeof(*Slot));
            Slot->WddmFenceId = SubmitCommand->SubmissionFenceId;
            if (!Ps4WddmTransitionSlotLocked(
                    Wddm, Slot, Slot->WddmFenceId, Ps4WddmSlotHwInFlight))
            {
                Engine->CurrentFence = Slot->WddmFenceId;
                Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
                KeReleaseSpinLock(&Wddm->Lock, OldIrql);
                return STATUS_SUCCESS;
            }
            Slot->Engine = EmitEngine;
            Slot->HwFence = HwFence;
            Slot->DmaPhys = SubmitCommand->DmaBufferPhysicalAddress;
            Slot->DmaVa = DmaVa;
            Slot->DmaGpuVa = SubmitCommand->DmaBufferVirtualAddress;
            Slot->VirtualAddressing =
                SubmitCommand->DmaBufferVirtualAddress != 0;
            Slot->StartOffset = SubmitCommand->DmaBufferSubmissionStartOffset;
            Slot->NextOffset = NextOffset;
            Slot->EndOffset = SubmitCommand->DmaBufferSubmissionEndOffset;
            Slot->NullRendering = NullRendering;
            Ps4WddmSnapshotSubmissionOwner(Slot, Process);
            *Ps4WddmSlotIsPs43dPtr(Wddm, Wddm->PendingTail) = IsPs43d;
            Wddm->PendingTail++;
            Engine->CurrentFence = SubmitCommand->SubmissionFenceId;

            if (EmitEngine == Ps4WddmEngineNone && NextOffset >= Slot->EndOffset)
            {
                /* Pure no-op 3D submission: retire immediately if at head */
                (VOID)Ps4WddmReclaimCompletedHeadLocked(Wddm, Device);
                if (Wddm->PendingHead != Wddm->PendingTail)
                    Ps4WddmArmTimerLocked(Wddm, Ps4WddmInFlightPollDelayMs(Wddm, Ps4WddmHeadEngineLocked(Wddm)));
            }
            else if (EmitEngine == Ps4WddmEngineNone && NextOffset < Slot->EndOffset)
            {
                /* Skipped a leading unknown/no-op record; pump rest in DPC */
                Slot->StartOffset = NextOffset;
                if (!Ps4WddmTransitionSlotLocked(
                        Wddm, Slot, Slot->WddmFenceId, Ps4WddmSlotQueuedHw))
                {
                    Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
                    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
                    return STATUS_SUCCESS;
                }
                if (Device->DxgkInterface.DxgkCbQueueDpc != NULL)
                    Device->DxgkInterface.DxgkCbQueueDpc(Device->DxgkInterface.DeviceHandle);
                Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
            }
            else
            {
                /* The rest of the buffer does not have to wait for this chunk. */
                if (Wddm->GfxEngineWait && NextOffset < Slot->EndOffset)
                    (VOID)KeInsertQueueDpc(&Wddm->RetireDpc, NULL, NULL);
                Ps4WddmArmTimerLocked(Wddm, Ps4WddmInFlightPollDelayMs(Wddm, EmitEngine));
            }

            KeReleaseSpinLock(&Wddm->Lock, OldIrql);
            return STATUS_SUCCESS;
        }

        if (IsPs43d && EmitStatus != STATUS_DEVICE_BUSY)
        {
            Engine->CurrentFence = SubmitCommand->SubmissionFenceId;
            Ps4WddmFailLocked(Wddm, SubmitCommand->SubmissionFenceId, EmitStatus);
            Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
            KeReleaseSpinLock(&Wddm->Lock, OldIrql);
            return STATUS_SUCCESS;
        }

        if (EmitStatus == STATUS_NOT_SUPPORTED && Wddm->PendingHead == Wddm->PendingTail)
        {
            /*
             * Zero HW work is in flight and this packet needs SoftGpu's
             * native WDDM 2.0 executor (PAGE, SIGNAL_FENCE, WAIT_FENCE,
             * or fault path): hand directly back to SoftGpuDdiSubmitCommand!
             */
            Wddm->SwHandoffActive = TRUE;
            Wddm->SwHandoffFence = SubmitCommand->SubmissionFenceId;
            InterlockedIncrement64(&Wddm->DeferredSoftGpu);
            KeReleaseSpinLock(&Wddm->Lock, OldIrql);
            return STATUS_NOT_SUPPORTED;
        }

        /*
         * Either cross-engine barrier / ring / IB-pool backpressure
         * (STATUS_DEVICE_BUSY -> QueuedHw) or a non-HW packet arrived while
         * HW is still in flight (STATUS_NOT_SUPPORTED -> QueuedSoftGpu).
         * Queue strictly in FIFO!
         */
        Slot = &Wddm->PendingRing[Wddm->PendingTail % PS4_WDDM_PENDING_RING_SIZE];
        RtlZeroMemory(Slot, sizeof(*Slot));
        Slot->WddmFenceId = SubmitCommand->SubmissionFenceId;
        if (!Ps4WddmTransitionSlotLocked(
                Wddm, Slot, Slot->WddmFenceId,
                EmitStatus == STATUS_DEVICE_BUSY
                    ? Ps4WddmSlotQueuedHw
                    : Ps4WddmSlotQueuedSoftGpu))
        {
            Engine->CurrentFence = Slot->WddmFenceId;
            Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
            KeReleaseSpinLock(&Wddm->Lock, OldIrql);
            return STATUS_SUCCESS;
        }
        Slot->Engine = Ps4WddmEngineNone;
        Slot->HwFence = 0;
        Slot->DmaPhys = SubmitCommand->DmaBufferPhysicalAddress;
        Slot->DmaVa = DmaVa;
        Slot->DmaGpuVa = SubmitCommand->DmaBufferVirtualAddress;
        Slot->VirtualAddressing =
            SubmitCommand->DmaBufferVirtualAddress != 0;
        Slot->StartOffset = SubmitCommand->DmaBufferSubmissionStartOffset;
        Slot->NextOffset = SubmitCommand->DmaBufferSubmissionStartOffset;
        Slot->EndOffset = SubmitCommand->DmaBufferSubmissionEndOffset;
        Slot->NullRendering = NullRendering;
        *Ps4WddmSlotIsPs43dPtr(Wddm, Wddm->PendingTail) = IsPs43d;
        Ps4WddmSnapshotSubmissionOwner(Slot, Process);
        Wddm->PendingTail++;
        Engine->CurrentFence = SubmitCommand->SubmissionFenceId;
        if (Slot->State == Ps4WddmSlotQueuedSoftGpu)
            InterlockedIncrement64(&Wddm->DeferredSoftGpu);

        Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
        KeReleaseSpinLock(&Wddm->Lock, OldIrql);
        return STATUS_SUCCESS;
    }

    /*
     * Ordered queueing path: SoftGpu SW DPC is currently running OR an
     * earlier queued/multi-chunk entry is waiting ahead of us. Queue as
     * QueuedHw so Ps4WddmDmaProcessDpc preserves strict Node-0 FIFO order.
     */
    Slot = &Wddm->PendingRing[Wddm->PendingTail % PS4_WDDM_PENDING_RING_SIZE];
    RtlZeroMemory(Slot, sizeof(*Slot));
    Slot->WddmFenceId = SubmitCommand->SubmissionFenceId;
    if (!Ps4WddmTransitionSlotLocked(
            Wddm, Slot, Slot->WddmFenceId, Ps4WddmSlotQueuedHw))
    {
        Engine->CurrentFence = Slot->WddmFenceId;
        Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
        KeReleaseSpinLock(&Wddm->Lock, OldIrql);
        return STATUS_SUCCESS;
    }
    Slot->Engine = Ps4WddmEngineNone;
    Slot->HwFence = 0;
    Slot->DmaPhys = SubmitCommand->DmaBufferPhysicalAddress;
    Slot->DmaVa = DmaVa;
    Slot->DmaGpuVa = SubmitCommand->DmaBufferVirtualAddress;
    Slot->VirtualAddressing =
        SubmitCommand->DmaBufferVirtualAddress != 0;
    Slot->StartOffset = SubmitCommand->DmaBufferSubmissionStartOffset;
    Slot->NextOffset = SubmitCommand->DmaBufferSubmissionStartOffset;
    Slot->EndOffset = SubmitCommand->DmaBufferSubmissionEndOffset;
    Slot->NullRendering = NullRendering;
    *Ps4WddmSlotIsPs43dPtr(Wddm, Wddm->PendingTail) = Ps4WddmProbeIsPs43dDma(
        Wddm,
        SubmitCommand->DmaBufferPhysicalAddress,
        DmaVa,
        SubmitCommand->DmaBufferSubmissionStartOffset,
        SubmitCommand->DmaBufferSubmissionEndOffset,
        NullRendering);
    Ps4WddmSnapshotSubmissionOwner(Slot, Process);
    Wddm->PendingTail++;
    Engine->CurrentFence = SubmitCommand->SubmissionFenceId;

    Ps4WddmArmTimerLocked(Wddm, PS4_WDDM_PUMP_MS);
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4WddmDmaSubmitCommandVirtual(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ PSOFTGPU_CONTEXT Context,
    _In_ const SOFTGPU_GPUVA_ROOT *Root,
    _In_ const DXGKARG_SUBMITCOMMANDVIRTUAL *SubmitCommand)
{
    PHYSICAL_ADDRESS Highest, Lowest = {0}, Boundary = {0};
    PVOID Copy = NULL;
    DXGKARG_SUBMITCOMMAND PhysicalSubmit;
    KIRQL FenceIrql, WddmIrql;
    ULONG Scan, FaultLevel = 0;
    ULONGLONG FaultGpuVa = 0;
    NTSTATUS Status;

    if (Wddm == NULL || Device == NULL || Context == NULL || Root == NULL ||
        SubmitCommand == NULL || SubmitCommand->DmaBufferSize == 0 ||
        Context->Process == NULL ||
        Context->Process->Magic != SOFTGPU_PROCESS_MAGIC ||
        (!SubmitCommand->Flags.NullRendering &&
         (Root->PhysicalAddress == 0 || Root->EntryCount == 0)))
    {
        return STATUS_INVALID_PARAMETER;
    }
    FaultGpuVa = SubmitCommand->DmaBufferVirtualAddress;
    if (!SubmitCommand->Flags.NullRendering)
    {
        Highest.QuadPart = MAXLONGLONG;
        Copy = MmAllocateContiguousMemorySpecifyCache(
            SubmitCommand->DmaBufferSize, Lowest, Highest, Boundary, MmCached);
        if (Copy == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;
        if (!SoftGpuReadGpuVa(Device, Root,
                              SubmitCommand->DmaBufferVirtualAddress,
                              Copy, SubmitCommand->DmaBufferSize,
                              &FaultGpuVa, &FaultLevel))
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "ps4gpu: virtual DMA copy fault va=0x%I64x bytes=%lu fault-va=0x%I64x level=%lu root=0x%I64x entries=%lu\n",
                      SubmitCommand->DmaBufferVirtualAddress,
                      SubmitCommand->DmaBufferSize,
                      FaultGpuVa,
                      FaultLevel,
                      Root->PhysicalAddress,
                      Root->EntryCount);
            MmFreeContiguousMemory(Copy);
            return STATUS_INVALID_ADDRESS;
        }
    }

    RtlZeroMemory(&PhysicalSubmit, sizeof(PhysicalSubmit));
    PhysicalSubmit.hContext = Context;
    PhysicalSubmit.DmaBufferPhysicalAddress =
        Copy != NULL ? MmGetPhysicalAddress(Copy) : (PHYSICAL_ADDRESS){0};
    PhysicalSubmit.DmaBufferSize = SubmitCommand->DmaBufferSize;
    PhysicalSubmit.DmaBufferSubmissionStartOffset = 0;
    PhysicalSubmit.DmaBufferSubmissionEndOffset = SubmitCommand->DmaBufferSize;
    PhysicalSubmit.pDmaBufferPrivateData =
        SubmitCommand->pDmaBufferPrivateData;
    PhysicalSubmit.DmaBufferPrivateDataSize =
        SubmitCommand->DmaBufferPrivateDataSize;
    PhysicalSubmit.DmaBufferPrivateDataSubmissionStartOffset = 0;
    PhysicalSubmit.DmaBufferPrivateDataSubmissionEndOffset =
        SubmitCommand->DmaBufferPrivateDataSize;
    PhysicalSubmit.SubmissionFenceId = SubmitCommand->SubmissionFenceId;
    PhysicalSubmit.VidPnSourceId = SubmitCommand->VidPnSourceId;
    PhysicalSubmit.FlipInterval = SubmitCommand->FlipInterval;
    PhysicalSubmit.Flags = SubmitCommand->Flags;
    PhysicalSubmit.EngineOrdinal = SubmitCommand->EngineOrdinal;
    PhysicalSubmit.NodeOrdinal = SubmitCommand->NodeOrdinal;
    PhysicalSubmit.DmaBufferVirtualAddress =
        SubmitCommand->DmaBufferVirtualAddress;

    KeAcquireSpinLock(&Device->FenceLock, &FenceIrql);
    Status = Ps4WddmDmaSubmitCommand(Wddm, Device, &PhysicalSubmit);
    if (Status == STATUS_NOT_SUPPORTED || !NT_SUCCESS(Status))
    {
        KeReleaseSpinLock(&Device->FenceLock, FenceIrql);
        MmFreeContiguousMemory(Copy);
        return Status;
    }

    KeAcquireSpinLock(&Wddm->Lock, &WddmIrql);
    for (Scan = Wddm->PendingHead; Scan != Wddm->PendingTail; ++Scan)
    {
        PPS4_WDDM_PENDING_SLOT Slot =
            &Wddm->PendingRing[Scan % PS4_WDDM_PENDING_RING_SIZE];

        if (Slot->WddmFenceId == SubmitCommand->SubmissionFenceId &&
            Slot->DmaPhys.QuadPart ==
                PhysicalSubmit.DmaBufferPhysicalAddress.QuadPart)
        {
            SoftGpuGpuVaRootSnapshot(Root, &Slot->Root);
            Slot->DxgkProcessHandle = Context->Process->hDxgkProcess;
            Ps4WddmClaimVirtualDmaCopy(&Slot->VirtualDmaCopy,
                                       &Slot->VirtualDmaCopySize,
                                       &Copy,
                                       SubmitCommand->DmaBufferSize);
            break;
        }
    }
    KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
    KeReleaseSpinLock(&Device->FenceLock, FenceIrql);

    if (Copy != NULL)
        MmFreeContiguousMemory(Copy);
    if (InterlockedIncrement64(&Wddm->VirtualSubmits) == 1)
    {
        Ps4GpuLog(Ps4GpuLogProbe,
                  "ps4gpu: WDDM GPUVA first virtual submit fence=%lu bytes=%lu\n",
                  SubmitCommand->SubmissionFenceId,
                  SubmitCommand->DmaBufferSize);
    }
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4WddmDmaPreemptCommand(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGKARG_PREEMPTCOMMAND *PreemptCommand)
{
    PSOFTGPU_ENGINE Engine;
    KIRQL FenceIrql;
    KIRQL WddmIrql;
    ULONG LastCompletedFence;
    NTSTATUS Status;
    ULONG Reclaimed;
    ULONGLONG DoneSdma, DoneGfx;
    BOOLEAN CompletionPending;

    PAGED_CODE();
    if (Wddm == NULL || Device == NULL || PreemptCommand == NULL ||
        Wddm->Device != Device ||
        PreemptCommand->NodeOrdinal != SOFTGPU_NODE_3D ||
        PreemptCommand->EngineOrdinal != 0 ||
        PreemptCommand->PreemptionFenceId == 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&Device->FenceLock, &FenceIrql);
    KeAcquireSpinLock(&Wddm->Lock, &WddmIrql);
    if (!Wddm->Initialized || !Wddm->Enabled || Wddm->Resetting ||
        Wddm->Preempting || Wddm->FaultedFence != 0)
    {
        KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
        KeReleaseSpinLock(&Device->FenceLock, FenceIrql);
        return STATUS_DEVICE_NOT_READY;
    }

    DoneSdma = Ps4SdmaQueryCompletedFence(Wddm->Sdma);
    DoneGfx = Wddm->Gfx != NULL && Wddm->Gfx->Initialized ?
        Ps4Gfx7QueryCompletedFence(Wddm->Gfx, FALSE) : 0ULL;
    CompletionPending = FALSE;
    if (Wddm->PendingHead != Wddm->PendingTail)
    {
        const PS4_WDDM_PENDING_SLOT *Head =
            &Wddm->PendingRing[Wddm->PendingHead %
                              PS4_WDDM_PENDING_RING_SIZE];
        CompletionPending = Head->NextOffset >= Head->EndOffset &&
            Ps4WddmSlotHwDone(Head, DoneSdma, DoneGfx);
    }
    Reclaimed = Ps4WddmReclaimCompletedHeadLocked(Wddm, Device);
    if (CompletionPending && Reclaimed == 0)
    {
        KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
        KeReleaseSpinLock(&Device->FenceLock, FenceIrql);
        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: WDDM preemption %lu could not publish completed prefix\n",
                  PreemptCommand->PreemptionFenceId);
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }

    Engine = &Device->Engines[SOFTGPU_NODE_3D];
    LastCompletedFence = Engine->CompletedFence;
    Wddm->Resetting = TRUE;
    Wddm->Preempting = TRUE;
    Wddm->PreemptionFenceId = PreemptCommand->PreemptionFenceId;
    Wddm->RestartReady = FALSE;
    InterlockedIncrement64(&Wddm->PreemptionRequests);
    KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
    KeReleaseSpinLock(&Device->FenceLock, FenceIrql);

    Status = Ps4WddmDmaResetNode(Wddm, Device, Wddm->Gfx, Wddm->Sdma,
                                 TRUE, &LastCompletedFence);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: WDDM preemption %lu failed to reset Node-0 (0x%08lx)\n",
                  PreemptCommand->PreemptionFenceId, (ULONG)Status);
        return Status;
    }

    if (!Ps4WddmNotifyPreemption(Device,
                                 PreemptCommand->PreemptionFenceId,
                                 LastCompletedFence))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: WDDM preemption %lu reset succeeded but notification failed\n",
                  PreemptCommand->PreemptionFenceId);
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }

    Status = Ps4WddmDmaRestartFromTimeout(Wddm);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: WDDM preemption %lu failed to restart Node-0 (0x%08lx)\n",
                  PreemptCommand->PreemptionFenceId, (ULONG)Status);
        return Status;
    }
    InterlockedIncrement64(&Wddm->PreemptionsCompleted);

    return STATUS_SUCCESS;
}

NTSTATUS
Ps4WddmDmaResetEngine(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ DXGKARG_RESETENGINE *ResetEngine)
{
    KIRQL OldIrql;
    NTSTATUS Status;

    PAGED_CODE();
    if (Wddm == NULL || Device == NULL || ResetEngine == NULL ||
        Wddm->Device != Device ||
        ResetEngine->NodeOrdinal != SOFTGPU_NODE_3D ||
        ResetEngine->EngineOrdinal != 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&Device->FenceLock, &OldIrql);
    ResetEngine->LastAbortedFenceId =
        Device->Engines[SOFTGPU_NODE_3D].CurrentFence;
    KeReleaseSpinLock(&Device->FenceLock, OldIrql);

    Status = Ps4WddmDmaResetFromTimeout(Wddm, Device, Wddm->Gfx, Wddm->Sdma);
    if (!NT_SUCCESS(Status))
        return Status;
    return Ps4WddmDmaRestartFromTimeout(Wddm);
}

NTSTATUS
Ps4WddmDmaCancelCommand(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ const DXGKARG_CANCELCOMMAND *CancelCommand)
{
    PHYSICAL_ADDRESS Physical = {0};
    PSOFTGPU_CONTEXT Context;
    HANDLE DxgkProcessHandle = NULL;
    KIRQL OldIrql;
    ULONG Scan;
    NTSTATUS Status = STATUS_NOT_FOUND;
    BOOLEAN VirtualAddressing;

    if (Wddm == NULL || CancelCommand == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    VirtualAddressing = CancelCommand->DmaBufferVirtualAddress != 0;
    if (VirtualAddressing)
    {
        Context = (PSOFTGPU_CONTEXT)CancelCommand->hContext;
        if (Context == NULL || Context->Magic != SOFTGPU_CONTEXT_MAGIC ||
            Context->Process == NULL ||
            Context->Process->Magic != SOFTGPU_PROCESS_MAGIC)
        {
            return STATUS_INVALID_HANDLE;
        }
        DxgkProcessHandle = Context->Process->hDxgkProcess;
    }
    else
    {
        if (CancelCommand->pDmaBuffer == NULL)
            return STATUS_NOT_SUPPORTED;
        Physical = MmGetPhysicalAddress(CancelCommand->pDmaBuffer);
        if (Physical.QuadPart <= 0)
            return STATUS_INVALID_ADDRESS;
    }

    KeAcquireSpinLock(&Wddm->Lock, &OldIrql);
    for (Scan = Wddm->PendingHead; Scan != Wddm->PendingTail; ++Scan)
    {
        PPS4_WDDM_PENDING_SLOT Slot =
            &Wddm->PendingRing[Scan % PS4_WDDM_PENDING_RING_SIZE];

        if (Slot->VirtualAddressing != VirtualAddressing ||
            Slot->StartOffset != CancelCommand->DmaBufferSubmissionStartOffset ||
            Slot->EndOffset != CancelCommand->DmaBufferSubmissionEndOffset)
        {
            continue;
        }
        if (VirtualAddressing)
        {
            if (Slot->DmaGpuVa != CancelCommand->DmaBufferVirtualAddress ||
                Slot->DxgkProcessHandle != DxgkProcessHandle)
            {
                continue;
            }
        }
        else if (Slot->DmaPhys.QuadPart != Physical.QuadPart)
        {
            continue;
        }
        if (Slot->State == Ps4WddmSlotHwInFlight)
        {
            Status = STATUS_DEVICE_BUSY;
            break;
        }
        if (Slot->State == Ps4WddmSlotQueuedHw ||
            Slot->State == Ps4WddmSlotQueuedSoftGpu)
        {
            Slot->NullRendering = TRUE;
            Status = STATUS_SUCCESS;
            break;
        }
    }
    KeReleaseSpinLock(&Wddm->Lock, OldIrql);

    if (Status == STATUS_SUCCESS)
        Ps4WddmDmaKickRetire(Wddm);
    return Status;
}

BOOLEAN
Ps4WddmDmaEngineResponsive(
    _In_ const PS4_WDDM_DMA_STATE *Wddm)
{
    return Wddm != NULL &&
           Wddm->Initialized &&
           Wddm->Enabled &&
           !Wddm->Resetting &&
           Wddm->FaultedFence == 0 &&
           (Wddm->Gfx == NULL || !Wddm->Gfx->ResetQuarantined);
}

VOID
Ps4WddmDmaProcessDpc(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device)
{
    KIRQL FenceIrql;
    KIRQL WddmIrql;
    BOOLEAN NeedNotifyDpc = FALSE;
    BOOLEAN NeedRetryTimer = FALSE;
    BOOLEAN RetireNotificationPending = FALSE;
    BOOLEAN NeedPumpDpc = FALSE;
    ULONG RetryDelayMs = PS4_WDDM_PUMP_MS;

    if (Wddm == NULL || !Wddm->Enabled || Device == NULL)
        return;

    /* Global lock order: Device->FenceLock -> Wddm->Lock -> (Sdma | Gfx) RingLock */
    KeAcquireSpinLock(&Device->FenceLock, &FenceIrql);
    if (Device->Stopped || Device->Resetting)
    {
        KeReleaseSpinLock(&Device->FenceLock, FenceIrql);
        return;
    }

    KeAcquireSpinLock(&Wddm->Lock, &WddmIrql);
    if (!Wddm->Enabled || Wddm->Resetting)
    {
        KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
        KeReleaseSpinLock(&Device->FenceLock, FenceIrql);
        return;
    }

    Ps4WddmTimesUpdateLocked(Wddm);

    if (Wddm->PendingHead == Wddm->PendingTail)
        goto Finish;

    /* Phase 1: retire completed HwInFlight entries at the head in FIFO order,
     * and re-queue any multi-chunk slot whose completed chunk still has more
     * commands remaining in [NextOffset, EndOffset). */
    {
        ULONGLONG DoneSdma = Ps4SdmaQueryCompletedFence(Wddm->Sdma);
        ULONGLONG DoneGfx = (Wddm->Gfx != NULL && Wddm->Gfx->Initialized)
            ? Ps4Gfx7QueryCompletedFence(Wddm->Gfx, FALSE)
            : 0ULL;
        ULONG MaxCompletedWddmFence = 0;
        ULONG RetiredCount = 0;
        ULONG Scan = Wddm->PendingHead;
        PPS4_WDDM_PENDING_SLOT PartialDoneSlot = NULL;
        while (Scan != Wddm->PendingTail &&
               RetiredCount < PS4_WDDM_DPC_MAX_RETIRES)
        {
            PPS4_WDDM_PENDING_SLOT Slot =
                &Wddm->PendingRing[Scan % PS4_WDDM_PENDING_RING_SIZE];
            if (!Ps4WddmSlotHwDone(Slot, DoneSdma, DoneGfx))
                break;

            if (Slot->NextOffset < Slot->EndOffset)
            {
                PartialDoneSlot = Slot;
                break;
            }

            MaxCompletedWddmFence = Slot->WddmFenceId;
            RetiredCount++;
            Scan++;
        }
        if (RetiredCount == PS4_WDDM_DPC_MAX_RETIRES &&
            Scan != Wddm->PendingTail)
        {
            NeedPumpDpc = TRUE;
        }

        if (RetiredCount != 0)
        {
            if (Ps4WddmNotifyRetireLocked(Device, MaxCompletedWddmFence))
            {
                while (Wddm->PendingHead != Scan)
                {
                    PPS4_WDDM_PENDING_SLOT CompletedSlot =
                        &Wddm->PendingRing[
                            Wddm->PendingHead % PS4_WDDM_PENDING_RING_SIZE];

                    if (!Ps4WddmTransitionSlotLocked(
                            Wddm, CompletedSlot, CompletedSlot->WddmFenceId,
                            Ps4WddmSlotFree))
                    {
                        NeedRetryTimer = TRUE;
                        goto Finish;
                    }
                    Ps4WddmReleaseVirtualDmaCopyLocked(CompletedSlot);
                    *Ps4WddmSlotIsPs43dPtr(Wddm, Wddm->PendingHead) = FALSE;
                    Wddm->PendingHead++;
                }
                NeedNotifyDpc = TRUE;
            }
            else
            {
                /* Leave head intact and retry in 1 ms so no fence is lost */
                NeedRetryTimer = TRUE;
                RetireNotificationPending = TRUE;
                RetryDelayMs = PS4_WDDM_PUMP_MS;
                PartialDoneSlot = NULL;
            }
        }

        if (PartialDoneSlot != NULL && Wddm->FaultedFence == 0)
        {
            PartialDoneSlot->StartOffset = PartialDoneSlot->NextOffset;
            if (!Ps4WddmTransitionSlotLocked(
                    Wddm, PartialDoneSlot, PartialDoneSlot->WddmFenceId,
                    Ps4WddmSlotQueuedHw))
                goto Finish;
            PartialDoneSlot->Engine = Ps4WddmEngineNone;
            PartialDoneSlot->HwFence = 0ULL;
        }
    }

    if (!NeedRetryTimer && Wddm->PendingHead != Wddm->PendingTail)
    {
        const PPS4_WDDM_PENDING_SLOT Head =
            &Wddm->PendingRing[Wddm->PendingHead % PS4_WDDM_PENDING_RING_SIZE];
        (VOID)Ps4WddmFailOnGartQuarantineLocked(Wddm, Head->WddmFenceId);
    }

    /* Phase 2: pump queued entries once preceding work has cleared, strictly
     * preserving cross-engine FIFO ordering between sDMA0, GFX7, and SoftGpu.
     * With GfxEngineWait, sDMA0 and GFX7 keep that order on their rings, so a slot
     * whose first chunks are in flight gets its next one at once. */
    if (Wddm->FaultedFence == 0 && !NeedRetryTimer &&
        Wddm->PendingHead != Wddm->PendingTail)
    {
        BOOLEAN SoftGpuBusy = Ps4WddmSoftGpuEngineBusyLocked(Wddm, Device);

        if (!SoftGpuBusy)
        {
            ULONG Scan = Wddm->PendingHead;
            ULONG DpcSteps = 0;
            ULONG Phase2Progress = 0;
            PS4_WDDM_ENGINE ActiveEngine = Ps4WddmEngineNone;

            while (Scan != Wddm->PendingTail)
            {
                if (DpcSteps >= PS4_WDDM_DPC_MAX_STEPS)
                {
                    if (Phase2Progress != 0)
                        NeedPumpDpc = TRUE;
                    break;
                }
                DpcSteps++;
                PPS4_WDDM_PENDING_SLOT Slot =
                    &Wddm->PendingRing[Scan % PS4_WDDM_PENDING_RING_SIZE];

                const BOOLEAN Partial = Slot->State == Ps4WddmSlotHwInFlight &&
                                        Slot->NextOffset < Slot->EndOffset;

                if (Slot->State == Ps4WddmSlotHwInFlight && !(Partial && Wddm->GfxEngineWait))
                {
                    if (Partial)
                    {
                        /* Wait for in-flight multi-chunk slot to finish current chunk */
                        break;
                    }
                    if (Slot->Engine != Ps4WddmEngineNone)
                    {
                        if (ActiveEngine == Ps4WddmEngineNone)
                            ActiveEngine = Slot->Engine;
                        else if (ActiveEngine != Slot->Engine && !Wddm->GfxEngineWait)
                            break;
                    }
                    Scan++;
                    continue;
                }

                if (Slot->State == Ps4WddmSlotQueuedSoftGpu)
                {
                    /*
                     * Defense in depth: never feed a 'P43D' buffer into SoftGpu.
                     */
                    if (*Ps4WddmSlotIsPs43dPtr(Wddm, Scan))
                    {
                        Ps4WddmFailLocked(Wddm, Slot->WddmFenceId,
                                          STATUS_NOT_SUPPORTED);
                        goto Finish;
                    }

                    /*
                     * Hand off to SoftGpu's native DPC ONLY when NO HW work
                     * remains ahead of this slot (Scan == PendingHead).
                     */
                    if (Scan == Wddm->PendingHead)
                    {
                        if (Ps4WddmEnqueueToSoftGpuLocked(Wddm, Device, Slot))
                        {
                            if (!Ps4WddmTransitionSlotLocked(
                                    Wddm, Slot, Slot->WddmFenceId,
                                    Ps4WddmSlotFree))
                                goto Finish;
                            Ps4WddmReleaseVirtualDmaCopyLocked(Slot);
                            *Ps4WddmSlotIsPs43dPtr(Wddm, Wddm->PendingHead) = FALSE;
                            Wddm->PendingHead++;
                            Phase2Progress++;
                            /* Wait for SoftGpu DPC before pumping newer slots */
                            if (Wddm->PendingHead != Wddm->PendingTail)
                            {
                                NeedRetryTimer = TRUE;
                                RetryDelayMs = PS4_WDDM_PUMP_MS;
                            }
                        }
                        else
                        {
                            NeedRetryTimer = TRUE;
                            RetryDelayMs = PS4_WDDM_PUMP_MS;
                        }
                    }
                    else
                    {
                        /* Waiting for earlier HwInFlight entry to complete */
                        NeedRetryTimer = TRUE;
                        RetryDelayMs = Ps4WddmInFlightPollDelayMs(Wddm, Ps4WddmHeadEngineLocked(Wddm));
                    }
                    break;
                }

                if (Slot->State == Ps4WddmSlotQueuedHw || Partial)
                {
                    PS4_WDDM_ENGINE EmitEngine = Ps4WddmEngineNone;
                    ULONGLONG HwFence = 0;
                    ULONG NextOffset = Slot->EndOffset;
                    BOOLEAN SlotIsPs43d = *Ps4WddmSlotIsPs43dPtr(Wddm, Scan);
                    BOOLEAN DetectedPs43d = FALSE;
                    const ULONGLONG Begin = Ps4WddmTimesBegin(Wddm);
                    NTSTATUS EmitStatus = Ps4WddmTryEmitHwDma(
                        Wddm,
                        Slot->DmaPhys,
                        Slot->DmaVa,
                        Partial ? Slot->NextOffset : Slot->StartOffset,
                        Slot->EndOffset,
                        Slot->NullRendering,
                        ActiveEngine,
                        &EmitEngine,
                        &HwFence,
                        &NextOffset,
                        &DetectedPs43d);
                    Ps4WddmTimesEmittedLocked(
                        Wddm, Begin, EmitStatus == STATUS_DEVICE_BUSY ||
                        (NT_SUCCESS(EmitStatus) && !Wddm->GfxEngineWait && NextOffset < Slot->EndOffset));

                    if (DetectedPs43d)
                    {
                        SlotIsPs43d = TRUE;
                        *Ps4WddmSlotIsPs43dPtr(Wddm, Scan) = TRUE;
                    }

                    if (NT_SUCCESS(EmitStatus) && Partial)
                    {
                        /* Records without packets keep the fence of the chunk before them. */
                        if (EmitEngine != Ps4WddmEngineNone)
                        {
                            Slot->Engine = ActiveEngine = EmitEngine;
                            Slot->HwFence = HwFence;
                            InterlockedIncrement64(&Wddm->QueuedHwPumps);
                        }
                        Slot->NextOffset = NextOffset;
                        Phase2Progress++;
                        continue;
                    }

                    if (NT_SUCCESS(EmitStatus))
                    {
                        if (EmitEngine == Ps4WddmEngineNone && NextOffset < Slot->EndOffset)
                        {
                            /* Skipped leading no-op/unknown record inside mixed buffer;
                             * continue pumping the remainder of this same slot immediately. */
                            Slot->StartOffset = NextOffset;
                            Slot->NextOffset = NextOffset;
                            Phase2Progress++;
                            continue;
                        }

                        if (!Ps4WddmTransitionSlotLocked(
                                Wddm, Slot, Slot->WddmFenceId,
                                Ps4WddmSlotHwInFlight))
                            goto Finish;
                        Slot->Engine = EmitEngine;
                        Slot->HwFence = HwFence;
                        Slot->NextOffset = NextOffset;
                        InterlockedIncrement64(&Wddm->QueuedHwPumps);
                        Phase2Progress++;

                        if (EmitEngine == Ps4WddmEngineNone && NextOffset >= Slot->EndOffset)
                        {
                            /* Pure no-op completed synchronously: retire immediately if at head */
                            if (Scan == Wddm->PendingHead &&
                                Ps4WddmNotifyRetireLocked(Device, Slot->WddmFenceId))
                            {
                                if (!Ps4WddmTransitionSlotLocked(
                                        Wddm, Slot, Slot->WddmFenceId,
                                        Ps4WddmSlotFree))
                                    goto Finish;
                                Ps4WddmReleaseVirtualDmaCopyLocked(Slot);
                                *Ps4WddmSlotIsPs43dPtr(Wddm, Wddm->PendingHead) = FALSE;
                                Wddm->PendingHead++;
                                NeedNotifyDpc = TRUE;
                                Scan = Wddm->PendingHead;
                                Phase2Progress++;
                                continue;
                            }
                            Scan++;
                            continue;
                        }

                        if (ActiveEngine == Ps4WddmEngineNone)
                            ActiveEngine = EmitEngine;

                        if (NextOffset < Slot->EndOffset)
                        {
                            if (Wddm->GfxEngineWait)
                                continue;
                            /* Multi-chunk slot: wait for this chunk's IRQ before next chunk */
                            break;
                        }

                        Scan++;
                        continue;
                    }

                    if (EmitStatus == STATUS_DEVICE_BUSY)
                    {
                        /* Transient backpressure (cross-engine barrier or ring/IB pool full).
                         * Keep as QueuedHw and retry via IRQ / pump timer. */
                        NeedRetryTimer = TRUE;
                        RetryDelayMs = (ActiveEngine != Ps4WddmEngineNone)
                            ? Ps4WddmInFlightPollDelayMs(Wddm, ActiveEngine)
                            : PS4_WDDM_PUMP_MS;
                        break;
                    }

                    if (SlotIsPs43d || Partial)
                    {
                        Ps4WddmFailLocked(Wddm, Slot->WddmFenceId, EmitStatus);
                        goto Finish;
                    }

                    /* Non-P43D packet (STATUS_NOT_SUPPORTED or other non-busy failure):
                     * reclassify as QueuedSoftGpu and hand off to SoftGpu DPC. */
                    if (!Ps4WddmTransitionSlotLocked(
                            Wddm, Slot, Slot->WddmFenceId,
                            Ps4WddmSlotQueuedSoftGpu))
                        goto Finish;
                    InterlockedIncrement64(&Wddm->DeferredSoftGpu);
                    if (Scan == Wddm->PendingHead &&
                        Ps4WddmEnqueueToSoftGpuLocked(Wddm, Device, Slot))
                    {
                        if (!Ps4WddmTransitionSlotLocked(
                                Wddm, Slot, Slot->WddmFenceId,
                                Ps4WddmSlotFree))
                            goto Finish;
                        Ps4WddmReleaseVirtualDmaCopyLocked(Slot);
                        *Ps4WddmSlotIsPs43dPtr(Wddm, Wddm->PendingHead) = FALSE;
                        Wddm->PendingHead++;
                        Phase2Progress++;
                        if (Wddm->PendingHead != Wddm->PendingTail)
                        {
                            NeedRetryTimer = TRUE;
                            RetryDelayMs = PS4_WDDM_PUMP_MS;
                        }
                    }
                    else
                    {
                        NeedRetryTimer = TRUE;
                        RetryDelayMs = PS4_WDDM_PUMP_MS;
                    }
                    break;
                }

                break;
            }
        }
        else
        {
            /* SoftGpu DPC still draining an earlier SW packet; poll in 1 ms */
            NeedRetryTimer = TRUE;
            RetryDelayMs = PS4_WDDM_PUMP_MS;
        }
    }

Finish:
    if (InterlockedExchange(&Wddm->PendingNotifyDpc, 0) != 0)
        NeedNotifyDpc = TRUE;

    if (Wddm->FaultedFence != 0)
    {
        if (!Wddm->FaultReported && !RetireNotificationPending)
        {
            Wddm->FaultReported = Ps4WddmNotifyFenceLocked(Device, Wddm->FaultedFence,
                                                           Wddm->FaultStatus);
            NeedNotifyDpc |= Wddm->FaultReported;
        }
        NeedRetryTimer = RetireNotificationPending || !Wddm->FaultReported;
        RetryDelayMs = PS4_WDDM_PUMP_MS;
    }

    if (NeedRetryTimer)
    {
        Ps4WddmArmTimerLocked(Wddm, RetryDelayMs);
    }
    else if (Wddm->FaultedFence == 0 && Wddm->PendingHead != Wddm->PendingTail)
    {
        /* Keep safety watchdog armed while any HW work remains in flight */
        Ps4WddmArmTimerLocked(Wddm, Ps4WddmInFlightPollDelayMs(Wddm, Ps4WddmHeadEngineLocked(Wddm)));
    }
    else if (Wddm->TimerArmed)
    {
        if (Wddm->TimerInitialized)
            KeCancelTimer(&Wddm->WatchdogTimer);
        Wddm->TimerArmed = FALSE;
        Wddm->TimerDeadline100ns = 0;
    }

    KeReleaseSpinLock(&Wddm->Lock, WddmIrql);
    KeReleaseSpinLock(&Device->FenceLock, FenceIrql);

    if (NeedPumpDpc && !NeedRetryTimer)
        Ps4WddmDmaKickRetire(Wddm);

    /*
     * MSDN WDDM contract: DxgkCbNotifyDpc MUST be called OUTSIDE all miniport
     * spinlocks so VidSch can immediately dispatch subsequent packets!
     */
    if (NeedNotifyDpc && Device->DxgkInterface.DxgkCbNotifyDpc != NULL)
    {
        Device->DxgkInterface.DxgkCbNotifyDpc(
            Device->DxgkInterface.DeviceHandle);
    }
}
