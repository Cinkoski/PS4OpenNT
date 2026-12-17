/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bounded native video fence queue accounting
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#ifdef UNIT_TEST
#include "ntddk.h"
#else
#include <ntddk.h>
#endif
#ifndef STATUS_TIMEOUT
#define STATUS_TIMEOUT ((NTSTATUS)0x00000102)
#endif

#define PS4_VIDEO_QUEUE_DEPTH 8UL
#define PS4_VIDEO_FENCE_STATUS_PENDING 0x40000000L
#define PS4_VIDEO_FENCE_STATUS_QUARANTINED 0xC0000001L

typedef struct _PS4_VIDEO_FENCE_ENTRY
{
    ULONG Fence;
    LONG Status;
} PS4_VIDEO_FENCE_ENTRY;

typedef struct _PS4_VIDEO_FENCE_QUEUE
{
    PS4_VIDEO_FENCE_ENTRY Entries[PS4_VIDEO_QUEUE_DEPTH];
    ULONG Head, Count;
    ULONG LastFence, CompletedFence;
    BOOLEAN Quarantined;
} PS4_VIDEO_FENCE_QUEUE;

static inline BOOLEAN
Ps4VideoGetWaitInterval(
    _In_ ULONGLONG Now,
    _In_ ULONGLONG Deadline,
    _In_ ULONGLONG MaximumWait,
    _Out_ ULONGLONG *Wait)
{
    if (Wait == NULL || Now >= Deadline || MaximumWait == 0)
        return FALSE;
    const ULONGLONG Remaining = Deadline - Now;
    *Wait = Remaining < MaximumWait ? Remaining : MaximumWait;
    return TRUE;
}

static inline NTSTATUS
Ps4VideoResolveWaitTimeout(
    _In_ ULONGLONG Now,
    _In_ ULONGLONG Deadline,
    _In_ NTSTATUS WaitStatus)
{
    return WaitStatus == STATUS_TIMEOUT && Now >= Deadline ?
        STATUS_IO_TIMEOUT : WaitStatus;
}

VOID Ps4VideoQueueReset(_Out_ PS4_VIDEO_FENCE_QUEUE *Queue);

BOOLEAN
Ps4VideoQueueSubmit(
    _Inout_ PS4_VIDEO_FENCE_QUEUE *Queue,
    _Out_ ULONG *Fence);

BOOLEAN
Ps4VideoQueueComplete(
    _Inout_ PS4_VIDEO_FENCE_QUEUE *Queue,
    _In_ ULONG Fence,
    _In_ LONG Status);

BOOLEAN
Ps4VideoQueueCancel(
    _Inout_ PS4_VIDEO_FENCE_QUEUE *Queue,
    _In_ ULONG Fence);

VOID
Ps4VideoQueueQuarantine(
    _Inout_ PS4_VIDEO_FENCE_QUEUE *Queue,
    _In_ LONG Status);

BOOLEAN
Ps4VideoQueueIsOldest(
    _In_ const PS4_VIDEO_FENCE_QUEUE *Queue,
    _In_ ULONG Fence);
