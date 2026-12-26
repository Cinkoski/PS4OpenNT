/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Phase 2/3 hardware acceleration coordinator (GMC7 + sDMA + GFX7
 *              + IH v2.4 + 2D sDMA + GFX3D/Compute) and WDDM D3DKMTEscape
 *              command/BO/VM/3D/2D dispatcher
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include <ntifs.h>
#include <ps4/ps4gfx7_mip.h>
#include "ps4_hw.h"
#include "ps4_log.h"
#include "ps4_uvd.h"
#include "ps4_vce.h"
#include <pseh/pseh2.h>

#define NDEBUG
#include <debug.h>

#define PS4_HW_MAX_BO_SIZE              (128ULL * 1024ULL * 1024ULL)
#define PS4_HW_MAX_BO_ALIGNMENT         (64ULL * 1024ULL * 1024ULL)
#define PS4_HW_MAX_IB_DWORDS            65536UL
#define PS4_HW_MAX_WAIT_TIMEOUT_MS      5000UL
#define PS4_HW_MAX_SURFACE_DIM          16384UL
#define PS4_HW_UVD_TRANSFER_TAG        'tV4P'
#define PS4_HW_VCE_TRANSFER_TAG        'eV4P'

static PPS4_HW_BO_ENTRY
Ps4HwFindBoLocked(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG Handle)
{
    ULONG Index;

    if (Handle == 0)
        return NULL;

    for (Index = 0; Index < PS4_HW_MAX_BO_HANDLES; Index++)
    {
        if (Hw->Bos[Index].InUse && Hw->Bos[Index].Handle == Handle)
            return &Hw->Bos[Index];
    }

    return NULL;
}

static ULONG
Ps4HwAllocHandleLocked(
    _Inout_ PPS4_HW_STATE Hw)
{
    ULONG Attempt;

    for (Attempt = 0; Attempt < PS4_HW_MAX_BO_HANDLES + 2UL; Attempt++)
    {
        ULONG Candidate = Hw->NextBoHandle++;

        if (Candidate == 0)
            Candidate = Hw->NextBoHandle++;

        if (Ps4HwFindBoLocked(Hw, Candidate) == NULL)
            return Candidate;
    }

    return 0;
}

static VOID
Ps4HwFreeAlloc(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_GPU_ALLOC Alloc)
{
    if (Alloc->Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
        Ps4Gmc7VramFree(Gmc, Alloc);
    else if (Alloc->Domain == PS4_GPU_ALLOC_DOMAIN_GTT)
        Ps4Gmc7GttFree(Gmc, Alloc);
}

static BOOLEAN
Ps4HwValidatePayloadSize(
    _In_ ULONG DataSize,
    _In_ ULONG HeaderSize,
    _In_ ULONG ExpectedSize)
{
    if (DataSize < ExpectedSize)
        return FALSE;

    if (HeaderSize != 0 && (HeaderSize < ExpectedSize || HeaderSize > DataSize))
        return FALSE;

    return TRUE;
}

static BOOLEAN
Ps4HwOwnerMatches(
    _In_ HANDLE EntryPid,
    _In_opt_ PVOID EntryDevice,
    _In_ HANDLE CallerPid,
    _In_opt_ PVOID CallerDevice)
{
    if (EntryPid == CallerPid)
        return TRUE;

    if (EntryDevice != NULL && CallerDevice != NULL && EntryDevice == CallerDevice)
        return TRUE;

    return FALSE;
}

static BOOLEAN
Ps4HwCleanupOwnerMatches(
    _In_opt_ HANDLE EntryPid,
    _In_opt_ PVOID EntryDevice,
    _In_opt_ HANDLE OwnerPid,
    _In_opt_ PVOID OwnerDevice)
{
    return OwnerDevice != NULL ? EntryDevice == OwnerDevice :
        (OwnerPid != NULL && EntryDevice == NULL && EntryPid == OwnerPid);
}

static NTSTATUS
Ps4HwWaitFences(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONGLONG GfxFence,
    _In_ ULONGLONG ComputeFence,
    _In_ ULONGLONG SdmaFence)
{
    NTSTATUS Status;

    if (GfxFence != 0ULL)
    {
        if (!Hw->Gfx.Initialized || !Hw->Gfx.GfxRing.Ready)
            return STATUS_DEVICE_NOT_READY;
        if (Ps4Gfx7QueryCompletedFence(&Hw->Gfx, FALSE) < GfxFence)
        {
            Status = Ps4Gfx7WaitFence(&Hw->Gfx, FALSE, GfxFence, PS4_HW_MAX_WAIT_TIMEOUT_MS);
            if (!NT_SUCCESS(Status))
                return Status;
        }
    }

    if (ComputeFence != 0ULL)
    {
        if (!Hw->Gfx.Initialized || !Hw->Gfx.ComputeRing.Ready)
            return STATUS_DEVICE_NOT_READY;
        if (Ps4Gfx7QueryCompletedFence(&Hw->Gfx, TRUE) < ComputeFence)
        {
            Status = Ps4Gfx7WaitFence(&Hw->Gfx, TRUE, ComputeFence, PS4_HW_MAX_WAIT_TIMEOUT_MS);
            if (!NT_SUCCESS(Status))
                return Status;
        }
    }

    if (SdmaFence != 0ULL)
    {
        if (!Hw->Sdma.Initialized || !Hw->Sdma.Engine[0].Ready)
            return STATUS_DEVICE_NOT_READY;
        if (Ps4SdmaQueryCompletedFence(&Hw->Sdma) < SdmaFence)
        {
            Status = Ps4SdmaWaitFence(&Hw->Sdma, SdmaFence, PS4_HW_MAX_WAIT_TIMEOUT_MS);
            if (!NT_SUCCESS(Status))
                return Status;
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4HwWaitVmFences(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ const PS4_GPU_VM *Vm,
    _In_ ULONG TimeoutMs)
{
    NTSTATUS Status;

    if (Vm->InFlightSubmits != 0)
        return STATUS_DEVICE_BUSY;

    if (Vm->LastGfxFence != 0)
    {
        Status = Ps4Gfx7WaitFence(&Hw->Gfx, FALSE, Vm->LastGfxFence, TimeoutMs);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    if (Vm->LastComputeFence != 0)
    {
        Status = Ps4Gfx7WaitFence(&Hw->Gfx, TRUE, Vm->LastComputeFence, TimeoutMs);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    if (Vm->LastSdmaFence != 0)
        return Ps4SdmaWaitFence(&Hw->Sdma, Vm->LastSdmaFence, TimeoutMs);
    return STATUS_SUCCESS;
}

/* Caller owns BoLock and has gated new submits and mutations of this VM. */
static NTSTATUS
Ps4HwWaitVmIdleLocked(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ const PS4_GPU_VM *Vm)
{
    PS4_GPU_VM Snapshot;
    ULONG WaitMs;
    NTSTATUS Status;

    ASSERT(Vm->MutationPending);
    for (WaitMs = 0; Vm->InFlightSubmits != 0; WaitMs++)
    {
        LARGE_INTEGER Delay;

        if (WaitMs == PS4_HW_MAX_WAIT_TIMEOUT_MS)
            return STATUS_DEVICE_BUSY;

        KeReleaseMutex(&Hw->BoLock, FALSE);
        Delay.QuadPart = -10000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    }

    Status = Ps4HwWaitVmFences(Hw, Vm, 0);
    if (Status != STATUS_IO_TIMEOUT)
        return Status;

    Snapshot = *Vm;
    KeReleaseMutex(&Hw->BoLock, FALSE);
    Status = Ps4HwWaitVmFences(Hw, &Snapshot, PS4_HW_MAX_WAIT_TIMEOUT_MS);
    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    return Status;
}

static VOID
Ps4HwRecordFenceMax(
    _Inout_ PULONGLONG Slot,
    _In_ ULONGLONG Fence)
{
    if (Fence > *Slot)
        *Slot = Fence;
}

static VOID
Ps4HwUnmapBoMapping(
    _In_opt_ PMDL Mdl,
    _In_opt_ PVOID UserVa,
    _In_opt_ PEPROCESS Process)
{
    KAPC_STATE ApcState;
    BOOLEAN Attached = FALSE;

    if (UserVa != NULL && Mdl != NULL)
    {
        if (Process != NULL && Process != PsGetCurrentProcess())
        {
            KeStackAttachProcess((PKPROCESS)Process, &ApcState);
            Attached = TRUE;
        }

        MmUnmapLockedPages(UserVa, Mdl);

        if (Attached)
            KeUnstackDetachProcess(&ApcState);
    }

    if (Mdl != NULL)
        IoFreeMdl(Mdl);

    if (Process != NULL)
        ObDereferenceObject(Process);
}

static NTSTATUS
Ps4HwFinishRetiredBo(
    _Inout_ PPS4_HW_STATE Hw,
    _Inout_ PPS4_HW_BO_ENTRY Entry)
{
    PS4_GPU_ALLOC Alloc = Entry->Alloc;

    /* DestroyPending plus the reserved reference keeps the slot stable outside BoLock. */
    Ps4HwUnmapBoMapping(Entry->UserMdl, Entry->UserVa, Entry->UserMapProcess);
    Ps4HwFreeAlloc(&Hw->Gmc, &Alloc);

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    if (Alloc.Size == 0)
    {
        RtlZeroMemory(Entry, sizeof(*Entry));
    }
    else
    {
        Entry->UserMdl = NULL;
        Entry->UserVa = NULL;
        Entry->UserMapProcess = NULL;
        Entry->RefCount = 0;
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);

    return Alloc.Size == 0 ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

NTSTATUS
Ps4HwPrepareWaitGfxForSdma(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONGLONG LastGfxFence,
    _Out_ PULONGLONG OutWaitMemGpuAddr,
    _Out_ PULONG OutWaitMemRef)
{
    *OutWaitMemGpuAddr = 0ULL;
    *OutWaitMemRef = 0UL;

    if (LastGfxFence != 0ULL && Hw->Gfx.Initialized && Hw->Gfx.GfxRing.Ready)
    {
        ULONGLONG CompletedGfx = Ps4Gfx7QueryCompletedFence(&Hw->Gfx, FALSE);

        if (CompletedGfx < LastGfxFence)
        {
            ULONG WaitSeq = (ULONG)(LastGfxFence & 0xFFFFFFFFULL);
            ULONG CurSeq = (ULONG)(CompletedGfx & 0xFFFFFFFFULL);

            if (Hw->Gfx.GfxRing.FenceWbGpuAddr != 0ULL &&
                (LastGfxFence >> 32) == (CompletedGfx >> 32) &&
                WaitSeq >= CurSeq &&
                WaitSeq < 0xFFFF0000UL)
            {
                *OutWaitMemGpuAddr = Hw->Gfx.GfxRing.FenceWbGpuAddr;
                *OutWaitMemRef = WaitSeq;
            }
            else
            {
                return Ps4Gfx7WaitFence(&Hw->Gfx, FALSE, LastGfxFence, 2000UL);
            }
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4HwPrepareWaitSdmaForGfx(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONGLONG LastSdmaFence,
    _Out_ PULONGLONG OutWaitMemGpuAddr,
    _Out_ PULONG OutWaitMemRef)
{
    *OutWaitMemGpuAddr = 0ULL;
    *OutWaitMemRef = 0UL;

    if (LastSdmaFence != 0ULL && Hw->Sdma.Initialized && Hw->Sdma.Engine[0].Ready)
    {
        ULONGLONG CompletedSdma = Ps4SdmaQueryCompletedFence(&Hw->Sdma);

        if (CompletedSdma < LastSdmaFence)
        {
            ULONGLONG SdmaFenceMc = Ps4Gmc7WbGpuAddr(&Hw->Gmc, Hw->Sdma.Engine[0].FenceWbSlot);
            ULONG WaitSeq = (ULONG)(LastSdmaFence & 0xFFFFFFFFULL);
            ULONG CurSeq = (ULONG)(CompletedSdma & 0xFFFFFFFFULL);

            if (SdmaFenceMc != 0ULL &&
                (LastSdmaFence >> 32) == (CompletedSdma >> 32) &&
                WaitSeq >= CurSeq &&
                WaitSeq < 0xFFFF0000UL)
            {
                *OutWaitMemGpuAddr = SdmaFenceMc;
                *OutWaitMemRef = WaitSeq;
            }
            else
            {
                return Ps4SdmaWaitFence(&Hw->Sdma, LastSdmaFence, 2000UL);
            }
        }
    }

    return STATUS_SUCCESS;
}

NTSTATUS
Ps4HwAcquireBoFences(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG BoHandle,
    _In_ HANDLE OwnerPid,
    _In_opt_ PVOID OwnerDevice,
    _Out_ PPS4_GPU_ALLOC OutAlloc,
    _Out_opt_ PULONGLONG OutLastGfxFence,
    _Out_opt_ PULONGLONG OutLastSdmaFence)
{
    PPS4_HW_BO_ENTRY Entry;
    NTSTATUS Status;

    if (OutAlloc != NULL)
        RtlZeroMemory(OutAlloc, sizeof(*OutAlloc));
    if (OutLastGfxFence != NULL)
        *OutLastGfxFence = 0ULL;
    if (OutLastSdmaFence != NULL)
        *OutLastSdmaFence = 0ULL;

    if (Hw == NULL || !Hw->Initialized || BoHandle == 0 || OutAlloc == NULL)
        return STATUS_INVALID_HANDLE;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    Entry = Ps4HwFindBoLocked(Hw, BoHandle);
    if (Hw->Stopping || !Hw->Initialized || Hw->Gmc.GartMdlInvalidationFailed)
    {
        Status = STATUS_DEVICE_NOT_READY;
    }
    else if (Entry == NULL || Entry->DestroyPending ||
        Entry->Alloc.GpuMcAddr == 0 || Entry->Alloc.Size == 0)
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else if (!Ps4HwOwnerMatches(Entry->OwnerPid, Entry->OwnerDevice, OwnerPid, OwnerDevice))
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else
    {
        Entry->RefCount++;
        *OutAlloc = Entry->Alloc;
        if (OutLastGfxFence != NULL)
            *OutLastGfxFence = Entry->LastGfxFence;
        if (OutLastSdmaFence != NULL)
            *OutLastSdmaFence = Entry->LastSdmaFence;
        Status = STATUS_SUCCESS;
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);

    return Status;
}

NTSTATUS
Ps4HwAcquireBoEx(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG BoHandle,
    _In_ HANDLE OwnerPid,
    _In_opt_ PVOID OwnerDevice,
    _Out_ PPS4_GPU_ALLOC OutAlloc,
    _Out_opt_ PULONGLONG OutLastGfxFence)
{
    return Ps4HwAcquireBoFences(Hw,
                                BoHandle,
                                OwnerPid,
                                OwnerDevice,
                                OutAlloc,
                                OutLastGfxFence,
                                NULL);
}

NTSTATUS
Ps4HwAcquireBo(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG BoHandle,
    _In_ HANDLE OwnerPid,
    _In_opt_ PVOID OwnerDevice,
    _Out_ PPS4_GPU_ALLOC OutAlloc)
{
    return Ps4HwAcquireBoEx(Hw, BoHandle, OwnerPid, OwnerDevice, OutAlloc, NULL);
}

VOID
Ps4HwReleaseBo(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG BoHandle,
    _In_ PS4_HW_RING_TYPE Ring,
    _In_ ULONGLONG Fence)
{
    PPS4_HW_BO_ENTRY Entry;
    BOOLEAN ShouldFree = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Hw == NULL || !Hw->Initialized || BoHandle == 0)
        return;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    Entry = Ps4HwFindBoLocked(Hw, BoHandle);
    if (Entry != NULL)
    {
        if (Fence != 0ULL)
        {
            if (Ring == PS4_HW_RING_GFX)
                Ps4HwRecordFenceMax(&Entry->LastGfxFence, Fence);
            else if (Ring == PS4_HW_RING_COMPUTE)
                Ps4HwRecordFenceMax(&Entry->LastComputeFence, Fence);
            else if (Ring == PS4_HW_RING_SDMA)
                Ps4HwRecordFenceMax(&Entry->LastSdmaFence, Fence);
        }

        if (Entry->RefCount > 0)
            Entry->RefCount--;

        if (Entry->DestroyPending && Entry->RefCount == 0)
        {
            Status = Ps4HwWaitFences(Hw,
                                     Entry->LastGfxFence,
                                     Entry->LastComputeFence,
                                     Entry->LastSdmaFence);
            if (NT_SUCCESS(Status))
            {
                Entry->RefCount = 1;
                ShouldFree = TRUE;
            }
        }
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);

    if (ShouldFree)
        Status = Ps4HwFinishRetiredBo(Hw, Entry);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: BO %lu retained after release (0x%08lx)\n",
                  BoHandle, (ULONG)Status);
    }
}

static NTSTATUS
Ps4HwDestroyBoInternal(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG BoHandle,
    _In_opt_ HANDLE OwnerPid,
    _In_opt_ PVOID OwnerDevice,
    _In_ BOOLEAN ForCleanup)
{
    PPS4_HW_BO_ENTRY Entry;
    BOOLEAN FreeNow = FALSE;
    ULONG VmId;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Hw->Initialized || !Hw->Gmc.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (BoHandle == 0)
        return STATUS_INVALID_HANDLE;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    if (Hw->Stopping)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }
    Entry = Ps4HwFindBoLocked(Hw, BoHandle);
    if (Entry == NULL)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_INVALID_HANDLE;
    }

    if (!(ForCleanup ?
          Ps4HwCleanupOwnerMatches(Entry->OwnerPid, Entry->OwnerDevice, OwnerPid, OwnerDevice) :
          Ps4HwOwnerMatches(Entry->OwnerPid, Entry->OwnerDevice, OwnerPid, OwnerDevice)))
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_ACCESS_DENIED;
    }

    if (Entry->DestroyPending)
    {
        if (ForCleanup && Entry->RefCount != 0)
        {
            Entry->OwnerPid = NULL;
            Entry->OwnerDevice = NULL;
        }

        if (Entry->RefCount == 0)
        {
            Status = Ps4HwWaitFences(Hw,
                                     Entry->LastGfxFence,
                                     Entry->LastComputeFence,
                                     Entry->LastSdmaFence);
            if (NT_SUCCESS(Status))
            {
                Entry->RefCount = 1;
                FreeNow = TRUE;
            }
        }
        else
        {
            Status = STATUS_DEVICE_BUSY;
        }
        KeReleaseMutex(&Hw->BoLock, FALSE);

        if (FreeNow)
            Status = Ps4HwFinishRetiredBo(Hw, Entry);
        return Status;
    }

    Entry->DestroyPending = TRUE;
    /* Keep the BO alive while the VM wait drops BoLock and other refs can finish. */
    Entry->RefCount++;
    for (VmId = 1; Entry->MappedVmMask != 0 && VmId < PS4_GMC7_MAX_VMIDS; VmId++)
    {
        ULONG Bit = 1UL << VmId;
        PS4_GPU_VM *Vm = &Hw->Gmc.Vms[VmId];

        if (!(Entry->MappedVmMask & Bit))
            continue;
        if (Vm->RootQuarantined || Vm->MutationPending)
        {
            Status = Vm->RootQuarantined ? STATUS_DEVICE_NOT_READY : STATUS_DEVICE_BUSY;
            break;
        }
        Vm->MutationPending = TRUE;
        Status = Ps4HwWaitVmIdleLocked(Hw, Vm);
        if (NT_SUCCESS(Status))
            Status = Ps4Gmc7VmUnmapAlloc(&Hw->Gmc, VmId, &Entry->Alloc);
        Vm->MutationPending = FALSE;
        if (!NT_SUCCESS(Status))
            break;
        Entry->MappedVmMask &= ~Bit;
    }
    Entry->RefCount--;

    if (!NT_SUCCESS(Status))
    {
        Entry->DestroyPending = FALSE;
        if (!ForCleanup && (Entry->OwnerPid != NULL || Entry->OwnerDevice != NULL))
        {
            KeReleaseMutex(&Hw->BoLock, FALSE);
            return Status;
        }
        Entry->OwnerPid = NULL;
        Entry->OwnerDevice = NULL;
    }

    if (NT_SUCCESS(Status) && Entry->RefCount == 0)
    {
        Status = Ps4HwWaitFences(Hw,
                                 Entry->LastGfxFence,
                                 Entry->LastComputeFence,
                                 Entry->LastSdmaFence);
        if (NT_SUCCESS(Status))
        {
            Entry->RefCount = 1;
            FreeNow = TRUE;
        }
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);

    if (FreeNow)
        Status = Ps4HwFinishRetiredBo(Hw, Entry);
    else if (NT_SUCCESS(Status) && ForCleanup)
    {
        ULONG WaitMs;
        for (WaitMs = 0; WaitMs < PS4_HW_MAX_WAIT_TIMEOUT_MS; WaitMs++)
        {
            LARGE_INTEGER Delay;
            BOOLEAN StillPresent;

            KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
            StillPresent = (Ps4HwFindBoLocked(Hw, BoHandle) != NULL);
            KeReleaseMutex(&Hw->BoLock, FALSE);

            if (!StillPresent)
                break;

            Delay.QuadPart = -10000LL; /* 1 ms */
            KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        }
    }

    return Status;
}

static NTSTATUS
Ps4HwDestroyVmInternal(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG VmId,
    _In_opt_ HANDLE OwnerPid,
    _In_opt_ PVOID OwnerDevice,
    _In_ BOOLEAN ForCleanup)
{
    PPS4_GPU_VM Vm;
    ULONG Index;
    NTSTATUS Status;

    if (!Hw->Initialized || !Hw->Gmc.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (VmId == 0 || VmId >= PS4_GMC7_MAX_VMIDS)
        return STATUS_INVALID_PARAMETER;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    Vm = &Hw->Gmc.Vms[VmId];
    if (!Vm->Active)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_INVALID_HANDLE;
    }

    if (!(ForCleanup ?
          Ps4HwCleanupOwnerMatches(Vm->OwnerPid, Vm->OwnerDevice, OwnerPid, OwnerDevice) :
          Ps4HwOwnerMatches(Vm->OwnerPid, Vm->OwnerDevice, OwnerPid, OwnerDevice)))
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_ACCESS_DENIED;
    }

    if (Vm->MutationPending)
    {
        if (ForCleanup)
        {
            Vm->OwnerPid = NULL;
            Vm->OwnerDevice = NULL;
        }
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_DEVICE_BUSY;
    }

    Vm->MutationPending = TRUE;
    Status = Ps4HwWaitVmIdleLocked(Hw, Vm);
    if (NT_SUCCESS(Status))
        Status = Ps4Gmc7VmDestroy(&Hw->Gmc, VmId);
    if (NT_SUCCESS(Status))
    {
        for (Index = 0; Index < PS4_HW_MAX_BO_HANDLES; Index++)
            Hw->Bos[Index].MappedVmMask &= ~(1UL << VmId);
    }
    else
    {
        Vm->MutationPending = FALSE;
        if (ForCleanup)
        {
            Vm->OwnerPid = NULL;
            Vm->OwnerDevice = NULL;
        }
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GPUVM %lu retained after destroy failed (0x%08lx)\n", VmId, (ULONG)Status);
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);

    return Status;
}

VOID
Ps4HwCleanupDeviceResources(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_opt_ HANDLE OwnerPid)
{
    ULONG BoHandles[PS4_HW_MAX_BO_HANDLES];
    ULONG VmIds[PS4_GMC7_MAX_VMIDS];
    ULONG BoCount = 0;
    ULONG VmCount = 0;
    ULONG Index;

    if (Hw == NULL || !Hw->Initialized || !Hw->Gmc.Initialized)
        return;

    if (OwnerDevice == NULL && OwnerPid == NULL)
        return;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    if (OwnerDevice != NULL)
    {
        for (Index = 0; Index < RTL_NUMBER_OF(Hw->UvdReservations); ++Index)
            if (Hw->UvdReservations[Index].OwnerDevice == OwnerDevice)
                RtlZeroMemory(&Hw->UvdReservations[Index], sizeof(Hw->UvdReservations[Index]));
        for (Index = 0; Index < RTL_NUMBER_OF(Hw->VceReservations); ++Index)
            if (Hw->VceReservations[Index].OwnerDevice == OwnerDevice)
                RtlZeroMemory(&Hw->VceReservations[Index], sizeof(Hw->VceReservations[Index]));
    }
    for (Index = 0; Index < PS4_HW_MAX_BO_HANDLES; Index++)
    {
        PPS4_HW_BO_ENTRY Entry = &Hw->Bos[Index];
        if (!Entry->InUse)
            continue;

        if (Ps4HwCleanupOwnerMatches(Entry->OwnerPid, Entry->OwnerDevice, OwnerPid, OwnerDevice))
            BoHandles[BoCount++] = Entry->Handle;
    }

    for (Index = 1; Index < PS4_GMC7_MAX_VMIDS; Index++)
    {
        PPS4_GPU_VM Vm = &Hw->Gmc.Vms[Index];
        if (!Vm->Active)
            continue;

        if (Ps4HwCleanupOwnerMatches(Vm->OwnerPid, Vm->OwnerDevice, OwnerPid, OwnerDevice))
            VmIds[VmCount++] = Index;
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);

    for (Index = 0; Index < VmCount; Index++)
        (VOID)Ps4HwDestroyVmInternal(Hw, VmIds[Index], OwnerPid, OwnerDevice, TRUE);

    for (Index = 0; Index < BoCount; Index++)
    {
        NTSTATUS Status = Ps4HwDestroyBoInternal(Hw, BoHandles[Index], OwnerPid, OwnerDevice, TRUE);
        if (!NT_SUCCESS(Status) && Status != STATUS_INVALID_HANDLE)
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: BO %lu retained after device teardown (0x%08lx)\n",
                      BoHandles[Index], (ULONG)Status);
    }
}

VOID
Ps4HwForgetUvdReservation(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ ULONG Session)
{
    if (Hw == NULL || !Hw->Initialized || OwnerDevice == NULL ||
        OwnerPid == NULL || Session == 0)
        return;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(Hw->UvdReservations); ++Index)
    {
        PS4_HW_UVD_RESERVATION *Reservation = &Hw->UvdReservations[Index];
        if (Reservation->Session == Session &&
            Reservation->OwnerDevice == OwnerDevice &&
            Reservation->OwnerPid == OwnerPid)
        {
            RtlZeroMemory(Reservation, sizeof(*Reservation));
            break;
        }
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);
}

VOID
Ps4HwForgetVceReservation(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ ULONG Session)
{
    if (Hw == NULL || !Hw->Initialized || OwnerDevice == NULL ||
        OwnerPid == NULL || Session == 0)
        return;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(Hw->VceReservations); ++Index)
    {
        PS4_HW_VCE_RESERVATION *Reservation = &Hw->VceReservations[Index];
        if (Reservation->Session == Session &&
            Reservation->OwnerDevice == OwnerDevice &&
            Reservation->OwnerPid == OwnerPid)
        {
            RtlZeroMemory(Reservation, sizeof(*Reservation));
            break;
        }
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);
}

