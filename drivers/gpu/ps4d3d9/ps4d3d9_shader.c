/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D9 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     D3D9 shader creation and fixed-function shader generation
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4d3d9.h"

#include <string.h>

#define PS4_SM_REGTYPE(Type) \
    ((((UINT)(Type) & 7u) << D3DSP_REGTYPE_SHIFT) | \
     (((UINT)(Type) & 0x18u) << D3DSP_REGTYPE_SHIFT2))
#define PS4_SM_DEST(Type, Index) \
    (PS4_SM_REGTYPE(Type) | D3DSP_WRITEMASK_ALL | (Index))
#define PS4_SM_DEST_COMPONENT(Type, Index, Component) \
    (PS4_SM_REGTYPE(Type) | ((UINT)(Component) << 16) | (Index))
#define PS4_SM_SRC(Type, Index) \
    (PS4_SM_REGTYPE(Type) | D3DSP_NOSWIZZLE | (Index))
#define PS4_SM_SRC_SWIZZLE(Type, Index, Swizzle) \
    (PS4_SM_REGTYPE(Type) | (Swizzle) | (Index))
#define PS4_SM_INST(Op, Count) \
    ((UINT)(Op) | (((UINT)(Count) - 1u) << D3DSI_INSTLENGTH_SHIFT))

static UINT
Ps4D3d9DxgiInputFormat(BYTE Type)
{
    switch (Type)
    {
        case D3DDECLTYPE_FLOAT1: return 41u;
        case D3DDECLTYPE_FLOAT2: return 16u;
        case D3DDECLTYPE_FLOAT3: return 6u;
        case D3DDECLTYPE_FLOAT4: return 2u;
        case D3DDECLTYPE_D3DCOLOR: return 28u;
        case D3DDECLTYPE_UBYTE4: return 30u;
        case D3DDECLTYPE_SHORT2: return 37u;
        case D3DDECLTYPE_SHORT4: return 15u;
        case D3DDECLTYPE_UBYTE4N: return 62u;
        case D3DDECLTYPE_SHORT2N: return 37u;
        case D3DDECLTYPE_SHORT4N: return 11u;
        case D3DDECLTYPE_USHORT2N: return 34u;
        case D3DDECLTYPE_USHORT4N: return 8u;
        case D3DDECLTYPE_FLOAT16_2: return 35u;
        case D3DDECLTYPE_FLOAT16_4: return 10u;
        default: return 0;
    }
}

static UINT
Ps4D3d9InputRegister(const D3DVERTEXELEMENT9 *Element, UINT Fallback)
{
    (VOID)Element;
    return Fallback;
}

static HRESULT
Ps4D3d9ShaderAllocate(
    PS4_D3D9_DEVICE *Device,
    PS4_D3D9_SHADER *Shader)
{
    D3DDDICB_ALLOCATE Allocate;
    D3DDDI_ALLOCATIONINFO Info;
    SOFTGPU_LINEAR_ALIGNED_ALLOCATION_DATA Private;
    VOID *Data = NULL;
    uint32_t Aligned;
    HRESULT Hr;

    if (Shader->Program.CodeBytes == 0)
        return E_INVALIDARG;
    if (!Ps4D3d9AlignUp(
            Shader->Program.CodeBytes, PS4D3D9_PAGE_SIZE, &Aligned))
        return E_OUTOFMEMORY;
    Private.Size = Aligned;
    Private.Magic = SOFTGPU_LINEAR_ALIGNED_MAGIC;
    Private.Alignment = PS4D3D9_PAGE_SIZE;
    ZeroMemory(&Info, sizeof(Info));
    Info.pPrivateDriverData = &Private;
    Info.PrivateDriverDataSize = sizeof(Private);
    ZeroMemory(&Allocate, sizeof(Allocate));
    Allocate.NumAllocations = 1;
    Allocate.pAllocationInfo = &Info;
    Hr = Device->Callbacks.pfnAllocateCb(
        Device->hRuntimeDevice, &Allocate);
    if (FAILED(Hr))
        return Hr;
    if (Info.hAllocation == 0)
        return E_FAIL;
    Shader->hCodeAllocation = Info.hAllocation;
    Shader->CodeBytes = Shader->Program.CodeBytes;
    Hr = Ps4D3d9LockAllocation(
        Device, Shader->hCodeAllocation, FALSE, FALSE, &Data);
    if (FAILED(Hr) || Data == NULL)
    {
        D3DDDICB_DEALLOCATE Deallocate = {0};
        Deallocate.NumAllocations = 1;
        Deallocate.HandleList = &Shader->hCodeAllocation;
        (VOID)Device->Callbacks.pfnDeallocateCb(
            Device->hRuntimeDevice, &Deallocate);
        Shader->hCodeAllocation = 0;
        return FAILED(Hr) ? Hr : E_FAIL;
    }
    CopyMemory(Data, Shader->Program.Code, Shader->Program.CodeBytes);
    Ps4D3d9UnlockAllocation(Device, Shader->hCodeAllocation);
    return S_OK;
}

