#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that victim choice counts the reload of placements still in use."""
import argparse
import pathlib
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
source = pathlib.Path(args.root).resolve() / 'drivers/directx/dxgmms2/vidmm_core.c'
interface = (pathlib.Path(args.root) / 'sdk/include/libernt/drivers/directx/dxgmms2.h').read_text()
constants = '\n'.join(line for line in interface.splitlines()
                      if line.startswith('#define DXGMMS2_VIDMM_RANGE_'))


def extract(text, start, end='\n}\n'):
    first = text.index(start)
    return text[first:text.index(end, first) + len(end)]


core = source.read_text()
fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define _In_
#define _Out_
#define TRUE 1
#define FALSE 0
#define MAXULONGLONG UINT64_MAX
#define max(a, b) ((a) > (b) ? (a) : (b))
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_NO_MEMORY (-2)
typedef int NTSTATUS, LONG;
typedef unsigned ULONG;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef unsigned char BOOLEAN, *PBOOLEAN;
typedef struct list { struct list *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
#define CONTAINING_RECORD(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
typedef struct
{
    LIST_ENTRY Entry;
    ULONGLONG Offset, AlignedSize, OwnerCookie;
    LONG Priority;
    ULONG Flags;
} DXGMMS2_VIDMM_RANGE, *PDXGMMS2_VIDMM_RANGE;
typedef struct { LIST_ENTRY RangeList, ReclaimList; ULONGLONG Size; }
    DXGMMS2_VIDMM_SEGMENT, *PDXGMMS2_VIDMM_SEGMENT, DXGMMS2_VIDMM_CORE, *PDXGMMS2_VIDMM_CORE;
#define Dxgmms2VidMmSegment(core, index) ((index) == 0 ? (core) : NULL)
#define Dxgmms2VidMmPlacementLimit(segment) ((segment)->Size)
#define Dxgmms2VidMmRangeEnd(range) ((range)->Offset + (range)->AlignedSize)
/* No reclaim hold exists in this test, so only placements are walked. */
static PDXGMMS2_VIDMM_RANGE Dxgmms2VidMmNextRange(PDXGMMS2_VIDMM_SEGMENT segment, PLIST_ENTRY *next,
                                                  PLIST_ENTRY *reclaim, BOOLEAN both)
{
    PLIST_ENTRY entry = *next;

    (void)reclaim;
    (void)both;
    if (entry == &segment->RangeList)
        return NULL;
    *next = entry->Flink;
    return CONTAINING_RECORD(entry, DXGMMS2_VIDMM_RANGE, Entry);
}
'''
harness = r'''
#define ACTIVE DXGMMS2_VIDMM_RANGE_MOVABLE
#define IDLE (DXGMMS2_VIDMM_RANGE_MOVABLE | DXGMMS2_VIDMM_RANGE_IDLE)
#define PINNED (DXGMMS2_VIDMM_RANGE_PINNED | IDLE)
static DXGMMS2_VIDMM_RANGE ranges[4];
static DXGMMS2_VIDMM_SEGMENT segment;

/* Four adjacent placements with owner cookies 1 to 4. */
static void Fill(const ULONG sizes[4], const ULONG flags[4])
{
    PLIST_ENTRY tail = &segment.RangeList;

    segment.Size = 0;
    segment.ReclaimList.Flink = &segment.ReclaimList;
    for (ULONG i = 0; i < 4; ++i)
    {
        ranges[i] = (DXGMMS2_VIDMM_RANGE){
            .Offset = segment.Size, .AlignedSize = sizes[i], .OwnerCookie = i + 1, .Flags = flags[i]
        };
        segment.Size += sizes[i];
        tail->Flink = &ranges[i].Entry;
        tail = tail->Flink;
    }
    tail->Flink = &segment.RangeList;
}
static ULONGLONG Region(ULONG size)
{
    ULONGLONG offset;

    if (Dxgmms2VidMmCoreFindMovableRegion(&segment, 0, size, 1, &offset) != STATUS_SUCCESS)
        return MAXULONGLONG;
    return offset;
}
static ULONGLONG Victim(ULONG exclude)
{
    ULONGLONG cookie;

    return Dxgmms2VidMmCoreFindEvictionCandidate(&segment, 0, exclude, &cookie) ? cookie : 0;
}

int main(void)
{
    /* With nothing idle, or everything idle, the choice is what it always was. */
    Fill((ULONG[]){4, 4, 2, 4}, (ULONG[]){ACTIVE, ACTIVE, ACTIVE, ACTIVE});
    assert(Region(2) == 8 && Region(4) == 0 && Region(8) == 0);
    Fill((ULONG[]){4, 4, 2, 4}, (ULONG[]){IDLE, IDLE, IDLE, IDLE});
    assert(Region(2) == 8 && Region(4) == 0 && Region(8) == 0);

    /* Same size: the idle one goes, wherever it is. */
    Fill((ULONG[]){4, 4, 4, 4}, (ULONG[]){ACTIVE, ACTIVE, IDLE, ACTIVE});
    assert(Region(4) == 8);
    /* 7 idle bytes cost less than 4 active ones, 9 cost more. */
    Fill((ULONG[]){4, 7, 4, 4}, (ULONG[]){ACTIVE, IDLE, ACTIVE, ACTIVE});
    assert(Region(4) == 4);
    Fill((ULONG[]){4, 9, 4, 4}, (ULONG[]){ACTIVE, IDLE, ACTIVE, ACTIVE});
    assert(Region(4) == 0);
    /* The cost leaves the window together with its placement. */
    Fill((ULONG[]){4, 4, 4, 4}, (ULONG[]){ACTIVE, ACTIVE, IDLE, IDLE});
    assert(Region(8) == 8);
    /* Idle never overrides a pin. */
    Fill((ULONG[]){4, 4, 4, 4}, (ULONG[]){ACTIVE, PINNED, ACTIVE, ACTIVE});
    assert(Region(4) == 0 && Region(8) == 8);
    Fill((ULONG[]){4, 4, 4, 4}, (ULONG[]){PINNED, PINNED, PINNED, PINNED});
    assert(Region(4) == MAXULONGLONG);

    /* Single victim: offered, then priority, then idle, then address. */
    Fill((ULONG[]){4, 4, 4, 4}, (ULONG[]){ACTIVE, ACTIVE, ACTIVE, ACTIVE});
    assert(Victim(0) == 1);
    ranges[2].Flags = IDLE;
    assert(Victim(0) == 3);
    ranges[2].Priority = 1;
    assert(Victim(0) == 1);
    ranges[2].Priority = 0;
    ranges[1].Flags = ACTIVE | DXGMMS2_VIDMM_RANGE_OFFERED;
    assert(Victim(0) == 2);
    assert(Victim(DXGMMS2_VIDMM_RANGE_OFFERED) == 3);
    ranges[2].Flags |= DXGMMS2_VIDMM_RANGE_PINNED;
    assert(Victim(DXGMMS2_VIDMM_RANGE_OFFERED | DXGMMS2_VIDMM_RANGE_PINNED) == 1);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    test = pathlib.Path(directory) / 'test.c'
    binary = test.with_suffix('')
    test.write_text(constants + fixture +
                    extract(core, 'static BOOLEAN\nDxgmms2VidMmAlignUp(') +
                    extract(core, 'BOOLEAN\nDxgmms2VidMmCoreFindEvictionCandidate(') +
                    extract(core, 'static BOOLEAN\nDxgmms2VidMmRangeIsMovable(') +
                    extract(core, 'static ULONGLONG\nDxgmms2VidMmEvictionCost(') +
                    extract(core, 'NTSTATUS\nDxgmms2VidMmCoreFindMovableRegion(') + harness)
    subprocess.run([args.cc, '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                    '-o', str(binary), str(test)], check=True)
    subprocess.run([str(binary)], check=True)
