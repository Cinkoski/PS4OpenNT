/*
 * PROJECT:     LiberNT PlayStation 4 GPU
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     CPU population of array-native Liverpool MSAA probe planes
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

#include <ps4/ps4gfx7_msaa.h>

typedef struct _PS4_GFX7_MSAA_PROBE_VIEW
{
    ULONG Width, Height, Samples, Layers, First, Count;
    BOOLEAN HasFmask;
} PS4_GFX7_MSAA_PROBE_VIEW;

typedef struct _PS4_GFX7_MSAA_PROBE_LAYOUT
{
    PS4_GFX7_MSAA_PLANE Color, Fmask;
    ULONG FmaskOffset, Bytes;
} PS4_GFX7_MSAA_PROBE_LAYOUT;

static __inline BOOLEAN
Ps4Gfx7ProbeMsaaAbsoluteLayer(ULONG Layers, ULONG First, ULONG Count, ULONG Relative, ULONG *Absolute)
{
    if (Layers > 2048U || First >= Layers || !Count || Count > Layers - First || Relative >= Count)
        return FALSE;
    *Absolute = First + Relative;
    return TRUE;
}

/* Load coordinates are unsigned comparisons so negative shader operands also miss. */
static __inline BOOLEAN
Ps4Gfx7ProbeMsaaLoadInBounds(const PS4_GFX7_MSAA_PROBE_VIEW *View, ULONG X, ULONG Y, ULONG Relative,
                            ULONG Sample, ULONG *Absolute)
{
    return X < View->Width && Y < View->Height && Sample < View->Samples &&
           Ps4Gfx7ProbeMsaaAbsoluteLayer(View->Layers, View->First, View->Count, Relative, Absolute);
}

static __inline BOOLEAN
Ps4Gfx7ProbeMsaaLayout(const PS4_GFX7_MSAA_PROBE_VIEW *View, PS4_GFX7_MSAA_PROBE_LAYOUT *Layout)
{
    const ULONGLONG MetaMask = PS4_GFX7_MSAA_META_ALIGN - 1ULL;
    PS4_GFX7_MSAA_COLOR_LAYOUT Slice;
    PS4_GFX7_MSAA_PROBE_LAYOUT Out = {0};
    ULONGLONG Bytes, FmaskOffset = 0;
    ULONG Absolute;

    if (!Ps4Gfx7ProbeMsaaAbsoluteLayer(View->Layers, View->First, View->Count, 0, &Absolute) ||
        !Ps4Gfx7LiverpoolRgba8MsaaLayout(View->Width, View->Height, View->Samples, &Slice))
        return FALSE;

    Bytes = (ULONGLONG)Slice.Color.Bytes * View->Layers;
    Out.Color = Slice.Color;
    if (View->HasFmask)
    {
        FmaskOffset = (Bytes + MetaMask) & ~MetaMask;
        Bytes = FmaskOffset + (ULONGLONG)Slice.Fmask.Bytes * View->Layers;
        Out.Fmask = Slice.Fmask;
    }
    if (Bytes > 0xFFFFFFFFULL)
        return FALSE;
    Out.FmaskOffset = (ULONG)FmaskOffset;
    Out.Bytes = (ULONG)Bytes;
    *Layout = Out;
    return TRUE;
}

static __inline ULONG
Ps4Gfx7ProbeMsaaBankRotation(ULONG Layer)
{
    return (7U * Layer) & 15U;
}

