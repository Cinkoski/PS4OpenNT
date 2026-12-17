/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD CIK sDMA v2.4 ring engine, packet submission, and self-test
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include "ps4_gmc7.h"
#include "ps4_fw.h"

struct _PS4_IH_STATE;

#define PS4_SDMA_RING_SIZE_BYTES        (64UL * 1024UL) /* 64 KiB = 16384 DWORDs */
#define PS4_SDMA_RING_DWORDS            (PS4_SDMA_RING_SIZE_BYTES / sizeof(ULONG))
#define PS4_SDMA_RING_MASK              (PS4_SDMA_RING_DWORDS - 1UL)

typedef struct _PS4_SDMA_ENGINE
{
    ULONG           Instance;           /* 0 or 1 */
    BOOLEAN         Ready;
    BOOLEAN         StartupQueueStopped;
    PS4_GPU_ALLOC   RingAlloc;
    PULONG          RingVa;
    ULONG           WptrBytes;          /* CIK SDMA WPTR/RPTR are in BYTES */
    ULONG           RptrWbSlot;
    ULONG           FenceWbSlot;
    ULONGLONG       NextFence;
    ULONGLONG       VidMmWithheldFence;
    ULONGLONG       CompletedFence;
    ULONGLONG       LastSubmittedFence;
    ULONGLONG       PreviousSubmittedFence;
    ULONGLONG       CancelledThroughFence;
    KSPIN_LOCK      RingLock;
    ULONG           UcodeVersion;
    PS4_FW_IMAGE    Firmware;
} PS4_SDMA_ENGINE, *PPS4_SDMA_ENGINE;

typedef struct _PS4_SDMA_BATCH
{
    struct _PS4_SDMA_STATE *Sdma;
    PPS4_SDMA_ENGINE        Eng;
    KIRQL                   SavedIrql;
    ULONG                   SavedWptrBytes;
    BOOLEAN                 DmaAdmissionAcquired;
    BOOLEAN                 Active;
} PS4_SDMA_BATCH, *PPS4_SDMA_BATCH;

typedef struct _PS4_SDMA_STATE
{
    PPS4_GMC7_STATE       Gmc;
    struct _PS4_IH_STATE *Ih;
    BOOLEAN               Initialized;
    PS4_SDMA_ENGINE Engine[2];          /* Engine[0]=SDMA0, Engine[1]=SDMA1 (optional) */
    KMUTEX          SelfTestLock;
    NTSTATUS        SelfTestStatus;
    ULONG           SelfTestVerifyWord;
    ULONG           SelfTestDurationUs;
    ULONGLONG       SelfTestFence;
} PS4_SDMA_STATE, *PPS4_SDMA_STATE;

typedef enum _PS4_SDMA_VIDMM_PROBE
{
    Ps4SdmaVidMmNoProbe,
    Ps4SdmaVidMmBeforeFetch,
    Ps4SdmaVidMmAfterPrefix
} PS4_SDMA_VIDMM_PROBE;

NTSTATUS
Ps4SdmaInit(
    _Out_ PPS4_SDMA_STATE Sdma,
    _Inout_ PPS4_GMC7_STATE Gmc);

NTSTATUS
Ps4SdmaRunStartupSelfTest(
    _Inout_ PPS4_SDMA_STATE Sdma);

VOID
Ps4SdmaShutdown(
    _Inout_ PPS4_SDMA_STATE Sdma);

NTSTATUS
Ps4SdmaStopStartupQueue(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG Instance);

NTSTATUS
Ps4SdmaRecoverVidMmFence(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG Instance,
    _In_ ULONGLONG Fence,
    _Out_ PBOOLEAN Cancelled);

ULONGLONG
Ps4SdmaQueryCompletedFence(
    _Inout_ PPS4_SDMA_STATE Sdma);

BOOLEAN
Ps4SdmaReadBusy(
    _In_ const PS4_SDMA_STATE *Sdma,
    _In_ ULONG Instance,
    _Out_ PBOOLEAN Busy);

NTSTATUS
Ps4SdmaCheckDrained(
    _Inout_ PPS4_SDMA_STATE Sdma);

