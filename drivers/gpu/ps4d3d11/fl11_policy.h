/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D11 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     FL 11.0 capability publication policy
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ps4/ps4gpu_uapi.h>

/* Set one bit per area in the change that completes it with host evidence. */
#define PS4D3D11_FL11_OFFLINE_QUALIFIED_MASK 0UL

static __inline int
Ps4D3d11CanAdvertiseFl11(
    unsigned long OfflineQualified,
    unsigned long HardwareQualified)
{
    const unsigned long Required = PS4GPU_FL11_HARDWARE_REQUIRED_MASK;

    return (OfflineQualified & Required) == Required &&
           (HardwareQualified & Required) == Required;
}

/*
 * Tests can have the unqualified level: the registry opens it for the adapter, and
 * the process has to ask as well. DWM asks for 11_0 first, so without the second
 * step a driver bug on a new path could take the desktop with it.
 */
static __inline int
Ps4D3d11TestsFl11(
    unsigned long UmdFeatures,
    int ProcessAsked)
{
    return ProcessAsked && (UmdFeatures & PS4GPU_UMD_FEATURE_FL11_TEST) != 0;
}
