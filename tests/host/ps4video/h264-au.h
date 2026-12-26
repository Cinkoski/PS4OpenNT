/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Prepare Annex B fixture pictures for the Liverpool UVD serializer
 */

#pragma once

#include "ps4_uvd.h"

typedef struct _PS4_TEST_H264_AU
{
    PS4_UVD_H264_PICTURE Picture;
    ULONG VisibleWidth, VisibleHeight;
    const UCHAR *SliceAnnexB;
} PS4_TEST_H264_AU;

typedef struct _PS4_TEST_H264_REF
{
    ULONG FrameNum;
    LONG Poc;
} PS4_TEST_H264_REF;

typedef struct _PS4_TEST_H264_STATE
{
    PS4_UVD_H264_PICTURE Parameters;
    ULONG VisibleWidth, VisibleHeight, PpsId;
    UCHAR DefaultL0Minus1, DefaultL1Minus1;
    BOOLEAN Ready;
    ULONG RefCount, PrevRefFrameNum, PrevRefPocLsb;
    LONG PrevRefPoc;
    PS4_TEST_H264_REF Refs[16];
} PS4_TEST_H264_STATE;

BOOLEAN
Ps4TestReadH264AccessUnit(
    PS4_TEST_H264_STATE *State,
    const UCHAR *AccessUnit,
    SIZE_T Bytes,
    PS4_TEST_H264_AU *Picture);
