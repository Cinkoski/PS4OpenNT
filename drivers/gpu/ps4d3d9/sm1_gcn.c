/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D9 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Direct3D 9 Shader Model 1-3 to AMD GCN 1.1 lowering
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "sm1_gcn.h"
#include "d3d9_shader_tokens.h"

#ifdef _WIN32
#include <windows.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PS4_SM_MAX_DWORDS       PS4D3D9_MAX_SHADER_DWORDS
#define PS4_SM_MAX_TEMPS        32u
#define PS4_SM_MAX_REGISTERS    32u
#define SM4_RT_TEMP             0x00u
#define SM4_RT_INPUT            0x01u
#define SM4_RT_OUTPUT           0x02u
#define SM4_RT_IMMEDIATE        0x04u
#define SM4_RT_SAMPLER          0x06u
#define SM4_RT_RESOURCE         0x07u
#define SM4_RT_CONSTANT_BUFFER  0x08u
#define SM4_RT_DEPTHOUT         0x0Cu

#define SM4_OP_ADD              0x00u
#define SM4_OP_DP3              0x10u
#define SM4_OP_DP4              0x11u
#define SM4_OP_GE               0x1Du
#define SM4_OP_EXP              0x19u
#define SM4_OP_FRC              0x1Au
#define SM4_OP_LOG              0x2Fu
#define SM4_OP_LT               0x31u
#define SM4_OP_MAD              0x32u
#define SM4_OP_MIN              0x33u
#define SM4_OP_MAX              0x34u
#define SM4_OP_MOV              0x36u
#define SM4_OP_MUL              0x38u
#define SM4_OP_RET              0x3Eu
#define SM4_OP_SAMPLE           0x45u
#define SM4_OP_DCL_RESOURCE     0x58u
#define SM4_OP_DCL_CONSTANT_BUFFER 0x59u
#define SM4_OP_DCL_SAMPLER       0x5Au
#define SM4_OP_DCL_INPUT        0x5Fu
#define SM4_OP_DCL_INPUT_PS     0x62u
#define SM4_OP_DCL_OUTPUT       0x65u
#define SM4_OP_DCL_OUTPUT_SIV   0x67u
#define SM4_OP_DCL_TEMPS        0x68u
#define SM4_OP_RCP              0x81u

#define PS4_SM_ERROR(Output, Message) \
    do { snprintf((Output)->ErrorMsg, sizeof((Output)->ErrorMsg), "%s", (Message)); return -1; } while (0)

typedef struct _SM4_BUILDER
{
    uint32_t *Data;
    uint32_t Capacity;
    uint32_t Length;
    int Failed;
} SM4_BUILDER;

typedef struct _SM_REGISTER
{
    uint32_t Type;
    uint32_t Index;
    uint32_t Mask;
    uint32_t Swizzle;
    uint32_t Modifier;
    uint32_t Relative;
} SM_REGISTER;

static uint32_t
Ps4SmRegType(uint32_t Token)
{
    return ((Token & D3DSP_REGTYPE_MASK) >> D3DSP_REGTYPE_SHIFT) |
           ((Token & D3DSP_REGTYPE_MASK2) >> D3DSP_REGTYPE_SHIFT2);
}

static uint32_t
Ps4SmInstructionLength(const uint32_t *Token, uint32_t Remaining)
{
    uint32_t Op = *Token & D3DSI_OPCODE_MASK;
    uint32_t Length;

    if (Op == D3DSIO_COMMENT)
    {
        Length = 1u + ((*Token & D3DSI_COMMENTSIZE_MASK) >> D3DSI_COMMENTSIZE_SHIFT);
        return Length <= Remaining ? Length : 0;
    }
    if (Op == D3DSIO_END)
        return 1;
    Length = ((*Token & D3DSI_INSTLENGTH_MASK) >>
              D3DSI_INSTLENGTH_SHIFT) + 1u;
    return Length != 0 && Length <= Remaining ? Length : 0;
}

static SM_REGISTER
Ps4SmDecodeRegister(uint32_t Token)
{
    SM_REGISTER Reg = {0};

    Reg.Type = Ps4SmRegType(Token);
    Reg.Index = Token & D3DSP_REGNUM_MASK;
    Reg.Mask = (Token & D3DSP_WRITEMASK_ALL) >> 16;
    if (!Reg.Mask)
        Reg.Mask = 0xfu;
    Reg.Swizzle = (Token & D3DSP_SWIZZLE_MASK) >> D3DVS_SWIZZLE_SHIFT;
    Reg.Modifier = (Token & D3DSP_SRCMOD_MASK) >> D3DSP_SRCMOD_SHIFT;
    Reg.Relative = (Token & D3DSHADER_ADDRESSMODE_MASK) != 0;
    return Reg;
}

