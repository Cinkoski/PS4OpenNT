/*
 * PROJECT:     LiberNT PS4 graphics
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Liverpool RGBA8 MSAA storage without color compression
 */

#pragma once

#include <ps4/ps4gfx7_msaa_slices.h>
#define PS4_GFX7_MSAA_META_ALIGN (512UL * 1024UL)
#define PS4_GFX7_MSAA_COLOR_MACRO 0xD0UL
#define PS4_GFX7_MSAA_COLOR_NARROW_MACRO 0xD0UL
#define PS4_GFX7_MSAA_COLOR64_MACRO 0x80UL
#define PS4_GFX7_MSAA_COLOR128_MACRO 0x40UL
#define PS4_GFX7_MSAA_FMASK4_MACRO 0xE8UL
#define PS4_GFX7_MSAA_FMASK8_MACRO 0xD0UL

typedef struct _PS4_GFX7_MSAA_PLANE
{
    ULONG Pitch, Rows, Bytes;
} PS4_GFX7_MSAA_PLANE;

typedef struct _PS4_GFX7_MSAA_COLOR_LAYOUT
{
    PS4_GFX7_MSAA_PLANE Color, Fmask;
    ULONG FmaskOffset, CmaskOffset, Bytes, AllocationBytes;
} PS4_GFX7_MSAA_COLOR_LAYOUT;

typedef struct _PS4_GFX7_MSAA_DEPTH_LAYOUT
{
    PS4_GFX7_MSAA_PLANE Z, Stencil;
    ULONG StencilOffset, Bytes, AllocationBytes;
} PS4_GFX7_MSAA_DEPTH_LAYOUT;

