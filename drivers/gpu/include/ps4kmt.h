/*
 * PROJECT:     LiberNT PlayStation 4 GPU User-Mode Support
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     User-mode D3DKMT transport library over ps4gpu.sys escapes
 *              for ps4ogl.dll, WDDM UMDs, and future Mesa radeonsi winsys
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <windef.h>
#include <ps4/ps4gpu_uapi.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _PS4KMT_DEVICE PS4KMT_DEVICE, *PPS4KMT_DEVICE;

typedef struct _PS4KMT_BO
{
    ULONG     Handle;
    ULONG     Domain;
    ULONG     Flags;
    ULONGLONG GpuMcAddr;
    ULONGLONG ActualSize;
} PS4KMT_BO, *PPS4KMT_BO;

/* Open/close connection to the PS4 Liverpool/Gladius WDDM adapter */
LONG Ps4KmtOpen(PPS4KMT_DEVICE *OutDevice);
LONG Ps4KmtOpenFromHdc(HDC hDc, PPS4KMT_DEVICE *OutDevice);
VOID Ps4KmtClose(PPS4KMT_DEVICE Device);

/* Escape-only transport over a borrowed runtime device, not a display search.
 * The callback and context must remain valid until Ps4KmtClose. */
typedef LONG (APIENTRY *PS4KMT_RUNTIME_ESCAPE)(PVOID Context, PVOID Buffer, ULONG Bytes, BOOL HardwareAccess);
LONG Ps4KmtOpenUvdRuntime(PS4KMT_RUNTIME_ESCAPE Escape, PVOID Context, PPS4KMT_DEVICE *OutDevice);
BOOL Ps4KmtUvdSupportsHd(const PS4KMT_DEVICE *Device);

/* Raw private escape passthrough */
LONG Ps4KmtEscape(PPS4KMT_DEVICE Device, PVOID Buffer, ULONG Size);

/* Private BO transport; unavailable until the miniport supports live UVD sessions. */
LONG Ps4KmtUvdDecodeH264(PPS4KMT_DEVICE Device, const PS4_UVD_H264_FRAME_TRANSFER *Frame);
LONG Ps4KmtUvdReserveH264(PPS4KMT_DEVICE Device, ULONG CodedWidth, ULONG CodedHeight,
                         ULONG MaxBitstreamBytes, PULONG Session);
LONG Ps4KmtUvdReleaseH264(PPS4KMT_DEVICE Device, ULONG Session);

/* Vcl and Nv12 are CPU views owned by the caller; the session and both staging
 * BOs must be dedicated to this decoder and serialized by its caller. */
LONG Ps4KmtUvdDecodeH264ToMemory(
    PPS4KMT_DEVICE Device, const PS4_UVD_H264_FRAME_TRANSFER *Frame,
    const VOID *Vcl, ULONG VclBytes, VOID *Nv12, ULONG Nv12Bytes);

typedef struct _PS4KMT_UVD_DECODER
{
    PPS4KMT_DEVICE Device;
    ULONG Session, BitstreamBo, Nv12Bo;
    ULONG CodedWidth, CodedHeight, MaxBitstreamBytes;
    ULONG VisibleWidth, VisibleHeight;
} PS4KMT_UVD_DECODER;

/* Initialize with zeroes; keep Device alive and serialize all decoder calls.
 * If cleanup fails, the remaining handles stay in Decoder for retry. A
 * successful open only reserves staging resources, not hardware capability. */
LONG Ps4KmtUvdOpenDecoder(PPS4KMT_DEVICE Device, ULONG CodedWidth, ULONG CodedHeight,
                          ULONG VisibleWidth, ULONG VisibleHeight, ULONG MaxBitstreamBytes,
                          PS4KMT_UVD_DECODER *Decoder);
