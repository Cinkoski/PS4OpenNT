/*
 * PROJECT:     LiberNT PS4 user-mode video support
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Parse progressive H.264 Annex B access units for UVD
 */

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windows.h>
#include <ps4/ps4uvd_annexb.h>

typedef struct _H264_BITS
{
    const UCHAR *Next, *End;
    ULONG Byte, Left, Zeros;
    BOOLEAN Failed;
} H264_BITS;

static ULONG
ReadBits(H264_BITS *Bits, ULONG Count)
{
    ULONG Value = 0;

    while (Count-- && !Bits->Failed)
    {
        if (Bits->Left == 0)
        {
            if (Bits->Next == Bits->End)
            {
                Bits->Failed = TRUE;
                break;
            }
            if (Bits->Zeros == 2 && *Bits->Next <= 3)
            {
                if (*Bits->Next++ != 3 || Bits->Next == Bits->End || *Bits->Next > 3)
                {
                    Bits->Failed = TRUE;
                    break;
                }
                Bits->Zeros = 0;
            }
            Bits->Byte = *Bits->Next++;
            Bits->Zeros = Bits->Byte == 0 ? Bits->Zeros + 1 : 0;
            Bits->Left = 8;
        }
        Value = (Value << 1) | ((Bits->Byte >> --Bits->Left) & 1);
    }
    return Value;
}

static ULONG
ReadUe(H264_BITS *Bits)
{
    ULONG Zeros = 0;

    while (ReadBits(Bits, 1) == 0)
    {
        if (Bits->Failed || ++Zeros == 32)
        {
            Bits->Failed = TRUE;
            return 0;
        }
    }
    return (1U << Zeros) - 1 + ReadBits(Bits, Zeros);
}

static LONG
ReadSe(H264_BITS *Bits)
{
    ULONG Value = ReadUe(Bits);

    return (Value & 1) ? (LONG)(Value / 2 + 1) : -(LONG)(Value / 2);
}

static BOOLEAN
ReadSps(H264_BITS Bits, PS4_UVD_H264_ANNEXB_STATE *State, ULONG *SpsId)
{
    PS4_UVD_H264_PICTURE *Picture = &State->Parameters;
    ULONG FrameBits, PocType, PocBits = 0, References, WidthMb, HeightMb;
    ULONG CropLeft = 0, CropRight = 0, CropTop = 0, CropBottom = 0;

    Picture->ProfileIdc = ReadBits(&Bits, 8);
    if ((Picture->ProfileIdc != 66 && Picture->ProfileIdc != 77) || (ReadBits(&Bits, 8) & 3) != 0)
        return FALSE;
    Picture->LevelIdc = ReadBits(&Bits, 8);
    *SpsId = ReadUe(&Bits);
    FrameBits = ReadUe(&Bits);
    PocType = ReadUe(&Bits);
    if (PocType == 0)
        PocBits = ReadUe(&Bits);
    else if (PocType != 2)
        return FALSE;
    References = ReadUe(&Bits);
    if (ReadBits(&Bits, 1) != 0)
        return FALSE;
    WidthMb = ReadUe(&Bits);
    HeightMb = ReadUe(&Bits);
    if (ReadBits(&Bits, 1) != 1)
        return FALSE;
    Picture->Direct8x8Inference = ReadBits(&Bits, 1);
    if (ReadBits(&Bits, 1) != 0)
    {
        CropLeft = ReadUe(&Bits);
        CropRight = ReadUe(&Bits);
        CropTop = ReadUe(&Bits);
        CropBottom = ReadUe(&Bits);
    }
    ReadBits(&Bits, 1); /* VUI does not supply codec fields for this fixture. */
    if (Bits.Failed || *SpsId > 31 || FrameBits > 12 || PocBits > 12 || References > 16 ||
        WidthMb >= 256 || HeightMb >= 256 || CropLeft != 0 || CropTop != 0 ||
        CropRight >= (WidthMb + 1) * 8 || CropBottom >= (HeightMb + 1) * 8)
    {
        return FALSE;
    }

    Picture->CodedWidth = (WidthMb + 1) * 16;
    Picture->CodedHeight = (HeightMb + 1) * 16;
    Picture->Log2MaxFrameNumMinus4 = FrameBits;
    Picture->PocType = PocType;
    Picture->Log2MaxPocLsbMinus4 = PocBits;
    Picture->NumRefFrames = References;
    State->VisibleWidth = Picture->CodedWidth - 2 * CropRight;
    State->VisibleHeight = Picture->CodedHeight - 2 * CropBottom;
    return TRUE;
}

