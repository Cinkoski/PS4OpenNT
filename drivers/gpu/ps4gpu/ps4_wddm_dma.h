/*
 * PROJECT:     LiberNT PlayStation 4 GPU Display Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hardware WDDM Node-0 DMA execution over PS4 sDMA0 + IH MSI
 * COPYRIGHT:   Copyright 2026 LiberNT Contributors
 */

#pragma once

#include "softgpu.h"
#include <ps4/ps4_wddm_3d_ext.h>
#include <ps4/rxgkvidmmtransfer.h>
#include "ps4_gmc7.h"
#include "ps4_sdma.h"
#include "ps4_gfx7.h"
#include "ps4_gfx3d.h"
#include "ps4_ih.h"
#include "ps4_scanout_track.h"
#include "ps4_wddm_state_core.h"
#include <ps4/ps4gpu_uapi.h>

#define PS4_WDDM_PENDING_RING_SIZE  1024UL
#define PS4_WDDM_BOUNCE_VRAM_SIZE   (16UL * 1024UL * 1024UL)
#define PS4_WDDM_BOUNCE_FALLBACK    (8UL * 1024UL * 1024UL)
#define PS4_WDDM_GFX_IB_SLOTS       64UL
#define PS4_WDDM_GFX_IB_FALLBACK    32UL
/* The PM4 of an extended record starts behind its SRV tables, with the same room. */
#define PS4_WDDM_GFX_IB_SLOT_SIZE   (PS4_3D_TESS_VOLUME_END + PS4_GFX3D_IB_SLOT_BYTES - PS4_WDDM_3D_SLOT_IB_OFF)
#define PS4_WDDM_VIDMM_DIRECT_UPLOAD_MAX_BYTES (3UL * 1024UL * 1024UL)

typedef enum _PS4_WDDM_ENGINE
{
    Ps4WddmEngineNone = 0,
    Ps4WddmEngineSdma,
    Ps4WddmEngineGfx
} PS4_WDDM_ENGINE;

/* Private data that the render path attaches to a DMA buffer of 3D records: where the
 * kernel has it mapped. Only the KMD writes it for a physical submission. */
#define PS4_WDDM_DMA_VIEW_MAGIC 0x56444d41UL

typedef struct _PS4_WDDM_DMA_VIEW
{
    ULONG            Magic;
    ULONG            Bytes;
    PHYSICAL_ADDRESS Phys;
    const UCHAR     *Va;
} PS4_WDDM_DMA_VIEW, *PPS4_WDDM_DMA_VIEW;

typedef struct _PS4_WDDM_PENDING_SLOT
{
    PS4_WDDM_SLOT_STATE State;
    PS4_WDDM_ENGINE     Engine;
    ULONG               WddmFenceId;
    ULONGLONG           HwFence;
    PHYSICAL_ADDRESS    DmaPhys;
    const UCHAR        *DmaVa; /* The mapping that owns the DMA buffer, or NULL. */
    ULONGLONG           DmaGpuVa;
    BOOLEAN             VirtualAddressing;
    ULONG               StartOffset;
    ULONG               NextOffset;
    ULONG               EndOffset;
    BOOLEAN             NullRendering;
    HANDLE              DxgkProcessHandle;
    SOFTGPU_GPUVA_ROOT  Root;
    PVOID               VirtualDmaCopy;
    SIZE_T              VirtualDmaCopySize;
} PS4_WDDM_PENDING_SLOT, *PPS4_WDDM_PENDING_SLOT;

typedef struct _PS4_WDDM_VIDMM_RAM_TIMING
{
    ULONGLONG Count;
    ULONGLONG Bytes;
    ULONGLONG StreamedBytes;
    ULONGLONG Lock100ns;
    ULONGLONG Copy100ns;
    ULONGLONG Fence100ns;
    ULONGLONG Total100ns;
} PS4_WDDM_VIDMM_RAM_TIMING, *PPS4_WDDM_VIDMM_RAM_TIMING;

