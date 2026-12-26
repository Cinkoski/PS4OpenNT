/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "sm1_gcn.h"
#include "d3d9_shader_tokens.h"

#include <stdio.h>
#include <string.h>

#define SM_DEST(Type, Index) \
    ((((uint32_t)(Type) & 7u) << 28) | \
     (((uint32_t)(Type) & 0x18u) << 8) | \
     0x000f0000u | (Index))
#define SM_SRC(Type, Index) \
    ((((uint32_t)(Type) & 7u) << 28) | \
     (((uint32_t)(Type) & 0x18u) << 8) | \
     0x00e40000u | (Index))
#define SM_DEST_MASK(Type, Index, Mask) \
    ((((uint32_t)(Type) & 7u) << 28) | \
     (((uint32_t)(Type) & 0x18u) << 8) | \
     ((uint32_t)(Mask) << 16) | (Index))
#define SM_INST(Op, Count) \
    ((uint32_t)(Op) | (((uint32_t)(Count) - 1u) << 24))

#define CHECK(Condition) \
    do { if (!(Condition)) { \
        fprintf(stderr, "failed: %s at line %d\n", #Condition, __LINE__); \
        return 1; \
    } } while (0)

int main(void)
{
    static const uint32_t Vs[] =
    {
        0xfffe0101u,
        SM_INST(D3DSIO_MOV, 3u),
        SM_DEST(D3DSPR_RASTOUT, 0),
        SM_SRC(D3DSPR_INPUT, 0),
        0x0000ffffu
    };
    static const uint32_t Ps[] =
    {
        0xffff0101u,
        SM_INST(D3DSIO_MOV, 3u),
        SM_DEST(D3DSPR_COLOROUT, 0),
        SM_SRC(D3DSPR_INPUT, 0),
        0x0000ffffu
    };
    static const uint32_t FixedVs[] =
    {
        0xfffe0200u,
        SM_INST(D3DSIO_DP4, 4u),
        SM_DEST_MASK(D3DSPR_RASTOUT, 0, 1u),
        SM_SRC(D3DSPR_INPUT, 0), SM_SRC(D3DSPR_CONST, 0),
        SM_INST(D3DSIO_DP4, 4u),
        SM_DEST_MASK(D3DSPR_RASTOUT, 0, 2u),
        SM_SRC(D3DSPR_INPUT, 0), SM_SRC(D3DSPR_CONST, 1),
        SM_INST(D3DSIO_DP4, 4u),
        SM_DEST_MASK(D3DSPR_RASTOUT, 0, 4u),
        SM_SRC(D3DSPR_INPUT, 0), SM_SRC(D3DSPR_CONST, 2),
        SM_INST(D3DSIO_DP4, 4u),
        SM_DEST_MASK(D3DSPR_RASTOUT, 0, 8u),
        SM_SRC(D3DSPR_INPUT, 0), SM_SRC(D3DSPR_CONST, 3),
        SM_INST(D3DSIO_MOV, 3u),
        SM_DEST(D3DSPR_ATTROUT, 0), SM_SRC(D3DSPR_INPUT, 1),
        SM_INST(D3DSIO_MOV, 3u),
        SM_DEST(D3DSPR_TEXCRDOUT, 0), SM_SRC(D3DSPR_INPUT, 3),
        0x0000ffffu
    };
    static const uint32_t FixedPs[] =
    {
        0xffff0200u,
        SM_INST(D3DSIO_TEX, 4u),
        SM_DEST(D3DSPR_TEMP, 0),
        SM_SRC(D3DSPR_INPUT, 1),
        SM_SRC(D3DSPR_SAMPLER, 0),
        SM_INST(D3DSIO_MUL, 4u),
        SM_DEST(D3DSPR_COLOROUT, 0),
        SM_SRC(D3DSPR_TEMP, 0),
        SM_SRC(D3DSPR_INPUT, 0),
        0x0000ffffu
    };
    static const PS4_GCN_INPUT_ELEMENT Input[] =
    {
        {0u, 0u, 6u, 0u, 0u, 0u}
    };
    static const PS4_GCN_INPUT_ELEMENT FixedInput[] =
    {
        {0u,  0u, 6u, 0u, 0u, 0u},
        {0u, 16u, 2u, 1u, 0u, 0u},
        {0u, 32u, 2u, 3u, 0u, 0u},
    };
    PS4D3D9_SHADER_PLAN Plan = {0};
    PS4_GCN_PROGRAM VsProgram = {0}, PsProgram = {0};
    uint32_t Invalid[sizeof(Vs) / sizeof(Vs[0])];
    uint32_t Relative = Vs[3] | D3DSHADER_ADDRESSMODE_MASK;

    CHECK(Ps4D3d9PlanSmShader(Vs, 5u, &Plan) == 0);
    CHECK(Plan.Stage == PS4_GCN_STAGE_VS);
    CHECK(Plan.Major == 1 && Plan.Minor == 1);
    CHECK(Plan.InputMask == 1u && Plan.OutputMask == 1u);
    CHECK(Ps4D3d9CompileSmShader(
        Vs, 5u, Input, 1u, &VsProgram) == 0);
    CHECK(VsProgram.Code != NULL && VsProgram.CodeBytes != 0);
    CHECK(VsProgram.PgmRsrc1 != 0 && VsProgram.ParamCount == 0u);

    CHECK(Ps4D3d9PlanSmShader(Ps, 5u, &Plan) == 0);
    CHECK(Plan.Stage == PS4_GCN_STAGE_PS);
    CHECK(Ps4D3d9CompileSmShader(
        Ps, 5u, NULL, 0u, &PsProgram) == 0);
    CHECK(PsProgram.Code != NULL && PsProgram.CodeBytes != 0);
    Ps4D3d9FreeProgram(&VsProgram);
    CHECK(Ps4D3d9CompileSmShader(
        FixedVs, sizeof(FixedVs) / sizeof(FixedVs[0]),
        FixedInput, sizeof(FixedInput) / sizeof(FixedInput[0]),
        &VsProgram) == 0);
    CHECK(VsProgram.ParamCount == 2u);
    Ps4D3d9FreeProgram(&VsProgram);
    Ps4D3d9FreeProgram(&PsProgram);
    CHECK(Ps4D3d9CompileSmShader(
        FixedPs, sizeof(FixedPs) / sizeof(FixedPs[0]),
        NULL, 0u, &PsProgram) == 0);

    memcpy(Invalid, Vs, sizeof(Vs));
    Invalid[0] = 0xfffe0400u;
    CHECK(Ps4D3d9PlanSmShader(
        Invalid, sizeof(Invalid) / sizeof(Invalid[0]), &Plan) != 0);
    memcpy(Invalid, Vs, sizeof(Vs));
    Invalid[3] = Relative;
    CHECK(Ps4D3d9PlanSmShader(
        Invalid, sizeof(Invalid) / sizeof(Invalid[0]), &Plan) != 0);
    Ps4D3d9FreeProgram(&PsProgram);
    return 0;
}
