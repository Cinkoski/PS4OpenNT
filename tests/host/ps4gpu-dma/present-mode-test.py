#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the real PresentDisplayOnly validation across a mode change."""

import argparse
from pathlib import Path
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
source = (args.root / "drivers/directx/ps4softgpu/vidpn.c").read_text()
start = source.index("NTSTATUS\nAPIENTRY\nSoftGpuDdiPresentDisplayOnly(")
end = source.index("\nstatic NTSTATUS\nSoftGpuScheduleScanout(", start)

fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define _In_
#define APIENTRY
#define PAGED_CODE()
#define TRUE true
#define FALSE false
#define NT_SUCCESS(x) ((x) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_INVALID_BUFFER_SIZE (-2)
#define STATUS_DELETE_PENDING (-3)
#define STATUS_NOT_SUPPORTED (-4)
#define STATUS_DEVICE_NOT_READY (-5)
#define SOFTGPU_DEVICE_MAGIC 123
#define SOFTGPU_DISPLAY_BYTES_PER_PIXEL 4
#define MAXULONG_PTR SIZE_MAX
#define Executive 0
#define KernelMode 0
#define KeMemoryBarrier() ((void)0)
typedef bool BOOLEAN;
typedef int NTSTATUS, KIRQL;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef size_t SIZE_T;
typedef void *PVOID;
typedef unsigned char *PUCHAR;
typedef struct { int left, top, right, bottom; } RECT;
typedef struct { RECT DestRect; } MOVE;
typedef struct {
    ULONG VidPnSourceId, BytesPerPixel, NumMoves, NumDirtyRects;
    int Pitch;
    const void *pSource;
    const MOVE *pMoves;
    const RECT *pDirtyRect;
    struct { ULONG Value; } Flags;
} DXGKARG_PRESENT_DISPLAYONLY;
typedef struct {
    ULONG Magic, Width, Height, CurrentPrimaryPitch, ScanoutPitch;
    ULONG ScanoutRundown, ScanoutMutex, ScanoutLock, Stopped;
    BOOLEAN PlatformDirectScanout, ScanoutShadowed, CurrentPrimaryValid;
    BOOLEAN PlatformHardwarePointer;
    ULONGLONG CurrentPrimaryOffset;
    PVOID FrameBuffer, Scanout;
    SIZE_T FrameBufferSize, ScanoutSize;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
static SOFTGPU_DEVICE Device;
static ULONG NextWidth, NextHeight, PlatformCalls, StageCalls;
static SIZE_T LastSourceSize;
static NTSTATUS PlatformStatus;
static BOOLEAN ExAcquireRundownProtection(ULONG *r) { (void)r; return TRUE; }
static void ExReleaseRundownProtection(ULONG *r) { (void)r; }
static NTSTATUS KeWaitForSingleObject(ULONG *mutex, int a, int b, BOOLEAN c, void *d)
{
    (void)mutex; (void)a; (void)b; (void)c; (void)d;
    Device.Width = NextWidth;
    Device.Height = NextHeight;
    return STATUS_SUCCESS;
}
static void KeReleaseMutex(ULONG *m, BOOLEAN b) { (void)m; (void)b; }
static ULONG InterlockedCompareExchange(ULONG *p, ULONG x, ULONG c)
{ (void)x; (void)c; return *p; }
static void KeAcquireSpinLock(ULONG *lock, KIRQL *irql) { (void)lock; *irql = 0; }
static void KeReleaseSpinLock(ULONG *lock, KIRQL irql) { (void)lock; (void)irql; }
static NTSTATUS SoftGpuPlatformPresentDisplayOnly(PSOFTGPU_DEVICE d, const DXGKARG_PRESENT_DISPLAYONLY *p)
{ (void)d; (void)p; ++PlatformCalls; return PlatformStatus; }
static BOOLEAN SoftGpuClipPresentRect(PSOFTGPU_DEVICE d, const RECT *in, RECT *out)
{ (void)d; *out = *in; return TRUE; }
static NTSTATUS SoftGpuPresentRectStaged(PSOFTGPU_DEVICE d, const void *src, SIZE_T size,
                                       ULONG pitch, PVOID dst, SIZE_T dstsize,
                                       ULONG dstpitch, BOOLEAN composite, const RECT *rect)
{
    (void)d; (void)src; (void)pitch; (void)dst; (void)dstsize;
    (void)dstpitch; (void)composite; (void)rect;
    LastSourceSize = size;
    ++StageCalls;
    return STATUS_SUCCESS;
}
static void SoftGpuPlatformScanoutWritten(PSOFTGPU_DEVICE d, const RECT *r)
{ (void)d; (void)r; }
"""

cases = r"""
static void Reset(void)
{
    memset(&Device, 0, sizeof(Device));
    Device.Magic = SOFTGPU_DEVICE_MAGIC;
    Device.Width = Device.Height = 1;
    Device.Scanout = &Device;
    Device.ScanoutPitch = 4;
    Device.ScanoutSize = 8;
    NextWidth = NextHeight = 1;
    PlatformCalls = StageCalls = 0;
    LastSourceSize = 0;
    PlatformStatus = STATUS_SUCCESS;
}

int main(void)
{
    ULONG pixels[2] = {0, 0};
    RECT rect = {0, 0, 1, 1};
    DXGKARG_PRESENT_DISPLAYONLY request = {
        .BytesPerPixel=4, .Pitch=4, .pSource=pixels,
        .NumDirtyRects=1, .pDirtyRect=&rect
    };
    Reset();
    NextWidth = 2;
    assert(SoftGpuDdiPresentDisplayOnly(&Device, &request) == STATUS_INVALID_BUFFER_SIZE);
    assert(PlatformCalls == 0 && StageCalls == 0);

    Reset();
    NextHeight = 2;
    PlatformStatus = STATUS_NOT_SUPPORTED;
    assert(SoftGpuDdiPresentDisplayOnly(&Device, &request) == STATUS_SUCCESS);
    assert(PlatformCalls == 1 && StageCalls == 1 && LastSourceSize == 8);

    Reset();
    assert(SoftGpuDdiPresentDisplayOnly(&Device, &request) == STATUS_SUCCESS);
    assert(PlatformCalls == 1);

    Reset();
    request.NumDirtyRects = 0;
    request.Pitch = 1;
    assert(SoftGpuDdiPresentDisplayOnly(&Device, &request) == STATUS_INVALID_BUFFER_SIZE);
    assert(PlatformCalls == 0);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    c_file = Path(directory) / "present.c"
    executable = c_file.with_suffix("")
    c_file.write_text(fixture + source[start:end] + cases)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(c_file), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
