/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hardware-accelerated 2D sDMA desktop PresentDisplayOnly,
 *              BO-to-BO blit/fill, and BO-to-live-scanout presentation
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include "ps4_gmc7.h"
#include "ps4_sdma.h"
#include "ps4_dce8.h"

/* Persistent GTT staging buffer (8 MiB, holds a full 1920x1080x32bpp frame) */
#define PS4_2D_STAGING_SIZE_BYTES       (8ULL * 1024ULL * 1024ULL)
#define PS4_2D_MAX_CONSECUTIVE_TIMEOUTS 3UL

typedef struct _PS4_2D_STATE
{
    PPS4_GMC7_STATE Gmc;
    PPS4_SDMA_STATE Sdma;
    PPS4_DCE8_STATE Dce8;
    BOOLEAN         Initialized;
    BOOLEAN         Enabled;
    BOOLEAN         FallbackDisabled;   /* Auto-tripped if sDMA times out repeatedly */
    ULONG           ConsecutiveTimeouts;

    KMUTEX          Lock;
    PS4_GPU_ALLOC   StagingAlloc;       /* Persistent GTT staging for sysmem -> VRAM copies */
    ULONGLONG       StagingFence;       /* Last SDMA0 use, protected by Lock */
    ULONGLONG       ScanoutFence;       /* Last SDMA0 scanout use, protected by Lock */

    /* Telemetry counters */
    volatile LONG64 PresentCalls;
    volatile LONG64 PresentRects;
    volatile LONG64 BlitOps;
    volatile LONG64 FillOps;
    volatile LONG64 BytesTransferred;
    volatile LONG64 CpuFallbacks;
} PS4_2D_STATE, *PPS4_2D_STATE;

VOID
Ps4_2dPublishScanoutFence(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONGLONG Fence);

NTSTATUS
Ps4_2dWaitScanoutFence(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONG TimeoutMs);

NTSTATUS
Ps4_2dInit(
    _Out_ PPS4_2D_STATE Engine2d,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ PPS4_DCE8_STATE Dce8);

NTSTATUS
Ps4_2dShutdown(
    _Inout_ PPS4_2D_STATE Engine2d);

/*
 * Hardware-accelerated WDDM PresentDisplayOnly using sDMA v2.4.
 * Copies dirty rectangles from system-memory source via persistent GTT staging
 * into live VRAM scanout (or VRAM-to-VRAM for scroll/move rects).
 * Returns STATUS_NOT_SUPPORTED if the attempt has no known pending staging
 * or newly published work. Other failures must be returned to the caller.
 * Pending scanout fences are shared with direct SetPrimary and BO present paths.
 */
NTSTATUS
Ps4_2dPresentDisplayOnly(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONGLONG ScanoutMcBase,
    _In_ ULONG ScanoutPitchBytes,
    _In_ ULONG ScanoutWidth,
    _In_ ULONG ScanoutHeight,
    _In_ const VOID *SourcePixels,
    _In_ ULONG SourcePitchBytes,
    _In_ ULONG SourceBpp,
    _In_ ULONG NumMoves,
    _In_reads_opt_(NumMoves) const VOID *Moves,
    _In_ ULONG NumDirtyRects,
    _In_reads_opt_(NumDirtyRects) const RECT *DirtyRects);

/* BO-to-BO linear/2D copy or solid 32-bit fill via sDMA v2.4 */
NTSTATUS
Ps4_2dExecuteBlt(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONG BltOp,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG DstSize,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONGLONG SrcSize,
    _In_ ULONG FillColor32,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG BytesPerPixel,
    _In_ BOOLEAN WaitIdle,
    _Out_opt_ PULONGLONG OutFence);

/* A nonzero OutFence identifies published work even when the call fails. */
NTSTATUS
Ps4_2dExecuteBltEx(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONG BltOp,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG DstSize,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONGLONG SrcSize,
    _In_ ULONG FillColor32,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG BytesPerPixel,
    _In_ BOOLEAN WaitIdle,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_opt_ PULONGLONG OutFence);

/* Blit a VRAM/GTT BO rectangle directly onto the live DCE8 HDMI framebuffer */
NTSTATUS
Ps4_2dPresentBo(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONGLONG SrcSize,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ BOOLEAN WaitVBlank,
    _Out_opt_ PULONGLONG OutFence);

/*
 * Extended BO presentation supporting optional GPU-side GFX7->sDMA fence poll
 * (WaitMemGpuAddr/WaitMemRef) and asynchronous return without CPU fence stall.
 * A nonzero OutFence identifies published work even when the call fails.
 */
NTSTATUS
Ps4_2dPresentBoEx(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONGLONG SrcSize,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ BOOLEAN WaitVBlank,
    _In_ BOOLEAN Async,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_opt_ PULONGLONG OutFence);
