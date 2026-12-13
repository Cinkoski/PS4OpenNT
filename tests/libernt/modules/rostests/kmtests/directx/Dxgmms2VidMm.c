/*
 * PROJECT:     LiberNT kernel-mode tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     dxgmms2 video memory segment ownership contract tests
 *
 * dxgmms2 owns segment space: the commit ledger, the virgin-space cursor, and
 * the placement decision.  dxgkrnl asks for an offset and reports when a
 * placement is gone; it keeps no second copy of occupancy.  These tests pin
 * the allocator's rules without a graphics stack behind them.
 */

#include <kmt_test.h>
#include <libernt/drivers/directx/dxgmms2.h>
#include "vidmm_core.h"

#define TAG_DXGMMS2_VIDMM_TEST 'mV2D'
#define DXGMMS2_VIDMM_TEST_SEGMENTS 2
#define DXGMMS2_VIDMM_TEST_POOL 8
#define DXGMMS2_VIDMM_TEST_SEGMENT_SIZE 0x100000ULL
#define DXGMMS2_VIDMM_TEST_PAGE 0x1000ULL
#define DXGMMS2_VIDMM_TEST_BATCH 32

typedef struct _DXGMMS2_VIDMM_TEST_STATE
{
    DXGMMS2_VIDMM_CORE Core;
    DXGMMS2_VIDMM_RANGE Pool[DXGMMS2_VIDMM_TEST_POOL];
} DXGMMS2_VIDMM_TEST_STATE, *PDXGMMS2_VIDMM_TEST_STATE;

static VOID
InitSegmentDesc(
    _Out_ DXGMMS2_VIDMM_SEGMENT_DESC_V1 *Desc,
    _In_ ULONGLONG Size,
    _In_ ULONGLONG CommitLimit,
    _In_ ULONG Flags)
{
    RtlZeroMemory(Desc, sizeof(*Desc));
    Desc->Size = Size;
    Desc->CommitLimit = CommitLimit;
    Desc->Flags = Flags;
}

static VOID
InitReserveInfo(
    _Out_ DXGMMS2_VIDMM_RESERVE_INFO_V1 *Info,
    _In_ ULONGLONG Size,
    _In_ ULONGLONG Alignment,
    _In_ ULONGLONG OwnerCookie)
{
    RtlZeroMemory(Info, sizeof(*Info));
    Info->Size = Size;
    Info->Alignment = Alignment;
    Info->OwnerCookie = OwnerCookie;
}

static VOID
InitSegmentStatus(
    _Out_ DXGMMS2_VIDMM_SEGMENT_STATUS_V1 *Status)
{
    RtlZeroMemory(Status, sizeof(*Status));
}

static NTSTATUS
ReserveSimple(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State,
    _In_ ULONG SegmentIndex,
    _In_ ULONGLONG Size,
    _In_ ULONGLONG OwnerCookie,
    _Out_ PULONGLONG OutOffset)
{
    DXGMMS2_VIDMM_RESERVE_INFO_V1 Info;

    InitReserveInfo(&Info, Size, DXGMMS2_VIDMM_TEST_PAGE, OwnerCookie);
    return Dxgmms2VidMmCoreReserve(&State->Core, SegmentIndex, &Info, OutOffset);
}

static ULONGLONG
SegmentUsedSize(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State,
    _In_ ULONG SegmentIndex)
{
    DXGMMS2_VIDMM_SEGMENT_STATUS_V1 Status;

    InitSegmentStatus(&Status);
    if (!NT_SUCCESS(Dxgmms2VidMmCoreQuerySegment(&State->Core, SegmentIndex, &Status)))
        return MAXULONGLONG;
    return Status.UsedSize;
}

static VOID
TestStartAndSegmentDescription(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    DXGMMS2_VIDMM_SEGMENT_DESC_V1 Desc;
    DXGMMS2_VIDMM_SEGMENT_STATUS_V1 Status;
    ULONGLONG Offset = 0;
    NTSTATUS NtStatus;

    Dxgmms2VidMmCoreInitialize(&State->Core, State->Pool, RTL_NUMBER_OF(State->Pool));

    /* Placement before start is refused rather than silently accepted. */
    NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 1, &Offset);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);

    NtStatus = Dxgmms2VidMmCoreStart(&State->Core, 0);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);
    NtStatus = Dxgmms2VidMmCoreStart(&State->Core, DXGMMS2_VIDMM_MAX_SEGMENTS + 1);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);

    NtStatus = Dxgmms2VidMmCoreStart(&State->Core, DXGMMS2_VIDMM_TEST_SEGMENTS);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreStart(&State->Core, DXGMMS2_VIDMM_TEST_SEGMENTS);
    ok_eq_hex(NtStatus, STATUS_INVALID_DEVICE_STATE);

    /* A described-but-not-yet-valid segment cannot take a placement. */
    NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 1, &Offset);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);

    InitSegmentDesc(&Desc, 0, 0, 0);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 0, &Desc);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);

    InitSegmentDesc(&Desc, 0, 0, 1);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 0, &Desc);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);

    /* A commit limit above the segment is a miniport description error. */
    InitSegmentDesc(&Desc, DXGMMS2_VIDMM_TEST_SEGMENT_SIZE, DXGMMS2_VIDMM_TEST_SEGMENT_SIZE * 2, 0);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 0, &Desc);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);

    InitSegmentDesc(&Desc, DXGMMS2_VIDMM_TEST_SEGMENT_SIZE, 0, 0);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 0, &Desc);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);

    InitSegmentDesc(&Desc, DXGMMS2_VIDMM_TEST_SEGMENT_SIZE, 0, DXGMMS2_VIDMM_SEGMENT_APERTURE);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);

    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, DXGMMS2_VIDMM_TEST_SEGMENTS, &Desc);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);

    InitSegmentStatus(&Status);
    NtStatus = Dxgmms2VidMmCoreQuerySegment(&State->Core, 1, &Status);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Status.Size, DXGMMS2_VIDMM_TEST_SEGMENT_SIZE);
    /* A zero commit limit means the whole segment. */
    ok_eq_ulonglong(Status.CommitLimit, DXGMMS2_VIDMM_TEST_SEGMENT_SIZE);
    ok_eq_ulonglong(Status.UsedSize, 0ULL);
    ok_eq_ulong(Status.Flags, (ULONG)DXGMMS2_VIDMM_SEGMENT_APERTURE);
}

