/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD CIK/Liverpool firmware loader & header parser
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ntddk.h>
#include "ps4_fw_hash.h"

/* Legacy location, searched after C:\FW (see ps4/ps4fw_path.h). */
#define PS4_FW_DIR_PATH L"\\SystemRoot\\System32\\drivers\\amdgpu\\"
#define PS4_FW_IP_VERSION_ANY       0xFFFFU
#define PS4_FW_UCODE_VERSION_ANY    0xFFFFFFFFUL

typedef struct _PS4_COMMON_FW_HEADER
{
    ULONG  SizeBytes;
    ULONG  HeaderSizeBytes;
    USHORT HeaderVersionMajor;
    USHORT HeaderVersionMinor;
    USHORT IpVersionMajor;
    USHORT IpVersionMinor;
    ULONG  UcodeVersion;
    ULONG  UcodeSizeBytes;
    ULONG  UcodeArrayOffsetBytes;
    ULONG  Crc32;
} PS4_COMMON_FW_HEADER, *PPS4_COMMON_FW_HEADER;

typedef struct _PS4_GFX_FW_HEADER_V1_0
{
    PS4_COMMON_FW_HEADER Header;
    ULONG UcodeFeatureVersion;
    ULONG JtOffset;
    ULONG JtSize;
} PS4_GFX_FW_HEADER_V1_0, *PPS4_GFX_FW_HEADER_V1_0;

typedef struct _PS4_RLC_FW_HEADER_V1_0
{
    PS4_COMMON_FW_HEADER Header;
    ULONG UcodeFeatureVersion;
    ULONG SaveAndRestoreOffset;
    ULONG ClearStateDescriptorOffset;
    ULONG AvailScratchRamLocations;
    ULONG MasterPktDescriptionOffset;
} PS4_RLC_FW_HEADER_V1_0, *PPS4_RLC_FW_HEADER_V1_0;

typedef struct _PS4_SDMA_FW_HEADER_V1_0
{
    PS4_COMMON_FW_HEADER Header;
    ULONG UcodeFeatureVersion;
    ULONG UcodeChangeVersion;
    ULONG JtOffset;
    ULONG JtSize;
} PS4_SDMA_FW_HEADER_V1_0, *PPS4_SDMA_FW_HEADER_V1_0;

typedef struct _PS4_FW_IMAGE
{
    PUCHAR RawBuffer;
    ULONG  RawSize;
    const PS4_COMMON_FW_HEADER *Header;
    const UCHAR *Payload;
    ULONG  PayloadSize;
    ULONG  UcodeVersion;
    ULONG  FeatureVersion;
} PS4_FW_IMAGE, *PPS4_FW_IMAGE;

typedef struct _PS4_FW_PIN
{
    PCWSTR FileName;
    USHORT ExpectedIpVersionMajor;
    USHORT ExpectedIpVersionMinor;
    ULONG ExpectedUcodeVersion;
    ULONG ExpectedFileBytes;
    ULONG ExpectedPayloadOffset;
    ULONG ExpectedPayloadBytes;
    ULONG ExpectedPayloadCrc32;
    UCHAR Sha256[PS4_FW_SHA256_BYTES];
} PS4_FW_PIN, *PPS4_FW_PIN;

extern const PS4_FW_PIN Ps4FwPinUvdLiverpool;
extern const PS4_FW_PIN Ps4FwPinUvdGladius;

/*
 * Load an AMD firmware blob named FileName from C:\FW, or from the legacy
 * \SystemRoot\System32\drivers\amdgpu directory, at PASSIVE_LEVEL, validate
 * common_firmware_header bounds and declared file size, and return the parsed
 * PS4_FW_IMAGE. Caller releases with Ps4FwFree().
 */
NTSTATUS
Ps4FwLoad(
    _In_ PCWSTR FileName,
    _Out_ PPS4_FW_IMAGE Image);

NTSTATUS
Ps4FwLoadExpected(
    _In_ PCWSTR FileName,
    _In_ USHORT ExpectedIpVersionMajor,
    _In_ USHORT ExpectedIpVersionMinor,
    _In_ ULONG ExpectedUcodeVersion,
    _Out_ PPS4_FW_IMAGE Image);

/* The caller must establish redistribution/use consent before this function
 * is allowed to open the external file. A missing or mismatched full-file hash
 * is a hard failure and no bytes are returned to the caller. */
NTSTATUS
Ps4FwLoadPinned(
    _In_ const PS4_FW_PIN *Pin,
    _In_ BOOLEAN LegalConsentGranted,
    _Out_ PPS4_FW_IMAGE Image);

VOID
Ps4FwFree(
    _Inout_ PPS4_FW_IMAGE Image);
