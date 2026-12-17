/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Firmware SHA-256 helper
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#ifndef UNIT_TEST
#include <ntddk.h>
#endif
#include "ps4_fw_hash.h"

#define PS4_SHA256_ROTR(Value, Count) (((Value) >> (Count)) | ((Value) << (32 - (Count))))

static const ULONG Ps4Sha256Constants[64] =
{
    0x428A2F98UL, 0x71374491UL, 0xB5C0FBCFUL, 0xE9B5DBA5UL,
    0x3956C25BUL, 0x59F111F1UL, 0x923F82A4UL, 0xAB1C5ED5UL,
    0xD807AA98UL, 0x12835B01UL, 0x243185BEUL, 0x550C7DC3UL,
    0x72BE5D74UL, 0x80DEB1FEUL, 0x9BDC06A7UL, 0xC19BF174UL,
    0xE49B69C1UL, 0xEFBE4786UL, 0x0FC19DC6UL, 0x240CA1CCUL,
    0x2DE92C6FUL, 0x4A7484AAUL, 0x5CB0A9DCUL, 0x76F988DAUL,
    0x983E5152UL, 0xA831C66DUL, 0xB00327C8UL, 0xBF597FC7UL,
    0xC6E00BF3UL, 0xD5A79147UL, 0x06CA6351UL, 0x14292967UL,
    0x27B70A85UL, 0x2E1B2138UL, 0x4D2C6DFCUL, 0x53380D13UL,
    0x650A7354UL, 0x766A0ABBUL, 0x81C2C92EUL, 0x92722C85UL,
    0xA2BFE8A1UL, 0xA81A664BUL, 0xC24B8B70UL, 0xC76C51A3UL,
    0xD192E819UL, 0xD6990624UL, 0xF40E3585UL, 0x106AA070UL,
    0x19A4C116UL, 0x1E376C08UL, 0x2748774CUL, 0x34B0BCB5UL,
    0x391C0CB3UL, 0x4ED8AA4AUL, 0x5B9CCA4FUL, 0x682E6FF3UL,
    0x748F82EEUL, 0x78A5636FUL, 0x84C87814UL, 0x8CC70208UL,
    0x90BEFFFAUL, 0xA4506CEBUL, 0xBEF9A3F7UL, 0xC67178F2UL
};

static ULONG
Ps4Sha256ReadBe32(const UCHAR *Data)
{
    return ((ULONG)Data[0] << 24) |
           ((ULONG)Data[1] << 16) |
           ((ULONG)Data[2] << 8) |
           (ULONG)Data[3];
}

static VOID
Ps4Sha256WriteBe32(UCHAR *Data, ULONG Value)
{
    Data[0] = (UCHAR)(Value >> 24);
    Data[1] = (UCHAR)(Value >> 16);
    Data[2] = (UCHAR)(Value >> 8);
    Data[3] = (UCHAR)Value;
}

static VOID
Ps4Sha256Compress(ULONG State[8], const UCHAR Block[64])
{
    ULONG Words[64];
    ULONG A, B, C, D, E, F, G, H;

    for (ULONG Index = 0; Index < 16; ++Index)
        Words[Index] = Ps4Sha256ReadBe32(Block + Index * 4);
    for (ULONG Index = 16; Index < 64; ++Index)
    {
        const ULONG X = Words[Index - 15];
        const ULONG Y = Words[Index - 2];
        const ULONG S0 = PS4_SHA256_ROTR(X, 7) ^ PS4_SHA256_ROTR(X, 18) ^ (X >> 3);
        const ULONG S1 = PS4_SHA256_ROTR(Y, 17) ^ PS4_SHA256_ROTR(Y, 19) ^ (Y >> 10);
        Words[Index] = Words[Index - 16] + S0 + Words[Index - 7] + S1;
    }

    A = State[0];
    B = State[1];
    C = State[2];
    D = State[3];
    E = State[4];
    F = State[5];
    G = State[6];
    H = State[7];
    for (ULONG Index = 0; Index < 64; ++Index)
    {
        const ULONG S1 = PS4_SHA256_ROTR(E, 6) ^ PS4_SHA256_ROTR(E, 11) ^ PS4_SHA256_ROTR(E, 25);
        const ULONG Choose = (E & F) ^ ((~E) & G);
        const ULONG T1 = H + S1 + Choose + Ps4Sha256Constants[Index] + Words[Index];
        const ULONG S0 = PS4_SHA256_ROTR(A, 2) ^ PS4_SHA256_ROTR(A, 13) ^ PS4_SHA256_ROTR(A, 22);
        const ULONG Majority = (A & B) ^ (A & C) ^ (B & C);
        const ULONG T2 = S0 + Majority;

        H = G;
        G = F;
        F = E;
        E = D + T1;
        D = C;
        C = B;
        B = A;
        A = T1 + T2;
    }

    State[0] += A;
    State[1] += B;
    State[2] += C;
    State[3] += D;
    State[4] += E;
    State[5] += F;
    State[6] += G;
    State[7] += H;
}

VOID
Ps4FwSha256(
    _In_reads_bytes_(Bytes) const UCHAR *Data,
    _In_ SIZE_T Bytes,
    _Out_writes_all_(PS4_FW_SHA256_BYTES) UCHAR Digest[PS4_FW_SHA256_BYTES])
{
    ULONG State[8] =
    {
        0x6A09E667UL, 0xBB67AE85UL, 0x3C6EF372UL, 0xA54FF53AUL,
        0x510E527FUL, 0x9B05688CUL, 0x1F83D9ABUL, 0x5BE0CD19UL
    };
    UCHAR Tail[128] = {0};
    const ULONGLONG BitLength = (ULONGLONG)Bytes * 8ULL;
    SIZE_T Whole = Bytes / 64 * 64;
    SIZE_T Remaining = Bytes - Whole;
    SIZE_T TailBytes = Remaining + 1;

    for (SIZE_T Offset = 0; Offset < Whole; Offset += 64)
        Ps4Sha256Compress(State, Data + Offset);

    for (SIZE_T Index = 0; Index < Remaining; ++Index)
        Tail[Index] = Data[Whole + Index];
    Tail[Remaining] = 0x80;
    if (Remaining >= 56)
        TailBytes = 128;
    else
        TailBytes = 64;
    for (ULONG Index = 0; Index < 8; ++Index)
        Tail[TailBytes - 1 - Index] = (UCHAR)(BitLength >> (Index * 8));
    Ps4Sha256Compress(State, Tail);
    if (TailBytes == 128)
        Ps4Sha256Compress(State, Tail + 64);

    for (ULONG Index = 0; Index < 8; ++Index)
        Ps4Sha256WriteBe32(Digest + Index * 4, State[Index]);
}
