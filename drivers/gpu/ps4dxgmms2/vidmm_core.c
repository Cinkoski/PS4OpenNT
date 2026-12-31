/*
 * PROJECT:     LiberNT WDDM 2.x Graphics Memory Manager and Scheduler
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Video memory segment ownership core
 */

#include "vidmm_core.h"

#include <debug.h>

static BOOLEAN
Dxgmms2VidMmAlignUp(
    _In_ ULONGLONG Value,
    _In_ ULONGLONG Alignment,
    _Out_ PULONGLONG Result)
{
    ULONGLONG Aligned;

    *Result = 0;
    if (Alignment == 0)
        Alignment = 1;
    if ((Alignment & (Alignment - 1)) != 0)
        return FALSE;
    if (Value > MAXULONGLONG - (Alignment - 1))
        return FALSE;
    Aligned = (Value + Alignment - 1) & ~(Alignment - 1);
    *Result = Aligned;
    return TRUE;
}

/*
 * A placement record.  The pre-allocated pool is the fast path; when it is
 * empty the core allocates one, because a full record pool is a property of
 * this bookkeeping and must never be reported as a full segment — the caller
 * would then evict from a segment that has space, or fail with space free
 * elsewhere.
 */
static PDXGMMS2_VIDMM_RANGE
Dxgmms2VidMmAcquireRange(
    _Inout_ PDXGMMS2_VIDMM_CORE Core)
{
    PDXGMMS2_VIDMM_RANGE Range;

    if (!IsListEmpty(&Core->FreeRangeList))
    {
        Range = CONTAINING_RECORD(RemoveHeadList(&Core->FreeRangeList), DXGMMS2_VIDMM_RANGE, Entry);
        Range->Overflow = FALSE;
        return Range;
    }
    Range = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Range), DXGMMS2_VIDMM_RANGE_TAG);
    if (Range == NULL)
        return NULL;
    RtlZeroMemory(Range, sizeof(*Range));
    Range->Overflow = TRUE;
    Core->OverflowRangeCount++;
    return Range;
}

static VOID
Dxgmms2VidMmReleaseRange(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _Inout_ PDXGMMS2_VIDMM_RANGE Range)
{
    if (Range->Overflow)
    {
        ASSERT(Core->OverflowRangeCount != 0);
        Core->OverflowRangeCount--;
        ExFreePoolWithTag(Range, DXGMMS2_VIDMM_RANGE_TAG);
        return;
    }
    RtlZeroMemory(Range, sizeof(*Range));
    InsertTailList(&Core->FreeRangeList, &Range->Entry);
}

static PDXGMMS2_VIDMM_SEGMENT
Dxgmms2VidMmSegment(
    _In_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex)
{
    if (!Core->Started || SegmentIndex >= Core->SegmentCount)
        return NULL;
    if (!Core->Segments[SegmentIndex].Valid)
        return NULL;
    return &Core->Segments[SegmentIndex];
}

static ULONGLONG
Dxgmms2VidMmPlacementLimit(
    _In_ const DXGMMS2_VIDMM_SEGMENT *Segment)
{
    if (Segment->CommitLimit != 0 && Segment->CommitLimit < Segment->Size)
        return Segment->CommitLimit;
    return Segment->Size;
}

static ULONGLONG
Dxgmms2VidMmRangeEnd(_In_ const DXGMMS2_VIDMM_RANGE *Range)
{
    return Range->Offset + Range->AlignedSize;
}

static PDXGMMS2_VIDMM_RANGE
Dxgmms2VidMmNextRange(
    _In_ const DXGMMS2_VIDMM_SEGMENT *Segment,
    _Inout_ PLIST_ENTRY *Placement,
    _Inout_ PLIST_ENTRY *Reclaim,
    _In_ BOOLEAN OrderByEnd)
{
    PDXGMMS2_VIDMM_RANGE A = *Placement == &Segment->RangeList ? NULL :
        CONTAINING_RECORD(*Placement, DXGMMS2_VIDMM_RANGE, Entry);
    PDXGMMS2_VIDMM_RANGE B = *Reclaim == &Segment->ReclaimList ? NULL :
        CONTAINING_RECORD(*Reclaim, DXGMMS2_VIDMM_RANGE, Entry);

    if (A != NULL &&
        (B == NULL || (OrderByEnd ? Dxgmms2VidMmRangeEnd(A) <= Dxgmms2VidMmRangeEnd(B) :
                                 A->Offset <= B->Offset)))
    {
        *Placement = (*Placement)->Flink;
        return A;
    }
    if (B != NULL)
        *Reclaim = (*Reclaim)->Flink;
    return B;
}

static VOID
Dxgmms2VidMmInsertRange(_Inout_ PLIST_ENTRY Head, _Inout_ PDXGMMS2_VIDMM_RANGE Range)
{
    PLIST_ENTRY Entry;

    for (Entry = Head->Blink; Entry != Head; Entry = Entry->Blink)
    {
        if (CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry)->Offset <= Range->Offset)
            break;
    }
    InsertTailList(Entry->Flink, &Range->Entry);
}

