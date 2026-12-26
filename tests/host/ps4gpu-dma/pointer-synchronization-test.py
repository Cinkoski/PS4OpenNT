#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual software-pointer callbacks against a busy scanout."""

import argparse
from pathlib import Path
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
pointer = (args.root / "drivers/directx/ps4softgpu/pointer.c").read_text()

fixture = r"""
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define _In_
#define _Out_
#define _Inout_
#define APIENTRY
#define TRUE true
#define FALSE false
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_DELETE_PENDING (-2)
#define NT_SUCCESS(x) ((x) >= 0)
#define SOFTGPU_DEVICE_MAGIC 123
#define SOFTGPU_POINTER_MAX_WIDTH 64
#define SOFTGPU_POINTER_MAX_HEIGHT 64
#define Executive 0
#define KernelMode 0
#define min(a,b) ((a) < (b) ? (a) : (b))
#define max(a,b) ((a) > (b) ? (a) : (b))
#define RtlZeroMemory(p,n) memset(p,0,n)
#define RtlCopyMemory(d,s,n) memcpy(d,s,n)
#define KeMemoryBarrier() __sync_synchronize()

typedef bool BOOLEAN;
typedef int NTSTATUS, KIRQL;
typedef void VOID, *PVOID;
typedef uint32_t ULONG, *PULONG;
typedef int32_t LONG;
typedef int64_t LONGLONG;
typedef uint8_t UCHAR, *PUCHAR;
typedef size_t SIZE_T;
typedef struct { LONG left, top, right, bottom; } RECT, *PRECT;
typedef pthread_mutex_t KMUTEX;
typedef struct {
    ULONG VidPnSourceId;
    LONG X, Y;
    struct { BOOLEAN Procedural, Reserved, Visible; } Flags;
} DXGKARG_SETPOINTERPOSITION;
typedef struct {
    ULONG VidPnSourceId;
    struct { ULONG Value; } Flags;
    const void *pPixels;
    ULONG Width, Height, Pitch, XHot, YHot;
} DXGKARG_SETPOINTERSHAPE;
typedef struct {
    ULONG Magic;
    int ScanoutRundown;
    KMUTEX ScanoutMutex, PointerMutex, PointerLock;
    volatile LONG Stopped;
    BOOLEAN PlatformHardwarePointer, PlatformSwitchablePointer;
    BOOLEAN PointerShapeValid, PointerVisible, PointerBackingValid, ScanoutVisible, TimingActive;
    ULONG PointerPixels[64*64], PointerBacking[64*64];
    ULONG PointerWidth, PointerHeight, PointerHotX, PointerHotY, PointerShapeGeneration;
    LONG PointerX, PointerY, PointerOriginX, PointerOriginY;
    RECT PointerSavedRect;
    ULONG Width, Height, ScanoutPitch;
    SIZE_T ScanoutSize;
    void *Scanout;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;

static SOFTGPU_DEVICE Device;
static pthread_mutex_t EventMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t Event = PTHREAD_COND_INITIALIZER;
static BOOLEAN Attempted, Done;
static int UpdateCalls;
static BOOLEAN ExAcquireRundownProtection(int *r) { (void)r; return TRUE; }
static void ExReleaseRundownProtection(int *r) { (void)r; }
static LONG InterlockedCompareExchange(volatile LONG *p, LONG x, LONG c)
{ (void)x; (void)c; return __atomic_load_n(p, __ATOMIC_SEQ_CST); }
static NTSTATUS KeWaitForSingleObject(KMUTEX *m, int a, int b, BOOLEAN c, void *d)
{
    (void)a; (void)b; (void)c; (void)d;
    if (m == &Device.ScanoutMutex)
    {
        pthread_mutex_lock(&EventMutex);
        Attempted = TRUE;
        pthread_cond_signal(&Event);
        pthread_mutex_unlock(&EventMutex);
    }
    assert(!pthread_mutex_lock(m));
    return STATUS_SUCCESS;
}
static void KeReleaseMutex(KMUTEX *m, BOOLEAN b) { (void)b; assert(!pthread_mutex_unlock(m)); }
static void KeAcquireSpinLock(KMUTEX *m, KIRQL *i) { *i = 0; assert(!pthread_mutex_lock(m)); }
static void KeReleaseSpinLock(KMUTEX *m, KIRQL i) { (void)i; assert(!pthread_mutex_unlock(m)); }
static void SoftGpuPlatformScanoutWritten(PSOFTGPU_DEVICE d, const RECT *r) { (void)d; (void)r; }
static NTSTATUS SoftGpuPlatformUpdatePointer(PSOFTGPU_DEVICE d)
{ (void)d; ++UpdateCalls; return STATUS_SUCCESS; }
"""

