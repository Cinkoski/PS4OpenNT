/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Run compiled LS, HS and DS programs on the registers and tables of a WDDM draw
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#include "dxbc_gcn.h"
#include "gcn2-semantic-vm.h"
#include "tess-resources-vm.h"

#include <stdio.h>
#include <string.h>

#include "test_tess_pipeline_shex.h"
#include "test_tess_resources_shex.h"

#define DWORDS(shex) (sizeof(shex) / sizeof((shex)[0]))

enum { PATCH_POINTS = 4 };

static PS4_GCN_TESS_LAYOUT Layout;
static PS4_GCN_PROGRAM Programs[2];

int
TessResourcesCompile(int volumes, TESS_RESOURCES_STAGE stages[2], uint32_t *lds_bytes, uint32_t *offchip_bytes)
{
    const uint32_t *hs_code = volumes ? tess_volumes_hs_shex : tess_resources_hs_shex;
    const uint32_t *ds_code = volumes ? tess_volumes_ds_shex : tess_resources_ds_shex;
    const uint32_t hs_dwords = volumes ? DWORDS(tess_volumes_hs_shex) : DWORDS(tess_resources_hs_shex);
    const uint32_t ds_dwords = volumes ? DWORDS(tess_volumes_ds_shex) : DWORDS(tess_resources_ds_shex);
    PS4_GCN_ADVANCED_STAGE_INFO hs, ds;
    uint32_t i;

    for (i = 0u; i < 2u; ++i)
        Ps4GcnFreeProgram(&Programs[i]);
    if (Ps4GcnReadAdvancedStageInfo(hs_code, hs_dwords, &hs) ||
        Ps4GcnReadAdvancedStageInfo(ds_code, ds_dwords, &ds) ||
        Ps4GcnPlanTessLayout(&hs, &ds, &Layout) ||
        Ps4GcnCompileDxbcHs(hs_code, hs_dwords, &Layout, &Programs[0]) ||
        Ps4GcnCompileDxbcDs(ds_code, ds_dwords, NULL, 0u, 0u, 0u, &Layout, &Programs[1]) ||
        Programs[0].UsesVolumeMipLoads != (uint32_t)volumes || Programs[1].UsesVolumeMipLoads != (uint32_t)volumes)
    {
        fprintf(stderr, "compile: %s%s\n", Programs[0].ErrorMsg, Programs[1].ErrorMsg);
        return -1;
    }
    for (i = 0u; i < 2u; ++i)
    {
        stages[i].Rsrc1 = Programs[i].PgmRsrc1;
        stages[i].Rsrc2 = Programs[i].PgmRsrc2;
        stages[i].Bytes = Programs[i].CodeBytes;
        memcpy(stages[i].Cbs, Programs[i].CbSlots, sizeof(stages[i].Cbs));
        memcpy(stages[i].Srvs, Programs[i].SrvSlots, sizeof(stages[i].Srvs));
        memcpy(stages[i].Samplers, Programs[i].SamplerSlots, sizeof(stages[i].Samplers));
    }
    *lds_bytes = Layout.LdsBytesPerPatch;
    *offchip_bytes = Layout.OffchipBytesPerPatch;
    return 0;
}

static int
start(GCN2_SEM_VM *vm, const PS4_GCN_PROGRAM *program, const uint32_t *user_data, const TESS_RESOURCES_MEMORY *memory,
      uint32_t count, uint32_t lanes)
{
    uint32_t i;

    Gcn2SemInit(vm, program->Code, program->CodeDwords, lanes == 64u ? UINT64_MAX : (UINT64_C(1) << lanes) - 1u);
    Gcn2SemSetSgprs(vm, 0u, user_data, 16u);
    for (i = 0u; i < count; ++i)
        if (Gcn2SemMapMemory(vm, memory[i].Mc, memory[i].Cpu, memory[i].Bytes, 1))
            return -1;
    return 0;
}

static int
load_offchip(const uint32_t *user_data, const TESS_RESOURCES_MEMORY *memory, uint32_t count, uint32_t offset,
             float value[4])
{
    const uint64_t address = (user_data[6] | (uint64_t)(user_data[7] & 0xffffu) << 32) + offset;
    uint32_t i;

    for (i = 0u; i < count; ++i)
        if (address >= memory[i].Mc && address + 16u <= memory[i].Mc + memory[i].Bytes)
        {
            memcpy(value, (const uint8_t *)memory[i].Cpu + (address - memory[i].Mc), 16u);
            return 0;
        }
    return -1;
}

