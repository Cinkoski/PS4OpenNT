/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Choose the hidden scanout buffer for the next frame
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

/* One buffer is on screen, one can wait for the vertical blank, and one is free. */
#define PS4_FLIP_BUFFERS    3UL
#define PS4_FLIP_NONE       0xFFFFFFFFUL

/*
 * The buffers lie in the reserved scanout window, so they live as long as the
 * device. Buffer 0 is the fixed scanout, which the CPU maps and which the stop
 * screen, the display handover and the next boot expect on the screen.
 */
typedef struct _PS4_FLIP_STATE
{
    ULONGLONG Buffer[PS4_FLIP_BUFFERS]; /* CPU physical addresses */
    ULONG Latest;                       /* The buffer programmed last */
    BOOLEAN Requested;
    BOOLEAN Ready;
    BOOLEAN Verified;                   /* A flip was seen on the screen */
} PS4_FLIP_STATE, *PPS4_FLIP_STATE;

/* Call it only while the fixed scanout is programmed. */
static __inline VOID
Ps4FlipPlan(
    _Inout_ PS4_FLIP_STATE *Flip,
    _In_ ULONGLONG ScanoutPhys,
    _In_ ULONGLONG ScanoutSize,
    _In_ ULONG Pitch,
    _In_ ULONG Height)
{
    const ULONGLONG FrameBytes =
        ((ULONGLONG)Pitch * Height + PAGE_SIZE - 1ULL) & ~(ULONGLONG)(PAGE_SIZE - 1ULL);
    ULONG Index;

    for (Index = 0; Index < PS4_FLIP_BUFFERS; ++Index)
        Flip->Buffer[Index] = ScanoutPhys + Index * FrameBytes;
    Flip->Latest = 0;
    Flip->Ready = Flip->Requested && ScanoutPhys != 0 && FrameBytes != 0 &&
                  FrameBytes <= ScanoutSize / PS4_FLIP_BUFFERS;
}

/*
 * Return a buffer that is neither on screen nor waiting for the vertical blank.
 * The waiting buffer can reach the screen at any time, so both are excluded. An
 * unknown address on screen excludes nothing, and the caller must not guess.
 */
static __inline ULONG
Ps4FlipPick(
    _In_ const PS4_FLIP_STATE *Flip,
    _In_ ULONGLONG OnScreen)
{
    ULONG Shown, Index;

    for (Shown = 0; Shown < PS4_FLIP_BUFFERS; ++Shown)
    {
        if (Flip->Buffer[Shown] == OnScreen)
            break;
    }
    if (!Flip->Ready || Shown == PS4_FLIP_BUFFERS)
        return PS4_FLIP_NONE;
    for (Index = 0; Index == Shown || Index == Flip->Latest; ++Index)
        continue;
    return Index;
}
