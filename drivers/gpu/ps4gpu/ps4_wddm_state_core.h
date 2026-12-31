/*
 * PROJECT:     LiberNT PlayStation 4 GPU Display Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Testable WDDM page-table and DMA ownership transitions
 */

#ifndef _PS4_WDDM_STATE_CORE_H_
#define _PS4_WDDM_STATE_CORE_H_

typedef struct _PS4_WDDM_TABLE_OWNER
{
    PVOID Process;
    ULONGLONG CoverageBase;
    BOOLEAN Directory;
    BOOLEAN Initialized;
} PS4_WDDM_TABLE_OWNER;

typedef enum _PS4_WDDM_TABLE_OWNERSHIP
{
    Ps4WddmTableOwnershipConflict = 0,
    Ps4WddmTableOwnershipAdoptable,
    Ps4WddmTableOwnershipInitialized
} PS4_WDDM_TABLE_OWNERSHIP;

typedef enum _PS4_WDDM_SLOT_STATE
{
    Ps4WddmSlotFree = 0,
    Ps4WddmSlotHwInFlight,
    Ps4WddmSlotQueuedHw,
    Ps4WddmSlotQueuedSoftGpu
} PS4_WDDM_SLOT_STATE;

static __inline BOOLEAN
Ps4WddmSlotTransitionAllowed(
    _In_ PS4_WDDM_SLOT_STATE Current,
    _In_ PS4_WDDM_SLOT_STATE Next)
{
    if (Current == Next)
        return TRUE;

    switch (Current)
    {
    case Ps4WddmSlotFree:
        return Next == Ps4WddmSlotHwInFlight ||
               Next == Ps4WddmSlotQueuedHw ||
               Next == Ps4WddmSlotQueuedSoftGpu;

    case Ps4WddmSlotQueuedHw:
        return Next == Ps4WddmSlotHwInFlight ||
               Next == Ps4WddmSlotQueuedSoftGpu ||
               Next == Ps4WddmSlotFree;

    case Ps4WddmSlotQueuedSoftGpu:
        return Next == Ps4WddmSlotFree;

    case Ps4WddmSlotHwInFlight:
        return Next == Ps4WddmSlotQueuedHw ||
               Next == Ps4WddmSlotFree;

    default:
        return FALSE;
    }
}

static __inline BOOLEAN
Ps4WddmSetSlotState(
    _Inout_ PS4_WDDM_SLOT_STATE *State,
    _In_ PS4_WDDM_SLOT_STATE Next)
{
    if (State == NULL || !Ps4WddmSlotTransitionAllowed(*State, Next))
        return FALSE;

    *State = Next;
    return TRUE;
}

typedef enum _PS4_WDDM_ENGINE_WAIT_PLAN
{
    Ps4WddmEngineWaitNone = 0,  /* The other engine is done, or an earlier wait covers it. */
    Ps4WddmEngineWaitGpu,       /* Wait on the ring until the 32-bit fence is >= the last one. */
    Ps4WddmEngineWaitCpu        /* Do not submit until the other engine is done. */
} PS4_WDDM_ENGINE_WAIT_PLAN;

/*
 * How the next submission to one engine waits for the work of the other engine. LastFence is
 * the last one that work has, and WaitedFence the last one that this engine waited for. A ring
 * compares only 32 bits, so the CPU waits while the low half is about to wrap or has wrapped.
 */
static __inline PS4_WDDM_ENGINE_WAIT_PLAN
Ps4WddmPlanEngineWait(
    _In_ ULONGLONG LastFence,
    _In_ ULONGLONG CompletedFence,
    _In_ ULONGLONG WaitedFence,
    _In_ ULONGLONG FenceMcAddr)
{
    if (CompletedFence >= LastFence || WaitedFence >= LastFence)
        return Ps4WddmEngineWaitNone;
    if (FenceMcAddr == 0ULL || (FenceMcAddr & 3ULL) != 0ULL ||
        (LastFence >> 32) != (CompletedFence >> 32) ||
        (ULONG)LastFence >= 0xFFFF0000UL)
        return Ps4WddmEngineWaitCpu;
    return Ps4WddmEngineWaitGpu;
}

static __inline PS4_WDDM_TABLE_OWNERSHIP
Ps4WddmClassifyTableOwnership(
    _In_ const PS4_WDDM_TABLE_OWNER *Owners,
    _In_ ULONG Count,
    _In_opt_ PVOID Process,
    _In_ BOOLEAN Directory,
    _In_ ULONGLONG CoverageBase)
{
    BOOLEAN AnyInitialized = FALSE;
    BOOLEAN AnyUninitialized = FALSE;
    ULONG Index;

    if (Owners == NULL || Count == 0 || Process == NULL)
        return Ps4WddmTableOwnershipConflict;

    for (Index = 0; Index < Count; ++Index)
    {
        const PS4_WDDM_TABLE_OWNER *Owner = &Owners[Index];

        if (Owner->Process != NULL &&
            (Owner->Process != Process ||
             Owner->Directory != Directory ||
             Owner->CoverageBase != CoverageBase))
        {
            return Ps4WddmTableOwnershipConflict;
        }
        if (Owner->Initialized)
        {
            if (Owner->Process == NULL)
                return Ps4WddmTableOwnershipConflict;
            AnyInitialized = TRUE;
        }
        else
        {
            AnyUninitialized = TRUE;
        }
    }

    if (AnyInitialized && AnyUninitialized)
        return Ps4WddmTableOwnershipConflict;
    return AnyInitialized ? Ps4WddmTableOwnershipInitialized
                          : Ps4WddmTableOwnershipAdoptable;
}

static __inline VOID
Ps4WddmClaimVirtualDmaCopy(
    _Out_ PVOID *StoredCopy,
    _Out_ SIZE_T *StoredSize,
    _Inout_ PVOID *Copy,
    _In_ SIZE_T Size)
{
    if (*StoredCopy != NULL || *Copy == NULL || Size == 0)
        return;
    *StoredCopy = *Copy;
    *StoredSize = Size;
    *Copy = NULL;
}

static __inline PVOID
Ps4WddmTakeVirtualDmaCopy(
    _Inout_ PVOID *StoredCopy,
    _Inout_ SIZE_T *StoredSize)
{
    PVOID Copy = *StoredCopy;

    *StoredCopy = NULL;
    *StoredSize = 0;
    return Copy;
}

#endif /* _PS4_WDDM_STATE_CORE_H_ */
