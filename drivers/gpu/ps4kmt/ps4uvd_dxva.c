/*
 * PROJECT:     LiberNT PS4 graphics
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     DXVA short-format AVC translation for Liverpool UVD
 */

#ifdef UNIT_TEST
#include "dxva-host.h"
#else
#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windows.h>
#include <d3dumddi.h>
#include <ps4/ps4kmt.h>
#endif
#include <ps4/ps4uvd_dxva.h>
#include <ps4/ps4uvd_h264_bits.h>

static BOOLEAN
Ps4UvdReadSlicePps(const UCHAR *Nal, ULONG Bytes, ULONG *Pps)
{
    ULONG FirstMb, SliceType;
    PS4_UVD_H264_BITS Bits = {.Cursor = Nal + 1, .End = Nal + Bytes};

    return Ps4UvdReadH264Ue(&Bits, &FirstMb) &&
           Ps4UvdReadH264Ue(&Bits, &SliceType) && SliceType <= 9 &&
           Ps4UvdReadH264Ue(&Bits, Pps) && *Pps <= 255;
}

static ULONG
Ps4UvdSlicePrefixBytes(const UCHAR *Data, ULONG Bytes)
{
    if (Bytes < 5 || Data[0] != 0 || Data[1] != 0)
        return 0;
    if (Data[2] == 1)
        return 3;
    return Bytes >= 6 && Data[2] == 0 && Data[3] == 1 ? 4 : 0;
}

static DXVA_Slice_H264_Short
Ps4UvdGetShortSlice(const void *Slices, ULONG Index)
{
    DXVA_Slice_H264_Short Slice;

    RtlCopyMemory(&Slice, (const UCHAR *)Slices + (SIZE_T)Index * sizeof(Slice), sizeof(Slice));
    return Slice;
}

typedef struct _PS4_UVD_PARAMETER_SETS
{
    const UCHAR *SpsNal[32];
    ULONG SpsBytes[32];
    ULONG PicturePps;
    ULONG ActiveId;
} PS4_UVD_PARAMETER_SETS;

static NTSTATUS
Ps4UvdRecordParameterSet(PS4_UVD_PARAMETER_SETS *Sets, const UCHAR *Nal, ULONG Bytes)
{
    ULONG Id, SpsId;
    if (Bytes < 2 || (Nal[0] & 0x60) == 0 || (Nal[0] & 0x80) != 0)
        return STATUS_INVALID_PARAMETER;

    PS4_UVD_H264_BITS Bits = {.Cursor = Nal + 1, .End = Nal + Bytes};
    switch (Nal[0] & 0x1f)
    {
        case 7:
            if (!Ps4UvdReadH264Bits(&Bits, 24, &Id) ||
                !Ps4UvdReadH264Ue(&Bits, &Id) || Id >= 32 || Sets->SpsNal[Id])
                return STATUS_INVALID_PARAMETER;
            Sets->SpsNal[Id] = Nal;
            Sets->SpsBytes[Id] = Bytes;
            return STATUS_SUCCESS;
        case 8:
            if (!Ps4UvdReadH264Ue(&Bits, &Id) || Id > 255 ||
                !Ps4UvdReadH264Ue(&Bits, &SpsId) || SpsId >= 32)
                return STATUS_INVALID_PARAMETER;
            if (Id == Sets->PicturePps)
            {
                if (Sets->ActiveId < 32)
                    return STATUS_INVALID_PARAMETER;
                Sets->ActiveId = SpsId;
            }
            return STATUS_SUCCESS;
        default:
            return STATUS_NOT_SUPPORTED;
    }
}

