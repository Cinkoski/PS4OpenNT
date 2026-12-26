/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Private raster probes for compiled CIK shaders
 */

#pragma once

typedef struct _PS4_GFX7_ADVANCED_PROBE
{
    PS4_GFX7_STAGE Stages[3];
    ULONGLONG RingMc, RingBytes, InputMc, ZpassMc;
    BOOLEAN Tessellate;
} PS4_GFX7_ADVANCED_PROBE;

static __inline BOOLEAN
Ps4Gfx7EmitAdvancedProbeDraw(PPS4_IB_BUILDER Ib, const PS4_GFX7_ADVANCED_PROBE *Probe,
                            ULONGLONG VsTblMc, PULONG VsTbl)
{
    if (!Probe->ZpassMc || (Probe->ZpassMc & 7ULL) ||
        Probe->ZpassMc > (1ULL << 40) - sizeof(PS4_3D_OCCLUSION_RESULT))
        return FALSE;
    if (Probe->Tessellate)
    {
        /* Linux GFX7.2 RSRC3: LS has CU_EN, HS has only throttle fields. */
        Ps4IbSetShReg(Ib, 0x2D47UL, PS4_GCN_RSRC3_CU_EN_ALL, FALSE);
        Ps4IbSetShReg(Ib, 0x2D07UL, 0UL, FALSE);
        if (!Ps4Gfx7EmitCompiledTessTriPipeline(Ib, &Probe->Stages[0], &Probe->Stages[1],
                                               &Probe->Stages[2], Probe->InputMc,
                                               Probe->RingMc, Probe->RingBytes))
            return FALSE;
    }
    else
    {
        if (!VsTbl || !VsTblMc || (VsTblMc & 255ULL) ||
            VsTblMc > (1ULL << 40) - PS4_3D_VS_TBL_SIZE ||
            !Ps4Gfx7EmitPointGsPipeline(Ib, &Probe->Stages[0], &Probe->Stages[1], &Probe->Stages[2],
                                       PS4_PROBE_ES_ITEM_DWORDS, PS4_PROBE_GS_VERTEX_DWORDS,
                                       PS4_PROBE_GS_MAX_VERTICES, 0UL,
                                       Probe->RingMc, Probe->RingBytes,
                                       VsTbl + PS4_PROBE_ES_RING_DESC_OFFSET / sizeof(ULONG)))
            return FALSE;
        Ps4IbSetShReg(Ib, mmSPI_SHADER_PGM_RSRC3_ES, PS4_GCN_RSRC3_CU_EN_ALL, FALSE);
        Ps4IbSetShReg(Ib, mmSPI_SHADER_PGM_RSRC3_GS, PS4_GCN_RSRC3_CU_EN_ALL, FALSE);
        Ps4IbSetShRegSeq(Ib, mmSPI_SHADER_USER_DATA_ES_0, 2UL, FALSE);
        Ps4IbWrite(Ib, (ULONG)VsTblMc);
        Ps4IbWrite(Ib, (ULONG)(VsTblMc >> 32));
        Ps4IbSetContextRegSeq(Ib, 0xA280UL, 2UL); /* CIK PA_SU_POINT_SIZE, PA_SU_POINT_MINMAX */
        Ps4IbWrite(Ib, (8UL << 16) | 8UL); /* One pixel, eighth-pixel units. */
        Ps4IbWrite(Ib, 0xffff0000UL);
    }
    return Ps4Gfx7EmitSinglePrimitiveProbe(Ib, Probe->Tessellate ? 3UL : 1UL, Probe->ZpassMc);
}

static __inline BOOLEAN
Ps4Gfx7FinishAdvancedProbeIb(PPS4_IB_BUILDER Ib)
{
    /* Drain the advanced front end before restoring standalone VS mode.
     * Ring registers may still reference the probe BO after this fragment. */
    Ps4IbWrite(Ib, PM4_PACKET3(0x46UL, 0UL));
    Ps4IbWrite(Ib, 0x40FUL); /* VS_PARTIAL_FLUSH */
    Ps4IbWrite(Ib, PM4_PACKET3(0x46UL, 0UL));
    Ps4IbWrite(Ib, 0x24UL); /* VGT_FLUSH */
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_SHADER_STAGES_EN, 0UL);
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_GS_MODE, 0UL);
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_SET_UCONFIG_REG, 1UL));
    Ps4IbWrite(Ib, (0xC242UL - PM4_SET_UCONFIG_REG_START) | (1UL << 28));
    Ps4IbWrite(Ib, 4UL); /* DI_PT_TRILIST */
    Ps4WddmDisableRtv0(Ib);
    return !Ib->Overflow;
}