cases = r"""
typedef struct { int Kind; NTSTATUS Status; } THREAD_ARGS;
static void *Worker(void *opaque)
{
    THREAD_ARGS *args = opaque;
    const ULONG pixel = 0xFFFFFFFF;
    const DXGKARG_SETPOINTERPOSITION pos = {.Flags.Visible = TRUE};
    const DXGKARG_SETPOINTERSHAPE shape = {
        .Flags.Value=2, .pPixels=&pixel, .Width=1, .Height=1, .Pitch=4
    };
    if (args->Kind == 0)
        args->Status = SoftGpuDdiSetPointerPosition(&Device, &pos);
    else if (args->Kind == 1)
        args->Status = SoftGpuDdiSetPointerShape(&Device, &shape);
    else
        args->Status = SoftGpuPointerSetPlatformHardware(&Device, args->Kind == 3);
    pthread_mutex_lock(&EventMutex);
    Done = TRUE;
    pthread_cond_signal(&Event);
    pthread_mutex_unlock(&EventMutex);
    return NULL;
}

static void WaitForEvent(void)
{
    struct timespec deadline;
    assert(!clock_gettime(CLOCK_REALTIME, &deadline));
    deadline.tv_sec += 5;
    pthread_mutex_lock(&EventMutex);
    while (!Attempted && !Done)
    {
        int result = pthread_cond_timedwait(&Event, &EventMutex, &deadline);
        assert(result == 0);
    }
}

static void Run(int kind, BOOLEAN hardware, BOOLEAN expect_scanout, BOOLEAN stop)
{
    pthread_t thread;
    THREAD_ARGS args = {.Kind=kind};
    ULONG pixel = 0xFF112233;
    memset(&Device, 0, sizeof(Device));
    assert(!pthread_mutex_init(&Device.ScanoutMutex, NULL));
    assert(!pthread_mutex_init(&Device.PointerMutex, NULL));
    assert(!pthread_mutex_init(&Device.PointerLock, NULL));
    Device.Magic = SOFTGPU_DEVICE_MAGIC;
    Device.PlatformHardwarePointer = hardware;
    Device.PlatformSwitchablePointer = TRUE;
    Device.PointerShapeValid = Device.PointerVisible = TRUE;
    Device.ScanoutVisible = Device.TimingActive = TRUE;
    Device.PointerWidth = Device.PointerHeight = Device.Width = Device.Height = 1;
    Device.ScanoutPitch = Device.ScanoutSize = sizeof(pixel);
    Device.PointerPixels[0] = 0xFFFFFFFF;
    Device.Scanout = &pixel;
    Attempted = Done = FALSE;
    UpdateCalls = 0;
    assert(!pthread_mutex_lock(&Device.ScanoutMutex));
    assert(!pthread_create(&thread, NULL, Worker, &args));
    WaitForEvent();
    assert(Attempted == expect_scanout && Done != expect_scanout);
    pthread_mutex_unlock(&EventMutex);
    if (expect_scanout && !stop && kind == 0)
        pixel = 0xFF223344;
    if (stop)
        __atomic_store_n(&Device.Stopped, 1, __ATOMIC_SEQ_CST);
    assert(!pthread_mutex_unlock(&Device.ScanoutMutex));
    assert(!pthread_join(thread, NULL));
    if (stop && kind < 2)
    {
        assert(args.Status == STATUS_DELETE_PENDING && pixel == 0xFF112233);
    }
    else
    {
        assert(args.Status == STATUS_SUCCESS);
        if (!hardware && kind == 0)
            assert(pixel == 0xFFFFFFFF && Device.PointerBacking[0] == 0xFF223344);
    }
    if (hardware && (kind < 2 || kind == 3))
        assert(UpdateCalls == 1);
    assert(!pthread_mutex_destroy(&Device.PointerLock));
    assert(!pthread_mutex_destroy(&Device.PointerMutex));
    assert(!pthread_mutex_destroy(&Device.ScanoutMutex));
}

int main(void)
{
    Run(0, FALSE, TRUE, FALSE);
    Run(1, FALSE, TRUE, FALSE);
    Run(2, TRUE, TRUE, FALSE);
    Run(3, FALSE, TRUE, FALSE);
    Run(0, FALSE, TRUE, TRUE);
    Run(1, FALSE, TRUE, TRUE);
    Run(2, TRUE, TRUE, TRUE);
    Run(0, TRUE, FALSE, FALSE);
    Run(1, TRUE, FALSE, FALSE);
    Run(3, TRUE, FALSE, FALSE);
    Run(2, FALSE, FALSE, FALSE);
    return 0;
}
"""

assert pointer.count('#include "softgpu.h"') == 1
with tempfile.TemporaryDirectory() as directory:
    source = Path(directory) / "pointer.c"
    executable = source.with_suffix("")
    source.write_text(pointer.replace('#include "softgpu.h"', fixture) + cases)
    subprocess.run([args.cc, "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-pthread",
                    "-Wall", "-Wextra", "-Werror", str(source), "-o", str(executable)],
                   check=True)
    subprocess.run([str(executable)], check=True)
