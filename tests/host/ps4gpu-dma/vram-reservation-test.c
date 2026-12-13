/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     See COPYING in the top-level directory
 * PURPOSE:     Exercise range validation for the private PS4 WDDM VRAM reservation
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef uint64_t ULONGLONG;
typedef int BOOLEAN;
typedef struct
{
    struct { int64_t QuadPart; } BaseAddress, NumberOfBytes;
} PHYSICAL_MEMORY_RANGE;
#define _In_
#define _Out_
#define TRUE 1
#define FALSE 0
#define MAXULONGLONG UINT64_MAX
#define PAGE_SIZE 4096ULL

#include "ps4_vram_reservation.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); \
    return EXIT_FAILURE; \
} } while (0)

int main(void)
{
    const ULONGLONG MiB = 1ULL << 20;
    const ULONGLONG Cpu = 0x100000000ULL;
    const ULONGLONG Mc = 0xF00000000ULL;
    const ULONGLONG Vram = 1024 * MiB;
    const ULONGLONG Gart = 256 * MiB;
    const ULONGLONG Limit = 1ULL << 40;
    const ULONGLONG Display = 64 * MiB;
    const ULONGLONG Offset = (1024 - PS4GPU_WDDM_VRAM_MIB) * MiB;
    PS4_VRAM_RESERVATION Range = {0};
    ULONGLONG Address;
    PHYSICAL_MEMORY_RANGE Ram[] = {
        {{0}, {640 * 1024}},
        {{Cpu}, {Offset}},
        {{Cpu + Vram}, {MiB}},
        {{0}, {0}},
    };

    CHECK(Ps4VramPlanReservation(Cpu, Vram, Mc, Vram, Mc + Vram, Gart, Limit,
                               MiB, 16 * MiB, Display, &Range));
    CHECK(Range.Offset == Offset && Range.Size == PS4GPU_WDDM_VRAM_MIB * MiB);
    CHECK(Range.CpuPhys == Cpu + Offset && Range.CpuPhys + Range.Size == Cpu + Vram);
    CHECK(Range.GpuMcAddr == Mc + Offset && Range.GpuMcAddr + Range.Size == Mc + Vram);
    CHECK(Ps4VramTranslateReservation(&Range, Range.CpuPhys, Range.Size, &Address));
    CHECK(Address == Range.GpuMcAddr);
    CHECK(Ps4VramTranslateReservation(&Range, Cpu + Vram - PAGE_SIZE, PAGE_SIZE, &Address));
    CHECK(Address == Mc + Vram - PAGE_SIZE);
    CHECK(!Ps4VramTranslateReservation(&Range, Cpu + Vram - PAGE_SIZE, PAGE_SIZE + 1, &Address));
    CHECK(!Ps4VramTranslateReservation(&Range, Cpu + Vram, 1, &Address));
    CHECK(!Ps4VramTranslateReservation(&Range, Range.CpuPhys - 1, 2, &Address));
    CHECK(!Ps4VramTranslateReservation(&Range, Range.CpuPhys, 0, &Address));
    CHECK(!Ps4VramTranslateReservation(&Range, Range.CpuPhys, MAXULONGLONG, &Address));
    CHECK(!Ps4VramTranslateReservation(&Range, Range.GpuMcAddr, PAGE_SIZE, &Address));
    CHECK(Ps4VramRangeIsDisjointFromRam(&Range, Ram));
    CHECK(!Ps4VramRangeIsDisjointFromRam(&Range, NULL));
    CHECK(!Ps4VramRangeIsDisjointFromRam(&Range, &Ram[3]));
    Ram[1].NumberOfBytes.QuadPart += PAGE_SIZE;
    CHECK(!Ps4VramRangeIsDisjointFromRam(&Range, Ram));
    Ram[1].NumberOfBytes.QuadPart -= PAGE_SIZE;
    Ram[1].NumberOfBytes.QuadPart = Vram - 16 * MiB;
    CHECK(Ps4VramRangeIsDisjointFromRam(&Range, Ram) == (PS4GPU_WDDM_VRAM_MIB == 16));
    Ram[1].NumberOfBytes.QuadPart = Offset;
    Ram[2].BaseAddress.QuadPart -= PAGE_SIZE;
    CHECK(!Ps4VramRangeIsDisjointFromRam(&Range, Ram));
    Ram[2].BaseAddress.QuadPart += PAGE_SIZE;
    Ram[2].NumberOfBytes.QuadPart = -1;
    CHECK(!Ps4VramRangeIsDisjointFromRam(&Range, Ram));

    CHECK(Ps4VramPlanReservation(Cpu, Vram, Limit - Vram, Vram, Limit - Vram - Gart, Gart,
                               Limit, MiB, Offset - Display, Display, &Range));
    CHECK(Range.GpuMcAddr + Range.Size == Limit);

    CHECK(!Ps4VramPlanReservation(Cpu, Vram, Mc, Vram, Mc + Vram - PAGE_SIZE, Gart,
                                Limit, MiB, 16 * MiB, Display, &Range));
    CHECK(!Ps4VramPlanReservation(Cpu, Vram, Mc, Vram, Mc + Vram, Gart, Limit,
                                MiB, Offset - Display + PAGE_SIZE, Display, &Range));
    CHECK(!Ps4VramPlanReservation(Cpu, Vram, Mc, Vram, Mc + Vram, Gart, Limit,
                                Offset + PAGE_SIZE, 16 * MiB, Display, &Range));
    CHECK(!Ps4VramPlanReservation(Cpu, Vram, Mc, Vram + Gart, Mc + Vram, Gart,
                                Limit, MiB, 16 * MiB, Display, &Range));
    CHECK(!Ps4VramPlanReservation(Limit - Vram + PAGE_SIZE, Vram, Mc, Vram, Mc + Vram, Gart,
                                Limit, MiB, 16 * MiB, Display, &Range));
    CHECK(Range.GpuMcAddr + Range.Size == Limit);

    return EXIT_SUCCESS;
}
