/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Cases and expected data of the private geometry stream-output probe
 */

#pragma once

#include "ps4_gfx7_geometry_gs_probe.h"
#include "ps4_gfx7_gs_so_probe_shaders.h"

#define PS4_GS_SO_PROBE_REGION_DWORDS 128UL /* One guarded region per buffer. */
#define PS4_GS_SO_PROBE_CURSORS       (4UL * PS4_GS_SO_PROBE_REGION_DWORDS)
#define PS4_GS_SO_PROBE_DWORDS        (PS4_GS_SO_PROBE_CURSORS + 4UL)
#define PS4_GS_SO_PROBE_ARGS          PS4_GS_SO_PROBE_DWORDS /* Indirect draw arguments. */
#define PS4_GS_SO_PROBE_STATS         (PS4_GS_SO_PROBE_ARGS + 4UL) /* PS4_3D_SO_STATS_RESULT. */
#define PS4_GS_SO_PROBE_GUARD         0xA5A5A5A5UL
#define PS4_GS_SO_PROBE_POINTS        6UL
#define PS4_GS_SO_PROBE_NO_RASTER     0xFFFFFFFFUL

/*
 * Every input point V emits one vertex to streams 0, 1 and 3; odd points emit
 * a second one to stream 1. Buffers 0 and 1 take stream 0, buffer 2 stream 1
 * and buffer 3 stream 3. A vertex shader case has only stream 0.
 */
typedef struct _PS4_GS_SO_PROBE_CASE
{
    ULONG RasterizedStream;
    BOOLEAN Append;     /* Continues the previous case. */
    BOOLEAN Vertex;     /* Streams and rasterizes a vertex shader instead. */
    BOOLEAN Indirect;   /* Reads the counts from PS4_GS_SO_PROBE_ARGS. */
    UCHAR Buffers;      /* Bound buffers; none makes a plain geometry draw. */
    UCHAR Written[4];   /* Vertices in each buffer after the draw. */
    ULONG SizeDwords[4], StartDwords[4];
} PS4_GS_SO_PROBE_CASE;

/* The appended draw fills buffers 1 and 2: buffer 0 must stop with buffer 1, and
 * stream 3 must not stop. The third case rasterizes a stream without buffers. */
static const PS4_GS_SO_PROBE_CASE Ps4GsSoProbeCases[] =
{
    {1UL, FALSE, FALSE, FALSE, 0xFU, {6, 6, 9, 6}, {100UL, 23UL, 44UL, 100UL}, {2UL, 4UL, 3UL, 5UL}},
    {PS4_GS_SO_PROBE_NO_RASTER, TRUE, FALSE, FALSE, 0xFU, {9, 9, 13, 12},
     {100UL, 23UL, 44UL, 100UL}, {2UL, 4UL, 3UL, 5UL}},
    {0UL, FALSE, FALSE, FALSE, 0xCU, {0, 0, 9, 6}, {0UL, 0UL, 27UL, 12UL}, {0UL, 0UL, 0UL, 0UL}},
    {0UL, FALSE, FALSE, FALSE, 0x0U, {0, 0, 0, 0}, {0UL, 0UL, 0UL, 0UL}, {0UL, 0UL, 0UL, 0UL}},
    {0UL, FALSE, TRUE, FALSE, 0x3U, {6, 6, 0, 0}, {100UL, 13UL, 0UL, 0UL}, {2UL, 1UL, 0UL, 0UL}},
    {PS4_GS_SO_PROBE_NO_RASTER, FALSE, FALSE, TRUE, 0xFU, {6, 6, 9, 6},
     {100UL, 23UL, 44UL, 100UL}, {2UL, 4UL, 3UL, 5UL}},
};
static const UCHAR Ps4GsSoProbeStride[4] = {5, 2, 3, 2};
static const UCHAR Ps4GsSoProbeStream[4] = {0, 0, 1, 3};

/* Color of vertex Emit that point Point emits to stream 0 or 1. */
static __inline ULONG
Ps4GsSoProbeColor(ULONG Stream, ULONG Emit, ULONG Point, ULONG Channel)
{
    return Ps4GsProbeFloatBits(Point + 16UL * (Channel + 1UL) + 256UL * Stream + 128UL * Emit);
}

