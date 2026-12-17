/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     See COPYING in the top-level directory
 * PURPOSE:     Validate Liverpool VCE SPS crop/timing repair
 */

#include "ps4_vce_sps.h"
#include <ps4/ps4vce_h264.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #condition); \
        return EXIT_FAILURE; \
    } \
} while (0)
#define VERIFY(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

typedef struct
{
    const UCHAR *Next, *End;
    ULONG Byte, Left, Position;
} TEST_BITS;

static ULONG
ReadBits(TEST_BITS *Bits, ULONG Count)
{
    ULONG Value = 0;
    while (Count--)
    {
        if (!Bits->Left)
        {
            VERIFY(Bits->Next < Bits->End);
            Bits->Byte = *Bits->Next++;
            Bits->Left = 8;
        }
        Value = (Value << 1) | ((Bits->Byte >> --Bits->Left) & 1);
        ++Bits->Position;
    }
    return Value;
}

static ULONG
ReadUe(TEST_BITS *Bits)
{
    ULONG Zeroes = 0;
    while (ReadBits(Bits, 1) == 0)
        ++Zeroes;
    return (1U << Zeroes) - 1 + ReadBits(Bits, Zeroes);
}

static void
CheckSpsCrop(const UCHAR *AnnexB, SIZE_T Bytes)
{
    UCHAR Rbsp[512];
    SIZE_T Header = AnnexB[2] == 1 ? 3 : 4, Out = 0, Zeroes = 0;
    TEST_BITS Bits;
    ULONG PocType, FrameOnly, Crop, Left, Right, Top, Bottom;

    VERIFY(Header < Bytes && (AnnexB[Header] & 0x1F) == 7);
    for (SIZE_T Index = Header + 1; Index < Bytes && Out < sizeof(Rbsp); ++Index)
    {
        if (Zeroes == 2 && AnnexB[Index] == 3)
        {
            Zeroes = 0;
            continue;
        }
        Rbsp[Out++] = AnnexB[Index];
        Zeroes = AnnexB[Index] == 0 ? Zeroes + 1 : 0;
    }
    Bits = (TEST_BITS){.Next = Rbsp, .End = Rbsp + Out};
    ReadBits(&Bits, 24);
    ReadUe(&Bits);
    ReadUe(&Bits);
    PocType = ReadUe(&Bits);
    if (PocType == 0)
        ReadUe(&Bits);
    ReadUe(&Bits);
    ReadBits(&Bits, 1);
    VERIFY((ReadUe(&Bits) + 1) * 16 == 320);
    VERIFY((ReadUe(&Bits) + 1) * 16 == 192);
    FrameOnly = ReadBits(&Bits, 1);
    VERIFY(FrameOnly);
    ReadBits(&Bits, 1);
    Crop = ReadBits(&Bits, 1);
    VERIFY(Crop);
    Left = ReadUe(&Bits);
    Right = ReadUe(&Bits);
    Top = ReadUe(&Bits);
    Bottom = ReadUe(&Bits);
    VERIFY(Left == 0 && Right == 1 && Top == 0 && Bottom == 6);
}

int
main(void)
{
    static const UCHAR Sps[] =
    {
        0x67, 0x4D, 0x40, 0x0D, 0xEC, 0xA0, 0xA0, 0xCF,
        0xCF, 0x08, 0x00, 0x00, 0x03, 0x00, 0x08, 0x00,
        0x00, 0x03, 0x01, 0xE0, 0x78, 0xA1, 0x4C, 0xB0
    };
    static const UCHAR Slice[] =
    {
        0x00, 0x00, 0x01, 0x65, 0xAA, 0xBB
    };
    UCHAR Stream[512] = {0};
    ULONG Bytes, Capacity;

    Stream[0] = Stream[1] = Stream[2] = 0;
    Stream[3] = 1;
    memcpy(Stream + 4, Sps, sizeof(Sps));
    memcpy(Stream + 4 + sizeof(Sps), Slice, sizeof(Slice));
    Bytes = 4 + sizeof(Sps) + sizeof(Slice);
    CHECK(Ps4VcePatchLiverpoolSps(Stream, Bytes, sizeof(Stream), 320, 192, 318, 180,
                                  30, 1, PS4_VCE_H264_PROFILE_MAIN, &Bytes) ==
          STATUS_SUCCESS);
    CHECK(Bytes > sizeof(Slice) && Stream[0] == 0 && Stream[1] == 0 &&
          Stream[3] == 1 && Stream[4] == 0x67);
    CheckSpsCrop(Stream, Bytes);
    CHECK(memcmp(Stream + Bytes - sizeof(Slice), Slice, sizeof(Slice)) == 0);

    Stream[0] = Stream[1] = Stream[2] = 0;
    Stream[3] = 1;
    memcpy(Stream + 4, Sps, sizeof(Sps));
    Bytes = 4 + sizeof(Sps);
    CHECK(Ps4VcePatchLiverpoolSps(Stream, Bytes, sizeof(Stream), 320, 192, 320, 180,
                                  30000, 1001, PS4_VCE_H264_PROFILE_HIGH,
                                  &Bytes) == STATUS_NOT_SUPPORTED);

    Capacity = Bytes - 1;
    CHECK(Ps4VcePatchLiverpoolSps(Stream, Bytes, Capacity, 320, 192, 320, 180,
                                  30, 1, PS4_VCE_H264_PROFILE_MAIN, &Bytes) ==
          STATUS_INVALID_PARAMETER);
    Stream[4] = 0x68;
    CHECK(Ps4VcePatchLiverpoolSps(Stream, 28, sizeof(Stream), 320, 192, 320, 180,
                                  30, 1, PS4_VCE_H264_PROFILE_MAIN, &Bytes) ==
          STATUS_SUCCESS);
    Stream[4] = 0x67;
    CHECK(Ps4VcePatchLiverpoolSps(Stream, 28, sizeof(Stream), 336, 192, 320, 180,
                                  30, 1, PS4_VCE_H264_PROFILE_MAIN, &Bytes) ==
          STATUS_INVALID_PARAMETER);
    return EXIT_SUCCESS;
}
