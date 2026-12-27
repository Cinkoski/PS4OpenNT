/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Cases and expected data of the private four-buffer stream-output probe
 */

#pragma once

#include "ps4_gfx7_so_slots_probe_shader.h"

#define PS4_SO_SLOTS_PROBE_REGION_DWORDS 64UL /* One guarded region per buffer. */
#define PS4_SO_SLOTS_PROBE_CURSORS       (4UL * PS4_SO_SLOTS_PROBE_REGION_DWORDS)
#define PS4_SO_SLOTS_PROBE_INDICES       (PS4_SO_SLOTS_PROBE_CURSORS + 4UL)
#define PS4_SO_SLOTS_PROBE_DWORDS        (PS4_SO_SLOTS_PROBE_INDICES + 2UL)
#define PS4_SO_SLOTS_PROBE_GUARD         0xA5A5A5A5UL
#define PS4_SO_SLOTS_PROBE_MAX_VERTICES  8UL

typedef struct _PS4_SO_SLOTS_PROBE_CASE
{
    ULONG Topology, Count, Instances;
    BOOLEAN Indexed, Append;
    ULONG SizeDwords[4], StartDwords[4];
    ULONG Written; /* Vertices in each buffer after the draw. */
    UCHAR Vertices[PS4_SO_SLOTS_PROBE_MAX_VERTICES];
} PS4_SO_SLOTS_PROBE_CASE;

/* The appended draw has room for one more vertex in buffer 2 only, which must
 * stop the writes to all buffers of the stream. The indexed draw covers line
 * strip decomposition and instancing with buffers that fit exactly. */
static const PS4_SO_SLOTS_PROBE_CASE Ps4SoSlotsProbeCases[] =
{
    {PS4_3D_TOPO_POINTLIST, 3UL, 1UL, FALSE, FALSE, {24UL, 24UL, 15UL, 40UL}, {2UL, 4UL, 3UL, 5UL},
     3UL, {0, 1, 2}},
    {PS4_3D_TOPO_POINTLIST, 3UL, 1UL, FALSE, TRUE, {24UL, 24UL, 15UL, 40UL}, {2UL, 4UL, 3UL, 5UL},
     4UL, {0, 1, 2, 0}},
    {PS4_3D_TOPO_LINESTRIP, 3UL, 2UL, TRUE, FALSE, {8UL, 16UL, 24UL, 40UL}, {0UL, 0UL, 0UL, 0UL},
     8UL, {5, 2, 2, 7, 5, 2, 2, 7}},
};
static const UCHAR Ps4SoSlotsProbeIndices[4] = {5, 2, 7, 0};

/* Buffer i holds output component i behind a gap of Gap[i] DWORDs. */
static const UCHAR Ps4SoSlotsProbeStride[4] = {1, 2, 3, 5};
static const UCHAR Ps4SoSlotsProbeGap[4] = {0, 1, 0, 2};

static __inline ULONG
Ps4SoSlotsProbeExpected(const PS4_SO_SLOTS_PROBE_CASE *Case, ULONG Buffer, ULONG Dword)
{
    const ULONG Stride = Ps4SoSlotsProbeStride[Buffer];
    ULONG Offset;

    if (Dword < Case->StartDwords[Buffer])
        return PS4_SO_SLOTS_PROBE_GUARD;
    Offset = Dword - Case->StartDwords[Buffer];
    if (Offset / Stride >= Case->Written || Offset % Stride != Ps4SoSlotsProbeGap[Buffer])
        return PS4_SO_SLOTS_PROBE_GUARD;
    return 0x100UL * (Buffer + 1UL) + Case->Vertices[Offset / Stride];
}

static __inline ULONG
Ps4SoSlotsProbeCursor(const PS4_SO_SLOTS_PROBE_CASE *Case, ULONG Buffer)
{
    return (Case->StartDwords[Buffer] + Case->Written * Ps4SoSlotsProbeStride[Buffer]) * sizeof(ULONG);
}