static int
Ps4SmEnsureEnd(
    const uint32_t *Tokens,
    uint32_t Dwords,
    uint32_t *End)
{
    uint32_t Pos = 1, Length;

    if (Dwords < 2u || Dwords > PS4_SM_MAX_DWORDS)
        return 0;
    while (Pos < Dwords)
    {
        Length = Ps4SmInstructionLength(&Tokens[Pos], Dwords - Pos);
        if (!Length)
            return 0;
        if ((Tokens[Pos] & D3DSI_OPCODE_MASK) == D3DSIO_END)
        {
            *End = Pos + 1u;
            return 1;
        }
        Pos += Length;
    }
    return 0;
}

int
Ps4D3d9PlanSmShader(
    const uint32_t *Tokens,
    uint32_t Dwords,
    PS4D3D9_SHADER_PLAN *Out)
{
    PS4D3D9_SHADER_PLAN Plan = {0};
    uint32_t End, Pos, Length, Op, ParameterCount, i;

    if (Out == NULL || Tokens == NULL)
        return -1;
    if (Dwords == 0)
        Dwords = PS4_SM_MAX_DWORDS;
    if (!Ps4SmEnsureEnd(Tokens, Dwords, &End))
        return -1;

    if ((Tokens[0] & 0xffff0000u) == 0xfffe0000u)
        Plan.Stage = PS4_GCN_STAGE_VS;
    else if ((Tokens[0] & 0xffff0000u) == 0xffff0000u)
        Plan.Stage = PS4_GCN_STAGE_PS;
    else
        return -1;
    Plan.Major = D3DSHADER_VERSION_MAJOR(Tokens[0]);
    Plan.Minor = D3DSHADER_VERSION_MINOR(Tokens[0]);
    Plan.Dwords = End;
    if (Plan.Major < 1u || Plan.Major > 3u)
        return -1;

    for (Pos = 1; Pos < End;)
    {
        Op = Tokens[Pos] & D3DSI_OPCODE_MASK;
        Length = Ps4SmInstructionLength(&Tokens[Pos], End - Pos);
        if (!Length)
            return -1;
        if (Op == D3DSIO_COMMENT || Op == D3DSIO_DEF ||
            Op == D3DSIO_DEFB || Op == D3DSIO_DEFI || Op == D3DSIO_END)
        {
            Pos += Length;
            continue;
        }
        if (Op == D3DSIO_DCL)
        {
            if (Length != 3u)
                return -1;
            Pos += Length;
            continue;
        }
        if ((Op >= D3DSIO_CALL && Op < D3DSIO_DCL) ||
            (Op >= D3DSIO_POW && Op < D3DSIO_TEXCOORD &&
             Op != D3DSIO_ABS) ||
            Op == D3DSIO_PHASE)
            return -1;

        ParameterCount = Length - 1u;
        for (i = 0; i < ParameterCount; ++i)
        {
            uint32_t Token = Tokens[Pos + 1u + i];
            SM_REGISTER Reg = Ps4SmDecodeRegister(Token);

            if (Reg.Relative)
                return -1;
            if (Reg.Type == D3DSPR_TEMP)
            {
                if (Reg.Index >= PS4_SM_MAX_TEMPS)
                    return -1;
                if (Reg.Index >= Plan.TempCount)
                    Plan.TempCount = Reg.Index + 1u;
            }
            else if (Reg.Type == D3DSPR_INPUT)
            {
                if (Reg.Index >= PS4_SM_MAX_REGISTERS)
                    return -1;
                Plan.InputMask |= 1u << Reg.Index;
            }
            else if (Reg.Type == D3DSPR_OUTPUT ||
                     Reg.Type == D3DSPR_COLOROUT ||
                     Reg.Type == D3DSPR_DEPTHOUT ||
                     Reg.Type == D3DSPR_RASTOUT ||
                     Reg.Type == D3DSPR_ATTROUT ||
                     Reg.Type == D3DSPR_TEXCRDOUT)
            {
                uint32_t RawIndex = Reg.Index;
                if (Reg.Type == D3DSPR_ATTROUT)
                    RawIndex = 3u + Reg.Index;
                else if (Reg.Type == D3DSPR_TEXCRDOUT && Plan.Stage == PS4_GCN_STAGE_VS)
                    RawIndex = 5u + Reg.Index;
                if (RawIndex >= 16u)
                    return -1;
                Plan.OutputMask |= 1u << RawIndex;
            }
            else if (Reg.Type == D3DSPR_SAMPLER)
            {
                if (Reg.Index >= PS4_SM_MAX_REGISTERS)
                    return -1;
                Plan.TextureMask |= 1u << Reg.Index;
            }
            else if (Reg.Type == D3DSPR_TEXTURE)
            {
                if (Plan.Stage != PS4_GCN_STAGE_PS || (i != 0 && Reg.Index >= PS4_SM_MAX_REGISTERS))
                    return -1;
                if (i != 0)
                    Plan.InputMask |= 1u << Reg.Index;
            }
            else if (Reg.Type != D3DSPR_CONST)
            {
                return -1;
            }
        }
        Pos += Length;
    }

    *Out = Plan;
    return 0;
}

