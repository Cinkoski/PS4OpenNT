/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD CIK GMC v7.0 memory controller, GART, GPUVM, VRAM/WB
 *              allocators, MMIO/SMC helpers, and Liverpool SCLK unlock
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ntddk.h>

#ifdef PS4GPU_RESERVE_WDDM_VRAM
#include "ps4_vram_reservation.h"
#endif

#define PS4_GMC7_GART_SIZE_BYTES        (256ULL * 1024ULL * 1024ULL) /* 256 MiB */
#define PS4_GMC7_GART_PAGE_COUNT        (PS4_GMC7_GART_SIZE_BYTES >> 12)
#define PS4_GMC7_WB_SLOTS               1024UL
#define PS4_GMC7_MAX_VMIDS              16UL /* VMID 0 = GART, 1..15 = GPUVM */

VOID
Ps4Gmc7VmFlushRegisters(
    _In_ ULONG VmId,
    _Out_ PULONG BaseRegister,
    _Out_ PULONG InvalidateRegister);
#define PS4_GMC7_DMA_MAX_ADDR           0x000000FFFFFFFFFFULL /* 40-bit MC/DMA */
#define PS4_GMC7_PAGE_ADDR_MASK         0x000000FFFFFFF000ULL
#define PS4_GMC7_VM_PTE_VALID           (1ULL << 0)
#define PS4_GMC7_VM_PTE_SYSTEM          (1ULL << 1)
#define PS4_GMC7_VM_PTE_SNOOPED         (1ULL << 2)
#define PS4_GMC7_VM_PTE_READABLE        (1ULL << 5)
#define PS4_GMC7_VM_PTE_WRITEABLE       (1ULL << 6)
#define PS4_GMC7_VM_PTE_MTYPE_UC        (0ULL << 7)
#define PS4_GMC7_VM_PTE_MTYPE_NC        (1ULL << 7)

#define PS4_GPU_ALLOC_DOMAIN_VRAM       1UL
#define PS4_GPU_ALLOC_DOMAIN_GTT        2UL

#define PS4_GMC7_MAX_VRAM_BLOCKS        512UL

typedef struct _PS4_VRAM_BLOCK
{
    ULONGLONG Offset;
    ULONGLONG Size;
    BOOLEAN   InUse;
} PS4_VRAM_BLOCK, *PPS4_VRAM_BLOCK;

typedef struct _PS4_GPU_ALLOC
{
    ULONG     Domain;
    ULONGLONG Size;
    ULONGLONG CpuPhys;      /* VRAM physical addr (VRAM) or base phys (GTT contiguous) */
    ULONGLONG GpuMcAddr;    /* GPU MC addr (VRAM MC or GART MC) */
    PVOID     CpuVa;        /* Kernel VA mapping (WC for VRAM when mapped, Cached for GTT) */
    ULONG     GartStartPage;
    ULONG     PageCount;
    BOOLEAN   CpuVaMapped;
} PS4_GPU_ALLOC, *PPS4_GPU_ALLOC;

/* 2-level CIK GPUVM page directory for VMID 1..15 (32-bit page space -> 40-bit VA, 1 TiB) */
#define PS4_GPUVM_PDE_COUNT             1024UL  /* 1024 * 2 MiB = 2 GiB initial GPUVA per VM */
#define PS4_GPUVM_PT_ENTRIES            512UL   /* 512 * 4 KiB = 2 MiB per page table */
#define PS4_GPUVM_WDDM_INDEX_BITS       9UL
#define PS4_GPUVM_WDDM_BYTES            ((ULONGLONG)PS4_GPUVM_PT_ENTRIES * PS4_GPUVM_PT_ENTRIES * PAGE_SIZE)
#define PS4_GPUVM_MAX_PFN               (PS4_GPUVM_PDE_COUNT * PS4_GPUVM_PT_ENTRIES)
#define PS4_GPUVM_MAX_BYTES             ((ULONGLONG)PS4_GPUVM_MAX_PFN << PAGE_SHIFT)

typedef struct _PS4_GPU_VM
{
    BOOLEAN       Active;
    BOOLEAN       MutationPending;
    BOOLEAN       RootQuarantined;
    ULONG         VmId;                 /* 1..15 */
    HANDLE        OwnerPid;
    PVOID         OwnerDevice;
    LONG          InFlightSubmits;
    ULONGLONG     LastGfxFence;
    ULONGLONG     LastComputeFence;
    ULONGLONG     LastSdmaFence;
    PS4_GPU_ALLOC PageDir;              /* 1024 PDEs = 8 KiB in VRAM */
    PS4_GPU_ALLOC *PageTables;          /* Array[PS4_GPUVM_PDE_COUNT] allocated lazily */
} PS4_GPU_VM, *PPS4_GPU_VM;

