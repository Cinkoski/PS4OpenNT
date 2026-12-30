/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D9 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     DXVA2 H.264 delegation to the PS4 UVD callback transport
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4d3d9.h"

#include <string.h>

#define PS4_D3D9_VIDEO_MAGIC 0x44394356UL

const GUID Ps4D3d9H264Guid =
{
    0x1b81be68, 0xa0c7, 0x11d3,
    {0xb9, 0x84, 0, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}
};

const GUID Ps4D3d9NoEncryptionGuid =
{
    0x1b81bed0, 0xa0c7, 0x11d3,
    {0xb9, 0x84, 0, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}
};

typedef struct _PS4_D3D9_VIDEO_DECODER
{
    ULONG Magic;
    PS4_D3D9_DEVICE *Device;
    PS4KMT_UVD_DECODER Decoder;
    PS4_UVD_DXVA_SEQUENCE Sequence;
    UCHAR SequenceData[PS4_UVD_H264_SEQUENCE_BYTES];
    ULONG PackedNv12Bytes;
    UCHAR *PackedNv12;
    PS4_D3D9_RESOURCE *Output;
    UINT OutputSubresource;
    DXVADDI_VIDEODESC Desc;
    BOOL Begun;
    HRESULT FrameResult;
} PS4_D3D9_VIDEO_DECODER;

static HRESULT
Ps4D3d9VideoStatus(NTSTATUS Status)
{
    if (Status >= 0)
        return S_OK;
    return HRESULT_FROM_NT(Status);
}

static PS4_D3D9_VIDEO_DECODER *
Ps4D3d9VideoDecoder(HANDLE Handle)
{
    PS4_D3D9_VIDEO_DECODER *Decoder =
        (PS4_D3D9_VIDEO_DECODER *)Handle;
    return Decoder != NULL &&
           Decoder->Magic == PS4_D3D9_VIDEO_MAGIC ? Decoder : NULL;
}

static BOOL
Ps4D3d9VideoSupported(
    const PS4_D3D9_DEVICE *Device,
    const GUID *Profile,
    const DXVADDI_VIDEODESC *Desc)
{
    return Device != NULL && Device->HasUvdDecode &&
           Device->UvdTransport != NULL &&
           Profile != NULL && IsEqualGUID(Profile, &Ps4D3d9H264Guid) &&
           Desc != NULL && Desc->Format == SOFTGPU_D3DDDIFMT_NV12 &&
           Ps4UvdVideoDimensionsSupported(
               Desc->SampleWidth, Desc->SampleHeight,
               Ps4KmtUvdSupportsHd(Device->UvdTransport) != FALSE);
}

