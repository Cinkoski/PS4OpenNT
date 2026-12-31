#!/usr/bin/env python3
# PROJECT:     PS4OpenNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Query the kernel counters across driver versions, and write the statistics line
# COPYRIGHT:   Copyright 2026 PS4OpenNT contributors

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
kmd = args.root / "drivers/directx/ps4gpu"
uapi = (args.root / "sdk/include/ps4/ps4gpu_uapi.h").read_text()
platform = (kmd / "platform_ps4gpu.c").read_text()
umd = (args.root / "dll/directx/ps4d3d11/ps4d3d11.c").read_text()
stats = (args.root / "sdk/include/ps4/ps4_umd_stats.h").read_text()


def find(pattern, source):
    match = re.search(pattern, source, re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"Could not extract {pattern}")
    return match.group()


def function(name, source):
    return find(rf"^static \w+\n{name}\([^;{{]*\)\n\{{.*?^\}}$", source)


# A kernel driver that does not know an operation refuses it, so the user-mode driver sees a failure.
unknown = [find(r"^        default:\n.*?^    \}$", find(rf"^Ps4HwHandleEscape\(.*?^\}}$", path.read_text()))
           for path in kmd.glob("*.c") if re.search(r"^Ps4HwHandleEscape\(", path.read_text(), re.MULTILINE)]
assert len(unknown) == 1 and "return STATUS_INVALID_PARAMETER;" in unknown[0]
assert find(r"^SoftGpuPlatformEscape\(.*?^\}$", platform).rstrip("}\n").rstrip().endswith("Escape->PrivateDriverDataSize);")

escape = find(r"^SoftGpuPlatformEscape\(.*?^\}$", platform)
handlers = "\n".join(find(rf"^    if \(Hdr->Op == PS4GPU_ESCAPE_OP_QUERY_WDDM_{name}\)\n    \{{.*?^    \}}$", escape)
                     for name in ("TIMES", "COUNTS"))
types = "\n".join(
    re.findall(r"^#define PS4GPU_ESCAPE_(?:MAGIC|ABI_VERSION|OP_QUERY_WDDM_(?:TIMES|COUNTS)) .*$", uapi, re.MULTILINE) +
    [find(rf"^typedef struct _{name}\n\{{.*?^\}} {name}, \*P{name};$", uapi)
     for name in ("PS4GPU_ESCAPE_HEADER", "PS4GPU_ESCAPE_QUERY_WDDM_TIMES", "PS4GPU_ESCAPE_QUERY_WDDM_COUNTS")] +
    [find(r"^#define PS4_KERNEL_TIMES_TEXT .*?$", umd)])
# The host has 64-bit longs.
functions = "\n\n".join(function(name, umd) for name in (
    "Ps4QueryKernelCounters", "Ps4KernelCounterDeltas", "Ps4DescribeKernelTimes")).replace("%lu", "%u")

# Every buffer for the text has its full size, and the line keeps all of it.
assert umd.count("Ps4DescribeKernelTimes(Dev, Kernel, sizeof(Kernel));") == \
    umd.count("CHAR Kernel[PS4_KERNEL_TIMES_TEXT];") == 2
line_size = int(re.search(r"CHAR Line\[(\d+)\]", stats).group(1))
text_size = int(re.search(r"^#define PS4_KERNEL_TIMES_TEXT (\d+)U$", umd, re.MULTILINE).group(1))
line = "".join(re.findall(r'"([^"]*)"', re.search(r"_snprintf\(Line, sizeof\(Line\) - 1U,(.*?)Api, Name", stats,
                                                 re.DOTALL).group(1))).replace(r"\r\n", "\r\n")
assert f"%.{text_size - 1}s" in line
longest = line.replace(f"%.{text_size - 1}s", "x" * (text_size - 1)).replace("%.64s", "x" * 64)
longest = re.sub(r"%lu|%ld", "4294967295", longest).replace("%s", "opengl")
assert "%" not in longest and len(longest) < line_size, len(longest)

