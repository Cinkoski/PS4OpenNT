/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Phase 2/3 hardware acceleration coordinator (GMC7 + sDMA + GFX7
 *              + IH v2.4 + 2D sDMA + GFX3D/Compute) and WDDM D3DKMTEscape
 *              command/BO/VM/3D/2D dispatcher
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ntddk.h>
#include <windef.h>
#include <ps4/ps4gpu_uapi.h>
#include "ps4_dce8.h"
#include "ps4_gmc7.h"
#include "ps4_sdma.h"
#include "ps4_gfx7.h"
#include "ps4_ih.h"
#include "ps4_2d.h"
#include "ps4_gfx3d.h"

#define PS4_HW_MAX_BO_HANDLES           256UL
#define PS4_HW_MAX_UVD_RESERVATIONS      16UL
#define PS4_HW_MAX_VCE_RESERVATIONS      PS4_VCE_H264_MAX_SESSIONS

typedef enum _PS4_HW_RING_TYPE
{
    PS4_HW_RING_NONE = 0,
    PS4_HW_RING_GFX = 1,
    PS4_HW_RING_COMPUTE = 2,
    PS4_HW_RING_SDMA = 3
} PS4_HW_RING_TYPE;

typedef struct _PS4_HW_BO_ENTRY
{
    BOOLEAN       InUse;
    BOOLEAN       DestroyPending;
    ULONG         Handle;
    ULONG         Flags;
    HANDLE        OwnerPid;
    PVOID         OwnerDevice;
    LONG          RefCount;
    ULONG         MappedVmMask;
    ULONGLONG     LastGfxFence;
    ULONGLONG     LastComputeFence;
    ULONGLONG     LastSdmaFence;
    PMDL          UserMdl;
    PVOID         UserVa;
    PEPROCESS     UserMapProcess;
    PS4_GPU_ALLOC Alloc;
} PS4_HW_BO_ENTRY, *PPS4_HW_BO_ENTRY;

typedef struct _PS4_HW_UVD_RESERVATION
{
    ULONG Session;
    HANDLE OwnerPid;
    PVOID OwnerDevice;
    ULONG CodedWidth, CodedHeight, MaxBitstreamBytes;
} PS4_HW_UVD_RESERVATION;

typedef struct _PS4_HW_VCE_RESERVATION
{
    ULONG Session;
    HANDLE OwnerPid;
    PVOID OwnerDevice;
    PS4_VCE_H264_CONFIG Config;
} PS4_HW_VCE_RESERVATION;

typedef struct _PS4_HW_STATE
{
    BOOLEAN         Initialized;
    BOOLEAN         Stopping;       /* BO admission closed under BoLock */
    NTSTATUS        InitStatus;
    USHORT          PciVendorId;
    USHORT          PciDeviceId;

    PPS4_DCE8_STATE Dce8;
    PS4_GMC7_STATE  Gmc;
    PS4_SDMA_STATE  Sdma;
    PS4_GFX7_STATE  Gfx;
    PS4_IH_STATE    Ih;
    PS4_2D_STATE    Engine2d;
    PS4_GFX3D_STATE Gfx3d;

    KMUTEX          BoLock;
    ULONG           NextBoHandle;
    PS4_HW_BO_ENTRY Bos[PS4_HW_MAX_BO_HANDLES];
    ULONG           LastUvdSession;
    PS4_HW_UVD_RESERVATION UvdReservations[PS4_HW_MAX_UVD_RESERVATIONS];
    ULONG           LastVceSession;
    PS4_HW_VCE_RESERVATION VceReservations[PS4_HW_MAX_VCE_RESERVATIONS];
} PS4_HW_STATE, *PPS4_HW_STATE;

/*
 * Non-fatal Phase 2/3 hardware bring-up (called after DCE8 + HDMI are live).
 * Initializes GMC v7.0 + Liverpool 800 MHz SCLK unlock, sDMA v2.4 + self-test,
 * GFX v7.1 + PM4 ring self-test, CIK IH v2.4 (configured disabled until
 * StartScanout enables interrupts), 2D sDMA presenter, and GFX3D/Compute
 * pipeline + smoke test. Any failure is recorded while leaving Phase 1 DCE8
 * display untouched.
 */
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
    _In_opt_ PPS4_DCE8_STATE Dce8);

