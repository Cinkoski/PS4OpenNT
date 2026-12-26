/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Resolve the CPU-visible PS4 VRAM aperture from hardware state
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

typedef enum _PS4_VRAM_WINDOW_SOURCE
{
    Ps4VramWindowUnavailable = 0,
    Ps4VramWindowPciBar,
    Ps4VramWindowMcFramebuffer
} PS4_VRAM_WINDOW_SOURCE;

typedef struct _PS4_VRAM_WINDOW
{
    ULONGLONG CpuBase;
    ULONGLONG Size;
    ULONGLONG McBase;
} PS4_VRAM_WINDOW;

static __inline BOOLEAN
Ps4VramWindowRangeValid(
    _In_ ULONGLONG Base,
    _In_ ULONGLONG Size,
    _In_ ULONGLONG MinimumSize)
{
    return Base != 0 && Size >= MinimumSize &&
           Size <= MAXULONGLONG - Base;
}

static __inline BOOLEAN
Ps4VramDecodeMcWindow(
    _In_ ULONG FbOffset,
    _In_ ULONG FbLocation,
    _In_ ULONG ConfigMemoryMiB,
    _In_ ULONGLONG MinimumSize,
    _Out_ PS4_VRAM_WINDOW *Window)
{
    ULONGLONG CpuBase;
    ULONGLONG McBase;
    ULONGLONG McEnd;
    ULONGLONG Size;

    if (Window == NULL)
        return FALSE;
    Window->CpuBase = 0;
    Window->Size = 0;
    Window->McBase = 0;

    if (FbOffset == MAXULONG || FbLocation == 0 ||
        FbLocation == MAXULONG)
    {
        return FALSE;
    }

    CpuBase = ((ULONGLONG)(FbOffset & 0x3FFFFUL)) << 22;
    McBase = ((ULONGLONG)(FbLocation & 0xFFFFUL)) << 24;
    McEnd = (((ULONGLONG)((FbLocation >> 16) & 0xFFFFUL)) + 1ULL) << 24;
    if (McBase == 0 || McEnd <= McBase)
        return FALSE;
    Size = McEnd - McBase;

    if (ConfigMemoryMiB != 0 && ConfigMemoryMiB != MAXULONG)
    {
        ULONGLONG ConfigSize = (ULONGLONG)ConfigMemoryMiB << 20;

        if (ConfigSize < Size)
            Size = ConfigSize;
    }
    if (!Ps4VramWindowRangeValid(CpuBase, Size, MinimumSize) ||
        Size > MAXULONGLONG - McBase)
    {
        return FALSE;
    }

    Window->CpuBase = CpuBase;
    Window->Size = Size;
    Window->McBase = McBase;
    return TRUE;
}

static __inline BOOLEAN
Ps4VramResolveCpuWindow(
    _In_ ULONGLONG PciBarBase,
    _In_ ULONGLONG PciBarSize,
    _In_ ULONG FbOffset,
    _In_ ULONG FbLocation,
    _In_ ULONG ConfigMemoryMiB,
    _In_ ULONGLONG MinimumSize,
    _Out_ PS4_VRAM_WINDOW *Window,
    _Out_opt_ PS4_VRAM_WINDOW_SOURCE *Source)
{
    PS4_VRAM_WINDOW McWindow;
    PS4_VRAM_WINDOW_SOURCE Resolved = Ps4VramWindowUnavailable;

    if (Window == NULL)
        return FALSE;
    Window->CpuBase = 0;
    Window->Size = 0;
    Window->McBase = 0;
    if (Source != NULL)
        *Source = Ps4VramWindowUnavailable;

    if (Ps4VramDecodeMcWindow(FbOffset, FbLocation, ConfigMemoryMiB,
                              MinimumSize, &McWindow))
    {
        *Window = McWindow;
        Resolved = Ps4VramWindowMcFramebuffer;
    }
    else if (Ps4VramWindowRangeValid(PciBarBase, PciBarSize, MinimumSize))
    {
        Window->CpuBase = PciBarBase;
        Window->Size = PciBarSize;
        Resolved = Ps4VramWindowPciBar;
    }

    if (Source != NULL)
        *Source = Resolved;
    return Resolved != Ps4VramWindowUnavailable;
}