NTSTATUS
Ps4HwInit(
    _Out_ PPS4_HW_STATE Hw,
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONGLONG VramPhysBase,
    _In_ ULONGLONG VramSize,
    _In_ ULONGLONG ReservedDisplayOffset,
    _In_ ULONGLONG ReservedDisplaySize,
    _In_ BOOLEAN InterruptIsMsi,
    _In_opt_ PPS4_DCE8_STATE Dce8)
{
    NTSTATUS GmcStatus;
    NTSTATUS SdmaStatus;
    NTSTATUS SdmaTestStatus;
    NTSTATUS GfxStatus;
    NTSTATUS GfxTestStatus;
    NTSTATUS IhStatus;
    NTSTATUS Engine2dStatus;
    NTSTATUS Gfx3dStatus;

    if (Hw == NULL)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Hw, sizeof(*Hw));
    Hw->PciVendorId = PciVendorId;
    Hw->PciDeviceId = PciDeviceId;
    Hw->Dce8 = Dce8;
    KeInitializeMutex(&Hw->BoLock, 0);
    Hw->NextBoHandle = 1UL;
    Hw->InitStatus = STATUS_UNSUCCESSFUL;
    Hw->Sdma.SelfTestStatus = STATUS_DEVICE_NOT_READY;
    Hw->Gfx.SelfTestStatus = STATUS_DEVICE_NOT_READY;
    Hw->Gfx3d.RenderTestStatus = STATUS_DEVICE_NOT_READY;
    Hw->Gfx3d.ComputeTestStatus = STATUS_DEVICE_NOT_READY;

    if (MmioBase == NULL || MmioLength == 0)
    {
        Hw->InitStatus = STATUS_INVALID_PARAMETER;
        return STATUS_INVALID_PARAMETER;
    }

#ifdef PS4GPU_RESERVE_WDDM_VRAM
    if (Dce8 == NULL || !Dce8->Initialized ||
        ((Dce8->DisplayPoweredOn || Dce8->ActivePrimaryMc != 0) &&
         (Dce8->ActivePrimaryMc == 0 ||
          Dce8->ActivePrimaryMc < Dce8->McFbBase ||
          Dce8->ActivePrimaryMc - Dce8->McFbBase != ReservedDisplayOffset ||
          Dce8->ActivePitchBytes == 0 || Dce8->ActiveHeight == 0 ||
          (ULONGLONG)Dce8->ActivePitchBytes * Dce8->ActiveHeight > ReservedDisplaySize)))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: cannot prove boot scanout fits the display slab for WDDM VRAM reservation\n");
        Hw->InitStatus = STATUS_DEVICE_CONFIGURATION_ERROR;
        return Hw->InitStatus;
    }
#endif

    /* Step 1: GMC v7.0 memory controller, GART, GPUVM, WB, and Liverpool SCLK unlock */
    GmcStatus = Ps4Gmc7Init(&Hw->Gmc,
                            MmioBase,
                            MmioLength,
                            PciDeviceId,
                            VramPhysBase,
                            VramSize,
                            ReservedDisplayOffset,
                            ReservedDisplaySize);
    if (!NT_SUCCESS(GmcStatus))
    {
        Hw->InitStatus = GmcStatus;
        Hw->Sdma.SelfTestStatus = GmcStatus;
        Hw->Gfx.SelfTestStatus = GmcStatus;
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Phase 2 Ps4Gmc7Init failed (0x%08lx); keeping Phase 1 DCE8 display only\n",
                (ULONG)GmcStatus);
        return GmcStatus;
    }

    if (!Hw->Gmc.ClkUnlocked && Hw->Gmc.SclkMhz == 0)
        (VOID)Ps4ClkUnlockLiverpool(&Hw->Gmc);

    /* Step 2: sDMA v2.4 engine bring-up and self-test (non-fatal if firmware absent) */
    SdmaStatus = Ps4SdmaInit(&Hw->Sdma, &Hw->Gmc);
    if (Hw->Gmc.GartMdlInvalidationFailed)
        goto GartQuarantined;
    if (NT_SUCCESS(SdmaStatus))
    {
        SdmaTestStatus = Ps4SdmaRunStartupSelfTest(&Hw->Sdma);
        Hw->Sdma.SelfTestStatus = SdmaTestStatus;
        if (!NT_SUCCESS(SdmaTestStatus))
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: sDMA self-test failed (0x%08lx)\n", (ULONG)SdmaTestStatus);
        }
    }
    else
    {
        Hw->Sdma.SelfTestStatus = SdmaStatus;
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4SdmaInit failed (0x%08lx); continuing to GFX7 init\n",
                (ULONG)SdmaStatus);
    }
    if (Hw->Gmc.GartMdlInvalidationFailed)
        goto GartQuarantined;

    /* Step 3: GFX v7.1 (RLC + CP + MEC) bring-up and PM4 self-test (non-fatal) */
    GfxStatus = Ps4Gfx7Init(&Hw->Gfx, &Hw->Gmc);
    if (Hw->Gmc.GartMdlInvalidationFailed)
        goto GartQuarantined;
    if (NT_SUCCESS(GfxStatus) && Ps4Gfx7StartupAdmissionBlocked(&Hw->Gfx))
    {
        Hw->Gfx.SelfTestStatus = STATUS_DEVICE_NOT_READY;
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: skipped GFX self-test: queue backing still owned by hardware\n");
    }
    else if (NT_SUCCESS(GfxStatus))
    {
        GfxTestStatus = Ps4Gfx7SelfTest(&Hw->Gfx);
        Hw->Gfx.SelfTestStatus = GfxTestStatus;
        if (!NT_SUCCESS(GfxTestStatus))
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: GFX7 self-test failed (0x%08lx)\n", (ULONG)GfxTestStatus);
        }
    }
    else
    {
        Hw->Gfx.SelfTestStatus = GfxStatus;
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4Gfx7Init failed (0x%08lx); GMC7 remains active\n",
                (ULONG)GfxStatus);
    }
    if (Hw->Gmc.GartMdlInvalidationFailed)
        goto GartQuarantined;

    /* Step 4 (Phase 3): Best-effort CIK Interrupt Handler (IH v2.4) bring-up.
     * Kept disabled until SoftGpuPlatformStartScanout so self-tests run cleanly
     * via polling and Device->DxgkInterface is guaranteed populated before IRQ 1. */
    IhStatus = Ps4IhInit(&Hw->Ih, &Hw->Gmc, InterruptIsMsi);
    if (Hw->Gmc.GartMdlInvalidationFailed)
        goto GartQuarantined;
    if (NT_SUCCESS(IhStatus))
    {
        Hw->Sdma.Ih = &Hw->Ih;
        Hw->Gfx.Ih = &Hw->Ih;
    }
    else
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4IhInit failed (0x%08lx); continuing with fence polling\n",
                (ULONG)IhStatus);
    }

    /* Step 5 (Phase 3): Best-effort 2D sDMA presenter/blitter bring-up */
    if (Hw->Sdma.Initialized && Hw->Sdma.Engine[0].Ready &&
        Dce8 != NULL && Dce8->Initialized)
    {
        Engine2dStatus = Ps4_2dInit(&Hw->Engine2d, &Hw->Gmc, &Hw->Sdma, Dce8);
        if (!NT_SUCCESS(Engine2dStatus))
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4_2dInit failed (0x%08lx); CPU present fallback active\n",
                    (ULONG)Engine2dStatus);
        }
    }
    if (Hw->Gmc.GartMdlInvalidationFailed)
        goto GartQuarantined;

    /* Step 6 (Phase 3): Best-effort GFX3D + Compute pipeline bring-up */
    if (Hw->Gfx.Initialized && Hw->Gfx.GfxRing.Ready && !Ps4Gfx7StartupAdmissionBlocked(&Hw->Gfx))
    {
        Gfx3dStatus = Ps4Gfx3dInit(&Hw->Gfx3d, &Hw->Gmc, &Hw->Gfx, &Hw->Sdma);
        if (!NT_SUCCESS(Gfx3dStatus))
        {
            Hw->Gfx3d.RenderTestStatus = Gfx3dStatus;
            Hw->Gfx3d.ComputeTestStatus = Gfx3dStatus;
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4Gfx3dInit failed (0x%08lx); 2D/display unaffected\n",
                    (ULONG)Gfx3dStatus);
        }
    }
    if (Hw->Gmc.GartMdlInvalidationFailed)
        goto GartQuarantined;

    Hw->Initialized = TRUE;
    Hw->InitStatus = STATUS_SUCCESS;

    Ps4GpuLog(Ps4GpuLogBoot, "PS4GPU: Phase 2/3 ready: PCI %04X:%04X, GMC=ok (VRAM=%I64u MiB, GART=%I64u MiB, ready=%u), "
            "SCLK=%lu MHz (unlocked=%u), SDMA0=%u (test=0x%08lx), GFX7=%u (compute=%u, test=0x%08lx), "
            "IH=%u, 2D=%u, GFX3D=%u\n",
            (ULONG)Hw->PciVendorId,
            (ULONG)Hw->PciDeviceId,
            Hw->Gmc.VramSize / (1024ULL * 1024ULL),
            Hw->Gmc.GartSize / (1024ULL * 1024ULL),
            (ULONG)Hw->Gmc.GartReady,
            Hw->Gmc.SclkMhz,
            (ULONG)Hw->Gmc.ClkUnlocked,
            (ULONG)Hw->Sdma.Engine[0].Ready,
            (ULONG)Hw->Sdma.SelfTestStatus,
            (ULONG)Hw->Gfx.GfxRing.Ready,
            (ULONG)Hw->Gfx.ComputeRing.Ready,
            (ULONG)Hw->Gfx.SelfTestStatus,
            (ULONG)(Hw->Ih.Initialized && Hw->Ih.Enabled),
            (ULONG)(Hw->Engine2d.Initialized && Hw->Engine2d.Enabled),
            (ULONG)Hw->Gfx3d.Initialized);

    return STATUS_SUCCESS;

GartQuarantined:
    Hw->InitStatus = STATUS_DEVICE_NOT_READY;
    Ps4GpuLog(Ps4GpuLogError, "PS4GPU: hardware initialization stopped by GART quarantine\n");
    return Hw->InitStatus;
}

NTSTATUS
Ps4HwShutdown(
    _Inout_ PPS4_HW_STATE Hw)
{
    ULONG Index;
    NTSTATUS Status;

    if (Hw == NULL)
        return STATUS_INVALID_PARAMETER;

    if (Hw->NextBoHandle != 0)
    {
        KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
        Hw->Stopping = TRUE;
        for (Index = 0; Index < PS4_HW_MAX_BO_HANDLES; Index++)
        {
            if (Hw->Bos[Index].InUse && Hw->Bos[Index].RefCount != 0)
            {
                KeReleaseMutex(&Hw->BoLock, FALSE);
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: shutdown blocked by referenced BO at slot %lu\n",
                          Index);
                return STATUS_DEVICE_BUSY;
            }
        }
        KeReleaseMutex(&Hw->BoLock, FALSE);
    }

    if (Hw->Gmc.GartMdlInvalidationFailed)
        return STATUS_DEVICE_NOT_READY;

    if (!Hw->Initialized && !Hw->Gmc.Initialized &&
        !Hw->Sdma.Initialized && !Hw->Gfx.Initialized &&
        !Hw->Ih.Initialized && !Hw->Engine2d.Initialized &&
        !Hw->Gfx3d.Initialized)
    {
        return STATUS_SUCCESS;
    }

    /* Tear down Phase 3 pipelines and disable IH before halting GFX7/sDMA/GMC7 */
    if (Hw->Gfx3d.Initialized)
        Ps4Gfx3dShutdown(&Hw->Gfx3d);
    if (Hw->Gmc.GartMdlInvalidationFailed)
        return STATUS_DEVICE_NOT_READY;

    if (Hw->Engine2d.Initialized)
    {
        Status = Ps4_2dShutdown(&Hw->Engine2d);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    if (Hw->Gmc.GartMdlInvalidationFailed)
        return STATUS_DEVICE_NOT_READY;

    if (Hw->Ih.Initialized)
        Ps4IhShutdown(&Hw->Ih);
    if (Hw->Gmc.GartMdlInvalidationFailed)
        return STATUS_DEVICE_NOT_READY;

    /* Halt GFX7 and sDMA rings before freeing BOs referenced by the GPU */
    if (Hw->Gfx.Initialized)
        Ps4Gfx7Shutdown(&Hw->Gfx);
    if (Hw->Gmc.GartMdlInvalidationFailed)
        return STATUS_DEVICE_NOT_READY;

    if (Hw->Sdma.Initialized)
        Ps4SdmaShutdown(&Hw->Sdma);
    if (Hw->Gmc.GartMdlInvalidationFailed)
        return STATUS_DEVICE_NOT_READY;

    if (Hw->NextBoHandle != 0 && Hw->Gmc.Initialized)
    {
        for (Index = 0; Index < PS4_HW_MAX_BO_HANDLES; Index++)
        {
            PS4_GPU_ALLOC AllocToFree;
            PMDL MdlToFree = NULL;
            PVOID VaToUnmap = NULL;
            PEPROCESS MapProcess = NULL;
            BOOLEAN Found = FALSE;

            RtlZeroMemory(&AllocToFree, sizeof(AllocToFree));

            KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
            if (Hw->Bos[Index].InUse)
            {
                if (Hw->Bos[Index].RefCount != 0)
                {
                    KeReleaseMutex(&Hw->BoLock, FALSE);
                    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: shutdown retained referenced BO at slot %lu\n",
                              Index);
                    return STATUS_DEVICE_BUSY;
                }
                Hw->Bos[Index].DestroyPending = TRUE;
                Hw->Bos[Index].RefCount = 1;
                AllocToFree = Hw->Bos[Index].Alloc;
                MdlToFree = Hw->Bos[Index].UserMdl;
                VaToUnmap = Hw->Bos[Index].UserVa;
                MapProcess = Hw->Bos[Index].UserMapProcess;
                Hw->Bos[Index].UserMdl = NULL;
                Hw->Bos[Index].UserVa = NULL;
                Hw->Bos[Index].UserMapProcess = NULL;
                Found = TRUE;
            }
            KeReleaseMutex(&Hw->BoLock, FALSE);

            if (Found)
            {
                Ps4HwUnmapBoMapping(MdlToFree, VaToUnmap, MapProcess);
                Ps4HwFreeAlloc(&Hw->Gmc, &AllocToFree);
                KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
                if (AllocToFree.Size == 0)
                    RtlZeroMemory(&Hw->Bos[Index], sizeof(Hw->Bos[Index]));
                else
                    Hw->Bos[Index].RefCount = 0;
                KeReleaseMutex(&Hw->BoLock, FALSE);
                if (AllocToFree.Size != 0 || Hw->Gmc.GartMdlInvalidationFailed)
                {
                    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: shutdown retained BO backing at slot %lu\n",
                              Index);
                    return STATUS_DEVICE_NOT_READY;
                }
            }
        }
    }

    if (Hw->Gmc.Initialized)
    {
        Ps4Gmc7Shutdown(&Hw->Gmc);
        if (Hw->Gmc.GartMdlInvalidationFailed)
            return STATUS_DEVICE_NOT_READY;
        /* These private rings stay resident while the GFX engine can use them. */
        if (!Hw->Gfx3d.AdvancedProbePending)
        {
            Ps4Gmc7VramFree(&Hw->Gmc, &Hw->Gfx3d.PointGsProbeBo);
            Ps4Gmc7VramFree(&Hw->Gmc, &Hw->Gfx3d.CompiledTessProbeBo);
        }
        else
        {
            /* CP halt does not prove retirement. Unmap the CPU views only. */
            PS4_GPU_ALLOC *ProbeBos[] = {&Hw->Gfx3d.PointGsProbeBo, &Hw->Gfx3d.CompiledTessProbeBo};
            for (Index = 0; Index < RTL_NUMBER_OF(ProbeBos); ++Index)
            {
                PS4_GPU_ALLOC *Bo = ProbeBos[Index];
                if (Bo->CpuVaMapped && Bo->CpuVa)
                    MmUnmapIoSpace(Bo->CpuVa, (SIZE_T)Bo->Size);
                Bo->CpuVaMapped = FALSE;
                Bo->CpuVa = NULL;
            }
        }
    }

    Hw->Dce8 = NULL;
    Hw->Initialized = FALSE;
    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4HwSupportsNativeMip2d(_In_ const PS4_HW_STATE *Hw)
{
    /* gfx_7_2_sh_mask.h: 0 encodes 256-byte interleave; array mode 1 is LINEAR_ALIGNED. */
    return Hw->Gfx3d.Initialized &&
           (Hw->Gfx.Config.GbAddrConfig & 0x70UL) == 0UL &&
           (Hw->Gfx.Config.TileModeArray[8] & 0x3CUL) == 0x04UL;
}