static HRESULT
Ps4D3d9CompileShader(
    PS4_D3D9_DEVICE *Device,
    PS4_D3D9_SHADER *Shader)
{
    PS4_GCN_INPUT_ELEMENT Inputs[PS4_GCN_MAX_INPUT_ELEMENTS] = {{0}};
    UINT Count = 0, Index, InputRegister = 0;
    PS4D3D9_SHADER_PLAN Plan;
    HRESULT Hr;

    if (Shader->hCodeAllocation != 0)
        return S_OK;
    if (Ps4D3d9PlanSmShader(
            Shader->Tokens, Shader->TokenDwords, &Plan) != 0)
        return D3DERR_INVALIDCALL;
    if (Shader->Stage == PS4_GCN_STAGE_VS)
    {
        for (Index = 0; Index < Device->VertexElementCount; ++Index)
        {
            const D3DVERTEXELEMENT9 *Element =
                &Device->VertexElements[Index];
            if (Element->Stream == 0xff)
                break;
            Inputs[Count].InputSlot = Element->Stream;
            Inputs[Count].AlignedByteOffset = Element->Offset;
            Inputs[Count].DxgiFormat = Ps4D3d9DxgiInputFormat(Element->Type);
            Inputs[Count].InputRegister =
                Ps4D3d9InputRegister(Element, InputRegister++);
            Inputs[Count].InputSlotClass = 0;
            Inputs[Count].InstanceStepRate = 0;
            if (Inputs[Count].InputSlot >= PS4D3D9_MAX_VERTEX_STREAMS ||
                Inputs[Count].DxgiFormat == 0)
                return D3DERR_INVALIDCALL;
            if (++Count > PS4_GCN_MAX_INPUT_ELEMENTS)
                return D3DERR_INVALIDCALL;
        }
        if (Plan.InputMask != 0 && Count == 0)
            return D3DERR_INVALIDCALL;
    }
    if (Ps4D3d9CompileSmShader(
            Shader->Tokens, Shader->TokenDwords,
            Inputs, Count, &Shader->Program) != 0)
        return D3DERR_INVALIDCALL;
    Hr = Ps4D3d9ShaderAllocate(Device, Shader);
    if (FAILED(Hr))
        Ps4D3d9FreeProgram(&Shader->Program);
    return Hr;
}

HRESULT
Ps4D3d9CreateShader(
    PS4_D3D9_DEVICE *Device,
    PS4_GCN_STAGE Stage,
    const UINT *Tokens,
    UINT ByteSize,
    PS4_D3D9_SHADER **OutShader)
{
    PS4_D3D9_SHADER *Shader;
    PS4D3D9_SHADER_PLAN Plan;
    UINT Dwords;

    if (OutShader != NULL)
        *OutShader = NULL;
    if (Device == NULL || Tokens == NULL || OutShader == NULL ||
        ByteSize < sizeof(UINT) * 2u || ByteSize % sizeof(UINT) != 0 ||
        ByteSize / sizeof(UINT) > PS4D3D9_MAX_SHADER_DWORDS)
        return E_INVALIDARG;
    Dwords = ByteSize / sizeof(UINT);
    if (Ps4D3d9PlanSmShader(Tokens, Dwords, &Plan) != 0 ||
        Plan.Stage != Stage || Plan.Dwords > Dwords)
        return D3DERR_INVALIDCALL;
    Shader = (PS4_D3D9_SHADER *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY,
        sizeof(*Shader) + (SIZE_T)Plan.Dwords * sizeof(UINT));
    if (Shader == NULL)
        return E_OUTOFMEMORY;
    Shader->Magic = PS4_D3D9_SHADER_MAGIC;
    Shader->Device = Device;
    Shader->Stage = Stage;
    Shader->Tokens = (UINT *)(Shader + 1);
    Shader->TokenDwords = Plan.Dwords;
    Shader->References = 1;
    CopyMemory(Shader->Tokens, Tokens, (SIZE_T)Plan.Dwords * sizeof(UINT));

    EnterCriticalSection(&Device->Lock);
    Shader->Next = Device->Shaders;
    Device->Shaders = Shader;
    ++Device->ShaderCount;
    LeaveCriticalSection(&Device->Lock);
    if (Stage == PS4_GCN_STAGE_PS && FAILED(Ps4D3d9CompileShader(Device, Shader)))
    {
        Ps4D3d9DestroyShader(Device, Shader);
        return D3DERR_INVALIDCALL;
    }
    *OutShader = Shader;
    return S_OK;
}