/* One patch. The system SGPRs behind the 16 user SGPRs are those that the console showed. */
int
TessResourcesRun(const uint32_t *hs_user, const uint32_t *ds_user, const TESS_RESOURCES_MEMORY *memory, uint32_t count,
                 uint32_t ring_offset, TESS_RESOURCES_OUTPUT *output)
{
    static GCN2_SEM_VM vm;
    const uint32_t patches = hs_user[14];
    const uint32_t constants = patches * PATCH_POINTS * Layout.PointBytes;
    uint32_t i, r, slot;

    if (start(&vm, &Programs[0], hs_user, memory, count, PATCH_POINTS))
        return -1;
    vm.Sgprs[16] = ring_offset;
    vm.Sgprs[17] = 0u;
    for (i = 0u; i < PATCH_POINTS; ++i)
        Gcn2SemSetLaneVgpr(&vm, 1u, i, i << 8);
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "HS: %s\n", Gcn2SemError(&vm));
        return -1;
    }
    /* o0..o27 are the results; the constants follow the points of the whole group. */
    for (r = 0u; r < TESS_RESOURCES_RESULTS; ++r)
        if (Layout.PointMask[r] == 0xfu &&
            load_offchip(hs_user, memory, count, ring_offset + 3u * Layout.PointBytes + Layout.PointSlot[r] * 16u,
                         output->Data[0][r]))
            return -1;
    for (r = 0u; r < PS4_GCN_PATCH_CONSTANT_REGISTERS; ++r)
        if (Layout.PatchMask[r] == 0xfu &&
            load_offchip(hs_user, memory, count, ring_offset + constants + Layout.PatchSlot[r] * 16u, output->Table))
            return -1;
    {
        const uint64_t factors = hs_user[10] | (uint64_t)(hs_user[11] & 0xffffu) << 32;
        const uint64_t ring = hs_user[6] | (uint64_t)(hs_user[7] & 0xffffu) << 32;
        float value[4];

        /* The control word of the group, then four edges and two inner factors. */
        if (load_offchip(hs_user, memory, count, (uint32_t)(factors - ring) + 4u, value))
            return -1;
        output->Edge = value[0];
        if (load_offchip(hs_user, memory, count, (uint32_t)(factors - ring) + 20u, value))
            return -1;
        output->Inside = value[0];
    }

    if (start(&vm, &Programs[1], ds_user, memory, count, 1u))
        return -1;
    vm.Sgprs[16] = 0xdeadu;
    vm.Sgprs[17] = ring_offset;
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "DS: %s\n", Gcn2SemError(&vm));
        return -1;
    }
    memcpy(output->Position, vm.Exports[12][0], sizeof(output->Position));
    for (slot = 0u; slot < Programs[1].ParamCount; ++slot)
        if (Programs[1].ParamRegMap[slot] < TESS_RESOURCES_RESULTS)
            memcpy(output->Data[1][Programs[1].ParamRegMap[slot]], vm.Exports[32u + slot][0], 16u);
    return 0;
}

static PS4_GCN_TESS_LAYOUT DrawLayout;
static PS4_GCN_PROGRAM DrawLs;

int
TessDrawCompile(TESS_RESOURCES_STAGE *ls, uint32_t *lds_bytes)
{
    static const PS4_GCN_INPUT_ELEMENT elements[] = {
        {.InputSlot = 0u, .DxgiFormat = 16u /* R32G32_FLOAT */, .InputRegister = 0u},
        {.InputSlot = 1u, .DxgiFormat = 16u, .InputRegister = 1u, .InputSlotClass = 1u, .InstanceStepRate = 1u},
        {.InputSlot = 2u, .DxgiFormat = 16u, .InputRegister = 2u, .InputSlotClass = 1u, .InstanceStepRate = 2u},
    };
    PS4_GCN_ADVANCED_STAGE_INFO hs, ds;

    if (Ps4GcnReadAdvancedStageInfo(pipe_line_hs_shex, DWORDS(pipe_line_hs_shex), &hs) ||
        Ps4GcnReadAdvancedStageInfo(pipe_line_ds_shex, DWORDS(pipe_line_ds_shex), &ds) ||
        Ps4GcnPlanTessLayout(&hs, &ds, &DrawLayout) || DrawLayout.InputControlPoints != TESS_DRAW_POINTS ||
        DrawLayout.Ls.VertexBytes != sizeof(((TESS_DRAW_VERTEX *)0)->Outputs) ||
        Ps4GcnCompileDxbcLs(pipe_draw_vs_shex, DWORDS(pipe_draw_vs_shex), elements, DWORDS(elements), &DrawLayout.Ls,
                            &DrawLs))
    {
        fprintf(stderr, "compile: %s\n", DrawLs.ErrorMsg);
        return -1;
    }
    ls->Rsrc1 = DrawLs.PgmRsrc1;
    ls->Rsrc2 = DrawLs.PgmRsrc2;
    ls->Bytes = DrawLs.CodeBytes;
    *lds_bytes = DrawLayout.LdsBytesPerPatch;
    return 0;
}

int
TessDrawRun(const uint32_t *ls_user, const TESS_RESOURCES_MEMORY *memory, uint32_t count, TESS_DRAW_VERTEX *vertices,
            uint32_t vertex_count)
{
    static GCN2_SEM_VM vm;
    uint32_t i;

    if (vertex_count > TESS_DRAW_LANES || start(&vm, &DrawLs, ls_user, memory, count, vertex_count))
        return -1;
    for (i = 0u; i < vertex_count; ++i)
    {
        Gcn2SemSetLaneVgpr(&vm, 0u, i, vertices[i].VertexId);
        Gcn2SemSetLaneVgpr(&vm, 1u, i, i);
        Gcn2SemSetLaneVgpr(&vm, 2u, i, 0xdeadu); /* InstanceID / StepRate0, which no program reads. */
        Gcn2SemSetLaneVgpr(&vm, 3u, i, vertices[i].InstanceId);
    }
    if (Gcn2SemRun(&vm))
    {
        fprintf(stderr, "LS: %s\n", Gcn2SemError(&vm));
        return -1;
    }
    for (i = 0u; i < vertex_count; ++i)
        memcpy(vertices[i].Outputs, vm.Lds + i * sizeof(vertices[i].Outputs), sizeof(vertices[i].Outputs));
    return 0;
}