static VOID
Dxgmms2VidMmInsertPlacement(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _Inout_ PDXGMMS2_VIDMM_SEGMENT Segment,
    _Inout_ PDXGMMS2_VIDMM_RANGE Range)
{
    ASSERT(Range->AlignedSize <= Dxgmms2VidMmPlacementLimit(Segment) - Segment->UsedSize);
    Dxgmms2VidMmInsertRange(&Segment->RangeList, Range);
    if (Dxgmms2VidMmRangeEnd(Range) > Segment->BumpOffset)
        Segment->BumpOffset = Dxgmms2VidMmRangeEnd(Range);
    Segment->UsedSize += Range->AlignedSize;
    Segment->RangeCount++;
    Core->LiveRangeCount++;
}

static BOOLEAN
Dxgmms2VidMmRangeListOverlaps(
    _In_ const LIST_ENTRY *Head,
    _In_ ULONGLONG Start,
    _In_ ULONGLONG End)
{
    PLIST_ENTRY Entry;

    for (Entry = Head->Flink; Entry != Head; Entry = Entry->Flink)
    {
        PDXGMMS2_VIDMM_RANGE Range = CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry);

        if (Range->Offset >= End)
            break;
        if (Start < Dxgmms2VidMmRangeEnd(Range))
            return TRUE;
    }
    return FALSE;
}

static BOOLEAN
Dxgmms2VidMmFindFreeRegion(
    _In_ const DXGMMS2_VIDMM_SEGMENT *Segment,
    _In_ ULONGLONG Limit,
    _In_ ULONGLONG Size,
    _In_ ULONGLONG Alignment,
    _In_ ULONGLONG AvoidOffset,
    _In_ ULONGLONG AvoidEnd,
    _Out_ PULONGLONG OutOffset)
{
    PLIST_ENTRY Placement = Segment->RangeList.Flink;
    PLIST_ENTRY Reclaim = Segment->ReclaimList.Flink;
    ULONGLONG Cursor = 0;

    for (;;)
    {
        PDXGMMS2_VIDMM_RANGE Range = Dxgmms2VidMmNextRange(Segment, &Placement, &Reclaim, FALSE);
        ULONGLONG GapEnd = Range == NULL ? Limit : Range->Offset;
        ULONGLONG Candidate;

        if (Cursor < GapEnd &&
            Dxgmms2VidMmAlignUp(Cursor, Alignment, &Candidate) &&
            (AvoidOffset == AvoidEnd || Candidate >= AvoidEnd ||
             (Candidate <= AvoidOffset && Size <= AvoidOffset - Candidate) ||
             Dxgmms2VidMmAlignUp(AvoidEnd, Alignment, &Candidate)) &&
            Candidate <= GapEnd && Size <= GapEnd - Candidate)
        {
            *OutOffset = Candidate;
            return TRUE;
        }
        if (Range == NULL)
            return FALSE;
        ASSERT(Dxgmms2VidMmRangeEnd(Range) <= Limit);
        if (Dxgmms2VidMmRangeEnd(Range) > Cursor)
            Cursor = Dxgmms2VidMmRangeEnd(Range);
    }
}

VOID
Dxgmms2VidMmCoreInitialize(
    _Out_ PDXGMMS2_VIDMM_CORE Core,
    _In_reads_(PoolCount) PDXGMMS2_VIDMM_RANGE RangePool,
    _In_ ULONG PoolCount)
{
    ULONG Index;

    RtlZeroMemory(Core, sizeof(*Core));
    InitializeListHead(&Core->FreeRangeList);
    Core->RangePool = RangePool;
    Core->RangePoolCount = PoolCount;
    if (RangePool == NULL)
        return;
    RtlZeroMemory(RangePool, PoolCount * sizeof(DXGMMS2_VIDMM_RANGE));
    for (Index = 0; Index < PoolCount; ++Index)
        InsertTailList(&Core->FreeRangeList, &RangePool[Index].Entry);
}

