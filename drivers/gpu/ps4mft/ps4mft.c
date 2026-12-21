/*
 * PROJECT:     LiberNT PS4 Media Foundation transforms
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Native UVD H.264 decode and VCE H.264 encode MFTs
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#define COBJMACROS
#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <rpcproxy.h>
#include <initguid.h>
#include <ps4/ps4kmt.h>
#include <ps4/ps4uvd_annexb.h>
#include "ps4mft_nv12.h"

#define PS4MFT_MAX_SAMPLE_BYTES PS4_VCE_H264_MAX_TRANSFER_BYTES
#define PS4MFT_BACKEND_NONE     0UL
#define PS4MFT_BACKEND_HARDWARE 1UL

BOOL WINAPI
DllMain(HINSTANCE Instance, DWORD Reason, LPVOID Reserved)
{
    (void)Reserved;
    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);
    return TRUE;
}

static const CLSID CLSID_Ps4H264DecoderMFT =
    {0x829b9f63, 0x4b6d, 0x4c0b, {0x95, 0x87, 0x6e, 0xea, 0x8a, 0x6e, 0x94, 0x11}};
static const CLSID CLSID_Ps4H264EncoderMFT =
    {0x19f4d8aa, 0xfac3, 0x4ec2, {0xb7, 0xce, 0x6e, 0xd4, 0xc9, 0x91, 0x0f, 0x62}};
static const GUID Ps4D3d11Texture2D =
    {0x6f15aaf2, 0xd208, 0x4e89, {0x9a, 0xb4, 0x48, 0x95, 0x35, 0xd3, 0x4f, 0x9c}};
static const GUID PS4MFT_ATTRIBUTE_BACKEND =
    {0x8b4b8c1b, 0x8d7c, 0x48e6, {0xb2, 0x39, 0xe8, 0xe0, 0x2d, 0xd7, 0x13, 0x7b}};

typedef enum _PS4MFT_KIND
{
    Ps4MftDecoder,
    Ps4MftEncoder
} PS4MFT_KIND;

typedef struct _PS4_MF_LOCK
{
    IMFMediaBuffer *Buffer;
    IMF2DBuffer2 *Buffer2D;
    ID3D11Texture2D *Texture;
    ID3D11DeviceContext *Context;
    ID3D11Texture2D *Staging;
    BYTE *Data;
    BYTE *Base;
    DWORD Length;
    DWORD MaximumLength;
    LONG Pitch;
    UINT Subresource;
    BOOL Write;
    BOOL TwoDLocked;
    BOOL BufferLocked;
    BOOL TextureMapped;
} PS4_MF_LOCK;

typedef struct _PS4_MFT
{
    IMFTransform Transform;
    LONG References;
    CRITICAL_SECTION Lock;
    PS4MFT_KIND Kind;
    IMFMediaType *InputType, *OutputType;
    IMFAttributes *Attributes;
    IUnknown *D3dManager;
    MFT_INPUT_STREAM_INFO InputInfo;
    MFT_OUTPUT_STREAM_INFO OutputInfo;
    PPS4KMT_DEVICE Device;
    PS4KMT_UVD_DECODER Decoder;
    PS4KMT_VCE_ENCODER Encoder;
    PS4_UVD_H264_ANNEXB_STATE AnnexB;
    UINT Width, Height, CodedWidth, CodedHeight;
    UINT FrameRateNumerator, FrameRateDenominator;
    UINT InputStride;
    UINT Profile, Level;
    UINT QpI, QpP;
    UINT FrameNumber;
    UINT IntraPeriod;
    BOOL ForceKeyFrame;
    BYTE *PendingInput;
    UINT PendingInputBytes, PendingInputCapacity;
    BYTE *PendingOutput;
    UINT PendingOutputBytes, PendingOutputCapacity;
    LONGLONG PendingPts, PendingDuration;
    BOOL PendingKeyFrame;
    BOOL Draining, EndOfStream;
} PS4_MFT;

static LONG ObjectCount;
static LONG ServerLocks;

static inline PS4_MFT *
Ps4MftFromTransform(IMFTransform *Transform)
{
    return CONTAINING_RECORD(Transform, PS4_MFT, Transform);
}

static HRESULT
Ps4MftStatus(LONG Status)
{
    return Status == STATUS_SUCCESS ? S_OK : HRESULT_FROM_NT(Status);
}

static HRESULT
Ps4MftGetPair(IMFAttributes *Attributes, REFGUID Key, UINT *High, UINT *Low)
{
    UINT64 Value;
    HRESULT Hr;
    if (FAILED(Hr = IMFAttributes_GetUINT64(Attributes, Key, &Value)))
        return Hr;
    *High = (UINT)(Value >> 32);
    *Low = (UINT)Value;
    return S_OK;
}

static HRESULT
Ps4MftCopyType(IMFMediaType *Source, IMFMediaType **Copy)
{
    IMFMediaType *Type;
    HRESULT Hr;
    if (FAILED(Hr = MFCreateMediaType(&Type)))
        return Hr;
    Hr = IMFMediaType_CopyAllItems(Source, (IMFAttributes *)Type);
    if (FAILED(Hr))
        IMFMediaType_Release(Type);
    else
        *Copy = Type;
    return Hr;
}

static HRESULT
Ps4MftCapabilities(PS4MFT_KIND Kind, const PS4GPU_ESCAPE_QUERY_VIDEO_CAPS *Caps)
{
    ULONG Codec = Kind == Ps4MftDecoder ?
        PS4GPU_VIDEO_CODEC_H264 : PS4GPU_VIDEO_CODEC_H264_ENCODE;
    ULONG State = Kind == Ps4MftDecoder ?
        Caps->StateFlags : Caps->EncodeStateFlags;
    if ((Caps->CodecCaps & Codec) == 0 ||
        (Caps->FormatCaps & PS4GPU_VIDEO_FORMAT_NV12) == 0 ||
        (State & PS4GPU_VIDEO_STATE_ENABLED) == 0 ||
        (State & PS4GPU_VIDEO_STATE_HARDWARE_QUALIFIED) == 0 ||
        (State & PS4GPU_VIDEO_STATE_LEGAL_CONSENT) == 0 ||
        (State & PS4GPU_VIDEO_STATE_RECOVERY_REQUIRED) != 0)
        return MF_E_UNSUPPORTED_SERVICE;
    return S_OK;
}

static void
Ps4MftDestroySessions(PS4_MFT *Mft)
{
    if (Mft->Kind == Ps4MftDecoder)
        (void)Ps4KmtUvdCloseDecoder(&Mft->Decoder);
    else
        (void)Ps4KmtVceCloseEncoder(&Mft->Encoder);
    ZeroMemory(&Mft->AnnexB, sizeof(Mft->AnnexB));
    Mft->PendingInputBytes = 0;
    Mft->PendingOutputBytes = 0;
    Mft->FrameNumber = 0;
    Mft->Draining = FALSE;
    Mft->EndOfStream = FALSE;
}

static HRESULT
Ps4MftOpenDevice(PS4_MFT *Mft)
{
    PS4GPU_ESCAPE_QUERY_VIDEO_CAPS Caps = {0};
    LONG Status;
    HRESULT Hr;

    if (Mft->Device == NULL)
    {
        Status = Ps4KmtOpen(&Mft->Device);
        if (Status != STATUS_SUCCESS)
            return Ps4MftStatus(Status);
    }
    Status = Ps4KmtQueryVideoCaps(Mft->Device, &Caps);
    if (Status != STATUS_SUCCESS)
        return Ps4MftStatus(Status);
    Hr = Ps4MftCapabilities(Mft->Kind, &Caps);
    if (SUCCEEDED(Hr))
        IMFAttributes_SetUINT32(Mft->Attributes,
                                &PS4MFT_ATTRIBUTE_BACKEND,
                                PS4MFT_BACKEND_HARDWARE);
    return Hr;
}

static HRESULT
Ps4MftOpenDecoder(PS4_MFT *Mft, const PS4_UVD_H264_ACCESS_UNIT *AccessUnit)
{
    LONG Status;
    HRESULT Hr;

    Hr = Ps4MftOpenDevice(Mft);
    if (FAILED(Hr))
        return Hr;
    if (Mft->Decoder.Device != NULL &&
        Mft->CodedWidth == AccessUnit->Picture.CodedWidth &&
        Mft->CodedHeight == AccessUnit->Picture.CodedHeight &&
        Mft->Width == AccessUnit->VisibleWidth &&
        Mft->Height == AccessUnit->VisibleHeight)
        return S_OK;
    (void)Ps4KmtUvdCloseDecoder(&Mft->Decoder);
    Status = Ps4KmtUvdOpenDecoder(
        Mft->Device, AccessUnit->Picture.CodedWidth, AccessUnit->Picture.CodedHeight,
        AccessUnit->VisibleWidth, AccessUnit->VisibleHeight,
        PS4_UVD_H264_MAX_TRANSFER_BYTES, &Mft->Decoder);
    if (Status != STATUS_SUCCESS)
        return Ps4MftStatus(Status);
    Mft->CodedWidth = AccessUnit->Picture.CodedWidth;
    Mft->CodedHeight = AccessUnit->Picture.CodedHeight;
    Mft->Width = AccessUnit->VisibleWidth;
    Mft->Height = AccessUnit->VisibleHeight;
    return S_OK;
}

static HRESULT
Ps4MftOpenEncoder(PS4_MFT *Mft)
{
    PS4_VCE_H264_CONFIG Config = {0};
    LONG Status;
    HRESULT Hr;

    if (Mft->Encoder.Device != NULL)
        return S_OK;
    Hr = Ps4MftOpenDevice(Mft);
    if (FAILED(Hr))
        return Hr;
    Config.CodedWidth = Mft->CodedWidth =
        (Mft->Width + 15U) & ~15U;
    Config.CodedHeight = Mft->CodedHeight =
        (Mft->Height + 15U) & ~15U;
    Config.VisibleWidth = Mft->Width;
    Config.VisibleHeight = Mft->Height;
    Config.ProfileIdc = Mft->Profile == 66 ? 66 : 77;
    Config.LevelIdc = Mft->Level ? Mft->Level : 40;
    Config.FrameRateNumerator = Mft->FrameRateNumerator;
    Config.FrameRateDenominator = Mft->FrameRateDenominator;
    Config.QpI = Mft->QpI;
    Config.QpP = Mft->QpP;
    Config.MaxBitstreamBytes = PS4_VCE_H264_MAX_TRANSFER_BYTES;
    Status = Ps4KmtVceOpenEncoder(Mft->Device, &Config, &Mft->Encoder);
    return Ps4MftStatus(Status);
}

static HRESULT
Ps4MftLockMediaBuffer(IMFMediaBuffer *Buffer, BOOL Write, PS4_MF_LOCK *Lock)
{
    HRESULT Hr;
    IMFDXGIBuffer *Dxgi = NULL;
    ID3D11Device *Device = NULL;
    D3D11_TEXTURE2D_DESC Desc = {0};
    D3D11_MAPPED_SUBRESOURCE Map = {0};
    ZeroMemory(Lock, sizeof(*Lock));
    Lock->Buffer = Buffer;
    Lock->Write = Write;
    IMFMediaBuffer_AddRef(Buffer);

    Hr = IMFMediaBuffer_QueryInterface(Buffer, &IID_IMF2DBuffer2, (void **)&Lock->Buffer2D);
    if (SUCCEEDED(Hr))
    {
        Hr = IMF2DBuffer2_Lock2DSize(
            Lock->Buffer2D,
            Write ? MF2DBuffer_LockFlags_Write : MF2DBuffer_LockFlags_Read,
            &Lock->Data, &Lock->Pitch, &Lock->Base, &Lock->Length);
        if (SUCCEEDED(Hr))
        {
            Lock->TwoDLocked = TRUE;
            return S_OK;
        }
    }
    if (Lock->Buffer2D)
    {
        IMF2DBuffer2_Release(Lock->Buffer2D);
        Lock->Buffer2D = NULL;
    }

    Hr = IMFMediaBuffer_QueryInterface(Buffer, &IID_IMFDXGIBuffer, (void **)&Dxgi);
    if (SUCCEEDED(Hr))
    {
        Hr = IMFDXGIBuffer_GetSubresourceIndex(Dxgi, &Lock->Subresource);
        if (SUCCEEDED(Hr))
            Hr = IMFDXGIBuffer_GetResource(Dxgi, &Ps4D3d11Texture2D,
                                           (void **)&Lock->Texture);
        IMFDXGIBuffer_Release(Dxgi);
        if (SUCCEEDED(Hr))
        {
            ID3D11Texture2D_GetDesc(Lock->Texture, &Desc);
            ID3D11Texture2D_GetDevice(Lock->Texture, &Device);
            Desc.MipLevels = 1;
            Desc.ArraySize = 1;
            Desc.SampleDesc.Count = 1;
            Desc.SampleDesc.Quality = 0;
            Desc.Usage = D3D11_USAGE_STAGING;
            Desc.BindFlags = 0;
            Desc.CPUAccessFlags = Write ? D3D11_CPU_ACCESS_WRITE :
                                          D3D11_CPU_ACCESS_READ;
            Desc.MiscFlags = 0;
            ID3D11Device_GetImmediateContext(Device, &Lock->Context);
            Hr = ID3D11Device_CreateTexture2D(Device, &Desc, NULL, &Lock->Staging);
            if (SUCCEEDED(Hr))
            {
                if (!Write)
                    ID3D11DeviceContext_CopySubresourceRegion(
                        Lock->Context, (ID3D11Resource *)Lock->Staging, 0, 0, 0, 0,
                        (ID3D11Resource *)Lock->Texture, Lock->Subresource, NULL);
                Hr = ID3D11DeviceContext_Map(
                    Lock->Context, (ID3D11Resource *)Lock->Staging, 0,
                    Write ? D3D11_MAP_WRITE : D3D11_MAP_READ, 0, &Map);
                if (SUCCEEDED(Hr))
                {
                    Lock->Data = Map.pData;
                    Lock->Pitch = (LONG)Map.RowPitch;
                    Lock->Length = Map.RowPitch * Desc.Height +
                                   Map.RowPitch * (Desc.Height / 2);
                    Lock->MaximumLength = Lock->Length;
                    Lock->TextureMapped = TRUE;
                    ID3D11Device_Release(Device);
                    return S_OK;
                }
            }
            ID3D11Device_Release(Device);
        }
    }

    Hr = IMFMediaBuffer_Lock(Buffer, &Lock->Data, &Lock->MaximumLength,
                             &Lock->Length);
    if (SUCCEEDED(Hr))
        Lock->BufferLocked = TRUE;
    return Hr;
}

static void
Ps4MftUnlockMediaBuffer(PS4_MF_LOCK *Lock)
{
    if (Lock->TextureMapped)
    {
        ID3D11DeviceContext_Unmap(Lock->Context,
            (ID3D11Resource *)Lock->Staging, 0);
        if (Lock->Write)
            ID3D11DeviceContext_CopySubresourceRegion(
                Lock->Context, (ID3D11Resource *)Lock->Texture,
                Lock->Subresource, 0, 0, 0,
                (ID3D11Resource *)Lock->Staging, 0, NULL);
    }
    if (Lock->TwoDLocked)
        IMF2DBuffer2_Unlock2D(Lock->Buffer2D);
    else if (Lock->BufferLocked)
        IMFMediaBuffer_Unlock(Lock->Buffer);
    if (Lock->Staging)
        ID3D11Texture2D_Release(Lock->Staging);
    if (Lock->Context)
        ID3D11DeviceContext_Release(Lock->Context);
    if (Lock->Texture)
        ID3D11Texture2D_Release(Lock->Texture);
    if (Lock->Buffer2D)
        IMF2DBuffer2_Release(Lock->Buffer2D);
    if (Lock->Buffer)
        IMFMediaBuffer_Release(Lock->Buffer);
    ZeroMemory(Lock, sizeof(*Lock));
}

static HRESULT
Ps4MftLockSample(IMFSample *Sample, BOOL Write, PS4_MF_LOCK *Lock)
{
    IMFMediaBuffer *Buffer = NULL;
    DWORD Count;
    HRESULT Hr;
    if (FAILED(Hr = IMFSample_GetBufferCount(Sample, &Count)))
        return Hr;
    if (Count == 1)
        Hr = IMFSample_GetBufferByIndex(Sample, 0, &Buffer);
    else
        Hr = IMFSample_ConvertToContiguousBuffer(Sample, &Buffer);
    if (FAILED(Hr))
        return Hr;
    Hr = Ps4MftLockMediaBuffer(Buffer, Write, Lock);
    IMFMediaBuffer_Release(Buffer);
    return Hr;
}

static HRESULT
Ps4MftResize(BYTE **Buffer, UINT *Capacity, UINT Required)
{
    BYTE *New;
    if (Required <= *Capacity)
        return S_OK;
    New = HeapReAlloc(GetProcessHeap(), 0, *Buffer, Required);
    if (New == NULL)
    {
        New = HeapAlloc(GetProcessHeap(), 0, Required);
        if (New == NULL)
            return E_OUTOFMEMORY;
        if (*Capacity)
            CopyMemory(New, *Buffer, *Capacity);
        HeapFree(GetProcessHeap(), 0, *Buffer);
    }
    *Buffer = New;
    *Capacity = Required;
    return S_OK;
}

static HRESULT
Ps4MftAcceptDecodedSample(PS4_MFT *Mft, PS4_MF_LOCK *Lock, LONGLONG Time,
                          LONGLONG Duration)
{
    PS4_UVD_H264_ACCESS_UNIT AccessUnit = {0};
    ULONG OutputBytes;
    LONG Status;
    HRESULT Hr;

    if (Mft->PendingInputBytes + Lock->Length > PS4MFT_MAX_SAMPLE_BYTES)
        return MF_E_INVALIDMEDIATYPE;
    Hr = Ps4MftResize(&Mft->PendingInput, &Mft->PendingInputCapacity,
                      Mft->PendingInputBytes + Lock->Length);
    if (FAILED(Hr))
        return Hr;
    CopyMemory(Mft->PendingInput + Mft->PendingInputBytes,
               Lock->Data, Lock->Length);
    Mft->PendingInputBytes += Lock->Length;
    if (Mft->PendingInputBytes >= 3 &&
        (Mft->PendingInput[0] != 0 || Mft->PendingInput[1] != 0))
        return MF_E_INVALIDMEDIATYPE;
    if (!Ps4UvdReadH264AccessUnit(
            &Mft->AnnexB, Mft->PendingInput, Mft->PendingInputBytes, &AccessUnit))
        return S_OK;
    Hr = Ps4MftOpenDecoder(Mft, &AccessUnit);
    if (FAILED(Hr))
        return Hr;
    OutputBytes = Ps4UvdGetPackedNv12Bytes(
        AccessUnit.VisibleWidth, AccessUnit.VisibleHeight);
    Hr = Ps4MftResize(&Mft->PendingOutput, &Mft->PendingOutputCapacity,
                      OutputBytes);
    if (FAILED(Hr))
        return Hr;
    Status = Ps4KmtUvdDecodePicture(
        &Mft->Decoder, &AccessUnit.Picture,
        AccessUnit.SliceAnnexB, AccessUnit.Picture.BitstreamBytes,
        Mft->PendingOutput, OutputBytes);
    if (Status != STATUS_SUCCESS)
        return Ps4MftStatus(Status);
    Mft->PendingOutputBytes = OutputBytes;
    Mft->PendingPts = Time;
    Mft->PendingDuration = Duration;
    Mft->PendingKeyFrame =
        AccessUnit.Picture.PpsFlags != 0 &&
        AccessUnit.Picture.FrameNum == 0;
    Mft->PendingInputBytes = 0;
    return S_OK;
}

static HRESULT
Ps4MftAcceptNv12(PS4_MFT *Mft, PS4_MF_LOCK *Lock, LONGLONG Time,
                 LONGLONG Duration)
{
    PS4_VCE_H264_PICTURE Picture = {0};
    ULONG Encoded = 0;
    ULONG Nv12Bytes;
    HRESULT Hr;
    LONG Status;

    Hr = Ps4MftOpenEncoder(Mft);
    if (FAILED(Hr))
        return Hr;
    Nv12Bytes = Ps4VceGetPackedNv12Bytes(Mft->CodedWidth, Mft->CodedHeight);
    if (Lock->Pitch <= 0 || (UINT)Lock->Pitch < Mft->Width)
        return MF_E_BUFFERTOOSMALL;
    Hr = Ps4MftResize(&Mft->PendingInput,
                      &Mft->PendingInputCapacity, Nv12Bytes);
    if (FAILED(Hr))
        return Hr;
    if (!Ps4MftStageNv12(
            Mft->PendingInput, Nv12Bytes,
            Mft->CodedWidth, Mft->CodedHeight,
            Lock->Data, Lock->Length, (ULONG)Lock->Pitch,
            Mft->Width, Mft->Height))
        return MF_E_BUFFERTOOSMALL;
    Picture.FrameNumber = Mft->FrameNumber++;
    Picture.PictureOrderCount = Picture.FrameNumber * 2;
    Picture.PictureType = Mft->ForceKeyFrame ||
        (Mft->IntraPeriod &&
         Picture.FrameNumber % Mft->IntraPeriod == 0) ?
            PS4_VCE_H264_PICTURE_IDR : PS4_VCE_H264_PICTURE_P;
    if (Picture.FrameNumber == 0)
        Picture.PictureType = PS4_VCE_H264_PICTURE_IDR;
    if (Picture.PictureType == PS4_VCE_H264_PICTURE_IDR)
        Picture.Flags |= PS4_VCE_H264_FLAG_INSERT_HEADERS;
    Picture.Timestamp100ns = (ULONGLONG)Time;
    Hr = Ps4MftResize(&Mft->PendingOutput, &Mft->PendingOutputCapacity,
                      PS4_VCE_H264_MAX_TRANSFER_BYTES);
    if (FAILED(Hr))
        return Hr;
    Status = Ps4KmtVceEncodeToMemory(
        &Mft->Encoder, &Picture, Mft->PendingInput, Nv12Bytes,
        Mft->PendingOutput, Mft->OutputInfo.cbSize, &Encoded);
    if (Status != STATUS_SUCCESS)
        return Ps4MftStatus(Status);
    Mft->PendingOutputBytes = Encoded;
    Mft->PendingPts = Time;
    Mft->PendingDuration = Duration;
    Mft->PendingKeyFrame =
        Picture.PictureType == PS4_VCE_H264_PICTURE_IDR;
    Mft->ForceKeyFrame = FALSE;
    return S_OK;
}

static HRESULT WINAPI
Ps4MftQueryInterface(IMFTransform *Transform, REFIID Iid, void **Object)
{
    if (Object == NULL)
        return E_POINTER;
    if (IsEqualGUID(Iid, &IID_IUnknown) ||
        IsEqualGUID(Iid, &IID_IMFTransform))
    {
        *Object = Transform;
        IMFTransform_AddRef(Transform);
        return S_OK;
    }
    *Object = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI
Ps4MftAddRef(IMFTransform *Transform)
{
    return (ULONG)InterlockedIncrement(&Ps4MftFromTransform(Transform)->References);
}

static ULONG WINAPI
Ps4MftRelease(IMFTransform *Transform)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    ULONG References = (ULONG)InterlockedDecrement(&Mft->References);
    if (!References)
    {
        Ps4MftDestroySessions(Mft);
        if (Mft->Device)
            Ps4KmtClose(Mft->Device);
        if (Mft->InputType)
            IMFMediaType_Release(Mft->InputType);
        if (Mft->OutputType)
            IMFMediaType_Release(Mft->OutputType);
        if (Mft->Attributes)
            IMFAttributes_Release(Mft->Attributes);
        if (Mft->D3dManager)
            IUnknown_Release(Mft->D3dManager);
        HeapFree(GetProcessHeap(), 0, Mft->PendingInput);
        HeapFree(GetProcessHeap(), 0, Mft->PendingOutput);
        DeleteCriticalSection(&Mft->Lock);
        HeapFree(GetProcessHeap(), 0, Mft);
        InterlockedDecrement(&ObjectCount);
    }
    return References;
}

static HRESULT WINAPI
Ps4MftGetStreamLimits(IMFTransform *Transform, DWORD *InputMin, DWORD *InputMax,
                      DWORD *OutputMin, DWORD *OutputMax)
{
    UNREFERENCED_PARAMETER(Transform);
    if (!InputMin || !InputMax || !OutputMin || !OutputMax)
        return E_POINTER;
    *InputMin = *InputMax = *OutputMin = *OutputMax = 1;
    return S_OK;
}

static HRESULT WINAPI
Ps4MftGetStreamCount(IMFTransform *Transform, DWORD *Inputs, DWORD *Outputs)
{
    UNREFERENCED_PARAMETER(Transform);
    if (!Inputs || !Outputs)
        return E_POINTER;
    *Inputs = *Outputs = 1;
    return S_OK;
}

static HRESULT WINAPI
Ps4MftGetStreamIds(IMFTransform *Transform, DWORD InSize, DWORD *Inputs,
                   DWORD OutSize, DWORD *Outputs)
{
    UNREFERENCED_PARAMETER(Transform);
    UNREFERENCED_PARAMETER(InSize);
    UNREFERENCED_PARAMETER(Inputs);
    UNREFERENCED_PARAMETER(OutSize);
    UNREFERENCED_PARAMETER(Outputs);
    return E_NOTIMPL;
}

static HRESULT WINAPI
Ps4MftGetInputInfo(IMFTransform *Transform, DWORD Stream,
                   MFT_INPUT_STREAM_INFO *Info)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    if (Stream || !Info)
        return Stream ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
    *Info = Mft->InputInfo;
    return S_OK;
}

static HRESULT WINAPI
Ps4MftGetOutputInfo(IMFTransform *Transform, DWORD Stream,
                    MFT_OUTPUT_STREAM_INFO *Info)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    if (Stream || !Info)
        return Stream ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
    *Info = Mft->OutputInfo;
    return S_OK;
}

static HRESULT WINAPI
Ps4MftGetAttributes(IMFTransform *Transform, IMFAttributes **Attributes)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    if (!Attributes)
        return E_POINTER;
    IMFAttributes_AddRef(Mft->Attributes);
    *Attributes = Mft->Attributes;
    return S_OK;
}

static HRESULT WINAPI
Ps4MftNoStreamAttributes(IMFTransform *Transform, DWORD Stream, IMFAttributes **Attributes)
{
    UNREFERENCED_PARAMETER(Transform);
    UNREFERENCED_PARAMETER(Stream);
    UNREFERENCED_PARAMETER(Attributes);
    return E_NOTIMPL;
}

static HRESULT WINAPI
Ps4MftNoStreamChange(IMFTransform *Transform, DWORD Stream)
{
    UNREFERENCED_PARAMETER(Transform);
    UNREFERENCED_PARAMETER(Stream);
    return E_NOTIMPL;
}

static HRESULT WINAPI
Ps4MftAddStreams(IMFTransform *Transform, DWORD Count, DWORD *Ids)
{
    UNREFERENCED_PARAMETER(Transform);
    UNREFERENCED_PARAMETER(Count);
    UNREFERENCED_PARAMETER(Ids);
    return E_NOTIMPL;
}

static HRESULT
Ps4MftCreateInputType(PS4_MFT *Mft, IMFMediaType **Type)
{
    IMFMediaType *MediaType;
    HRESULT Hr;
    GUID Subtype = Mft->Kind == Ps4MftDecoder ?
        MFVideoFormat_H264 : MFVideoFormat_NV12;
    if (FAILED(Hr = MFCreateMediaType(&MediaType)))
        return Hr;
    if (FAILED(Hr = IMFMediaType_SetGUID(MediaType, &MF_MT_MAJOR_TYPE,
                                         &MFMediaType_Video)) ||
        FAILED(Hr = IMFMediaType_SetGUID(MediaType, &MF_MT_SUBTYPE, &Subtype)))
    {
        IMFMediaType_Release(MediaType);
        return Hr;
    }
    if (Mft->OutputType)
    {
        UINT64 Frame;
        if (SUCCEEDED(IMFMediaType_GetUINT64(Mft->OutputType,
                                             &MF_MT_FRAME_SIZE, &Frame)))
            IMFMediaType_SetUINT64(MediaType, &MF_MT_FRAME_SIZE, Frame);
        if (SUCCEEDED(IMFMediaType_GetUINT64(Mft->OutputType,
                                             &MF_MT_FRAME_RATE, &Frame)))
            IMFMediaType_SetUINT64(MediaType, &MF_MT_FRAME_RATE, Frame);
    }
    *Type = MediaType;
    return S_OK;
}

static HRESULT
Ps4MftCreateOutputType(PS4_MFT *Mft, IMFMediaType **Type)
{
    IMFMediaType *MediaType;
    GUID Subtype = Mft->Kind == Ps4MftDecoder ?
        MFVideoFormat_NV12 : MFVideoFormat_H264;
    HRESULT Hr = MFCreateMediaType(&MediaType);
    if (FAILED(Hr))
        return Hr;
    Hr = IMFMediaType_SetGUID(MediaType, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    if (SUCCEEDED(Hr))
        Hr = IMFMediaType_SetGUID(MediaType, &MF_MT_SUBTYPE, &Subtype);
    if (SUCCEEDED(Hr) && Mft->Kind == Ps4MftDecoder &&
        Mft->InputType)
    {
        UINT64 Value;
        if (SUCCEEDED(IMFMediaType_GetUINT64(Mft->InputType,
                                             &MF_MT_FRAME_SIZE, &Value)))
            IMFMediaType_SetUINT64(MediaType, &MF_MT_FRAME_SIZE, Value);
        if (SUCCEEDED(IMFMediaType_GetUINT64(Mft->InputType,
                                             &MF_MT_FRAME_RATE, &Value)))
            IMFMediaType_SetUINT64(MediaType, &MF_MT_FRAME_RATE, Value);
    }
    if (FAILED(Hr))
        IMFMediaType_Release(MediaType);
    else
        *Type = MediaType;
    return Hr;
}

static HRESULT WINAPI
Ps4MftGetInputType(IMFTransform *Transform, DWORD Stream, DWORD Index,
                   IMFMediaType **Type)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    if (Stream || !Type)
        return Stream ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
    if (Index)
        return MF_E_NO_MORE_TYPES;
    return Ps4MftCreateInputType(Mft, Type);
}

static HRESULT WINAPI
Ps4MftGetOutputType(IMFTransform *Transform, DWORD Stream, DWORD Index,
                    IMFMediaType **Type)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    if (Stream || !Type)
        return Stream ? MF_E_INVALIDSTREAMNUMBER : E_POINTER;
    if (Index)
        return MF_E_NO_MORE_TYPES;
    return Ps4MftCreateOutputType(Mft, Type);
}

static HRESULT
Ps4MftValidateVideoType(IMFMediaType *Type, const GUID *Subtype)
{
    GUID Major, Actual;
    if (FAILED(IMFMediaType_GetGUID(Type, &MF_MT_MAJOR_TYPE, &Major)) ||
        FAILED(IMFMediaType_GetGUID(Type, &MF_MT_SUBTYPE, &Actual)) ||
        !IsEqualGUID(&Major, &MFMediaType_Video) ||
        !IsEqualGUID(&Actual, Subtype))
        return MF_E_INVALIDMEDIATYPE;
    return S_OK;
}

static HRESULT WINAPI
Ps4MftSetInputType(IMFTransform *Transform, DWORD Stream, IMFMediaType *Type,
                   DWORD Flags)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    const GUID *Expected = Mft->Kind == Ps4MftDecoder ?
        &MFVideoFormat_H264 : &MFVideoFormat_NV12;
    IMFMediaType *Copy = NULL;
    UINT32 Mode = 0, Stride = 0;
    HRESULT Hr;

    if (Stream)
        return MF_E_INVALIDSTREAMNUMBER;
    if (Flags & ~MFT_SET_TYPE_TEST_ONLY || Type == NULL)
        return E_INVALIDARG;
    if (FAILED(Hr = Ps4MftValidateVideoType(Type, Expected)))
        return Hr;
    if (Mft->Kind == Ps4MftDecoder)
    {
        GUID Actual = {0};
        IMFMediaType_GetGUID(Type, &MF_MT_SUBTYPE, &Actual);
    }
    else
    {
        UINT Width, Height, RateNum, RateDen;
        Hr = Ps4MftGetPair((IMFAttributes *)Type, &MF_MT_FRAME_SIZE,
                           &Width, &Height);
        if (SUCCEEDED(Hr))
            Hr = Ps4MftGetPair((IMFAttributes *)Type, &MF_MT_FRAME_RATE,
                               &RateNum, &RateDen);
        if (FAILED(Hr) || !Width || !Height || (Width & 1) || (Height & 1) ||
            Width > 1920 || Height > 1088 || !RateNum || !RateDen)
            return MF_E_INVALIDMEDIATYPE;
        if (SUCCEEDED(IMFMediaType_GetUINT32(Type, &MF_MT_DEFAULT_STRIDE,
                                              &Stride)) &&
            (INT)Stride < (INT)Width)
            return MF_E_INVALIDMEDIATYPE;
        IMFMediaType_GetUINT32(Type, &MF_MT_INTERLACE_MODE, &Mode);
        if (Mode && Mode != MFVideoInterlace_Progressive)
            return MF_E_INVALIDMEDIATYPE;
    }
    if (Flags & MFT_SET_TYPE_TEST_ONLY)
        return S_OK;
    Hr = Ps4MftCopyType(Type, &Copy);
    if (FAILED(Hr))
        return Hr;
    EnterCriticalSection(&Mft->Lock);
    Ps4MftDestroySessions(Mft);
    if (Mft->InputType)
        IMFMediaType_Release(Mft->InputType);
    Mft->InputType = Copy;
    if (Mft->Kind == Ps4MftEncoder)
    {
        Ps4MftGetPair((IMFAttributes *)Copy, &MF_MT_FRAME_SIZE,
                      &Mft->Width, &Mft->Height);
        Ps4MftGetPair((IMFAttributes *)Copy, &MF_MT_FRAME_RATE,
                      &Mft->FrameRateNumerator, &Mft->FrameRateDenominator);
        Mft->InputStride = Stride ? Stride : Mft->Width;
        Mft->InputInfo.dwFlags = MFT_INPUT_STREAM_WHOLE_SAMPLES;
        Mft->InputInfo.cbSize = Ps4VceGetPackedNv12Bytes(
            (Mft->Width + 15) & ~15U, (Mft->Height + 15) & ~15U);
    }
    LeaveCriticalSection(&Mft->Lock);
    return S_OK;
}

static HRESULT WINAPI
Ps4MftSetOutputType(IMFTransform *Transform, DWORD Stream, IMFMediaType *Type,
                    DWORD Flags)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    const GUID *Expected = Mft->Kind == Ps4MftDecoder ?
        &MFVideoFormat_NV12 : &MFVideoFormat_H264;
    IMFMediaType *Copy = NULL;
    UINT Width, Height, RateNum, RateDen;
    UINT Profile, Level;
    HRESULT Hr;

    if (Stream)
        return MF_E_INVALIDSTREAMNUMBER;
    if (Flags & ~MFT_SET_TYPE_TEST_ONLY || Type == NULL)
        return E_INVALIDARG;
    if (FAILED(Hr = Ps4MftValidateVideoType(Type, Expected)))
        return Hr;
    Hr = Ps4MftGetPair((IMFAttributes *)Type, &MF_MT_FRAME_SIZE,
                       &Width, &Height);
    if (FAILED(Hr))
        Width = Height = 0;
    if (!Width && Mft->InputType)
        Ps4MftGetPair((IMFAttributes *)Mft->InputType,
                      &MF_MT_FRAME_SIZE, &Width, &Height);
    if (Mft->Kind == Ps4MftEncoder)
    {
        Hr = Ps4MftGetPair((IMFAttributes *)Type, &MF_MT_FRAME_RATE,
                           &RateNum, &RateDen);
        if (FAILED(Hr) || !RateNum || !RateDen)
            return MF_E_INVALIDMEDIATYPE;
        Profile = 66;
        if (SUCCEEDED(IMFMediaType_GetUINT32(Type, &MF_MT_MPEG2_PROFILE,
                                              &Profile)) &&
            Profile != 66 && Profile != 77)
            return MF_E_INVALIDMEDIATYPE;
        Level = 40;
        if (SUCCEEDED(IMFMediaType_GetUINT32(Type, &MF_MT_MPEG2_LEVEL,
                                              &Level)) &&
            (Level < 30 || Level > 42))
            return MF_E_INVALIDMEDIATYPE;
    }
    if (Flags & MFT_SET_TYPE_TEST_ONLY)
        return S_OK;
    Hr = Ps4MftCopyType(Type, &Copy);
    if (FAILED(Hr))
        return Hr;
    EnterCriticalSection(&Mft->Lock);
    Ps4MftDestroySessions(Mft);
    if (Mft->OutputType)
        IMFMediaType_Release(Mft->OutputType);
    Mft->OutputType = Copy;
    if (Mft->Kind == Ps4MftDecoder)
    {
        if (!Width && Mft->InputType)
            Ps4MftGetPair((IMFAttributes *)Mft->InputType,
                          &MF_MT_FRAME_SIZE, &Width, &Height);
        Mft->Width = Width;
        Mft->Height = Height;
        Mft->OutputInfo.cbSize =
            Mft->Width && Mft->Height ?
                Ps4UvdGetPackedNv12Bytes(Mft->Width, Mft->Height) :
                PS4_UVD_H264_MAX_DIMENSION * PS4_UVD_H264_MAX_DIMENSION * 3 / 2;
    }
    else
    {
        Mft->Width = Width;
        Mft->Height = Height;
        Mft->FrameRateNumerator = RateNum;
        Mft->FrameRateDenominator = RateDen;
        Mft->Profile = Profile;
        Mft->Level = Level;
        Mft->OutputInfo.cbSize = PS4_VCE_H264_MAX_TRANSFER_BYTES;
    }
    Mft->OutputInfo.dwFlags = MFT_OUTPUT_STREAM_WHOLE_SAMPLES |
                              MFT_OUTPUT_STREAM_SINGLE_SAMPLE_PER_BUFFER;
    LeaveCriticalSection(&Mft->Lock);
    return S_OK;
}

static HRESULT WINAPI
Ps4MftCurrentType(IMFTransform *Transform, IMFMediaType **Type, BOOL Output)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    IMFMediaType *Current = Output ? Mft->OutputType : Mft->InputType;
    if (!Type)
        return E_POINTER;
    if (!Current)
        return MF_E_TRANSFORM_TYPE_NOT_SET;
    IMFMediaType_AddRef(Current);
    *Type = Current;
    return S_OK;
}

static HRESULT WINAPI
Ps4MftGetInputCurrent(IMFTransform *Transform, DWORD Stream, IMFMediaType **Type)
{
    if (Stream)
        return MF_E_INVALIDSTREAMNUMBER;
    return Ps4MftCurrentType(Transform, Type, FALSE);
}

static HRESULT WINAPI
Ps4MftGetOutputCurrent(IMFTransform *Transform, DWORD Stream, IMFMediaType **Type)
{
    if (Stream)
        return MF_E_INVALIDSTREAMNUMBER;
    return Ps4MftCurrentType(Transform, Type, TRUE);
}

static HRESULT WINAPI
Ps4MftGetInputStatus(IMFTransform *Transform, DWORD Stream, DWORD *Flags)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    if (!Flags || Stream)
        return !Flags ? E_POINTER : MF_E_INVALIDSTREAMNUMBER;
    *Flags = Mft->PendingOutputBytes == 0 && !Mft->Draining ?
        MFT_INPUT_STATUS_ACCEPT_DATA : 0;
    return S_OK;
}

static HRESULT WINAPI
Ps4MftGetOutputStatus(IMFTransform *Transform, DWORD *Flags)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    if (!Flags)
        return E_POINTER;
    *Flags = Mft->PendingOutputBytes ? MFT_OUTPUT_STATUS_SAMPLE_READY : 0;
    return S_OK;
}

static HRESULT WINAPI
Ps4MftSetBounds(IMFTransform *Transform, LONGLONG Lower, LONGLONG Upper)
{
    UNREFERENCED_PARAMETER(Transform);
    UNREFERENCED_PARAMETER(Lower);
    UNREFERENCED_PARAMETER(Upper);
    return E_NOTIMPL;
}

static HRESULT WINAPI
Ps4MftProcessEvent(IMFTransform *Transform, DWORD Stream, IMFMediaEvent *Event)
{
    UNREFERENCED_PARAMETER(Transform);
    UNREFERENCED_PARAMETER(Stream);
    UNREFERENCED_PARAMETER(Event);
    return E_NOTIMPL;
}

static HRESULT WINAPI
Ps4MftProcessMessage(IMFTransform *Transform, MFT_MESSAGE_TYPE Message,
                     ULONG_PTR Parameter)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    HRESULT Hr = S_OK;
    EnterCriticalSection(&Mft->Lock);
    switch (Message)
    {
        case MFT_MESSAGE_NOTIFY_BEGIN_STREAMING:
        case MFT_MESSAGE_NOTIFY_START_OF_STREAM:
            Mft->Draining = FALSE;
            Mft->EndOfStream = FALSE;
            Hr = Ps4MftOpenDevice(Mft);
            if (FAILED(Hr))
                goto Done;
            IMFAttributes_SetUINT32(Mft->Attributes,
                                    &PS4MFT_ATTRIBUTE_BACKEND,
                                    PS4MFT_BACKEND_HARDWARE);
            break;
        case MFT_MESSAGE_COMMAND_FLUSH:
            if (Mft->Kind == Ps4MftEncoder &&
                Mft->Encoder.Device != NULL)
                Hr = Ps4MftStatus(Ps4KmtVceFlushEncoder(&Mft->Encoder));
            if (FAILED(Hr))
                goto Done;
            Ps4MftDestroySessions(Mft);
            break;
        case MFT_MESSAGE_COMMAND_DRAIN:
            if (Mft->Kind == Ps4MftEncoder &&
                Mft->Encoder.Device != NULL)
                Hr = Ps4MftStatus(Ps4KmtVceFlushEncoder(&Mft->Encoder));
            Mft->Draining = TRUE;
            Mft->EndOfStream = !Mft->PendingOutputBytes && !Mft->PendingInputBytes;
            break;
        case MFT_MESSAGE_NOTIFY_END_OF_STREAM:
            Mft->Draining = TRUE;
            break;
        case MFT_MESSAGE_NOTIFY_END_STREAMING:
            Ps4MftDestroySessions(Mft);
            break;
        case MFT_MESSAGE_SET_D3D_MANAGER:
            if (Parameter == 0)
                Hr = E_INVALIDARG;
            else
            {
                if (Mft->D3dManager)
                    IUnknown_Release(Mft->D3dManager);
                Mft->D3dManager = (IUnknown *)Parameter;
                IUnknown_AddRef(Mft->D3dManager);
            }
            break;
        default:
            break;
    }
Done:
    LeaveCriticalSection(&Mft->Lock);
    return Hr;
}

static HRESULT WINAPI
Ps4MftProcessInput(IMFTransform *Transform, DWORD Stream, IMFSample *Sample,
                   DWORD Flags)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    PS4_MF_LOCK Lock = {0};
    LONGLONG Time = 0, Duration = 0;
    HRESULT Hr;

    if (Stream || Flags || !Sample)
        return Stream ? MF_E_INVALIDSTREAMNUMBER : E_INVALIDARG;
    EnterCriticalSection(&Mft->Lock);
    if (Mft->PendingOutputBytes || Mft->Draining)
    {
        Hr = MF_E_NOTACCEPTING;
        goto Done;
    }
    IMFSample_GetSampleTime(Sample, &Time);
    IMFSample_GetSampleDuration(Sample, &Duration);
    Hr = Ps4MftLockSample(Sample, FALSE, &Lock);
    if (FAILED(Hr))
        goto Done;
    Hr = Mft->Kind == Ps4MftDecoder ?
        Ps4MftAcceptDecodedSample(Mft, &Lock, Time, Duration) :
        Ps4MftAcceptNv12(Mft, &Lock, Time, Duration);
    Ps4MftUnlockMediaBuffer(&Lock);
Done:
    LeaveCriticalSection(&Mft->Lock);
    return Hr;
}

static HRESULT
Ps4MftWriteOutput(PS4_MFT *Mft, IMFSample *Sample)
{
    PS4_MF_LOCK Lock = {0};
    HRESULT Hr = Ps4MftLockSample(Sample, TRUE, &Lock);
    if (FAILED(Hr))
        return Hr;
    if (Mft->Kind == Ps4MftDecoder &&
        Mft->Width && Mft->Height && Lock.Pitch > 0)
    {
        if ((ULONG)Lock.Pitch < Mft->Width ||
            Lock.Length < (DWORD)Lock.Pitch * Mft->Height * 3 / 2)
            Hr = MF_E_BUFFERTOOSMALL;
        else
        {
            const BYTE *Y = Mft->PendingOutput;
            const BYTE *Uv = Y + (SIZE_T)Mft->Width * Mft->Height;
            for (UINT Row = 0; Row < Mft->Height; ++Row)
                CopyMemory(Lock.Data + (SIZE_T)Row * Lock.Pitch,
                           Y + (SIZE_T)Row * Mft->Width, Mft->Width);
            for (UINT Row = 0; Row < Mft->Height / 2; ++Row)
                CopyMemory(Lock.Data + (SIZE_T)(Mft->Height + Row) * Lock.Pitch,
                           Uv + (SIZE_T)Row * Mft->Width, Mft->Width);
            IMFMediaBuffer_SetCurrentLength(Lock.Buffer,
                Lock.Pitch * Mft->Height * 3 / 2);
        }
    }
    else
    {
        if (Lock.MaximumLength < Mft->PendingOutputBytes)
            Hr = MF_E_BUFFERTOOSMALL;
        else
        {
            CopyMemory(Lock.Data, Mft->PendingOutput, Mft->PendingOutputBytes);
            Hr = IMFMediaBuffer_SetCurrentLength(Lock.Buffer,
                                                 Mft->PendingOutputBytes);
        }
    }
    Ps4MftUnlockMediaBuffer(&Lock);
    if (SUCCEEDED(Hr))
    {
        IMFSample_SetSampleTime(Sample, Mft->PendingPts);
        IMFSample_SetSampleDuration(Sample, Mft->PendingDuration);
        IMFSample_SetUINT32(Sample, &MFSampleExtension_CleanPoint,
                            Mft->PendingKeyFrame);
    }
    return Hr;
}

static HRESULT WINAPI
Ps4MftProcessOutput(IMFTransform *Transform, DWORD Flags, DWORD Count,
                    MFT_OUTPUT_DATA_BUFFER *Outputs, DWORD *Status)
{
    PS4_MFT *Mft = Ps4MftFromTransform(Transform);
    HRESULT Hr;
    if (Flags || Count != 1 || !Outputs || !Status ||
        !Outputs[0].pSample)
        return E_INVALIDARG;
    *Status = 0;
    Outputs[0].dwStatus = 0;
    Outputs[0].pEvents = NULL;
    EnterCriticalSection(&Mft->Lock);
    if (!Mft->PendingOutputBytes)
    {
        Hr = Mft->Draining && Mft->EndOfStream ?
            MF_E_TRANSFORM_NEED_MORE_INPUT :
            MF_E_TRANSFORM_NEED_MORE_INPUT;
        goto Done;
    }
    Hr = Ps4MftWriteOutput(Mft, Outputs[0].pSample);
    if (SUCCEEDED(Hr))
    {
        Mft->PendingOutputBytes = 0;
        Mft->PendingKeyFrame = FALSE;
        if (Mft->Draining)
            Mft->EndOfStream = TRUE;
    }
Done:
    LeaveCriticalSection(&Mft->Lock);
    return Hr;
}

static IMFTransformVtbl Ps4MftVtbl =
{
    Ps4MftQueryInterface,
    Ps4MftAddRef,
    Ps4MftRelease,
    Ps4MftGetStreamLimits,
    Ps4MftGetStreamCount,
    Ps4MftGetStreamIds,
    Ps4MftGetInputInfo,
    Ps4MftGetOutputInfo,
    Ps4MftGetAttributes,
    Ps4MftNoStreamAttributes,
    Ps4MftNoStreamAttributes,
    Ps4MftNoStreamChange,
    Ps4MftAddStreams,
    Ps4MftGetInputType,
    Ps4MftGetOutputType,
    Ps4MftSetInputType,
    Ps4MftSetOutputType,
    Ps4MftGetInputCurrent,
    Ps4MftGetOutputCurrent,
    Ps4MftGetInputStatus,
    Ps4MftGetOutputStatus,
    Ps4MftSetBounds,
    Ps4MftProcessEvent,
    Ps4MftProcessMessage,
    Ps4MftProcessInput,
    Ps4MftProcessOutput
};

static HRESULT
Ps4MftCreate(PS4MFT_KIND Kind, REFIID Iid, void **Object)
{
    PS4_MFT *Mft;
    HRESULT Hr;
    if (!Object)
        return E_POINTER;
    *Object = NULL;
    Mft = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Mft));
    if (!Mft)
        return E_OUTOFMEMORY;
    Mft->Transform.lpVtbl = &Ps4MftVtbl;
    Mft->References = 1;
    Mft->Kind = Kind;
    Mft->QpI = Mft->QpP = 24;
    Mft->IntraPeriod = 60;
    InitializeCriticalSection(&Mft->Lock);
    Hr = MFCreateAttributes(&Mft->Attributes, 4);
    if (SUCCEEDED(Hr))
    {
        IMFAttributes_SetUINT32(Mft->Attributes, &MF_SA_D3D11_AWARE, 1);
        IMFAttributes_SetUINT32(Mft->Attributes, &PS4MFT_ATTRIBUTE_BACKEND,
                                PS4MFT_BACKEND_NONE);
    }
    if (FAILED(Hr))
    {
        DeleteCriticalSection(&Mft->Lock);
        HeapFree(GetProcessHeap(), 0, Mft);
        return Hr;
    }
    InterlockedIncrement(&ObjectCount);
    Hr = IMFTransform_QueryInterface(&Mft->Transform, Iid, Object);
    IMFTransform_Release(&Mft->Transform);
    return Hr;
}

typedef struct _PS4_MFT_FACTORY
{
    IClassFactory Factory;
    PS4MFT_KIND Kind;
} PS4_MFT_FACTORY;

static PS4_MFT_FACTORY *
Ps4MftFactory(IClassFactory *Factory)
{
    return CONTAINING_RECORD(Factory, PS4_MFT_FACTORY, Factory);
}

static HRESULT WINAPI
Ps4MftFactoryQuery(IClassFactory *Factory, REFIID Iid, void **Object)
{
    if (!Object)
        return E_POINTER;
    if (IsEqualGUID(Iid, &IID_IUnknown) ||
        IsEqualGUID(Iid, &IID_IClassFactory))
    {
        *Object = Factory;
        IClassFactory_AddRef(Factory);
        return S_OK;
    }
    *Object = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI
Ps4MftFactoryAddRef(IClassFactory *Factory)
{
    UNREFERENCED_PARAMETER(Factory);
    return 2;
}

static ULONG WINAPI
Ps4MftFactoryRelease(IClassFactory *Factory)
{
    UNREFERENCED_PARAMETER(Factory);
    return 1;
}

static HRESULT WINAPI
Ps4MftFactoryCreate(IClassFactory *Factory, IUnknown *Outer,
                    REFIID Iid, void **Object)
{
    if (Outer)
        return CLASS_E_NOAGGREGATION;
    return Ps4MftCreate(Ps4MftFactory(Factory)->Kind, Iid, Object);
}

static HRESULT WINAPI
Ps4MftFactoryLock(IClassFactory *Factory, BOOL Lock)
{
    UNREFERENCED_PARAMETER(Factory);
    InterlockedExchangeAdd(&ServerLocks, Lock ? 1 : -1);
    return S_OK;
}

static IClassFactoryVtbl Ps4MftFactoryVtbl =
{
    Ps4MftFactoryQuery,
    Ps4MftFactoryAddRef,
    Ps4MftFactoryRelease,
    Ps4MftFactoryCreate,
    Ps4MftFactoryLock
};

static PS4_MFT_FACTORY DecoderFactory =
    {{&Ps4MftFactoryVtbl}, Ps4MftDecoder};
static PS4_MFT_FACTORY EncoderFactory =
    {{&Ps4MftFactoryVtbl}, Ps4MftEncoder};

HRESULT WINAPI
DllGetClassObject(REFCLSID ClassId, REFIID Iid, void **Object)
{
    if (!Object)
        return E_POINTER;
    *Object = NULL;
    if (IsEqualGUID(ClassId, &CLSID_Ps4H264DecoderMFT))
        return IClassFactory_QueryInterface(&DecoderFactory.Factory, Iid, Object);
    if (IsEqualGUID(ClassId, &CLSID_Ps4H264EncoderMFT))
        return IClassFactory_QueryInterface(&EncoderFactory.Factory, Iid, Object);
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI
DllCanUnloadNow(void)
{
    return !ObjectCount && !ServerLocks ? S_OK : S_FALSE;
}

HRESULT WINAPI
DllRegisterServer(void)
{
    MFT_REGISTER_TYPE_INFO H264 = {MFMediaType_Video, MFVideoFormat_H264};
    MFT_REGISTER_TYPE_INFO Nv12 = {MFMediaType_Video, MFVideoFormat_NV12};
    HRESULT Hr = __wine_register_resources();
    if (FAILED(Hr))
        return Hr;
    Hr = MFTRegister(CLSID_Ps4H264DecoderMFT,
        MFT_CATEGORY_VIDEO_DECODER, L"PS4 UVD H.264 Decoder",
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_HARDWARE,
        1, &H264, 1, &Nv12, NULL);
    if (FAILED(Hr))
        goto Failed;
    Hr = MFTRegister(CLSID_Ps4H264EncoderMFT,
        MFT_CATEGORY_VIDEO_ENCODER, L"PS4 VCE H.264 Encoder",
        MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_HARDWARE,
        1, &Nv12, 1, &H264, NULL);
    if (SUCCEEDED(Hr))
        return S_OK;
Failed:
    MFTUnregister(CLSID_Ps4H264DecoderMFT);
    __wine_unregister_resources();
    return Hr;
}

HRESULT WINAPI
DllUnregisterServer(void)
{
    HRESULT Mft, Resources;
    Mft = MFTUnregister(CLSID_Ps4H264DecoderMFT);
    if (FAILED(MFTUnregister(CLSID_Ps4H264EncoderMFT)) && SUCCEEDED(Mft))
        Mft = E_FAIL;
    Resources = __wine_unregister_resources();
    return FAILED(Mft) ? Mft : Resources;
}
