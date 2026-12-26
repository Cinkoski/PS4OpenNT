/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Validate ordered native video queue/fence accounting
 */

#include "ps4_video_queue.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #condition); \
        return EXIT_FAILURE; \
    } \
} while (0)

int
main(void)
{
    PS4_VIDEO_FENCE_QUEUE Queue;
    ULONG Fence[PS4_VIDEO_QUEUE_DEPTH + 1];
    ULONGLONG Wait;

    CHECK(!Ps4VideoGetWaitInterval(100, 100, 10, &Wait));
    CHECK(!Ps4VideoGetWaitInterval(101, 100, 10, &Wait));
    CHECK(Ps4VideoGetWaitInterval(99, 100, 10, &Wait) && Wait == 1);
    CHECK(Ps4VideoGetWaitInterval(10, 100, 7, &Wait) && Wait == 7);
    CHECK(!Ps4VideoGetWaitInterval(10, 100, 0, &Wait));
    CHECK(!Ps4VideoGetWaitInterval(10, 100, 10, NULL));
    CHECK(Ps4VideoResolveWaitTimeout(99, 100, STATUS_TIMEOUT) ==
          STATUS_TIMEOUT);
    CHECK(Ps4VideoResolveWaitTimeout(100, 100, STATUS_TIMEOUT) ==
          STATUS_IO_TIMEOUT);
    CHECK(Ps4VideoResolveWaitTimeout(101, 100, STATUS_TIMEOUT) ==
          STATUS_IO_TIMEOUT);
    CHECK(Ps4VideoResolveWaitTimeout(101, 100, STATUS_SUCCESS) ==
          STATUS_SUCCESS);

    Ps4VideoQueueReset(&Queue);
    CHECK(Queue.Count == 0 && Queue.LastFence == 0);
    for (ULONG Index = 0; Index < PS4_VIDEO_QUEUE_DEPTH; ++Index)
    {
        CHECK(Ps4VideoQueueSubmit(&Queue, &Fence[Index]));
        CHECK(Fence[Index] == Index + 1);
    }
    CHECK(!Ps4VideoQueueSubmit(&Queue, &Fence[PS4_VIDEO_QUEUE_DEPTH]));
    CHECK(!Ps4VideoQueueComplete(&Queue, Fence[1], 0));
    for (ULONG Index = 0; Index < PS4_VIDEO_QUEUE_DEPTH; ++Index)
    {
        CHECK(Ps4VideoQueueComplete(&Queue, Fence[Index], 0));
        CHECK(!Ps4VideoQueueComplete(&Queue, Fence[Index], 0));
    }
    CHECK(Queue.Count == 0 && Queue.CompletedFence == PS4_VIDEO_QUEUE_DEPTH);
    CHECK(Ps4VideoQueueSubmit(&Queue, &Fence[0]));
    CHECK(Ps4VideoQueueCancel(&Queue, Fence[0]));
    CHECK(Queue.Count == 0 && Queue.LastFence == PS4_VIDEO_QUEUE_DEPTH);
    CHECK(Ps4VideoQueueSubmit(&Queue, &Fence[0]));
    CHECK(Fence[0] == PS4_VIDEO_QUEUE_DEPTH + 1);
    Ps4VideoQueueQuarantine(&Queue, -5);
    CHECK(!Ps4VideoQueueSubmit(&Queue, &Fence[1]));
    CHECK(Queue.Quarantined && Queue.Entries[Queue.Head].Status == -5);
    return EXIT_SUCCESS;
}