NTSTATUS
Ps4HwShutdown(
    _Inout_ PPS4_HW_STATE Hw);

/* Acquire a referenced snapshot of a BO owned by OwnerPid/OwnerDevice */
NTSTATUS
Ps4HwAcquireBo(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG BoHandle,
    _In_ HANDLE OwnerPid,
    _In_opt_ PVOID OwnerDevice,
    _Out_ PPS4_GPU_ALLOC OutAlloc);

/* Acquire a referenced BO snapshot plus its last GFX ring fence under BoLock */
NTSTATUS
Ps4HwAcquireBoEx(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG BoHandle,
    _In_ HANDLE OwnerPid,
    _In_opt_ PVOID OwnerDevice,
    _Out_ PPS4_GPU_ALLOC OutAlloc,
    _Out_opt_ PULONGLONG OutLastGfxFence);

/* Acquire a referenced BO snapshot plus its last GFX and sDMA ring fences under BoLock */
NTSTATUS
Ps4HwAcquireBoFences(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG BoHandle,
    _In_ HANDLE OwnerPid,
    _In_opt_ PVOID OwnerDevice,
    _Out_ PPS4_GPU_ALLOC OutAlloc,
    _Out_opt_ PULONGLONG OutLastGfxFence,
    _Out_opt_ PULONGLONG OutLastSdmaFence);

/* Release a BO reference, record ring fence, and free backing memory if deferred */
VOID
Ps4HwReleaseBo(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONG BoHandle,
    _In_ PS4_HW_RING_TYPE Ring,
    _In_ ULONGLONG Fence);

/* Prepare GPU-side POLL_REG_MEM wait (or CPU wait on wrap) for sDMA after GFX7 */
NTSTATUS
Ps4HwPrepareWaitGfxForSdma(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ ULONGLONG LastGfxFence,
    _Out_ PULONGLONG OutWaitMemGpuAddr,
    _Out_ PULONG OutWaitMemRef);

/* Destroy all BOs and VMs owned by a WDDM device on DxgkDdiDestroyDevice */
VOID
Ps4HwCleanupDeviceResources(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_opt_ HANDLE OwnerPid);

VOID
Ps4HwForgetUvdReservation(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ ULONG Session);

VOID
Ps4HwForgetVceReservation(
    _Inout_ PPS4_HW_STATE Hw,
    _In_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ ULONG Session);

struct _PS4_UVD_BOOT_BUFFERS;
struct _PS4_VCE_BOOT_BUFFERS;

/* Non-null only for a live workspace whose lifetime and submission are
 * serialized by the platform. This does not transfer DMA ownership. */
typedef struct _PS4_HW_UVD_EXECUTION
{
    struct _PS4_UVD_BOOT_BUFFERS *Owner;
    struct _PS4_VCE_BOOT_BUFFERS *VceOwner;
    ULONG CpuSignature;
} PS4_HW_UVD_EXECUTION;

/* Boot-only diagnostic. Owner is an opaque, unique token with no user handle.
 * The caller releases the reservation and BOs via Ps4HwCleanupDeviceResources. */
NTSTATUS
Ps4HwReserveUvdProbe(PPS4_HW_STATE Hw, PVOID Owner, ULONG CodedWidth, ULONG CodedHeight,
                     ULONG MaxBitstreamBytes, PULONG Session);

NTSTATUS
Ps4HwRunUvdFrameProbe(PPS4_HW_STATE Hw, const PS4_HW_UVD_EXECUTION *Uvd, PVOID Owner,
                      PS4_UVD_H264_FRAME_TRANSFER *Frame, const UCHAR *Slice, PUCHAR Nv12, ULONG Nv12Bytes);

/* Handle PS4GPU_ESCAPE_MAGIC WDDM private escape requests */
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
    _In_ ULONG DataSize);