NTSTATUS
Dxgmms2VidMmCoreStart(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentCount)
{
    ULONG Index;

    if (SegmentCount == 0 || SegmentCount > DXGMMS2_VIDMM_MAX_SEGMENTS)
        return STATUS_INVALID_PARAMETER;
    if (Core->Started)
        return STATUS_INVALID_DEVICE_STATE;
    if (Core->RangePool == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (Index = 0; Index < SegmentCount; ++Index)
    {
        RtlZeroMemory(&Core->Segments[Index], sizeof(Core->Segments[Index]));
        InitializeListHead(&Core->Segments[Index].RangeList);
        InitializeListHead(&Core->Segments[Index].ReclaimList);
    }
    Core->SegmentCount = SegmentCount;
    Core->Started = TRUE;
    return STATUS_SUCCESS;
}

VOID
Dxgmms2VidMmCoreStop(
    _Inout_ PDXGMMS2_VIDMM_CORE Core)
{
    ULONG Index;

    if (!Core->Started)
        return;
    /*
     * By contract the owner is stopped only after dxgkrnl has released every
     * placement.  Reclaim whatever is left so no record leaks, but say so:
     * a survivor means the two sides disagreed about who still holds space,
     * and that must not be silent.
     */
    if (Core->LiveRangeCount != 0)
        DPRINT1("Dxgmms2VidMmCoreStop: %lu placement(s) still held at stop\n", Core->LiveRangeCount);
    for (Index = 0; Index < Core->SegmentCount; ++Index)
    {
        PDXGMMS2_VIDMM_SEGMENT Segment = &Core->Segments[Index];

        while (!IsListEmpty(&Segment->RangeList))
        {
            PLIST_ENTRY Entry = RemoveHeadList(&Segment->RangeList);
            PDXGMMS2_VIDMM_RANGE Range = CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry);

            Dxgmms2VidMmReleaseRange(Core, Range);
        }
        if (!IsListEmpty(&Segment->ReclaimList))
            DPRINT1("Dxgmms2VidMmCoreStop: segment %lu still has pending reclaim\n", Index);
        while (!IsListEmpty(&Segment->ReclaimList))
        {
            PLIST_ENTRY Entry = RemoveHeadList(&Segment->ReclaimList);

            Dxgmms2VidMmReleaseRange(Core, CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry));
        }
        Segment->UsedSize = 0;
        Segment->BumpOffset = 0;
        Segment->RangeCount = 0;
        Segment->Valid = FALSE;
    }
    Core->LiveRangeCount = 0;
    Core->SegmentCount = 0;
    Core->Started = FALSE;
}

NTSTATUS
Dxgmms2VidMmCoreSetSegment(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ const DXGMMS2_VIDMM_SEGMENT_DESC_V1 *Desc)
{
    PDXGMMS2_VIDMM_SEGMENT Segment;

    if (!Core->Started || SegmentIndex >= Core->SegmentCount)
        return STATUS_INVALID_PARAMETER;
    if (Desc->Size == 0 && Desc->Flags != 0)
        return STATUS_INVALID_PARAMETER;
    if (Desc->CommitLimit != 0 && Desc->CommitLimit > Desc->Size)
        return STATUS_INVALID_PARAMETER;
    Segment = &Core->Segments[SegmentIndex];
    /* Redescribing a segment that already holds placements would invalidate
     * every offset dxgkrnl handed out from it. */
    if (Segment->Valid &&
        (Segment->RangeCount != 0 || !IsListEmpty(&Segment->ReclaimList)))
        return STATUS_INVALID_DEVICE_STATE;
    Segment->Size = Desc->Size;
    Segment->CommitLimit = Desc->CommitLimit;
    Segment->Flags = Desc->Flags;
    Segment->UsedSize = 0;
    Segment->BumpOffset = 0;
    Segment->Valid = TRUE;
    return STATUS_SUCCESS;
}

/*
 * Dxgmms2VidMmCoreReserve
 *
 * Take the lowest gap that fits, then the space above the last range. The
 * range list must stay sorted for that first-fit search.
 */
