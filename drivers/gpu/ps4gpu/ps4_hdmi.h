/*
 * PROJECT:     LiberNT PlayStation 4 GPU Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Panasonic MN864729/MN86471A HDMI bridge and EDID interface
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ntddk.h>

#define PS4_HDMI_MAX_EDID_SIZE 256

typedef struct _PS4_HDMI_STATE {
    BOOLEAN BridgeReady;
    BOOLEAN EdidValid;
    BOOLEAN LiveLinkPreserved;
    BOOLEAN AudioConfigured;
    ULONG EdidLength;
    UCHAR Edid[PS4_HDMI_MAX_EDID_SIZE];
    ULONG PreferredWidth;
    ULONG PreferredHeight;
    ULONG PreferredRefreshHz;
    ULONG PreferredPixelClockKhz;
} PS4_HDMI_STATE, *PPS4_HDMI_STATE;

VOID
Ps4HdmiInit(
    _Out_ PPS4_HDMI_STATE State);

NTSTATUS
Ps4HdmiQueryConnection(
    _Out_ PBOOLEAN Connected);

NTSTATUS
Ps4HdmiProbeAndReadEdid(
    _Inout_ PPS4_HDMI_STATE State);

NTSTATUS
Ps4HdmiGetEdid(
    _Inout_ PPS4_HDMI_STATE State,
    _Out_writes_bytes_(BufferSize) PVOID Buffer,
    _In_ ULONG BufferSize,
    _Out_ PULONG BytesCopied);

NTSTATUS
Ps4HdmiConfigureMode(
    _Inout_ PPS4_HDMI_STATE State,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG RefreshHz,
    _In_ ULONG PixelClockKhz,
    _In_ UCHAR Vic);

NTSTATUS
Ps4HdmiSetAvMute(
    _Inout_ PPS4_HDMI_STATE State,
    _In_ BOOLEAN Mute);

NTSTATUS
Ps4HdmiConfigureAudio(
    _Inout_ PPS4_HDMI_STATE State);