static NTSTATUS
Ps4UvdReadAvcConfiguration(PS4_UVD_PARAMETER_SETS *Sets, const UCHAR *Data, ULONG Bytes)
{
    ULONG Offset = 5;

    if (Bytes < 7 || (Data[4] & 0xfc) != 0xfc || (Data[4] & 3) == 2 ||
        (Data[5] & 0xe0) != 0xe0)
        return STATUS_INVALID_PARAMETER;
    if (Data[1] != 66 && Data[1] != 77)
        return STATUS_NOT_SUPPORTED;

    for (ULONG Type = 7; Type <= 8; ++Type)
    {
        if (Offset == Bytes)
            return STATUS_INVALID_PARAMETER;
        const ULONG Count = Data[Offset++] & (Type == 7 ? 0x1f : 0xff);
        for (ULONG Index = 0; Index < Count; ++Index)
        {
            if (Bytes - Offset < 2)
                return STATUS_INVALID_PARAMETER;
            const ULONG Length = ((ULONG)Data[Offset] << 8) | Data[Offset + 1];
            Offset += 2;
            if (Length < 2 || Length > Bytes - Offset || (Data[Offset] & 0x1f) != Type)
                return STATUS_INVALID_PARAMETER;
            NTSTATUS Status = Ps4UvdRecordParameterSet(Sets, Data + Offset, Length);
            if (Status != STATUS_SUCCESS)
                return Status;
            Offset += Length;
        }
    }
    return Offset == Bytes ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

static NTSTATUS
Ps4UvdReadAnnexBParameterSets(PS4_UVD_PARAMETER_SETS *Sets, const UCHAR *Data, ULONG Bytes)
{
    for (ULONG Offset = 0; Offset < Bytes;)
    {
        ULONG Nal, End, Next;
        const ULONG Start = Offset;
        while (Offset < Bytes && Data[Offset] == 0)
            ++Offset;
        if (Offset - Start < 2 || Bytes - Offset < 3 || Data[Offset] != 1)
            return STATUS_INVALID_PARAMETER;
        Nal = Offset + 1;
        for (Next = Nal + 1; Next < Bytes - 2; ++Next)
            if (Data[Next] == 0 && Data[Next + 1] == 0 && Data[Next + 2] == 1)
                break;
        if (Next >= Bytes - 2)
            Next = Bytes;
        End = Next;
        while (End > Nal + 1 && Data[End - 1] == 0)
            --End;
        /* Annex B often includes AUD/SEI before the first slice. Neither is
         * needed to resolve SPS/PPS, and they never enter the UVD payload. */
        const ULONG Type = Data[Nal] & 0x1f;
        if (Type == 6 || Type == 9)
        {
            if ((Data[Nal] & 0xe0) != 0 || End - Nal < 2)
                return STATUS_INVALID_PARAMETER;
            Offset = Next;
            continue;
        }
        NTSTATUS Status = Ps4UvdRecordParameterSet(Sets, Data + Nal, End - Nal);
        if (Status != STATUS_SUCCESS)
            return Status;
        Offset = Next;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdSelectH264Sps(
    const UCHAR *SequenceHeader,
    ULONG SequenceHeaderBytes,
    const UCHAR *FirstSlice,
    ULONG FirstSliceBytes,
    const UCHAR **ActiveSps,
    ULONG *ActiveSpsBytes)
{
    PS4_UVD_PARAMETER_SETS Sets = {.ActiveId = 32};

    if (!SequenceHeader || SequenceHeaderBytes < 5 || !FirstSlice || FirstSliceBytes < 2 ||
        !ActiveSps || !ActiveSpsBytes ||
        ((FirstSlice[0] & 0x9f) != 1 && (FirstSlice[0] & 0x9f) != 5) ||
        !Ps4UvdReadSlicePps(FirstSlice, FirstSliceBytes, &Sets.PicturePps))
        return STATUS_INVALID_PARAMETER;

    NTSTATUS Status = SequenceHeader[0] == 1 ?
        Ps4UvdReadAvcConfiguration(&Sets, SequenceHeader, SequenceHeaderBytes) :
        Ps4UvdReadAnnexBParameterSets(&Sets, SequenceHeader, SequenceHeaderBytes);
    if (Status != STATUS_SUCCESS)
        return Status;
    if (Sets.ActiveId == 32 || !Sets.SpsNal[Sets.ActiveId])
        return STATUS_NOT_SUPPORTED;
    *ActiveSps = Sets.SpsNal[Sets.ActiveId];
    *ActiveSpsBytes = Sets.SpsBytes[Sets.ActiveId];
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4UvdCheckDxvaSps(const DXVA_PicParams_H264 *Params, const UCHAR *Nal, ULONG Bytes)
{
    /* H.264 7.3.2.1.1: Baseline/Main omit the extra chroma and bit-depth fields. */
    PS4_UVD_H264_BITS Bits = {.Cursor = Nal + 4, .End = Nal + Bytes};
    ULONG Id, FrameBits, PocType, PocBits = 0, DeltaAlwaysZero = 0;
    ULONG References, Gaps, Width, Height, FrameOnly, Direct8x8;

    if (!Ps4UvdReadH264Ue(&Bits, &Id) || Id >= 32 ||
        !Ps4UvdReadH264Ue(&Bits, &FrameBits) ||
        !Ps4UvdReadH264Ue(&Bits, &PocType) || PocType > 2)
        return STATUS_INVALID_PARAMETER;
    if (PocType == 0 && !Ps4UvdReadH264Ue(&Bits, &PocBits))
        return STATUS_INVALID_PARAMETER;
    if (PocType == 1)
    {
        ULONG Offset, Count;
        if (!Ps4UvdReadH264Bits(&Bits, 1, &DeltaAlwaysZero) ||
            !Ps4UvdReadH264Ue(&Bits, &Offset) ||
            !Ps4UvdReadH264Ue(&Bits, &Offset) ||
            !Ps4UvdReadH264Ue(&Bits, &Count) || Count > 255)
            return STATUS_INVALID_PARAMETER;
        for (ULONG Index = 0; Index < Count; ++Index)
            if (!Ps4UvdReadH264Ue(&Bits, &Offset))
                return STATUS_INVALID_PARAMETER;
    }
    if (!Ps4UvdReadH264Ue(&Bits, &References) ||
        !Ps4UvdReadH264Bits(&Bits, 1, &Gaps) ||
        !Ps4UvdReadH264Ue(&Bits, &Width) ||
        !Ps4UvdReadH264Ue(&Bits, &Height) ||
        !Ps4UvdReadH264Bits(&Bits, 1, &FrameOnly))
        return STATUS_INVALID_PARAMETER;
    if (!FrameOnly || Gaps)
        return STATUS_NOT_SUPPORTED;
    if (!Ps4UvdReadH264Bits(&Bits, 1, &Direct8x8) ||
        FrameBits != Params->log2_max_frame_num_minus4 || PocType != Params->pic_order_cnt_type ||
        PocBits != Params->log2_max_pic_order_cnt_lsb_minus4 ||
        DeltaAlwaysZero != Params->delta_pic_order_always_zero_flag ||
        References != Params->num_ref_frames ||
        Width != Params->wFrameWidthInMbsMinus1 || Height != Params->wFrameHeightInMbsMinus1 ||
        Direct8x8 != Params->direct_8x8_inference_flag)
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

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
    ULONG *BitstreamOffset)
{
    PS4_UVD_H264_PICTURE Result = {0};
    ULONG SeenSurfaces[4] = {0};
    ULONG End, References = 0;
    ULONG PictureNalType = 0, PicturePps = 0;

    if (!Params || !Matrices || !Slices || !Bitstream || !Picture || !BitstreamOffset ||
        SliceCount == 0 || SliceCount > BitstreamBytes / 5 ||
        SliceCount > ((ULONG)-1) / sizeof(DXVA_Slice_H264_Short))
        return STATUS_INVALID_PARAMETER;

    if ((ActiveSps == NULL) != (ActiveSpsBytes == 0))
        return STATUS_INVALID_PARAMETER;

    if (Params->field_pic_flag || Params->MbaffFrameFlag || !Params->frame_mbs_only_flag ||
        Params->residual_colour_transform_flag || Params->sp_for_switch_flag ||
        Params->chroma_format_idc != 1 || Params->bit_depth_luma_minus8 || Params->bit_depth_chroma_minus8 ||
        Params->transform_8x8_mode_flag || !Params->MbsConsecutiveFlag ||
        Params->num_slice_groups_minus1 || Params->redundant_pic_cnt_present_flag ||
        Params->NonExistingFrameFlags || Params->CurrPic.AssociatedFlag)
        return STATUS_NOT_SUPPORTED;

    Result.CodedWidth = ((ULONG)Params->wFrameWidthInMbsMinus1 + 1) * 16;
    Result.CodedHeight = ((ULONG)Params->wFrameHeightInMbsMinus1 + 1) * 16;
    if (Result.CodedWidth > PS4_UVD_H264_MAX_DIMENSION ||
        Result.CodedHeight > PS4_UVD_H264_MAX_DIMENSION ||
        SliceCount > (Result.CodedWidth / 16) * (Result.CodedHeight / 16) ||
        Params->CurrPic.Index7Bits == 127 || Params->log2_max_frame_num_minus4 > 12 ||
        Params->pic_order_cnt_type > 2 || Params->log2_max_pic_order_cnt_lsb_minus4 > 12 ||
        (Params->pic_order_cnt_type != 0 && Params->log2_max_pic_order_cnt_lsb_minus4 != 0) ||
        (Params->pic_order_cnt_type != 1 && Params->delta_pic_order_always_zero_flag) ||
        Params->num_ref_frames > 16 || Params->num_ref_idx_l0_active_minus1 > 15 ||
        Params->num_ref_idx_l1_active_minus1 > 15 ||
        Params->direct_8x8_inference_flag > 1 || Params->delta_pic_order_always_zero_flag > 1 ||
        Params->entropy_coding_mode_flag > 1 || Params->pic_order_present_flag > 1 ||
        Params->deblocking_filter_control_present_flag > 1 || Params->weighted_bipred_idc > 2 ||
        Params->pic_init_qp_minus26 < -26 || Params->pic_init_qp_minus26 > 25 ||
        Params->chroma_qp_index_offset < -12 || Params->chroma_qp_index_offset > 12 ||
        Params->second_chroma_qp_index_offset < -12 || Params->second_chroma_qp_index_offset > 12)
        return STATUS_INVALID_PARAMETER;

    if (ActiveSps)
    {
        if (ActiveSpsBytes < 5 || (ActiveSps[0] & 0x9f) != 7 ||
            (ActiveSps[0] & 0x60) == 0 || (ActiveSps[2] & 3) != 0)
            return STATUS_INVALID_PARAMETER;
        Result.ProfileIdc = ActiveSps[1];
        Result.LevelIdc = ActiveSps[3];
        if ((Result.ProfileIdc != 66 && Result.ProfileIdc != 77) ||
            Result.LevelIdc < 10 || Result.LevelIdc > 51)
            return STATUS_NOT_SUPPORTED;
        const NTSTATUS SpsStatus = Ps4UvdCheckDxvaSps(Params, ActiveSps, ActiveSpsBytes);
        if (SpsStatus != STATUS_SUCCESS)
            return SpsStatus;
    }
    else
    {
        /* DXVA VLD need not submit SPS/PPS NALs. Use the Main tool set and
         * bound the firmware level by the bipred flag and Annex A DPB limits. */
        const ULONG Mbs = (Result.CodedWidth / 16) * (Result.CodedHeight / 16);
        const ULONG MaxFs = Params->MinLumaBipredSize8x8Flag ? 8192 : 1620;
        const ULONG MaxDpbMbs = Params->MinLumaBipredSize8x8Flag ? 32768 : 8100;
        if (Mbs > MaxFs || Mbs * Params->num_ref_frames > MaxDpbMbs)
            return STATUS_NOT_SUPPORTED;
        Result.ProfileIdc = 77;
        Result.LevelIdc = Params->MinLumaBipredSize8x8Flag ? 41 : 30;
    }

    const ULONG MaxFrameNum = 1UL << (4 + Params->log2_max_frame_num_minus4);
    if (Params->frame_num >= MaxFrameNum)
        return STATUS_INVALID_PARAMETER;

    Result.PpsFlags = ((ULONG)Params->entropy_coding_mode_flag << 8) |
                     ((ULONG)Params->pic_order_present_flag << 7) |
                     ((ULONG)Params->weighted_pred_flag << 6) |
                     ((ULONG)Params->weighted_bipred_idc << 4) |
                     ((ULONG)Params->deblocking_filter_control_present_flag << 3) |
                     ((ULONG)Params->constrained_intra_pred_flag << 2);
    if (Result.ProfileIdc == 66 && (Result.PpsFlags & 0x170) != 0)
        return STATUS_NOT_SUPPORTED;

    for (ULONG Index = 0; Index < 16; ++Index)
    {
        const DXVA_PicEntry_H264 Reference = Params->RefFrameList[Index];
        const ULONG Fields = (Params->UsedForReferenceFlags >> (2 * Index)) & 3;
        if (Reference.bPicEntry == 0xff && Fields == 0)
            continue;
        if (Reference.AssociatedFlag || Fields != 3)
            return STATUS_NOT_SUPPORTED;
        if (Reference.Index7Bits == 127 || Reference.Index7Bits == Params->CurrPic.Index7Bits ||
            Params->FrameNumList[Index] >= MaxFrameNum || References == Params->num_ref_frames)
            return STATUS_INVALID_PARAMETER;
        const ULONG Word = Reference.Index7Bits / 32;
        const ULONG Mask = 1UL << (Reference.Index7Bits % 32);
        if ((SeenSurfaces[Word] & Mask) != 0)
            return STATUS_INVALID_PARAMETER;
        SeenSurfaces[Word] |= Mask;

        Result.RefFrameNum[References] = Params->FrameNumList[Index];
        Result.RefPoc[References][0] = Params->FieldOrderCntList[Index][0];
        Result.RefPoc[References][1] = Params->FieldOrderCntList[Index][1];
        ++References;
    }

    /* Only flat 4x4 scaling is verified; 8x8 transform is not enabled. */
    for (ULONG List = 0; List < 6; ++List)
        for (ULONG Element = 0; Element < 16; ++Element)
            if (Matrices->bScalingLists4x4[List][Element] != 16)
                return STATUS_NOT_SUPPORTED;

    const ULONG Start = Ps4UvdGetShortSlice(Slices, 0).BSNALunitDataLocation;
    End = Start;
    for (ULONG Index = 0; Index < SliceCount; ++Index)
    {
        const DXVA_Slice_H264_Short Slice = Ps4UvdGetShortSlice(Slices, Index);
        const ULONG Length = Slice.SliceBytesInBuffer;
        if (Slice.wBadSliceChopping)
            return STATUS_NOT_SUPPORTED;
        if (Slice.BSNALunitDataLocation != End || End > BitstreamBytes ||
            Length < 5 || Length > BitstreamBytes - End)
            return STATUS_INVALID_PARAMETER;

        const UCHAR *Data = Bitstream + End;
        const ULONG Prefix = Ps4UvdSlicePrefixBytes(Data, Length);
        if (Prefix == 0)
            return STATUS_INVALID_PARAMETER;
        const UCHAR Header = Data[Prefix];
        const ULONG Type = Header & 0x1f;
        ULONG Pps;
        if (Header & 0x80)
            return STATUS_INVALID_PARAMETER;
        if (Type != 1 && Type != 5)
            return STATUS_NOT_SUPPORTED;
        if (((Header & 0x60) != 0) != (Params->RefPicFlag != 0) ||
            (Type == 5 && (!Params->RefPicFlag || !Params->IntraPicFlag || References != 0)) ||
            !Ps4UvdReadSlicePps(Data + Prefix, Length - Prefix, &Pps) ||
            (Index != 0 && (Type != PictureNalType || Pps != PicturePps)))
            return STATUS_INVALID_PARAMETER;
        PictureNalType = Type;
        PicturePps = Pps;

        /* A short descriptor describes one NAL, not a group of slices. */
        for (ULONG Byte = Prefix + 1; Byte < Length - 2; ++Byte)
            if (Data[Byte] == 0 && Data[Byte + 1] == 0 && Data[Byte + 2] == 1)
                return STATUS_INVALID_PARAMETER;
        End += Length;
    }

    Result.BitstreamBytes = End - Start;
    Result.Log2MaxFrameNumMinus4 = Params->log2_max_frame_num_minus4;
    Result.PocType = Params->pic_order_cnt_type;
    Result.Log2MaxPocLsbMinus4 = Params->log2_max_pic_order_cnt_lsb_minus4;
    Result.Direct8x8Inference = Params->direct_8x8_inference_flag;
    Result.DeltaPocAlwaysZero = Params->delta_pic_order_always_zero_flag;
    Result.InitQpMinus26 = Params->pic_init_qp_minus26;
    Result.ChromaQpOffset = Params->chroma_qp_index_offset;
    Result.SecondChromaQpOffset = Params->second_chroma_qp_index_offset;
    Result.NumRefFrames = Params->num_ref_frames;
    Result.NumRefIdxL0Minus1 = Params->num_ref_idx_l0_active_minus1;
    Result.NumRefIdxL1Minus1 = Params->num_ref_idx_l1_active_minus1;
    RtlFillMemory(Result.Scaling4x4, sizeof(Result.Scaling4x4), 16);
    RtlFillMemory(Result.Scaling8x8, sizeof(Result.Scaling8x8), 16);
    Result.FrameNum = Params->frame_num;
    Result.Poc[0] = Params->CurrFieldOrderCnt[0];
    Result.Poc[1] = Params->CurrFieldOrderCnt[1];
    *Picture = Result;
    *BitstreamOffset = Start;
    return STATUS_SUCCESS;
}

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
    ULONG *BitstreamOffset)
{
    const UCHAR *Sps;
    ULONG SpsBytes;

    if (!Slices || SliceCount == 0 || SliceCount > BitstreamBytes / 5 || !Bitstream)
        return STATUS_INVALID_PARAMETER;
    const DXVA_Slice_H264_Short First = Ps4UvdGetShortSlice(Slices, 0);
    if (First.wBadSliceChopping)
        return STATUS_NOT_SUPPORTED;

    const ULONG Start = First.BSNALunitDataLocation;
    const ULONG Length = First.SliceBytesInBuffer;
    if (Start >= BitstreamBytes || Length > BitstreamBytes - Start)
        return STATUS_INVALID_PARAMETER;
    const UCHAR *Data = Bitstream + Start;
    const ULONG Prefix = Ps4UvdSlicePrefixBytes(Data, Length);
    if (Prefix == 0)
        return STATUS_INVALID_PARAMETER;

    NTSTATUS Status = Ps4UvdSelectH264Sps(SequenceHeader, SequenceHeaderBytes, Data + Prefix,
                                        Length - Prefix, &Sps, &SpsBytes);
    if (Status != STATUS_SUCCESS)
        return Status;

    return Ps4UvdTranslateDxvaH264(Params, Matrices, Sps, SpsBytes, Slices, SliceCount,
                                  Bitstream, BitstreamBytes, Picture, BitstreamOffset);
}

NTSTATUS
Ps4UvdTranslateDxvaH264Buffers(
    const void *Params, ULONG ParamsBytes,
    const void *Matrices, ULONG MatrixBytes,
    const void *SliceControl, ULONG SliceControlBytes,
    const UCHAR *Bitstream, ULONG BitstreamBytes,
    const UCHAR *SequenceHeader, ULONG SequenceHeaderBytes,
    PS4_UVD_H264_PICTURE *Picture,
    ULONG *BitstreamOffset)
{
    DXVA_PicParams_H264 Pic;
    DXVA_Qmatrix_H264 Matrix;

    if (!Params || ParamsBytes != sizeof(Pic) || !Matrices || MatrixBytes != sizeof(Matrix) ||
        !SliceControl || SliceControlBytes == 0 || SliceControlBytes % sizeof(DXVA_Slice_H264_Short) != 0 ||
        !Bitstream || !Picture || !BitstreamOffset ||
        (SequenceHeader == NULL) != (SequenceHeaderBytes == 0))
        return STATUS_INVALID_PARAMETER;

    const ULONG SliceCount = SliceControlBytes / sizeof(DXVA_Slice_H264_Short);
    if (SliceCount > BitstreamBytes / 5)
        return STATUS_INVALID_PARAMETER;
    if (!SequenceHeader)
    {
        const ULONG Start = Ps4UvdGetShortSlice(SliceControl, 0).BSNALunitDataLocation;
        if (Start >= BitstreamBytes)
            return STATUS_INVALID_PARAMETER;
        if (Start != 0)
        {
            SequenceHeader = Bitstream;
            SequenceHeaderBytes = Start;
        }
    }

    RtlCopyMemory(&Pic, Params, sizeof(Pic));
    RtlCopyMemory(&Matrix, Matrices, sizeof(Matrix));
    if (!SequenceHeader)
        return Ps4UvdTranslateDxvaH264(&Pic, &Matrix, NULL, 0, SliceControl, SliceCount,
                                      Bitstream, BitstreamBytes, Picture, BitstreamOffset);
    return Ps4UvdTranslateDxvaH264WithSequenceHeader(&Pic, &Matrix, SequenceHeader, SequenceHeaderBytes,
                                                     SliceControl, SliceCount, Bitstream, BitstreamBytes,
                                                     Picture, BitstreamOffset);
}

typedef struct _PS4_UVD_DXVA_SEQUENCE_UPDATE
{
    const UCHAR *Data;
    ULONG Bytes;
} PS4_UVD_DXVA_SEQUENCE_UPDATE;

static void
Ps4UvdCommitDxvaSequence(PS4_UVD_DXVA_SEQUENCE *Sequence, const PS4_UVD_DXVA_SEQUENCE_UPDATE *Update)
{
    if (Update->Bytes)
    {
        RtlCopyMemory(Sequence->Data, Update->Data, Update->Bytes);
        Sequence->Bytes = Update->Bytes;
    }
}

static NTSTATUS
Ps4UvdTranslateDxvaH264FrameInternal(
    PS4_UVD_DXVA_SEQUENCE *Sequence,
    const void *Params, ULONG ParamsBytes,
    const void *Matrices, ULONG MatrixBytes,
    const void *SliceControl, ULONG SliceControlBytes,
    const UCHAR *Bitstream, ULONG BitstreamBytes,
    const UCHAR *SequenceHeader, ULONG SequenceHeaderBytes,
    PS4_UVD_H264_PICTURE *Picture,
    ULONG *BitstreamOffset,
    PS4_UVD_DXVA_SEQUENCE_UPDATE *Pending)
{
    if (!Sequence || !Sequence->Data || Sequence->Bytes > Sequence->Capacity ||
        !SliceControl || SliceControlBytes < sizeof(DXVA_Slice_H264_Short) || !Bitstream ||
        (SequenceHeader == NULL) != (SequenceHeaderBytes == 0))
        return STATUS_INVALID_PARAMETER;

    BOOLEAN Update = SequenceHeader != NULL;
    if (!Update)
    {
        const ULONG Start = Ps4UvdGetShortSlice(SliceControl, 0).BSNALunitDataLocation;
        if (Start >= BitstreamBytes)
            return STATUS_INVALID_PARAMETER;
        if (Start != 0)
        {
            SequenceHeader = Bitstream;
            SequenceHeaderBytes = Start;
            Update = TRUE;
        }
        else if (Sequence->Bytes != 0)
        {
            SequenceHeader = Sequence->Data;
            SequenceHeaderBytes = Sequence->Bytes;
        }
    }
    if (Update && SequenceHeaderBytes > Sequence->Capacity)
        return STATUS_BUFFER_TOO_SMALL;

    const NTSTATUS Status = Ps4UvdTranslateDxvaH264Buffers(Params, ParamsBytes, Matrices, MatrixBytes,
        SliceControl, SliceControlBytes, Bitstream, BitstreamBytes, SequenceHeader, SequenceHeaderBytes,
        Picture, BitstreamOffset);
    if (Status == STATUS_SUCCESS && Update)
    {
        Pending->Data = SequenceHeader;
        Pending->Bytes = SequenceHeaderBytes;
    }
    return Status;
}

NTSTATUS
Ps4UvdTranslateDxvaH264Frame(
    PS4_UVD_DXVA_SEQUENCE *Sequence,
    const void *Params, ULONG ParamsBytes,
    const void *Matrices, ULONG MatrixBytes,
    const void *SliceControl, ULONG SliceControlBytes,
    const UCHAR *Bitstream, ULONG BitstreamBytes,
    const UCHAR *SequenceHeader, ULONG SequenceHeaderBytes,
    PS4_UVD_H264_PICTURE *Picture,
    ULONG *BitstreamOffset)
{
    PS4_UVD_DXVA_SEQUENCE_UPDATE Update = {0};
    const NTSTATUS Status = Ps4UvdTranslateDxvaH264FrameInternal(Sequence, Params, ParamsBytes, Matrices,
        MatrixBytes, SliceControl, SliceControlBytes, Bitstream, BitstreamBytes, SequenceHeader,
        SequenceHeaderBytes, Picture, BitstreamOffset, &Update);
    if (Status == STATUS_SUCCESS)
        Ps4UvdCommitDxvaSequence(Sequence, &Update);
    return Status;
}

static NTSTATUS
Ps4UvdPrepareDxvaH264ExecuteInternal(
    PS4_UVD_DXVA_SEQUENCE *Sequence,
    const D3DDDIARG_DECODEEXECUTE *Execute,
    const PS4_UVD_DXVA_MAPPING *Mappings, ULONG MappingCount,
    const UCHAR *SequenceHeader, ULONG SequenceHeaderBytes,
    PS4_UVD_H264_PICTURE *Picture,
    const UCHAR **Vcl,
    PS4_UVD_DXVA_SEQUENCE_UPDATE *Update)
{
    enum { PicParams, Matrix, Slices, Bitstream, BufferCount };
    const UCHAR *Data[BufferCount] = {0};
    ULONG Bytes[BufferCount] = {0};
    ULONG Offset;

    if (!Execute || !Execute->hDecode || !Execute->pCompressedBuffers ||
        Execute->NumCompBuffers != BufferCount || !Mappings || MappingCount != BufferCount || !Vcl)
        return STATUS_INVALID_PARAMETER;

    for (ULONG Index = 0; Index < BufferCount; ++Index)
    {
        const DXVADDI_DECODEBUFFERDESC *Desc = &Execute->pCompressedBuffers[Index];
        const PS4_UVD_DXVA_MAPPING *Map = &Mappings[Index];
        ULONG Slot;

        if (Desc->pCipherCounter)
            return STATUS_NOT_SUPPORTED;
        if (!Desc->hBuffer || Desc->BufferIndex || Desc->ReservedBits ||
            !Map->Data || Map->Format != Desc->CompressedBufferType ||
            Desc->DataOffset > Map->Bytes || Desc->DataSize > Map->Bytes - Desc->DataOffset ||
            Desc->DataSize == 0)
            return STATUS_INVALID_PARAMETER;
        switch (Desc->CompressedBufferType)
        {
            case D3DDDIFMT_PICTUREPARAMSDATA:       Slot = PicParams; break;
            case D3DDDIFMT_INVERSEQUANTIZATIONDATA: Slot = Matrix; break;
            case D3DDDIFMT_SLICECONTROLDATA:         Slot = Slices; break;
            case D3DDDIFMT_BITSTREAMDATA:            Slot = Bitstream; break;
            default: return STATUS_NOT_SUPPORTED;
        }
        if (Data[Slot])
            return STATUS_INVALID_PARAMETER;
        Data[Slot] = Map->Data + Desc->DataOffset;
        Bytes[Slot] = Desc->DataSize;
    }

    const NTSTATUS Status = Ps4UvdTranslateDxvaH264FrameInternal(Sequence,
        Data[PicParams], Bytes[PicParams], Data[Matrix], Bytes[Matrix],
        Data[Slices], Bytes[Slices], Data[Bitstream], Bytes[Bitstream],
        SequenceHeader, SequenceHeaderBytes, Picture, &Offset, Update);
    if (Status == STATUS_SUCCESS)
        *Vcl = Data[Bitstream] + Offset;
    return Status;
}

NTSTATUS
Ps4UvdPrepareDxvaH264Execute(
    PS4_UVD_DXVA_SEQUENCE *Sequence,
    const D3DDDIARG_DECODEEXECUTE *Execute,
    const PS4_UVD_DXVA_MAPPING *Mappings, ULONG MappingCount,
    const UCHAR *SequenceHeader, ULONG SequenceHeaderBytes,
    PS4_UVD_H264_PICTURE *Picture,
    const UCHAR **Vcl)
{
    PS4_UVD_DXVA_SEQUENCE_UPDATE Update = {0};
    const NTSTATUS Status = Ps4UvdPrepareDxvaH264ExecuteInternal(Sequence, Execute, Mappings, MappingCount,
        SequenceHeader, SequenceHeaderBytes, Picture, Vcl, &Update);
    if (Status == STATUS_SUCCESS)
        Ps4UvdCommitDxvaSequence(Sequence, &Update);
    return Status;
}

static BOOLEAN
Ps4UvdDxvaNv12Fits(const PS4_UVD_NV12_MEMORY *Layout, ULONG Width, ULONG Height)
{
    if (Layout->LumaPitch < Width || Layout->ChromaPitch < Width ||
        ((Layout->LumaPitch | Layout->ChromaPitch | Layout->ChromaOffset) & 1) ||
        Layout->ChromaOffset > Layout->Bytes ||
        (ULONGLONG)Layout->LumaPitch * Height > Layout->ChromaOffset)
        return FALSE;

    const ULONGLONG ChromaBytes = (ULONGLONG)Layout->ChromaPitch * (Height / 2 - 1) + Width;
    return ChromaBytes <= Layout->Bytes - Layout->ChromaOffset;
}

static BOOLEAN
Ps4UvdDxvaMappingsOverlap(const void *Destination, SIZE_T DestinationBytes,
                         const void *Source, SIZE_T SourceBytes)
{
    const ULONG_PTR Dst = (ULONG_PTR)Destination, Src = (ULONG_PTR)Source;

    return (Dst <= Src && Src - Dst < DestinationBytes) ||
           (Src < Dst && Dst - Src < SourceBytes);
}

NTSTATUS
Ps4UvdCopyDxvaNv12(
    void *Destination, const PS4_UVD_NV12_MEMORY *DestinationLayout,
    const void *Source, const PS4_UVD_NV12_MEMORY *SourceLayout,
    ULONG Width, ULONG Height)
{
    if (!Destination || !DestinationLayout || !Source || !SourceLayout ||
        Width == 0 || Height == 0 || ((Width | Height) & 1) ||
        Width > PS4_UVD_H264_MAX_DIMENSION || Height > PS4_UVD_H264_MAX_DIMENSION ||
        !Ps4UvdDxvaNv12Fits(DestinationLayout, Width, Height) ||
        !Ps4UvdDxvaNv12Fits(SourceLayout, Width, Height))
        return STATUS_INVALID_PARAMETER;

    if (Ps4UvdDxvaMappingsOverlap(Destination, DestinationLayout->Bytes, Source, SourceLayout->Bytes))
        return STATUS_INVALID_PARAMETER;

    for (ULONG Row = 0; Row < Height; ++Row)
        RtlCopyMemory((UCHAR *)Destination + (SIZE_T)Row * DestinationLayout->LumaPitch,
                      (const UCHAR *)Source + (SIZE_T)Row * SourceLayout->LumaPitch, Width);
    for (ULONG Row = 0; Row < Height / 2; ++Row)
        RtlCopyMemory((UCHAR *)Destination + DestinationLayout->ChromaOffset +
                          (SIZE_T)Row * DestinationLayout->ChromaPitch,
                      (const UCHAR *)Source + SourceLayout->ChromaOffset +
                          (SIZE_T)Row * SourceLayout->ChromaPitch, Width);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdExecuteDxvaH264(
    const PS4KMT_UVD_DECODER *Decoder,
    PS4_UVD_DXVA_SEQUENCE *Sequence,
    const D3DDDIARG_DECODEEXECUTE *Execute,
    const PS4_UVD_DXVA_MAPPING *Mappings, ULONG MappingCount,
    const UCHAR *SequenceHeader, ULONG SequenceHeaderBytes,
    void *PackedNv12, ULONG PackedBytes,
    void *Destination, const PS4_UVD_NV12_MEMORY *DestinationLayout)
{
    PS4_UVD_H264_PICTURE Picture;
    const UCHAR *Vcl;

    if (!Decoder || !PackedNv12 || !Destination || !DestinationLayout)
        return STATUS_INVALID_PARAMETER;
    const ULONG Width = Decoder->VisibleWidth, Height = Decoder->VisibleHeight;
    const ULONG ResultBytes = Ps4UvdGetPackedNv12Bytes(Width, Height);
    if (!ResultBytes || !Ps4UvdDxvaNv12Fits(DestinationLayout, Width, Height) ||
        Ps4UvdDxvaMappingsOverlap(Destination, DestinationLayout->Bytes, PackedNv12, ResultBytes))
        return STATUS_INVALID_PARAMETER;
    if (PackedBytes < ResultBytes)
        return STATUS_BUFFER_TOO_SMALL;

    PS4_UVD_DXVA_SEQUENCE_UPDATE Update = {0};
    NTSTATUS Status = Ps4UvdPrepareDxvaH264ExecuteInternal(Sequence, Execute, Mappings, MappingCount,
                                                          SequenceHeader, SequenceHeaderBytes, &Picture, &Vcl, &Update);
    if (Status != STATUS_SUCCESS)
        return Status;
    Status = Ps4KmtUvdDecodePicture(Decoder, &Picture, Vcl, Picture.BitstreamBytes, PackedNv12, ResultBytes);
    if (Status != STATUS_SUCCESS)
        return Status;

    const PS4_UVD_NV12_MEMORY PackedLayout = {
        .Bytes = ResultBytes, .ChromaOffset = (SIZE_T)Width * Height, .LumaPitch = Width, .ChromaPitch = Width
    };
    Status = Ps4UvdCopyDxvaNv12(Destination, DestinationLayout, PackedNv12, &PackedLayout, Width, Height);
    if (Status == STATUS_SUCCESS)
        Ps4UvdCommitDxvaSequence(Sequence, &Update);
    return Status;
}