static void
Ps4SmSetError(PS4_GCN_PROGRAM *Out, const char *Message)
{
    snprintf(Out->ErrorMsg, sizeof(Out->ErrorMsg), "%s", Message);
}

static void
Ps4SmPush(SM4_BUILDER *Builder, uint32_t Token)
{
    if (!Builder->Failed)
    {
        if (Builder->Length >= Builder->Capacity)
            Builder->Failed = 1;
        else
            Builder->Data[Builder->Length++] = Token;
    }
}

static uint32_t
Ps4SmBegin(SM4_BUILDER *Builder, uint32_t Opcode)
{
    uint32_t Offset = Builder->Length;
    Ps4SmPush(Builder, Opcode);
    return Offset;
}

static void
Ps4SmEnd(SM4_BUILDER *Builder, uint32_t Offset)
{
    if (!Builder->Failed)
    {
        uint32_t Length = Builder->Length - Offset;
        Builder->Data[Offset] =
            (Builder->Data[Offset] & 0x80ffffffu) |
            ((Length & 0x7fu) << 24);
    }
}

static void
Ps4SmOperandCommon(
    SM4_BUILDER *Builder,
    uint32_t Type,
    uint32_t Index,
    uint32_t Selection,
    int Destination,
    int Extended,
    uint32_t Modifier)
{
    uint32_t Token =
        2u | (Destination ? 0u : 4u) |
        ((Selection & (Destination ? 0xfu : 0xffu)) << 4) |
        (Type << 12) | (1u << 20);

    if (Extended)
        Token |= 0x80000000u;
    Ps4SmPush(Builder, Token);
    if (Extended)
        Ps4SmPush(Builder, 1u | (Modifier << 6));
    Ps4SmPush(Builder, Index);
}

static int
Ps4SmMapDestination(
    const PS4D3D9_SHADER_PLAN *Plan,
    const SM_REGISTER *Reg,
    uint32_t *Type,
    uint32_t *Index,
    PS4_GCN_PROGRAM *Out)
{
    switch (Reg->Type)
    {
        case D3DSPR_TEMP:
            *Type = SM4_RT_TEMP;
            *Index = Reg->Index;
            break;
        case D3DSPR_TEXTURE:
            if (Plan->Stage != PS4_GCN_STAGE_PS || Reg->Index >= 16u)
                break;
            *Type = SM4_RT_TEMP;
            *Index = 16u + Reg->Index;
            break;
        case D3DSPR_RASTOUT:
            if (Plan->Stage != PS4_GCN_STAGE_VS || Reg->Index >= 3u)
                break;
            *Type = SM4_RT_OUTPUT;
            *Index = Reg->Index;
            break;
        case D3DSPR_ATTROUT:
            if (Plan->Stage != PS4_GCN_STAGE_VS || Reg->Index >= 2u)
                break;
            *Type = SM4_RT_OUTPUT;
            *Index = 3u + Reg->Index;
            break;
        case D3DSPR_TEXCRDOUT:
            if (Reg->Index >= 8u)
                break;
            *Type = SM4_RT_OUTPUT;
            *Index = Plan->Stage == PS4_GCN_STAGE_VS ? 5u + Reg->Index : Reg->Index;
            break;
        case D3DSPR_COLOROUT:
            if (Plan->Stage != PS4_GCN_STAGE_PS || Reg->Index >= 4u)
                break;
            *Type = SM4_RT_OUTPUT;
            *Index = Reg->Index;
            break;
        case D3DSPR_DEPTHOUT:
            if (Plan->Stage != PS4_GCN_STAGE_PS)
                break;
            *Type = SM4_RT_DEPTHOUT;
            *Index = 0;
            break;
        default:
            return 0;
    }
    if (*Type == 0xffffffffu)
        return 0;
    (void)Out;
    return 1;
}