LONG Ps4KmtUvdCloseDecoder(PS4KMT_UVD_DECODER *Decoder);
LONG Ps4KmtUvdDecodePicture(const PS4KMT_UVD_DECODER *Decoder, const PS4_UVD_H264_PICTURE *Picture,
                            const VOID *Vcl, ULONG VclBytes, VOID *Nv12, ULONG Nv12Bytes);

LONG Ps4KmtVceReserveH264(PPS4KMT_DEVICE Device, const PS4_VCE_H264_CONFIG *Config, PULONG Session);
LONG Ps4KmtVceReleaseH264(PPS4KMT_DEVICE Device, ULONG Session);
LONG Ps4KmtVceEncodeH264(PPS4KMT_DEVICE Device, PS4_VCE_H264_FRAME_TRANSFER *Frame);
LONG Ps4KmtVceControlH264(PPS4KMT_DEVICE Device, ULONG Session, ULONG Action);

typedef struct _PS4KMT_VCE_ENCODER
{
    PPS4KMT_DEVICE Device;
    ULONG Session, Nv12Bo, BitstreamBo;
    PS4_VCE_H264_CONFIG Config;
    ULONG Nv12Bytes;
} PS4KMT_VCE_ENCODER;

LONG Ps4KmtVceOpenEncoder(PPS4KMT_DEVICE Device, const PS4_VCE_H264_CONFIG *Config,
                          PS4KMT_VCE_ENCODER *Encoder);
LONG Ps4KmtVceCloseEncoder(PS4KMT_VCE_ENCODER *Encoder);
LONG Ps4KmtVceEncodeToMemory(PS4KMT_VCE_ENCODER *Encoder,
                            const PS4_VCE_H264_PICTURE *Picture,
                            const VOID *Nv12, ULONG Nv12Bytes,
                            VOID *Bitstream, ULONG BitstreamBytes,
                            PULONG EncodedBytes);
LONG Ps4KmtVceFlushEncoder(PS4KMT_VCE_ENCODER *Encoder);
LONG Ps4KmtVceResetEncoder(PS4KMT_VCE_ENCODER *Encoder);

/* Adapter info & telemetry */
LONG Ps4KmtQueryInfo(PPS4KMT_DEVICE Device, PPS4GPU_ESCAPE_QUERY_INFO OutInfo);
LONG Ps4KmtQueryStats(PPS4KMT_DEVICE Device, PPS4GPU_ESCAPE_QUERY_STATS OutStats);
LONG Ps4KmtQueryVideoCaps(PPS4KMT_DEVICE Device, PPS4GPU_ESCAPE_QUERY_VIDEO_CAPS OutCaps);

/* Buffer objects (VRAM / GTT) */
LONG Ps4KmtBoCreate(
    PPS4KMT_DEVICE Device,
    ULONGLONG Size,
    ULONGLONG Alignment,
    ULONG Domain,
    ULONG Flags,
    PPS4KMT_BO OutBo);

LONG Ps4KmtBoDestroy(PPS4KMT_DEVICE Device, ULONG BoHandle);

LONG Ps4KmtBoWrite(
    PPS4KMT_DEVICE Device,
    ULONG BoHandle,
    ULONGLONG Offset,
    const VOID *Data,
    ULONG Length);

LONG Ps4KmtBoRead(
    PPS4KMT_DEVICE Device,
    ULONG BoHandle,
    ULONGLONG Offset,
    VOID *Data,
    ULONG Length);

LONG Ps4KmtBoMap(
    PPS4KMT_DEVICE Device,
    ULONG BoHandle,
    PVOID *OutUserVa,
    PULONGLONG OutMappedSize);

LONG Ps4KmtBoUnmap(
    PPS4KMT_DEVICE Device,
    ULONG BoHandle);

/* GPUVM address spaces */
LONG Ps4KmtVmCreate(PPS4KMT_DEVICE Device, PULONG OutVmId);
LONG Ps4KmtVmDestroy(PPS4KMT_DEVICE Device, ULONG VmId);
LONG Ps4KmtVmMap(
    PPS4KMT_DEVICE Device,
    ULONG VmId,
    ULONG BoHandle,
    ULONGLONG GpuVa,
    ULONGLONG BoOffset,
    ULONGLONG Size,
    ULONG Flags);