static NTSTATUS
Ps4HwHandleQueryInfo(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG DisplayCaps,
    _In_ ULONG ScreenWidth,
    _In_ ULONG ScreenHeight,
    _In_ ULONG ScreenPitch,
    _Inout_ PPS4GPU_ESCAPE_QUERY_INFO Info)
{
    ULONG Caps = DisplayCaps;

    if (Hw->Gmc.Initialized)
    {
        Caps |= PS4GPU_CAP_GMC7;
        if (Hw->Gmc.GartReady)
            Caps |= PS4GPU_CAP_GART | PS4GPU_CAP_GPUVM | PS4GPU_CAP_USER_BO_MAP;
        if (Hw->Gmc.ClkUnlocked)
            Caps |= PS4GPU_CAP_CLK_UNLOCKED;
    }

    if (Hw->Sdma.Initialized)
    {
        if (Hw->Sdma.Engine[0].Ready)
            Caps |= PS4GPU_CAP_SDMA0;
        if (Hw->Sdma.Engine[1].Ready)
            Caps |= PS4GPU_CAP_SDMA1;
        if (NT_SUCCESS(Hw->Sdma.SelfTestStatus))
            Caps |= PS4GPU_CAP_SDMA_SELFTEST_OK;
    }

    if (Hw->Gfx.Initialized)
    {
        if (Hw->Gfx.GfxRing.Ready)
            Caps |= PS4GPU_CAP_GFX7_RING;
        if (Hw->Gfx.ComputeRing.Ready)
            Caps |= PS4GPU_CAP_COMPUTE_RING;
        if (NT_SUCCESS(Hw->Gfx.SelfTestStatus))
            Caps |= PS4GPU_CAP_GFX_SELFTEST_OK;
    }

    if (Hw->Ih.Initialized && Hw->Ih.Enabled)
        Caps |= PS4GPU_CAP_IH_INTERRUPTS;

    if (Hw->Engine2d.Initialized && Hw->Engine2d.Enabled && !Hw->Engine2d.FallbackDisabled)
    {
        Caps |= PS4GPU_CAP_HW_2D_BLT | PS4GPU_CAP_ASYNC_PRESENT;
        if (Hw->Dce8 != NULL && Hw->Dce8->Initialized)
            Caps |= PS4GPU_CAP_VSYNC_PRESENT;
    }

    if (Hw->Gfx3d.Initialized)
    {
        Caps |= PS4GPU_CAP_GFX3D_PIPELINE |
                PS4GPU_CAP_GPU_MVP |
                PS4GPU_CAP_GFX3D_VIEWPORT_SCISSOR |
                PS4GPU_CAP_GFX3D_PROG_DRAW |
                PS4GPU_CAP_GFX3D_PROVOKING_VERTEX |
                PS4GPU_CAP_GFX3D_MRT |
                PS4GPU_CAP_GFX3D_CONSTANT_ALPHA;
        if (Ps4HwSupportsNativeMip2d(Hw))
        {
            Caps |= PS4GPU_CAP_GFX3D_NATIVE_MIP2D;
            if (Hw->Gfx3d.ResourceMinLodTestEnabled)
                Caps |= PS4GPU_CAP_GFX3D_RESOURCE_MINLOD;
        }
        if (Hw->Gfx.Config.NumRbPipes != 0UL &&
            Hw->Gfx.Config.NumRbPipes <= PS4_3D_OCCLUSION_MAX_RBS)
        {
            Caps |= PS4GPU_CAP_GFX3D_OCCLUSION;
        }
        if (NT_SUCCESS(Hw->Gfx3d.RenderTestStatus))
            Caps |= PS4GPU_CAP_GFX3D_TEST_OK;
        if (NT_SUCCESS(Hw->Gfx3d.ComputeTestStatus))
            Caps |= PS4GPU_CAP_COMPUTE_TEST_OK;
        if (Hw->Gfx3d.PipelineStatsProbePassed)
            Caps |= PS4GPU_CAP_GFX3D_PIPELINE_STATS;
    }

    RtlZeroMemory((PUCHAR)Info + sizeof(Info->Header),
                  sizeof(*Info) - sizeof(Info->Header));

    Info->PciVendorId = Hw->PciVendorId;
    Info->PciDeviceId = Hw->PciDeviceId;
    Info->Caps = Caps;
    Info->SclkMhz = Hw->Gmc.SclkMhz;
    Info->ExperimentalTimestampHz = Hw->Gfx3d.ExperimentalTimestampHz;
    Info->Header.Reserved = Hw->Gfx3d.DrawPredicateProbePassed && Hw->Gfx3d.DispatchPredicateProbePassed ?
                            PS4GPU_INFO_PREDICATED_DRAW_DISPATCH : 0UL;
    if (Info->Header.Reserved && Hw->Gfx3d.ResourcePredicateProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_PREDICATED_CLEAR;
    if (Info->Header.Reserved && Hw->Gfx3d.LinearCopyPredicateProbePassed &&
        Hw->Gfx3d.RectCopyPredicateProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_PREDICATED_COPY;
    if (DisplayCaps & PS4GPU_CAP_UVD_H264)
        Info->Header.Reserved |= PS4GPU_INFO_UVD_H264_HD;
    if (Hw->Gfx3d.MsaaResolveProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_MSAA_RGBA8 | PS4GPU_INFO_MSAA_RGBA8_COPY |
                                PS4GPU_INFO_MSAA_RGBA8_LOAD | PS4GPU_INFO_MSAA_BGRA8 |
                                PS4GPU_INFO_MSAA_PER_SAMPLE | PS4GPU_INFO_MSAA_COVERAGE |
                                PS4GPU_INFO_MSAA_PACKED_COLOR | PS4GPU_INFO_MSAA_COLOR64 |
                                PS4GPU_INFO_MSAA_COLOR128 | PS4GPU_INFO_MSAA_COLOR_NARROW |
                                PS4GPU_INFO_MSAA_CENTER;
    if (Hw->Gfx3d.MsaaResolveProbePassed && Hw->Gfx3d.MsaaSrgbProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_MSAA_RGBA8_SRGB;
    if (Hw->Gfx3d.MsaaResolveProbePassed && Hw->Gfx3d.MsaaIntegerProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_MSAA_RGBA8_INTEGER;
    if (Hw->Gfx3d.MsaaDepthProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_MSAA_DEPTH | PS4GPU_INFO_MSAA_DEPTH_COPY;
    if (Hw->Gfx3d.MsaaResolveProbePassed && Hw->Gfx3d.MsaaDepthProbePassed && Hw->Gfx3d.MsaaDepthSrvProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_MSAA_DEPTH_SRV;
    if (Hw->Gfx3d.MsaaResolveProbePassed && Hw->Gfx3d.MsaaDepthProbePassed && Hw->Gfx3d.MsaaD16SrvProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_MSAA_D16_SRV;
    if (Hw->Gfx3d.MsaaResolveProbePassed && Hw->Gfx3d.MsaaDepthProbePassed && Hw->Gfx3d.MsaaD32S8SrvsProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_MSAA_D32S8_SRVS;
    if (Hw->Gfx3d.ExperimentalMsaaArrayEnabled)
        Info->Header.Reserved |= PS4GPU_INFO_EXPERIMENTAL_MSAA_ARRAY;
    if (Hw->Gfx3d.MsaaResolveProbePassed && Hw->Gfx3d.DrawPredicateProbePassed &&
        Hw->Gfx3d.DispatchPredicateProbePassed && Hw->Gfx3d.ResourcePredicateProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_MSAA_PREDICATED_RESOLVE;
    if (Hw->Gfx3d.SeparateVsSrvsProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_PRIVATE_VS_SRVS;
    if (Hw->Gfx3d.ExperimentalPsUavsEnabled)
        Info->Header.Reserved |= PS4GPU_INFO_EXPERIMENTAL_PS_UAVS | PS4GPU_INFO_EXPERIMENTAL_PS_BUFFER_UAVS;
    if (Hw->Gfx3d.CompiledVsSoProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_PRIVATE_SO_SLOT0;
    if (Hw->Gfx3d.CompiledVsSoProbePassed && Hw->Gfx3d.MultiSlotSoProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_PRIVATE_SO_SLOTS;
    if (!Hw->Gfx3d.AdvancedProbePending && Hw->Gfx3d.PointGsProbeBo.Size != 0)
        Info->Header.Reserved |= PS4GPU_INFO_PRIVATE_POINT_GS;
    if (!Hw->Gfx3d.AdvancedProbePending &&
        Hw->Gfx3d.PointGsProbeBo.Size != 0 && Hw->Gfx3d.GeometryGsProbePassed)
        Info->Header.Reserved |= PS4GPU_INFO_PRIVATE_GEOMETRY_GS;
    if (!Hw->Gfx3d.AdvancedProbePending && Hw->Gfx3d.CompiledTessProbeBo.Size != 0)
        Info->Header.Reserved |= PS4GPU_INFO_PRIVATE_TESS_TRI;
    Info->VramPhysBase = Hw->Gmc.VramPhysBase;
    Info->VramMcBase = Hw->Gmc.McFbBase;
    Info->VramTotalBytes = Hw->Gmc.VramSize;
    Info->VramFreeBytes = Hw->Gmc.VramFreeBytes;
    Info->GartMcBase = Hw->Gmc.GartMcBase;
    Info->GartSizeBytes = Hw->Gmc.GartSize;
    Info->ScreenWidth = ScreenWidth;
    Info->ScreenHeight = ScreenHeight;
    Info->ScreenPitch = ScreenPitch;
    Info->GbAddrConfig = Hw->Gfx.Config.GbAddrConfig;
    Info->NumShaderEngines = Hw->Gfx.Config.NumShaderEngines;
    Info->NumShPerSe = Hw->Gfx.Config.NumShPerSe;
    Info->MaxCuPerSh = Hw->Gfx.Config.MaxCuPerSh;
    Info->ActiveCuCount = Hw->Gfx.Config.ActiveCuCount;
    Info->NumRbPipes = Hw->Gfx.Config.NumRbPipes;
    Info->EnabledRbMask = Hw->Gfx.Config.EnabledRbMask;

    RtlCopyMemory(Info->TileModeArray,
                  Hw->Gfx.Config.TileModeArray,
                  sizeof(Info->TileModeArray));
    RtlCopyMemory(Info->MacroTileModeArray,
                  Hw->Gfx.Config.MacroTileModeArray,
                  sizeof(Info->MacroTileModeArray));

    Info->HwInitStatus = Hw->InitStatus;
    Info->SdmaTestStatus = Hw->Sdma.SelfTestStatus;
    Info->GfxTestStatus = Hw->Gfx.SelfTestStatus;
    Info->GfxTestSentinel = Hw->Gfx.SelfTestSentinel;

    if (Hw->Sdma.Initialized && Hw->Sdma.Engine[0].Ready)
        Info->SdmaCompletedFence = Ps4SdmaQueryCompletedFence(&Hw->Sdma);
    if (Hw->Gfx.Initialized && Hw->Gfx.GfxRing.Ready)
        Info->GfxCompletedFence = Ps4Gfx7QueryCompletedFence(&Hw->Gfx, FALSE);
    if (Hw->Gfx.Initialized && Hw->Gfx.ComputeRing.Ready)
        Info->ComputeCompletedFence = Ps4Gfx7QueryCompletedFence(&Hw->Gfx, TRUE);

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4HwHandleBoCreate(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_BO_CREATE Req)
{
    PS4_GPU_ALLOC Alloc;
    PPS4_HW_BO_ENTRY Entry;
    ULONGLONG Alignment;
    NTSTATUS Status;
    NTSTATUS ReleaseStatus;
    ULONG Slot;
    ULONG Handle;

    Req->BoHandle = 0;
    Req->Reserved0 = 0;
    Req->GpuMcAddr = 0;
    Req->ActualSize = 0;

    if (!Hw->Initialized || !Hw->Gmc.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (Req->Domain != PS4GPU_BO_DOMAIN_VRAM && Req->Domain != PS4GPU_BO_DOMAIN_GTT)
        return STATUS_INVALID_PARAMETER;

    if (Req->Size == 0 || Req->Size > PS4_HW_MAX_BO_SIZE)
        return STATUS_INVALID_PARAMETER;

    Alignment = Req->Alignment;
    if (Alignment == 0)
    {
        Alignment = PAGE_SIZE;
    }
    else
    {
        if ((Alignment & (Alignment - 1ULL)) != 0 || Alignment > PS4_HW_MAX_BO_ALIGNMENT)
            return STATUS_INVALID_PARAMETER;
        if (Alignment < PAGE_SIZE)
            Alignment = PAGE_SIZE;
    }

    if (Req->Domain == PS4GPU_BO_DOMAIN_GTT && !Hw->Gmc.GartReady)
        return STATUS_DEVICE_NOT_READY;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    if (Hw->Stopping || !Hw->Initialized || !Hw->Gmc.Initialized ||
        Hw->Gmc.GartMdlInvalidationFailed)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }
    for (Slot = 0; Slot < PS4_HW_MAX_BO_HANDLES; Slot++)
    {
        if (!Hw->Bos[Slot].InUse)
            break;
    }

    if (Slot >= PS4_HW_MAX_BO_HANDLES ||
        (Handle = Ps4HwAllocHandleLocked(Hw)) == 0)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Entry = &Hw->Bos[Slot];
    RtlZeroMemory(Entry, sizeof(*Entry));
    Entry->InUse = TRUE;
    Entry->DestroyPending = TRUE;
    Entry->RefCount = 1;
    Entry->Handle = Handle;
    Entry->Flags = Req->Flags;
    Entry->OwnerPid = OwnerPid;
    Entry->OwnerDevice = OwnerDevice;
    KeReleaseMutex(&Hw->BoLock, FALSE);

    RtlZeroMemory(&Alloc, sizeof(Alloc));
    if (Req->Domain == PS4GPU_BO_DOMAIN_VRAM)
    {
        BOOLEAN MapCpu = (Req->Flags & PS4GPU_BO_FLAG_CPU_ACCESS) != 0;

        Status = Ps4Gmc7VramAlloc(&Hw->Gmc, Req->Size, Alignment, MapCpu, &Alloc);
        if (NT_SUCCESS(Status) &&
            (Req->Flags & PS4GPU_BO_FLAG_ZERO_INIT) != 0 && Alloc.CpuVa != NULL)
        {
            RtlZeroMemory(Alloc.CpuVa, (SIZE_T)Alloc.Size);
            Ps4Gmc7FlushHdp(&Hw->Gmc);
        }
    }
    else
    {
        BOOLEAN ZeroInit = (Req->Flags & PS4GPU_BO_FLAG_ZERO_INIT) != 0;

        Status = Ps4Gmc7GttAlloc(&Hw->Gmc, Req->Size, ZeroInit, &Alloc);
    }

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    if (!NT_SUCCESS(Status) && Alloc.Size == 0)
    {
        RtlZeroMemory(Entry, sizeof(*Entry));
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return Status;
    }

    Entry->Alloc = Alloc;
    if (!NT_SUCCESS(Status) ||
        Hw->Stopping || !Hw->Initialized || !Hw->Gmc.Initialized ||
        Hw->Gmc.GartMdlInvalidationFailed ||
        (Req->Domain == PS4GPU_BO_DOMAIN_GTT && !Hw->Gmc.GartReady) ||
        Entry->OwnerPid != OwnerPid || Entry->OwnerDevice != OwnerDevice)
    {
        if (NT_SUCCESS(Status))
        {
            Status = (Entry->OwnerPid != OwnerPid || Entry->OwnerDevice != OwnerDevice) ?
                     STATUS_DELETE_PENDING : STATUS_DEVICE_NOT_READY;
        }
        KeReleaseMutex(&Hw->BoLock, FALSE);
        ReleaseStatus = Ps4HwFinishRetiredBo(Hw, Entry);
        if (!NT_SUCCESS(ReleaseStatus))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: BO %lu creation backing retained (0x%08lx)\n",
                      Handle, (ULONG)ReleaseStatus);
            return ReleaseStatus;
        }
        return Status;
    }

    Entry->DestroyPending = FALSE;
    Entry->RefCount = 0;
    KeReleaseMutex(&Hw->BoLock, FALSE);

    Req->BoHandle = Handle;
    Req->GpuMcAddr = Alloc.GpuMcAddr;
    Req->ActualSize = Alloc.Size;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4HwHandleBoDestroy(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ const PS4GPU_ESCAPE_BO_DESTROY *Req)
{
    return Ps4HwDestroyBoInternal(Hw, Req->BoHandle, OwnerPid, OwnerDevice, FALSE);
}

static NTSTATUS
Ps4HwHandleBoMap(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_BO_MAP Req)
{
    PS4_GPU_ALLOC Alloc;
    PPS4_HW_BO_ENTRY Entry;
    PEPROCESS CurrentProcess;
    PMDL Mdl = NULL;
    PVOID MappedVa = NULL;
    PVOID ExistingVa = NULL;
    NTSTATUS Status;

    Req->UserVa = 0ULL;
    Req->MappedSize = 0ULL;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;

    if (!Hw->Initialized || !Hw->Gmc.Initialized || !Hw->Gmc.GartReady)
        return STATUS_DEVICE_NOT_READY;

    Status = Ps4HwAcquireBo(Hw, Req->BoHandle, OwnerPid, OwnerDevice, &Alloc);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Alloc.Domain != PS4_GPU_ALLOC_DOMAIN_GTT)
    {
        Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
        return STATUS_NOT_SUPPORTED;
    }

    if (Alloc.CpuVa == NULL ||
        Alloc.Size == 0ULL ||
        Alloc.Size > (ULONGLONG)MAXULONG ||
        (((ULONG_PTR)Alloc.CpuVa & ((ULONG_PTR)PAGE_SIZE - 1U)) != 0) ||
        ((Alloc.Size & ((ULONGLONG)PAGE_SIZE - 1ULL)) != 0ULL))
    {
        Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
        return STATUS_INVALID_PARAMETER;
    }

    CurrentProcess = PsGetCurrentProcess();

    /* Fast path: check if this BO is already mapped in the calling process */
    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    Entry = Ps4HwFindBoLocked(Hw, Req->BoHandle);
    if (Entry == NULL || Entry->DestroyPending)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
        return STATUS_INVALID_HANDLE;
    }

    if (Entry->UserVa != NULL)
    {
        if (Entry->UserMapProcess == CurrentProcess)
        {
            ExistingVa = Entry->UserVa;
            KeReleaseMutex(&Hw->BoLock, FALSE);
            Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
            Req->UserVa = (ULONGLONG)(ULONG_PTR)ExistingVa;
            Req->MappedSize = Alloc.Size;
            return STATUS_SUCCESS;
        }

        KeReleaseMutex(&Hw->BoLock, FALSE);
        Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
        return STATUS_ACCESS_DENIED;
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);

    /* Build MDL and map into user space OUTSIDE BoLock while holding BO ref */
    Mdl = IoAllocateMdl(Alloc.CpuVa, (ULONG)Alloc.Size, FALSE, FALSE, NULL);
    if (Mdl == NULL)
    {
        Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    MmBuildMdlForNonPagedPool(Mdl);

    _SEH2_TRY
    {
        MappedVa = MmMapLockedPagesSpecifyCache(Mdl,
                                                UserMode,
                                                MmCached,
                                                NULL,
                                                FALSE,
                                                NormalPagePriority | MdlMappingNoExecute);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        MappedVa = NULL;
    }
    _SEH2_END;

    if (MappedVa == NULL)
    {
        IoFreeMdl(Mdl);
        Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    Entry = Ps4HwFindBoLocked(Hw, Req->BoHandle);
    if (Entry == NULL || Entry->DestroyPending)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        Ps4HwUnmapBoMapping(Mdl, MappedVa, NULL);
        Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
        return STATUS_INVALID_HANDLE;
    }

    if (Entry->UserVa != NULL)
    {
        if (Entry->UserMapProcess == CurrentProcess)
        {
            ExistingVa = Entry->UserVa;
            KeReleaseMutex(&Hw->BoLock, FALSE);
            Ps4HwUnmapBoMapping(Mdl, MappedVa, NULL);
            Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
            Req->UserVa = (ULONGLONG)(ULONG_PTR)ExistingVa;
            Req->MappedSize = Alloc.Size;
            return STATUS_SUCCESS;
        }

        KeReleaseMutex(&Hw->BoLock, FALSE);
        Ps4HwUnmapBoMapping(Mdl, MappedVa, NULL);
        Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
        return STATUS_ACCESS_DENIED;
    }

    ObReferenceObject(CurrentProcess);
    Entry->UserMdl = Mdl;
    Entry->UserVa = MappedVa;
    Entry->UserMapProcess = CurrentProcess;
    KeReleaseMutex(&Hw->BoLock, FALSE);

    Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);

    Req->UserVa = (ULONGLONG)(ULONG_PTR)MappedVa;
    Req->MappedSize = Alloc.Size;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4HwHandleBoUnmap(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ const PS4GPU_ESCAPE_BO_UNMAP *Req)
{
    PPS4_HW_BO_ENTRY Entry;
    PMDL MdlToFree = NULL;
    PVOID VaToUnmap = NULL;
    PEPROCESS MapProcess = NULL;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;

    if (!Hw->Initialized || !Hw->Gmc.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (Req->BoHandle == 0)
        return STATUS_INVALID_HANDLE;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    if (Hw->Stopping)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }
    Entry = Ps4HwFindBoLocked(Hw, Req->BoHandle);
    if (Entry == NULL || Entry->DestroyPending)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_INVALID_HANDLE;
    }

    if (!Ps4HwOwnerMatches(Entry->OwnerPid, Entry->OwnerDevice, OwnerPid, OwnerDevice))
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_ACCESS_DENIED;
    }

    if (Entry->UserVa != NULL || Entry->UserMdl != NULL || Entry->UserMapProcess != NULL)
    {
        MdlToFree = Entry->UserMdl;
        VaToUnmap = Entry->UserVa;
        MapProcess = Entry->UserMapProcess;
        Entry->UserMdl = NULL;
        Entry->UserVa = NULL;
        Entry->UserMapProcess = NULL;
        Entry->RefCount++;
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);

    if (MdlToFree != NULL || VaToUnmap != NULL || MapProcess != NULL)
    {
        Ps4HwUnmapBoMapping(MdlToFree, VaToUnmap, MapProcess);
        Ps4HwReleaseBo(Hw, Req->BoHandle, PS4_HW_RING_NONE, 0ULL);
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4HwCopyBoBytes(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ ULONG BoHandle,
    _In_ BOOLEAN IsWrite,
    _In_ ULONGLONG Offset,
    _In_ ULONG Length,
    _Inout_updates_bytes_(Length) PUCHAR UserBuffer)
{
    PS4_GPU_ALLOC Alloc;
    PUCHAR BoPtr;
    NTSTATUS Status;

    if (!Hw->Initialized || !Hw->Gmc.Initialized)
        return STATUS_DEVICE_NOT_READY;

    Status = Ps4HwAcquireBo(Hw, BoHandle, OwnerPid, OwnerDevice, &Alloc);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Alloc.CpuVa == NULL)
    {
        Status = STATUS_ACCESS_DENIED;
        goto Release;
    }

    if (Offset > Alloc.Size || (ULONGLONG)Length > Alloc.Size - Offset)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Release;
    }

    BoPtr = (PUCHAR)Alloc.CpuVa + (SIZE_T)Offset;
    if (IsWrite)
    {
        RtlCopyMemory(BoPtr, UserBuffer, Length);
        if (Alloc.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
            Ps4Gmc7FlushHdp(&Hw->Gmc);
    }
    else
    {
        if (Alloc.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
            Ps4Gmc7FlushHdp(&Hw->Gmc);
        RtlCopyMemory(UserBuffer, BoPtr, Length);
    }
    Status = STATUS_SUCCESS;

Release:
    Ps4HwReleaseBo(Hw, BoHandle, PS4_HW_RING_NONE, 0ULL);
    return Status;
}

static NTSTATUS
Ps4HwHandleBoRw(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_BO_RW Req)
{
    if (Req->Length == 0 || Req->Length > sizeof(Req->Data))
        return STATUS_INVALID_PARAMETER;

    return Ps4HwCopyBoBytes(Hw,
                            OwnerDevice,
                            OwnerPid,
                            Req->BoHandle,
                            Req->IsWrite != 0,
                            Req->Offset,
                            Req->Length,
                            Req->Data);
}

static NTSTATUS
Ps4HwHandleBoRwLarge(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_BO_RW_LARGE Req)
{
    if (Req->Length == 0 || Req->Length > PS4GPU_BO_RW_LARGE_MAX_BYTES)
        return STATUS_INVALID_PARAMETER;

    return Ps4HwCopyBoBytes(Hw,
                            OwnerDevice,
                            OwnerPid,
                            Req->BoHandle,
                            Req->IsWrite != 0,
                            Req->Offset,
                            Req->Length,
                            Req->Data);
}

static NTSTATUS
Ps4HwHandleVmCreate(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_VM_CREATE Req)
{
    ULONG VmId = 0;
    NTSTATUS Status;

    Req->VmId = 0;
    Req->Reserved0 = 0;

    if (!Hw->Initialized || !Hw->Gmc.Initialized || !Hw->Gmc.GartReady)
        return STATUS_DEVICE_NOT_READY;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4Gmc7VmCreate(&Hw->Gmc, &VmId);
    if (NT_SUCCESS(Status))
    {
        Hw->Gmc.Vms[VmId].OwnerPid = OwnerPid;
        Hw->Gmc.Vms[VmId].OwnerDevice = OwnerDevice;
        Hw->Gmc.Vms[VmId].InFlightSubmits = 0;
        Hw->Gmc.Vms[VmId].LastGfxFence = 0;
        Hw->Gmc.Vms[VmId].LastComputeFence = 0;
        Hw->Gmc.Vms[VmId].LastSdmaFence = 0;
        Req->VmId = VmId;
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);

    return Status;
}

static NTSTATUS
Ps4HwHandleVmDestroy(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ const PS4GPU_ESCAPE_VM_DESTROY *Req)
{
    return Ps4HwDestroyVmInternal(Hw, Req->VmId, OwnerPid, OwnerDevice, FALSE);
}

static NTSTATUS
Ps4HwHandleVmMap(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ const PS4GPU_ESCAPE_VM_MAP *Req)
{
    PPS4_GPU_VM Vm;
    PPS4_HW_BO_ENTRY Entry;
    NTSTATUS Status;

    if (!Hw->Initialized || !Hw->Gmc.Initialized || !Hw->Gmc.GartReady)
        return STATUS_DEVICE_NOT_READY;

    if (Req->VmId == 0 || Req->VmId >= PS4_GMC7_MAX_VMIDS)
        return STATUS_INVALID_PARAMETER;

    if ((Req->GpuVa & (PAGE_SIZE - 1ULL)) != 0 ||
        Req->Size == 0 ||
        (Req->Size & (PAGE_SIZE - 1ULL)) != 0 ||
        Req->GpuVa + Req->Size < Req->GpuVa)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if ((Req->Flags & PS4GPU_VM_FLAG_UNMAP) == 0)
    {
        if (Req->BoHandle == 0)
            return STATUS_INVALID_HANDLE;
        if ((Req->BoOffset & (PAGE_SIZE - 1ULL)) != 0)
            return STATUS_INVALID_PARAMETER;
    }

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    Vm = &Hw->Gmc.Vms[Req->VmId];
    if (!Vm->Active || Vm->RootQuarantined)
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else if (!Ps4HwOwnerMatches(Vm->OwnerPid, Vm->OwnerDevice, OwnerPid, OwnerDevice))
    {
        Status = STATUS_ACCESS_DENIED;
    }
    else if (Vm->MutationPending)
    {
        Status = STATUS_DEVICE_BUSY;
    }
    else
    {
        Vm->MutationPending = TRUE;
        Status = Ps4HwWaitVmIdleLocked(Hw, Vm);
        Vm->MutationPending = FALSE;
        if (!NT_SUCCESS(Status))
            goto Exit;
        if (!Ps4HwOwnerMatches(Vm->OwnerPid, Vm->OwnerDevice, OwnerPid, OwnerDevice))
        {
            Status = STATUS_ACCESS_DENIED;
            goto Exit;
        }

        if ((Req->Flags & PS4GPU_VM_FLAG_UNMAP) != 0)
        {
            Status = Ps4Gmc7VmUnmap(&Hw->Gmc, Req->VmId, Req->GpuVa, Req->Size);
            goto Exit;
        }

        Entry = Ps4HwFindBoLocked(Hw, Req->BoHandle);
        if (Entry == NULL || Entry->DestroyPending)
        {
            Status = STATUS_INVALID_HANDLE;
        }
        else if (!Ps4HwOwnerMatches(Entry->OwnerPid, Entry->OwnerDevice, OwnerPid, OwnerDevice))
        {
            Status = STATUS_ACCESS_DENIED;
        }
        else if (Req->BoOffset > Entry->Alloc.Size ||
                 Req->Size > Entry->Alloc.Size - Req->BoOffset)
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        else
        {
            Status = Ps4Gmc7VmMap(&Hw->Gmc,
                                  Req->VmId,
                                  Req->GpuVa,
                                  &Entry->Alloc,
                                  Req->BoOffset,
                                  Req->Size,
                                  Req->Flags);
            if (NT_SUCCESS(Status) || Vm->RootQuarantined)
                Entry->MappedVmMask |= 1UL << Req->VmId;
        }
    }
Exit:
    KeReleaseMutex(&Hw->BoLock, FALSE);

    return Status;
}

static NTSTATUS
Ps4HwHandleCsSubmit(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_CS_SUBMIT Req)
{
    PPS4_GPU_VM Vm;
    NTSTATUS Status;

    Req->Fence = 0;

    if (!Hw->Initialized || !Hw->Gmc.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (Req->IbDwords == 0 || Req->IbDwords > PS4_HW_MAX_IB_DWORDS)
        return STATUS_INVALID_PARAMETER;

    /* Never allow user-mode command submission against kernel VMID 0 */
    if (Req->VmId == 0)
        return STATUS_ACCESS_DENIED;

    if (Req->VmId >= PS4_GMC7_MAX_VMIDS)
        return STATUS_INVALID_PARAMETER;

    if (Req->IbGpuAddr == 0 || (Req->IbGpuAddr & 3ULL) != 0)
        return STATUS_INVALID_PARAMETER;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    Vm = &Hw->Gmc.Vms[Req->VmId];
    if (!Vm->Active || Vm->RootQuarantined)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_INVALID_HANDLE;
    }
    if (!Ps4HwOwnerMatches(Vm->OwnerPid, Vm->OwnerDevice, OwnerPid, OwnerDevice))
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_ACCESS_DENIED;
    }
    if (Vm->MutationPending)
    {
        KeReleaseMutex(&Hw->BoLock, FALSE);
        return STATUS_DEVICE_BUSY;
    }
    Vm->InFlightSubmits++;
    KeReleaseMutex(&Hw->BoLock, FALSE);

    switch (Req->Ring)
    {
        case PS4GPU_RING_GFX:
            if (!Hw->Gfx.Initialized || !Hw->Gfx.GfxRing.Ready)
            {
                Status = STATUS_DEVICE_NOT_READY;
                break;
            }
            Ps4Gfx3dInvalidateState(&Hw->Gfx3d);
            Status = Ps4Gfx7SubmitIb(&Hw->Gfx,
                                     FALSE,
                                     Req->IbGpuAddr,
                                     Req->IbDwords,
                                     Req->VmId,
                                     &Req->Fence);
            break;

        case PS4GPU_RING_COMPUTE:
            if (!Hw->Gfx.Initialized || !Hw->Gfx.ComputeRing.Ready)
            {
                Status = STATUS_DEVICE_NOT_READY;
                break;
            }
            Status = Ps4Gfx7SubmitIb(&Hw->Gfx,
                                     TRUE,
                                     Req->IbGpuAddr,
                                     Req->IbDwords,
                                     Req->VmId,
                                     &Req->Fence);
            break;

        case PS4GPU_RING_SDMA0:
            if (!Hw->Sdma.Initialized || !Hw->Sdma.Engine[0].Ready)
            {
                Status = STATUS_DEVICE_NOT_READY;
                break;
            }
            Status = Ps4SdmaSubmitIb(&Hw->Sdma,
                                     Req->IbGpuAddr,
                                     Req->IbDwords,
                                     Req->VmId,
                                     &Req->Fence);
            break;

        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    if (NT_SUCCESS(Status) && Req->Fence != 0ULL)
    {
        if (Req->Ring == PS4GPU_RING_GFX)
            Ps4HwRecordFenceMax(&Vm->LastGfxFence, Req->Fence);
        else if (Req->Ring == PS4GPU_RING_COMPUTE)
            Ps4HwRecordFenceMax(&Vm->LastComputeFence, Req->Fence);
        else if (Req->Ring == PS4GPU_RING_SDMA0)
            Ps4HwRecordFenceMax(&Vm->LastSdmaFence, Req->Fence);
    }
    if (Vm->InFlightSubmits > 0)
        Vm->InFlightSubmits--;
    KeReleaseMutex(&Hw->BoLock, FALSE);

    return Status;
}

static NTSTATUS
Ps4HwHandleWaitFence(
    _Inout_ PPS4_HW_STATE Hw,
    _Inout_ PPS4GPU_ESCAPE_WAIT_FENCE Req)
{
    ULONG TimeoutMs;
    NTSTATUS Status;

    Req->CompletedFence = 0;

    if (!Hw->Initialized || !Hw->Gmc.Initialized)
        return STATUS_DEVICE_NOT_READY;

    TimeoutMs = (Req->TimeoutMs > PS4_HW_MAX_WAIT_TIMEOUT_MS)
                    ? PS4_HW_MAX_WAIT_TIMEOUT_MS
                    : Req->TimeoutMs;

    switch (Req->Ring)
    {
        case PS4GPU_RING_GFX:
            if (!Hw->Gfx.Initialized || !Hw->Gfx.GfxRing.Ready)
                return STATUS_DEVICE_NOT_READY;
            Status = Ps4Gfx7WaitFence(&Hw->Gfx, FALSE, Req->Fence, TimeoutMs);
            Req->CompletedFence = Ps4Gfx7QueryCompletedFence(&Hw->Gfx, FALSE);
            return Status;

        case PS4GPU_RING_COMPUTE:
            if (!Hw->Gfx.Initialized || !Hw->Gfx.ComputeRing.Ready)
                return STATUS_DEVICE_NOT_READY;
            Status = Ps4Gfx7WaitFence(&Hw->Gfx, TRUE, Req->Fence, TimeoutMs);
            Req->CompletedFence = Ps4Gfx7QueryCompletedFence(&Hw->Gfx, TRUE);
            return Status;

        case PS4GPU_RING_SDMA0:
            if (!Hw->Sdma.Initialized || !Hw->Sdma.Engine[0].Ready)
                return STATUS_DEVICE_NOT_READY;
            Status = Ps4SdmaWaitFence(&Hw->Sdma, Req->Fence, TimeoutMs);
            Req->CompletedFence = Ps4SdmaQueryCompletedFence(&Hw->Sdma);
            return Status;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

static NTSTATUS
Ps4HwHandleRunSelfTest(
    _Inout_ PPS4_HW_STATE Hw,
    _Inout_ PS4GPU_ESCAPE_RUN_SELFTEST * Req)
{
    Req->SdmaStatus = STATUS_DEVICE_NOT_READY;
    Req->GfxStatus = STATUS_DEVICE_NOT_READY;
    Req->SdmaDurationUs = 0;
    Req->GfxDurationUs = 0;
    Req->SdmaVerifyWord = 0;
    Req->GfxSentinel = 0;
    Req->SdmaFence = 0;
    Req->GfxFence = 0;

    if (!Hw->Initialized || !Hw->Gmc.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (Hw->Sdma.Initialized && Hw->Sdma.Engine[0].Ready)
    {
        Req->SdmaStatus = Ps4SdmaSelfTest(&Hw->Sdma);
        Hw->Sdma.SelfTestStatus = Req->SdmaStatus;
        Req->SdmaDurationUs = Hw->Sdma.SelfTestDurationUs;
        Req->SdmaVerifyWord = Hw->Sdma.SelfTestVerifyWord;
        Req->SdmaFence = Hw->Sdma.SelfTestFence;
    }
    else if (!NT_SUCCESS(Hw->Sdma.SelfTestStatus))
    {
        Req->SdmaStatus = Hw->Sdma.SelfTestStatus;
    }

    if (Hw->Gfx.Initialized && Hw->Gfx.GfxRing.Ready)
    {
        Req->GfxStatus = Ps4Gfx7SelfTest(&Hw->Gfx);
        Hw->Gfx.SelfTestStatus = Req->GfxStatus;
        Req->GfxDurationUs = Hw->Gfx.SelfTestDurationUs;
        Req->GfxSentinel = Hw->Gfx.SelfTestSentinel;
        Req->GfxFence = Hw->Gfx.SelfTestFence;
    }
    else if (!NT_SUCCESS(Hw->Gfx.SelfTestStatus))
    {
        Req->GfxStatus = Hw->Gfx.SelfTestStatus;
    }

    if (!NT_SUCCESS(Req->SdmaStatus))
        return Req->SdmaStatus;
    if (!NT_SUCCESS(Req->GfxStatus))
        return Req->GfxStatus;

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4HwHandleQueryStats(
    _Inout_ PPS4_HW_STATE Hw,
    _Inout_ PPS4GPU_ESCAPE_QUERY_STATS Req)
{
    RtlZeroMemory((PUCHAR)Req + sizeof(Req->Header),
                  sizeof(*Req) - sizeof(Req->Header));

    Req->IhReady = Hw->Ih.Initialized ? 1UL : 0UL;
    Req->IhActive = (Hw->Ih.Initialized && Hw->Ih.Enabled) ? 1UL : 0UL;
    Req->IrqTotalCount = (ULONGLONG)InterlockedCompareExchange64(&Hw->Ih.IrqTotalCount, 0, 0);
    Req->IrqGfxEopCount = (ULONGLONG)InterlockedCompareExchange64(&Hw->Ih.IrqGfxEopCount, 0, 0);
    Req->IrqComputeEopCount = (ULONGLONG)InterlockedCompareExchange64(&Hw->Ih.IrqComputeEopCount, 0, 0);
    Req->IrqSdmaCount = (ULONGLONG)InterlockedCompareExchange64(&Hw->Ih.IrqSdmaCount, 0, 0);
    Req->IrqVblankCount = (ULONGLONG)InterlockedCompareExchange64(&Hw->Ih.IrqVblankCount, 0, 0);
    Req->IrqVmFaultCount = (ULONGLONG)InterlockedCompareExchange64(&Hw->Ih.IrqVmFaultCount, 0, 0);
    Req->LastVmFaultAddr = Hw->Ih.LastVmFaultAddr;
    Req->LastVmFaultStatus = Hw->Ih.LastVmFaultStatus;

    Req->Hw2dEnabled = (Hw->Engine2d.Initialized && Hw->Engine2d.Enabled) ? 1UL : 0UL;
    Req->Hw2dFallbackDisabled = Hw->Engine2d.FallbackDisabled ? 1UL : 0UL;
    Req->Hw2dPresentCalls = (ULONGLONG)InterlockedCompareExchange64(&Hw->Engine2d.PresentCalls, 0, 0);
    Req->Hw2dPresentRects = (ULONGLONG)InterlockedCompareExchange64(&Hw->Engine2d.PresentRects, 0, 0);
    Req->Hw2dBlitOps = (ULONGLONG)InterlockedCompareExchange64(&Hw->Engine2d.BlitOps, 0, 0);
    Req->Hw2dFillOps = (ULONGLONG)InterlockedCompareExchange64(&Hw->Engine2d.FillOps, 0, 0);
    Req->Hw2dBytesTransferred = (ULONGLONG)InterlockedCompareExchange64(&Hw->Engine2d.BytesTransferred, 0, 0);
    Req->Hw2dCpuFallbacks = (ULONGLONG)InterlockedCompareExchange64(&Hw->Engine2d.CpuFallbacks, 0, 0);

    Req->Gfx3dReady = Hw->Gfx3d.Initialized ? 1UL : 0UL;
    Req->Gfx3dTestStatus = Hw->Gfx3d.RenderTestStatus;
    Req->ComputeTestStatus = Hw->Gfx3d.ComputeTestStatus;
    Req->Gfx3dDrawCount = (ULONGLONG)InterlockedCompareExchange64(&Hw->Gfx3d.DrawCount, 0, 0);
    Req->Gfx3dClearCount = (ULONGLONG)InterlockedCompareExchange64(&Hw->Gfx3d.ClearCount, 0, 0);
    Req->Gfx3dComputeCount = (ULONGLONG)InterlockedCompareExchange64(&Hw->Gfx3d.ComputeCount, 0, 0);
    Req->Gfx3dTestCornerPixel = Hw->Gfx3d.TestCornerPixel;
    Req->Gfx3dTestCenterPixel = Hw->Gfx3d.TestCenterPixel;

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4HwHandleQueryActivity(
    _In_ const PS4_HW_STATE *Hw,
    _Inout_ PPS4GPU_ESCAPE_QUERY_ACTIVITY Req)
{
    ULONG Instance;
    BOOLEAN Busy;

    Req->ValidMask = 0;
    Req->BusyMask = 0;
    if (!Hw->Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (Ps4Gfx7ReadBusy(&Hw->Gfx, &Busy))
    {
        Req->ValidMask |= PS4GPU_ACTIVITY_GFX_COMPLEX;
        if (Busy)
            Req->BusyMask |= PS4GPU_ACTIVITY_GFX_COMPLEX;
    }

    for (Instance = 0; Instance < RTL_NUMBER_OF(Hw->Sdma.Engine); Instance++)
    {
        if (Ps4SdmaReadBusy(&Hw->Sdma, Instance, &Busy))
        {
            ULONG Mask = PS4GPU_ACTIVITY_SDMA0 << Instance;

            Req->ValidMask |= Mask;
            if (Busy)
                Req->BusyMask |= Mask;
        }
    }

    return Req->ValidMask != 0 ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

static NTSTATUS
Ps4HwHandleBlt2d(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_BLT_2D Req)
{
    PS4_GPU_ALLOC DstAlloc;
    PS4_GPU_ALLOC SrcAlloc;
    ULONGLONG DstGfxFence = 0ULL;
    ULONGLONG SrcGfxFence = 0ULL;
    ULONGLONG MaxGfxFence = 0ULL;
    ULONGLONG WaitMemGpuAddr = 0ULL;
    ULONG WaitMemRef = 0UL;
    BOOLEAN HasSrc = FALSE;
    NTSTATUS Status;

    Req->Fence = 0;
    RtlZeroMemory(&DstAlloc, sizeof(DstAlloc));
    RtlZeroMemory(&SrcAlloc, sizeof(SrcAlloc));

    if (!Hw->Initialized || !Hw->Engine2d.Initialized ||
        !Hw->Engine2d.Enabled || Hw->Engine2d.FallbackDisabled)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (Req->BltOp != PS4GPU_BLT_OP_COPY_LINEAR &&
        Req->BltOp != PS4GPU_BLT_OP_COPY_2D &&
        Req->BltOp != PS4GPU_BLT_OP_FILL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = Ps4HwAcquireBoEx(Hw, Req->DstBoHandle, OwnerPid, OwnerDevice, &DstAlloc, &DstGfxFence);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Req->BltOp != PS4GPU_BLT_OP_FILL)
    {
        Status = Ps4HwAcquireBoEx(Hw, Req->SrcBoHandle, OwnerPid, OwnerDevice, &SrcAlloc, &SrcGfxFence);
        if (!NT_SUCCESS(Status))
        {
            Ps4HwReleaseBo(Hw, Req->DstBoHandle, PS4_HW_RING_NONE, 0ULL);
            return Status;
        }
        HasSrc = TRUE;
    }

    if (Req->BltOp == PS4GPU_BLT_OP_COPY_LINEAR || Req->BltOp == PS4GPU_BLT_OP_FILL)
    {
        if (Req->Width == 0 || (ULONGLONG)Req->Width > DstAlloc.Size ||
            (Req->BltOp == PS4GPU_BLT_OP_COPY_LINEAR && (ULONGLONG)Req->Width > SrcAlloc.Size))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }
    }
    else
    {
        ULONGLONG DstRight;
        ULONGLONG DstBottom;
        ULONGLONG SrcRight;
        ULONGLONG SrcBottom;

        if (Req->Width == 0 || Req->Height == 0 ||
            Req->Width > PS4_HW_MAX_SURFACE_DIM ||
            Req->Height > PS4_HW_MAX_SURFACE_DIM)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }

        if (Req->BytesPerPixel != 1UL && Req->BytesPerPixel != 2UL && Req->BytesPerPixel != 4UL)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }

        DstRight = (ULONGLONG)Req->DstX + (ULONGLONG)Req->Width;
        DstBottom = (ULONGLONG)Req->DstY + (ULONGLONG)Req->Height;
        SrcRight = (ULONGLONG)Req->SrcX + (ULONGLONG)Req->Width;
        SrcBottom = (ULONGLONG)Req->SrcY + (ULONGLONG)Req->Height;

        if (DstRight > PS4_HW_MAX_SURFACE_DIM || DstBottom > PS4_HW_MAX_SURFACE_DIM ||
            SrcRight > PS4_HW_MAX_SURFACE_DIM || SrcBottom > PS4_HW_MAX_SURFACE_DIM)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }

        if ((ULONGLONG)Req->DstPitchBytes < DstRight * (ULONGLONG)Req->BytesPerPixel ||
            (ULONGLONG)Req->SrcPitchBytes < SrcRight * (ULONGLONG)Req->BytesPerPixel)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }

        if (DstBottom * (ULONGLONG)Req->DstPitchBytes > DstAlloc.Size ||
            SrcBottom * (ULONGLONG)Req->SrcPitchBytes > SrcAlloc.Size)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }
    }

    MaxGfxFence = (DstGfxFence >= SrcGfxFence) ? DstGfxFence : SrcGfxFence;
    Status = Ps4HwPrepareWaitGfxForSdma(Hw, MaxGfxFence, &WaitMemGpuAddr, &WaitMemRef);
    if (!NT_SUCCESS(Status))
        goto Release;

    Status = Ps4_2dExecuteBltEx(&Hw->Engine2d,
                                Req->BltOp,
                                DstAlloc.GpuMcAddr,
                                DstAlloc.Size,
                                SrcAlloc.GpuMcAddr,
                                SrcAlloc.Size,
                                Req->FillColor32,
                                Req->DstPitchBytes,
                                Req->SrcPitchBytes,
                                Req->DstX,
                                Req->DstY,
                                Req->SrcX,
                                Req->SrcY,
                                Req->Width,
                                Req->Height,
                                Req->BytesPerPixel,
                                Req->WaitIdle != 0,
                                WaitMemGpuAddr,
                                WaitMemRef,
                                &Req->Fence);

Release:
    if (HasSrc)
        Ps4HwReleaseBo(Hw, Req->SrcBoHandle, PS4_HW_RING_SDMA, Req->Fence);
    Ps4HwReleaseBo(Hw, Req->DstBoHandle, PS4_HW_RING_SDMA, Req->Fence);
    return Status;
}

static NTSTATUS
Ps4HwHandleGfx3dClear(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_CLEAR Req)
{
    PS4_GPU_ALLOC TargetAlloc;
    ULONGLONG TargetGfxFence = 0ULL;
    ULONGLONG TargetSdmaFence = 0ULL;
    ULONGLONG WaitMemGpuAddr = 0ULL;
    ULONG WaitMemRef = 0UL;
    ULONGLONG RequiredBytes;
    PS4_HW_RING_TYPE RingUsed = PS4_HW_RING_NONE;
    NTSTATUS Status;

    Req->Fence = 0;

    if (!Hw->Initialized || !Hw->Gfx3d.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (Req->Width == 0 || Req->Height == 0 ||
        Req->Width > PS4_HW_MAX_SURFACE_DIM ||
        Req->Height > PS4_HW_MAX_SURFACE_DIM ||
        Req->PitchPixels < Req->Width ||
        Req->PitchPixels > PS4_HW_MAX_SURFACE_DIM)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = Ps4HwAcquireBoFences(Hw,
                                  Req->TargetBoHandle,
                                  OwnerPid,
                                  OwnerDevice,
                                  &TargetAlloc,
                                  &TargetGfxFence,
                                  &TargetSdmaFence);
    if (!NT_SUCCESS(Status))
        return Status;

    RequiredBytes = (ULONGLONG)Req->PitchPixels * (ULONGLONG)Req->Height * 4ULL;
    if (RequiredBytes > TargetAlloc.Size)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Release;
    }

    RingUsed = (Hw->Gfx.GfxRing.Ready &&
                (TargetAlloc.GpuMcAddr & 0xFFULL) == 0 &&
                (Req->PitchPixels & 7UL) == 0)
                   ? PS4_HW_RING_GFX
                   : PS4_HW_RING_SDMA;

    if (RingUsed == PS4_HW_RING_GFX)
    {
        Status = Ps4HwPrepareWaitSdmaForGfx(Hw, TargetSdmaFence, &WaitMemGpuAddr, &WaitMemRef);
        if (!NT_SUCCESS(Status))
            goto Release;
    }
    else if (TargetGfxFence != 0ULL && Hw->Gfx.Initialized && Hw->Gfx.GfxRing.Ready &&
             Ps4Gfx7QueryCompletedFence(&Hw->Gfx, FALSE) < TargetGfxFence)
    {
        Status = Ps4Gfx7WaitFence(&Hw->Gfx, FALSE, TargetGfxFence, 2000UL);
        if (!NT_SUCCESS(Status))
            goto Release;
    }

    Status = Ps4Gfx3dClearEx(&Hw->Gfx3d,
                             TargetAlloc.GpuMcAddr,
                             Req->Width,
                             Req->Height,
                             Req->PitchPixels,
                             Req->ArgbColor,
                             Req->WaitIdle != 0,
                             WaitMemGpuAddr,
                             WaitMemRef,
                             &Req->Fence);

Release:
    Ps4HwReleaseBo(Hw, Req->TargetBoHandle, RingUsed, Req->Fence);
    return Status;
}

static NTSTATUS
Ps4HwHandleGfx3dDraw(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_DRAW Req)
{
    PS4_GPU_ALLOC TargetAlloc;
    PS4_GPU_ALLOC TexAlloc;
    PS4_GFX3D_DRAW_PARAMS Params;
    ULONGLONG TargetSdmaFence = 0ULL;
    ULONGLONG TexSdmaFence = 0ULL;
    ULONGLONG MaxSdmaFence = 0ULL;
    ULONGLONG WaitMemGpuAddr = 0ULL;
    ULONG WaitMemRef = 0UL;
    BOOLEAN HasTex = FALSE;
    ULONGLONG RequiredBytes;
    NTSTATUS Status;

    Req->Fence = 0;
    Req->DurationUs = 0;
    RtlZeroMemory(&TexAlloc, sizeof(TexAlloc));

    if (!Hw->Initialized || !Hw->Gfx3d.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (Req->Width == 0 || Req->Height == 0 ||
        Req->Width > PS4_HW_MAX_SURFACE_DIM ||
        Req->Height > PS4_HW_MAX_SURFACE_DIM ||
        Req->PitchPixels < Req->Width ||
        Req->PitchPixels > PS4_HW_MAX_SURFACE_DIM)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Req->VertexCount < 3UL || Req->VertexCount > PS4GPU_GFX3D_MAX_VERTICES)
        return STATUS_INVALID_PARAMETER;

    Status = Ps4HwAcquireBoFences(Hw,
                                  Req->TargetBoHandle,
                                  OwnerPid,
                                  OwnerDevice,
                                  &TargetAlloc,
                                  NULL,
                                  &TargetSdmaFence);
    if (!NT_SUCCESS(Status))
        return Status;

    RequiredBytes = (ULONGLONG)Req->PitchPixels * (ULONGLONG)Req->Height * 4ULL;
    if (RequiredBytes > TargetAlloc.Size)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Release;
    }

    if ((Req->Flags & PS4GPU_DRAW_FLAG_TEXTURED) != 0 || Req->TextureBoHandle != 0)
    {
        if (Req->TextureBoHandle == 0)
        {
            Status = STATUS_INVALID_HANDLE;
            goto Release;
        }

        if (Req->TextureWidth == 0 || Req->TextureHeight == 0 ||
            Req->TextureWidth > PS4_HW_MAX_SURFACE_DIM ||
            Req->TextureHeight > PS4_HW_MAX_SURFACE_DIM ||
            Req->TexturePitchPixels < Req->TextureWidth ||
            Req->TexturePitchPixels > PS4_HW_MAX_SURFACE_DIM)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }

        Status = Ps4HwAcquireBoFences(Hw,
                                      Req->TextureBoHandle,
                                      OwnerPid,
                                      OwnerDevice,
                                      &TexAlloc,
                                      NULL,
                                      &TexSdmaFence);
        if (!NT_SUCCESS(Status))
            goto Release;
        HasTex = TRUE;

        RequiredBytes = (ULONGLONG)Req->TexturePitchPixels * (ULONGLONG)Req->TextureHeight * 4ULL;
        if (RequiredBytes > TexAlloc.Size)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }
    }

    MaxSdmaFence = (TargetSdmaFence >= TexSdmaFence) ? TargetSdmaFence : TexSdmaFence;
    Status = Ps4HwPrepareWaitSdmaForGfx(Hw, MaxSdmaFence, &WaitMemGpuAddr, &WaitMemRef);
    if (!NT_SUCCESS(Status))
        goto Release;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.TargetMcAddr = TargetAlloc.GpuMcAddr;
    Params.Width = Req->Width;
    Params.Height = Req->Height;
    Params.PitchPixels = Req->PitchPixels;
    Params.TextureMcAddr = TexAlloc.GpuMcAddr;
    Params.TextureWidth = Req->TextureWidth;
    Params.TextureHeight = Req->TextureHeight;
    Params.TexturePitchPixels = Req->TexturePitchPixels;
    Params.InlineVertices = Req->Vertices;
    Params.VertexCount = Req->VertexCount;
    Params.ClearColorArgb = Req->ClearColorArgb;
    Params.Flags = Req->Flags;
    Params.WaitMemGpuAddr = WaitMemGpuAddr;
    Params.WaitMemRef = WaitMemRef;

    Status = Ps4Gfx3dDrawEx2(&Hw->Gfx3d, &Params, &Req->Fence, &Req->DurationUs);

Release:
    if (HasTex)
        Ps4HwReleaseBo(Hw, Req->TextureBoHandle, PS4_HW_RING_GFX, Req->Fence);
    Ps4HwReleaseBo(Hw, Req->TargetBoHandle, PS4_HW_RING_GFX, Req->Fence);
    return Status;
}

static NTSTATUS
Ps4HwHandleGfx3dDrawBoCommon(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ ULONG TargetBoHandle,
    _In_ ULONG TargetWidth,
    _In_ ULONG TargetHeight,
    _In_ ULONG TargetPitchPixels,
    _In_ ULONG TextureBoHandle,
    _In_ ULONG TextureWidth,
    _In_ ULONG TextureHeight,
    _In_ ULONG TexturePitchPixels,
    _In_ ULONG VertexBoHandle,
    _In_ ULONG VertexCount,
    _In_ ULONGLONG VertexBoOffset,
    _In_ ULONG ClearColorArgb,
    _In_ ULONG Flags,
    _In_reads_opt_(16) const float *MvpMatrix16,
    _In_ BOOLEAN IsEx2,
    _In_ LONG ViewportX,
    _In_ LONG ViewportY,
    _In_ ULONG ViewportWidth,
    _In_ ULONG ViewportHeight,
    _In_ ULONG ScissorX,
    _In_ ULONG ScissorY,
    _In_ ULONG ScissorWidth,
    _In_ ULONG ScissorHeight,
    _In_ ULONG ColorMask,
    _Out_ PULONGLONG OutFence,
    _Out_ PULONG OutDurationUs)
{
    PS4_GPU_ALLOC TargetAlloc;
    PS4_GPU_ALLOC TexAlloc;
    PS4_GPU_ALLOC VertexAlloc;
    PS4_GFX3D_DRAW_PARAMS Params;
    ULONGLONG TargetSdmaFence = 0ULL;
    ULONGLONG TexSdmaFence = 0ULL;
    ULONGLONG VertexSdmaFence = 0ULL;
    ULONGLONG MaxSdmaFence = 0ULL;
    ULONGLONG WaitMemGpuAddr = 0ULL;
    ULONG WaitMemRef = 0UL;
    BOOLEAN HasTex = FALSE;
    BOOLEAN HasVertex = FALSE;
    BOOLEAN ClearOnly;
    ULONGLONG RequiredBytes;
    ULONGLONG VertexBytes;
    NTSTATUS Status;

    *OutFence = 0;
    *OutDurationUs = 0;
    RtlZeroMemory(&TexAlloc, sizeof(TexAlloc));
    RtlZeroMemory(&VertexAlloc, sizeof(VertexAlloc));

    if (!Hw->Initialized || !Hw->Gfx3d.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (TargetWidth == 0 || TargetHeight == 0 ||
        TargetWidth > PS4_HW_MAX_SURFACE_DIM ||
        TargetHeight > PS4_HW_MAX_SURFACE_DIM ||
        TargetPitchPixels < TargetWidth ||
        TargetPitchPixels > PS4_HW_MAX_SURFACE_DIM)
    {
        return STATUS_INVALID_PARAMETER;
    }

    ClearOnly = IsEx2 && ((Flags & PS4GPU_DRAW_FLAG_CLEAR_ONLY) != 0);

    if (!ClearOnly)
    {
        if (VertexCount < 3UL || VertexCount > PS4GPU_GFX3D_MAX_BO_VERTICES)
            return STATUS_INVALID_PARAMETER;

        if ((VertexBoOffset & 3ULL) != 0)
            return STATUS_INVALID_PARAMETER;
    }

    Status = Ps4HwAcquireBoFences(Hw,
                                  TargetBoHandle,
                                  OwnerPid,
                                  OwnerDevice,
                                  &TargetAlloc,
                                  NULL,
                                  &TargetSdmaFence);
    if (!NT_SUCCESS(Status))
        return Status;

    RequiredBytes = (ULONGLONG)TargetPitchPixels * (ULONGLONG)TargetHeight * 4ULL;
    if (RequiredBytes > TargetAlloc.Size)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Release;
    }

    if (!ClearOnly && ((Flags & PS4GPU_DRAW_FLAG_TEXTURED) != 0 || TextureBoHandle != 0))
    {
        if (TextureBoHandle == 0)
        {
            Status = STATUS_INVALID_HANDLE;
            goto Release;
        }

        if (TextureWidth == 0 || TextureHeight == 0 ||
            TextureWidth > PS4_HW_MAX_SURFACE_DIM ||
            TextureHeight > PS4_HW_MAX_SURFACE_DIM ||
            TexturePitchPixels < TextureWidth ||
            TexturePitchPixels > PS4_HW_MAX_SURFACE_DIM)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }

        Status = Ps4HwAcquireBoFences(Hw,
                                      TextureBoHandle,
                                      OwnerPid,
                                      OwnerDevice,
                                      &TexAlloc,
                                      NULL,
                                      &TexSdmaFence);
        if (!NT_SUCCESS(Status))
            goto Release;
        HasTex = TRUE;

        RequiredBytes = (ULONGLONG)TexturePitchPixels * (ULONGLONG)TextureHeight * 4ULL;
        if (RequiredBytes > TexAlloc.Size)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }
    }

    if (!ClearOnly)
    {
        Status = Ps4HwAcquireBoFences(Hw,
                                      VertexBoHandle,
                                      OwnerPid,
                                      OwnerDevice,
                                      &VertexAlloc,
                                      NULL,
                                      &VertexSdmaFence);
        if (!NT_SUCCESS(Status))
            goto Release;
        HasVertex = TRUE;

        VertexBytes = (ULONGLONG)VertexCount * (ULONGLONG)sizeof(PS4GPU_VERTEX);
        if (VertexBoOffset > VertexAlloc.Size ||
            VertexBytes > VertexAlloc.Size - VertexBoOffset)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }

        if (VertexAlloc.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
            Ps4Gmc7FlushHdp(&Hw->Gmc);
    }

    MaxSdmaFence = TargetSdmaFence;
    if (TexSdmaFence > MaxSdmaFence)
        MaxSdmaFence = TexSdmaFence;
    if (VertexSdmaFence > MaxSdmaFence)
        MaxSdmaFence = VertexSdmaFence;

    Status = Ps4HwPrepareWaitSdmaForGfx(Hw, MaxSdmaFence, &WaitMemGpuAddr, &WaitMemRef);
    if (!NT_SUCCESS(Status))
        goto Release;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.TargetMcAddr = TargetAlloc.GpuMcAddr;
    Params.Width = TargetWidth;
    Params.Height = TargetHeight;
    Params.PitchPixels = TargetPitchPixels;
    Params.TextureMcAddr = TexAlloc.GpuMcAddr;
    Params.TextureWidth = TextureWidth;
    Params.TextureHeight = TextureHeight;
    Params.TexturePitchPixels = TexturePitchPixels;
    Params.ExternalVertexMcAddr = HasVertex ? (VertexAlloc.GpuMcAddr + VertexBoOffset) : 0ULL;
    Params.VertexCount = ClearOnly ? 0UL : VertexCount;
    Params.ClearColorArgb = ClearColorArgb;
    Params.Flags = IsEx2
        ? Flags
        : (Flags & ~(PS4GPU_DRAW_FLAG_VIEWPORT |
                     PS4GPU_DRAW_FLAG_SCISSOR |
                     PS4GPU_DRAW_FLAG_COLOR_MASK |
                     PS4GPU_DRAW_FLAG_CLEAR_ONLY));
    Params.MvpMatrix16 = MvpMatrix16;
    Params.ViewportX = ViewportX;
    Params.ViewportY = ViewportY;
    Params.ViewportWidth = ViewportWidth;
    Params.ViewportHeight = ViewportHeight;
    Params.ScissorX = ScissorX;
    Params.ScissorY = ScissorY;
    Params.ScissorWidth = ScissorWidth;
    Params.ScissorHeight = ScissorHeight;
    Params.ColorMask = ColorMask;
    Params.WaitMemGpuAddr = WaitMemGpuAddr;
    Params.WaitMemRef = WaitMemRef;

    Status = Ps4Gfx3dDrawEx2(&Hw->Gfx3d, &Params, OutFence, OutDurationUs);

Release:
    if (HasVertex)
        Ps4HwReleaseBo(Hw, VertexBoHandle, PS4_HW_RING_GFX, *OutFence);
    if (HasTex)
        Ps4HwReleaseBo(Hw, TextureBoHandle, PS4_HW_RING_GFX, *OutFence);
    Ps4HwReleaseBo(Hw, TargetBoHandle, PS4_HW_RING_GFX, *OutFence);
    return Status;
}

static NTSTATUS
Ps4HwHandleGfx3dDrawBo(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_DRAW_BO Req)
{
    return Ps4HwHandleGfx3dDrawBoCommon(Hw,
                                        OwnerDevice,
                                        OwnerPid,
                                        Req->TargetBoHandle,
                                        Req->TargetWidth,
                                        Req->TargetHeight,
                                        Req->TargetPitchPixels,
                                        Req->TextureBoHandle,
                                        Req->TextureWidth,
                                        Req->TextureHeight,
                                        Req->TexturePitchPixels,
                                        Req->VertexBoHandle,
                                        Req->VertexCount,
                                        Req->VertexBoOffset,
                                        Req->ClearColorArgb,
                                        Req->Flags,
                                        NULL,
                                        FALSE,
                                        0L,
                                        0L,
                                        0UL,
                                        0UL,
                                        0UL,
                                        0UL,
                                        0UL,
                                        0UL,
                                        0UL,
                                        &Req->Fence,
                                        &Req->DurationUs);
}

static NTSTATUS
Ps4HwHandleGfx3dDrawBoEx(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_DRAW_BO_EX Req)
{
    return Ps4HwHandleGfx3dDrawBoCommon(Hw,
                                        OwnerDevice,
                                        OwnerPid,
                                        Req->TargetBoHandle,
                                        Req->TargetWidth,
                                        Req->TargetHeight,
                                        Req->TargetPitchPixels,
                                        Req->TextureBoHandle,
                                        Req->TextureWidth,
                                        Req->TextureHeight,
                                        Req->TexturePitchPixels,
                                        Req->VertexBoHandle,
                                        Req->VertexCount,
                                        Req->VertexBoOffset,
                                        Req->ClearColorArgb,
                                        Req->Flags,
                                        Req->Mvp,
                                        FALSE,
                                        0L,
                                        0L,
                                        0UL,
                                        0UL,
                                        0UL,
                                        0UL,
                                        0UL,
                                        0UL,
                                        0UL,
                                        &Req->Fence,
                                        &Req->DurationUs);
}

static NTSTATUS
Ps4HwHandleGfx3dDrawBoEx2(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2 Req)
{
    return Ps4HwHandleGfx3dDrawBoCommon(Hw,
                                        OwnerDevice,
                                        OwnerPid,
                                        Req->TargetBoHandle,
                                        Req->TargetWidth,
                                        Req->TargetHeight,
                                        Req->TargetPitchPixels,
                                        Req->TextureBoHandle,
                                        Req->TextureWidth,
                                        Req->TextureHeight,
                                        Req->TexturePitchPixels,
                                        Req->VertexBoHandle,
                                        Req->VertexCount,
                                        Req->VertexBoOffset,
                                        Req->ClearColorArgb,
                                        Req->Flags,
                                        Req->Mvp,
                                        TRUE,
                                        Req->ViewportX,
                                        Req->ViewportY,
                                        Req->ViewportWidth,
                                        Req->ViewportHeight,
                                        Req->ScissorX,
                                        Req->ScissorY,
                                        Req->ScissorWidth,
                                        Req->ScissorHeight,
                                        Req->ColorMask,
                                        &Req->Fence,
                                        &Req->DurationUs);
}

#define PS4_HW_MAX_PROG_BOS (PS4GPU_MRT_MAX_TARGETS + 5UL + PS4_3D_MAX_VBS + \
                             PS4_3D_MAX_VS_CBS + PS4_3D_MAX_PS_CBS + PS4_3D_MAX_PS_SRVS)

static NTSTATUS
Ps4HwProgResolveBo(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ ULONG BoHandle,
    _In_ ULONGLONG ByteOffset,
    _In_ ULONGLONG MinBytes,
    _In_ ULONGLONG AlignMask,
    _Inout_updates_(PS4_HW_MAX_PROG_BOS) PULONG AcquiredBos,
    _Inout_ PULONG AcquiredCount,
    _Inout_ PULONGLONG MaxSdmaFence,
    _Inout_ PBOOLEAN NeedHdpFlush,
    _Out_ PULONGLONG OutMcAddr)
{
    PS4_GPU_ALLOC Alloc;
    ULONGLONG SdmaFence = 0ULL;
    ULONGLONG Addr;
    NTSTATUS Status;

    *OutMcAddr = 0ULL;
    if (BoHandle == 0UL)
        return STATUS_SUCCESS;

    if (*AcquiredCount >= PS4_HW_MAX_PROG_BOS)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = Ps4HwAcquireBoFences(Hw,
                                  BoHandle,
                                  OwnerPid,
                                  OwnerDevice,
                                  &Alloc,
                                  NULL,
                                  &SdmaFence);
    if (!NT_SUCCESS(Status))
        return Status;

    AcquiredBos[*AcquiredCount] = BoHandle;
    (*AcquiredCount)++;

    if (SdmaFence > *MaxSdmaFence)
        *MaxSdmaFence = SdmaFence;
    if (Alloc.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
        *NeedHdpFlush = TRUE;

    if (ByteOffset > Alloc.Size || MinBytes > (Alloc.Size - ByteOffset))
        return STATUS_INVALID_PARAMETER;

    Addr = Alloc.GpuMcAddr + ByteOffset;
    if (AlignMask != 0ULL && (Addr & AlignMask) != 0ULL)
        return STATUS_INVALID_PARAMETER;

    *OutMcAddr = Addr;
    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4HwMrtTargetSpan(
    _In_ ULONG Format,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG PitchBytes,
    _In_ ULONG ColorWriteMask,
    _In_ ULONG BlendEnable,
    _Out_ PULONGLONG Span)
{
    if ((Format != PS4_3D_FMT_B8G8R8A8_UNORM && Format != PS4_3D_FMT_B8G8R8X8_UNORM) ||
        Width == 0UL || Width > PS4_HW_MAX_SURFACE_DIM ||
        Height == 0UL || Height > PS4_HW_MAX_SURFACE_DIM ||
        (PitchBytes & 31UL) != 0UL || PitchBytes < Width * 4UL ||
        PitchBytes > PS4_HW_MAX_SURFACE_DIM * 4UL ||
        ColorWriteMask > 0xFUL || BlendEnable > 1UL)
        return FALSE;

    *Span = (ULONGLONG)PitchBytes * ((Height + 7UL) & ~7UL);
    return TRUE;
}

static BOOLEAN
Ps4HwValidateNativeMip2d(_In_ const PS4_3D_SRV_BINDING *Srv, _Out_ PULONG Span)
{
    PS4_GFX7_MIP2D_LEVEL Layout[PS4_GFX7_MIP2D_MAX_LEVELS];

    return Srv->Flags == PS4GPU_SRV_NATIVE_MIP2D && Srv->DepthOrArray == 1UL &&
           (Srv->Format == PS4_3D_FMT_B8G8R8A8_UNORM || Srv->Format == PS4_3D_FMT_B8G8R8X8_UNORM) &&
           Ps4Gfx7Mip2dLayout(Srv->Width, Srv->Height, Srv->MipLevels, Layout, Span) &&
           Srv->PitchBytes == Layout[0].PitchBytes && Srv->ByteSize == *Span;
}

static NTSTATUS
Ps4HwHandleGfx3dProgDraw(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_PROG_DRAW Req,
    _In_opt_ const PS4GPU_ESCAPE_GFX3D_PROG_MRT *MrtReq)
{
    const PS4_WDDM_3D_CMD *Cmd = &Req->Cmd;
    PS4_WDDM_3D_ADDRS Addrs;
    PS4_WDDM_3D_MRT Mrt;
    ULONG AcquiredBos[PS4_HW_MAX_PROG_BOS];
    ULONG AcquiredCount = 0UL;
    ULONGLONG MaxSdmaFence = 0ULL;
    ULONGLONG WaitMemGpuAddr = 0ULL;
    ULONG WaitMemRef = 0UL;
    BOOLEAN NeedHdpFlush = FALSE;
    BOOLEAN CountSamples = (Cmd->DrawFlags & PS4_3D_DRAW_OCCLUSION) != 0UL;
    ULONG i;
    NTSTATUS Status;

    Req->Fence = 0ULL;
    Req->DurationUs = 0UL;

    if (!Hw->Initialized || !Hw->Gfx3d.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (Cmd->Magic != PS4_WDDM_3D_CMD_MAGIC ||
        Cmd->Version != PS4_WDDM_3D_CMD_VERSION ||
        Cmd->Size != sizeof(PS4_WDDM_3D_CMD))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Cmd->Op != PS4_3D_OP_DRAW &&
        Cmd->Op != PS4_3D_OP_CLEAR_RTV &&
        Cmd->Op != PS4_3D_OP_CLEAR_DSV)
    {
        return STATUS_NOT_SUPPORTED;
    }

    if (Cmd->Op == PS4_3D_OP_DRAW && (Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT) != 0UL)
        return STATUS_NOT_SUPPORTED;

    if (MrtReq != NULL &&
        (Cmd->Op != PS4_3D_OP_DRAW || Req->PsCodeBoHandle == 0UL ||
         Cmd->Ps.Mrt0Export != 0UL || (Cmd->DrawFlags & PS4_3D_DRAW_DUAL_SOURCE_BLEND) != 0UL ||
         (MrtReq->PsExportMask & ~((1UL << PS4GPU_MRT_MAX_TARGETS) - 1UL)) != 0UL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (CountSamples &&
        (Cmd->Op != PS4_3D_OP_DRAW || Req->OcclusionBoHandle == 0UL ||
         Hw->Gfx.Config.NumRbPipes == 0UL ||
         Hw->Gfx.Config.NumRbPipes > PS4_3D_OCCLUSION_MAX_RBS))
    {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(&Addrs, sizeof(Addrs));

    if (Req->RtvBoHandle != 0UL)
    {
        ULONGLONG RtvBytes;
        if (Cmd->RtvWidth == 0UL || Cmd->RtvHeight == 0UL ||
            Cmd->RtvWidth > PS4_HW_MAX_SURFACE_DIM ||
            Cmd->RtvHeight > PS4_HW_MAX_SURFACE_DIM ||
            Cmd->RtvPitchBytes == 0UL)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }
        RtvBytes = (ULONGLONG)Cmd->RtvPitchBytes * (ULONGLONG)Cmd->RtvHeight;
        if (MrtReq != NULL && !Ps4HwMrtTargetSpan(Cmd->RtvFormat, Cmd->RtvWidth, Cmd->RtvHeight,
                                                Cmd->RtvPitchBytes, Cmd->ColorWriteMask,
                                                (Cmd->DrawFlags & PS4_3D_DRAW_BLEND_ENABLE) != 0UL, &RtvBytes))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }
        Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                    Req->RtvBoHandle, Cmd->RtvAddress,
                                    RtvBytes, 0xFFULL,
                                    AcquiredBos, &AcquiredCount,
                                    &MaxSdmaFence, &NeedHdpFlush,
                                    &Addrs.Rtv);
        if (!NT_SUCCESS(Status))
            goto Release;
    }

    if (MrtReq != NULL)
    {
        RtlZeroMemory(&Mrt, sizeof(Mrt));
        Mrt.ExportMask = MrtReq->PsExportMask;
        Addrs.Mrt = &Mrt;
        for (i = 0UL; i < RTL_NUMBER_OF(Mrt.Rtvs); ++i)
        {
            const PS4GPU_MRT_TARGET *Rtv = &MrtReq->Rtvs[i];
            ULONG Handle = MrtReq->RtvBoHandles[i];
            ULONGLONG RtvBytes;
            if (Handle == 0UL)
                continue;
            if (!Ps4HwMrtTargetSpan(Rtv->Format, Rtv->Width, Rtv->Height,
                                    Rtv->PitchBytes, Rtv->ColorWriteMask, Rtv->BlendEnable, &RtvBytes))
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Release;
            }

            Mrt.Rtvs[i] = *Rtv;
            Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                        Handle, Rtv->Address, RtvBytes, 0xFFULL,
                                        AcquiredBos, &AcquiredCount,
                                        &MaxSdmaFence, &NeedHdpFlush,
                                        &Mrt.Rtvs[i].Address);
            if (!NT_SUCCESS(Status))
                goto Release;
        }
    }

    if (Req->DsvBoHandle != 0UL)
    {
        ULONG HeightAligned;
        ULONGLONG ZBytes;
        ULONGLONG DsvBytes;
        if (Cmd->DsvWidth == 0UL || Cmd->DsvHeight == 0UL ||
            Cmd->DsvWidth > PS4_HW_MAX_SURFACE_DIM ||
            Cmd->DsvHeight > PS4_HW_MAX_SURFACE_DIM ||
            Cmd->DsvPitchBytes == 0UL)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }
        HeightAligned = (Cmd->DsvHeight + 7UL) & ~7UL;
        ZBytes = (ULONGLONG)Cmd->DsvPitchBytes * (ULONGLONG)HeightAligned;
        DsvBytes = ZBytes;
        if (Ps4WddmDsvHasStencil(Cmd->DsvFormat))
        {
            ULONG PitchPixels = Cmd->DsvPitchBytes / 4UL;
            ULONGLONG ZAligned = (ZBytes + 255ULL) & ~255ULL;
            DsvBytes = ZAligned + (ULONGLONG)PitchPixels * (ULONGLONG)HeightAligned;
        }
        Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                    Req->DsvBoHandle, Cmd->DsvAddress,
                                    DsvBytes, 0xFFULL,
                                    AcquiredBos, &AcquiredCount,
                                    &MaxSdmaFence, &NeedHdpFlush,
                                    &Addrs.Dsv);
        if (!NT_SUCCESS(Status))
            goto Release;
    }

    if (Cmd->Op == PS4_3D_OP_DRAW)
    {
        if (Req->VsCodeBoHandle == 0UL || Cmd->Vs.CodeSizeBytes == 0UL)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Release;
        }
        Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                    Req->VsCodeBoHandle, Cmd->Vs.CodeAddress,
                                    Cmd->Vs.CodeSizeBytes, 0xFFULL,
                                    AcquiredBos, &AcquiredCount,
                                    &MaxSdmaFence, &NeedHdpFlush,
                                    &Addrs.VsCode);
        if (!NT_SUCCESS(Status))
            goto Release;

        if (Req->PsCodeBoHandle != 0UL)
        {
            if (Cmd->Ps.CodeSizeBytes == 0UL)
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Release;
            }
            Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                        Req->PsCodeBoHandle, Cmd->Ps.CodeAddress,
                                        Cmd->Ps.CodeSizeBytes, 0xFFULL,
                                        AcquiredBos, &AcquiredCount,
                                        &MaxSdmaFence, &NeedHdpFlush,
                                        &Addrs.PsCode);
            if (!NT_SUCCESS(Status))
                goto Release;
        }

        if (Req->IbBoHandle != 0UL)
        {
            Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                        Req->IbBoHandle, Cmd->IndexBufferAddress,
                                        Cmd->IndexBufferByteSize, 0x1ULL,
                                        AcquiredBos, &AcquiredCount,
                                        &MaxSdmaFence, &NeedHdpFlush,
                                        &Addrs.Ib);
            if (!NT_SUCCESS(Status))
                goto Release;
        }

        for (i = 0; i < PS4_3D_MAX_VBS; i++)
        {
            if (Req->VbBoHandle[i] != 0UL)
            {
                Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                            Req->VbBoHandle[i], Cmd->Vbs[i].Address,
                                            Cmd->Vbs[i].ByteSize, 0ULL,
                                            AcquiredBos, &AcquiredCount,
                                            &MaxSdmaFence, &NeedHdpFlush,
                                            &Addrs.Vbs[i]);
                if (!NT_SUCCESS(Status))
                    goto Release;
            }
        }

        for (i = 0; i < PS4_3D_MAX_VS_CBS; i++)
        {
            if (Req->VsCbBoHandle[i] != 0UL)
            {
                Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                            Req->VsCbBoHandle[i], Cmd->VsCbs[i].Address,
                                            Cmd->VsCbs[i].ByteSize, 0x3ULL,
                                            AcquiredBos, &AcquiredCount,
                                            &MaxSdmaFence, &NeedHdpFlush,
                                            &Addrs.VsCbs[i]);
                if (!NT_SUCCESS(Status))
                    goto Release;
            }
        }

        for (i = 0; i < PS4_3D_MAX_PS_CBS; i++)
        {
            if (Req->PsCbBoHandle[i] != 0UL)
            {
                Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                            Req->PsCbBoHandle[i], Cmd->PsCbs[i].Address,
                                            Cmd->PsCbs[i].ByteSize, 0x3ULL,
                                            AcquiredBos, &AcquiredCount,
                                            &MaxSdmaFence, &NeedHdpFlush,
                                            &Addrs.PsCbs[i]);
                if (!NT_SUCCESS(Status))
                    goto Release;
            }
        }

        for (i = 0; i < PS4_3D_MAX_PS_SRVS; i++)
        {
            BOOLEAN NativeMip2d = (Cmd->PsSrvs[i].Flags & PS4GPU_SRV_NATIVE_MIP2D) != 0UL;
            ULONG NativeSpan = 0UL;
            if (NativeMip2d &&
                (!Ps4HwSupportsNativeMip2d(Hw) || Req->PsSrvBoHandle[i] == 0UL ||
                 !Ps4HwValidateNativeMip2d(&Cmd->PsSrvs[i], &NativeSpan)))
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Release;
            }
            if (Req->PsSrvBoHandle[i] != 0UL)
            {
                ULONGLONG SrvBytes = NativeMip2d ? NativeSpan : Cmd->PsSrvs[i].ByteSize;
                ULONGLONG AlignMask = ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL)
                    ? 0x3ULL : 0xFFULL;
                if (Cmd->PsSrvs[i].Format == PS4_3D_FMT_S8_UINT_IN_Y &&
                    !Ps4Gfx3dStencilSrvSpan(&Cmd->PsSrvs[i], &SrvBytes))
                {
                    Status = STATUS_INVALID_PARAMETER;
                    goto Release;
                }
                if (SrvBytes == 0ULL && Cmd->PsSrvs[i].PitchBytes != 0UL && Cmd->PsSrvs[i].Height != 0UL)
                    SrvBytes = (ULONGLONG)Cmd->PsSrvs[i].PitchBytes * (ULONGLONG)Cmd->PsSrvs[i].Height;
                Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                            Req->PsSrvBoHandle[i], Cmd->PsSrvs[i].Address,
                                            SrvBytes, AlignMask,
                                            AcquiredBos, &AcquiredCount,
                                            &MaxSdmaFence, &NeedHdpFlush,
                                            &Addrs.PsSrvs[i]);
                if (!NT_SUCCESS(Status))
                    goto Release;
                if (NativeMip2d)
                    Ps4WddmSrvMaskSet(Addrs.NativeMip2dMask, i);
            }
        }
    }

    if (CountSamples)
    {
        for (i = 0; i < AcquiredCount; i++)
        {
            if (AcquiredBos[i] == Req->OcclusionBoHandle)
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Release;
            }
        }
        Status = Ps4HwProgResolveBo(Hw, OwnerDevice, OwnerPid,
                                    Req->OcclusionBoHandle, Cmd->DstAddress,
                                    sizeof(PS4_3D_OCCLUSION_RESULT), 7ULL,
                                    AcquiredBos, &AcquiredCount,
                                    &MaxSdmaFence, &NeedHdpFlush,
                                    &Addrs.Dst);
        if (!NT_SUCCESS(Status))
            goto Release;
    }

    if (NeedHdpFlush)
        Ps4Gmc7FlushHdp(&Hw->Gmc);

    Status = Ps4HwPrepareWaitSdmaForGfx(Hw, MaxSdmaFence, &WaitMemGpuAddr, &WaitMemRef);
    if (!NT_SUCCESS(Status))
        goto Release;

    Status = Ps4Gfx3dExecWddmCmd(&Hw->Gfx3d,
                                 Cmd,
                                 &Addrs,
                                 WaitMemGpuAddr,
                                 WaitMemRef,
                                 Req->WaitIdle != 0UL,
                                 &Req->Fence,
                                 &Req->DurationUs);