static int
Ps4SmEmitDestination(
    SM4_BUILDER *Builder,
    const PS4D3D9_SHADER_PLAN *Plan,
    uint32_t Token,
    PS4_GCN_PROGRAM *Out)
{
    SM_REGISTER Reg = Ps4SmDecodeRegister(Token);
    uint32_t Type = 0xffffffffu, Index = 0;

    if (Reg.Relative || !Ps4SmMapDestination(Plan, &Reg, &Type, &Index, Out))
    {
        Ps4SmSetError(Out, "Unsupported D3D9 shader destination register");
        return -1;
    }
    Ps4SmOperandCommon(Builder, Type, Index, Reg.Mask, 1, 0, 0);
    return 0;
}

static int
Ps4SmEmitSource(
    SM4_BUILDER *Builder,
    const PS4D3D9_SHADER_PLAN *Plan,
    uint32_t Token,
    PS4_GCN_PROGRAM *Out)
{
    SM_REGISTER Reg = Ps4SmDecodeRegister(Token);
    uint32_t Type, Index, Modifier = 0;
    int Extended = 0;

    if (Reg.Relative)
    {
        Ps4SmSetError(Out, "Relative-address D3D9 shader operands are unsupported");
        return -1;
    }
    switch (Reg.Modifier)
    {
        case 0:
            break;
        case 1:
            Extended = 1;
            Modifier = 1;
            break;
        case 11:
            Extended = 1;
            Modifier = 2;
            break;
        case 12:
            Extended = 1;
            Modifier = 3;
            break;
        default:
            Ps4SmSetError(Out, "Unsupported D3D9 shader source modifier");
            return -1;
    }

    switch (Reg.Type)
    {
        case D3DSPR_TEMP:
            Type = SM4_RT_TEMP;
            Index = Reg.Index;
            break;
        case D3DSPR_INPUT:
            Type = SM4_RT_INPUT;
            Index = Reg.Index;
            break;
        case D3DSPR_TEXTURE:
            if (Plan->Stage != PS4_GCN_STAGE_PS)
            {
                Ps4SmSetError(Out, "Texture register used by a vertex shader");
                return -1;
            }
            Type = SM4_RT_INPUT;
            Index = Reg.Index;
            break;
        case D3DSPR_CONST:
            if (Reg.Index >= 256u)
            {
                Ps4SmSetError(Out, "D3D9 constant register is out of range");
                return -1;
            }
            {
                uint32_t Token =
                    2u | (1u << 2) | (Reg.Swizzle << 4) |
                    (SM4_RT_CONSTANT_BUFFER << 12) | (2u << 20);
                if (Extended)
                    Token |= 0x80000000u;
                Ps4SmPush(Builder, Token);
                if (Extended)
                    Ps4SmPush(Builder, 1u | (Modifier << 6));
                Ps4SmPush(Builder, 0);
                Ps4SmPush(Builder, Reg.Index);
            }
            return 0;
        default:
            Ps4SmSetError(Out, "Unsupported D3D9 shader source register");
            return -1;
    }
    Ps4SmOperandCommon(Builder, Type, Index, Reg.Swizzle, 0, Extended, Modifier);
    return 0;
}

static void
Ps4SmEmitResource(SM4_BUILDER *Builder, uint32_t Type, uint32_t Index, int HasSwizzle)
{
    uint32_t Token =
        (HasSwizzle ? 2u | (1u << 2) | (0xe4u << 4) : 0u) |
        (Type << 12) | (1u << 20);
    Ps4SmPush(Builder, Token);
    Ps4SmPush(Builder, Index);
}

