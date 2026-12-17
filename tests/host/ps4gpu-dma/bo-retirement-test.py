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
parser.add_argument("--ubsan", action="store_true")
args = parser.parse_args()

source = (args.root / "drivers/directx/ps4gpu/ps4_hw.c").read_text()
source_2d = (args.root / "drivers/directx/ps4gpu/ps4_2d.c").read_text()
platform_source = (args.root / "drivers/directx/ps4gpu/platform_ps4gpu.c").read_text()
platform_present = re.search(
    r"^NTSTATUS\nSoftGpuPlatformPresentDisplayOnly\(.*?^\}$",
    platform_source, re.MULTILINE | re.DOTALL,
)
platform_primary = re.search(
    r"^NTSTATUS\nSoftGpuPlatformSetPrimary\(.*?^\}$",
    platform_source, re.MULTILINE | re.DOTALL,
)
platform_stop = re.search(
    r"^NTSTATUS\nSoftGpuPlatformStopScanout\(.*?^\}$",
    platform_source, re.MULTILINE | re.DOTALL,
)
assert platform_present and platform_primary and platform_stop
assert "Ps4_2dWaitScanoutFence" in platform_primary.group()
assert platform_primary.group().count("Ps4_2dPublishScanoutFence") >= 2
assert "Ps4_2dWaitScanoutFence" in platform_stop.group()
if not platform_present or not re.search(
    r"Status = Ps4_2dPresentDisplayOnly\(.*?"
    r"if \(NT_SUCCESS\(Status\)\)\s*return STATUS_SUCCESS;\s*"
    r"if \(Status != STATUS_NOT_SUPPORTED\)\s*return Status;",
    platform_present.group(), re.DOTALL,
):
    raise RuntimeError("Display-only errors after DMA publication must not fall through to CPU")
assert "Ps4_2dWaitScanoutFence" in platform_present.group()
wait_fences = re.search(
    r"^static NTSTATUS\nPs4HwWaitFences\(.*?^\}$", source, re.MULTILINE | re.DOTALL
)
acquire_bo = re.search(
    r"^NTSTATUS\nPs4HwAcquireBoFences\(.*?^\}$",
    source, re.MULTILINE | re.DOTALL,
)
release_bo = re.search(
    r"^VOID\nPs4HwReleaseBo\(.*?^\}$", source, re.MULTILINE | re.DOTALL
)
destroy_bo = re.search(
    r"^static NTSTATUS\nPs4HwDestroyBoInternal\(.*?^\}$",
    source,
    re.MULTILINE | re.DOTALL,
)
finish_bo = re.search(
    r"^static NTSTATUS\nPs4HwFinishRetiredBo\(.*?^\}$",
    source, re.MULTILINE | re.DOTALL,
)
create_bo = re.search(
    r"^static NTSTATUS\nPs4HwHandleBoCreate\(.*?^\}$",
    source, re.MULTILINE | re.DOTALL,
)
uvd_frame = re.search(
    r"^static NTSTATUS\nPs4HwHandleUvdFrame\(.*?^\}$",
    source, re.MULTILINE | re.DOTALL,
)
uvd_reservation = re.search(
    r"^static NTSTATUS\nPs4HwUvdReservation\(.*?^\}$",
    source, re.MULTILINE | re.DOTALL,
)
draw = re.search(
    r"^static NTSTATUS\nPs4HwHandleGfx3dDraw\(.*?^\}$",
    source, re.MULTILINE | re.DOTALL,
)
compute = re.search(
    r"^static NTSTATUS\nPs4HwHandleGfx3dCompute\(.*?^\}$",
    source, re.MULTILINE | re.DOTALL,
)
if not wait_fences or not acquire_bo or not release_bo or not destroy_bo or not finish_bo or not create_bo or not uvd_frame or not uvd_reservation or not draw or not compute:
    raise RuntimeError("Could not extract BO retirement functions")

for name, function in (("release", release_bo.group()), ("destroy", destroy_bo.group())):
    for marker in ("Ps4HwWaitFences(", "Entry->RefCount = 1;", "Ps4HwFinishRetiredBo("):
        if marker not in function:
            raise RuntimeError(f"{name} no longer contains {marker}")
    claim_offsets = [
        match.start()
        for match in re.finditer(r"Entry->RefCount = 1;", function)
    ]
    for claim_offset in claim_offsets:
        prefix = function[:claim_offset]
        if "Ps4HwWaitFences(" not in prefix:
            raise RuntimeError(f"{name} claims a BO before checking retirement")
if finish_bo.group().find("Ps4HwFreeAlloc(") > finish_bo.group().find("RtlZeroMemory(Entry"):
    raise RuntimeError("BO metadata is cleared before attempting to free its backing")

for name in ("Ps4HwHandleGfx3dDrawBoCommon", "Ps4HwHandleGfx3dCompute",
             "Ps4HwHandleGfx3dClear", "Ps4HwHandleBlt2d",
             "Ps4HwHandlePresentBo"):
    function = re.search(r"^static NTSTATUS\n" + name + r"\(.*?^\}$",
                         source, re.MULTILINE | re.DOTALL)
    if not function:
        raise RuntimeError(f"Could not extract {name}")
    releases = re.findall(r"Ps4HwReleaseBo\(.*?\);", function.group(), re.DOTALL)
    if not releases or any("NT_SUCCESS(Status)" in release for release in releases):
        raise RuntimeError(f"{name} drops a fence on failed submission or wait")

fixture = r"""
#include <assert.h>
#include <stdint.h>

typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int NTSTATUS;
typedef void VOID;
typedef void *PVOID;
typedef int BOOLEAN;

#define FALSE 0
#define TRUE 1
#define STATUS_SUCCESS 0
#define STATUS_DEVICE_NOT_READY (-3)
#define STATUS_IO_TIMEOUT (-5)
#define NT_SUCCESS(status) ((status) >= 0)
#define _Inout_
#define _In_

#define PS4_HW_MAX_WAIT_TIMEOUT_MS 5000UL

typedef struct { BOOLEAN Ready; } PS4_GFX7_RING;
typedef struct {
    BOOLEAN Initialized;
    PS4_GFX7_RING GfxRing;
    PS4_GFX7_RING ComputeRing;
} PS4_GFX7_STATE, *PPS4_GFX7_STATE;
typedef struct { BOOLEAN Ready; } PS4_SDMA_ENGINE;
typedef struct {
    BOOLEAN Initialized;
    PS4_SDMA_ENGINE Engine[1];
} PS4_SDMA_STATE, *PPS4_SDMA_STATE;
typedef struct {
    PS4_GFX7_STATE Gfx;
    PS4_SDMA_STATE Sdma;
} PS4_HW_STATE, *PPS4_HW_STATE;

static ULONGLONG CompletedGfx, CompletedCompute, CompletedSdma;
static NTSTATUS GfxWaitStatus, ComputeWaitStatus, SdmaWaitStatus;
static unsigned GfxWaitCalls, ComputeWaitCalls, SdmaWaitCalls;

static ULONGLONG Ps4Gfx7QueryCompletedFence(PPS4_GFX7_STATE Gfx, BOOLEAN IsCompute)
{
    (void)Gfx;
    return IsCompute ? CompletedCompute : CompletedGfx;
}

static NTSTATUS Ps4Gfx7WaitFence(PPS4_GFX7_STATE Gfx, BOOLEAN IsCompute,
                                 ULONGLONG Fence, ULONG TimeoutMs)
{
    (void)Gfx;
    (void)Fence;
    (void)TimeoutMs;
    if (IsCompute)
    {
        ++ComputeWaitCalls;
        return ComputeWaitStatus;
    }
    ++GfxWaitCalls;
    return GfxWaitStatus;
}

static ULONGLONG Ps4SdmaQueryCompletedFence(PPS4_SDMA_STATE Sdma)
{
    (void)Sdma;
    return CompletedSdma;
}

static NTSTATUS Ps4SdmaWaitFence(PPS4_SDMA_STATE Sdma, ULONGLONG Fence, ULONG TimeoutMs)
{
    (void)Sdma;
    (void)Fence;
    (void)TimeoutMs;
    ++SdmaWaitCalls;
    return SdmaWaitStatus;
}
"""