static BOOLEAN
ReadPps(H264_BITS Bits, PS4_UVD_H264_ANNEXB_STATE *State, ULONG SpsId)
{
    PS4_UVD_H264_PICTURE *Picture = &State->Parameters;
    ULONG Flags, WeightedBiPred, L0, L1, Redundant;
    LONG Qp, Qs, Chroma;

    State->PpsId = ReadUe(&Bits);
    if (State->PpsId > 255 || ReadUe(&Bits) != SpsId)
        return FALSE;
    Flags = ReadBits(&Bits, 1) << 8;
    Flags |= ReadBits(&Bits, 1) << 7;
    if (ReadUe(&Bits) != 0)
        return FALSE;
    L0 = ReadUe(&Bits);
    L1 = ReadUe(&Bits);
    Flags |= ReadBits(&Bits, 1) << 6;
    WeightedBiPred = ReadBits(&Bits, 2);
    Flags |= WeightedBiPred << 4;
    Qp = ReadSe(&Bits);
    Qs = ReadSe(&Bits);
    Chroma = ReadSe(&Bits);
    Flags |= ReadBits(&Bits, 1) << 3;
    Flags |= ReadBits(&Bits, 1) << 2;
    Redundant = ReadBits(&Bits, 1);
    if (ReadBits(&Bits, 1) != 1 || ReadBits(&Bits, Bits.Left) != 0 || Bits.Next != Bits.End ||
        Bits.Failed || WeightedBiPred > 2 || L0 > 15 || L1 > 15 || Redundant != 0 ||
        Qp < -26 || Qp > 25 || Qs < -26 || Qs > 25 || Chroma < -12 || Chroma > 12 ||
        (Picture->ProfileIdc == 66 && (Flags & 0x170) != 0))
    {
        return FALSE;
    }

    Picture->PpsFlags = Flags;
    Picture->InitQpMinus26 = Qp;
    Picture->ChromaQpOffset = Chroma;
    Picture->SecondChromaQpOffset = Chroma;
    State->DefaultL0Minus1 = L0;
    State->DefaultL1Minus1 = L1;
    memset(Picture->Scaling4x4, 16, sizeof(Picture->Scaling4x4));
    memset(Picture->Scaling8x8, 16, sizeof(Picture->Scaling8x8));
    return TRUE;
}

static ULONG
FindShortRef(const PS4_UVD_H264_ANNEXB_STATE *State, ULONG FrameNum)
{
    ULONG Index;

    for (Index = 0; Index < State->RefCount; ++Index)
    {
        if (State->Refs[Index].FrameNum == FrameNum)
            break;
    }
    return Index;
}

static BOOLEAN
ReadListModifications(H264_BITS *Bits, const PS4_UVD_H264_ANNEXB_STATE *State, ULONG FrameNum,
                      ULONG MaxFrameNum, ULONG Active)
{
    ULONG Available = State->RefCount, Selected = 0;

    if (ReadBits(Bits, 1) == 0)
        return !Bits->Failed && Active <= Available;
    for (ULONG Index = 0; ; ++Index)
    {
        ULONG Op = ReadUe(Bits);

        if (Op == 3)
            return !Bits->Failed && Active <= Available;
        if (Bits->Failed || Op > 1 || Index == Active)
            return FALSE;
        ULONG Difference = ReadUe(Bits);

        if (Bits->Failed || Difference >= MaxFrameNum)
            return FALSE;
        ++Difference;
        FrameNum = (Op == 0 ? FrameNum - Difference : FrameNum + Difference) & (MaxFrameNum - 1);
        ULONG Ref = FindShortRef(State, FrameNum);

        if (Ref == State->RefCount)
            return FALSE;
        /* Repeated explicit entries can grow the list beyond the number of distinct pictures. */
        if ((Selected & (1U << Ref)) != 0)
            ++Available;
        Selected |= 1U << Ref;
    }
}

