/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D9 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     LiberNT WDDM 3.2 D3D9/9Ex UMD over the PS4 P43D ABI
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4d3d9.h"

#include <ps4/ps4_umd_stats.h>
#include <stdio.h>
#include <string.h>

C_ASSERT(DXGKDDI_INTERFACE_VERSION == 0x11007);
C_ASSERT(D3D_UMD_INTERFACE_VERSION == D3D_UMD_INTERFACE_VERSION_WDDM2_1_4);
C_ASSERT(sizeof(PS4_WDDM_3D_CMD) == 4376);
C_ASSERT(RTL_FIELD_SIZE(PS4_D3D9_DEVICE, VertexConstants) <=
         PS4D3D9_CONSTANT_PIXEL_OFFSET);
C_ASSERT(PS4D3D9_CONSTANT_PIXEL_OFFSET +
         RTL_FIELD_SIZE(PS4_D3D9_DEVICE, PixelConstants) <=
         PS4D3D9_CONSTANT_SLOT_BYTES);

static CRITICAL_SECTION Ps4D3d9ObjectLock;
static PS4_D3D9_ADAPTER *Ps4D3d9Adapters;
static BOOL Ps4D3d9LockReady;

static const FORMATOP Ps4D3d9Formats[] =
{
    {D3DDDIFMT_X8R8G8B8, FORMATOP_TEXTURE | FORMATOP_OFFSCREEN_RENDERTARGET |
        FORMATOP_SAME_FORMAT_RENDERTARGET | FORMATOP_DISPLAYMODE |
        FORMATOP_3DACCELERATION | FORMATOP_OFFSCREENPLAIN, 1, 1, 0},
    {D3DDDIFMT_A8R8G8B8, FORMATOP_TEXTURE | FORMATOP_OFFSCREEN_RENDERTARGET |
        FORMATOP_SAME_FORMAT_RENDERTARGET | FORMATOP_3DACCELERATION |
        FORMATOP_OFFSCREENPLAIN, 1, 1, 0},
    {D3DDDIFMT_R5G6B5, FORMATOP_TEXTURE | FORMATOP_OFFSCREEN_RENDERTARGET |
        FORMATOP_DISPLAYMODE | FORMATOP_3DACCELERATION | FORMATOP_OFFSCREENPLAIN,
        1, 1, 0},
    {D3DDDIFMT_L8, FORMATOP_TEXTURE | FORMATOP_3DACCELERATION, 1, 1, 0},
    {D3DDDIFMT_D24S8, FORMATOP_ZSTENCIL | FORMATOP_3DACCELERATION, 1, 1, 0},
    {D3DDDIFMT_D16, FORMATOP_ZSTENCIL | FORMATOP_3DACCELERATION, 1, 1, 0},
    {D3DDDIFMT_DXT1, FORMATOP_TEXTURE | FORMATOP_3DACCELERATION, 0, 0, 0},
    {D3DDDIFMT_DXT3, FORMATOP_TEXTURE | FORMATOP_3DACCELERATION, 0, 0, 0},
    {D3DDDIFMT_DXT5, FORMATOP_TEXTURE | FORMATOP_3DACCELERATION, 0, 0, 0},
    {SOFTGPU_D3DDDIFMT_NV12, FORMATOP_PLANAR | FORMATOP_TEXTURE |
        FORMATOP_3DACCELERATION, 0, 0, 0},
};

static const D3DDDIQUERYTYPE Ps4D3d9Queries[] =
{
    D3DDDIQUERYTYPE_EVENT,
    D3DDDIQUERYTYPE_TIMESTAMP,
    D3DDDIQUERYTYPE_TIMESTAMPDISJOINT,
    D3DDDIQUERYTYPE_TIMESTAMPFREQ,
};

static const DXVADDI_DECODEBUFFERINFO Ps4D3d9DecodeBuffers[] =
{
    {D3DDDIFMT_PICTUREPARAMSDATA, 0, 0, D3DDDIPOOL_SYSTEMMEM},
    {D3DDDIFMT_INVERSEQUANTIZATIONDATA, 0, 0, D3DDDIPOOL_SYSTEMMEM},
    {D3DDDIFMT_SLICECONTROLDATA, 0, 0, D3DDDIPOOL_SYSTEMMEM},
    {D3DDDIFMT_BITSTREAMDATA, 0, 0, D3DDDIPOOL_SYSTEMMEM},
};

static PS4_D3D9_ADAPTER *
Ps4D3d9Adapter(HANDLE Handle)
{
    PS4_D3D9_ADAPTER *Adapter = (PS4_D3D9_ADAPTER *)Handle;
    return Adapter != NULL && Adapter->Magic == PS4_D3D9_ADAPTER_MAGIC ?
        Adapter : NULL;
}

static PS4_D3D9_DEVICE *
Ps4D3d9Device(HANDLE Handle)
{
    PS4_D3D9_DEVICE *Device = (PS4_D3D9_DEVICE *)Handle;
    return Device != NULL && Device->Magic == PS4_D3D9_DEVICE_MAGIC ?
        Device : NULL;
}

PS4_D3D9_DEVICE *
Ps4D3d9DeviceFromHandle(HANDLE Handle)
{
    return Ps4D3d9Device(Handle);
}

static PS4_D3D9_RESOURCE *
Ps4D3d9Resource(PS4_D3D9_DEVICE *Device, HANDLE Handle);

PS4_D3D9_RESOURCE *
Ps4D3d9ResourceFromHandle(PS4_D3D9_DEVICE *Device, HANDLE Handle)
{
    return Ps4D3d9Resource(Device, Handle);
}

static PS4_D3D9_RESOURCE *
Ps4D3d9Resource(PS4_D3D9_DEVICE *Device, HANDLE Handle)
{
    PS4_D3D9_RESOURCE *Resource = (PS4_D3D9_RESOURCE *)Handle;

    if (Resource == NULL || Resource->Magic != PS4_D3D9_RESOURCE_MAGIC ||
        Resource->Device != Device)
        return NULL;
    return Resource;
}

static PS4_D3D9_SHADER *
Ps4D3d9Shader(PS4_D3D9_DEVICE *Device, HANDLE Handle)
{
    PS4_D3D9_SHADER *Shader = (PS4_D3D9_SHADER *)Handle;

    if (Shader == NULL || Shader->Magic != PS4_D3D9_SHADER_MAGIC ||
        Shader->Device != Device)
        return NULL;
    return Shader;
}

static PS4_D3D9_QUERY *
Ps4D3d9Query(PS4_D3D9_DEVICE *Device, HANDLE Handle)
{
    PS4_D3D9_QUERY *Query = (PS4_D3D9_QUERY *)Handle;

    if (Query == NULL || Query->Magic != PS4_D3D9_QUERY_MAGIC ||
        Query->Device != Device)
        return NULL;
    return Query;
}

static HRESULT
Ps4D3d9SetLastError(PS4_D3D9_DEVICE *Device, HRESULT Hr)
{
    if (Device != NULL)
    {
        Device->LastError = Hr;
        ++Device->LastErrorGeneration;
    }
    return Hr;
}

static HRESULT
Ps4D3d9AllocateLinear(
    PS4_D3D9_DEVICE *Device,
    UINT ByteSize,
    UINT Alignment,
    D3DKMT_HANDLE *OutAllocation)
{
    D3DDDICB_ALLOCATE Allocate;
    D3DDDI_ALLOCATIONINFO Info;
    SOFTGPU_LINEAR_ALIGNED_ALLOCATION_DATA Private;
    uint32_t Aligned;
    HRESULT Hr;

    if (Device == NULL || OutAllocation == NULL || ByteSize == 0 ||
        Device->Callbacks.pfnAllocateCb == NULL)
        return E_INVALIDARG;
    *OutAllocation = 0;
    if (!Ps4D3d9AlignUp(ByteSize, PS4D3D9_PAGE_SIZE, &Aligned))
        return E_OUTOFMEMORY;
    Private.Size = Aligned;
    Private.Magic = SOFTGPU_LINEAR_ALIGNED_MAGIC;
    Private.Alignment = Alignment == 0 ? PS4D3D9_PAGE_SIZE : Alignment;
    if (Private.Alignment < PS4D3D9_PAGE_SIZE ||
        (Private.Alignment & (Private.Alignment - 1u)) != 0)
        return E_INVALIDARG;

    ZeroMemory(&Info, sizeof(Info));
    Info.pPrivateDriverData = &Private;
    Info.PrivateDriverDataSize = sizeof(Private);
    ZeroMemory(&Allocate, sizeof(Allocate));
    Allocate.NumAllocations = 1;
    Allocate.pAllocationInfo = &Info;
    Hr = Device->Callbacks.pfnAllocateCb(Device->hRuntimeDevice, &Allocate);
    if (FAILED(Hr))
        return Hr;
    if (Info.hAllocation == 0)
        return E_FAIL;
    *OutAllocation = Info.hAllocation;
    return S_OK;
}

static HRESULT
Ps4D3d9DeallocateLinear(PS4_D3D9_DEVICE *Device, D3DKMT_HANDLE Allocation)
{
    D3DDDICB_DEALLOCATE Deallocate;

    if (Device == NULL || Allocation == 0 ||
        Device->Callbacks.pfnDeallocateCb == NULL)
        return Allocation == 0 ? S_OK : E_INVALIDARG;
    ZeroMemory(&Deallocate, sizeof(Deallocate));
    Deallocate.NumAllocations = 1;
    Deallocate.HandleList = &Allocation;
    return Device->Callbacks.pfnDeallocateCb(
        Device->hRuntimeDevice, &Deallocate);
}

HRESULT
Ps4D3d9LockAllocation(
    PS4_D3D9_DEVICE *Device,
    D3DKMT_HANDLE Allocation,
    BOOL ReadOnly,
    BOOL DoNotWait,
    VOID **OutData)
{
    D3DDDICB_LOCK Lock;
    LONGLONG Started;
    HRESULT Hr;

    if (OutData != NULL)
        *OutData = NULL;
    if (Device == NULL || Allocation == 0 ||
        Device->Callbacks.pfnLockCb == NULL)
        return E_INVALIDARG;
    ZeroMemory(&Lock, sizeof(Lock));
    Lock.hAllocation = Allocation;
    Lock.Flags.LockEntire = 1;
    Lock.Flags.ReadOnly = ReadOnly ? 1 : 0;
    Lock.Flags.DonotWait = DoNotWait ? 1 : 0;
    Started = DoNotWait ? 0 : Ps4UmdStatsLockBegin();
    Hr = Device->Callbacks.pfnLockCb(Device->hRuntimeDevice, &Lock);
    Ps4UmdStatsLockEnd(Started);
    if (SUCCEEDED(Hr) && OutData != NULL)
        *OutData = Lock.pData;
    return Hr;
}

VOID
Ps4D3d9UnlockAllocation(PS4_D3D9_DEVICE *Device, D3DKMT_HANDLE Allocation)
{
    D3DDDICB_UNLOCK Unlock;

    if (Device == NULL || Allocation == 0 ||
        Device->Callbacks.pfnUnlockCb == NULL)
        return;
    ZeroMemory(&Unlock, sizeof(Unlock));
    Unlock.NumAllocations = 1;
    Unlock.phAllocations = &Allocation;
    (VOID)Device->Callbacks.pfnUnlockCb(Device->hRuntimeDevice, &Unlock);
}

PS4_3D_FORMAT
Ps4D3d9MapFormat(D3DDDIFORMAT Format, UINT *BytesPerPixel, BOOL *BlockCompressed)
{
    UINT Bytes = 0;
    BOOL Block = FALSE;
    PS4_3D_FORMAT Result = PS4_3D_FMT_UNKNOWN;

    switch (Format)
    {
        case D3DDDIFMT_A8R8G8B8:
            Result = PS4_3D_FMT_B8G8R8A8_UNORM;
            Bytes = 4;
            break;
        case D3DDDIFMT_X8R8G8B8:
            Result = PS4_3D_FMT_B8G8R8X8_UNORM;
            Bytes = 4;
            break;
        case D3DDDIFMT_R5G6B5:
            Result = PS4_3D_FMT_B5G6R5_UNORM;
            Bytes = 2;
            break;
        case D3DDDIFMT_L8:
            Result = PS4_3D_FMT_R8_UNORM;
            Bytes = 1;
            break;
        case D3DDDIFMT_A8:
            Result = PS4_3D_FMT_A8_UNORM;
            Bytes = 1;
            break;
        case D3DDDIFMT_D24S8:
            Result = PS4_3D_FMT_D24_UNORM_S8_UINT;
            Bytes = 4;
            break;
        case D3DDDIFMT_D16:
        case D3DDDIFMT_D16_LOCKABLE:
            Result = PS4_3D_FMT_D16_UNORM;
            Bytes = 2;
            break;
        case D3DDDIFMT_DXT1:
            Result = PS4_3D_FMT_BC1_UNORM;
            Bytes = 8;
            Block = TRUE;
            break;
        case D3DDDIFMT_DXT3:
            Result = PS4_3D_FMT_BC2_UNORM;
            Bytes = 16;
            Block = TRUE;
            break;
        case D3DDDIFMT_DXT5:
            Result = PS4_3D_FMT_BC3_UNORM;
            Bytes = 16;
            Block = TRUE;
            break;
        case D3DDDIFMT_VERTEXDATA:
        case D3DDDIFMT_INDEX16:
            Result = PS4_3D_FMT_UNKNOWN;
            Bytes = Format == D3DDDIFMT_INDEX16 ? 2u : 1u;
            break;
        case D3DDDIFMT_INDEX32:
            Result = PS4_3D_FMT_R32_UINT;
            Bytes = 4;
            break;
        default:
            if (Format == SOFTGPU_D3DDDIFMT_NV12)
            {
                Result = PS4_3D_FMT_R8_UNORM;
                Bytes = 1;
            }
            break;
    }
    if (BytesPerPixel != NULL)
        *BytesPerPixel = Bytes;
    if (BlockCompressed != NULL)
        *BlockCompressed = Block;
    return Result;
}