/*
 * The lowest gap that fits first, then the space above the last range.
 */
static VOID
TestLowestGapFirst(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    DXGMMS2_VIDMM_SEGMENT_STATUS_V1 Status;
    ULONGLONG First = MAXULONGLONG;
    ULONGLONG Second = MAXULONGLONG;
    ULONGLONG Third = MAXULONGLONG;
    ULONGLONG Recycled = MAXULONGLONG;
    NTSTATUS NtStatus;

    NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x1001, &First);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(First, 0ULL);

    NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x1002, &Second);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Second, DXGMMS2_VIDMM_TEST_PAGE);

    NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x1003, &Third);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Third, DXGMMS2_VIDMM_TEST_PAGE * 2);

    ok_eq_ulonglong(SegmentUsedSize(State, 0), DXGMMS2_VIDMM_TEST_PAGE * 3);

    /* Freeing the middle leaves a hole, and the next placement takes it. */
    NtStatus = Dxgmms2VidMmCoreRelease(&State->Core, 0, 0x1002);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(SegmentUsedSize(State, 0), DXGMMS2_VIDMM_TEST_PAGE * 2);

    NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x1004, &Recycled);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Recycled, DXGMMS2_VIDMM_TEST_PAGE);

    InitSegmentStatus(&Status);
    (VOID)Dxgmms2VidMmCoreQuerySegment(&State->Core, 0, &Status);
    ok_eq_ulonglong(Status.BumpOffset, DXGMMS2_VIDMM_TEST_PAGE * 3);
    ok_eq_ulong(Status.PlacementCount, 3UL);

    /* Releasing something that was never placed is reported, not ignored. */
    NtStatus = Dxgmms2VidMmCoreRelease(&State->Core, 0, 0xDEAD);
    ok_eq_hex(NtStatus, STATUS_NOT_FOUND);
    NtStatus = Dxgmms2VidMmCoreRelease(&State->Core, 0, 0);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);
}

/* Once the tail is gone, the allocator must reuse the holes it left behind. */
static VOID
TestFirstFitReusesHoles(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    DXGMMS2_VIDMM_SEGMENT_DESC_V1 Desc;
    ULONGLONG Offset = MAXULONGLONG;
    ULONGLONG Reused = MAXULONGLONG;
    NTSTATUS NtStatus;

    /* A small dedicated segment so the tail runs out quickly. */
    InitSegmentDesc(&Desc, DXGMMS2_VIDMM_TEST_PAGE * 4, 0, 0);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);

    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x2001, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 0ULL);
    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x2002, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x2003, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x2004, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, DXGMMS2_VIDMM_TEST_PAGE * 3);

    /* Full: the commit ledger refuses before any search runs. */
    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x2005, &Offset);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);
    /* And a request larger than the segment can never be satisfied. */
    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE * 16, 0x2006, &Offset);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);

    NtStatus = Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x2002);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);

    /* Virgin space is exhausted, so the hole is what is left. */
    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x2007, &Reused);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Reused, DXGMMS2_VIDMM_TEST_PAGE);

    /* Reinsert the lowest range while higher ranges remain live. The next
     * search must skip it and find the other hole, not return offset zero
     * twice. This reproduces the live VC4 DMA overlap after pool reuse. */
    NtStatus = Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x2001);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x2004);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x2008, &Reused);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Reused, 0ULL);
    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x2009, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, DXGMMS2_VIDMM_TEST_PAGE * 3);
    ok(Offset != Reused, "two live placements must not share a range\n");
    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x200a, &Offset);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);

    {
        ULONGLONG Cookies[DXGMMS2_VIDMM_TEST_BATCH];
        ULONG Count = Dxgmms2VidMmCoreReleaseAll(&State->Core, Cookies, RTL_NUMBER_OF(Cookies));

        ok(Count >= 4, "release-all must return every live placement, got %lu\n", Count);
        ok_eq_ulonglong(SegmentUsedSize(State, 0), 0ULL);
        ok_eq_ulonglong(SegmentUsedSize(State, 1), 0ULL);
    }
}

static VOID
TestAlignmentAndCommitLimit(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    DXGMMS2_VIDMM_SEGMENT_DESC_V1 Desc;
    DXGMMS2_VIDMM_RESERVE_INFO_V1 Info;
    ULONGLONG Offset = MAXULONGLONG;
    NTSTATUS NtStatus;

    /* Half the segment is off limits: the ledger honours the miniport's cap. */
    InitSegmentDesc(&Desc, DXGMMS2_VIDMM_TEST_PAGE * 8, DXGMMS2_VIDMM_TEST_PAGE * 4, 0);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);

    InitReserveInfo(&Info, DXGMMS2_VIDMM_TEST_PAGE * 4, DXGMMS2_VIDMM_TEST_PAGE, 0x3001);
    NtStatus = Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    InitReserveInfo(&Info, DXGMMS2_VIDMM_TEST_PAGE, DXGMMS2_VIDMM_TEST_PAGE, 0x3002);
    NtStatus = Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);

    NtStatus = Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x3001);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);

    /* Size is rounded up to its own alignment, so the next offset clears it. */
    InitReserveInfo(&Info, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x3003);
    NtStatus = Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(SegmentUsedSize(State, 1), DXGMMS2_VIDMM_TEST_PAGE);

    /* A zero-sized or unowned request is a caller error. */
    InitReserveInfo(&Info, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x3004);
    NtStatus = Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);
    InitReserveInfo(&Info, DXGMMS2_VIDMM_TEST_PAGE, DXGMMS2_VIDMM_TEST_PAGE, 0);
    NtStatus = Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);
    /* Alignment must be a power of two to be meaningful. */
    InitReserveInfo(&Info, DXGMMS2_VIDMM_TEST_PAGE, 3, 0x3005);
    NtStatus = Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);

    {
        ULONGLONG Cookies[DXGMMS2_VIDMM_TEST_BATCH];

        (VOID)Dxgmms2VidMmCoreReleaseAll(&State->Core, Cookies, RTL_NUMBER_OF(Cookies));
    }
}