/* Why an attempt to emit left work for later. */
typedef enum _PS4_WDDM_STALL
{
    Ps4WddmStallEngine,
    Ps4WddmStallSlots,
    Ps4WddmStallRing,
    Ps4WddmStallStream,
    Ps4WddmStallOther,
    Ps4WddmStallCount
} PS4_WDDM_STALL;

/* PS4GPU_ESCAPE_QUERY_WDDM_TIMES and _COUNTS; ticks of the performance counter, under Lock. */
typedef struct _PS4_WDDM_TIMES
{
    volatile LONG   Enabled;     /* Set by the first query, never cleared. */
    BOOLEAN         Busy;        /* Work was outstanding at Since. */
    ULONGLONG       Since;
    ULONGLONG       BusyTicks;
    ULONGLONG       UnsureTicks;
    ULONGLONG       EmitTicks;
    volatile LONG64 RenderTicks; /* Not under Lock. */
    ULONGLONG       Starts;
    ULONGLONG       Submits;
    ULONGLONG       QueuedAhead;
    ULONGLONG       Stalls[Ps4WddmStallCount];
    PS4_WDDM_STALL  StallCause;  /* Of the current attempt, if it stalls. Always kept. */
    BOOLEAN         AnySubmit;   /* LastWasGfx is valid. */
    BOOLEAN         LastWasGfx;
    ULONGLONG       GfxIbs;
    ULONGLONG       GfxFences;
    ULONGLONG       SdmaFences;
    ULONGLONG       EngineChanges;
    ULONGLONG       EngineWaits;
    volatile LONG64 PresentCopies;    /* Not under Lock. */
    volatile LONG64 PresentWaitTicks; /* Not under Lock. */
} PS4_WDDM_TIMES, *PPS4_WDDM_TIMES;

/* GfxDrawBatch: how the draws and clears of a submission go to the GFX ring. */
#define PS4_WDDM_GFX_BATCH_OFF      0UL /* Each IB has a fence and an interrupt of its own. */
#define PS4_WDDM_GFX_BATCH_FENCES   1UL /* Several IBs share them, with every cache flush. */
#define PS4_WDDM_GFX_BATCH_FLUSHES  2UL /* As 1, but draws without hazards also share the flush. */

/* GfxBufferCopies: a longer copy stays on SDMA, where it does not block the draws. */
#define PS4_WDDM_GFX_COPY_MAX_BYTES (256UL * 1024UL)

/* IBs that are built and wait for their submission. They take the slots from
 * GfxIbNextSlot on, which only the submission moves. Empty outside of Lock. */
typedef struct _PS4_WDDM_GFX_BATCH
{
    PS4_GFX7_IB             Ibs[PS4_GFX7_MAX_BATCH_IBS];
    ULONG                   Count;
    ULONG                   StartOffset;    /* Of the first record, to build it again. */
    ULONG                   Draws;
    ULONG                   Clears;
    ULONG                   Blts;
    ULONG                   Dispatches;
    PULONG                  LastIb;
    BOOLEAN                 LastCanOverlap; /* LastTargets is valid. */
    PS4_GFX3D_TARGETS       LastTargets;
    PS4_GFX3D_TARGETS       NextTargets;
} PS4_WDDM_GFX_BATCH, *PPS4_WDDM_GFX_BATCH;

/* A wait for the other engine that the next submission takes along; McAddr zero: none. */
typedef struct _PS4_WDDM_ENGINE_WAIT
{
    ULONGLONG   McAddr;
    ULONGLONG   Fence;
} PS4_WDDM_ENGINE_WAIT, *PPS4_WDDM_ENGINE_WAIT;

