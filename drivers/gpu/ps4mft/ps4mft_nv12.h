/*
 * PROJECT:     LiberNT PS4 Media Foundation transforms
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Stage visible system-memory NV12 into a coded allocation
 */

#pragma once

#ifdef UNIT_TEST
#include "ntddk.h"
#else
#include <windef.h>
#endif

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
    _In_ ULONG VisibleHeight);
