/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     GFX7 pipeline state of general tessellation draws
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

#include "ps4_gfx7_advanced_packets.h"
#include "ps4_gfx7_tess_plan.h"

#define PS4_GFX7_REG_IA_MULTI_VGT_PARAM 0xA2AAUL
#define PS4_GFX7_REG_PGM_RSRC3_LS       0x2D47UL
#define PS4_GFX7_REG_PGM_RSRC3_HS       0x2D07UL
#define PS4_GFX7_REG_USER_DATA_LS_0     0x2D4CUL
#define PS4_GFX7_REG_USER_DATA_HS_0     0x2D0CUL
#define PS4_GFX7_REG_USER_DATA_VS_0     0x2C4CUL
#define PS4_GFX7_REG_USER_DATA_ES_0     0x2CCCUL

/* 16 user SGPRs and OC_LDS_EN, without stream output. */
#define PS4_GFX7_TESS_STAGE_RSRC2       0xA0UL
#define PS4_GFX7_TESS_STAGE_RSRC2_MASK  0xFEUL /* All but SCRATCH_EN. */

#define PS4_GFX7_LS_CU_EN_ALL           0xFFFFUL
/* All but CU0 and CU1. */
#define PS4_GFX7_LS_CU_EN_WIDE_HS       0xFFFCUL
/* 64 VGPRs, for RSRC1.VGPRS (blocks of four, minus one). The PS4 ran these on every CU. */
#define PS4_GFX7_WIDE_HS_VGPR_BLOCKS    15UL

/* CU_EN of the LS. The HS has none: its waves run on the CU of their LS wave and cannot go
 * to another one, so a CU without room for them hangs the GPU. SPI_RESOURCE_RESERVE_EN_CU_0
 * and _1 of the golden registers hold back resources of CU0 and CU1 from most stages, the HS
 * among them, but let the LS in. A PS4 Slim hung in 3 of 3 runs with an HS of 256 VGPRs:
 * HS waves waited on a GPU without any wave. That the reservation causes this is likely and
 * not proven. PAL takes CU1 from the LS for another deadlock (PipelineChunkLsHs::LateInit). */
static __inline ULONG
Ps4Gfx7TessLsCuEnable(ULONG HsRsrc1)
{
    return (HsRsrc1 & 0x3FUL) > PS4_GFX7_WIDE_HS_VGPR_BLOCKS ? PS4_GFX7_LS_CU_EN_WIDE_HS : PS4_GFX7_LS_CU_EN_ALL;
}

/* A tessellation draw apart from its LS. The stages follow the user SGPR layout of
 * Ps4GcnCompileDxbcHs and Ps4GcnCompileDxbcDs. */
typedef struct _PS4_GFX7_TESS_DRAW
{
    PS4_GFX7_STAGE Hs, Ds;
    ULONGLONG RingMc;     /* PS4_GFX7_TESS_RING_BYTES: the off-chip blocks, then the factors. */
    ULONG InputPoints, OutputPoints;
    ULONG Domain, Partitioning, Topology; /* D3D11 token values. */
    ULONG LdsBytesPerPatch, OffchipBytesPerPatch;
    BOOLEAN UsesPrimitiveId; /* The HS, the DS or the GS reads it. */
    BOOLEAN Instanced;       /* More than one instance, or an unknown number of them. */
    BOOLEAN Geometry;        /* The DS is the ES of a geometry shader. */
    /* The tables may hold no valid descriptors when the programs read none. The V#s of
     * b0 are zero for a stage without a table. */
    ULONGLONG HsTableMc, DsTableMc;
    ULONG HsCb0[4], DsCb0[4];
} PS4_GFX7_TESS_DRAW;

/* The DS or the PS behind it reads the primitive ID: v3 of the DS. */
static __inline BOOLEAN
Ps4Gfx7StageHasPrimitiveId(ULONG DsRsrc1)
{
    return (DsRsrc1 & (3UL << 24)) == (3UL << 24);
}

/* Replaces the standalone VS state of a draw: programs, rings, user SGPRs of the HS and
 * the DS, thread groups and the patch primitive type. Ls carries RSRC2 without LDS_SIZE.
 * The caller writes the LS user SGPRs and, when Ps4Gfx7StageHasPrimitiveId says so, GS
 * scenario A with VGT_PRIMITIVEID_EN. With Geometry, the caller has emitted the pipeline of
 * the geometry shader before and VGT_PRIMITIVEID_EN stays clear. */
