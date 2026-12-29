/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Draw cases and pixel checks of the private tessellation probe
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

#include "ps4_gfx7_tess_probe_shaders.h"

/* RGBA32F target. The columns and rows outside of the viewport stay guards. */
#define PS4_TESS_PROBE_WIDTH        60UL
#define PS4_TESS_PROBE_HEIGHT       75UL
#define PS4_TESS_PROBE_PITCH        64UL
#define PS4_TESS_PROBE_ROWS         80UL
#define PS4_TESS_PROBE_PITCH_BYTES  (PS4_TESS_PROBE_PITCH * 16UL)
#define PS4_TESS_PROBE_TARGET_BYTES (PS4_TESS_PROBE_PITCH_BYTES * PS4_TESS_PROBE_ROWS)
#define PS4_TESS_PROBE_GUARD        0xDEADBEEFUL
#define PS4_TESS_PROBE_CONTROL_WORD 0x80000000UL /* In front of the factors of each group. */

/* What the off-chip blocks hold before each case. Unlike the guard, so that a DS that reads
 * outside of the data of its patches does not look like an untouched pixel. */
#define PS4_TESS_PROBE_OFFCHIP_FILL 0x0FFC419EUL
#define PS4_TESS_PROBE_OFFCHIP_HEAD 8UL /* DWORDs per block that are logged and refilled. */

/* The DS of the register dump: ps4_gfx7_tess_dump_probe.s, assembled. It uses the layout
 * of the quad fill case and stores one record per patch in the last page of the ring. */
#define PS4_TESS_PROBE_DUMP_OFFSET (PS4_GFX7_TESS_OFFCHIP_BYTES - 4096UL)
#define PS4_TESS_PROBE_DUMP_RSRC1  0x032C00C2UL /* 12 VGPRs, 32 SGPRs, VGPR_COMP_CNT 3 */
#define PS4_TESS_PROBE_DUMP_RSRC2  0xA0UL

typedef struct _PS4_TESS_PROBE_DUMP
{
    ULONG S16, S17;             /* System SGPRs: the off-chip offset has to be in s17. */
    ULONG PatchInGroup, PrimitiveId; /* v2, v3 */
    ULONG PatchesPerGroup;      /* s10 */
    ULONG U, V;                 /* v0, v1 */
    ULONG One;                  /* 1.0f */
} PS4_TESS_PROBE_DUMP;

static const ULONG Ps4TessProbeDumpDsCode[] =
{
    0xbe980406UL, 0xbe9a0408UL, 0x34080685UL, 0x4a0808ffUL, 0x007ef000UL, 0x7e0a0210UL,
    0x7e0c0211UL, 0x7e0e0302UL, 0x7e100303UL, 0xe0785000UL, 0x80060504UL, 0xbf8c0000UL,
    0x7e0a020aUL, 0x7e0c0300UL, 0x7e0e0301UL, 0x7e1002f2UL, 0xe0785010UL, 0x80060504UL,
    0xbf8c0000UL, 0x7e0a0280UL, 0xf80008cfUL, 0x08050505UL, 0xf800020fUL, 0x05050505UL,
    0xbf810000UL,
};

/* The CPU model of test_tess_probe.hlsl. From simple to demanding, so that the first
 * failure names the feature. A diagnostic case does not decide the result. */
typedef struct _PS4_TESS_PROBE_CASE
{
    const CHAR *Name;
    UCHAR Pipeline;  /* Index into Ps4TessProbePipelines. */
    UCHAR Patches;
    UCHAR Columns, CellPixels; /* Patches per row and their pitch in pixels. */
    BOOLEAN CullBack, Diagnostic;
} PS4_TESS_PROBE_CASE;

static const PS4_TESS_PROBE_CASE Ps4TessProbeCases[] =
{
    {"quad fill",       PS4_TESS_PROBE_FILL,   40U, 10U, 6U,  FALSE, FALSE}, /* 3 thread groups. */
    {"quad points",     PS4_TESS_PROBE_QUAD,   20U, 4U,  15U, FALSE, FALSE}, /* Every factor differs. */
    {"tri points",      PS4_TESS_PROBE_TRI,    20U, 4U,  15U, FALSE, FALSE}, /* fractional_odd */
    {"isoline points",  PS4_TESS_PROBE_LINE,   20U, 4U,  15U, FALSE, FALSE}, /* fractional_even */
    {"3 to 12 points",  PS4_TESS_PROBE_SHARED, 40U, 7U,  8U,  FALSE, FALSE}, /* Barrier, primitive ID. */
    {"32 to 32 points", PS4_TESS_PROBE_WIDE,   4U,  3U,  16U, FALSE, FALSE}, /* 28 KB of LDS per group. */
    /* D3D11 draws a clockwise patch with back-face culling. Not proven for the CIK mapping. */
    {"winding",         PS4_TESS_PROBE_FILL,   40U, 10U, 6U,  TRUE,  TRUE},
};

