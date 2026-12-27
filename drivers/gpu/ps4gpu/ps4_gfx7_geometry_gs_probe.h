/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Draw cases and pixel checks of the private geometry shader probe
 */

#pragma once

#include "ps4_gfx7_geometry_gs_probe_shaders.h"

/* RGBA32F targets. The rows below the target stay guards. */
#define PS4_GS_PROBE_WIDTH        64UL
#define PS4_GS_PROBE_HEIGHT       8UL
#define PS4_GS_PROBE_ROWS         16UL
#define PS4_GS_PROBE_PITCH_BYTES  (PS4_GS_PROBE_WIDTH * 16UL)
#define PS4_GS_PROBE_TARGET_BYTES (PS4_GS_PROBE_PITCH_BYTES * PS4_GS_PROBE_ROWS)
#define PS4_GS_PROBE_GUARD        0xDEADBEEFUL

/* Shader resources, at byte offsets of one 4 KiB block. The constant buffers
 * come from the VS and the PS slots so that the map covers both sources. */
#define PS4_GS_PROBE_CB0_OFFSET     0x000UL
#define PS4_GS_PROBE_CB13_OFFSET    0x100UL
#define PS4_GS_PROBE_TEXTURE_OFFSET 0x200UL
#define PS4_GS_PROBE_RAW_OFFSET     0x300UL
#define PS4_GS_PROBE_DATA_BYTES     0x340UL
#define PS4_GS_PROBE_VS_CB_SLOT     5UL
#define PS4_GS_PROBE_PS_CB_SLOT     2UL
#define PS4_GS_PROBE_TEXTURE_SLOT   3UL
#define PS4_GS_PROBE_RAW_SLOT       9UL
#define PS4_GS_PROBE_PS_SAMPLER     6UL

typedef struct _PS4_GS_PROBE_CASE
{
    UCHAR Topology;
    UCHAR Shader;      /* Index into Ps4GsProbeShaders. */
    UCHAR VertexCount; /* Always two input primitives. */
    UCHAR Mrt;         /* Two targets with record v17, else one with v14. */
    UCHAR Vertices[PS4_GS_PROBE_PRIMITIVES][6]; /* D3D11 order of the GS inputs. */
} PS4_GS_PROBE_CASE;

static const PS4_GS_PROBE_CASE Ps4GsProbeCases[] =
{
    {PS4_3D_TOPO_LINELIST,      0U,  4U, 1U, {{0, 1}, {2, 3}}},
    {PS4_3D_TOPO_LINESTRIP,     0U,  3U, 0U, {{0, 1}, {1, 2}}},
    {PS4_3D_TOPO_TRILIST,       1U,  6U, 1U, {{0, 1, 2}, {3, 4, 5}}},
    {PS4_3D_TOPO_TRISTRIP,      1U,  4U, 0U, {{0, 1, 2}, {1, 3, 2}}},
    {PS4_3D_TOPO_LINELIST_ADJ,  2U,  8U, 1U, {{0, 1, 2, 3}, {4, 5, 6, 7}}},
    {PS4_3D_TOPO_LINESTRIP_ADJ, 2U,  5U, 0U, {{0, 1, 2, 3}, {1, 2, 3, 4}}},
    {PS4_3D_TOPO_TRILIST_ADJ,   3U, 12U, 1U, {{0, 1, 2, 3, 4, 5}, {6, 7, 8, 9, 10, 11}}},
    {PS4_3D_TOPO_TRISTRIP_ADJ,  3U,  8U, 0U, {{0, 1, 2, 6, 4, 3}, {2, 5, 6, 7, 4, 0}}},
    /* 32 instances, two cut line strips each. */
    {PS4_3D_TOPO_TRILIST,       4U,  6U, 1U, {{0, 1, 2}, {3, 4, 5}}},
};

static __inline ULONG
Ps4GsProbeFloatBits(ULONG Value)
{
    union { float Float; ULONG Bits; } Convert;
    Convert.Float = (float)Value;
    return Convert.Bits;
}

/* Contents of the resource block: cb0[0].x, cb13[1].y, a 2x1 RGBA32F texture
 * and one raw vector per primitive. */