static __inline BOOLEAN
Ps4Gfx7LiverpoolMacroPlane(ULONG Width, ULONG Height, ULONG ElementBytes, ULONG Mode, PS4_GFX7_MSAA_PLANE *Plane)
{
    ULONG PitchAlign, RowAlign, Pitch, Rows, Aspect;
    if (!Width || !Height || !ElementBytes || Width > 16384UL || Height > 16384UL || (Mode & ~255UL))
        return FALSE;
    Aspect = 1UL << ((Mode >> 4) & 3UL);
    PitchAlign = (8UL * 8UL * Aspect) << (Mode & 3UL);
    RowAlign = (8UL * (2UL << (Mode >> 6)) << ((Mode >> 2) & 3UL)) / Aspect;
    if (RowAlign < 8UL)
        return FALSE;
    Pitch = (Width + PitchAlign - 1UL) & ~(PitchAlign - 1UL);
    Rows = (Height + RowAlign - 1UL) & ~(RowAlign - 1UL);
    if (Pitch > 16384UL || Rows > 16384UL ||
        (ULONGLONG)Pitch * Rows * ElementBytes > 0xFFFFFFFFULL)
        return FALSE;
    Plane->Pitch = Pitch;
    Plane->Rows = Rows;
    Plane->Bytes = Pitch * Rows * ElementBytes;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7LiverpoolColorMsaaLayout(ULONG Width, ULONG Height, ULONG Samples, ULONG Bpp,
                               PS4_GFX7_MSAA_COLOR_LAYOUT *Layout)
{
    PS4_GFX7_MSAA_COLOR_LAYOUT Out;
    ULONGLONG FmaskOffset, CmaskOffset, Bytes, AllocationBytes;
    const ULONGLONG Align = PS4_GFX7_MSAA_META_ALIGN;

    /* Tile 14 uses a 2x sample split with a 256 B minimum. */
    if ((Samples != 4UL && Samples != 8UL) ||
        (Bpp != 1UL && Bpp != 2UL && Bpp != 4UL && Bpp != 8UL && (Bpp != 16UL || Samples != 4UL)) ||
        !Ps4Gfx7LiverpoolMacroPlane(Width, Height, Bpp * Samples,
                                     Bpp < 4UL ? PS4_GFX7_MSAA_COLOR_NARROW_MACRO :
                                     Bpp == 4UL ? PS4_GFX7_MSAA_COLOR_MACRO :
                                     Bpp == 8UL ? PS4_GFX7_MSAA_COLOR64_MACRO : PS4_GFX7_MSAA_COLOR128_MACRO,
                                     &Out.Color) ||
        !Ps4Gfx7LiverpoolMacroPlane(Width, Height, Samples == 4UL ? 1UL : 4UL,
                                    Samples == 4UL ? PS4_GFX7_MSAA_FMASK4_MACRO : PS4_GFX7_MSAA_FMASK8_MACRO,
                                    &Out.Fmask))
        return FALSE;

    /* Leave padding after both planes. CMASK is not accessed without fast clear. */
    FmaskOffset = ((ULONGLONG)Out.Color.Bytes + Align) & ~(Align - 1ULL);
    CmaskOffset = (FmaskOffset + Out.Fmask.Bytes + Align) & ~(Align - 1ULL);
    Bytes = CmaskOffset + Align;
    AllocationBytes = Bytes + PS4_GFX7_MSAA_BASE_ALIGN - 1UL;
    if (AllocationBytes > 0xFFFFFFFFULL)
        return FALSE;

    Out.FmaskOffset = (ULONG)FmaskOffset;
    Out.CmaskOffset = (ULONG)CmaskOffset;
    Out.Bytes = (ULONG)Bytes;
    Out.AllocationBytes = (ULONG)AllocationBytes;
    *Layout = Out;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7LiverpoolRgba8MsaaLayout(ULONG Width, ULONG Height, ULONG Samples, PS4_GFX7_MSAA_COLOR_LAYOUT *Layout)
{
    return Ps4Gfx7LiverpoolColorMsaaLayout(Width, Height, Samples, 4UL, Layout);
}

static __inline BOOLEAN
Ps4Gfx7LiverpoolDsvMsaaLayout(ULONG Width, ULONG Height, ULONG Samples, ULONG ZBytes, BOOLEAN HasStencil,
                             PS4_GFX7_MSAA_DEPTH_LAYOUT *Layout)
{
    PS4_GFX7_MSAA_DEPTH_LAYOUT Out = {{0, 0, 0}, {0, 0, 0}, 0, 0, 0};
    ULONGLONG StencilOffset = 0ULL, Bytes, AllocationBytes;
    ULONG Mode = Samples == 4UL ? 0xD4UL : 0xD0UL;
    const ULONGLONG Align = PS4_GFX7_MSAA_BASE_ALIGN;

    /* Liverpool depth tiles 1/2 share the macro geometry of both planes. */
    if ((Samples != 4UL && Samples != 8UL) || (ZBytes != 2UL && ZBytes != 4UL) ||
        (HasStencil && ZBytes != 4UL) ||
        !Ps4Gfx7LiverpoolMacroPlane(Width, Height, ZBytes * Samples, Mode, &Out.Z) ||
        (HasStencil && !Ps4Gfx7LiverpoolMacroPlane(Width, Height, Samples, Mode, &Out.Stencil)))
        return FALSE;
    if (HasStencil)
        StencilOffset = ((ULONGLONG)Out.Z.Bytes + Align - 1ULL) & ~(Align - 1ULL);
    Bytes = HasStencil ? StencilOffset + Out.Stencil.Bytes : Out.Z.Bytes;
    AllocationBytes = Bytes + Align - 1ULL;
    if (AllocationBytes > 0xFFFFFFFFULL)
        return FALSE;
    Out.StencilOffset = (ULONG)StencilOffset;
    Out.Bytes = (ULONG)Bytes;
    Out.AllocationBytes = (ULONG)AllocationBytes;
    *Layout = Out;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7PlaceMsaa(ULONGLONG Address, ULONGLONG Size, ULONG SurfaceBytes, ULONGLONG *Base)
{
    const ULONGLONG Limit = 1ULL << 40;
    ULONGLONG Aligned, Bias;
    if (!Address || Address >= Limit || Size > Limit - Address || !SurfaceBytes)
        return FALSE;
    Aligned = (Address + PS4_GFX7_MSAA_BASE_ALIGN - 1ULL) & ~(PS4_GFX7_MSAA_BASE_ALIGN - 1ULL);
    Bias = Aligned - Address;
    if (Bias > Size || SurfaceBytes > Size - Bias)
        return FALSE;
    *Base = Aligned;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7PlaceRgba8Msaa(ULONGLONG Address, ULONGLONG Size, const PS4_GFX7_MSAA_COLOR_LAYOUT *Layout,
                     ULONGLONG *ColorBase)
{
    return Ps4Gfx7PlaceMsaa(Address, Size, Layout->Bytes, ColorBase);
}
