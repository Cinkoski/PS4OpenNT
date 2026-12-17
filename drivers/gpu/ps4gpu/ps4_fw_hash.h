/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Firmware SHA-256 helper
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#ifndef UNIT_TEST
#include <ntddk.h>
#else
#include <stddef.h>
#include <stdint.h>
typedef unsigned char UCHAR;
typedef size_t SIZE_T;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef void VOID;
#ifndef _In_reads_bytes_
#define _In_reads_bytes_(x)
#define _In_
#define _Out_writes_all_(x)
#endif
#ifndef _Out_writes_all_
#define _Out_writes_all_(x)
#endif
#endif

#define PS4_FW_SHA256_BYTES 32UL

VOID
Ps4FwSha256(
    _In_reads_bytes_(Bytes) const UCHAR *Data,
    _In_ SIZE_T Bytes,
    _Out_writes_all_(PS4_FW_SHA256_BYTES) UCHAR Digest[PS4_FW_SHA256_BYTES]);