VOID
Ps4D3d9DestroyShader(PS4_D3D9_DEVICE *Device, PS4_D3D9_SHADER *Shader)
{
    PS4_D3D9_SHADER **Link;
    D3DDDICB_DEALLOCATE Deallocate;

    if (Device == NULL || Shader == NULL ||
        Shader->Device != Device ||
        InterlockedDecrement(&Shader->References) != 0)
        return;
    EnterCriticalSection(&Device->Lock);
    for (Link = &Device->Shaders; *Link != NULL; Link = &(*Link)->Next)
    {
        if (*Link == Shader)
        {
            *Link = Shader->Next;
            break;
        }
    }
    --Device->ShaderCount;
    LeaveCriticalSection(&Device->Lock);
    if (Shader->hCodeAllocation != 0)
    {
        ZeroMemory(&Deallocate, sizeof(Deallocate));
        Deallocate.NumAllocations = 1;
        Deallocate.HandleList = &Shader->hCodeAllocation;
        (VOID)Device->Callbacks.pfnDeallocateCb(
            Device->hRuntimeDevice, &Deallocate);
    }
    Ps4D3d9FreeProgram(&Shader->Program);
    Shader->Magic = 0;
    HeapFree(GetProcessHeap(), 0, Shader);
}

HRESULT
Ps4D3d9SetVertexLayout(
    PS4_D3D9_DEVICE *Device,
    const D3DVERTEXELEMENT9 *Elements,
    UINT Count)
{
    if (Device == NULL || Elements == NULL ||
        Count == 0 || Count > ARRAYSIZE(Device->VertexElements))
        return E_INVALIDARG;
    CopyMemory(Device->VertexElements, Elements, Count * sizeof(Elements[0]));
    Device->VertexElementCount = Count;
    return S_OK;
}

static HRESULT
Ps4D3d9FvfElements(
    DWORD Fvf,
    D3DVERTEXELEMENT9 *Elements,
    UINT Capacity,
    UINT *Count,
    BOOL *Textured,
    BOOL *Pretransformed)
{
    UINT Out = 0, Offset = 0, TextureCoordinates =
        (Fvf >> D3DFVF_TEXCOUNT_SHIFT) & 0xfu;
    BYTE PositionType = D3DDECLTYPE_UNUSED;

    if (Count == NULL || Textured == NULL ||
        Elements == NULL || Capacity == 0 || Pretransformed == NULL)
        return E_INVALIDARG;
    *Textured = FALSE;
    *Pretransformed = FALSE;
    switch (Fvf & D3DFVF_POSITION_MASK)
    {
        case D3DFVF_XYZ:
            PositionType = D3DDECLTYPE_FLOAT3;
            Offset = 12;
            break;
        case D3DFVF_XYZRHW:
            PositionType = D3DDECLTYPE_FLOAT4;
            *Pretransformed = TRUE;
            Offset = 16;
            break;
        case D3DFVF_XYZW:
            PositionType = D3DDECLTYPE_FLOAT4;
            Offset = 16;
            break;
        default:
            return D3DERR_INVALIDCALL;
    }
    Elements[Out++] = (D3DVERTEXELEMENT9){
        0, 0, PositionType, D3DDECLMETHOD_DEFAULT,
        D3DDECLUSAGE_POSITION, 0};
    if (Fvf & D3DFVF_NORMAL)
    {
        if (Out >= Capacity)
            return E_INVALIDARG;
        Elements[Out++] = (D3DVERTEXELEMENT9){
            0, (USHORT)Offset, D3DDECLTYPE_FLOAT3,
            D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_NORMAL, 0};
        Offset += 12;
    }
    if (Fvf & D3DFVF_PSIZE)
    {
        if (Out >= Capacity)
            return E_INVALIDARG;
        Elements[Out++] = (D3DVERTEXELEMENT9){
            0, (USHORT)Offset, D3DDECLTYPE_FLOAT1,
            D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_PSIZE, 0};
        Offset += 4;
    }
    if (Fvf & D3DFVF_DIFFUSE)
    {
        if (Out >= Capacity)
            return E_INVALIDARG;
        Elements[Out++] = (D3DVERTEXELEMENT9){
            0, (USHORT)Offset, D3DDECLTYPE_D3DCOLOR,
            D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0};
        Offset += 4;
    }
    if (Fvf & D3DFVF_SPECULAR)
    {
        if (Out >= Capacity)
            return E_INVALIDARG;
        Elements[Out++] = (D3DVERTEXELEMENT9){
            0, (USHORT)Offset, D3DDECLTYPE_D3DCOLOR,
            D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 1};
        Offset += 4;
    }
    if (TextureCoordinates > 1)
        return D3DERR_UNSUPPORTEDFACTORVALUE;
    if (TextureCoordinates == 1)
    {
        UINT Coordinates =
            (Fvf & D3DFVF_TEXCOORDSIZE1(0)) >> 16;
        BYTE Type = Coordinates == 0 ? D3DDECLTYPE_FLOAT2 :
                    Coordinates == 1 ? D3DDECLTYPE_FLOAT3 :
                    Coordinates == 2 ? D3DDECLTYPE_FLOAT4 :
                                       D3DDECLTYPE_FLOAT1;
        if (Out >= Capacity)
            return E_INVALIDARG;
        Elements[Out++] = (D3DVERTEXELEMENT9){
            0, (USHORT)Offset, Type, D3DDECLMETHOD_DEFAULT,
            D3DDECLUSAGE_TEXCOORD, 0};
        *Textured = TRUE;
    }
    if (Out >= Capacity)
        return E_INVALIDARG;
    Elements[Out] = (D3DVERTEXELEMENT9)D3DDECL_END();
    *Count = Out + 1;
    return S_OK;
}

