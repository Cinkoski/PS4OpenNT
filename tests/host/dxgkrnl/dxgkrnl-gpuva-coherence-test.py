#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The GPU must snoop every page of a segment that the CPU maps cached."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/directx/dxgkrnl/gpuva.c").read_text()


def function(name):
    match = re.search(rf"^static \w+\n{name}\([^;{{]*\)\n\{{.*?^\}}$", source, re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"Could not extract {name}")
    return match.group()


fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>

#define _In_
#define _In_opt_
#define _Out_
#define TRUE 1
#define FALSE 0
#define GPUVA_PAGE_SIZE 4096ULL
#define GPUVA_START_ADDRESS 0x100000ULL
#define GPUVA_RESERVATION_ALIGNMENT 0x10000ULL
#define STATUS_SUCCESS 0
#define STATUS_NO_MEMORY (-1)
#define STATUS_INSUFFICIENT_RESOURCES (-2)
#define STATUS_GRAPHICS_INVALID_ALLOCATION_USAGE (-3)
#define NT_SUCCESS(status) ((status) >= 0)
#define ASSERT assert
#define MAXULONGLONG UINT64_MAX
#define RtlZeroMemory(p, n) memset(p, 0, n)

typedef int32_t NTSTATUS;
typedef uint8_t BOOLEAN;
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG, *PULONGLONG, D3DGPU_VIRTUAL_ADDRESS;
typedef union
{
    struct
    {
        ULONGLONG Valid : 1, Zero : 1, CacheCoherent : 1, ReadOnly : 1, NoExecute : 1, Segment : 5;
        ULONGLONG PageAddress;
    };
    ULONGLONG Flags;
} DXGK_PTE;
typedef struct { DXGK_PTE Entries[16]; } DXGKRNL_GPUVA_PAGE_TABLE, *PDXGKRNL_GPUVA_PAGE_TABLE;
typedef struct { struct { BOOLEAN CacheCoherent; } Flags; } DXGKRNL_SEGMENT, *PDXGKRNL_SEGMENT;
typedef struct
{
    void *Segments;
    ULONG SegmentCount;
    BOOLEAN PageTableLevelsValid;
    struct { BOOLEAN CacheCoherentMemorySupported, ReadOnlyMemorySupported, NoExecuteMemorySupported; } GpuMmuCaps;
} DXGKRNL_ADAPTER, *PDXGKRNL_ADAPTER;
typedef struct { PDXGKRNL_ADAPTER Adapter; void *hRootPageTable; int GpuVaLock; } DXGKRNL_PROCESS, *PDXGKRNL_PROCESS;
typedef struct { BOOLEAN Cached, SysMem64KBacking; ULONG SegmentId; void *SystemMemory; } DXGKVMM_ALLOCATION, *PDXGKVMM_ALLOCATION;
typedef struct { BOOLEAN Write, Execute, Zero, NoAccess; } D3DDDIGPUVIRTUALADDRESS_PROTECTION_TYPE;
typedef struct { int unused; } DXGKRNL_GPUVA_RANGE, *PDXGKRNL_GPUVA_RANGE;

static DXGKRNL_GPUVA_PAGE_TABLE Table;
static DXGKRNL_GPUVA_RANGE SystemRange;

#define GpuVaAllocRange() (&SystemRange)
#define GpuVaFreeRange(range) ((void)(range))
#define ExAcquireFastMutex(lock) ((void)(lock))
#define ExReleaseFastMutex(lock) ((void)(lock))
#define GpuVaEnsureRootPageTable(process) STATUS_SUCCESS
#define GpuVaAddressSpaceEnd(process) (1ULL << 40)
#define GpuVaFindFreeRegion(process, start, end, size, align) (start)
#define GpuVaGetLeafTable(process, address, allocate) (&Table)
#define GpuVaPteIndexFor(adapter, address, level) ((ULONG)((address) / GPUVA_PAGE_SIZE % 16))
#define GpuVaMarkChunkPage(leaf, index, chunk) ((void)(chunk))
#define GpuVaPteAddress(address) ((address) / GPUVA_PAGE_SIZE)
#define GpuVaNotifyPageTableUpdate(process, leaf, index, count, address) STATUS_SUCCESS
#define GpuVaClearPteSpan(process, address, size) ((void)(size))
#define GpuVaWriteZeroTableSpan(process, root, start, end, done) STATUS_SUCCESS
#define GpuVaInsertSystemRangeLocked(process, range, address, size, scratch) ((void)(scratch))
#define DxgkGpuVaRecordEvent(type, address, size, extra) ((void)(address))