/*
 * Redescribing a segment that already holds placements would invalidate every
 * offset dxgkrnl was handed out of it.
 */
static VOID
TestSegmentRedescriptionIsGuarded(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    DXGMMS2_VIDMM_SEGMENT_DESC_V1 Desc;
    ULONGLONG Offset = MAXULONGLONG;
    NTSTATUS NtStatus;

    InitSegmentDesc(&Desc, DXGMMS2_VIDMM_TEST_SEGMENT_SIZE, 0, 0);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);

    NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x4001, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);

    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc);
    ok_eq_hex(NtStatus, STATUS_INVALID_DEVICE_STATE);

    NtStatus = Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x4001);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
}

/*
 * The eviction ranking is dxgmms2's: offered content first, then the lowest
 * priority among what the caller has not excluded.
 */
static VOID
TestEvictionRanking(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    ULONGLONG Offset = MAXULONGLONG;
    ULONGLONG Victim = MAXULONGLONG;
    NTSTATUS NtStatus;

    /* Start from a known-empty ledger and prove it really is empty: a stale
     * count here means release-all left bookkeeping behind. */
    {
        ULONGLONG Drain[DXGMMS2_VIDMM_TEST_BATCH];
        DXGMMS2_VIDMM_SEGMENT_STATUS_V1 Seg0;
        DXGMMS2_VIDMM_SEGMENT_STATUS_V1 Seg1;

        (VOID)Dxgmms2VidMmCoreReleaseAll(&State->Core, Drain, RTL_NUMBER_OF(Drain));
        InitSegmentStatus(&Seg0);
        InitSegmentStatus(&Seg1);
        (VOID)Dxgmms2VidMmCoreQuerySegment(&State->Core, 0, &Seg0);
        (VOID)Dxgmms2VidMmCoreQuerySegment(&State->Core, 1, &Seg1);
        ok_eq_ulong(Seg0.PlacementCount, 0UL);
        ok_eq_ulong(Seg1.PlacementCount, 0UL);
        ok_eq_ulonglong(Seg0.UsedSize, 0ULL);
        ok_eq_ulonglong(Seg1.UsedSize, 0ULL);
        ok_eq_ulong(State->Core.LiveRangeCount, 0UL);
    }

    { NTSTATUS Observed = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x5001, &Offset); ok_eq_hex(Observed, STATUS_SUCCESS); }
    { NTSTATUS Observed = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x5002, &Offset); ok_eq_hex(Observed, STATUS_SUCCESS); }
    { NTSTATUS Observed = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x5003, &Offset); ok_eq_hex(Observed, STATUS_SUCCESS); }

    /* Ranking is only meaningful over the set this segment actually holds. */
    {
        DXGMMS2_VIDMM_SEGMENT_STATUS_V1 SegStatus;

        InitSegmentStatus(&SegStatus);
        (VOID)Dxgmms2VidMmCoreQuerySegment(&State->Core, 0, &SegStatus);
        ok_eq_ulong(SegStatus.PlacementCount, 3UL);
    }

    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 0, 0x5001, 10, 0);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 0, 0x5002, 5, 0);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 0, 0x5003, 20, 0);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 0, 0xBEEF, 1, 0);
    ok_eq_hex(NtStatus, STATUS_NOT_FOUND);

    /* Lowest priority wins when nothing is offered. */
    ok_bool_true(Dxgmms2VidMmCoreFindEvictionCandidate(&State->Core, 0, 0, &Victim), "a victim exists");
    ok_eq_ulonglong(Victim, 0x5002ULL);

    /* Offered content is the preferred victim regardless of priority. */
    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 0, 0x5003, 20, DXGMMS2_VIDMM_RANGE_OFFERED);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_bool_true(Dxgmms2VidMmCoreFindEvictionCandidate(&State->Core, 0, 0, &Victim), "a victim exists");
    ok_eq_ulonglong(Victim, 0x5003ULL);

    /* Excluded flags remove a candidate from consideration entirely. */
    ok_bool_true(Dxgmms2VidMmCoreFindEvictionCandidate(&State->Core, 0, DXGMMS2_VIDMM_RANGE_OFFERED, &Victim),
                 "a non-offered victim exists");
    ok_eq_ulonglong(Victim, 0x5002ULL);

    /* An active submission pins placement in every segment. */
    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 0, 0x5002, 5, DXGMMS2_VIDMM_RANGE_PINNED);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_bool_true(Dxgmms2VidMmCoreFindEvictionCandidate(&State->Core, 0, DXGMMS2_VIDMM_RANGE_OFFERED | DXGMMS2_VIDMM_RANGE_PINNED, &Victim),
                 "the unpinned lower priority wins");
    ok_eq_ulonglong(Victim, 0x5001ULL);

    /* When everything is excluded there is no victim, and no stale answer. */
    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 0, 0x5001, 10, DXGMMS2_VIDMM_RANGE_PINNED);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    Victim = MAXULONGLONG;
    ok_bool_false(Dxgmms2VidMmCoreFindEvictionCandidate(&State->Core, 0, DXGMMS2_VIDMM_RANGE_OFFERED | DXGMMS2_VIDMM_RANGE_PINNED, &Victim),
                  "everything is pinned or offered");
    ok_eq_ulonglong(Victim, 0ULL);

    {
        ULONGLONG Cookies[DXGMMS2_VIDMM_TEST_BATCH];

        (VOID)Dxgmms2VidMmCoreReleaseAll(&State->Core, Cookies, RTL_NUMBER_OF(Cookies));
    }
}