Release:
    while (AcquiredCount > 0UL)
    {
        AcquiredCount--;
        Ps4HwReleaseBo(Hw,
                       AcquiredBos[AcquiredCount],
                       PS4_HW_RING_GFX,
                       Req->Fence);
    }
    return Status;
}

static NTSTATUS
Ps4HwHandleGfx3dCompute(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_COMPUTE Req)
{
    PS4_GPU_ALLOC SrcAlloc;
    PS4_GPU_ALLOC DstAlloc;
    BOOLEAN HasDst = FALSE;
    BOOLEAN IsCompute = FALSE;
    ULONGLONG ByteLength;
    PS4_HW_RING_TYPE RingUsed = PS4_HW_RING_NONE;
    NTSTATUS Status;

    Req->Fence = 0;
    Req->DurationUs = 0;
    RtlZeroMemory(&DstAlloc, sizeof(DstAlloc));

    if (!Hw->Initialized || !Hw->Gfx3d.Initialized)
        return STATUS_DEVICE_NOT_READY;

    if (Req->ElementCount == 0 ||
        (ULONGLONG)Req->ElementCount > (PS4_HW_MAX_BO_SIZE / sizeof(ULONG)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = Ps4HwAcquireBo(Hw, Req->SrcBoHandle, OwnerPid, OwnerDevice, &SrcAlloc);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = Ps4HwAcquireBo(Hw, Req->DstBoHandle, OwnerPid, OwnerDevice, &DstAlloc);
    if (!NT_SUCCESS(Status))
        goto Release;
    HasDst = TRUE;

    ByteLength = (ULONGLONG)Req->ElementCount * (ULONGLONG)sizeof(ULONG);
    if (ByteLength > SrcAlloc.Size || ByteLength > DstAlloc.Size)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Release;
    }

    Status = Ps4Gfx3dComputeMad(&Hw->Gfx3d,
                                SrcAlloc.GpuMcAddr,
                                DstAlloc.GpuMcAddr,
                                Req->ElementCount,
                                Req->Scale,
                                Req->Bias,
                                Req->WaitIdle != 0,
                                &Req->Fence,
                                &Req->DurationUs,
                                &IsCompute);
    if (Req->Fence != 0)
        RingUsed = IsCompute ? PS4_HW_RING_COMPUTE : PS4_HW_RING_GFX;

Release:
    if (HasDst)
        Ps4HwReleaseBo(Hw, Req->DstBoHandle,
                       RingUsed, Req->Fence);
    Ps4HwReleaseBo(Hw, Req->SrcBoHandle,
                   RingUsed, Req->Fence);
    return Status;
}

static NTSTATUS
Ps4HwHandleGfx3dTest(
    _Inout_ PPS4_HW_STATE Hw,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_TEST Req)
{
    RtlZeroMemory((PUCHAR)Req + sizeof(Req->Header),
                  sizeof(*Req) - sizeof(Req->Header));

    if (!Hw->Initialized || !Hw->Gfx3d.Initialized)
    {
        Req->RenderStatus = STATUS_DEVICE_NOT_READY;
        Req->ComputeStatus = STATUS_DEVICE_NOT_READY;
        return STATUS_DEVICE_NOT_READY;
    }

    return Ps4Gfx3dSmokeTest(&Hw->Gfx3d, Req);
}

static NTSTATUS
Ps4HwHandlePresentBo(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4GPU_ESCAPE_PRESENT_BO Req)
{
    PS4_GPU_ALLOC SrcAlloc;
    ULONGLONG LastGfxFence = 0ULL;
    ULONGLONG WaitMemGpuAddr = 0ULL;
    ULONG WaitMemRef = 0UL;
    ULONGLONG SrcRight;
    ULONGLONG SrcBottom;
    ULONGLONG DstRight;
    ULONGLONG DstBottom;
    NTSTATUS Status;

    Req->Fence = 0;

    if (!Hw->Initialized || !Hw->Engine2d.Initialized ||
        !Hw->Engine2d.Enabled || Hw->Engine2d.FallbackDisabled)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (Req->Width == 0 || Req->Height == 0 ||
        Req->Width > PS4_HW_MAX_SURFACE_DIM ||
        Req->Height > PS4_HW_MAX_SURFACE_DIM)
    {
        return STATUS_INVALID_PARAMETER;
    }

    SrcRight = (ULONGLONG)Req->SrcX + (ULONGLONG)Req->Width;
    SrcBottom = (ULONGLONG)Req->SrcY + (ULONGLONG)Req->Height;
    DstRight = (ULONGLONG)Req->DstX + (ULONGLONG)Req->Width;
    DstBottom = (ULONGLONG)Req->DstY + (ULONGLONG)Req->Height;

    if (SrcRight > PS4_HW_MAX_SURFACE_DIM || SrcBottom > PS4_HW_MAX_SURFACE_DIM ||
        DstRight > PS4_HW_MAX_SURFACE_DIM || DstBottom > PS4_HW_MAX_SURFACE_DIM)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if ((ULONGLONG)Req->SrcPitchBytes < SrcRight * 4ULL)
        return STATUS_INVALID_PARAMETER;

    Status = Ps4HwAcquireBoEx(Hw, Req->SrcBoHandle, OwnerPid, OwnerDevice, &SrcAlloc, &LastGfxFence);
    if (!NT_SUCCESS(Status))
        return Status;

    if (SrcBottom * (ULONGLONG)Req->SrcPitchBytes > SrcAlloc.Size)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Release;
    }

    Status = Ps4HwPrepareWaitGfxForSdma(Hw, LastGfxFence, &WaitMemGpuAddr, &WaitMemRef);
    if (!NT_SUCCESS(Status))
        goto Release;

    Status = Ps4_2dPresentBoEx(&Hw->Engine2d,
                               SrcAlloc.GpuMcAddr,
                               SrcAlloc.Size,
                               Req->SrcPitchBytes,
                               Req->SrcX,
                               Req->SrcY,
                               Req->DstX,
                               Req->DstY,
                               Req->Width,
                               Req->Height,
                               (Req->Flags & PS4GPU_PRESENT_FLAG_WAIT_VBLANK) != 0,
                               (Req->Flags & PS4GPU_PRESENT_FLAG_ASYNC) != 0,
                               WaitMemGpuAddr,
                               WaitMemRef,
                               &Req->Fence);

Release:
    Ps4HwReleaseBo(Hw, Req->SrcBoHandle, PS4_HW_RING_SDMA, Req->Fence);
    return Status;
}