static __inline ULONG
Ps4TessProbeFloatBits(ULONG Value)
{
    union { float Float; ULONG Bits; } Convert;
    Convert.Float = (float)Value;
    return Convert.Bits;
}

/* Tess factor of a patch, in the order of the factor ring. */
static __inline ULONG
Ps4TessProbeFactor(const PS4_TESS_PROBE_CASE *Case, ULONG Patch, ULONG Index)
{
    static const UCHAR Quad[4] = {2U, 3U, 4U, 6U};

    switch (Case->Pipeline)
    {
        case PS4_TESS_PROBE_FILL:
            return 3UL;
        case PS4_TESS_PROBE_QUAD:
            if (Index < 4UL)
                return Patch == 6UL && Index == 2UL ? 0UL : Quad[(Patch + Index) & 3UL];
            return Quad[(Index == 4UL ? Patch + (Patch >> 2) : (Patch >> 2) + 1UL) & 3UL];
        case PS4_TESS_PROBE_TRI:
            return Index < 3UL ? 1UL + 2UL * ((Patch + Index) % 3UL) : 3UL;
        case PS4_TESS_PROBE_LINE: /* Detail, density. */
            return Index == 0UL ? 2UL + 2UL * (Patch % 3UL) : 1UL + Patch % 4UL;
        case PS4_TESS_PROBE_SHARED:
            return 2UL;
        default:
            return 15UL;
    }
}

/* Pixel of the domain coordinate Step / Factor: 12 pixels, rounded. */
static __inline ULONG
Ps4TessProbeGrid(ULONG Step, ULONG Factor)
{
    return (24UL * Step + Factor) / (2UL * Factor);
}

/* TRUE when a domain point or triangle of the patch covers the pixel of its cell. */
static __inline BOOLEAN
Ps4TessProbeCovers(const PS4_TESS_PROBE_CASE *Case, ULONG Patch, ULONG X, ULONG Y)
{
    ULONG F[6] = {0}, i, j, Dwords = Ps4TessProbePipelines[Case->Pipeline].FactorDwords;

    for (i = 0UL; i < Dwords; ++i)
        F[i] = Ps4TessProbeFactor(Case, Patch, i);
    switch (Case->Pipeline)
    {
        case PS4_TESS_PROBE_FILL:
            return X < 4UL && Y < 4UL;
        case PS4_TESS_PROBE_SHARED:
            return X + Y + 1UL < 7UL;
        case PS4_TESS_PROBE_WIDE:
            return TRUE;
        case PS4_TESS_PROBE_QUAD:
            for (i = 0UL; i < 4UL; ++i)
                if (F[i] == 0UL)
                    return FALSE;
            for (i = 0UL; i <= F[0]; ++i)
                if (X == 0UL && Y == Ps4TessProbeGrid(i, F[0]))
                    return TRUE;
            for (i = 0UL; i <= F[1]; ++i)
                if (Y == 0UL && X == Ps4TessProbeGrid(i, F[1]))
                    return TRUE;
            for (i = 0UL; i <= F[2]; ++i)
                if (X == 12UL && Y == Ps4TessProbeGrid(i, F[2]))
                    return TRUE;
            for (i = 0UL; i <= F[3]; ++i)
                if (Y == 12UL && X == Ps4TessProbeGrid(i, F[3]))
                    return TRUE;
            for (i = 1UL; i < F[4]; ++i)
                for (j = 1UL; j < F[5]; ++j)
                    if (X == Ps4TessProbeGrid(i, F[4]) && Y == Ps4TessProbeGrid(j, F[5]))
                        return TRUE;
            return FALSE;
        case PS4_TESS_PROBE_TRI: /* X is U, Y is V; W is 0 on the diagonal. */
            for (i = 0UL; i <= F[0]; ++i)
                if (X == 0UL && Y == Ps4TessProbeGrid(i, F[0]))
                    return TRUE;
            for (i = 0UL; i <= F[1]; ++i)
                if (Y == 0UL && X == Ps4TessProbeGrid(i, F[1]))
                    return TRUE;
            for (i = 0UL; i <= F[2]; ++i)
                if (X == Ps4TessProbeGrid(i, F[2]) && Y == Ps4TessProbeGrid(F[2] - i, F[2]))
                    return TRUE;
            /* An inside factor of 3 is one triangle with the corners (2/9, 2/9, 5/9). */
            return (X == Ps4TessProbeGrid(2UL, 9UL) && (Y == X || Y == Ps4TessProbeGrid(5UL, 9UL))) ||
                   (X == Ps4TessProbeGrid(5UL, 9UL) && Y == Ps4TessProbeGrid(2UL, 9UL));
        default: /* Isolines: detail segments along U, one line at each V = i / density. */
            for (i = 0UL; i < F[1]; ++i)
                for (j = 0UL; j <= F[0]; ++j)
                    if (X == Ps4TessProbeGrid(j, F[0]) && Y == Ps4TessProbeGrid(i, F[1]))
                        return TRUE;
            return FALSE;
    }
}