static BOOLEAN
ReadWeight(H264_BITS *Bits)
{
    LONG Weight = ReadSe(Bits);
    LONG Offset = ReadSe(Bits);

    return !Bits->Failed && Weight >= -128 && Weight <= 127 && Offset >= -128 && Offset <= 127;
}

static BOOLEAN
ReadWeightTable(H264_BITS *Bits, ULONG Active)
{
    if (ReadUe(Bits) > 7 || ReadUe(Bits) > 7)
        return FALSE;
    for (ULONG Index = 0; Index < Active; ++Index)
    {
        if (ReadBits(Bits, 1) != 0 && !ReadWeight(Bits))
            return FALSE;
        if (ReadBits(Bits, 1) != 0 && (!ReadWeight(Bits) || !ReadWeight(Bits)))
            return FALSE;
    }
    return !Bits->Failed;
}

static BOOLEAN
UpdateReferences(H264_BITS *Bits, PS4_UVD_H264_ANNEXB_STATE *State, const PS4_UVD_H264_PICTURE *Picture,
                 BOOLEAN Idr, ULONG MaxFrameNum, ULONG PocLsb)
{
    if (Idr)
    {
        ReadBits(Bits, 1); /* no_output_of_prior_pics_flag */
        if (ReadBits(Bits, 1) != 0)
            return FALSE;
        State->RefCount = 0;
    }
    else if (ReadBits(Bits, 1) != 0)
    {
        for (ULONG Op; (Op = ReadUe(Bits)) != 0;)
        {
            if (Op != 1)
                return FALSE;
            ULONG Difference = ReadUe(Bits);

            if (Bits->Failed || Difference >= MaxFrameNum)
                return FALSE;
            ULONG FrameNum = (Picture->FrameNum - Difference - 1) & (MaxFrameNum - 1);
            ULONG Index = FindShortRef(State, FrameNum);

            if (Index == State->RefCount)
                return FALSE;
            --State->RefCount;
            memmove(State->Refs + Index, State->Refs + Index + 1,
                    (State->RefCount - Index) * sizeof(State->Refs[0]));
        }
    }
    else if (State->RefCount == Picture->NumRefFrames)
        --State->RefCount;

    if (Bits->Failed || (!Idr && (State->RefCount >= Picture->NumRefFrames ||
                                 FindShortRef(State, Picture->FrameNum) != State->RefCount)))
    {
        return FALSE;
    }
    if (Picture->NumRefFrames != 0)
    {
        memmove(State->Refs + 1, State->Refs, State->RefCount * sizeof(State->Refs[0]));
        State->Refs[0] = (PS4_UVD_H264_REFERENCE){Picture->FrameNum, Picture->Poc[0]};
        ++State->RefCount;
    }
    State->PrevRefFrameNum = Picture->FrameNum;
    State->PrevRefPocLsb = PocLsb;
    State->PrevRefPoc = Picture->Poc[0];
    return TRUE;
}