HRESULT
Ps4D3d9PopulateCaps(const PS4_D3D9_ADAPTER *Adapter, D3DCAPS9 *Caps)
{
    (VOID)Adapter;
    if (Caps == NULL)
        return E_INVALIDARG;
    ZeroMemory(Caps, sizeof(*Caps));
    Caps->DeviceType = D3DDEVTYPE_HAL;
    Caps->AdapterOrdinal = D3DADAPTER_DEFAULT;
    Caps->Caps = D3DCAPS_READ_SCANLINE;
    Caps->Caps2 = D3DCAPS2_CANMANAGERESOURCE;
    Caps->Caps3 = 0;
    Caps->PresentationIntervals =
        D3DPRESENT_INTERVAL_IMMEDIATE | D3DPRESENT_INTERVAL_ONE;
    Caps->CursorCaps = 0;
    Caps->DevCaps = D3DDEVCAPS_HWRASTERIZATION |
                    D3DDEVCAPS_EXECUTEVIDEOMEMORY |
                    D3DDEVCAPS_TEXTUREVIDEOMEMORY |
                    D3DDEVCAPS_TLVERTEXVIDEOMEMORY;
    Caps->PrimitiveMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLCW |
                              D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_COLORWRITEENABLE;
    Caps->RasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST |
                       D3DPRASTERCAPS_MIPMAPLODBIAS;
    Caps->ZCmpCaps = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS |
                     D3DPCMPCAPS_EQUAL | D3DPCMPCAPS_LESSEQUAL |
                     D3DPCMPCAPS_GREATER | D3DPCMPCAPS_NOTEQUAL |
                     D3DPCMPCAPS_GREATEREQUAL | D3DPCMPCAPS_ALWAYS;
    Caps->SrcBlendCaps = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE |
                         D3DPBLENDCAPS_SRCCOLOR | D3DPBLENDCAPS_INVSRCCOLOR |
                         D3DPBLENDCAPS_SRCALPHA | D3DPBLENDCAPS_INVSRCALPHA |
                         D3DPBLENDCAPS_DESTCOLOR | D3DPBLENDCAPS_INVDESTCOLOR |
                         D3DPBLENDCAPS_DESTALPHA | D3DPBLENDCAPS_INVDESTALPHA;
    Caps->DestBlendCaps = Caps->SrcBlendCaps;
    Caps->AlphaCmpCaps = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_ALWAYS |
                         D3DPCMPCAPS_LESS | D3DPCMPCAPS_GREATER;
    Caps->ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB;
    Caps->TextureCaps = D3DPTEXTURECAPS_PERSPECTIVE |
                        D3DPTEXTURECAPS_ALPHA;
    Caps->TextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT |
                              D3DPTFILTERCAPS_MINFLINEAR |
                              D3DPTFILTERCAPS_MIPFPOINT |
                              D3DPTFILTERCAPS_MAGFPOINT |
                              D3DPTFILTERCAPS_MAGFLINEAR;
    Caps->TextureAddressCaps = D3DPTADDRESSCAPS_WRAP |
                               D3DPTADDRESSCAPS_MIRROR |
                               D3DPTADDRESSCAPS_CLAMP |
                               D3DPTADDRESSCAPS_BORDER;
    Caps->VolumeTextureAddressCaps = 0;
    Caps->VolumeTextureFilterCaps = 0;
    Caps->StretchRectFilterCaps = D3DPTFILTERCAPS_MINFPOINT;
    Caps->MaxTextureWidth = PS4D3D9_MAX_TEXTURE_DIMENSION;
    Caps->MaxTextureHeight = PS4D3D9_MAX_TEXTURE_DIMENSION;
    Caps->MaxVolumeExtent = 1;
    Caps->MaxTextureRepeat = 8192;
    Caps->MaxTextureAspectRatio = 0;
    Caps->MaxAnisotropy = 1;
    Caps->MaxVertexW = 1.0e10f;
    Caps->GuardBandLeft = -1.0e8f;
    Caps->GuardBandTop = -1.0e8f;
    Caps->GuardBandRight = 1.0e8f;
    Caps->GuardBandBottom = 1.0e8f;
    Caps->ExtentsAdjust = 0.0f;
    Caps->StencilCaps = D3DSTENCILCAPS_KEEP | D3DSTENCILCAPS_ZERO |
                        D3DSTENCILCAPS_REPLACE | D3DSTENCILCAPS_INCRSAT |
                        D3DSTENCILCAPS_DECRSAT | D3DSTENCILCAPS_INVERT;
    Caps->FVFCaps = 0;
    Caps->TextureOpCaps = D3DTEXOPCAPS_DISABLE | D3DTEXOPCAPS_SELECTARG1 |
                          D3DTEXOPCAPS_MODULATE;
    Caps->MaxTextureBlendStages = 1;
    Caps->MaxSimultaneousTextures = 1;
    Caps->VertexProcessingCaps = 0;
    Caps->MaxActiveLights = 0;
    Caps->MaxUserClipPlanes = 0;
    Caps->MaxVertexBlendMatrices = 4;
    Caps->MaxVertexBlendMatrixIndex = 0;
    Caps->MaxPointSize = 64.0f;
    Caps->MaxPrimitiveCount = 0xFFFF;
    Caps->MaxVertexIndex = 0xFFFFFFFFu;
    Caps->MaxStreams = PS4D3D9_MAX_VERTEX_STREAMS;
    Caps->MaxStreamStride = 1024;
    Caps->VertexShaderVersion = D3DVS_VERSION(3, 0);
    Caps->MaxVertexShaderConst = 256;
    Caps->PixelShaderVersion = D3DPS_VERSION(3, 0);
    Caps->PixelShader1xMaxValue = 8.0f;
    Caps->DevCaps2 = D3DDEVCAPS2_STREAMOFFSET;
    Caps->MasterAdapterOrdinal = D3DADAPTER_DEFAULT;
    Caps->AdapterOrdinalInGroup = 0;
    Caps->NumberOfAdaptersInGroup = 1;
    Caps->DeclTypes = D3DDTCAPS_UBYTE4 | D3DDTCAPS_UBYTE4N |
                      D3DDTCAPS_SHORT2N | D3DDTCAPS_SHORT4N |
                      D3DDTCAPS_USHORT2N | D3DDTCAPS_USHORT4N |
                      D3DDTCAPS_UDEC3 | D3DDTCAPS_DEC3N |
                      D3DDTCAPS_FLOAT16_2 | D3DDTCAPS_FLOAT16_4;
    Caps->NumSimultaneousRTs = 1;
    Caps->StretchRectFilterCaps = D3DPTFILTERCAPS_MINFPOINT;
    Caps->VS20Caps.Caps = D3DVS20CAPS_PREDICATION;
    Caps->VS20Caps.DynamicFlowControlDepth = 0;
    Caps->VS20Caps.NumTemps = 32;
    Caps->VS20Caps.StaticFlowControlDepth = 0;
    Caps->PS20Caps.Caps = 0;
    Caps->PS20Caps.DynamicFlowControlDepth = 0;
    Caps->PS20Caps.NumTemps = 32;
    Caps->PS20Caps.StaticFlowControlDepth = 0;
    Caps->PS20Caps.NumInstructionSlots = 0;
    Caps->VertexTextureFilterCaps = 0;
    Caps->MaxVShaderInstructionsExecuted = 0;
    Caps->MaxPShaderInstructionsExecuted = 0;
    Caps->MaxVertexShader30InstructionSlots = 512;
    Caps->MaxPixelShader30InstructionSlots = 512;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9GetCaps(HANDLE hAdapter, CONST D3DDDIARG_GETCAPS *Args)
{
    PS4_D3D9_ADAPTER *Adapter = Ps4D3d9Adapter(hAdapter);

    if (Adapter == NULL || Args == NULL || Args->pData == NULL)
        return E_INVALIDARG;
    switch (Args->Type)
    {
        case D3DDDICAPS_GETD3D9CAPS:
            if (Args->DataSize < sizeof(D3DCAPS9))
                return E_INVALIDARG;
            return Ps4D3d9PopulateCaps(Adapter, (D3DCAPS9 *)Args->pData);
        case D3DDDICAPS_GETFORMATCOUNT:
            if (Args->DataSize < sizeof(UINT))
                return E_INVALIDARG;
            *(UINT *)Args->pData = ARRAYSIZE(Ps4D3d9Formats);
            return S_OK;
        case D3DDDICAPS_GETFORMATDATA:
            if (Args->DataSize > ARRAYSIZE(Ps4D3d9Formats) * sizeof(FORMATOP))
                return E_INVALIDARG;
            if (Args->DataSize % sizeof(FORMATOP) != 0)
                return E_INVALIDARG;
            CopyMemory(Args->pData, Ps4D3d9Formats, Args->DataSize);
            return S_OK;
        case D3DDDICAPS_GETMULTISAMPLEQUALITYLEVELS:
            if (Args->DataSize < sizeof(DDIMULTISAMPLEQUALITYLEVELSDATA))
                return E_INVALIDARG;
            ((DDIMULTISAMPLEQUALITYLEVELSDATA *)Args->pData)->QualityLevels =
                ((DDIMULTISAMPLEQUALITYLEVELSDATA *)Args->pData)->MsType ==
                    D3DDDIMULTISAMPLE_NONE ? 1u : 0u;
            return S_OK;
        case D3DDDICAPS_GETD3DQUERYCOUNT:
            if (Args->DataSize < sizeof(UINT))
                return E_INVALIDARG;
            *(UINT *)Args->pData = ARRAYSIZE(Ps4D3d9Queries);
            return S_OK;
        case D3DDDICAPS_GETD3DQUERYDATA:
            if (Args->DataSize > sizeof(Ps4D3d9Queries) ||
                Args->DataSize % sizeof(Ps4D3d9Queries[0]) != 0)
                return E_INVALIDARG;
            CopyMemory(Args->pData, Ps4D3d9Queries, Args->DataSize);
            return S_OK;
        case D3DDDICAPS_GETDECODEGUIDCOUNT:
            if (Args->DataSize < sizeof(UINT))
                return E_INVALIDARG;
            *(UINT *)Args->pData =
                Adapter->PciDeviceId == 0x9923u ? 1u : 0u;
            return S_OK;
        case D3DDDICAPS_GETDECODEGUIDS:
            if (Adapter->PciDeviceId != 0x9923u && Args->DataSize != 0)
                return E_INVALIDARG;
            if (Args->DataSize < sizeof(Ps4D3d9H264Guid))
                return E_INVALIDARG;
            *(GUID *)Args->pData = Ps4D3d9H264Guid;
            return S_OK;
        case D3DDDICAPS_GETDECODERTFORMATCOUNT:
            if (Args->DataSize < sizeof(UINT))
                return E_INVALIDARG;
            *(UINT *)Args->pData =
                Adapter->PciDeviceId == 0x9923u ? 1u : 0u;
            return S_OK;
        case D3DDDICAPS_GETDECODERTFORMATS:
            if (Adapter->PciDeviceId != 0x9923u)
                return D3DERR_NOTAVAILABLE;
            if (Args->DataSize < sizeof(D3DDDIFORMAT))
                return E_INVALIDARG;
            *(D3DDDIFORMAT *)Args->pData = SOFTGPU_D3DDDIFMT_NV12;
            return S_OK;
        case D3DDDICAPS_GETDECODECOMPRESSEDBUFFERINFOCOUNT:
            if (Args->DataSize < sizeof(UINT))
                return E_INVALIDARG;
            *(UINT *)Args->pData =
                Adapter->PciDeviceId == 0x9923u ?
                ARRAYSIZE(Ps4D3d9DecodeBuffers) : 0u;
            return S_OK;
        case D3DDDICAPS_GETDECODECOMPRESSEDBUFFERINFO:
            if (Adapter->PciDeviceId != 0x9923u ||
                Args->DataSize != sizeof(Ps4D3d9DecodeBuffers))
                return D3DERR_NOTAVAILABLE;
            CopyMemory(Args->pData, Ps4D3d9DecodeBuffers, Args->DataSize);
            return S_OK;
        case D3DDDICAPS_GETDECODECONFIGURATIONCOUNT:
            if (Args->DataSize < sizeof(UINT))
                return E_INVALIDARG;
            *(UINT *)Args->pData =
                Adapter->PciDeviceId == 0x9923u ? 1u : 0u;
            return S_OK;
        case D3DDDICAPS_GETDECODECONFIGURATIONS:
            if (Adapter->PciDeviceId != 0x9923u ||
                Args->DataSize < sizeof(DXVADDI_CONFIGPICTUREDECODE))
                return D3DERR_NOTAVAILABLE;
            ZeroMemory(Args->pData, Args->DataSize);
            {
                DXVADDI_CONFIGPICTUREDECODE *Config =
                    (DXVADDI_CONFIGPICTUREDECODE *)Args->pData;
                Config->guidConfigBitstreamEncryption =
                    Ps4D3d9NoEncryptionGuid;
                Config->guidConfigMBcontrolEncryption =
                    Ps4D3d9NoEncryptionGuid;
                Config->guidConfigResidDiffEncryption =
                    Ps4D3d9NoEncryptionGuid;
                Config->ConfigBitstreamRaw = 2;
                Config->ConfigMinRenderTargetBuffCount = 5;
            }
            return S_OK;
        default:
            return E_NOTIMPL;
    }
}

static LONG APIENTRY
Ps4D3d9VideoEscape(
    PVOID Context,
    PVOID Data,
    ULONG Bytes,
    BOOL HardwareAccess)
{
    PS4_D3D9_DEVICE *Device = (PS4_D3D9_DEVICE *)Context;
    D3DDDICB_ESCAPE Escape = {0};
    HRESULT Hr;

    if (Device == NULL || Device->Callbacks.pfnEscapeCb == NULL)
        return STATUS_NOT_SUPPORTED;
    Escape.hDevice = Device->hRuntimeDevice;
    Escape.Flags.HardwareAccess = HardwareAccess != FALSE;
    Escape.pPrivateDriverData = Data;
    Escape.PrivateDriverDataSize = Bytes;
    Hr = Device->Callbacks.pfnEscapeCb(
        (HANDLE)(ULONG_PTR)Device->Adapter->hRTAdapter, &Escape);
    if (SUCCEEDED(Hr))
        return STATUS_SUCCESS;
    if (Hr == E_NOTIMPL)
        return STATUS_NOT_SUPPORTED;
    if (Hr == E_INVALIDARG)
        return STATUS_INVALID_PARAMETER;
    return STATUS_UNSUCCESSFUL;
}

static HRESULT
Ps4D3d9QueryHardware(PS4_D3D9_DEVICE *Device)
{
    D3DDDICB_ESCAPE Escape;
    HRESULT Hr;
    ULONG Required = PS4GPU_CAP_SDMA0 |
                     PS4GPU_CAP_GFX7_RING |
                     PS4GPU_CAP_GFX3D_PIPELINE |
                     PS4GPU_CAP_GFX3D_TEST_OK;

    if (Device == NULL || Device->Callbacks.pfnEscapeCb == NULL ||
        Device->Adapter == NULL)
        return D3DERR_NOTAVAILABLE;
    ZeroMemory(&Device->GpuInfo, sizeof(Device->GpuInfo));
    Device->GpuInfo.Header.Magic = PS4GPU_ESCAPE_MAGIC;
    Device->GpuInfo.Header.Op = PS4GPU_ESCAPE_OP_QUERY_INFO;
    Device->GpuInfo.Header.Size = sizeof(Device->GpuInfo);
    Device->GpuInfo.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    ZeroMemory(&Escape, sizeof(Escape));
    Escape.hDevice = Device->hRuntimeDevice;
    Escape.Flags.HardwareAccess = 1;
    Escape.pPrivateDriverData = &Device->GpuInfo;
    Escape.PrivateDriverDataSize = sizeof(Device->GpuInfo);
    Hr = Device->Callbacks.pfnEscapeCb(
        (HANDLE)(ULONG_PTR)Device->Adapter->hRTAdapter, &Escape);
    if (FAILED(Hr) ||
        Device->GpuInfo.Header.Status < 0 ||
        !Ps4D3d9DeviceIdSupported(Device->GpuInfo.PciVendorId,
                                   Device->GpuInfo.PciDeviceId) ||
        (Device->GpuInfo.Caps & Required) != Required)
        return D3DERR_NOTAVAILABLE;

    Device->HasUvdDecode =
        (Device->GpuInfo.Caps & PS4GPU_CAP_UVD_H264) != 0;
    Device->HardwareQualified = TRUE;
    if (Device->HasUvdDecode)
    {
        if (Ps4KmtOpenUvdRuntime(
                Ps4D3d9VideoEscape, Device, &Device->UvdTransport) < 0)
        {
            Device->UvdTransport = NULL;
            Device->HasUvdDecode = FALSE;
        }
    }
    return S_OK;
}

static HRESULT
Ps4D3d9EnsureCommandSpace(
    PS4_D3D9_DEVICE *Device,
    UINT Bytes,
    UINT Allocations,
    UINT Patches)
{
    if (Device == NULL || Device->CommandBuffer == NULL ||
        Bytes > Device->CommandBufferSize ||
        Allocations > Device->AllocationListSize ||
        Patches > Device->PatchLocationSize)
        return E_INVALIDARG;
    if (Device->CommandOffset + Bytes > Device->CommandBufferSize ||
        Device->AllocationCount + Allocations > Device->AllocationListSize ||
        Device->PatchCount + Patches > Device->PatchLocationSize)
    {
        HRESULT Hr;

        Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_FULL, Device->CommandOffset != 0);
        Hr = Ps4D3d9Flush(Device);
        if (FAILED(Hr))
            return Hr;
    }
    if (Bytes > Device->CommandBufferSize ||
        Allocations > Device->AllocationListSize ||
        Patches > Device->PatchLocationSize)
        return E_FAIL;
    return S_OK;
}

