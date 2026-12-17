/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bounded native video fence queue accounting
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#ifndef UNIT_TEST
#include <ntddk.h>
#endif
#include "ps4_video_queue.h"

VOID
Ps4VideoQueueReset(_Out_ PS4_VIDEO_FENCE_QUEUE *Queue)
{
    for (ULONG Index = 0; Index < PS4_VIDEO_QUEUE_DEPTH; ++Index)
    {
        Queue->Entries[Index].Fence = 0;
        Queue->Entries[Index].Status = PS4_VIDEO_FENCE_STATUS_PENDING;
    }
    Queue->Head = 0;
    Queue->Count = 0;
    Queue->LastFence = 0;
    Queue->CompletedFence = 0;
    Queue->Quarantined = FALSE;
}

BOOLEAN
Ps4VideoQueueSubmit(
    _Inout_ PS4_VIDEO_FENCE_QUEUE *Queue,
    _Out_ ULONG *Fence)
{
    if (Queue->Quarantined || Queue->Count == PS4_VIDEO_QUEUE_DEPTH ||
        Queue->LastFence == 0xFFFFFFFFUL)
        return FALSE;
    const ULONG Index = (Queue->Head + Queue->Count) % PS4_VIDEO_QUEUE_DEPTH;
    const ULONG Value = Queue->LastFence + 1;
    Queue->Entries[Index].Fence = Value;
    Queue->Entries[Index].Status = PS4_VIDEO_FENCE_STATUS_PENDING;
    ++Queue->Count;
    Queue->LastFence = Value;
    *Fence = Value;
    return TRUE;
}

BOOLEAN
Ps4VideoQueueIsOldest(
    _In_ const PS4_VIDEO_FENCE_QUEUE *Queue,
    _In_ ULONG Fence)
{
    return Queue->Count != 0 &&
           Queue->Entries[Queue->Head].Fence == Fence &&
           Queue->Entries[Queue->Head].Status == PS4_VIDEO_FENCE_STATUS_PENDING;
}

BOOLEAN
Ps4VideoQueueComplete(
    _Inout_ PS4_VIDEO_FENCE_QUEUE *Queue,
    _In_ ULONG Fence,
    _In_ LONG Status)
{
    if (!Ps4VideoQueueIsOldest(Queue, Fence))
        return FALSE;
    Queue->Entries[Queue->Head].Status = Status;
    Queue->CompletedFence = Fence;
    Queue->Entries[Queue->Head].Fence = 0;
    Queue->Head = (Queue->Head + 1) % PS4_VIDEO_QUEUE_DEPTH;
    --Queue->Count;
    return TRUE;
}

BOOLEAN
Ps4VideoQueueCancel(
    _Inout_ PS4_VIDEO_FENCE_QUEUE *Queue,
    _In_ ULONG Fence)
{
    const ULONG Tail = Queue->Count != 0 ?
        (Queue->Head + Queue->Count - 1) % PS4_VIDEO_QUEUE_DEPTH : 0;
    if (Queue->Quarantined || Queue->Count == 0 ||
        Queue->Entries[Tail].Fence != Fence ||
        Queue->Entries[Tail].Status != PS4_VIDEO_FENCE_STATUS_PENDING)
        return FALSE;
    Queue->Entries[Tail].Fence = 0;
    --Queue->Count;
    Queue->LastFence = Fence - 1;
    return TRUE;
}

VOID
Ps4VideoQueueQuarantine(
    _Inout_ PS4_VIDEO_FENCE_QUEUE *Queue,
    _In_ LONG Status)
{
    Queue->Quarantined = TRUE;
    for (ULONG Offset = 0; Offset < Queue->Count; ++Offset)
    {
        const ULONG Index = (Queue->Head + Offset) % PS4_VIDEO_QUEUE_DEPTH;
        Queue->Entries[Index].Status = Status < 0 ? Status : PS4_VIDEO_FENCE_STATUS_QUARANTINED;
    }
}