typedef struct _PS4_GMC7_STATE
{
    volatile UCHAR *MmioBase;
    ULONG           MmioLength;
    USHORT          PciDeviceId;
    BOOLEAN         Initialized;
    BOOLEAN         GartReady;
    BOOLEAN         GartMdlInvalidationFailed;
    BOOLEAN         UnsnoopedSlab;      /* WddmUnsnoopedRam: the WDDM RAM segment is write-combined */
    volatile LONG   DmaAdmissionState;
    BOOLEAN         ClkUnlocked;
    ULONG           SclkMhz;

    ULONGLONG       VramPhysBase;       /* e.g. 0x100000000 */
    ULONGLONG       VramSize;           /* e.g. 0x40000000 (1 GiB) */
    ULONGLONG       McFbBase;           /* e.g. 0xf00000000 */
    ULONGLONG       McFbSize;
    ULONGLONG       GartMcBase;         /* e.g. 0xf40000000 */
    ULONGLONG       GartSize;           /* 256 MiB */
#ifdef PS4GPU_RESERVE_WDDM_VRAM
    PS4_VRAM_RESERVATION WddmVramReserve;
#endif

    /* VRAM block allocator */
    KMUTEX          AllocLock;
    PS4_VRAM_BLOCK  VramBlocks[PS4_GMC7_MAX_VRAM_BLOCKS];
    ULONG           VramBlockCount;
    ULONGLONG       VramFreeBytes;

    /* GART page table in VRAM + allocation bitmap */
    PS4_GPU_ALLOC   GartPtAlloc;
    PULONGLONG      GartPtVa;           /* CPU-mapped GART PTE array (65536 * 8 = 512 KiB) */
    PULONG          GartBitmap;         /* 1 bit per 4 KiB GART page */
    ULONG           GartBitmapWords;
    ULONG           GartUsedPages;      /* Usage telemetry, under AllocLock. */
    ULONG           GartPeakUsedPages;
    ULONG           GartPeakEndPage;
    ULONG           GartFailedFits;
    PS4_GPU_ALLOC   GartQuarantinedAlloc; /* Failed GTT allocation retained under AllocLock. */

    /* Dummy scratch page for unmapped GART PTEs and VM fault defaults */
    PVOID           DummyPageVa;
    ULONGLONG       DummyPagePhys;

    /* Dedicated 4 KiB VRAM scratch page for MC_VM_SYSTEM_APERTURE_DEFAULT_ADDR */
    PS4_GPU_ALLOC   VramScratchAlloc;

    /* Writeback (WB) coherent 4 KiB page mapped into GART */
    PS4_GPU_ALLOC   WbAlloc;
    volatile ULONG *WbVa;
    ULONGLONG       WbGpuAddr;
    ULONG           WbUsedMask[PS4_GMC7_WB_SLOTS / 32UL];

    /* GPUVM table for VMIDs 1..15 */
    PS4_GPU_VM      Vms[PS4_GMC7_MAX_VMIDS];
    PS4_GPU_ALLOC   IdleVmPageDir;
    PS4_GPU_ALLOC   SdmaSelfTestVram;
    PS4_GPU_ALLOC   SdmaSelfTestResult;
    PS4_GPU_ALLOC   SdmaVmProbeVram;
    PS4_GPU_ALLOC   SdmaVmProbeResult;
    PS4_GPU_ALLOC   WddmVmProbeGart;
    PVOID           WddmVmProbeSystemPage;
    PS4_GPU_ALLOC   UvdAliasPages;
    PS4_GPU_ALLOC   UvdAliasDirectory;
    BOOLEAN         UvdAliasVmidReserved; /* Protected by AllocLock. */
} PS4_GMC7_STATE, *PPS4_GMC7_STATE;

BOOLEAN
Ps4Gmc7AcquireDmaAdmission(
    _Inout_ PPS4_GMC7_STATE Gmc);

static __inline NTSTATUS
Ps4Gmc7AcquireDmaAdmissionStatus(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    if (Ps4Gmc7AcquireDmaAdmission(Gmc))
        return STATUS_SUCCESS;

    return Gmc != NULL && !Gmc->GartMdlInvalidationFailed
        ? STATUS_DEVICE_BUSY
        : STATUS_DEVICE_NOT_READY;
}

