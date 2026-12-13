/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Native GFX7 LINEAR_ALIGNED mip layout for 32-bit 2D color
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#define PS4_GFX7_MIP2D_MAX_DIM    8192UL
#define PS4_GFX7_MIP2D_MAX_LEVELS 14UL

typedef struct _PS4_GFX7_MIP2D_LEVEL
{
    ULONG Offset;
    ULONG PitchBytes;
} PS4_GFX7_MIP2D_LEVEL;

static __inline ULONG
Ps4Gfx7Mip2dRoundPow2(ULONG Value)
{
    ULONG Power = 1UL;
    while (Power < Value)
        Power <<= 1;
    return Power;
}

static __inline BOOLEAN
Ps4Gfx7Mip2dLayout(ULONG Width, ULONG Height, ULONG Levels,
                   PS4_GFX7_MIP2D_LEVEL *Layout, ULONG *Span)
{
    ULONG Level, BasePitch = 0UL, Offset = 0UL;

    if (Width == 0UL || Width > PS4_GFX7_MIP2D_MAX_DIM ||
        Height == 0UL || Height > PS4_GFX7_MIP2D_MAX_DIM ||
        Levels < 2UL || Levels > PS4_GFX7_MIP2D_MAX_LEVELS)
        return FALSE;

    /*
     * AMD AddrLib 1: POW2_PAD on all levels; derive pitch from the padded base
     * pitch, align to 64 bytes, and grow it until each slice spans a whole
     * 256-byte pipe interleave. Each slice already meets the next base alignment.
     */
    for (Level = 0UL; Level < Levels; ++Level)
    {
        ULONG Rows = Ps4Gfx7Mip2dRoundPow2(Height);
        ULONG Pitch = Level == 0UL ? Ps4Gfx7Mip2dRoundPow2(Width) : BasePitch >> Level;
        ULONG MinimumPitch = Rows < 4UL ? 64UL / Rows : 16UL;

        if (Pitch < MinimumPitch)
            Pitch = MinimumPitch;
        if (Level == 0UL)
            BasePitch = Pitch;

        if (Layout != NULL)
        {
            Layout[Level].Offset = Offset;
            Layout[Level].PitchBytes = Pitch * 4UL;
        }
        Offset += Pitch * Rows * 4UL;

        if (Level + 1UL < Levels && Width == 1UL && Height == 1UL)
            return FALSE;
        Width = Width > 1UL ? Width >> 1 : 1UL;
        Height = Height > 1UL ? Height >> 1 : 1UL;
    }

    *Span = Offset;
    return TRUE;
}
