#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""ScanoutFlip: run the real present and flip code against a simulated display controller."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

driver = args.root / "drivers/directx/ps4gpu"
dce = (driver / "ps4_dce8.c").read_text()
platform = (driver / "platform_ps4gpu.c").read_text()


def function(source, name):
    match = re.search(rf"^(?:static )?\w+\n{name}\([^;{{]*\)\n\{{.*?^\}}$", source, re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"Could not extract {name}")
    return match.group()


# The paths that write to the fixed scanout, or hand it over, have to restore it first.
for name, marker in (("Ps4GpuSetMode", "Ps4Dce8SetPrimary("),
                     ("SoftGpuPlatformPresentDisplayOnly", "PlatformHardwarePointer"),
                     ("SoftGpuPlatformStopScanout", "Ps4GpuCleanupContext("),
                     ("Ps4GpuQuiesceForWarmRestart", "Ps4WddmDmaQuiesceForWarmRestart(")):
    body = re.search(rf"^{name}\(.*?^\}}$|^static NTSTATUS NTAPI\n{name}\(.*?^\}}$", platform,
                     re.MULTILINE | re.DOTALL).group()
    if not 0 <= body.find("Ps4GpuRestoreScanout(") < body.index(marker):
        raise RuntimeError(f"{name} does not restore the fixed scanout first")

registers = "\n".join(re.findall(r"^#define PS4_DCE8_(?!DISPATCH|STALL).*$", dce, re.MULTILINE))
offsets = re.search(r"^static const ULONG g_Ps4Dce8PipeByteOffsets.*?^\};$", dce, re.MULTILINE | re.DOTALL).group()

fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define _In_
#define _Inout_
#define _Out_
#define VOID void
#define PAGED_CODE()
#define TRUE 1
#define FALSE 0
#define PAGE_SIZE 4096
#define MAXULONG 0xFFFFFFFFU
#define MAXLONG 0x7FFFFFFF
#define MAXULONGLONG UINT64_MAX
#define PASSIVE_LEVEL 0
#define KernelMode 0
#define min(a, b) ((a) < (b) ? (a) : (b))
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define NT_SUCCESS(status) ((status) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_INVALID_DEVICE_STATE (-2)
#define STATUS_DEVICE_NOT_READY (-3)
#define STATUS_NOT_SUPPORTED (-4)
#define STATUS_INVALID_BUFFER_SIZE (-5)
#define STATUS_TIMEOUT_ERROR (-6)
#define SOFTGPU_DISPLAY_BYTES_PER_PIXEL 4
#define PS4GPU_FLIP_TIMEOUT_MS 50UL
#define KeMemoryBarrier() ((void)0)
#define KeGetCurrentIrql() PASSIVE_LEVEL
#define Ps4GpuLog(...) ((void)0)
#define Ps4GpuLogTraceEnabled() 0
#define KeAcquireSpinLock(l, o) ((void)(l), *(o) = 0)
#define KeReleaseSpinLock(l, o) ((void)(l), (void)(o))
#define RtlZeroMemory(p, n) ((void)(p), (void)(n), Frame[0] = 0)

typedef int32_t NTSTATUS, LONG;
typedef uint8_t BOOLEAN, UCHAR, *PUCHAR;
typedef uint32_t ULONG, *PULONG;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef long long LONGLONG;
typedef size_t SIZE_T;
typedef void *PVOID;
typedef int KIRQL;
typedef const char *PCSTR;
typedef union { LONGLONG QuadPart; } PHYSICAL_ADDRESS, LARGE_INTEGER;
typedef struct { LONG left, top, right, bottom; } RECT;
struct _PS4_IH_STATE;
""" + re.search(r"^typedef struct _PS4_DCE8_STATE.*?^\} PS4_DCE8_STATE, \*PPS4_DCE8_STATE;$",
                (driver / "ps4_dce8.h").read_text(), re.MULTILINE | re.DOTALL).group() + r"""
#include "ps4_flip_core.h"
#include "ps4_scanout_track.h"

typedef struct { int Initialized; } PS4_SDMA_STATE;
typedef struct { int Initialized; } PS4_2D_STATE;
typedef struct
{
    PS4_DCE8_STATE Dce8;
    struct { PS4_SDMA_STATE Sdma; PS4_2D_STATE Engine2d; int Gfx, Ih; } Hw;
    struct { int Enabled, Lock; ULONGLONG LastGfxFence, LastSdmaFence; ULONG PendingHead, PendingTail;
             LONGLONG HwSubmits, HwGfx3dSubmits, HwGfx3dDraws, QueuedHwPumps, DeferredSoftGpu,
             WatchdogTicks, DmaFaults;
             PPS4_SCANOUT_TRACK ScanoutTrack; PS4_SCANOUT_TRACK ScanoutTrackStorage; } WddmDma;
    PHYSICAL_ADDRESS ScanoutPhys;
    ULONGLONG ScanoutMcAddr, ScanoutSize;
    BOOLEAN StartupDmaQuarantined;
    PS4_FLIP_STATE Flip;
} PS4GPU_CONTEXT, *PPS4GPU_CONTEXT;
typedef struct
{
    PVOID PlatformContext, Scanout, FrameBuffer;
    PHYSICAL_ADDRESS FrameBufferPhys;
    SIZE_T FrameBufferSize, ScanoutSize;
    ULONG Width, Height, ScanoutPitch;
    int ScanoutLock;
    BOOLEAN PlatformDirectScanout;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;

#define WIDTH 1920U
#define HEIGHT 1080U
#define PITCH 7680U
#define STRIDE 8294400ULL /* PITCH * HEIGHT is a multiple of the page size. */
#define WINDOW (32ULL << 20)
#define BAR0 0xE0000000ULL
#define MC 0xF400000000ULL
#define SCANOUT 0x1000000ULL
#define RAM 0x80000000ULL

static ULONG Regs[0x10000];
static int Frame[4];             /* The picture in each buffer of the window; 3 is outside. */
static int Source, FailCopy, FailFence, Latches = 1, ReportsAddress = 1, Setting = 1, CpuCopies;
static ULONGLONG Clock, WaitedGfxFence;
static LONG Ps4WarmDmaSealed;
static PS4GPU_CONTEXT Context;
static SOFTGPU_DEVICE Device;

""" + registers + "\n" + offsets + r"""

static ULONG READ_REGISTER_ULONG(volatile ULONG *Register) { return *Register; }
static void WRITE_REGISTER_ULONG(volatile ULONG *Register, ULONG Value) { *Register = Value; }
static ULONG *Reg(ULONG Offset) { return &Regs[Offset / 4]; }
static LONG InterlockedCompareExchange(volatile LONG *Value, LONG New, LONG Old)
{
    const LONG Was = *Value;

    if (Was == Old)
        *Value = New;
    return Was;
}
static LONG InterlockedIncrement(volatile LONG *Value) { return ++*Value; }

static int Buffer(ULONG High, ULONG Low)
{
    const ULONGLONG Offset = (((ULONGLONG)High << 32) | Low) - (MC + SCANOUT);

    return Offset % STRIDE == 0 && Offset / STRIDE < 3 ? (int)(Offset / STRIDE) : 3;
}
static int Pending(void)
{
    return Buffer(*Reg(PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS_HIGH), *Reg(PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS));
}
static ULONG ShownHigh, ShownLow;
static int Shown(void) { return Buffer(ShownHigh, ShownLow); }

static void VBlank(void)
{
    assert((*Reg(PS4_DCE8_GRPH_FLIP_CONTROL) & PS4_DCE8_GRPH_FLIP_H_RETRACE_EN) == 0);
    if (Latches && (*Reg(PS4_DCE8_GRPH_UPDATE) & PS4_DCE8_GRPH_UPDATE_LOCK) == 0)
    {
        ShownHigh = *Reg(PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS_HIGH);
        ShownLow = *Reg(PS4_DCE8_GRPH_PRIMARY_SURFACE_ADDRESS);
        assert(Shown() != 3);
    }
    *Reg(PS4_DCE8_GRPH_SURFACE_ADDRESS_HIGH_INUSE) = ReportsAddress ? ShownHigh : 0;
    *Reg(PS4_DCE8_GRPH_SURFACE_ADDRESS_INUSE) = ReportsAddress ? ShownLow : 0;
}
static ULONGLONG KeQueryInterruptTime(void) { return Clock; }
static void KeDelayExecutionThread(int Mode, BOOLEAN Alertable, LARGE_INTEGER *Interval)
{
    (void)Mode; (void)Alertable;
    Clock -= Interval->QuadPart;
    if (Clock % 160000 == 0)
        VBlank();
}
static NTSTATUS Ps4GpuReadParameterDword(const wchar_t *Name, ULONG *Value)
{
    assert(wcscmp(Name, L"ScanoutFlip") == 0);
    if (Setting < 0)
        return -1;
    *Value = (ULONG)Setting;
    return 0;
}

static NTSTATUS Ps4_2dWaitScanoutFence(PS4_2D_STATE *Engine, ULONG Timeout)
{
    (void)Engine; (void)Timeout;
    return FailFence ? STATUS_TIMEOUT_ERROR : STATUS_SUCCESS;
}
static int CountedCopies;
static ULONGLONG Ps4WddmTimesBegin(const void *Wddm) { assert(Wddm == &Context.WddmDma); return Clock; }
static void Ps4WddmDmaCountPresentCopy(void *Wddm, ULONGLONG Begin)
{ assert(Wddm == &Context.WddmDma && Begin <= Clock); ++CountedCopies; }
static void Ps4_2dPublishScanoutFence(PS4_2D_STATE *Engine, ULONGLONG Fence)
{ (void)Engine; assert(Fence != 0); }
static NTSTATUS Ps4SdmaCopy2DWithWait(PS4_SDMA_STATE *Sdma, ULONGLONG Dst, ULONG DstPitch, ULONG Dx, ULONG Dy,
    ULONGLONG Src, ULONG SrcPitch, ULONG Sx, ULONG Sy, ULONG Width, ULONG Height, ULONG Bpp,
    ULONGLONG WaitAddress, ULONG WaitRef, PULONGLONG Fence)
{
    const int To = Buffer((ULONG)(Dst >> 32), (ULONG)Dst);

    (void)Sdma; (void)DstPitch; (void)SrcPitch; (void)WaitAddress; (void)WaitRef;
    assert(To != 3 && Dx == 0 && Dy == 0 && Sx == 0 && Sy == 0 && Bpp == 4);
    assert(Width <= WIDTH && Height <= HEIGHT);
    if (FailCopy)
        return STATUS_DEVICE_NOT_READY;
    /* A whole frame changes no visible buffer, and none that can become visible at any time. */
    if (Context.Flip.Ready && Latches && Width == WIDTH)
        assert(To != Shown() && To != Pending());
    Frame[To] = Src >= MC ? Frame[Buffer((ULONG)(Src >> 32), (ULONG)Src)] : Source;
    *Fence = 1;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4SdmaCopy2D(PS4_SDMA_STATE *Sdma, ULONGLONG Dst, ULONG DstPitch, ULONG Dx, ULONG Dy,
    ULONGLONG Src, ULONG SrcPitch, ULONG Sx, ULONG Sy, ULONG Width, ULONG Height, ULONG Bpp, PULONGLONG Fence)
{
    return Ps4SdmaCopy2DWithWait(Sdma, Dst, DstPitch, Dx, Dy, Src, SrcPitch, Sx, Sy, Width, Height, Bpp, 0, 0, Fence);
}
static NTSTATUS Ps4SdmaFill(PS4_SDMA_STATE *Sdma, ULONGLONG Dst, ULONG Value, ULONG Bytes, PULONGLONG Fence)
{
    (void)Sdma; (void)Bytes;
    assert(Dst == MC + SCANOUT && Value == 0);
    Frame[0] = 0;
    *Fence = 1;
    return STATUS_SUCCESS;
}
static NTSTATUS SoftGpu2dCopyRect(const void *Src, SIZE_T SrcSize, ULONG SrcPitch, const RECT *SrcRect,
    void *Dst, SIZE_T DstSize, ULONG DstPitch, const RECT *DstRect)
{
    (void)Src; (void)SrcSize; (void)SrcPitch; (void)SrcRect; (void)DstSize; (void)DstPitch; (void)DstRect;
    assert(Dst == Device.Scanout && Pending() == 0);
    Frame[0] = Source;
    ++CpuCopies;
    return STATUS_SUCCESS;
}
#define SoftGpu2dResolveSlabRange(b, s, p, n, o) (*(o) = 0, STATUS_SUCCESS)
#define Ps4HwPrepareWaitGfxForSdma(h, f, a, r) ((void)(h), WaitedGfxFence = (f), *(a) = 0, *(r) = 0, STATUS_SUCCESS)
#define Ps4Gfx7WaitFence(g, c, f, t) (WaitedGfxFence = (f), STATUS_SUCCESS)
#define Ps4SdmaWaitFence(s, f, t) STATUS_SUCCESS
#define Ps4WddmDmaKickRetire(w) ((void)(w))
#define Ps4WddmDmaTranslateSlabAddr(w, p, n, m, o) ((void)(w), *(m) = (p) - RAM + 0x1000, *(o) = 0, TRUE)
#define Ps4IhLogStatusSnapshot(i, n) ((void)(n))
#define Ps4Dce8FlushHdp(d) ((void)(d))
#define Ps4Dce8SetPrimary(d, a, p, w, h) (assert(!"no surface outside the slab"), STATUS_NOT_SUPPORTED)

""" + "\n\n".join(
    [function(dce, name) for name in (
        "Ps4Dce8RegInBounds", "Ps4Dce8PipeByteOffset", "Ps4Dce8PipeRead32", "Ps4Dce8PipeWrite32",
        "Ps4Dce8PipeRegInBounds", "Ps4Dce8CpuPhysToMc", "Ps4Dce8ValidatePrimarySurface",
        "Ps4Dce8QueueFlip", "Ps4Dce8GetScanoutAddress")] +
    [function(platform, name) for name in (
        "Ps4GpuWaitForFlip", "Ps4GpuRestoreScanout", "Ps4GpuDisableFlips", "Ps4GpuBeginFlip",
        "Ps4GpuEndFlip", "Ps4GpuConfigureFlips", "SoftGpuPlatformPrepareSystemDisplay",
        "SoftGpuPlatformSetPrimary")]) + r"""

static void Start(void)
{
    memset(Regs, 0, sizeof(Regs));
    memset(Frame, 0, sizeof(Frame));
    memset(&Context, 0, sizeof(Context));
    memset(&Device, 0, sizeof(Device));
    FailCopy = FailFence = CpuCopies = 0;
    Latches = ReportsAddress = 1;
    Context.Dce8 = (PS4_DCE8_STATE){.MmioBase = (volatile UCHAR *)Regs, .MmioLength = sizeof(Regs),
        .Bar0Phys = BAR0, .Bar0Size = 256ULL << 20, .McFbBase = MC, .McFbSize = 1ULL << 30,
        .ActiveWidth = WIDTH, .ActiveHeight = HEIGHT, .ActivePitchBytes = PITCH, .Initialized = TRUE};
    Context.Hw.Sdma.Initialized = Context.Hw.Engine2d.Initialized = Context.WddmDma.Enabled = 1;
    Context.ScanoutPhys.QuadPart = BAR0 + SCANOUT;
    Context.ScanoutMcAddr = MC + SCANOUT;
    Context.ScanoutSize = WINDOW;
    Device.PlatformContext = &Context;
    Device.Scanout = &Frame[0];
    Device.FrameBuffer = &Source;
    Device.FrameBufferPhys.QuadPart = RAM;
    Device.FrameBufferSize = 192U << 20;
    Device.ScanoutSize = WINDOW;
    Device.Width = WIDTH;
    Device.Height = HEIGHT;
    Device.ScanoutPitch = PITCH;
    Device.PlatformDirectScanout = TRUE;
    assert(Ps4Dce8QueueFlip(&Context.Dce8, BAR0 + SCANOUT) == STATUS_SUCCESS);
    VBlank();
    assert(Shown() == 0);
    Ps4GpuConfigureFlips(&Device, &Context);
}

static NTSTATUS Present(int Picture, ULONG Width, BOOLEAN Visible)
{
    const PHYSICAL_ADDRESS Primary = {RAM + 0x100000};

    Source = Picture;
    return SoftGpuPlatformSetPrimary(&Device, Primary, PITCH, Width, HEIGHT, Visible);
}

int main(void)
{
    int Picture, Used = 0;

    /* Off by default, for other values, and without direct scanout. */
    for (Setting = -1; Setting < 4; ++Setting)
    {
        Start();
        assert(Context.Flip.Ready == (Setting == 1));
        if (Setting != 1)
        {
            CountedCopies = 0;
            assert(Present(5, WIDTH, TRUE) == STATUS_SUCCESS && Pending() == 0 && Frame[0] == 5);
            /* A frame that the CPU copies has no wait for SDMA. */
            FailCopy = 1;
            assert(Present(5, WIDTH, TRUE) == STATUS_SUCCESS && CpuCopies == 1 && CountedCopies == 1);
        }
    }
    Setting = 1;
    Start();
    Device.PlatformDirectScanout = FALSE;
    Ps4GpuConfigureFlips(&Device, &Context);
    assert(!Context.Flip.Ready);
    Device.PlatformDirectScanout = TRUE;

    /* Three frames of 2560x1440 do not fit the window. */
    Device.ScanoutPitch = 10240;
    Device.Height = 1440;
    Ps4GpuConfigureFlips(&Device, &Context);
    assert(!Context.Flip.Ready);

    /* Any mix of presents and vertical blanks shows only complete frames, in order. */
    Start();
    for (Picture = 1; Picture < 2000; ++Picture)
    {
        const int Before = Frame[Shown()];

        assert(Present(Picture, WIDTH, TRUE) == STATUS_SUCCESS);
        assert(Context.Flip.Ready && Context.Flip.Verified && Frame[Pending()] == Picture);
        assert(Picture == 1 || Frame[Shown()] == Before);
        Used |= 1 << Pending();
        if (Picture % 7 < 4)
        {
            VBlank();
            assert(Frame[Shown()] == Picture);
        }
    }
    assert(Used == 7 && CpuCopies == 0);

    /* A failed copy or fence leaves the picture alone. */
    if (Pending() == 0)
        assert(Present(Picture++, WIDTH, TRUE) == STATUS_SUCCESS);
    {
        const int Was = Pending();

        FailFence = 1;
        assert(Present(9999, WIDTH, TRUE) == STATUS_TIMEOUT_ERROR && Pending() == Was);
        FailFence = 0;
    }

    /* A partial update needs the current picture in the fixed scanout. */
    Ps4GpuRestoreScanout(&Context);
    assert(Pending() == 0 && Frame[0] == Picture - 1);
    Ps4GpuRestoreScanout(&Context);
    assert(Present(Picture, WIDTH / 2, TRUE) == STATUS_SUCCESS && Pending() == 0);
    VBlank();

    /* The same for a hidden source, which clears the fixed scanout. */
    Start();
    assert(Present(1, WIDTH, TRUE) == STATUS_SUCCESS && Pending() != 0);
    assert(Present(2, WIDTH, FALSE) == STATUS_SUCCESS && Pending() == 0 && Frame[0] == 0);

    /* A dead SDMA engine falls back to the CPU, in the fixed scanout. */
    Start();
    assert(Present(1, WIDTH, TRUE) == STATUS_SUCCESS && Pending() != 0);
    FailCopy = 1;
    assert(Present(2, WIDTH, TRUE) == STATUS_SUCCESS && CpuCopies == 1 && Pending() == 0 && Frame[0] == 2);

    /* PresentSourceWait: the copy waits for the last draw to the frame, and not for later ones. */
    for (Picture = 0; Picture < 2; ++Picture)
    {
        Start();
        FailCopy = Picture; /* The CPU copy waits for the same fence. */
        Context.WddmDma.LastGfxFence = 7;
        assert(Present(1, WIDTH, TRUE) == STATUS_SUCCESS && WaitedGfxFence == 7);
        Context.WddmDma.LastGfxFence = 8;
        assert(Present(1, WIDTH, TRUE) == STATUS_SUCCESS && WaitedGfxFence == 8);
        Context.WddmDma.ScanoutTrack = &Context.WddmDma.ScanoutTrackStorage;
        assert(Present(1, WIDTH, TRUE) == STATUS_SUCCESS && WaitedGfxFence == 8);
        Context.WddmDma.LastGfxFence = 9;
        assert(Present(1, WIDTH, TRUE) == STATUS_SUCCESS && WaitedGfxFence == 8);
        /* The last byte of the frame is a part of it. */
        Ps4ScanoutTrackUse(Context.WddmDma.ScanoutTrack, RAM + 0x100000 + (ULONGLONG)PITCH * HEIGHT - 1, 1);
        Ps4ScanoutTrackSubmit(Context.WddmDma.ScanoutTrack, 10);
        Context.WddmDma.LastGfxFence = 11;
        assert(Present(1, WIDTH, TRUE) == STATUS_SUCCESS && WaitedGfxFence == 10);
    }

    /* A bugcheck can stop a flip halfway, with the update locked. */
    Start();
    assert(Present(1, WIDTH, TRUE) == STATUS_SUCCESS && Pending() != 0);
    *Reg(PS4_DCE8_GRPH_UPDATE) |= PS4_DCE8_GRPH_UPDATE_LOCK;
    SoftGpuPlatformPrepareSystemDisplay(&Device);
    VBlank();
    assert(Shown() == 0);

    /* Without a surface address in use, or if flips do not arrive, frames are copied. */
    Start();
    ReportsAddress = 0;
    VBlank();
    assert(Present(1, WIDTH, TRUE) == STATUS_SUCCESS && !Context.Flip.Ready && Pending() == 0 && Frame[0] == 1);
    Start();
    Latches = 0;
    assert(Present(1, WIDTH, TRUE) == STATUS_SUCCESS && !Context.Flip.Ready && Pending() == 0 && Frame[0] == 1);
    assert(Present(2, WIDTH, TRUE) == STATUS_SUCCESS && Pending() == 0 && Frame[0] == 2);

    puts("PASS: ScanoutFlip never writes to a visible buffer and always returns to the fixed scanout");
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    source = Path(directory, "scanout-flip.c")
    binary = Path(directory, "scanout-flip")
    source.write_text(fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Wno-unused-function",
                    "-Wno-unused-but-set-variable", "-Wno-unused-parameter", "-Wno-unused-variable",
                    "-I", driver, source, "-o", binary], check=True)
    subprocess.run([binary], check=True)