static UINT
Ps4D3d9AddAllocationRef(
    PS4_D3D9_DEVICE *Device,
    D3DKMT_HANDLE Allocation,
    BOOL Write)
{
    UINT Index;

    for (Index = 0; Index < Device->AllocationCount; ++Index)
    {
        if (Device->AllocationList[Index].hAllocation == Allocation)
        {
            if (Write)
                Device->AllocationList[Index].WriteOperation = 1;
            return Index;
        }
    }
    Index = Device->AllocationCount++;
    ZeroMemory(&Device->AllocationList[Index], sizeof(Device->AllocationList[Index]));
    Device->AllocationList[Index].hAllocation = Allocation;
    Device->AllocationList[Index].WriteOperation = Write ? 1 : 0;
    return Index;
}

static HRESULT
Ps4D3d9AddPatch(
    PS4_D3D9_DEVICE *Device,
    UINT CommandOffset,
    UINT FieldOffset,
    D3DKMT_HANDLE Allocation,
    UINT AllocationOffset,
    BOOL Write)
{
    D3DDDI_PATCHLOCATIONLIST *Patch;
    UINT Index;

    if (Allocation == 0)
        return E_INVALIDARG;
    if (Device->PatchCount >= Device->PatchLocationSize)
        return E_INVALIDARG;
    Index = Ps4D3d9AddAllocationRef(Device, Allocation, Write);
    Patch = &Device->PatchLocations[Device->PatchCount++];
    ZeroMemory(Patch, sizeof(*Patch));
    Patch->AllocationIndex = Index;
    Patch->AllocationOffset = AllocationOffset;
    Patch->PatchOffset = CommandOffset + FieldOffset;
    return S_OK;
}

static PS4_WDDM_3D_CMD *
Ps4D3d9NewCommand(
    PS4_D3D9_DEVICE *Device,
    ULONG Op,
    UINT Allocations,
    UINT Patches,
    UINT *Offset)
{
    PS4_WDDM_3D_CMD *Command;

    if (FAILED(Ps4D3d9EnsureCommandSpace(
            Device, sizeof(*Command), Allocations, Patches)))
        return NULL;
    *Offset = Device->CommandOffset;
    Command = (PS4_WDDM_3D_CMD *)((BYTE *)Device->CommandBuffer + *Offset);
    ZeroMemory(Command, sizeof(*Command));
    Command->Magic = PS4_WDDM_3D_CMD_MAGIC;
    Command->Version = PS4_WDDM_3D_CMD_VERSION |
        (Op == PS4_3D_OP_DRAW
         ? PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS : 0UL);
    Command->Op = Op;
    Command->Size = sizeof(*Command);
    return Command;
}

static VOID
Ps4D3d9UnmapConstants(PS4_D3D9_DEVICE *Device)
{
    if (Device->hMappedConstants == 0)
        return;
    Ps4D3d9UnlockAllocation(Device, Device->hMappedConstants);
    Device->hMappedConstants = 0;
    Device->MappedConstants = NULL;
}

HRESULT
Ps4D3d9Flush(PS4_D3D9_DEVICE *Device)
{
    D3DDDICB_RENDER Render;
    HRESULT Hr;

    if (Device == NULL || Device->hContext == NULL)
        return E_INVALIDARG;
    Ps4D3d9UnmapConstants(Device);
    Ps4D3d9ConstantRingSubmitted(&Device->ConstantRing);
    if (Device->CommandOffset == 0)
        return S_OK;
    if (Device->Callbacks.pfnRenderCb == NULL)
        return E_NOTIMPL;
    ZeroMemory(&Render, sizeof(Render));
    Render.CommandLength = Device->CommandOffset;
    Render.NumAllocations = Device->AllocationCount;
    Render.NumPatchLocations = Device->PatchCount;
    Render.NewCommandBufferSize = Device->CommandBufferSize;
    Render.NewAllocationListSize = Device->AllocationListSize;
    Render.NewPatchLocationListSize = Device->PatchLocationSize;
    Render.hContext = Device->hContext;
    Hr = Device->Callbacks.pfnRenderCb(Device->hRuntimeDevice, &Render);
    Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSHES, 1);
    if (FAILED(Hr))
    {
        Device->CommandOffset = 0;
        Device->AllocationCount = 0;
        Device->PatchCount = 0;
        return Ps4D3d9SetLastError(Device, Hr);
    }
    if (Render.pNewCommandBuffer == NULL ||
        Render.NewCommandBufferSize < sizeof(PS4_WDDM_3D_CMD) ||
        Render.pNewAllocationList == NULL ||
        Render.NewAllocationListSize < 1 ||
        Render.pNewPatchLocationList == NULL ||
        Render.NewPatchLocationListSize < 1)
        return Ps4D3d9SetLastError(Device, E_FAIL);

    Device->CommandBuffer = Render.pNewCommandBuffer;
    Device->CommandBufferSize = Render.NewCommandBufferSize;
    Device->AllocationList = Render.pNewAllocationList;
    Device->AllocationListSize = Render.NewAllocationListSize;
    Device->PatchLocations = Render.pNewPatchLocationList;
    Device->PatchLocationSize = Render.NewPatchLocationListSize;
    Device->CommandOffset = 0;
    Device->AllocationCount = 0;
    Device->PatchCount = 0;
    ++Device->Batch;
    return S_OK;
}

/* A lock waits only for submitted commands. Submit the queued ones first if they
 * use the allocation; a read has to wait only for those that write it. */
HRESULT
Ps4D3d9FlushIfQueued(
    PS4_D3D9_DEVICE *Device,
    D3DKMT_HANDLE Allocation,
    BOOL ReadOnly)
{
    UINT Index;

    for (Index = 0; Index < Device->AllocationCount; ++Index)
    {
        if (Device->AllocationList[Index].hAllocation == Allocation)
            return !ReadOnly || Device->AllocationList[Index].WriteOperation ?
                Ps4D3d9Flush(Device) : S_OK;
    }
    return S_OK;
}

static HRESULT
Ps4D3d9CreateResourceAllocation(
    PS4_D3D9_DEVICE *Device,
    PS4_D3D9_RESOURCE *Resource,
    UINT Index,
    D3DDDI_ALLOCATIONINFO *AllocationInfo,
    SOFTGPU_ALLOCATION_PRIVATE_DATA *PrivateData)
{
    PS4_D3D9_SUBRESOURCE *Subresource = &Resource->Subresources[Index];

    ZeroMemory(PrivateData, sizeof(*PrivateData));
    PrivateData->Magic = SOFTGPU_ALLOCATION_PRIVATE_MAGIC;
    PrivateData->Version = SOFTGPU_ALLOCATION_PRIVATE_VERSION;
    PrivateData->Width = Subresource->Surface.Width;
    PrivateData->Height = max(Subresource->Surface.Height, 1u);
    PrivateData->BitsPerPixel = Resource->BytesPerPixel * 8u;
    PrivateData->Pitch = Subresource->Layout.RowPitch;
    PrivateData->Format = Resource->Format;
    PrivateData->StorageHeight = Resource->Format == SOFTGPU_D3DDDIFMT_NV12 ?
        PrivateData->Height + (PrivateData->Height + 1u) / 2u :
        PrivateData->Height;
    PrivateData->PlaneCount =
        Resource->Format == SOFTGPU_D3DDDIFMT_NV12 ? 2u : 1u;
    PrivateData->PlanePitches[0] = Subresource->Layout.RowPitch;
    if (PrivateData->PlaneCount > 1)
    {
        PrivateData->PlaneOffsets[1] =
            PrivateData->Height * PrivateData->Pitch;
        PrivateData->PlanePitches[1] = PrivateData->Pitch;
    }

    ZeroMemory(AllocationInfo, sizeof(*AllocationInfo));
    AllocationInfo->pPrivateDriverData = PrivateData;
    AllocationInfo->PrivateDriverDataSize = sizeof(*PrivateData);
    AllocationInfo->VidPnSourceId = Resource->Flags.Primary ?
        Device->Adapter->VidPnSourceId : 0;
    AllocationInfo->Flags.Primary = Resource->Flags.Primary ? 1 : 0;
    Subresource->AllocationInfo = *AllocationInfo;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9CreateResource(HANDLE hDevice, D3DDDIARG_CREATERESOURCE *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Resource = NULL;
    D3DDDI_ALLOCATIONINFO *Allocations = NULL;
    SOFTGPU_ALLOCATION_PRIVATE_DATA *Private = NULL;
    SOFTGPU_LINEAR_ALLOCATION_DATA *Linear = NULL;
    D3DDDICB_ALLOCATE Allocate;
    D3DDDICB_DEALLOCATE Deallocate;
    UINT Index, BytesPerPixel, TotalBytes = 0;
    BOOL BlockCompressed, LinearResource, DisplayPrivate;
    HRESULT Hr = E_INVALIDARG;

    if (Device == NULL || Args == NULL || Args->pSurfList == NULL ||
        Args->hResource == NULL || Args->SurfCount == 0 ||
        Args->SurfCount != 1 ||
        Device->ResourceCount >= PS4_D3D9_MAX_RESOURCES ||
        Args->MultisampleType != D3DDDIMULTISAMPLE_NONE ||
        Args->MultisampleQuality != 0 ||
        Args->MipLevels != 1 ||
        Args->Flags.CubeMap || Args->Flags.Volume ||
        (Args->Rotation != 0 &&
         Args->Rotation != D3DDDI_ROTATION_IDENTITY))
        return E_INVALIDARG;

    if (Ps4D3d9MapFormat(Args->Format, &BytesPerPixel, &BlockCompressed) ==
            PS4_3D_FMT_UNKNOWN &&
        BytesPerPixel == 0)
        return D3DERR_NOTAVAILABLE;
    Resource = (PS4_D3D9_RESOURCE *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY,
        sizeof(*Resource) +
        (SIZE_T)Args->SurfCount * sizeof(Resource->Subresources[0]));
    if (Resource == NULL)
        return E_OUTOFMEMORY;
    Resource->Subresources = (PS4_D3D9_SUBRESOURCE *)(Resource + 1);
    Allocations = (D3DDDI_ALLOCATIONINFO *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY,
        (SIZE_T)Args->SurfCount * sizeof(*Allocations));
    Private = (SOFTGPU_ALLOCATION_PRIVATE_DATA *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY,
        (SIZE_T)Args->SurfCount * sizeof(*Private));
    Linear = (SOFTGPU_LINEAR_ALLOCATION_DATA *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY,
        (SIZE_T)Args->SurfCount * sizeof(*Linear));
    if (Allocations == NULL || Private == NULL || Linear == NULL)
    {
        Hr = E_OUTOFMEMORY;
        goto Cleanup;
    }

    Resource->Magic = PS4_D3D9_RESOURCE_MAGIC;
    Resource->Device = Device;
    Resource->hRuntimeResource = Args->hResource;
    Resource->Format = Args->Format;
    Resource->Ps4Format = Ps4D3d9MapFormat(
        Args->Format, &Resource->BytesPerPixel, &BlockCompressed);
    Resource->Pool = Args->Pool;
    Resource->Flags = Args->Flags;
    Resource->Fvf = Args->Fvf;
    Resource->Width = Args->pSurfList[0].Width;
    Resource->Height = Args->pSurfList[0].Height;
    Resource->Depth = max(Args->pSurfList[0].Depth, 1u);
    Resource->SubresourceCount = Args->SurfCount;
    Resource->MipLevels = Args->MipLevels;
    Resource->IsCube = Args->Flags.CubeMap;
    Resource->IsVolume = Args->Flags.Volume;
    Resource->Priority = 0x7fffffffUL;
    LinearResource = Args->Flags.VertexBuffer || Args->Flags.IndexBuffer;
    DisplayPrivate =
        Args->Format == D3DDDIFMT_A8R8G8B8 ||
        Args->Format == D3DDDIFMT_X8R8G8B8 ||
        Args->Format == SOFTGPU_D3DDDIFMT_NV12 ||
        (Args->Format >= D3DDDIFMT_DXVACOMPBUFFER_BASE &&
         Args->Format <= D3DDDIFMT_DXVA_RESERVED31);

    for (Index = 0; Index < Args->SurfCount; ++Index)
    {
        PS4_D3D9_SUBRESOURCE *Subresource = &Resource->Subresources[Index];
        UINT Width = Args->pSurfList[Index].Width;
        UINT Height = max(Args->pSurfList[Index].Height, 1u);
        UINT Depth = max(Args->pSurfList[Index].Depth, 1u);
        UINT PlanHeight = Args->Format == SOFTGPU_D3DDDIFMT_NV12 ?
            Height + (Height + 1u) / 2u : Height;

        Subresource->Surface = Args->pSurfList[Index];
        if (!Ps4D3d9PlanResource(
                Width, PlanHeight, Depth, Resource->BytesPerPixel, 1,
                BlockCompressed,
                Args->Flags.RenderTarget || Args->Flags.Primary,
                &Subresource->Layout))
        {
            Hr = E_OUTOFMEMORY;
            goto Cleanup;
        }
        if (Args->Format == D3DDDIFMT_D24S8)
        {
            UINT DepthStencilBytes;
            if (!Ps4D3d9DepthStencilBytes(
                    Subresource->Layout.RowPitch, Height, TRUE,
                    &DepthStencilBytes) ||
                !Ps4D3d9AlignUp(
                    DepthStencilBytes, PS4D3D9_PAGE_SIZE,
                    &Subresource->Layout.StorageBytes))
            {
                Hr = E_OUTOFMEMORY;
                goto Cleanup;
            }
            Subresource->Layout.SubresourceBytes = DepthStencilBytes;
        }
        if (TotalBytes > PS4D3D9_MAX_RESOURCE_BYTES -
                         Subresource->Layout.StorageBytes)
        {
            Hr = E_OUTOFMEMORY;
            goto Cleanup;
        }
        TotalBytes += Subresource->Layout.StorageBytes;
        if (LinearResource || !DisplayPrivate)
        {
            UINT Aligned;
            if (!Ps4D3d9AlignUp(Subresource->Layout.StorageBytes,
                                PS4D3D9_PAGE_SIZE, &Aligned))
            {
                Hr = E_OUTOFMEMORY;
                goto Cleanup;
            }
            Linear[Index].Size = Aligned;
            Allocations[Index].pPrivateDriverData = &Linear[Index].Size;
            Allocations[Index].PrivateDriverDataSize =
                sizeof(Linear[Index].Size);
        }
        else
        {
            Hr = Ps4D3d9CreateResourceAllocation(
                Device, Resource, Index, &Allocations[Index], &Private[Index]);
            if (FAILED(Hr))
                goto Cleanup;
        }
    }

    if (Device->Callbacks.pfnAllocateCb == NULL ||
        Device->Callbacks.pfnDeallocateCb == NULL)
    {
        Hr = E_NOTIMPL;
        goto Cleanup;
    }
    EnterCriticalSection(&Device->Lock);
    ZeroMemory(&Allocate, sizeof(Allocate));
    Allocate.hResource = Resource->hRuntimeResource;
    Allocate.NumAllocations = Resource->SubresourceCount;
    Allocate.pAllocationInfo = Allocations;
    Hr = Device->Callbacks.pfnAllocateCb(Device->hRuntimeDevice, &Allocate);
    if (FAILED(Hr))
    {
        LeaveCriticalSection(&Device->Lock);
        goto Cleanup;
    }
    Resource->hKMResource = Allocate.hKMResource;
    if (Resource->hKMResource == 0)
    {
        Hr = E_FAIL;
        goto AllocationFailure;
    }
    for (Index = 0; Index < Resource->SubresourceCount; ++Index)
    {
        if (Allocations[Index].hAllocation == 0)
        {
            Hr = E_FAIL;
            goto AllocationFailure;
        }
        Resource->Subresources[Index].hAllocation =
            Allocations[Index].hAllocation;
    }
    Resource->Next = Device->Resources;
    Device->Resources = Resource;
    ++Device->ResourceCount;
    Args->hResource = (HANDLE)Resource;
    Resource = NULL;
    LeaveCriticalSection(&Device->Lock);
    Hr = S_OK;
    goto Cleanup;

AllocationFailure:
    ZeroMemory(&Deallocate, sizeof(Deallocate));
    Deallocate.hResource = Resource->hRuntimeResource;
    (VOID)Device->Callbacks.pfnDeallocateCb(
        Device->hRuntimeDevice, &Deallocate);
    LeaveCriticalSection(&Device->Lock);

Cleanup:
    HeapFree(GetProcessHeap(), 0, Linear);
    HeapFree(GetProcessHeap(), 0, Private);
    HeapFree(GetProcessHeap(), 0, Allocations);
    if (Resource != NULL)
    {
        Resource->Magic = 0;
        HeapFree(GetProcessHeap(), 0, Resource);
    }
    return Hr;
}

static HRESULT APIENTRY
Ps4D3d9DestroyResource(HANDLE hDevice, HANDLE hResource)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Resource, **Link;
    D3DDDICB_DEALLOCATE Deallocate;
    UINT Index;
    HRESULT Hr = S_OK;

    if (Device == NULL || hResource == NULL)
        return E_INVALIDARG;
    EnterCriticalSection(&Device->Lock);
    Resource = Ps4D3d9Resource(Device, hResource);
    if (Resource == NULL)
        Hr = E_INVALIDARG;
    else if (Resource->OperationReferences != 0)
        Hr = D3DERR_WASSTILLDRAWING;
    else
    {
        for (Index = 0; Index < Resource->SubresourceCount; ++Index)
        {
            if (Resource->Subresources[Index].Locked)
            {
                Hr = E_FAIL;
                break;
            }
        }
    }
    if (SUCCEEDED(Hr))
    {
        for (Link = &Device->Resources;
             *Link != NULL;
             Link = &(*Link)->Next)
        {
            if (*Link == Resource)
            {
                *Link = Resource->Next;
                break;
            }
        }
        ZeroMemory(&Deallocate, sizeof(Deallocate));
        Deallocate.hResource = Resource->hRuntimeResource;
        if (Device->Callbacks.pfnDeallocateCb == NULL)
            Hr = E_NOTIMPL;
        else
            Hr = Device->Callbacks.pfnDeallocateCb(
                Device->hRuntimeDevice, &Deallocate);
        if (SUCCEEDED(Hr))
        {
            --Device->ResourceCount;
            Resource->Magic = 0;
            HeapFree(GetProcessHeap(), 0, Resource);
        }
        else
        {
            Resource->Next = Device->Resources;
            Device->Resources = Resource;
        }
    }
    LeaveCriticalSection(&Device->Lock);
    return Hr;
}