static PS4_HW_UVD_RESERVATION *
Ps4HwFindUvdReservationLocked(PPS4_HW_STATE Hw, ULONG Session)
{
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(Hw->UvdReservations); ++Index)
        if (Hw->UvdReservations[Index].Session == Session)
            return &Hw->UvdReservations[Index];
    return NULL;
}

static NTSTATUS
Ps4HwUvdReservation(
    PPS4_HW_STATE Hw, PVOID OwnerDevice, HANDLE OwnerPid,
    PS4GPU_ESCAPE_UVD_H264_SESSION *Request)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;
    if (!Hw->Initialized)
        return STATUS_DEVICE_NOT_READY;

    NTSTATUS Status;
    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    if (Request->Header.Op == PS4GPU_ESCAPE_OP_UVD_H264_RESERVE &&
        (Hw->Stopping || Hw->Gmc.GartMdlInvalidationFailed))
    {
        Status = STATUS_DEVICE_NOT_READY;
    }
    else if (Request->Header.Op == PS4GPU_ESCAPE_OP_UVD_H264_RESERVE)
    {
        PS4_HW_UVD_RESERVATION *Slot = Ps4HwFindUvdReservationLocked(Hw, 0);
        if (Slot == NULL || Hw->LastUvdSession == MAXULONG)
            Status = STATUS_INSUFFICIENT_RESOURCES;
        else
        {
            Request->Session = ++Hw->LastUvdSession;
            *Slot = (PS4_HW_UVD_RESERVATION){
                .Session = Request->Session, .OwnerPid = OwnerPid, .OwnerDevice = OwnerDevice,
                .CodedWidth = Request->CodedWidth, .CodedHeight = Request->CodedHeight,
                .MaxBitstreamBytes = Request->MaxBitstreamBytes
            };
            Status = STATUS_SUCCESS;
        }
    }
    else
    {
        PS4_HW_UVD_RESERVATION *Slot = Ps4HwFindUvdReservationLocked(Hw, Request->Session);
        if (Slot == NULL)
            Status = STATUS_INVALID_HANDLE;
        else if (Slot->OwnerDevice != OwnerDevice || Slot->OwnerPid != OwnerPid)
            Status = STATUS_ACCESS_DENIED;
        else
        {
            RtlZeroMemory(Slot, sizeof(*Slot));
            Status = STATUS_SUCCESS;
        }
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);
    return Status;
}

