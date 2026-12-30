/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Native GFX7 mip layouts: LINEAR_ALIGNED color, 1D_TILED_THIN1 BC and depth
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

/* AddrLib 1 for GFX6 and later: a LINEAR_ALIGNED pitch is a multiple of 8 elements and 64
 * bytes. Other pitches need LINEAR_GENERAL. */
static __inline BOOLEAN
Ps4Gfx7LinearAligned(ULONG PitchElements, ULONG ElementBytes)
{
    return (PitchElements & 7UL) == 0UL && ((PitchElements * ElementBytes) & 63UL) == 0UL;
}

#define PS4_GFX7_MIP_MAX_DIM      16384UL
#define PS4_GFX7_MIP_MAX_SLICES   2048UL
#define PS4_GFX7_MIP_MAX_LEVELS   15UL

typedef struct _PS4_GFX7_MIP_DESC
{
    ULONG Width;         /* Texels of level 0. */
    ULONG Height;
    ULONG Depth;         /* 1 except for volumes. */
    ULONG Layers;        /* Array slices, 6 per cube; 1 for volumes. */
    ULONG Levels;
    ULONG ElementBytes;  /* Per texel, or per 4x4 block of a BC format. */
    BOOLEAN BlockCompressed;
    BOOLEAN DepthTiled;  /* A depth or stencil plane. */
} PS4_GFX7_MIP_DESC;

typedef struct _PS4_GFX7_MIP_LEVEL
{
    ULONG Offset;
    ULONG PitchBytes;    /* From one row of texels or blocks to the next. */
    ULONG Rows;          /* Padded rows of texels or blocks in a slice. */
    ULONG SliceBytes;    /* From one slice to the next, a multiple of 256. */
} PS4_GFX7_MIP_LEVEL;

/*
 * The layout that the texture unit derives from an image descriptor with POW2_PAD, for
 * any color format and dimension. It follows AMD AddrLib 1 as Mesa uses it for GFX7:
 * a level holds all its slices one after another. Width, height and slice count are
 * padded to powers of two on every level, level 0 included. The pitch of a level comes
 * from the padded pitch of level 0. Color uses LINEAR_ALIGNED, whose pitch is a multiple
 * of 64 bytes and 8 texels and grows until a slice covers whole groups of 256 bytes and
 * 64 texels. BC uses 1D_TILED_THIN1, which pads to 8x8 blocks. A 12-byte texel is three
 * 32-bit elements to AddrLib, so its pitch is a power of two of elements and not a whole
 * number of texels. Depth planes use 1D_TILED_THIN1 in 8x8 tiles of texels. The depth
 * unit has one pitch for depth and stencil, so level 0 is at least 32 texels wide and as
 * wide as it is high: then the pitch of both planes only differs on levels of one tile
 * row, where it does not matter. Span is the end of the last level; Layout may be NULL.
 */
static __inline BOOLEAN
Ps4Gfx7MipLayout(const PS4_GFX7_MIP_DESC *Desc, PS4_GFX7_MIP_LEVEL *Layout, ULONG *Span)
{
    /* The elements of a texel. */
    const ULONG Parts = Desc->ElementBytes == 12UL ? 3UL : 1UL;
    const ULONG Bytes = Desc->ElementBytes / Parts;
    const ULONG Block = Desc->BlockCompressed ? 4UL : 1UL;
    ULONG Width = Desc->Width, Height = Desc->Height, Depth = Desc->Depth;
    ULONG Align, Group, Level, BasePitch = 0UL;
    ULONGLONG Offset = 0ULL;

    if (Width == 0UL || Width > PS4_GFX7_MIP_MAX_DIM || Height == 0UL || Height > PS4_GFX7_MIP_MAX_DIM ||
        Depth == 0UL || Depth > PS4_GFX7_MIP_MAX_SLICES ||
        Desc->Layers == 0UL || Desc->Layers > PS4_GFX7_MIP_MAX_SLICES ||
        (Depth > 1UL && Desc->Layers > 1UL) ||
        Desc->Levels == 0UL || Desc->Levels > PS4_GFX7_MIP_MAX_LEVELS ||
        Bytes == 0UL || Bytes > 16UL || (Bytes & (Bytes - 1UL)) != 0UL ||
        (Desc->BlockCompressed && Bytes < 8UL) ||
        (Desc->DepthTiled && (Desc->BlockCompressed || Parts != 1UL || Bytes > 4UL || Depth != 1UL)))
        return FALSE;

    Align = Desc->BlockCompressed || Desc->DepthTiled || Bytes >= 8UL ? 8UL : 64UL / Bytes;
    Group = Bytes >= 4UL ? 64UL : 256UL / Bytes;
    if (Desc->DepthTiled)
    {
        if (Width < 32UL)
            Width = 32UL;
        if (Width < Height)
            Width = Height;
    }
    for (Level = 0UL; Level < Desc->Levels; ++Level)
    {
        const ULONG Slices = Ps4Gfx7Mip2dRoundPow2(Depth) * Ps4Gfx7Mip2dRoundPow2(Desc->Layers);
        const ULONG Texels = Level == 0UL ? Width * Parts : BasePitch >> Level;
        ULONG Pitch = Ps4Gfx7Mip2dRoundPow2((Texels + Block - 1UL) / Block);
        ULONG Rows = Ps4Gfx7Mip2dRoundPow2((Height + Block - 1UL) / Block);

        /* All factors are powers of two, so a maximum aligns. */
        if (Pitch < Align)
            Pitch = Align;
        if ((Desc->BlockCompressed || Desc->DepthTiled) && Rows < 8UL)
            Rows = 8UL;
        if (!Desc->BlockCompressed && Pitch * Rows < Group)
            Pitch = Group / Rows;
        if (Level == 0UL)
            BasePitch = Pitch * Block;

        if (Offset > 0xFFFFFFFFUL)
            return FALSE;
        if (Layout != NULL)
        {
            Layout[Level].Offset = (ULONG)Offset;
            Layout[Level].PitchBytes = Pitch * Bytes;
            Layout[Level].Rows = Rows;
            Layout[Level].SliceBytes = Pitch * Rows * Bytes;
        }
        Offset += (ULONGLONG)Pitch * Rows * Bytes * Slices;

        if (Level + 1UL < Desc->Levels && Desc->Width >> Level <= 1UL && Height == 1UL && Depth == 1UL)
            return FALSE;
        Height = Height > 1UL ? Height >> 1 : 1UL;
        Depth = Depth > 1UL ? Depth >> 1 : 1UL;
    }

    if (Offset > 0xFFFFFFFFUL)
        return FALSE;
    *Span = (ULONG)Offset;
    return TRUE;
}
