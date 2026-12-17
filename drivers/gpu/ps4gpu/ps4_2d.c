/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hardware-accelerated 2D sDMA desktop PresentDisplayOnly,
 *              BO-to-BO blit/fill, and BO-to-live-scanout presentation
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include <ntddk.h>
#include <windef.h>
#include <dispmprt.h>
#include <ps4/ps4gpu_uapi.h>
#include "ps4_2d.h"
#include "ps4_log.h"

#define PS4_2D_STAGING_FALLBACK_4M      (4ULL * 1024ULL * 1024ULL)
#define PS4_2D_STAGING_FALLBACK_2M      (2ULL * 1024ULL * 1024ULL)
#define PS4_2D_STAGE_ALIGN_BYTES        256ULL

#define PS4_2D_PRESENT_TIMEOUT_MS       500UL
#define PS4_2D_BLT_TIMEOUT_MS           2000UL
#define PS4_2D_VBLANK_TIMEOUT_MS        25UL

static __inline ULONGLONG
Ps4_2dAlignUp64(
    _In_ ULONGLONG Value,
    _In_ ULONGLONG Alignment)
{
    return (Value + (Alignment - 1ULL)) & ~(Alignment - 1ULL);
}

static __inline BOOLEAN
Ps4_2dValidBpp(
    _In_ ULONG BytesPerPixel)
{
    return (BytesPerPixel == 1UL ||
            BytesPerPixel == 2UL ||
            BytesPerPixel == 4UL ||
            BytesPerPixel == 8UL ||
            BytesPerPixel == 16UL);
}

static __inline BOOLEAN
Ps4_2dRectsOverlap(
    _In_ ULONG AX,
    _In_ ULONG AY,
    _In_ ULONG BX,
    _In_ ULONG BY,
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    ULONGLONG ALeft = (ULONGLONG)AX;
    ULONGLONG ARight = ALeft + (ULONGLONG)Width;
    ULONGLONG ATop = (ULONGLONG)AY;
    ULONGLONG ABottom = ATop + (ULONGLONG)Height;
    ULONGLONG BLeft = (ULONGLONG)BX;
    ULONGLONG BRight = BLeft + (ULONGLONG)Width;
    ULONGLONG BTop = (ULONGLONG)BY;
    ULONGLONG BBottom = BTop + (ULONGLONG)Height;

    return (ALeft < BRight && BLeft < ARight && ATop < BBottom && BTop < ABottom);
}

static VOID
Ps4_2dRecordSdmaStatusLocked(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ NTSTATUS Status)
{
    if (NT_SUCCESS(Status))
    {
        Engine2d->ConsecutiveTimeouts = 0UL;
        return;
    }

    if (Status == STATUS_IO_TIMEOUT)
    {
        Engine2d->ConsecutiveTimeouts++;
        if (Engine2d->ConsecutiveTimeouts >= PS4_2D_MAX_CONSECUTIVE_TIMEOUTS &&
            !Engine2d->FallbackDisabled)
        {
            Engine2d->FallbackDisabled = TRUE;
            Engine2d->Enabled = FALSE;
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: 2D sDMA present auto-disabled after %lu consecutive timeouts\n",
                      Engine2d->ConsecutiveTimeouts);
        }
    }
}

/*
 * Check that a 2D rectangle [X..X+W, Y..Y+H] lies completely within a linear
 * buffer of BufferSize bytes with PitchBytes stride and BytesPerPixel element size.
 */
static BOOLEAN
Ps4_2dValidateRectBounds(
    _In_ ULONGLONG BufferSize,
    _In_ ULONG PitchBytes,
    _In_ ULONG X,
    _In_ ULONG Y,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG BytesPerPixel)
{
    ULONGLONG EndXBytes;
    ULONGLONG LastRowIndex;
    ULONGLONG LastRowOffset;

    if (Width == 0UL || Height == 0UL || PitchBytes == 0UL || BytesPerPixel == 0UL)
    {
        return FALSE;
    }

    EndXBytes = ((ULONGLONG)X + (ULONGLONG)Width) * (ULONGLONG)BytesPerPixel;
    if (EndXBytes > (ULONGLONG)PitchBytes)
    {
        return FALSE;
    }

    LastRowIndex = (ULONGLONG)Y + (ULONGLONG)Height - 1ULL;
    if (LastRowIndex > (MAXULONGLONG / (ULONGLONG)PitchBytes))
    {
        return FALSE;
    }

    LastRowOffset = LastRowIndex * (ULONGLONG)PitchBytes;
    if (LastRowOffset > BufferSize || EndXBytes > (BufferSize - LastRowOffset))
    {
        return FALSE;
    }

    return TRUE;
}

static NTSTATUS
Ps4_2dRetireStagingLocked(
    _Inout_ PPS4_2D_STATE Engine2d)
{
    NTSTATUS Status;

    if (Engine2d->StagingFence == 0)
        return STATUS_SUCCESS;

    Status = Ps4SdmaWaitFence(Engine2d->Sdma, Engine2d->StagingFence, 0);
    if (NT_SUCCESS(Status))
        Engine2d->StagingFence = 0;
    return Status;
}

static NTSTATUS
Ps4_2dWaitScanoutFenceLocked(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONG TimeoutMs)
{
    NTSTATUS Status;

    if (Engine2d->ScanoutFence == 0)
        return STATUS_SUCCESS;

    Status = Ps4SdmaWaitFence(Engine2d->Sdma,
                              Engine2d->ScanoutFence,
                              TimeoutMs);
    if (NT_SUCCESS(Status))
        Engine2d->ScanoutFence = 0;
    return Status;
}

VOID
Ps4_2dPublishScanoutFence(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONGLONG Fence)
{
    if (Engine2d == NULL || !Engine2d->Initialized || Fence == 0)
        return;

    (VOID)KeWaitForSingleObject(&Engine2d->Lock, Executive, KernelMode, FALSE, NULL);
    if (Engine2d->Initialized && Fence > Engine2d->ScanoutFence)
        Engine2d->ScanoutFence = Fence;
    (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);
}

