/*
 * PROJECT:     LiberNT PS4 Media Foundation transforms
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Stage visible system-memory NV12 into a coded allocation
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4mft_nv12.h"

#include <string.h>

static BOOLEAN
Ps4MftMultiplyAdd(
    ULONG Left,
    ULONG Right,
    SIZE_T Extra,
    SIZE_T *Result)
{
    const ULONGLONG Product = (ULONGLONG)Left * Right;
    if (Product > (ULONGLONG)((SIZE_T)-1) - Extra)
        return FALSE;
    *Result = (SIZE_T)Product + Extra;
    return TRUE;
}

BOOLEAN
Ps4MftStageNv12(
    _Out_writes_bytes_(DestinationBytes) UCHAR *Destination,
    _In_ SIZE_T DestinationBytes,
    _In_ ULONG CodedWidth,
    _In_ ULONG CodedHeight,
    _In_reads_bytes_(SourceBytes) const UCHAR *Source,
    _In_ SIZE_T SourceBytes,
    _In_ ULONG SourcePitch,
    _In_ ULONG VisibleWidth,
    _In_ ULONG VisibleHeight)
{
    SIZE_T CodedFrameBytes, SourceFrameBytes, CodedUvOffset;
    SIZE_T ChromaBytes;
    UCHAR *DestinationUv;
    const UCHAR *SourceUv;

    if (Destination == NULL || Source == NULL ||
        CodedWidth == 0 || CodedHeight == 0 ||
        VisibleWidth == 0 || VisibleHeight == 0 ||
        ((CodedWidth | CodedHeight | VisibleWidth | VisibleHeight) & 1) != 0 ||
        VisibleWidth > CodedWidth || VisibleHeight > CodedHeight ||
        CodedWidth - VisibleWidth >= 16 ||
        CodedHeight - VisibleHeight >= 16 ||
        SourcePitch < VisibleWidth)
        return FALSE;

    if (!Ps4MftMultiplyAdd(CodedWidth, CodedHeight, 0, &CodedUvOffset) ||
        !Ps4MftMultiplyAdd(CodedWidth, CodedHeight / 2, 0, &ChromaBytes) ||
        ChromaBytes > (SIZE_T)-1 - CodedUvOffset)
        return FALSE;
    CodedFrameBytes = CodedUvOffset + ChromaBytes;
    if (DestinationBytes < CodedFrameBytes ||
        !Ps4MftMultiplyAdd(SourcePitch, VisibleHeight, 0, &SourceFrameBytes))
        return FALSE;
    if (!Ps4MftMultiplyAdd(SourcePitch, VisibleHeight / 2, SourceFrameBytes,
                           &SourceFrameBytes) ||
        SourceBytes < SourceFrameBytes)
        return FALSE;

    memset(Destination, 0, CodedFrameBytes);
    DestinationUv = Destination + CodedUvOffset;
    SourceUv = Source + (SIZE_T)SourcePitch * VisibleHeight;

    for (ULONG Row = 0; Row < VisibleHeight; ++Row)
    {
        const UCHAR *SourceRow = Source + (SIZE_T)Row * SourcePitch;
        UCHAR *DestinationRow = Destination + (SIZE_T)Row * CodedWidth;
        memcpy(DestinationRow, SourceRow, VisibleWidth);
        memset(DestinationRow + VisibleWidth, SourceRow[VisibleWidth - 1],
               CodedWidth - VisibleWidth);
    }
    if (VisibleHeight < CodedHeight)
    {
        const UCHAR *LastRow =
            Destination + (SIZE_T)(VisibleHeight - 1) * CodedWidth;
        for (ULONG Row = VisibleHeight; Row < CodedHeight; ++Row)
            memcpy(Destination + (SIZE_T)Row * CodedWidth,
                   LastRow, CodedWidth);
    }

    for (ULONG Row = 0; Row < VisibleHeight / 2; ++Row)
    {
        const UCHAR *SourceRow = SourceUv + (SIZE_T)Row * SourcePitch;
        UCHAR *DestinationRow = DestinationUv + (SIZE_T)Row * CodedWidth;
        memcpy(DestinationRow, SourceRow, VisibleWidth);
        for (ULONG Column = VisibleWidth; Column < CodedWidth; Column += 2)
        {
            DestinationRow[Column] = SourceRow[VisibleWidth - 2];
            DestinationRow[Column + 1] = SourceRow[VisibleWidth - 1];
        }
    }
    if (VisibleHeight < CodedHeight)
    {
        const UCHAR *LastRow =
            DestinationUv + (SIZE_T)(VisibleHeight / 2 - 1) * CodedWidth;
        for (ULONG Row = VisibleHeight / 2; Row < CodedHeight / 2; ++Row)
            memcpy(DestinationUv + (SIZE_T)Row * CodedWidth,
                   LastRow, CodedWidth);
    }
    return TRUE;
}