static HRESULT APIENTRY
Ps4D3d9Lock(HANDLE hDevice, D3DDDIARG_LOCK *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Resource;
    PS4_D3D9_SUBRESOURCE *Subresource;
    HRESULT Hr;

    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    Resource = Ps4D3d9Resource(Device, Args->hResource);
    if (Resource == NULL || Args->SubResourceIndex >= Resource->SubresourceCount)
        return E_INVALIDARG;
    Subresource = &Resource->Subresources[Args->SubResourceIndex];
    if (Subresource->Locked)
        return E_FAIL;
    /* With NOOVERWRITE the caller leaves the data of queued draws alone. */
    if (!Args->Flags.NoOverwrite)
    {
        const UINT64 Batch = Device->Batch;

        Hr = Ps4D3d9FlushIfQueued(
            Device, Subresource->hAllocation, Args->Flags.ReadOnly != 0);
        if (FAILED(Hr))
            return Hr;
        Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_MAP, Device->Batch != Batch);
    }
    Hr = Ps4D3d9LockAllocation(
        Device, Subresource->hAllocation,
        Args->Flags.ReadOnly != 0,
        Args->Flags.DoNotWait != 0,
        &Args->pSurfData);
    if (SUCCEEDED(Hr))
    {
        Subresource->Locked = TRUE;
        Subresource->MappedData = Args->pSurfData;
        Args->Pitch = Subresource->Layout.RowPitch;
        Args->SlicePitch = Subresource->Layout.SlicePitch;
    }
    return Hr;
}

static HRESULT APIENTRY
Ps4D3d9Unlock(HANDLE hDevice, CONST D3DDDIARG_UNLOCK *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Resource;
    PS4_D3D9_SUBRESOURCE *Subresource;

    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    Resource = Ps4D3d9Resource(Device, Args->hResource);
    if (Resource == NULL || Args->SubResourceIndex >= Resource->SubresourceCount)
        return E_INVALIDARG;
    Subresource = &Resource->Subresources[Args->SubResourceIndex];
    if (!Subresource->Locked)
        return E_FAIL;
    Ps4D3d9UnlockAllocation(Device, Subresource->hAllocation);
    Subresource->Locked = FALSE;
    Subresource->MappedData = NULL;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9Blt(HANDLE hDevice, CONST D3DDDIARG_BLT *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_WDDM_3D_CMD *Command;
    PS4_D3D9_RESOURCE *Source, *Destination;
    UINT Offset;

    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    Source = Ps4D3d9Resource(Device, Args->hSrcResource);
    Destination = Ps4D3d9Resource(Device, Args->hDstResource);
    if (Source == NULL || Destination == NULL ||
        Args->SrcSubResourceIndex >= Source->SubresourceCount ||
        Args->DstSubResourceIndex >= Destination->SubresourceCount ||
        Source->Ps4Format == PS4_3D_FMT_UNKNOWN ||
        Source->Ps4Format != Destination->Ps4Format)
        return E_INVALIDARG;
    Command = Ps4D3d9NewCommand(Device, PS4_3D_OP_BLT_CONVERT, 2, 2, &Offset);
    if (Command == NULL)
        return E_FAIL;
    Command->CopyFormat = Source->Ps4Format;
    Command->SrcPitchBytes =
        Source->Subresources[Args->SrcSubResourceIndex].Layout.RowPitch;
    Command->DstPitchBytes =
        Destination->Subresources[Args->DstSubResourceIndex].Layout.RowPitch;
    Command->SrcWidth = Source->Subresources[Args->SrcSubResourceIndex].Surface.Width;
    Command->SrcHeight = Source->Subresources[Args->SrcSubResourceIndex].Surface.Height;
    Command->DstWidth = Destination->Subresources[Args->DstSubResourceIndex].Surface.Width;
    Command->DstHeight = Destination->Subresources[Args->DstSubResourceIndex].Surface.Height;
    Command->SrcX = Args->SrcRect.left;
    Command->SrcY = Args->SrcRect.top;
    Command->SrcRight = Args->SrcRect.right;
    Command->SrcBottom = Args->SrcRect.bottom;
    Command->DstX = Args->DstRect.left;
    Command->DstY = Args->DstRect.top;
    Command->DstRight = Args->DstRect.right;
    Command->DstBottom = Args->DstRect.bottom;
    Command->CopyBpp = Source->BytesPerPixel;
    Command->BltLinearFilter = Args->Flags.Linear ? 1 : 0;
    if (FAILED(Ps4D3d9AddPatch(Device, Offset,
            FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress),
            Source->Subresources[Args->SrcSubResourceIndex].hAllocation, 0, FALSE)) ||
        FAILED(Ps4D3d9AddPatch(Device, Offset,
            FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress),
            Destination->Subresources[Args->DstSubResourceIndex].hAllocation, 0, TRUE)))
        return E_INVALIDARG;
    Device->CommandOffset += sizeof(*Command);
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9Clear(
    HANDLE hDevice,
    CONST D3DDDIARG_CLEAR *Args,
    UINT RectCount,
    CONST RECT *Rects)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_WDDM_3D_CMD *Command;
    UINT Offset;
    HRESULT Hr = S_OK;

    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    if (RectCount != 0 &&
        (Rects == NULL || RectCount != 1 ||
         Rects[0].left != 0 || Rects[0].top != 0))
        return E_NOTIMPL;
    if ((Args->Flags & D3DCLEAR_TARGET) != 0)
    {
        PS4_D3D9_RESOURCE *Target = Device->RenderTarget;
        if (Target == NULL || Target->Ps4Format == PS4_3D_FMT_UNKNOWN)
            return E_INVALIDARG;
        Command = Ps4D3d9NewCommand(
            Device, PS4_3D_OP_CLEAR_RTV, 1, 1, &Offset);
        if (Command == NULL)
            return E_FAIL;
        Command->RtvAddress = 0;
        Command->RtvFormat = Target->Ps4Format;
        Command->RtvWidth = Target->Width;
        Command->RtvHeight = Target->Height;
        Command->RtvPitchBytes =
            Target->Subresources[0].Layout.RowPitch;
        Command->ClearColor[0] =
            ((Args->FillColor >> 16) & 0xffu) / 255.0f;
        Command->ClearColor[1] =
            ((Args->FillColor >> 8) & 0xffu) / 255.0f;
        Command->ClearColor[2] =
            (Args->FillColor & 0xffu) / 255.0f;
        Command->ClearColor[3] =
            ((Args->FillColor >> 24) & 0xffu) / 255.0f;
        Command->ClearFlags = 0;
        Hr = Ps4D3d9AddPatch(Device, Offset,
            FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress),
            Target->Subresources[0].hAllocation, 0, TRUE);
        if (FAILED(Hr))
            return Hr;
        Device->CommandOffset += sizeof(*Command);
    }
    if ((Args->Flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) != 0)
    {
        PS4_D3D9_RESOURCE *Depth = Device->DepthStencil;
        if (Depth == NULL || Depth->Ps4Format == PS4_3D_FMT_UNKNOWN)
            return E_INVALIDARG;
        Command = Ps4D3d9NewCommand(
            Device, PS4_3D_OP_CLEAR_DSV, 1, 1, &Offset);
        if (Command == NULL)
            return E_FAIL;
        Command->DsvFormat = Depth->Ps4Format;
        Command->DsvWidth = Depth->Width;
        Command->DsvHeight = Depth->Height;
        Command->DsvPitchBytes =
            Depth->Subresources[0].Layout.RowPitch;
        Command->ClearDepth = Args->FillDepth;
        Command->ClearStencil = Args->FillStencil;
        Command->ClearFlags =
            ((Args->Flags & D3DCLEAR_ZBUFFER) ? PS4_3D_CLEAR_DEPTH : 0u) |
            ((Args->Flags & D3DCLEAR_STENCIL) ? PS4_3D_CLEAR_STENCIL : 0u);
        Hr = Ps4D3d9AddPatch(Device, Offset,
            FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress),
            Depth->Subresources[0].hAllocation, 0, TRUE);
        if (FAILED(Hr))
            return Hr;
        Device->CommandOffset += sizeof(*Command);
    }
    return Hr;
}

static ULONG
Ps4D3d9Topology(D3DPRIMITIVETYPE Type)
{
    switch (Type)
    {
        case D3DPT_POINTLIST: return PS4_3D_TOPO_POINTLIST;
        case D3DPT_LINELIST: return PS4_3D_TOPO_LINELIST;
        case D3DPT_LINESTRIP: return PS4_3D_TOPO_LINESTRIP;
        case D3DPT_TRIANGLELIST: return PS4_3D_TOPO_TRILIST;
        case D3DPT_TRIANGLESTRIP: return PS4_3D_TOPO_TRISTRIP;
        case D3DPT_TRIANGLEFAN:
        default: return 0;
    }
}

static VOID
Ps4D3d9UpdateFixedConstants(PS4_D3D9_DEVICE *Device)
{
    if (Device->VertexShader == NULL &&
        (Device->Fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW)
    {
        D3DMATRIX WorldView = {0};
        D3DMATRIX Combined = {0};
        const D3DMATRIX *Matrices[] =
        {
            &Device->Transforms[D3DTS_WORLD],
            &Device->Transforms[D3DTS_VIEW],
            &Device->Transforms[D3DTS_PROJECTION]
        };
        UINT Row, Column, K;
        for (Row = 0; Row < 4; ++Row)
            for (Column = 0; Column < 4; ++Column)
                for (K = 0; K < 4; ++K)
                    WorldView.m[Row][Column] +=
                        Matrices[0]->m[Row][K] *
                        Matrices[1]->m[K][Column];
        for (Row = 0; Row < 4; ++Row)
            for (Column = 0; Column < 4; ++Column)
                for (K = 0; K < 4; ++K)
                    Combined.m[Row][Column] +=
                        WorldView.m[Row][K] *
                        Matrices[2]->m[K][Column];
        for (Row = 0; Row < 4; ++Row)
            for (Column = 0; Column < 4; ++Column)
                Device->VertexConstants[Row][Column] =
                    Combined.m[Row][Column];
    }
    else if (Device->VertexShader == NULL)
    {
        FLOAT Width = (FLOAT)Device->Viewport.Width;
        FLOAT Height = (FLOAT)Device->Viewport.Height;
        FLOAT X = (FLOAT)Device->Viewport.X;
        FLOAT Y = (FLOAT)Device->Viewport.Y;

        Device->VertexConstants[0][0] = 2.0f / Width;
        Device->VertexConstants[0][1] = -2.0f / Height;
        Device->VertexConstants[0][2] = -1.0f - 2.0f * X / Width;
        Device->VertexConstants[0][3] = 1.0f + 2.0f * Y / Height;
        Device->VertexConstants[1][0] =
            Device->Viewport.MaxZ - Device->Viewport.MinZ;
        Device->VertexConstants[1][3] = Device->Viewport.MinZ;
    }
    if (Device->VertexShader == NULL)
    {
        Device->VertexConstants[2][0] = 1.0f;
        Device->VertexConstants[2][1] = 1.0f;
        Device->VertexConstants[2][2] = 1.0f;
        Device->VertexConstants[2][3] = 1.0f;
    }
}

/* Every queued draw reads its own slot, because the GPU runs the draws of a batch
 * only after the last of them has been queued. Can submit the queued commands. */
static HRESULT
Ps4D3d9UploadConstants(PS4_D3D9_DEVICE *Device)
{
    PS4D3D9_CONSTANT_RING *Ring = &Device->ConstantRing;
    uint32_t Buffer, Slot;
    BYTE *Data;
    HRESULT Hr;

    if (Ring->Uploaded &&
        memcmp(Device->UploadedVertexConstants, Device->VertexConstants,
               sizeof(Device->VertexConstants)) == 0 &&
        memcmp(Device->UploadedPixelConstants, Device->PixelConstants,
               sizeof(Device->PixelConstants)) == 0)
        return S_OK;

    if (!Ps4D3d9ConstantRingNext(Ring, &Buffer, &Slot))
    {
        Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_FULL, Device->CommandOffset != 0);
        Hr = Ps4D3d9Flush(Device);
        if (FAILED(Hr))
            return Hr;
        (VOID)Ps4D3d9ConstantRingNext(Ring, &Buffer, &Slot);
    }
    if (Device->hMappedConstants != Device->hConstants[Buffer])
    {
        Ps4D3d9UnmapConstants(Device);
        /* Waits until the GPU has finished the last batch that used the buffer. */
        Hr = Ps4D3d9LockAllocation(
            Device, Device->hConstants[Buffer], FALSE, FALSE, (VOID **)&Data);
        if (FAILED(Hr))
            return Hr;
        Device->hMappedConstants = Device->hConstants[Buffer];
        Device->MappedConstants = Data;
        if (Data == NULL)
        {
            Ps4D3d9UnmapConstants(Device);
            return E_FAIL;
        }
    }
    Data = Device->MappedConstants + Slot * PS4D3D9_CONSTANT_SLOT_BYTES;
    CopyMemory(Data, Device->VertexConstants, sizeof(Device->VertexConstants));
    CopyMemory(Data + PS4D3D9_CONSTANT_PIXEL_OFFSET,
               Device->PixelConstants, sizeof(Device->PixelConstants));
    CopyMemory(Device->UploadedVertexConstants, Device->VertexConstants,
               sizeof(Device->VertexConstants));
    CopyMemory(Device->UploadedPixelConstants, Device->PixelConstants,
               sizeof(Device->PixelConstants));
    Ps4D3d9ConstantRingUploaded(Ring, Buffer, Slot);
    return S_OK;
}