static NTSTATUS
Ps4HwHandleUvdFrame(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ const PS4_HW_UVD_EXECUTION *Uvd,
    _In_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ const PS4_UVD_H264_FRAME_TRANSFER *Frame)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;
    if (!Hw->Initialized)
        return STATUS_DEVICE_NOT_READY;

    const ULONG Handles[] = {Frame->BitstreamBo, Frame->Nv12Bo};
    const ULONG Sizes[] = {Frame->Picture.BitstreamBytes,
                           Ps4UvdGetPackedNv12Bytes(Frame->VisibleWidth, Frame->VisibleHeight)};
    PPS4_HW_BO_ENTRY Bos[RTL_NUMBER_OF(Handles)];
    const UCHAR *Input;
    UCHAR *Output;
    NTSTATUS Status = STATUS_SUCCESS;

    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    const PS4_HW_UVD_RESERVATION *Session = Ps4HwFindUvdReservationLocked(Hw, Frame->Session);
    if (Hw->Stopping || !Hw->Initialized || Hw->Gmc.GartMdlInvalidationFailed)
        Status = STATUS_DEVICE_NOT_READY;
    else if (Session == NULL)
        Status = STATUS_INVALID_HANDLE;
    else if (Session->OwnerDevice != OwnerDevice || Session->OwnerPid != OwnerPid)
        Status = STATUS_ACCESS_DENIED;
    else if (Session->CodedWidth != Frame->Picture.CodedWidth ||
             Session->CodedHeight != Frame->Picture.CodedHeight)
        Status = STATUS_INVALID_PARAMETER;
    else if (Frame->Picture.BitstreamBytes > Session->MaxBitstreamBytes)
        Status = STATUS_BUFFER_TOO_SMALL;
    for (ULONG Index = 0; Status == STATUS_SUCCESS && Index < RTL_NUMBER_OF(Handles); ++Index)
    {
        PPS4_HW_BO_ENTRY Bo = Ps4HwFindBoLocked(Hw, Handles[Index]);
        if (Bo == NULL || Bo->DestroyPending)
            Status = STATUS_INVALID_HANDLE;
        else if (Bo->OwnerPid != OwnerPid || Bo->OwnerDevice != OwnerDevice)
            Status = STATUS_ACCESS_DENIED;
        else if (Bo->Alloc.Domain != PS4_GPU_ALLOC_DOMAIN_GTT || !Bo->Alloc.CpuVaMapped ||
                 Bo->Alloc.CpuVa == NULL)
            Status = STATUS_INVALID_ADDRESS;
        else if (Bo->Alloc.Size < Sizes[Index])
            Status = STATUS_BUFFER_TOO_SMALL;
        else if (Uvd &&
                 (Bo->RefCount == MAXLONG ||
                  (Index != 0 && Bo == Bos[0] && Bo->RefCount == MAXLONG - 1)))
            Status = STATUS_INSUFFICIENT_RESOURCES;
        Bos[Index] = Bo;
    }
    if (Status == STATUS_SUCCESS)
    {
        if (!Uvd)
            Status = STATUS_NOT_SUPPORTED;
        else if (!Uvd->Owner || Uvd->Owner->Gmc != &Hw->Gmc)
            Status = STATUS_INVALID_DEVICE_STATE;
        else
        {
            ++Bos[0]->RefCount;
            ++Bos[1]->RefCount;
            Input = Bos[0]->Alloc.CpuVa;
            Output = Bos[1]->Alloc.CpuVa;
        }
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);
    if (Status != STATUS_SUCCESS)
        return Status;

    UCHAR *Snapshot = ExAllocatePoolWithTag(PagedPool, Sizes[0], PS4_HW_UVD_TRANSFER_TAG);
    PS4_UVD_H264_DECODE *Scratch = ExAllocatePoolWithTag(PagedPool, sizeof(*Scratch), PS4_HW_UVD_TRANSFER_TAG);
    if (Snapshot && Scratch)
    {
        /* Validate and submit the same private bytes even if the BO changes. */
        RtlCopyMemory(Snapshot, Input, Sizes[0]);
        Status = Ps4UvdDecodeLiverpoolH264Packed(Hw->PciVendorId, Uvd->CpuSignature, Uvd->Owner,
                                                Frame, Snapshot, Sizes[0], Output, Sizes[1], Scratch);
    }
    else
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD could not allocate frame transfer staging\n");
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (Scratch)
        ExFreePoolWithTag(Scratch, PS4_HW_UVD_TRANSFER_TAG);
    if (Snapshot)
        ExFreePoolWithTag(Snapshot, PS4_HW_UVD_TRANSFER_TAG);
    Ps4HwReleaseBo(Hw, Handles[1], PS4_HW_RING_NONE, 0);
    Ps4HwReleaseBo(Hw, Handles[0], PS4_HW_RING_NONE, 0);
    return Status;
}

