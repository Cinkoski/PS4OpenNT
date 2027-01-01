/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD CIK GFX v7.1 (RLC + CP PFP/ME/CE + MEC + VGT CAM +
 *              PM4 GFX/Compute rings) for PS4 Liverpool/Gladius
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include "ps4_gmc7.h"

struct _PS4_IH_STATE;

#define PS4_GFX7_RING_SIZE_BYTES        (64UL * 1024UL) /* 64 KiB = 16384 DWORDs */
#define PS4_GFX7_RING_DWORDS            (PS4_GFX7_RING_SIZE_BYTES / sizeof(ULONG))
#define PS4_GFX7_RING_MASK              (PS4_GFX7_RING_DWORDS - 1UL)

typedef struct _PS4_GFX7_CONFIG
{
    ULONG GbAddrConfig;
    ULONG NumShaderEngines;
    ULONG NumShPerSe;
    ULONG MaxCuPerSh;
    ULONG ActiveCuCount;
    ULONG NumRbPipes;
    ULONG EnabledRbMask;
    ULONG TileModeArray[32];
    ULONG MacroTileModeArray[16];
} PS4_GFX7_CONFIG, *PPS4_GFX7_CONFIG;

typedef struct _PS4_GFX7_RING
{
    BOOLEAN         Ready;
    PS4_GPU_ALLOC   RingAlloc;
    PULONG          RingVa;
    ULONG           WptrDwords;         /* GFX/Compute WPTR is in DWORDs */
    ULONG           RptrWbSlot;
    ULONG           FenceWbSlot;
    ULONGLONG       FenceWbGpuAddr;
    ULONGLONG       NextFence;
    ULONGLONG       CompletedFence;
    KSPIN_LOCK      RingLock;
} PS4_GFX7_RING, *PPS4_GFX7_RING;

typedef struct _PS4_GFX7_STATE
{
    PPS4_GMC7_STATE       Gmc;
    struct _PS4_IH_STATE *Ih;
    BOOLEAN               Initialized;
    BOOLEAN         RlcReady;
    BOOLEAN         CpReady;
    BOOLEAN         MecReady;
    BOOLEAN         ComputeQueuePublished;
    BOOLEAN         InheritedComputeUnconfirmed;
    BOOLEAN         ResetQuarantined;
    volatile LONG   EngineResets;       /* Attempts, counted before the reset */

    PS4_GFX7_CONFIG Config;
    PS4_GFX7_RING   GfxRing;
    PS4_GFX7_RING   ComputeRing;        /* Best-effort MEC Pipe0 Queue0 */

    /* MEC HQD + EOP buffer allocations (when ComputeRing is active) */
    PS4_GPU_ALLOC   MecEopAlloc;
    PS4_GPU_ALLOC   MecHqdAlloc;

    /* Firmware versions loaded */
    ULONG           PfpVersion;
    ULONG           MeVersion;
    ULONG           CeVersion;
    ULONG           RlcVersion;
    ULONG           MecVersion;

    /* Self-test results */
    KMUTEX          SelfTestLock;
    BOOLEAN         SelfTestWritebackHeld;
    ULONG           SelfTestWbSlot;
    NTSTATUS        SelfTestStatus;
    ULONG           SelfTestSentinel;
    ULONG           SelfTestDurationUs;
    ULONGLONG       SelfTestFence;
} PS4_GFX7_STATE, *PPS4_GFX7_STATE;

static __inline BOOLEAN
Ps4Gfx7StartupAdmissionBlocked(_In_ const PS4_GFX7_STATE *Gfx)
{
    return Gfx->ResetQuarantined || Gfx->InheritedComputeUnconfirmed ||
           (Gfx->ComputeQueuePublished && !Gfx->ComputeRing.Ready) ||
           Gfx->SelfTestWritebackHeld;
}

NTSTATUS
Ps4Gfx7Init(
    _Out_ PPS4_GFX7_STATE Gfx,
    _Inout_ PPS4_GMC7_STATE Gmc);

