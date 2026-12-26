/*
 * PROJECT:     LiberNT PS4 graphics
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Liverpool UVD H.264 picture description
 */

#pragma once

#define PS4_UVD_H264_MAX_DIMENSION 4096UL
#define PS4_UVD_H264_MAX_TRANSFER_BYTES (1024UL * 1024UL)
#define PS4_UVD_H264_LEGACY_WIDTH 320UL
#define PS4_UVD_H264_LEGACY_CODED_HEIGHT 192UL
#define PS4_UVD_H264_HD_WIDTH 1920UL
#define PS4_UVD_H264_HD_CODED_HEIGHT 1088UL
#define PS4_UVD_H264_MAX_SLICES ((PS4_UVD_H264_HD_WIDTH / 16) * (PS4_UVD_H264_HD_CODED_HEIGHT / 16))
#define PS4_UVD_H264_SEQUENCE_BYTES 16384UL

static inline BOOLEAN
Ps4UvdVideoDimensionsSupported(ULONG Width, ULONG Height, BOOLEAN Hd)
{
    if (!Hd)
        return Width == PS4_UVD_H264_LEGACY_WIDTH &&
               (Height == 180 || Height == PS4_UVD_H264_LEGACY_CODED_HEIGHT);
    return Width != 0 && Height != 0 && ((Width | Height) & 1) == 0 &&
           Width <= PS4_UVD_H264_HD_WIDTH && Height <= PS4_UVD_H264_HD_CODED_HEIGHT;
}

static inline BOOLEAN
Ps4UvdVideoCodedDimensionsSupported(ULONG Width, ULONG Height)
{
    return Ps4UvdVideoDimensionsSupported(Width, Height, TRUE) && ((Width | Height) & 15) == 0;
}

typedef struct _PS4_UVD_H264_PICTURE
{
    /* Macroblock-aligned SPS dimensions, before display cropping. */
    ULONG CodedWidth, CodedHeight;
    ULONG BitstreamBytes;
    UCHAR ProfileIdc, LevelIdc;
    UCHAR Log2MaxFrameNumMinus4, PocType, Log2MaxPocLsbMinus4;
    BOOLEAN Direct8x8Inference, DeltaPocAlwaysZero;
    /* UVD PPS flags, bits 1-8; weighted_bipred_idc in bits 4-5. */
    ULONG PpsFlags;
    signed char InitQpMinus26, ChromaQpOffset, SecondChromaQpOffset;
    UCHAR NumRefFrames, NumRefIdxL0Minus1, NumRefIdxL1Minus1;
    UCHAR Scaling4x4[6][16], Scaling8x8[2][64];
    ULONG FrameNum, RefFrameNum[16];
    LONG Poc[2], RefPoc[16][2];
} PS4_UVD_H264_PICTURE;

/* Synchronous transport uses two private BO handles, never user pointers or
 * GPU addresses. VCL starts at byte zero of the input BO, and the output BO
 * receives tightly packed NV12. These BOs are CPU staging, not UVD DMA targets. */
typedef struct _PS4_UVD_H264_FRAME_TRANSFER
{
    ULONG Session;
    ULONG BitstreamBo, Nv12Bo;
    ULONG VisibleWidth, VisibleHeight;
    PS4_UVD_H264_PICTURE Picture;
} PS4_UVD_H264_FRAME_TRANSFER;

static inline ULONG
Ps4UvdGetPackedNv12Bytes(ULONG Width, ULONG Height)
{
    if (Width == 0 || Height == 0 || ((Width | Height) & 1) ||
        Width > PS4_UVD_H264_MAX_DIMENSION || Height > PS4_UVD_H264_MAX_DIMENSION)
        return 0;
    return Width * Height * 3 / 2;
}

static inline BOOLEAN
Ps4UvdValidFrameTransfer(const PS4_UVD_H264_FRAME_TRANSFER *Frame)
{
    return Frame->Session != 0 && Frame->BitstreamBo != 0 && Frame->Nv12Bo != 0 &&
           Frame->BitstreamBo != Frame->Nv12Bo && Frame->Picture.BitstreamBytes != 0 &&
           Frame->Picture.BitstreamBytes <= PS4_UVD_H264_MAX_TRANSFER_BYTES &&
           Frame->Picture.CodedWidth <= PS4_UVD_H264_MAX_DIMENSION &&
           Frame->Picture.CodedHeight <= PS4_UVD_H264_MAX_DIMENSION &&
           ((Frame->Picture.CodedWidth | Frame->Picture.CodedHeight) & 15) == 0 &&
           Frame->VisibleWidth <= Frame->Picture.CodedWidth &&
           Frame->VisibleHeight <= Frame->Picture.CodedHeight &&
           Ps4UvdGetPackedNv12Bytes(Frame->VisibleWidth, Frame->VisibleHeight) != 0;
}
