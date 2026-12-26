#!/usr/bin/env python3
# PROJECT:     LiberNT graphics host tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Prefer a user-mode mapping for virtual Present operations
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

gpuva_source = (args.root / "drivers/directx/dxgkrnl/gpuva.c").read_text()
vidmm_source = (args.root / "drivers/directx/dxgkrnl/vidmm.c").read_text()

mapper = re.search(
    r"(?ms)^DxgkVidMmMapVirtualPresentAllocation\(.*?^\}", vidmm_source
)
if not mapper:
    raise RuntimeError("DxgkVidMmMapVirtualPresentAllocation not found")
assert "DxgkGpuVaPinPresentMapping" in mapper.group(0)
assert "Allocation->CreationGpuVirtualAddress" in mapper.group(0)


def extract(name, static=False):
    prefix = "static " if static else ""
    match = re.search(
        r"(?ms)^" + prefix + r"BOOLEAN\n" + name + r"\(.*?^\}", gpuva_source
    )
    if not match:
        raise RuntimeError(f"{name} not found")
    return match.group(0)


implementation = "\n\n".join((
    extract("GpuVaPresentMappingMatches", static=True),
    extract("DxgkGpuVaPinPresentMapping"),
))

fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t BOOLEAN;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef uintptr_t ULONG_PTR;
typedef int32_t LONG;
typedef void *HANDLE;
typedef ULONGLONG D3DGPU_VIRTUAL_ADDRESS;
typedef struct { int Unused; } DXGKRNL_ADAPTER, *PDXGKRNL_ADAPTER;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef struct { int Held; } FAST_MUTEX;
#define TRUE 1
#define FALSE 0
#define NULL ((void *)0)
#define _In_
#define _Out_
#define PAGED_CODE()
#define min(a, b) ((a) < (b) ? (a) : (b))
#define CONTAINING_RECORD(a, t, f) ((t *)((char *)(a) - offsetof(t, f)))

typedef enum {
    GpuVaStateFree,
    GpuVaStateReserved,
    GpuVaStateMapped
} DXGKRNL_GPUVA_STATE;

typedef struct {
    ULONG Write : 1;
    ULONG Execute : 1;
    ULONG Zero : 1;
    ULONG NoAccess : 1;
    ULONG SystemUseOnly : 1;
} PROTECTION;

typedef struct {
    ULONGLONG Handle;
    ULONGLONG Size;
    volatile LONG Destroying;
} DXGKVMM_ALLOCATION, *PDXGKVMM_ALLOCATION;

typedef struct {
    PDXGKVMM_ALLOCATION LogicalAllocation;
    PDXGKVMM_ALLOCATION BackingAllocation;
} DXGKRNL_GPUVA_BINDING, *PDXGKRNL_GPUVA_BINDING;

typedef struct {
    D3DGPU_VIRTUAL_ADDRESS GpuVirtualAddress;
    ULONGLONG SizeInBytes;
    ULONGLONG AllocationOffset;
    DXGKRNL_GPUVA_STATE State;
    HANDLE hAllocation;
    PDXGKRNL_GPUVA_BINDING Binding;
    PROTECTION Protection;
    LIST_ENTRY RangeListEntry;
} DXGKRNL_GPUVA_RANGE, *PDXGKRNL_GPUVA_RANGE;

typedef struct {
    FAST_MUTEX GpuVaLock;
    LIST_ENTRY GpuVaRangeList;
} DXGKRNL_PROCESS, *PDXGKRNL_PROCESS;

static D3DGPU_VIRTUAL_ADDRESS LastPinned;

static BOOLEAN
DxgkGpuVaPageTableReady(PDXGKRNL_ADAPTER Adapter, PDXGKRNL_PROCESS Process)
{
    (void)Adapter;
    (void)Process;
    return TRUE;
}

static BOOLEAN
GpuVaGetRangeEnd(D3DGPU_VIRTUAL_ADDRESS Address, ULONGLONG Size,
                 D3DGPU_VIRTUAL_ADDRESS *End)
{
    if (!Address || Size == 0 || Size > UINT64_MAX - Address)
        return FALSE;
    *End = Address + Size;
    return TRUE;
}

static void ExAcquireFastMutex(FAST_MUTEX *Lock) { ++Lock->Held; }
static void ExReleaseFastMutex(FAST_MUTEX *Lock) { assert(--Lock->Held >= 0); }

static LONG
InterlockedCompareExchange(volatile LONG *Target, LONG Exchange, LONG Compare)
{
    LONG Previous = *Target;
    if (Previous == Compare)
        *Target = Exchange;
    return Previous;
}

static BOOLEAN
GpuVaPinAcquire(PDXGKRNL_PROCESS Process, D3DGPU_VIRTUAL_ADDRESS Address,
                ULONGLONG Size, BOOLEAN Command)
{
    (void)Process;
    (void)Size;
    (void)Command;
    LastPinned = Address;
    return TRUE;
}

