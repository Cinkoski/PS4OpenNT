#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""WddmCachedRam and WddmUnsnoopedRam: a cached segment is always snooped."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/directx/ps4gpu/platform_ps4gpu.c").read_text()


def function(name):
    match = re.search(rf"^(?:static )?\w+\n{name}\([^;{{]*\)\n\{{.*?^\}}$", source, re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"Could not extract {name}")
    return match.group()


fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <wchar.h>

#define _In_
#define _Inout_
#define VOID void
#define PAGED_CODE()
#define NT_SUCCESS(status) ((status) >= 0)
#define Ps4GpuLog(...) (++Lines)

typedef int32_t NTSTATUS;
typedef uint8_t BOOLEAN;
typedef uint32_t ULONG;
typedef enum { MmNonCached, MmCached, MmWriteCombined } MEMORY_CACHING_TYPE;
typedef struct { MEMORY_CACHING_TYPE FrameBufferCacheType; } SOFTGPU_DEVICE;
typedef struct { BOOLEAN UnsnoopedSlab; } PS4_GMC7_STATE, *PPS4_GMC7_STATE;

static int Lines, CachedRam, UnsnoopedRam; /* A negative value does not exist. */

static NTSTATUS Ps4GpuReadParameterDword(const wchar_t *Name, ULONG *Value)
{
    const int Setting = wcscmp(Name, L"WddmCachedRam") == 0 ? CachedRam : UnsnoopedRam;

    assert(Setting == CachedRam || wcscmp(Name, L"WddmUnsnoopedRam") == 0);
    if (Setting < 0)
        return -1;
    *Value = (ULONG)Setting;
    return 0;
}

""" + function("Ps4GpuConfigureUnsnoopedRam") + "\n\n" + function("SoftGpuPlatformSegmentCacheType") + r"""

int main(void)
{
    for (CachedRam = -1; CachedRam <= 2; ++CachedRam)
        for (UnsnoopedRam = -1; UnsnoopedRam <= 1; ++UnsnoopedRam)
        {
            SOFTGPU_DEVICE Device;
            PS4_GMC7_STATE Gmc = {2};

            Lines = 0;
            Device.FrameBufferCacheType = SoftGpuPlatformSegmentCacheType();
            assert(Device.FrameBufferCacheType == (CachedRam == 1 ? MmCached : MmWriteCombined));
            assert(Lines == (CachedRam > 0));
            Ps4GpuConfigureUnsnoopedRam(&Device, &Gmc);
            assert(Gmc.UnsnoopedSlab == (UnsnoopedRam == 1 && CachedRam != 1));
        }
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "segment-cache.c"
    executable = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", str(path), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
print("PASS: only WddmCachedRam=1 maps the segment cached, and a cached segment is snooped")
