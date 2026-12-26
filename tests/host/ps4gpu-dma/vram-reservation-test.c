/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Exercise range validation for the private PS4 WDDM VRAM reservation
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef uint64_t ULONGLONG;
typedef uint32_t ULONG;
typedef int BOOLEAN;
typedef struct
{
    struct { int64_t QuadPart; } BaseAddress, NumberOfBytes;
} PHYSICAL_MEMORY_RANGE;
#define _In_
#define _Out_
#define _Out_opt_
#define TRUE 1
#define FALSE 0
#define MAXULONG UINT32_MAX
#define MAXULONGLONG UINT64_MAX
#define PAGE_SIZE 4096ULL

#include "ps4_vram_reservation.h"
#include "ps4_vram_window.h"

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); \
    return EXIT_FAILURE; \
} } while (0)

int main(void)
{
    const ULONGLONG MiB = 1ULL << 20;
    const ULONGLONG MinimumWindow = 20ULL * 1024ULL;
    const ULONGLONG Cpu = 0x100000000ULL;
    const ULONGLONG Mc = 0xF00000000ULL;
    const ULONGLONG Vram = 1024 * MiB;
    const ULONGLONG Gart = 256 * MiB;
    const ULONGLONG Limit = 1ULL << 40;
    const ULONGLONG Tail = 256 * MiB;
    const ULONGLONG Offset = Vram - Tail;
    const ULONGLONG FullBar = 8ULL * 1024ULL * MiB;
    const ULONGLONG FullBarOffset = 96 * MiB;
    const ULONGLONG BootPrimaryOffset = 256 * MiB;
    const ULONG FullBarFbLocation =
        (ULONG)((0x10FFUL << 16) | 0x0F00UL);
    PS4_VRAM_RESERVATION Range = {0};
    PS4_VRAM_WINDOW Window;
    PS4_VRAM_WINDOW_SOURCE WindowSource;
    ULONGLONG Address;
    PHYSICAL_MEMORY_RANGE Ram[] = {
        {{0}, {640 * 1024}},
        {{Cpu}, {Offset}},
        {{Cpu + Vram}, {MiB}},
        {{0}, {0}},
    };

    CHECK(Ps4VramResolveCpuWindow(
        0xE0000000ULL, 64 * MiB, 0x400UL, 0x0F3F0F00UL, 0,
        MinimumWindow, &Window, &WindowSource));
    CHECK(WindowSource == Ps4VramWindowMcFramebuffer);
    CHECK(Window.CpuBase == Cpu && Window.Size == Vram && Window.McBase == Mc);
    CHECK(BootPrimaryOffset < Window.Size);
    CHECK(Window.CpuBase + BootPrimaryOffset == 0x110000000ULL);
    CHECK(Ps4VramResolveCpuWindow(
        0xE0000000ULL, 64 * MiB, 0x400UL, 0x0F3F0F00UL, 512,
        MinimumWindow, &Window, &WindowSource));
    CHECK(WindowSource == Ps4VramWindowMcFramebuffer);
    CHECK(Window.CpuBase == Cpu && Window.Size == 512 * MiB);
    CHECK(Ps4VramResolveCpuWindow(
        0xE0000000ULL, 64 * MiB, 0x400UL, FullBarFbLocation, 8192,
        MinimumWindow, &Window, &WindowSource));
    CHECK(WindowSource == Ps4VramWindowMcFramebuffer);
    CHECK(Window.CpuBase == Cpu && Window.Size == FullBar && Window.McBase == Mc);
    CHECK(Ps4VramResolveCpuWindow(
        0xE0000000ULL, 64 * MiB, 0x400UL, 0x0F000F00UL, 16,
        MinimumWindow, &Window, &WindowSource));
    CHECK(WindowSource == Ps4VramWindowMcFramebuffer);
    CHECK(Window.CpuBase == Cpu && Window.Size == 16 * MiB && Window.McBase == Mc);
    CHECK(Ps4VramResolveCpuWindow(
        0xE0000000ULL, 256 * MiB, 0, 0, 0,
        MinimumWindow, &Window, &WindowSource));
    CHECK(WindowSource == Ps4VramWindowPciBar);
    CHECK(Window.CpuBase == 0xE0000000ULL && Window.Size == 256 * MiB);
    CHECK(!Ps4VramResolveCpuWindow(
        0xE0000000ULL, 16 * 1024ULL, MAXULONG, MAXULONG, MAXULONG,
        MinimumWindow, &Window, &WindowSource));

    CHECK(Ps4VramPlanReservation(Cpu, Vram, Mc, Vram, Mc + Vram, Gart, Limit,
                               Offset, Tail, &Range));
    CHECK(Range.Offset == Offset && Range.Size == Tail);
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
    Ram[2].BaseAddress.QuadPart -= PAGE_SIZE;
    CHECK(!Ps4VramRangeIsDisjointFromRam(&Range, Ram));
    Ram[2].BaseAddress.QuadPart += PAGE_SIZE;
    Ram[2].NumberOfBytes.QuadPart = -1;
    CHECK(!Ps4VramRangeIsDisjointFromRam(&Range, Ram));

    CHECK(Ps4VramPlanReservation(Cpu, Vram, Limit - Vram, Vram, Limit - Vram - Gart, Gart,
                               Limit, Offset, Tail, &Range));
    CHECK(Range.GpuMcAddr + Range.Size == Limit);
    CHECK(Ps4VramPlanReservation(Cpu, FullBar, Mc, FullBar,
                                Mc + FullBar, Gart, Limit, FullBarOffset,
                                FullBar - FullBarOffset, &Range));
    CHECK(Range.Offset == FullBarOffset);
    CHECK(Range.Size == FullBar - FullBarOffset);
    CHECK(Range.CpuPhys + Range.Size == Cpu + FullBar);

    CHECK(!Ps4VramPlanReservation(Cpu, Vram, Mc, Vram, Mc + Vram - PAGE_SIZE, Gart,
                                Limit, Offset, Tail, &Range));
    CHECK(!Ps4VramPlanReservation(Cpu, Vram, Mc, Vram, Mc + Vram, Gart, Limit,
                                Offset, Tail - PAGE_SIZE, &Range));
    CHECK(!Ps4VramPlanReservation(Cpu, Vram, Mc, Vram, Mc + Vram, Gart, Limit,
                                Offset + PAGE_SIZE, Tail, &Range));
    CHECK(!Ps4VramPlanReservation(Cpu, Vram, Mc, Vram + Gart, Mc + Vram, Gart,
                                Limit, Offset, Tail, &Range));
    CHECK(!Ps4VramPlanReservation(Cpu, Vram, Mc, Vram - PAGE_SIZE,
                                Mc + Vram, Gart, Limit, Offset, Tail, &Range));
    CHECK(!Ps4VramPlanReservation(Cpu, Vram, Mc, Vram, Mc + Vram, Gart,
                                Limit, Offset, 0, &Range));
    CHECK(!Ps4VramPlanReservation(Limit - Vram + PAGE_SIZE, Vram, Mc, Vram, Mc + Vram, Gart,
                                Limit, Offset, Tail, &Range));

    return EXIT_SUCCESS;
}