/* IMPLEMENTATION */

static DXGKRNL_ADAPTER Adapter;
static DXGKRNL_PROCESS Process;
static DXGKVMM_ALLOCATION Logical = { 0x4d4d4079, 0x220000, 0 };
static DXGKVMM_ALLOCATION Backing = { 0x1234, 0x220000, 0 };
static DXGKRNL_GPUVA_BINDING Binding = { &Logical, &Backing };
static DXGKRNL_GPUVA_RANGE Ranges[2];

static void
BuildMappings(const D3DGPU_VIRTUAL_ADDRESS *Addresses, const ULONGLONG *Sizes,
              const ULONGLONG *Handles, ULONG Count)
{
    ULONG Index;

    Process.GpuVaLock.Held = 0;
    Process.GpuVaRangeList.Flink = &Process.GpuVaRangeList;
    Process.GpuVaRangeList.Blink = &Process.GpuVaRangeList;
    for (Index = 0; Index < Count; ++Index)
    {
        DXGKRNL_GPUVA_RANGE *Range = &Ranges[Index];

        Range->GpuVirtualAddress = Addresses[Index];
        Range->SizeInBytes = Sizes[Index];
        Range->AllocationOffset = 0;
        Range->State = GpuVaStateMapped;
        Range->hAllocation = (HANDLE)(ULONG_PTR)Handles[Index];
        Range->Binding = &Binding;
        Range->Protection.Write = 1;
        Range->RangeListEntry.Blink = Process.GpuVaRangeList.Blink;
        Range->RangeListEntry.Flink = &Process.GpuVaRangeList;
        Process.GpuVaRangeList.Blink->Flink = &Range->RangeListEntry;
        Process.GpuVaRangeList.Blink = &Range->RangeListEntry;
    }
    LastPinned = 0;
}

static D3DGPU_VIRTUAL_ADDRESS
Pin(D3DGPU_VIRTUAL_ADDRESS Creation, D3DGPU_VIRTUAL_ADDRESS Address)
{
    D3DGPU_VIRTUAL_ADDRESS Out = 0;

    assert(DxgkGpuVaPinPresentMapping(
        &Adapter, &Process, Address, Creation, &Logical, &Backing, TRUE, &Out));
    assert(Process.GpuVaLock.Held == 0);
    return Out;
}

int main(void)
{
    const D3DGPU_VIRTUAL_ADDRESS Creation = 0x800003060000ULL;
    const D3DGPU_VIRTUAL_ADDRESS User = 0xb80208260000ULL;
    const D3DGPU_VIRTUAL_ADDRESS Addresses[] = { Creation, User };
    const ULONGLONG Full[] = { Backing.Size, Backing.Size };
    const ULONGLONG Handles[] = { Logical.Handle, Logical.Handle };
    D3DGPU_VIRTUAL_ADDRESS Out = 0;

    BuildMappings(Addresses, Full, Handles, 2);
    assert(Pin(Creation, 0) == User);
    assert(LastPinned == User);

    {
        const D3DGPU_VIRTUAL_ADDRESS Lower[] = { User, Creation + 0x400000000000ULL };
        const ULONGLONG LowerFull[] = { Backing.Size, Backing.Size };
        BuildMappings(Lower, LowerFull, Handles, 2);
        assert(Pin(Creation + 0x400000000000ULL, 0) == User);
    }

    BuildMappings(&Creation, Full, Handles, 1);
    assert(Pin(Creation, 0) == Creation);

    {
        const ULONGLONG Short[] = { Backing.Size, Backing.Size - 0x1000 };
        BuildMappings(Addresses, Short, Handles, 2);
        assert(Pin(Creation, 0) == Creation);
    }

    {
        const ULONGLONG Other[] = { Logical.Handle, Logical.Handle + 1 };
        BuildMappings(Addresses, Full, Other, 2);
        assert(Pin(Creation, 0) == Creation);
    }

    {
        const ULONGLONG NoMatch[] = { Logical.Handle + 1, Logical.Handle + 2 };
        BuildMappings(Addresses, Full, NoMatch, 2);
        LastPinned = 0;
        assert(!DxgkGpuVaPinPresentMapping(
            &Adapter, &Process, 0, Creation, &Logical, &Backing, TRUE, &Out));
        assert(Out == 0 && LastPinned == 0);
    }

    BuildMappings(Addresses, Full, Handles, 2);
    assert(Pin(Creation, Creation) == Creation);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    source_path = Path(directory) / "present-mapping.c"
    binary_path = Path(directory) / "present-mapping"
    source_path.write_text(fixture.replace("/* IMPLEMENTATION */", implementation))
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(source_path), "-o", str(binary_path)],
        check=True,
    )
    subprocess.run([str(binary_path)], check=True)

print("PASS: virtual Present pins the UMD mapping before the creation fallback")
