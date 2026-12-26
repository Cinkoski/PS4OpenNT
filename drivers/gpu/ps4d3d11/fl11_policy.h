/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D11 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     FL 11.0 capability publication policy
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ps4/ps4gpu_uapi.h>

#define PS4D3D11_FL11_OFFLINE_REQUIRED_MASK \
    PS4GPU_FL11_HARDWARE_REQUIRED_MASK

#define PS4D3D11_FL11_OFFLINE_QUALIFIED_MASK 0UL

#if defined(PS4D3D11_OFFLINE_FL11_QUALIFIED) && \
    PS4D3D11_FL11_OFFLINE_QUALIFIED_MASK != \
        PS4D3D11_FL11_OFFLINE_REQUIRED_MASK
#error FL 11.0 offline qualification is incomplete
#endif

static __inline int
Ps4D3d11CanAdvertiseFl11(
    unsigned long OfflineQualified,
    unsigned long HardwareQualified,
    unsigned long HardwareRequired)
{
    return (OfflineQualified & HardwareRequired) == HardwareRequired &&
           HardwareRequired != 0UL &&
           (HardwareQualified & HardwareRequired) == HardwareRequired;
}