/* Vertex n of probe_vs has (n, 3n + 1, 5n + 2, 7n + 3). */
static __inline ULONG
Ps4TessProbeColor(const PS4_TESS_PROBE_CASE *Case, ULONG Patch, ULONG X, ULONG Y, ULONG Channel)
{
    const ULONG First = Patch * Ps4TessProbePipelines[Case->Pipeline].InputPoints;
    const ULONG Last = First + Ps4TessProbePipelines[Case->Pipeline].InputPoints - 1UL;

    if (Case->Pipeline == PS4_TESS_PROBE_WIDE)
    {
        /* Register r of output point c of a patch is (32 * vertex + r) + c. */
        const ULONG Index = Patch * 256UL + Y * 16UL + X, Point = 31UL - Patch;

        if (Channel == 0UL)
            return (First + Index % 32UL) * 32UL + Index / 32UL % 28UL + Index % 32UL;
        return Channel == 1UL ? (First + Point) * 32UL + Patch * 9UL + Point : Channel == 2UL ? Patch : 1UL;
    }
    if (Case->Pipeline == PS4_TESS_PROBE_SHARED)
        /* The sum of the first component over the 12 output points. */
        return Channel < 2UL ? Patch : Channel == 2UL ? 12UL * First + 78UL : 7UL * Last + 3UL + 11UL;
    switch (Channel)
    {
        case 0UL: return Patch;
        case 1UL: return 3UL * (Case->Pipeline == PS4_TESS_PROBE_LINE ? First : First + 1UL) + 1UL;
        case 2UL: return 5UL * Last + 2UL;
        default:  return 7UL * Last + 3UL + Patch;
    }
}

/* Patch whose cell has the pixel, or MAXULONG. */
static __inline ULONG
Ps4TessProbePatch(const PS4_TESS_PROBE_CASE *Case, ULONG X, ULONG Y)
{
    const ULONG Column = X / Case->CellPixels, Patch = Y / Case->CellPixels * Case->Columns + Column;

    return X < PS4_TESS_PROBE_WIDTH && Y < PS4_TESS_PROBE_HEIGHT && Column < Case->Columns &&
           Patch < Case->Patches ? Patch : MAXULONG;
}

/* The four DWORDs of a pixel. */
static __inline VOID
Ps4TessProbeExpected(const PS4_TESS_PROBE_CASE *Case, ULONG X, ULONG Y, PULONG Pixel)
{
    const ULONG Patch = Ps4TessProbePatch(Case, X, Y);
    const ULONG LocalX = X % Case->CellPixels, LocalY = Y % Case->CellPixels;
    const BOOLEAN Covered = Patch != MAXULONG && Ps4TessProbeCovers(Case, Patch, LocalX, LocalY);
    ULONG i;

    for (i = 0UL; i < 4UL; ++i)
        Pixel[i] = Covered ? Ps4TessProbeFloatBits(Ps4TessProbeColor(Case, Patch, LocalX, LocalY, i)) :
                             PS4_TESS_PROBE_GUARD;
}

/* Returns the number of wrong DWORDs, the DWORD index of the first one and its expected
 * value, and the number of pixels that the draw changed. */
static __inline ULONG
Ps4TessProbeCheckTarget(const PS4_TESS_PROBE_CASE *Case, const volatile ULONG *Target,
                        PULONG FirstBad, PULONG FirstExpected, PULONG Written)
{
    ULONG X, Y, i, Pixel[4], Errors = 0UL;

    *FirstBad = *FirstExpected = *Written = 0UL;
    for (Y = 0UL; Y < PS4_TESS_PROBE_ROWS; ++Y)
        for (X = 0UL; X < PS4_TESS_PROBE_PITCH; ++X)
        {
            const ULONG Index = (Y * PS4_TESS_PROBE_PITCH + X) * 4UL;

            Ps4TessProbeExpected(Case, X, Y, Pixel);
            for (i = 0UL; i < 4UL; ++i)
            {
                const ULONG Actual = Target[Index + i];

                if (i == 0UL && Actual != PS4_TESS_PROBE_GUARD)
                    ++*Written;
                if (Actual != Pixel[i] && Errors++ == 0UL)
                {
                    *FirstBad = Index + i;
                    *FirstExpected = Pixel[i];
                }
            }
        }
    return Errors;
}
