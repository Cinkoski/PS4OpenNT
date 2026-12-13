/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     See COPYING in the top-level directory
 * PURPOSE:     Layout of the private VRAM reservation
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

#ifndef PS4GPU_WDDM_VRAM_MIB
#define PS4GPU_WDDM_VRAM_MIB 16
#endif
#define PS4_WDDM_VRAM_RESERVE_BYTES (PS4GPU_WDDM_VRAM_MIB * (1ULL << 20))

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
    _In_ ULONGLONG BootSize,
    _In_ ULONGLONG DisplayOffset,
    _In_ ULONGLONG DisplaySize,
    _Out_ PS4_VRAM_RESERVATION *Range)
{
    ULONGLONG Offset;

    if (CpuBase == 0 || CpuBase >= AddressLimit || CpuSize > AddressLimit - CpuBase ||
        McBase >= AddressLimit || McSize > AddressLimit - McBase ||
        GartBase >= AddressLimit || GartSize == 0 || GartSize > AddressLimit - GartBase ||
        CpuSize != McSize || CpuSize <= PS4_WDDM_VRAM_RESERVE_BYTES ||
        ((CpuBase | McBase | CpuSize | DisplayOffset | DisplaySize) & (PAGE_SIZE - 1ULL)) != 0 ||
        (GartBase < McBase + McSize && McBase < GartBase + GartSize))
    {
        return FALSE;
    }

    Offset = CpuSize - PS4_WDDM_VRAM_RESERVE_BYTES;
    if (Offset <= BootSize || DisplaySize == 0 ||
        DisplayOffset >= Offset || DisplaySize > Offset - DisplayOffset)
    {
        return FALSE;
    }

    Range->Offset = Offset;
    Range->Size = PS4_WDDM_VRAM_RESERVE_BYTES;
    Range->CpuPhys = CpuBase + Offset;
    Range->GpuMcAddr = McBase + Offset;
    return TRUE;
}
