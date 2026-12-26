/*
 * PROJECT:     LiberNT PS4 graphics
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Progressive H.264 Annex B access-unit parser for UVD
 */

#pragma once

#include <ps4/ps4uvd_h264.h>

typedef struct _PS4_UVD_H264_ACCESS_UNIT
{
    PS4_UVD_H264_PICTURE Picture;
    ULONG VisibleWidth, VisibleHeight;
    const UCHAR *SliceAnnexB;
} PS4_UVD_H264_ACCESS_UNIT;

typedef struct _PS4_UVD_H264_REFERENCE
{
    ULONG FrameNum;
    LONG Poc;
} PS4_UVD_H264_REFERENCE;

typedef struct _PS4_UVD_H264_ANNEXB_STATE
{
    PS4_UVD_H264_PICTURE Parameters;
    ULONG VisibleWidth, VisibleHeight, PpsId;
    UCHAR DefaultL0Minus1, DefaultL1Minus1;
    BOOLEAN Ready;
    ULONG RefCount, PrevRefFrameNum, PrevRefPocLsb;
    LONG PrevRefPoc;
    PS4_UVD_H264_REFERENCE Refs[16];
} PS4_UVD_H264_ANNEXB_STATE;

BOOLEAN
Ps4UvdReadH264AccessUnit(
    _Inout_ PS4_UVD_H264_ANNEXB_STATE *State,
    _In_reads_bytes_(Bytes) const UCHAR *AccessUnit,
    _In_ SIZE_T Bytes,
    _Out_ PS4_UVD_H264_ACCESS_UNIT *Picture);
