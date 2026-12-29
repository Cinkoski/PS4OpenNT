/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Cases and expected data of the probe of a GS and stream output behind patches
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

#include "ps4_gfx7_tess_probe.h"
#include "ps4_gfx7_tess_gs_probe_shaders.h"

/* The draws are cases of the tessellation probe, so the image has to be the same: the
 * geometry shaders pass their triangles through. The DS is another program for each path. */
typedef struct _PS4_TESS_GS_PROBE_CASE
{
    const CHAR *Name;
    UCHAR TessCase;            /* Index into Ps4TessProbeCases. */
    UCHAR Ds, Gs, CopyVs;      /* Indices into Ps4TessGsProbeShaders. */
    BOOLEAN Geometry, StreamOutput;
} PS4_TESS_GS_PROBE_CASE;

static const PS4_TESS_GS_PROBE_CASE Ps4TessGsProbeCases[] =
{
    {"GS quad fill",     0U, PS4_TESS_GS_PROBE_FILL_ES, PS4_TESS_GS_PROBE_FILL_GS, PS4_TESS_GS_PROBE_FILL_COPY,
     TRUE, FALSE},
    {"GS primitive ID",  4U, PS4_TESS_GS_PROBE_SHARED_ES, PS4_TESS_GS_PROBE_SHARED_GS, PS4_TESS_GS_PROBE_SHARED_COPY,
     TRUE, FALSE},
    {"DS stream output", 0U, PS4_TESS_GS_PROBE_FILL_SO, 0U, 0U, FALSE, TRUE},
    {"GS stream output", 0U, PS4_TESS_GS_PROBE_FILL_ES, PS4_TESS_GS_PROBE_FILL_GS, PS4_TESS_GS_PROBE_FILL_COPY_SO,
     TRUE, TRUE},
};

/* The stream-output cases draw 40 patches with every factor 3: 3 * 3 * 2 triangles each.
 * Buffer 0 takes the color, buffer 3 its first component. */
#define PS4_TESS_GS_PROBE_PATCH_VERTICES 54UL
#define PS4_TESS_GS_PROBE_VERTICES       (40UL * PS4_TESS_GS_PROBE_PATCH_VERTICES)
#define PS4_TESS_GS_PROBE_START0         8UL /* DWORDs in front of the first vertex. */
#define PS4_TESS_GS_PROBE_START3         5UL
#define PS4_TESS_GS_PROBE_REGION0        8704UL /* DWORDs, with guards at both ends. */
#define PS4_TESS_GS_PROBE_REGION3        2176UL
#define PS4_TESS_GS_PROBE_CURSORS        (PS4_TESS_GS_PROBE_REGION0 + PS4_TESS_GS_PROBE_REGION3)
#define PS4_TESS_GS_PROBE_DATA_DWORDS    (PS4_TESS_GS_PROBE_CURSORS + 4UL)

/* What a hang or a wrong image needs from the ES-GS and GS-VS rings. */
#define PS4_TESS_GS_PROBE_RING_HEAD      16384UL /* DWORDs that are filled and searched. */

static __inline ULONG
Ps4TessGsProbeExpected(const PS4_TESS_GS_PROBE_CASE *Case, ULONG Dword)
{
    const PS4_TESS_PROBE_CASE *Tess = &Ps4TessProbeCases[Case->TessCase];
    const BOOLEAN First = Dword < PS4_TESS_GS_PROBE_REGION0;
    const ULONG Stride = First ? 4UL : 1UL, Start = First ? PS4_TESS_GS_PROBE_START0 : PS4_TESS_GS_PROBE_START3;
    ULONG Vertex;

    if (Dword == PS4_TESS_GS_PROBE_CURSORS)
        return (PS4_TESS_GS_PROBE_START0 + 4UL * PS4_TESS_GS_PROBE_VERTICES) * sizeof(ULONG);
    if (Dword == PS4_TESS_GS_PROBE_CURSORS + 3UL)
        return (PS4_TESS_GS_PROBE_START3 + PS4_TESS_GS_PROBE_VERTICES) * sizeof(ULONG);
    if (Dword > PS4_TESS_GS_PROBE_CURSORS)
        return PS4_TESS_PROBE_GUARD;
    if (!First)
        Dword -= PS4_TESS_GS_PROBE_REGION0;
    Vertex = (Dword - Start) / Stride;
    if (Dword < Start || Vertex >= PS4_TESS_GS_PROBE_VERTICES)
        return PS4_TESS_PROBE_GUARD;
    /* The patches keep their order. All vertices of a patch have one color. */
    return Ps4TessProbeFloatBits(Ps4TessProbeColor(Tess, Vertex / PS4_TESS_GS_PROBE_PATCH_VERTICES, 0UL, 0UL,
                                                   First ? (Dword - Start) % 4UL : 0UL));
}