static BOOLEAN GpuVaAllocationPageAddress(PDXGKVMM_ALLOCATION Allocation, ULONGLONG Offset, PULONG SegmentId,
                                          PULONGLONG PageAddress)
{
    *SegmentId = Allocation->SegmentId;
    *PageAddress = Offset / GPUVA_PAGE_SIZE;
    return TRUE;
}

""" + "\n\n".join(function(name) for name in (
    "GpuVaSegmentIsCoherent", "GpuVaWritePteSpan", "GpuVaMapSegmentWindow")) + r"""

static BOOLEAN AllocationPte(PDXGKRNL_PROCESS Process, ULONG Segment, BOOLEAN Cached)
{
    static char Memory;
    DXGKVMM_ALLOCATION Allocation = {Cached, FALSE, Segment, Segment ? NULL : &Memory};
    const D3DDDIGPUVIRTUALADDRESS_PROTECTION_TYPE Write = {.Write = TRUE};

    memset(&Table, 0, sizeof(Table));
    assert(GpuVaWritePteSpan(Process, 0, 2 * GPUVA_PAGE_SIZE, &Allocation, 0, Write) == STATUS_SUCCESS);
    assert(Table.Entries[1].Valid && Table.Entries[1].Segment == Segment);
    assert(Table.Entries[0].CacheCoherent == Table.Entries[1].CacheCoherent);
    return Table.Entries[0].CacheCoherent;
}

static BOOLEAN WindowPte(PDXGKRNL_PROCESS Process, ULONG Segment)
{
    D3DGPU_VIRTUAL_ADDRESS Address;

    memset(&Table, 0, sizeof(Table));
    assert(GpuVaMapSegmentWindow(Process, Segment, 0, GPUVA_PAGE_SIZE, GPUVA_PAGE_SIZE, FALSE, &Address) == STATUS_SUCCESS);
    assert(Table.Entries[0].Valid && Table.Entries[0].Segment == Segment);
    return Table.Entries[0].CacheCoherent;
}

int main(void)
{
    DXGKRNL_SEGMENT Segments[2] = {{{TRUE}}, {{FALSE}}};
    DXGKRNL_ADAPTER Adapter = {Segments, 2, TRUE, {.CacheCoherentMemorySupported = TRUE}};
    DXGKRNL_PROCESS Process = {&Adapter, &Table, 0};

    /* The segment decides, also for an allocation that is not cached in system memory. */
    assert(AllocationPte(&Process, 1, FALSE) && AllocationPte(&Process, 1, TRUE) && WindowPte(&Process, 1));
    assert(!AllocationPte(&Process, 2, FALSE) && !WindowPte(&Process, 2));
    assert(AllocationPte(&Process, 2, TRUE));
    /* System memory: the allocation decides. */
    assert(!AllocationPte(&Process, 0, FALSE) && AllocationPte(&Process, 0, TRUE) && WindowPte(&Process, 0));

    Segments[0].Flags.CacheCoherent = FALSE;
    assert(!AllocationPte(&Process, 1, FALSE) && !WindowPte(&Process, 1));
    Segments[0].Flags.CacheCoherent = TRUE;
    Adapter.GpuMmuCaps.CacheCoherentMemorySupported = FALSE;
    assert(!AllocationPte(&Process, 1, TRUE) && !WindowPte(&Process, 1) && !WindowPte(&Process, 0));

    assert(!GpuVaSegmentIsCoherent(&Adapter, 0) && !GpuVaSegmentIsCoherent(&Adapter, 3));
    Adapter.Segments = NULL;
    assert(!GpuVaSegmentIsCoherent(&Adapter, 1));
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "gpuva-coherence.c"
    executable = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                    "-Wno-unused-function", "-Wno-parentheses", str(path), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
print("PASS: page table entries of a cached segment make the GPU snoop")