/* Reserve a draw record and the constants it reads. */
static PS4_WDDM_3D_CMD *
Ps4D3d9NewDraw(PS4_D3D9_DEVICE *Device, UINT Bindings, UINT *Offset)
{
    /* Make room first: a flush between the upload and the record would free the
     * slot. The space check of the record cannot flush again. */
    if (FAILED(Ps4D3d9EnsureCommandSpace(
            Device, sizeof(PS4_WDDM_3D_CMD), Bindings, Bindings)) ||
        FAILED(Ps4D3d9UploadConstants(Device)))
        return NULL;
    Device->ConstantRing.Queued[Device->ConstantRing.Buffer] = 1;
    return Ps4D3d9NewCommand(
        Device, PS4_3D_OP_DRAW, Bindings, Bindings, Offset);
}

static HRESULT
Ps4D3d9PatchConstants(
    PS4_D3D9_DEVICE *Device,
    PS4_WDDM_3D_CMD *Command,
    UINT Offset)
{
    const PS4D3D9_CONSTANT_RING *Ring = &Device->ConstantRing;
    const UINT SlotOffset = Ring->Slot * PS4D3D9_CONSTANT_SLOT_BYTES;
    HRESULT Hr;

    Command->VsCbs[0].ByteSize = sizeof(Device->VertexConstants);
    Hr = Ps4D3d9AddPatch(Device, Offset,
        FIELD_OFFSET(PS4_WDDM_3D_CMD, VsCbs) +
            FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address),
        Device->hConstants[Ring->Buffer], SlotOffset, FALSE);
    if (FAILED(Hr))
        return Hr;
    Command->PsCbs[0].ByteSize = sizeof(Device->PixelConstants);
    return Ps4D3d9AddPatch(Device, Offset,
        FIELD_OFFSET(PS4_WDDM_3D_CMD, PsCbs) +
            FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address),
        Device->hConstants[Ring->Buffer],
        SlotOffset + PS4D3D9_CONSTANT_PIXEL_OFFSET, FALSE);
}

static HRESULT
Ps4D3d9PopulateShaderBinding(
    const PS4_D3D9_SHADER *Shader,
    PS4_3D_SHADER_BINDING *Binding)
{
    if (Shader == NULL || Shader->hCodeAllocation == 0)
        return E_INVALIDARG;
    ZeroMemory(Binding, sizeof(*Binding));
    Binding->CodeSizeBytes = Shader->Program.CodeBytes;
    Binding->PgmRsrc1 = Shader->Program.PgmRsrc1;
    Binding->PgmRsrc2 = Shader->Program.PgmRsrc2;
    Binding->ParamCount = Shader->Program.ParamCount;
    Binding->PsInputEna = Shader->Program.PsInputEna;
    CopyMemory(Binding->PsInputCntl,
               Shader->Program.PsInputCntl,
               sizeof(Binding->PsInputCntl));
    return S_OK;
}

static ULONG
Ps4D3d9BlendFactor(D3DBLEND Blend)
{
    switch (Blend)
    {
        case D3DBLEND_ZERO: return PS4_3D_BLEND_ZERO;
        case D3DBLEND_ONE: return PS4_3D_BLEND_ONE;
        case D3DBLEND_SRCCOLOR: return PS4_3D_BLEND_SRC_COLOR;
        case D3DBLEND_INVSRCCOLOR: return PS4_3D_BLEND_INV_SRC_COLOR;
        case D3DBLEND_SRCALPHA: return PS4_3D_BLEND_SRC_ALPHA;
        case D3DBLEND_INVSRCALPHA: return PS4_3D_BLEND_INV_SRC_ALPHA;
        case D3DBLEND_DESTCOLOR: return PS4_3D_BLEND_DEST_COLOR;
        case D3DBLEND_INVDESTCOLOR: return PS4_3D_BLEND_INV_DEST_COLOR;
        case D3DBLEND_DESTALPHA: return PS4_3D_BLEND_DEST_ALPHA;
        case D3DBLEND_INVDESTALPHA: return PS4_3D_BLEND_INV_DEST_ALPHA;
        case D3DBLEND_SRCALPHASAT: return PS4_3D_BLEND_SRC_ALPHA_SAT;
        default: return PS4_3D_BLEND_ONE;
    }
}

static ULONG
Ps4D3d9Compare(D3DCMPFUNC Function)
{
    switch (Function)
    {
        case D3DCMP_NEVER: return PS4_3D_CMP_NEVER;
        case D3DCMP_LESS: return PS4_3D_CMP_LESS;
        case D3DCMP_EQUAL: return PS4_3D_CMP_EQUAL;
        case D3DCMP_LESSEQUAL: return PS4_3D_CMP_LESS_EQUAL;
        case D3DCMP_GREATER: return PS4_3D_CMP_GREATER;
        case D3DCMP_NOTEQUAL: return PS4_3D_CMP_NOT_EQUAL;
        case D3DCMP_GREATEREQUAL: return PS4_3D_CMP_GREATER_EQUAL;
        case D3DCMP_ALWAYS: return PS4_3D_CMP_ALWAYS;
        default: return PS4_3D_CMP_LESS_EQUAL;
    }
}

static ULONG
Ps4D3d9Address(D3DTEXTUREADDRESS Address)
{
    switch (Address)
    {
        case D3DTADDRESS_WRAP: return PS4_3D_ADDR_WRAP;
        case D3DTADDRESS_MIRROR: return PS4_3D_ADDR_MIRROR;
        case D3DTADDRESS_CLAMP: return PS4_3D_ADDR_CLAMP;
        case D3DTADDRESS_BORDER: return PS4_3D_ADDR_BORDER;
        case D3DTADDRESS_MIRRORONCE: return PS4_3D_ADDR_MIRROR_ONCE;
        default: return PS4_3D_ADDR_CLAMP;
    }
}

static ULONG
Ps4D3d9StencilOp(D3DSTENCILOP Op)
{
    switch (Op)
    {
        case D3DSTENCILOP_KEEP: return PS4_3D_STENCIL_OP_KEEP;
        case D3DSTENCILOP_ZERO: return PS4_3D_STENCIL_OP_ZERO;
        case D3DSTENCILOP_REPLACE: return PS4_3D_STENCIL_OP_REPLACE;
        case D3DSTENCILOP_INCRSAT: return PS4_3D_STENCIL_OP_INCR_SAT;
        case D3DSTENCILOP_DECRSAT: return PS4_3D_STENCIL_OP_DECR_SAT;
        case D3DSTENCILOP_INVERT: return PS4_3D_STENCIL_OP_INVERT;
        case D3DSTENCILOP_INCR: return PS4_3D_STENCIL_OP_INCR;
        case D3DSTENCILOP_DECR: return PS4_3D_STENCIL_OP_DECR;
        default: return PS4_3D_STENCIL_OP_KEEP;
    }
}

static HRESULT
Ps4D3d9Draw(
    PS4_D3D9_DEVICE *Device,
    D3DPRIMITIVETYPE Primitive,
    UINT Start,
    UINT Count,
    INT BaseVertex,
    PS4_D3D9_RESOURCE *Indices)
{
    PS4_WDDM_3D_CMD *Command;
    PS4_D3D9_SHADER *Vs = Device->VertexShader != NULL ?
        Device->VertexShader : Device->FixedVertexShader;
    PS4_D3D9_SHADER *Ps = Device->PixelShader != NULL ?
        Device->PixelShader : Device->FixedPixelShader;
    PS4_D3D9_RESOURCE *Target = Device->RenderTarget;
    UINT Offset, Index, Bindings = 6, Patches = 0;
    HRESULT Hr;

    if (Device->HardwareQualified == FALSE || Vs == NULL || Ps == NULL ||
        Target == NULL || Count == 0 ||
        Ps4D3d9Topology(Primitive) == 0)
        return D3DERR_INVALIDCALL;
    Hr = Ps4D3d9EnsureShader(Device, Vs);
    if (FAILED(Hr))
        return Hr;
    Hr = Ps4D3d9EnsureShader(Device, Ps);
    if (FAILED(Hr))
        return Hr;
    for (Index = 0; Index < PS4D3D9_MAX_VERTEX_STREAMS; ++Index)
        if (Device->Streams[Index] != NULL)
            ++Bindings;
    if (Indices != NULL)
        ++Bindings;
    for (Index = 0; Index < 8; ++Index)
        if (Device->Textures[Index] != NULL)
            ++Bindings;
    Patches = Bindings;
    Ps4UmdStatsAdd(PS4_UMD_STAT_DRAWS, 1);
    Ps4D3d9UpdateFixedConstants(Device);
    Command = Ps4D3d9NewDraw(Device, Patches, &Offset);
    if (Command == NULL)
        return E_FAIL;

    Command->RtvFormat = Target->Ps4Format;
    Command->RtvWidth = Target->Width;
    Command->RtvHeight = Target->Height;
    Command->RtvPitchBytes =
        Target->Subresources[0].Layout.RowPitch;
    Command->ColorWriteMask =
        Device->RenderStates[D3DRS_COLORWRITEENABLE] & 0xfu;
    Command->Blend.SrcBlend =
        Ps4D3d9BlendFactor((D3DBLEND)Device->RenderStates[D3DRS_SRCBLEND]);
    Command->Blend.DestBlend =
        Ps4D3d9BlendFactor((D3DBLEND)Device->RenderStates[D3DRS_DESTBLEND]);
    Command->Blend.BlendOp = PS4_3D_BLEND_OP_ADD;
    Command->Blend.SrcBlendAlpha =
        Ps4D3d9BlendFactor((D3DBLEND)Device->RenderStates[D3DRS_SRCBLENDALPHA]);
    Command->Blend.DestBlendAlpha =
        Ps4D3d9BlendFactor((D3DBLEND)Device->RenderStates[D3DRS_DESTBLENDALPHA]);
    Command->Blend.BlendOpAlpha = PS4_3D_BLEND_OP_ADD;
    Command->DepthFunc =
        Ps4D3d9Compare((D3DCMPFUNC)Device->RenderStates[D3DRS_ZFUNC]);
    Command->CullMode =
        Device->RenderStates[D3DRS_CULLMODE] == D3DCULL_NONE ?
            PS4_3D_CULL_NONE : PS4_3D_CULL_BACK;
    Command->FrontStencil.Func =
        Ps4D3d9Compare((D3DCMPFUNC)Device->RenderStates[D3DRS_STENCILFUNC]);
    Command->FrontStencil.FailOp =
        Ps4D3d9StencilOp((D3DSTENCILOP)Device->RenderStates[D3DRS_STENCILFAIL]);
    Command->FrontStencil.DepthFailOp =
        Ps4D3d9StencilOp((D3DSTENCILOP)Device->RenderStates[D3DRS_STENCILZFAIL]);
    Command->FrontStencil.PassOp =
        Ps4D3d9StencilOp((D3DSTENCILOP)Device->RenderStates[D3DRS_STENCILPASS]);
    Command->StencilRef = Device->RenderStates[D3DRS_STENCILREF];
    Command->StencilReadMask = Device->RenderStates[D3DRS_STENCILMASK];
    Command->StencilWriteMask = Device->RenderStates[D3DRS_STENCILWRITEMASK];
    Command->ViewportX = Device->Viewport.X;
    Command->ViewportY = Device->Viewport.Y;
    Command->ViewportWidth = Device->Viewport.Width;
    Command->ViewportHeight = Device->Viewport.Height;
    Command->ViewportMinDepth = Device->Viewport.MinZ;
    Command->ViewportMaxDepth = Device->Viewport.MaxZ;
    Command->ScissorLeft = Device->Scissor.left;
    Command->ScissorTop = Device->Scissor.top;
    Command->ScissorRight = Device->Scissor.right;
    Command->ScissorBottom = Device->Scissor.bottom;
    if (Device->RenderStates[D3DRS_CULLMODE] == D3DCULL_CCW)
        Command->DrawFlags |= PS4_3D_DRAW_FRONT_CCW;
    if (Device->RenderStates[D3DRS_ALPHABLENDENABLE])
        Command->DrawFlags |= PS4_3D_DRAW_BLEND_ENABLE;
    if (Device->RenderStates[D3DRS_SCISSORTESTENABLE])
        Command->DrawFlags |= PS4_3D_DRAW_SCISSOR_ENABLE;
    if (Device->DepthStencil != NULL &&
        Device->RenderStates[D3DRS_ZENABLE] != D3DZB_FALSE)
    {
        Command->DsvFormat = Device->DepthStencil->Ps4Format;
        Command->DsvWidth = Device->DepthStencil->Width;
        Command->DsvHeight = Device->DepthStencil->Height;
        Command->DsvPitchBytes =
            Device->DepthStencil->Subresources[0].Layout.RowPitch;
        Command->DrawFlags |= PS4_3D_DRAW_DEPTH_ENABLE;
        if (Device->RenderStates[D3DRS_ZWRITEENABLE])
            Command->DrawFlags |= PS4_3D_DRAW_DEPTH_WRITE;
        if (Device->RenderStates[D3DRS_STENCILENABLE])
            Command->DrawFlags |= PS4_3D_DRAW_STENCIL_ENABLE;
    }
    Command->Topology = Ps4D3d9Topology(Primitive);
    Command->VertexOrIndexCount = Count;
    Command->InstanceCount = 1;
    Command->StartVertexOrIndex = Start;
    Command->BaseVertexLocation = BaseVertex;
    if (Indices != NULL)
        Command->DrawFlags |= PS4_3D_DRAW_INDEXED |
            (Device->IndexStride == 4 ? PS4_3D_DRAW_INDEX_32BIT : 0);

    if (FAILED(Ps4D3d9PopulateShaderBinding(Vs, &Command->Vs)) ||
        FAILED(Ps4D3d9PopulateShaderBinding(Ps, &Command->Ps)))
        return E_INVALIDARG;
    if (FAILED(Ps4D3d9AddPatch(Device, Offset,
            FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress),
            Target->Subresources[0].hAllocation, 0, TRUE)) ||
        FAILED(Ps4D3d9AddPatch(Device, Offset,
            FIELD_OFFSET(PS4_WDDM_3D_CMD, Vs.CodeAddress),
            Vs->hCodeAllocation, 0, FALSE)) ||
        FAILED(Ps4D3d9AddPatch(Device, Offset,
            FIELD_OFFSET(PS4_WDDM_3D_CMD, Ps.CodeAddress),
            Ps->hCodeAllocation, 0, FALSE)))
        return E_INVALIDARG;
    if ((Command->DrawFlags &
         (PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_STENCIL_ENABLE)) != 0 &&
        FAILED(Ps4D3d9AddPatch(Device, Offset,
            FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress),
            Device->DepthStencil->Subresources[0].hAllocation, 0,
            (Command->DrawFlags &
             (PS4_3D_DRAW_DEPTH_WRITE | PS4_3D_DRAW_STENCIL_ENABLE)) != 0)))
        return E_INVALIDARG;

    for (Index = 0; Index < PS4D3D9_MAX_VERTEX_STREAMS; ++Index)
    {
        PS4_D3D9_RESOURCE *Buffer = Device->Streams[Index];
        if (Buffer == NULL)
            continue;
        Command->Vbs[Index].ByteSize = Buffer->Subresources[0].Layout.SubresourceBytes;
        Command->Vbs[Index].Stride = Device->StreamStrides[Index];
        if (FAILED(Ps4D3d9AddPatch(Device, Offset,
                FIELD_OFFSET(PS4_WDDM_3D_CMD, Vbs) +
                    Index * sizeof(Command->Vbs[0]) +
                    FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address),
                Buffer->Subresources[0].hAllocation,
                Device->StreamOffsets[Index], FALSE)))
            return E_INVALIDARG;
    }
    if (Indices != NULL)
    {
        Command->IndexBufferByteSize =
            Indices->Subresources[0].Layout.SubresourceBytes;
        if (FAILED(Ps4D3d9AddPatch(Device, Offset,
                FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress),
                Indices->Subresources[0].hAllocation, 0, FALSE)))
            return E_INVALIDARG;
    }
    if (FAILED(Ps4D3d9PatchConstants(Device, Command, Offset)))
        return E_INVALIDARG;
    for (Index = 0; Index < 8; ++Index)
    {
        PS4_D3D9_RESOURCE *Texture = Device->Textures[Index];
        if (Texture == NULL)
            continue;
        Command->PsSrvs[Index].Format = Texture->Ps4Format;
        Command->PsSrvs[Index].Width = Texture->Width;
        Command->PsSrvs[Index].Height = Texture->Height;
        Command->PsSrvs[Index].PitchBytes =
            Texture->Subresources[0].Layout.RowPitch;
        Command->PsSrvs[Index].ByteSize =
            Texture->Subresources[0].Layout.SubresourceBytes;
        Command->PsSrvs[Index].DepthOrArray = Texture->Depth;
        Command->PsSrvs[Index].MipLevels = Texture->MipLevels;
        Command->PsSrvs[Index].Flags =
            PS4_3D_SRV_FLAG_SET_DIM(Texture->IsVolume ?
                PS4_3D_SRV_DIM_3D : PS4_3D_SRV_DIM_2D);
        if (Texture->Format == D3DDDIFMT_L8)
            Command->PsSrvs[Index].Flags |=
                PS4_3D_SRV_FLAG_LUMINANCE;
        if (FAILED(Ps4D3d9AddPatch(Device, Offset,
                FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs) +
                    Index * sizeof(Command->PsSrvs[0]) +
                    FIELD_OFFSET(PS4_3D_SRV_BINDING, Address),
                Texture->Subresources[0].hAllocation, 0, FALSE)))
            return E_INVALIDARG;
        Command->PsSamplers[Index].Flags =
            (Device->SamplerStates[Index][D3DSAMP_MINFILTER] == D3DTEXF_LINEAR ?
             PS4_3D_SAMP_FILTER_LINEAR_MIN : 0u) |
            (Device->SamplerStates[Index][D3DSAMP_MAGFILTER] == D3DTEXF_LINEAR ?
             PS4_3D_SAMP_FILTER_LINEAR_MAG : 0u) |
            (Device->SamplerStates[Index][D3DSAMP_MIPFILTER] == D3DTEXF_LINEAR ?
             PS4_3D_SAMP_FILTER_LINEAR_MIP : 0u);
        Command->PsSamplers[Index].AddressU =
            Ps4D3d9Address((D3DTEXTUREADDRESS)
                Device->SamplerStates[Index][D3DSAMP_ADDRESSU]);
        Command->PsSamplers[Index].AddressV =
            Ps4D3d9Address((D3DTEXTUREADDRESS)
                Device->SamplerStates[Index][D3DSAMP_ADDRESSV]);
        Command->PsSamplers[Index].AddressW =
            Ps4D3d9Address((D3DTEXTUREADDRESS)
                Device->SamplerStates[Index][D3DSAMP_ADDRESSW]);
        Command->PsSamplers[Index].MinLod = 0.0f;
        Command->PsSamplers[Index].MaxLod = 3.402823466e+38F;
    }
    Device->CommandOffset += sizeof(*Command);
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9DrawPrimitive(HANDLE hDevice, CONST D3DDDIARG_DRAWPRIMITIVE *Args,
                     CONST UINT *Reserved)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    UINT Vertices;
    UINT Stream;
    (VOID)Reserved;
    if (Device == NULL || Args == NULL || Args->PrimitiveCount == 0)
        return E_INVALIDARG;
    switch (Args->PrimitiveType)
    {
        case D3DPT_POINTLIST: Vertices = Args->PrimitiveCount; break;
        case D3DPT_LINELIST: Vertices = Args->PrimitiveCount * 2u; break;
        case D3DPT_LINESTRIP: Vertices = Args->PrimitiveCount + 1u; break;
        case D3DPT_TRIANGLELIST: Vertices = Args->PrimitiveCount * 3u; break;
        case D3DPT_TRIANGLESTRIP:
        case D3DPT_TRIANGLEFAN:
            Vertices = Args->PrimitiveCount + 2u;
            break;
        default:
            return E_NOTIMPL;
    }
    if (Args->VStart > UINT_MAX - Vertices)
        return D3DERR_INVALIDCALL;
    for (Stream = 0; Stream < PS4D3D9_MAX_VERTEX_STREAMS; ++Stream)
    {
        PS4_D3D9_RESOURCE *Buffer = Device->Streams[Stream];
        if (Buffer != NULL &&
            !Ps4D3d9RangeValid(
                Device->StreamOffsets[Stream],
                Args->VStart + Vertices,
                Device->StreamStrides[Stream],
                Buffer->Subresources[0].Layout.SubresourceBytes))
            return D3DERR_INVALIDCALL;
    }
    return Ps4D3d9Draw(Device, Args->PrimitiveType,
                       Args->VStart, Vertices, 0, NULL);
}

