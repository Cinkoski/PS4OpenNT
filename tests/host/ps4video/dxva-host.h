/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "ntddk.h"

#define DEFINE_GUID(...)
#define DUMMYSTRUCTNAME
#define DUMMYUNIONNAME
#define __C89_NAMELESS
typedef uint8_t BYTE, UINT8;
typedef uint16_t WORD, UINT16;
typedef int16_t SHORT;
typedef uint32_t UINT, DWORD, UINT32;
typedef int32_t INT, BOOL;
typedef uint64_t UINT64;
typedef int64_t REFERENCE_TIME;
typedef float FLOAT;
typedef struct { uint32_t Data1; uint8_t Tail[12]; } GUID;
typedef struct { LONG Left, Top, Right, Bottom; } RECT;

/* Decode descriptor fields used from d3dumddi.h and d3dukmdt.h. */
enum
{
    D3DDDIFMT_PICTUREPARAMSDATA = 150,
    D3DDDIFMT_INVERSEQUANTIZATIONDATA = 154,
    D3DDDIFMT_SLICECONTROLDATA = 155,
    D3DDDIFMT_BITSTREAMDATA = 156
};
typedef struct _DXVADDI_DECODEBUFFERDESC
{
    void *hBuffer;
    UINT CompressedBufferType, BufferIndex, DataOffset, DataSize;
    UINT FirstMBaddress, NumMBsInBuffer, Width, Height, Stride, ReservedBits;
    void *pCipherCounter;
} DXVADDI_DECODEBUFFERDESC;
typedef struct _D3DDDIARG_DECODEEXECUTE
{
    void *hDecode;
    UINT NumCompBuffers;
    DXVADDI_DECODEBUFFERDESC *pCompressedBuffers;
} D3DDDIARG_DECODEEXECUTE;

typedef struct _PS4KMT_UVD_DECODER
{
    ULONG VisibleWidth, VisibleHeight;
} PS4KMT_UVD_DECODER;

struct _PS4_UVD_H264_PICTURE;
LONG Ps4KmtUvdDecodePicture(const PS4KMT_UVD_DECODER *Decoder,
                            const struct _PS4_UVD_H264_PICTURE *Picture,
                            const void *Vcl, ULONG VclBytes, void *Nv12, ULONG Nv12Bytes);
