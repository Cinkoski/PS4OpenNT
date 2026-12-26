#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/directx/ps4softgpu/dma.c").read_text()
cache_type = re.search(
    r"^typedef struct _SOFTGPU_GPUVA_READ_CACHE.*?^} SOFTGPU_GPUVA_READ_CACHE, "
    r"\*PSOFTGPU_GPUVA_READ_CACHE;",
    source,
    re.MULTILINE | re.DOTALL,
).group()
release = re.search(
    r"^static VOID\nSoftGpuGpuVaReadCacheRelease\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
).group()
read_cached = re.search(
    r"^static BOOLEAN\nSoftGpuReadGpuVaCached\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
).group()
execute = re.search(
    r"^static VOID\nSoftGpuExecuteDmaBuffer\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
).group()
assert "SoftGpuReadGpuVaCached" in execute
assert "SoftGpuGpuVaReadCacheRelease" in execute

fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define _In_
#define _Inout_
#define _Out_opt_
#define _Out_writes_bytes_(n)
#define BOOLEAN int
#define CONST const
#define FALSE 0
#define TRUE 1
#define VOID void
#define PVOID void *
#define PUCHAR unsigned char *
#define ULONG uint32_t
#define PULONG ULONG *
#define ULONGLONG uint64_t
#define PULONGLONG ULONGLONG *
#define LONGLONG int64_t
#define SIZE_T size_t
#define PAGE_SIZE 4096
#define SOFTGPU_GPUVA_LIMIT (1ULL << 48)
#define SOFTGPU_GPUVA_LEVELS 4
#define SOFTGPU_GPUVA_EXECUTE 1
#define SoftGpuGpuVaExecute SOFTGPU_GPUVA_EXECUTE
#define MmCached 0
#define RtlCopyMemory memcpy
#define min(a,b) ((a) < (b) ? (a) : (b))
typedef struct { ULONGLONG QuadPart; } PHYSICAL_ADDRESS;
typedef struct { ULONGLONG PhysicalAddress; ULONG EntryCount; } SOFTGPU_GPUVA_ROOT;
typedef struct { int unused; } SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef SOFTGPU_GPUVA_ROOT *PSOFTGPU_GPUVA_ROOT;
static unsigned char Page0[PAGE_SIZE], Page1[PAGE_SIZE];
static ULONG Maps, Unmaps, Walks;
static BOOLEAN FailWalk;
static PVOID MmMapIoSpace(PHYSICAL_ADDRESS address, SIZE_T size, int cache)
{
    (void)size; (void)cache;
    ++Maps;
    if (address.QuadPart == 0x1000)
        return Page0;
    if (address.QuadPart == 0x2000)
        return Page1;
    return NULL;
}
static VOID MmUnmapIoSpace(PVOID mapping, SIZE_T size)
{ assert(size == PAGE_SIZE && mapping); ++Unmaps; }
static BOOLEAN SoftGpuWalkGpuVaPage(PSOFTGPU_DEVICE device,
    ULONGLONG root, ULONG entries, ULONGLONG gpu_va, ULONG access,
    ULONGLONG *physical, BOOLEAN *zero, PULONG fault_level)
{
    (void)device; (void)root; (void)entries; (void)access; (void)fault_level;
    ++Walks;
    if (FailWalk)
        return FALSE;
    *zero = FALSE;
    *physical = ((gpu_va & ~(ULONGLONG)(PAGE_SIZE - 1)) == 0x1000 ? 0x1000 : 0x2000) |
                (gpu_va & (PAGE_SIZE - 1));
    return TRUE;
}
""" + cache_type + "\n" + release + "\n" + read_cached + r"""
int main(void)
{
    SOFTGPU_DEVICE device;
    SOFTGPU_GPUVA_ROOT root = {.PhysicalAddress=1, .EntryCount=1};
    SOFTGPU_GPUVA_READ_CACHE cache = {0};
    unsigned char output[32];
    memset(Page0, 0x5a, sizeof(Page0));
    memset(Page1, 0xa5, sizeof(Page1));

    for (ULONG offset = 0; offset < 256; offset += 16)
        assert(SoftGpuReadGpuVaCached(&device, &root, 0x1010 + offset,
                                      output, 16, NULL, NULL, &cache));
    assert(Maps == 1 && Unmaps == 0 && Walks == 16);
    assert(SoftGpuReadGpuVaCached(&device, &root, 0x2010,
                                  output, 16, NULL, NULL, &cache));
    assert(Maps == 2 && Unmaps == 1 && Walks == 17 && output[0] == 0xa5);
    FailWalk = TRUE;
    assert(!SoftGpuReadGpuVaCached(&device, &root, 0x2010,
                                   output, 16, NULL, NULL, &cache));
    SoftGpuGpuVaReadCacheRelease(&cache);
    SoftGpuGpuVaReadCacheRelease(&cache);
    assert(Unmaps == 2 && cache.Mapping == NULL);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "gpuva-read-cache.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(path), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
