/*
 * PROJECT:     LiberNT PS4 graphics
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     DXVA short-format AVC translation for Liverpool UVD
 */

#pragma once

#include <dxva.h>
#include <ps4/ps4uvd_h264.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Resolve the first slice's PPS against an Annex B SPS/PPS sequence header
 * or an AVCDecoderConfigurationRecord (avcC) for Baseline/Main.
 * FirstSlice is a VCL NAL with no start code or length field.
 * The returned SPS aliases SequenceHeader and has no start code. */
NTSTATUS
Ps4UvdSelectH264Sps(
    const UCHAR *SequenceHeader,
    ULONG SequenceHeaderBytes,
    const UCHAR *FirstSlice,
    ULONG FirstSliceBytes,
    const UCHAR **ActiveSps,
    ULONG *ActiveSpsBytes);

/* ActiveSps is the SPS NAL selected by the picture's PPS, including the
 * NAL header but without the Annex B prefix or length field. Pass NULL/0
 * for a DXVA submission that supplies only the picture parameters and VCL.
 * Each short descriptor must cover one Annex B VCL NAL unit.
 * The returned range aliases the caller's bitstream buffer. */
NTSTATUS
Ps4UvdTranslateDxvaH264(
    const DXVA_PicParams_H264 *Params,
    const DXVA_Qmatrix_H264 *Matrices,
    const UCHAR *ActiveSps,
    ULONG ActiveSpsBytes,
    const void *Slices,
    ULONG SliceCount,
    const UCHAR *Bitstream,
    ULONG BitstreamBytes,
    PS4_UVD_H264_PICTURE *Picture,
    ULONG *BitstreamOffset);

/* Translate short descriptors using the active SPS selected from SequenceHeader
 * (Annex B or avcC). The slice payload itself must still be Annex B. */
NTSTATUS
Ps4UvdTranslateDxvaH264WithSequenceHeader(
    const DXVA_PicParams_H264 *Params,
    const DXVA_Qmatrix_H264 *Matrices,
    const UCHAR *SequenceHeader,
    ULONG SequenceHeaderBytes,
    const void *Slices,
    ULONG SliceCount,
    const UCHAR *Bitstream,
    ULONG BitstreamBytes,
    PS4_UVD_H264_PICTURE *Picture,
    ULONG *BitstreamOffset);

/* Adapter for the four mapped, unencrypted DXVA short-format buffers.
 * SequenceHeader may be omitted. A nonzero first slice offset denotes an
 * in-band Annex B SPS/PPS prefix; at offset zero there is no prefix. */
NTSTATUS
Ps4UvdTranslateDxvaH264Buffers(
    const void *Params, ULONG ParamsBytes,
    const void *Matrices, ULONG MatrixBytes,
    const void *SliceControl, ULONG SliceControlBytes,
    const UCHAR *Bitstream, ULONG BitstreamBytes,
    const UCHAR *SequenceHeader, ULONG SequenceHeaderBytes,
    PS4_UVD_H264_PICTURE *Picture,
    ULONG *BitstreamOffset);

typedef struct _PS4_UVD_DXVA_SEQUENCE
{
    UCHAR *Data;
    ULONG Capacity;
    ULONG Bytes;
} PS4_UVD_DXVA_SEQUENCE;

/* Per-decoder storage, initialized with Bytes = 0 and reset on session loss.
 * An explicit or in-band sequence replaces the cached bytes only after
 * successful translation. The storage must not overlap submission buffers. */
NTSTATUS
Ps4UvdTranslateDxvaH264Frame(
    PS4_UVD_DXVA_SEQUENCE *Sequence,
    const void *Params, ULONG ParamsBytes,
    const void *Matrices, ULONG MatrixBytes,
    const void *SliceControl, ULONG SliceControlBytes,
    const UCHAR *Bitstream, ULONG BitstreamBytes,
    const UCHAR *SequenceHeader, ULONG SequenceHeaderBytes,
    PS4_UVD_H264_PICTURE *Picture,
    ULONG *BitstreamOffset);

struct _D3DDDIARG_DECODEEXECUTE;

typedef struct _PS4_UVD_DXVA_MAPPING
{
    const UCHAR *Data;
    SIZE_T Bytes;
    ULONG Format;
} PS4_UVD_DXVA_MAPPING;

/* Mappings are in descriptor order and remain live through submission.
 * On success, Vcl points inside the mapped bitstream resource. */
NTSTATUS
Ps4UvdPrepareDxvaH264Execute(
    PS4_UVD_DXVA_SEQUENCE *Sequence,
    const struct _D3DDDIARG_DECODEEXECUTE *Execute,
    const PS4_UVD_DXVA_MAPPING *Mappings, ULONG MappingCount,
    const UCHAR *SequenceHeader, ULONG SequenceHeaderBytes,
    PS4_UVD_H264_PICTURE *Picture,
    const UCHAR **Vcl);

typedef struct _PS4_UVD_NV12_MEMORY
{
    SIZE_T Bytes;
    SIZE_T ChromaOffset;
    ULONG LumaPitch, ChromaPitch;
} PS4_UVD_NV12_MEMORY;

/* Copy a visible NV12 rectangle between distinct, linear mappings. The caller
 * owns both mappings and waits for completion before passing the source. */
NTSTATUS
Ps4UvdCopyDxvaNv12(
    void *Destination, const PS4_UVD_NV12_MEMORY *DestinationLayout,
    const void *Source, const PS4_UVD_NV12_MEMORY *SourceLayout,
    ULONG Width, ULONG Height);

struct _PS4KMT_UVD_DECODER;

/* Synchronous UMD bridge for already mapped resources. PackedNv12 is private
 * CPU scratch. The destination is written only after the decode succeeds,
 * and the sequence cache is updated only after the output copy succeeds. */
NTSTATUS
Ps4UvdExecuteDxvaH264(
    const struct _PS4KMT_UVD_DECODER *Decoder,
    PS4_UVD_DXVA_SEQUENCE *Sequence,
    const struct _D3DDDIARG_DECODEEXECUTE *Execute,
    const PS4_UVD_DXVA_MAPPING *Mappings, ULONG MappingCount,
    const UCHAR *SequenceHeader, ULONG SequenceHeaderBytes,
    void *PackedNv12, ULONG PackedBytes,
    void *Destination, const PS4_UVD_NV12_MEMORY *DestinationLayout);

#ifdef __cplusplus
}
#endif
