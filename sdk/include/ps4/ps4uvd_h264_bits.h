/*
 * PROJECT:     LiberNT PS4 graphics
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bounded AVC RBSP reads shared by the translator and miniport
 */

#pragma once

typedef struct _PS4_UVD_H264_BITS
{
    const UCHAR *Cursor, *End;
    ULONG Byte, BitsLeft, ZeroBytes;
} PS4_UVD_H264_BITS;

static inline BOOLEAN
Ps4UvdReadH264Bits(PS4_UVD_H264_BITS *Bits, ULONG Count, ULONG *Value)
{
    *Value = 0;
    while (Count-- != 0)
    {
        if (Bits->BitsLeft == 0)
        {
            if (Bits->Cursor == Bits->End)
                return FALSE;
            if (Bits->ZeroBytes == 2 && *Bits->Cursor <= 3)
            {
                if (*Bits->Cursor++ != 3 || Bits->Cursor == Bits->End || *Bits->Cursor > 3)
                    return FALSE;
                Bits->ZeroBytes = 0;
            }
            Bits->Byte = *Bits->Cursor++;
            Bits->BitsLeft = 8;
            Bits->ZeroBytes = Bits->Byte == 0 ? Bits->ZeroBytes + 1 : 0;
        }
        *Value = (*Value << 1) | ((Bits->Byte >> --Bits->BitsLeft) & 1);
    }
    return TRUE;
}

static inline BOOLEAN
Ps4UvdReadH264Ue(PS4_UVD_H264_BITS *Bits, ULONG *Value)
{
    ULONG LeadingZeroes = 0, Bit, Suffix;

    do
    {
        if (LeadingZeroes > 16 || !Ps4UvdReadH264Bits(Bits, 1, &Bit))
            return FALSE;
        if (Bit == 0)
            ++LeadingZeroes;
    } while (Bit == 0);

    if (!Ps4UvdReadH264Bits(Bits, LeadingZeroes, &Suffix))
        return FALSE;
    *Value = (1UL << LeadingZeroes) - 1 + Suffix;
    return TRUE;
}