NTSTATUS
Dxgmms2VidMmCoreReserve(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ const DXGMMS2_VIDMM_RESERVE_INFO_V1 *Info,
    _Out_ PULONGLONG OutOffset)
{
    PDXGMMS2_VIDMM_SEGMENT Segment;
    PDXGMMS2_VIDMM_RANGE Range;
    ULONGLONG Limit;
    ULONGLONG AlignedSize;
    ULONGLONG Candidate;

    *OutOffset = 0;
    Segment = Dxgmms2VidMmSegment(Core, SegmentIndex);
    if (Segment == NULL)
        return STATUS_INVALID_PARAMETER;
    if (Info->Size == 0 || Info->OwnerCookie == 0)
        return STATUS_INVALID_PARAMETER;
    if (!Dxgmms2VidMmAlignUp(Info->Size, Info->Alignment, &AlignedSize))
        return STATUS_INVALID_PARAMETER;

    Limit = Dxgmms2VidMmPlacementLimit(Segment);
    if (Segment->UsedSize > Limit || AlignedSize > Limit - Segment->UsedSize)
        return STATUS_NO_MEMORY;
    if (!Dxgmms2VidMmFindFreeRegion(Segment, Limit, AlignedSize, Info->Alignment, 0, 0, &Candidate))
        return STATUS_NO_MEMORY;

    Range = Dxgmms2VidMmAcquireRange(Core);
    if (Range == NULL)
    {
        /* Only a genuine system pool failure reaches here, and it is not a
         * segment-space condition: say so rather than reporting NO_MEMORY,
         * which would send the caller off to evict something. */
        DPRINT1("Dxgmms2VidMmCoreReserve: no pool for a placement record (%lu live, %lu overflow)\n", Core->LiveRangeCount, Core->OverflowRangeCount);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    Range->Offset = Candidate;
    Range->AlignedSize = AlignedSize;
    Range->OwnerCookie = Info->OwnerCookie;
    Range->SegmentIndex = SegmentIndex;
    Range->Priority = Info->Priority;
    Range->Flags = Info->Flags;

    Dxgmms2VidMmInsertPlacement(Core, Segment, Range);
    *OutOffset = Candidate;
    return STATUS_SUCCESS;
}

/*
 * Dxgmms2VidMmCoreReserveFixed
 *
 * Records a placement at a caller-chosen offset.  The bump cursor only ever
 * looks forward, so it is moved past the range; the space below stays
 * reachable through the first-fit gap search.
 */
NTSTATUS
Dxgmms2VidMmCoreReserveFixed(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ ULONGLONG Offset,
    _In_ const DXGMMS2_VIDMM_RESERVE_INFO_V1 *Info)
{
    PDXGMMS2_VIDMM_SEGMENT Segment;
    PDXGMMS2_VIDMM_RANGE Range;
    ULONGLONG Limit;
    ULONGLONG End;

    Segment = Dxgmms2VidMmSegment(Core, SegmentIndex);
    if (Segment == NULL)
        return STATUS_INVALID_PARAMETER;
    if (Info->Size == 0 || Info->OwnerCookie == 0)
        return STATUS_INVALID_PARAMETER;
    Limit = Dxgmms2VidMmPlacementLimit(Segment);
    if (Offset > Limit || Info->Size > Limit - Offset)
        return STATUS_INVALID_PARAMETER;
    End = Offset + Info->Size;

    if (Dxgmms2VidMmRangeListOverlaps(&Segment->RangeList, Offset, End) ||
        Dxgmms2VidMmRangeListOverlaps(&Segment->ReclaimList, Offset, End))
        return STATUS_CONFLICTING_ADDRESSES;

    Range = Dxgmms2VidMmAcquireRange(Core);
    if (Range == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Range->Offset = Offset;
    Range->AlignedSize = Info->Size;
    Range->OwnerCookie = Info->OwnerCookie;
    Range->SegmentIndex = SegmentIndex;
    Range->Priority = Info->Priority;
    Range->Flags = Info->Flags;
    Dxgmms2VidMmInsertPlacement(Core, Segment, Range);
    return STATUS_SUCCESS;
}

NTSTATUS
Dxgmms2VidMmCoreRelease(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ ULONGLONG OwnerCookie)
{
    PDXGMMS2_VIDMM_SEGMENT Segment;
    PLIST_ENTRY Entry;

    Segment = Dxgmms2VidMmSegment(Core, SegmentIndex);
    if (Segment == NULL || OwnerCookie == 0)
        return STATUS_INVALID_PARAMETER;
    for (Entry = Segment->RangeList.Flink; Entry != &Segment->RangeList; Entry = Entry->Flink)
    {
        PDXGMMS2_VIDMM_RANGE Range = CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry);

        if (Range->OwnerCookie != OwnerCookie)
            continue;
        RemoveEntryList(&Range->Entry);
        ASSERT(Segment->UsedSize >= Range->AlignedSize);
        Segment->UsedSize -= Range->AlignedSize;
        Segment->RangeCount--;
        Core->LiveRangeCount--;
        Dxgmms2VidMmReleaseRange(Core, Range);
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_FOUND;
}

NTSTATUS
Dxgmms2VidMmCoreSetRangeState(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ ULONGLONG OwnerCookie,
    _In_ LONG Priority,
    _In_ ULONG Flags)
{
    PDXGMMS2_VIDMM_SEGMENT Segment;
    PLIST_ENTRY Entry;

    Segment = Dxgmms2VidMmSegment(Core, SegmentIndex);
    if (Segment == NULL || OwnerCookie == 0)
        return STATUS_INVALID_PARAMETER;
    for (Entry = Segment->RangeList.Flink; Entry != &Segment->RangeList; Entry = Entry->Flink)
    {
        PDXGMMS2_VIDMM_RANGE Range = CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry);

        if (Range->OwnerCookie != OwnerCookie)
            continue;
        Range->Priority = Priority;
        Range->Flags = Flags;
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_FOUND;
}

NTSTATUS
Dxgmms2VidMmCoreQuerySegment(
    _In_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _Inout_ DXGMMS2_VIDMM_SEGMENT_STATUS_V1 *Status)
{
    PDXGMMS2_VIDMM_SEGMENT Segment = Dxgmms2VidMmSegment((PDXGMMS2_VIDMM_CORE)Core, SegmentIndex);

    if (Segment == NULL)
        return STATUS_INVALID_PARAMETER;
    Status->Size = Segment->Size;
    Status->CommitLimit = Dxgmms2VidMmPlacementLimit(Segment);
    Status->UsedSize = Segment->UsedSize;
    Status->BumpOffset = Segment->BumpOffset;
    Status->PlacementCount = Segment->RangeCount;
    Status->Flags = Segment->Flags;
    return STATUS_SUCCESS;
}

/*
 * Lowest-priority resident placement, skipping anything the caller has
 * marked as pinned.  Offered content is the preferred victim, and an idle
 * placement goes before an active one of the same priority.
 */
BOOLEAN
Dxgmms2VidMmCoreFindEvictionCandidate(
    _In_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ ULONG ExcludeFlags,
    _Out_ PULONGLONG OutOwnerCookie)
{
    PDXGMMS2_VIDMM_SEGMENT Segment = Dxgmms2VidMmSegment((PDXGMMS2_VIDMM_CORE)Core, SegmentIndex);
    PDXGMMS2_VIDMM_RANGE Victim = NULL;
    PLIST_ENTRY Entry;

    *OutOwnerCookie = 0;
    if (Segment == NULL)
        return FALSE;
    for (Entry = Segment->RangeList.Flink; Entry != &Segment->RangeList; Entry = Entry->Flink)
    {
        PDXGMMS2_VIDMM_RANGE Range = CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry);
        BOOLEAN RangeOffered;
        BOOLEAN VictimOffered;

        if ((Range->Flags & ExcludeFlags) != 0)
            continue;
        RangeOffered = ((Range->Flags & DXGMMS2_VIDMM_RANGE_OFFERED) != 0);
        if (Victim == NULL)
        {
            Victim = Range;
            continue;
        }
        VictimOffered = ((Victim->Flags & DXGMMS2_VIDMM_RANGE_OFFERED) != 0);
        if ((RangeOffered && !VictimOffered) ||
            (RangeOffered == VictimOffered && Range->Priority < Victim->Priority) ||
            (RangeOffered == VictimOffered && Range->Priority == Victim->Priority &&
             (Range->Flags & ~Victim->Flags & DXGMMS2_VIDMM_RANGE_IDLE) != 0))
            Victim = Range;
    }
    if (Victim == NULL)
        return FALSE;
    *OutOwnerCookie = Victim->OwnerCookie;
    return TRUE;
}

static BOOLEAN
Dxgmms2VidMmRangeIsMovable(
    _In_ const DXGMMS2_VIDMM_RANGE *Range)
{
    return (Range->Flags & (DXGMMS2_VIDMM_RANGE_MOVABLE | DXGMMS2_VIDMM_RANGE_PINNED)) == DXGMMS2_VIDMM_RANGE_MOVABLE;
}

/* Bytes the eviction has to copy: an active placement is copied back too. */
static ULONGLONG
Dxgmms2VidMmEvictionCost(
    _In_ const DXGMMS2_VIDMM_RANGE *Range)
{
    return (Range->Flags & DXGMMS2_VIDMM_RANGE_IDLE) != 0 ? Range->AlignedSize : 2 * Range->AlignedSize;
}

NTSTATUS
Dxgmms2VidMmCoreFindMovableRegion(
    _In_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ ULONGLONG Size,
    _In_ ULONGLONG Alignment,
    _Out_ PULONGLONG OutOffset)
{
    PDXGMMS2_VIDMM_SEGMENT Segment = Dxgmms2VidMmSegment(Core, SegmentIndex);
    PLIST_ENTRY First;
    PLIST_ENTRY Last;
    PLIST_ENTRY NextPlacement;
    PLIST_ENTRY NextReclaim;
    PLIST_ENTRY BlockingReclaim;
    ULONGLONG AlignedSize;
    ULONGLONG Limit;
    ULONGLONG Start = 0;
    ULONGLONG Aligned;
    ULONGLONG Cost = 0;
    ULONGLONG BestCost = MAXULONGLONG;
    ULONG Fixed = 0;
    BOOLEAN Found = FALSE;

    *OutOffset = 0;
    if (Segment == NULL || Size == 0)
        return STATUS_INVALID_PARAMETER;
    if (!Dxgmms2VidMmAlignUp(Size, Alignment, &AlignedSize))
        return STATUS_INVALID_PARAMETER;
    Limit = Dxgmms2VidMmPlacementLimit(Segment);
    if (AlignedSize > Limit)
        return STATUS_NO_MEMORY;

    First = Segment->RangeList.Flink;
    Last = First;
    NextPlacement = First;
    NextReclaim = Segment->ReclaimList.Flink;
    BlockingReclaim = NextReclaim;
    for (;;)
    {
        PDXGMMS2_VIDMM_RANGE Next;

        if (!Dxgmms2VidMmAlignUp(Start, Alignment, &Aligned) || Aligned > Limit - AlignedSize)
            break;
        while (Last != &Segment->RangeList &&
               CONTAINING_RECORD(Last, DXGMMS2_VIDMM_RANGE, Entry)->Offset < Aligned + AlignedSize)
        {
            PDXGMMS2_VIDMM_RANGE Range = CONTAINING_RECORD(Last, DXGMMS2_VIDMM_RANGE, Entry);

            if (!Dxgmms2VidMmRangeIsMovable(Range))
                Fixed++;
            Cost += Dxgmms2VidMmEvictionCost(Range);
            Last = Last->Flink;
        }
        while (First != Last)
        {
            PDXGMMS2_VIDMM_RANGE Range = CONTAINING_RECORD(First, DXGMMS2_VIDMM_RANGE, Entry);

            if (Range->Offset + Range->AlignedSize > Aligned)
                break;
            if (!Dxgmms2VidMmRangeIsMovable(Range))
                Fixed--;
            Cost -= Dxgmms2VidMmEvictionCost(Range);
            First = First->Flink;
        }
        while (BlockingReclaim != &Segment->ReclaimList &&
               Dxgmms2VidMmRangeEnd(CONTAINING_RECORD(BlockingReclaim, DXGMMS2_VIDMM_RANGE, Entry)) <= Aligned)
        {
            BlockingReclaim = BlockingReclaim->Flink;
        }
        if (Fixed == 0 && (!Found || Cost < BestCost) &&
            (BlockingReclaim == &Segment->ReclaimList ||
             CONTAINING_RECORD(BlockingReclaim, DXGMMS2_VIDMM_RANGE, Entry)->Offset >= Aligned + AlignedSize))
        {
            Found = TRUE;
            BestCost = Cost;
            *OutOffset = Aligned;
            if (Cost == 0)
                break;
        }
        Next = Dxgmms2VidMmNextRange(Segment, &NextPlacement, &NextReclaim, TRUE);
        if (Next == NULL)
            break;
        Start = max(Start, Dxgmms2VidMmRangeEnd(Next));
    }
    return Found ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

static ULONGLONG
Dxgmms2VidMmAlignedGap(
    _In_ ULONGLONG Start,
    _In_ ULONGLONG End,
    _In_ ULONGLONG Alignment)
{
    ULONGLONG Aligned;

    if (!Dxgmms2VidMmAlignUp(Start, Alignment, &Aligned) || Aligned >= End)
        return 0;
    return (End - Aligned) & ~(Alignment - 1);
}

static VOID
Dxgmms2VidMmMeasurePressure(
    _In_ const DXGMMS2_VIDMM_SEGMENT *Segment,
    _In_ ULONGLONG Alignment,
    _Out_ PDXGMMS2_VIDMM_PRESSURE_V1 Pressure,
    _Inout_opt_ PDXGMMS2_VIDMM_LAYOUT_V1 Layout)
{
    PLIST_ENTRY Placement = Segment->RangeList.Flink;
    PLIST_ENTRY Reclaim = Segment->ReclaimList.Flink;
    ULONGLONG FreeEnd = 0, BarrierEnd = 0, HoldEnd = 0;

    C_ASSERT(Dxgmms2VidMmBlockCount <= DXGMMS2_VIDMM_BLOCK_CAPACITY);
    C_ASSERT(DXGMMS2_VIDMM_BLOCK_CAPACITY - 1 ==
             (DXGMMS2_VIDMM_RANGE_BLOCK_MASK >> DXGMMS2_VIDMM_RANGE_BLOCK_SHIFT));
    Pressure->Limit = Dxgmms2VidMmPlacementLimit(Segment);
    Pressure->Used = Segment->UsedSize;
    for (;;)
    {
        PLIST_ENTRY PreviousReclaim = Reclaim;
        const DXGMMS2_VIDMM_RANGE *Range =
            Dxgmms2VidMmNextRange(Segment, &Placement, &Reclaim, FALSE);
        ULONGLONG Start = Range != NULL ? Range->Offset : Pressure->Limit;
        ULONGLONG End = Range != NULL ? Dxgmms2VidMmRangeEnd(Range) : Start;
        BOOLEAN Hold = PreviousReclaim != Reclaim;
        BOOLEAN Movable = Range != NULL && !Hold && Dxgmms2VidMmRangeIsMovable(Range);
        ULONG Kind = DXGMMS2_VIDMM_LAYOUT_HOLD;

        if (Range != NULL && !Hold)
        {
            Kind = (Range->Flags & DXGMMS2_VIDMM_RANGE_BLOCK_MASK) >>
                   DXGMMS2_VIDMM_RANGE_BLOCK_SHIFT;
            if (Kind >= Dxgmms2VidMmBlockCount)
                Kind = Dxgmms2VidMmBlockOther;
            if (Movable)
                Kind = DXGMMS2_VIDMM_LAYOUT_MOVABLE;
        }
        if (Range != NULL && Layout != NULL)
        {
            if (Layout->Count < RTL_NUMBER_OF(Layout->Ranges))
            {
                ULONG Index = Layout->Count++;
                Layout->Ranges[Index].Offset = Start;
                Layout->Ranges[Index].Size = End - Start;
                Layout->Ranges[Index].Kind = Kind;
            }
            else
                Layout->Omitted++;
        }

        if (Start > FreeEnd)
            Pressure->Free += Start - FreeEnd;
        Pressure->LargestFree = max(Pressure->LargestFree,
                                    Dxgmms2VidMmAlignedGap(FreeEnd, Start, Alignment));
        FreeEnd = max(FreeEnd, End);

        if (!Movable)
        {
            Pressure->LargestReclaimable = max(Pressure->LargestReclaimable,
                                               Dxgmms2VidMmAlignedGap(BarrierEnd, Start, Alignment));
            BarrierEnd = max(BarrierEnd, End);
            if (Range == NULL)
                break;
            if (Hold)
            {
                if (End > HoldEnd)
                    Pressure->Held += End - max(Start, HoldEnd);
                HoldEnd = max(HoldEnd, End);
            }
            else
                Pressure->Blocked[Kind] += Range->AlignedSize;
        }
    }
}

/* A new reclaim window excludes any existing hold. A subsequent DMA hold
 * may overlap the window while copying a victim, without charging residency. */
NTSTATUS
Dxgmms2VidMmCoreBeginReclaimWithLayout(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ const DXGMMS2_VIDMM_RESERVE_INFO_V1 *Info,
    _Out_ PULONGLONG OutOffset,
    _Out_opt_ PDXGMMS2_VIDMM_PRESSURE_V1 Pressure,
    _Out_opt_ PDXGMMS2_VIDMM_LAYOUT_V1 Layout)
{
    PDXGMMS2_VIDMM_SEGMENT Segment = Dxgmms2VidMmSegment(Core, SegmentIndex);
    PDXGMMS2_VIDMM_RANGE Range;
    PLIST_ENTRY Entry;
    ULONGLONG Size;
    ULONGLONG Offset;
    NTSTATUS Status;

    *OutOffset = 0;
    if (Pressure != NULL)
        RtlZeroMemory(Pressure, sizeof(*Pressure));
    if (Layout != NULL)
    {
        ASSERT(Pressure != NULL);
        Layout->Count = Layout->Omitted = 0;
    }
    if (Segment == NULL || Info->OwnerCookie == 0 || Info->Size == 0 ||
        !Dxgmms2VidMmAlignUp(Info->Size, Info->Alignment, &Size))
        return STATUS_INVALID_PARAMETER;
    for (Entry = Segment->ReclaimList.Flink; Entry != &Segment->ReclaimList; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry)->OwnerCookie == Info->OwnerCookie)
            return STATUS_INVALID_DEVICE_STATE;
    }

    Status = Dxgmms2VidMmCoreFindMovableRegion(Core, SegmentIndex, Size, Info->Alignment, &Offset);
    if (Status == STATUS_NO_MEMORY && Pressure != NULL)
        Dxgmms2VidMmMeasurePressure(Segment, max(Info->Alignment, 1), Pressure, Layout);
    if (!NT_SUCCESS(Status))
        return Status;

    Range = Dxgmms2VidMmAcquireRange(Core);
    if (Range == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Range->Offset = Offset;
    Range->AlignedSize = Size;
    Range->OwnerCookie = Info->OwnerCookie;
    Range->SegmentIndex = SegmentIndex;
    Range->Priority = Info->Priority;
    Range->Flags = Info->Flags;
    ASSERT(!Dxgmms2VidMmRangeListOverlaps(&Segment->ReclaimList, Offset, Offset + Size));
    Dxgmms2VidMmInsertRange(&Segment->ReclaimList, Range);
    *OutOffset = Offset;
    return STATUS_SUCCESS;
}

NTSTATUS
Dxgmms2VidMmCoreHoldPlacement(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ ULONGLONG PlacementCookie,
    _In_ ULONGLONG HoldCookie)
{
    PDXGMMS2_VIDMM_SEGMENT Segment = Dxgmms2VidMmSegment(Core, SegmentIndex);
    PDXGMMS2_VIDMM_RANGE Placement = NULL, Hold;
    PLIST_ENTRY Entry;

    if (Segment == NULL || PlacementCookie == 0 || HoldCookie == 0)
        return STATUS_INVALID_PARAMETER;
    for (Entry = Segment->RangeList.Flink; Entry != &Segment->RangeList; Entry = Entry->Flink)
    {
        PDXGMMS2_VIDMM_RANGE Range = CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry);
        if (Range->OwnerCookie == PlacementCookie)
        {
            Placement = Range;
            break;
        }
    }
    if (Placement == NULL)
        return STATUS_NOT_FOUND;
    for (Entry = Segment->ReclaimList.Flink; Entry != &Segment->ReclaimList; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry)->OwnerCookie == HoldCookie)
            return STATUS_INVALID_DEVICE_STATE;
    }

    Hold = Dxgmms2VidMmAcquireRange(Core);
    if (Hold == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Hold->Offset = Placement->Offset;
    Hold->AlignedSize = Placement->AlignedSize;
    Hold->OwnerCookie = HoldCookie;
    Hold->SegmentIndex = SegmentIndex;
    Hold->Priority = Placement->Priority;
    Hold->Flags = Placement->Flags;
    Dxgmms2VidMmInsertRange(&Segment->ReclaimList, Hold);
    return STATUS_SUCCESS;
}