static int
Ps4SmEmitDeclarations(
    SM4_BUILDER *Builder,
    const PS4D3D9_SHADER_PLAN *Plan,
    PS4_GCN_PROGRAM *Out)
{
    uint32_t Reg, Offset;

    if (Plan->Major >= 2u)
    {
        Offset = Ps4SmBegin(Builder, SM4_OP_DCL_CONSTANT_BUFFER);
        Ps4SmPush(Builder, 2u | (SM4_RT_CONSTANT_BUFFER << 12) | (2u << 20));
        Ps4SmPush(Builder, 0);
        Ps4SmPush(Builder, 256);
        Ps4SmEnd(Builder, Offset);
    }
    for (Reg = 0; Reg < PS4_SM_MAX_REGISTERS; ++Reg)
    {
        if ((Plan->InputMask & (1u << Reg)) == 0)
            continue;
        Offset = Ps4SmBegin(Builder,
            Plan->Stage == PS4_GCN_STAGE_PS ? SM4_OP_DCL_INPUT_PS : SM4_OP_DCL_INPUT);
        Ps4SmOperandCommon(Builder, SM4_RT_INPUT, Reg, 0xfu, 1, 0, 0);
        Ps4SmEnd(Builder, Offset);
    }
    for (Reg = 0; Reg < 16u; ++Reg)
    {
        uint32_t RawReg = Reg;
        if ((Plan->OutputMask & (1u << Reg)) == 0)
            continue;
        if (Plan->Stage == PS4_GCN_STAGE_VS && Reg == 0)
        {
            Offset = Ps4SmBegin(Builder, SM4_OP_DCL_OUTPUT_SIV);
            Ps4SmOperandCommon(Builder, SM4_RT_OUTPUT, RawReg, 0xfu, 1, 0, 0);
            Ps4SmPush(Builder, PS4_SV_POSITION);
        }
        else
        {
            Offset = Ps4SmBegin(Builder, SM4_OP_DCL_OUTPUT);
            Ps4SmOperandCommon(Builder, SM4_RT_OUTPUT, RawReg, 0xfu, 1, 0, 0);
        }
        Ps4SmEnd(Builder, Offset);
    }
    if (Plan->TempCount != 0)
    {
        Offset = Ps4SmBegin(Builder, SM4_OP_DCL_TEMPS);
        Ps4SmPush(Builder, Plan->TempCount + 16u);
        Ps4SmEnd(Builder, Offset);
    }
    for (Reg = 0; Reg < PS4_SM_MAX_REGISTERS; ++Reg)
    {
        if ((Plan->TextureMask & (1u << Reg)) == 0)
            continue;
        Offset = Ps4SmBegin(Builder, SM4_OP_DCL_SAMPLER);
        Ps4SmEmitResource(Builder, SM4_RT_SAMPLER, Reg, 0);
        Ps4SmEnd(Builder, Offset);
        Offset = Ps4SmBegin(Builder, SM4_OP_DCL_RESOURCE | (3u << 11));
        Ps4SmEmitResource(Builder, SM4_RT_RESOURCE, Reg, 0);
        Ps4SmPush(Builder, 0x5555u);
        Ps4SmEnd(Builder, Offset);
    }
    if (Builder->Failed)
    {
        Ps4SmSetError(Out, "Translated D3D9 shader declaration stream is too large");
        return -1;
    }
    return 0;
}

