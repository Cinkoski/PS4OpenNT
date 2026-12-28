/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Vertex order of the input assembler topologies in Direct3D 11
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#pragma once

#include "test.h"

/* Vertices of one primitive, including adjacent ones. */
static inline UINT PrimitiveSize(D3D11_PRIMITIVE_TOPOLOGY Topology)
{
    switch (Topology)
    {
        case D3D11_PRIMITIVE_TOPOLOGY_POINTLIST: return 1;
        case D3D11_PRIMITIVE_TOPOLOGY_LINELIST:
        case D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP: return 2;
        case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST:
        case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP: return 3;
        case D3D11_PRIMITIVE_TOPOLOGY_LINELIST_ADJ:
        case D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ: return 4;
        default: return 6;
    }
}

static inline UINT PrimitiveCount(D3D11_PRIMITIVE_TOPOLOGY Topology, UINT Vertices)
{
    switch (Topology)
    {
        case D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP: return Vertices - 1;
        case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP: return Vertices - 2;
        case D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ: return Vertices - 3;
        case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ: return (Vertices - 4) / 2;
        default: return Vertices / PrimitiveSize(Topology);
    }
}

/*
 * The vertex indices of primitive i in the order a geometry shader sees them
 * and stream output writes them. The first vertex always leads; odd triangles
 * of a strip exchange the other two, so that they keep the winding.
 */
static inline void PrimitiveVertices(D3D11_PRIMITIVE_TOPOLOGY Topology, UINT i, UINT Count, UINT v[6])
{
    const UINT Size = PrimitiveSize(Topology), Base = 2 * i;

    switch (Topology)
    {
        case D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP:
        case D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ:
            for (UINT j = 0; j < Size; ++j)
                v[j] = i + j;
            break;
        case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP:
            v[0] = i;
            v[1] = i + 1 + (i & 1);
            v[2] = i + 2 - (i & 1);
            break;
        case D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ:
        {
            /* Even vertices form the strip. v[1], v[3] and v[5] lie across the
             * edges v0-v2, v2-v4 and v4-v0. */
            const UINT Before = i == 0 ? 1 : Base - 2;
            const UINT After = i + 1 == Count ? Base + 5 : Base + 6;
            v[0] = Base;
            if (i & 1)
            {
                v[1] = Base + 3;
                v[2] = Base + 4;
                v[3] = After;
                v[4] = Base + 2;
                v[5] = Before;
            }
            else
            {
                v[1] = Before;
                v[2] = Base + 2;
                v[3] = After;
                v[4] = Base + 4;
                v[5] = Base + 3;
            }
            break;
        }
        default:
            for (UINT j = 0; j < Size; ++j)
                v[j] = i * Size + j;
            break;
    }
}