source = r"""
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define _In_
#define _Inout_
#define VOID void
#define FALSE 0
#define TRUE 1
#define APIENTRY
#define SUCCEEDED(hr) ((hr) >= 0)
#define NT_SUCCESS(status) ((status) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000D)
#define STATUS_DEVICE_NOT_READY ((NTSTATUS)0xC00000A3)
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#define ZeroMemory(p, n) memset(p, 0, n)
#define InterlockedExchange(target, value) __sync_lock_test_and_set(target, value)
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "%d: %s [%s]\n", __LINE__, #expr, Text); exit(1); } } while (0)

typedef void *PVOID, *HANDLE;
typedef char CHAR;
typedef int BOOL;
typedef int32_t LONG, NTSTATUS, HRESULT;
typedef uint32_t ULONG, UINT;
typedef uint64_t ULONGLONG;

""" + types + r"""

_Static_assert(sizeof(PS4GPU_ESCAPE_QUERY_WDDM_TIMES) == 88, "released size");
_Static_assert(sizeof(PS4GPU_ESCAPE_QUERY_WDDM_COUNTS) == 120, "released size");

typedef struct { HANDLE hDevice; PVOID pPrivateDriverData; UINT PrivateDriverDataSize; } D3DDDICB_ESCAPE;
typedef struct { struct { HANDLE handle; } hRTAdapter; } ADAPTER;
typedef struct
{
    struct { HRESULT (*pfnEscapeCb)(HANDLE Adapter, const D3DDDICB_ESCAPE *Escape); } KTCallbacks;
    struct { HANDLE handle; } hRTDevice;
    ADAPTER *Adapter;
} PS4_D3D11_DEVICE;

static char Text[PS4_KERNEL_TIMES_TEXT];
static ULONG LastKnownOp, Refused, Asked;
static ULONGLONG Count;
static NTSTATUS Ready;

static NTSTATUS Ps4WddmDmaQueryTimes(int *Wddm, PPS4GPU_ESCAPE_QUERY_WDDM_TIMES Times)
{
    (void)Wddm;
    if (Ready == 0)
        for (ULONGLONG *Field = &Times->GpuBusyUs, i = 0; Field <= &Times->Stalls; ++Field)
            *Field = Count * ++i;
    return Ready;
}
static NTSTATUS Ps4WddmDmaQueryCounts(int *Wddm, PPS4GPU_ESCAPE_QUERY_WDDM_COUNTS Counts)
{
    (void)Wddm;
    if (Ready == 0)
        for (ULONGLONG *Field = &Counts->StallsEngine, i = 10; Field <= &Counts->PresentWaitUs; ++Field)
            *Field = Count * ++i;
    return Ready;
}

static NTSTATUS KernelEscape(const D3DDDICB_ESCAPE *Escape)
{
    struct { int WddmDma; } Storage = {0}, *Context = &Storage;
    const PS4GPU_ESCAPE_HEADER *Hdr = Escape->pPrivateDriverData;

    ++Asked;
    if (Hdr->Op > LastKnownOp)
    {
        ++Refused;
        ((PS4GPU_ESCAPE_HEADER *)Escape->pPrivateDriverData)->Status = STATUS_INVALID_PARAMETER;
        return STATUS_INVALID_PARAMETER;
    }
""" + handlers + r"""
    return STATUS_INVALID_PARAMETER;
}

static HRESULT EscapeCb(HANDLE Adapter, const D3DDDICB_ESCAPE *Escape)
{
    (void)Adapter;
    return KernelEscape(Escape) < 0 ? (HRESULT)0x80070057 : 0;
}

#define _snprintf snprintf
""" + functions + r"""

/* The query exactly as the driver before PS4GPU_ESCAPE_OP_QUERY_WDDM_COUNTS sends it. */
static NTSTATUS OldQuery(ULONG Op, ULONG Size, ULONGLONG *Fields, NTSTATUS *Status)
{
    struct { ULONG Header[6]; ULONGLONG Fields[16]; } Query = {{PS4GPU_ESCAPE_MAGIC, Op, Size, PS4GPU_ESCAPE_ABI_VERSION}, {0}};
    const D3DDDICB_ESCAPE Escape = {0, &Query, Size};
    const NTSTATUS Result = KernelEscape(&Escape);

    memcpy(Fields, Query.Fields, sizeof(Query.Fields));
    *Status = ((PS4GPU_ESCAPE_HEADER *)&Query)->Status;
    return Result;
}

int main(int argc, char **argv)
{
    static ADAPTER Adapter;
    PS4_D3D11_DEVICE Dev = {{EscapeCb}, {0}, &Adapter};
    ULONGLONG Fields[16];
    NTSTATUS Status;

    (void)argc;
    LastKnownOp = (ULONG)atoi(argv[1]);
    Count = 1000;

    if (LastKnownOp >= 35)
    {
        /* Old user mode, new kernel: operation 34 has 88 bytes and eight counters, as always. */
        CHECK(OldQuery(34, 88, Fields, &Status) == 0 && Status == 0);
        CHECK(Fields[0] == 1000 && Fields[7] == 8000 && Fields[8] == 0);
        CHECK(OldQuery(34, 96, Fields, &Status) == STATUS_INVALID_PARAMETER);
        CHECK(OldQuery(35, 112, Fields, &Status) == STATUS_INVALID_PARAMETER);
        CHECK(OldQuery(35, 128, Fields, &Status) == STATUS_INVALID_PARAMETER);
        CHECK(OldQuery(35, 120, Fields, &Status) == 0 && Status == 0 && Fields[11] == 22000);
    }

    /* A device that is not ready is no starting point. */
    Ready = STATUS_DEVICE_NOT_READY;
    Ps4DescribeKernelTimes(&Dev, Text, sizeof(Text));
    CHECK(!Text[0]);
    Ready = 0;
    Ps4DescribeKernelTimes(&Dev, Text, sizeof(Text));
    CHECK(!Text[0]);
    Count += 5;
    Refused = Asked = 0;
    Ps4DescribeKernelTimes(&Dev, Text, sizeof(Text));
    CHECK(Asked == 2 && Refused == (LastKnownOp < 34 ? 2U : LastKnownOp < 35 ? 1U : 0U));
#define TIMES " gpu_us=5 gpu_unsure_us=10 gpu_starts=15 kmd_render_us=20 kmd_emit_us=25 " \
              "kmd_submits=30 kmd_queued=35 kmd_stalls=40"
#define COUNTS " (engine=55 slots=60 ring=65 stream=70 other=75) gfx_ibs=80 gfx_fences=85 sdma_fences=90 " \
               "engine_changes=95 engine_waits=100 frame_copies=105 frame_copy_us=110"
    CHECK(!strcmp(Text, LastKnownOp >= 35 ? TIMES COUNTS : LastKnownOp == 34 ? TIMES : ""));

    /* A reloaded kernel driver starts at zero: the longest line still fits. */
    if (LastKnownOp >= 35)
    {
        Count = 0;
        Ps4DescribeKernelTimes(&Dev, Text, sizeof(Text));
        CHECK(strlen(Text) + 1 < sizeof(Text) && strstr(Text, " frame_copy_us=4294") != NULL);
    }

    Dev.KTCallbacks.pfnEscapeCb = NULL;
    Ps4DescribeKernelTimes(&Dev, Text, sizeof(Text));
    CHECK(!Text[0]);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as temp:
    path = Path(temp) / "kernel-counters.c"
    executable = path.with_suffix("")
    path.write_text(source)
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-format", "-Wno-unused-parameter",
                    str(path), "-o", str(executable)], check=True)
    for newest in (33, 34, 35):
        subprocess.run([str(executable), str(newest)], check=True)
print("PASS: kernel counters across driver versions")