VOID
Ps4Gfx7Shutdown(
    _Inout_ PPS4_GFX7_STATE Gfx);

NTSTATUS
Ps4Gfx7StopComputeQueue(
    _Inout_ PPS4_GFX7_STATE Gfx);

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
NTSTATUS
Ps4Gfx7ProbeResetDrainedRing(
    _Inout_ PPS4_GFX7_STATE Gfx);

NTSTATUS
Ps4Gfx7ResetEngineForWddm(
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Out_ PULONGLONG RecoveryFence);

NTSTATUS
Ps4Gfx7SubmitPreemptionHold(
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Out_writes_(PAGE_SIZE / sizeof(ULONG)) PULONG Ib,
    _In_ ULONGLONG IbAddress,
    _Out_ PULONGLONG Fence);
#endif

ULONGLONG
Ps4Gfx7QueryCompletedFence(
    _Inout_ PPS4_GFX7_STATE Gfx,
    _In_ BOOLEAN IsCompute);

BOOLEAN
Ps4Gfx7ReadBusy(
    _In_ const PS4_GFX7_STATE *Gfx,
    _Out_ PBOOLEAN Busy);

NTSTATUS
Ps4Gfx7CheckDrained(
    _Inout_ PPS4_GFX7_STATE Gfx);

NTSTATUS
Ps4Gfx7WaitFence(
    _Inout_ PPS4_GFX7_STATE Gfx,
    _In_ BOOLEAN IsCompute,
    _In_ ULONGLONG Fence,
    _In_ ULONG TimeoutMs);

NTSTATUS
Ps4Gfx7SubmitIb(
    _Inout_ PPS4_GFX7_STATE Gfx,
    _In_ BOOLEAN IsCompute,
    _In_ ULONGLONG IbGpuAddr,
    _In_ ULONG IbDwords,
    _In_ ULONG Vmid,
    _Out_ PULONGLONG OutFence);

#if defined(PS4GPU_ENABLE_VIDMM_VRAM) && (PS4GPU_WDDM_TARGET_LEVEL >= 2000)
NTSTATUS
Ps4Gfx7ProbeCopyIb(
    _Inout_ PPS4_GFX7_STATE Gfx,
    _Out_writes_(PAGE_SIZE / sizeof(ULONG)) PULONG Ib,
    _In_ ULONGLONG IbAddress,
    _In_ ULONGLONG SrcAddress,
    _In_ ULONGLONG DstAddress,
    _In_ ULONG VmId,
    _In_ BOOLEAN HoldInIb,
    _In_ BOOLEAN HaltPfp,
    _In_ BOOLEAN HardHang,
    _Out_ PULONGLONG Fence);
#endif

#define PS4_GFX7_MAX_BATCH_IBS 16UL

typedef struct _PS4_GFX7_IB
{
    ULONGLONG   McAddr;
    ULONG       Dwords;
    BOOLEAN     JoinsNext; /* No cache flush before the next IB of the batch. */
} PS4_GFX7_IB, *PPS4_GFX7_IB;

NTSTATUS
Ps4Gfx7SubmitIbsNonBlocking(
    _Inout_ PPS4_GFX7_STATE Gfx,
    _In_reads_(Count) const PS4_GFX7_IB *Ibs,
    _In_ ULONG Count,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_ PULONGLONG FenceValue);

NTSTATUS
Ps4Gfx7SubmitIbWithWait(
    _Inout_ PPS4_GFX7_STATE Gfx,
    _In_ BOOLEAN IsCompute,
    _In_ ULONGLONG IbGpuAddr,
    _In_ ULONG IbDwords,
    _In_ ULONG Vmid,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_ PULONGLONG OutFence);

NTSTATUS
Ps4Gfx7SelfTest(
    _Inout_ PPS4_GFX7_STATE Gfx);

VOID
Ps4Gfx7RecoverFromTimeout(
    _Inout_ PPS4_GFX7_STATE Gfx);