fixture += wait_fences.group() + r"""

static void Reset(PS4_HW_STATE *Hw)
{
    *Hw = (PS4_HW_STATE){0};
    CompletedGfx = CompletedCompute = CompletedSdma = 0;
    GfxWaitStatus = ComputeWaitStatus = SdmaWaitStatus = STATUS_SUCCESS;
    GfxWaitCalls = ComputeWaitCalls = SdmaWaitCalls = 0;
}

int main(void)
{
    PS4_HW_STATE Hw;
    Reset(&Hw);
    assert(Ps4HwWaitFences(&Hw, 0, 0, 0) == STATUS_SUCCESS);

    Reset(&Hw);
    assert(Ps4HwWaitFences(&Hw, 1, 0, 0) == STATUS_DEVICE_NOT_READY);
    assert(GfxWaitCalls == 0);

    Reset(&Hw);
    Hw.Gfx.Initialized = TRUE;
    Hw.Gfx.GfxRing.Ready = TRUE;
    CompletedGfx = 1;
    assert(Ps4HwWaitFences(&Hw, 1, 0, 0) == STATUS_SUCCESS);
    assert(GfxWaitCalls == 0);

    Reset(&Hw);
    Hw.Gfx.Initialized = TRUE;
    Hw.Gfx.GfxRing.Ready = TRUE;
    GfxWaitStatus = STATUS_IO_TIMEOUT;
    assert(Ps4HwWaitFences(&Hw, 1, 0, 0) == STATUS_IO_TIMEOUT);
    assert(GfxWaitCalls == 1);

    Reset(&Hw);
    Hw.Gfx.Initialized = TRUE;
    Hw.Gfx.GfxRing.Ready = TRUE;
    Hw.Gfx.ComputeRing.Ready = TRUE;
    Hw.Sdma.Initialized = TRUE;
    Hw.Sdma.Engine[0].Ready = TRUE;
    assert(Ps4HwWaitFences(&Hw, 1, 2, 3) == STATUS_SUCCESS);
    assert(GfxWaitCalls == 1 && ComputeWaitCalls == 1 && SdmaWaitCalls == 1);

    Reset(&Hw);
    Hw.Gfx.Initialized = TRUE;
    Hw.Gfx.GfxRing.Ready = TRUE;
    CompletedGfx = 1;
    assert(Ps4HwWaitFences(&Hw, 1, 1, 0) == STATUS_DEVICE_NOT_READY);
    assert(GfxWaitCalls == 0 && ComputeWaitCalls == 0);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "bo-retirement.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", str(path), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)

copy_rect = re.search(r"^static NTSTATUS\nPs4_2dCopyGpuRectLocked\(.*?^\}$",
                      source_2d, re.MULTILINE | re.DOTALL)
retire_staging = re.search(r"^static NTSTATUS\nPs4_2dRetireStagingLocked\(.*?^\}$",
                           source_2d, re.MULTILINE | re.DOTALL)
wait_scanout_locked = re.search(
    r"^static NTSTATUS\nPs4_2dWaitScanoutFenceLocked\(.*?^\}$",
    source_2d, re.MULTILINE | re.DOTALL)
publish_scanout = re.search(
    r"^VOID\nPs4_2dPublishScanoutFence\(.*?^\}$",
    source_2d, re.MULTILINE | re.DOTALL)
wait_scanout = re.search(
    r"^NTSTATUS\nPs4_2dWaitScanoutFence\(.*?^\}$",
    source_2d, re.MULTILINE | re.DOTALL)
shutdown_2d = re.search(r"^NTSTATUS\nPs4_2dShutdown\(.*?^\}$",
                        source_2d, re.MULTILINE | re.DOTALL)
upload_rect = re.search(r"^static NTSTATUS\nPs4_2dStageAndUploadRectLocked\(.*?^\}$",
                        source_2d, re.MULTILINE | re.DOTALL)
blit = re.search(r"^NTSTATUS\nPs4_2dExecuteBltEx\(.*?^\}$",
                 source_2d, re.MULTILINE | re.DOTALL)
present = re.search(r"^NTSTATUS\nPs4_2dPresentBoEx\(.*?^\}$",
                    source_2d, re.MULTILINE | re.DOTALL)
display_present = re.search(r"^NTSTATUS\nPs4_2dPresentDisplayOnly\(.*?^\}$",
                            source_2d, re.MULTILINE | re.DOTALL)
if (not copy_rect or not blit or not present or not retire_staging or
        not shutdown_2d or not upload_rect or not display_present or
        not wait_scanout_locked or not publish_scanout or not wait_scanout):
    raise RuntimeError("Could not extract 2D copy functions")
copy_fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef int BOOLEAN, NTSTATUS;
typedef int32_t LONG;
typedef int64_t LONG64;
typedef int64_t LONGLONG;
typedef size_t SIZE_T;
typedef unsigned char UCHAR, *PUCHAR;
#define _In_
#define _Inout_
#define _Out_opt_
#define _In_reads_opt_(n)
#define FALSE 0
#define TRUE 1
#define VOID void
#define PASSIVE_LEVEL 0
#define Executive 0
#define KernelMode 0
#define MAXULONG UINT32_MAX
#define STATUS_SUCCESS 0
#define STATUS_INSUFFICIENT_RESOURCES (-1)
#define STATUS_BUFFER_TOO_SMALL (-2)
#define STATUS_IO_TIMEOUT (-5)
#define STATUS_DEVICE_BUSY (-10)
#define STATUS_DEVICE_NOT_READY (-6)
#define STATUS_INVALID_LEVEL (-7)
#define STATUS_INVALID_PARAMETER (-8)
#define STATUS_NOT_SUPPORTED (-9)
#define NT_SUCCESS(x) ((x) >= 0)
#define Ps4GpuLog(...) ((void)0)
#define PS4GPU_BLT_OP_COPY_LINEAR 1
#define PS4GPU_BLT_OP_COPY_2D 2
#define PS4GPU_BLT_OP_FILL 3
#define PS4_2D_BLT_TIMEOUT_MS 2000
#define PS4_2D_PRESENT_TIMEOUT_MS 500
#define PS4_2D_STAGE_ALIGN_BYTES 256
#define PS4_2D_VBLANK_TIMEOUT_MS 25
#define PAGE_SIZE 4096
#define RtlCopyMemory memcpy
#define KeMemoryBarrier() ((void)0)
typedef struct { BOOLEAN Initialized; struct { BOOLEAN Ready; } Engine[1]; } SDMA, *PPS4_SDMA_STATE;
typedef struct { PPS4_SDMA_STATE Sdma; BOOLEAN Active; } PS4_SDMA_BATCH;
typedef struct {
    BOOLEAN Initialized;
    ULONGLONG ActivePrimaryMc, BootPrimaryMc;
    ULONG ActiveWidth, ActiveHeight, ActivePitchBytes;
} DCE;
typedef struct { LONG left, top, right, bottom; } RECT;
typedef struct { RECT DestRect; struct { LONG x, y; } SourcePoint; } D3DKMT_MOVE_RECT;
typedef struct { ULONGLONG GpuMcAddr, Size; void *CpuVa; } ALLOC;
typedef struct {
    PPS4_SDMA_STATE Sdma;
    DCE *Dce8;
    void *Gmc;
    ALLOC StagingAlloc;
    ULONGLONG StagingFence, ScanoutFence;
    BOOLEAN Initialized, Enabled, FallbackDisabled;
    int Lock;
    LONG64 BlitOps, FillOps, BytesTransferred, PresentCalls, PresentRects, CpuFallbacks;
} PS4_2D_STATE, *PPS4_2D_STATE;
static int Submits, Waits, FailWait, FailSubmit, FreeCalls, FailFree, FailBatch;
static ULONG KeGetCurrentIrql(void) { return PASSIVE_LEVEL; }
static int KeWaitForSingleObject(int *l, int a, int b, int c, void *d)
{ (void)l; (void)a; (void)b; (void)c; (void)d; return 0; }
static int KeReleaseMutex(int *l, int b) { (void)l; (void)b; return 0; }
static LONG64 InterlockedIncrement64(LONG64 *p) { return ++*p; }
static LONG64 InterlockedExchangeAdd64(LONG64 *p, LONG64 v) { *p += v; return *p; }
static BOOLEAN Ps4_2dValidBpp(ULONG b) { return b == 4; }
static BOOLEAN Ps4_2dValidateRectBounds(ULONGLONG size, ULONG pitch, ULONG x, ULONG y,
                                        ULONG w, ULONG h, ULONG b)
{ (void)x; (void)y; return pitch && w && h && b && size >= (ULONGLONG)pitch * h; }
static void Ps4_2dRecordSdmaStatusLocked(PPS4_2D_STATE e, NTSTATUS s) { (void)e; (void)s; }
static ULONGLONG Ps4SdmaQueryCompletedFence(PPS4_SDMA_STATE s) { (void)s; return 0; }
static int Ps4Dce8WaitForVBlank(DCE *d, ULONG t) { (void)d; (void)t; return 0; }
static void Ps4Dce8FlushHdp(DCE *d) { (void)d; }
static ULONGLONG Ps4_2dAlignUp64(ULONGLONG v, ULONGLONG a) { return (v + a - 1) & ~(a - 1); }
static BOOLEAN Ps4_2dRectsOverlap(ULONG ax, ULONG ay, ULONG bx, ULONG by, ULONG w, ULONG h)
{ return ax < bx + w && bx < ax + w && ay < by + h && by < ay + h; }
static NTSTATUS Ps4SdmaWaitFence(PPS4_SDMA_STATE s, ULONGLONG f, ULONG t)
{ (void)s; (void)f; (void)t; ++Waits; return Waits == FailWait ? STATUS_IO_TIMEOUT : STATUS_SUCCESS; }
static NTSTATUS Copy(ULONGLONG *f)
{ ++Submits; if (Submits == FailSubmit) return STATUS_DEVICE_NOT_READY;
  *f = 10 + Submits; return STATUS_SUCCESS; }
static NTSTATUS Ps4SdmaCopyLinearWithWait(PPS4_SDMA_STATE s, ULONGLONG d, ULONGLONG src,
                                          ULONG n, ULONGLONG a, ULONG r, ULONGLONG *f)
{ (void)s; (void)d; (void)src; (void)n; (void)a; (void)r; return Copy(f); }
static NTSTATUS Ps4SdmaCopy2DWithWait(PPS4_SDMA_STATE s, ULONGLONG d, ULONG dp, ULONG dx, ULONG dy,
                                      ULONGLONG src, ULONG sp, ULONG sx, ULONG sy, ULONG w, ULONG h,
                                      ULONG b, ULONGLONG a, ULONG r, ULONGLONG *f)
{ (void)s; (void)d; (void)dp; (void)dx; (void)dy; (void)src; (void)sp; (void)sx; (void)sy;
  (void)w; (void)h; (void)b; (void)a; (void)r; return Copy(f); }
static NTSTATUS Ps4SdmaCopy2D(PPS4_SDMA_STATE s, ULONGLONG d, ULONG dp, ULONG dx, ULONG dy,
                              ULONGLONG src, ULONG sp, ULONG sx, ULONG sy, ULONG w, ULONG h,
                              ULONG b, ULONGLONG *f)
{ return Ps4SdmaCopy2DWithWait(s,d,dp,dx,dy,src,sp,sx,sy,w,h,b,0,0,f); }
static NTSTATUS Ps4SdmaCopyLinear(PPS4_SDMA_STATE s, ULONGLONG d, ULONGLONG src,
                                  ULONG n, ULONGLONG *f)
{ return Ps4SdmaCopyLinearWithWait(s,d,src,n,0,0,f); }
static NTSTATUS Ps4SdmaFillWithWait(PPS4_SDMA_STATE s, ULONGLONG d, ULONG color, ULONG bytes,
                                    ULONGLONG a, ULONG r, ULONGLONG *f)
{ (void)s; (void)d; (void)color; (void)bytes; (void)a; (void)r; return Copy(f); }
static void Ps4Gmc7GttFree(void *g, ALLOC *a)
{ assert(g && a); ++FreeCalls; if (!FailFree) memset(a, 0, sizeof(*a)); }
static NTSTATUS Ps4SdmaBatchBegin(PPS4_SDMA_STATE s, PS4_SDMA_BATCH *b)
{
    if (FailBatch)
        return STATUS_BUFFER_TOO_SMALL;
    b->Sdma = s; b->Active = TRUE;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4SdmaBatchPollMemGe(PS4_SDMA_BATCH *b, ULONGLONG a, ULONG r, BOOLEAN n)
{ (void)b; (void)a; (void)r; (void)n; return STATUS_SUCCESS; }
static NTSTATUS Ps4SdmaBatchFill2D(PS4_SDMA_BATCH *b, ULONGLONG a, ULONG p, ULONG x, ULONG y,
    ULONG w, ULONG h, ULONG color, BOOLEAN n)
{ (void)b; (void)a; (void)p; (void)x; (void)y; (void)w; (void)h; (void)color; (void)n;
  return STATUS_SUCCESS; }
static NTSTATUS Ps4SdmaBatchCommit(PS4_SDMA_BATCH *b, BOOLEAN n, ULONGLONG *f)
{ (void)n; b->Active = FALSE; return Copy(f); }
static void Ps4SdmaBatchAbort(PS4_SDMA_BATCH *b) { b->Active = FALSE; }
""" + retire_staging.group() + "\n" + wait_scanout_locked.group() + "\n" + \
    publish_scanout.group() + "\n" + wait_scanout.group() + "\n" + \
    copy_rect.group() + "\n" + upload_rect.group() + \
    "\n" + shutdown_2d.group() + "\n" + display_present.group() + \
    "\n" + blit.group() + "\n" + present.group() + r"""
int main(void)
{
    SDMA sdma = {.Initialized = 1, .Engine = {{.Ready = 1}}};
    DCE dce = {.Initialized = 1, .ActivePrimaryMc = 32768,
               .ActiveWidth = 8, .ActiveHeight = 8, .ActivePitchBytes = 32};
    PS4_2D_STATE engine = {.Sdma = &sdma, .Dce8 = &dce, .Initialized = 1,
                           .StagingAlloc = {.GpuMcAddr = 4096, .Size = 4096}};
    ULONGLONG used = 0, fence = 0;
    FailWait = 1;
    assert(Ps4_2dCopyGpuRectLocked(&engine, 8192, 64, 0, 1, 8192, 64, 0, 0,
                                   8, 2, 4, 1, 0, 0, &used, &fence) == STATUS_IO_TIMEOUT);
    assert(Submits == 1 && fence == 11 && engine.StagingFence == 11);
    used = fence = 0; FailWait = 2;
    assert(Ps4_2dCopyGpuRectLocked(&engine, 8192, 64, 0, 1, 8192, 64, 0, 0,
                                   8, 2, 4, 1, 0, 0, &used, &fence) == STATUS_IO_TIMEOUT);
    assert(Submits == 1 && engine.StagingFence == 11);
    FailWait = 0;
    assert(Ps4_2dCopyGpuRectLocked(&engine, 8192, 64, 0, 1, 8192, 64, 0, 0,
                                   8, 2, 4, 1, 0, 0, &used, &fence) == STATUS_SUCCESS);
    assert(Submits == 3 && engine.StagingFence == 13 && fence == 13);

    Submits = Waits = 0; FailWait = 1; fence = 99; engine.StagingFence = 0;
    assert(Ps4_2dExecuteBltEx(&engine, PS4GPU_BLT_OP_COPY_LINEAR, 8192, 4096, 16384, 4096,
                              0, 0, 0, 0, 0, 0, 0, 16, 1, 4, TRUE, 0, 0, &fence) == STATUS_IO_TIMEOUT);
    assert(Submits == 1 && fence == 11);

    Submits = Waits = 0; FailWait = 0; fence = 99; engine.ScanoutFence = 0;
    assert(Ps4_2dPresentBoEx(&engine, 8192, 4096, 32, 0, 0, 0, 0, 8, 8,
                             FALSE, TRUE, 0, 0, &fence) == STATUS_SUCCESS);
    assert(Submits == 1 && Waits == 0 && fence == 11 && engine.ScanoutFence == 11);
    engine.Enabled = TRUE; Waits = 0; FailWait = 1;
    assert(Ps4_2dWaitScanoutFence(&engine, 1) == STATUS_IO_TIMEOUT);
    assert(engine.ScanoutFence == 11);
    FailWait = 0;
    assert(Ps4_2dWaitScanoutFence(&engine, 1) == STATUS_SUCCESS);
    assert(engine.ScanoutFence == 0);

    Submits = Waits = 0; FailWait = 0; FailSubmit = 0; FailBatch = 0; fence = 99;
    assert(Ps4_2dExecuteBltEx(&engine, PS4GPU_BLT_OP_FILL, 8192, 4096, 0, 0, 0,
                              16, 0, 0, 1, 0, 0, 2, 2, 4, FALSE, 0, 0, &fence) == STATUS_SUCCESS);
    assert(Submits == 1 && fence == 11);

    Submits = Waits = 0; FailWait = 0; FailSubmit = 2; FailBatch = 1; fence = 99;
    assert(Ps4_2dExecuteBltEx(&engine, PS4GPU_BLT_OP_FILL, 8192, 4096, 0, 0, 0,
                              16, 0, 0, 0, 0, 0, 2, 2, 4, FALSE, 0, 0, &fence) == STATUS_DEVICE_NOT_READY);
    assert(Submits == 2 && fence == 11);
    FailBatch = 0;

    Submits = Waits = 0; FailSubmit = 0; FailWait = 1; fence = 99;
    engine.ScanoutFence = 0;
    assert(Ps4_2dPresentBoEx(&engine, 8192, 4096, 32, 0, 0, 0, 0, 8, 8,
                             FALSE, FALSE, 0, 0, &fence) == STATUS_IO_TIMEOUT);
    assert(Submits == 1 && fence == 11 && engine.ScanoutFence == 11);
    FailWait = 0;
    assert(Ps4_2dWaitScanoutFence(&engine, 1) == STATUS_SUCCESS);
    assert(engine.ScanoutFence == 0);

    UCHAR stage[4096] = {0}, source[8] = {1,2,3,4,5,6,7,8};
    ULONGLONG total = 0;
    engine.StagingAlloc.CpuVa = stage; engine.StagingFence = 0;
    used = fence = 0; Submits = Waits = 0; FailWait = 0;
    assert(Ps4_2dStageAndUploadRectLocked(&engine, 32768, 8, source, 8, 0, 0, 2, 1, 4,
                                         &used, &fence, &total) == STATUS_SUCCESS);
    assert(Submits == 1 && engine.StagingFence == 11 && !memcmp(stage, source, 8));
    source[0] = 9; used = fence = 0; FailWait = 1;
    assert(Ps4_2dStageAndUploadRectLocked(&engine, 32768, 8, source, 8, 0, 0, 2, 1, 4,
                                         &used, &fence, &total) == STATUS_IO_TIMEOUT);
    assert(Submits == 1 && stage[0] == 1 && engine.StagingFence == 11);
    FailWait = 0;
    assert(Ps4_2dStageAndUploadRectLocked(&engine, 32768, 8, source, 8, 0, 0, 2, 1, 4,
                                         &used, &fence, &total) == STATUS_SUCCESS);
    assert(Submits == 2 && stage[0] == 9 && engine.StagingFence == 12);

    RECT dirty = {0, 0, 2, 1};
    used = fence = 0; Submits = Waits = 0; FailWait = 1;
    engine.StagingFence = 0; engine.Enabled = TRUE;
    assert(Ps4_2dPresentDisplayOnly(&engine, 32768, 8, 2, 1, source, 8, 4,
                                    0, NULL, 1, &dirty) == STATUS_IO_TIMEOUT);
    assert(Submits == 1 && engine.StagingFence == 11);

    Submits = Waits = 0; FailWait = 1;
    assert(Ps4_2dPresentDisplayOnly(&engine, 32768, 8, 2, 1, source, 8, 4,
                                    0, NULL, 1, &dirty) == STATUS_IO_TIMEOUT);
    assert(Submits == 0 && engine.StagingFence == 11);

    Submits = Waits = 0; FailWait = 0; FailSubmit = 1; engine.StagingFence = 0;
    assert(Ps4_2dPresentDisplayOnly(&engine, 32768, 8, 2, 1, source, 8, 4,
                                    0, NULL, 1, &dirty) == STATUS_NOT_SUPPORTED);
    assert(Submits == 1 && engine.StagingFence == 0 && engine.CpuFallbacks == 1);
    FailSubmit = 0;

    D3DKMT_MOVE_RECT move = {
        .DestRect = {INT32_MIN, 0, 1, 1},
        .SourcePoint = {INT32_MIN, 0}
    };
    Submits = Waits = 0;
    assert(Ps4_2dPresentDisplayOnly(&engine, 32768, 8, 2, 1, source, 8, 4,
                                    1, &move, 0, NULL) == STATUS_SUCCESS);
    assert(Submits == 0);
    move.SourcePoint.x = 0;
    assert(Ps4_2dPresentDisplayOnly(&engine, 32768, 8, 2, 1, source, 8, 4,
                                    1, &move, 0, NULL) == STATUS_SUCCESS);
    assert(Submits == 1 && engine.StagingFence == 11);

    engine.Gmc = &engine; engine.StagingAlloc.CpuVa = &engine; engine.Enabled = TRUE;
    engine.StagingFence = 77; Waits = 0; FailWait = 1;
    assert(Ps4_2dShutdown(&engine) == STATUS_IO_TIMEOUT);
    assert(engine.Initialized && engine.Enabled && engine.StagingFence == 77 && FreeCalls == 0);
    FailWait = 0; FailFree = 1;
    assert(Ps4_2dShutdown(&engine) == STATUS_DEVICE_NOT_READY);
    assert(engine.Initialized && !engine.Enabled && engine.StagingFence == 0 &&
           engine.StagingAlloc.CpuVa == &engine && FreeCalls == 1);
    FailFree = 0;
    assert(Ps4_2dShutdown(&engine) == STATUS_SUCCESS);
    assert(!engine.Initialized && !engine.Enabled && engine.StagingFence == 0 && FreeCalls == 2);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "copy-retirement.c"
    binary = path.with_suffix("")
    path.write_text(copy_fixture)
    flags = ["-fsanitize=undefined", "-fno-sanitize-recover=undefined"] if args.ubsan else []
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    *flags, str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

free_fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef int NTSTATUS, BOOLEAN;
typedef unsigned int ULONG;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef void VOID, *PVOID, *HANDLE, *PMDL, *PEPROCESS;
typedef struct { int64_t QuadPart; } LARGE_INTEGER;
#define _In_
#define _Inout_
#define _In_opt_
#define _Out_
#define _Out_opt_
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_INVALID_HANDLE (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define STATUS_DEVICE_BUSY (-3)
#define STATUS_ACCESS_DENIED (-4)
#define STATUS_IO_TIMEOUT (-5)
#define NT_SUCCESS(s) ((s) >= 0)
#define PS4_GMC7_MAX_VMIDS 2
#define PS4_HW_MAX_WAIT_TIMEOUT_MS 1
#define Executive 0
#define KernelMode 0
#define RtlZeroMemory(p,n) memset(p,0,n)
#define Ps4GpuLog(...) ((void)0)
#define KeWaitForSingleObject(lock, ...) ((void)(lock))
#define KeReleaseMutex(lock, ...) ((void)(lock))
#define KeDelayExecutionThread(mode, alert, delay) ((void)(delay))
typedef struct { ULONG Size; ULONGLONG GpuMcAddr; } PS4_GPU_ALLOC, *PPS4_GPU_ALLOC;
typedef struct { BOOLEAN RootQuarantined, MutationPending; } PS4_GPU_VM;
typedef struct { BOOLEAN Initialized, GartMdlInvalidationFailed; PS4_GPU_VM Vms[2]; } GMC;
typedef struct {
    BOOLEAN InUse, DestroyPending;
    ULONG Handle, RefCount, MappedVmMask;
    HANDLE OwnerPid;
    PVOID OwnerDevice;
    ULONGLONG LastGfxFence, LastComputeFence, LastSdmaFence;
    PMDL UserMdl;
    PVOID UserVa;
    PEPROCESS UserMapProcess;
    PS4_GPU_ALLOC Alloc;
} PS4_HW_BO_ENTRY, *PPS4_HW_BO_ENTRY;
typedef struct {
    BOOLEAN Initialized, Stopping;
    GMC Gmc;
    int BoLock;
    PS4_HW_BO_ENTRY Bo;
} PS4_HW_STATE, *PPS4_HW_STATE;
typedef enum { PS4_HW_RING_NONE, PS4_HW_RING_GFX, PS4_HW_RING_COMPUTE,
               PS4_HW_RING_SDMA } PS4_HW_RING_TYPE;
static int FailFree, FreeCalls, UnmapCalls;
static NTSTATUS WaitStatus;
static PS4_HW_STATE *Active;
static PPS4_HW_BO_ENTRY Ps4HwFindBoLocked(PPS4_HW_STATE h, ULONG id)
{ return h->Bo.InUse && h->Bo.Handle == id ? &h->Bo : NULL; }
static void Ps4HwRecordFenceMax(ULONGLONG *old, ULONGLONG f)
{ if (f > *old) *old = f; }
static NTSTATUS Ps4HwWaitFences(PPS4_HW_STATE h, ULONGLONG a, ULONGLONG b, ULONGLONG c)
{ (void)h; (void)a; (void)b; (void)c; return WaitStatus; }
static BOOLEAN Ps4HwOwnerMatches(HANDLE a, PVOID b, HANDLE c, PVOID d)
{ (void)a; (void)b; (void)c; (void)d; return TRUE; }
static BOOLEAN Ps4HwCleanupOwnerMatches(HANDLE a, PVOID b, HANDLE c, PVOID d)
{ return Ps4HwOwnerMatches(a,b,c,d); }
static NTSTATUS Ps4HwWaitVmIdleLocked(PPS4_HW_STATE h, PS4_GPU_VM *v)
{ (void)h; (void)v; return STATUS_SUCCESS; }
static NTSTATUS Ps4Gmc7VmUnmapAlloc(GMC *g, ULONG id, PS4_GPU_ALLOC *a)
{ (void)g; (void)id; (void)a; return STATUS_SUCCESS; }
static void Ps4HwUnmapBoMapping(PMDL m, PVOID v, PEPROCESS p)
{ if (m || v || p) ++UnmapCalls; }
static void Ps4HwFreeAlloc(GMC *g, PS4_GPU_ALLOC *a)
{
    (void)g; ++FreeCalls;
    assert(Active->Bo.InUse && Active->Bo.DestroyPending && Active->Bo.RefCount == 1);
    if (!FailFree) memset(a, 0, sizeof(*a));
}
""" + finish_bo.group() + "\n" + acquire_bo.group() + "\n" + release_bo.group() + "\n" + \
    destroy_bo.group() + r"""
static void Reset(PS4_HW_STATE *h)
{
    memset(h, 0, sizeof(*h));
    h->Initialized = h->Gmc.Initialized = TRUE;
    h->Bo.InUse = TRUE;
    h->Bo.Handle = 7;
    h->Bo.Alloc.Size = 4096;
    h->Bo.Alloc.GpuMcAddr = 8192;
    h->Bo.UserMdl = h;
    Active = h;
    FailFree = 1;
    WaitStatus = STATUS_SUCCESS;
    FreeCalls = UnmapCalls = 0;
}
int main(void)
{
    PS4_HW_STATE h;
    PS4_GPU_ALLOC alloc;
    ULONGLONG gfx, sdma;
    Reset(&h);
    assert(Ps4HwAcquireBoFences(&h, 7, NULL, NULL, &alloc, &gfx, &sdma) == STATUS_SUCCESS);
    assert(h.Bo.RefCount == 1 && alloc.GpuMcAddr == 8192);
    h.Stopping = TRUE;
    assert(Ps4HwAcquireBoFences(&h, 7, NULL, NULL, &alloc, &gfx, &sdma) == STATUS_DEVICE_NOT_READY);
    assert(h.Bo.RefCount == 1);
    Ps4HwReleaseBo(&h, 7, PS4_HW_RING_NONE, 0);
    assert(h.Bo.InUse && h.Bo.RefCount == 0);
    assert(Ps4HwDestroyBoInternal(&h, 7, NULL, NULL, FALSE) == STATUS_DEVICE_NOT_READY);
    assert(FreeCalls == 0);

    Reset(&h);
    h.Gmc.GartMdlInvalidationFailed = TRUE;
    assert(Ps4HwAcquireBoFences(&h, 7, NULL, NULL, &alloc, &gfx, &sdma) == STATUS_DEVICE_NOT_READY);
    assert(h.Bo.RefCount == 0);

    Reset(&h);
    WaitStatus = STATUS_IO_TIMEOUT;
    h.Bo.DestroyPending = TRUE; h.Bo.RefCount = 1;
    Ps4HwReleaseBo(&h, 7, PS4_HW_RING_SDMA, 9);
    assert(h.Bo.InUse && h.Bo.Alloc.Size == 4096 && h.Bo.UserMdl == &h &&
           h.Bo.LastSdmaFence == 9 && FreeCalls == 0 && UnmapCalls == 0);

    Reset(&h);
    h.Bo.DestroyPending = TRUE; h.Bo.RefCount = 1;
    Ps4HwReleaseBo(&h, 7, PS4_HW_RING_SDMA, 9);
    assert(FreeCalls == 1 && UnmapCalls == 1);
    assert(h.Bo.InUse && h.Bo.DestroyPending && h.Bo.Alloc.Size == 4096 &&
           h.Bo.RefCount == 0 && h.Bo.UserMdl == NULL);
    assert(Ps4HwDestroyBoInternal(&h, 7, NULL, NULL, FALSE) == STATUS_DEVICE_NOT_READY);
    assert(h.Bo.InUse && FreeCalls == 2 && UnmapCalls == 1);

    Reset(&h);
    WaitStatus = STATUS_IO_TIMEOUT;
    assert(Ps4HwDestroyBoInternal(&h, 7, NULL, NULL, FALSE) == STATUS_IO_TIMEOUT);
    assert(h.Bo.InUse && h.Bo.Alloc.Size == 4096 && h.Bo.UserMdl == &h &&
           FreeCalls == 0 && UnmapCalls == 0);

    Reset(&h);
    assert(Ps4HwDestroyBoInternal(&h, 7, NULL, NULL, FALSE) == STATUS_DEVICE_NOT_READY);
    assert(FreeCalls == 1 && UnmapCalls == 1);
    assert(h.Bo.InUse && h.Bo.DestroyPending && h.Bo.Alloc.Size == 4096);

    Reset(&h);
    h.Bo.DestroyPending = TRUE;
    assert(Ps4HwDestroyBoInternal(&h, 7, NULL, NULL, FALSE) == STATUS_DEVICE_NOT_READY);
    assert(h.Bo.InUse && h.Bo.Alloc.Size == 4096);

    Reset(&h); FailFree = 0;
    assert(Ps4HwDestroyBoInternal(&h, 7, NULL, NULL, FALSE) == STATUS_SUCCESS);
    assert(FreeCalls == 1 && UnmapCalls == 1 && !h.Bo.InUse);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "bo-free.c"
    binary = path.with_suffix("")
    path.write_text(free_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

draw_fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int NTSTATUS, BOOLEAN;
typedef void *PVOID, *HANDLE;
#define FALSE 0
#define TRUE 1
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_INVALID_HANDLE (-2)
#define STATUS_DEVICE_NOT_READY (-3)
#define STATUS_IO_TIMEOUT (-5)
#define NT_SUCCESS(x) ((x) >= 0)
#define _Inout_
#define _In_opt_
#define _In_
#define RtlZeroMemory(p,n) memset(p,0,n)
#define PS4_HW_MAX_SURFACE_DIM 1024
#define PS4GPU_GFX3D_MAX_VERTICES 16
#define PS4GPU_DRAW_FLAG_TEXTURED 1
#define PS4_HW_MAX_BO_SIZE 4096
#define PS4_HW_RING_NONE 0
#define PS4_HW_RING_GFX 1
#define PS4_HW_RING_COMPUTE 2
typedef int PS4_HW_RING_TYPE;
typedef struct { ULONGLONG GpuMcAddr, Size; } PS4_GPU_ALLOC;
typedef struct {
    ULONGLONG TargetMcAddr, TextureMcAddr, WaitMemGpuAddr;
    ULONG Width, Height, PitchPixels, TextureWidth, TextureHeight, TexturePitchPixels;
    void *InlineVertices;
    ULONG VertexCount, ClearColorArgb, Flags, WaitMemRef;
} PS4_GFX3D_DRAW_PARAMS;
typedef struct {
    ULONGLONG Fence;
    ULONG DurationUs, Width, Height, PitchPixels, VertexCount, TargetBoHandle,
          Flags, TextureBoHandle, TextureWidth, TextureHeight, TexturePitchPixels, ClearColorArgb;
    int Vertices[16];
} PS4GPU_ESCAPE_GFX3D_DRAW, *PPS4GPU_ESCAPE_GFX3D_DRAW;
typedef struct {
    ULONGLONG Fence;
    ULONG DurationUs, ElementCount, SrcBoHandle, DstBoHandle, WaitIdle;
    float Scale, Bias;
} PS4GPU_ESCAPE_GFX3D_COMPUTE, *PPS4GPU_ESCAPE_GFX3D_COMPUTE;
typedef struct {
    BOOLEAN Initialized;
    struct { BOOLEAN Initialized; } Gfx3d;
} PS4_HW_STATE, *PPS4_HW_STATE;
static ULONGLONG ReleaseFence[2];
static int ReleaseRing[2], MockComputeRing;
static unsigned Releases;
static NTSTATUS Ps4HwAcquireBoFences(PPS4_HW_STATE h, ULONG handle, HANDLE pid, PVOID owner,
                                     PS4_GPU_ALLOC *alloc, ULONGLONG *gfx, ULONGLONG *sdma)
{
    (void)h; (void)pid; (void)owner; (void)gfx;
    alloc->GpuMcAddr = handle * 4096; alloc->Size = 4096; *sdma = 0;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4HwPrepareWaitSdmaForGfx(PPS4_HW_STATE h, ULONGLONG fence,
                                          ULONGLONG *addr, ULONG *ref)
{
    (void)h; (void)fence; *addr = 0; *ref = 0; return STATUS_SUCCESS;
}
static NTSTATUS Ps4Gfx3dDrawEx2(void *g, PS4_GFX3D_DRAW_PARAMS *p,
                                ULONGLONG *fence, ULONG *duration)
{
    (void)g; (void)p; (void)duration; *fence = 42; return STATUS_IO_TIMEOUT;
}
static void Ps4HwReleaseBo(PPS4_HW_STATE h, ULONG handle, int ring, ULONGLONG fence)
{
    (void)h; (void)handle;
    ReleaseRing[Releases] = ring; ReleaseFence[Releases++] = fence;
}
static NTSTATUS Ps4HwAcquireBo(PPS4_HW_STATE h, ULONG handle, HANDLE pid, PVOID owner,
                               PS4_GPU_ALLOC *alloc)
{
    ULONGLONG sdma = 0;
    return Ps4HwAcquireBoFences(h, handle, pid, owner, alloc, 0, &sdma);
}
static NTSTATUS Ps4Gfx3dComputeMad(void *g, ULONGLONG src, ULONGLONG dst, ULONG count,
                                   float scale, float bias, BOOLEAN wait, ULONGLONG *fence,
                                   ULONG *duration, BOOLEAN *isCompute)
{
    (void)g; (void)src; (void)dst; (void)count; (void)scale; (void)bias;
    (void)wait; (void)duration; *fence = 43; *isCompute = MockComputeRing;
    return STATUS_IO_TIMEOUT;
}
""" + draw.group() + "\n" + compute.group() + r"""
int main(void)
{
    PS4_HW_STATE hw = {.Initialized = 1, .Gfx3d.Initialized = 1};
    PS4GPU_ESCAPE_GFX3D_DRAW req = {.Width = 8, .Height = 8, .PitchPixels = 8,
        .VertexCount = 3, .TargetBoHandle = 1, .Flags = PS4GPU_DRAW_FLAG_TEXTURED,
        .TextureBoHandle = 2, .TextureWidth = 8, .TextureHeight = 8, .TexturePitchPixels = 8};
    assert(Ps4HwHandleGfx3dDraw(&hw, 0, 0, &req) == STATUS_IO_TIMEOUT);
    assert(Releases == 2 && ReleaseFence[0] == 42 && ReleaseFence[1] == 42);
    assert(ReleaseRing[0] == PS4_HW_RING_GFX && ReleaseRing[1] == PS4_HW_RING_GFX);
    for (int ring = 0; ring < 2; ++ring)
    {
        PS4GPU_ESCAPE_GFX3D_COMPUTE c = {.SrcBoHandle = 1, .DstBoHandle = 2,
            .ElementCount = 8, .WaitIdle = 1};
        Releases = 0; MockComputeRing = ring;
        assert(Ps4HwHandleGfx3dCompute(&hw, 0, 0, &c) == STATUS_IO_TIMEOUT);
        assert(Releases == 2 && ReleaseFence[0] == 43 && ReleaseFence[1] == 43);
        assert(ReleaseRing[0] == (ring ? PS4_HW_RING_COMPUTE : PS4_HW_RING_GFX));
        assert(ReleaseRing[1] == ReleaseRing[0]);
    }
    return 0;
}
"""
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "draw-retirement.c"
    binary = path.with_suffix("")
    path.write_text(draw_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

create_fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef int NTSTATUS, BOOLEAN;
typedef unsigned int ULONG;
typedef uint64_t ULONGLONG;
typedef size_t SIZE_T;
typedef void *PVOID, *HANDLE, *PMDL, *PEPROCESS;
#define _In_
#define _In_opt_
#define _Inout_
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define STATUS_INSUFFICIENT_RESOURCES (-3)
#define STATUS_DELETE_PENDING (-4)
#define NT_SUCCESS(s) ((s) >= 0)
#define PAGE_SIZE 4096
#define PS4_HW_MAX_BO_HANDLES 2
#define PS4_HW_MAX_BO_SIZE 16384
#define PS4_HW_MAX_BO_ALIGNMENT 16384
#define PS4GPU_BO_DOMAIN_VRAM 1
#define PS4GPU_BO_DOMAIN_GTT 2
#define PS4GPU_BO_FLAG_CPU_ACCESS 1
#define PS4GPU_BO_FLAG_ZERO_INIT 2
#define Executive 0
#define KernelMode 0
#define RtlZeroMemory(p,n) memset(p,0,n)
#define KeWaitForSingleObject(lock, ...) ((void)(lock))
#define KeReleaseMutex(lock, ...) ((void)(lock))
#define Ps4GpuLog(...) ((void)0)
typedef struct { ULONGLONG Size, GpuMcAddr; PVOID CpuVa; } PS4_GPU_ALLOC;
typedef struct {
    BOOLEAN InUse, DestroyPending;
    ULONG Handle, Flags, RefCount;
    HANDLE OwnerPid;
    PVOID OwnerDevice;
    PMDL UserMdl;
    PVOID UserVa;
    PEPROCESS UserMapProcess;
    PS4_GPU_ALLOC Alloc;
} PS4_HW_BO_ENTRY, *PPS4_HW_BO_ENTRY;
typedef struct { BOOLEAN Initialized, GartReady, GartMdlInvalidationFailed; } GMC;
typedef struct {
    BOOLEAN Initialized, Stopping;
    GMC Gmc;
    int BoLock;
    PS4_HW_BO_ENTRY Bos[PS4_HW_MAX_BO_HANDLES];
} PS4_HW_STATE, *PPS4_HW_STATE;
typedef struct {
    ULONG BoHandle, Reserved0, Domain, Flags;
    ULONGLONG GpuMcAddr, ActualSize, Size, Alignment;
} PS4GPU_ESCAPE_BO_CREATE, *PPS4GPU_ESCAPE_BO_CREATE;
static PS4_HW_STATE *Active;
static int AllocCalls, FreeCalls, FailAlloc, FailFree, CancelOwner, Quarantine, Stop, FailHandle;
static ULONG Ps4HwAllocHandleLocked(PPS4_HW_STATE h)
{ (void)h; return FailHandle ? 0 : 7; }
static NTSTATUS Allocate(PS4_GPU_ALLOC *a)
{
    ++AllocCalls;
    if (CancelOwner || Quarantine || Stop)
    {
        assert(Active->Bos[0].InUse && Active->Bos[0].DestroyPending &&
               Active->Bos[0].RefCount == 1);
        if (CancelOwner) {
            Active->Bos[0].OwnerPid = NULL;
            Active->Bos[0].OwnerDevice = NULL;
        }
        if (Quarantine) Active->Gmc.GartMdlInvalidationFailed = TRUE;
        if (Stop) Active->Stopping = TRUE;
    }
    if (FailAlloc) {
        if (FailAlloc == 2) a->Size = PAGE_SIZE;
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    a->Size = PAGE_SIZE;
    a->GpuMcAddr = 0x10000;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4Gmc7VramAlloc(GMC *g, ULONGLONG size, ULONGLONG align,
                                 BOOLEAN map, PS4_GPU_ALLOC *a)
{ (void)g; (void)size; (void)align; (void)map; return Allocate(a); }
static NTSTATUS Ps4Gmc7GttAlloc(GMC *g, ULONGLONG size, BOOLEAN zero, PS4_GPU_ALLOC *a)
{ (void)g; (void)size; (void)zero; return Allocate(a); }
static void Ps4Gmc7FlushHdp(GMC *g) { (void)g; }
static void Ps4HwUnmapBoMapping(PMDL m, PVOID v, PEPROCESS p)
{ (void)m; (void)v; (void)p; }
static void Ps4HwFreeAlloc(GMC *g, PS4_GPU_ALLOC *a)
{
    (void)g; ++FreeCalls;
    if (!FailFree) memset(a, 0, sizeof(*a));
}
""" + finish_bo.group() + "\n" + create_bo.group() + r"""
static void Reset(PS4_HW_STATE *h, PS4GPU_ESCAPE_BO_CREATE *req)
{
    memset(h, 0, sizeof(*h)); memset(req, 0, sizeof(*req));
    h->Initialized = h->Gmc.Initialized = h->Gmc.GartReady = TRUE;
    req->Domain = PS4GPU_BO_DOMAIN_GTT;
    req->Size = PAGE_SIZE;
    Active = h;
    AllocCalls = FreeCalls = FailAlloc = FailFree = CancelOwner = Quarantine = Stop = FailHandle = 0;
}
int main(void)
{
    PS4_HW_STATE h;
    PS4GPU_ESCAPE_BO_CREATE req;
    HANDLE pid = &h;
    PVOID owner = &req;
    (void)&Ps4HwFinishRetiredBo;

    Reset(&h, &req);
    h.Bos[0].InUse = h.Bos[1].InUse = TRUE;
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_INSUFFICIENT_RESOURCES);
    assert(AllocCalls == 0 && FreeCalls == 0 && req.BoHandle == 0);

    Reset(&h, &req); FailHandle = 1;
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_INSUFFICIENT_RESOURCES);
    assert(AllocCalls == 0 && !h.Bos[0].InUse);

    Reset(&h, &req); FailAlloc = 1;
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_INSUFFICIENT_RESOURCES);
    assert(AllocCalls == 1 && !h.Bos[0].InUse && req.BoHandle == 0);

    Reset(&h, &req); FailAlloc = 2; FailFree = 1;
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_DEVICE_NOT_READY);
    assert(AllocCalls == 1 && FreeCalls == 1 && h.Bos[0].InUse &&
           h.Bos[0].DestroyPending && h.Bos[0].Alloc.Size == PAGE_SIZE);

    Reset(&h, &req); h.Gmc.GartMdlInvalidationFailed = TRUE;
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_DEVICE_NOT_READY);
    assert(AllocCalls == 0 && !h.Bos[0].InUse);

    Reset(&h, &req);
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_SUCCESS);
    assert(AllocCalls == 1 && h.Bos[0].InUse && !h.Bos[0].DestroyPending &&
           h.Bos[0].RefCount == 0 && h.Bos[0].OwnerPid == pid &&
           req.BoHandle == 7 && req.ActualSize == PAGE_SIZE);

    Reset(&h, &req); req.Domain = PS4GPU_BO_DOMAIN_VRAM;
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_SUCCESS);
    assert(AllocCalls == 1 && h.Bos[0].InUse && req.BoHandle == 7);

    Reset(&h, &req); CancelOwner = FailFree = 1;
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_DEVICE_NOT_READY);
    assert(AllocCalls == 1 && FreeCalls == 1 && h.Bos[0].InUse &&
           h.Bos[0].DestroyPending && h.Bos[0].RefCount == 0 &&
           h.Bos[0].Alloc.Size == PAGE_SIZE && req.BoHandle == 0);

    Reset(&h, &req); CancelOwner = 1;
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_DELETE_PENDING);
    assert(FreeCalls == 1 && !h.Bos[0].InUse && req.BoHandle == 0);

    Reset(&h, &req); Quarantine = FailFree = 1;
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_DEVICE_NOT_READY);
    assert(FreeCalls == 1 && h.Bos[0].InUse && h.Bos[0].Alloc.Size == PAGE_SIZE &&
           req.BoHandle == 0);

    Reset(&h, &req); Stop = 1;
    assert(Ps4HwHandleBoCreate(&h, owner, pid, &req) == STATUS_DEVICE_NOT_READY);
    assert(FreeCalls == 1 && !h.Bos[0].InUse && req.BoHandle == 0);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "bo-create.c"
    binary = path.with_suffix("")
    path.write_text(create_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

uvd_fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef int NTSTATUS, BOOLEAN;
typedef unsigned int ULONG;
typedef unsigned char UCHAR;
typedef void *PVOID, *HANDLE;
#define _In_
#define _In_opt_
#define _Inout_
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_INVALID_LEVEL (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define STATUS_INVALID_HANDLE (-3)
#define STATUS_ACCESS_DENIED (-4)
#define STATUS_INVALID_PARAMETER (-5)
#define STATUS_BUFFER_TOO_SMALL (-6)
#define STATUS_INVALID_ADDRESS (-7)
#define STATUS_INSUFFICIENT_RESOURCES (-8)
#define STATUS_NOT_SUPPORTED (-9)
#define STATUS_INVALID_DEVICE_STATE (-10)
#define PASSIVE_LEVEL 0
#define Executive 0
#define KernelMode 0
#define PagedPool 0
#define PS4_HW_UVD_TRANSFER_TAG 0
#define PS4_GPU_ALLOC_DOMAIN_GTT 1
#define PS4GPU_ESCAPE_OP_UVD_H264_RESERVE 1
#define PS4_HW_RING_NONE 0
#define MAXLONG 0x7fffffff
#define MAXULONG 0xffffffffU
#define RTL_NUMBER_OF(a) (sizeof(a)/sizeof((a)[0]))
#define KeGetCurrentIrql() 0
#define KeWaitForSingleObject(lock, ...) ((void)(lock))
#define KeReleaseMutex(lock, ...) ((void)(lock))
#define Ps4GpuLog(...) ((void)0)
#define RtlCopyMemory(d,s,n) memcpy(d,s,n)
#define RtlZeroMemory(d,n) memset(d,0,n)
typedef struct { BOOLEAN GartMdlInvalidationFailed; } GMC;
typedef struct { ULONG Domain, Size; BOOLEAN CpuVaMapped; PVOID CpuVa; } ALLOC;
typedef struct {
    BOOLEAN InUse, DestroyPending;
    ULONG Handle;
    int RefCount;
    HANDLE OwnerPid;
    PVOID OwnerDevice;
    ALLOC Alloc;
} PS4_HW_BO_ENTRY, *PPS4_HW_BO_ENTRY;
typedef struct {
    ULONG Session, CodedWidth, CodedHeight, MaxBitstreamBytes;
    HANDLE OwnerPid;
    PVOID OwnerDevice;
} PS4_HW_UVD_RESERVATION;
typedef struct {
    BOOLEAN Initialized, Stopping;
    int BoLock;
    ULONG PciVendorId, LastUvdSession;
    GMC Gmc;
    PS4_HW_BO_ENTRY Bos[2];
    PS4_HW_UVD_RESERVATION Session;
} PS4_HW_STATE, *PPS4_HW_STATE;
typedef struct { GMC *Gmc; } UVD_OWNER;
typedef struct { UVD_OWNER *Owner; ULONG CpuSignature; } PS4_HW_UVD_EXECUTION;
typedef struct {
    ULONG BitstreamBo, Nv12Bo, VisibleWidth, VisibleHeight, Session;
    struct { ULONG BitstreamBytes, CodedWidth, CodedHeight; } Picture;
} PS4_UVD_H264_FRAME_TRANSFER;
typedef struct {
    struct { ULONG Op; } Header;
    ULONG Session, CodedWidth, CodedHeight, MaxBitstreamBytes;
} PS4GPU_ESCAPE_UVD_H264_SESSION;
typedef struct { int unused; } PS4_UVD_H264_DECODE;
static PS4_HW_STATE *Active;
static ULONG DecodeCalls;
static ULONG Ps4UvdGetPackedNv12Bytes(ULONG w, ULONG h) { (void)w; (void)h; return 16; }
static PS4_HW_UVD_RESERVATION *Ps4HwFindUvdReservationLocked(PPS4_HW_STATE h, ULONG id)
{ return h->Session.Session == id ? &h->Session : NULL; }
static PPS4_HW_BO_ENTRY Ps4HwFindBoLocked(PPS4_HW_STATE h, ULONG id)
{ return id >= 1 && id <= 2 && h->Bos[id-1].InUse ? &h->Bos[id-1] : NULL; }
static void *ExAllocatePoolWithTag(int pool, size_t size, int tag)
{ (void)pool; (void)tag; return malloc(size); }
static void ExFreePoolWithTag(void *p, int tag) { (void)tag; free(p); }
static NTSTATUS Ps4UvdDecodeLiverpoolH264Packed(ULONG pci, ULONG cpu, UVD_OWNER *owner,
    const PS4_UVD_H264_FRAME_TRANSFER *frame, const UCHAR *input, ULONG size,
    UCHAR *output, ULONG outsize, PS4_UVD_H264_DECODE *scratch)
{
    (void)pci; (void)cpu; (void)owner; (void)input;
    (void)size; (void)output; (void)outsize; (void)scratch;
    if (frame->BitstreamBo == frame->Nv12Bo)
        assert(Active->Bos[0].RefCount == 2 && Active->Bos[1].RefCount == 0);
    else
        assert(Active->Bos[0].RefCount == 1 && Active->Bos[1].RefCount == 1);
    ++DecodeCalls; return STATUS_SUCCESS;
}
static void Ps4HwReleaseBo(PPS4_HW_STATE h, ULONG id, int ring, int fence)
{ (void)ring; (void)fence; assert(h->Bos[id-1].RefCount); --h->Bos[id-1].RefCount; }
""" + uvd_reservation.group() + "\n" + uvd_frame.group() + r"""
int main(void)
{
    UCHAR data[2][16] = {{0}};
    PS4_HW_STATE h = {.Initialized = TRUE};
    UVD_OWNER owner = {.Gmc = &h.Gmc};
    PS4_HW_UVD_EXECUTION uvd = {.Owner = &owner};
    PS4_UVD_H264_FRAME_TRANSFER f = {.BitstreamBo=1, .Nv12Bo=2, .Session=1,
        .Picture = {.BitstreamBytes=4, .CodedWidth=4, .CodedHeight=4}};
    PS4GPU_ESCAPE_UVD_H264_SESSION request = {
        .Header.Op=PS4GPU_ESCAPE_OP_UVD_H264_RESERVE, .CodedWidth=4, .CodedHeight=4,
        .MaxBitstreamBytes=16
    };
    h.Stopping = TRUE;
    assert(Ps4HwUvdReservation(&h, NULL, NULL, &request) == STATUS_DEVICE_NOT_READY);
    h.Stopping = FALSE; h.Gmc.GartMdlInvalidationFailed = TRUE;
    assert(Ps4HwUvdReservation(&h, NULL, NULL, &request) == STATUS_DEVICE_NOT_READY);
    h.Gmc.GartMdlInvalidationFailed = FALSE;
    assert(Ps4HwUvdReservation(&h, NULL, NULL, &request) == STATUS_SUCCESS && request.Session == 1);
    h.Stopping = TRUE; request.Header.Op = 2;
    assert(Ps4HwUvdReservation(&h, NULL, NULL, &request) == STATUS_SUCCESS);
    h.Stopping = FALSE;
    h.Session = (PS4_HW_UVD_RESERVATION){.Session=1, .CodedWidth=4, .CodedHeight=4,
                                         .MaxBitstreamBytes=16};
    for (int i=0; i<2; ++i)
        h.Bos[i] = (PS4_HW_BO_ENTRY){.InUse=TRUE, .Handle=(ULONG)i+1,
            .Alloc={.Domain=PS4_GPU_ALLOC_DOMAIN_GTT, .Size=16, .CpuVaMapped=TRUE, .CpuVa=data[i]}};
    Active = &h;
    h.Stopping = TRUE;
    assert(Ps4HwHandleUvdFrame(&h, &uvd, NULL, NULL, &f) == STATUS_DEVICE_NOT_READY);
    assert(!DecodeCalls && !h.Bos[0].RefCount && !h.Bos[1].RefCount);
    h.Stopping = FALSE; h.Gmc.GartMdlInvalidationFailed = TRUE;
    assert(Ps4HwHandleUvdFrame(&h, &uvd, NULL, NULL, &f) == STATUS_DEVICE_NOT_READY);
    assert(!DecodeCalls && !h.Bos[0].RefCount && !h.Bos[1].RefCount);
    h.Gmc.GartMdlInvalidationFailed = FALSE;
    assert(Ps4HwHandleUvdFrame(&h, &uvd, NULL, NULL, &f) == STATUS_SUCCESS);
    assert(DecodeCalls == 1 && !h.Bos[0].RefCount && !h.Bos[1].RefCount);
    f.Nv12Bo = f.BitstreamBo;
    h.Bos[0].RefCount = MAXLONG - 1;
    assert(Ps4HwHandleUvdFrame(&h, &uvd, NULL, NULL, &f) == STATUS_INSUFFICIENT_RESOURCES);
    assert(h.Bos[0].RefCount == MAXLONG - 1 && DecodeCalls == 1);
    h.Bos[0].RefCount = 0;
    assert(Ps4HwHandleUvdFrame(&h, &uvd, NULL, NULL, &f) == STATUS_SUCCESS);
    assert(DecodeCalls == 2 && !h.Bos[0].RefCount && !h.Bos[1].RefCount);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "uvd-stop.c"
    binary = path.with_suffix("")
    path.write_text(uvd_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
