/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The shaders and instances of the linkage hardware cases, as a runtime hands them over
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/* Included by tess-draw-test.c.in, which has the driver functions and a runtime for them. */

#include "linkage_instances.h"
#include "linkage_shaders.h"

#define TAG(a, b, c, d) ((UINT)(a) | (UINT)(b) << 8 | (UINT)(c) << 16 | (UINT)(d) << 24)

/* What the DDI gets for a DXBC container: the tokens without it, and register signatures. */
typedef struct
{
    const char *Name;
    PS4_GCN_STAGE Stage;
    const UINT *Dxbc;
    UINT Slots;     /* Interface slots that the hardware case fills. */
    const UINT *Tokens;
    const BYTE *Interfaces;
    D3D10DDIARG_SIGNATURE_ENTRY Input[4], Output[4];
    D3D10DDIARG_STAGE_IO_SIGNATURES Signatures;
} LINKAGE_SHADER;

static LINKAGE_SHADER g_LinkageShaders[] =
{
    {"functions", PS4_GCN_STAGE_PS, LinkageFunctionsPs, 1},
    {"single", PS4_GCN_STAGE_PS, LinkageSinglePs, 1},
    {"indexed", PS4_GCN_STAGE_PS, LinkageIndexedPs, MAX_SLOTS},
    {"branches", PS4_GCN_STAGE_PS, LinkageBranchesPs, MAX_SLOTS},
    {"vertex", PS4_GCN_STAGE_VS, LinkageVertexVs, 1},
    {"compute", PS4_GCN_STAGE_CS, LinkageComputeCs, MAX_SLOTS},
};

static UINT ReadUint(const BYTE *Data) { UINT Value; memcpy(&Value, Data, sizeof(Value)); return Value; }
static UINT ReadWord(const BYTE *Data) { return Data[0] | Data[1] << 8; }

static UINT
ReadSignature(const BYTE *Chunk, D3D10DDIARG_SIGNATURE_ENTRY *Entries)
{
    const UINT Count = ReadUint(Chunk);
    UINT i;

    CHECK(Count <= 4);
    for (i = 0; i < Count; ++i)
    {
        const BYTE *Entry = Chunk + 8 + 24 * i;

        Entries[i] = (D3D10DDIARG_SIGNATURE_ENTRY){ReadUint(Entry + 8) < 64 ? ReadUint(Entry + 8) : 0,
                                                   ReadUint(Entry + 16), Entry[20]};
    }
    return Count;
}

static void
ReadContainer(LINKAGE_SHADER *Shader)
{
    const BYTE *Data = (const BYTE *)Shader->Dxbc;
    UINT i;

    for (i = 0; i < Shader->Dxbc[7]; ++i)
    {
        const BYTE *Chunk = Data + Shader->Dxbc[8 + i] + 8;

        switch (ReadUint(Chunk - 8))
        {
            case TAG('S', 'H', 'E', 'X'): Shader->Tokens = (const UINT *)Chunk; break;
            case TAG('I', 'F', 'C', 'E'): Shader->Interfaces = Chunk; break;
            case TAG('I', 'S', 'G', 'N'):
                Shader->Signatures.pInputSignature = Shader->Input;
                Shader->Signatures.NumInputSignatureEntries = ReadSignature(Chunk, Shader->Input);
                break;
            case TAG('O', 'S', 'G', 'N'):
                Shader->Signatures.pOutputSignature = Shader->Output;
                Shader->Signatures.NumOutputSignatureEntries = ReadSignature(Chunk, Shader->Output);
                break;
        }
    }
    CHECK(Shader->Tokens != NULL && Shader->Interfaces != NULL);
}

/*
 * The IFCE chunk: 7 DWORDs with the numbers of instances, types, interface variables and slots, and
 * the offsets of those three lists.
 *   type       name offset, then 16-bit: id, cb vectors, textures, samplers
 *   instance   name offset, then 16-bit: type, array size, cb, vector, texture, sampler; 0xffff: none
 *   variable   slots, types, offset of 16-bit types, offset of 32-bit function tables
 */
static UINT
FindType(const BYTE *Chunk, const char *Name)
{
    UINT i;

    for (i = 0; i < ReadUint(Chunk + 4); ++i)
        if (!strcmp((const char *)Chunk + ReadUint(Chunk + ReadUint(Chunk + 20) + 12 * i), Name))
            return i;
    CHECK(!"class");
    return 0;
}

/* The function table of a type for the only interface variable of the shader */
static UINT
FindTable(const BYTE *Chunk, UINT Type)
{
    const BYTE *const Variable = Chunk + ReadUint(Chunk + 24);
    UINT i;

    for (i = 0; ReadWord(Chunk + ReadUint(Variable + 8) + 2 * i) != Type; ++i)
        CHECK(i + 1 < ReadUint(Variable + 4));
    return ReadUint(Chunk + ReadUint(Variable + 12) + 4 * i);
}

#define NO_IMAGE (15U << 16 | 127U << 20)

