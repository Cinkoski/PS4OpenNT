/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The point GS boot probe uses the output of the compiler
 */

#include "dxbc_gcn.h"
#include <stdio.h>
#include <string.h>

typedef uint32_t ULONG;
#include "ps4_gfx7_advanced_probe_shaders.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static int
CheckPointProbe(void)
{
    static const uint32_t Vs[] = {
        0x00010040u, 15u, 0x04000067u, 0x001020f2u, 3u, 1u,
        0x08000036u, 0x001020f2u, 3u, 0x00004002u, 0xbf200000u, 0xbf200000u, 0x3f000000u, 0x3f800000u,
        0x0100003eu
    };
    static const uint32_t Gs[] = {
        0x00020040u, 23u, 0x0100085du, 0x0100085cu, 0x0200005eu, 1u,
        0x05000061u, 0x002010f2u, 1u, 3u, 1u, 0x04000067u, 0x001020f2u, 0u, 1u,
        0x06000036u, 0x001020f2u, 0u, 0x00201e46u, 0u, 3u, 0x01000014u, 0x0100003eu
    };
    PS4_GCN_POINT_GS_LAYOUT Layout;
    PS4_GCN_PROGRAM Es = {0}, Geometry = {0}, Copy = {0};
    int Match;

#define MATCH(p, stage) ((p).CodeBytes == sizeof(Ps4Probe##stage##Code) && \
                        !memcmp((p).Code, Ps4Probe##stage##Code, sizeof(Ps4Probe##stage##Code)) && \
                        (p).PgmRsrc1 == PS4_PROBE_##stage##_RSRC1 && (p).PgmRsrc2 == PS4_PROBE_##stage##_RSRC2)
    Match = !Ps4GcnCompileDxbcPointGs(Gs, COUNT(Gs), &Layout, &Geometry, &Copy) &&
            !Ps4GcnCompileDxbcPointEs(Vs, COUNT(Vs), NULL, 0, 0u, &Layout, PS4_PROBE_ES_RING_DESC_OFFSET, &Es) &&
            Layout.EsItemDwords == PS4_PROBE_ES_ITEM_DWORDS &&
            Layout.GsVertexDwords == PS4_PROBE_GS_VERTEX_DWORDS &&
            Layout.MaxVertices == PS4_PROBE_GS_MAX_VERTICES &&
            MATCH(Es, Es) && MATCH(Geometry, Gs) && MATCH(Copy, CopyVs);
#undef MATCH
    if (!Match)
        fputs("Compiled point probe no longer matches its qualification fixture\n", stderr);
    Ps4GcnFreeProgram(&Es);
    Ps4GcnFreeProgram(&Geometry);
    Ps4GcnFreeProgram(&Copy);
    return Match;
}

int
main(void)
{
    return CheckPointProbe() ? 0 : 1;
}
