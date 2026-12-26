#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Verify WDDM scheduler replay after DMA preemption
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/directx/dxgmms2/scheduler_core.c").read_text()


def extract(name):
    match = re.search(rf"^{name}\([^;{{]*\)\n\{{", source, re.MULTILINE)
    if not match:
        raise RuntimeError(f"could not find {name}")
    start = source.rfind("\n", 0, match.start() - 1) + 1
    depth = 0
    for index in range(match.end() - 1, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                end = index + 1
                break
    else:
        raise RuntimeError(f"unterminated {name}")
    return source[start:end]


functions = (
    "Dxgmms2SchedCoreInitializeEngine",
    "Dxgmms2SchedCoreEngine",
    "Dxgmms2SchedCoreCountReservations",
    "Dxgmms2SchedCoreInitialize",
    "Dxgmms2SchedCoreStart",
    "Dxgmms2SchedCoreAdmit",
    "Dxgmms2SchedCoreNextReady",
    "Dxgmms2SchedCoreClaim",
    "Dxgmms2SchedCoreFindClaim",
    "Dxgmms2SchedCorePublishDispatch",
    "Dxgmms2SchedCoreCompleteDispatch",
    "Dxgmms2SchedCoreNotifyCompletion",
    "Dxgmms2SchedCoreResetDispatched",
)

fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t ULONG;
typedef int32_t LONG;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG;
typedef int NTSTATUS;
typedef ULONG *PULONG;
typedef void VOID;
typedef unsigned char BOOLEAN;
typedef struct _LIST_ENTRY {
    struct _LIST_ENTRY *Flink, *Blink;
} LIST_ENTRY, *PLIST_ENTRY;
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000D)
#define STATUS_DEVICE_BUSY ((NTSTATUS)0x80000011)
#define STATUS_DEVICE_NOT_READY ((NTSTATUS)0xC00000A3)
#define STATUS_INVALID_DEVICE_STATE ((NTSTATUS)0xC0000184)
#define NT_SUCCESS(Status) ((Status) >= 0)
#define CONTAINING_RECORD(Address, Type, Field) \
    ((Type *)((char *)(Address) - offsetof(Type, Field)))
#define RTL_NUMBER_OF(Array) (sizeof(Array) / sizeof((Array)[0]))
#define In
#define Out
#define Inout
#define Outptr_result_maybenull
#define _In_
#define _Inout_
#define _Out_
#define _Out_writes_to_(a,b)
#define _Outptr_result_maybenull_
#define ASSERT assert
#define RtlZeroMemory(Dest, Size) memset((Dest), 0, (Size))

static void InitializeListHead(PLIST_ENTRY List)
{
    List->Flink = List->Blink = List;
}
static int IsListEmpty(const LIST_ENTRY *List)
{
    return List->Flink == List;
}
static void InsertTailList(PLIST_ENTRY List, PLIST_ENTRY Entry)
{
    Entry->Flink = List;
    Entry->Blink = List->Blink;
    List->Blink->Flink = Entry;
    List->Blink = Entry;
}
static __attribute__((unused)) void
InsertHeadList(PLIST_ENTRY List, PLIST_ENTRY Entry)
{
    Entry->Flink = List->Flink;
    Entry->Blink = List;
    List->Flink->Blink = Entry;
    List->Flink = Entry;
}
static void RemoveEntryList(PLIST_ENTRY Entry)
{
    Entry->Blink->Flink = Entry->Flink;
    Entry->Flink->Blink = Entry->Blink;
}
static __attribute__((unused)) LONG
InterlockedIncrement(volatile LONG *Value)
{
    return ++*Value;
}

#define DXGMMS2_SCHEDULER_MAX_ENGINES 8
#define DXGMMS2_SCHED_MAX_PACKETS 512
#define DXGMMS2_SCHED_MAX_DISPATCHED 2
#define DXGMMS2_SCHEDULER_ADMIT_UNBOUND_FENCE 1
#define DXGMMS2_SCHEDULER_ADMIT_VIRTUAL 2
#define DXGMMS2_SCHEDULER_ADMIT_PAGING 4
#define DXGMMS2_SCHEDULER_ADMIT_PRESENT 8
#define DXGMMS2_SCHEDULER_ADMIT_CONSUME_RESERVATION 16
#define DXGMMS2_SCHEDULER_ADMIT_PREFENCED 32

enum {
    Dxgmms2EngineIdle = 0,
    Dxgmms2EngineRunning,
    Dxgmms2EngineSubmitting,
    Dxgmms2EngineError = 8,
    Dxgmms2EngineResetting
};

typedef struct {
    ULONG Size, Version, Flags, EngineOrdinal;
    ULONGLONG PacketCookie, OwnerCookie;
    ULONG SubmissionFenceId, NodeOrdinal;
    LONG Priority;
} DXGMMS2_SCHEDULER_ADMIT_INFO_V1;