static VOID
TestMovableRegionAndRelocate(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    DXGMMS2_VIDMM_SEGMENT_DESC_V1 Desc;
    DXGMMS2_VIDMM_RESERVE_INFO_V1 Info;
    ULONGLONG Offset = MAXULONGLONG;
    ULONGLONG Window = MAXULONGLONG;
    ULONG Index;
    NTSTATUS NtStatus;

    InitSegmentDesc(&Desc, DXGMMS2_VIDMM_TEST_PAGE * 6, 0, DXGMMS2_VIDMM_SEGMENT_APERTURE);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    for (Index = 0; Index < 6; ++Index)
    {
        NtStatus = ReserveSimple(State, 1, DXGMMS2_VIDMM_TEST_PAGE, 0x8001 + Index, &Offset);
        ok_eq_hex(NtStatus, STATUS_SUCCESS);
        ok_eq_ulonglong(Offset, DXGMMS2_VIDMM_TEST_PAGE * Index);
    }
    InitReserveInfo(&Info, DXGMMS2_VIDMM_TEST_PAGE * 2, DXGMMS2_VIDMM_TEST_PAGE, 0x8101);
    NtStatus = Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);
    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 1, 0x8003, 0, DXGMMS2_VIDMM_RANGE_MOVABLE);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 1, 0x8004, 0, DXGMMS2_VIDMM_RANGE_MOVABLE);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreFindMovableRegion(&State->Core, 1, Info.Size, Info.Alignment, &Window);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Window, DXGMMS2_VIDMM_TEST_PAGE * 2);
    ok_eq_ulonglong(SegmentUsedSize(State, 1), DXGMMS2_VIDMM_TEST_PAGE * 6);
    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 1, 0x8003, 0, DXGMMS2_VIDMM_RANGE_MOVABLE | DXGMMS2_VIDMM_RANGE_PINNED);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreFindMovableRegion(&State->Core, 1, Info.Size, Info.Alignment, &Window);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);
    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 1, 0x8003, 0, 0);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x8002), STATUS_SUCCESS);
    ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x8004), STATUS_SUCCESS);
    ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x8006), STATUS_SUCCESS);

    NtStatus = Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);

    NtStatus = Dxgmms2VidMmCoreFindMovableRegion(&State->Core, 1, DXGMMS2_VIDMM_TEST_PAGE * 2, DXGMMS2_VIDMM_TEST_PAGE, &Window);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);

    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 1, 0x8003, 0, DXGMMS2_VIDMM_RANGE_MOVABLE | DXGMMS2_VIDMM_RANGE_PINNED);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreFindMovableRegion(&State->Core, 1, DXGMMS2_VIDMM_TEST_PAGE * 2, DXGMMS2_VIDMM_TEST_PAGE, &Window);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);

    NtStatus = Dxgmms2VidMmCoreSetRangeState(&State->Core, 1, 0x8003, 0, DXGMMS2_VIDMM_RANGE_MOVABLE);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    NtStatus = Dxgmms2VidMmCoreFindMovableRegion(&State->Core, 1, DXGMMS2_VIDMM_TEST_PAGE * 2, DXGMMS2_VIDMM_TEST_PAGE, &Window);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Window, DXGMMS2_VIDMM_TEST_PAGE);

    NtStatus = Dxgmms2VidMmCoreFindMovableRegion(&State->Core, 1, DXGMMS2_VIDMM_TEST_PAGE * 4, DXGMMS2_VIDMM_TEST_PAGE, &Window);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);

    NtStatus = Dxgmms2VidMmCoreRelocate(&State->Core, 1, 0xBEEF, DXGMMS2_VIDMM_TEST_PAGE, DXGMMS2_VIDMM_TEST_PAGE, DXGMMS2_VIDMM_TEST_PAGE * 2, &Offset);
    ok_eq_hex(NtStatus, STATUS_NOT_FOUND);

    NtStatus = Dxgmms2VidMmCoreRelocate(&State->Core, 1, 0x8003, DXGMMS2_VIDMM_TEST_PAGE, DXGMMS2_VIDMM_TEST_PAGE, DXGMMS2_VIDMM_TEST_PAGE * 2, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, DXGMMS2_VIDMM_TEST_PAGE * 3);
    ok_eq_ulonglong(SegmentUsedSize(State, 1), DXGMMS2_VIDMM_TEST_PAGE * 3);

    NtStatus = Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, DXGMMS2_VIDMM_TEST_PAGE);
    ok_eq_ulonglong(SegmentUsedSize(State, 1), DXGMMS2_VIDMM_TEST_PAGE * 5);

    NtStatus = Dxgmms2VidMmCoreRelocate(&State->Core, 1, 0x8005, DXGMMS2_VIDMM_TEST_PAGE, 0, DXGMMS2_VIDMM_TEST_PAGE * 5, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, DXGMMS2_VIDMM_TEST_PAGE * 5);
    NtStatus = Dxgmms2VidMmCoreRelocate(&State->Core, 1, 0x8001, DXGMMS2_VIDMM_TEST_PAGE, 0, DXGMMS2_VIDMM_TEST_PAGE, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, DXGMMS2_VIDMM_TEST_PAGE * 4);
    NtStatus = Dxgmms2VidMmCoreRelocate(&State->Core, 1, 0x8003, DXGMMS2_VIDMM_TEST_PAGE, 0, DXGMMS2_VIDMM_TEST_PAGE * 6, &Offset);
    ok_eq_hex(NtStatus, STATUS_NO_MEMORY);

    {
        ULONGLONG Cookies[DXGMMS2_VIDMM_TEST_BATCH];

        (VOID)Dxgmms2VidMmCoreReleaseAll(&State->Core, Cookies, RTL_NUMBER_OF(Cookies));
    }
    ok_eq_ulong(State->Core.LiveRangeCount, 0UL);
}

