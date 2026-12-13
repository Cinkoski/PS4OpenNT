/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     PS4 GPU boot, error, probe and trace logging
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ntddk.h>

typedef enum _PS4_GPU_LOG_LEVEL
{
    Ps4GpuLogBoot,
    Ps4GpuLogError,
    Ps4GpuLogProbe,
    Ps4GpuLogTrace
} PS4_GPU_LOG_LEVEL;

VOID
Ps4GpuLogSetVerbose(_In_ BOOLEAN Enabled);

BOOLEAN
Ps4GpuLogTraceEnabled(VOID);

VOID
Ps4GpuLogInitialize(VOID);

VOID
__cdecl
Ps4GpuLog(
    _In_ PS4_GPU_LOG_LEVEL Level,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

VOID
Ps4GpuLogCleanup(VOID);