typedef struct _PS4_WDDM_DMA_STATE
{
    PSOFTGPU_DEVICE         Device;
    PPS4_GMC7_STATE         Gmc;
    PPS4_SDMA_STATE         Sdma;
    PPS4_GFX7_STATE         Gfx;
    PPS4_GFX3D_STATE        Gfx3d;
    PPS4_IH_STATE           Ih;

    BOOLEAN                 Initialized;
    BOOLEAN                 Enabled;

    /* Contiguous allocation slab (Device->FrameBufferPhys) mapped into VMID 0 GART */
    PS4_GPU_ALLOC           SlabGart;
    BOOLEAN                 SlabMapUncertain;
    ULONGLONG               SlabPhysBase;
    SIZE_T                  SlabSize;
    PVOID                   SlabCpuVa;

    /* Dedicated VRAM bounce buffer for overlapping same-surface 2D/linear copies */
    PS4_GPU_ALLOC           BounceVram;
    BOOLEAN                 BounceAllocated;

    KMUTEX                  VidMmTransferLock;
    PVOID                   VidMmTransferBacking;
    PMDL                    VidMmDirectProbeMdl; /* Retained only when startup DMA or unmap is unconfirmed. */
    PS4_GPU_ALLOC           VidMmDirectSource; /* Borrowed backing, retired under VidMmTransferLock. */
    SIZE_T                  VidMmTransferSize;
    ULONGLONG               VidMmTransferMc;
    ULONGLONG               VidMmTransferUnretiredFence;
    ULONG                   VidMmTransferCompletedDirections;
    BOOLEAN                 VidMmTransferQualified;
    BOOLEAN                 VidMmRamTransferEnabled;
    BOOLEAN                 VidMmRamDownloadOnly;
    ULONG                   VidMmDirectUploadLimit;
    BOOLEAN                 VidMmDirectMapUncertain;
    BOOLEAN                 VidMmTransferCancelled;
    BOOLEAN                 VidMmLateFenceProbeArmed;
    BOOLEAN                 VidMmLateFenceProbePending;
    PS4_SDMA_VIDMM_PROBE    VidMmPendingFenceProbeArmed;
    PS4_SDMA_VIDMM_PROBE    VidMmPendingFenceProbeSubmitted;
    ULONGLONG               VidMmPendingFenceProbeVramOffset;
    PS4_WDDM_VIDMM_RAM_TIMING VidMmRamTiming[2]; /* download, upload; under VidMmTransferLock */

    /* Dedicated circular GTT IB + descriptor-table pool for WDDM GFX7 3D commands
     * (completely separate from Gfx3d->IbBo used by ps4ogl escapes) */
    PS4_GPU_ALLOC           GfxIbPool;
    ULONG                   GfxIbSlotCount;
    ULONG                   GfxIbNextSlot;
    ULONGLONG               GfxIbSlotFence[PS4_WDDM_GFX_IB_SLOTS];
    BOOLEAN                 Gfx3dReady;
    ULONG                   GfxBatchMode;   /* PS4_WDDM_GFX_BATCH_*; set at start. */
    PS4_WDDM_GFX_BATCH      GfxBatch;

    /* Lock order (MUST match SoftGpuDdiSubmitCommand):
     *   Device->FenceLock -> WddmDma->Lock -> (Sdma->Engine[0].RingLock | Gfx->GfxRing.RingLock) */
    KSPIN_LOCK              Lock;
    PPS4_WDDM_PENDING_SLOT  PendingRing;
    ULONG                   PendingHead;
    ULONG                   PendingTail;
    ULONGLONG               LastSdmaFence;
    ULONGLONG               LastGfxFence;

    /* GfxEngineWait: the engines wait for each other on their rings, not on the CPU. */
    BOOLEAN                 GfxEngineWait;  /* Set at start. */
    PS4_WDDM_ENGINE_WAIT    NextWait;       /* Valid within one Ps4WddmTryEmitHwDma. */
    ULONGLONG               SdmaWaitedGfxFence; /* The last fence that the other ring waited for. */
    ULONGLONG               GfxWaitedSdmaFence;
    /* The last submission of each engine that waits for the other engine on the ring. */
    ULONGLONG               WaitingSdmaFence;
    ULONGLONG               WaitingGfxFence;

    /* PresentSourceWait: NULL without the switch, and set at start. */
    PPS4_SCANOUT_TRACK      ScanoutTrack;
    PS4_SCANOUT_TRACK       ScanoutTrackStorage;

    /* Tracks in-flight handoff to SoftGpu SW DPC until NotifiedFence catches up */
    BOOLEAN                 SwHandoffActive;
    ULONG                   SwHandoffFence;
    BOOLEAN                 Resetting;
    BOOLEAN                 RestartReady;
    BOOLEAN                 Preempting;
    ULONG                   PreemptionFenceId;
    ULONG                   FaultedFence;
    NTSTATUS                FaultStatus;
    BOOLEAN                 FaultReported;

    /* Deferred DxgkCbNotifyDpc delivery when SubmitCommand reclaims head slots */
    volatile LONG           PendingNotifyDpc;

    /* One-shot diagnostic logging latches for first hardware WDDM 3D draws */
    volatile LONG           LoggedFirstGfx3dDraw;
    volatile LONG           LoggedFirstBoGfx3dDraw;

    /* Safety watchdog / backpressure pump timer + immediate retire kick DPC */
    KTIMER                  WatchdogTimer;
    KDPC                    WatchdogDpc;
    KDPC                    RetireDpc;
    BOOLEAN                 TimerInitialized;
    BOOLEAN                 TimerArmed;
    ULONGLONG               TimerDeadline100ns;

    /* Telemetry counters */
    volatile LONG64         HwSubmits;
    volatile LONG64         HwBlts;
    volatile LONG64         HwOverlapBlts;
    volatile LONG64         HwFills;
    volatile LONG64         HwLinearFills;
    volatile LONG64         HwNops;
    volatile LONG64         HwGfx3dSubmits;
    volatile LONG64         HwGfx3dDraws;
    volatile LONG64         HwGfx3dClears;
    volatile LONG64         HwGfx3dBlts;
    volatile LONG64         Hw3dSdmaCopies;
    volatile LONG64         QueuedHwPumps;
    volatile LONG64         DeferredSoftGpu;
    volatile LONG64         VirtualSubmits;
    volatile LONG64         WatchdogTicks;
    BOOLEAN                 ClockRaised;    /* PASSIVE_LEVEL start and stop only. */
    volatile LONG64         DmaFaults;
    volatile LONG64         TdrResets;
    volatile LONG64         PreemptionRequests;
    volatile LONG64         PreemptionsCompleted;
    volatile LONG           PreemptionProbeArmed;
    PS4_WDDM_TIMES          Times;
} PS4_WDDM_DMA_STATE, *PPS4_WDDM_DMA_STATE;

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
NTSTATUS
Ps4WddmDmaArmPreemptionProbe(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm);
#endif