NTSTATUS
Ps4HwReserveUvdProbe(PPS4_HW_STATE Hw, PVOID Owner, ULONG CodedWidth, ULONG CodedHeight,
                     ULONG MaxBitstreamBytes, PULONG Session)
{
    PS4GPU_ESCAPE_UVD_H264_SESSION Request = {
        .Header.Op = PS4GPU_ESCAPE_OP_UVD_H264_RESERVE,
        .CodedWidth = CodedWidth, .CodedHeight = CodedHeight, .MaxBitstreamBytes = MaxBitstreamBytes
    };
    const NTSTATUS Status = Ps4HwUvdReservation(Hw, Owner, PsGetCurrentProcessId(), &Request);
    if (Status == STATUS_SUCCESS)
        *Session = Request.Session;
    return Status;
}

NTSTATUS
Ps4HwRunUvdFrameProbe(PPS4_HW_STATE Hw, const PS4_HW_UVD_EXECUTION *Uvd, PVOID Owner,
                      PS4_UVD_H264_FRAME_TRANSFER *Frame, const UCHAR *Slice, PUCHAR Nv12, ULONG Nv12Bytes)
{
    const HANDLE Pid = PsGetCurrentProcessId();
    PS4GPU_ESCAPE_BO_CREATE Bo = {.Domain = PS4GPU_BO_DOMAIN_GTT, .Flags = PS4GPU_BO_FLAG_CPU_ACCESS};
    Bo.Size = Frame->Picture.BitstreamBytes;
    NTSTATUS Status = Ps4HwHandleBoCreate(Hw, Owner, Pid, &Bo);
    if (Status != STATUS_SUCCESS)
        return Status;
    Frame->BitstreamBo = Bo.BoHandle;
    Bo.Size = Nv12Bytes;
    Status = Ps4HwHandleBoCreate(Hw, Owner, Pid, &Bo);
    if (Status != STATUS_SUCCESS)
        return Status;
    Frame->Nv12Bo = Bo.BoHandle;

    Status = Ps4HwCopyBoBytes(Hw, Owner, Pid, Frame->BitstreamBo, TRUE, 0,
                              Frame->Picture.BitstreamBytes, (PUCHAR)Slice);
    if (Status == STATUS_SUCCESS)
        Status = Ps4HwCopyBoBytes(Hw, Owner, Pid, Frame->Nv12Bo, TRUE, 0, Nv12Bytes, Nv12);
    if (Status == STATUS_SUCCESS)
        Status = Ps4HwHandleUvdFrame(Hw, Uvd, Owner, Pid, Frame);
    if (Status == STATUS_SUCCESS)
        Status = Ps4HwCopyBoBytes(Hw, Owner, Pid, Frame->Nv12Bo, FALSE, 0, Nv12Bytes, Nv12);
    return Status;
}

static PS4_HW_VCE_RESERVATION *
Ps4HwFindVceReservationLocked(PPS4_HW_STATE Hw, ULONG Session)
{
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(Hw->VceReservations); ++Index)
        if (Hw->VceReservations[Index].Session == Session)
            return &Hw->VceReservations[Index];
    return NULL;
}