static __inline BOOLEAN
Ps4Gfx7EmitTessellationPipeline(PPS4_IB_BUILDER Ib, const PS4_GFX7_STAGE *VertexStage,
                                const PS4_GFX7_TESS_DRAW *Tess)
{
    const ULONGLONG Limit = 1ULL << 40;
    const ULONG Patches = Ps4Gfx7PlanTessPatches(Tess->InputPoints, Tess->OutputPoints,
                                                 Tess->LdsBytesPerPatch, Tess->OffchipBytesPerPatch);
    const ULONGLONG FactorMc = Tess->RingMc + PS4_GFX7_TESS_OFFCHIP_BYTES;
    PS4_GFX7_STAGE Ls = *VertexStage;
    ULONG Offchip[4], Factor[4], MultiVgt, i;

    if (!Patches || !Ps4Gfx7TessConfigValid(Tess->Domain, Tess->Partitioning, Tess->Topology) ||
        !Tess->RingMc || (Tess->RingMc & 255ULL) || Tess->RingMc > Limit - PS4_GFX7_TESS_RING_BYTES ||
        (Ls.Rsrc2 & (0x1FFUL << PS4_GFX7_RSRC2_LS_LDS_SIZE_SHIFT)) != 0UL ||
        (Tess->Hs.Rsrc2 & PS4_GFX7_TESS_STAGE_RSRC2_MASK) != PS4_GFX7_TESS_STAGE_RSRC2 ||
        (Tess->Ds.Rsrc2 & PS4_GFX7_TESS_STAGE_RSRC2_MASK) != PS4_GFX7_TESS_STAGE_RSRC2 ||
        (Tess->Ds.Rsrc1 & (2UL << 24)) == 0UL)
        return FALSE;

    Ls.Rsrc2 |= Ps4Gfx7TessLdsUnits(Patches, Tess->LdsBytesPerPatch) << PS4_GFX7_RSRC2_LS_LDS_SIZE_SHIFT;
    Ps4Gfx3dBuildBufDesc(Tess->RingMc, PS4_GFX7_TESS_OFFCHIP_BYTES, FALSE, Offchip);
    Ps4Gfx3dBuildBufDesc(FactorMc, PS4_GFX7_TESS_FACTOR_DWORDS * 4UL, FALSE, Factor);
    if (!Ps4Gfx7EmitTessellationRings(Ib, FactorMc, PS4_GFX7_TESS_FACTOR_DWORDS, PS4_GFX7_TESS_OFFCHIP_BLOCKS) ||
        !Ps4Gfx7EmitTessellationState(Ib, &Ls, &Tess->Hs, &Tess->Ds, Patches, Tess->InputPoints,
                                     Tess->OutputPoints, Tess->Domain - 1UL, Tess->Partitioning - 1UL,
                                     Tess->Topology - 1UL, Tess->Geometry))
        return FALSE;
    Ps4IbSetShReg(Ib, PS4_GFX7_REG_PGM_RSRC3_LS, Ps4Gfx7TessLsCuEnable(Tess->Hs.Rsrc1), FALSE);
    Ps4IbSetShReg(Ib, PS4_GFX7_REG_PGM_RSRC3_HS, 0UL, FALSE);      /* No WAVE_LIMIT. */

    /* One primitive group is one thread group. WD_SWITCH_ON_EOP with up to two shader
     * engines. SWITCH_ON_EOI and PARTIAL_ES_WAVE_ON keep the primitive ID right: a group
     * ends with its instance. With instances, Bonaire then needs PARTIAL_VS_WAVE_ON. */
    MultiVgt = (Patches - 1UL) | (1UL << 20);
    if (Tess->UsesPrimitiveId || Ps4Gfx7StageHasPrimitiveId(Tess->Ds.Rsrc1))
        MultiVgt |= (1UL << 19) | (1UL << 18) | (Tess->Instanced ? 1UL << 16 : 0UL);
    /* A geometry shader behind tessellation always needs PARTIAL_VS_WAVE_ON on Bonaire. ES
     * waves have to end before the 32 entries of the GS table are full, and a group of many
     * patches does not make them (si_get_init_multi_vgt_param in Mesa si_state_draw.cpp). */
    if (Tess->Geometry)
        MultiVgt |= (1UL << 18) | (1UL << 16);
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_SET_CONTEXT_REG, 1UL));
    Ps4IbWrite(Ib, (PS4_GFX7_REG_IA_MULTI_VGT_PARAM - PM4_SET_CONTEXT_REG_START) | (1UL << 28));
    Ps4IbWrite(Ib, MultiVgt);

    /* HS: s[0:1] table, s[2:5] CB0, s[6:9] off-chip ring, s[10:13] factor ring, s14 patches. */
    Ps4IbSetShRegSeq(Ib, PS4_GFX7_REG_USER_DATA_HS_0, 16UL, FALSE);
    Ps4IbWrite(Ib, (ULONG)Tess->HsTableMc);
    Ps4IbWrite(Ib, (ULONG)(Tess->HsTableMc >> 32));
    for (i = 0UL; i < 4UL; ++i)
        Ps4IbWrite(Ib, Tess->HsCb0[i]);
    for (i = 0UL; i < 4UL; ++i)
        Ps4IbWrite(Ib, Offchip[i]);
    for (i = 0UL; i < 4UL; ++i)
        Ps4IbWrite(Ib, Factor[i]);
    Ps4IbWrite(Ib, Patches);
    Ps4IbWrite(Ib, 0UL);
    /* DS: s[0:1] table, s[2:5] CB0, s[6:9] off-chip ring, s10 patches. */
    Ps4IbSetShRegSeq(Ib, Tess->Geometry ? PS4_GFX7_REG_USER_DATA_ES_0 : PS4_GFX7_REG_USER_DATA_VS_0, 16UL, FALSE);
    Ps4IbWrite(Ib, (ULONG)Tess->DsTableMc);
    Ps4IbWrite(Ib, (ULONG)(Tess->DsTableMc >> 32));
    for (i = 0UL; i < 4UL; ++i)
        Ps4IbWrite(Ib, Tess->DsCb0[i]);
    for (i = 0UL; i < 4UL; ++i)
        Ps4IbWrite(Ib, Offchip[i]);
    Ps4IbWrite(Ib, Patches);
    for (i = 0UL; i < 5UL; ++i)
        Ps4IbWrite(Ib, 0UL);
    return !Ib->Overflow;
}
