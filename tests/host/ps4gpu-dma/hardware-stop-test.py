#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise hardware and platform teardown with injected GART failures."""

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
hw_source = (driver / "ps4_hw.c").read_text()
platform = (driver / "platform_ps4gpu.c").read_text()
hw_init = re.search(r"^NTSTATUS\nPs4HwInit\(.*?^\}", hw_source, re.M | re.S).group()
hw_stop = re.search(r"^NTSTATUS\nPs4HwShutdown\(.*?^\}", hw_source, re.M | re.S).group()
gmc_source = (driver / "ps4_gmc7.c").read_text()
gmc_stop = re.search(r"^VOID\nPs4Gmc7Shutdown\(.*?^\}", gmc_source, re.M | re.S).group()
sync = re.search(
    r"^static BOOLEAN\nNTAPI\nPs4GpuTeardownSyncRoutine\(.*?^\}", platform, re.M | re.S
).group()
cleanup = re.search(
    r"^static NTSTATUS\nPs4GpuCleanupContext\(.*?^\}", platform, re.M | re.S
).group()
dpc = re.search(
    r"^VOID\nSoftGpuPlatformDpcRoutine\(.*?^\}", platform, re.M | re.S
).group()
gfx3d_source = (driver / "ps4_gfx3d.c").read_text()
gfx_source = (driver / "ps4_gfx7.c").read_text()
gfx3d_stop = re.search(r"^VOID\nPs4Gfx3dShutdown\(.*?^\}", gfx3d_source, re.M | re.S).group()
ring_free = re.search(r"^static VOID\nPs4Gfx7FreeRingResources\(.*?^\}", gfx_source, re.M | re.S).group()
compute_free = re.search(r"^static VOID\nPs4Gfx7FreeComputeResources\(.*?^\}", gfx_source, re.M | re.S).group()
probe_releases = re.findall(
    r"^(?:Release|ReleaseRaster|ReleaseDepth|ReleaseDepthSrv):\n"
    r"(    if \(!InFlight\)\n    \{.*?    \})\n"
    r"(?:Done|DoneRaster|DoneDepth|DoneDepthSrv):",
    gfx3d_source, re.M | re.S)
assert len(probe_releases) == 5
assert re.search(r"if \(Context->Hw\.Ih\.Initialized && Context->Hw\.Ih\.Enabled\)\s*"
                 r"Vsync = Ps4IhDpc\(", dpc)

fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef int NTSTATUS, BOOLEAN;
typedef unsigned int ULONG;
typedef size_t SIZE_T;
typedef void VOID, *PVOID, *PMDL, *PEPROCESS;
#define NTAPI
#define _In_
#define _Inout_
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define STATUS_DEVICE_BUSY (-3)
#define NT_SUCCESS(s) ((s) >= 0)
#define PS4_HW_MAX_BO_HANDLES 1
#define PS4GPU_TAG 0
#define Executive 0
#define KernelMode 0
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define Ps4GpuLog(...) ((void)0)
#define KeWaitForSingleObject(lock, ...) ((void)(lock))
#define KeReleaseMutex(lock, ...) ((void)(lock))
typedef struct { SIZE_T Size; BOOLEAN CpuVaMapped; PVOID CpuVa; } PS4_GPU_ALLOC;
typedef struct { BOOLEAN Initialized, GartMdlInvalidationFailed; } PS4_GMC7_STATE;
typedef struct { BOOLEAN Initialized; } COMPONENT;
typedef struct {
    BOOLEAN Initialized, AdvancedProbePending;
    PS4_GPU_ALLOC PointGsProbeBo, CompiledTessProbeBo, GeometryGsProbeBo, GsSoProbeBo, TessProbeBo;
} GFX3D;
typedef struct { BOOLEAN Initialized, Enabled; } IH;
typedef struct {
    BOOLEAN InUse, DestroyPending;
    ULONG RefCount;
    PS4_GPU_ALLOC Alloc;
    PMDL UserMdl;
    PVOID UserVa;
    PEPROCESS UserMapProcess;
} BO;
typedef struct {
    BOOLEAN Initialized, Stopping;
    PS4_GMC7_STATE Gmc;
    GFX3D Gfx3d;
    COMPONENT Engine2d, Gfx, Sdma;
    IH Ih;
    ULONG NextBoHandle;
    BO Bos[PS4_HW_MAX_BO_HANDLES];
    int BoLock;
    PVOID Dce8;
} PS4_HW_STATE, *PPS4_HW_STATE;
typedef struct _DEVICE DEVICE, *PSOFTGPU_DEVICE;
typedef struct _CONTEXT CONTEXT, *PPS4GPU_CONTEXT;
typedef BOOLEAN (NTAPI *SYNC_ROUTINE)(PVOID);
typedef struct {
    PVOID DeviceHandle;
    NTSTATUS (*DxgkCbSynchronizeExecution)(PVOID, SYNC_ROUTINE, PVOID, ULONG, BOOLEAN *);
} DXGK_INTERFACE, *PDXGK_INTERFACE;
typedef struct {
    BOOLEAN Initialized;
    PVOID CursorVramVa, MmioBase;
    uint64_t CursorVramMc;
} DCE;
struct _DEVICE {
    PVOID PlatformContext;
    DXGK_INTERFACE DxgkInterface;
    BOOLEAN PlatformDirectScanout, PlatformHardwarePointer;
    PVOID LocalMemory;
    SIZE_T LocalMemorySize;
    struct { uint64_t QuadPart; } LocalMemoryPhysical;
};
struct _CONTEXT {
    int UvdLock, WddmDma;
    BOOLEAN UvdEnabled, StartupDmaQuarantined;
    PS4_HW_STATE Hw;
    DXGK_INTERFACE DxgkInterface;
    DCE Dce8;
    BOOLEAN CursorReady;
    ULONG CursorShapeGeneration;
    PVOID CursorVa, Mmio;
    SIZE_T CursorSize, Bar5Size;
};
typedef struct {
    PSOFTGPU_DEVICE Device;
    PPS4GPU_CONTEXT Context;
    BOOLEAN Detach;
} PS4GPU_TEARDOWN_SYNC_CTX, *PPS4GPU_TEARDOWN_SYNC_CTX;
static CONTEXT *Active;
static DEVICE *ActiveDevice;
static int FailPhase, FailSyncAt, LastPhase, SyncCalls, FlushCalls, Unmaps, ContextFreed, TransferReleased;
static NTSTATUS WddmStatus, Stop2dStatus, UvdStatus;
static void phase(int number)
{
    assert(number > LastPhase);
    LastPhase = number;
    if (number == FailPhase)
        Active->Hw.Gmc.GartMdlInvalidationFailed = TRUE;
}
static void Ps4Gfx3dShutdown(GFX3D *p) { p->Initialized = FALSE; phase(1); }
static NTSTATUS Ps4_2dShutdown(COMPONENT *p)
{
    phase(2);
    if (NT_SUCCESS(Stop2dStatus))
        p->Initialized = FALSE;
    return Stop2dStatus;
}
static void Ps4IhShutdown(IH *p) { p->Initialized = FALSE; phase(3); }
static void Ps4Gfx7Shutdown(COMPONENT *p) { p->Initialized = FALSE; phase(4); }
static void Ps4SdmaShutdown(COMPONENT *p) { p->Initialized = FALSE; phase(5); }
static void Ps4HwUnmapBoMapping(PMDL m, PVOID v, PEPROCESS p) { (void)m; (void)v; (void)p; }
static void Ps4HwFreeAlloc(PS4_GMC7_STATE *g, PS4_GPU_ALLOC *a)
{ phase(6); if (!g->GartMdlInvalidationFailed) memset(a, 0, sizeof(*a)); }
static void Ps4Gmc7Shutdown(PS4_GMC7_STATE *g) { phase(7); if (!g->GartMdlInvalidationFailed) g->Initialized = FALSE; }
static void Ps4Gmc7VramFree(PS4_GMC7_STATE *g, PS4_GPU_ALLOC *a) { (void)g; (void)a; assert(LastPhase == 7); }
static void MmUnmapIoSpace(PVOID p, SIZE_T n) { assert(p && n); ++Unmaps; }
static NTSTATUS Ps4GpuStopAndReleaseUvdProbe(CONTEXT *c, BOOLEAN skip)
{ (void)c; (void)skip; return UvdStatus; }
static NTSTATUS Ps4WddmDmaShutdown(int *w, COMPONENT *g, COMPONENT *s) { (void)w; (void)g; (void)s; return WddmStatus; }
static void Ps4IhDisableInterrupts(IH *ih) { ih->Enabled = FALSE; }
static void Ps4Dce8AttachIh(DCE *dce, PVOID ih) { (void)dce; assert(!ih); }
static void Ps4WddmDmaReleaseVidMmTransfer(int *w) { (void)w; ++TransferReleased; }
static void Ps4Dce8DisableCursor(DCE *dce) { (void)dce; }
static void ExFreePoolWithTag(PVOID p, int tag) { assert(p == Active && tag == PS4GPU_TAG); ++ContextFreed; }
static void Ps4GpuLogCleanup(void) {}
static void KeFlushQueuedDpcs(void)
{
    assert(ActiveDevice->PlatformContext == Active || ActiveDevice->PlatformContext == NULL);
    assert(!Active->Hw.Ih.Enabled);
    ++FlushCalls;
}
""" + hw_stop + "\n" + sync + r"""
static NTSTATUS Synchronize(PVOID handle, SYNC_ROUTINE routine, PVOID opaque, ULONG index, BOOLEAN *result)
{
    PS4GPU_TEARDOWN_SYNC_CTX *sync = opaque;
    assert(handle == ActiveDevice && !index && sync->Device == ActiveDevice && sync->Context == Active);
    assert(ActiveDevice->PlatformContext == Active);
    assert(sync->Detach == (SyncCalls == 1));
    ++SyncCalls;
    *result = routine(opaque);
    if (SyncCalls == FailSyncAt)
        return STATUS_DEVICE_NOT_READY;
    return STATUS_SUCCESS;
}
""" + cleanup + r"""
int main(void)
{
    for (int trial = -3; trial <= 12; ++trial)
    {
        CONTEXT context = {0};
        DEVICE device = {0};
        Active = &context;
        ActiveDevice = &device;
        FailPhase = trial > 0 && trial <= 7 ? trial : 0;
        FailSyncAt = trial == 8 ? 1 : trial == 9 ? 2 : 0;
        LastPhase = SyncCalls = FlushCalls = Unmaps = ContextFreed = TransferReleased = 0;
        WddmStatus = trial == -2 ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS;
        UvdStatus = trial == -3 ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS;
        Stop2dStatus = trial == 11 ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS;
        context.Hw.Initialized = context.Hw.Gmc.Initialized = TRUE;
        context.Hw.Gmc.GartMdlInvalidationFailed = trial == -1;
        context.Hw.Gfx3d.Initialized = context.Hw.Engine2d.Initialized = TRUE;
        context.Hw.Ih.Initialized = context.Hw.Ih.Enabled = TRUE;
        context.Hw.Gfx.Initialized = context.Hw.Sdma.Initialized = TRUE;
        context.Hw.NextBoHandle = 1;
        context.Hw.Bos[0].InUse = TRUE;
        context.Hw.Bos[0].Alloc.Size = 4096;
        context.Hw.Bos[0].RefCount = trial == 12 ? 1 : 0;
        context.Dce8.Initialized = TRUE;
        context.CursorVa = context.Mmio = &context;
        context.CursorSize = context.Bar5Size = 1;
        device.PlatformContext = &context;
        device.PlatformDirectScanout = device.PlatformHardwarePointer = TRUE;
        device.LocalMemory = &device;
        device.LocalMemorySize = 1;
        device.DxgkInterface.DeviceHandle = &device;
        if (trial != 10)
            device.DxgkInterface.DxgkCbSynchronizeExecution = Synchronize;

        NTSTATUS status = Ps4GpuCleanupContext(&device);
        if (trial == 0)
        {
            assert(status == STATUS_SUCCESS && !device.PlatformContext && SyncCalls == 2 && FlushCalls == 2);
            assert(LastPhase == 7 && ContextFreed == 1 && TransferReleased == 1 && Unmaps == 3);
        }
        else
        {
            assert(status == (trial == 12 ? STATUS_DEVICE_BUSY : STATUS_DEVICE_NOT_READY) &&
                   device.PlatformContext == &context);
            assert(!ContextFreed && !TransferReleased && !Unmaps && device.LocalMemory == &device);
            assert(LastPhase == (trial > 0 && trial <= 7 ? trial : trial == 9 ? 7 :
                                 trial == 11 ? 2 : 0));
            assert(SyncCalls == (trial > 0 && trial <= 8 ? 1 : trial == 9 ? 2 :
                                 trial == 11 || trial == 12 ? 1 : 0));
            if (trial > 0)
                assert(context.StartupDmaQuarantined && !context.Hw.Ih.Enabled);
            if (trial == 11)
                assert(context.Hw.Engine2d.Initialized && context.Hw.Sdma.Initialized &&
                       context.Hw.Gmc.Initialized && context.Hw.Bos[0].InUse);
            if (trial == 6)
                assert(context.Hw.Bos[0].InUse && context.Hw.Bos[0].Alloc.Size == 4096);
            if (trial == 12)
                assert(context.Hw.Stopping && context.Hw.Gfx3d.Initialized &&
                       context.Hw.Engine2d.Initialized && context.Hw.Sdma.Initialized &&
                       context.Hw.Bos[0].InUse && context.Hw.Bos[0].RefCount == 1);
        }
    }
    return 0;
}
"""

gmc_fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef void VOID, *PVOID;
typedef unsigned int ULONG;
typedef uint64_t ULONGLONG;
typedef size_t SIZE_T;
#define _Inout_
#define TRUE 1
#define FALSE 0
#define PAGE_SIZE 4096
#define MmCached 0
#define PS4_GMC7_MAX_VMIDS 16
#define PS4_GART_BMP_POOL_TAG 0
#define mmVM_CONTEXT1_CNTL 1
#define mmVM_CONTEXT0_CNTL 2
#define mmMC_VM_MX_L1_TLB_CNTL 3
#define mmVM_L2_CNTL 4
#define mmVM_L2_CNTL2 5
#define MC_VM_MX_L1_TLB_CNTL__ENABLE_L1_TLB_MASK 1
#define MC_VM_MX_L1_TLB_CNTL__ENABLE_L1_FRAGMENT_PROCESSING_MASK 2
#define MC_VM_MX_L1_TLB_CNTL__ENABLE_ADVANCED_DRIVER_MODEL_MASK 4
#define VM_L2_CNTL__ENABLE_L2_CACHE_MASK 1
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define Ps4GpuLog(...) ((void)0)
typedef struct { SIZE_T Size; } ALLOC;
typedef struct { PVOID PageTables; } VM;
typedef struct {
    int GartMdlInvalidationFailed, GartReady, Initialized;
    PVOID MmioBase;
    ULONG MmioLength;
    ALLOC WbAlloc, IdleVmPageDir, SdmaSelfTestVram, SdmaSelfTestResult;
    ALLOC SdmaVmProbeVram, SdmaVmProbeResult, WddmVmProbeGart;
    ALLOC UvdAliasDirectory, UvdAliasPages, GartPtAlloc, VramScratchAlloc;
    PVOID WbVa, WddmVmProbeSystemPage, GartBitmap, GartPtVa, DummyPageVa;
    ULONGLONG WbGpuAddr, DummyPagePhys;
    ULONG WbUsedMask[2], GartBitmapWords;
    VM Vms[PS4_GMC7_MAX_VMIDS];
} PS4_GMC7_STATE, *PPS4_GMC7_STATE;
static int FailFree, FreeCalls, HardwareWrites, AllocFrees;
static void Ps4Gmc7GttFree(PPS4_GMC7_STATE gmc, ALLOC *a)
{
    ++FreeCalls;
    if (FailFree)
        gmc->GartMdlInvalidationFailed = TRUE;
    else
        a->Size = 0;
}
static void Ps4RegWrite32(PVOID p, ULONG n, ULONG reg, ULONG value)
{ (void)p; (void)n; (void)reg; (void)value; ++HardwareWrites; }
static ULONG Ps4RegRead32(PVOID p, ULONG n, ULONG reg)
{ (void)p; (void)n; (void)reg; return 0; }
static void Ps4Gmc7FlushHdp(PPS4_GMC7_STATE g) { (void)g; }
static int Ps4Gmc7VmDestroy(PPS4_GMC7_STATE g, ULONG i) { (void)g; (void)i; return 0; }
static void Ps4Gmc7VramFree(PPS4_GMC7_STATE g, ALLOC *a) { (void)g; a->Size = 0; }
static void MmFreeContiguousMemorySpecifyCache(PVOID p, SIZE_T n, int cache)
{ assert(p && n && !cache); ++AllocFrees; }
static void ExFreePoolWithTag(PVOID p, int tag) { assert(p && !tag); ++AllocFrees; }
""" + gmc_stop + r"""
int main(void)
{
    for (int trial = 0; trial < 3; ++trial)
    {
        PS4_GMC7_STATE gmc = {0};
        gmc.Initialized = gmc.GartReady = TRUE;
        gmc.MmioBase = gmc.WbVa = gmc.GartBitmap = gmc.GartPtVa = gmc.DummyPageVa = &gmc;
        gmc.MmioLength = 4096;
        gmc.WbAlloc.Size = PAGE_SIZE;
        gmc.GartPtAlloc.Size = PAGE_SIZE;
        gmc.GartMdlInvalidationFailed = trial == 1;
        FailFree = trial == 2;
        FreeCalls = HardwareWrites = AllocFrees = 0;
        Ps4Gmc7Shutdown(&gmc);
        if (trial == 0)
        {
            assert(!gmc.Initialized && !gmc.GartReady && !gmc.WbAlloc.Size);
            assert(HardwareWrites && AllocFrees == 2);
        }
        else
        {
            assert(gmc.Initialized && gmc.GartReady && gmc.GartMdlInvalidationFailed);
            assert(gmc.WbAlloc.Size && gmc.WbVa && gmc.GartBitmap && gmc.GartPtVa && gmc.DummyPageVa);
            assert(!HardwareWrites && !AllocFrees && FreeCalls == (trial == 2));
        }
    }
    return 0;
}
"""

