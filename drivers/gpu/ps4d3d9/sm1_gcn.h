/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D9 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Direct3D 9 Shader Model 1-3 to AMD GCN 1.1 compiler API
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include "../ps4d3d11/dxbc_gcn.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PS4D3D9_MAX_SHADER_DWORDS 0x4000u

typedef struct _PS4D3D9_SHADER_PLAN
{
    PS4_GCN_STAGE Stage;
    uint32_t Major;
    uint32_t Minor;
    uint32_t Dwords;
    uint32_t TempCount;
    uint32_t InputMask;
    uint32_t OutputMask;
    uint32_t TextureMask;
} PS4D3D9_SHADER_PLAN;

int Ps4D3d9PlanSmShader(
    const uint32_t *Tokens,
    uint32_t Dwords,
    PS4D3D9_SHADER_PLAN *Out);

int Ps4D3d9CompileSmShader(
    const uint32_t *Tokens,
    uint32_t Dwords,
    const PS4_GCN_INPUT_ELEMENT *Inputs,
    uint32_t InputCount,
    PS4_GCN_PROGRAM *Out);

void Ps4D3d9FreeProgram(PS4_GCN_PROGRAM *Program);

#ifdef __cplusplus
}
#endif
