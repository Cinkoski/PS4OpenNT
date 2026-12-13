/*
 * PROJECT:     LiberNT PS4 graphics
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Map linear DXVA resources for the PS4 decode transport
 */

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windows.h>
#include <d3dkmthk.h>
#include <d3dumddi.h>
#include <ps4/ps4kmt.h>
#include <ps4/ps4uvd_dxva.h>

#include "softgpuum_backend.h"

/* DXVA_ModeH264_E and DXVA_NoEncrypt, from dxva.h. */
static const GUID Ps4VideoAvc = {0x1b81be68, 0xa0c7, 0x11d3, {0xb9, 0x84, 0, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};
static const GUID Ps4VideoNoEncrypt = {0x1b81bed0, 0xa0c7, 0x11d3, {0xb9, 0x84, 0, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}};
static const DXVADDI_DECODEBUFFERINFO Ps4VideoBuffers[] = {
    {.CompressedBufferType = D3DDDIFMT_PICTUREPARAMSDATA,
     .CreationWidth = sizeof(DXVA_PicParams_H264), .CreationHeight = 1, .CreationPool = D3DDDIPOOL_VIDEOMEMORY},
    {.CompressedBufferType = D3DDDIFMT_INVERSEQUANTIZATIONDATA,
     .CreationWidth = sizeof(DXVA_Qmatrix_H264), .CreationHeight = 1, .CreationPool = D3DDDIPOOL_VIDEOMEMORY},
    {.CompressedBufferType = D3DDDIFMT_SLICECONTROLDATA,
     .CreationWidth = PS4_UVD_H264_MAX_SLICES * sizeof(DXVA_Slice_H264_Short),
     .CreationHeight = 1, .CreationPool = D3DDDIPOOL_VIDEOMEMORY},
    {.CompressedBufferType = D3DDDIFMT_BITSTREAMDATA,
     .CreationWidth = PS4_UVD_H264_MAX_TRANSFER_BYTES + PS4_UVD_H264_SEQUENCE_BYTES,
     .CreationHeight = 1, .CreationPool = D3DDDIPOOL_VIDEOMEMORY}
};

static BOOL
Ps4VideoDescriptionValid(const GUID *Guid, const DXVADDI_VIDEODESC *Description, BOOL Hd)
{
    return Guid && IsEqualGUID(Guid, &Ps4VideoAvc) && Description->Format == SOFTGPU_D3DDDIFMT_NV12 &&
           Ps4UvdVideoDimensionsSupported(Description->SampleWidth, Description->SampleHeight, Hd != FALSE);
}

HRESULT
SoftGpuUmGetPs4VideoCaps(const D3DDDIARG_GETCAPS *Data, BOOL Hd)
{
    const UINT One = 1, BufferCount = ARRAYSIZE(Ps4VideoBuffers);
    const D3DDDIFORMAT Format = SOFTGPU_D3DDDIFMT_NV12;
    const DXVADDI_CONFIGPICTUREDECODE Config = {
        .guidConfigBitstreamEncryption = Ps4VideoNoEncrypt,
        .guidConfigMBcontrolEncryption = Ps4VideoNoEncrypt,
        .guidConfigResidDiffEncryption = Ps4VideoNoEncrypt,
        .ConfigBitstreamRaw = 2, .ConfigMinRenderTargetBuffCount = 5
    };
    const void *Value;
    SIZE_T Size;
    switch (Data->Type)
    {
        case D3DDDICAPS_GETDECODEGUIDCOUNT:
            Value = &One; Size = sizeof(One); break;
        case D3DDDICAPS_GETDECODEGUIDS:
            Value = &Ps4VideoAvc; Size = sizeof(Ps4VideoAvc); break;
        case D3DDDICAPS_GETDECODERTFORMATCOUNT:
        case D3DDDICAPS_GETDECODERTFORMATS:
            if (!Data->pInfo || !IsEqualGUID((const GUID *)Data->pInfo, &Ps4VideoAvc))
                return E_INVALIDARG;
            if (Data->Type == D3DDDICAPS_GETDECODERTFORMATCOUNT)
            {
                Value = &One; Size = sizeof(One);
            }
            else
            {
                Value = &Format; Size = sizeof(Format);
            }
            break;
        case D3DDDICAPS_GETDECODECOMPRESSEDBUFFERINFOCOUNT:
        case D3DDDICAPS_GETDECODECOMPRESSEDBUFFERINFO:
        case D3DDDICAPS_GETDECODECONFIGURATIONCOUNT:
        case D3DDDICAPS_GETDECODECONFIGURATIONS:
        {
            const DXVADDI_DECODEINPUT *Input = Data->pInfo;
            if (!Input || !Ps4VideoDescriptionValid(Input->pGuid, &Input->VideoDesc, Hd))
                return E_INVALIDARG;
            if (Data->Type == D3DDDICAPS_GETDECODECOMPRESSEDBUFFERINFOCOUNT)
            {
                Value = &BufferCount; Size = sizeof(BufferCount);
            }
            else if (Data->Type == D3DDDICAPS_GETDECODECOMPRESSEDBUFFERINFO)
            {
                Value = Ps4VideoBuffers; Size = sizeof(Ps4VideoBuffers);
            }
            else if (Data->Type == D3DDDICAPS_GETDECODECONFIGURATIONCOUNT)
            {
                Value = &One; Size = sizeof(One);
            }
            else
            {
                Value = &Config; Size = sizeof(Config);
            }
            break;
        }
        default:
            return E_NOTIMPL;
    }
    if (Data->DataSize < Size)
        return E_INVALIDARG;
    CopyMemory(Data->pData, Value, Size);
    return S_OK;
}

HRESULT
SoftGpuUmGetPs4VideoLayout(const D3DDDIARG_CREATERESOURCE *Resource, BOOL Hd,
                          const D3DDDI_SURFACEINFO *Surface, SOFTGPUUM_SURFACE_LAYOUT *Layout)
{
    if (!Resource->Flags.DecodeCompressedBuffer && !Resource->Flags.DecodeRenderTarget)
        return E_NOTIMPL;
    if (!Surface->Width || !Surface->Height || Surface->Depth > 1 || Surface->pSysMem ||
        Surface->SysMemPitch || Surface->SysMemSlicePitch)
        return E_INVALIDARG;

    if (Resource->Format == SOFTGPU_D3DDDIFMT_NV12)
    {
        if (!Resource->Flags.DecodeRenderTarget || Resource->Flags.DecodeCompressedBuffer ||
            !Ps4UvdVideoDimensionsSupported(Surface->Width, Surface->Height, Hd != FALSE))
            return E_INVALIDARG;
        Layout->Pitch = (Surface->Width + 15) & ~15UL;
        Layout->StorageHeight = (Surface->Height + 15) & ~15UL;
        Layout->PlaneCount = 2;
        Layout->BitsPerPixel = 12;
        Layout->PlaneOffsets[1] = Layout->Pitch * Layout->StorageHeight;
        Layout->PlanePitches[0] = Layout->PlanePitches[1] = Layout->Pitch;
        Layout->Size = Layout->PlaneOffsets[1] * 3 / 2;
        return S_OK;
    }
    for (UINT Index = 0; Index < ARRAYSIZE(Ps4VideoBuffers); ++Index)
    {
        if (Resource->Format != Ps4VideoBuffers[Index].CompressedBufferType)
            continue;
        if (!Resource->Flags.DecodeCompressedBuffer || Resource->Flags.DecodeRenderTarget ||
            Surface->Width > Ps4VideoBuffers[Index].CreationWidth || Surface->Height != 1)
            return E_INVALIDARG;
        Layout->Pitch = (Surface->Width + 15) & ~15UL;
        Layout->StorageHeight = 1;
        Layout->PlaneCount = 1;
        Layout->BitsPerPixel = 8;
        Layout->PlanePitches[0] = Layout->Pitch;
        Layout->Size = Layout->Pitch;
        return S_OK;
    }
    return E_NOTIMPL;
}

typedef struct _SOFTGPUUM_PS4_VIDEO
{
    CRITICAL_SECTION Lock;
    PPS4KMT_DEVICE Transport;
    PS4KMT_UVD_DECODER Decoder;
    ULONG LastHandle;
    HANDLE DecodeHandle, Target;
    UINT TargetSubresource;
    BOOL Begun, Executed, Faulted;
    HRESULT FrameResult;
    PS4_UVD_DXVA_SEQUENCE Sequence;
    UCHAR SequenceData[PS4_UVD_H264_SEQUENCE_BYTES];
    UCHAR *Packed;
    ULONG PackedBytes;
} SOFTGPUUM_PS4_VIDEO;

BOOL
SoftGpuUmPs4VideoSupportsHd(const SOFTGPUUM_PS4_VIDEO *Video)
{
    return Ps4KmtUvdSupportsHd(Video->Transport);
}

static HRESULT
Ps4VideoResult(NTSTATUS Status)
{
    return Status == STATUS_SUCCESS ? S_OK : Status < 0 ? HRESULT_FROM_NT(Status) : E_UNEXPECTED;
}

static BOOL
Ps4VideoNeedsNewSession(HRESULT Result)
{
    switch (Result)
    {
        case HRESULT_FROM_NT(STATUS_DEVICE_REMOVED):
        case HRESULT_FROM_NT(STATUS_DEVICE_NOT_READY):
        case HRESULT_FROM_NT(STATUS_DEVICE_NOT_CONNECTED):
        case HRESULT_FROM_NT(STATUS_IO_TIMEOUT):
        case HRESULT_FROM_NT(STATUS_IO_DEVICE_ERROR):
        case HRESULT_FROM_NT(STATUS_INVALID_DEVICE_STATE):
        case HRESULT_FROM_NT(STATUS_CANCELLED):
        case HRESULT_FROM_NT(STATUS_UNSUCCESSFUL):
        case E_UNEXPECTED:
            return TRUE;
        default:
            return FALSE;
    }
}

HRESULT
SoftGpuUmExecutePs4H264(
    HANDLE Device,
    const PS4KMT_UVD_DECODER *Decoder,
    PS4_UVD_DXVA_SEQUENCE *Sequence,
    const D3DDDIARG_DECODEEXECUTE *Execute,
    HANDLE Target, UINT TargetSubresource,
    void *PackedNv12, ULONG PackedBytes)
{
    SOFTGPUUM_RESOURCE_MAPPING Buffers[4] = {0}, Output = {0};
    PS4_UVD_DXVA_MAPPING Views[ARRAYSIZE(Buffers)];
    UINT MappedCount = 0;
    HRESULT Result;

    if (!Device || !Decoder || !Sequence || !Execute || !Execute->pCompressedBuffers ||
        Execute->NumCompBuffers != ARRAYSIZE(Buffers) || !Target || !PackedNv12)
        return E_INVALIDARG;

    for (UINT Index = 0; Index < ARRAYSIZE(Buffers); ++Index)
    {
        const HANDLE Resource = Execute->pCompressedBuffers[Index].hBuffer;
        if (!Resource || Resource == Target)
        {
            Result = E_INVALIDARG;
            goto Done;
        }
        Result = SoftGpuUmMapResource(Device, Resource, 0, FALSE, &Buffers[Index]);
        if (FAILED(Result))
            goto Done;
        ++MappedCount;
        Views[Index] = (PS4_UVD_DXVA_MAPPING){
            .Data = Buffers[Index].Data, .Bytes = Buffers[Index].Size, .Format = Buffers[Index].Format
        };
    }

    Result = SoftGpuUmMapResource(Device, Target, TargetSubresource, TRUE, &Output);
    if (FAILED(Result))
        goto Done;
    if (Output.Format != SOFTGPU_D3DDDIFMT_NV12 || Output.PlaneCount != 2 ||
        Output.PlaneOffsets[0] != 0 || Output.Width < Decoder->VisibleWidth ||
        Output.Height < Decoder->VisibleHeight)
    {
        Result = E_INVALIDARG;
        goto Done;
    }

    const PS4_UVD_NV12_MEMORY Layout = {
        .Bytes = Output.Size, .ChromaOffset = Output.PlaneOffsets[1],
        .LumaPitch = Output.PlanePitches[0], .ChromaPitch = Output.PlanePitches[1]
    };
    const NTSTATUS Status = Ps4UvdExecuteDxvaH264(Decoder, Sequence, Execute, Views, ARRAYSIZE(Views),
                                                  NULL, 0, PackedNv12, PackedBytes, Output.Data, &Layout);
    Result = Ps4VideoResult(Status);

Done:
    if (Output.Resource != NULL)
    {
        const HRESULT Unlock = SoftGpuUmUnmapResource(Device, &Output);
        if (FAILED(Unlock) && SUCCEEDED(Result))
            Result = Unlock;
    }
    while (MappedCount != 0)
    {
        const HRESULT Unlock = SoftGpuUmUnmapResource(Device, &Buffers[--MappedCount]);
        if (FAILED(Unlock) && SUCCEEDED(Result))
            Result = Unlock;
    }
    return Result;
}

static HRESULT APIENTRY
Ps4VideoCreate(HANDLE Device, D3DDDIARG_CREATEDECODEDEVICE *Data)
{
    SOFTGPUUM_PS4_VIDEO *Video = SoftGpuUmGetPs4Video(Device);
    if (!Video || !Data)
        return E_INVALIDARG;
    Data->hDecode = NULL;
    if (!Ps4VideoDescriptionValid(Data->pGuid, &Data->VideoDesc, SoftGpuUmPs4VideoSupportsHd(Video)) || !Data->pConfig ||
        Data->pConfig->ConfigBitstreamRaw != 2 ||
        !IsEqualGUID(&Data->pConfig->guidConfigBitstreamEncryption, &Ps4VideoNoEncrypt) ||
        !IsEqualGUID(&Data->pConfig->guidConfigMBcontrolEncryption, &Ps4VideoNoEncrypt) ||
        !IsEqualGUID(&Data->pConfig->guidConfigResidDiffEncryption, &Ps4VideoNoEncrypt))
        return E_INVALIDARG;

    const ULONG Width = Data->VideoDesc.SampleWidth, Height = Data->VideoDesc.SampleHeight;
    const ULONG PackedBytes = Ps4UvdGetPackedNv12Bytes(Width, Height);
    if (!PackedBytes)
        return E_INVALIDARG;

    EnterCriticalSection(&Video->Lock);
    HRESULT Result = E_FAIL;
    if (!Video->DecodeHandle && Video->LastHandle != ~(ULONG)0)
    {
        LONG Status = Ps4KmtUvdCloseDecoder(&Video->Decoder);
        if (Status != STATUS_SUCCESS)
            Result = Ps4VideoResult(Status);
        else
        {
            Video->Packed = HeapAlloc(GetProcessHeap(), 0, PackedBytes);
            if (!Video->Packed)
                Result = E_OUTOFMEMORY;
            else
            {
                Status = Ps4KmtUvdOpenDecoder(Video->Transport, (Width + 15) & ~15UL, (Height + 15) & ~15UL,
                                             Width, Height, PS4_UVD_H264_MAX_TRANSFER_BYTES, &Video->Decoder);
                Result = Ps4VideoResult(Status);
                if (Status == STATUS_SUCCESS)
                {
                    Video->PackedBytes = PackedBytes;
                    Video->Sequence.Bytes = 0;
                    Video->Faulted = FALSE;
                    Data->hDecode = Video->DecodeHandle = (HANDLE)(ULONG_PTR)++Video->LastHandle;
                }
                else
                {
                    HeapFree(GetProcessHeap(), 0, Video->Packed);
                    Video->Packed = NULL;
                }
            }
        }
    }
    LeaveCriticalSection(&Video->Lock);
    return Result;
}

static HRESULT APIENTRY
Ps4VideoDestroy(HANDLE Device, HANDLE Decode)
{
    SOFTGPUUM_PS4_VIDEO *Video = SoftGpuUmGetPs4Video(Device);
    if (!Video || !Decode)
        return E_INVALIDARG;
    EnterCriticalSection(&Video->Lock);
    HRESULT Result = E_INVALIDARG;
    if (Video->DecodeHandle == Decode)
    {
        const LONG Status = Ps4KmtUvdCloseDecoder(&Video->Decoder);
        Result = Ps4VideoResult(Status);
        if (Status == STATUS_SUCCESS)
        {
            HeapFree(GetProcessHeap(), 0, Video->Packed);
            Video->Packed = NULL;
            Video->DecodeHandle = Video->Target = NULL;
            Video->Begun = Video->Executed = FALSE;
        }
        else
            Video->Faulted = TRUE;
    }
    LeaveCriticalSection(&Video->Lock);
    return Result;
}

static HRESULT APIENTRY
Ps4VideoSetTarget(HANDLE Device, const D3DDDIARG_SETDECODERENDERTARGET *Data)
{
    SOFTGPUUM_PS4_VIDEO *Video = SoftGpuUmGetPs4Video(Device);
    if (!Video || !Data || !Data->hDecode || !Data->hRenderTarget)
        return E_INVALIDARG;
    EnterCriticalSection(&Video->Lock);
    HRESULT Result = E_INVALIDARG;
    if (Video->DecodeHandle == Data->hDecode && !Video->Begun && !Video->Faulted)
    {
        Video->Target = Data->hRenderTarget;
        Video->TargetSubresource = Data->SubResourceIndex;
        Result = S_OK;
    }
    LeaveCriticalSection(&Video->Lock);
    return Result;
}

static HRESULT APIENTRY
Ps4VideoBegin(HANDLE Device, D3DDDIARG_DECODEBEGINFRAME *Data)
{
    SOFTGPUUM_PS4_VIDEO *Video = SoftGpuUmGetPs4Video(Device);
    if (!Video || !Data || !Data->hDecode || Data->pPVPSetKey)
        return E_INVALIDARG;
    EnterCriticalSection(&Video->Lock);
    HRESULT Result = E_INVALIDARG;
    if (Video->DecodeHandle == Data->hDecode && Video->Target && !Video->Begun && !Video->Faulted)
    {
        Video->Begun = TRUE;
        Video->Executed = FALSE;
        Result = S_OK;
    }
    LeaveCriticalSection(&Video->Lock);
    return Result;
}

static HRESULT APIENTRY
Ps4VideoExecute(HANDLE Device, const D3DDDIARG_DECODEEXECUTE *Data)
{
    SOFTGPUUM_PS4_VIDEO *Video = SoftGpuUmGetPs4Video(Device);
    if (!Video || !Data || !Data->hDecode)
        return E_INVALIDARG;
    EnterCriticalSection(&Video->Lock);
    HRESULT Result = E_INVALIDARG;
    if (Video->DecodeHandle == Data->hDecode && Video->Begun && !Video->Executed && !Video->Faulted)
    {
        Result = SoftGpuUmExecutePs4H264(Device, &Video->Decoder, &Video->Sequence, Data, Video->Target,
                                        Video->TargetSubresource, Video->Packed, Video->PackedBytes);
        Video->Executed = TRUE;
        Video->FrameResult = Result;
        if (Ps4VideoNeedsNewSession(Result))
        {
            Video->Faulted = TRUE;
            Video->Sequence.Bytes = 0;
        }
    }
    LeaveCriticalSection(&Video->Lock);
    return Result;
}

static HRESULT APIENTRY
Ps4VideoEnd(HANDLE Device, D3DDDIARG_DECODEENDFRAME *Data)
{
    SOFTGPUUM_PS4_VIDEO *Video = SoftGpuUmGetPs4Video(Device);
    if (!Video || !Data || !Data->hDecode || Data->pHandleComplete)
        return E_INVALIDARG;
    EnterCriticalSection(&Video->Lock);
    HRESULT Result = E_INVALIDARG;
    if (Video->DecodeHandle == Data->hDecode && Video->Begun)
    {
        Result = Video->Executed ? Video->FrameResult : E_INVALIDARG;
        Video->Begun = FALSE;
        Video->Target = NULL;
    }
    LeaveCriticalSection(&Video->Lock);
    return Result;
}

SOFTGPUUM_PS4_VIDEO *
SoftGpuUmInitPs4Video(HANDLE Device, D3DDDI_DEVICEFUNCS *Functions)
{
    PPS4KMT_DEVICE Transport;
    const LONG Status = SoftGpuUmOpenPs4VideoTransport(Device, &Transport);
    if (Status != STATUS_SUCCESS)
        return NULL;
    SOFTGPUUM_PS4_VIDEO *Video = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Video));
    if (!Video)
    {
        Ps4KmtClose(Transport);
        OutputDebugStringA("softgpuum: could not allocate PS4 video state\n");
        return NULL;
    }

    InitializeCriticalSection(&Video->Lock);
    Video->Transport = Transport;
    Video->Sequence.Data = Video->SequenceData;
    Video->Sequence.Capacity = sizeof(Video->SequenceData);
    Functions->pfnCreateDecodeDevice = Ps4VideoCreate;
    Functions->pfnDestroyDecodeDevice = Ps4VideoDestroy;
    Functions->pfnSetDecodeRenderTarget = Ps4VideoSetTarget;
    Functions->pfnDecodeBeginFrame = Ps4VideoBegin;
    Functions->pfnDecodeExecute = Ps4VideoExecute;
    Functions->pfnDecodeEndFrame = Ps4VideoEnd;
    return Video;
}

HRESULT
SoftGpuUmCanDestroyPs4Video(SOFTGPUUM_PS4_VIDEO *Video)
{
    if (!Video)
        return S_OK;
    EnterCriticalSection(&Video->Lock);
    const HRESULT Result = Video->DecodeHandle ? E_FAIL : Ps4VideoResult(Ps4KmtUvdCloseDecoder(&Video->Decoder));
    LeaveCriticalSection(&Video->Lock);
    return Result;
}

void
SoftGpuUmDestroyPs4Video(SOFTGPUUM_PS4_VIDEO *Video)
{
    if (Video)
    {
        Ps4KmtClose(Video->Transport);
        DeleteCriticalSection(&Video->Lock);
        HeapFree(GetProcessHeap(), 0, Video);
    }
}