NTSTATUS
Ps4WddmDmaInit(
    _Out_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ PSOFTGPU_DEVICE Device,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_opt_ PPS4_GFX7_STATE Gfx,
    _In_opt_ PPS4_GFX3D_STATE Gfx3d,
    _In_opt_ PPS4_IH_STATE Ih);

NTSTATUS
Ps4WddmDmaQuiesceForWarmRestart(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_SDMA_STATE Sdma);

NTSTATUS
Ps4WddmDmaResumeAfterPower(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm);

NTSTATUS
Ps4WddmDmaShutdown(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_SDMA_STATE Sdma);

/* WDDM packet producers stay on SDMA0. */
#define PS4_WDDM_VIDMM_SDMA_INSTANCE 1UL
#define PS4_WDDM_VIDMM_LARGE_UPLOAD_BYTES (8UL * 1024 * 1024)

NTSTATUS
Ps4WddmDmaInitializeVidMmTransfer(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ BOOLEAN LateFenceProbe,
    _In_ BOOLEAN QualifySystemRam,
    _In_ PS4_SDMA_VIDMM_PROBE PendingFenceProbe,
    _In_ BOOLEAN RamDownloadOnly,
    _In_ ULONG DirectWcProbeBytes,
    _In_ BOOLEAN EnableDirectWc);

