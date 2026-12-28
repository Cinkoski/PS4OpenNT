/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Thread-group planner of GFX7 tessellation draws
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

#include <ps4/ps4_wddm_3d.h>

#define PS4_GFX7_TESS_MAX_GROUP_VERTICES 256UL
#define PS4_GFX7_TESS_WAVE_LANES         64UL
/* RSRC2_LS.LDS_SIZE counts 512-byte units. */
#define PS4_GFX7_TESS_LDS_UNIT_BYTES      512UL

/* Patches per thread group, or 0 when one patch does not fit. The rules are those of
 * ac_compute_num_tess_patches in Mesa 24.3 for a GFX7 chip with two shader engines. */
static __inline ULONG
Ps4Gfx7PlanTessPatches(ULONG InputPoints, ULONG OutputPoints, ULONG LdsBytesPerPatch, ULONG OffchipBytesPerPatch)
{
    const ULONG Points = InputPoints > OutputPoints ? InputPoints : OutputPoints;
    const ULONG Spare = Points > 8UL ? Points : 8UL;
    ULONG Patches, Vertices;

    if (InputPoints == 0UL || OutputPoints == 0UL || Points > PS4_GFX7_TESS_MAX_POINTS ||
        LdsBytesPerPatch > PS4_GFX7_TESS_MAX_LDS_BYTES ||
        OffchipBytesPerPatch > PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES)
        return 0UL;
    Patches = PS4_GFX7_TESS_MAX_GROUP_VERTICES / Points;
    /* No distributed tessellation: small groups balance the two shader engines. */
    if (Patches > 16UL)
        Patches = 16UL;
    if (OffchipBytesPerPatch != 0UL && Patches > PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES / OffchipBytesPerPatch)
        Patches = PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES / OffchipBytesPerPatch;
    /* Half of the LDS, so that two groups fit in a compute unit. */
    if (LdsBytesPerPatch != 0UL && Patches > PS4_GFX7_TESS_MAX_LDS_BYTES / 2UL / LdsBytesPerPatch)
        Patches = PS4_GFX7_TESS_MAX_LDS_BYTES / 2UL / LdsBytesPerPatch;
    if (Patches == 0UL)
        Patches = 1UL;
    /* Only for speed: drop a last wave that would be mostly empty. */
    Vertices = Patches * Points;
    if (Vertices > PS4_GFX7_TESS_WAVE_LANES &&
        PS4_GFX7_TESS_WAVE_LANES - Vertices % PS4_GFX7_TESS_WAVE_LANES >= Spare)
        Patches = (Vertices & ~(PS4_GFX7_TESS_WAVE_LANES - 1UL)) / Points;
    return Patches;
}

/* RSRC2_LS.LDS_SIZE of a group. */
static __inline ULONG
Ps4Gfx7TessLdsUnits(ULONG Patches, ULONG LdsBytesPerPatch)
{
    return (Patches * LdsBytesPerPatch + PS4_GFX7_TESS_LDS_UNIT_BYTES - 1UL) / PS4_GFX7_TESS_LDS_UNIT_BYTES;
}
