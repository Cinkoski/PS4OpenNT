/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD CIK Interrupt Handler (IH v2.4) ring, ISR/DPC dispatch,
 *              and kernel event wakeups for GFX/Compute EOP, sDMA, VBlank, VM Fault
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include "ps4_gmc7.h"

#define PS4_IH_RING_SIZE_BYTES      (64UL * 1024UL) /* 64 KiB = 4096 * 16-byte IV entries */
#define PS4_IH_RING_MASK            (PS4_IH_RING_SIZE_BYTES - 1UL)
#define PS4_IH_ENTRY_BYTES          16UL

/* CIK IV source IDs */
#define PS4_IV_SRCID_DCE_CRTC1_VBLANK   1UL
#define PS4_IV_SRCID_DCE_CRTC2_VBLANK   2UL
#define PS4_IV_SRCID_DCE_PFLIP_MIN      8UL
#define PS4_IV_SRCID_DCE_PFLIP_MAX      13UL
#define PS4_IV_SRCID_UVD_SYSTEM         124UL
#define PS4_IV_SRCID_GFX_VM_FAULT       146UL
#define PS4_IV_SRCID_MC_VM_FAULT        147UL
#define PS4_IV_SRCID_VCE_TRAP           167UL
#define PS4_IV_SRCID_CP_EOP_GFX         181UL
#define PS4_IV_SRCID_CP_EOP_COMPUTE     184UL
#define PS4_IV_SRCID_SDMA0_TRAP         224UL
#define PS4_IV_SRCID_SDMA1_TRAP         244UL

typedef struct _PS4_IH_STATE
{
    PPS4_GMC7_STATE Gmc;
    BOOLEAN         Initialized;
    BOOLEAN         Enabled;
    BOOLEAN         IsMsi;
    ULONG           VblankCrtc;

    PS4_GPU_ALLOC   RingAlloc;
    volatile ULONG *RingVa;
    ULONG           RptrBytes;
    ULONG           WptrWbSlot;
    KSPIN_LOCK      Lock;

    /* Notification events signaled from DPC on hardware completion */
    KEVENT          GfxEopEvent;
    KEVENT          ComputeEopEvent;
    KEVENT          SdmaEvent;
    KEVENT          VblankEvent;
    KEVENT          UvdEvent;
    KEVENT          VceEvent;

    /* Live telemetry counters */
    volatile LONG64 IrqTotalCount;
    volatile LONG64 IrqGfxEopCount;
    volatile LONG64 IrqComputeEopCount;
    volatile LONG64 IrqSdmaCount;
    volatile LONG64 IrqVblankCount;
    volatile LONG64 IrqUvdCount;
    volatile LONG64 IrqVceCount;
    volatile LONG64 IrqVmFaultCount;
    ULONGLONG       RingOverflowCount;
    volatile LONG   DiagZeroIrqLogged;
    ULONGLONG       LastVmFaultAddr;
    ULONG           LastVmFaultStatus;
    ULONG           LastVmFaultClient;
} PS4_IH_STATE, *PPS4_IH_STATE;

typedef struct _PS4_IH_VM_FAULT
{
    ULONGLONG Count;
    ULONGLONG Address;
    ULONG Status;
    ULONG Client;
    ULONGLONG OverflowCount;
} PS4_IH_VM_FAULT;

VOID
Ps4IhGetVmFault(
    _Inout_ PPS4_IH_STATE Ih,
    _Out_ PS4_IH_VM_FAULT *Fault);

static __inline BOOLEAN
Ps4IhHasDeliveredIrqs(
    _In_opt_ const PS4_IH_STATE *Ih)
{
    return (Ih != NULL &&
            Ih->Initialized &&
            Ih->Enabled &&
            InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqTotalCount, 0, 0) > 0);
}

static __inline BOOLEAN
Ps4IhHasDeliveredGfxEopIrqs(
    _In_opt_ const PS4_IH_STATE *Ih)
{
    return (Ih != NULL &&
            Ih->Initialized &&
            Ih->Enabled &&
            InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqGfxEopCount, 0, 0) > 0);
}

static __inline BOOLEAN
Ps4IhHasDeliveredComputeEopIrqs(
    _In_opt_ const PS4_IH_STATE *Ih)
{
    return (Ih != NULL &&
            Ih->Initialized &&
            Ih->Enabled &&
            InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqComputeEopCount, 0, 0) > 0);
}

static __inline BOOLEAN
Ps4IhHasDeliveredSdmaIrqs(
    _In_opt_ const PS4_IH_STATE *Ih)
{
    return (Ih != NULL &&
            Ih->Initialized &&
            Ih->Enabled &&
            InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqSdmaCount, 0, 0) > 0);
}

static __inline BOOLEAN
Ps4IhHasDeliveredVblankIrqs(
    _In_opt_ const PS4_IH_STATE *Ih)
{
    return (Ih != NULL &&
            Ih->Initialized &&
            Ih->Enabled &&
            InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqVblankCount, 0, 0) > 0);
}

VOID
Ps4IhLogZeroIrqDiagnosticOnce(
    _Inout_ PPS4_IH_STATE Ih,
    _In_ PCSTR ContextTag);

VOID
Ps4IhLogStatusSnapshot(
    _In_ const PS4_IH_STATE *Ih,
    _In_ PCSTR ContextTag);

NTSTATUS
Ps4IhInit(
    _Out_ PPS4_IH_STATE Ih,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ BOOLEAN IsMsi);

VOID
Ps4IhEnableInterrupts(
    _Inout_ PPS4_IH_STATE Ih,
    _In_ ULONG VblankCrtc);

VOID
Ps4IhDisableInterrupts(
    _Inout_ PPS4_IH_STATE Ih);

VOID
Ps4IhShutdown(
    _Inout_ PPS4_IH_STATE Ih);

/*
 * ISR entry (called at DIRQL from SoftGpuPlatformInterruptRoutine).
 * Returns TRUE if CIK IH ring has unread IV entries (caller queues DPC).
 */
BOOLEAN
Ps4IhIsr(
    _Inout_ PPS4_IH_STATE Ih);

/*
 * DPC entry (called at DISPATCH_LEVEL from SoftGpuPlatformDpcRoutine).
 * Drains IV entries, updates RPTR, logs VM faults, and signals events.
 */
BOOLEAN
Ps4IhDpc(
    _Inout_ PPS4_IH_STATE Ih);

/* Optional software drain helper at PASSIVE_LEVEL/DISPATCH_LEVEL */
ULONG
Ps4IhDrain(
    _Inout_ PPS4_IH_STATE Ih);
