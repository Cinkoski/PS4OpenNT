/*
 * PROJECT:     PS4 OpenNT host tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Start of a compiled program in the GCN2 wavefront executor
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#pragma once

#include "dxbc_gcn.h"
#include "gcn2-semantic-vm.h"

#include <ps4/ps4_3d_srv_table.h>

#include <string.h>

/*
 * The SGPR in which the hardware passes the scratch offset of the wave. It comes
 * after the user SGPRs and all system SGPRs that PGM_RSRC2 of the stage enables,
 * as in si_shader_args.c of Mesa 25.2 for GFX7. The compiler must not share this
 * function: it is the test's own account of the hardware.
 */
static inline uint32_t
scratch_wave_sgpr(const PS4_GCN_PROGRAM *program)
{
    const uint32_t rsrc2 = program->PgmRsrc2;
    uint32_t sgpr = (rsrc2 >> 1) & 31u, i; /* USER_SGPR */

    switch (program->Stage)
    {
        case PS4_GCN_STAGE_PS:
            return sgpr + 1u; /* prim_mask */
        case PS4_GCN_STAGE_GS:
            return sgpr + 2u; /* gs2vs_offset, gs_wave_id */
        case PS4_GCN_STAGE_HS:
            return sgpr + 2u; /* tess_offchip_offset, tcs_factor_offset */
        case PS4_GCN_STAGE_ES: /* tess_offchip_offset and an unused one with OC_LDS_EN; es2gs_offset */
            return sgpr + (rsrc2 & (1u << 7) ? 3u : 1u);
        case PS4_GCN_STAGE_LS:
            return sgpr;
        case PS4_GCN_STAGE_CS: /* TGID_X_EN, TGID_Y_EN, TGID_Z_EN, TG_SIZE_EN */
            for (i = 7u; i <= 10u; ++i)
                sgpr += (rsrc2 >> i) & 1u;
            return sgpr;
        default:
            break;
    }
    if (rsrc2 & (1u << 12)) /* SO_EN: streamout_config, streamout_write_index, SO_BASEn_EN */
    {
        sgpr += 2u;
        for (i = 8u; i <= 11u; ++i)
            sgpr += (rsrc2 >> i) & 1u;
    }
    else if (rsrc2 & (1u << 7))
        ++sgpr; /* A domain shader without stream output has an unused SGPR. */
    return sgpr + ((rsrc2 >> 7) & 1u); /* tess_offchip_offset */
}

static inline void
init_program_vm(GCN2_SEM_VM *vm, const PS4_GCN_PROGRAM *program, uint64_t exec)
{
    static uint8_t ring[1u << 23];
    static uint32_t next;
    const uint32_t bytes = program->ScratchBytesPerWave;

    Gcn2SemInit(vm, program->Code, program->CodeDwords, exec);
    if (!bytes)
        return;
    if (next + bytes > sizeof(ring))
        next = 0u;
    memset(ring + next, 0xa5, bytes);
    Gcn2SemSetScratch(vm, ring + next, bytes, 1024u + next, scratch_wave_sgpr(program),
                      program->Stage == PS4_GCN_STAGE_GS ? 8u : 0u,
                      program->Stage == PS4_GCN_STAGE_PS || program->Stage == PS4_GCN_STAGE_GS ||
                      program->Stage == PS4_GCN_STAGE_HS ? PS4_3D_PS_TBL_SCRATCH :
                      program->Stage == PS4_GCN_STAGE_CS ? PS4_3D_CS_TBL_SCRATCH : PS4_3D_VS_TBL_SCRATCH);
    next += bytes;
}