static HRESULT APIENTRY
Ps4D3d9DrawIndexedPrimitive(
    HANDLE hDevice,
    CONST D3DDDIARG_DRAWINDEXEDPRIMITIVE *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    UINT Indices;
    UINT Stream;
    if (Device == NULL || Args == NULL || Device->IndexBuffer == NULL)
        return E_INVALIDARG;
    switch (Args->PrimitiveType)
    {
        case D3DPT_POINTLIST: Indices = Args->PrimitiveCount; break;
        case D3DPT_LINELIST: Indices = Args->PrimitiveCount * 2u; break;
        case D3DPT_LINESTRIP: Indices = Args->PrimitiveCount + 1u; break;
        case D3DPT_TRIANGLELIST: Indices = Args->PrimitiveCount * 3u; break;
        case D3DPT_TRIANGLESTRIP: Indices = Args->PrimitiveCount + 2u; break;
        default: return D3DERR_INVALIDCALL;
    }
    if (Args->StartIndex > UINT_MAX / Device->IndexStride ||
        !Ps4D3d9RangeValid(
            Args->StartIndex * Device->IndexStride,
            Indices, Device->IndexStride,
            Device->IndexBuffer->Subresources[0].Layout.SubresourceBytes))
        return D3DERR_INVALIDCALL;
    if (Args->MinIndex > UINT_MAX - Args->NumVertices)
        return D3DERR_INVALIDCALL;
    for (Stream = 0; Stream < PS4D3D9_MAX_VERTEX_STREAMS; ++Stream)
    {
        PS4_D3D9_RESOURCE *Buffer = Device->Streams[Stream];
        if (Buffer != NULL &&
            !Ps4D3d9RangeValid(
                Device->StreamOffsets[Stream],
                Args->MinIndex + Args->NumVertices,
                Device->StreamStrides[Stream],
                Buffer->Subresources[0].Layout.SubresourceBytes))
            return D3DERR_INVALIDCALL;
    }
    return Ps4D3d9Draw(
        Device, Args->PrimitiveType, Args->StartIndex, Indices,
        Args->BaseVertexIndex, Device->IndexBuffer);
}