/* What the runtime makes of GetClassInstance or CreateClassInstance and SetShader for a slot. */
static UINT
LinkInstance(const BYTE *Chunk, const Paint *P, UINT *Table)
{
    const UINT Type = FindType(Chunk, ClassNames[P->Class]);
    const BYTE *const TypeInfo = Chunk + ReadUint(Chunk + 20) + 12 * Type;
    UINT i;

    if (P->Name != NULL)
    {
        const BYTE *Instance = Chunk + ReadUint(Chunk + 16);

        for (i = 0; strcmp((const char *)Chunk + ReadUint(Instance), P->Name); ++i, Instance += 16)
            CHECK(i + 1 < ReadUint(Chunk));
        /* The values in linkage_instances.h, which the hardware cases expect, are those of the shader. */
        CHECK(ReadWord(Instance + 4) == Type && P->Index < ReadWord(Instance + 6));
        CHECK(ReadWord(Instance + 8) == P->Buffer);
        CHECK(ReadWord(Instance + 10) + P->Index * ReadWord(TypeInfo + 6) == P->Vector);
        CHECK(ReadWord(Instance + 12) == (P->Class == IMAGE ? P->Texture : 0xffff));
        CHECK(ReadWord(Instance + 14) == (P->Class == IMAGE ? P->Sampler : 0xffff));
    }
    CHECK(ReadWord(TypeInfo + 8) == (P->Class == IMAGE ? 2 : 0) && ReadWord(TypeInfo + 10) == (P->Class == IMAGE));
    CHECK(P->Vector + ReadWord(TypeInfo + 6) <= 16); /* The size of the buffers */
    *Table = FindTable(Chunk, Type);
    /* D3D11DDIARG_POINTERDATA */
    return P->Vector | P->Buffer << 12 | (P->Class == IMAGE ? P->Sampler << 16 | P->Texture << 20 : NO_IMAGE);
}

static BOOL
HasSlot(const UCHAR *Slots, UINT Count, UINT Register)
{
    return memchr(Slots, (int)Register, Count) != NULL;
}

static void
SetLinkageShader(PS4_GCN_STAGE Stage, PS4_D3D11_SHADER *Shader, UINT Count, const UINT *Tables, const UINT *Data)
{
    (Stage == PS4_GCN_STAGE_PS ? Ps4PsSetShaderWithIfaces :
     Stage == PS4_GCN_STAGE_VS ? Ps4VsSetShaderWithIfaces : Ps4CsSetShaderWithIfaces)
        ((D3D10DDI_HDEVICE){&g_Dev}, (D3D10DDI_HSHADER){Shader}, Count, Tables, (const D3D11DDIARG_POINTERDATA *)Data);
}

static void
CheckLinkageDraw(const LINKAGE_SHADER *Source, PS4_D3D11_SHADER *Shader, const BYTE *Set, UINT Count)
{
    const BOOL IsPs = Source->Stage == PS4_GCN_STAGE_PS;
    UINT Tables[MAX_SLOTS], Data[MAX_SLOTS], i, Slot;
    const PS4_D3D11_SHADER_VARIANT *Var = NULL;
    const PS4_WDDM_3D_CMD *Cmd = NULL;

    CHECK(Count == Source->Slots);
    for (i = 0; i < Count; ++i)
        Data[i] = LinkInstance(Source->Interfaces, &Paints[Set[i]], &Tables[i]);
    g_Error = S_OK;
    SetLinkageShader(Source->Stage, Shader, Count, Tables, Data);
    if (Source->Stage == PS4_GCN_STAGE_CS)
        Var = &Shader->DefaultVariant;
    else
    {
        Cmd = Draw(3);
        for (i = 0; Cmd != NULL && i <= ARRAYSIZE(Shader->Variants); ++i)
        {
            const PS4_D3D11_SHADER_VARIANT *Try = i ? &Shader->Variants[i - 1] : &Shader->DefaultVariant;

            if (Try->Valid && (IsPs ? Cmd->Ps.CodeAddress : Cmd->Vs.CodeAddress) == (UINT64)Try->hCodeAllocation << 16)
                Var = Try;
        }
    }
    if (g_Error != S_OK || Var == NULL || !Var->Valid)
    {
        fprintf(stderr, "FAIL: linkage shader %s, instance %u: 0x%08x\n", Source->Name, Set[0], (UINT)g_Error);
        exit(EXIT_FAILURE);
    }

    /* The program reads what its instances select, and the draw binds that to it. */
    for (i = 0; i < Count; ++i)
    {
        const Paint *P = &Paints[Set[i]];

        CHECK(P->Class == CONSTANT || HasSlot(Var->CbSlots, sizeof(Var->CbSlots), P->Buffer));
        CHECK(P->Class != IMAGE || (HasSlot(Var->SrvSlots, sizeof(Var->SrvSlots), P->Texture) &&
                                    HasSlot(Var->SrvSlots, sizeof(Var->SrvSlots), P->Texture + 1) &&
                                    HasSlot(Var->SamplerSlots, sizeof(Var->SamplerSlots), P->Sampler)));
    }
    for (i = 0; i < ARRAYSIZE(Var->CbSlots); ++i)
    {
        if ((Slot = Var->CbSlots[i]) == PS4_GCN_UNUSED_BINDING)
            continue;
        CHECK(Slot == 0 || Slot == 2 || Slot == 5);
        CHECK(Cmd == NULL || (IsPs ? Cmd->PsCbs[i] : Cmd->VsCbs[i]).Address == (UINT64)(100 + Slot) << 16);
    }
}

