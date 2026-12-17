/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Correct Liverpool VCE H.264 SPS framing and crop metadata
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4_vce_sps.h"

#include <ps4/ps4vce_h264.h>

typedef struct _PS4_VCE_BITS
{
    UCHAR Data[512];
    ULONG Count;
    ULONG Position;
    BOOLEAN Error;
} PS4_VCE_BITS;

static ULONG
Ps4VceGetBits(PS4_VCE_BITS *Bits, ULONG Count)
{
    ULONG Result = 0;
    if (Count > 32 || Bits->Position > Bits->Count ||
        Count > Bits->Count - Bits->Position)
    {
        Bits->Error = TRUE;
        return 0;
    }
    while (Count--)
    {
        Result = (Result << 1) |
            ((Bits->Data[Bits->Position / 8] >> (7 - Bits->Position % 8)) & 1);
        ++Bits->Position;
    }
    return Result;
}

static VOID
Ps4VcePutBits(PS4_VCE_BITS *Bits, ULONG Value, ULONG Count)
{
    if (Count > 32 || Bits->Count > sizeof(Bits->Data) * 8 ||
        Count > sizeof(Bits->Data) * 8 - Bits->Count)
    {
        Bits->Error = TRUE;
        return;
    }
    while (Count)
    {
        --Count;
        const ULONG Bit = (Value >> Count) & 1;
        Bits->Data[Bits->Count / 8] |=
            (UCHAR)(Bit << (7 - Bits->Count % 8));
        ++Bits->Count;
    }
}

static ULONG
Ps4VceGetUe(PS4_VCE_BITS *Bits)
{
    ULONG Zeroes = 0;
    while (!Bits->Error && Ps4VceGetBits(Bits, 1) == 0)
    {
        if (++Zeroes > 30)
        {
            Bits->Error = TRUE;
            return 0;
        }
    }
    return ((1UL << Zeroes) - 1) + Ps4VceGetBits(Bits, Zeroes);
}

static VOID
Ps4VcePutUe(PS4_VCE_BITS *Bits, ULONG Value)
{
    ULONG Code, Count = 0;
    if (Value >= 0x7FFFFFFFUL)
    {
        Bits->Error = TRUE;
        return;
    }
    Code = Value + 1;
    for (ULONG Shift = Code; Shift != 0; Shift >>= 1)
        ++Count;
    Ps4VcePutBits(Bits, 0, Count - 1);
    Ps4VcePutBits(Bits, Code, Count);
}

static ULONG
Ps4VceFindStart(const UCHAR *Data, ULONG Bytes, ULONG Offset)
{
    while (Offset <= Bytes - 3)
    {
        if (Data[Offset] == 0 && Data[Offset + 1] == 0 &&
            (Data[Offset + 2] == 1 ||
             (Offset <= Bytes - 4 && Data[Offset + 2] == 0 && Data[Offset + 3] == 1)))
            return Offset;
        ++Offset;
    }
    return Bytes;
}