static VOID
TestPhysicalReclaimWindow(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    const ULONGLONG Page = DXGMMS2_VIDMM_TEST_PAGE;
    DXGMMS2_VIDMM_SEGMENT_DESC_V1 Desc;
    DXGMMS2_VIDMM_RESERVE_INFO_V1 Info, Other, Fixed;
    DXGMMS2_VIDMM_SEGMENT_STATUS_V1 SegmentStatus;
    ULONGLONG Offset;
    ULONGLONG Cookies[DXGMMS2_VIDMM_TEST_BATCH];

    InitSegmentDesc(&Desc, 8 * Page, 6 * Page, DXGMMS2_VIDMM_SEGMENT_CPU_VISIBLE);
    ok_eq_hex(Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc), STATUS_SUCCESS);
    InitReserveInfo(&Fixed, Page, Page, 0x9001);
    ok_eq_hex(Dxgmms2VidMmCoreReserveFixed(&State->Core, 1, 0, &Fixed), STATUS_SUCCESS);
    Fixed.OwnerCookie++;
    Fixed.Flags = DXGMMS2_VIDMM_RANGE_MOVABLE;
    ok_eq_hex(Dxgmms2VidMmCoreReserveFixed(&State->Core, 1, 3 * Page, &Fixed), STATUS_SUCCESS);

    InitReserveInfo(&Other, 2 * Page, 2 * Page, 0x9101);
    ok_eq_hex(Dxgmms2VidMmCoreBeginReclaim(&State->Core, 1, &Other, &Offset, NULL), STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 4 * Page);
    /* The next aligned window [2,4) contains one hole and one movable owner. */
    InitReserveInfo(&Info, Page + 1, 2 * Page, 0x9100);
    ok_eq_hex(Dxgmms2VidMmCoreBeginReclaim(&State->Core, 1, &Info, &Offset, NULL), STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 2 * Page);
    InitSegmentStatus(&SegmentStatus);
    ok_eq_hex(Dxgmms2VidMmCoreQuerySegment(&State->Core, 1, &SegmentStatus), STATUS_SUCCESS);
    ok_eq_ulonglong(SegmentStatus.UsedSize, 2 * Page);
    ok_eq_ulong(SegmentStatus.PlacementCount, 2UL);

    ok_eq_hex(Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc), STATUS_INVALID_DEVICE_STATE);
    ok_eq_hex(ReserveSimple(State, 1, Page, 0x9003, &Offset), STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, Page);
    ok_eq_hex(ReserveSimple(State, 1, Page, 0x9004, &Offset), STATUS_NO_MEMORY);

    Fixed.OwnerCookie = 0x9004;
    ok_eq_hex(Dxgmms2VidMmCoreReserveFixed(&State->Core, 1, 2 * Page, &Fixed), STATUS_CONFLICTING_ADDRESSES);
    ok_eq_hex(Dxgmms2VidMmCoreRelocate(&State->Core, 1, 0x9001, Page, 0, 0, &Offset), STATUS_NO_MEMORY);
    ok_eq_hex(Dxgmms2VidMmCoreEndReclaim(&State->Core, 1, Info.OwnerCookie, TRUE), STATUS_CONFLICTING_ADDRESSES);

    /* A failed commit releases the hold, but not the overlapping owner. */
    ok_eq_hex(Dxgmms2VidMmCoreEndReclaim(&State->Core, 1, Info.OwnerCookie, FALSE), STATUS_NOT_FOUND);
    ok_eq_hex(Dxgmms2VidMmCoreReserveFixed(&State->Core, 1, 3 * Page, &Fixed), STATUS_CONFLICTING_ADDRESSES);
    ok_eq_hex(Dxgmms2VidMmCoreBeginReclaim(&State->Core, 1, &Info, &Offset, NULL), STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 2 * Page);
    ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x9002), STATUS_SUCCESS);
    ok_eq_hex(ReserveSimple(State, 1, Page, 0x9004, &Offset), STATUS_NO_MEMORY);

    ok_eq_hex(Dxgmms2VidMmCoreEndReclaim(&State->Core, 1, Info.OwnerCookie, TRUE), STATUS_SUCCESS);
    ok_eq_ulonglong(SegmentUsedSize(State, 1), 4 * Page);
    ok_eq_hex(Dxgmms2VidMmCoreEndReclaim(&State->Core, 1, Other.OwnerCookie, FALSE), STATUS_SUCCESS);
    ok_eq_hex(ReserveSimple(State, 1, 2 * Page, 0x9004, &Offset), STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 4 * Page);
    ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, 1, Info.OwnerCookie), STATUS_SUCCESS);
    ok_eq_hex(ReserveSimple(State, 1, 2 * Page, 0x9005, &Offset), STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 2 * Page);

    (VOID)Dxgmms2VidMmCoreReleaseAll(&State->Core, Cookies, RTL_NUMBER_OF(Cookies));
}