typedef struct {
    ULONG NodeOrdinal, EngineOrdinal, SubmissionFenceId, Flags;
    ULONGLONG PacketCookie, ClaimToken;
} DXGMMS2_SCHEDULER_CLAIM_V1;

typedef struct _DXGMMS2_SCHED_PACKET {
    LIST_ENTRY Entry;
    ULONGLONG PacketCookie, OwnerCookie, ClaimToken;
    ULONG SubmissionFenceId, NodeOrdinal;
    ULONGLONG DispatchSequence;
    ULONG Flags;
    LONG Priority;
    NTSTATUS DeferredStatus;
    BOOLEAN Dispatched, Claimed, Ready, FenceBound;
} DXGMMS2_SCHED_PACKET, *PDXGMMS2_SCHED_PACKET;

typedef struct {
    LIST_ENTRY RunQueue;
    ULONG PendingPacketCount, ReservedPacketCount, State;
    ULONG LastSubmittedFenceId, LastCompletedFenceId;
    volatile LONG NextFenceId;
    ULONGLONG NextClaimToken, LastDispatchedOwner;
} DXGMMS2_SCHED_ENGINE, *PDXGMMS2_SCHED_ENGINE;

typedef struct {
    DXGMMS2_SCHED_ENGINE Engines[DXGMMS2_SCHEDULER_MAX_ENGINES];
    ULONG EngineCount;
    LIST_ENTRY RetirementList, FreeList;
    ULONG RetirementCount, TotalPackets;
    ULONGLONG NextDispatchSequence;
    BOOLEAN AdmissionOpen, Started;
} DXGMMS2_SCHED_CORE, *PDXGMMS2_SCHED_CORE;

/* IMPLEMENTATION */

static void Dispatch(PDXGMMS2_SCHED_CORE Core, ULONGLONG Cookie, ULONG Fence)
{
    DXGMMS2_SCHEDULER_CLAIM_V1 Claim = {0};

    assert(Dxgmms2SchedCoreClaim(Core, 0, &Claim));
    assert(Claim.PacketCookie == Cookie);
    assert(Claim.SubmissionFenceId == Fence);
    assert(Dxgmms2SchedCorePublishDispatch(Core, 0, Claim.ClaimToken) ==
           STATUS_SUCCESS);
    PDXGMMS2_SCHED_PACKET Failed = NULL;
    assert(Dxgmms2SchedCoreCompleteDispatch(
               Core, 0, Claim.ClaimToken, STATUS_SUCCESS, &Failed) ==
           STATUS_SUCCESS);
    assert(Failed == NULL);
}

int main(void)
{
    DXGMMS2_SCHED_CORE Core;
    DXGMMS2_SCHED_PACKET Packets[2];
    PDXGMMS2_SCHED_PACKET Retired[2];
    PDXGMMS2_SCHED_PACKET Reset[2];
    ULONG Fence1, Fence2, Count;
    DXGMMS2_SCHEDULER_ADMIT_INFO_V1 Info = {0};

    Dxgmms2SchedCoreInitialize(&Core);
    assert(Dxgmms2SchedCoreStart(&Core, 1) == STATUS_SUCCESS);
    Info.PacketCookie = 101;
    Info.OwnerCookie = 201;
    Info.EngineOrdinal = 0;
    assert(Dxgmms2SchedCoreAdmit(&Core, &Info, &Packets[0], &Fence1) ==
           STATUS_SUCCESS);
    Info.PacketCookie = 102;
    Info.OwnerCookie = 201;
    assert(Dxgmms2SchedCoreAdmit(&Core, &Info, &Packets[1], &Fence2) ==
           STATUS_SUCCESS);
    assert(Fence1 == 1 && Fence2 == 2);

    Dispatch(&Core, 101, Fence1);
    Dispatch(&Core, 102, Fence2);

    Count = Dxgmms2SchedCoreNotifyCompletion(&Core, 0, Fence1, Retired, 2);
    assert(Count == 1 && Retired[0] == &Packets[0]);
    Count = Dxgmms2SchedCoreResetDispatched(&Core, 0, Reset, 2);
    assert(Count == 1 && Reset[0] == &Packets[1]);
    assert(Core.Engines[0].PendingPacketCount == 1);

    Dispatch(&Core, 102, Fence2);
    Count = Dxgmms2SchedCoreNotifyCompletion(&Core, 0, Fence2, Retired, 2);
    assert(Count == 1 && Retired[0] == &Packets[1]);
    assert(Core.TotalPackets == 0);
    assert(Core.Engines[0].LastCompletedFenceId == Fence2);
    return 0;
}
'''

implementation = "\n\n".join(extract(name) for name in functions)
with tempfile.TemporaryDirectory() as directory:
    source_path = Path(directory) / "scheduler-preemption.c"
    binary_path = Path(directory) / "scheduler-preemption"
    source_path.write_text(fixture.replace("/* IMPLEMENTATION */", implementation))
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(source_path), "-o", str(binary_path)],
        check=True)
    subprocess.run([str(binary_path)], check=True)

print("PASS: scheduler replays every preempted fence exactly once in original order")