static NTSTATUS
Ps4VcePatchSpsNal(
    const UCHAR *Source,
    ULONG Bytes,
    UCHAR *Output,
    ULONG Capacity,
    ULONG CodedWidth,
    ULONG CodedHeight,
    ULONG VisibleWidth,
    ULONG VisibleHeight,
    ULONG FrameRateNumerator,
    ULONG FrameRateDenominator,
    ULONG RequestedProfile,
    PULONG PatchedBytes)
{
    PS4_VCE_BITS Input = {0}, Result = {0};
    ULONG OutputOffset = 0, Zeroes = 0;
    ULONG Profile, PocType, FrameOnly, NativeWidth, NativeHeight;
    ULONG PrefixBits, CroppedWidth, CroppedHeight;

    *PatchedBytes = 0;
    if (Bytes < 5 || Bytes > sizeof(Input.Data) ||
        (Source[0] & 0x1F) != 7 || !FrameRateNumerator || !FrameRateDenominator ||
        RequestedProfile > 255 || Output == NULL ||
        CodedWidth == 0 || CodedHeight == 0 ||
        ((CodedWidth | CodedHeight) & 15) != 0 ||
        VisibleWidth == 0 || VisibleHeight == 0 ||
        VisibleWidth > CodedWidth || VisibleHeight > CodedHeight ||
        ((VisibleWidth | VisibleHeight) & 1) != 0 ||
        CodedWidth - VisibleWidth >= 16 ||
        CodedHeight - VisibleHeight >= 16)
        return STATUS_INVALID_PARAMETER;
    for (ULONG Index = 1; Index < Bytes; ++Index)
    {
        if (Zeroes == 2 && Source[Index] == 3)
        {
            Zeroes = 0;
            continue;
        }
        if (OutputOffset >= sizeof(Input.Data))
            return STATUS_BUFFER_TOO_SMALL;
        Input.Data[OutputOffset++] = Source[Index];
        Zeroes = Source[Index] == 0 ? Zeroes + 1 : 0;
    }
    Input.Count = OutputOffset * 8;

    Profile = Ps4VceGetBits(&Input, 8);
    if (Profile != PS4_VCE_H264_PROFILE_BASELINE &&
        Profile != PS4_VCE_H264_PROFILE_MAIN)
        return STATUS_NOT_SUPPORTED;
    if (RequestedProfile == PS4_VCE_H264_PROFILE_HIGH)
        return STATUS_NOT_SUPPORTED;
    if (RequestedProfile != Profile)
        return STATUS_INVALID_PARAMETER;
    Ps4VceGetBits(&Input, 16);
    Ps4VceGetUe(&Input);
    Ps4VceGetUe(&Input);
    PocType = Ps4VceGetUe(&Input);
    if (PocType == 0)
        Ps4VceGetUe(&Input);
    else if (PocType != 2)
        return STATUS_NOT_SUPPORTED;
    Ps4VceGetUe(&Input);
    Ps4VceGetBits(&Input, 1);
    NativeWidth = (Ps4VceGetUe(&Input) + 1) * 16;
    NativeHeight = (Ps4VceGetUe(&Input) + 1) * 16;
    FrameOnly = Ps4VceGetBits(&Input, 1);
    if (Input.Error || !FrameOnly ||
        NativeWidth != CodedWidth || NativeHeight != CodedHeight)
        return STATUS_INVALID_PARAMETER;
    Ps4VceGetBits(&Input, 1); /* direct_8x8_inference_flag */
    if (Input.Error)
        return STATUS_INVALID_PARAMETER;
    PrefixBits = Input.Position;

    for (ULONG Index = 0; Index < PrefixBits; ++Index)
    {
        Ps4VcePutBits(&Result,
            (Input.Data[Index / 8] >> (7 - Index % 8)) & 1, 1);
    }
    Result.Data[0] = (UCHAR)RequestedProfile;
    if (Profile == PS4_VCE_H264_PROFILE_BASELINE)
        Result.Data[1] |= 0x40;

    CroppedWidth = (CodedWidth - VisibleWidth) / 2;
    CroppedHeight = (CodedHeight - VisibleHeight) / 2;
    Ps4VcePutBits(&Result, CroppedWidth != 0 || CroppedHeight != 0, 1);
    if (CroppedWidth || CroppedHeight)
    {
        Ps4VcePutUe(&Result, 0);
        Ps4VcePutUe(&Result, CroppedWidth);
        Ps4VcePutUe(&Result, 0);
        Ps4VcePutUe(&Result, CroppedHeight);
    }
    Ps4VcePutBits(&Result, 1, 1);
    Ps4VcePutBits(&Result, 1, 8);
    Ps4VcePutBits(&Result, 0, 1);
    Ps4VcePutBits(&Result, 1, 1);
    Ps4VcePutBits(&Result, 5, 3);
    Ps4VcePutBits(&Result, 0, 1);
    Ps4VcePutBits(&Result, 1, 1);
    Ps4VcePutBits(&Result, 2, 8);
    Ps4VcePutBits(&Result, 2, 8);
    Ps4VcePutBits(&Result, 2, 8);
    Ps4VcePutBits(&Result, 0, 1);
    Ps4VcePutBits(&Result, 1, 1);
    Ps4VcePutBits(&Result, FrameRateDenominator, 32);
    Ps4VcePutBits(&Result, FrameRateNumerator * 2, 32);
    Ps4VcePutBits(&Result, 1, 1);
    Ps4VcePutBits(&Result, 0, 1);
    Ps4VcePutBits(&Result, 0, 1);
    Ps4VcePutBits(&Result, 0, 1);
    Ps4VcePutBits(&Result, 1, 1);
    Ps4VcePutBits(&Result, 1, 1);
    Ps4VcePutUe(&Result, 2);
    Ps4VcePutUe(&Result, 1);
    Ps4VcePutUe(&Result, 14);
    Ps4VcePutUe(&Result, 14);
    Ps4VcePutUe(&Result, 0);
    Ps4VcePutUe(&Result, 1);
    Ps4VcePutBits(&Result, 1, 1);
    while (Result.Count % 8)
        Ps4VcePutBits(&Result, 0, 1);
    if (Result.Error || Capacity < 2)
        return STATUS_INVALID_PARAMETER;

    Output[0] = Source[0];
    OutputOffset = 1;
    Zeroes = 0;
    for (ULONG Index = 0; Index < Result.Count / 8; ++Index)
    {
        const UCHAR Value = Result.Data[Index];
        if (Zeroes == 2 && Value <= 3)
        {
            if (OutputOffset >= Capacity)
                return STATUS_BUFFER_TOO_SMALL;
            Output[OutputOffset++] = 3;
            Zeroes = 0;
        }
        if (OutputOffset >= Capacity)
            return STATUS_BUFFER_TOO_SMALL;
        Output[OutputOffset++] = Value;
        Zeroes = Value == 0 ? Zeroes + 1 : 0;
    }
    *PatchedBytes = OutputOffset;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4VcePatchLiverpoolSps(
    _Inout_updates_bytes_(Capacity) UCHAR *Bitstream,
    _In_ ULONG Bytes,
    _In_ ULONG Capacity,
    _In_ ULONG CodedWidth,
    _In_ ULONG CodedHeight,
    _In_ ULONG VisibleWidth,
    _In_ ULONG VisibleHeight,
    _In_ ULONG FrameRateNumerator,
    _In_ ULONG FrameRateDenominator,
    _In_ ULONG RequestedProfile,
    _Out_ ULONG *PatchedBytes)
{
    UCHAR Patched[512];
    ULONG Position = 0;

    if (Bitstream == NULL || PatchedBytes == NULL || Bytes == 0 || Bytes > Capacity)
        return STATUS_INVALID_PARAMETER;
    *PatchedBytes = Bytes;
    while (Position < Bytes)
    {
        ULONG Start = Ps4VceFindStart(Bitstream, Bytes, Position);
        ULONG Header, Next, Type;
        ULONG Length, NewLength;
        if (Start == Bytes)
            break;
        Header = Start + (Bitstream[Start + 2] == 1 ? 3 : 4);
        if (Header >= Bytes)
            return STATUS_IO_DEVICE_ERROR;
        Type = Bitstream[Header] & 0x1F;
        Next = Ps4VceFindStart(Bitstream, Bytes, Header + 1);
        if (Next == Bytes)
        {
            while (Next > Header + 1 && Bitstream[Next - 1] == 0)
                --Next;
        }
        Length = Next - Header;
        if (Type == 7)
        {
            NTSTATUS Status = Ps4VcePatchSpsNal(
                Bitstream + Header, Length, Patched, sizeof(Patched),
                CodedWidth, CodedHeight, VisibleWidth, VisibleHeight,
                FrameRateNumerator, FrameRateDenominator,
                RequestedProfile, &NewLength);
            if (!NT_SUCCESS(Status))
                return Status;
            if (NewLength > Capacity - (Bytes - Length))
                return STATUS_BUFFER_TOO_SMALL;
            RtlMoveMemory(Bitstream + Header + NewLength,
                          Bitstream + Next,
                          Bytes - Next);
            RtlCopyMemory(Bitstream + Header, Patched, NewLength);
            Bytes = Bytes - Length + NewLength;
            Next = Header + NewLength;
        }
        Position = Next;
    }
    *PatchedBytes = Bytes;
    return STATUS_SUCCESS;
}
