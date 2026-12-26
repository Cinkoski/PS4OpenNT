/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Layout of the private VRAM reservation
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

typedef struct _PS4_VRAM_RESERVATION
{
    ULONGLONG Offset;
    ULONGLONG Size;
    ULONGLONG CpuPhys;
    ULONGLONG GpuMcAddr;
} PS4_VRAM_RESERVATION;

static __inline BOOLEAN
Ps4VramTranslateReservation(
    _In_ const PS4_VRAM_RESERVATION *Range,
    _In_ ULONGLONG Physical,
    _In_ ULONGLONG Length,
    _Out_ ULONGLONG *McAddress)
{
    ULONGLONG Offset;

    if (Length == 0 || Physical < Range->CpuPhys)
        return FALSE;
    Offset = Physical - Range->CpuPhys;
    if (Offset >= Range->Size || Length > Range->Size - Offset ||
        Range->Size > MAXULONGLONG - Range->GpuMcAddr)
        return FALSE;

    *McAddress = Range->GpuMcAddr + Offset;
    return TRUE;
}

static __inline BOOLEAN
Ps4VramRangeIsDisjointFromRam(
    _In_ const PS4_VRAM_RESERVATION *Range,
    _In_ const PHYSICAL_MEMORY_RANGE *Ram)
{
    ULONGLONG End;
    BOOLEAN FoundRam = FALSE;

    if (Ram == NULL || Range->CpuPhys == 0 || Range->Size == 0 ||
        Range->Size > MAXULONGLONG - Range->CpuPhys)
    {
        return FALSE;
    }

    End = Range->CpuPhys + Range->Size;
    for (; Ram->BaseAddress.QuadPart != 0 || Ram->NumberOfBytes.QuadPart != 0; ++Ram)
    {
        ULONGLONG Base;
        ULONGLONG Size;

        if (Ram->BaseAddress.QuadPart < 0 || Ram->NumberOfBytes.QuadPart <= 0)
            return FALSE;

        Base = (ULONGLONG)Ram->BaseAddress.QuadPart;
        Size = (ULONGLONG)Ram->NumberOfBytes.QuadPart;
        if (Size > MAXULONGLONG - Base ||
            (Base < End && Range->CpuPhys < Base + Size))
        {
            return FALSE;
        }
        FoundRam = TRUE;
    }

    return FoundRam;
}

static __inline BOOLEAN
Ps4VramPlanReservation(
    _In_ ULONGLONG CpuBase,
    _In_ ULONGLONG CpuSize,
    _In_ ULONGLONG McBase,
    _In_ ULONGLONG McSize,
    _In_ ULONGLONG GartBase,
    _In_ ULONGLONG GartSize,
    _In_ ULONGLONG AddressLimit,
    _In_ ULONGLONG ReservationOffset,
    _In_ ULONGLONG ReservationSize,
    _Out_ PS4_VRAM_RESERVATION *Range)
{
    ULONGLONG CpuEnd;
    ULONGLONG McEnd;
    ULONGLONG GartEnd;

    if (Range == NULL || CpuBase == 0 || CpuBase >= AddressLimit ||
        McBase >= AddressLimit || GartBase >= AddressLimit || GartSize == 0 ||
        ReservationSize == 0 || ReservationOffset >= CpuSize ||
        ReservationSize > CpuSize - ReservationOffset ||
        ReservationOffset + ReservationSize != CpuSize ||
        ReservationOffset >= McSize || ReservationSize > McSize - ReservationOffset ||
        CpuSize > AddressLimit - CpuBase || McSize > AddressLimit - McBase ||
        GartSize > AddressLimit - GartBase ||
        ((CpuBase | McBase | CpuSize | McSize |
          ReservationOffset | ReservationSize) & (PAGE_SIZE - 1ULL)) != 0)
    {
        return FALSE;
    }

    CpuEnd = CpuBase + CpuSize;
    McEnd = McBase + McSize;
    GartEnd = GartBase + GartSize;
    if (GartBase < McEnd && McBase < GartEnd)
        return FALSE;

    Range->Offset = ReservationOffset;
    Range->Size = ReservationSize;
    Range->CpuPhys = CpuBase + ReservationOffset;
    Range->GpuMcAddr = McBase + ReservationOffset;
    if (Range->CpuPhys >= CpuEnd || Range->GpuMcAddr >= McEnd)
        return FALSE;
    return TRUE;
}