NTSTATUS
Dxgmms2VidMmCoreEndReclaim(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ ULONGLONG OwnerCookie,
    _In_ BOOLEAN Commit)
{
    PDXGMMS2_VIDMM_SEGMENT Segment = Dxgmms2VidMmSegment(Core, SegmentIndex);
    PLIST_ENTRY Entry;

    if (Segment == NULL || OwnerCookie == 0)
        return STATUS_INVALID_PARAMETER;
    for (Entry = Segment->ReclaimList.Flink; Entry != &Segment->ReclaimList; Entry = Entry->Flink)
    {
        PDXGMMS2_VIDMM_RANGE Range = CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry);
        NTSTATUS Status = STATUS_SUCCESS;

        if (Range->OwnerCookie != OwnerCookie)
            continue;
        RemoveEntryList(&Range->Entry);
        if (Commit &&
            (Dxgmms2VidMmRangeListOverlaps(&Segment->RangeList, Range->Offset, Dxgmms2VidMmRangeEnd(Range)) ||
             Dxgmms2VidMmRangeListOverlaps(&Segment->ReclaimList, Range->Offset, Dxgmms2VidMmRangeEnd(Range))))
            Status = STATUS_CONFLICTING_ADDRESSES;
        if (Commit && NT_SUCCESS(Status))
            Dxgmms2VidMmInsertPlacement(Core, Segment, Range);
        else
            Dxgmms2VidMmReleaseRange(Core, Range);
        return Status;
    }
    return STATUS_NOT_FOUND;
}