static VOID
TestUnretiredUploadHold(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    const ULONGLONG Page = DXGMMS2_VIDMM_TEST_PAGE;
    DXGMMS2_VIDMM_SEGMENT_DESC_V1 Desc;
    DXGMMS2_VIDMM_RESERVE_INFO_V1 Info;
    ULONGLONG Offset;

    InitSegmentDesc(&Desc, 4 * Page, 4 * Page, DXGMMS2_VIDMM_SEGMENT_CPU_VISIBLE);
    ok_eq_hex(Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc), STATUS_SUCCESS);
    InitReserveInfo(&Info, 2 * Page, Page, 0x9200);
    ok_eq_hex(Dxgmms2VidMmCoreReserveFixed(&State->Core, 1, 0, &Info), STATUS_SUCCESS);
    ok_eq_hex(Dxgmms2VidMmCoreHoldPlacement(&State->Core, 1, 0x9200, 0x9201), STATUS_SUCCESS);
    ok_eq_hex(Dxgmms2VidMmCoreHoldPlacement(&State->Core, 1, 0x9200, 0x9201), STATUS_INVALID_DEVICE_STATE);
    ok_eq_ulonglong(SegmentUsedSize(State, 1), 2 * Page);

    /* A failed upload releases the allocation, but not the DMA destination. */
    ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x9200), STATUS_SUCCESS);
    ok_eq_ulonglong(SegmentUsedSize(State, 1), 0);
    ok_eq_hex(Dxgmms2VidMmCoreHoldPlacement(&State->Core, 1, 0x9200, 0x9202), STATUS_NOT_FOUND);
    Info.OwnerCookie = 0x9202;
    ok_eq_hex(Dxgmms2VidMmCoreReserveFixed(&State->Core, 1, Page, &Info), STATUS_CONFLICTING_ADDRESSES);
    ok_eq_hex(Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset), STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 2 * Page);
    ok_eq_hex(Dxgmms2VidMmCoreBeginReclaim(&State->Core, 1, &Info, &Offset, NULL), STATUS_NO_MEMORY);

    ok_eq_hex(Dxgmms2VidMmCoreEndReclaim(&State->Core, 1, 0x9201, FALSE), STATUS_SUCCESS);
    ok_eq_hex(ReserveSimple(State, 1, 2 * Page, 0x9203, &Offset), STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 0);
    ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x9202), STATUS_SUCCESS);
    ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, 1, 0x9203), STATUS_SUCCESS);
}

static VOID
TestUnretiredDownloadInReclaimWindow(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    const ULONGLONG Page = DXGMMS2_VIDMM_TEST_PAGE;
    DXGMMS2_VIDMM_SEGMENT_DESC_V1 Desc;
    DXGMMS2_VIDMM_RESERVE_INFO_V1 Info, Victim;
    DXGMMS2_VIDMM_RESERVE_INFO_V1 Blocked;
    DXGMMS2_VIDMM_PRESSURE_V1 Pressure;
    ULONGLONG Offset;

    InitSegmentDesc(&Desc, 4 * Page, 4 * Page, DXGMMS2_VIDMM_SEGMENT_CPU_VISIBLE);
    ok_eq_hex(Dxgmms2VidMmCoreSetSegment(&State->Core, 1, &Desc), STATUS_SUCCESS);
    InitReserveInfo(&Victim, Page, Page, 0x9300);
    Victim.Flags = DXGMMS2_VIDMM_RANGE_MOVABLE;
    ok_eq_hex(Dxgmms2VidMmCoreReserveFixed(&State->Core, 1, Page, &Victim), STATUS_SUCCESS);
    InitReserveInfo(&Info, 4 * Page, Page, 0x9302);
    ok_eq_hex(Dxgmms2VidMmCoreBeginReclaim(&State->Core, 1, &Info, &Offset, NULL), STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 0);
    ok_eq_hex(Dxgmms2VidMmCoreHoldPlacement(&State->Core, 1, Victim.OwnerCookie, 0x9301), STATUS_SUCCESS);
    ok_eq_ulonglong(SegmentUsedSize(State, 1), Page);
    InitReserveInfo(&Blocked, Page, Page, 0x9303);
    ok_eq_hex(Dxgmms2VidMmCoreBeginReclaim(&State->Core, 1, &Blocked, &Offset, &Pressure), STATUS_NO_MEMORY);
    ok_eq_ulonglong(Pressure.Used, Page);
    ok_eq_ulonglong(Pressure.Held, 4 * Page);
    ok_eq_ulonglong(Pressure.Free, 0);
    ok_eq_ulonglong(Pressure.LargestReclaimable, 0);
    ok_eq_ulonglong(Pressure.Blocked[Dxgmms2VidMmBlockOther], 0);

    /* Even if the victim is later destroyed, DMA still owns its source. */
    ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, 1, Victim.OwnerCookie), STATUS_SUCCESS);
    ok_eq_hex(Dxgmms2VidMmCoreFindMovableRegion(&State->Core, 1, Page, Page, &Offset), STATUS_NO_MEMORY);
    ok_eq_hex(Dxgmms2VidMmCoreEndReclaim(&State->Core, 1, Info.OwnerCookie, TRUE), STATUS_CONFLICTING_ADDRESSES);
    ok_eq_hex(Dxgmms2VidMmCoreReserveFixed(&State->Core, 1, Page, &Victim), STATUS_CONFLICTING_ADDRESSES);
    ok_eq_hex(Dxgmms2VidMmCoreEndReclaim(&State->Core, 1, 0x9301, FALSE), STATUS_SUCCESS);
    ok_eq_hex(Dxgmms2VidMmCoreReserve(&State->Core, 1, &Info, &Offset), STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 0);
    ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, 1, Info.OwnerCookie), STATUS_SUCCESS);
}