static NTSTATUS
Ps4HwVceReservation(
    PPS4_HW_STATE Hw,
    PVOID OwnerDevice,
    HANDLE OwnerPid,
    PS4GPU_ESCAPE_VCE_H264_SESSION *Request)
{
    NTSTATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Hw->Initialized)
        return STATUS_DEVICE_NOT_READY;
    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    if (Request->Header.Op == PS4GPU_ESCAPE_OP_VCE_H264_RESERVE)
    {
        PS4_HW_VCE_RESERVATION *Slot = Ps4HwFindVceReservationLocked(Hw, 0);
        if (Hw->Stopping || Hw->Gmc.GartMdlInvalidationFailed ||
            Slot == NULL || Hw->LastVceSession == MAXULONG)
            Status = STATUS_DEVICE_NOT_READY;
        else
        {
            Request->Session = ++Hw->LastVceSession;
            *Slot = (PS4_HW_VCE_RESERVATION){
                .Session = Request->Session,
                .OwnerPid = OwnerPid,
                .OwnerDevice = OwnerDevice,
                .Config = Request->Config
            };
            Status = STATUS_SUCCESS;
        }
    }
    else
    {
        PS4_HW_VCE_RESERVATION *Slot =
            Ps4HwFindVceReservationLocked(Hw, Request->Session);
        if (Slot == NULL)
            Status = STATUS_INVALID_HANDLE;
        else if (Slot->OwnerDevice != OwnerDevice || Slot->OwnerPid != OwnerPid)
            Status = STATUS_ACCESS_DENIED;
        else
        {
            RtlZeroMemory(Slot, sizeof(*Slot));
            Status = STATUS_SUCCESS;
        }
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);
    return Status;
}

static NTSTATUS
Ps4HwHandleVceFrame(
    PPS4_HW_STATE Hw,
    const PS4_HW_UVD_EXECUTION *Execution,
    PVOID OwnerDevice,
    HANDLE OwnerPid,
    PS4_VCE_H264_FRAME_TRANSFER *Frame)
{
    const ULONG Handles[] = {Frame->Nv12Bo, Frame->BitstreamBo};
    const ULONG InputBytes = Ps4VceGetPackedNv12Bytes(
        Execution && Execution->VceOwner && Execution->VceOwner->Workspace ?
            Execution->VceOwner->Workspace->Config.CodedWidth : 0,
        Execution && Execution->VceOwner && Execution->VceOwner->Workspace ?
            Execution->VceOwner->Workspace->Config.CodedHeight : 0);
    ULONG OutputBytes = 0;
    PPS4_HW_BO_ENTRY Bos[RTL_NUMBER_OF(Handles)];
    const PS4_HW_VCE_RESERVATION *Session;
    UCHAR *Snapshot = NULL;
    PS4_VCE_COMMAND_IMAGE *Scratch = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Execution || !Execution->VceOwner || !Execution->VceOwner->Workspace ||
        !InputBytes)
        return STATUS_NOT_SUPPORTED;
    KeWaitForSingleObject(&Hw->BoLock, Executive, KernelMode, FALSE, NULL);
    Session = Ps4HwFindVceReservationLocked(Hw, Frame->Session);
    if (Hw->Stopping || Hw->Gmc.GartMdlInvalidationFailed)
        Status = STATUS_DEVICE_NOT_READY;
    else if (Session == NULL)
        Status = STATUS_INVALID_HANDLE;
    else if (Session->OwnerDevice != OwnerDevice || Session->OwnerPid != OwnerPid)
        Status = STATUS_ACCESS_DENIED;
    else if (RtlCompareMemory(&Session->Config,
                              &Execution->VceOwner->Workspace->Config,
                              sizeof(Session->Config)) != sizeof(Session->Config))
        Status = STATUS_INVALID_PARAMETER;
    for (ULONG Index = 0; Status == STATUS_SUCCESS && Index < RTL_NUMBER_OF(Handles); ++Index)
    {
        PPS4_HW_BO_ENTRY Bo = Ps4HwFindBoLocked(Hw, Handles[Index]);
        if (Bo == NULL || Bo->DestroyPending)
            Status = STATUS_INVALID_HANDLE;
        else if (Bo->OwnerPid != OwnerPid || Bo->OwnerDevice != OwnerDevice)
            Status = STATUS_ACCESS_DENIED;
        else if (Bo->Alloc.Domain != PS4_GPU_ALLOC_DOMAIN_GTT ||
                 !Bo->Alloc.CpuVaMapped || Bo->Alloc.CpuVa == NULL)
            Status = STATUS_INVALID_ADDRESS;
        else if (Index == 0 ? Bo->Alloc.Size < InputBytes :
                 Bo->Alloc.Size < Session->Config.MaxBitstreamBytes)
            Status = STATUS_BUFFER_TOO_SMALL;
        Bos[Index] = Bo;
    }
    if (Status == STATUS_SUCCESS)
    {
        ++Bos[0]->RefCount;
        ++Bos[1]->RefCount;
        OutputBytes = (ULONG)Bos[1]->Alloc.Size;
    }
    KeReleaseMutex(&Hw->BoLock, FALSE);
    if (Status != STATUS_SUCCESS)
        return Status;

    Snapshot = ExAllocatePoolWithTag(PagedPool, InputBytes, PS4_HW_VCE_TRANSFER_TAG);
    Scratch = ExAllocatePoolWithTag(PagedPool, sizeof(*Scratch), PS4_HW_VCE_TRANSFER_TAG);
    if (Snapshot && Scratch)
    {
        RtlCopyMemory(Snapshot, Bos[0]->Alloc.CpuVa, InputBytes);
        Status = Ps4VceEncodeH264Packed(
            Hw->PciVendorId, Hw->PciDeviceId, Execution->VceOwner,
            Execution->VceOwner->Workspace, &Frame->Picture,
            Snapshot, InputBytes, Bos[1]->Alloc.CpuVa, OutputBytes,
            &Frame->EncodedBytes, Scratch);
    }
    else
        Status = STATUS_INSUFFICIENT_RESOURCES;
    if (Scratch)
        ExFreePoolWithTag(Scratch, PS4_HW_VCE_TRANSFER_TAG);
    if (Snapshot)
        ExFreePoolWithTag(Snapshot, PS4_HW_VCE_TRANSFER_TAG);
    Ps4HwReleaseBo(Hw, Handles[1], PS4_HW_RING_NONE, 0);
    Ps4HwReleaseBo(Hw, Handles[0], PS4_HW_RING_NONE, 0);
    return Status;
}

NTSTATUS
Ps4HwHandleEscape(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ const PS4_HW_UVD_EXECUTION *Uvd,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ ULONG DisplayCaps,
    _In_ ULONG ScreenWidth,
    _In_ ULONG ScreenHeight,
    _In_ ULONG ScreenPitch,
    _Inout_updates_bytes_(DataSize) PVOID Data,
    _In_ ULONG DataSize)
{
    static volatile LONG Ps4GpuLoggedUmdGfx3d = 0;
    static volatile LONG Ps4GpuLoggedUmdPresentBo = 0;
    PPS4GPU_ESCAPE_HEADER Hdr;
    ULONG ExpectedSize;
    NTSTATUS OpStatus;

    if (Hw == NULL)
        return STATUS_DEVICE_NOT_READY;

    if (Data == NULL || DataSize < sizeof(PS4GPU_ESCAPE_HEADER))
        return STATUS_INVALID_PARAMETER;

    Hdr = (PPS4GPU_ESCAPE_HEADER)Data;
    if (Hdr->Magic != PS4GPU_ESCAPE_MAGIC)
        return STATUS_NOT_SUPPORTED;

    if (Hdr->AbiVersion != PS4GPU_ESCAPE_ABI_VERSION &&
        !(Hdr->AbiVersion == 1UL && Hdr->Op <= PS4GPU_ESCAPE_OP_RUN_SELFTEST))
    {
        Hdr->Status = STATUS_REVISION_MISMATCH;
        return STATUS_REVISION_MISMATCH;
    }

    switch (Hdr->Op)
    {
        case PS4GPU_ESCAPE_OP_QUERY_INFO:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_QUERY_INFO);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleQueryInfo(Hw,
                                            DisplayCaps,
                                            ScreenWidth,
                                            ScreenHeight,
                                            ScreenPitch,
                                            (PPS4GPU_ESCAPE_QUERY_INFO)Data);
            break;

        case PS4GPU_ESCAPE_OP_BO_CREATE:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_BO_CREATE);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleBoCreate(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_BO_CREATE)Data);
            break;

        case PS4GPU_ESCAPE_OP_BO_DESTROY:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_BO_DESTROY);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleBoDestroy(Hw, OwnerDevice, OwnerPid, (const PS4GPU_ESCAPE_BO_DESTROY *)Data);
            break;

        case PS4GPU_ESCAPE_OP_BO_MAP:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_BO_MAP);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleBoMap(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_BO_MAP)Data);
            break;

        case PS4GPU_ESCAPE_OP_BO_UNMAP:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_BO_UNMAP);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleBoUnmap(Hw, OwnerDevice, OwnerPid, (const PS4GPU_ESCAPE_BO_UNMAP *)Data);
            break;

        case PS4GPU_ESCAPE_OP_BO_RW:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_BO_RW);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleBoRw(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_BO_RW)Data);
            break;

        case PS4GPU_ESCAPE_OP_BO_RW_LARGE:
        {
            PPS4GPU_ESCAPE_BO_RW_LARGE LargeReq;
            ULONG FixedBytes = (ULONG)FIELD_OFFSET(PS4GPU_ESCAPE_BO_RW_LARGE, Data);

            if (DataSize < FixedBytes)
                return STATUS_BUFFER_TOO_SMALL;

            LargeReq = (PPS4GPU_ESCAPE_BO_RW_LARGE)Data;
            if (LargeReq->Length == 0 || LargeReq->Length > PS4GPU_BO_RW_LARGE_MAX_BYTES)
            {
                Hdr->Status = STATUS_INVALID_PARAMETER;
                return STATUS_SUCCESS;
            }

            ExpectedSize = FixedBytes + LargeReq->Length;
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;

            OpStatus = Ps4HwHandleBoRwLarge(Hw, OwnerDevice, OwnerPid, LargeReq);
            break;
        }

        case PS4GPU_ESCAPE_OP_VM_CREATE:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_VM_CREATE);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleVmCreate(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_VM_CREATE)Data);
            break;

        case PS4GPU_ESCAPE_OP_VM_DESTROY:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_VM_DESTROY);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleVmDestroy(Hw, OwnerDevice, OwnerPid, (const PS4GPU_ESCAPE_VM_DESTROY *)Data);
            break;

        case PS4GPU_ESCAPE_OP_VM_MAP:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_VM_MAP);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleVmMap(Hw, OwnerDevice, OwnerPid, (const PS4GPU_ESCAPE_VM_MAP *)Data);
            break;

        case PS4GPU_ESCAPE_OP_CS_SUBMIT:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_CS_SUBMIT);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleCsSubmit(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_CS_SUBMIT)Data);
            break;

        case PS4GPU_ESCAPE_OP_WAIT_FENCE:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_WAIT_FENCE);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleWaitFence(Hw, (PPS4GPU_ESCAPE_WAIT_FENCE)Data);
            break;

        case PS4GPU_ESCAPE_OP_RUN_SELFTEST:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_RUN_SELFTEST);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleRunSelfTest(Hw, (PS4GPU_ESCAPE_RUN_SELFTEST *)Data);
            break;

        case PS4GPU_ESCAPE_OP_QUERY_STATS:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_QUERY_STATS);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleQueryStats(Hw, (PPS4GPU_ESCAPE_QUERY_STATS)Data);
            break;

        case PS4GPU_ESCAPE_OP_QUERY_ACTIVITY:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_QUERY_ACTIVITY);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleQueryActivity(Hw, (PPS4GPU_ESCAPE_QUERY_ACTIVITY)Data);
            break;

        case PS4GPU_ESCAPE_OP_QUERY_GART:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_QUERY_GART);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4Gmc7QueryGart(&Hw->Gmc, (PPS4GPU_ESCAPE_QUERY_GART)Data);
            break;

        case PS4GPU_ESCAPE_OP_BLT_2D:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_BLT_2D);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleBlt2d(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_BLT_2D)Data);
            break;

        case PS4GPU_ESCAPE_OP_GFX3D_CLEAR:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_GFX3D_CLEAR);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            if (InterlockedCompareExchange(&Ps4GpuLoggedUmdGfx3d, 1, 0) == 0)
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: first UMD HW GFX3D escape op=%lu\n", (ULONG)Hdr->Op);
            OpStatus = Ps4HwHandleGfx3dClear(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_GFX3D_CLEAR)Data);
            break;

        case PS4GPU_ESCAPE_OP_GFX3D_DRAW:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_GFX3D_DRAW);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            if (InterlockedCompareExchange(&Ps4GpuLoggedUmdGfx3d, 1, 0) == 0)
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: first UMD HW GFX3D escape op=%lu\n", (ULONG)Hdr->Op);
            OpStatus = Ps4HwHandleGfx3dDraw(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_GFX3D_DRAW)Data);
            break;

        case PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_GFX3D_DRAW_BO);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            if (InterlockedCompareExchange(&Ps4GpuLoggedUmdGfx3d, 1, 0) == 0)
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: first UMD HW GFX3D escape op=%lu\n", (ULONG)Hdr->Op);
            OpStatus = Ps4HwHandleGfx3dDrawBo(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_GFX3D_DRAW_BO)Data);
            break;

        case PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO_EX:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            if (InterlockedCompareExchange(&Ps4GpuLoggedUmdGfx3d, 1, 0) == 0)
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: first UMD HW GFX3D escape op=%lu\n", (ULONG)Hdr->Op);
            OpStatus = Ps4HwHandleGfx3dDrawBoEx(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_GFX3D_DRAW_BO_EX)Data);
            break;

        case PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO_EX2:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            if (InterlockedCompareExchange(&Ps4GpuLoggedUmdGfx3d, 1, 0) == 0)
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: first UMD HW GFX3D escape op=%lu\n", (ULONG)Hdr->Op);
            OpStatus = Ps4HwHandleGfx3dDrawBoEx2(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2)Data);
            break;

        case PS4GPU_ESCAPE_OP_GFX3D_PROG_DRAW:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_GFX3D_PROG_DRAW);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            if (InterlockedCompareExchange(&Ps4GpuLoggedUmdGfx3d, 1, 0) == 0)
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: first UMD HW GFX3D escape op=%lu\n", (ULONG)Hdr->Op);
            OpStatus = Ps4HwHandleGfx3dProgDraw(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_GFX3D_PROG_DRAW)Data, NULL);
            break;

        case PS4GPU_ESCAPE_OP_GFX3D_PROG_MRT:
        {
            PPS4GPU_ESCAPE_GFX3D_PROG_MRT Mrt = (PPS4GPU_ESCAPE_GFX3D_PROG_MRT)Data;
            ExpectedSize = sizeof(*Mrt);
            if (DataSize < ExpectedSize || Hdr->Size != ExpectedSize)
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleGfx3dProgDraw(Hw, OwnerDevice, OwnerPid, &Mrt->Draw, Mrt);
            break;
        }

        case PS4GPU_ESCAPE_OP_GFX3D_COMPUTE:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_GFX3D_COMPUTE);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleGfx3dCompute(Hw, OwnerDevice, OwnerPid, (PPS4GPU_ESCAPE_GFX3D_COMPUTE)Data);
            break;

        case PS4GPU_ESCAPE_OP_GFX3D_TEST:
            ExpectedSize = sizeof(PS4GPU_ESCAPE_GFX3D_TEST);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandleGfx3dTest(Hw, (PPS4GPU_ESCAPE_GFX3D_TEST)Data);
            break;

        case PS4GPU_ESCAPE_OP_PRESENT_BO:
        {
            PPS4GPU_ESCAPE_PRESENT_BO PresentReq = (PPS4GPU_ESCAPE_PRESENT_BO)Data;
            ExpectedSize = sizeof(PS4GPU_ESCAPE_PRESENT_BO);
            if (!Ps4HwValidatePayloadSize(DataSize, Hdr->Size, ExpectedSize))
                return STATUS_BUFFER_TOO_SMALL;
            OpStatus = Ps4HwHandlePresentBo(Hw, OwnerDevice, OwnerPid, PresentReq);
            if (InterlockedCompareExchange(&Ps4GpuLoggedUmdPresentBo, 1, 0) == 0)
            {
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: first UMD HW PRESENT_BO %lux%lu @ (%lu,%lu) status=0x%08lx\n",
                          PresentReq->Width, PresentReq->Height,
                          PresentReq->DstX, PresentReq->DstY,
                          (ULONG)OpStatus);
            }
            break;
        }

        case PS4GPU_ESCAPE_OP_UVD_H264_FRAME:
        {
            const PS4GPU_ESCAPE_UVD_H264_FRAME *Request = Data;
            C_ASSERT(sizeof(*Request) == 504);
            ExpectedSize = sizeof(*Request);
            if (Hdr->Size != ExpectedSize || DataSize != ExpectedSize)
                return STATUS_INFO_LENGTH_MISMATCH;
            if (Hdr->Reserved != 0 || OwnerDevice == NULL || !Ps4UvdValidFrameTransfer(&Request->Frame))
                return STATUS_INVALID_PARAMETER;

            OpStatus = Ps4HwHandleUvdFrame(Hw, Uvd, OwnerDevice, OwnerPid, &Request->Frame);
            break;
        }

        case PS4GPU_ESCAPE_OP_UVD_H264_RESERVE:
        case PS4GPU_ESCAPE_OP_UVD_H264_RELEASE:
        {
            PS4GPU_ESCAPE_UVD_H264_SESSION *Request = Data;
            const BOOLEAN Reserve = Hdr->Op == PS4GPU_ESCAPE_OP_UVD_H264_RESERVE;
            C_ASSERT(sizeof(*Request) == 40);
            ExpectedSize = sizeof(*Request);
            if (Hdr->Size != ExpectedSize || DataSize != ExpectedSize)
                return STATUS_INFO_LENGTH_MISMATCH;
            if (Hdr->Reserved != 0 || OwnerDevice == NULL)
                return STATUS_INVALID_PARAMETER;
            if (Reserve ?
                    (Request->Session != 0 ||
                     Ps4UvdGetPackedNv12Bytes(Request->CodedWidth, Request->CodedHeight) == 0 ||
                     ((Request->CodedWidth | Request->CodedHeight) & 15) != 0 ||
                     Request->MaxBitstreamBytes == 0 ||
                     Request->MaxBitstreamBytes > PS4_UVD_H264_MAX_TRANSFER_BYTES) :
                    (Request->Session == 0 || Request->CodedWidth || Request->CodedHeight ||
                     Request->MaxBitstreamBytes))
                return STATUS_INVALID_PARAMETER;

            OpStatus = Ps4HwUvdReservation(Hw, OwnerDevice, OwnerPid, Request);
            break;
        }

        case PS4GPU_ESCAPE_OP_VCE_H264_FRAME:
        {
            PS4GPU_ESCAPE_VCE_H264_FRAME *Request = Data;
            ExpectedSize = sizeof(*Request);
            if (Hdr->Size != ExpectedSize || DataSize != ExpectedSize)
                return STATUS_INFO_LENGTH_MISMATCH;
            if (Hdr->Reserved != 0 || OwnerDevice == NULL ||
                !Ps4VceValidFrameTransfer(&Request->Frame))
                return STATUS_INVALID_PARAMETER;
            OpStatus = Ps4HwHandleVceFrame(Hw, Uvd, OwnerDevice, OwnerPid, &Request->Frame);
            break;
        }

        case PS4GPU_ESCAPE_OP_VCE_H264_RESERVE:
        case PS4GPU_ESCAPE_OP_VCE_H264_RELEASE:
        {
            PS4GPU_ESCAPE_VCE_H264_SESSION *Request = Data;
            const BOOLEAN Reserve =
                Hdr->Op == PS4GPU_ESCAPE_OP_VCE_H264_RESERVE;
            const PS4_VCE_H264_CONFIG Zero = {0};
            ExpectedSize = sizeof(*Request);
            if (Hdr->Size != ExpectedSize || DataSize != ExpectedSize)
                return STATUS_INFO_LENGTH_MISMATCH;
            if (Hdr->Reserved != 0 || OwnerDevice == NULL)
                return STATUS_INVALID_PARAMETER;
            if (Reserve ?
                    (Request->Session != 0 || !Ps4VceValidH264Config(&Request->Config)) :
                    (Request->Session == 0 ||
                     RtlCompareMemory(&Request->Config, &Zero, sizeof(Zero)) != sizeof(Zero)))
                return STATUS_INVALID_PARAMETER;
            OpStatus = Ps4HwVceReservation(Hw, OwnerDevice, OwnerPid, Request);
            break;
        }

        default:
            Hdr->Status = STATUS_INVALID_PARAMETER;
            return STATUS_INVALID_PARAMETER;
    }

    Hdr->Size = ExpectedSize;
    Hdr->Status = OpStatus;
    return STATUS_SUCCESS;
}