VOID
Ps4Gmc7ReleaseDmaAdmission(
    _Inout_ PPS4_GMC7_STATE Gmc);

BOOLEAN
Ps4Gmc7SealDmaAdmission(
    _Inout_ PPS4_GMC7_STATE Gmc);

VOID
Ps4Gmc7UnsealDmaAdmission(
    _Inout_ PPS4_GMC7_STATE Gmc);

/* Serializes alternate access to the shared MM_INDEX/MM_DATA pair. */
VOID
Ps4Gmc7AcquireIndirectAccess(_Out_ PKIRQL OldIrql);

VOID
Ps4Gmc7ReleaseIndirectAccess(_In_ KIRQL OldIrql);

/* Register accessors (dword register offset, NOT byte offset; handles >=0x40000 via MM_INDEX/DATA) */
ULONG
Ps4RegRead32(
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ ULONG RegDword);

VOID
Ps4RegWrite32(
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ ULONG RegDword,
    _In_ ULONG Value);

ULONG
Ps4SmcRead32(
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ ULONG SmcRegAddr);

VOID
Ps4SmcWrite32(
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ ULONG SmcRegAddr,
    _In_ ULONG Value);

/* Liverpool SCLK 800 MHz unlock (MIT liverpool_clk.c logic; safe no-op on non-Liverpool) */
NTSTATUS
Ps4ClkUnlockLiverpool(
    _Inout_ PPS4_GMC7_STATE Gmc);

/* GMC v7.0 lifecycle */
NTSTATUS
Ps4Gmc7Init(
    _Out_ PPS4_GMC7_STATE Gmc,
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ USHORT PciDeviceId,
    _In_ ULONGLONG VramPhysBase,
    _In_ ULONGLONG VramSize,
    _In_ ULONGLONG ReservedDisplayOffset,
    _In_ ULONGLONG ReservedDisplaySize);

VOID
Ps4Gmc7Shutdown(
    _Inout_ PPS4_GMC7_STATE Gmc);

/* HDP + VM TLB flush */
VOID
Ps4Gmc7FlushHdp(
    _In_ PPS4_GMC7_STATE Gmc);

VOID
Ps4Gmc7FlushGartTlb(
    _Inout_ PPS4_GMC7_STATE Gmc);

NTSTATUS
Ps4Gmc7ConfirmGartTlb(
    _Inout_ PPS4_GMC7_STATE Gmc);

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
NTSTATUS
Ps4Gmc7ConfirmGartForGfxReset(
    _Inout_ PPS4_GMC7_STATE Gmc);
#endif

/* Boot diagnostic only; call before exposing GPUVM to submitters. */
NTSTATUS
Ps4Gmc7ProbeUvdTlb(
    _Inout_ PPS4_GMC7_STATE Gmc);

typedef NTSTATUS (*PS4_GMC7_PREPARE_UVD_ALIAS_PAGES)(
    _Inout_updates_bytes_(2 * PAGE_SIZE) PVOID Pages);
typedef NTSTATUS (*PS4_GMC7_RUN_UVD_ALIAS)(
    _In_ PVOID Context, _In_ ULONGLONG RingAddress, _In_ ULONG VmId);

NTSTATUS
Ps4Gmc7ProbeUvdAlias(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ PS4_GMC7_PREPARE_UVD_ALIAS_PAGES PreparePages,
    _In_opt_ PS4_GMC7_RUN_UVD_ALIAS RunAndStop,
    _In_opt_ PVOID Context);

/* VRAM and GTT allocations */
NTSTATUS
Ps4Gmc7VramAlloc(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG Size,
    _In_ ULONGLONG Alignment,
    _In_ BOOLEAN MapCpuVa,
    _Out_ PPS4_GPU_ALLOC Alloc);

VOID
Ps4Gmc7VramFree(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_GPU_ALLOC Alloc);

#ifdef PS4GPU_RESERVE_WDDM_VRAM
NTSTATUS
Ps4Gmc7ReserveWddmVram(
    _Inout_ PPS4_GMC7_STATE Gmc);
#endif

NTSTATUS
Ps4Gmc7GttAlloc(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG Size,
    _In_ BOOLEAN ZeroInit,
    _Out_ PPS4_GPU_ALLOC Alloc);

VOID
Ps4Gmc7GttFree(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_GPU_ALLOC Alloc);

/* Caller owns the backing; a failed map may require retaining it. */
NTSTATUS
Ps4Gmc7GartMapExternalContiguous(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG BasePhys,
    _In_ ULONGLONG Size,
    _Out_ PPS4_GPU_ALLOC Alloc,
    _Out_ PBOOLEAN RetainBacking);

