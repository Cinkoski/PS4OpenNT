/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     GFX7 single-sampled 8x8 microtiles in BC block units
 */

#pragma once

static __inline ULONG
Ps4Gfx7BcBlockCount(ULONG Texels)
{
    return (Texels + 3UL) / 4UL;
}

static __inline ULONG
Ps4Gfx7BcTileAlign(ULONG Blocks)
{
    return (Blocks + 7UL) & ~7UL;
}

static __inline int
Ps4Gfx7BcLayout(ULONG Width, ULONG Height, ULONG BlockBytes, ULONG *Pitch, ULONG *Span)
{
    if (Width == 0 || Height == 0 || Width > 16384UL || Height > 16384UL ||
        (BlockBytes != 8UL && BlockBytes != 16UL))
        return 0;
    *Pitch = Ps4Gfx7BcTileAlign(Ps4Gfx7BcBlockCount(Width)) * BlockBytes;
    *Span = *Pitch * Ps4Gfx7BcTileAlign(Ps4Gfx7BcBlockCount(Height));
    return 1;
}

static __inline int
Ps4Gfx7BcArrayLayout(ULONG Width, ULONG Height, ULONG BlockBytes, ULONG Layers,
                     ULONG *Pitch, ULONG *SliceSpan, ULONGLONG *TotalSpan)
{
    if (Layers == 0 || Layers > 2048UL ||
        !Ps4Gfx7BcLayout(Width, Height, BlockBytes, Pitch, SliceSpan))
        return 0;
    *TotalSpan = (ULONGLONG)*SliceSpan * Layers;
    return 1;
}

static __inline int
Ps4Gfx7ArraySpan(ULONG Offset, ULONG SlicePitch, ULONG ArraySize, ULONG Depth,
                 ULONGLONG *End)
{
    ULONGLONG Slices = (ULONGLONG)ArraySize * Depth;
    ULONGLONG Span;
    if (SlicePitch == 0 || Slices == 0 || Slices > (~0ULL - Offset) / SlicePitch)
        return 0;
    Span = Slices * SlicePitch;
    *End = Offset + Span;
    return 1;
}

static __inline ULONG
Ps4Gfx7BcBlockOffset(ULONG X, ULONG Y, ULONG Pitch, ULONG BlockBytes)
{
    ULONG Morton = (X & 1UL) | ((Y & 1UL) << 1) |
                   ((X & 2UL) << 1) | ((Y & 2UL) << 2) |
                   ((X & 4UL) << 2) | ((Y & 4UL) << 3);
    ULONG Tile = (Y / 8UL) * (Pitch / (8UL * BlockBytes)) + (X / 8UL);
    return (Tile * 64UL + Morton) * BlockBytes;
}

/* Address a fixed block position across consecutive tile columns with linear SDMA. */
static __inline ULONG
Ps4Gfx7BcColumnBase(ULONG X, ULONG Y, ULONG Pitch, ULONG BlockBytes,
                   int Tiled, ULONG *Column, ULONG *Stride)
{
    ULONG Base = (X & ~7UL) * BlockBytes;
    *Stride = (Tiled ? 64UL : 8UL) * BlockBytes;
    if (Tiled)
    {
        *Column = Ps4Gfx7BcBlockOffset(X & 7UL, Y & 7UL, *Stride, BlockBytes) / BlockBytes;
        return (Y & ~7UL) * Pitch + Base * 8UL;
    }
    *Column = X & 7UL;
    return Y * Pitch + Base;
}