static VOID
TestFragmentedPhysicalReclaim(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    const ULONGLONG Page = DXGMMS2_VIDMM_TEST_PAGE;
    DXGMMS2_VIDMM_SEGMENT_DESC_V1 Desc;
    DXGMMS2_VIDMM_RESERVE_INFO_V1 Pinned, First, Second;
    DXGMMS2_VIDMM_SEGMENT_STATUS_V1 Original;
    DXGMMS2_VIDMM_PRESSURE_V1 Pressure;
    PDXGMMS2_VIDMM_LAYOUT_V1 Layout;
    ULONGLONG Offset;
    ULONG Segment;

    Layout = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Layout), TAG_DXGMMS2_VIDMM_TEST);
    if (skip(Layout != NULL, "Cannot allocate layout snapshot\n"))
        return;
    for (Segment = 0; Segment < DXGMMS2_VIDMM_TEST_SEGMENTS; ++Segment)
    {
        InitSegmentStatus(&Original);
        ok_eq_hex(Dxgmms2VidMmCoreQuerySegment(&State->Core, Segment, &Original), STATUS_SUCCESS);
        InitSegmentDesc(&Desc, 8 * Page, 4 * Page, DXGMMS2_VIDMM_SEGMENT_CPU_VISIBLE);
        ok_eq_hex(Dxgmms2VidMmCoreSetSegment(&State->Core, Segment, &Desc), STATUS_SUCCESS);
        InitReserveInfo(&Pinned, Page, Page, 0x9400);
        Pinned.Flags = DXGMMS2_VIDMM_RANGE_MOVABLE | DXGMMS2_VIDMM_RANGE_PINNED;
        Pinned.Flags |= Dxgmms2VidMmBlockSubmission << DXGMMS2_VIDMM_RANGE_BLOCK_SHIFT;
        ok_eq_hex(Dxgmms2VidMmCoreReserveFixed(&State->Core, Segment, Page, &Pinned), STATUS_SUCCESS);
        Pinned.OwnerCookie++;
        Pinned.Flags = 0;
        ok_eq_hex(Dxgmms2VidMmCoreReserveFixed(&State->Core, Segment, 3 * Page, &Pinned), STATUS_SUCCESS);
        InitReserveInfo(&First, 2 * Page, 2 * Page, 0x9402);
        ok_eq_ulonglong(SegmentUsedSize(State, Segment), 2 * Page);
        ok_eq_hex(Dxgmms2VidMmCoreReserve(&State->Core, Segment, &First, &Offset), STATUS_NO_MEMORY);
        ok_eq_hex(Dxgmms2VidMmCoreBeginReclaimWithLayout(&State->Core, Segment, &First, &Offset, &Pressure, Layout), STATUS_NO_MEMORY);
        ok_eq_ulonglong(Pressure.Limit, 4 * Page);
        ok_eq_ulonglong(Pressure.Used, 2 * Page);
        ok_eq_ulonglong(Pressure.Free, 2 * Page);
        ok_eq_ulonglong(Pressure.Held, 0);
        ok_eq_ulonglong(Pressure.LargestFree, 0);
        ok_eq_ulonglong(Pressure.LargestReclaimable, 0);
        ok_eq_ulonglong(Pressure.Blocked[Dxgmms2VidMmBlockSubmission], Page);
        ok_eq_ulonglong(Pressure.Blocked[Dxgmms2VidMmBlockOther], Page);
        ok_eq_ulong(Layout->Count, 2);
        ok_eq_ulong(Layout->Omitted, 0);
        ok_eq_ulonglong(Layout->Ranges[0].Offset, Page);
        ok_eq_ulonglong(Layout->Ranges[0].Size, Page);
        ok_eq_ulong(Layout->Ranges[0].Kind, Dxgmms2VidMmBlockSubmission);
        ok_eq_ulonglong(Layout->Ranges[1].Offset, 3 * Page);
        ok_eq_ulong(Layout->Ranges[1].Kind, Dxgmms2VidMmBlockOther);

        ok_eq_hex(Dxgmms2VidMmCoreSetRangeState(&State->Core, Segment, 0x9400, 0,
                                              DXGMMS2_VIDMM_RANGE_MOVABLE), STATUS_SUCCESS);
        InitReserveInfo(&Second, 4 * Page, 2 * Page, 0x9403);
        ok_eq_hex(Dxgmms2VidMmCoreBeginReclaim(&State->Core, Segment, &Second, &Offset, &Pressure), STATUS_NO_MEMORY);
        ok_eq_ulonglong(Pressure.LargestFree, 0);
        ok_eq_ulonglong(Pressure.LargestReclaimable, 2 * Page);
        ok_eq_ulonglong(Pressure.Blocked[Dxgmms2VidMmBlockSubmission], 0);
        ok_eq_hex(Dxgmms2VidMmCoreBeginReclaimWithLayout(&State->Core, Segment, &First, &Offset, &Pressure, Layout), STATUS_SUCCESS);
        ok_eq_ulonglong(Pressure.Limit, 0);
        ok_eq_ulong(Layout->Count, 0);
        ok_eq_ulonglong(Offset, 0);
        InitReserveInfo(&Second, First.Size, First.Alignment, 0x9403);
        ok_eq_hex(Dxgmms2VidMmCoreBeginReclaimWithLayout(&State->Core, Segment, &Second, &Offset, &Pressure, Layout), STATUS_NO_MEMORY);
        ok_eq_ulonglong(Pressure.Held, 2 * Page);
        ok_eq_ulonglong(Pressure.Used, 2 * Page);
        ok_eq_ulonglong(Pressure.Free, Page);
        ok_eq_ulonglong(Pressure.LargestReclaimable, 0);
        ok_eq_ulong(Layout->Count, 3);
        ok_eq_ulonglong(Layout->Ranges[0].Offset, 0);
        ok_eq_ulonglong(Layout->Ranges[0].Size, 2 * Page);
        ok_eq_ulong(Layout->Ranges[0].Kind, DXGMMS2_VIDMM_LAYOUT_HOLD);
        ok_eq_ulonglong(Layout->Ranges[1].Offset, Page);
        ok_eq_ulong(Layout->Ranges[1].Kind, DXGMMS2_VIDMM_LAYOUT_MOVABLE);

        ok_eq_hex(Dxgmms2VidMmCoreEndReclaim(&State->Core, Segment, First.OwnerCookie, FALSE), STATUS_SUCCESS);
        ok_eq_ulonglong(SegmentUsedSize(State, Segment), 2 * Page);
        ok_eq_hex(Dxgmms2VidMmCoreBeginReclaim(&State->Core, Segment, &Second, &Offset, NULL), STATUS_SUCCESS);
        ok_eq_ulonglong(Offset, 0);
        ok_eq_hex(Dxgmms2VidMmCoreEndReclaim(&State->Core, Segment, Second.OwnerCookie, FALSE), STATUS_SUCCESS);
        ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, Segment, 0x9400), STATUS_SUCCESS);
        ok_eq_hex(Dxgmms2VidMmCoreRelease(&State->Core, Segment, 0x9401), STATUS_SUCCESS);

        InitSegmentDesc(&Desc, Original.Size, Original.CommitLimit, Original.Flags);
        ok_eq_hex(Dxgmms2VidMmCoreSetSegment(&State->Core, Segment, &Desc), STATUS_SUCCESS);
    }
    ExFreePoolWithTag(Layout, TAG_DXGMMS2_VIDMM_TEST);
}