NTSTATUS
Dxgmms2VidMmCoreRelocate(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _In_ ULONG SegmentIndex,
    _In_ ULONGLONG OwnerCookie,
    _In_ ULONGLONG Alignment,
    _In_ ULONGLONG AvoidOffset,
    _In_ ULONGLONG AvoidSize,
    _Out_ PULONGLONG OutOffset)
{
    PDXGMMS2_VIDMM_SEGMENT Segment = Dxgmms2VidMmSegment(Core, SegmentIndex);
    PDXGMMS2_VIDMM_RANGE Range = NULL;
    PLIST_ENTRY Entry;
    ULONGLONG Candidate;

    *OutOffset = 0;
    if (Segment == NULL || OwnerCookie == 0 || AvoidOffset > MAXULONGLONG - AvoidSize)
        return STATUS_INVALID_PARAMETER;
    for (Entry = Segment->RangeList.Flink; Entry != &Segment->RangeList; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry)->OwnerCookie == OwnerCookie)
        {
            Range = CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry);
            break;
        }
    }
    if (Range == NULL)
        return STATUS_NOT_FOUND;

    if (!Dxgmms2VidMmFindFreeRegion(Segment, Dxgmms2VidMmPlacementLimit(Segment),
                                    Range->AlignedSize, Alignment,
                                    AvoidOffset, AvoidOffset + AvoidSize, &Candidate))
        return STATUS_NO_MEMORY;

    RemoveEntryList(&Range->Entry);
    Range->Offset = Candidate;
    Dxgmms2VidMmInsertRange(&Segment->RangeList, Range);
    if (Candidate + Range->AlignedSize > Segment->BumpOffset)
        Segment->BumpOffset = Candidate + Range->AlignedSize;
    *OutOffset = Candidate;
    return STATUS_SUCCESS;
}

ULONG
Dxgmms2VidMmCoreReleaseAll(
    _Inout_ PDXGMMS2_VIDMM_CORE Core,
    _Out_writes_to_(Capacity, return) PULONGLONG OwnerCookies,
    _In_ ULONG Capacity)
{
    ULONG Count = 0;
    ULONG Index;

    if (!Core->Started)
        return 0;
    for (Index = 0; Index < Core->SegmentCount && Count < Capacity; ++Index)
    {
        PDXGMMS2_VIDMM_SEGMENT Segment = &Core->Segments[Index];

        while (Count < Capacity && !IsListEmpty(&Segment->RangeList))
        {
            PLIST_ENTRY Entry = RemoveHeadList(&Segment->RangeList);
            PDXGMMS2_VIDMM_RANGE Range = CONTAINING_RECORD(Entry, DXGMMS2_VIDMM_RANGE, Entry);

            OwnerCookies[Count++] = Range->OwnerCookie;
            ASSERT(Segment->UsedSize >= Range->AlignedSize);
            Segment->UsedSize -= Range->AlignedSize;
            Segment->RangeCount--;
            Core->LiveRangeCount--;
            Dxgmms2VidMmReleaseRange(Core, Range);
        }
    }
    return Count;
}

/* EOF */
