/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     See COPYING in the top level directory
 * PURPOSE:     Exercise offline GFX7 SM5 triangle tessellation lowering
 */

#include "dxbc_gcn.h"
#include "test_tessellation_shex.h"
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
            !Ps4GcnCompileDxbcPointEs(Vs, COUNT(Vs), NULL, 0, &Layout, PS4_PROBE_ES_RING_DESC_OFFSET, &Es) &&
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

static int
CheckTessProbe(const PS4_GCN_TESS_TRI_PROGRAM *Program)
{
#define MATCH(stage) (Program->stage.Dwords == COUNT(Ps4Probe##stage##Code) && \
                      !memcmp(Program->stage.Code, Ps4Probe##stage##Code, sizeof(Ps4Probe##stage##Code)))
    return MATCH(Ls) && MATCH(Hs) && MATCH(Ds);
#undef MATCH
}

static int
Dump(const PS4_GCN_TESS_TRI_CODE *Code)
{
    uint32_t I;
    for (I = 0; I < Code->Dwords; ++I)
        if (printf("%08x\n", Code->Code[I]) < 0)
            return 0;
    return puts("") >= 0;
}

static int
Reject(const uint32_t *Hs, uint32_t HsCount, const uint32_t *Ds, uint32_t DsCount)
{
    PS4_GCN_TESS_TRI_PROGRAM Program;
    int Rejected = Ps4GcnCompileTessTri(Hs, HsCount, Ds, DsCount, &Program) != 0 &&
                   !Program.Ls.Code && !Program.Hs.Code && !Program.Ds.Code && Program.ErrorMsg[0];
    Ps4GcnFreeTessTri(&Program);
    return Rejected;
}

static int
RejectLinkedTessellation(void)
{
    static const uint32_t TableIds[] = { 1u };
    PS4_GCN_TESS_TRI_PROGRAM Program;
    int Rejected = Ps4GcnCompileTessellationLinked(
                       tri_hs_shex, COUNT(tri_hs_shex),
                       tri_ds_shex, COUNT(tri_ds_shex),
                       TableIds, COUNT(TableIds), &Program) != 0 &&
                   !Program.Ls.Code && !Program.Hs.Code && !Program.Ds.Code &&
                   Program.ErrorMsg[0];
    Ps4GcnFreeTessTri(&Program);
    return Rejected;
}

static int
CompileDomain(const uint32_t *Hs, uint32_t HsCount,
             const uint32_t *Ds, uint32_t DsCount,
             uint32_t Domain, uint32_t InputCp, uint32_t EdgeFactors,
             uint32_t InsideFactors)
{
    PS4_GCN_TESS_TRI_PROGRAM Program;
    int ok = Ps4GcnCompileTessellation(
                 Hs, HsCount, Ds, DsCount, &Program) == 0 &&
             Program.Domain == Domain &&
             Program.InputControlPoints == InputCp &&
             Program.OutputControlPoints == InputCp &&
             Program.EdgeFactors == EdgeFactors &&
             Program.InsideFactors == InsideFactors &&
             Program.Ls.Code && Program.Hs.Code && Program.Ds.Code &&
             Program.LdsBytes == InputCp * 20u;
    if (!ok)
        fprintf(stderr, "Domain %u lowering failed: %s\n",
                Domain, Program.ErrorMsg);
    Ps4GcnFreeTessTri(&Program);
    return ok;
}

static int
SetTessDeclaration(uint32_t *Tokens, uint32_t Dwords,
                   uint32_t Opcode, uint32_t Value)
{
    uint32_t pos;
    int found = 0;
    for (pos = 2u; pos < Dwords;)
    {
        uint32_t token = Tokens[pos];
        uint32_t length = (token >> 24) & 0x7fu;
        if (!length)
        {
            if (pos + 1u >= Dwords)
                return found;
            length = Tokens[pos + 1u];
        }
        if (!length || length > Dwords - pos)
            return found;
        if ((token & 0x7ffu) == Opcode)
        {
            if (length != 1u || (token & 0x80000000u))
                return 0;
            Tokens[pos] = (token & ~(0xffu << 11)) | (Value << 11);
            found = 1;
        }
        pos += length;
    }
    return found;
}

static int
CheckControlPointRange(void)
{
    uint32_t Hs[COUNT(tri_hs_shex)];
    uint32_t Ds[COUNT(tri_ds_shex)];
    uint32_t cp, partition, topology, domain;

    for (cp = 1u; cp <= 32u; ++cp)
    {
        PS4_GCN_ADVANCED_STAGE_INFO hs, ds;
        uint32_t mismatched;
        int hs_rc, ds_rc, match;
        memcpy(Hs, tri_hs_shex, sizeof(Hs));
        memcpy(Ds, tri_ds_shex, sizeof(Ds));
        Hs[1] = COUNT(tri_hs_shex);
        Ds[1] = COUNT(tri_ds_shex);
        if (!SetTessDeclaration(Hs, Hs[1], 0x93u, cp) ||
            !SetTessDeclaration(Hs, Hs[1], 0x94u, cp) ||
            !SetTessDeclaration(Ds, Ds[1], 0x93u, cp))
            return 0;
        hs_rc = Ps4GcnReadAdvancedStageInfo(Hs, Hs[1], &hs);
        ds_rc = Ps4GcnReadAdvancedStageInfo(Ds, Ds[1], &ds);
        match = !hs_rc && !ds_rc && Ps4GcnTessStagesMatch(&hs, &ds);
        if (hs_rc || ds_rc ||
            hs.InputControlPoints != cp ||
            hs.OutputControlPoints != cp ||
            ds.InputControlPoints != cp ||
            hs.TessDomain != ds.TessDomain ||
            !match)
        {
            fprintf(stderr,
                    "HS/DS control-point metadata failed at %u "
                    "(hs_rc=%d ds_rc=%d hs_in=%u hs_out=%u ds_in=%u "
                    "hs_domain=%u ds_domain=%u match=%d)\n",
                    cp, hs_rc, ds_rc,
                    hs.InputControlPoints, hs.OutputControlPoints,
                    ds.InputControlPoints, hs.TessDomain, ds.TessDomain,
                    match);
            return 0;
        }

        mismatched = cp == 32u ? 31u : cp + 1u;
        memcpy(Ds, tri_ds_shex, sizeof(Ds));
        Ds[1] = COUNT(tri_ds_shex);
        if (!SetTessDeclaration(Ds, Ds[1], 0x93u, mismatched) ||
            Ps4GcnReadAdvancedStageInfo(Ds, Ds[1], &ds) ||
            Ps4GcnTessStagesMatch(&hs, &ds))
        {
            fprintf(stderr,
                    "HS/DS control-point mismatch was not rejected at %u\n",
                    cp);
            return 0;
        }
    }

    for (domain = 1u; domain <= 3u; ++domain)
    {
        for (partition = 1u; partition <= 4u; ++partition)
        {
            for (topology = 1u; topology <= 4u; ++topology)
            {
                PS4_GCN_ADVANCED_STAGE_INFO hs, ds;
                uint32_t cik_domain, cik_partition, cik_topology;
                uint32_t valid = (domain == 1u) ?
                                 (topology <= 2u) :
                                 (topology >= 3u);

                memcpy(Hs, tri_hs_shex, sizeof(Hs));
                memcpy(Ds, tri_ds_shex, sizeof(Ds));
                Hs[1] = COUNT(tri_hs_shex);
                Ds[1] = COUNT(tri_ds_shex);
                if (!SetTessDeclaration(Hs, Hs[1], 0x95u, domain) ||
                    !SetTessDeclaration(Hs, Hs[1], 0x96u, partition) ||
                    !SetTessDeclaration(Hs, Hs[1], 0x97u, topology) ||
                    !SetTessDeclaration(Ds, Ds[1], 0x95u, domain))
                    return 0;

                if (!valid)
                {
                    if (Ps4GcnReadAdvancedStageInfo(Hs, Hs[1], &hs) == 0 ||
                        Ps4GcnTessMapCik(domain, partition, topology,
                                         &cik_domain, &cik_partition,
                                         &cik_topology) == 0)
                        return 0;
                    continue;
                }

                if (Ps4GcnReadAdvancedStageInfo(Hs, Hs[1], &hs) ||
                    Ps4GcnReadAdvancedStageInfo(Ds, Ds[1], &ds) ||
                    hs.TessDomain != domain ||
                    ds.TessDomain != domain ||
                    hs.TessPartitioning != partition ||
                    hs.TessOutputPrimitive != topology ||
                    !Ps4GcnTessStagesMatch(&hs, &ds) ||
                    Ps4GcnTessMapCik(domain, partition, topology,
                                     &cik_domain, &cik_partition,
                                     &cik_topology) ||
                    cik_domain != domain - 1u ||
                    cik_partition != partition - 1u ||
                    cik_topology != (topology == 1u ? 1u :
                                     topology == 2u ? 0u :
                                     topology == 3u ? 2u : 3u))
                {
                    fprintf(stderr,
                            "HS/DS domain/partition/topology metadata failed: "
                            "domain=%u partition=%u topology=%u\n",
                            domain, partition, topology);
                    return 0;
                }
            }
        }
    }

    memcpy(Hs, tri_hs_shex, sizeof(Hs));
    Hs[1] = COUNT(tri_hs_shex);
    if (!SetTessDeclaration(Hs, Hs[1], 0x93u, 33u) ||
        !SetTessDeclaration(Hs, Hs[1], 0x94u, 33u) ||
        Ps4GcnReadAdvancedStageInfo(Hs, Hs[1],
                                    &(PS4_GCN_ADVANCED_STAGE_INFO){0}) == 0)
        return 0;

    memcpy(Hs, tri_hs_shex, sizeof(Hs));
    Hs[1] = COUNT(tri_hs_shex);
    if (!SetTessDeclaration(Hs, Hs[1], 0x93u, 0u) ||
        !SetTessDeclaration(Hs, Hs[1], 0x94u, 0u) ||
        Ps4GcnReadAdvancedStageInfo(Hs, Hs[1],
                                    &(PS4_GCN_ADVANCED_STAGE_INFO){0}) == 0)
        return 0;

    memcpy(Ds, tri_ds_shex, sizeof(Ds));
    Ds[1] = COUNT(tri_ds_shex);
    if (!SetTessDeclaration(Ds, Ds[1], 0x93u, 33u) ||
        Ps4GcnReadAdvancedStageInfo(Ds, Ds[1],
                                    &(PS4_GCN_ADVANCED_STAGE_INFO){0}) == 0)
        return 0;
    memcpy(Ds, tri_ds_shex, sizeof(Ds));
    Ds[1] = COUNT(tri_ds_shex);
    if (!SetTessDeclaration(Ds, Ds[1], 0x93u, 0u) ||
        Ps4GcnReadAdvancedStageInfo(Ds, Ds[1],
                                    &(PS4_GCN_ADVANCED_STAGE_INFO){0}) == 0)
        return 0;

    for (partition = 0u; partition <= 5u; partition += 5u)
    {
        memcpy(Hs, tri_hs_shex, sizeof(Hs));
        Hs[1] = COUNT(tri_hs_shex);
        if (!SetTessDeclaration(Hs, Hs[1], 0x96u, partition) ||
            Ps4GcnReadAdvancedStageInfo(Hs, Hs[1],
                                        &(PS4_GCN_ADVANCED_STAGE_INFO){0}) == 0)
            return 0;
    }
    for (topology = 0u; topology <= 5u; topology += 5u)
    {
        memcpy(Hs, tri_hs_shex, sizeof(Hs));
        Hs[1] = COUNT(tri_hs_shex);
        if (!SetTessDeclaration(Hs, Hs[1], 0x97u, topology) ||
            Ps4GcnReadAdvancedStageInfo(Hs, Hs[1],
                                        &(PS4_GCN_ADVANCED_STAGE_INFO){0}) == 0)
            return 0;
    }

    return 1;
}

int
main(void)
{
    /* Explicit CP phase variant: broadcast vcp[2][0] rather than pass through. */
    static const uint32_t ExplicitCp[] = {
        0x01000072u, 0x0400005fu, 0x002190f2u, 3u, 0u, 0x0200005fu, 0x00016000u,
        0x03000065u, 0x001020f2u, 0u, 0x06000036u, 0x001020f2u, 0u, 0x00219e46u,
        2u, 0u, 0x0100003eu
    };
    uint32_t Hs[COUNT(tri_hs_shex) + COUNT(ExplicitCp)], Ds[COUNT(tri_ds_shex)];
    PS4_GCN_TESS_TRI_PROGRAM Program;
    size_t I;

    if (!CheckPointProbe())
    {
        fputs("Point GS compiler output differs from miniport fixture\n", stderr);
        return 1;
    }
    if (!RejectLinkedTessellation())
    {
        fputs("Dynamic HS/DS tessellation linkage was not rejected\n", stderr);
        return 1;
    }
    memcpy(Hs, tri_hs_shex, sizeof(tri_hs_shex));
    memcpy(Ds, tri_ds_shex, sizeof(Ds));
    if (!CompileDomain(quad_hs_shex, COUNT(quad_hs_shex),
                       quad_ds_shex, COUNT(quad_ds_shex),
                       3u, 4u, 4u, 2u) ||
        !CompileDomain(isoline_hs_shex, COUNT(isoline_hs_shex),
                       isoline_ds_shex, COUNT(isoline_ds_shex),
                       1u, 2u, 2u, 0u))
        goto Fail;
    if (!CheckControlPointRange())
        goto Fail;
    if (!Reject(quad_hs_shex, COUNT(quad_hs_shex), Ds, COUNT(Ds)))
    {
        fputs("Quad HS unexpectedly accepted with triangle DS\n", stderr);
        goto Fail;
    }
    if (!Reject(Hs, COUNT(tri_hs_shex), isoline_ds_shex, COUNT(isoline_ds_shex)))
    {
        fputs("Triangle HS unexpectedly accepted with isoline DS\n", stderr);
        goto Fail;
    }

    for (I = 2; I < COUNT(tri_hs_shex); ++I)
    {
        Hs[1] = (uint32_t)I;
        if (!Reject(Hs, Hs[1], Ds, COUNT(Ds)))
        {
            fprintf(stderr, "Truncated HS accepted at length %zu\n", I);
            goto Fail;
        }
    }
    Hs[1] = COUNT(tri_hs_shex);
    for (I = 2; I < COUNT(Ds); ++I)
    {
        Ds[1] = (uint32_t)I;
        if (!Reject(Hs, Hs[1], Ds, Ds[1]))
        {
            fprintf(stderr, "Truncated DS accepted at length %zu\n", I);
            goto Fail;
        }
    }
    Ds[1] = COUNT(Ds);
    Ds[COUNT(Ds) - 3] = 3; /* OOB CP reference. */
    if (!Reject(Hs, Hs[1], Ds, COUNT(Ds)))
    {
        fputs("Out-of-bounds DS control-point reference accepted\n", stderr);
        goto Fail;
    }
    memcpy(Ds, tri_ds_shex, sizeof(Ds));

    for (I = 0; I < 2; ++I)
    {
        if (I)
        {
            enum { FirstFork = 23 };
            memcpy(Hs + FirstFork, ExplicitCp, sizeof(ExplicitCp));
            memcpy(Hs + FirstFork + COUNT(ExplicitCp), tri_hs_shex + FirstFork,
                   sizeof(tri_hs_shex) - FirstFork * sizeof(*Hs));
            Hs[1] = COUNT(Hs);
            Hs[12] = 0x41000000u;         /* Edge U=0 changes from 2.0 to 8.0. */
            Hs[COUNT(Hs) - 3] = 1;       /* Bias source moves to control point 1. */
            Ds[COUNT(Ds) - 3] = 2;       /* DS reads control point 2. */
            Ds[23] = 0x0001c016u;        /* uvw.yx */
            Ds[33] = 0x3f800000u;        /* W addend changes from 0.0 to 1.0. */
        }
        if (Ps4GcnCompileTessTri(Hs, Hs[1], Ds, COUNT(Ds), &Program) != 0)
        {
            fprintf(stderr, "Triangle variant %zu: %s\n", I, Program.ErrorMsg);
            return 1;
        }
        if (Program.LdsBytes != 60 || Program.OffchipBytes != 64 ||
            Program.Ls.Vgprs != 8 || Program.Hs.Vgprs != 8 || Program.Ds.Vgprs != 12 ||
            Program.Ls.Sgprs != 4 || Program.Hs.Sgprs != 12 || Program.Ds.Sgprs != 5 ||
            Program.Ls.Rsrc1 != 0x012c0001u || Program.Ls.Rsrc2 != 0x88u ||
            Program.InputControlPoints != 3 || Program.OutputControlPoints != 3 ||
            Program.Domain != 2 || Program.Partitioning != 1 || Program.OutputTopology != 3 ||
            Program.EdgeFactors != 3 || Program.InsideFactors != 1 ||
            Program.Hs.Rsrc1 != 0x002c0041u || Program.Hs.Rsrc2 != 0x90u ||
            Program.Ds.Rsrc1 != 0x022c0002u || Program.Ds.Rsrc2 != 0x88u)
        {
            fprintf(stderr,
                    "Triangle variant %zu resource mismatch: "
                    "lds=%u offchip=%u cp=%u/%u domain=%u/%u/%u "
                    "factors=%u/%u vgpr=%u/%u/%u sgpr=%u/%u/%u "
                    "lsrsrc=%08x/%02x hsrsrc=%08x/%02x dsrsrc=%08x/%02x\n",
                    I, Program.LdsBytes, Program.OffchipBytes,
                    Program.InputControlPoints, Program.OutputControlPoints,
                    Program.Domain, Program.Partitioning, Program.OutputTopology,
                    Program.EdgeFactors, Program.InsideFactors,
                    Program.Ls.Vgprs, Program.Hs.Vgprs, Program.Ds.Vgprs,
                    Program.Ls.Sgprs, Program.Hs.Sgprs, Program.Ds.Sgprs,
                    Program.Ls.Rsrc1, Program.Ls.Rsrc2,
                    Program.Hs.Rsrc1, Program.Hs.Rsrc2,
                    Program.Ds.Rsrc1, Program.Ds.Rsrc2);
            Ps4GcnFreeTessTri(&Program);
            goto Fail;
        }
        if (!I && !CheckTessProbe(&Program))
        {
            fputs("Compiled triangle baseline differs from probe fixture\n", stderr);
            Ps4GcnFreeTessTri(&Program);
            goto Fail;
        }
        if (!Dump(&Program.Ls) || !Dump(&Program.Hs) || !Dump(&Program.Ds))
        {
            Ps4GcnFreeTessTri(&Program);
            goto Fail;
        }
        Ps4GcnFreeTessTri(&Program);
    }
    return 0;

Fail:
    fputs("Unexpected triangle lowering result or resource footprint\n", stderr);
    return 1;
}
