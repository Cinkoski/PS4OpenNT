/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Correct Liverpool VCE H.264 SPS framing and crop metadata
 */

#pragma once

#ifndef UNIT_TEST
#include <ntddk.h>
#else
#include "ntddk.h"
#endif

NTSTATUS
Ps4VcePatchLiverpoolSps(
    _Inout_updates_bytes_(Capacity) UCHAR *Bitstream,
    _In_ ULONG Bytes,
    _In_ ULONG Capacity,
    _In_ ULONG CodedWidth,
    _In_ ULONG CodedHeight,
    _In_ ULONG VisibleWidth,
    _In_ ULONG VisibleHeight,
    _In_ ULONG FrameRateNumerator,
    _In_ ULONG FrameRateDenominator,
    _In_ ULONG RequestedProfile,
    _Out_ ULONG *PatchedBytes);