static void
TestClassLinkage(void)
{
    static PS4_D3D11_SHADER Shader;
    static PS4_D3D11_RESOURCE Constants[6], Texture = {.hAllocation = 110};
    static PS4_D3D11_SRV Views[4];
    static PS4_D3D11_SAMPLER_STATE Samplers[2];
    PS4_D3D11_ELEMENT_LAYOUT Layout = {.NumElements = 1,
                                       .Elements = {{.DxgiFormat = DXGI_FORMAT_R32_UINT, .InputRegister = 0}}};
    UINT i, s;

    for (i = 0; i < ARRAYSIZE(Constants); ++i)
    {
        Constants[i] = (PS4_D3D11_RESOURCE){.hAllocation = 100 + i, .ByteSize = 256, .TotalAllocBytes = 256};
        g_Dev.PsConstantBuffers[i] = g_Dev.VsConstantBuffers[i] = &Constants[i];
        g_Dev.PsConstantCount[i] = g_Dev.VsConstantCount[i] = UINT_MAX;
    }
    for (i = 0; i < ARRAYSIZE(Views); ++i)
    {
        Views[i].Resource = &Texture;
        Views[i].FirstElement = 256 * i;
        g_Dev.PsSrvs[i] = g_Dev.VsSrvs[i] = &Views[i];
    }
    for (i = 0; i < ARRAYSIZE(Samplers); ++i)
        g_Dev.PsSamplers[i] = g_Dev.VsSamplers[i] = &Samplers[i];
    Layout.LayoutHash = Ps4HashInputElements(Layout.Elements, Layout.NumElements);
    g_Dev.VertexBuffers[0] = &g_Buffers[0];
    g_Dev.VertexStrides[0] = 4;
    SetPipeline(tess_probe_vs_shex, tess_probe_fill_hs_shex, tess_probe_fill_ds_shex, 4);
    g_Dev.Hs = g_Dev.Ds = NULL;
    g_Dev.Topology = D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST;

    for (s = 0; s < ARRAYSIZE(g_LinkageShaders); ++s)
    {
        LINKAGE_SHADER *const Source = &g_LinkageShaders[s];
        const UINT Compilations = g_Compilations;

        ReadContainer(Source);
        CHECK(ReadUint(Source->Interfaces + 12) == Source->Slots);
        g_Error = S_OK;
        if (Source->Stage == PS4_GCN_STAGE_CS)
            Ps4CreateComputeShader((D3D10DDI_HDEVICE){&g_Dev}, Source->Tokens, (D3D10DDI_HSHADER){&Shader},
                                   (D3D10DDI_HRTSHADER){NULL});
        else
            (Source->Stage == PS4_GCN_STAGE_PS ? Ps4CreatePixelShaderCommon : Ps4CreateVertexShaderCommon)
                ((D3D10DDI_HDEVICE){&g_Dev}, Source->Tokens, (D3D10DDI_HSHADER){&Shader}, (D3D10DDI_HRTSHADER){NULL},
                 &Source->Signatures, NULL);
        /* Creation knows no instances yet, so it must neither fail nor compile. */
        CHECK(g_Error == S_OK && g_Compilations == Compilations && Shader.InterfaceCount == Source->Slots);
        g_Dev.InputLayout = Source->Stage == PS4_GCN_STAGE_VS ? &Layout : NULL;

        /* Instances that do not fit are refused, and draw nothing with the shader before. */
        SetLinkageShader(Source->Stage, &Shader, 0, NULL, NULL);
        CHECK(g_Error == E_INVALIDARG);
        CHECK(Source->Stage == PS4_GCN_STAGE_CS || Draw(3) == NULL);

        if (Source->Slots > 1)
            for (i = 0; i < ARRAYSIZE(PaintSets); ++i)
                CheckLinkageDraw(Source, &Shader, PaintSets[i], MAX_SLOTS);
        else
            for (i = 0; i < ARRAYSIZE(Paints); ++i)
                CheckLinkageDraw(Source, &Shader, (const BYTE[]){(BYTE)i}, 1);
        for (i = 0; s == 0 && i < 3; ++i)
        {
            static const char *const Names[] = {"CFirst", "CSecond", "CThird"};
            const UINT Table = FindTable(Source->Interfaces, FindType(Source->Interfaces, Names[i])), Data = NO_IMAGE;

            SetLinkageShader(Source->Stage, &Shader, 1, &Table, &Data);
            CHECK(g_Error == S_OK && Draw(3) != NULL);
        }

        Ps4DestroyShader((D3D10DDI_HDEVICE){&g_Dev}, (D3D10DDI_HSHADER){&Shader});
        g_Dev.Ps = &g_Ps;
    }
    g_Dev.InputLayout = NULL;
    g_Dev.Vs = &g_Vs;
}