static __inline ULONG
Ps4GsProbeData(ULONG Offset)
{
    if (Offset == PS4_GS_PROBE_CB0_OFFSET)
        return Ps4GsProbeFloatBits(1000UL);
    if (Offset == PS4_GS_PROBE_CB13_OFFSET + 5UL * sizeof(ULONG))
        return Ps4GsProbeFloatBits(234UL);
    if (Offset >= PS4_GS_PROBE_TEXTURE_OFFSET && Offset < PS4_GS_PROBE_TEXTURE_OFFSET + 32UL)
        return Ps4GsProbeFloatBits(100UL + (Offset - PS4_GS_PROBE_TEXTURE_OFFSET) / sizeof(ULONG));
    if (Offset >= PS4_GS_PROBE_RAW_OFFSET && Offset < PS4_GS_PROBE_RAW_OFFSET + 32UL)
        return Ps4GsProbeFloatBits(200UL + (Offset - PS4_GS_PROBE_RAW_OFFSET) / sizeof(ULONG));
    return Ps4GsProbeFloatBits(9999UL);
}

/* Color of one GS invocation. Target 0 holds the vertex IDs, first vertex in the
 * low nibble, primitive * 64 + instance, the inverted vertex IDs and a constant. */
static __inline ULONG
Ps4GsProbeColor(const PS4_GS_PROBE_CASE *Case, ULONG Primitive, ULONG Instance,
                ULONG Target, ULONG Channel)
{
    const PS4_GS_PROBE_SHADER *Shader = &Ps4GsProbeShaders[Case->Shader];
    ULONG i, Ids = 0UL, Inverted = 0UL;

    if (Target != 0UL && Shader->UsesTable)
        return Ps4GsProbeData((Channel < 2UL ? PS4_GS_PROBE_TEXTURE_OFFSET : PS4_GS_PROBE_RAW_OFFSET) +
                              Primitive * 16UL + Channel * sizeof(ULONG));
    if (Target != 0UL)
        Channel = 3UL - Channel;
    for (i = Shader->InputVertices; i-- != 0UL;)
    {
        Ids = (Ids << 4) | Case->Vertices[Primitive][i];
        Inverted = (Inverted << 4) | (Case->Vertices[Primitive][i] ^ 15UL);
    }
    return Ps4GsProbeFloatBits(Channel == 0UL ? Ids :
                               Channel == 1UL ? Primitive * 64UL + Instance :
                               Channel == 2UL ? Inverted : Shader->UsesTable ? 1234UL : 1UL);
}

/* An invocation with triangle output fills its own 4x4 rectangle. With line
 * output it fills two vertical two-pixel lines side by side: the D3D11 diamond
 * rule drops the last pixel, and a missing cut would connect the strips. Every
 * other pixel is a guard. */
static __inline ULONG
Ps4GsProbeExpected(const PS4_GS_PROBE_CASE *Case, ULONG Target, ULONG X, ULONG Y, ULONG Channel)
{
    const ULONG Instances = Ps4GsProbeShaders[Case->Shader].Instances;
    ULONG Column = X / 8UL;

    if (Ps4GsProbeShaders[Case->Shader].OutputPrimitive == 1UL)
    {
        if ((Target != 0UL && !Case->Mrt) || X / 2UL >= Instances ||
            Y / 4UL >= PS4_GS_PROBE_PRIMITIVES || (Y & 3UL) == 0UL || (Y & 3UL) == 3UL)
            return PS4_GS_PROBE_GUARD;
        return Ps4GsProbeColor(Case, Y / 4UL, X / 2UL, Target, Channel);
    }
    if ((Target != 0UL && !Case->Mrt) || Y < 2UL || Y >= 6UL || (X & 7UL) < 2UL || (X & 7UL) >= 6UL ||
        Column >= PS4_GS_PROBE_PRIMITIVES * Instances)
        return PS4_GS_PROBE_GUARD;
    return Ps4GsProbeColor(Case, Column / Instances, Column % Instances,
                           Target, Channel);
}

/* Returns the number of wrong DWORDs and the DWORD index of the first one. */
static __inline ULONG
Ps4GsProbeCheckTarget(const PS4_GS_PROBE_CASE *Case, ULONG Target,
                      const volatile ULONG *Pixels, PULONG FirstBad)
{
    ULONG i, Errors = 0UL;

    *FirstBad = 0UL;
    for (i = 0UL; i < PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG); ++i)
    {
        ULONG Pixel = i / 4UL;
        if (Pixels[i] != Ps4GsProbeExpected(Case, Target, Pixel % PS4_GS_PROBE_WIDTH,
                                            Pixel / PS4_GS_PROBE_WIDTH, i % 4UL) &&
            Errors++ == 0UL)
            *FirstBad = i;
    }
    return Errors;
}