static HRESULT APIENTRY
Ps4D3d9SetRenderTarget(HANDLE hDevice, CONST D3DDDIARG_SETRENDERTARGET *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Resource;

    if (Device == NULL || Args == NULL || Args->RenderTargetIndex != 0)
        return E_INVALIDARG;
    Resource = Args->hRenderTarget != NULL ?
        Ps4D3d9Resource(Device, Args->hRenderTarget) : NULL;
    if (Args->hRenderTarget != NULL && Resource == NULL)
        return E_INVALIDARG;
    Device->RenderTarget = Resource;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9SetDepthStencil(HANDLE hDevice, CONST D3DDDIARG_SETDEPTHSTENCIL *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Resource;
    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    Resource = Args->hZBuffer != NULL ?
        Ps4D3d9Resource(Device, Args->hZBuffer) : NULL;
    if (Args->hZBuffer != NULL && Resource == NULL)
        return E_INVALIDARG;
    Device->DepthStencil = Resource;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9SetStreamSource(HANDLE hDevice, CONST D3DDDIARG_SETSTREAMSOURCE *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Resource;
    if (Device == NULL || Args == NULL ||
        Args->Stream >= PS4D3D9_MAX_VERTEX_STREAMS)
        return E_INVALIDARG;
    Resource = Args->hVertexBuffer != NULL ?
        Ps4D3d9Resource(Device, Args->hVertexBuffer) : NULL;
    if (Args->hVertexBuffer != NULL && Resource == NULL)
        return E_INVALIDARG;
    Device->Streams[Args->Stream] = Resource;
    Device->StreamOffsets[Args->Stream] = Args->Offset;
    Device->StreamStrides[Args->Stream] = Args->Stride;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9SetIndices(HANDLE hDevice, CONST D3DDDIARG_SETINDICES *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Resource;
    if (Device == NULL || Args == NULL ||
        (Args->Stride != 2u && Args->Stride != 4u))
        return E_INVALIDARG;
    Resource = Args->hIndexBuffer != NULL ?
        Ps4D3d9Resource(Device, Args->hIndexBuffer) : NULL;
    if (Args->hIndexBuffer != NULL && Resource == NULL)
        return E_INVALIDARG;
    Device->IndexBuffer = Resource;
    Device->IndexStride = Args->Stride;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9SetTexture(HANDLE hDevice, UINT Stage, HANDLE hResource)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Resource;
    if (Device == NULL || Stage >= 8u)
        return E_INVALIDARG;
    Resource = hResource != NULL ?
        Ps4D3d9Resource(Device, hResource) : NULL;
    if (hResource != NULL && Resource == NULL)
        return E_INVALIDARG;
    Device->Textures[Stage] = Resource;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9SetRenderState(HANDLE hDevice, CONST D3DDDIARG_RENDERSTATE *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    if ((UINT)Args->State >= ARRAYSIZE(Device->RenderStates))
        return D3DERR_UNSUPPORTEDFACTORVALUE;
    Device->RenderStates[Args->State] = Args->Value;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9SetTextureStageState(
    HANDLE hDevice,
    CONST D3DDDIARG_TEXTURESTAGESTATE *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    if (Device == NULL || Args == NULL ||
        Args->Stage >= 8u ||
        (UINT)Args->State >= ARRAYSIZE(Device->TextureStageStates[0]))
        return E_INVALIDARG;
    Device->TextureStageStates[Args->Stage][Args->State] = Args->Value;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9SetVertexShader(HANDLE hDevice, HANDLE hShader)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_SHADER *Shader = hShader != NULL ?
        Ps4D3d9Shader(Device, hShader) : NULL;
    if (Device == NULL || (hShader != NULL && Shader == NULL))
        return E_INVALIDARG;
    if (Shader != Device->VertexShader)
    {
        PS4_D3D9_SHADER *Previous = Device->VertexShader;
        if (Shader != NULL)
            InterlockedIncrement(&Shader->References);
        Device->VertexShader = Shader;
        if (Previous != NULL)
            Ps4D3d9DestroyShader(Device, Previous);
    }
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9SetPixelShader(HANDLE hDevice, HANDLE hShader)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_SHADER *Shader = hShader != NULL ?
        Ps4D3d9Shader(Device, hShader) : NULL;
    if (Device == NULL || (hShader != NULL && Shader == NULL))
        return E_INVALIDARG;
    if (Shader != Device->PixelShader)
    {
        PS4_D3D9_SHADER *Previous = Device->PixelShader;
        if (Shader != NULL)
            InterlockedIncrement(&Shader->References);
        Device->PixelShader = Shader;
        if (Previous != NULL)
            Ps4D3d9DestroyShader(Device, Previous);
    }
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9CreateVertexShaderDdi(
    HANDLE hDevice,
    D3DDDIARG_CREATEVERTEXSHADERFUNC *Args,
    CONST UINT *Code)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_SHADER *Shader;
    HRESULT Hr;

    if (Device == NULL || Args == NULL || Code == NULL ||
        Args->Size < sizeof(UINT) * 2u)
        return E_INVALIDARG;
    Hr = Ps4D3d9CreateShader(
        Device, PS4_GCN_STAGE_VS, Code, Args->Size, &Shader);
    if (SUCCEEDED(Hr))
        Args->ShaderHandle = (HANDLE)Shader;
    return Hr;
}

static HRESULT APIENTRY
Ps4D3d9DeleteVertexShaderDdi(HANDLE hDevice, HANDLE hShader)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_SHADER *Shader = Ps4D3d9Shader(Device, hShader);
    if (Device == NULL || Shader == NULL)
        return E_INVALIDARG;
    Ps4D3d9DestroyShader(Device, Shader);
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9CreatePixelShaderDdi(
    HANDLE hDevice,
    D3DDDIARG_CREATEPIXELSHADER *Args,
    CONST UINT *Code)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_SHADER *Shader;
    HRESULT Hr;

    if (Device == NULL || Args == NULL || Code == NULL ||
        Args->CodeSize < sizeof(UINT) * 2u)
        return E_INVALIDARG;
    Hr = Ps4D3d9CreateShader(
        Device, PS4_GCN_STAGE_PS, Code, Args->CodeSize, &Shader);
    if (SUCCEEDED(Hr))
        Args->ShaderHandle = (HANDLE)Shader;
    return Hr;
}

static HRESULT APIENTRY
Ps4D3d9DeletePixelShaderDdi(HANDLE hDevice, HANDLE hShader)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_SHADER *Shader = Ps4D3d9Shader(Device, hShader);
    if (Device == NULL || Shader == NULL)
        return E_INVALIDARG;
    Ps4D3d9DestroyShader(Device, Shader);
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9SetTransform(
    HANDLE hDevice,
    CONST D3DDDIARG_SETTRANSFORM *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    if (Device == NULL || Args == NULL ||
        Args->TransformType >= ARRAYSIZE(Device->Transforms))
        return E_INVALIDARG;
    Device->Transforms[Args->TransformType] = Args->Matrix;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9SetViewport(HANDLE hDevice, CONST D3DDDIARG_VIEWPORTINFO *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    Device->Viewport.X = Args->X;
    Device->Viewport.Y = Args->Y;
    Device->Viewport.Width = Args->Width;
    Device->Viewport.Height = Args->Height;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9Present(HANDLE hDevice, CONST D3DDDIARG_PRESENT *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    return Ps4D3d9PresentResource(
        Device,
        Ps4D3d9Resource(Device, Args->hSrcResource),
        Args->hDstResource != NULL ?
            Ps4D3d9Resource(Device, Args->hDstResource) : NULL);
}

static HRESULT APIENTRY
Ps4D3d9Present1(HANDLE hDevice, CONST D3DDDIARG_PRESENT1 *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Source;
    if (Device == NULL || Args == NULL || Args->phSrcResources == NULL ||
        Args->SrcResources != 1)
        return E_INVALIDARG;
    Source = Ps4D3d9Resource(
        Device, Args->phSrcResources[0].hResource);
    return Ps4D3d9PresentResource(
        Device, Source,
        Args->hDstResource != NULL ?
            Ps4D3d9Resource(Device, Args->hDstResource) : NULL);
}

HRESULT
Ps4D3d9PresentResource(
    PS4_D3D9_DEVICE *Device,
    PS4_D3D9_RESOURCE *Source,
    PS4_D3D9_RESOURCE *Destination)
{
    D3DDDICB_PRESENT Present;
    HRESULT Hr;

    if (Device == NULL || Source == NULL ||
        Source->SubresourceCount == 0 ||
        Device->Callbacks.pfnPresentCb == NULL)
        return E_INVALIDARG;
    Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_PRESENT, Device->CommandOffset != 0);
    Hr = Ps4D3d9Flush(Device);
    if (FAILED(Hr))
        return Hr;
    Ps4UmdStatsPresent("d3d9");
    ZeroMemory(&Present, sizeof(Present));
    Present.hSrcAllocation = Source->Subresources[0].hAllocation;
    Present.hDstAllocation = Destination != NULL &&
        Destination->SubresourceCount != 0 ?
        Destination->Subresources[0].hAllocation : 0;
    Present.hContext = Device->hContext;
    Present.BroadcastContextCount = 0;
    Present.bOptimizeForComposition = TRUE;
    Hr = Device->Callbacks.pfnPresentCb(
        Device->hRuntimeDevice, &Present);
    return SUCCEEDED(Hr) ? S_OK : Ps4D3d9SetLastError(Device, Hr);
}

static HRESULT APIENTRY
Ps4D3d9CreateQuery(HANDLE hDevice, D3DDDIARG_CREATEQUERY *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_QUERY *Query;
    HRESULT Hr;

    if (Device == NULL || Args == NULL ||
        Device->QueryCount >= PS4_D3D9_MAX_QUERIES)
        return E_INVALIDARG;
    switch (Args->QueryType)
    {
        case D3DDDIQUERYTYPE_EVENT:
            break;
        case D3DDDIQUERYTYPE_TIMESTAMP:
        case D3DDDIQUERYTYPE_TIMESTAMPDISJOINT:
        case D3DDDIQUERYTYPE_TIMESTAMPFREQ:
            if (Device->GpuInfo.ExperimentalTimestampHz == 0)
                return D3DERR_NOTAVAILABLE;
            break;
        default:
            return D3DERR_NOTAVAILABLE;
    }
    Query = (PS4_D3D9_QUERY *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Query));
    if (Query == NULL)
        return E_OUTOFMEMORY;
    Query->Magic = PS4_D3D9_QUERY_MAGIC;
    Query->Device = Device;
    Query->Type = Args->QueryType;
    Hr = Ps4D3d9AllocateLinear(
        Device, PS4D3D9_PAGE_SIZE, PS4D3D9_PAGE_SIZE, &Query->hAllocation);
    if (FAILED(Hr))
    {
        HeapFree(GetProcessHeap(), 0, Query);
        return Hr;
    }
    EnterCriticalSection(&Device->Lock);
    Query->Next = Device->Queries;
    Device->Queries = Query;
    ++Device->QueryCount;
    LeaveCriticalSection(&Device->Lock);
    Args->hQuery = (HANDLE)Query;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9DestroyQuery(HANDLE hDevice, HANDLE hQuery)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_QUERY *Query, **Link;

    if (Device == NULL || hQuery == NULL)
        return E_INVALIDARG;
    Query = Ps4D3d9Query(Device, hQuery);
    if (Query == NULL)
        return E_INVALIDARG;
    EnterCriticalSection(&Device->Lock);
    for (Link = &Device->Queries; *Link != NULL; Link = &(*Link)->Next)
    {
        if (*Link == Query)
        {
            *Link = Query->Next;
            break;
        }
    }
    --Device->QueryCount;
    LeaveCriticalSection(&Device->Lock);
    Ps4D3d9DeallocateLinear(Device, Query->hAllocation);
    Query->Magic = 0;
    HeapFree(GetProcessHeap(), 0, Query);
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9IssueQuery(HANDLE hDevice, CONST D3DDDIARG_ISSUEQUERY *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_QUERY *Query;
    PS4_WDDM_3D_CMD *Command;
    UINT Offset;

    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    Query = Ps4D3d9Query(Device, Args->hQuery);
    if (Query == NULL || (Args->Flags.Begin && Args->Flags.End))
        return E_INVALIDARG;
    if (Args->Flags.Begin)
    {
        if (Query->Type != D3DDDIQUERYTYPE_TIMESTAMPDISJOINT)
            return D3DERR_INVALIDCALL;
        Query->Begun = TRUE;
        Query->Ended = FALSE;
        Query->FirstBatch = Device->Batch;
        return S_OK;
    }
    if (!Args->Flags.End)
        return D3DERR_INVALIDCALL;
    if (Query->Type == D3DDDIQUERYTYPE_TIMESTAMPDISJOINT &&
        !Query->Begun)
        return D3DERR_INVALIDCALL;

    if (Query->Type == D3DDDIQUERYTYPE_TIMESTAMP)
    {
        Command = Ps4D3d9NewCommand(
            Device, PS4_3D_OP_TIMESTAMP, 1, 1, &Offset);
        if (Command == NULL)
            return E_FAIL;
        if (FAILED(Ps4D3d9AddPatch(Device, Offset,
                FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress),
                Query->hAllocation, 0, TRUE)))
            return E_FAIL;
        Device->CommandOffset += sizeof(*Command);
    }
    Query->Ended = TRUE;
    Query->Begun = FALSE;
    Query->EndBatch = Device->Batch;
    return Ps4D3d9Flush(Device);
}

static HRESULT APIENTRY
Ps4D3d9GetQueryData(HANDLE hDevice, CONST D3DDDIARG_GETQUERYDATA *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_QUERY *Query;
    VOID *Data;
    HRESULT Hr;

    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    Query = Ps4D3d9Query(Device, Args->hQuery);
    if (Query == NULL || !Query->Ended)
        return S_FALSE;
    Hr = Ps4D3d9LockAllocation(
        Device, Query->hAllocation, TRUE, TRUE, &Data);
    if (Hr == D3DDDIERR_WASSTILLDRAWING)
        return S_FALSE;
    if (FAILED(Hr))
        return Hr;
    if (Args->pData != NULL)
    {
        switch (Query->Type)
        {
            case D3DDDIQUERYTYPE_TIMESTAMP:
                CopyMemory(Args->pData, Data, sizeof(UINT64));
                break;
            case D3DDDIQUERYTYPE_TIMESTAMPDISJOINT:
            {
                BOOL Disjoint = Device->GpuInfo.ExperimentalTimestampHz == 0;
                *(BOOL *)Args->pData = Disjoint;
                break;
            }
            case D3DDDIQUERYTYPE_TIMESTAMPFREQ:
                *(UINT64 *)Args->pData =
                    Device->GpuInfo.ExperimentalTimestampHz;
                break;
            case D3DDDIQUERYTYPE_EVENT:
                *(BOOL *)Args->pData = TRUE;
                break;
            default:
                break;
        }
    }
    Ps4D3d9UnlockAllocation(Device, Query->hAllocation);
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9FlushDdi(HANDLE hDevice)
{
    return Ps4D3d9Flush(Ps4D3d9Device(hDevice));
}

static HRESULT APIENTRY
Ps4D3d9Flush1(HANDLE hDevice, UINT FlushFlags)
{
    if ((FlushFlags & ~D3DDDI_TRIM_MEMORY) != 0)
        return E_INVALIDARG;
    return Ps4D3d9Flush(Ps4D3d9Device(hDevice));
}

static HRESULT APIENTRY
Ps4D3d9CheckCounterInfo(
    HANDLE hDevice,
    D3DDDIARG_COUNTER_INFO *CounterInfo)
{
    if (Ps4D3d9Device(hDevice) == NULL || CounterInfo == NULL)
        return E_INVALIDARG;
    ZeroMemory(CounterInfo, sizeof(*CounterInfo));
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9CheckDirectFlipSupport(
    HANDLE hDevice,
    D3DDDIARG_CHECKDIRECTFLIPSUPPORT *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Application;
    PS4_D3D9_RESOURCE *Dwm;

    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    Args->Supported = FALSE;
    Application =
        Ps4D3d9Resource(Device, Args->hAppSwapchainResource);
    Dwm = Ps4D3d9Resource(Device, Args->hDWMSwapchainResource);
    if (Args->CheckDirectFlipFlags != 0 ||
        Application == NULL || Dwm == NULL ||
        Application->SubresourceCount != 1 ||
        Dwm->SubresourceCount != 1 ||
        !Application->Flags.Primary ||
        !Dwm->Flags.Primary ||
        Application->Format != Dwm->Format ||
        (Application->Format != D3DDDIFMT_A8R8G8B8 &&
         Application->Format != D3DDDIFMT_X8R8G8B8) ||
        Application->Width != Dwm->Width ||
        Application->Height != Dwm->Height ||
        Application->Subresources[0].Layout.RowPitch !=
            Dwm->Subresources[0].Layout.RowPitch ||
        Application->Subresources[0].hAllocation == 0 ||
        Dwm->Subresources[0].hAllocation == 0 ||
        Application->BytesPerPixel !=
            SOFTGPU_DISPLAY_BYTES_PER_PIXEL ||
        Dwm->BytesPerPixel !=
            SOFTGPU_DISPLAY_BYTES_PER_PIXEL)
    {
        return S_OK;
    }

    Args->Supported = TRUE;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9UpdateSubresourceUP(
    HANDLE hDevice,
    CONST D3DDDIARG_UPDATESUBRESOURCEUP *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_RESOURCE *Resource;
    PS4_D3D9_SUBRESOURCE *Subresource;
    UINT Left, Top, Right, Bottom, Front, Back;
    UINT Width, Height, Depth, RowPitch, DepthPitch;
    UINT64 RequiredRowBytes, RequiredSourceBytes;
    UINT BlockBytes, CopyBytes, CopyRows, CopyDepth;
    UINT Row, Slice;
    BOOL BlockCompressed;
    BYTE *Destination = NULL;
    const BYTE *Source;
    HRESULT Hr;

    if (Device == NULL || Args == NULL ||
        Args->hResource == NULL || Args->pSysMemUP == NULL ||
        (Args->Flags.Value & ~0x01000003u) != 0)
    {
        return E_INVALIDARG;
    }
    Resource = Ps4D3d9Resource(Device, Args->hResource);
    if (Resource == NULL ||
        Args->SubResourceIndex >= Resource->SubresourceCount)
        return E_INVALIDARG;
    Subresource = &Resource->Subresources[Args->SubResourceIndex];
    if (Subresource->Locked)
        return E_FAIL;

    (VOID)Ps4D3d9MapFormat(
        Resource->Format, &BlockBytes, &BlockCompressed);
    if (BlockBytes == 0)
        return D3DERR_NOTAVAILABLE;
    Width = Subresource->Surface.Width;
    Height = max(Subresource->Surface.Height, 1u);
    Depth = max(Subresource->Surface.Depth, 1u);
    if (Args->Flags.BoxValid)
    {
        Left = Args->DstBox.Left;
        Top = Args->DstBox.Top;
        Right = Args->DstBox.Right;
        Bottom = Args->DstBox.Bottom;
        Front = Args->DstBox.Front;
        Back = Args->DstBox.Back;
        if (Left >= Right || Top >= Bottom || Front >= Back ||
            Right > Width || Bottom > Height || Back > Depth)
            return E_INVALIDARG;
    }
    else
    {
        Left = 0;
        Top = 0;
        Right = Width;
        Bottom = Height;
        Front = 0;
        Back = Depth;
    }

    if (BlockCompressed)
    {
        if ((Left & 3u) != 0 || (Top & 3u) != 0)
            return E_INVALIDARG;
        Left /= 4u;
        Top /= 4u;
        Right = (Right + 3u) / 4u;
        Bottom = (Bottom + 3u) / 4u;
        Width = (Width + 3u) / 4u;
        Height = (Height + 3u) / 4u;
    }
    CopyRows = Bottom - Top;
    CopyDepth = Back - Front;
    CopyBytes = (Right - Left) * BlockBytes;
    RowPitch = Args->RowPitch != 0 ? Args->RowPitch : CopyBytes;
    RequiredRowBytes =
        (UINT64)RowPitch * (UINT64)CopyRows;
    if (Args->DepthPitch == 0 &&
        RequiredRowBytes > UINT_MAX)
        return E_INVALIDARG;
    DepthPitch = Args->DepthPitch != 0 ?
        Args->DepthPitch : (UINT)RequiredRowBytes;
    RequiredSourceBytes =
        RequiredRowBytes +
        (CopyDepth > 1U ?
            (UINT64)(CopyDepth - 1U) * DepthPitch : 0ULL);
    if (RowPitch < CopyBytes ||
        (CopyDepth > 1 &&
         (UINT64)DepthPitch < RequiredRowBytes) ||
        Right > Width || Bottom > Height ||
        RequiredSourceBytes > (UINT64)(SIZE_T)-1)
        return E_INVALIDARG;

    Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_UPDATE, Device->CommandOffset != 0);
    Hr = Ps4D3d9Flush(Device);
    if (FAILED(Hr))
        return Hr;
    Hr = Ps4D3d9LockAllocation(
        Device, Subresource->hAllocation, FALSE, FALSE,
        (VOID **)&Destination);
    if (FAILED(Hr))
        return Hr;
    if (Destination == NULL)
    {
        Ps4D3d9UnlockAllocation(Device, Subresource->hAllocation);
        return E_FAIL;
    }

    Source = (const BYTE *)Args->pSysMemUP;
    for (Slice = 0; Slice < CopyDepth; ++Slice)
    {
        const BYTE *SourceSlice =
            Source + (SIZE_T)Slice * DepthPitch;
        BYTE *DestinationSlice =
            Destination + (SIZE_T)(Front + Slice) *
                Subresource->Layout.SlicePitch;
        for (Row = 0; Row < CopyRows; ++Row)
        {
            BYTE *DestinationRow =
                DestinationSlice +
                (SIZE_T)(Top + Row) * Subresource->Layout.RowPitch +
                (SIZE_T)Left * BlockBytes;
            RtlCopyMemory(
                DestinationRow,
                SourceSlice + (SIZE_T)Row * RowPitch,
                CopyBytes);
        }
    }
    Ps4D3d9UnlockAllocation(Device, Subresource->hAllocation);
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9DestroyDevice(HANDLE hDevice)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9Device(hDevice);
    PS4_D3D9_SHADER *Shader;
    D3DDDICB_DESTROYCONTEXT DestroyContext;
    UINT Index;
    HRESULT Hr;

    if (Device == NULL)
        return E_INVALIDARG;
    Ps4D3d9UnmapConstants(Device);
    if (Device->CommandOffset != 0)
    {
        Hr = Ps4D3d9Flush(Device);
        if (FAILED(Hr))
            return Hr;
    }
    if (Device->Resources != NULL || Device->Queries != NULL ||
        Device->ActiveVideoDecoder != NULL ||
        Device->VertexShader != NULL || Device->PixelShader != NULL)
        return D3DERR_WASSTILLDRAWING;
    for (Shader = Device->Shaders; Shader != NULL; Shader = Shader->Next)
    {
        if (Shader != Device->FixedVertexShader &&
            Shader != Device->FixedPixelShader)
            return D3DERR_WASSTILLDRAWING;
    }
    if (Device->hContext != NULL &&
        Device->Callbacks.pfnDestroyContextCb != NULL)
    {
        ZeroMemory(&DestroyContext, sizeof(DestroyContext));
        DestroyContext.hContext = Device->hContext;
        Hr = Device->Callbacks.pfnDestroyContextCb(
            Device->hRuntimeDevice, &DestroyContext);
        if (FAILED(Hr))
            return Hr;
        Device->hContext = NULL;
    }
    if (Device->FixedVertexShader != NULL)
    {
        Ps4D3d9DestroyShader(Device, Device->FixedVertexShader);
        Device->FixedVertexShader = NULL;
    }
    if (Device->FixedPixelShader != NULL)
    {
        Ps4D3d9DestroyShader(Device, Device->FixedPixelShader);
        Device->FixedPixelShader = NULL;
    }
    for (Index = 0; Index < PS4D3D9_CONSTANT_BUFFERS; ++Index)
    {
        Hr = Ps4D3d9DeallocateLinear(Device, Device->hConstants[Index]);
        if (FAILED(Hr))
            return Hr;
        Device->hConstants[Index] = 0;
    }
    if (Device->UvdTransport != NULL)
    {
        Ps4KmtClose(Device->UvdTransport);
        Device->UvdTransport = NULL;
    }
    InterlockedDecrement(&Device->Adapter->DeviceCount);
    DeleteCriticalSection(&Device->Lock);
    Device->Magic = 0;
    HeapFree(GetProcessHeap(), 0, Device);
    return S_OK;
}

static VOID
Ps4D3d9PopulateDeviceFuncs(D3DDDI_DEVICEFUNCS *Funcs)
{
    ZeroMemory(Funcs, sizeof(*Funcs));
    Funcs->pfnLock = Ps4D3d9Lock;
    Funcs->pfnUnlock = Ps4D3d9Unlock;
    Funcs->pfnCreateResource = Ps4D3d9CreateResource;
    Funcs->pfnDestroyResource = Ps4D3d9DestroyResource;
    Funcs->pfnPresent = Ps4D3d9Present;
    Funcs->pfnPresent1 = Ps4D3d9Present1;
    Funcs->pfnFlush = Ps4D3d9FlushDdi;
    Funcs->pfnFlush1 = Ps4D3d9Flush1;
    Funcs->pfnCheckCounterInfo = Ps4D3d9CheckCounterInfo;
    Funcs->pfnUpdateSubresourceUP = Ps4D3d9UpdateSubresourceUP;
    Funcs->pfnCheckDirectFlipSupport =
        Ps4D3d9CheckDirectFlipSupport;
    Funcs->pfnBlt = Ps4D3d9Blt;
    Funcs->pfnClear = Ps4D3d9Clear;
    Funcs->pfnSetRenderTarget = Ps4D3d9SetRenderTarget;
    Funcs->pfnSetDepthStencil = Ps4D3d9SetDepthStencil;
    Funcs->pfnSetStreamSource = Ps4D3d9SetStreamSource;
    Funcs->pfnSetIndices = Ps4D3d9SetIndices;
    Funcs->pfnSetTexture = Ps4D3d9SetTexture;
    Funcs->pfnSetRenderState = Ps4D3d9SetRenderState;
    Funcs->pfnSetTextureStageState = Ps4D3d9SetTextureStageState;
    Funcs->pfnSetTransform = Ps4D3d9SetTransform;
    Funcs->pfnSetViewport = Ps4D3d9SetViewport;
    Funcs->pfnSetVertexShaderFunc = Ps4D3d9SetVertexShader;
    Funcs->pfnSetPixelShader = Ps4D3d9SetPixelShader;
    Funcs->pfnCreateVertexShaderFunc = Ps4D3d9CreateVertexShaderDdi;
    Funcs->pfnDeleteVertexShaderFunc = Ps4D3d9DeleteVertexShaderDdi;
    Funcs->pfnCreatePixelShader = Ps4D3d9CreatePixelShaderDdi;
    Funcs->pfnDeletePixelShader = Ps4D3d9DeletePixelShaderDdi;
    Funcs->pfnDrawPrimitive = Ps4D3d9DrawPrimitive;
    Funcs->pfnDrawIndexedPrimitive = Ps4D3d9DrawIndexedPrimitive;
    Funcs->pfnCreateQuery = Ps4D3d9CreateQuery;
    Funcs->pfnDestroyQuery = Ps4D3d9DestroyQuery;
    Funcs->pfnIssueQuery = Ps4D3d9IssueQuery;
    Funcs->pfnGetQueryData = Ps4D3d9GetQueryData;
    Funcs->pfnDestroyDevice = Ps4D3d9DestroyDevice;
    Ps4D3d9PopulateVideoFuncs(Funcs);
}

static HRESULT APIENTRY
Ps4D3d9CreateDevice(HANDLE hAdapter, D3DDDIARG_CREATEDEVICE *Args)
{
    PS4_D3D9_ADAPTER *Adapter = Ps4D3d9Adapter(hAdapter);
    PS4_D3D9_DEVICE *Device = NULL;
    D3DDDICB_CREATECONTEXT Context;
    D3DDDICB_DESTROYCONTEXT DestroyContext;
    UINT Index;
    HRESULT Hr;

    if (Adapter == NULL || Args == NULL ||
        Args->Interface != 9 ||
        Args->pCallbacks == NULL || Args->pDeviceFuncs == NULL)
        return E_INVALIDARG;
    if (Args->pCallbacks->pfnAllocateCb == NULL ||
        Args->pCallbacks->pfnDeallocateCb == NULL ||
        Args->pCallbacks->pfnLockCb == NULL ||
        Args->pCallbacks->pfnUnlockCb == NULL ||
        Args->pCallbacks->pfnCreateContextCb == NULL ||
        Args->pCallbacks->pfnDestroyContextCb == NULL ||
        Args->pCallbacks->pfnRenderCb == NULL ||
        Args->pCallbacks->pfnPresentCb == NULL ||
        Args->pCallbacks->pfnEscapeCb == NULL)
        return E_NOTIMPL;
    Device = (PS4_D3D9_DEVICE *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Device));
    if (Device == NULL)
        return E_OUTOFMEMORY;
    Device->Magic = PS4_D3D9_DEVICE_MAGIC;
    Device->Adapter = Adapter;
    Device->hRuntimeDevice = Args->hDevice;
    Device->Callbacks = *Args->pCallbacks;
    InitializeCriticalSection(&Device->Lock);
    Device->LastError = S_OK;
    Device->Viewport.MinZ = 0.0f;
    Device->Viewport.MaxZ = 1.0f;
    Device->Transforms[D3DTS_WORLD]._11 = 1.0f;
    Device->Transforms[D3DTS_WORLD]._22 = 1.0f;
    Device->Transforms[D3DTS_WORLD]._33 = 1.0f;
    Device->Transforms[D3DTS_WORLD]._44 = 1.0f;
    Device->Transforms[D3DTS_VIEW] =
        Device->Transforms[D3DTS_WORLD];
    Device->Transforms[D3DTS_PROJECTION] =
        Device->Transforms[D3DTS_WORLD];
    Device->RenderStates[D3DRS_ZENABLE] = D3DZB_TRUE;
    Device->RenderStates[D3DRS_ZWRITEENABLE] = TRUE;
    Device->RenderStates[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
    Device->RenderStates[D3DRS_CULLMODE] = D3DCULL_CCW;
    Device->RenderStates[D3DRS_COLORWRITEENABLE] = 0xfu;
    Device->RenderStates[D3DRS_SRCBLEND] = D3DBLEND_ONE;
    Device->RenderStates[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
    Device->RenderStates[D3DRS_SRCBLENDALPHA] = D3DBLEND_ONE;
    Device->RenderStates[D3DRS_DESTBLENDALPHA] = D3DBLEND_ZERO;
    Device->RenderStates[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS;
    Device->RenderStates[D3DRS_STENCILMASK] = 0xffu;
    Device->RenderStates[D3DRS_STENCILWRITEMASK] = 0xffu;
    for (UINT Sampler = 0; Sampler < 8u; ++Sampler)
    {
        Device->SamplerStates[Sampler][D3DSAMP_ADDRESSU] = D3DTADDRESS_WRAP;
        Device->SamplerStates[Sampler][D3DSAMP_ADDRESSV] = D3DTADDRESS_WRAP;
        Device->SamplerStates[Sampler][D3DSAMP_ADDRESSW] = D3DTADDRESS_WRAP;
        Device->SamplerStates[Sampler][D3DSAMP_MAGFILTER] = D3DTEXF_POINT;
        Device->SamplerStates[Sampler][D3DSAMP_MINFILTER] = D3DTEXF_POINT;
        Device->SamplerStates[Sampler][D3DSAMP_MIPFILTER] = D3DTEXF_NONE;
    }

    ZeroMemory(&Context, sizeof(Context));
    Context.NodeOrdinal = 0;
    Context.EngineAffinity = 0;
    Hr = Device->Callbacks.pfnCreateContextCb(
        Device->hRuntimeDevice, &Context);
    if (FAILED(Hr))
        goto Fail;
    if (Context.hContext == NULL ||
        Context.pCommandBuffer == NULL ||
        Context.CommandBufferSize < sizeof(PS4_WDDM_3D_CMD) ||
        Context.pAllocationList == NULL ||
        Context.AllocationListSize < PS4D3D9_MAX_PATCHES ||
        Context.pPatchLocationList == NULL ||
        Context.PatchLocationListSize < PS4D3D9_MAX_PATCHES)
    {
        Hr = E_FAIL;
        goto ContextFail;
    }
    Device->hContext = Context.hContext;
    Device->CommandBuffer = Context.pCommandBuffer;
    Device->CommandBufferSize = Context.CommandBufferSize;
    Device->AllocationList = Context.pAllocationList;
    Device->AllocationListSize = Context.AllocationListSize;
    Device->PatchLocations = Context.pPatchLocationList;
    Device->PatchLocationSize = Context.PatchLocationListSize;
    Hr = Ps4D3d9QueryHardware(Device);
    if (FAILED(Hr))
        goto ContextFail;
    for (Index = 0; Index < PS4D3D9_CONSTANT_BUFFERS; ++Index)
    {
        Hr = Ps4D3d9AllocateLinear(
            Device, PS4D3D9_CONSTANT_SLOTS * PS4D3D9_CONSTANT_SLOT_BYTES,
            PS4D3D9_PAGE_SIZE, &Device->hConstants[Index]);
        if (FAILED(Hr))
            goto ContextFail;
    }
    Ps4D3d9PopulateDeviceFuncs(Args->pDeviceFuncs);
    Device->Funcs = *Args->pDeviceFuncs;
    Args->hDevice = (HANDLE)Device;
    InterlockedIncrement(&Adapter->DeviceCount);
    Ps4UmdStatsInitialize();
    return S_OK;

ContextFail:
    for (Index = 0; Index < PS4D3D9_CONSTANT_BUFFERS; ++Index)
        Ps4D3d9DeallocateLinear(Device, Device->hConstants[Index]);
    if (Device->hContext != NULL)
    {
        ZeroMemory(&DestroyContext, sizeof(DestroyContext));
        DestroyContext.hContext = Device->hContext;
        (VOID)Device->Callbacks.pfnDestroyContextCb(
            Device->hRuntimeDevice, &DestroyContext);
    }
Fail:
    DeleteCriticalSection(&Device->Lock);
    Device->Magic = 0;
    HeapFree(GetProcessHeap(), 0, Device);
    return Hr;
}

static HRESULT APIENTRY
Ps4D3d9CloseAdapter(HANDLE hAdapter)
{
    PS4_D3D9_ADAPTER *Adapter = Ps4D3d9Adapter(hAdapter);
    PS4_D3D9_ADAPTER **Link;

    if (Adapter == NULL)
        return E_INVALIDARG;
    if (InterlockedCompareExchange(&Adapter->DeviceCount, 0, 0) != 0)
        return D3DERR_WASSTILLDRAWING;
    if (Ps4D3d9LockReady)
    {
        EnterCriticalSection(&Ps4D3d9ObjectLock);
        for (Link = &Ps4D3d9Adapters; *Link != NULL; Link = &(*Link)->Next)
        {
            if (*Link == Adapter)
            {
                *Link = Adapter->Next;
                break;
            }
        }
        LeaveCriticalSection(&Ps4D3d9ObjectLock);
    }
    Adapter->Magic = 0;
    HeapFree(GetProcessHeap(), 0, Adapter);
    return S_OK;
}

HRESULT APIENTRY
OpenAdapter(D3DDDIARG_OPENADAPTER *Args)
{
    PS4_D3D9_ADAPTER *Adapter;

    if (Args == NULL || Args->Interface != 9 ||
        Args->pAdapterFuncs == NULL)
        return E_INVALIDARG;
    Adapter = (PS4_D3D9_ADAPTER *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Adapter));
    if (Adapter == NULL)
        return E_OUTOFMEMORY;
    Adapter->Magic = PS4_D3D9_ADAPTER_MAGIC;
    Adapter->hRTAdapter = (D3DKMT_HANDLE)(ULONG_PTR)Args->hAdapter;
    Adapter->Interface = Args->Interface;
    Adapter->DriverVersion = D3D_UMD_INTERFACE_VERSION;
    if (Args->pAdapterCallbacks != NULL)
        Adapter->Callbacks = *Args->pAdapterCallbacks;
    ZeroMemory(Args->pAdapterFuncs, sizeof(*Args->pAdapterFuncs));
    Args->pAdapterFuncs->pfnGetCaps = Ps4D3d9GetCaps;
    Args->pAdapterFuncs->pfnCreateDevice = Ps4D3d9CreateDevice;
    Args->pAdapterFuncs->pfnCloseAdapter = Ps4D3d9CloseAdapter;
    Args->hAdapter = (HANDLE)Adapter;
    Args->DriverVersion = D3D_UMD_INTERFACE_VERSION;
    if (Ps4D3d9LockReady)
    {
        EnterCriticalSection(&Ps4D3d9ObjectLock);
        Adapter->Next = Ps4D3d9Adapters;
        Ps4D3d9Adapters = Adapter;
        LeaveCriticalSection(&Ps4D3d9ObjectLock);
    }
    return S_OK;
}

BOOL WINAPI
DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved)
{
    (VOID)Reserved;
    if (Reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(Instance);
        InitializeCriticalSection(&Ps4D3d9ObjectLock);
        Ps4D3d9LockReady = TRUE;
    }
    else if (Reason == DLL_PROCESS_DETACH)
    {
        if (Ps4D3d9LockReady)
        {
            DeleteCriticalSection(&Ps4D3d9ObjectLock);
            Ps4D3d9LockReady = FALSE;
        }
    }
    return TRUE;
}