NTSTATUS
Ps4_2dWaitScanoutFence(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONG TimeoutMs)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (Engine2d == NULL)
        return STATUS_INVALID_PARAMETER;
    if (!Engine2d->Initialized && Engine2d->ScanoutFence == 0)
        return STATUS_SUCCESS;

    (VOID)KeWaitForSingleObject(&Engine2d->Lock, Executive, KernelMode, FALSE, NULL);
    if (Engine2d->ScanoutFence != 0)
        Status = Ps4_2dWaitScanoutFenceLocked(Engine2d, TimeoutMs);
    (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);
    return Status;
}

/*
 * Submit a GPU-to-GPU 2D copy that handles overlapping same-surface rectangles
 * safely by bouncing through the coherent GTT staging buffer in non-clobbering bands.
 * Caller must hold Engine2d->Lock.
 */
static NTSTATUS
Ps4_2dCopyGpuRectLocked(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG BytesPerPixel,
    _In_ ULONG TimeoutMs,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Inout_ PULONGLONG StageUsedBytes,
    _Inout_ PULONGLONG LastFence)
{
    PPS4_SDMA_STATE Sdma = Engine2d->Sdma;
    ULONGLONG RowBytes = (ULONGLONG)Width * (ULONGLONG)BytesPerPixel;
    ULONGLONG TotalBytes = RowBytes * (ULONGLONG)Height;
    BOOLEAN SameSurfaceOverlap = (DstMcAddr == SrcMcAddr) &&
                                 Ps4_2dRectsOverlap(SrcX, SrcY, DstX, DstY, Width, Height);
    NTSTATUS Status;

    if (Width == 0UL || Height == 0UL)
    {
        return STATUS_SUCCESS;
    }

    if (DstMcAddr == SrcMcAddr && DstPitchBytes == SrcPitchBytes &&
        DstX == SrcX && DstY == SrcY)
    {
        return STATUS_SUCCESS;
    }

    if (!SameSurfaceOverlap)
    {
        if (SrcX == 0UL && DstX == 0UL &&
            SrcPitchBytes == DstPitchBytes &&
            RowBytes == (ULONGLONG)DstPitchBytes &&
            TotalBytes <= (ULONGLONG)MAXULONG)
        {
            return Ps4SdmaCopyLinearWithWait(Sdma,
                                             DstMcAddr + ((ULONGLONG)DstY * (ULONGLONG)DstPitchBytes),
                                             SrcMcAddr + ((ULONGLONG)SrcY * (ULONGLONG)SrcPitchBytes),
                                             (ULONG)TotalBytes,
                                             WaitMemGpuAddr,
                                             WaitMemRef,
                                             LastFence);
        }

        return Ps4SdmaCopy2DWithWait(Sdma,
                                     DstMcAddr,
                                     DstPitchBytes,
                                     DstX,
                                     DstY,
                                     SrcMcAddr,
                                     SrcPitchBytes,
                                     SrcX,
                                     SrcY,
                                     Width,
                                     Height,
                                     BytesPerPixel,
                                     WaitMemGpuAddr,
                                     WaitMemRef,
                                     LastFence);
    }

    /* Overlapping same-surface copy: bounce via persistent GTT staging buffer */
    if (Engine2d->StagingAlloc.GpuMcAddr == 0ULL || Engine2d->StagingAlloc.Size == 0ULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (*StageUsedBytes == 0)
    {
        Status = Ps4_2dRetireStagingLocked(Engine2d);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    {
        ULONGLONG StagePitch = Ps4_2dAlignUp64(RowBytes, 4ULL);
        ULONG MaxBandRows;
        ULONG RemainingRows = Height;
        BOOLEAN BottomUp = (DstY > SrcY);

        if (StagePitch > Engine2d->StagingAlloc.Size || StagePitch > (ULONGLONG)MAXULONG)
        {
            return STATUS_BUFFER_TOO_SMALL;
        }

        /* Ensure any prior staging submissions have finished before reusing staging */
        if (*StageUsedBytes != 0ULL && *LastFence != 0ULL)
        {
            Status = Ps4SdmaWaitFence(Sdma, *LastFence, TimeoutMs);
            if (!NT_SUCCESS(Status))
            {
                return Status;
            }
            *StageUsedBytes = 0ULL;
        }

        MaxBandRows = (ULONG)(Engine2d->StagingAlloc.Size / StagePitch);
        if (MaxBandRows == 0UL)
        {
            return STATUS_BUFFER_TOO_SMALL;
        }

        while (RemainingRows > 0UL)
        {
            ULONG BandRows = (RemainingRows > MaxBandRows) ? MaxBandRows : RemainingRows;
            ULONG RowOffset = BottomUp ? (RemainingRows - BandRows) : (Height - RemainingRows);
            ULONGLONG MidFence = 0ULL;

            Status = Ps4SdmaCopy2DWithWait(Sdma,
                                           Engine2d->StagingAlloc.GpuMcAddr,
                                           (ULONG)StagePitch,
                                           0UL,
                                           0UL,
                                           SrcMcAddr,
                                           SrcPitchBytes,
                                           SrcX,
                                           SrcY + RowOffset,
                                           Width,
                                           BandRows,
                                           BytesPerPixel,
                                           WaitMemGpuAddr,
                                           WaitMemRef,
                                           &MidFence);
            WaitMemGpuAddr = 0ULL;
            WaitMemRef = 0UL;
            if (!NT_SUCCESS(Status))
            {
                return Status;
            }

            *LastFence = MidFence;
            Engine2d->StagingFence = MidFence;
            /* Wait for VRAM -> staging before reading staging back to overlapping dst */
            Status = Ps4SdmaWaitFence(Sdma, MidFence, TimeoutMs);
            if (!NT_SUCCESS(Status))
            {
                return Status;
            }

            Status = Ps4SdmaCopy2D(Sdma,
                                   DstMcAddr,
                                   DstPitchBytes,
                                   DstX,
                                   DstY + RowOffset,
                                   Engine2d->StagingAlloc.GpuMcAddr,
                                   (ULONG)StagePitch,
                                   0UL,
                                   0UL,
                                   Width,
                                   BandRows,
                                   BytesPerPixel,
                                   LastFence);
            if (!NT_SUCCESS(Status))
            {
                return Status;
            }
            Engine2d->StagingFence = *LastFence;

            RemainingRows -= BandRows;

            /* Wait before next band overwrites staging */
            if (RemainingRows > 0UL)
            {
                Status = Ps4SdmaWaitFence(Sdma, *LastFence, TimeoutMs);
                if (!NT_SUCCESS(Status))
                {
                    return Status;
                }
            }
            else
            {
                /* Mark staging busy until LastFence completes */
                *StageUsedBytes = Engine2d->StagingAlloc.Size;
            }
        }
    }

    return STATUS_SUCCESS;
}

/*
 * Stage a clipped rectangle from CPU system memory into the coherent GTT staging
 * buffer (batching multiple rectangles until staging fills) and submit an sDMA copy
 * into the scanout VRAM surface. Caller must hold Engine2d->Lock.
 */
static NTSTATUS
Ps4_2dStageAndUploadRectLocked(
    _Inout_ PPS4_2D_STATE Engine2d,
    _In_ ULONGLONG ScanoutMcBase,
    _In_ ULONG ScanoutPitchBytes,
    _In_ const VOID *SourcePixels,
    _In_ ULONG SourcePitchBytes,
    _In_ ULONG Left,
    _In_ ULONG Top,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG BytesPerPixel,
    _Inout_ PULONGLONG StageUsedBytes,
    _Inout_ PULONGLONG LastFence,
    _Inout_ PULONGLONG TotalBytes)
{
    PPS4_SDMA_STATE Sdma = Engine2d->Sdma;
    ULONGLONG StageSize = Engine2d->StagingAlloc.Size;
    PUCHAR StageCpuBase = (PUCHAR)Engine2d->StagingAlloc.CpuVa;
    ULONGLONG StageMcBase = Engine2d->StagingAlloc.GpuMcAddr;
    ULONGLONG RowBytes = (ULONGLONG)Width * (ULONGLONG)BytesPerPixel;
    ULONG MaxBandRows;
    ULONG RowOffset = 0UL;
    NTSTATUS Status;

    if (Width == 0UL || Height == 0UL)
    {
        return STATUS_SUCCESS;
    }

    if (*StageUsedBytes == 0)
    {
        Status = Ps4_2dRetireStagingLocked(Engine2d);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (RowBytes > StageSize || RowBytes > (ULONGLONG)MAXULONG)
    {
        return STATUS_BUFFER_TOO_SMALL;
    }

    MaxBandRows = (ULONG)(StageSize / RowBytes);
    if (MaxBandRows == 0UL)
    {
        return STATUS_BUFFER_TOO_SMALL;
    }

    while (RowOffset < Height)
    {
        ULONG RowsLeft = Height - RowOffset;
        ULONG BandRows;
        ULONGLONG AvailBytes;
        ULONGLONG BandBytes;
        ULONGLONG StageOff;
        PUCHAR DstStage;
        const UCHAR *SrcBase;
        ULONG Y;

        /* Flush batch if remaining staging cannot hold at least one row */
        if (*StageUsedBytes + RowBytes > StageSize)
        {
            if (*LastFence != 0ULL)
            {
                Status = Ps4SdmaWaitFence(Sdma, *LastFence, PS4_2D_PRESENT_TIMEOUT_MS);
                if (!NT_SUCCESS(Status))
                {
                    return Status;
                }
            }
            *StageUsedBytes = 0ULL;
        }

        AvailBytes = StageSize - *StageUsedBytes;
        BandRows = (ULONG)(AvailBytes / RowBytes);
        if (BandRows > RowsLeft)
        {
            BandRows = RowsLeft;
        }
        if (BandRows > MaxBandRows)
        {
            BandRows = MaxBandRows;
        }

        BandBytes = (ULONGLONG)BandRows * RowBytes;
        StageOff = *StageUsedBytes;
        DstStage = StageCpuBase + StageOff;
        SrcBase = (const UCHAR *)SourcePixels +
                  ((SIZE_T)(Top + RowOffset) * (SIZE_T)SourcePitchBytes) +
                  ((SIZE_T)Left * (SIZE_T)BytesPerPixel);

        if (Left == 0UL && RowBytes == (ULONGLONG)SourcePitchBytes)
        {
            RtlCopyMemory(DstStage, SrcBase, (SIZE_T)BandBytes);
        }
        else
        {
            for (Y = 0UL; Y < BandRows; Y++)
            {
                RtlCopyMemory(DstStage + ((SIZE_T)Y * (SIZE_T)RowBytes),
                              SrcBase + ((SIZE_T)Y * (SIZE_T)SourcePitchBytes),
                              (SIZE_T)RowBytes);
            }
        }

        /* Ensure CPU writes to coherent GTT staging are visible before ringing sDMA */
        KeMemoryBarrier();

        if (Left == 0UL &&
            RowBytes == (ULONGLONG)ScanoutPitchBytes &&
            BandBytes <= (ULONGLONG)MAXULONG)
        {
            Status = Ps4SdmaCopyLinear(
                Sdma,
                ScanoutMcBase + ((ULONGLONG)(Top + RowOffset) * (ULONGLONG)ScanoutPitchBytes),
                StageMcBase + StageOff,
                (ULONG)BandBytes,
                LastFence);
        }
        else
        {
            Status = Ps4SdmaCopy2D(
                Sdma,
                ScanoutMcBase,
                ScanoutPitchBytes,
                Left,
                Top + RowOffset,
                StageMcBase + StageOff,
                (ULONG)RowBytes,
                0UL,
                0UL,
                Width,
                BandRows,
                BytesPerPixel,
                LastFence);
        }

        if (!NT_SUCCESS(Status))
        {
            return Status;
        }

        Engine2d->StagingFence = *LastFence;
        *StageUsedBytes = Ps4_2dAlignUp64(StageOff + BandBytes, PS4_2D_STAGE_ALIGN_BYTES);
        if (*StageUsedBytes > StageSize)
        {
            *StageUsedBytes = StageSize;
        }

        *TotalBytes += BandBytes;
        RowOffset += BandRows;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
Ps4_2dInit(
    _Out_ PPS4_2D_STATE Engine2d,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ PPS4_DCE8_STATE Dce8)
{
    static const ULONGLONG StageSizes[] = {
        PS4_2D_STAGING_SIZE_BYTES,
        PS4_2D_STAGING_FALLBACK_4M,
        PS4_2D_STAGING_FALLBACK_2M
    };
    NTSTATUS Status = STATUS_INSUFFICIENT_RESOURCES;
    ULONG i;

    if (Engine2d == NULL || Gmc == NULL || Sdma == NULL ||
        !Gmc->Initialized || !Gmc->GartReady ||
        !Sdma->Initialized || !Sdma->Engine[0].Ready)
    {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Engine2d, sizeof(*Engine2d));
    Engine2d->Gmc = Gmc;
    Engine2d->Sdma = Sdma;
    Engine2d->Dce8 = Dce8;
    KeInitializeMutex(&Engine2d->Lock, 0UL);

    for (i = 0UL; i < ARRAYSIZE(StageSizes); i++)
    {
        Status = Ps4Gmc7GttAlloc(Gmc, StageSizes[i], FALSE, &Engine2d->StagingAlloc);
        if (NT_SUCCESS(Status))
        {
            break;
        }
    }

    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: 2D sDMA staging GTT alloc failed (0x%08lX)\n", (ULONG)Status);
        return Status;
    }

    Engine2d->Initialized = TRUE;
    Engine2d->Enabled = TRUE;
    Engine2d->FallbackDisabled = FALSE;
    Engine2d->ConsecutiveTimeouts = 0UL;

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: 2D sDMA engine initialized (staging=%I64u KiB, MC=0x%I64x)\n",
              Engine2d->StagingAlloc.Size >> 10,
              Engine2d->StagingAlloc.GpuMcAddr);

    return STATUS_SUCCESS;
}

NTSTATUS
Ps4_2dShutdown(
    _Inout_ PPS4_2D_STATE Engine2d)
{
    NTSTATUS Status;

    if (Engine2d == NULL || !Engine2d->Initialized)
    {
        return STATUS_SUCCESS;
    }

    (VOID)KeWaitForSingleObject(&Engine2d->Lock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4_2dRetireStagingLocked(Engine2d);
    if (!NT_SUCCESS(Status))
    {
        (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: 2D shutdown retained staging with unretired SDMA fence\n");
        return Status;
    }
    Status = Ps4_2dWaitScanoutFenceLocked(Engine2d, PS4_2D_BLT_TIMEOUT_MS);
    if (!NT_SUCCESS(Status))
    {
        (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: 2D shutdown retained unretired scanout SDMA fence\n");
        return Status;
    }
    Engine2d->Enabled = FALSE;

    if (Engine2d->Gmc != NULL && Engine2d->StagingAlloc.CpuVa != NULL)
    {
        Ps4Gmc7GttFree(Engine2d->Gmc, &Engine2d->StagingAlloc);
        if (Engine2d->StagingAlloc.CpuVa != NULL ||
            Engine2d->StagingAlloc.Size != 0)
        {
            (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: 2D shutdown retained quarantined staging allocation\n");
            return STATUS_DEVICE_NOT_READY;
        }
    }
    Engine2d->Initialized = FALSE;

    (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);
    return STATUS_SUCCESS;
}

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
    _In_reads_opt_(NumDirtyRects) const RECT *DirtyRects)
{
    ULONG BytesPerPixel;
    ULONGLONG StageUsedBytes = 0ULL;
    ULONGLONG LastFence = 0ULL;
    ULONGLONG TotalBytes = 0ULL;
    ULONG RectsProcessed = 0UL;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG i;

    if (Engine2d == NULL)
    {
        return STATUS_NOT_SUPPORTED;
    }

    if (!Engine2d->Initialized || !Engine2d->Enabled || Engine2d->FallbackDisabled ||
        Engine2d->Sdma == NULL || !Engine2d->Sdma->Initialized || !Engine2d->Sdma->Engine[0].Ready ||
        KeGetCurrentIrql() != PASSIVE_LEVEL)
    {
        InterlockedIncrement64(&Engine2d->CpuFallbacks);
        return STATUS_NOT_SUPPORTED;
    }

    /* Accept bytes-per-pixel (4) or bits-per-pixel (32) for 32bpp scanout */
    BytesPerPixel = (SourceBpp == 32UL) ? 4UL : SourceBpp;
    if (BytesPerPixel != 4UL ||
        ScanoutMcBase == 0ULL ||
        SourcePixels == NULL ||
        ScanoutWidth == 0UL || ScanoutHeight == 0UL ||
        ScanoutWidth > (MAXULONG / BytesPerPixel) ||
        ScanoutPitchBytes < (ScanoutWidth * BytesPerPixel) ||
        SourcePitchBytes < (ScanoutWidth * BytesPerPixel) ||
        (NumMoves != 0UL && Moves == NULL) ||
        (NumDirtyRects != 0UL && DirtyRects == NULL))
    {
        InterlockedIncrement64(&Engine2d->CpuFallbacks);
        return STATUS_NOT_SUPPORTED;
    }

    if (NumMoves == 0UL && NumDirtyRects == 0UL)
    {
        return STATUS_SUCCESS;
    }

    (VOID)KeWaitForSingleObject(&Engine2d->Lock, Executive, KernelMode, FALSE, NULL);

    if (!Engine2d->Initialized || !Engine2d->Enabled || Engine2d->FallbackDisabled ||
        Engine2d->StagingAlloc.CpuVa == NULL || Engine2d->StagingAlloc.Size < PAGE_SIZE)
    {
        (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);
        InterlockedIncrement64(&Engine2d->CpuFallbacks);
        return STATUS_NOT_SUPPORTED;
    }

    /* Phase 1: Execute WDDM move/scroll rectangles directly in VRAM */
    if (NumMoves > 0UL)
    {
        const D3DKMT_MOVE_RECT *MoveList = (const D3DKMT_MOVE_RECT *)Moves;

        for (i = 0UL; i < NumMoves; i++)
        {
            const RECT *Dst = &MoveList[i].DestRect;
            LONG ClipLeft = (Dst->left < 0) ? 0 : Dst->left;
            LONG ClipTop = (Dst->top < 0) ? 0 : Dst->top;
            LONG ClipRight = (Dst->right > (LONG)ScanoutWidth) ? (LONG)ScanoutWidth : Dst->right;
            LONG ClipBottom = (Dst->bottom > (LONG)ScanoutHeight) ? (LONG)ScanoutHeight : Dst->bottom;
            LONGLONG SrcX;
            LONGLONG SrcY;
            ULONG RectW;
            ULONG RectH;

            if (ClipLeft >= ClipRight || ClipTop >= ClipBottom)
            {
                continue;
            }

            RectW = (ULONG)(ClipRight - ClipLeft);
            RectH = (ULONG)(ClipBottom - ClipTop);
            SrcX = (LONGLONG)MoveList[i].SourcePoint.x +
                   ((LONGLONG)ClipLeft - (LONGLONG)Dst->left);
            SrcY = (LONGLONG)MoveList[i].SourcePoint.y +
                   ((LONGLONG)ClipTop - (LONGLONG)Dst->top);

            if (SrcX >= 0 && SrcY >= 0 &&
                ((ULONGLONG)SrcX + (ULONGLONG)RectW) <= (ULONGLONG)ScanoutWidth &&
                ((ULONGLONG)SrcY + (ULONGLONG)RectH) <= (ULONGLONG)ScanoutHeight)
            {
                Status = Ps4_2dCopyGpuRectLocked(Engine2d,
                                                 ScanoutMcBase,
                                                 ScanoutPitchBytes,
                                                 (ULONG)ClipLeft,
                                                 (ULONG)ClipTop,
                                                 ScanoutMcBase,
                                                 ScanoutPitchBytes,
                                                 (ULONG)SrcX,
                                                 (ULONG)SrcY,
                                                 RectW,
                                                 RectH,
                                                 BytesPerPixel,
                                                 PS4_2D_PRESENT_TIMEOUT_MS,
                                                 0ULL,
                                                 0UL,
                                                 &StageUsedBytes,
                                                 &LastFence);
                if (!NT_SUCCESS(Status))
                {
                    break;
                }

                TotalBytes += (ULONGLONG)RectW * (ULONGLONG)BytesPerPixel * (ULONGLONG)RectH;
                InterlockedIncrement64(&Engine2d->BlitOps);
            }
            else
            {
                /* Out-of-bounds move source: fall back to uploading DestRect from SourcePixels */
                Status = Ps4_2dStageAndUploadRectLocked(Engine2d,
                                                        ScanoutMcBase,
                                                        ScanoutPitchBytes,
                                                        SourcePixels,
                                                        SourcePitchBytes,
                                                        (ULONG)ClipLeft,
                                                        (ULONG)ClipTop,
                                                        RectW,
                                                        RectH,
                                                        BytesPerPixel,
                                                        &StageUsedBytes,
                                                        &LastFence,
                                                        &TotalBytes);
                if (!NT_SUCCESS(Status))
                {
                    break;
                }
            }

            RectsProcessed++;
        }
    }

    /* Phase 2: Upload dirty rectangles from system memory via GTT staging -> VRAM */
    if (NT_SUCCESS(Status) && NumDirtyRects > 0UL)
    {
        for (i = 0UL; i < NumDirtyRects; i++)
        {
            const RECT *Dirty = &DirtyRects[i];
            LONG ClipLeft = (Dirty->left < 0) ? 0 : Dirty->left;
            LONG ClipTop = (Dirty->top < 0) ? 0 : Dirty->top;
            LONG ClipRight = (Dirty->right > (LONG)ScanoutWidth) ? (LONG)ScanoutWidth : Dirty->right;
            LONG ClipBottom = (Dirty->bottom > (LONG)ScanoutHeight) ? (LONG)ScanoutHeight : Dirty->bottom;
            ULONG RectW;
            ULONG RectH;

            if (ClipLeft >= ClipRight || ClipTop >= ClipBottom)
            {
                continue;
            }

            RectW = (ULONG)(ClipRight - ClipLeft);
            RectH = (ULONG)(ClipBottom - ClipTop);

            Status = Ps4_2dStageAndUploadRectLocked(Engine2d,
                                                    ScanoutMcBase,
                                                    ScanoutPitchBytes,
                                                    SourcePixels,
                                                    SourcePitchBytes,
                                                    (ULONG)ClipLeft,
                                                    (ULONG)ClipTop,
                                                    RectW,
                                                    RectH,
                                                    BytesPerPixel,
                                                    &StageUsedBytes,
                                                    &LastFence,
                                                    &TotalBytes);
            if (!NT_SUCCESS(Status))
            {
                break;
            }

            RectsProcessed++;
        }
    }

    if (LastFence != 0ULL && LastFence > Engine2d->ScanoutFence)
        Engine2d->ScanoutFence = LastFence;

    /* Wait for final sDMA fence so scanout is updated and staging can be reused safely */
    if (NT_SUCCESS(Status) && LastFence != 0ULL)
    {
        Status = Ps4SdmaWaitFence(Engine2d->Sdma, LastFence, PS4_2D_PRESENT_TIMEOUT_MS);
        if (NT_SUCCESS(Status) && Engine2d->ScanoutFence == LastFence)
            Engine2d->ScanoutFence = 0;
    }

    Ps4_2dRecordSdmaStatusLocked(Engine2d, Status);

    if (!NT_SUCCESS(Status))
    {
        BOOLEAN PublishedWorkMayRemain = (LastFence != 0ULL || Engine2d->StagingFence != 0ULL);

        (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);
        if (PublishedWorkMayRemain)
            return (Status == STATUS_NOT_SUPPORTED) ? STATUS_DEVICE_NOT_READY : Status;
        InterlockedIncrement64(&Engine2d->CpuFallbacks);
        return STATUS_NOT_SUPPORTED;
    }

    if (Engine2d->Dce8 != NULL && Engine2d->Dce8->Initialized)
    {
        Ps4Dce8FlushHdp(Engine2d->Dce8);
    }

    InterlockedIncrement64(&Engine2d->PresentCalls);
    InterlockedExchangeAdd64(&Engine2d->PresentRects, (LONG64)RectsProcessed);
    InterlockedExchangeAdd64(&Engine2d->BytesTransferred, (LONG64)TotalBytes);

    (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);
    return STATUS_SUCCESS;
}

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
    _Out_opt_ PULONGLONG OutFence)
{
    PPS4_SDMA_STATE Sdma;
    ULONGLONG Fence = 0ULL;
    ULONGLONG BytesDone = 0ULL;
    NTSTATUS Status;

    if (OutFence != NULL)
    {
        *OutFence = 0ULL;
    }

    if (Engine2d == NULL || !Engine2d->Initialized ||
        Engine2d->Sdma == NULL || !Engine2d->Sdma->Initialized || !Engine2d->Sdma->Engine[0].Ready)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
    {
        return STATUS_INVALID_LEVEL;
    }

    if (DstMcAddr == 0ULL || DstSize == 0ULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Sdma = Engine2d->Sdma;

    switch (BltOp)
    {
        case PS4GPU_BLT_OP_COPY_LINEAR:
        {
            ULONGLONG DstOffset = (ULONGLONG)DstX;
            ULONGLONG SrcOffset = (ULONGLONG)SrcX;

            if (SrcMcAddr == 0ULL || SrcSize == 0ULL)
            {
                return STATUS_INVALID_PARAMETER;
            }

            if (Width == 0UL)
            {
                if (OutFence != NULL)
                {
                    *OutFence = Ps4SdmaQueryCompletedFence(Sdma);
                }
                return STATUS_SUCCESS;
            }

            if (DstOffset > DstSize || (ULONGLONG)Width > (DstSize - DstOffset) ||
                SrcOffset > SrcSize || (ULONGLONG)Width > (SrcSize - SrcOffset))
            {
                return STATUS_INVALID_PARAMETER;
            }

            (VOID)KeWaitForSingleObject(&Engine2d->Lock, Executive, KernelMode, FALSE, NULL);

            Status = Ps4SdmaCopyLinearWithWait(Sdma,
                                               DstMcAddr + DstOffset,
                                               SrcMcAddr + SrcOffset,
                                               Width,
                                               WaitMemGpuAddr,
                                               WaitMemRef,
                                               &Fence);
            if (NT_SUCCESS(Status) && WaitIdle && Fence != 0ULL)
            {
                Status = Ps4SdmaWaitFence(Sdma, Fence, PS4_2D_BLT_TIMEOUT_MS);
            }

            Ps4_2dRecordSdmaStatusLocked(Engine2d, Status);
            (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);

            if (!NT_SUCCESS(Status))
            {
                if (OutFence != NULL)
                    *OutFence = Fence;
                return Status;
            }

            BytesDone = (ULONGLONG)Width;
            InterlockedIncrement64(&Engine2d->BlitOps);
            InterlockedExchangeAdd64(&Engine2d->BytesTransferred, (LONG64)BytesDone);
            break;
        }

        case PS4GPU_BLT_OP_COPY_2D:
        {
            ULONGLONG StageUsedBytes = 0ULL;

            if (SrcMcAddr == 0ULL || SrcSize == 0ULL || !Ps4_2dValidBpp(BytesPerPixel))
            {
                return STATUS_INVALID_PARAMETER;
            }

            if (Width == 0UL || Height == 0UL)
            {
                if (OutFence != NULL)
                {
                    *OutFence = Ps4SdmaQueryCompletedFence(Sdma);
                }
                return STATUS_SUCCESS;
            }

            if (!Ps4_2dValidateRectBounds(DstSize, DstPitchBytes, DstX, DstY, Width, Height, BytesPerPixel) ||
                !Ps4_2dValidateRectBounds(SrcSize, SrcPitchBytes, SrcX, SrcY, Width, Height, BytesPerPixel))
            {
                return STATUS_INVALID_PARAMETER;
            }

            (VOID)KeWaitForSingleObject(&Engine2d->Lock, Executive, KernelMode, FALSE, NULL);

            Status = Ps4_2dCopyGpuRectLocked(Engine2d,
                                             DstMcAddr,
                                             DstPitchBytes,
                                             DstX,
                                             DstY,
                                             SrcMcAddr,
                                             SrcPitchBytes,
                                             SrcX,
                                             SrcY,
                                             Width,
                                             Height,
                                             BytesPerPixel,
                                             PS4_2D_BLT_TIMEOUT_MS,
                                             WaitMemGpuAddr,
                                             WaitMemRef,
                                             &StageUsedBytes,
                                             &Fence);
            if (NT_SUCCESS(Status) && (WaitIdle || StageUsedBytes != 0ULL) && Fence != 0ULL)
            {
                Status = Ps4SdmaWaitFence(Sdma, Fence, PS4_2D_BLT_TIMEOUT_MS);
            }

            Ps4_2dRecordSdmaStatusLocked(Engine2d, Status);
            (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);

            if (!NT_SUCCESS(Status))
            {
                if (OutFence != NULL)
                    *OutFence = Fence;
                return Status;
            }

            BytesDone = (ULONGLONG)Width * (ULONGLONG)BytesPerPixel * (ULONGLONG)Height;
            InterlockedIncrement64(&Engine2d->BlitOps);
            InterlockedExchangeAdd64(&Engine2d->BytesTransferred, (LONG64)BytesDone);
            break;
        }

        case PS4GPU_BLT_OP_FILL:
        {
            BOOLEAN IsLinearFill;
            ULONG Bpp = (BytesPerPixel != 0UL) ? BytesPerPixel : 4UL;

            if (Width == 0UL)
            {
                if (OutFence != NULL)
                {
                    *OutFence = Ps4SdmaQueryCompletedFence(Sdma);
                }
                return STATUS_SUCCESS;
            }

            /*
             * Support both linear byte fills (ps4gpu_uapi.h: Width=bytes, Height=0/1 or
             * DstPitchBytes=0) and 2D rectangular fills (Height > 1 with DstPitchBytes > 0,
             * or single-row pitched sub-rect).
             */
            IsLinearFill = (Height == 0UL || DstPitchBytes == 0UL) ||
                           (Height == 1UL && DstX == 0UL && DstY == 0UL &&
                            ((ULONGLONG)Width * (ULONGLONG)Bpp > (ULONGLONG)DstPitchBytes));

            if (IsLinearFill)
            {
                ULONGLONG DstOffset = (ULONGLONG)DstX;

                if (DstOffset > DstSize || (ULONGLONG)Width > (DstSize - DstOffset))
                {
                    return STATUS_INVALID_PARAMETER;
                }

                (VOID)KeWaitForSingleObject(&Engine2d->Lock, Executive, KernelMode, FALSE, NULL);

                Status = Ps4SdmaFillWithWait(Sdma,
                                             DstMcAddr + DstOffset,
                                             FillColor32,
                                             Width,
                                             WaitMemGpuAddr,
                                             WaitMemRef,
                                             &Fence);
                if (NT_SUCCESS(Status) && WaitIdle && Fence != 0ULL)
                {
                    Status = Ps4SdmaWaitFence(Sdma, Fence, PS4_2D_BLT_TIMEOUT_MS);
                }

                Ps4_2dRecordSdmaStatusLocked(Engine2d, Status);
                (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);

                if (!NT_SUCCESS(Status))
                {
                    if (OutFence != NULL)
                        *OutFence = Fence;
                    return Status;
                }

                BytesDone = (ULONGLONG)Width;
            }
            else
            {
                ULONGLONG RowBytes;
                ULONGLONG TotalFillBytes;

                if (!Ps4_2dValidBpp(Bpp) ||
                    !Ps4_2dValidateRectBounds(DstSize, DstPitchBytes, DstX, DstY, Width, Height, Bpp))
                {
                    return STATUS_INVALID_PARAMETER;
                }

                RowBytes = (ULONGLONG)Width * (ULONGLONG)Bpp;
                TotalFillBytes = RowBytes * (ULONGLONG)Height;

                (VOID)KeWaitForSingleObject(&Engine2d->Lock, Executive, KernelMode, FALSE, NULL);

                if (DstX == 0UL && RowBytes == (ULONGLONG)DstPitchBytes)
                {
                    /* Contiguous full-width band: emit chunked linear fills */
                    ULONGLONG Remaining = TotalFillBytes;
                    ULONGLONG Addr = DstMcAddr + ((ULONGLONG)DstY * (ULONGLONG)DstPitchBytes);
                    ULONGLONG ChunkWaitAddr = WaitMemGpuAddr;
                    ULONG ChunkWaitRef = WaitMemRef;

                    Status = STATUS_SUCCESS;
                    while (Remaining > 0ULL)
                    {
                        ULONG Chunk = (Remaining > (ULONGLONG)0xFFFF0000UL) ?
                                      0xFFFF0000UL : (ULONG)Remaining;
                        Status = Ps4SdmaFillWithWait(Sdma,
                                                     Addr,
                                                     FillColor32,
                                                     Chunk,
                                                     ChunkWaitAddr,
                                                     ChunkWaitRef,
                                                     &Fence);
                        ChunkWaitAddr = 0ULL;
                        ChunkWaitRef = 0UL;
                        if (!NT_SUCCESS(Status))
                        {
                            break;
                        }
                        Addr += Chunk;
                        Remaining -= Chunk;
                    }
                }
                else
                {
                    PS4_SDMA_BATCH Batch;
                    BOOLEAN BatchFallback = FALSE;

                    Status = Ps4SdmaBatchBegin(Sdma, &Batch);
                    if (NT_SUCCESS(Status) && WaitMemGpuAddr != 0ULL)
                    {
                        Status = Ps4SdmaBatchPollMemGe(&Batch,
                                                        WaitMemGpuAddr,
                                                        WaitMemRef,
                                                        TRUE);
                    }
                    if (NT_SUCCESS(Status))
                    {
                        Status = Ps4SdmaBatchFill2D(&Batch,
                                                    DstMcAddr,
                                                    DstPitchBytes,
                                                    DstX,
                                                    DstY,
                                                    Width,
                                                    Height,
                                                    FillColor32,
                                                    TRUE);
                    }
                    if (NT_SUCCESS(Status))
                        Status = Ps4SdmaBatchCommit(&Batch, TRUE, &Fence);
                    else if (Batch.Active)
                        Ps4SdmaBatchAbort(&Batch);

                    BatchFallback = (Status == STATUS_DEVICE_BUSY ||
                                     Status == STATUS_BUFFER_TOO_SMALL);
                    if (BatchFallback)
                    {
                        ULONGLONG RowAddr = DstMcAddr +
                            ((ULONGLONG)DstY * (ULONGLONG)DstPitchBytes) +
                            ((ULONGLONG)DstX * (ULONGLONG)Bpp);
                        ULONG Row;

                        Status = STATUS_SUCCESS;
                        for (Row = 0UL; Row < Height; Row++)
                        {
                            Status = Ps4SdmaFillWithWait(
                                         Sdma,
                                         RowAddr,
                                         FillColor32,
                                         (ULONG)RowBytes,
                                         (Row == 0UL) ? WaitMemGpuAddr : 0ULL,
                                         (Row == 0UL) ? WaitMemRef : 0UL,
                                         &Fence);
                            if (!NT_SUCCESS(Status))
                                break;
                            RowAddr += DstPitchBytes;
                        }
                    }
                }

                if (NT_SUCCESS(Status) && WaitIdle && Fence != 0ULL)
                {
                    Status = Ps4SdmaWaitFence(Sdma, Fence, PS4_2D_BLT_TIMEOUT_MS);
                }

                Ps4_2dRecordSdmaStatusLocked(Engine2d, Status);
                (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);

                if (!NT_SUCCESS(Status))
                {
                    if (OutFence != NULL)
                        *OutFence = Fence;
                    return Status;
                }

                BytesDone = TotalFillBytes;
            }

            InterlockedIncrement64(&Engine2d->FillOps);
            InterlockedExchangeAdd64(&Engine2d->BytesTransferred, (LONG64)BytesDone);
            break;
        }

        default:
            return STATUS_INVALID_PARAMETER;
    }

    if (OutFence != NULL)
    {
        *OutFence = Fence;
    }

    return STATUS_SUCCESS;
}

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
    _Out_opt_ PULONGLONG OutFence)
{
    return Ps4_2dExecuteBltEx(Engine2d,
                              BltOp,
                              DstMcAddr,
                              DstSize,
                              SrcMcAddr,
                              SrcSize,
                              FillColor32,
                              DstPitchBytes,
                              SrcPitchBytes,
                              DstX,
                              DstY,
                              SrcX,
                              SrcY,
                              Width,
                              Height,
                              BytesPerPixel,
                              WaitIdle,
                              0ULL,
                              0UL,
                              OutFence);
}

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
    _Out_opt_ PULONGLONG OutFence)
{
    ULONGLONG ScanoutMc;
    ULONG ScanoutWidth;
    ULONG ScanoutHeight;
    ULONG ScanoutPitch;
    ULONG EffectiveSrcPitch;
    ULONG CopyWidth;
    ULONG CopyHeight;
    ULONGLONG StageUsedBytes = 0ULL;
    ULONGLONG Fence = 0ULL;
    ULONGLONG TotalBytes;
    NTSTATUS Status;

    if (OutFence != NULL)
    {
        *OutFence = 0ULL;
    }

    if (Engine2d == NULL || !Engine2d->Initialized ||
        Engine2d->Sdma == NULL || !Engine2d->Sdma->Initialized || !Engine2d->Sdma->Engine[0].Ready ||
        Engine2d->Dce8 == NULL || !Engine2d->Dce8->Initialized)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
    {
        return STATUS_INVALID_LEVEL;
    }

    ScanoutMc = (Engine2d->Dce8->ActivePrimaryMc != 0ULL) ?
                Engine2d->Dce8->ActivePrimaryMc : Engine2d->Dce8->BootPrimaryMc;
    ScanoutWidth = Engine2d->Dce8->ActiveWidth;
    ScanoutHeight = Engine2d->Dce8->ActiveHeight;
    ScanoutPitch = Engine2d->Dce8->ActivePitchBytes;

    if (ScanoutMc == 0ULL || ScanoutWidth == 0UL || ScanoutHeight == 0UL ||
        ScanoutWidth > (MAXULONG / 4UL) || ScanoutPitch < (ScanoutWidth * 4UL))
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (SrcMcAddr == 0ULL || SrcSize == 0ULL || Width == 0UL || Height == 0UL ||
        DstX >= ScanoutWidth || DstY >= ScanoutHeight)
    {
        return STATUS_INVALID_PARAMETER;
    }

    CopyWidth = ((ScanoutWidth - DstX) < Width) ? (ScanoutWidth - DstX) : Width;
    CopyHeight = ((ScanoutHeight - DstY) < Height) ? (ScanoutHeight - DstY) : Height;

    if (SrcPitchBytes != 0UL)
    {
        EffectiveSrcPitch = SrcPitchBytes;
    }
    else
    {
        if (Width > (MAXULONG / 4UL))
        {
            return STATUS_INVALID_PARAMETER;
        }
        EffectiveSrcPitch = Width * 4UL;
    }

    if (!Ps4_2dValidateRectBounds(SrcSize, EffectiveSrcPitch, SrcX, SrcY, CopyWidth, CopyHeight, 4UL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (WaitVBlank)
    {
        (VOID)Ps4Dce8WaitForVBlank(Engine2d->Dce8, PS4_2D_VBLANK_TIMEOUT_MS);
    }

    (VOID)KeWaitForSingleObject(&Engine2d->Lock, Executive, KernelMode, FALSE, NULL);

    Status = Ps4_2dCopyGpuRectLocked(Engine2d,
                                     ScanoutMc,
                                     ScanoutPitch,
                                     DstX,
                                     DstY,
                                     SrcMcAddr,
                                     EffectiveSrcPitch,
                                     SrcX,
                                     SrcY,
                                     CopyWidth,
                                     CopyHeight,
                                     4UL,
                                     PS4_2D_BLT_TIMEOUT_MS,
                                     WaitMemGpuAddr,
                                     WaitMemRef,
                                     &StageUsedBytes,
                                     &Fence);

    if (Fence != 0ULL && Fence > Engine2d->ScanoutFence)
        Engine2d->ScanoutFence = Fence;

    if (NT_SUCCESS(Status) && (!Async || StageUsedBytes != 0ULL) && Fence != 0ULL)
    {
        Status = Ps4SdmaWaitFence(Engine2d->Sdma, Fence, PS4_2D_BLT_TIMEOUT_MS);
        if (NT_SUCCESS(Status) && Engine2d->ScanoutFence == Fence)
            Engine2d->ScanoutFence = 0;
    }

    Ps4_2dRecordSdmaStatusLocked(Engine2d, Status);

    if (NT_SUCCESS(Status))
    {
        if (!Async)
        {
            Ps4Dce8FlushHdp(Engine2d->Dce8);
        }
        TotalBytes = (ULONGLONG)CopyWidth * 4ULL * (ULONGLONG)CopyHeight;
        InterlockedIncrement64(&Engine2d->BlitOps);
        InterlockedIncrement64(&Engine2d->PresentCalls);
        InterlockedIncrement64(&Engine2d->PresentRects);
        InterlockedExchangeAdd64(&Engine2d->BytesTransferred, (LONG64)TotalBytes);
    }

    if (OutFence != NULL)
        *OutFence = Fence;
    (VOID)KeReleaseMutex(&Engine2d->Lock, FALSE);
    return Status;
}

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
    _Out_opt_ PULONGLONG OutFence)
{
    return Ps4_2dPresentBoEx(Engine2d,
                             SrcMcAddr,
                             SrcSize,
                             SrcPitchBytes,
                             SrcX,
                             SrcY,
                             DstX,
                             DstY,
                             Width,
                             Height,
                             WaitVBlank,
                             FALSE,
                             0ULL,
                             0UL,
                             OutFence);
}