static HRESULT
Ps4D3d9CreateFixedShaders(
    PS4_D3D9_DEVICE *Device,
    BOOL Textured,
    BOOL Pretransformed,
    BOOL HasColor,
    UINT ColorInput,
    UINT TextureInput)
{
    UINT VertexRhwPlain[] =
    {
        D3DVS_VERSION(1, 1),
        PS4_SM_INST(D3DSIO_RCP, 3),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 8),
        PS4_SM_SRC_SWIZZLE(D3DSPR_INPUT, 0, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MAD, 5),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 1),
        PS4_SM_SRC_SWIZZLE(D3DSPR_INPUT, 0, D3DSP_REPLICATERED),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 0, D3DSP_REPLICATERED),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 0, D3DSP_REPLICATEBLUE),
        PS4_SM_INST(D3DSIO_MAD, 5),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 2),
        PS4_SM_SRC_SWIZZLE(D3DSPR_INPUT, 0, D3DSP_REPLICATEGREEN),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 0, D3DSP_REPLICATEGREEN),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 0, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MAD, 5),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 4),
        PS4_SM_SRC_SWIZZLE(D3DSPR_INPUT, 0, D3DSP_REPLICATEBLUE),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 1, D3DSP_REPLICATERED),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 1, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MUL, 4),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 1),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATERED),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MUL, 4),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 2),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATEGREEN),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MUL, 4),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 4),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATEBLUE),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MOV, 3),
        PS4_SM_DEST(D3DSPR_RASTOUT, 0),
        PS4_SM_SRC(D3DSPR_TEMP, 0),
        PS4_SM_INST(D3DSIO_MOV, 3),
        PS4_SM_DEST(D3DSPR_ATTROUT, 0),
        PS4_SM_SRC(D3DSPR_INPUT, 1),
        0x0000ffffu
    };
    UINT VertexRhwTextured[] =
    {
        D3DVS_VERSION(1, 1),
        PS4_SM_INST(D3DSIO_RCP, 3),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 8),
        PS4_SM_SRC_SWIZZLE(D3DSPR_INPUT, 0, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MAD, 5),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 1),
        PS4_SM_SRC_SWIZZLE(D3DSPR_INPUT, 0, D3DSP_REPLICATERED),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 0, D3DSP_REPLICATERED),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 0, D3DSP_REPLICATEBLUE),
        PS4_SM_INST(D3DSIO_MAD, 5),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 2),
        PS4_SM_SRC_SWIZZLE(D3DSPR_INPUT, 0, D3DSP_REPLICATEGREEN),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 0, D3DSP_REPLICATEGREEN),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 0, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MAD, 5),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 4),
        PS4_SM_SRC_SWIZZLE(D3DSPR_INPUT, 0, D3DSP_REPLICATEBLUE),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 1, D3DSP_REPLICATERED),
        PS4_SM_SRC_SWIZZLE(D3DSPR_CONST, 1, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MUL, 4),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 1),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATERED),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MUL, 4),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 2),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATEGREEN),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MUL, 4),
        PS4_SM_DEST_COMPONENT(D3DSPR_TEMP, 0, 4),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATEBLUE),
        PS4_SM_SRC_SWIZZLE(D3DSPR_TEMP, 0, D3DSP_REPLICATEALPHA),
        PS4_SM_INST(D3DSIO_MOV, 3),
        PS4_SM_DEST(D3DSPR_RASTOUT, 0),
        PS4_SM_SRC(D3DSPR_TEMP, 0),
        PS4_SM_INST(D3DSIO_MOV, 3),
        PS4_SM_DEST(D3DSPR_ATTROUT, 0),
        PS4_SM_SRC(D3DSPR_INPUT, 1),
        PS4_SM_INST(D3DSIO_MOV, 3),
        PS4_SM_DEST(D3DSPR_TEXCRDOUT, 0),
        PS4_SM_SRC(D3DSPR_INPUT, 3),
        0x0000ffffu
    };
    UINT VertexTransformed[] =
    {
        D3DVS_VERSION(2, 0),
        PS4_SM_INST(D3DSIO_DP4, 4),
        PS4_SM_DEST_COMPONENT(D3DSPR_RASTOUT, 0, 1),
        PS4_SM_SRC(D3DSPR_INPUT, 0),
        PS4_SM_SRC(D3DSPR_CONST, 0),
        PS4_SM_INST(D3DSIO_DP4, 4),
        PS4_SM_DEST_COMPONENT(D3DSPR_RASTOUT, 0, 2),
        PS4_SM_SRC(D3DSPR_INPUT, 0),
        PS4_SM_SRC(D3DSPR_CONST, 1),
        PS4_SM_INST(D3DSIO_DP4, 4),
        PS4_SM_DEST_COMPONENT(D3DSPR_RASTOUT, 0, 4),
        PS4_SM_SRC(D3DSPR_INPUT, 0),
        PS4_SM_SRC(D3DSPR_CONST, 2),
        PS4_SM_INST(D3DSIO_DP4, 4),
        PS4_SM_DEST_COMPONENT(D3DSPR_RASTOUT, 0, 8),
        PS4_SM_SRC(D3DSPR_INPUT, 0),
        PS4_SM_SRC(D3DSPR_CONST, 3),
        PS4_SM_INST(D3DSIO_MOV, 3),
        PS4_SM_DEST(D3DSPR_ATTROUT, 0),
        PS4_SM_SRC(D3DSPR_INPUT, 1),
        PS4_SM_INST(D3DSIO_MOV, 3),
        PS4_SM_DEST(D3DSPR_TEXCRDOUT, 0),
        PS4_SM_SRC(D3DSPR_INPUT, 3),
        0x0000ffffu
    };
    static const UINT PixelPlain[] =
    {
        D3DPS_VERSION(1, 1),
        PS4_SM_INST(D3DSIO_MOV, 3),
        PS4_SM_DEST(D3DSPR_COLOROUT, 0),
        PS4_SM_SRC(D3DSPR_INPUT, 0),
        0x0000ffffu
    };
    static const UINT PixelTextured[] =
    {
        D3DPS_VERSION(2, 0),
        PS4_SM_INST(D3DSIO_TEX, 4),
        PS4_SM_DEST(D3DSPR_TEMP, 0),
        PS4_SM_SRC(D3DSPR_INPUT, 1),
        PS4_SM_SRC(D3DSPR_SAMPLER, 0),
        PS4_SM_INST(D3DSIO_MUL, 4),
        PS4_SM_DEST(D3DSPR_COLOROUT, 0),
        PS4_SM_SRC(D3DSPR_TEMP, 0),
        PS4_SM_SRC(D3DSPR_INPUT, 0),
        0x0000ffffu
    };
    UINT Index;
    HRESULT Hr;

    for (Index = 0; Index < ARRAYSIZE(VertexRhwPlain); ++Index)
        if (VertexRhwPlain[Index] == PS4_SM_SRC(D3DSPR_INPUT, 1))
            VertexRhwPlain[Index] = HasColor ?
                PS4_SM_SRC(D3DSPR_INPUT, ColorInput) :
                PS4_SM_SRC(D3DSPR_CONST, 2);
    for (Index = 0; Index < ARRAYSIZE(VertexRhwTextured); ++Index)
    {
        if (VertexRhwTextured[Index] == PS4_SM_SRC(D3DSPR_INPUT, 1))
            VertexRhwTextured[Index] = HasColor ?
                PS4_SM_SRC(D3DSPR_INPUT, ColorInput) :
                PS4_SM_SRC(D3DSPR_CONST, 2);
        if (VertexRhwTextured[Index] == PS4_SM_SRC(D3DSPR_INPUT, 3))
            VertexRhwTextured[Index] =
                PS4_SM_SRC(D3DSPR_INPUT, TextureInput);
    }
    for (Index = 0; Index < ARRAYSIZE(VertexTransformed); ++Index)
    {
        if (VertexTransformed[Index] == PS4_SM_SRC(D3DSPR_INPUT, 1))
            VertexTransformed[Index] = HasColor ?
                PS4_SM_SRC(D3DSPR_INPUT, ColorInput) :
                PS4_SM_SRC(D3DSPR_CONST, 2);
        if (VertexTransformed[Index] == PS4_SM_SRC(D3DSPR_INPUT, 3))
            VertexTransformed[Index] =
                PS4_SM_SRC(D3DSPR_INPUT, TextureInput);
    }

    Hr = Ps4D3d9CreateShader(
        Device, PS4_GCN_STAGE_VS,
        Pretransformed ?
            (Textured ? VertexRhwTextured : VertexRhwPlain) :
            VertexTransformed,
        Pretransformed ?
            (Textured ? sizeof(VertexRhwTextured) : sizeof(VertexRhwPlain)) :
            sizeof(VertexTransformed),
        &Device->FixedVertexShader);
    if (FAILED(Hr))
        return Hr;
    Hr = Ps4D3d9CreateShader(
        Device, PS4_GCN_STAGE_PS,
        Textured ? PixelTextured : PixelPlain,
        Textured ? sizeof(PixelTextured) : sizeof(PixelPlain),
        &Device->FixedPixelShader);
    if (FAILED(Hr))
    {
        Ps4D3d9DestroyShader(Device, Device->FixedVertexShader);
        Device->FixedVertexShader = NULL;
        return Hr;
    }
    return S_OK;
}