static BOOLEAN
ReadSlice(H264_BITS Bits, PS4_UVD_H264_ANNEXB_STATE *State, BOOLEAN Idr, BOOLEAN Reference,
          PS4_UVD_H264_PICTURE *Picture)
{
    ULONG SliceType, PocLsb = 0, L0 = 0, L1 = 0;
    ULONG MaxFrameNum = 1U << (4 + Picture->Log2MaxFrameNumMinus4);
    LONG SliceQpDelta;

    if (ReadUe(&Bits) != 0)
        return FALSE;
    SliceType = ReadUe(&Bits);
    if (SliceType > 9 || ReadUe(&Bits) != State->PpsId)
        return FALSE;
    SliceType %= 5;
    Picture->FrameNum = ReadBits(&Bits, 4 + Picture->Log2MaxFrameNumMinus4);
    if (Idr)
    {
        if (SliceType != 2 || Picture->FrameNum != 0 || ReadUe(&Bits) > 65535)
            return FALSE;
    }
    else
    {
        ULONG NextRefFrameNum = (State->PrevRefFrameNum + 1) & (MaxFrameNum - 1);

        if (SliceType > 1 || (SliceType == 1 && Picture->ProfileIdc == 66) || Picture->PocType != 0 ||
            State->RefCount == 0 || (Picture->FrameNum != NextRefFrameNum &&
                                     (Reference || Picture->FrameNum != State->PrevRefFrameNum)))
        {
            return FALSE;
        }
    }

    if (Picture->PocType == 0)
    {
        ULONG PocBits = 4 + Picture->Log2MaxPocLsbMinus4;

        PocLsb = ReadBits(&Bits, PocBits);
        if ((Idr && PocLsb != 0) || ((Picture->PpsFlags & 0x80) != 0 && ReadSe(&Bits) != 0))
            return FALSE;
        if (!Idr)
        {
            LONG MaxPocLsb = 1U << PocBits;
            LONG Delta = (LONG)PocLsb - (LONG)State->PrevRefPocLsb;

            if (Delta <= -MaxPocLsb / 2)
                Delta += MaxPocLsb;
            else if (Delta > MaxPocLsb / 2)
                Delta -= MaxPocLsb;
            LONGLONG Poc = (LONGLONG)State->PrevRefPoc + Delta;

            if (Poc < -2147483648LL || Poc > 2147483647LL)
                return FALSE;
            Picture->Poc[0] = Picture->Poc[1] = (LONG)Poc;
        }
    }

    if (!Idr)
    {
        BOOLEAN B = SliceType == 1;

        if (B && (Picture->PpsFlags & 0x30) == 0x10)
            return FALSE;
        if (B)
            ReadBits(&Bits, 1); /* direct_spatial_mv_pred_flag */
        L0 = State->DefaultL0Minus1;
        L1 = B ? State->DefaultL1Minus1 : 0;
        if (ReadBits(&Bits, 1) != 0)
        {
            L0 = ReadUe(&Bits);
            if (B)
                L1 = ReadUe(&Bits);
        }
        if (L0 > 15 || L1 > 15 ||
            !ReadListModifications(&Bits, State, Picture->FrameNum, MaxFrameNum, L0 + 1) ||
            (B && !ReadListModifications(&Bits, State, Picture->FrameNum, MaxFrameNum, L1 + 1)))
        {
            return FALSE;
        }
        if (!B && (Picture->PpsFlags & 0x40) != 0 && !ReadWeightTable(&Bits, L0 + 1))
            return FALSE;
        Picture->NumRefIdxL0Minus1 = L0;
        Picture->NumRefIdxL1Minus1 = L1;
        /* The current picture still sees references that its marking will remove. */
        for (ULONG Index = 0; Index < State->RefCount; ++Index)
        {
            Picture->RefFrameNum[Index] = State->Refs[Index].FrameNum;
            Picture->RefPoc[Index][0] = Picture->RefPoc[Index][1] = State->Refs[Index].Poc;
        }
    }
    if (Reference && !UpdateReferences(&Bits, State, Picture, Idr, MaxFrameNum, PocLsb))
        return FALSE;
    if (!Idr && (Picture->PpsFlags & 0x100) != 0 && ReadUe(&Bits) > 2)
        return FALSE;
    SliceQpDelta = ReadSe(&Bits);
    if (SliceQpDelta < -26 - Picture->InitQpMinus26 || SliceQpDelta > 25 - Picture->InitQpMinus26)
        return FALSE;
    if (Picture->PpsFlags & 8)
    {
        ULONG Deblock = ReadUe(&Bits);

        if (Deblock > 2)
            return FALSE;
        if (Deblock != 1)
        {
            LONG Alpha = ReadSe(&Bits);
            LONG Beta = ReadSe(&Bits);

            if (Alpha < -6 || Alpha > 6 || Beta < -6 || Beta > 6)
                return FALSE;
        }
    }
    return !Bits.Failed && (Bits.Left != 0 || Bits.Next != Bits.End);
}