init_fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef int NTSTATUS, BOOLEAN;
typedef unsigned char UCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef void VOID;
#define _In_
#define _In_opt_
#define _Out_
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define STATUS_UNSUCCESSFUL (-3)
#define NT_SUCCESS(s) ((s) >= 0)
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define KeInitializeMutex(p, n) ((void)(n), *(p) = 0)
#define Ps4GpuLog(...) ((void)0)
typedef struct { BOOLEAN Initialized; } PS4_DCE8_STATE, *PPS4_DCE8_STATE;
typedef struct { BOOLEAN Initialized, GartMdlInvalidationFailed, ClkUnlocked; ULONG SclkMhz; } GMC;
typedef struct {
    BOOLEAN Initialized;
    NTSTATUS SelfTestStatus;
    struct { BOOLEAN Ready; } Engine[1];
    void *Ih;
} SDMA;
typedef struct {
    BOOLEAN Initialized;
    NTSTATUS SelfTestStatus;
    struct { BOOLEAN Ready; } GfxRing;
    void *Ih;
} GFX;
typedef struct { BOOLEAN Initialized; } IH;
typedef struct { BOOLEAN Initialized; } ENGINE2D;
typedef struct { BOOLEAN Initialized; NTSTATUS RenderTestStatus, ComputeTestStatus; } GFX3D;
typedef struct {
    USHORT PciVendorId, PciDeviceId;
    PPS4_DCE8_STATE Dce8;
    int BoLock;
    ULONG NextBoHandle;
    NTSTATUS InitStatus;
    BOOLEAN Initialized;
    GMC Gmc;
    SDMA Sdma;
    GFX Gfx;
    IH Ih;
    ENGINE2D Engine2d;
    GFX3D Gfx3d;
} PS4_HW_STATE, *PPS4_HW_STATE;
static GMC *ActiveGmc;
static int FailPhase, LastPhase;
static void phase(int number)
{
    assert(number > LastPhase);
    LastPhase = number;
    if (number == FailPhase)
        ActiveGmc->GartMdlInvalidationFailed = TRUE;
}
static NTSTATUS Ps4Gmc7Init(GMC *g, volatile UCHAR *mmio, ULONG length, USHORT pci,
                            ULONGLONG phys, ULONGLONG size, ULONGLONG offset, ULONGLONG reserved)
{
    (void)mmio; (void)length; (void)pci; (void)phys; (void)size; (void)offset; (void)reserved;
    ActiveGmc = g;
    g->Initialized = TRUE;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4ClkUnlockLiverpool(GMC *g) { (void)g; return STATUS_SUCCESS; }
static NTSTATUS Ps4SdmaInit(SDMA *s, GMC *g)
{ (void)g; s->Initialized = s->Engine[0].Ready = TRUE; phase(1); return STATUS_SUCCESS; }
static NTSTATUS Ps4SdmaRunStartupSelfTest(SDMA *s) { (void)s; phase(2); return STATUS_SUCCESS; }
static NTSTATUS Ps4Gfx7Init(GFX *g, GMC *m)
{ (void)m; g->Initialized = g->GfxRing.Ready = TRUE; phase(3); return STATUS_SUCCESS; }
static BOOLEAN Ps4Gfx7StartupAdmissionBlocked(GFX *g) { (void)g; return FALSE; }
static NTSTATUS Ps4Gfx7SelfTest(GFX *g) { (void)g; phase(4); return STATUS_SUCCESS; }
static NTSTATUS Ps4IhInit(IH *i, GMC *g, BOOLEAN msi)
{ (void)g; (void)msi; i->Initialized = TRUE; phase(5); return STATUS_SUCCESS; }
static NTSTATUS Ps4_2dInit(ENGINE2D *e, GMC *g, SDMA *s, PPS4_DCE8_STATE d)
{ (void)g; (void)s; (void)d; e->Initialized = TRUE; phase(6); return STATUS_SUCCESS; }
static NTSTATUS Ps4Gfx3dInit(GFX3D *a, GMC *g, GFX *f, SDMA *s)
{ (void)g; (void)f; (void)s; a->Initialized = TRUE; phase(7); return STATUS_SUCCESS; }
""" + hw_init + r"""
int main(void)
{
    UCHAR mmio;
    PS4_DCE8_STATE dce = {TRUE};
    for (int trial = 0; trial <= 7; ++trial)
    {
        PS4_HW_STATE hw;
        FailPhase = trial;
        LastPhase = 0;
        NTSTATUS status = Ps4HwInit(&hw, &mmio, 1, 0x1002, 0x9923, 0, 0, 0, 0, TRUE, &dce);
        if (trial == 0)
            assert(status == STATUS_SUCCESS && hw.Initialized && LastPhase == 7);
        else
            assert(status == STATUS_DEVICE_NOT_READY && !hw.Initialized &&
                   hw.Gmc.GartMdlInvalidationFailed && LastPhase == trial);
    }
    return 0;
}
"""

gfx_fixture = r"""
#include <assert.h>
#include <string.h>
typedef void VOID;
typedef int BOOLEAN;
typedef unsigned int ULONG;
#define _Inout_
#define FALSE 0
#define TRUE 1
#define ASSERT(x) assert(x)
#define PS4_GFX7_INVALID_WB_SLOT ((ULONG)-1)
typedef struct { int failed; } GMC, *PPS4_GMC7_STATE;
typedef struct { int Size; } ALLOC;
typedef struct {
    BOOLEAN Ready;
    void *RingVa;
    ULONG FenceWbSlot, RptrWbSlot;
    unsigned long long FenceWbGpuAddr;
    ALLOC RingAlloc;
} RING, *PPS4_GFX7_RING;
typedef struct {
    BOOLEAN Initialized, ComputeQueuePublished;
    GMC *Gmc;
    RING ComputeRing;
    ALLOC MecHqdAlloc, MecEopAlloc;
} GFX, *PPS4_GFX7_STATE;
typedef struct {
    BOOLEAN Initialized;
    GFX *Gfx;
    GMC *Gmc;
    ALLOC SmokeRenderBo, SmokeSrcBo, SmokeDstBo, ResolveProbeBo, VboBo, IbBo, ShaderBo;
} GFX3D, *PPS4_GFX3D_STATE;
static void Ps4Gmc7GttFree(GMC *g, ALLOC *a) { if (!g->failed) a->Size = 0; }
static void Ps4Gmc7WbFree(GMC *g, ULONG slot) { (void)g; (void)slot; }
static void Ps4WaitRingIdleBeforeReuse(GFX *g, BOOLEAN b) { (void)g; (void)b; }
""" + gfx3d_stop + "\n" + ring_free + "\n" + compute_free + "\n" + "\n".join(
    f"""static int probe{index}(GFX3D *Gfx3d, ALLOC *Bo, BOOLEAN InFlight)
{{
    int Status = 0;
{body}
    return Status;
}}"""
    for index, body in enumerate(probe_releases)
).replace("STATUS_DEVICE_NOT_READY", "(-2)") + r"""
int main(void)
{
    int (*probes[])(GFX3D *, ALLOC *, BOOLEAN) = {probe0, probe1, probe2, probe3, probe4};
    for (int fail = 0; fail <= 1; ++fail)
    {
        GMC gmc = {fail};
        GFX gfx = {.Gmc = &gmc, .ComputeRing = {
            .FenceWbSlot = PS4_GFX7_INVALID_WB_SLOT, .RptrWbSlot = PS4_GFX7_INVALID_WB_SLOT,
            .RingAlloc = {1}}, .MecHqdAlloc = {1}, .MecEopAlloc = {1}};
        GFX3D gfx3d = {.Initialized = TRUE, .Gmc = &gmc, .Gfx = &gfx,
            .ResolveProbeBo = {1}, .VboBo = {1}, .IbBo = {1}, .ShaderBo = {1}};
        Ps4Gfx3dShutdown(&gfx3d);
        Ps4Gfx7FreeComputeResources(&gfx);
        assert(gfx3d.ResolveProbeBo.Size == fail && gfx3d.VboBo.Size == fail &&
               gfx3d.IbBo.Size == fail && gfx3d.ShaderBo.Size == fail);
        assert(gfx.ComputeRing.RingAlloc.Size == fail &&
               gfx.MecHqdAlloc.Size == fail && gfx.MecEopAlloc.Size == fail);
        for (unsigned int i = 0; i < sizeof(probes) / sizeof(probes[0]); ++i)
        {
            ALLOC bo = {1};
            assert(probes[i](&gfx3d, &bo, FALSE) == (fail ? -2 : 0));
            assert(bo.Size == fail);
            bo.Size = 1;
            assert(probes[i](&gfx3d, &bo, TRUE) == 0 && bo.Size == 1);
        }
    }
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    for name, program in (("hardware-stop", fixture), ("gmc-stop", gmc_fixture),
                          ("hardware-init", init_fixture), ("gfx-stop", gfx_fixture)):
        c_file = Path(directory) / f"{name}.c"
        executable = Path(directory) / name
        c_file.write_text(program)
        subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                        str(c_file), "-o", str(executable)], check=True)
        subprocess.run([str(executable)], check=True)