static int
Ps4SmTranslateInstruction(
    SM4_BUILDER *Builder,
    const PS4D3D9_SHADER_PLAN *Plan,
    uint32_t Op,
    const uint32_t *Params,
    uint32_t Count,
    PS4_GCN_PROGRAM *Out)
{
    uint32_t RawOp, Offset, DstMod;
    int Binary = 0;

    if (Op == D3DSIO_NOP || Op == D3DSIO_COMMENT || Op == D3DSIO_DCL)
        return 0;

    DstMod = (Params[0] & D3DSP_DSTMOD_MASK) >> D3DSP_DSTMOD_SHIFT;
    if (DstMod != 0 && DstMod != 1)
    {
        Ps4SmSetError(Out, "Unsupported D3D9 destination modifier");
        return -1;
    }

    switch (Op)
    {
        case D3DSIO_MOV: RawOp = SM4_OP_MOV; Count = 2; break;
        case D3DSIO_ADD: RawOp = SM4_OP_ADD; Count = 3; break;
        case D3DSIO_MUL: RawOp = SM4_OP_MUL; Count = 3; break;
        case D3DSIO_MAD: RawOp = SM4_OP_MAD; Count = 4; break;
        case D3DSIO_DP3: RawOp = SM4_OP_DP3; Count = 3; break;
        case D3DSIO_DP4: RawOp = SM4_OP_DP4; Count = 3; break;
        case D3DSIO_MIN: RawOp = SM4_OP_MIN; Count = 3; break;
        case D3DSIO_MAX: RawOp = SM4_OP_MAX; Count = 3; break;
        case D3DSIO_SLT: RawOp = SM4_OP_LT; Count = 3; break;
        case D3DSIO_SGE: RawOp = SM4_OP_GE; Count = 3; break;
        case D3DSIO_FRC: RawOp = SM4_OP_FRC; Count = 2; break;
        case D3DSIO_RCP: RawOp = SM4_OP_RCP; Count = 2; break;
        case D3DSIO_RSQ: RawOp = 0x44u; Count = 2; break;
        case D3DSIO_EXP: RawOp = SM4_OP_EXP; Count = 2; break;
        case D3DSIO_LOG: RawOp = SM4_OP_LOG; Count = 2; break;
        case D3DSIO_SUB:
            RawOp = SM4_OP_ADD;
            Count = 3;
            Binary = 1;
            break;
        case D3DSIO_ABS:
            if (Count < 2u)
            {
                Ps4SmSetError(Out, "Malformed D3D9 ABS instruction");
                return -1;
            }
            RawOp = SM4_OP_MOV;
            Count = 2;
            DstMod = 0;
            break;
        case D3DSIO_TEX:
            if (Plan->Stage != PS4_GCN_STAGE_PS || Count < 3u)
            {
                Ps4SmSetError(Out, "Malformed or non-pixel D3D9 texture instruction");
                return -1;
            }
            {
                SM_REGISTER Sampler = Ps4SmDecodeRegister(Params[2]);
                if (Sampler.Type != D3DSPR_SAMPLER)
                {
                    Ps4SmSetError(Out, "D3D9 texture instruction requires a sampler");
                    return -1;
                }
                Offset = Ps4SmBegin(Builder, SM4_OP_SAMPLE |
                    (DstMod == 1 ? (4u << 11) : 0u));
                if (Ps4SmEmitDestination(Builder, Plan, Params[0], Out) < 0 ||
                    Ps4SmEmitSource(Builder, Plan, Params[1], Out) < 0)
                    return -1;
                Ps4SmEmitResource(Builder, SM4_RT_RESOURCE, Sampler.Index, 1);
                Ps4SmEmitResource(Builder, SM4_RT_SAMPLER, Sampler.Index, 0);
                Ps4SmEnd(Builder, Offset);
                return 0;
            }
        default:
            Ps4SmSetError(Out, "D3D9 shader instruction is unsupported by the native PS4 path");
            return -1;
    }

    Offset = Ps4SmBegin(Builder, RawOp |
        (DstMod == 1 ? (4u << 11) : 0u));
    if (Ps4SmEmitDestination(Builder, Plan, Params[0], Out) < 0)
        return -1;
    if (Ps4SmEmitSource(Builder, Plan, Params[1], Out) < 0)
        return -1;
    if (Count >= 3u)
    {
        SM_REGISTER Reg = Ps4SmDecodeRegister(Params[2]);
        if (Binary && Reg.Modifier == 0)
        {
            uint32_t Modified =
                (Params[2] & ~D3DSP_SRCMOD_MASK) | (1u << D3DSP_SRCMOD_SHIFT);
            if (Ps4SmEmitSource(Builder, Plan, Modified, Out) < 0)
                return -1;
        }
        else if (Ps4SmEmitSource(Builder, Plan, Params[2], Out) < 0)
            return -1;
    }
    if (Count >= 4u &&
        Ps4SmEmitSource(Builder, Plan, Params[3], Out) < 0)
        return -1;
    Ps4SmEnd(Builder, Offset);
    return 0;
}