HRESULT
Ps4D3d9SetFvf(PS4_D3D9_DEVICE *Device, DWORD Fvf)
{
    D3DVERTEXELEMENT9 Elements[8];
    UINT Count = 0;
    BOOL Textured;
    BOOL Pretransformed;
    BOOL HasColor = FALSE;
    UINT ColorInput = 1u, TextureInput = 1u, Index;
    HRESULT Hr;

    if (Device == NULL)
        return E_INVALIDARG;
    Hr = Ps4D3d9FvfElements(
        Fvf, Elements, ARRAYSIZE(Elements), &Count,
        &Textured, &Pretransformed);
    if (FAILED(Hr))
        return Hr;
    for (Index = 0; Index + 1u < Count; ++Index)
    {
        if (Elements[Index].Usage == D3DDECLUSAGE_COLOR &&
            Elements[Index].UsageIndex == 0)
        {
            HasColor = TRUE;
            ColorInput = Index;
        }
        else if (Elements[Index].Usage == D3DDECLUSAGE_TEXCOORD &&
                 Elements[Index].UsageIndex == 0)
        {
            TextureInput = Index;
        }
    }
    if (FAILED(Hr = Ps4D3d9SetVertexLayout(
            Device, Elements, Count)))
        return Hr;
    Device->Fvf = Fvf;
    if (Device->FixedPixelShader != NULL)
    {
        Ps4D3d9DestroyShader(Device, Device->FixedPixelShader);
        Device->FixedPixelShader = NULL;
    }
    if (Device->FixedVertexShader != NULL)
    {
        Ps4D3d9DestroyShader(Device, Device->FixedVertexShader);
        Device->FixedVertexShader = NULL;
    }
    return Ps4D3d9CreateFixedShaders(
        Device, Textured, Pretransformed,
        HasColor, ColorInput, TextureInput);
}

HRESULT
Ps4D3d9EnsureShader(PS4_D3D9_DEVICE *Device, PS4_D3D9_SHADER *Shader)
{
    if (Device == NULL || Shader == NULL || Shader->Device != Device)
        return E_INVALIDARG;
    return Ps4D3d9CompileShader(Device, Shader);
}