VOID
Ps4WddmDmaReleaseVidMmTransfer(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm);

BOOLEAN
Ps4WddmDmaRetireVidMmTransfer(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm);

NTSTATUS
Ps4WddmDmaUploadVidMmMdl(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONG SegmentId,
    _In_ ULONGLONG SegmentOffset,
    _In_ PMDL Source,
    _In_ SIZE_T Size,
    _Out_ PBOOLEAN DmaPending);

NTSTATUS
Ps4WddmDmaTransferPlacement(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONG SegmentId,
    _In_ ULONGLONG SegmentOffset,
    _Inout_updates_bytes_(Size) PVOID Backing,
    _In_ SIZE_T Size,
    _In_ BOOLEAN ToSegment,
    _In_opt_ PRXGK_VIDMM_COPY_FROM_BACKING CopyFromBacking,
    _Out_ PBOOLEAN DmaPending);

BOOLEAN
Ps4WddmDmaTranslateSlabAddr(
    _In_ const PS4_WDDM_DMA_STATE *Wddm,
    _In_ ULONGLONG PhysAddr,
    _In_ ULONGLONG ByteLength,
    _Out_ PULONGLONG OutMcAddr,
    _Out_opt_ PSIZE_T OutSlabOffset);

/* Called from SoftGpuPlatformSubmitCommand at DISPATCH_LEVEL with Device->FenceLock held */
NTSTATUS
Ps4WddmDmaSubmitCommand(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGKARG_SUBMITCOMMAND *SubmitCommand);

NTSTATUS
Ps4WddmDmaSubmitCommandVirtual(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ PSOFTGPU_CONTEXT Context,
    _In_ const SOFTGPU_GPUVA_ROOT *Root,
    _In_ const DXGKARG_SUBMITCOMMANDVIRTUAL *SubmitCommand);

NTSTATUS
Ps4WddmDmaPreemptCommand(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGKARG_PREEMPTCOMMAND *PreemptCommand);

NTSTATUS
Ps4WddmDmaResetEngine(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ DXGKARG_RESETENGINE *ResetEngine);

NTSTATUS
Ps4WddmDmaCancelCommand(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ const DXGKARG_CANCELCOMMAND *CancelCommand);

BOOLEAN
Ps4WddmDmaEngineResponsive(
    _In_ const PS4_WDDM_DMA_STATE *Wddm);

/* Called from SoftGpuPlatformDpcRoutine (and watchdog DPC) at DISPATCH_LEVEL */
VOID
Ps4WddmDmaProcessDpc(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device);

/* Queue immediate retirement DPC at IRQL <= DISPATCH_LEVEL. */
VOID
Ps4WddmDmaKickRetire(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm);

VOID
Ps4WddmDmaQueryState(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Out_ PPS4GPU_ESCAPE_QUERY_WDDM_STATE State);

/* Fills everything but the header, and starts the counters. */
NTSTATUS
Ps4WddmDmaQueryTimes(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4GPU_ESCAPE_QUERY_WDDM_TIMES Times);

/* The same for the other structure. */
NTSTATUS
Ps4WddmDmaQueryCounts(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PPS4GPU_ESCAPE_QUERY_WDDM_COUNTS Counts);

/* The current tick, or zero while nobody asked for the counters. */
ULONGLONG
Ps4WddmTimesBegin(
    _In_ const PS4_WDDM_DMA_STATE *Wddm);

/* Count a frame copy that the CPU has waited for since Begin. */
VOID
Ps4WddmDmaCountPresentCopy(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _In_ ULONGLONG Begin);

/* Called from SoftGpuPlatformResetFromTimeout / RestartFromTimeout at PASSIVE_LEVEL */
NTSTATUS
Ps4WddmDmaResetFromTimeout(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm,
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_SDMA_STATE Sdma);

NTSTATUS
Ps4WddmDmaRestartFromTimeout(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm);
