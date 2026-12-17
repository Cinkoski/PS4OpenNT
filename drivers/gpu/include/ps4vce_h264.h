/*
 * PROJECT:     LiberNT PS4 graphics
 * LICENSE:     See COPYING in the top-level directory
 * PURPOSE:     Liverpool/Gladius VCE H.264 session and frame description
 */

#pragma once

#define PS4_VCE_H264_MAX_DIMENSION          1920UL
#define PS4_VCE_H264_MAX_CODED_HEIGHT       1088UL
#define PS4_VCE_H264_MAX_TRANSFER_BYTES     (1024UL * 1024UL)
#define PS4_VCE_H264_MAX_SESSIONS           8UL
#define PS4_VCE_H264_PROFILE_BASELINE       66UL
#define PS4_VCE_H264_PROFILE_MAIN           77UL
#define PS4_VCE_H264_PROFILE_HIGH           100UL

#define PS4_VCE_H264_PICTURE_I              0UL
#define PS4_VCE_H264_PICTURE_P              2UL
#define PS4_VCE_H264_PICTURE_IDR            3UL

#define PS4_VCE_H264_FLAG_END_SEQUENCE      (1UL << 0)
#define PS4_VCE_H264_FLAG_END_STREAM        (1UL << 1)
#define PS4_VCE_H264_FLAG_INSERT_HEADERS    (1UL << 2)

static inline ULONG
Ps4VceGetPackedNv12Bytes(ULONG Width, ULONG Height)
{
    if (Width == 0 || Height == 0 || ((Width | Height) & 1) ||
        Width > PS4_VCE_H264_MAX_DIMENSION ||
        Height > PS4_VCE_H264_MAX_CODED_HEIGHT)
        return 0;
    return Width * Height * 3 / 2;
}

typedef struct _PS4_VCE_H264_CONFIG
{
    ULONG CodedWidth, CodedHeight;
    ULONG VisibleWidth, VisibleHeight;
    ULONG ProfileIdc, LevelIdc;
    ULONG FrameRateNumerator, FrameRateDenominator;
    ULONG QpI, QpP;
    ULONG MaxBitstreamBytes;
} PS4_VCE_H264_CONFIG;

typedef struct _PS4_VCE_H264_PICTURE
{
    ULONG FrameNumber;
    ULONG PictureOrderCount;
    ULONG PictureType;
    ULONG Flags;
    ULONGLONG Timestamp100ns;
    ULONG Reserved[2];
} PS4_VCE_H264_PICTURE;

typedef struct _PS4_VCE_H264_FRAME_TRANSFER
{
    ULONG Session;
    ULONG Nv12Bo;
    ULONG BitstreamBo;
    PS4_VCE_H264_PICTURE Picture;
    ULONG EncodedBytes;
    ULONG Reserved[3];
} PS4_VCE_H264_FRAME_TRANSFER;

static inline BOOLEAN
Ps4VceValidH264Config(const PS4_VCE_H264_CONFIG *Config)
{
    return Config != NULL &&
           Config->CodedWidth >= 64 && Config->CodedHeight >= 64 &&
           ((Config->CodedWidth | Config->CodedHeight) & 15) == 0 &&
           Config->CodedWidth <= PS4_VCE_H264_MAX_DIMENSION &&
           Config->CodedHeight <= PS4_VCE_H264_MAX_CODED_HEIGHT &&
           Config->VisibleWidth != 0 && Config->VisibleHeight != 0 &&
           Config->VisibleWidth <= Config->CodedWidth &&
           Config->VisibleHeight <= Config->CodedHeight &&
           Config->CodedWidth - Config->VisibleWidth < 16 &&
           Config->CodedHeight - Config->VisibleHeight < 16 &&
           (Config->VisibleWidth & 1) == 0 &&
           (Config->VisibleHeight & 1) == 0 &&
           (Config->ProfileIdc == PS4_VCE_H264_PROFILE_BASELINE ||
            Config->ProfileIdc == PS4_VCE_H264_PROFILE_MAIN) &&
           Config->LevelIdc >= 10 && Config->LevelIdc <= 42 &&
           Config->FrameRateNumerator != 0 &&
           Config->FrameRateNumerator <= 1000000UL &&
           Config->FrameRateDenominator != 0 &&
           Config->FrameRateDenominator <= 1000000UL &&
           Config->QpI <= 51 && Config->QpP <= 51 &&
           Config->MaxBitstreamBytes != 0 &&
           Config->MaxBitstreamBytes <= PS4_VCE_H264_MAX_TRANSFER_BYTES;
}

static inline BOOLEAN
Ps4VceValidH264Picture(const PS4_VCE_H264_PICTURE *Picture)
{
    return Picture != NULL &&
           (Picture->PictureType == PS4_VCE_H264_PICTURE_I ||
            Picture->PictureType == PS4_VCE_H264_PICTURE_P ||
            Picture->PictureType == PS4_VCE_H264_PICTURE_IDR) &&
           (Picture->Flags & ~(PS4_VCE_H264_FLAG_END_SEQUENCE |
                               PS4_VCE_H264_FLAG_END_STREAM |
                               PS4_VCE_H264_FLAG_INSERT_HEADERS)) == 0;
}

static inline BOOLEAN
Ps4VceValidFrameTransfer(const PS4_VCE_H264_FRAME_TRANSFER *Frame)
{
    return Frame != NULL && Frame->Session != 0 &&
           Frame->Nv12Bo != 0 && Frame->BitstreamBo != 0 &&
           Frame->Nv12Bo != Frame->BitstreamBo &&
           Ps4VceValidH264Picture(&Frame->Picture);
}
