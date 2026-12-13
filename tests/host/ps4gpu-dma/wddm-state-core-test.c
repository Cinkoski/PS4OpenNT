/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Exercise PS4 WDDM page-table adoption and virtual DMA ownership
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

typedef void VOID;
typedef void *PVOID;
typedef size_t SIZE_T, *PSIZE_T;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int BOOLEAN;

#define NULL ((void *)0)
#define TRUE 1
#define FALSE 0
#define _In_
#define _In_opt_
#define _Inout_
#define _Out_
#define _In_reads_(count)
#define __inline inline

#include "ps4_wddm_state_core.h"

int main(void)
{
    int ProcessA, ProcessB;
    PS4_WDDM_TABLE_OWNER Owners[2] = {{0}};
    PVOID Copy, Stored = NULL;
    SIZE_T StoredSize = 0;

    assert(Ps4WddmClassifyTableOwnership(
               Owners, 2, &ProcessA, FALSE, 0x400000) ==
           Ps4WddmTableOwnershipAdoptable);

    Owners[0].Process = &ProcessA;
    Owners[0].CoverageBase = 0x400000;
    assert(Ps4WddmClassifyTableOwnership(
               Owners, 2, &ProcessA, FALSE, 0x400000) ==
           Ps4WddmTableOwnershipAdoptable);

    Owners[0].Initialized = TRUE;
    assert(Ps4WddmClassifyTableOwnership(
               Owners, 2, &ProcessA, FALSE, 0x400000) ==
           Ps4WddmTableOwnershipConflict);

    Owners[1] = Owners[0];
    assert(Ps4WddmClassifyTableOwnership(
               Owners, 2, &ProcessA, FALSE, 0x400000) ==
           Ps4WddmTableOwnershipInitialized);

    Owners[1].Process = &ProcessB;
    assert(Ps4WddmClassifyTableOwnership(
               Owners, 2, &ProcessA, FALSE, 0x400000) ==
           Ps4WddmTableOwnershipConflict);

    Copy = &ProcessA;
    Ps4WddmClaimVirtualDmaCopy(&Stored, &StoredSize, &Copy, 0x1000);
    assert(Copy == NULL && Stored == &ProcessA && StoredSize == 0x1000);
    assert(Ps4WddmTakeVirtualDmaCopy(&Stored, &StoredSize) == &ProcessA);
    assert(Stored == NULL && StoredSize == 0);
    assert(Ps4WddmTakeVirtualDmaCopy(&Stored, &StoredSize) == NULL);

    Copy = &ProcessB;
    Stored = &ProcessA;
    StoredSize = 0x1000;
    Ps4WddmClaimVirtualDmaCopy(&Stored, &StoredSize, &Copy, 0x2000);
    assert(Copy == &ProcessB && Stored == &ProcessA && StoredSize == 0x1000);
    return 0;
}