NTSTATUS
Ps4SdmaWaitFence(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG Fence,
    _In_ ULONG TimeoutMs);

NTSTATUS
Ps4SdmaWaitFenceOnEngine(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG Instance,
    _In_ ULONGLONG Fence,
    _In_ ULONG TimeoutMs);

NTSTATUS
Ps4SdmaCopyLinear(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG ByteCount,
    _Out_opt_ PULONGLONG OutFence);

NTSTATUS
Ps4SdmaCopyLinearOnEngine(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG Instance,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG ByteCount,
    _In_ PS4_SDMA_VIDMM_PROBE Probe,
    _Out_opt_ PULONGLONG OutFence);

NTSTATUS
Ps4SdmaCopyLinearWithWait(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG ByteCount,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_opt_ PULONGLONG OutFence);

NTSTATUS
Ps4SdmaCopy2D(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG BytesPerPixel,
    _Out_opt_ PULONGLONG OutFence);

NTSTATUS
Ps4SdmaCopy2DWithWait(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG BytesPerPixel,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_opt_ PULONGLONG OutFence);

NTSTATUS
Ps4SdmaFill(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG FillValue32,
    _In_ ULONG ByteCount,
    _Out_opt_ PULONGLONG OutFence);

NTSTATUS
Ps4SdmaFillWithWait(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG FillValue32,
    _In_ ULONG ByteCount,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_opt_ PULONGLONG OutFence);

NTSTATUS
Ps4SdmaSubmitIb(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG IbGpuAddr,
    _In_ ULONG IbDwords,
    _In_ ULONG Vmid,
    _Out_ PULONGLONG OutFence);

/*
 * Atomic DISPATCH_LEVEL-safe batch submission API for WDDM DMA buffers.
 * Acquires SDMA0 RingLock on Begin and releases it on Commit or Abort.
 * If any packet emission returns STATUS_DEVICE_BUSY or an error, Abort
 * rolls back WptrBytes cleanly with zero partial packets committed.
 */
NTSTATUS
Ps4SdmaBatchBegin(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _Out_ PPS4_SDMA_BATCH Batch);

NTSTATUS
Ps4SdmaBatchPollMemGe(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG GpuMcAddr,
    _In_ ULONG RefValue,
    _In_ BOOLEAN NonBlocking);

NTSTATUS
Ps4SdmaBatchCopyLinear(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONGLONG ByteCount,
    _In_ BOOLEAN NonBlocking);

NTSTATUS
Ps4SdmaBatchCopy2D(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG BytesPerPixel,
    _In_ BOOLEAN NonBlocking);

NTSTATUS
Ps4SdmaBatchFillLinear(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG FillValue32,
    _In_ ULONGLONG ByteCount,
    _In_ BOOLEAN NonBlocking);

NTSTATUS
Ps4SdmaBatchFill2D(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG FillValue32,
    _In_ BOOLEAN NonBlocking);

NTSTATUS
Ps4SdmaBatchCommit(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ BOOLEAN NonBlocking,
    _Out_opt_ PULONGLONG OutFence);

VOID
Ps4SdmaBatchAbort(
    _Inout_ PPS4_SDMA_BATCH Batch);

NTSTATUS
Ps4SdmaSelfTest(
    _Inout_ PPS4_SDMA_STATE Sdma);

/* A failed probe with a nonzero fence may still be in flight. */
NTSTATUS
Ps4SdmaProbeCopyMc(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG SrcMc,
    _In_ ULONGLONG DstMc,
    _In_ ULONG Bytes,
    _Out_ PULONGLONG Fence);

NTSTATUS
Ps4SdmaProbeCopyIb(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _Out_writes_(8) PULONG Ib,
    _In_ ULONGLONG IbAddress,
    _In_ ULONGLONG SrcAddress,
    _In_ ULONGLONG DstAddress,
    _In_ ULONG VmId,
    _In_ BOOLEAN FlushVmInRing,
    _Out_ PULONGLONG Fence);

NTSTATUS
Ps4SdmaProbeGpuVa(
    _Inout_ PPS4_SDMA_STATE Sdma);