static HRESULT APIENTRY
Ps4D3d9VideoCreateDecoder(
    HANDLE hDevice,
    D3DDDIARG_CREATEDECODEDEVICE *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9DeviceFromHandle(hDevice);
    PS4_D3D9_VIDEO_DECODER *Decoder;
    ULONG CodedWidth, CodedHeight;
    NTSTATUS Status;

    if (Device == NULL || Args == NULL ||
        !Ps4D3d9VideoSupported(Device, Args->pGuid, &Args->VideoDesc) ||
        Args->pConfig == NULL ||
        Args->pConfig->ConfigBitstreamRaw != 2 ||
        !IsEqualGUID(&Args->pConfig->guidConfigBitstreamEncryption,
                     &Ps4D3d9NoEncryptionGuid) ||
        !IsEqualGUID(&Args->pConfig->guidConfigMBcontrolEncryption,
                     &Ps4D3d9NoEncryptionGuid) ||
        !IsEqualGUID(&Args->pConfig->guidConfigResidDiffEncryption,
                     &Ps4D3d9NoEncryptionGuid) ||
        Device->ActiveVideoDecoder != NULL)
        return D3DERR_NOTAVAILABLE;

    Decoder = (PS4_D3D9_VIDEO_DECODER *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Decoder));
    if (Decoder == NULL)
        return E_OUTOFMEMORY;
    Decoder->Magic = PS4_D3D9_VIDEO_MAGIC;
    Decoder->Device = Device;
    Decoder->Desc = Args->VideoDesc;
    Decoder->Sequence.Data = Decoder->SequenceData;
    Decoder->Sequence.Capacity = sizeof(Decoder->SequenceData);
    CodedWidth = (Args->VideoDesc.SampleWidth + 15u) & ~15u;
    CodedHeight = (Args->VideoDesc.SampleHeight + 15u) & ~15u;
    Decoder->PackedNv12Bytes =
        (ULONG)Ps4UvdGetPackedNv12Bytes(
            Args->VideoDesc.SampleWidth, Args->VideoDesc.SampleHeight);
    if (Decoder->PackedNv12Bytes == 0)
    {
        HeapFree(GetProcessHeap(), 0, Decoder);
        return D3DERR_INVALIDCALL;
    }
    Decoder->PackedNv12 = (UCHAR *)HeapAlloc(
        GetProcessHeap(), 0, Decoder->PackedNv12Bytes);
    if (Decoder->PackedNv12 == NULL)
    {
        HeapFree(GetProcessHeap(), 0, Decoder);
        return E_OUTOFMEMORY;
    }
    Status = Ps4KmtUvdOpenDecoder(
        Device->UvdTransport, CodedWidth, CodedHeight,
        Args->VideoDesc.SampleWidth, Args->VideoDesc.SampleHeight,
        PS4_UVD_H264_MAX_TRANSFER_BYTES, &Decoder->Decoder);
    if (Status < 0)
    {
        HeapFree(GetProcessHeap(), 0, Decoder->PackedNv12);
        HeapFree(GetProcessHeap(), 0, Decoder);
        return Ps4D3d9VideoStatus(Status);
    }
    Decoder->FrameResult = D3DERR_INVALIDCALL;
    Device->ActiveVideoDecoder =
        (struct _PS4_D3D9_VIDEO_DECODER *)Decoder;
    Args->hDecode = (HANDLE)Decoder;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9VideoDestroyDecoder(HANDLE hDevice, HANDLE hDecode)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9DeviceFromHandle(hDevice);
    PS4_D3D9_VIDEO_DECODER *Decoder = Ps4D3d9VideoDecoder(hDecode);

    if (Device == NULL || Decoder == NULL || Decoder->Device != Device)
        return E_INVALIDARG;
    (VOID)Ps4KmtUvdCloseDecoder(&Decoder->Decoder);
    if (Device->ActiveVideoDecoder ==
        (struct _PS4_D3D9_VIDEO_DECODER *)Decoder)
        Device->ActiveVideoDecoder = NULL;
    HeapFree(GetProcessHeap(), 0, Decoder->PackedNv12);
    Decoder->Magic = 0;
    HeapFree(GetProcessHeap(), 0, Decoder);
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9VideoSetRenderTarget(
    HANDLE hDevice,
    CONST D3DDDIARG_SETDECODERENDERTARGET *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9DeviceFromHandle(hDevice);
    PS4_D3D9_VIDEO_DECODER *Decoder;
    PS4_D3D9_RESOURCE *Output;

    if (Device == NULL || Args == NULL)
        return E_INVALIDARG;
    Decoder = Ps4D3d9VideoDecoder(Args->hDecode);
    Output = Ps4D3d9ResourceFromHandle(Device, Args->hRenderTarget);
    if (Decoder == NULL || Decoder->Device != Device ||
        Output == NULL || Output->Format != SOFTGPU_D3DDDIFMT_NV12 ||
        Args->SubResourceIndex >= Output->SubresourceCount)
        return D3DERR_INVALIDCALL;
    Decoder->Output = Output;
    Decoder->OutputSubresource = Args->SubResourceIndex;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9VideoBeginFrame(
    HANDLE hDevice,
    D3DDDIARG_DECODEBEGINFRAME *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9DeviceFromHandle(hDevice);
    PS4_D3D9_VIDEO_DECODER *Decoder =
        Args != NULL ? Ps4D3d9VideoDecoder(Args->hDecode) : NULL;
    if (Device == NULL || Decoder == NULL || Decoder->Device != Device ||
        Decoder->Begun || Args->pPVPSetKey != NULL ||
        Decoder->Output == NULL)
        return D3DERR_INVALIDCALL;
    Decoder->Begun = TRUE;
    Decoder->FrameResult = D3DERR_INVALIDCALL;
    return S_OK;
}

static HRESULT APIENTRY
Ps4D3d9VideoEndFrame(
    HANDLE hDevice,
    D3DDDIARG_DECODEENDFRAME *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9DeviceFromHandle(hDevice);
    PS4_D3D9_VIDEO_DECODER *Decoder =
        Args != NULL ? Ps4D3d9VideoDecoder(Args->hDecode) : NULL;
    HRESULT Hr;

    if (Device == NULL || Decoder == NULL || Decoder->Device != Device ||
        !Decoder->Begun)
        return D3DERR_INVALIDCALL;
    Hr = Decoder->FrameResult;
    Decoder->Begun = FALSE;
    Decoder->Output = NULL;
    return Hr;
}

static HRESULT APIENTRY
Ps4D3d9VideoDecodeExecute(
    HANDLE hDevice,
    CONST D3DDDIARG_DECODEEXECUTE *Args)
{
    PS4_D3D9_DEVICE *Device = Ps4D3d9DeviceFromHandle(hDevice);
    PS4_D3D9_VIDEO_DECODER *Decoder =
        Args != NULL ? Ps4D3d9VideoDecoder(Args->hDecode) : NULL;
    PS4_UVD_DXVA_MAPPING Mappings[4] = {{0}};
    PS4_D3D9_RESOURCE *Resources[4] = {0};
    PS4_UVD_NV12_MEMORY Nv12 = {0};
    VOID *Output = NULL;
    UINT Index, Mapped = 0;
    NTSTATUS Status;
    HRESULT Hr;

    if (Device == NULL || Decoder == NULL || Decoder->Device != Device ||
        !Decoder->Begun || Decoder->Output == NULL ||
        Args->NumCompBuffers != ARRAYSIZE(Mappings) ||
        Args->pCompressedBuffers == NULL)
        return D3DERR_INVALIDCALL;

    Hr = S_OK;
    for (Index = 0; Index < Args->NumCompBuffers; ++Index)
    {
        VOID *Data = NULL;
        PS4_D3D9_RESOURCE *Resource =
            Ps4D3d9ResourceFromHandle(
                Device, Args->pCompressedBuffers[Index].hBuffer);
        if (Resource == NULL || Resource->SubresourceCount == 0 ||
            Resource->Format != Args->pCompressedBuffers[Index].CompressedBufferType)
        {
            Hr = D3DERR_INVALIDCALL;
            goto Cleanup;
        }
        Hr = Ps4D3d9LockAllocation(
            Device, Resource->Subresources[0].hAllocation,
            TRUE, FALSE, &Data);
        if (FAILED(Hr))
            goto Cleanup;
        Resources[Mapped] = Resource;
        Mappings[Mapped].Data = (const UCHAR *)Data;
        Mappings[Mapped].Bytes =
            Resource->Subresources[0].Layout.SubresourceBytes;
        Mappings[Mapped].Format =
            Args->pCompressedBuffers[Index].CompressedBufferType;
        ++Mapped;
    }

    /* Queued draws still read the previous picture in this surface. */
    Hr = Ps4D3d9FlushIfQueued(
        Device,
        Decoder->Output->Subresources[
            Decoder->OutputSubresource].hAllocation,
        FALSE);
    if (FAILED(Hr))
        goto Cleanup;
    Hr = Ps4D3d9LockAllocation(
        Device,
        Decoder->Output->Subresources[
            Decoder->OutputSubresource].hAllocation,
        FALSE, FALSE, &Output);
    if (FAILED(Hr))
        goto Cleanup;
    Nv12.Bytes =
        Decoder->Output->Subresources[
            Decoder->OutputSubresource].Layout.SubresourceBytes;
    Nv12.LumaPitch =
        Decoder->Output->Subresources[
            Decoder->OutputSubresource].Layout.RowPitch;
    Nv12.ChromaPitch = Nv12.LumaPitch;
    Nv12.ChromaOffset =
        (SIZE_T)Decoder->Output->Height * Nv12.LumaPitch;
    Status = Ps4UvdExecuteDxvaH264(
        &Decoder->Decoder, &Decoder->Sequence,
        Args, Mappings, Mapped, NULL, 0,
        Decoder->PackedNv12, Decoder->PackedNv12Bytes,
        Output, &Nv12);
    Hr = Ps4D3d9VideoStatus(Status);

Cleanup:
    if (Output != NULL)
        Ps4D3d9UnlockAllocation(
            Device, Decoder->Output->Subresources[
                Decoder->OutputSubresource].hAllocation);
    while (Mapped != 0)
    {
        --Mapped;
        Ps4D3d9UnlockAllocation(
            Device, Resources[Mapped]->Subresources[0].hAllocation);
    }
    Decoder->FrameResult = Hr;
    return Hr;
}

VOID
Ps4D3d9DestroyVideoDevice(PS4_D3D9_DEVICE *Device)
{
    if (Device == NULL || Device->ActiveVideoDecoder == NULL)
        return;
    (VOID)Ps4D3d9VideoDestroyDecoder(
        Device, (HANDLE)Device->ActiveVideoDecoder);
}

HRESULT
Ps4D3d9PopulateVideoFuncs(D3DDDI_DEVICEFUNCS *Funcs)
{
    if (Funcs == NULL)
        return E_INVALIDARG;
    Funcs->pfnCreateDecodeDevice = Ps4D3d9VideoCreateDecoder;
    Funcs->pfnDestroyDecodeDevice = Ps4D3d9VideoDestroyDecoder;
    Funcs->pfnSetDecodeRenderTarget = Ps4D3d9VideoSetRenderTarget;
    Funcs->pfnDecodeBeginFrame = Ps4D3d9VideoBeginFrame;
    Funcs->pfnDecodeEndFrame = Ps4D3d9VideoEndFrame;
    Funcs->pfnDecodeExecute = Ps4D3d9VideoDecodeExecute;
    return S_OK;
}