/* Retain backing through successful unmap, or if a failed map sets RetainBacking. */
NTSTATUS
Ps4Gmc7GartMapExternalMdl(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ PMDL Mdl,
    _In_ ULONG Offset,
    _In_ ULONG Size,
    _In_ BOOLEAN Writable,
    _Out_ PPS4_GPU_ALLOC Alloc,
    _Out_ PULONGLONG DmaAddress,
    _Out_ PBOOLEAN RetainBacking);

/* Detach after DMA drains. On error the mapping's slots and backing stay owned. */
NTSTATUS
Ps4Gmc7GartUnmapExternal(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_GPU_ALLOC Alloc);

struct _PS4GPU_ESCAPE_QUERY_GART;

NTSTATUS
Ps4Gmc7QueryGart(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ struct _PS4GPU_ESCAPE_QUERY_GART *Request);

/* Writeback (WB) slot allocation */
NTSTATUS
Ps4Gmc7WbAlloc(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Out_ PULONG SlotIndex);

VOID
Ps4Gmc7WbFree(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG SlotIndex);

ULONG
Ps4Gmc7WbRead32(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG SlotIndex);

VOID
Ps4Gmc7WbWrite32(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG SlotIndex,
    _In_ ULONG Value);

ULONGLONG
Ps4Gmc7WbGpuAddr(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG SlotIndex);

/* Per-process GPUVM (VMIDs 1..15) */
NTSTATUS
Ps4Gmc7VmCreate(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Out_ PULONG OutVmId);

NTSTATUS
Ps4Gmc7VmDestroy(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId);

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
NTSTATUS
Ps4Gmc7FlushProbeTables(
    _In_ PPS4_GMC7_STATE Gmc);

NTSTATUS
Ps4Gmc7CheckProbeVmState(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG VmId,
    _In_ ULONGLONG RootMc,
    _In_ BOOLEAN Flat,
    _In_ ULONG SavedDisable);

/* Boot probe only, with drained engines and private roots. */
NTSTATUS
Ps4Gmc7SetIsolationProbeMask(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PULONG SavedDisable,
    _In_ BOOLEAN Restore);

/* Context1 depth is shared by VMIDs 1-15. Use only before publication. */
NTSTATUS
Ps4Gmc7BeginFlatProbe(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Out_ PULONG SavedControl);

NTSTATUS
Ps4Gmc7EndFlatProbe(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG SavedControl);

NTSTATUS
Ps4Gmc7PrepareGartProbe(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ BOOLEAN Bind,
    _In_ BOOLEAN EnableMaskedVmid,
    _Out_ PULONG SavedControl,
    _Out_ PULONG SavedDisable);

NTSTATUS
Ps4Gmc7RestoreGartProbe(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG SavedControl,
    _In_ ULONG SavedDisable,
    _In_ BOOLEAN DmaRetired);

/* Boot probe only. RequestedVmId == 0 selects a free VMID; otherwise no fallback.
 * A nonzero OutVmId on failure identifies a quarantined root that still owns
 * its backing. Keep the VRAM reservation private on any failure. */
NTSTATUS
Ps4Gmc7VmBindReservedRoot(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG RootMc,
    _In_ ULONG RequestedVmId,
    _In_ BOOLEAN Flat,
    _In_ BOOLEAN IsolationProbe,
    _Out_ PULONG OutVmId);

NTSTATUS
Ps4Gmc7VmInvalidateReservedRoot(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId);

NTSTATUS
Ps4Gmc7VmReleaseReservedRoot(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId,
    _In_ BOOLEAN DmaRetired);
#endif

BOOLEAN
Ps4Gmc7EncodeVmEntry(
    _In_ ULONGLONG Address,
    _In_ ULONGLONG Flags,
    _Out_ PULONGLONG Entry);

NTSTATUS
Ps4Gmc7VmMap(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId,
    _In_ ULONGLONG GpuVa,
    _In_ const PS4_GPU_ALLOC *Alloc,
    _In_ ULONGLONG AllocOffset,
    _In_ ULONGLONG Size,
    _In_ ULONG Flags);

NTSTATUS
Ps4Gmc7VmUnmap(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId,
    _In_ ULONGLONG GpuVa,
    _In_ ULONGLONG Size);

NTSTATUS
Ps4Gmc7VmUnmapAlloc(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId,
    _In_ const PS4_GPU_ALLOC *Alloc);