/*
 * A full record pool is a property of this bookkeeping, not of the segments.
 * Reporting it as a full segment would send the caller off to evict something
 * while space was still free, so the pool grows on demand instead.
 */
static VOID
TestRecordPoolGrowsOnDemand(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    ULONGLONG Offset = MAXULONGLONG;
    ULONG Index;
    NTSTATUS NtStatus;

    ok_eq_ulong(State->Core.OverflowRangeCount, 0UL);

    /* Exactly enough placements to drain the preallocated pool. */
    for (Index = 0; Index < DXGMMS2_VIDMM_TEST_POOL; ++Index)
    {
        NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x6000 + Index, &Offset);
        ok_eq_hex(NtStatus, STATUS_SUCCESS);
    }
    ok_eq_ulong(State->Core.LiveRangeCount, (ULONG)DXGMMS2_VIDMM_TEST_POOL);
    ok_eq_ulong(State->Core.OverflowRangeCount, 0UL);

    /* The segment still has room, so this must succeed from overflow. */
    NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x6100, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulong(State->Core.OverflowRangeCount, 1UL);
    NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x6101, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulong(State->Core.OverflowRangeCount, 2UL);

    /* Releasing an overflow record frees it rather than leaking it. */
    NtStatus = Dxgmms2VidMmCoreRelease(&State->Core, 0, 0x6100);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulong(State->Core.OverflowRangeCount, 1UL);

    {
        ULONGLONG Cookies[DXGMMS2_VIDMM_TEST_BATCH];
        ULONG Count = Dxgmms2VidMmCoreReleaseAll(&State->Core, Cookies, RTL_NUMBER_OF(Cookies));

        ok_eq_ulong(Count, (ULONG)DXGMMS2_VIDMM_TEST_POOL + 1);
        ok_eq_ulong(State->Core.OverflowRangeCount, 0UL);
        ok_eq_ulong(State->Core.LiveRangeCount, 0UL);
    }
}

/*
 * By contract the owner is stopped only after dxgkrnl has released every
 * placement.  A survivor is reclaimed rather than leaked, and stopping returns
 * the core to its pre-start state so the adapter can be started again.
 */
static VOID
TestStopReclaimsAndRestarts(
    _Inout_ PDXGMMS2_VIDMM_TEST_STATE State)
{
    DXGMMS2_VIDMM_SEGMENT_DESC_V1 Desc;
    ULONGLONG Offset = MAXULONGLONG;
    NTSTATUS NtStatus;

    { NTSTATUS Observed = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x7001, &Offset); ok_eq_hex(Observed, STATUS_SUCCESS); }
    { NTSTATUS Observed = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x7002, &Offset); ok_eq_hex(Observed, STATUS_SUCCESS); }
    ok(State->Core.LiveRangeCount != 0, "placements are live before stop\n");

    Dxgmms2VidMmCoreStop(&State->Core);
    ok_eq_ulong(State->Core.LiveRangeCount, 0UL);
    ok_eq_ulong(State->Core.OverflowRangeCount, 0UL);
    ok_eq_ulong(State->Core.SegmentCount, 0UL);

    /* A stopped ledger takes nothing, and stopping again is harmless. */
    NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x7003, &Offset);
    ok_eq_hex(NtStatus, STATUS_INVALID_PARAMETER);
    Dxgmms2VidMmCoreStop(&State->Core);

    NtStatus = Dxgmms2VidMmCoreStart(&State->Core, DXGMMS2_VIDMM_TEST_SEGMENTS);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    InitSegmentDesc(&Desc, DXGMMS2_VIDMM_TEST_SEGMENT_SIZE, 0, 0);
    NtStatus = Dxgmms2VidMmCoreSetSegment(&State->Core, 0, &Desc);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);

    /* The restarted ledger hands out virgin space from the beginning again. */
    NtStatus = ReserveSimple(State, 0, DXGMMS2_VIDMM_TEST_PAGE, 0x7004, &Offset);
    ok_eq_hex(NtStatus, STATUS_SUCCESS);
    ok_eq_ulonglong(Offset, 0ULL);

    Dxgmms2VidMmCoreStop(&State->Core);
}

START_TEST(Dxgmms2VidMm)
{
    PDXGMMS2_VIDMM_TEST_STATE State;

    State = ExAllocatePoolWithTag(NonPagedPool, sizeof(*State), TAG_DXGMMS2_VIDMM_TEST);
    ok(State != NULL, "vidmm test state allocation failed\n");
    if (State == NULL)
        return;
    RtlZeroMemory(State, sizeof(*State));

    TestStartAndSegmentDescription(State);
    TestLowestGapFirst(State);
    TestFirstFitReusesHoles(State);
    TestAlignmentAndCommitLimit(State);
    TestSegmentRedescriptionIsGuarded(State);
    TestEvictionRanking(State);
    TestMovableRegionAndRelocate(State);
    TestPhysicalReclaimWindow(State);
    TestUnretiredUploadHold(State);
    TestUnretiredDownloadInReclaimWindow(State);
    TestFragmentedPhysicalReclaim(State);
    TestRecordPoolGrowsOnDemand(State);
    TestStopReclaimsAndRestarts(State);

    ExFreePoolWithTag(State, TAG_DXGMMS2_VIDMM_TEST);
}

/* EOF */