/* Raw IB submission & fence wait */
LONG Ps4KmtCsSubmit(
    PPS4KMT_DEVICE Device,
    ULONG Ring,
    ULONG VmId,
    ULONGLONG IbGpuAddr,
    ULONG IbDwords,
    ULONG Flags,
    PULONGLONG OutFence);

LONG Ps4KmtWaitFence(
    PPS4KMT_DEVICE Device,
    ULONG Ring,
    ULONGLONG Fence,
    ULONG TimeoutMs,
    PULONGLONG OutCompletedFence);

/* Phase 2 self-test */
LONG Ps4KmtRunSelftest(PPS4KMT_DEVICE Device, PPS4GPU_ESCAPE_RUN_SELFTEST OutResult);

/* Phase 3 2D / 3D / Compute / Present */
LONG Ps4KmtBlt2d(PPS4KMT_DEVICE Device, PPS4GPU_ESCAPE_BLT_2D Blt);
LONG Ps4KmtGfx3dClear(PPS4KMT_DEVICE Device, PPS4GPU_ESCAPE_GFX3D_CLEAR Clear);
LONG Ps4KmtGfx3dDraw(PPS4KMT_DEVICE Device, PPS4GPU_ESCAPE_GFX3D_DRAW Draw);
LONG Ps4KmtGfx3dDrawBo(
    PPS4KMT_DEVICE Device,
    ULONG TargetBoHandle,
    ULONG TargetWidth,
    ULONG TargetHeight,
    ULONG TargetPitchPixels,
    ULONG TextureBoHandle,
    ULONG TextureWidth,
    ULONG TextureHeight,
    ULONG TexturePitchPixels,
    ULONG VertexBoHandle,
    ULONGLONG VertexBoOffset,
    ULONG VertexCount,
    ULONG ClearColorArgb,
    ULONG Flags,
    PULONGLONG OutFence,
    PULONG OutDurationUs);
LONG Ps4KmtGfx3dDrawBoEx(
    PPS4KMT_DEVICE Device,
    PPS4GPU_ESCAPE_GFX3D_DRAW_BO_EX Request);
LONG Ps4KmtGfx3dDrawBoEx2(
    PPS4KMT_DEVICE Device,
    PPS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2 Request);
LONG Ps4KmtGfx3dProgDraw(
    PPS4KMT_DEVICE Device,
    PPS4GPU_ESCAPE_GFX3D_PROG_DRAW Request);
LONG Ps4KmtGfx3dProgMrt(
    PPS4KMT_DEVICE Device,
    PPS4GPU_ESCAPE_GFX3D_PROG_MRT Request);
LONG Ps4KmtGfx3dCompute(PPS4KMT_DEVICE Device, PPS4GPU_ESCAPE_GFX3D_COMPUTE Compute);
LONG Ps4KmtGfx3dTest(PPS4KMT_DEVICE Device, PPS4GPU_ESCAPE_GFX3D_TEST OutTest);
LONG Ps4KmtPresentBo(PPS4KMT_DEVICE Device, PPS4GPU_ESCAPE_PRESENT_BO Present);

/* WDDM/DWM shared-surface GPU presentation; returns after the sDMA copy retires. */
VOID Ps4KmtGetAdapterLuid(PPS4KMT_DEVICE Device, LUID *OutLuid);
LONG Ps4KmtPresentBoToSharedSurface(
    PPS4KMT_DEVICE Device,
    ULONG SrcBoHandle,
    ULONG SrcPitchBytes,
    ULONG Width,
    ULONG Height,
    HANDLE SharedSurface,
    ULONG ClientOffsetX,
    ULONG ClientOffsetY);

#ifdef __cplusplus
}
#endif