static SIZE_T
FindStart(const UCHAR *Data, SIZE_T Bytes, SIZE_T Offset)
{
    while (Bytes - Offset >= 3)
    {
        if (Data[Offset] == 0 && Data[Offset + 1] == 0 && Data[Offset + 2] == 1)
            return Offset;
        ++Offset;
    }
    return Bytes;
}

BOOLEAN
Ps4UvdReadH264AccessUnit(PS4_UVD_H264_ANNEXB_STATE *State, const UCHAR *AccessUnit, SIZE_T Bytes,
                         PS4_UVD_H264_ACCESS_UNIT *Picture)
{
    ULONG SpsId = 0xFFFFFFFFUL;
    BOOLEAN HasPps = FALSE;
    SIZE_T Start, End;

    if (State == NULL || AccessUnit == NULL || Picture == NULL ||
        Bytes < 4 || Bytes > 0xFFFFFFFFULL)
        return FALSE;
    Start = FindStart(AccessUnit, Bytes, 0);
    if (Start > 1 || (Start == 1 && AccessUnit[0] != 0))
        return FALSE;

    /* Do not commit parameter or reference changes from a rejected access unit. */
    PS4_UVD_H264_ANNEXB_STATE Next = *State;

    for (; Start < Bytes; Start = End)
    {
        SIZE_T Header = Start + 3, PayloadEnd;
        UCHAR Nal;

        if (Header == Bytes)
            return FALSE;
        Nal = AccessUnit[Header];
        End = FindStart(AccessUnit, Bytes, Header + 1);
        PayloadEnd = End;
        while (PayloadEnd > Header + 1 && AccessUnit[PayloadEnd - 1] == 0)
            --PayloadEnd;
        if ((Nal & 0x80) != 0 || PayloadEnd == Header + 1)
            return FALSE;

        H264_BITS Bits = {.Next = AccessUnit + Header + 1, .End = AccessUnit + PayloadEnd};
        switch (Nal & 0x1F)
        {
            case 7:
                if (SpsId != 0xFFFFFFFFUL || !ReadSps(Bits, &Next, &SpsId))
                    return FALSE;
                break;
            case 8:
                if (SpsId == 0xFFFFFFFFUL || HasPps || !ReadPps(Bits, &Next, SpsId))
                    return FALSE;
                HasPps = TRUE;
                break;
            case 5:
            case 1:
            {
                BOOLEAN Idr = (Nal & 0x1F) == 5, Reference = (Nal & 0x60) != 0;
                PS4_UVD_H264_ACCESS_UNIT Result =
                {
                    .Picture = Next.Parameters,
                    .VisibleWidth = Next.VisibleWidth,
                    .VisibleHeight = Next.VisibleHeight
                };

                if ((!Next.Ready && !HasPps) ||
                    (SpsId != 0xFFFFFFFFUL && (!HasPps || !Idr)) || (Idr && !Reference) ||
                    !ReadSlice(Bits, &Next, Idr, Reference, &Result.Picture))
                {
                    return FALSE;
                }
                if (Start != 0 && AccessUnit[Start - 1] == 0)
                    --Start;
                Result.SliceAnnexB = AccessUnit + Start;
                Result.Picture.BitstreamBytes = Bytes - Start;
                if (Result.Picture.BitstreamBytes == 0 ||
                    Result.Picture.BitstreamBytes > PS4_UVD_H264_MAX_TRANSFER_BYTES ||
                    Result.Picture.BitstreamBytes < 4 ||
                    Result.SliceAnnexB[0] != 0 || Result.SliceAnnexB[1] != 0 ||
                    (Result.SliceAnnexB[2] != 1 &&
                     (Result.SliceAnnexB[2] != 0 ||
                      Result.SliceAnnexB[3] != 1)))
                    return FALSE;
                Next.Ready = TRUE;
                *State = Next;
                *Picture = Result;
                return TRUE;
            }
            case 6:
            case 9:
                break;
            default:
                return FALSE;
        }
    }
    return FALSE;
}
