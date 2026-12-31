/*
 * PROJECT:     PS4OpenNT PS4 GPU driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Find the last GFX work that uses a surface on the screen
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#pragma once

/* The copy to the scanout must follow the draws to its source, not those of other programs.
 * Each entry is a recent source with the last GFX fence that covers a use of it. A new entry
 * starts with the last fence of all work, because earlier uses are not known. The caller of
 * every function holds the lock under which records are translated and submitted. */
#define PS4_SCANOUT_TRACK_SOURCES 8UL

typedef struct _PS4_SCANOUT_SOURCE
{
    ULONGLONG               Address;
    ULONGLONG               Bytes;      /* 0 for a free entry. */
    ULONGLONG               Fence;
    ULONGLONG               LastPresent;
    BOOLEAN                 Used;       /* By a record that is not submitted yet. */
} PS4_SCANOUT_SOURCE;

typedef struct _PS4_SCANOUT_TRACK
{
    PS4_SCANOUT_SOURCE      Sources[PS4_SCANOUT_TRACK_SOURCES];
    ULONGLONG               Presents;
} PS4_SCANOUT_TRACK, *PPS4_SCANOUT_TRACK;

/* A record uses the range. It does not matter whether it reads or writes. */
static __inline VOID
Ps4ScanoutTrackUse(
    _Inout_ PPS4_SCANOUT_TRACK Track,
    _In_ ULONGLONG Address,
    _In_ ULONGLONG Bytes)
{
    ULONG i;

    for (i = 0; i < PS4_SCANOUT_TRACK_SOURCES; ++i)
    {
        PS4_SCANOUT_SOURCE *Source = &Track->Sources[i];

        /* The ranges are valid memory, so the ends do not wrap. */
        if (Source->Bytes != 0ULL && Address < Source->Address + Source->Bytes &&
            Source->Address < Address + Bytes)
        {
            Source->Used = TRUE;
        }
    }
}

/* A record has addresses that are not checked, so it can use every source. */
static __inline VOID
Ps4ScanoutTrackUseAll(
    _Inout_ PPS4_SCANOUT_TRACK Track)
{
    ULONG i;

    for (i = 0; i < PS4_SCANOUT_TRACK_SOURCES; ++i)
        Track->Sources[i].Used = TRUE;
}

/* The GFX ring took all translated records, with this fence behind them. */
static __inline VOID
Ps4ScanoutTrackSubmit(
    _Inout_ PPS4_SCANOUT_TRACK Track,
    _In_ ULONGLONG Fence)
{
    ULONG i;

    for (i = 0; i < PS4_SCANOUT_TRACK_SOURCES; ++i)
    {
        if (Track->Sources[i].Used)
        {
            Track->Sources[i].Fence = Fence;
            Track->Sources[i].Used = FALSE;
        }
    }
}

/* The fence that a copy from the range must wait for. LastFence covers all submitted work. */
static __inline ULONGLONG
Ps4ScanoutTrackPresent(
    _Inout_ PPS4_SCANOUT_TRACK Track,
    _In_ ULONGLONG Address,
    _In_ ULONGLONG Bytes,
    _In_ ULONGLONG LastFence)
{
    PS4_SCANOUT_SOURCE *Oldest = &Track->Sources[0];
    ULONG i;

    ++Track->Presents;
    for (i = 0; i < PS4_SCANOUT_TRACK_SOURCES; ++i)
    {
        PS4_SCANOUT_SOURCE *Source = &Track->Sources[i];

        if (Source->Address == Address && Source->Bytes >= Bytes && Bytes != 0ULL)
        {
            Source->LastPresent = Track->Presents;
            return Source->Fence;
        }
        if (Source->LastPresent < Oldest->LastPresent)
            Oldest = Source;
    }

    Oldest->Address = Address;
    Oldest->Bytes = Bytes;
    Oldest->Fence = LastFence;
    Oldest->LastPresent = Track->Presents;
    Oldest->Used = FALSE;
    return LastFence;
}
