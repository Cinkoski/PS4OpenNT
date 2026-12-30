/*
 * PROJECT:     LiberNT PlayStation 4 GPU Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD Liverpool / CIK DCE8.1 display controller interface
 * COPYRIGHT:   Copyright 2026 LiberNT Contributors
 */

#pragma once

#include <ntddk.h>

struct _PS4_IH_STATE;

typedef struct _PS4_DCE8_MODE {
    ULONG Width;
    ULONG Height;
    ULONG Pitch;
    ULONG RefreshHz;
    ULONG PixelClockKhz;
    ULONG HTotal;
    ULONG HSyncStart;
    ULONG HSyncEnd;
    ULONG VTotal;
    ULONG VSyncStart;
    ULONG VSyncEnd;
    BOOLEAN HSyncPos;
    BOOLEAN VSyncPos;
    UCHAR Vic;
} PS4_DCE8_MODE, *PPS4_DCE8_MODE;

#define PS4_DCE8_MAX_AUDIO_SPREAD_PPM   10000UL
/* DPREFCLK spread of a VBIOS without a table entry, measured on CUH-2216A. */
#define PS4_DCE8_DEFAULT_AUDIO_SPREAD_PPM 2380UL

typedef struct _PS4_DCE8_STATE {
    volatile UCHAR *MmioBase;
    ULONG MmioLength;
    ULONGLONG Bar0Phys;
    ULONGLONG Bar0Size;
    ULONGLONG McFbBase;
    ULONGLONG McFbSize;
    ULONGLONG BootPrimaryMc;
    ULONGLONG ActivePrimaryMc;
    ULONG ActivePitchBytes;
    ULONG ActiveWidth;
    ULONG ActiveHeight;
    ULONG ActiveCrtc;
    BOOLEAN Initialized;
    BOOLEAN CursorEnabled;
    ULONGLONG CursorVramMc;
    PVOID CursorVramVa;
    ULONG CursorHotX;
    ULONG CursorHotY;
    ULONG CursorWidth;
    ULONG CursorHeight;
    BOOLEAN DisplayPoweredOn;
    ULONG ActiveDig;
    BOOLEAN AudioConfigured;
    BOOLEAN AudioSpreadOverride;    /* AudioSpreadPpm replaces the VBIOS value */
    ULONG AudioSpreadPpm;
    struct _PS4_IH_STATE *Ih;
} PS4_DCE8_STATE, *PPS4_DCE8_STATE;

NTSTATUS
Ps4Dce8Init(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ ULONGLONG Bar0Phys,
    _In_ ULONGLONG Bar0Size);

VOID
Ps4Dce8AttachIh(
    _Inout_ PPS4_DCE8_STATE State,
    _In_opt_ struct _PS4_IH_STATE *Ih);

BOOLEAN
Ps4Dce8CpuPhysToMc(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONGLONG CpuPhys,
    _Out_ PULONGLONG McAddr);

VOID
Ps4Dce8FlushHdp(
    _In_ const PS4_DCE8_STATE *State);

NTSTATUS
Ps4Dce8SetPrimary(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ ULONGLONG CpuPhysAddr,
    _In_ ULONG PitchBytes,
    _In_ ULONG Width,
    _In_ ULONG Height);

/* Show another surface with the current geometry from the next vertical blank on. */
NTSTATUS
Ps4Dce8QueueFlip(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ ULONGLONG CpuPhysAddr);

NTSTATUS
Ps4Dce8SetMode(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ const PS4_DCE8_MODE *Mode,
    _In_ ULONGLONG PrimaryCpuPhys);

NTSTATUS
Ps4Dce8SetPower(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ BOOLEAN PowerOn);

NTSTATUS
Ps4Dce8QueryScanLine(
    _In_ const PS4_DCE8_STATE *State,
    _Out_ PULONG ScanLine,
    _Out_ PBOOLEAN InVBlank);

BOOLEAN
Ps4Dce8WaitForVBlank(
    _In_ const PS4_DCE8_STATE *State,
    _In_ ULONG TimeoutMs);

PHYSICAL_ADDRESS
Ps4Dce8GetScanoutAddress(
    _In_ const PS4_DCE8_STATE *State,
    _In_ PHYSICAL_ADDRESS Fallback);

NTSTATUS
Ps4Dce8SetupCursorBuffer(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ ULONGLONG CursorCpuPhys,
    _In_ PVOID CursorVa);

NTSTATUS
Ps4Dce8UpdateCursor(
    _Inout_ PPS4_DCE8_STATE State,
    _In_ BOOLEAN Visible,
    _In_ LONG X,
    _In_ LONG Y,
    _In_opt_ const ULONG *PixelsArgb,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _In_ ULONG HotX,
    _In_ ULONG HotY);

VOID
Ps4Dce8DisableCursor(
    _Inout_ PPS4_DCE8_STATE State);

NTSTATUS
Ps4Dce8ConfigureAudio(
    _Inout_ PPS4_DCE8_STATE State);