/* A raw copy between slices must preserve pipe/byte bits and permute the bank bits. */
static __inline BOOLEAN
Ps4Gfx7ProbeMsaaCopyRun(ULONG SliceBytes, ULONG SrcLayer, ULONG DstLayer, ULONG Cursor,
                       ULONG *DstOffset, ULONG *Bytes)
{
    const ULONG BankBlock = 1U << 11;
    ULONG Rotate;
    if (!SliceBytes || (SliceBytes % (16U * BankBlock)) || Cursor >= SliceBytes ||
        (Cursor % BankBlock) || SrcLayer >= 2048U || DstLayer >= 2048U)
        return FALSE;
    Rotate = Ps4Gfx7ProbeMsaaBankRotation(SrcLayer) ^ Ps4Gfx7ProbeMsaaBankRotation(DstLayer);
    *DstOffset = Cursor ^ (Rotate * BankBlock);
    *Bytes = Rotate ? BankBlock : SliceBytes - Cursor;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7ProbeMsaaArrayOffset(const PS4_GFX7_MSAA_PLANE *Plane, ULONG Samples, BOOLEAN Fmask,
                           ULONG Layers, ULONG AbsoluteLayer, ULONG X, ULONG Y, ULONG Sample,
                           ULONGLONG *Offset)
{
    const ULONG Bpp = Fmask && Samples == 4U ? 1U : 4U;
    const ULONG Fragments = Fmask ? 1U : Samples;
    const ULONG MacroWidth = Bpp == 1U ? 256U : 128U;
    const ULONG MacroHeight = Bpp == 1U ? 128U : 64U;
    const ULONG BankHeight = Bpp == 1U ? 4U : 1U;
    const ULONG TileBytes = 64U * Bpp * Fragments;
    const ULONG SplitBytes = Fmask ? TileBytes : 512U;
    ULONG Pixel = 0, Bit, Tx, Ty, Pipe, Bx, By, Bank, Element, Split, MacroBytes;
    ULONG StrippedLayerBytes, StrippedSplitBytes;
    ULONGLONG Core;

    if ((Samples != 4U && Samples != 8U) || !Layers || Layers > 2048U || AbsoluteLayer >= Layers ||
        X >= Plane->Pitch || Y >= Plane->Rows || Sample >= Fragments ||
        Plane->Pitch > 16384U || Plane->Rows > 16384U ||
        Plane->Pitch % MacroWidth || Plane->Rows % MacroHeight ||
        Plane->Bytes != (ULONGLONG)Plane->Pitch * Plane->Rows * Bpp * Fragments)
        return FALSE;

    for (Bit = 0; Bit < 3; ++Bit)
    {
        Pixel |= ((X >> Bit) & 1U) << (2U * Bit);
        Pixel |= ((Y >> Bit) & 1U) << (2U * Bit + 1U);
    }
    Element = Bpp * (Sample * 64U + Pixel);
    Split = Element / SplitBytes;

    Tx = X / 8U;
    Ty = Y / 8U;
    Pipe = ((Tx ^ (Tx >> 1) ^ Ty) & 1U) | ((Tx ^ Ty) & 6U);
    Bx = Tx / 8U;
    By = Ty / BankHeight;
    Bank = (Bx & 1U) | (Bx & 2U) | ((Bx & 4U) ^ ((By & 2U) << 1)) |
           ((Bx & 8U) ^ ((By & 1U) << 3));
    Bank ^= ((By >> 3) & 1U) | (((By >> 1) ^ (By >> 2)) & 2U);
    Bank = (Bank ^ Ps4Gfx7ProbeMsaaBankRotation(AbsoluteLayer) ^ (9U * Split)) & 15U;

    MacroBytes = SplitBytes * (MacroWidth / 8U) * (MacroHeight / 8U) / 128U;
    /* Remove 8 pipe and 16 bank lanes before computing the interleaved offset. */
    StrippedLayerBytes = Plane->Bytes / 128U;
    StrippedSplitBytes = StrippedLayerBytes / (TileBytes / SplitBytes);
    Core = (ULONGLONG)AbsoluteLayer * StrippedLayerBytes + Split * StrippedSplitBytes +
           ((ULONGLONG)(Y / MacroHeight) * (Plane->Pitch / MacroWidth) + X / MacroWidth) * MacroBytes +
           (Ty % BankHeight) * SplitBytes + Element % SplitBytes;
    *Offset = ((Core & ~255ULL) * 128U) | (Bank << 11) | (Pipe << 8) | (Core & 255U);
    return TRUE;
}