int
Ps4D3d9CompileSmShader(
    const uint32_t *Tokens,
    uint32_t Dwords,
    const PS4_GCN_INPUT_ELEMENT *Inputs,
    uint32_t InputCount,
    PS4_GCN_PROGRAM *Out)
{
    PS4D3D9_SHADER_PLAN Plan;
    PS4_GCN_SIG_ENTRY InputSig[PS4_GCN_MAX_SIG_ENTRIES] = {{0}};
    PS4_GCN_SIG_ENTRY OutputSig[PS4_GCN_MAX_SIG_ENTRIES] = {{0}};
    SM4_BUILDER Builder = {0};
    uint32_t Pos, Length, Op, Reg, InputSigCount = 0, OutputSigCount = 0;
    int Result;

    if (Out == NULL)
        return -1;
    memset(Out, 0, sizeof(*Out));
    if (Ps4D3d9PlanSmShader(Tokens, Dwords, &Plan) != 0)
    {
        Ps4SmSetError(Out, "Invalid or unsupported D3D9 shader token stream");
        return -1;
    }
    if (InputCount > PS4_GCN_MAX_INPUT_ELEMENTS)
    {
        Ps4SmSetError(Out, "D3D9 input declaration exceeds the native layout limit");
        return -1;
    }

    for (Reg = 0; Reg < PS4_SM_MAX_REGISTERS; ++Reg)
    {
        if ((Plan.InputMask & (1u << Reg)) == 0)
            continue;
        InputSig[InputSigCount].Register = Reg;
        InputSig[InputSigCount].Mask = 0xfu;
        ++InputSigCount;
    }
    for (Reg = 0; Reg < 16u; ++Reg)
    {
        if ((Plan.OutputMask & (1u << Reg)) == 0)
            continue;
        OutputSig[OutputSigCount].Register = Reg;
        OutputSig[OutputSigCount].Mask = 0xfu;
        if (Plan.Stage == PS4_GCN_STAGE_VS && Reg == 0)
            OutputSig[OutputSigCount].SystemValue = PS4_SV_POSITION;
        else if (Plan.Stage == PS4_GCN_STAGE_PS)
            OutputSig[OutputSigCount].SystemValue = PS4_SV_TARGET;
        ++OutputSigCount;
    }

    if ((size_t)Plan.Dwords > (SIZE_MAX / sizeof(uint32_t)) / 16u)
        PS4_SM_ERROR(Out, "D3D9 shader is too large");
    Builder.Capacity = Plan.Dwords * 16u + 256u;
    Builder.Data = (uint32_t *)calloc(Builder.Capacity, sizeof(*Builder.Data));
    if (Builder.Data == NULL)
        PS4_SM_ERROR(Out, "Out of memory translating D3D9 shader");
    Builder.Data[0] = (Plan.Stage == PS4_GCN_STAGE_VS ? 1u << 16 : 0u) | 0x50u;
    Builder.Data[1] = 0;
    Builder.Length = 2;
    if (Ps4SmEmitDeclarations(&Builder, &Plan, Out) != 0)
        goto Fail;

    for (Pos = 1; Pos < Plan.Dwords;)
    {
        Op = Tokens[Pos] & D3DSI_OPCODE_MASK;
        Length = Ps4SmInstructionLength(&Tokens[Pos], Plan.Dwords - Pos);
        if (Op == D3DSIO_END)
            break;
        if (Op != D3DSIO_COMMENT && Op != D3DSIO_DCL &&
            Op != D3DSIO_DEF && Op != D3DSIO_DEFB && Op != D3DSIO_DEFI &&
            Ps4SmTranslateInstruction(&Builder, &Plan, Op, &Tokens[Pos + 1u],
                                      Length - 1u, Out) != 0)
            goto Fail;
        if (Op == D3DSIO_DEF || Op == D3DSIO_DEFB || Op == D3DSIO_DEFI)
        {
            Ps4SmSetError(Out, "D3D9 shader constant definitions are not yet qualified for native GCN");
            goto Fail;
        }
        Pos += Length;
    }

    {
        uint32_t Ret = Ps4SmBegin(&Builder, SM4_OP_RET);
        Ps4SmEnd(&Builder, Ret);
    }
    if (Builder.Failed)
    {
        Ps4SmSetError(Out, "Translated D3D9 shader exceeds the native buffer limit");
        goto Fail;
    }
    Builder.Data[1] = Builder.Length;
    Result = Ps4GcnCompileDxbc(Builder.Data, Builder.Length,
        InputSig, InputSigCount, OutputSig, OutputSigCount,
        Inputs, InputCount, 0, Out);
    free(Builder.Data);
    if (Result == 0 && Out->ScratchBytesPerWave != 0u)
    {
        /* The records of this driver have no scratch ring. */
        Ps4GcnFreeProgram(Out);
        Ps4SmSetError(Out, "Translated D3D9 shader needs scratch memory");
        return -1;
    }
    return Result;

Fail:
    free(Builder.Data);
    return -1;
}

void
Ps4D3d9FreeProgram(PS4_GCN_PROGRAM *Program)
{
    if (Program != NULL)
        Ps4GcnFreeProgram(Program);
}