/* The Index-th vertex that all draws emitted to a stream. */
static __inline VOID
Ps4GsSoProbeVertex(ULONG Stream, ULONG Index, PULONG Point, PULONG Emit)
{
    *Emit = 0UL;
    if (Stream != 1UL)
    {
        *Point = Index % PS4_GS_SO_PROBE_POINTS;
        return;
    }
    Index %= PS4_GS_SO_PROBE_POINTS / 2UL * 3UL;
    *Point = Index / 3UL * 2UL + (Index % 3UL != 0UL ? 1UL : 0UL);
    *Emit = Index % 3UL == 2UL ? 1UL : 0UL;
}

static __inline ULONG
Ps4GsSoProbeExpected(const PS4_GS_SO_PROBE_CASE *Case, ULONG Buffer, ULONG Dword)
{
    const ULONG Stride = Ps4GsSoProbeStride[Buffer];
    ULONG Offset, Point, Emit;

    if (!((Case->Buffers >> Buffer) & 1U) || Dword < Case->StartDwords[Buffer] ||
        (Dword - Case->StartDwords[Buffer]) / Stride >= Case->Written[Buffer])
        return PS4_GS_SO_PROBE_GUARD;
    Offset = Dword - Case->StartDwords[Buffer];
    Ps4GsSoProbeVertex(Ps4GsSoProbeStream[Buffer], Offset / Stride, &Point, &Emit);
    Offset %= Stride;
    if (Buffer == 0UL)
        return Offset == 0UL ? PS4_GS_SO_PROBE_GUARD : Ps4GsSoProbeColor(0UL, 0UL, Point, Offset - 1UL);
    if (Buffer == 1UL)
        return Offset != 0UL ? PS4_GS_SO_PROBE_GUARD : Ps4GsSoProbeColor(0UL, 0UL, Point, 3UL);
    if (Buffer == 2UL)
        return Offset == 2UL ? PS4_GS_SO_PROBE_GUARD : Ps4GsSoProbeColor(1UL, Emit, Point, Offset);
    return Offset == 0UL ? 0x500UL + Point : Point ^ 15UL;
}

static __inline ULONG
Ps4GsSoProbeCursor(const PS4_GS_SO_PROBE_CASE *Case, ULONG Buffer)
{
    if (!((Case->Buffers >> Buffer) & 1U))
        return PS4_GS_SO_PROBE_GUARD;
    return (Case->StartDwords[Buffer] + Case->Written[Buffer] * Ps4GsSoProbeStride[Buffer]) * sizeof(ULONG);
}

/* Points that a case writes to a stream and would write without a size limit.
 * FALSE for a stream without buffers, which has no sample. */
static __inline BOOLEAN
Ps4GsSoProbeStatistics(ULONG Index, ULONG Stream, ULONGLONG *Written, ULONGLONG *Needed)
{
    const PS4_GS_SO_PROBE_CASE *Case = &Ps4GsSoProbeCases[Index];
    ULONG i;

    for (i = 0UL; i < 4UL; ++i)
    {
        if (!((Case->Buffers >> i) & 1U) || Ps4GsSoProbeStream[i] != Stream)
            continue;
        *Written = Case->Written[i] - (Case->Append ? Case[-1].Written[i] : 0U);
        *Needed = Stream == 1UL ? PS4_GS_SO_PROBE_POINTS / 2UL * 3UL : PS4_GS_SO_PROBE_POINTS;
        return TRUE;
    }
    return FALSE;
}

/* Stream S draws in row 2S + 1 of the geometry probe target, at column 2V + emit. */
static __inline ULONG
Ps4GsSoProbePixel(const PS4_GS_SO_PROBE_CASE *Case, ULONG X, ULONG Y, ULONG Channel)
{
    const ULONG Stream = Case->RasterizedStream, Point = X / 2UL, Emit = X & 1UL;

    if (Stream > 1UL || Y != 2UL * Stream + 1UL || Point >= PS4_GS_SO_PROBE_POINTS ||
        (Emit != 0UL && (Stream != 1UL || !(Point & 1UL))))
        return PS4_GS_PROBE_GUARD;
    return Ps4GsSoProbeColor(Stream, Emit, Point, Channel);
}
