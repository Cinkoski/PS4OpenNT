/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Offline packet fragment for the private one-patch tri probe
 */

#pragma once

static __inline BOOLEAN
Ps4Gfx7EmitSinglePrimitiveProbe(PPS4_IB_BUILDER Ib, ULONG Vertices, ULONGLONG ZpassMc)
{
    /* CIK IA index 1, PRIMGROUP_SIZE = 1 - 1, WD_SWITCH_ON_EOP for two SEs. */
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_SET_CONTEXT_REG, 1UL));
    Ps4IbWrite(Ib, 0x100002AAUL);
    Ps4IbWrite(Ib, 1UL << 20);

    Ps4Gfx7EmitZpassControl(Ib, 1UL);
    Ps4WddmEmitZpassSnapshot(Ib, ZpassMc);
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_NUM_INSTANCES, 0UL));
    Ps4IbWrite(Ib, 1UL);
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_INDEX_TYPE, 0UL));
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_DRAW_INDEX_AUTO, 1UL));
    Ps4IbWrite(Ib, Vertices);
    Ps4IbWrite(Ib, CIK_DI_SRC_SEL_AUTO_INDEX);
    Ps4WddmEmitZpassSnapshot(Ib, ZpassMc + sizeof(ULONGLONG));
    Ps4IbSetContextReg(Ib, mmDB_COUNT_CONTROL, 0UL);
    return !Ib->Overflow;
}

/* The caller must supply qualified resident ring/LDS state and set up raster
 * and PS. Clear snapshot storage before drawing and read it only after a fence.
 * This fragment leaves tessellation enabled; do not append ordinary draws. */
static __inline BOOLEAN
Ps4Gfx3dEmitTessTriProbe(
    PPS4_IB_BUILDER Ib,
    const PS4_GFX7_STAGE *Ls,
    const PS4_GFX7_STAGE *Hs,
    const PS4_GFX7_STAGE *Ds,
    ULONGLONG FactorMc,
    ULONG FactorSizeDwords,
    ULONG OffchipParam,
    ULONGLONG ZpassMc)
{
    const ULONGLONG Limit = 1ULL << 40;
    const ULONGLONG FactorBytes = 4ULL * FactorSizeDwords;
    const ULONGLONG ZpassBytes = sizeof(PS4_3D_OCCLUSION_RESULT);
    ULONG Desc[4], i;

    /* Four HS user SGPRs, off-chip LDS enabled, no scratch. */
    if (!Ps4Gfx7StageAddressValid(Ls) || !Ps4Gfx7StageAddressValid(Hs) ||
        !Ps4Gfx7StageAddressValid(Ds) || (Hs->Rsrc2 & 0xBFUL) != 0x88UL ||
        FactorSizeDwords < 5UL || FactorSizeDwords > 0xFFFFUL ||
        !FactorMc || FactorMc > Limit - FactorBytes ||
        !ZpassMc || (ZpassMc & 7ULL) || ZpassMc > Limit - ZpassBytes ||
        !(ZpassMc + ZpassBytes <= FactorMc || FactorMc + FactorBytes <= ZpassMc))
        return FALSE;

    if (!Ps4Gfx7EmitTessellationRings(Ib, FactorMc, FactorSizeDwords, OffchipParam) ||
        !Ps4Gfx7EmitTessellationState(Ib, Ls, Hs, Ds, 1UL, 3UL, 3UL, 1UL, 0UL, 2UL, FALSE))
        return FALSE;

    Ps4Gfx3dBuildBufDesc(FactorMc, (ULONG)FactorBytes, FALSE, Desc);
    Ps4IbSetShRegSeq(Ib, 0x2D0CUL, RTL_NUMBER_OF(Desc), FALSE); /* SPI_SHADER_USER_DATA_HS_0 */
    for (i = 0; i < RTL_NUMBER_OF(Desc); ++i)
        Ps4IbWrite(Ib, Desc[i]);

    return Ps4Gfx7EmitSinglePrimitiveProbe(Ib, 3UL, ZpassMc);
}
