/*
 * PROJECT:     LiberNT PlayStation 4 GPU Display Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     WDDM platform provider for PS4 AMD Liverpool/Gladius GPUs
 *              over the shared LiberNT software GPU engine
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "softgpu.h"
#include "ps4_log.h"
#include "softgpu_2d_core.h"
#include "vsync_policy_core.h"
#include "ps4_dce8.h"
#include "ps4_hdmi.h"
#include "ps4_hw.h"
#include "ps4_vram_window.h"
#include "ps4_flip_core.h"
#include "ps4_uvd.h"
#include "ps4_fw.h"
#include "ps4_uvd_test_idr.h"
#include "ps4_wddm_dma.h"
#include "ps4_wddm_state_core.h"
#include <ps4/ps4_formats.h>
#include <ps4/ps4gpu_model.h>
#include <ps4/ps4warmdma.h>
#include <ps4/rxgkvidmmtransfer.h>
#include <intrin.h>

#define PS4GPU_TAG                      'G4SP'

/* PCI BAR resource classification thresholds for AMD Liverpool/Gladius */
#define PS4GPU_MIN_VRAM_BAR_SIZE        (64ULL * 1024ULL * 1024ULL)
#define PS4GPU_MIN_MMIO_BAR_SIZE        (64UL * 1024UL)
#define PS4GPU_MAX_MMIO_BAR_SIZE        (1024UL * 1024UL)

#define PS4GPU_MC_VM_FB_LOCATION_REG    0x0809UL
#define PS4GPU_MC_VM_FB_OFFSET_REG      0x081AUL
#define PS4GPU_CONFIG_MEMSIZE_REG       0x150AUL

/* VRAM reservation & hardware cursor geometry (64x64 ARGB8888 = 16 KiB) */
#define PS4GPU_VRAM_SLAB_LARGE          (64ULL * 1024ULL * 1024ULL)
#define PS4GPU_SCANOUT_SIZE_LARGE       (32ULL * 1024ULL * 1024ULL)
#define PS4GPU_SCANOUT_SIZE_SMALL       (16ULL * 1024ULL * 1024ULL)
#define PS4GPU_FALLBACK_VRAM_OFFSET     (32ULL * 1024ULL * 1024ULL)
#define PS4GPU_BAR0_SAFE_OFFSET_THRESH  (256ULL * 1024ULL * 1024ULL)
#define PS4GPU_CURSOR_WIDTH             64UL
#define PS4GPU_CURSOR_HEIGHT            64UL
#define PS4GPU_CURSOR_BUFFER_SIZE       (PS4GPU_CURSOR_WIDTH * PS4GPU_CURSOR_HEIGHT * sizeof(ULONG))

/* Display mode bounds & timing constants */
#define PS4GPU_DEFAULT_WIDTH            1920UL
#define PS4GPU_DEFAULT_HEIGHT           1080UL
#define PS4GPU_MIN_WIDTH                640UL
#define PS4GPU_MIN_HEIGHT               480UL
#define PS4GPU_MAX_WIDTH                3840UL
#define PS4GPU_MAX_HEIGHT               2160UL
#define PS4GPU_VBLANK_TIMEOUT_MS        25UL
#define PS4GPU_FLIP_TIMEOUT_MS          50UL
#define PS4GPU_VBLANK_MIN_PERIOD_US     4000ULL
#define PS4GPU_VBLANK_MAX_PERIOD_US     50000ULL

#if defined(PS4GPU_ENABLE_VIDMM_VRAM) && (PS4GPU_WDDM_TARGET_LEVEL >= 2000)
typedef struct _PS4_WDDM_TABLE_TRACKING
{
    ULONG SlotCount;
    ULONG SeenChildWordCount;
    PS4_WDDM_TABLE_OWNER *Owners;
    PULONG SeenChildren;
    UCHAR Storage[1];
} PS4_WDDM_TABLE_TRACKING;

static BOOLEAN Ps4GpuCanPublishVramAfterGpuVaProbe(_Inout_ PSOFTGPU_DEVICE Device, _In_ ULONG Mode);
#endif

typedef struct _PS4GPU_UVD_EXTRA_SESSION
{
    PS4_UVD_H264_WORKSPACE Workspace;
    PVOID Device;
    HANDLE Process;
} PS4GPU_UVD_EXTRA_SESSION, *PPS4GPU_UVD_EXTRA_SESSION;

typedef struct _PS4GPU_CONTEXT
{
    /* PCI identity (Vendor/Device ID) */
    USHORT              PciVendorId;
    USHORT              PciDeviceId;
    BOOLEAN             PciIdsVerified;

    /* Copied dxgkrnl callback table available before SoftGpuStartDevice completes */
    DXGK_INTERFACE      DxgkInterface;
    BOOLEAN             InterruptIsMsi;
    ULONGLONG           LastHardwareVsync;
    ULONGLONG           LastTimerVsync;
    BOOLEAN             VsyncOnHardware;

    /* PCI BAR0 (VRAM aperture) and BAR5 (DCE8/GPU MMIO registers) */
    PHYSICAL_ADDRESS    Bar0Phys;
    ULONGLONG           Bar0Size;
    PHYSICAL_ADDRESS    Bar5Phys;
    ULONG               Bar5Size;
    ULONG               Bar4IoBase;
    ULONG               Bar4IoSize;
    PUCHAR              Mmio;

    /* Reserved VRAM slab partitioned into scanout window + 16 KiB HW cursor */
    PHYSICAL_ADDRESS    VramSlabPhys;
    ULONGLONG           VramSlabSize;
    PHYSICAL_ADDRESS    ScanoutPhys;
    ULONGLONG           ScanoutMcAddr;
    ULONGLONG           ScanoutSize;
    PS4_FLIP_STATE      Flip; /* Protected by Device->ScanoutMutex. */
    PHYSICAL_ADDRESS    CursorPhys;
    ULONG               CursorSize;
    PVOID               CursorVa;
    BOOLEAN             AdoptedBootPrimary;
    BOOLEAN             CursorReady;
    ULONG               CursorShapeGeneration;

    /* Hardware sub-modules */
    PS4_DCE8_STATE      Dce8;
    PS4_HDMI_STATE      Hdmi;
    PS4_HW_STATE        Hw;
    PS4_WDDM_DMA_STATE  WddmDma;
    BOOLEAN             StartupDmaQuarantined;
    BOOLEAN             GfxResetProbeArmed;
#if defined(PS4GPU_ENABLE_VIDMM_VRAM) && (PS4GPU_WDDM_TARGET_LEVEL >= 2000)
    PS4_WDDM_TABLE_TRACKING *NativeTableTracking; /* Protected by Hw.Gmc.AllocLock. */
#endif
    PS4_UVD_BOOT_BUFFERS UvdBoot;
    PS4_UVD_H264_WORKSPACE UvdWorkspace;
    PS4GPU_UVD_EXTRA_SESSION UvdExtra[PS4_HW_MAX_UVD_RESERVATIONS - 1];
    KMUTEX              UvdLock;
    PVOID               UvdDevice;
    HANDLE              UvdProcess;
    BOOLEAN             UvdEnabled;
    BOOLEAN             VideoFirmwareLegalConsent;
    BOOLEAN             UvdHardwareQualified;

    /* Supported display modes indexed by SOFTGPU_DISPLAY_MODE.PlatformMode */
    ULONG               ModeCount;
    PS4_DCE8_MODE       Modes[SOFTGPU_MAX_DISPLAY_MODES];
} PS4GPU_CONTEXT, *PPS4GPU_CONTEXT;

#if defined(PS4GPU_ENABLE_VIDMM_VRAM) && (PS4GPU_WDDM_TARGET_LEVEL >= 2000)
static NTSTATUS
Ps4GpuCreateNativeTableTracking(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ ULONGLONG ReservationSize)
{
    PS4_WDDM_TABLE_TRACKING *Tracking;
    ULONGLONG SlotCount64;
    SIZE_T OwnerBytes;
    SIZE_T SeenBytes;
    SIZE_T AllocationBytes;
    ULONG SlotCount;
    ULONG SeenChildWordCount;

    if (ReservationSize == 0 || (ReservationSize & (PAGE_SIZE - 1ULL)) != 0)
        return STATUS_INVALID_PARAMETER;

    SlotCount64 = ReservationSize >> PAGE_SHIFT;
    if (SlotCount64 > MAXULONG)
        return STATUS_INSUFFICIENT_RESOURCES;
    SlotCount = (ULONG)SlotCount64;
    SeenChildWordCount = (ULONG)(((SIZE_T)SlotCount + 31U) / 32U);
    OwnerBytes = (SIZE_T)SlotCount * sizeof(PS4_WDDM_TABLE_OWNER);
    if (OwnerBytes / sizeof(PS4_WDDM_TABLE_OWNER) != SlotCount)
        return STATUS_INSUFFICIENT_RESOURCES;
    SeenBytes = (SIZE_T)SeenChildWordCount * sizeof(ULONG);
    if (OwnerBytes > MAXULONG_PTR - SeenBytes ||
        OwnerBytes + SeenBytes > MAXULONG_PTR - sizeof(PS4_WDDM_TABLE_TRACKING))
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    AllocationBytes = sizeof(PS4_WDDM_TABLE_TRACKING) + OwnerBytes + SeenBytes;
    Tracking = ExAllocatePoolZero(NonPagedPoolNx, AllocationBytes, PS4GPU_TAG);
    if (Tracking == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    Tracking->SlotCount = SlotCount;
    Tracking->SeenChildWordCount = SeenChildWordCount;
    Tracking->Owners = (PS4_WDDM_TABLE_OWNER *)(PVOID)Tracking->Storage;
    Tracking->SeenChildren = (PULONG)(Tracking->Storage + OwnerBytes);
    Context->NativeTableTracking = Tracking;
    return STATUS_SUCCESS;
}
#endif

static PS4_UVD_H264_WORKSPACE *
Ps4GpuUvdWorkspace(_In_ PPS4GPU_CONTEXT Context, _In_ ULONG Index)
{
    return Index == 0 ? &Context->UvdWorkspace : &Context->UvdExtra[Index - 1].Workspace;
}

static PVOID *
Ps4GpuUvdOwnerDevice(_In_ PPS4GPU_CONTEXT Context, _In_ ULONG Index)
{
    return Index == 0 ? &Context->UvdDevice : &Context->UvdExtra[Index - 1].Device;
}

static HANDLE *
Ps4GpuUvdOwnerProcess(_In_ PPS4GPU_CONTEXT Context, _In_ ULONG Index)
{
    return Index == 0 ? &Context->UvdProcess : &Context->UvdExtra[Index - 1].Process;
}

static ULONG
Ps4GpuFindUvdSlot(_In_ const PPS4GPU_CONTEXT Context, _In_ ULONG Session)
{
    for (ULONG Index = 0; Index < PS4_HW_MAX_UVD_RESERVATIONS; ++Index)
    {
        const PS4_UVD_H264_WORKSPACE *Workspace = Index == 0 ?
            &Context->UvdWorkspace : &Context->UvdExtra[Index - 1].Workspace;
        const PVOID Device = Index == 0 ? Context->UvdDevice : Context->UvdExtra[Index - 1].Device;
        if (Device != NULL && Workspace->Owner != NULL &&
            Workspace->Session.Description.Handle == Session)
            return Index;
    }
    return PS4_HW_MAX_UVD_RESERVATIONS;
}

static ULONG
Ps4GpuFindFreeUvdSlot(_In_ const PPS4GPU_CONTEXT Context)
{
    for (ULONG Index = 0; Index < PS4_HW_MAX_UVD_RESERVATIONS; ++Index)
    {
        const PS4_UVD_H264_WORKSPACE *Workspace = Index == 0 ?
            &Context->UvdWorkspace : &Context->UvdExtra[Index - 1].Workspace;
        if (Workspace->Owner == NULL)
            return Index;
    }
    return PS4_HW_MAX_UVD_RESERVATIONS;
}

static ULONG
Ps4GpuUvdActiveSessions(_In_ const PPS4GPU_CONTEXT Context)
{
    ULONG Active = 0;
    for (ULONG Index = 0; Index < PS4_HW_MAX_UVD_RESERVATIONS; ++Index)
        if ((Index == 0 ? Context->UvdDevice : Context->UvdExtra[Index - 1].Device) != NULL)
            ++Active;
    return Active;
}

/*
 * Standard CEA-861 and VESA DMT 60 Hz display timings.
 * Pitches are aligned to 64 pixels (256 bytes at 32bpp) for DCE8 linear scanout.
 */
static const PS4_DCE8_MODE Ps4StandardModes[] =
{
    /* 1920x1080 @ 60 Hz (CEA-861 VIC 16) */
    {
        1920, 1080, 7680, 60, 148500,
        2200, 2008, 2052,
        1125, 1084, 1089,
        TRUE, TRUE, 16
    },
    /* 1280x720 @ 60 Hz (CEA-861 VIC 4) */
    {
        1280, 720, 5120, 60, 74250,
        1650, 1390, 1430,
        750, 725, 730,
        TRUE, TRUE, 4
    },
    /* 1024x768 @ 60 Hz (VESA DMT) */
    {
        1024, 768, 4096, 60, 65000,
        1344, 1048, 1184,
        806, 771, 777,
        FALSE, FALSE, 0
    },
    /* 800x600 @ 60 Hz (VESA DMT; 832-pixel / 3328-byte aligned pitch for DCE8) */
    {
        800, 600, 3328, 60, 40000,
        1056, 840, 968,
        628, 601, 605,
        TRUE, TRUE, 0
    }
};

static ULONG
Ps4GpuAlignPitch(
    _In_ ULONG Width)
{
    /* DCE8 linear GRPH_PITCH requires 64-pixel (256-byte at 32bpp) alignment. */
    ULONG AlignedPixels = (Width + 63UL) & ~63UL;
    return AlignedPixels * SOFTGPU_DISPLAY_BYTES_PER_PIXEL;
}

static BOOLEAN
Ps4GpuDecodeMemoryResource(
    _In_ const CM_PARTIAL_RESOURCE_DESCRIPTOR *Descriptor,
    _Out_ PPHYSICAL_ADDRESS Start,
    _Out_ PULONGLONG Length)
{
    Start->QuadPart = 0;
    *Length = 0;

    if (Descriptor->Type == CmResourceTypeMemory)
    {
        *Start = Descriptor->u.Memory.Start;
        *Length = (ULONGLONG)Descriptor->u.Memory.Length;
        return TRUE;
    }

    if (Descriptor->Type == CmResourceTypeMemoryLarge)
    {
        *Start = Descriptor->u.Memory40.Start;
        if (Descriptor->Flags & CM_RESOURCE_MEMORY_LARGE_40)
            *Length = (ULONGLONG)Descriptor->u.Memory40.Length40 << 8;
        else if (Descriptor->Flags & CM_RESOURCE_MEMORY_LARGE_48)
            *Length = (ULONGLONG)Descriptor->u.Memory48.Length48 << 16;
        else if (Descriptor->Flags & CM_RESOURCE_MEMORY_LARGE_64)
            *Length = (ULONGLONG)Descriptor->u.Memory64.Length64 << 32;
        else
            return FALSE;
        return TRUE;
    }

    return FALSE;
}

static NTSTATUS
Ps4GpuFindResources(
    _In_ PDXGK_INTERFACE DxgkInterface,
    _In_ BOOLEAN VerifiedPciId,
    _Inout_ PPS4GPU_CONTEXT Context)
{
    DXGK_DEVICE_INFO DeviceInfo;
    PCM_FULL_RESOURCE_DESCRIPTOR Full;
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    BOOLEAN Bar5NonPrefetch = FALSE;
    BOOLEAN ExactBar0 = FALSE;
    BOOLEAN ExactBar5 = FALSE;
    ULONG MemResourceIndex = 0;
    ULONG FullIndex;
    ULONG Index;
    ULONG IoBar = 0, Read = 0;
    NTSTATUS Status;

    PAGED_CODE();

    if (DxgkInterface->DxgkCbGetDeviceInformation == NULL)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH)
    {
        Status = DxgkInterface->DxgkCbReadDeviceSpace(DxgkInterface->DeviceHandle,
                                                     DXGK_WHICHSPACE_CONFIG, &IoBar,
                                                     FIELD_OFFSET(PCI_COMMON_CONFIG, u.type0.BaseAddresses)
                                                         + 4 * sizeof(ULONG),
                                                     sizeof(IoBar), &Read);
        if (!NT_SUCCESS(Status) || Read != sizeof(IoBar) || IoBar == MAXULONG ||
            (IoBar & PCI_ADDRESS_IO_SPACE) == 0)
            IoBar = 0;
    }

    RtlZeroMemory(&DeviceInfo, sizeof(DeviceInfo));
    Status = DxgkInterface->DxgkCbGetDeviceInformation(
                 DxgkInterface->DeviceHandle,
                 &DeviceInfo);
    if (!NT_SUCCESS(Status) || DeviceInfo.TranslatedResourceList == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: DxgkCbGetDeviceInformation failed (0x%08lx)\n", Status);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Full = DeviceInfo.TranslatedResourceList->List;
    for (FullIndex = 0; FullIndex < DeviceInfo.TranslatedResourceList->Count; FullIndex++)
    {
        for (Index = 0; Index < Full->PartialResourceList.Count; Index++)
        {
            PHYSICAL_ADDRESS Start;
            ULONGLONG Length;
            BOOLEAN Prefetchable;
            ULONG BarIndex = MAXULONG;

            Descriptor = &Full->PartialResourceList.PartialDescriptors[Index];
            if (Index + 1UL < Full->PartialResourceList.Count)
            {
                const CM_PARTIAL_RESOURCE_DESCRIPTOR *Private =
                    &Full->PartialResourceList.PartialDescriptors[Index + 1UL];

                if (Private->Type == CmResourceTypeDevicePrivate &&
                    Private->u.DevicePrivate.Data[0] == 1 &&
                    Private->u.DevicePrivate.Data[1] < PCI_TYPE0_ADDRESSES)
                {
                    BarIndex = Private->u.DevicePrivate.Data[1];
                }
            }

            if ((BarIndex == 4 ||
                 (BarIndex == MAXULONG && IoBar != 0)) &&
                Descriptor->Type == CmResourceTypePort &&
                (Descriptor->Flags & CM_RESOURCE_PORT_IO) != 0 &&
                (BarIndex == 4 ||
                 Descriptor->u.Port.Start.QuadPart == (IoBar & PCI_ADDRESS_IO_ADDRESS_MASK)) &&
                Descriptor->u.Port.Length >= 2 * sizeof(ULONG))
            {
                Context->Bar4IoBase = (ULONG)Descriptor->u.Port.Start.QuadPart;
                Context->Bar4IoSize = Descriptor->u.Port.Length;
            }
            if (Descriptor->Type == CmResourceTypeInterrupt)
            {
                BOOLEAN IsMsi = (Descriptor->Flags & CM_RESOURCE_INTERRUPT_MESSAGE) != 0;
                if (IsMsi)
                    Context->InterruptIsMsi = TRUE;
                Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: interrupt resource: flags=0x%04x (%s) level=%lu vector=%lu\n",
                        (ULONG)Descriptor->Flags,
                        IsMsi ? "MSI" : "INTx",
                        (ULONG)Descriptor->u.Interrupt.Level,
                        (ULONG)Descriptor->u.Interrupt.Vector);
                continue;
            }

            if (!Ps4GpuDecodeMemoryResource(Descriptor, &Start, &Length))
                continue;

            Prefetchable = (Descriptor->Flags & CM_RESOURCE_MEMORY_PREFETCHABLE) != 0;
            Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: mem resource[%lu]: start=0x%I64x len=0x%I64x (%I64u KiB) flags=0x%04x type=%u\n",
                    MemResourceIndex,
                    (ULONGLONG)Start.QuadPart,
                    Length,
                    Length / 1024ULL,
                    (ULONG)Descriptor->Flags,
                    (ULONG)Descriptor->Type);
            MemResourceIndex++;

            if ((BarIndex == 0 && Length != 0) ||
                (BarIndex == MAXULONG && !ExactBar0 &&
                 Length >= PS4GPU_MIN_VRAM_BAR_SIZE &&
                 Length > Context->Bar0Size))
            {
                Context->Bar0Phys = Start;
                Context->Bar0Size = Length;
                ExactBar0 = BarIndex == 0;
            }
            else if ((BarIndex == 5 && Length != 0 && Length <= MAXULONG) ||
                     (BarIndex == MAXULONG && !ExactBar5 &&
                      Length >= PS4GPU_MIN_MMIO_BAR_SIZE &&
                      Length <= PS4GPU_MAX_MMIO_BAR_SIZE))
            {
                /* Prefer a non-prefetchable register BAR if more than one small BAR exists. */
                if (BarIndex == 5 || Context->Bar5Size == 0 ||
                    (!Prefetchable && !Bar5NonPrefetch))
                {
                    Context->Bar5Phys = Start;
                    Context->Bar5Size = (ULONG)Length;
                    Bar5NonPrefetch = !Prefetchable;
                    ExactBar5 = BarIndex == 5;
                }
            }
        }

        Full = (PCM_FULL_RESOURCE_DESCRIPTOR)
                   &Full->PartialResourceList.PartialDescriptors[Full->PartialResourceList.Count];
    }

    if (Context->Bar5Size == 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: required PCI BAR5 MMIO missing (BAR0 size=0x%I64x, BAR5 size=0x%lx)\n",
                Context->Bar0Size,
                Context->Bar5Size);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: PCI BAR0 candidate=0x%I64x (%I64u MiB), BAR5 MMIO=0x%I64x (%lu KiB)\n",
            (ULONGLONG)Context->Bar0Phys.QuadPart,
            Context->Bar0Size / (1024ULL * 1024ULL),
            (ULONGLONG)Context->Bar5Phys.QuadPart,
            Context->Bar5Size / 1024UL);
    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4GpuReadPciIds(
    _In_ PDXGK_INTERFACE DxgkInterface,
    _Inout_ PPS4GPU_CONTEXT Context)
{
    PS4GPU_CORE_PCI_PROFILE Profile;
    USHORT Ids[2] = { 0, 0 };
    ULONG BytesRead = 0;
    NTSTATUS Status;

    PAGED_CODE();

    Context->PciVendorId = 0;
    Context->PciDeviceId = 0;

    if (DxgkInterface == NULL || DxgkInterface->DxgkCbReadDeviceSpace == NULL)
        return FALSE;

    Status = DxgkInterface->DxgkCbReadDeviceSpace(DxgkInterface->DeviceHandle,
                                                  DXGK_WHICHSPACE_CONFIG,
                                                  Ids,
                                                  0,
                                                  sizeof(Ids),
                                                  &BytesRead);
    if (NT_SUCCESS(Status) && BytesRead == sizeof(Ids) &&
        Ids[0] != 0 && Ids[0] != 0xFFFF &&
        Ids[1] != 0 && Ids[1] != 0xFFFF)
    {
        Context->PciVendorId = Ids[0];
        Context->PciDeviceId = Ids[1];
        if (!Ps4GpuCoreLookupPciProfile(Context->PciVendorId,
                                        Context->PciDeviceId,
                                        &Profile))
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: unsupported PCI ID %04X:%04X; hardware acceleration disabled\n",
                      (ULONG)Context->PciVendorId,
                      (ULONG)Context->PciDeviceId);
            return FALSE;
        }
        Ps4GpuLog(Ps4GpuLogTrace,
                  "PS4GPU: PCI ID from config space: %04X:%04X (model=%u firmware=%u target=%u)\n",
                  (ULONG)Context->PciVendorId,
                  (ULONG)Context->PciDeviceId,
                  (ULONG)Profile.Model,
                  (ULONG)Profile.FirmwareFamily,
                  (ULONG)Ps4GpuCoreIsLiberntTarget(Context->PciVendorId,
                                                   Context->PciDeviceId));
        return TRUE;
    }

    Ps4GpuLog(Ps4GpuLogError,
              "PS4GPU: PCI config read unavailable (0x%08lx, bytes=%lu); hardware acceleration disabled\n",
            (ULONG)Status,
            BytesRead);
    return FALSE;
}

static VOID
Ps4GpuLogUvdBootState(
    _In_ const PS4GPU_CONTEXT *Context,
    _In_ BOOLEAN VerifiedPciId)
{
    int CpuId[4];
    PS4_UVD_BOOT_STATE State;
    NTSTATUS Status;

    if (!VerifiedPciId)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: UVD boot snapshot skipped: PCI identity not verified\n");
        return;
    }

    __cpuid(CpuId, 1);
    Status = Ps4UvdReadLiverpoolBootState(Context->PciVendorId,
                                        Context->PciDeviceId,
                                        (ULONG)CpuId[0],
                                        Context->Mmio,
                                        Context->Bar5Size,
                                        &State);
    if (NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: UVD boot snapshot (passive): SRBM_STATUS=0x%08lx SRBM_SOFT_RESET=0x%08lx "
                  "busy=%lu request_pending=%lu reset_asserted=%lu\n",
                  State.SrbmStatus,
                  State.SrbmSoftReset,
                  (ULONG)State.Busy,
                  (ULONG)State.RequestPending,
                  (ULONG)State.ResetAsserted);
    }
    else if (Status == STATUS_NOT_SUPPORTED)
        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: UVD boot snapshot skipped: no validated profile for PCI %04X:%04X CPUID 0x%08lx\n",
                  (ULONG)Context->PciVendorId, (ULONG)Context->PciDeviceId, (ULONG)CpuId[0]);
}

static NTSTATUS
Ps4GpuPartitionVram(
    _Inout_ PPS4GPU_CONTEXT Context)
{
    ULONGLONG Bar0Base;
    ULONGLONG Bar0Size;
    ULONGLONG SlabOffset = 0;
    ULONGLONG SlabSize;
    ULONGLONG ScanoutSize;
    ULONGLONG MaxScanoutSize;
    BOOLEAN Adopted = FALSE;

    Bar0Base = (ULONGLONG)Context->Bar0Phys.QuadPart;
    Bar0Size = Context->Bar0Size;

    if (Bar0Size < PS4GPU_CURSOR_BUFFER_SIZE + PAGE_SIZE)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    /* Reserve a 64 MiB VRAM slab when BAR0 is large enough; otherwise use what fits. */
    if (Bar0Size >= PS4GPU_VRAM_SLAB_LARGE + PS4GPU_FALLBACK_VRAM_OFFSET)
    {
        SlabSize = PS4GPU_VRAM_SLAB_LARGE;
        ScanoutSize = PS4GPU_SCANOUT_SIZE_LARGE;
    }
    else
    {
        SlabSize = min(Bar0Size, PS4GPU_VRAM_SLAB_LARGE);
        ScanoutSize = PS4GPU_SCANOUT_SIZE_SMALL;
    }

    /*
     * If DCE8 is already scanning a page-aligned primary inside BAR0 (e.g. the
     * UEFI stub's active boot framebuffer at BAR0 + 16 MiB), start the reserved
     * VRAM slab right at that offset so the first frame adopts the live scanout
     * with zero flicker and zero overlap.
     */
    if (Context->Dce8.Initialized &&
        Context->Dce8.BootPrimaryMc != 0 &&
        Context->Dce8.BootPrimaryMc >= Context->Dce8.McFbBase)
    {
        ULONGLONG BootOffset = Context->Dce8.BootPrimaryMc - Context->Dce8.McFbBase;

        if ((BootOffset & (PAGE_SIZE - 1)) == 0 &&
            BootOffset < Bar0Size &&
            Bar0Size - BootOffset >= SlabSize)
        {
            SlabOffset = BootOffset;
            Adopted = TRUE;
        }
    }

    /* Otherwise stay clear of the first 32 MiB when BAR0 is >= 256 MiB. */
    if (!Adopted)
    {
        if (Bar0Size >= PS4GPU_BAR0_SAFE_OFFSET_THRESH &&
            Bar0Size - PS4GPU_FALLBACK_VRAM_OFFSET >= SlabSize)
        {
            SlabOffset = PS4GPU_FALLBACK_VRAM_OFFSET;
        }
        else
        {
            SlabOffset = 0;
            SlabSize = min(SlabSize, Bar0Size);
        }
    }

    SlabSize &= ~(ULONGLONG)(PAGE_SIZE - 1);
    if (SlabSize <= PS4GPU_CURSOR_BUFFER_SIZE)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    MaxScanoutSize = (SlabSize - PS4GPU_CURSOR_BUFFER_SIZE) & ~(ULONGLONG)(PAGE_SIZE - 1);
    if (ScanoutSize > MaxScanoutSize)
        ScanoutSize = MaxScanoutSize;
    if (ScanoutSize > SOFTGPU_MAX_SURFACE_SIZE)
        ScanoutSize = SOFTGPU_MAX_SURFACE_SIZE;
    if (ScanoutSize == 0)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Context->VramSlabPhys.QuadPart = (LONGLONG)(Bar0Base + SlabOffset);
    Context->VramSlabSize = SlabSize;
    Context->ScanoutPhys = Context->VramSlabPhys;
    Context->ScanoutSize = ScanoutSize;
    if (!Ps4Dce8CpuPhysToMc(&Context->Dce8,
                            (ULONGLONG)Context->ScanoutPhys.QuadPart,
                            &Context->ScanoutMcAddr))
    {
        Context->ScanoutMcAddr = 0;
    }

    /* Carve out 16 KiB (64x64x4, 4 KiB-aligned) at the tail of the reserved slab. */
    Context->CursorPhys.QuadPart = (LONGLONG)(Bar0Base + SlabOffset + SlabSize - PS4GPU_CURSOR_BUFFER_SIZE);
    Context->CursorSize = PS4GPU_CURSOR_BUFFER_SIZE;
    Context->AdoptedBootPrimary = Adopted;

    ASSERT((ULONGLONG)Context->ScanoutPhys.QuadPart + Context->ScanoutSize <=
           (ULONGLONG)Context->CursorPhys.QuadPart);
    ASSERT(((ULONGLONG)Context->CursorPhys.QuadPart & (PAGE_SIZE - 1)) == 0);

    Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: VRAM layout: slab=0x%I64x (%I64u MiB), scanout=0x%I64x (%I64u MiB, adopted_boot=%u), cursor=0x%I64x (%lu B)\n",
            (ULONGLONG)Context->VramSlabPhys.QuadPart,
            Context->VramSlabSize / (1024ULL * 1024ULL),
            (ULONGLONG)Context->ScanoutPhys.QuadPart,
            Context->ScanoutSize / (1024ULL * 1024ULL),
            (ULONG)Context->AdoptedBootPrimary,
            (ULONGLONG)Context->CursorPhys.QuadPart,
            Context->CursorSize);
    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4GpuParseEdidPreferredDtd(
    _In_reads_(EdidLength) const UCHAR *Edid,
    _In_ ULONG EdidLength,
    _Out_ PPS4_DCE8_MODE Mode)
{
    const UCHAR *Dtd;
    ULONG PixelClock10Khz;
    ULONG HActive, HBlank, HFrontPorch, HSyncWidth;
    ULONG VActive, VBlank, VFrontPorch, VSyncWidth;
    ULONG HTotal, VTotal;
    ULONG PixelClockKhz, RefreshHz;
    ULONGLONG TotalPixels;
    UCHAR Flags;

    RtlZeroMemory(Mode, sizeof(*Mode));

    if (Edid == NULL || EdidLength < 128)
        return FALSE;

    /* Check EDID 1.x header signature */
    if (Edid[0] != 0x00 || Edid[1] != 0xFF || Edid[2] != 0xFF || Edid[3] != 0xFF ||
        Edid[4] != 0xFF || Edid[5] != 0xFF || Edid[6] != 0xFF || Edid[7] != 0x00)
    {
        return FALSE;
    }

    Dtd = &Edid[54];
    PixelClock10Khz = (ULONG)Dtd[0] | ((ULONG)Dtd[1] << 8);
    if (PixelClock10Khz == 0)
        return FALSE;

    Flags = Dtd[17];
    /* Skip interlaced modes; DCE8 linear desktop scanout uses progressive timings. */
    if ((Flags & 0x80) != 0)
        return FALSE;

    HActive = (ULONG)Dtd[2] | (((ULONG)(Dtd[4] & 0xF0)) << 4);
    HBlank  = (ULONG)Dtd[3] | (((ULONG)(Dtd[4] & 0x0F)) << 8);
    VActive = (ULONG)Dtd[5] | (((ULONG)(Dtd[7] & 0xF0)) << 4);
    VBlank  = (ULONG)Dtd[6] | (((ULONG)(Dtd[7] & 0x0F)) << 8);

    HFrontPorch = (ULONG)Dtd[8] | (((ULONG)(Dtd[11] & 0xC0)) << 2);
    HSyncWidth  = (ULONG)Dtd[9] | (((ULONG)(Dtd[11] & 0x30)) << 4);
    VFrontPorch = ((ULONG)(Dtd[10] >> 4)) | (((ULONG)(Dtd[11] & 0x0C)) << 2);
    VSyncWidth  = ((ULONG)(Dtd[10] & 0x0F)) | (((ULONG)(Dtd[11] & 0x03)) << 4);

    if (HActive < PS4GPU_MIN_WIDTH || HActive > PS4GPU_MAX_WIDTH ||
        VActive < PS4GPU_MIN_HEIGHT || VActive > PS4GPU_MAX_HEIGHT ||
        HBlank == 0 || VBlank == 0 || HSyncWidth == 0 || VSyncWidth == 0 ||
        HFrontPorch + HSyncWidth > HBlank ||
        VFrontPorch + VSyncWidth > VBlank)
    {
        return FALSE;
    }

    HTotal = HActive + HBlank;
    VTotal = VActive + VBlank;
    TotalPixels = (ULONGLONG)HTotal * (ULONGLONG)VTotal;
    if (TotalPixels == 0)
        return FALSE;

    PixelClockKhz = PixelClock10Khz * 10UL;
    RefreshHz = (ULONG)(((ULONGLONG)PixelClockKhz * 1000ULL + (TotalPixels / 2ULL)) / TotalPixels);
    if (RefreshHz < 24 || RefreshHz > 144)
        RefreshHz = 60;

    Mode->Width = HActive;
    Mode->Height = VActive;
    Mode->Pitch = Ps4GpuAlignPitch(HActive);
    Mode->RefreshHz = RefreshHz;
    Mode->PixelClockKhz = PixelClockKhz;
    Mode->HTotal = HTotal;
    Mode->HSyncStart = HActive + HFrontPorch;
    Mode->HSyncEnd = Mode->HSyncStart + HSyncWidth;
    Mode->VTotal = VTotal;
    Mode->VSyncStart = VActive + VFrontPorch;
    Mode->VSyncEnd = Mode->VSyncStart + VSyncWidth;

    /* Separate digital sync polarity bits (EDID DTD byte 17 bits 4..1) */
    if ((Flags & 0x18) == 0x18)
    {
        Mode->HSyncPos = (Flags & 0x02) != 0;
        Mode->VSyncPos = (Flags & 0x04) != 0;
    }
    else
    {
        Mode->HSyncPos = TRUE;
        Mode->VSyncPos = TRUE;
    }

    if (HActive == 1920 && VActive == 1080 && RefreshHz == 60)
        Mode->Vic = 16;
    else if (HActive == 1280 && VActive == 720 && RefreshHz == 60)
        Mode->Vic = 4;
    else if (HActive == 640 && VActive == 480 && RefreshHz == 60)
        Mode->Vic = 1;
    else
        Mode->Vic = 0;

    return TRUE;
}

static BOOLEAN
Ps4GpuFindStandardMode(
    _In_ ULONG Width,
    _In_ ULONG Height,
    _Out_ PPS4_DCE8_MODE OutMode)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Ps4StandardModes); Index++)
    {
        if (Ps4StandardModes[Index].Width == Width &&
            Ps4StandardModes[Index].Height == Height)
        {
            *OutMode = Ps4StandardModes[Index];
            return TRUE;
        }
    }

    return FALSE;
}

static VOID
Ps4GpuSynthesizeMode(
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG Pitch,
    _In_ ULONG RefreshHz,
    _Out_ PPS4_DCE8_MODE Mode)
{
    ULONG HFrontPorch, HSyncWidth, HBackPorch;
    ULONG VFrontPorch, VSyncWidth, VBackPorch;
    ULONGLONG PixelClockHz;

    RtlZeroMemory(Mode, sizeof(*Mode));

    if (Ps4GpuFindStandardMode(Width, Height, Mode))
    {
        if (Pitch >= Width * SOFTGPU_DISPLAY_BYTES_PER_PIXEL && (Pitch & 255UL) == 0)
            Mode->Pitch = Pitch;
        return;
    }

    if (RefreshHz < 24 || RefreshHz > 144)
        RefreshHz = 60;

    /* CVT reduced-blanking style fallback timings for non-standard boot modes */
    HFrontPorch = 48;
    HSyncWidth = 32;
    HBackPorch = 80;
    VFrontPorch = 3;
    VSyncWidth = 5;
    VBackPorch = 23;

    Mode->Width = Width;
    Mode->Height = Height;
    Mode->Pitch = (Pitch >= Width * SOFTGPU_DISPLAY_BYTES_PER_PIXEL && (Pitch & 255UL) == 0)
                      ? Pitch
                      : Ps4GpuAlignPitch(Width);
    Mode->RefreshHz = RefreshHz;
    Mode->HTotal = Width + HFrontPorch + HSyncWidth + HBackPorch;
    Mode->HSyncStart = Width + HFrontPorch;
    Mode->HSyncEnd = Mode->HSyncStart + HSyncWidth;
    Mode->VTotal = Height + VFrontPorch + VSyncWidth + VBackPorch;
    Mode->VSyncStart = Height + VFrontPorch;
    Mode->VSyncEnd = Mode->VSyncStart + VSyncWidth;
    PixelClockHz = (ULONGLONG)Mode->HTotal * (ULONGLONG)Mode->VTotal * (ULONGLONG)RefreshHz;
    Mode->PixelClockKhz = (ULONG)((PixelClockHz + 500ULL) / 1000ULL);
    Mode->HSyncPos = TRUE;
    Mode->VSyncPos = FALSE;
    Mode->Vic = 0;
}

static BOOLEAN
Ps4GpuAddMode(
    _Inout_ PPS4GPU_CONTEXT Context,
    _Inout_ PSOFTGPU_PLATFORM_CONFIG Config,
    _In_ const PS4_DCE8_MODE *Candidate)
{
    PS4_DCE8_MODE Mode = *Candidate;
    SIZE_T AllocationSlabSize = 0;
    ULONGLONG SurfaceBytes;
    ULONG Index;
    NTSTATUS Status;

    if (Context->ModeCount >= SOFTGPU_MAX_DISPLAY_MODES ||
        Config->ModeCount >= SOFTGPU_MAX_DISPLAY_MODES)
    {
        return FALSE;
    }

    if (Mode.Width < PS4GPU_MIN_WIDTH || Mode.Height < PS4GPU_MIN_HEIGHT ||
        Mode.Width > SOFTGPU_MAX_DISPLAY_WIDTH || Mode.Height > SOFTGPU_MAX_DISPLAY_HEIGHT)
    {
        return FALSE;
    }

    if (Mode.Pitch < Mode.Width * SOFTGPU_DISPLAY_BYTES_PER_PIXEL)
        Mode.Pitch = Ps4GpuAlignPitch(Mode.Width);

    SurfaceBytes = (ULONGLONG)Mode.Pitch * (ULONGLONG)Mode.Height;
    if (SurfaceBytes == 0 || SurfaceBytes > Context->ScanoutSize)
        return FALSE;

    /* Deduplicate by Width x Height */
    for (Index = 0; Index < Context->ModeCount; Index++)
    {
        if (Context->Modes[Index].Width == Mode.Width &&
            Context->Modes[Index].Height == Mode.Height)
        {
            return FALSE;
        }
    }

    Status = SoftGpu2dComputeAllocationSlabSize(
                 Mode.Width,
                 Mode.Height,
                 SOFTGPU_2D_WORKING_SURFACE_COUNT,
                 SOFTGPU_MAX_ALLOCATION_SLAB_SIZE,
                 &AllocationSlabSize);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Index = Context->ModeCount;
    Context->Modes[Index] = Mode;
    Context->ModeCount++;

    Config->Modes[Config->ModeCount].Width = Mode.Width;
    Config->Modes[Config->ModeCount].Height = Mode.Height;
    Config->Modes[Config->ModeCount].Pitch = Mode.Pitch;
    Config->Modes[Config->ModeCount].PlatformMode = Index;
    Config->Modes[Config->ModeCount].AllocationSlabSize = AllocationSlabSize;
    Config->ModeCount++;
    return TRUE;
}

static VOID
Ps4GpuPopulateModes(
    _Inout_ PPS4GPU_CONTEXT Context,
    _Inout_ PSOFTGPU_PLATFORM_CONFIG Config)
{
    PS4_DCE8_MODE BootMode;
    PS4_DCE8_MODE EdidMode;
    BOOLEAN HaveEdidMode = FALSE;
    ULONG Index;

    if (Context->Hdmi.EdidValid && Context->Hdmi.EdidLength >= 128)
    {
        HaveEdidMode = Ps4GpuParseEdidPreferredDtd(
                           Context->Hdmi.Edid,
                           Context->Hdmi.EdidLength,
                           &EdidMode);
    }

    /*
     * Mode 0 is always the currently active hardware mode read from DCE8 so
     * initial boot adopts the live UEFI stub scanout cleanly. If DCE8 reports
     * no active geometry, prefer the monitor's EDID preferred DTD or 1920x1080.
     */
    if (Context->Dce8.Initialized &&
        Context->Dce8.ActiveWidth >= PS4GPU_MIN_WIDTH &&
        Context->Dce8.ActiveHeight >= PS4GPU_MIN_HEIGHT &&
        Context->Dce8.ActiveWidth <= SOFTGPU_MAX_DISPLAY_WIDTH &&
        Context->Dce8.ActiveHeight <= SOFTGPU_MAX_DISPLAY_HEIGHT)
    {
        if (HaveEdidMode &&
            EdidMode.Width == Context->Dce8.ActiveWidth &&
            EdidMode.Height == Context->Dce8.ActiveHeight)
        {
            BootMode = EdidMode;
            if (Context->Dce8.ActivePitchBytes >= BootMode.Width * SOFTGPU_DISPLAY_BYTES_PER_PIXEL &&
                (Context->Dce8.ActivePitchBytes & 255UL) == 0)
            {
                BootMode.Pitch = Context->Dce8.ActivePitchBytes;
            }
        }
        else
        {
            Ps4GpuSynthesizeMode(Context->Dce8.ActiveWidth,
                                 Context->Dce8.ActiveHeight,
                                 Context->Dce8.ActivePitchBytes,
                                 60,
                                 &BootMode);
        }

        if (Ps4GpuAddMode(Context, Config, &BootMode) &&
            Context->Dce8.DisplayPoweredOn)
        {
            /*
             * Keep only the live UEFI-trained mode until AtomBIOS pixel PLL
             * programming and AMD DP link retraining are implemented; exposing
             * other modes lets dxgkrnl/win32k trigger a CRTC/bridge switch that
             * breaks MN864729 DP->HDMI lock.
             */
            Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: locked mode list to live UEFI scanout %lux%lu@%luHz (pitch=%lu)\n",
                     BootMode.Width, BootMode.Height, BootMode.RefreshHz, BootMode.Pitch);
            return;
        }
    }

    if (HaveEdidMode)
        Ps4GpuAddMode(Context, Config, &EdidMode);

    for (Index = 0; Index < RTL_NUMBER_OF(Ps4StandardModes); Index++)
        Ps4GpuAddMode(Context, Config, &Ps4StandardModes[Index]);
}

typedef struct _PS4GPU_TEARDOWN_SYNC_CTX
{
    PSOFTGPU_DEVICE Device;
    PPS4GPU_CONTEXT Context;
    BOOLEAN Detach;
} PS4GPU_TEARDOWN_SYNC_CTX, *PPS4GPU_TEARDOWN_SYNC_CTX;

static BOOLEAN
NTAPI
Ps4GpuTeardownSyncRoutine(
    _In_ PVOID SynchronizeContext)
{
    PPS4GPU_TEARDOWN_SYNC_CTX SyncCtx = (PPS4GPU_TEARDOWN_SYNC_CTX)SynchronizeContext;

    SyncCtx->Context->Hw.Ih.Enabled = FALSE;
    if (SyncCtx->Detach)
        SyncCtx->Device->PlatformContext = NULL;
    return TRUE;
}

static NTSTATUS
Ps4GpuStopAndReleaseUvdProbe(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ BOOLEAN SkipBar4)
{
    PS4_UVD_BOOT_BUFFERS *Buffers = &Context->UvdBoot;
    NTSTATUS Status = STATUS_SUCCESS;
    int CpuId[4];

    if (Buffers->Gmc == NULL && Context->UvdWorkspace.Owner == NULL &&
        Ps4GpuUvdActiveSessions(Context) == 0)
    {
        BOOLEAN Allocated = FALSE;
        for (ULONG Index = 1; Index < PS4_HW_MAX_UVD_RESERVATIONS; ++Index)
            if (Context->UvdExtra[Index - 1].Workspace.Owner != NULL)
            {
                Allocated = TRUE;
                break;
            }
        if (!Allocated)
            return STATUS_SUCCESS;
    }

    __cpuid(CpuId, 1);
    const BOOLEAN Started = Buffers->DmaState != Ps4UvdDmaUnarmed;
    if (Buffers->DmaState != Ps4UvdDmaUnarmed && Buffers->DmaState != Ps4UvdDmaStopped)
    {
        Status = Ps4UvdQuiesceLiverpoolViaIo(Context->PciVendorId, Context->PciDeviceId, (ULONG)CpuId[0],
                                            SkipBar4 ? 0 : Context->Bar4IoBase,
                                            SkipBar4 ? 0 : Context->Bar4IoSize,
                                            Context->Mmio, Context->Bar5Size, &Buffers->DmaState);
    }
    if (Status == STATUS_SUCCESS && Buffers->DmaState != Ps4UvdDmaStopped &&
        Buffers->DmaState != Ps4UvdDmaUnarmed)
        Status = STATUS_INVALID_DEVICE_STATE;
    if (Status != STATUS_SUCCESS &&
        Buffers->DmaState != Ps4UvdDmaStopped &&
        Buffers->DmaState != Ps4UvdDmaUnarmed)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD cannot prove DMA stop (0x%08lx); halting before adapter teardown\n",
                  (ULONG)Status);
        KeBugCheckEx(0x116, (ULONG_PTR)Context, 'DVU4', (ULONG_PTR)Status, Buffers->DmaState);
    }
    for (ULONG Index = 0; Status == STATUS_SUCCESS &&
         Index < PS4_HW_MAX_UVD_RESERVATIONS; ++Index)
    {
        PS4_UVD_H264_WORKSPACE *Workspace = Ps4GpuUvdWorkspace(Context, Index);
        if (Workspace->Owner == NULL)
            continue;
        const ULONG Session = Workspace->Session.Description.Handle;
        PVOID OwnerDevice = *Ps4GpuUvdOwnerDevice(Context, Index);
        HANDLE OwnerProcess = *Ps4GpuUvdOwnerProcess(Context, Index);
        Buffers->Workspace = Workspace;
        Status = Ps4UvdReleaseLiverpoolH264Workspace(Buffers, Workspace);
        if (Status == STATUS_SUCCESS)
        {
            Ps4HwForgetUvdReservation(&Context->Hw, OwnerDevice,
                                      OwnerProcess, Session);
            *Ps4GpuUvdOwnerDevice(Context, Index) = NULL;
            *Ps4GpuUvdOwnerProcess(Context, Index) = NULL;
        }
    }
    if (Status == STATUS_SUCCESS && Buffers->Gmc != NULL)
        Status = Ps4UvdReleaseLiverpoolBootBuffers(Buffers);
    if (Status != STATUS_SUCCESS)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD stopped but backing release is quarantined (0x%08lx); retaining ownership\n",
                  (ULONG)Status);
        return Status;
    }
    if (Started)
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD stop verified\n");
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4GpuCloseUvdSessions(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_opt_ PVOID Device,
    _In_opt_ HANDLE Process)
{
    PS4_UVD_SESSION_COMMAND Scratch;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Requested = 0;
    int CpuId[4];

    __cpuid(CpuId, 1);
    for (ULONG Index = 0; Index < PS4_HW_MAX_UVD_RESERVATIONS; ++Index)
    {
        PVOID Owner = *Ps4GpuUvdOwnerDevice(Context, Index);
        HANDLE Pid = *Ps4GpuUvdOwnerProcess(Context, Index);
        if (Owner != NULL && (Device == NULL || Owner == Device) &&
            (Process == NULL || Pid == Process))
        {
            ++Requested;
            if (Device != NULL)
            {
                Context->UvdBoot.Workspace = Ps4GpuUvdWorkspace(Context, Index);
                Status = Ps4UvdCommandLiverpoolH264Workspace(Context->PciVendorId, (ULONG)CpuId[0],
                    &Context->UvdBoot, Ps4UvdSessionDestroy, &Scratch);
                Context->UvdBoot.Workspace = NULL;
                if (Status == STATUS_SUCCESS)
                {
                    *Ps4GpuUvdOwnerDevice(Context, Index) = NULL;
                    *Ps4GpuUvdOwnerProcess(Context, Index) = NULL;
                }
                else
                    break;
            }
        }
    }
    if (Requested == 0)
        return Status;
    if (Device == NULL || Status != STATUS_SUCCESS || Ps4GpuUvdActiveSessions(Context) == 0)
    {
        NTSTATUS ReleaseStatus = Ps4GpuStopAndReleaseUvdProbe(Context, FALSE);
        if (Status == STATUS_SUCCESS)
            Status = ReleaseStatus;
    }
    return Status;
}

static NTSTATUS
Ps4GpuCleanupContext(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PPS4GPU_CONTEXT Context;
    PDXGK_INTERFACE DxgkIf = NULL;
    BOOLEAN IhWasInitialized;
    NTSTATUS Status;

    if (Device == NULL || Device->PlatformContext == NULL)
        return STATUS_SUCCESS;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    KeWaitForSingleObject(&Context->UvdLock, Executive, KernelMode, FALSE, NULL);
    Context->UvdEnabled = FALSE;
    Status = Ps4GpuStopAndReleaseUvdProbe(Context, FALSE);
    KeReleaseMutex(&Context->UvdLock, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = Ps4WddmDmaShutdown(&Context->WddmDma, &Context->Hw.Gfx, &Context->Hw.Sdma);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Context->Hw.Gmc.GartMdlInvalidationFailed)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: stop blocked by GART quarantine\n");
        return STATUS_DEVICE_NOT_READY;
    }

    /*
     * Mask GPU interrupt generation in hardware BEFORE detaching PlatformContext
     * and synchronize with DIRQL ISR + drain queued DPCs so neither the ISR nor
     * Ps4IhDpc can touch Context or BAR5 MMIO after teardown begins.
     */
    IhWasInitialized = Context->Hw.Ih.Initialized;
    if (IhWasInitialized)
        Ps4IhDisableInterrupts(&Context->Hw.Ih);

    if (Device->DxgkInterface.DxgkCbSynchronizeExecution != NULL &&
        Device->DxgkInterface.DeviceHandle != NULL)
    {
        DxgkIf = &Device->DxgkInterface;
    }
    else if (Context->DxgkInterface.DxgkCbSynchronizeExecution != NULL &&
             Context->DxgkInterface.DeviceHandle != NULL)
    {
        DxgkIf = &Context->DxgkInterface;
    }

    if (DxgkIf != NULL)
    {
        PS4GPU_TEARDOWN_SYNC_CTX SyncCtx;
        BOOLEAN SyncRet = FALSE;

        SyncCtx.Device = Device;
        SyncCtx.Context = Context;
        SyncCtx.Detach = FALSE;
        Status = DxgkIf->DxgkCbSynchronizeExecution(DxgkIf->DeviceHandle,
                                                   Ps4GpuTeardownSyncRoutine,
                                                   &SyncCtx,
                                                   0,
                                                   &SyncRet);
        if (Status != STATUS_SUCCESS || !SyncRet)
        {
            Context->StartupDmaQuarantined = TRUE;
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: stop could not synchronize the ISR\n");
            return STATUS_DEVICE_NOT_READY;
        }
    }
    else if (IhWasInitialized)
    {
        Context->StartupDmaQuarantined = TRUE;
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: stop has no ISR synchronization callback\n");
        return STATUS_DEVICE_NOT_READY;
    }

    /* Close ISR admission before draining DPCs and stopping the engines. */
    Context->Hw.Ih.Enabled = FALSE;
    Device->PlatformDirectScanout = FALSE;
    Device->PlatformHardwarePointer = FALSE;

    KeFlushQueuedDpcs();
    Ps4Dce8AttachIh(&Context->Dce8, NULL);

    Status = Ps4HwShutdown(&Context->Hw);
    if (!NT_SUCCESS(Status))
    {
        Context->StartupDmaQuarantined = TRUE;
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: stop retained hardware context (0x%08lx)\n", (ULONG)Status);
        return Status;
    }

    if (DxgkIf != NULL)
    {
        PS4GPU_TEARDOWN_SYNC_CTX SyncCtx = {Device, Context, TRUE};
        BOOLEAN SyncRet = FALSE;

        Status = DxgkIf->DxgkCbSynchronizeExecution(DxgkIf->DeviceHandle,
                                                   Ps4GpuTeardownSyncRoutine,
                                                   &SyncCtx,
                                                   0,
                                                   &SyncRet);
        if (Status != STATUS_SUCCESS || !SyncRet)
        {
            Device->PlatformContext = Context;
            Context->StartupDmaQuarantined = TRUE;
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: stop could not detach the ISR\n");
            return STATUS_DEVICE_NOT_READY;
        }
    }
    Device->PlatformContext = NULL;
    KeFlushQueuedDpcs();

    if (Device->LocalMemory != NULL)
    {
        MmUnmapIoSpace(Device->LocalMemory, Device->LocalMemorySize);
        Device->LocalMemory = NULL;
        Device->LocalMemorySize = 0;
        Device->LocalMemoryPhysical.QuadPart = 0;
    }

    Ps4WddmDmaReleaseVidMmTransfer(&Context->WddmDma);
#if defined(PS4GPU_ENABLE_VIDMM_VRAM) && (PS4GPU_WDDM_TARGET_LEVEL >= 2000)
    if (Context->NativeTableTracking != NULL)
        ExFreePoolWithTag(Context->NativeTableTracking, PS4GPU_TAG);
#endif

    if (Context->Dce8.Initialized)
        Ps4Dce8DisableCursor(&Context->Dce8);

    Context->CursorReady = FALSE;
    Context->CursorShapeGeneration = 0;

    if (Context->CursorVa != NULL)
    {
        MmUnmapIoSpace(Context->CursorVa, Context->CursorSize);
        Context->CursorVa = NULL;
        Context->Dce8.CursorVramVa = NULL;
        Context->Dce8.CursorVramMc = 0;
    }

    if (Context->Mmio != NULL)
    {
        MmUnmapIoSpace(Context->Mmio, Context->Bar5Size);
        Context->Mmio = NULL;
        Context->Dce8.MmioBase = NULL;
        Context->Dce8.Initialized = FALSE;
    }

    ExFreePoolWithTag(Context, PS4GPU_TAG);
    Ps4GpuLogCleanup();
    return STATUS_SUCCESS;
}

/* Wait until the buffer programmed last is on the screen. */
static BOOLEAN
Ps4GpuWaitForFlip(
    _In_ const PS4GPU_CONTEXT *Context)
{
    const PS4_FLIP_STATE *Flip = &Context->Flip;
    const ULONGLONG Deadline = KeQueryInterruptTime() + PS4GPU_FLIP_TIMEOUT_MS * 10000ULL;
    const PHYSICAL_ADDRESS Unknown = {0};
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000LL; /* 1 ms */
    for (;;)
    {
        if ((ULONGLONG)Ps4Dce8GetScanoutAddress(&Context->Dce8, Unknown).QuadPart ==
            Flip->Buffer[Flip->Latest])
        {
            return TRUE;
        }
        if (KeQueryInterruptTime() >= Deadline)
            return FALSE;
        KeDelayExecutionThread(KernelMode, FALSE, &Interval);
    }
}

/*
 * Move the picture back to the fixed scanout, for everything that writes to it
 * directly. Without a working SDMA engine the picture there is an older one.
 */
static VOID
Ps4GpuRestoreScanout(
    _Inout_ PPS4GPU_CONTEXT Context)
{
    PS4_FLIP_STATE *Flip = &Context->Flip;
    ULONGLONG Fence = 0;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Flip->Ready || Flip->Latest == 0)
        return;

    /* Until then the fixed scanout can still be on the screen. */
    (VOID)Ps4GpuWaitForFlip(Context);
    Status = Ps4SdmaCopy2D(&Context->Hw.Sdma,
                           Context->ScanoutMcAddr,
                           Context->Dce8.ActivePitchBytes,
                           0UL,
                           0UL,
                           Context->ScanoutMcAddr + (Flip->Buffer[Flip->Latest] - Flip->Buffer[0]),
                           Context->Dce8.ActivePitchBytes,
                           0UL,
                           0UL,
                           Context->Dce8.ActiveWidth,
                           Context->Dce8.ActiveHeight,
                           SOFTGPU_DISPLAY_BYTES_PER_PIXEL,
                           &Fence);
    if (NT_SUCCESS(Status))
    {
        Ps4_2dPublishScanoutFence(&Context->Hw.Engine2d, Fence);
        (VOID)Ps4_2dWaitScanoutFence(&Context->Hw.Engine2d, 200UL);
    }
    (VOID)Ps4Dce8QueueFlip(&Context->Dce8, Flip->Buffer[0]);
    Flip->Latest = 0;
}

static VOID
Ps4GpuDisableFlips(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ PCSTR Reason)
{
    Ps4GpuRestoreScanout(Context);
    Context->Flip.Requested = FALSE;
    Context->Flip.Ready = FALSE;
    Ps4GpuLog(Ps4GpuLogError, "PS4GPU: ScanoutFlip is off until the next start: %s\n", Reason);
}

/* Return a hidden buffer for the next frame, or PS4_FLIP_NONE to write to the fixed scanout. */
static ULONG
Ps4GpuBeginFlip(
    _Inout_ PPS4GPU_CONTEXT Context)
{
    const PHYSICAL_ADDRESS Unknown = {0};
    ULONG Slot;

    PAGED_CODE();

    if (!Context->Flip.Ready)
        return PS4_FLIP_NONE;

    Slot = Ps4FlipPick(&Context->Flip,
                       (ULONGLONG)Ps4Dce8GetScanoutAddress(&Context->Dce8, Unknown).QuadPart);
    /* After a mode change, a buffer of the old layout can be on the screen for a frame. */
    if (Slot == PS4_FLIP_NONE && Ps4GpuWaitForFlip(Context))
        Slot = Ps4FlipPick(&Context->Flip, Context->Flip.Buffer[Context->Flip.Latest]);
    if (Slot == PS4_FLIP_NONE)
        Ps4GpuDisableFlips(Context, "the display controller does not report its surface");
    return Slot;
}

/*
 * Show a finished frame from the next vertical blank on, without waiting for it. A
 * frame that still waits is replaced, so a fast program is not throttled here. The
 * first flip has to reach the screen before the driver relies on them.
 */
static VOID
Ps4GpuEndFlip(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ ULONG Slot)
{
    PS4_FLIP_STATE *Flip = &Context->Flip;

    PAGED_CODE();

    Flip->Latest = Slot;
    if (!NT_SUCCESS(Ps4Dce8QueueFlip(&Context->Dce8, Flip->Buffer[Slot])))
    {
        Ps4GpuDisableFlips(Context, "the display controller rejected a buffer");
        return;
    }
    if (Flip->Verified)
        return;
    if (!Ps4GpuWaitForFlip(Context))
    {
        Ps4GpuDisableFlips(Context, "the first flip did not reach the screen");
        return;
    }
    Flip->Verified = TRUE;
    Ps4GpuLog(Ps4GpuLogBoot, "PS4GPU: ScanoutFlip: the first flip reached the screen\n");
}

static NTSTATUS
Ps4GpuSetMode(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const SOFTGPU_DISPLAY_MODE *Mode)
{
    PPS4GPU_CONTEXT Context;
    const PS4_DCE8_MODE *HwMode;
    NTSTATUS Status;
    NTSTATUS HdmiStatus;

    if (Device == NULL || Mode == NULL || Device->PlatformContext == NULL)
        return STATUS_INVALID_PARAMETER;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (!Context->Dce8.Initialized || Mode->PlatformMode >= Context->ModeCount)
        return STATUS_INVALID_PARAMETER;

    HwMode = &Context->Modes[Mode->PlatformMode];
    if ((ULONGLONG)HwMode->Pitch * (ULONGLONG)HwMode->Height > Context->ScanoutSize)
        return STATUS_INVALID_PARAMETER;

    Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: SetMode %lux%lu@%luHz pitch=%lu (active=%lux%lu pitch=%lu on=%u)\n",
             HwMode->Width, HwMode->Height, HwMode->RefreshHz, HwMode->Pitch,
             Context->Dce8.ActiveWidth, Context->Dce8.ActiveHeight,
             Context->Dce8.ActivePitchBytes, Context->Dce8.DisplayPoweredOn ? 1U : 0U);

    Ps4GpuRestoreScanout(Context);

    /*
     * Fast path: if DCE8 already has this exact active resolution (even if
     * temporarily blanked via SetDisplayPower(FALSE) during a VidPN commit),
     * unblank + update primary surface/pitch without touching CRTC timings
     * or resetting MN864729.
     */
    if (Context->Dce8.ActiveWidth == HwMode->Width &&
        Context->Dce8.ActiveHeight == HwMode->Height)
    {
        if (!Context->Dce8.DisplayPoweredOn)
            (VOID)Ps4Dce8SetPower(&Context->Dce8, TRUE);

        Status = Ps4Dce8SetPrimary(&Context->Dce8,
                                   (ULONGLONG)Context->ScanoutPhys.QuadPart,
                                   HwMode->Pitch,
                                   HwMode->Width,
                                   HwMode->Height);
        if (NT_SUCCESS(Status))
        {
            Ps4Dce8FlushHdp(&Context->Dce8);
            Ps4FlipPlan(&Context->Flip, (ULONGLONG)Context->ScanoutPhys.QuadPart,
                        Context->ScanoutSize, HwMode->Pitch, HwMode->Height);

            if (KeGetCurrentIrql() == PASSIVE_LEVEL)
            {
                if (!Context->Dce8.AudioConfigured)
                    (VOID)Ps4Dce8ConfigureAudio(&Context->Dce8);
                if (!Context->Hdmi.AudioConfigured)
                    (VOID)Ps4HdmiConfigureAudio(&Context->Hdmi);
            }

            SoftGpuPlatformInitializeTiming(Device);
            return STATUS_SUCCESS;
        }
    }

    if (Context->Dce8.ActiveWidth != 0 && Context->Dce8.ActiveHeight != 0)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: rejecting resolution change %lux%lu -> %lux%lu to preserve live UEFI HDMI link\n",
                 Context->Dce8.ActiveWidth, Context->Dce8.ActiveHeight,
                 HwMode->Width, HwMode->Height);
        return STATUS_GRAPHICS_INVALID_VIDEO_PRESENT_SOURCE_MODE;
    }

    (VOID)Ps4HdmiSetAvMute(&Context->Hdmi, TRUE);

    Status = Ps4Dce8SetMode(&Context->Dce8,
                            HwMode,
                            (ULONGLONG)Context->ScanoutPhys.QuadPart);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4Dce8SetMode(%lux%lu@%luHz) failed (0x%08lx)\n",
                HwMode->Width, HwMode->Height, HwMode->RefreshHz, Status);
        (VOID)Ps4HdmiSetAvMute(&Context->Hdmi, FALSE);
        return Status;
    }
    Ps4FlipPlan(&Context->Flip, (ULONGLONG)Context->ScanoutPhys.QuadPart,
                Context->ScanoutSize, HwMode->Pitch, HwMode->Height);

    /* Program DCE8 DP audio BEFORE bridge audio init so DP audio packets/clock are live. */
    {
        NTSTATUS AudStatus = Ps4Dce8ConfigureAudio(&Context->Dce8);
        if (!NT_SUCCESS(AudStatus))
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4Dce8ConfigureAudio returned 0x%08lx (continuing)\n", AudStatus);
    }

    HdmiStatus = Ps4HdmiConfigureMode(&Context->Hdmi,
                                      HwMode->Width,
                                      HwMode->Height,
                                      HwMode->RefreshHz,
                                      HwMode->PixelClockKhz,
                                      HwMode->Vic);
    if (!NT_SUCCESS(HdmiStatus))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4HdmiConfigureMode(%lux%lu@%luHz, VIC=%u) returned 0x%08lx (continuing)\n",
                HwMode->Width, HwMode->Height, HwMode->RefreshHz,
                (ULONG)HwMode->Vic, HdmiStatus);
    }
    else if (!Context->Hdmi.AudioConfigured)
    {
        (VOID)Ps4HdmiConfigureAudio(&Context->Hdmi);
    }

    Ps4Dce8FlushHdp(&Context->Dce8);
    (VOID)Ps4HdmiSetAvMute(&Context->Hdmi, FALSE);

    /* Re-probe VBlank cadence for the newly committed CRTC timing. */
    SoftGpuPlatformInitializeTiming(Device);

    /* Refresh HW cursor state after CRTC mode switch if currently visible. */
    if (Context->CursorReady && Device->PlatformHardwarePointer)
    {
        if (Device->PointerVisible && Device->PointerShapeValid && Device->ScanoutVisible)
        {
            (VOID)Ps4Dce8UpdateCursor(&Context->Dce8,
                                      TRUE,
                                      Device->PointerX,
                                      Device->PointerY,
                                      NULL,
                                      Device->PointerWidth,
                                      Device->PointerHeight,
                                      0,
                                      Device->PointerHotX,
                                      Device->PointerHotY);
        }
        else
        {
            Ps4Dce8DisableCursor(&Context->Dce8);
        }
    }

    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4GpuSetDriverRegValueIfMissing(
    _In_ HANDLE DriverKey,
    _In_ PCWSTR ValueName,
    _In_ ULONG Type,
    _In_reads_bytes_(DataSize) const VOID *Data,
    _In_ ULONG DataSize)
{
    UNICODE_STRING Name;
    KEY_VALUE_BASIC_INFORMATION BasicInfo;
    ULONG ResultLength = 0;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, ValueName);
    Status = ZwQueryValueKey(DriverKey,
                             &Name,
                             KeyValueBasicInformation,
                             &BasicInfo,
                             sizeof(BasicInfo),
                             &ResultLength);
    if (Status != STATUS_OBJECT_NAME_NOT_FOUND)
        return FALSE;

    Status = ZwSetValueKey(DriverKey,
                           &Name,
                           0,
                           Type,
                           (PVOID)Data,
                           DataSize);
    return NT_SUCCESS(Status);
}

/*
 * Auto-populate ps4gpu.inf software-key values on pre-existing hives where
 * the PnP INF AddReg section was not re-run (e.g. upgraded USB images).
 * Missing OpenGLDriverName causes KMTQAITYPE_UMOPENGLINFO to return
 * STATUS_OBJECT_NAME_NOT_FOUND and prevents OpenGL + WineD3D (D3D7/8/9/DDraw)
 * from selecting the hardware ICD.
 */
static VOID
Ps4GpuEnsureDriverRegistryValues(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    static const WCHAR OpenGlDriverName[] = L"ps4ogl.dll";
    static const WCHAR OpenGlDriverNameWow[] = L"ps4ogl.dll";
    static const ULONG OpenGlVersion = 1UL;
    static const ULONG OpenGlFlags = 2UL;
    static const ULONG VideoDisabled = 0UL;
    static const ULONG UvdEnableExperimental = 1UL;
    static const WCHAR InstalledDisplayDrivers[] = L"framebuf\0";
    static const ULONG VgaCompatible = 0UL;
    static const WCHAR UserModeDriverName[] =
        L"ps4d3d9.dll\0ps4d3d11.dll\0ps4d3d11.dll\0<>\0";
    static const WCHAR DriverDesc[] = L"LiberNT PlayStation 4 GPU Display Driver";
    static const WCHAR HwAdapterString[] = L"AMD PlayStation 4 GPU (WDDM)";
    static const WCHAR HwChipType[] = L"AMD Liverpool2 (GFX7)";
    static const WCHAR HwDacType[] = L"Internal DAC (400MHz)";
    static const WCHAR HwBiosString[] = L"PS4 DCE8/GFX7";
    HANDLE DriverKey = NULL;
    ULONG Written = 0;
    NTSTATUS Status;
    UNICODE_STRING OpenGlDriverNameWowValue;
    UNICODE_STRING UserModeDriverNameValue;
    UNICODE_STRING UserModeDriverNameWowValue;

    if (PhysicalDeviceObject == NULL || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;

    Status = IoOpenDeviceRegistryKey(PhysicalDeviceObject,
                                     PLUGPLAY_REGKEY_DRIVER,
                                     KEY_READ | KEY_WRITE,
                                     &DriverKey);
    if (!NT_SUCCESS(Status) || DriverKey == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: IoOpenDeviceRegistryKey(DRIVER) failed 0x%08lX\n",
                  (ULONG)Status);
        return;
    }

    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"OpenGLDriverName", REG_SZ,
                                         OpenGlDriverName, sizeof(OpenGlDriverName)))
        Written++;
    RtlInitUnicodeString(&OpenGlDriverNameWowValue, L"OpenGLDriverNameWow");
    if (NT_SUCCESS(ZwSetValueKey(DriverKey,
                                 &OpenGlDriverNameWowValue,
                                 0,
                                 REG_SZ,
                                 (PVOID)OpenGlDriverNameWow,
                                 sizeof(OpenGlDriverNameWow))))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"OpenGLVersion", REG_DWORD,
                                         &OpenGlVersion, sizeof(OpenGlVersion)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"OpenGLFlags", REG_DWORD,
                                         &OpenGlFlags, sizeof(OpenGlFlags)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"UvdEnableExperimental", REG_DWORD,
                                         &UvdEnableExperimental,
                                         sizeof(UvdEnableExperimental)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"VideoFirmwareLegalConsent", REG_DWORD,
                                         &VideoDisabled, sizeof(VideoDisabled)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"UvdHardwareQualified", REG_DWORD,
                                         &VideoDisabled, sizeof(VideoDisabled)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"InstalledDisplayDrivers", REG_MULTI_SZ,
                                         InstalledDisplayDrivers, sizeof(InstalledDisplayDrivers)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"VgaCompatible", REG_DWORD,
                                         &VgaCompatible, sizeof(VgaCompatible)))
        Written++;
    RtlInitUnicodeString(&UserModeDriverNameValue, L"UserModeDriverName");
    if (NT_SUCCESS(ZwSetValueKey(DriverKey,
                                 &UserModeDriverNameValue,
                                 0,
                                 REG_MULTI_SZ,
                                 (PVOID)UserModeDriverName,
                                 sizeof(UserModeDriverName))))
        Written++;
    RtlInitUnicodeString(&UserModeDriverNameWowValue, L"UserModeDriverNameWow");
    if (NT_SUCCESS(ZwSetValueKey(DriverKey,
                                 &UserModeDriverNameWowValue,
                                 0,
                                 REG_MULTI_SZ,
                                 (PVOID)UserModeDriverName,
                                 sizeof(UserModeDriverName))))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"Device Description", REG_SZ,
                                         DriverDesc, sizeof(DriverDesc)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"DriverDesc", REG_SZ,
                                         DriverDesc, sizeof(DriverDesc)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"HardwareInformation.AdapterString", REG_BINARY,
                                         HwAdapterString, sizeof(HwAdapterString)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"HardwareInformation.ChipType", REG_BINARY,
                                         HwChipType, sizeof(HwChipType)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"HardwareInformation.DacType", REG_BINARY,
                                         HwDacType, sizeof(HwDacType)))
        Written++;
    if (Ps4GpuSetDriverRegValueIfMissing(DriverKey, L"HardwareInformation.BiosString", REG_BINARY,
                                         HwBiosString, sizeof(HwBiosString)))
        Written++;
    ZwClose(DriverKey);

    if (Written != 0UL)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: populated %lu display driver registry value(s); native video remains opt-in\n",
                  Written);
    }
}

static VOID
Ps4GpuPublishHardwareMemorySize(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ ULONGLONG VramSize)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"HardwareInformation.MemorySize");
    ULONG Bytes;
    HANDLE DriverKey;
    NTSTATUS Status;

    PAGED_CODE();
    if (VramSize == 0 || VramSize > MAXULONG)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: hardware memory size %I64u does not fit the legacy registry value\n", VramSize);
        return;
    }

    Bytes = (ULONG)VramSize;
    Status = IoOpenDeviceRegistryKey(PhysicalDeviceObject, PLUGPLAY_REGKEY_DRIVER,
                                     KEY_SET_VALUE, &DriverKey);
    if (NT_SUCCESS(Status))
    {
        Status = ZwSetValueKey(DriverKey, &Name, 0, REG_BINARY, &Bytes, sizeof(Bytes));
        ZwClose(DriverKey);
    }
    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: publishing hardware memory size failed 0x%08lx\n", (ULONG)Status);
}

static NTSTATUS
Ps4GpuReadRegistryDword(
    _In_ HANDLE Key,
    _In_ PUNICODE_STRING Name,
    _Out_ ULONG *Data)
{
    const ULONG DataOffset = FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data);
    union
    {
        KEY_VALUE_PARTIAL_INFORMATION Info;
        UCHAR Bytes[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    } Value;
    ULONG ReturnedLength;
    NTSTATUS Status;

    Status = ZwQueryValueKey(Key, Name, KeyValuePartialInformation, &Value, sizeof(Value), &ReturnedLength);
    if (!NT_SUCCESS(Status))
        return Status;
    if (ReturnedLength != sizeof(Value.Bytes) || Value.Info.Type != REG_DWORD || Value.Info.DataLength != sizeof(*Data))
        return STATUS_OBJECT_TYPE_MISMATCH;
    RtlCopyMemory(Data, Value.Bytes + DataOffset, sizeof(*Data));
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4GpuReadDriverDword(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName,
    _Out_ ULONG *Value)
{
    UNICODE_STRING Name;
    HANDLE DriverKey;
    NTSTATUS Status;

    PAGED_CODE();

    RtlInitUnicodeString(&Name, ValueName);
    Status = IoOpenDeviceRegistryKey(PhysicalDeviceObject, PLUGPLAY_REGKEY_DRIVER,
                                     KEY_QUERY_VALUE, &DriverKey);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: %ls opt-in key unavailable (0x%08lx)\n", ValueName, (ULONG)Status);
        return Status;
    }

    Status = Ps4GpuReadRegistryDword(DriverKey, &Name, Value);
    ZwClose(DriverKey);
    return Status;
}

static NTSTATUS
Ps4GpuReadParameterDword(
    _In_ PCWSTR ValueName,
    _Inout_ ULONG *Value)
{
    UNICODE_STRING Path = RTL_CONSTANT_STRING(
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\ps4gpu\\Parameters");
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Key;
    NTSTATUS Status;

    PAGED_CODE();

    RtlInitUnicodeString(&Name, ValueName);
    InitializeObjectAttributes(&Attributes, &Path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenKey(&Key, KEY_QUERY_VALUE, &Attributes);
    if (NT_SUCCESS(Status))
    {
        Status = Ps4GpuReadRegistryDword(Key, &Name, Value);
        ZwClose(Key);
    }
    return Status;
}

/*
 * Experiment: let the GPU access the WDDM RAM segment without probing the CPU caches.
 * Only the segment changes, and only if the CPU maps it write-combined. Rings, IBs,
 * fences and MDL mappings are cached by the CPU and always stay snooped.
 */
static VOID
Ps4GpuConfigureUnsnoopedRam(
    _In_ const SOFTGPU_DEVICE *Device,
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    ULONG Value = 0;

    PAGED_CODE();

    Gmc->UnsnoopedSlab = NT_SUCCESS(Ps4GpuReadParameterDword(L"WddmUnsnoopedRam", &Value)) &&
                         Value == 1 && Device->FrameBufferCacheType == MmWriteCombined;
    if (Value != 0)
        Ps4GpuLog(Ps4GpuLogBoot, "ps4gpu: WddmUnsnoopedRam=%lu: RAM segment is %s\n",
                  Value, Gmc->UnsnoopedSlab ? "unsnooped" : "snooped");
}

/* Experiment: let consecutive draws share a fence (1) and also a cache flush (2). */
static VOID
Ps4GpuConfigureDrawBatch(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    ULONG Value = 0;

    PAGED_CODE();

    if (!NT_SUCCESS(Ps4GpuReadParameterDword(L"GfxDrawBatch", &Value)) || Value > PS4_WDDM_GFX_BATCH_FLUSHES)
        Value = PS4_WDDM_GFX_BATCH_OFF;
    Wddm->GfxBatchMode = Value;
    if (Value != PS4_WDDM_GFX_BATCH_OFF)
        Ps4GpuLog(Ps4GpuLogBoot, "ps4gpu: GfxDrawBatch=%lu: up to %lu draws share a fence%s\n",
                  Value, PS4_GFX7_MAX_BATCH_IBS,
                  Value == PS4_WDDM_GFX_BATCH_FLUSHES ? " and their cache flush" : "");
}

/* Experiment: draws and copies wait for each other on the rings, so that a copy between draws
 * does not wait until the CPU has seen the GFX ring drain. */
static VOID
Ps4GpuConfigureEngineWait(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    ULONG Value = 0;

    PAGED_CODE();

    Wddm->GfxEngineWait = NT_SUCCESS(Ps4GpuReadParameterDword(L"GfxEngineWait", &Value)) && Value == 1;
    if (Value != 0)
        Ps4GpuLog(Ps4GpuLogBoot, "ps4gpu: GfxEngineWait=%lu: GFX and SDMA wait for each other on the %s\n",
                  Value, Wddm->GfxEngineWait ? "GPU" : "CPU");
}

/* Experiment: the copy of a frame to the scanout waits for the draws that use that frame,
 * and not for all draws of all programs. */
static VOID
Ps4GpuConfigurePresentSourceWait(
    _Inout_ PPS4_WDDM_DMA_STATE Wddm)
{
    ULONG Value = 0;

    PAGED_CODE();

    if (NT_SUCCESS(Ps4GpuReadParameterDword(L"PresentSourceWait", &Value)) && Value == 1)
        Wddm->ScanoutTrack = &Wddm->ScanoutTrackStorage;
    if (Value != 0)
        Ps4GpuLog(Ps4GpuLogBoot, "ps4gpu: PresentSourceWait=%lu: frames wait for %s\n",
                  Value, Wddm->ScanoutTrack != NULL ? "their own draws" : "all draws");
}

/* Experiment: copy small buffers with CP DMA on the GFX ring, so that a copy between draws
 * does not wait for the GFX ring to drain. The startup probe must have passed the packets. */
static VOID
Ps4GpuConfigureBufferCopies(
    _Inout_ PPS4_GFX3D_STATE Gfx3d)
{
    ULONG Value = 0;

    PAGED_CODE();

    Gfx3d->GfxBufferCopies = NT_SUCCESS(Ps4GpuReadParameterDword(L"GfxBufferCopies", &Value)) &&
                             Value == 1 && Gfx3d->LinearCopyPredicateProbePassed;
    if (Value != 0)
        Ps4GpuLog(Ps4GpuLogBoot, "ps4gpu: GfxBufferCopies=%lu: buffer copies up to %lu KiB use %s\n",
                  Value, PS4_WDDM_GFX_COPY_MAX_BYTES / 1024UL, Gfx3d->GfxBufferCopies ? "CP DMA" : "SDMA");
}

/* Experiment: copy each frame to a hidden buffer and show it at the vertical blank. */
static VOID
Ps4GpuConfigureFlips(
    _In_ const SOFTGPU_DEVICE *Device,
    _Inout_ PPS4GPU_CONTEXT Context)
{
    ULONG Value = 0;

    PAGED_CODE();

    Context->Flip.Requested = NT_SUCCESS(Ps4GpuReadParameterDword(L"ScanoutFlip", &Value)) &&
                              Value == 1 && Device->PlatformDirectScanout;
    Ps4FlipPlan(&Context->Flip, (ULONGLONG)Context->ScanoutPhys.QuadPart,
                Context->ScanoutSize, Device->ScanoutPitch, Device->Height);
    if (Value != 0)
        Ps4GpuLog(Ps4GpuLogBoot, "ps4gpu: ScanoutFlip=%lu: frames are %s\n",
                  Value, Context->Flip.Ready ? "flipped at the vertical blank" : "copied to the screen");
}

/* Optional replacement for the DPREFCLK spread that the VBIOS reports; 0 turns
 * the audio clock correction off. */
static VOID
Ps4GpuConfigureAudioSpread(
    _Inout_ PPS4_DCE8_STATE Dce8)
{
    ULONG Ppm = 0;
    NTSTATUS Status;

    PAGED_CODE();

    Status = Ps4GpuReadParameterDword(L"AudioSpreadPpm", &Ppm);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        return;
    if (!NT_SUCCESS(Status) || Ppm > PS4_DCE8_MAX_AUDIO_SPREAD_PPM)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: AudioSpreadPpm must be a REG_DWORD 0-%lu (status=0x%08lx, value=%lu)\n",
                  PS4_DCE8_MAX_AUDIO_SPREAD_PPM, (ULONG)Status, Ppm);
        return;
    }
    Dce8->AudioSpreadPpm = Ppm;
    Dce8->AudioSpreadOverride = TRUE;
}

static VOID
Ps4GpuConfigureLogging(VOID)
{
    ULONG Verbose = 0;
    NTSTATUS Status;

    PAGED_CODE();

    Status = Ps4GpuReadParameterDword(L"VerboseLogging", &Verbose);

    Ps4GpuLogSetVerbose(NT_SUCCESS(Status) && Verbose == 1);
    if ((!NT_SUCCESS(Status) && Status != STATUS_OBJECT_NAME_NOT_FOUND &&
         Status != STATUS_OBJECT_PATH_NOT_FOUND) || Verbose > 1)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: VerboseLogging must be a REG_DWORD 0 or 1 (status=0x%08lx, value=%lu)\n",
                  (ULONG)Status, Verbose);
    }
}

static ULONG
Ps4GpuProbeValue(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName,
    _In_ ULONG Maximum)
{
    ULONG Enabled;
    NTSTATUS Status = Ps4GpuReadDriverDword(PhysicalDeviceObject, ValueName, &Enabled);

    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: %ls skipped: opt-in absent\n", ValueName);
        return 0;
    }
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: %ls must be a REG_DWORD (query status 0x%08lx)\n", ValueName, (ULONG)Status);
        return 0;
    }

    if (Enabled == 0)
        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: %ls skipped: opt-in disabled\n", ValueName);
    else if (Enabled > Maximum)
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: %ls must be in the range 0..%lu\n", ValueName, Maximum);
    return Enabled <= Maximum ? Enabled : 0;
}

static BOOLEAN
Ps4GpuProbeEnabled(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName)
{
    return Ps4GpuProbeValue(PhysicalDeviceObject, ValueName, 1) != 0;
}

static NTSTATUS
Ps4GpuWriteDriverDword(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName,
    _In_ ULONG Value)
{
    UNICODE_STRING Name;
    HANDLE DriverKey;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, ValueName);
    Status = IoOpenDeviceRegistryKey(PhysicalDeviceObject, PLUGPLAY_REGKEY_DRIVER, KEY_SET_VALUE, &DriverKey);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ZwSetValueKey(DriverKey, &Name, 0, REG_DWORD, &Value, sizeof(Value));
    if (NT_SUCCESS(Status))
        Status = ZwFlushKey(DriverKey);
    ZwClose(DriverKey);
    return Status;
}

/* For a probe that could hang the GPU or the console: its value is 0 on the disk while the
 * probe runs. The caller sets it again when the probe has returned with the GPU idle, so
 * after a hang the next start skips the probe. */
static BOOLEAN
Ps4GpuHoldProbeOff(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName)
{
    NTSTATUS Status = Ps4GpuWriteDriverDword(PhysicalDeviceObject, ValueName, 0UL);

    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: %ls skipped: cannot disarm it for the run (0x%08lx)\n",
                  ValueName, (ULONG)Status);
    return NT_SUCCESS(Status);
}

static BOOLEAN
Ps4GpuDisarmProbe(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName)
{
    return Ps4GpuProbeEnabled(PhysicalDeviceObject, ValueName) &&
           Ps4GpuHoldProbeOff(PhysicalDeviceObject, ValueName);
}

static BOOLEAN
Ps4GpuGfxRingIdle(
    _Inout_ PPS4GPU_CONTEXT Context)
{
    return Ps4Gfx7QueryCompletedFence(&Context->Hw.Gfx, FALSE) == Context->Hw.Gfx.GfxRing.NextFence;
}

/* Ask for a startup probe that the caller ends with Ps4GpuEndProbe. No probe starts while an
 * earlier one can still own the GFX ring. */
static BOOLEAN
Ps4GpuBeginProbe(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName)
{
    return !Context->Hw.Gfx3d.AdvancedProbePending && Ps4GpuGfxRingIdle(Context) &&
           Ps4GpuDisarmProbe(PhysicalDeviceObject, ValueName);
}

/* A probe that failed, but left the ring idle, may run again at the next start. */
static VOID
Ps4GpuEndProbe(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName)
{
    if (Context->Hw.Gfx3d.AdvancedProbePending || !Ps4GpuGfxRingIdle(Context))
    {
        Context->Hw.Gfx3d.AdvancedProbePending = TRUE;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: %ls stalled the GFX ring and stays off\n", ValueName);
        return;
    }
    (VOID)Ps4GpuWriteDriverDword(PhysicalDeviceObject, ValueName, 1UL);
}

/* A path whose probe passed on a PS4 Slim is on unless its value is 0. The
 * probe still runs at every start and keeps the path closed if it fails. */
static BOOLEAN
Ps4GpuValidatedGate(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName)
{
    ULONG Value;
    NTSTATUS Status = Ps4GpuReadDriverDword(PhysicalDeviceObject, ValueName, &Value);

    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
        return TRUE;
    if (!NT_SUCCESS(Status) || Value > 1)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: %ls must be a REG_DWORD 0 or 1 (status=0x%08lx)\n",
                  ValueName, (ULONG)Status);
        return FALSE;
    }
    return Value != 0;
}

/* Ps4GpuBeginProbe for a probe that has passed on a PS4 Slim: there an absent value starts
 * it too. The first run writes the value, so a hang still keeps it off at the next start. */
static BOOLEAN
Ps4GpuBeginValidatedProbe(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName)
{
    if (Context->PciVendorId != PS4GPU_PCI_VENDOR_AMD || Context->PciDeviceId != PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH)
        return Ps4GpuBeginProbe(Context, PhysicalDeviceObject, ValueName);
    return !Context->Hw.Gfx3d.AdvancedProbePending && Ps4GpuGfxRingIdle(Context) &&
           Ps4GpuValidatedGate(PhysicalDeviceObject, ValueName) &&
           Ps4GpuHoldProbeOff(PhysicalDeviceObject, ValueName);
}

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
static ULONG
Ps4GpuConsumeProbeOptIn(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName,
    _In_ ULONG Maximum)
{
    UNICODE_STRING Name;
    HANDLE DriverKey;
    NTSTATUS Status;
    ULONG Value = Ps4GpuProbeValue(PhysicalDeviceObject, ValueName, Maximum);

    if (Value == 0)
        return 0;
    RtlInitUnicodeString(&Name, ValueName);
    Status = IoOpenDeviceRegistryKey(PhysicalDeviceObject, PLUGPLAY_REGKEY_DRIVER,
                                     KEY_SET_VALUE, &DriverKey);
    if (NT_SUCCESS(Status))
    {
        Status = ZwDeleteValueKey(DriverKey, &Name);
        if (NT_SUCCESS(Status))
            Status = ZwFlushKey(DriverKey);
        ZwClose(DriverKey);
    }
    if (NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: %ls one-shot opt-in consumed (value=%lu)\n", ValueName, Value);
    else
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: %ls skipped: cannot persist one-shot opt-in removal (0x%08lx)\n",
                  ValueName, (ULONG)Status);
    return NT_SUCCESS(Status) ? Value : 0;
}
#endif

static NTSTATUS
Ps4GpuRequireUvdCrashPolicy(VOID)
{
    UNICODE_STRING Path = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\CrashControl");
    UNICODE_STRING AutoReboot = RTL_CONSTANT_STRING(L"AutoReboot");
    UNICODE_STRING CrashDump = RTL_CONSTANT_STRING(L"CrashDumpEnabled");
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Key;
    ULONG Reboot, Dump;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, &Path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = ZwOpenKey(&Key, KEY_QUERY_VALUE, &Attributes);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = Ps4GpuReadRegistryDword(Key, &AutoReboot, &Reboot);
    if (NT_SUCCESS(Status))
        Status = Ps4GpuReadRegistryDword(Key, &CrashDump, &Dump);
    ZwClose(Key);
    if (!NT_SUCCESS(Status))
        return Status;
    return Reboot == 0 && Dump == 0 ? STATUS_SUCCESS : STATUS_INVALID_DEVICE_STATE;
}

static VOID
Ps4GpuProbeLiverpoolRegisters(
    _In_ const PS4GPU_CONTEXT *Context,
    _In_z_ PCSTR Phase)
{
    int CpuId[4];
    PS4_UVD_REGISTER_SNAPSHOT Snapshot;
    NTSTATUS Status;

    __cpuid(CpuId, 1);
    Status = Ps4UvdReadLiverpoolRegisterSnapshot(Context->PciVendorId,
                                                Context->PciDeviceId,
                                                (ULONG)CpuId[0],
                                                Context->Mmio,
                                                Context->Bar5Size,
                                                &Snapshot);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD register snapshot unavailable: phase=%s (0x%08lx)\n", Phase, (ULONG)Status);
        return;
    }

    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD register snapshot (read only): phase=%s SRBM_STATUS=%08lx SRBM_SOFT_RESET=%08lx "
              "STATUS=%08lx VCPU_CNTL=%08lx SOFT_RESET=%08lx "
              "CGC_GATE=%08lx CGC_STATUS=%08lx SUVD_CGC_GATE=%08lx SUVD_CGC_STATUS=%08lx "
              "LMI_CTRL2=%08lx LMI_STATUS=%08lx\n",
              Phase, Snapshot.SrbmStatus, Snapshot.SrbmSoftReset,
              Snapshot.Status, Snapshot.VcpuControl, Snapshot.SoftReset,
              Snapshot.CgcGate, Snapshot.CgcStatus, Snapshot.SuvdCgcGate, Snapshot.SuvdCgcStatus,
              Snapshot.LmiControl2, Snapshot.LmiStatus);
    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD ring snapshot (read only): phase=%s RB_CNTL=%08lx IB_VMID=%08lx RB_VMID=%08lx "
              "RB_BASE_HI=%08lx RB_BASE_LO=%08lx RPTR=%08lx WPTR=%08lx\n",
              Phase, Snapshot.RingControl, Snapshot.IbVmid, Snapshot.RingVmid,
              Snapshot.RingBaseHigh, Snapshot.RingBaseLow, Snapshot.RingReadPointer, Snapshot.RingWritePointer);
    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD address snapshot (read only): phase=%s GB_ADDR_CONFIG=%08lx "
              "UDEC_ADDR_CONFIG=%08lx UDEC_DB_ADDR_CONFIG=%08lx UDEC_DBW_ADDR_CONFIG=%08lx\n",
              Phase, Snapshot.GbAddressConfig, Snapshot.UdecAddressConfig,
              Snapshot.UdecDbAddressConfig, Snapshot.UdecDbwAddressConfig);
    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD MC hub snapshot (read only): phase=%s RDREQ_UVD=%08lx WDP_UVD=%08lx\n",
              Phase, Snapshot.McHubReadControl, Snapshot.McHubWriteControl);
    ULONG IoStatus, IoReset;
    Status = Ps4UvdReadLiverpoolSrbmViaIo(Context->PciVendorId, Context->PciDeviceId, (ULONG)CpuId[0],
                                         Context->Bar4IoBase, Context->Bar4IoSize, &IoStatus, &IoReset);
    if (NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD BAR4 snapshot (read only): phase=%s io=0x%lx SRBM_STATUS=%08lx "
                  "SRBM_SOFT_RESET=%08lx matching=%u\n",
                  Phase, Context->Bar4IoBase, IoStatus, IoReset,
                  (ULONG)(IoStatus == Snapshot.SrbmStatus && IoReset == Snapshot.SrbmSoftReset));
    }
    else
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD BAR4 snapshot unavailable: phase=%s status=0x%08lx\n", Phase, (ULONG)Status);
    }
}

static VOID
Ps4GpuProbeLiverpoolStaging(
    _Inout_ PPS4GPU_CONTEXT Context)
{
    PS4_UVD_BOOT_BUFFERS Buffers = {0};
    PS4_UVD_BOOT_REGISTER_IMAGE BootImage;
    int CpuId[4];
    NTSTATUS Status;
    NTSTATUS ProbeStatus;
    const CHAR *ProbeStage = "ring";

    __cpuid(CpuId, 1);
    Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: UVD staging probe begin (CPU only)\n");
    Status = Ps4UvdPrepareLiverpoolBootBuffers(Context->PciVendorId, (ULONG)CpuId[0],
                                               &Context->Hw.Gmc, FALSE, &Buffers);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD staging probe failed stage=prepare status=0x%08lx\n",
                  (ULONG)Status);
        return;
    }

    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD firmware payload, zeroed VCPU tail and ring NOP readback passed (VCPU MC=0x%I64x)\n",
              Buffers.Vcpu.GpuMcAddr);
    ProbeStatus = Ps4UvdProbeLiverpoolRing(&Buffers);
    if (NT_SUCCESS(ProbeStatus))
    {
        ProbeStage = "boot-register-image";
        if (!Context->Hw.Gfx.Initialized)
            ProbeStatus = STATUS_DEVICE_NOT_READY;
        else
            ProbeStatus = Ps4UvdBuildLiverpoolBootRegisterImage(&Buffers,
                                                               Context->Hw.Gfx.Config.GbAddrConfig,
                                                               &BootImage);
        if (NT_SUCCESS(ProbeStatus))
        {
            for (ULONG Index = 0; Index < RTL_NUMBER_OF(BootImage.Entries); ++Index)
            {
                Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: UVD boot image (not applied): reg[0x%04lx]=0x%08lx\n",
                          BootImage.Entries[Index].RegisterDword, BootImage.Entries[Index].Value);
            }
        }
    }

    Status = Ps4UvdReleaseLiverpoolBootBuffers(&Buffers);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD staging probe failed stage=release status=0x%08lx\n",
                  (ULONG)Status);
        return;
    }
    if (!NT_SUCCESS(ProbeStatus))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD staging probe failed stage=%s status=0x%08lx (buffers released)\n",
                  ProbeStage, (ULONG)ProbeStatus);
        return;
    }

    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD staging probe passed: CPU readback verified, buffers released, UVD not started\n");
}

#define PS4_UVD_PROBE_WIDTH 320UL
#define PS4_UVD_PROBE_HEIGHT 180UL
#define PS4_UVD_PROBE_PITCH (PS4_UVD_PROBE_WIDTH + 32)
#define PS4_UVD_PROBE_CHROMA_PITCH (PS4_UVD_PROBE_WIDTH + 48)
#define PS4_UVD_PROBE_CHROMA_OFFSET (PS4_UVD_PROBE_PITCH * (PS4_UVD_PROBE_HEIGHT + 1))
#define PS4_UVD_PROBE_NV12_BYTES (PS4_UVD_PROBE_WIDTH * PS4_UVD_PROBE_HEIGHT * 3 / 2)
#define PS4_UVD_PROBE_PADDING 0xA5

typedef struct _PS4_UVD_TEST_SCRATCH
{
    union
    {
        PS4_UVD_SESSION_COMMAND Session;
        PS4_UVD_H264_DECODE Decode;
    };
    UCHAR Nv12[PS4_UVD_PROBE_CHROMA_OFFSET + PS4_UVD_PROBE_CHROMA_PITCH * PS4_UVD_PROBE_HEIGHT / 2];
} PS4_UVD_TEST_SCRATCH;

enum
{
    Ps4UvdProbeStageStart = 1,
    Ps4UvdProbeStageEcho = 2,
    Ps4UvdProbeStageCreate = 3,
    Ps4UvdProbeStageDestroy = 4,
    Ps4UvdProbeStageStop = 5,
    Ps4UvdProbeStagePicture = 0x10,
    Ps4UvdProbeStagePassed = 0x100,
    Ps4UvdProbeStageFailed = 0x200
};

static NTSTATUS
Ps4GpuRecordUvdProbeStage(_In_ HANDLE DriverKey, _In_ ULONG Stage)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"UvdProbeLastStage");
    NTSTATUS Status = ZwSetValueKey(DriverKey, &Name, 0, REG_DWORD, &Stage, sizeof(Stage));

    if (NT_SUCCESS(Status))
        Status = ZwFlushKey(DriverKey);
    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD one-shot cannot persist stage 0x%lx (0x%08lx)\n", Stage, (ULONG)Status);
    return Status;
}

static NTSTATUS
Ps4GpuProbeLiverpoolDecode(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers,
    _Inout_ PS4_UVD_H264_WORKSPACE *Workspace,
    _In_ BOOLEAN MainSequence,
    _In_ BOOLEAN Varying,
    _In_ BOOLEAN MultiSlice,
    _In_ HANDLE DriverKey,
    _In_ ULONG StageBase)
{
    const PS4_GPU_ALLOC *Upload = &Workspace->Upload, *Target = &Workspace->Target;
    PS4_UVD_H264_PICTURE Picture;
    PS4_UVD_TEST_SCRATCH *Scratch = NULL;
    const ULONG Count = MainSequence ? PS4_UVD_TEST_MAIN_PICTURES : 1;
    ULONG FirmwareHandle = 1;
    BOOLEAN ProbeReserved = FALSE;
    NTSTATUS Status;

    const UCHAR *IdrSlice = MultiSlice ? Ps4UvdTestMultiSliceIdr : Ps4UvdTestIdrSlice;
    if (MultiSlice)
        Ps4UvdBuildTestMultiSlicePicture(&Picture);
    else
        Ps4UvdBuildTestIdrPicture(&Picture);
    ULONG MaxSliceBytes = Picture.BitstreamBytes;
    if (MainSequence)
    {
        for (ULONG Index = 0; Index < Count; ++Index)
        {
            (VOID)Ps4UvdBuildTestMainPicture(Index, Varying, &Picture);
            MaxSliceBytes = max(MaxSliceBytes, Picture.BitstreamBytes);
        }
    }
    if (MultiSlice)
    {
        Status = Ps4HwReserveUvdProbe(&Context->Hw, &FirmwareHandle, Picture.CodedWidth, Picture.CodedHeight,
                                      MaxSliceBytes, &FirmwareHandle);
        if (Status != STATUS_SUCCESS)
            return Status;
        ProbeReserved = TRUE;
    }
    Status = Ps4UvdPrepareLiverpoolH264Workspace(Buffers, FirmwareHandle, Picture.CodedWidth, Picture.CodedHeight,
                                                MaxSliceBytes, Workspace);
    if (!NT_SUCCESS(Status))
        goto Done;
    Scratch = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Scratch), PS4GPU_TAG);
    if (Scratch == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Done;
    }

    Status = Ps4GpuRecordUvdProbeStage(DriverKey, StageBase + Ps4UvdProbeStageCreate);
    if (!NT_SUCCESS(Status))
        goto Done;
    Status = Ps4UvdCommandLiverpoolH264Workspace(Context->PciVendorId, CpuSignature, Buffers,
                                                Ps4UvdSessionCreate, &Scratch->Session);
    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot H.264 create status=0x%08lx\n", (ULONG)Status);
    if (!NT_SUCCESS(Status))
        goto Done;
    {
        /* Corrupt only the Annex B prefix of the first picture. A rejection
         * must leave the firmware session and completion sequence untouched. */
        const UCHAR *Slice = MainSequence ? Ps4UvdBuildTestMainPicture(0, Varying, &Picture) : IdrSlice;
        const ULONG Fence = Workspace->LastFence, Feedback = Workspace->LastFeedback;
        UCHAR *Malformed = ExAllocatePoolWithTag(NonPagedPoolNx, Picture.BitstreamBytes, PS4GPU_TAG);
        if (Malformed == NULL)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Done;
        }
        RtlCopyMemory(Malformed, Slice, Picture.BitstreamBytes);
        Malformed[0] = 1;
        Status = Ps4UvdDecodeLiverpoolH264Workspace(Context->PciVendorId, CpuSignature, Buffers, &Picture,
                                                   Malformed, Picture.BitstreamBytes, NULL, &Scratch->Decode);
        ExFreePoolWithTag(Malformed, PS4GPU_TAG);
        if (Status != STATUS_INVALID_PARAMETER || Buffers->DmaState != Ps4UvdDmaArmed ||
            Workspace->LastFence != Fence || Workspace->LastFeedback != Feedback)
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD one-shot malformed Annex B did not fail before submission (0x%08lx)\n",
                      (ULONG)Status);
            Status = STATUS_DATA_ERROR;
            goto Done;
        }
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot malformed Annex B rejected before submission\n");
    }
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        const UCHAR *Slice = MainSequence ? Ps4UvdBuildTestMainPicture(Index, Varying, &Picture) : IdrSlice;
        const volatile PS4_UVD_H264_UPLOAD_HEADER *Header = Upload->CpuVa;
        const PS4_UVD_NV12_READBACK Readback = {
            .Destination = Scratch->Nv12, .DestinationBytes = sizeof(Scratch->Nv12),
            .Width = PS4_UVD_PROBE_WIDTH, .Height = PS4_UVD_PROBE_HEIGHT,
            .LumaPitch = MultiSlice ? PS4_UVD_PROBE_WIDTH : PS4_UVD_PROBE_PITCH,
            .ChromaPitch = MultiSlice ? PS4_UVD_PROBE_WIDTH : PS4_UVD_PROBE_CHROMA_PITCH,
            .ChromaOffset = MultiSlice ? PS4_UVD_PROBE_WIDTH * PS4_UVD_PROBE_HEIGHT : PS4_UVD_PROBE_CHROMA_OFFSET
        };

        Status = Ps4GpuRecordUvdProbeStage(DriverKey, StageBase + Ps4UvdProbeStagePicture + Index);
        if (!NT_SUCCESS(Status))
            goto Done;
        RtlFillMemory(Target->CpuVa, (SIZE_T)Target->Size, 0xA5);
        RtlFillMemory(Scratch->Nv12, sizeof(Scratch->Nv12), PS4_UVD_PROBE_PADDING);
        if (MultiSlice)
        {
            const PS4_HW_UVD_EXECUTION Uvd = {.Owner = Buffers, .CpuSignature = CpuSignature};
            PS4_UVD_H264_FRAME_TRANSFER Frame = {
                .Session = FirmwareHandle, .Picture = Picture,
                .VisibleWidth = Readback.Width, .VisibleHeight = Readback.Height
            };
            Status = Ps4HwRunUvdFrameProbe(&Context->Hw, &Uvd, &FirmwareHandle, &Frame,
                                           Slice, Scratch->Nv12, sizeof(Scratch->Nv12));
            Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot BO-to-NV12 transport status=0x%08lx\n", (ULONG)Status);
        }
        else
        {
            Status = Ps4UvdDecodeLiverpoolH264Workspace(Context->PciVendorId, CpuSignature, Buffers, &Picture,
                                                       Slice, Picture.BitstreamBytes, &Readback, &Scratch->Decode);
        }
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot H.264 picture=%lu poc=%ld transport status=0x%08lx\n",
                  Index, Picture.Poc[0], (ULONG)Status);
        if (Buffers->ProbeSrbmTraffic && Status == STATUS_CANCELLED &&
            Buffers->DmaState == Ps4UvdDmaDrainRequired)
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD one-shot SRBM traffic probe interrupted decode; normal stop still required\n");
            Status = STATUS_SUCCESS;
            goto Done;
        }
        if (!NT_SUCCESS(Status))
            goto Done;

        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot H.264 feedback DWORDs: %08lx %08lx %08lx %08lx\n",
                  Header->Feedback[0], Header->Feedback[1], Header->Feedback[2], Header->Feedback[3]);
        for (ULONG Plane = 0; Plane < 2; ++Plane)
        {
            const UCHAR *Pixels = Scratch->Nv12 + (Plane == 0 ? 0 : Readback.ChromaOffset);
            const ULONG Pitch = Plane == 0 ? Readback.LumaPitch : Readback.ChromaPitch;
            for (ULONG Y = 0; Y < (Plane == 0 ? PS4_UVD_PROBE_HEIGHT : PS4_UVD_PROBE_HEIGHT / 2); ++Y)
            {
                for (ULONG X = 0; X < Pitch; ++X)
                {
                    const UCHAR Actual = Pixels[Y * Pitch + X];
                    const UCHAR Expected = X >= Readback.Width ? PS4_UVD_PROBE_PADDING :
                                           MultiSlice ? (Plane == 0 ? 126 : 128) :
                                           Varying ? Ps4UvdTestVaryingMainPixel(Index, Plane, X) :
                                                     Ps4UvdTestIdrPixel(Plane, X, Y);
                    if (Actual != Expected)
                    {
                        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD one-shot NV12 mismatch picture=%lu plane=%lu x=%lu y=%lu got=%u expected=%u\n",
                                  Index, Plane, X, Y, Actual, Expected);
                        Status = STATUS_DATA_ERROR;
                        goto Done;
                    }
                }
            }
        }
        for (SIZE_T Offset = (SIZE_T)Readback.LumaPitch * Readback.Height; Offset < Readback.ChromaOffset; ++Offset)
        {
            if (Scratch->Nv12[Offset] != PS4_UVD_PROBE_PADDING)
            {
                Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD one-shot NV12 plane gap modified, picture=%lu offset=%lu\n",
                          Index, (ULONG)Offset);
                Status = STATUS_DATA_ERROR;
                goto Done;
            }
        }
        if (MultiSlice)
        {
            for (SIZE_T Offset = PS4_UVD_PROBE_NV12_BYTES; Offset < sizeof(Scratch->Nv12); ++Offset)
                if (Scratch->Nv12[Offset] != PS4_UVD_PROBE_PADDING)
                {
                    Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD one-shot packed NV12 overrun at offset=%lu\n", (ULONG)Offset);
                    Status = STATUS_DATA_ERROR;
                    goto Done;
                }
        }
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot H.264 picture=%lu matches all %lu visible NV12 bytes; padding preserved\n",
                  Index, PS4_UVD_PROBE_NV12_BYTES);
    }
    Status = Ps4GpuRecordUvdProbeStage(DriverKey, StageBase + Ps4UvdProbeStageDestroy);
    if (!NT_SUCCESS(Status))
        goto Done;
    Status = Ps4UvdCommandLiverpoolH264Workspace(Context->PciVendorId, CpuSignature, Buffers,
                                                Ps4UvdSessionDestroy, &Scratch->Session);
    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot H.264 destroy status=0x%08lx\n", (ULONG)Status);

Done:
    if (ProbeReserved)
        Ps4HwCleanupDeviceResources(&Context->Hw, &FirmwareHandle, PsGetCurrentProcessId());
    if (Scratch)
        ExFreePoolWithTag(Scratch, PS4GPU_TAG);
    return Status;
}

typedef enum _PS4_UVD_PROBE_RECOVERY
{
    Ps4UvdProbeNoTimeout,
    Ps4UvdProbeTimeoutBar4,
    Ps4UvdProbeTimeoutBar5,
    Ps4UvdProbeAlias,
    Ps4UvdProbeSrbmReset,
    Ps4UvdProbeSrbmBlocked,
    Ps4UvdProbeMcTraffic,
    Ps4UvdProbeSrbmTraffic,
    Ps4UvdProbeDmaSuite,
    Ps4UvdProbeNoStopAccess,
    Ps4UvdProbePciMmioLoss
} PS4_UVD_PROBE_RECOVERY;

static NTSTATUS
Ps4GpuAccessUvdProbePciCommand(PPS4GPU_CONTEXT Context, BOOLEAN Write, PUSHORT Command)
{
    const DXGK_INTERFACE *Interface = &Context->DxgkInterface;
    ULONG Bytes = 0;
    const ULONG Offset = FIELD_OFFSET(PCI_COMMON_CONFIG, Command);
    NTSTATUS Status;

    if (Write)
        Status = Interface->DxgkCbWriteDeviceSpace(Interface->DeviceHandle, DXGK_WHICHSPACE_CONFIG,
                                                   Command, Offset, sizeof(*Command), &Bytes);
    else
        Status = Interface->DxgkCbReadDeviceSpace(Interface->DeviceHandle, DXGK_WHICHSPACE_CONFIG,
                                                  Command, Offset, sizeof(*Command), &Bytes);
    if (Status != STATUS_SUCCESS)
        return Status;
    return Bytes == sizeof(*Command) ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
}

static NTSTATUS
Ps4GpuProbeUvdPciMmioLoss(PPS4GPU_CONTEXT Context, ULONG CpuSignature)
{
    const DXGK_INTERFACE *Interface = &Context->DxgkInterface;
    PS4_UVD_BOOT_BUFFERS *Buffers = &Context->UvdBoot;
    USHORT Original, Readback = 0xFFFF, Disabled;
    ULONG Bar4Status = 0xFFFFFFFFUL, Bar4Reset = 0xFFFFFFFFUL, Bar5Status = 0;

    if (!Interface->DxgkCbReadDeviceSpace || !Interface->DxgkCbWriteDeviceSpace ||
        !Context->Mmio || Buffers->DmaState != Ps4UvdDmaDrainRequired)
        return STATUS_INVALID_DEVICE_STATE;
    NTSTATUS Status = Ps4GpuAccessUvdProbePciCommand(Context, FALSE, &Original);
    if (Status != STATUS_SUCCESS)
        return Status;
    if (Original == 0xFFFF || (Original & (PCI_ENABLE_IO_SPACE | PCI_ENABLE_MEMORY_SPACE)) !=
                             (PCI_ENABLE_IO_SPACE | PCI_ENABLE_MEMORY_SPACE))
        return STATUS_NOT_SUPPORTED;

    /* PCI Command.Memory Space controls aperture decoding. Leave I/O and
     * bus mastering unchanged. The only queued package has NO_FETCH set. */
    Disabled = Original & ~PCI_ENABLE_MEMORY_SPACE;
    Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: UVD PCI MMIO probe: disabling memory-space decode for the blocked batch\n");
    Status = Ps4GpuAccessUvdProbePciCommand(Context, TRUE, &Disabled);
    if (Status == STATUS_SUCCESS)
        Status = Ps4GpuAccessUvdProbePciCommand(Context, FALSE, &Readback);
    if (Status == STATUS_SUCCESS && Readback != Disabled)
        Status = STATUS_NOT_SUPPORTED;
    if (Status == STATUS_SUCCESS)
    {
        Bar5Status = READ_REGISTER_ULONG((volatile ULONG *)Context->Mmio + 0x394);
        Status = Ps4UvdReadLiverpoolSrbmViaIo(Context->PciVendorId, Context->PciDeviceId, CpuSignature,
                                             Context->Bar4IoBase, Context->Bar4IoSize, &Bar4Status, &Bar4Reset);
        if (Status == STATUS_SUCCESS && Bar5Status != 0xFFFFFFFFUL)
            Status = STATUS_NOT_SUPPORTED;
        if (Status == STATUS_SUCCESS)
            Status = Ps4UvdQuiesceLiverpoolViaIo(Context->PciVendorId, Context->PciDeviceId, CpuSignature,
                                                 Context->Bar4IoBase, Context->Bar4IoSize, NULL, 0,
                                                 &Buffers->DmaState);
    }

    /* Do not free resources while PCI memory decode is disabled. */
    NTSTATUS Restore = Ps4GpuAccessUvdProbePciCommand(Context, TRUE, &Original);
    if (Restore == STATUS_SUCCESS)
    {
        USHORT Restored;
        Restore = Ps4GpuAccessUvdProbePciCommand(Context, FALSE, &Restored);
        if (Restore == STATUS_SUCCESS && Restored != Original)
            Restore = STATUS_IO_DEVICE_ERROR;
    }
    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD PCI MMIO probe: command=%04x BAR5=%08lx BAR4=%08lx/%08lx status=%08lx restore=%08lx\n",
              (unsigned int)Readback, Bar5Status, Bar4Status, Bar4Reset, (ULONG)Status, (ULONG)Restore);
    if (Restore != STATUS_SUCCESS)
        KeBugCheckEx(0x116, (ULONG_PTR)Context, 'DVU4', (ULONG_PTR)Restore, Buffers->DmaState);
    return Status;
}

static NTSTATUS
Ps4GpuRunLiverpoolAliasAndStop(_In_ PVOID ProbeContext, _In_ ULONGLONG RingAddress, _In_ ULONG VmId)
{
    PPS4GPU_CONTEXT Context = ProbeContext;
    PS4_UVD_BOOT_BUFFERS *Buffers = &Context->UvdBoot;
    int CpuId[4];
    NTSTATUS Status;

    __cpuid(CpuId, 1);
    for (ULONG Phase = 0; Phase < 2; ++Phase)
    {
        Status = Ps4UvdPrepareLiverpoolBootBuffers(Context->PciVendorId, (ULONG)CpuId[0],
                                                  &Context->Hw.Gmc, TRUE, Buffers);
        if (NT_SUCCESS(Status))
            Status = Ps4UvdStartLiverpool(Context->PciVendorId, (ULONG)CpuId[0],
                                         Context->Hw.Gfx.Config.GbAddrConfig, Buffers);
        if (NT_SUCCESS(Status))
            Status = Ps4UvdRunLiverpoolAliasEcho(Context->PciVendorId, (ULONG)CpuId[0],
                                               Buffers, RingAddress, Phase == 0 ? 0 : VmId);
        NTSTATUS ReleaseStatus = Ps4GpuStopAndReleaseUvdProbe(Context, FALSE);
        if (Status == STATUS_SUCCESS)
            Status = ReleaseStatus;
        if (!NT_SUCCESS(Status))
            return Status;
    }
    return Status;
}

static NTSTATUS
Ps4GpuRunLiverpoolProbeCycle(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ ULONG CpuSignature,
    _In_ HANDLE DriverKey,
    _In_ BOOLEAN Decode,
    _In_ BOOLEAN MainSequence,
    _In_ BOOLEAN VramOnly,
    _In_ PS4_UVD_PROBE_RECOVERY Recovery,
    _In_ ULONG Cycle)
{
    PS4_UVD_BOOT_BUFFERS *Buffers = &Context->UvdBoot;
    PS4_UVD_H264_WORKSPACE *Workspace = &Context->UvdWorkspace;
    const ULONG StageBase = Cycle << 16;
    const BOOLEAN BlockFetch = Recovery == Ps4UvdProbeTimeoutBar4 || Recovery == Ps4UvdProbeTimeoutBar5 ||
                               Recovery == Ps4UvdProbeSrbmBlocked || Recovery == Ps4UvdProbeNoStopAccess ||
                               Recovery == Ps4UvdProbePciMmioLoss;
    BOOLEAN SkipBar4 = FALSE;
    NTSTATUS Status;

    Status = Ps4GpuRecordUvdProbeStage(DriverKey, StageBase + Ps4UvdProbeStageStart);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Recovery == Ps4UvdProbeAlias)
        return Ps4Gmc7ProbeUvdAlias(&Context->Hw.Gmc, Ps4UvdPrepareLiverpoolAliasEchoPages,
                                   Ps4GpuRunLiverpoolAliasAndStop, Context);

    Status = Ps4UvdPrepareLiverpoolBootBuffers(Context->PciVendorId, CpuSignature,
                                              &Context->Hw.Gmc, VramOnly, Buffers);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD echo skipped: cannot prepare boot buffers (0x%08lx)\n", (ULONG)Status);
        return Status;
    }

    Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: UVD one-shot cycle=%lu hardware echo begin (ring/upload=%s)\n",
              Cycle + 1, VramOnly ? "VRAM" : "GTT");
    Status = Ps4UvdStartLiverpool(Context->PciVendorId, CpuSignature, Context->Hw.Gfx.Config.GbAddrConfig, Buffers);
    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot start status=0x%08lx\n", (ULONG)Status);
    if (NT_SUCCESS(Status))
    {
        Status = Ps4GpuRecordUvdProbeStage(DriverKey, StageBase + Ps4UvdProbeStageEcho);
        if (NT_SUCCESS(Status))
            Status = BlockFetch ? Ps4UvdProbeLiverpoolBlockedRing(Context->PciVendorId, CpuSignature, Buffers) :
                                  Ps4UvdRunLiverpoolRingEcho(Context->PciVendorId, CpuSignature, Buffers);
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot echo status=0x%08lx\n", (ULONG)Status);
        if (BlockFetch)
        {
            if (Status == STATUS_IO_TIMEOUT && Buffers->DmaState == Ps4UvdDmaDrainRequired)
            {
                SkipBar4 = Recovery == Ps4UvdProbeTimeoutBar5;
                Status = STATUS_SUCCESS;
            }
            else if (NT_SUCCESS(Status))
                Status = STATUS_IO_DEVICE_ERROR;
        }
        else if (NT_SUCCESS(Status) && Decode)
        {
            /* Keep the first all-VRAM cycle as the previously confirmed Main test. */
            const BOOLEAN MultiSlice = VramOnly && Cycle != 0;
            Buffers->ProbeMcTraffic = Recovery == Ps4UvdProbeMcTraffic;
            Buffers->ProbeSrbmTraffic = Recovery == Ps4UvdProbeSrbmTraffic;
            Status = Ps4GpuProbeLiverpoolDecode(Context, CpuSignature, Buffers, Workspace,
                                               MainSequence && !MultiSlice,
                                               MainSequence && !MultiSlice && (Cycle != 0 || VramOnly),
                                               MultiSlice, DriverKey, StageBase);
            Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot H.264 %s result=0x%08lx\n",
                      MultiSlice ? "four-slice IDR" : MainSequence ? "IPBB" : "IDR", (ULONG)Status);
        }
    }
    if (NT_SUCCESS(Status) &&
        (Buffers->DmaState == Ps4UvdDmaArmed ||
         ((BlockFetch || Buffers->ProbeSrbmTraffic) && Buffers->DmaState == Ps4UvdDmaDrainRequired)))
        Status = Ps4GpuRecordUvdProbeStage(DriverKey, StageBase + Ps4UvdProbeStageStop);
    if (SkipBar4)
        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: UVD one-shot simulating unavailable BAR4 for stop\n");
    if (Status == STATUS_SUCCESS && Recovery == Ps4UvdProbeNoStopAccess)
    {
        const PS4_UVD_BOOT_BUFFERS Before = *Buffers;
        const NTSTATUS Rejected = Ps4UvdStopAndReleaseLiverpool(Context->PciVendorId, Context->PciDeviceId,
                                                               CpuSignature, 0, 0, NULL, 0, Buffers);
        const BOOLEAN Retained = Buffers->DmaState == Ps4UvdDmaDrainRequired &&
                                 Buffers->Gmc == Before.Gmc && Buffers->BootEpoch == Before.BootEpoch &&
                                 Buffers->Ring.CpuVa == Before.Ring.CpuVa && Buffers->Ring.Size == Before.Ring.Size &&
                                 Buffers->Vcpu.CpuVa == Before.Vcpu.CpuVa && Buffers->Vcpu.Size == Before.Vcpu.Size;
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD simulated transport loss: stop=0x%08lx retained=%u\n",
                  (ULONG)Rejected, Retained ? 1U : 0U);
        if (Rejected != STATUS_INVALID_PARAMETER || !Retained)
        {
            /* The hardware still has a blocked batch. Do not trust cleanup
             * if the no-access stop changed its owner or released memory. */
            KeBugCheckEx(0x116, (ULONG_PTR)Context, 'DVU4', (ULONG_PTR)Rejected, Buffers->DmaState);
        }
        Status = Ps4UvdStopAndReleaseLiverpool(Context->PciVendorId, Context->PciDeviceId, CpuSignature,
                                               Context->Bar4IoBase, Context->Bar4IoSize, NULL, 0, Buffers);
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD stop with BAR5 withheld: status=0x%08lx\n", (ULONG)Status);
        if (Status != STATUS_SUCCESS)
            KeBugCheckEx(0x116, (ULONG_PTR)Context, 'DVU4', (ULONG_PTR)Status, Buffers->DmaState);
    }
    if (Status == STATUS_SUCCESS && Recovery == Ps4UvdProbeSrbmBlocked)
    {
        Status = Ps4UvdProbeLiverpoolSrbmBlocked(Context->PciVendorId, CpuSignature,
                                                Context->Bar4IoBase, Context->Bar4IoSize, Buffers);
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot SRBM blocked reset result=0x%08lx\n", (ULONG)Status);
    }
    if (Status == STATUS_SUCCESS && Recovery == Ps4UvdProbePciMmioLoss)
        Status = Ps4GpuProbeUvdPciMmioLoss(Context, CpuSignature);
    if (Status == STATUS_SUCCESS && Recovery == Ps4UvdProbeSrbmReset)
    {
        Status = Ps4UvdQuiesceLiverpoolViaIo(Context->PciVendorId, Context->PciDeviceId, CpuSignature,
                                             Context->Bar4IoBase, Context->Bar4IoSize,
                                             Context->Mmio, Context->Bar5Size, &Buffers->DmaState);
        if (Status == STATUS_SUCCESS)
            Status = Ps4UvdProbeLiverpoolSrbmReset(Context->PciVendorId, Context->PciDeviceId, CpuSignature,
                                                  Context->Bar4IoBase, Context->Bar4IoSize, Buffers->DmaState);
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot SRBM reset result=0x%08lx\n", (ULONG)Status);
    }
    const NTSTATUS ReleaseStatus = Ps4GpuStopAndReleaseUvdProbe(Context, SkipBar4);
    if (Status == STATUS_SUCCESS)
        Status = ReleaseStatus;
    return Status;
}

static VOID
Ps4GpuProbeLiverpoolOnce(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ PCWSTR ValueName,
    _In_ BOOLEAN Decode,
    _In_ BOOLEAN MainSequence,
    _In_ BOOLEAN VramOnly,
    _In_ PS4_UVD_PROBE_RECOVERY Recovery,
    _In_ ULONG CycleCount)
{
    UNICODE_STRING Name;
    int CpuId[4];
    ULONG SrbmStatus, SrbmReset;
    HANDLE DriverKey;
    NTSTATUS Status;

    Status = Ps4GpuRequireUvdCrashPolicy();
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD one-shot skipped: boot with AutoReboot=0 and CrashDumpEnabled=0 (0x%08lx)\n",
                  (ULONG)Status);
        return;
    }
    if (!Context->Hw.Gfx.Initialized)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD echo skipped: GFX geometry unavailable\n");
        return;
    }
    __cpuid(CpuId, 1);
    Status = Ps4UvdReadLiverpoolSrbmViaIo(Context->PciVendorId, Context->PciDeviceId, (ULONG)CpuId[0],
                                         Context->Bar4IoBase, Context->Bar4IoSize, &SrbmStatus, &SrbmReset);
    if (!NT_SUCCESS(Status) || SrbmReset != READ_REGISTER_ULONG((volatile ULONG *)Context->Mmio + 0x398))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD echo skipped: BAR4 recovery transport unconfirmed (0x%08lx)\n", (ULONG)Status);
        return;
    }

    RtlInitUnicodeString(&Name, ValueName);
    Status = IoOpenDeviceRegistryKey(PhysicalDeviceObject, PLUGPLAY_REGKEY_DRIVER, KEY_SET_VALUE, &DriverKey);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD echo skipped: cannot open one-shot opt-in (0x%08lx)\n", (ULONG)Status);
        return;
    }
    Status = ZwDeleteValueKey(DriverKey, &Name);
    if (NT_SUCCESS(Status))
    {
        /* The first cycle persists the consumed opt-in before touching UVD. */
        for (ULONG Cycle = 0; Cycle < CycleCount; ++Cycle)
        {
            const PS4_UVD_PROBE_RECOVERY CycleRecovery = Recovery == Ps4UvdProbeDmaSuite ?
                (Cycle == 0 ? Ps4UvdProbeSrbmTraffic : Cycle == 1 ? Ps4UvdProbeTimeoutBar5 :
                 Cycle == 2 ? Ps4UvdProbeNoStopAccess : Ps4UvdProbeNoTimeout) :
                (Cycle == 0 ? Recovery : Ps4UvdProbeNoTimeout);
            Status = Ps4GpuRunLiverpoolProbeCycle(Context, (ULONG)CpuId[0], DriverKey, Decode,
                                                 MainSequence, VramOnly, CycleRecovery, Cycle);
            Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD one-shot cycle=%lu/%lu result=0x%08lx\n", Cycle + 1, CycleCount, (ULONG)Status);
            if (!NT_SUCCESS(Status))
                break;
        }
        (VOID)Ps4GpuRecordUvdProbeStage(DriverKey, NT_SUCCESS(Status) ? Ps4UvdProbeStagePassed : Ps4UvdProbeStageFailed);
    }
    else
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD echo skipped: cannot consume one-shot opt-in (0x%08lx)\n", (ULONG)Status);
    }
    ZwClose(DriverKey);
}

NTSTATUS
SoftGpuPlatformValidatePdo(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PAGED_CODE();

    if (PhysicalDeviceObject == NULL)
        return STATUS_INVALID_PARAMETER;

    Ps4GpuConfigureLogging();
    Ps4GpuLogInitialize();
    Ps4GpuLog(Ps4GpuLogBoot, "PS4GPU: LiberNT PS4 GPU AddDevice PDO=%p (built " __DATE__ " " __TIME__ ")\n",
              PhysicalDeviceObject);
    Ps4GpuEnsureDriverRegistryValues(PhysicalDeviceObject);
    return STATUS_SUCCESS;
}

/* A PnP retry in this driver instance must not reinitialize unretired probe VRAM. */
static volatile LONG Ps4AdvancedProbeStalled;
static volatile LONG Ps4WarmDmaSealed;
static const GUID Ps4WarmDmaInterfaceGuid = PS4_WARM_DMA_INTERFACE_GUID;

NTSTATUS
SoftGpuPlatformQueryStart(
    _In_ PSOFTGPU_DEVICE Device,
    _In_ PDXGK_INTERFACE DxgkInterface,
    _Out_ PSOFTGPU_PLATFORM_CONFIG Config)
{
    PPS4GPU_CONTEXT Context;
    ULONG EdidCopied = 0;
    BOOLEAN VerifiedPciId;
    BOOLEAN ProbeUvdRegisters;
    NTSTATUS Status;

    PAGED_CODE();

    Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: QueryStart begin (Device=%p, built " __DATE__ " " __TIME__ ")\n",
              Device);

    if (Device == NULL || DxgkInterface == NULL || Config == NULL)
        return STATUS_INVALID_PARAMETER;

    if (InterlockedCompareExchange(&Ps4WarmDmaSealed, 0, 0) != 0)
        return STATUS_DEVICE_NOT_READY;

    if (Device->PlatformContext != NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: QueryStart refused while previous platform context is retained\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    RtlZeroMemory(Config, sizeof(*Config));
    if (InterlockedCompareExchange(&Ps4AdvancedProbeStalled, 0, 0))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: advanced raster probe stalled; reboot required before restarting adapter\n");
        return STATUS_DEVICE_NOT_READY;
    }

    Context = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Context), PS4GPU_TAG);
    if (Context == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Context, sizeof(*Context));
    KeInitializeMutex(&Context->UvdLock, 0);
    RtlCopyMemory(&Context->DxgkInterface,
                  DxgkInterface,
                  min((SIZE_T)DxgkInterface->Size, sizeof(Context->DxgkInterface)));
    Device->PlatformContext = Context;

    VerifiedPciId = Ps4GpuReadPciIds(DxgkInterface, Context);
    Context->PciIdsVerified = VerifiedPciId;
    Status = Ps4GpuFindResources(DxgkInterface, VerifiedPciId, Context);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Context->Mmio = MmMapIoSpace(Context->Bar5Phys, Context->Bar5Size, MmNonCached);
    if (Context->Mmio == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: failed to map BAR5 MMIO (0x%I64x, %lu bytes)\n",
                (ULONGLONG)Context->Bar5Phys.QuadPart,
                Context->Bar5Size);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    Ps4GpuLogUvdBootState(Context, VerifiedPciId);
    ProbeUvdRegisters = VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdRegisterProbe");
    if (ProbeUvdRegisters)
        Ps4GpuProbeLiverpoolRegisters(Context, "handoff");

    /*
     * Liverpool/Gladius PCI BAR0 is a legacy aperture. MC_VM_FB_OFFSET and
     * MC_VM_FB_LOCATION describe the CPU-visible APU VRAM window, including
     * the part outside that BAR. Prefer the MC window whenever both registers
     * are valid; the PCI resource remains the fallback.
     */
    {
        const ULONGLONG PciBarBase =
            (ULONGLONG)Context->Bar0Phys.QuadPart;
        const ULONGLONG PciBarSize = Context->Bar0Size;
        ULONG FbOffsetReg = Ps4RegRead32(Context->Mmio, Context->Bar5Size,
                                         PS4GPU_MC_VM_FB_OFFSET_REG);
        ULONG FbLocReg = Ps4RegRead32(Context->Mmio, Context->Bar5Size,
                                      PS4GPU_MC_VM_FB_LOCATION_REG);
        ULONG CfgMemMb = Ps4RegRead32(Context->Mmio, Context->Bar5Size,
                                      PS4GPU_CONFIG_MEMSIZE_REG);
        PS4_VRAM_WINDOW VramWindow;
        PS4_VRAM_WINDOW_SOURCE VramSource;

        if (!Ps4VramResolveCpuWindow(
                PciBarBase, PciBarSize, FbOffsetReg, FbLocReg, CfgMemMb,
                (ULONGLONG)PS4GPU_CURSOR_BUFFER_SIZE + PAGE_SIZE,
                &VramWindow, &VramSource))
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: no usable VRAM window (BAR=0x%I64x+0x%I64x "
                      "FB_OFFSET=0x%08lx FB_LOCATION=0x%08lx CONFIG_MEMSIZE=%lu)\n",
                      PciBarBase, PciBarSize, FbOffsetReg, FbLocReg, CfgMemMb);
            Status = STATUS_DEVICE_CONFIGURATION_ERROR;
            goto Fail;
        }
        Context->Bar0Phys.QuadPart = (LONGLONG)VramWindow.CpuBase;
        Context->Bar0Size = VramWindow.Size;
        Ps4GpuLog(Ps4GpuLogTrace,
                  "PS4GPU: resolved %s VRAM window CPU=0x%I64x+0x%I64x "
                  "MC=0x%I64x (%I64u MiB); PCI BAR0=0x%I64x+0x%I64x\n",
                  VramSource == Ps4VramWindowMcFramebuffer ? "MC" : "PCI",
                  VramWindow.CpuBase, VramWindow.Size, VramWindow.McBase,
                  VramWindow.Size / (1024ULL * 1024ULL),
                  PciBarBase, PciBarSize);
    }

    if (Context->Bar0Size == 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: no usable VRAM aperture found (PCI BAR0 and MC_VM_FB_OFFSET empty)\n");
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        goto Fail;
    }

    Status = Ps4Dce8Init(&Context->Dce8,
                         (volatile UCHAR *)Context->Mmio,
                         Context->Bar5Size,
                         (ULONGLONG)Context->Bar0Phys.QuadPart,
                         Context->Bar0Size);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4Dce8Init failed (0x%08lx)\n", Status);
        goto Fail;
    }
    Ps4GpuConfigureAudioSpread(&Context->Dce8);

    Status = Ps4GpuPartitionVram(Context);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: VRAM partitioning failed (0x%08lx)\n", Status);
        goto Fail;
    }

    /* Probe Panasonic MN864729/MN86471A HDMI bridge & read EDID (best-effort). */
    Ps4HdmiInit(&Context->Hdmi);
    Status = Ps4HdmiProbeAndReadEdid(&Context->Hdmi);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: HDMI/EDID probe returned 0x%08lx (using active/default modes)\n", Status);
    }
    else if (Context->Hdmi.EdidValid)
    {
        ULONG CopyLen = min(Context->Hdmi.EdidLength, (ULONG)sizeof(Config->Edid));
        if (NT_SUCCESS(Ps4HdmiGetEdid(&Context->Hdmi, Config->Edid, CopyLen, &EdidCopied)))
            Config->EdidLength = EdidCopied;
    }

    /* Map 16 KiB HW cursor buffer at tail of VRAM slab and register with DCE8. */
    Context->CursorVa = MmMapIoSpace(Context->CursorPhys, Context->CursorSize, MmWriteCombined);
    if (Context->CursorVa == NULL)
        Context->CursorVa = MmMapIoSpace(Context->CursorPhys, Context->CursorSize, MmNonCached);

    if (Context->CursorVa != NULL)
    {
        Status = Ps4Dce8SetupCursorBuffer(&Context->Dce8,
                                          (ULONGLONG)Context->CursorPhys.QuadPart,
                                          Context->CursorVa);
        if (NT_SUCCESS(Status))
        {
            Context->CursorReady = TRUE;
        }
        else
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4Dce8SetupCursorBuffer failed (0x%08lx), using SW cursor\n", Status);
            MmUnmapIoSpace(Context->CursorVa, Context->CursorSize);
            Context->CursorVa = NULL;
        }
    }
    else
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: cursor VRAM map failed, falling back to SW cursor\n");
    }

    Ps4GpuPopulateModes(Context, Config);
    if (Config->ModeCount == 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: no valid display modes fit scanout window\n");
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        goto Fail;
    }

    Config->CurrentMode = 0;
    Config->Width = Config->Modes[0].Width;
    Config->Height = Config->Modes[0].Height;
    Config->Format = D3DDDIFMT_A8R8G8B8;
    Config->ScanoutPhysicalAddress = Context->ScanoutPhys;
    Config->ScanoutPitch = Config->Modes[0].Pitch;
    Config->ScanoutSize = Context->ScanoutSize;
    /* Direct WC BAR0 VRAM scanout without shadow copy -> Device->ScanoutShadowed = FALSE. */
    Config->ScanoutShadow = NULL;
    Config->SystemDisplayDirect = TRUE;
    Config->MinimumAllocationSlabSize = Config->Modes[0].AllocationSlabSize;
    /* Leave GART headroom for command buffers, paging and other GTT allocations. */
    Config->PreferredAllocationSlabSize = (SIZE_T)PS4GPU_WDDM_RAM_MIB * 1024 * 1024;
    Config->SetMode = Ps4GpuSetMode;

    /*
     * Phase 2 hardware bring-up (GMC7 + Liverpool SCLK unlock + sDMA + GFX7).
     * Strictly non-fatal: Phase 1 DCE8 display stays healthy even if firmware
     * is absent or any Phase 2 engine fails bring-up/self-test.
     */
    {
        ULONGLONG ReservedDisplayOffset = 0;
        NTSTATUS HwStatus;

        if ((ULONGLONG)Context->VramSlabPhys.QuadPart >= (ULONGLONG)Context->Bar0Phys.QuadPart)
        {
            ReservedDisplayOffset =
                (ULONGLONG)Context->VramSlabPhys.QuadPart - (ULONGLONG)Context->Bar0Phys.QuadPart;
        }

        if (!VerifiedPciId ||
            !Ps4GpuCoreIsLiberntTarget(Context->PciVendorId,
                                       Context->PciDeviceId))
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: Phase 2/3 disabled without a qualified LiberNT PCI target\n");
            HwStatus = STATUS_DEVICE_NOT_READY;
        }
        else
        {
            HwStatus = Ps4HwInit(&Context->Hw,
                                 (volatile UCHAR *)Context->Mmio,
                                 Context->Bar5Size,
                                 Context->PciVendorId,
                                 Context->PciDeviceId,
                                 (ULONGLONG)Context->Bar0Phys.QuadPart,
                                 Context->Bar0Size,
                                 ReservedDisplayOffset,
                                 Context->VramSlabSize,
                                 Context->InterruptIsMsi,
                                 &Context->Dce8);
        }
        if (!NT_SUCCESS(HwStatus))
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Phase 2/3 Ps4HwInit returned 0x%08lx (non-fatal; Phase 1 display active)\n",
                    (ULONG)HwStatus);
        }
        else
        {
            Ps4GpuPublishHardwareMemorySize(Device->PhysicalDeviceObject, Context->Hw.Gmc.VramSize);
            if (ProbeUvdRegisters)
                Ps4GpuProbeLiverpoolRegisters(Context, "post-hw-init");
            if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"SdmaGpuVaProbe"))
                (VOID)Ps4SdmaProbeGpuVa(&Context->Hw.Sdma);
            if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdTlbProbe"))
            {
                HwStatus = Ps4Gmc7ProbeUvdTlb(&Context->Hw.Gmc);
                Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD TLB probe status=0x%08lx (UVD not started by probe)\n",
                          (ULONG)HwStatus);
            }
            if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdAliasProbe"))
            {
                HwStatus = Ps4Gmc7ProbeUvdAlias(&Context->Hw.Gmc, Ps4UvdPrepareLiverpoolAliasEchoPages, NULL, NULL);
                Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: UVD alias probe status=0x%08lx (UVD not started by probe)\n",
                          (ULONG)HwStatus);
            }
            if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdStagingProbe"))
                Ps4GpuProbeLiverpoolStaging(Context);
            if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdPciMmioProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdPciMmioProbeOnce", TRUE, TRUE, TRUE, Ps4UvdProbePciMmioLoss, 2);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdDmaSuiteOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdDmaSuiteOnce", TRUE, TRUE, TRUE, Ps4UvdProbeDmaSuite, 4);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdAliasEchoProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdAliasEchoProbeOnce", FALSE, FALSE, TRUE, Ps4UvdProbeAlias, 1);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdEchoProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdEchoProbeOnce", FALSE, FALSE, FALSE, Ps4UvdProbeNoTimeout, 1);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdIdrProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdIdrProbeOnce", TRUE, FALSE, FALSE, Ps4UvdProbeNoTimeout, 1);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdIpbbProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdIpbbProbeOnce", TRUE, TRUE, FALSE, Ps4UvdProbeNoTimeout, 1);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdRestartProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdRestartProbeOnce", TRUE, TRUE, FALSE, Ps4UvdProbeNoTimeout, 2);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdVramProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdVramProbeOnce", TRUE, TRUE, TRUE, Ps4UvdProbeNoTimeout, 2);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdSrbmProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdSrbmProbeOnce", TRUE, TRUE, TRUE, Ps4UvdProbeSrbmReset, 2);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdSrbmBlockedProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdSrbmBlockedProbeOnce", TRUE, TRUE, TRUE, Ps4UvdProbeSrbmBlocked, 2);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdMcTrafficProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdMcTrafficProbeOnce", TRUE, TRUE, TRUE, Ps4UvdProbeMcTraffic, 1);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdSrbmTrafficProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdSrbmTrafficProbeOnce", TRUE, TRUE, TRUE, Ps4UvdProbeSrbmTraffic, 2);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdTimeoutProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdTimeoutProbeOnce", TRUE, FALSE, TRUE, Ps4UvdProbeTimeoutBar4, 2);
            else if (VerifiedPciId && Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdBar5ProbeOnce"))
                Ps4GpuProbeLiverpoolOnce(Context, Device->PhysicalDeviceObject, L"UvdBar5ProbeOnce", TRUE, FALSE, TRUE, Ps4UvdProbeTimeoutBar5, 2);
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuBeginValidatedProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaResolveProbe"))
            {
                HwStatus = Ps4Gfx3dProbeMsaaResolve(&Context->Hw.Gfx3d, FALSE, FALSE);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA resolve probe status=0x%08lx\n", (ULONG)HwStatus);
                if (NT_SUCCESS(HwStatus))
                {
                    BOOLEAN TestDepth = Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxMsaaDepthProbe");
                    if (Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxMsaaRasterProbe"))
                    {
                        HwStatus = Ps4Gfx3dProbeMsaaRaster(&Context->Hw.Gfx3d,
                            Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxMsaaFmaskProbe"), TestDepth, FALSE);
                        Context->Hw.Gfx3d.MsaaResolveProbePassed = NT_SUCCESS(HwStatus);
                        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA raster probe status=0x%08lx\n", (ULONG)HwStatus);
                    }
                    if ((NT_SUCCESS(HwStatus) || HwStatus == STATUS_DATA_ERROR) && TestDepth)
                    {
                        HwStatus = Ps4Gfx3dProbeMsaaDepth(&Context->Hw.Gfx3d, FALSE);
                        Context->Hw.Gfx3d.MsaaDepthProbePassed = NT_SUCCESS(HwStatus);
                        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA depth probe status=0x%08lx\n", (ULONG)HwStatus);
                    }
                }
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaResolveProbe");
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuBeginValidatedProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaSrgbResolveProbe"))
            {
                NTSTATUS ProbeStatus = Ps4Gfx3dProbeMsaaResolve(&Context->Hw.Gfx3d, TRUE, FALSE);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA sRGB resolve probe status=0x%08lx\n", (ULONG)ProbeStatus);
                if (NT_SUCCESS(ProbeStatus) && Context->Hw.Gfx3d.MsaaResolveProbePassed)
                {
                    ProbeStatus = Ps4Gfx3dProbeMsaaRaster(&Context->Hw.Gfx3d, FALSE, FALSE, TRUE);
                    Context->Hw.Gfx3d.MsaaSrgbProbePassed = NT_SUCCESS(ProbeStatus);
                    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA sRGB raster/copy/load probe status=0x%08lx\n", (ULONG)ProbeStatus);
                }
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaSrgbResolveProbe");
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuBeginValidatedProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaDepthSrvProbe"))
            {
                NTSTATUS ProbeStatus = Ps4Gfx3dProbeMsaaDepthSrv(&Context->Hw.Gfx3d, PS4_3D_FMT_D32_FLOAT);
                Context->Hw.Gfx3d.MsaaDepthSrvProbePassed = NT_SUCCESS(ProbeStatus);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA D32 SRV probe status=0x%08lx\n", (ULONG)ProbeStatus);
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaDepthSrvProbe");
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Context->Hw.Gfx3d.MsaaDepthProbePassed &&
                Ps4GpuBeginValidatedProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaD16SrvProbe"))
            {
                NTSTATUS ProbeStatus = Ps4Gfx3dProbeMsaaDepthSrv(&Context->Hw.Gfx3d, PS4_3D_FMT_D16_UNORM);
                Context->Hw.Gfx3d.MsaaD16SrvProbePassed = NT_SUCCESS(ProbeStatus);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA D16 SRV probe status=0x%08lx\n", (ULONG)ProbeStatus);
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaD16SrvProbe");
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Context->Hw.Gfx3d.MsaaResolveProbePassed && Context->Hw.Gfx3d.MsaaDepthProbePassed &&
                Ps4GpuBeginValidatedProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaD32S8SrvsProbe"))
            {
                NTSTATUS ProbeStatus;
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: MSAA D32S8 SRVs probe begin\n");
                ProbeStatus = Ps4Gfx3dProbeMsaaDepthSrv(&Context->Hw.Gfx3d, PS4_3D_FMT_D32_FLOAT_S8X24_UINT);
                Context->Hw.Gfx3d.MsaaD32S8SrvsProbePassed = NT_SUCCESS(ProbeStatus);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA D32S8 SRVs probe status=0x%08lx\n", (ULONG)ProbeStatus);
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaD32S8SrvsProbe");
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Context->Hw.Gfx3d.MsaaDepthProbePassed &&
                Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxMsaaZ24Probe"))
            {
                NTSTATUS ProbeStatus = Ps4Gfx3dProbeMsaaDepth(&Context->Hw.Gfx3d, TRUE);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA native Z24 probe status=0x%08lx\n", (ULONG)ProbeStatus);
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxMsaaArrayProbe"))
            {
                NTSTATUS ProbeStatus = Ps4Gfx3dProbeMsaaArray(&Context->Hw.Gfx3d, FALSE, FALSE);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA array probe status=0x%08lx\n", (ULONG)ProbeStatus);
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxMsaaArrayFmaskProbe"))
            {
                NTSTATUS ProbeStatus;
                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: MSAA array FMASK probe begin\n");
                ProbeStatus = Ps4Gfx3dProbeMsaaArray(&Context->Hw.Gfx3d, TRUE, FALSE);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA array FMASK probe status=0x%08lx\n", (ULONG)ProbeStatus);
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxMsaaArrayRtvProbe"))
            {
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: MSAA array RTV boot probe disabled after a GFX ring stall\n");
            }
            Context->Hw.Gfx3d.ExperimentalMsaaArrayEnabled =
                VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Context->Hw.Gfx3d.MsaaResolveProbePassed &&
                Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxMsaaSliceSrvEnable");
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuBeginValidatedProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaIntegerClearProbe"))
            {
                NTSTATUS ProbeStatus = Ps4Gfx3dProbeMsaaResolve(&Context->Hw.Gfx3d, FALSE, TRUE);
                Context->Hw.Gfx3d.MsaaIntegerProbePassed = NT_SUCCESS(ProbeStatus);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA integer clear/draw/load/copy probe status=0x%08lx\n", (ULONG)ProbeStatus);
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaIntegerClearProbe");
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Context->Hw.Gfx3d.MsaaResolveProbePassed &&
                Ps4GpuBeginValidatedProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaFormatsProbe"))
            {
                NTSTATUS ProbeStatus = Ps4Gfx3dProbeMsaaFormats(&Context->Hw.Gfx3d, FALSE);
                Context->Hw.Gfx3d.MsaaFormatsProbePassed = NT_SUCCESS(ProbeStatus);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA formats probe status=0x%08lx\n", (ULONG)ProbeStatus);
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaFormatsProbe");
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Context->Hw.Gfx3d.MsaaResolveProbePassed &&
                Ps4GpuBeginValidatedProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaOpaqueFormatsProbe"))
            {
                NTSTATUS ProbeStatus = Ps4Gfx3dProbeMsaaFormats(&Context->Hw.Gfx3d, TRUE);
                Context->Hw.Gfx3d.MsaaOpaqueFormatsProbePassed = NT_SUCCESS(ProbeStatus);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: MSAA opaque formats probe status=0x%08lx\n", (ULONG)ProbeStatus);
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxMsaaOpaqueFormatsProbe");
            }
            if (Context->Hw.Gfx3d.AdvancedProbePending)
            {
                InterlockedExchange(&Ps4AdvancedProbeStalled, 1);
                Status = STATUS_IO_TIMEOUT;
                goto Fail;
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxStreamOutputProbe"))
            {
                HwStatus = Ps4Gfx3dProbeStreamOutputCounters(&Context->Hw.Gfx3d);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: stream output counter probe status=0x%08lx\n", (ULONG)HwStatus);
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxVsStreamOutputProbe"))
            {
                HwStatus = Ps4Gfx3dProbeVsStreamOutput(&Context->Hw.Gfx3d, FALSE);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: VS stream output probe status=0x%08lx\n", (ULONG)HwStatus);
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxVsSoDxbcProbe"))
            {
                HwStatus = Ps4Gfx3dProbeVsStreamOutput(&Context->Hw.Gfx3d, TRUE);
                Context->Hw.Gfx3d.CompiledVsSoProbePassed = NT_SUCCESS(HwStatus);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: compiled VS stream output probe status=0x%08lx\n", (ULONG)HwStatus);
                if (NT_SUCCESS(HwStatus) && Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxSoSlotsProbe"))
                {
                    HwStatus = Ps4Gfx3dProbeStreamOutputSlots(&Context->Hw.Gfx3d);
                    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: four-buffer stream output probe status=0x%08lx\n", (ULONG)HwStatus);
                }
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxDrawAutoProbe"))
            {
                HwStatus = Ps4Gfx3dProbeDrawAuto(&Context->Hw.Gfx3d);
                Context->Hw.Gfx3d.DrawAutoProbePassed = NT_SUCCESS(HwStatus);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: DrawAuto probe status=0x%08lx\n", (ULONG)HwStatus);
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
                Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxSeparateVsSrvProbe"))
            {
                HwStatus = Ps4Gfx3dProbeSeparateVsSrvs(&Context->Hw.Gfx3d);
                Context->Hw.Gfx3d.SeparateVsSrvsProbePassed = NT_SUCCESS(HwStatus);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: separate VS SRV nine-texture draw/readback status=0x%08lx\n", (ULONG)HwStatus);
            }
            if (VerifiedPciId && Ps4GpuBeginProbe(Context, Device->PhysicalDeviceObject, L"GfxTimestampProbe"))
            {
                ULONG TimestampHz = 0UL;
                HwStatus = Ps4GpuReadDriverDword(Device->PhysicalDeviceObject, L"GfxTimestampHz", &TimestampHz);
                if (!NT_SUCCESS(HwStatus))
                {
                    TimestampHz = 0UL;
                    if (HwStatus != STATUS_OBJECT_NAME_NOT_FOUND)
                        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: GfxTimestampHz unavailable (0x%08lx); calibration only\n", (ULONG)HwStatus);
                }
                HwStatus = Ps4Gfx3dProbeTimestamp(&Context->Hw.Gfx3d, TimestampHz);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 timestamp probe status=0x%08lx\n", (ULONG)HwStatus);
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxTimestampProbe");
            }
            if (VerifiedPciId && Ps4GpuBeginValidatedProbe(Context, Device->PhysicalDeviceObject, L"GfxConditionalExecProbe"))
            {
                HwStatus = Ps4Gfx3dProbeConditionalExecution(&Context->Hw.Gfx3d);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 cond_exec probe status=0x%08lx\n", (ULONG)HwStatus);
                if (NT_SUCCESS(HwStatus))
                {
                    HwStatus = Ps4Gfx3dProbeOcclusionReduction(&Context->Hw.Gfx3d);
                    Context->Hw.Gfx3d.DrawPredicateProbePassed = NT_SUCCESS(HwStatus);
                    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 occlusion reduction probe status=0x%08lx\n", (ULONG)HwStatus);
                    if (NT_SUCCESS(HwStatus))
                    {
                        HwStatus = Ps4Gfx3dProbePredicatedResource(&Context->Hw.Gfx3d, PS4_3D_OP_CLEAR_RTV);
                        Context->Hw.Gfx3d.ResourcePredicateProbePassed = NT_SUCCESS(HwStatus);
                        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 predicated clear probe status=0x%08lx\n", (ULONG)HwStatus);
                        if (NT_SUCCESS(HwStatus))
                        {
                            HwStatus = Ps4Gfx3dProbePredicatedResource(&Context->Hw.Gfx3d, PS4_3D_OP_COPY_LINEAR);
                            Context->Hw.Gfx3d.LinearCopyPredicateProbePassed = NT_SUCCESS(HwStatus);
                            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 predicated linear copy probe status=0x%08lx\n", (ULONG)HwStatus);
                            if (NT_SUCCESS(HwStatus))
                            {
                                HwStatus = Ps4Gfx3dProbePredicatedResource(&Context->Hw.Gfx3d, PS4_3D_OP_COPY_2D);
                                Context->Hw.Gfx3d.RectCopyPredicateProbePassed = NT_SUCCESS(HwStatus);
                                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 predicated rect copy probe status=0x%08lx\n", (ULONG)HwStatus);
                            }
                        }
                    }
                }
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxConditionalExecProbe");
            }
            if (VerifiedPciId && Ps4GpuBeginValidatedProbe(Context, Device->PhysicalDeviceObject, L"GfxPipelineStatsProbe"))
            {
                HwStatus = Ps4Gfx3dProbePipelineStats(&Context->Hw.Gfx3d, FALSE);
                Context->Hw.Gfx3d.PipelineStatsProbePassed = NT_SUCCESS(HwStatus);
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 pipeline stats probe status=0x%08lx\n", (ULONG)HwStatus);
                if (NT_SUCCESS(HwStatus) && Context->Hw.Gfx3d.DrawPredicateProbePassed)
                {
                    HwStatus = Ps4Gfx3dProbePipelineStats(&Context->Hw.Gfx3d, TRUE);
                    Context->Hw.Gfx3d.DispatchPredicateProbePassed = NT_SUCCESS(HwStatus);
                    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GFX7 predicated dispatch probe status=0x%08lx\n", (ULONG)HwStatus);
                }
                Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxPipelineStatsProbe");
            }
            if (VerifiedPciId && Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH)
            {
                if (Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxPointGsProbe"))
                {
                    HwStatus = Ps4Gfx3dProbeAdvancedRaster(&Context->Hw.Gfx3d);
                    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: compiled point GS probe status=0x%08lx\n", (ULONG)HwStatus);
                    if (HwStatus == STATUS_SUCCESS &&
                        Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxGeometryGsProbe"))
                    {
                        HwStatus = Ps4Gfx3dProbeGeometryGs(&Context->Hw.Gfx3d);
                        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: compiled geometry GS probe status=0x%08lx\n", (ULONG)HwStatus);
                        if (HwStatus == STATUS_SUCCESS &&
                            Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxGsSoProbe"))
                        {
                            HwStatus = Ps4Gfx3dProbeGeometryStreamOutput(&Context->Hw.Gfx3d,
                                Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxSoStatsProbe"));
                            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: geometry stream output probe status=0x%08lx\n", (ULONG)HwStatus);
                        }
                    }
                }
                if (Ps4GpuBeginProbe(Context, Device->PhysicalDeviceObject, L"GfxTessProbe"))
                {
                    HwStatus = Ps4Gfx3dProbeTessellation(&Context->Hw.Gfx3d);
                    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation probe status=0x%08lx\n", (ULONG)HwStatus);
                    if (HwStatus == STATUS_SUCCESS && Context->Hw.Gfx3d.GeometryGsProbePassed &&
                        Ps4GpuDisarmProbe(Device->PhysicalDeviceObject, L"GfxTessGsProbe"))
                    {
                        HwStatus = Ps4Gfx3dProbeTessGeometry(&Context->Hw.Gfx3d);
                        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: tessellation GS probe status=0x%08lx\n", (ULONG)HwStatus);
                        if (!Context->Hw.Gfx3d.AdvancedProbePending)
                            (VOID)Ps4GpuWriteDriverDword(Device->PhysicalDeviceObject, L"GfxTessGsProbe", 1UL);
                    }
                    Ps4GpuEndProbe(Context, Device->PhysicalDeviceObject, L"GfxTessProbe");
                }
            }
            if (Context->Hw.Gfx3d.AdvancedProbePending)
            {
                InterlockedExchange(&Ps4AdvancedProbeStalled, 1);
                Status = !NT_SUCCESS(HwStatus) ? HwStatus : STATUS_IO_TIMEOUT;
                goto Fail;
            }
        }
    }

    Context->VideoFirmwareLegalConsent =
        Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"VideoFirmwareLegalConsent");
    Context->UvdHardwareQualified =
        Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdHardwareQualified");
    Context->UvdBoot.FirmwareLegalConsent = Context->VideoFirmwareLegalConsent;
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    Context->GfxResetProbeArmed =
        Ps4GpuConsumeProbeOptIn(Device->PhysicalDeviceObject, L"WddmGfxResetProbe", 1) != 0;
#endif
    if (Context->GfxResetProbeArmed)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: suppressing experimental UVD for the isolated GFX reset probe\n");
    }
    else if (VerifiedPciId &&
             Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
             Context->Hw.Initialized && Context->Hw.Gfx.Initialized &&
             Context->VideoFirmwareLegalConsent && Context->UvdHardwareQualified &&
             Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"UvdEnableExperimental"))
    {
        int CpuId[4];
        ULONG Srbm, Reset;
        __cpuid(CpuId, 1);
        Status = Ps4GpuRequireUvdCrashPolicy();
        if (Status == STATUS_SUCCESS)
            Status = Ps4UvdReadLiverpoolSrbmViaIo(
                Context->PciVendorId, Context->PciDeviceId, (ULONG)CpuId[0],
                Context->Bar4IoBase, Context->Bar4IoSize, &Srbm, &Reset);
        Context->UvdEnabled = Status == STATUS_SUCCESS;
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: qualified UVD availability=0x%08lx\n",
                  (ULONG)Status);
    }

    Ps4GpuLog(Ps4GpuLogBoot, "PS4GPU: QueryStart ready: %lux%lu (pitch=%lu), %lu modes, EdidLen=%lu, HwCursor=%u\n",
            Config->Width,
            Config->Height,
            Config->ScanoutPitch,
            Config->ModeCount,
            Context->Hdmi.EdidValid ? Context->Hdmi.EdidLength : 0UL,
            (ULONG)Context->CursorReady);
    return STATUS_SUCCESS;

Fail:
    {
        NTSTATUS CleanupStatus = Ps4GpuCleanupContext(Device);
        if (!NT_SUCCESS(CleanupStatus))
            return CleanupStatus;
    }
    return Status;
}

static VOID
Ps4GpuQuarantineStartupDma(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ const CHAR *Reason)
{
    KIRQL OldIrql;

    /* Close admission, not ownership: stop/reset must still check the real fence. */
    Context->StartupDmaQuarantined = TRUE;
    if (Context->WddmDma.Initialized)
    {
        KeAcquireSpinLock(&Context->WddmDma.Lock, &OldIrql);
        Context->WddmDma.Enabled = FALSE;
        KeReleaseSpinLock(&Context->WddmDma.Lock, OldIrql);
    }
    Ps4GpuLog(Ps4GpuLogError, "PS4GPU: startup DMA quarantined (%s); hardware submissions disabled\n", Reason);
}

NTSTATUS
SoftGpuPlatformStartScanout(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PPS4GPU_CONTEXT Context;
    BOOLEAN Connected;
    NTSTATUS Status;
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    BOOLEAN GfxResetProbe;
    ULONG TransferProbe;
#endif

    if (Device == NULL || Device->PlatformContext == NULL)
        return STATUS_INVALID_PARAMETER;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Context->Hw.Gmc.GartMdlInvalidationFailed && !Context->StartupDmaQuarantined)
        Ps4GpuQuarantineStartupDma(Context, "GART invalidation unconfirmed");
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    TransferProbe = Ps4GpuConsumeProbeOptIn(Device->PhysicalDeviceObject, L"VidMmSdmaTransfer", 9);
#endif
    if (!Context->Dce8.Initialized)
        return STATUS_DEVICE_NOT_READY;

    /* Advertise HDMI output after SoftGpuQueryAcpiPanel's default probe. */
    Device->ChildOutputTechnology = D3DKMDT_VOT_HDMI;
    Device->PlatformQueryConnection = NULL;
    /* Cold-boot EDID is not refreshed when the sink changes. */
    if (Context->Hdmi.LiveLinkPreserved)
    {
        Status = Ps4HdmiQueryConnection(&Connected);
        if (NT_SUCCESS(Status))
        {
            Device->PlatformQueryConnection = Ps4HdmiQueryConnection;
            Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: HDMI polled HPD (connected=%u)\n", (ULONG)Connected);
        }
        else
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: HDMI HPD unavailable (0x%08lx); keeping always-connected output\n", Status);
        }
    }

    /*
     * Use direct WC BAR0 VRAM scanout (Device->ScanoutShadowed == FALSE).
     * PlatformDirectScanout starts FALSE and is enabled below only if hardware
     * cursor, WDDM sDMA0 GART DMA, 2D engine, and BAR0 scanout MC address are
     * all active.
     */
    Device->PlatformDirectScanout = FALSE;
    Device->PlatformHardwarePointer = Context->CursorReady;

    if (Context->ScanoutMcAddr == 0)
    {
        (VOID)Ps4Dce8CpuPhysToMc(&Context->Dce8,
                                 (ULONGLONG)Context->ScanoutPhys.QuadPart,
                                 &Context->ScanoutMcAddr);
    }

    /*
     * Ensure DCE8 points at our BAR0 scanout window (adopting the live UEFI
     * stub primary address seamlessly when AdoptedBootPrimary is TRUE).
     */
    Status = Ps4Dce8SetPrimary(&Context->Dce8,
                               (ULONGLONG)Context->ScanoutPhys.QuadPart,
                               Device->ScanoutPitch,
                               Device->Width,
                               Device->Height);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: initial Ps4Dce8SetPrimary failed (0x%08lx)\n", Status);
        return Status;
    }

    Ps4Dce8FlushHdp(&Context->Dce8);

    /*
     * Configure DCE8 DP audio (DTO1, Azalia Pin 0, AFMT, DP_SEC) FIRST, then
     * route HDMI audio through the Panasonic MN864729/MN86471A bridge.
     * Strictly non-fatal and safe on a live UEFI-preserved display link.
     */
    {
        NTSTATUS AudStatus = Ps4Dce8ConfigureAudio(&Context->Dce8);
        if (!NT_SUCCESS(AudStatus))
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4Dce8ConfigureAudio returned 0x%08lx (non-fatal)\n", AudStatus);
        }
        else if (KeGetCurrentIrql() == PASSIVE_LEVEL)
        {
            NTSTATUS BridgeAudStatus = Ps4HdmiConfigureAudio(&Context->Hdmi);
            if (!NT_SUCCESS(BridgeAudStatus))
            {
                Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4HdmiConfigureAudio returned 0x%08lx (non-fatal)\n",
                          BridgeAudStatus);
            }
        }
    }

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    GfxResetProbe = Context->GfxResetProbeArmed;
    Context->GfxResetProbeArmed = FALSE;
    if (GfxResetProbe)
    {
        NTSTATUS ProbeStatus = STATUS_DEVICE_NOT_READY;

        if (!Context->StartupDmaQuarantined && !Context->WddmDma.Initialized &&
            !Context->UvdEnabled && (Context->UvdBoot.DmaState == Ps4UvdDmaUnarmed ||
                                     Context->UvdBoot.DmaState == Ps4UvdDmaStopped) &&
            !Context->Hw.Ih.Enabled && Context->Hw.Sdma.Initialized)
        {
            ProbeStatus = Ps4SdmaCheckDrained(&Context->Hw.Sdma);
            if (ProbeStatus == STATUS_SUCCESS)
                ProbeStatus = Ps4Gfx7ProbeResetDrainedRing(&Context->Hw.Gfx);
            else
                Ps4GpuLog(Ps4GpuLogError, "PS4GPU: GFX reset probe SDMA drain refused (0x%08lx)\n", (ULONG)ProbeStatus);
        }
        else
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: GFX reset probe preflight refused: quarantine=%u WDDM=%u UVD=%u UVD-DMA=%u IH=%u SDMA=%u\n",
                      (ULONG)Context->StartupDmaQuarantined, (ULONG)Context->WddmDma.Initialized,
                      (ULONG)Context->UvdEnabled, (ULONG)Context->UvdBoot.DmaState,
                      (ULONG)Context->Hw.Ih.Enabled, (ULONG)Context->Hw.Sdma.Initialized);
        }
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WddmGfxResetProbe result=0x%08lx\n", (ULONG)ProbeStatus);
        if (ProbeStatus != STATUS_SUCCESS)
            Ps4GpuQuarantineStartupDma(Context, "GFX reset probe failed");
        else
        {
            InterlockedExchange(&Context->Hw.Gfx3d.BaseStateInitialized, 0);
            InterlockedExchange(&Context->Hw.Gfx3d.WddmNeedsClearState, 1);
        }
    }
#endif

    /*
     * Enable GPU interrupts only after Device->DxgkInterface is populated and
     * scanout is live so the very first VBlank/EOP/sDMA IRQ always has a valid
     * DxgkCbQueueDpc callback. Attach IH to DCE8 for interrupt-driven VBlank.
     */
    if (Context->Hw.Ih.Initialized && !Context->Hw.Gfx.ResetQuarantined)
    {
        Ps4IhEnableInterrupts(&Context->Hw.Ih, Context->Dce8.ActiveCrtc);
        Ps4Dce8AttachIh(&Context->Dce8, &Context->Hw.Ih);
    }

    /*
     * Initialize hardware WDDM Node-0 DMA now that SoftGpuAllocateFrameBuffer
     * has populated Device->FrameBufferPhys/FrameBufferSize.
     */
    if (!Context->StartupDmaQuarantined && Context->Hw.Gmc.Initialized && Context->Hw.Sdma.Initialized &&
        !Ps4Gfx7StartupAdmissionBlocked(&Context->Hw.Gfx))
    {
        NTSTATUS WddmStatus;

        Ps4GpuConfigureUnsnoopedRam(Device, &Context->Hw.Gmc);
        WddmStatus = Ps4WddmDmaInit(&Context->WddmDma,
                                    Device,
                                    &Context->Hw.Gmc,
                                    &Context->Hw.Sdma,
                                    &Context->Hw.Gfx,
                                    &Context->Hw.Gfx3d,
                                    &Context->Hw.Ih);
        if (Context->Hw.Gmc.GartMdlInvalidationFailed)
            Ps4GpuQuarantineStartupDma(Context, "WDDM GART mapping unconfirmed");
        if (!NT_SUCCESS(WddmStatus))
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: Ps4WddmDmaInit failed (0x%08lx), using software WDDM DMA\n",
                      WddmStatus);
        }
        else
        {
            Ps4GpuConfigureDrawBatch(&Context->WddmDma);
            Ps4GpuConfigureEngineWait(&Context->WddmDma);
            Ps4GpuConfigurePresentSourceWait(&Context->WddmDma);
            Ps4GpuConfigureBufferCopies(&Context->Hw.Gfx3d);
        }
    }

    /* Run the compute readback after the runtime interrupt and DMA setup.
     * On Liverpool2 the same smoke test passed live after failing in QueryStart. */
    if (!Context->StartupDmaQuarantined && Context->Hw.Gfx3d.Initialized &&
        !Ps4Gfx7StartupAdmissionBlocked(&Context->Hw.Gfx))
    {
        NTSTATUS SmokeStatus = Ps4Gfx3dSmokeTest(&Context->Hw.Gfx3d, NULL);
        if (Context->Hw.Gmc.GartMdlInvalidationFailed)
            Ps4GpuQuarantineStartupDma(Context, "GFX3D GART mapping unconfirmed");
        if (!NT_SUCCESS(SmokeStatus))
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: StartScanout GFX3D smoke test returned 0x%08lx (render=0x%08lx compute=0x%08lx)\n",
                      (ULONG)SmokeStatus,
                      (ULONG)Context->Hw.Gfx3d.RenderTestStatus,
                      (ULONG)Context->Hw.Gfx3d.ComputeTestStatus);
        }
    }

#ifdef PS4GPU_RESERVE_WDDM_VRAM
    if (Context->Hw.Gmc.Initialized &&
        Context->Hw.Gmc.WddmVramReserve.Size == 0)
    {
        NTSTATUS ReserveStatus = Ps4Gmc7ReserveWddmVram(&Context->Hw.Gmc);

        if (!NT_SUCCESS(ReserveStatus))
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: cannot reserve WDDM VRAM tail of BAR (0x%08lx)\n",
                      (ULONG)ReserveStatus);
        }
    }
#endif

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    if (Ps4Gfx7StartupAdmissionBlocked(&Context->Hw.Gfx) ||
        Context->Hw.Gfx3d.SmokeRenderBo.Size != 0 || Context->Hw.Gfx3d.SmokeDstBo.Size != 0)
        Ps4GpuQuarantineStartupDma(Context, "GFX/MEC ownership unconfirmed");

    if (GfxResetProbe == 0 && !Context->StartupDmaQuarantined && Context->WddmDma.Gfx3dReady)
    {
        ULONG Probe = Ps4GpuConsumeProbeOptIn(Device->PhysicalDeviceObject, L"WddmGfxDrainProbe", 2);

        if (Probe != 0)
        {
            NTSTATUS DrainStatus = Ps4Gfx7CheckDrained(&Context->Hw.Gfx);

            Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WddmGfxDrainProbe result=0x%08lx compute=%u\n",
                      (ULONG)DrainStatus, Context->Hw.Gfx.ComputeRing.Ready ? 1U : 0U);
            if (Probe == 2 && DrainStatus == STATUS_SUCCESS && Context->Hw.Gfx.ComputeRing.Ready)
            {
                DrainStatus = Ps4Gfx7StopComputeQueue(&Context->Hw.Gfx);
                Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WddmGfxDrainProbe MEC stop=0x%08lx published=%u\n",
                          (ULONG)DrainStatus, Context->Hw.Gfx.ComputeQueuePublished ? 1U : 0U);
                if (DrainStatus != STATUS_SUCCESS)
                    Ps4GpuQuarantineStartupDma(Context, "MEC stop unconfirmed");
            }
        }
    }
    if (GfxResetProbe == 0 && Context->WddmDma.Enabled &&
        Ps4GpuConsumeProbeOptIn(Device->PhysicalDeviceObject, L"WddmSdmaStopProbe", 1))
    {
        Ps4GpuQuarantineStartupDma(Context, "SDMA0 stop qualification");
    }
    if (Context->WddmDma.Enabled && Context->WddmDma.Gfx3dReady &&
        Context->Hw.Gmc.WddmVramReserve.Size != 0)
    {
        const PS4_VRAM_RESERVATION *Range = &Context->Hw.Gmc.WddmVramReserve;
        PHYSICAL_ADDRESS Physical;
        PVOID Mapping;

        Physical.QuadPart = (LONGLONG)Range->CpuPhys;
        Mapping = MmMapIoSpace(Physical, (SIZE_T)Range->Size, MmWriteCombined);
        if (Mapping == NULL)
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: cannot map WDDM VRAM; local segment disabled\n");
        }
        else
        {
            BOOLEAN Publish = TRUE;
            ULONG GpuVaProbe = 0;

            Device->LocalMemoryPhysical = Physical;
            Device->LocalMemorySize = (SIZE_T)Range->Size;
            Device->LocalMemory = Mapping;
#if (PS4GPU_WDDM_TARGET_LEVEL >= 2000)
            if (GfxResetProbe == 0)
                GpuVaProbe = Ps4GpuConsumeProbeOptIn(Device->PhysicalDeviceObject, L"WddmGpuVaProbe", 23);
            if (!Ps4GpuCanPublishVramAfterGpuVaProbe(Device, GpuVaProbe))
            {
                Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA probe failed; local segment not published\n");
                Publish = FALSE;
            }
#endif
            if (TransferProbe != 0 && GpuVaProbe == 0 && !GfxResetProbe)
            {
                const BOOLEAN EnableDirectWc = TransferProbe == 8 || TransferProbe == 9;
                const ULONG DirectWcProbeBytes = TransferProbe == 9 ? PS4_WDDM_VIDMM_LARGE_UPLOAD_BYTES :
                    (TransferProbe == 7 || TransferProbe == 8) ? PS4_WDDM_VIDMM_DIRECT_UPLOAD_MAX_BYTES : 0;
                NTSTATUS TransferStatus = Ps4WddmDmaInitializeVidMmTransfer(&Context->WddmDma,
                                                                         TransferProbe == 2,
                                                                         TransferProbe == 3 || TransferProbe == 5 ||
                                                                         DirectWcProbeBytes != 0,
                                                                         TransferProbe == 6 ? Ps4SdmaVidMmAfterPrefix :
                                                                         TransferProbe == 4 ? Ps4SdmaVidMmBeforeFetch :
                                                                                              Ps4SdmaVidMmNoProbe,
                                                                         TransferProbe == 5 || EnableDirectWc,
                                                                         DirectWcProbeBytes, EnableDirectWc);
                if (DirectWcProbeBytes != 0)
                    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: VidMm direct WC startup probe result=0x%08lx\n", (ULONG)TransferStatus);
                if (!NT_SUCCESS(TransferStatus))
                    Ps4GpuLog(Ps4GpuLogError, "PS4GPU: VidMm SDMA transfer unavailable (0x%08lx)\n", (ULONG)TransferStatus);
                if (Context->WddmDma.VidMmTransferUnretiredFence != 0)
                {
                    Ps4GpuQuarantineStartupDma(Context, "VidMm SDMA fence unretired");
                    Ps4GpuLog(Ps4GpuLogError, "PS4GPU: VidMm SDMA probe not retired; local segment not published\n");
                    Publish = FALSE;
                }
                else if (DirectWcProbeBytes != 0 &&
                         (Context->Hw.Gmc.GartMdlInvalidationFailed ||
                          (!NT_SUCCESS(TransferStatus) && Context->WddmDma.VidMmTransferBacking != NULL)))
                {
                    Ps4GpuQuarantineStartupDma(Context, "VidMm direct WC DMA or GART ownership unconfirmed");
                    Publish = FALSE;
                }
                TransferProbe = 0;
            }
            if (Publish)
            {
                Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM VRAM segment %lu CPU=0x%I64x MC=0x%I64x size=0x%I64x\n",
                          SoftGpuLocalMemorySegmentId(Device),
                          Range->CpuPhys, Range->GpuMcAddr, Range->Size);
            }
            else
            {
                /* The reservation remains in GMC ownership until hardware stops. */
                MmUnmapIoSpace(Mapping, Device->LocalMemorySize);
                Device->LocalMemory = NULL;
                Device->LocalMemorySize = 0;
                Device->LocalMemoryPhysical.QuadPart = 0;
            }
        }
    }
    if (TransferProbe != 0)
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: VidMmSdmaTransfer=%lu not run: WDDM prerequisites or probe isolation\n",
                  TransferProbe);
    if (Context->StartupDmaQuarantined)
        (VOID)Ps4SdmaStopStartupQueue(&Context->Hw.Sdma,
            Context->WddmDma.VidMmTransferUnretiredFence != 0 ? PS4_WDDM_VIDMM_SDMA_INSTANCE : 0);
#endif

    if (!Context->WddmDma.Enabled)
    {
        Context->Hw.Gfx3d.PipelineStatsProbePassed = FALSE;
        Context->Hw.Gfx3d.DispatchPredicateProbePassed = FALSE;
        Context->Hw.Gfx3d.SeparateVsSrvsProbePassed = FALSE;
        Context->Hw.Gfx3d.CompiledVsSoProbePassed = FALSE;
        Context->Hw.Gfx3d.MultiSlotSoProbePassed = FALSE;
        Context->Hw.Gfx3d.GsSoProbePassed = FALSE;
        Context->Hw.Gfx3d.SoStatsProbePassed = FALSE;
        Context->Hw.Gfx3d.ExperimentalTimestampHz = 0UL;
    }
    Context->Hw.Gfx3d.ExperimentalPsUavsEnabled = Context->PciIdsVerified &&
        Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
        Context->WddmDma.Enabled && Context->WddmDma.Gfx3dReady &&
        Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxExperimentalPsUavs");
    Context->Hw.Gfx3d.MsaaTargetsEnabled = Context->PciIdsVerified &&
        Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
        Context->WddmDma.Enabled && Context->WddmDma.Gfx3dReady && Context->Hw.Gfx3d.MsaaResolveProbePassed &&
        Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxExperimentalMsaaTargets");
    Context->Hw.Gfx3d.ExperimentalSrvExtEnabled = Context->PciIdsVerified &&
        Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
        Context->WddmDma.Enabled && Context->WddmDma.Gfx3dReady &&
        Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxExperimentalSrvExt");
    Context->Hw.Gfx3d.ShaderScratchEnabled = Context->PciIdsVerified &&
        Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
        Context->WddmDma.Enabled && Context->WddmDma.Gfx3dReady &&
        Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxShaderScratch");
    Context->Hw.Gfx3d.TextureFormatsEnabled = Context->PciIdsVerified &&
        Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
        Context->WddmDma.Enabled && Context->WddmDma.Gfx3dReady &&
        Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxTextureFormats");
    Context->Hw.Gfx3d.DepthMipsEnabled = Context->PciIdsVerified &&
        Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
        Context->WddmDma.Enabled && Context->WddmDma.Gfx3dReady &&
        Ps4GpuValidatedGate(Device->PhysicalDeviceObject, L"GfxDepthMips");
    /* The HTILE layout is that of the 8 pipes and 8 RBs of Liverpool. */
    Context->Hw.Gfx3d.HtileEnabled = Context->PciIdsVerified &&
        Context->PciVendorId == PS4GPU_PCI_VENDOR_AMD && Context->PciDeviceId == PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH &&
        Context->WddmDma.Enabled && Context->WddmDma.Gfx3dReady;
    {
        ULONG HiZ = 0UL;

        if (NT_SUCCESS(Ps4GpuReadParameterDword(L"GfxHiZ", &HiZ)) && HiZ == 1UL)
            Ps4GpuLog(Ps4GpuLogBoot, "ps4gpu: GfxHiZ=1: HTILE for D3D10/11 depth is %s\n",
                      Context->Hw.Gfx3d.HtileEnabled ? "on" : "unavailable");
        else
            Context->Hw.Gfx3d.HtileEnabled = FALSE;
    }
    Context->Hw.Gfx3d.ResourceMinLodTestEnabled = Context->WddmDma.Enabled &&
        Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxResourceMinLodTest");
    Context->Hw.Gfx3d.FeatureLevel11TestEnabled = Context->WddmDma.Enabled &&
        Ps4GpuProbeEnabled(Device->PhysicalDeviceObject, L"GfxFeatureLevel11Test");
    if (Context->CursorReady &&
        Context->WddmDma.Enabled &&
        Context->Hw.Engine2d.Enabled &&
        Context->ScanoutMcAddr != 0)
    {
        Device->PlatformDirectScanout = TRUE;
    }
    Ps4GpuConfigureFlips(Device, Context);

    Ps4GpuLog(Ps4GpuLogBoot, "PS4GPU: StartScanout ok: %lux%lu pitch=%lu scanout=0x%I64x(mc=0x%I64x) va=%p HwCursor=%u IH=%u(%s) WddmDma=%u PlatformDirectScanout=%u\n",
             Device->Width,
             Device->Height,
             Device->ScanoutPitch,
             (ULONGLONG)Context->ScanoutPhys.QuadPart,
             Context->ScanoutMcAddr,
             Device->Scanout,
             Device->PlatformHardwarePointer ? 1U : 0U,
             (Context->Hw.Ih.Initialized && Context->Hw.Ih.Enabled) ? 1U : 0U,
             Context->InterruptIsMsi ? "MSI" : "INTx",
             Context->WddmDma.Enabled ? 1U : 0U,
             Device->PlatformDirectScanout ? 1U : 0U);
    return STATUS_SUCCESS;
}

static VOID NTAPI
Ps4GpuReferenceVidMmTransfer(_In_ PVOID Context)
{
    PPS4_WDDM_DMA_STATE Wddm = Context;
    ObReferenceObject(Wddm->Device->PhysicalDeviceObject);
}

static VOID NTAPI
Ps4GpuDereferenceVidMmTransfer(_In_ PVOID Context)
{
    const PS4_WDDM_DMA_STATE *Wddm = Context;
    ObDereferenceObject(Wddm->Device->PhysicalDeviceObject);
}

static NTSTATUS NTAPI
Ps4GpuTransferVidMmPlacement(
    _In_ PVOID Context,
    _In_ ULONG SegmentId,
    _In_ ULONGLONG SegmentOffset,
    _Inout_updates_bytes_(Size) PVOID Backing,
    _In_ SIZE_T Size,
    _In_ BOOLEAN ToSegment,
    _In_opt_ PRXGK_VIDMM_COPY_FROM_BACKING CopyFromBacking,
    _Out_ PBOOLEAN DmaPending)
{
    return Ps4WddmDmaTransferPlacement(Context, SegmentId, SegmentOffset, Backing,
                                       Size, ToSegment, CopyFromBacking, DmaPending);
}

static BOOLEAN NTAPI
Ps4GpuRetireVidMmTransfer(_In_ PVOID Context)
{
    return Ps4WddmDmaRetireVidMmTransfer(Context);
}

static NTSTATUS NTAPI
Ps4GpuUploadVidMmMdl(
    _In_ PVOID Context,
    _In_ ULONG SegmentId,
    _In_ ULONGLONG SegmentOffset,
    _In_ PMDL Source,
    _In_ SIZE_T Size,
    _Out_ PBOOLEAN DmaPending)
{
    return Ps4WddmDmaUploadVidMmMdl(Context, SegmentId, SegmentOffset, Source, Size, DmaPending);
}

/* A decoder that runs is stopped by the quiesce; one that did not stop is not trusted. */
static BOOLEAN
Ps4GpuWarmRestartReady(_In_ PPS4GPU_CONTEXT Context)
{
    return !Context->StartupDmaQuarantined && Context->PciIdsVerified &&
           Context->Hw.Gfx.Initialized && Context->Hw.Sdma.Initialized &&
           Context->UvdBoot.DmaState != Ps4UvdDmaStopUnproven &&
           InterlockedCompareExchange(&Ps4WarmDmaSealed, 0, 0) == 0;
}

/*
 * The register sequence of Ps4GpuStopAndReleaseUvdProbe. A failure is returned, not
 * a bugcheck: shutdown still has volumes to flush, and then resets the console. The
 * buffers stay allocated, as nothing runs that could reuse them.
 */
static NTSTATUS
Ps4GpuStopUvdForWarmRestart(_Inout_ PPS4GPU_CONTEXT Context)
{
    NTSTATUS Status = STATUS_SUCCESS;
    int CpuId[4];

    KeWaitForSingleObject(&Context->UvdLock, Executive, KernelMode, FALSE, NULL);
    if (Context->UvdBoot.DmaState != Ps4UvdDmaUnarmed &&
        Context->UvdBoot.DmaState != Ps4UvdDmaStopped)
    {
        __cpuid(CpuId, 1);
        Status = Ps4UvdQuiesceLiverpoolViaIo(Context->PciVendorId, Context->PciDeviceId, (ULONG)CpuId[0],
                                            Context->Bar4IoBase, Context->Bar4IoSize,
                                            Context->Mmio, Context->Bar5Size, &Context->UvdBoot.DmaState);
        if (Status == STATUS_SUCCESS && Context->UvdBoot.DmaState != Ps4UvdDmaStopped)
            Status = STATUS_INVALID_DEVICE_STATE;
        Ps4GpuLog(Status == STATUS_SUCCESS ? Ps4GpuLogProbe : Ps4GpuLogError,
                  "PS4GPU: warm restart UVD stop status=0x%08lx\n", (ULONG)Status);
    }
    KeReleaseMutex(&Context->UvdLock, FALSE);
    return Status;
}

static NTSTATUS NTAPI
Ps4GpuQuiesceForWarmRestart(_In_ PVOID OpaqueContext)
{
    PPS4GPU_CONTEXT Context = OpaqueContext;
    PSOFTGPU_DEVICE Device = Context->WddmDma.Device;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    PAGED_CODE();
    if (InterlockedExchange(&Ps4WarmDmaSealed, 1) != 0)
        return STATUS_INVALID_DEVICE_STATE;

    /* The next kernel draws to the fixed scanout. The seal stops later presents. */
    Timeout.QuadPart = -10000000LL; /* 1 s */
    if (Context->Flip.Ready && Device != NULL &&
        KeWaitForSingleObject(&Device->ScanoutMutex, Executive, KernelMode, FALSE, &Timeout) == STATUS_SUCCESS)
    {
        Ps4GpuRestoreScanout(Context);
        KeReleaseMutex(&Device->ScanoutMutex, FALSE);
    }

    Status = Ps4GpuStopUvdForWarmRestart(Context);
    if (Status != STATUS_SUCCESS)
        return Status;
    Status = Ps4WddmDmaQuiesceForWarmRestart(&Context->WddmDma, &Context->Hw.Gfx,
                                            &Context->Hw.Sdma);
    if (Status == STATUS_SUCCESS && Context->Hw.Gmc.GartMdlInvalidationFailed)
        Status = STATUS_DEVICE_NOT_READY;
    Ps4GpuLog(Status == STATUS_SUCCESS ? Ps4GpuLogProbe : Ps4GpuLogError,
              "PS4GPU: warm restart MEC quiesce status=0x%08lx published=%u\n",
              (ULONG)Status, Context->Hw.Gfx.ComputeQueuePublished);
    return Status;
}

NTSTATUS
SoftGpuPlatformQueryInterface(
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ PQUERY_INTERFACE QueryInterface)
{
    PPS4GPU_CONTEXT Context = Device->PlatformContext;
    RXGK_VIDMM_DIRECT_TRANSFER_INTERFACE Interface;
    RXGK_VIDMM_TRANSFER_INTERFACE *Staging = &Interface.Staging;
    const BOOLEAN Direct = QueryInterface->Version == RXGK_VIDMM_DIRECT_TRANSFER_VERSION;
    const USHORT Size = Direct ? sizeof(Interface) : sizeof(*Staging);

    if (IsEqualGUID(QueryInterface->InterfaceType, &Ps4WarmDmaInterfaceGuid))
    {
        PS4_WARM_DMA_INTERFACE *WarmDma = (PS4_WARM_DMA_INTERFACE *)QueryInterface->Interface;

        if (QueryInterface->Version != PS4_WARM_DMA_INTERFACE_VERSION)
            return STATUS_REVISION_MISMATCH;
        if (QueryInterface->Size < sizeof(*WarmDma))
            return STATUS_BUFFER_TOO_SMALL;
        if (Context == NULL || !Ps4GpuWarmRestartReady(Context))
            return STATUS_DEVICE_NOT_READY;
        RtlZeroMemory(WarmDma, sizeof(*WarmDma));
        WarmDma->Header.Size = sizeof(*WarmDma);
        WarmDma->Header.Version = PS4_WARM_DMA_INTERFACE_VERSION;
        WarmDma->Header.Context = Context;
        WarmDma->Quiesce = Ps4GpuQuiesceForWarmRestart;
        return STATUS_SUCCESS;
    }

    if (!IsEqualGUID(QueryInterface->InterfaceType, &g_RxgkVidMmTransferGuid) ||
        (!Direct && QueryInterface->Version != RXGK_VIDMM_TRANSFER_VERSION) ||
        Context == NULL || !Context->WddmDma.VidMmTransferQualified ||
        (Direct && Context->WddmDma.VidMmDirectUploadLimit == 0))
        return STATUS_NOT_SUPPORTED;
    if (QueryInterface->Size < Size)
        return STATUS_BUFFER_TOO_SMALL;

    RtlZeroMemory(&Interface, sizeof(Interface));
    Staging->Header.Size = Size;
    Staging->Header.Version = QueryInterface->Version;
    Staging->Header.Context = &Context->WddmDma;
    Staging->Header.InterfaceReference = Ps4GpuReferenceVidMmTransfer;
    Staging->Header.InterfaceDereference = Ps4GpuDereferenceVidMmTransfer;
    Staging->Transfer = Ps4GpuTransferVidMmPlacement;
    Staging->Retire = Ps4GpuRetireVidMmTransfer;
    Interface.UploadFromMdl = Ps4GpuUploadVidMmMdl;
    Staging->Header.InterfaceReference(Staging->Header.Context);
    RtlCopyMemory(QueryInterface->Interface, &Interface, Size);
    return STATUS_SUCCESS;
}

#if (PS4GPU_WDDM_TARGET_LEVEL >= 2000)
SIZE_T
SoftGpuPlatformGetRootPageTableSize(
    _Inout_ DXGKARG_GETROOTPAGETABLESIZE *Args)
{
    if (Args->PhysicalAdapterIndex != 0 || Args->NumberOfPte > PS4_GPUVM_PT_ENTRIES)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: invalid WDDM root geometry (adapter=%u entries=%u)\n",
                  Args->PhysicalAdapterIndex, Args->NumberOfPte);
        return 0;
    }

    Args->NumberOfPte = PS4_GPUVM_PT_ENTRIES;
    return PS4_GPUVM_PDE_COUNT * sizeof(ULONGLONG);
}

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
static NTSTATUS
Ps4GpuResolveNativeTableAddress(
    _In_ const SOFTGPU_DEVICE *Device,
    _In_ const PS4_VRAM_RESERVATION *Vram,
    _In_ const D3DGPU_PHYSICAL_ADDRESS *Address,
    _In_ ULONG Size,
    _Out_ PULONGLONG Mc)
{
    ULONG Segment = SoftGpuLocalMemorySegmentId(Device);
    ULONGLONG Offset = Address->SegmentOffset;
    ULONGLONG Probe;

    if (Segment == 0 || Address->SegmentId != Segment || (Offset & (PAGE_SIZE - 1)) != 0)
        return STATUS_INVALID_PARAMETER;
    if (Offset >= Device->LocalMemorySize || Size > Device->LocalMemorySize - Offset ||
        Offset > MAXULONGLONG - Vram->CpuPhys ||
        !Ps4VramTranslateReservation(Vram, Vram->CpuPhys + Offset, Size, Mc) ||
        *Mc == 0 || !Ps4Gmc7EncodeVmEntry(*Mc, 0, &Probe))
        return STATUS_INVALID_ADDRESS;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4GpuEncodeWddmPte(
    _In_ const SOFTGPU_DEVICE *Device,
    _In_ const PS4_VRAM_RESERVATION *Vram,
    _In_ BOOLEAN Directory,
    _In_ const DXGK_PTE *Pte,
    _Out_ PULONGLONG Native)
{
    ULONGLONG Address, Flags = 0;
    UINT LocalSegment = SoftGpuLocalMemorySegmentId(Device);

    *Native = 0;
    if (Pte->NoExecute || Pte->LargePage || Pte->PhysicalAdapterIndex ||
        Pte->PageTablePageSize != DXGK_PTE_PAGE_TABLE_PAGE_4KB ||
        (Directory && Pte->Valid && (Pte->ReadOnly || Pte->CacheCoherent)))
        return STATUS_NOT_SUPPORTED;
    if (!Pte->Valid)
        return STATUS_SUCCESS;
    if (Pte->Zero)
        return Pte->Segment == 0 && Pte->PageAddress == 0
            ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
    if (Pte->PageAddress > (MAXULONGLONG >> PAGE_SHIFT))
        return STATUS_INVALID_ADDRESS;

    Address = Pte->PageAddress << PAGE_SHIFT;
    if (LocalSegment != 0 && Pte->Segment == LocalSegment)
    {
        ULONGLONG Mc;

        if (Address > MAXULONGLONG - Vram->CpuPhys)
            return STATUS_INVALID_ADDRESS;
        Address += Vram->CpuPhys;
        if (!Ps4VramTranslateReservation(Vram, Address, PAGE_SIZE, &Mc))
            return STATUS_INVALID_ADDRESS;
        /* GMC7 directories point into the MC aperture; VRAM leaves use FB_OFFSET. */
        if (Directory)
            Address = Mc;
    }
    else
    {
        ULONGLONG Base = 0, Size = 0;

        if (Directory)
            return STATUS_NOT_SUPPORTED;
        if (Pte->Segment == SOFTGPU_SEGMENT_ID)
        {
            Base = (ULONGLONG)Device->FrameBufferPhys.QuadPart;
            Size = Device->FrameBufferSize;
        }
        else if (Pte->Segment == 2 && Device->DmaWorkspaceSize != 0)
        {
            Base = (ULONGLONG)Device->DmaWorkspacePhysical.QuadPart;
            Size = Device->DmaWorkspaceSize;
        }
        else if (Pte->Segment != 0)
            return STATUS_INVALID_PARAMETER;

        if (Pte->Segment != 0)
        {
            if (Base == 0 || Address >= Size || PAGE_SIZE > Size - Address ||
                Address > MAXULONGLONG - Base)
                return STATUS_INVALID_ADDRESS;
            Address += Base;
        }
        if (Address == 0 || (Vram->Size != 0 && Address >= Vram->CpuPhys &&
                             Address - Vram->CpuPhys < Vram->Size))
            return STATUS_INVALID_ADDRESS;
        Flags = PS4_GMC7_VM_PTE_SYSTEM;
        if (Pte->CacheCoherent)
            Flags |= PS4_GMC7_VM_PTE_SNOOPED;
    }

    if (!Directory)
    {
        Flags |= PS4_GMC7_VM_PTE_READABLE;
        if (!Pte->ReadOnly)
            Flags |= PS4_GMC7_VM_PTE_WRITEABLE;
    }
    return Ps4Gmc7EncodeVmEntry(Address, Flags, Native) ? STATUS_SUCCESS : STATUS_INVALID_ADDRESS;
}

BOOLEAN
SoftGpuPlatformWalkGpuVaPage(
    _In_ PSOFTGPU_DEVICE Device,
    _In_ ULONGLONG RootPhysical,
    _In_ ULONG RootEntryCount,
    _In_ ULONGLONG Va,
    _In_ SOFTGPU_GPUVA_ACCESS Access,
    _Out_ PULONGLONG PhysicalAddress,
    _Out_ PBOOLEAN ZeroPage,
    _Out_opt_ PULONG FaultLevel)
{
    const PS4_VRAM_RESERVATION *Range;
    const PPS4GPU_CONTEXT Context = Device->PlatformContext;
    const volatile ULONGLONG *Root;
    ULONGLONG RootOffset, DirectoryEntry, DirectoryMc, LeafOffset, LeafEntry;
    const volatile ULONGLONG *Leaf;
    ULONG DirectoryIndex, LeafIndex;

    *PhysicalAddress = 0;
    *ZeroPage = FALSE;
    if (FaultLevel != NULL)
        *FaultLevel = 1;
    if (Context == NULL || Device->LocalMemory == NULL ||
        RootEntryCount != PS4_GPUVM_PT_ENTRIES ||
        Va >= PS4_GPUVM_WDDM_BYTES ||
        (Access & ~(SoftGpuGpuVaRead |
                    SoftGpuGpuVaWrite |
                    SoftGpuGpuVaExecute)) != 0 ||
        Access == 0)
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "PS4GPU: GPUVA native walk invalid root=0x%I64x entries=%lu va=0x%I64x access=%lx\n",
                  RootPhysical, RootEntryCount, Va, (ULONG)Access);
        return FALSE;
    }

    Range = &Context->Hw.Gmc.WddmVramReserve;
    if (RootPhysical < Range->CpuPhys ||
        Range->Size < PS4_GPUVM_PDE_COUNT * sizeof(ULONGLONG))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "PS4GPU: GPUVA native root outside reservation root=0x%I64x cpu=0x%I64x size=0x%I64x\n",
                  RootPhysical, Range->CpuPhys, Range->Size);
        return FALSE;
    }
    RootOffset = RootPhysical - Range->CpuPhys;
    if (RootOffset > Range->Size -
                     (ULONGLONG)PS4_GPUVM_PDE_COUNT * sizeof(ULONGLONG))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "PS4GPU: GPUVA native root offset invalid root-off=0x%I64x reserve=0x%I64x\n",
                  RootOffset, Range->Size);
        return FALSE;
    }
    Root = (const volatile ULONGLONG *)
               ((PUCHAR)Device->LocalMemory + (SIZE_T)RootOffset);
    DirectoryIndex =
        (ULONG)(Va >> (PAGE_SHIFT + PS4_GPUVM_WDDM_INDEX_BITS));
    if (DirectoryIndex >= RootEntryCount)
        return FALSE;
    DirectoryEntry = Root[DirectoryIndex];
    if ((DirectoryEntry & PS4_GMC7_VM_PTE_VALID) == 0)
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "PS4GPU: GPUVA native directory fault va=0x%I64x index=%lu pde=0x%I64x root=0x%I64x\n",
                  Va, DirectoryIndex, DirectoryEntry, RootPhysical);
        return FALSE;
    }
    DirectoryMc = DirectoryEntry & PS4_GMC7_PAGE_ADDR_MASK;
    if (FaultLevel != NULL)
        *FaultLevel = 0;
    if (DirectoryMc < Range->GpuMcAddr)
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "PS4GPU: GPUVA native directory target outside reservation va=0x%I64x mc=0x%I64x base=0x%I64x\n",
                  Va, DirectoryMc, Range->GpuMcAddr);
        return FALSE;
    }
    LeafOffset = DirectoryMc - Range->GpuMcAddr;
    if (LeafOffset > Range->Size -
                     (ULONGLONG)PS4_GPUVM_PT_ENTRIES * sizeof(ULONGLONG))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "PS4GPU: GPUVA native leaf offset invalid va=0x%I64x off=0x%I64x reserve=0x%I64x\n",
                  Va, LeafOffset, Range->Size);
        return FALSE;
    }
    Leaf = (const volatile ULONGLONG *)
               ((PUCHAR)Device->LocalMemory + (SIZE_T)LeafOffset);
    LeafIndex = (ULONG)((Va >> PAGE_SHIFT) &
                        ((1U << PS4_GPUVM_WDDM_INDEX_BITS) - 1U));
    LeafEntry = Leaf[LeafIndex];
    if ((LeafEntry & PS4_GMC7_VM_PTE_VALID) == 0 ||
        (LeafEntry & PS4_GMC7_VM_PTE_READABLE) == 0 ||
        ((Access & SoftGpuGpuVaWrite) != 0 &&
         (LeafEntry & PS4_GMC7_VM_PTE_WRITEABLE) == 0))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "PS4GPU: GPUVA native leaf fault va=0x%I64x dir=%lu leaf=%lu pte=0x%I64x access=%lx\n",
                  Va, DirectoryIndex, LeafIndex, LeafEntry, (ULONG)Access);
        return FALSE;
    }

    *PhysicalAddress = (LeafEntry & PS4_GMC7_PAGE_ADDR_MASK) +
                       (Va & (PAGE_SIZE - 1));
    return TRUE;
}

static NTSTATUS
Ps4GpuRelinkNativeRootLeaves(
    _In_ const PS4_VRAM_RESERVATION *Range,
    _In_ const PS4_WDDM_TABLE_TRACKING *Tracking,
    _In_ PSOFTGPU_PROCESS Process,
    _In_ volatile ULONGLONG *Root,
    _In_ ULONGLONG RootMc)
{
    const PS4_WDDM_TABLE_OWNER *Owners = Tracking->Owners;
    ULONG Slot;

    for (Slot = 0; Slot < Tracking->SlotCount; ++Slot)
    {
        const PS4_WDDM_TABLE_OWNER *Owner = &Owners[Slot];
        ULONGLONG LeafMc, Entry;
        ULONG DirectoryIndex;

        if (Owner->Process != Process ||
            Owner->Directory || !Owner->Initialized ||
            Owner->CoverageBase >= PS4_GPUVM_WDDM_BYTES)
        {
            continue;
        }
        LeafMc = Range->GpuMcAddr + (ULONGLONG)Slot * PAGE_SIZE;
        if (!Ps4Gmc7EncodeVmEntry(LeafMc, 0, &Entry))
            return STATUS_INVALID_ADDRESS;
        DirectoryIndex = (ULONG)(Owner->CoverageBase /
            ((ULONGLONG)PS4_GPUVM_PT_ENTRIES * PAGE_SIZE));
        if (DirectoryIndex >= PS4_GPUVM_PT_ENTRIES)
            return STATUS_INVALID_ADDRESS;
        if (Root[DirectoryIndex] == 0)
        {
            Root[DirectoryIndex] = Entry;
            Ps4GpuLog(Ps4GpuLogProbe,
                      "PS4GPU: GPUVA root late-linked pde=%lu entry=0x%I64x root=0x%I64x leaf=0x%I64x coverage=0x%I64x\n",
                      DirectoryIndex, Entry, RootMc, LeafMc,
                      Owner->CoverageBase);
        }
        else if (Root[DirectoryIndex] != Entry)
        {
            Ps4GpuLog(Ps4GpuLogProbe,
                      "PS4GPU: GPUVA root preserved pde=%lu current=0x%I64x proposed=0x%I64x coverage=0x%I64x\n",
                      DirectoryIndex, Root[DirectoryIndex], Entry,
                      Owner->CoverageBase);
        }
    }
    return STATUS_SUCCESS;
}

NTSTATUS
SoftGpuPlatformFlushTlb(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGK_BUILDPAGINGBUFFER_FLUSHTLB *Flush)
{
    PPS4GPU_CONTEXT Context;

    if (Device == NULL || Device->PlatformContext == NULL || Flush == NULL)
        return STATUS_INVALID_PARAMETER;
    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Flush->EndVirtualAddress < Flush->StartVirtualAddress ||
        !Context->Hw.Gmc.GartReady)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    /* Virtual command buffers are translated by the CPU walker. Publishing
     * the updated native tables is complete after the HDP fence; hardware
     * VMID invalidation remains tied to an actually bound context. */
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(&Context->Hw.Gmc);
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4GpuWriteNativePageTable(
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PS4_WDDM_TABLE_TRACKING *Tracking,
    _Inout_ PSOFTGPU_PROCESS Process,
    _In_ const DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE *Update)
{
    const PS4_VRAM_RESERVATION *Vram = &Gmc->WddmVramReserve;
    PS4_WDDM_TABLE_OWNER *Owners = Tracking->Owners;
    ULONG *SeenChildren = Tracking->SeenChildren;
    ULONGLONG EntryVaBytes, TableVaBytes, Physical, Mc, Native, Coverage;
    ULONG Entries, TableBytes, Index, FirstSlot, SlotCount;
    BOOLEAN Directory = Update->PageTableLevel == 1;
    BOOLEAN PublishRoot = FALSE;
    BOOLEAN ClearNewChildren = FALSE;
    PUCHAR Table;
    KIRQL OldIrql;

    if (Update->PageTableLevel > 1 || Update->Reserved0 ||
        Update->Flags.Use64KBPages || Update->pPageTableEntries64KB != NULL ||
        Update->Flags.NotifyEviction || Update->Flags.Reserved ||
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM3_1)
        Update->Flags.NativeFence ||
#endif
        Update->DriverProtection != 0)
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "PS4GPU: native page-table header rejected level=%lu reserved=%lu "
                  "flags(initial=%u repeat=%u notify=%u 64k=%u protection=0x%I64x)\n",
                  Update->PageTableLevel, Update->Reserved0,
                  Update->Flags.InitialUpdate ? 1U : 0U,
                  Update->Flags.Repeat ? 1U : 0U,
                  Update->Flags.NotifyEviction ? 1U : 0U,
                  Update->Flags.Use64KBPages ? 1U : 0U,
                  Update->DriverProtection);
        return STATUS_NOT_SUPPORTED;
    }

    Entries = PS4_GPUVM_PT_ENTRIES;
    TableBytes = (Directory ? PS4_GPUVM_PDE_COUNT : PS4_GPUVM_PT_ENTRIES) *
                 (ULONG)sizeof(Native);
    EntryVaBytes = Directory ? (ULONGLONG)PS4_GPUVM_PT_ENTRIES * PAGE_SIZE : PAGE_SIZE;
    TableVaBytes = Entries * EntryVaBytes;
    if (Update->pPageTableEntries == NULL ||
        Update->NumPageTableEntries == 0 || Update->StartIndex >= Entries ||
        Update->NumPageTableEntries > Entries - Update->StartIndex ||
        Update->FirstPteVirtualAddress >= PS4_GPUVM_WDDM_BYTES ||
        Update->FirstPteVirtualAddress % TableVaBytes != Update->StartIndex * EntryVaBytes ||
        (Update->Flags.InitialUpdate && Update->NumPageTableEntries != Entries))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "PS4GPU: native page-table geometry rejected entries=%lu start=%lu count=%lu "
                  "first-va=0x%I64x table-va=0x%I64x entry-va=0x%I64x ptes=%p initial=%u\n",
                  Entries, Update->StartIndex, Update->NumPageTableEntries,
                  Update->FirstPteVirtualAddress, TableVaBytes, EntryVaBytes,
                  Update->pPageTableEntries,
                  Update->Flags.InitialUpdate ? 1U : 0U);
        return STATUS_INVALID_PARAMETER;
    }
    Coverage = Update->FirstPteVirtualAddress - Update->StartIndex * EntryVaBytes;

    if (Update->UpdateMode == DXGK_PAGETABLEUPDATE_GPU_PHYSICAL)
    {
        const D3DGPU_PHYSICAL_ADDRESS *Address = &Update->PageTableAddress.GpuPhysical;
        NTSTATUS Status = Ps4GpuResolveNativeTableAddress(Device, Vram, Address, TableBytes, &Mc);
        if (!NT_SUCCESS(Status))
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: native table physical resolve rejected seg=%u offset=0x%I64x bytes=%lu status=0x%08lx\n",
                      Address->SegmentId, Address->SegmentOffset, TableBytes,
                      (ULONG)Status);
            return Status;
        }
        Table = (PUCHAR)Device->LocalMemory + (SIZE_T)Address->SegmentOffset;
    }
    else if (Update->UpdateMode == DXGK_PAGETABLEUPDATE_CPU_VIRTUAL)
    {
        /* VidMm uses a CPU mapping to bootstrap the paging process. */
        Table = Update->PageTableAddress.CpuVirtual;
        if (Table == NULL || ((ULONG_PTR)Table & (PAGE_SIZE - 1)) != 0 ||
            (ULONG_PTR)Table > MAXULONG_PTR - (TableBytes - 1))
            return STATUS_INVALID_PARAMETER;
        Physical = (ULONGLONG)MmGetPhysicalAddress(Table).QuadPart;
        if (!Ps4VramTranslateReservation(Vram, Physical, TableBytes, &Mc) ||
            Mc == 0 || !Ps4Gmc7EncodeVmEntry(Mc, 0, &Native))
            return STATUS_INVALID_ADDRESS;

        for (Index = PAGE_SIZE; Index < TableBytes; Index += PAGE_SIZE)
        {
            if ((ULONGLONG)MmGetPhysicalAddress(Table + Index).QuadPart != Physical + Index)
                return STATUS_INVALID_ADDRESS;
        }
    }
    else
    {
        return STATUS_NOT_SUPPORTED;
    }

    FirstSlot = (ULONG)((Mc - Vram->GpuMcAddr) >> PAGE_SHIFT);
    SlotCount = TableBytes >> PAGE_SHIFT;
    if (SlotCount == 0 || TableBytes % PAGE_SIZE != 0 ||
        FirstSlot >= Tracking->SlotCount ||
        SlotCount > Tracking->SlotCount - FirstSlot)
    {
        return STATUS_INVALID_ADDRESS;
    }
    PS4_WDDM_TABLE_OWNERSHIP Ownership =
        Ps4WddmClassifyTableOwnership(
            &Owners[FirstSlot], SlotCount, Process, Directory, Coverage);
    BOOLEAN InitialPhysical = FALSE;
#if defined(SOFTGPU_PLATFORM_VIRTUAL_SUBMIT)
    InitialPhysical =
        Update->UpdateMode == DXGK_PAGETABLEUPDATE_GPU_PHYSICAL &&
        Ownership == Ps4WddmTableOwnershipAdoptable;
    if (InitialPhysical && !Update->Flags.InitialUpdate)
    {
        RtlZeroMemory(Table, TableBytes);
        Ps4Gmc7FlushHdp(Gmc);
    }
#else
    (VOID)Ownership;
#endif
    for (Index = FirstSlot; Index < FirstSlot + SlotCount; ++Index)
    {
        const PS4_WDDM_TABLE_OWNER *Owner = &Owners[Index];

        if (Owner->Process != NULL &&
            (Owner->Process != Process || Owner->Directory != Directory ||
             Owner->CoverageBase != Coverage))
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: native table owner rejected slot=%lu owner-process=%p process=%p "
                      "owner-dir=%u dir=%u owner-cover=0x%I64x cover=0x%I64x\n",
                      Index, Owner->Process, Process,
                      Owner->Directory ? 1U : 0U, Directory ? 1U : 0U,
                      Owner->CoverageBase, Coverage);
            return STATUS_INVALID_ADDRESS;
        }
        if (!Owner->Initialized && !Update->Flags.InitialUpdate && !InitialPhysical)
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: native table ownership rejected slot=%lu uninitialized non-initial update\n",
                      Index);
            return STATUS_INVALID_DEVICE_STATE;
        }
    }
    if (Update->Flags.InitialUpdate &&
        Update->UpdateMode == DXGK_PAGETABLEUPDATE_GPU_PHYSICAL)
    {
        RtlZeroMemory(Table, TableBytes);
        Ps4Gmc7FlushHdp(Gmc);
    }

    if (Directory)
    {
        ULONGLONG Current;

        KeAcquireSpinLock(&Device->FenceLock, &OldIrql);
        Current = Process->NativeRootMcAddress;
        KeReleaseSpinLock(&Device->FenceLock, OldIrql);
        if (Current == 0)
        {
            ASSERT(Update->Flags.InitialUpdate);
            PublishRoot = TRUE;
        }
        else if (Current != Mc)
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: native root conflict current=0x%I64x proposed=0x%I64x\n",
                      Current, Mc);
            return STATUS_INVALID_ADDRESS;
        }
        RtlZeroMemory(SeenChildren,
                      (SIZE_T)Tracking->SeenChildWordCount * sizeof(ULONG));
    }

    /* VidMm supplies an immutable descriptor snapshot, separate from the table. */
    for (Index = 0; Index < Update->NumPageTableEntries; ++Index)
    {
        NTSTATUS Status = Ps4GpuEncodeWddmPte(Device, Vram, Directory,
            &Update->pPageTableEntries[Update->Flags.Repeat ? 0 : Index], &Native);
        if (!NT_SUCCESS(Status))
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: native PTE encode rejected directory=%u index=%lu valid=%u "
                      "segment=%u page-address=0x%I64x page-size=%u status=0x%08lx\n",
                      Directory ? 1U : 0U, Index,
                      Update->pPageTableEntries[Update->Flags.Repeat ? 0 : Index].Valid,
                      Update->pPageTableEntries[Update->Flags.Repeat ? 0 : Index].Segment,
                      Update->pPageTableEntries[Update->Flags.Repeat ? 0 : Index].PageAddress,
                      Update->pPageTableEntries[Update->Flags.Repeat ? 0 : Index].PageTablePageSize,
                      (ULONG)Status);
            return Status;
        }
        if (Directory && Native != 0)
        {
            ULONGLONG ChildMc = Native & ~PS4_GMC7_VM_PTE_VALID;
            ULONGLONG ChildOffset64;
            ULONG Slot;
            ULONG Mask;
            SIZE_T ChildOffset;
            const PS4_WDDM_TABLE_OWNER *Child;
            D3DGPU_VIRTUAL_ADDRESS ChildCoverage = Update->FirstPteVirtualAddress + Index * EntryVaBytes;

            if (ChildMc < Vram->GpuMcAddr)
                return STATUS_INVALID_ADDRESS;
            ChildOffset64 = ChildMc - Vram->GpuMcAddr;
            if ((ChildOffset64 & (PAGE_SIZE - 1ULL)) != 0 ||
                ChildOffset64 >= Vram->Size ||
                ChildOffset64 >> PAGE_SHIFT > MAXULONG)
            {
                return STATUS_INVALID_ADDRESS;
            }
            Slot = (ULONG)(ChildOffset64 >> PAGE_SHIFT);
            if (Slot >= Tracking->SlotCount)
                return STATUS_INVALID_ADDRESS;
            Mask = 1UL << (Slot % 32);
            ChildOffset = (SIZE_T)ChildOffset64;
            if ((ULONGLONG)ChildOffset != ChildOffset64)
                return STATUS_INVALID_ADDRESS;
            Child = &Owners[Slot];
            if (ChildOffset >= Device->LocalMemorySize || PAGE_SIZE > Device->LocalMemorySize - ChildOffset ||
                (Slot >= FirstSlot && Slot < FirstSlot + SlotCount) ||
                (SeenChildren[Slot / 32] & Mask) != 0 ||
                (Child->Process != NULL &&
                 (Child->Process != Process || Child->Directory || Child->CoverageBase != ChildCoverage)))
                return STATUS_INVALID_ADDRESS;
            SeenChildren[Slot / 32] |= Mask;
            ClearNewChildren |= Child->Process == NULL;
        }
    }
    if (ClearNewChildren)
    {
        /* A parent-first update must not make stale VRAM PTEs visible.
         * Keep the leaf uninitialized until VidMm writes its full contents. */
        for (ULONG Word = 0; Word < Tracking->SeenChildWordCount; ++Word)
        {
            ULONG Bits = SeenChildren[Word];

            for (ULONG Slot = Word * 32; Bits != 0; ++Slot, Bits >>= 1)
            {
                if ((Bits & 1) != 0 && Owners[Slot].Process == NULL)
                    RtlZeroMemory((PUCHAR)Device->LocalMemory + ((SIZE_T)Slot << PAGE_SHIFT), PAGE_SIZE);
            }
        }
        Ps4Gmc7FlushHdp(Gmc);
    }
    for (Index = 0; Index < Update->NumPageTableEntries; ++Index)
    {
        NTSTATUS Status = Ps4GpuEncodeWddmPte(Device, Vram, Directory,
            &Update->pPageTableEntries[Update->Flags.Repeat ? 0 : Index], &Native);
        ASSERT(NT_SUCCESS(Status));
        if (Directory && Native != 0)
        {
            ULONG Slot = (ULONG)(((Native & ~PS4_GMC7_VM_PTE_VALID) - Vram->GpuMcAddr) >> PAGE_SHIFT);
            PS4_WDDM_TABLE_OWNER *Child = &Owners[Slot];

            /* VidMm can send the parent before the child's initial write. */
            ASSERT(!Child->Directory);
            Child->Process = Process;
            Child->CoverageBase = Update->FirstPteVirtualAddress + Index * EntryVaBytes;
        }
        ((volatile ULONGLONG *)Table)[Update->StartIndex + Index] = Native;
    }
    for (Index = FirstSlot; Index < FirstSlot + SlotCount; ++Index)
    {
        Owners[Index].Process = Process;
        Owners[Index].Directory = Directory;
        Owners[Index].CoverageBase = Coverage;
        Owners[Index].Initialized = TRUE;
    }
    if (!Directory)
    {
        ULONGLONG RootMc, RootOffset;
        ULONG DirectoryIndex;
        volatile ULONGLONG *Root;
        ULONGLONG ParentEntry;

        KeAcquireSpinLock(&Device->FenceLock, &OldIrql);
        RootMc = Process->NativeRootMcAddress;
        KeReleaseSpinLock(&Device->FenceLock, OldIrql);
        if (RootMc != 0)
        {
            if (RootMc < Vram->GpuMcAddr)
                return STATUS_INVALID_ADDRESS;
            RootOffset = RootMc - Vram->GpuMcAddr;
            if (RootOffset > Vram->Size -
                             (ULONGLONG)PS4_GPUVM_PDE_COUNT * sizeof(Native) ||
                Coverage >= PS4_GPUVM_WDDM_BYTES)
            {
                return STATUS_INVALID_ADDRESS;
            }
            if (!Ps4Gmc7EncodeVmEntry(Mc, 0, &ParentEntry))
                return STATUS_INVALID_ADDRESS;
            DirectoryIndex = (ULONG)(Coverage /
                                     ((ULONGLONG)PS4_GPUVM_PT_ENTRIES *
                                      PAGE_SIZE));
            if (DirectoryIndex >= PS4_GPUVM_PT_ENTRIES)
                return STATUS_INVALID_ADDRESS;
            Root = (volatile ULONGLONG *)
                ((PUCHAR)Device->LocalMemory + (SIZE_T)RootOffset);
            if (Root[DirectoryIndex] == 0)
            {
                Root[DirectoryIndex] = ParentEntry;
                Ps4GpuLog(Ps4GpuLogProbe,
                          "PS4GPU: native leaf root linked pde=%lu entry=0x%I64x root=0x%I64x leaf=0x%I64x coverage=0x%I64x\n",
                          DirectoryIndex, ParentEntry, RootMc, Mc, Coverage);
            }
            else if (Root[DirectoryIndex] != ParentEntry)
            {
                /* An explicitly-programmed PDE (including a diagnostic
                 * system-page leaf) owns this translation. The leaf update
                 * only fills a missing link, never retargets one. */
                Ps4GpuLog(Ps4GpuLogProbe,
                          "PS4GPU: native leaf root preserved pde=%lu current=0x%I64x proposed=0x%I64x coverage=0x%I64x\n",
                          DirectoryIndex, Root[DirectoryIndex], ParentEntry, Coverage);
            }
        }
    }
    if (Directory)
    {
        NTSTATUS Status = Ps4GpuRelinkNativeRootLeaves(
            Vram, Tracking, Process, (volatile ULONGLONG *)Table, Mc);

        if (!NT_SUCCESS(Status))
            return Status;
    }
    Ps4Gmc7FlushHdp(Gmc);
    if (PublishRoot)
    {
        KeAcquireSpinLock(&Device->FenceLock, &OldIrql);
        ASSERT(Process->NativeRootMcAddress == 0);
        Process->NativeRootMcAddress = Mc;
        KeReleaseSpinLock(&Device->FenceLock, OldIrql);
    }
    return STATUS_SUCCESS;
}
#else
BOOLEAN
SoftGpuPlatformWalkGpuVaPage(
    _In_ PSOFTGPU_DEVICE Device,
    _In_ ULONGLONG RootPhysical,
    _In_ ULONG RootEntryCount,
    _In_ ULONGLONG Va,
    _In_ SOFTGPU_GPUVA_ACCESS Access,
    _Out_ PULONGLONG PhysicalAddress,
    _Out_ PBOOLEAN ZeroPage,
    _Out_opt_ PULONG FaultLevel)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(RootPhysical);
    UNREFERENCED_PARAMETER(RootEntryCount);
    UNREFERENCED_PARAMETER(Va);
    UNREFERENCED_PARAMETER(Access);
    *PhysicalAddress = 0;
    *ZeroPage = FALSE;
    if (FaultLevel != NULL)
        *FaultLevel = 1;
    return FALSE;
}

NTSTATUS
SoftGpuPlatformFlushTlb(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGK_BUILDPAGINGBUFFER_FLUSHTLB *Flush)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Flush);
    return STATUS_DEVICE_NOT_READY;
}
#endif

NTSTATUS
SoftGpuPlatformUpdatePageTable(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE *Update)
{
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    PPS4GPU_CONTEXT Context = Device->PlatformContext;
    PSOFTGPU_PROCESS Process = Update->hProcess;
    NTSTATUS Status;

    if (Context == NULL || !Context->Hw.Gmc.GartReady || Device->LocalMemory == NULL)
        return STATUS_DEVICE_NOT_READY;
    if (Process == NULL || Process->Magic != SOFTGPU_PROCESS_MAGIC || Process->Adapter != Device)
        return STATUS_INVALID_HANDLE;
#if defined(SOFTGPU_PLATFORM_VIRTUAL_SUBMIT)
    if (Update->UpdateMode == DXGK_PAGETABLEUPDATE_CPU_VIRTUAL &&
        !Process->PagingProcess)
    {
        /*
         * dxgkrnl keeps an ordinary process shadow in CPU virtual memory.
         * The authoritative PS4 table is allocated and published separately
         * with GPU_PHYSICAL updates; acknowledge the shadow. Paging-process
         * initialization is the one exception: its first GPU_PHYSICAL
         * updates cannot describe paging buffers until that process has a
         * root, so dxgkrnl intentionally bootstraps with CPU_VIRTUAL.
         */
        return STATUS_SUCCESS;
    }
#else
    if (Update->UpdateMode == DXGK_PAGETABLEUPDATE_CPU_VIRTUAL &&
        !Process->PagingProcess)
        return STATUS_NOT_SUPPORTED;
#endif
    KeWaitForSingleObject(&Context->Hw.Gmc.AllocLock, Executive, KernelMode, FALSE, NULL);
    if (Context->NativeTableTracking == NULL)
        Status = Ps4GpuCreateNativeTableTracking(
            Context, Context->Hw.Gmc.WddmVramReserve.Size);
    else if ((ULONGLONG)Context->NativeTableTracking->SlotCount !=
             Context->Hw.Gmc.WddmVramReserve.Size >> PAGE_SHIFT)
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    else
        Status = STATUS_SUCCESS;
    if (Context->NativeTableTracking == NULL)
        Status = !NT_SUCCESS(Status) ? Status : STATUS_INSUFFICIENT_RESOURCES;
    if (NT_SUCCESS(Status))
        Status = Ps4GpuWriteNativePageTable(Device, &Context->Hw.Gmc, Context->NativeTableTracking, Process, Update);
    KeReleaseMutex(&Context->Hw.Gmc.AllocLock, FALSE);
    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError,
                  "PS4GPU: native page-table update failed mode=%u level=%u start=%lu count=%lu "
                  "seg=%u va=0x%I64x offset=0x%I64x reserved=%lu flags=0x%08lx "
                  "pte=%p first=%u status=0x%08lx\n",
                  (ULONG)Update->UpdateMode, Update->PageTableLevel, Update->StartIndex,
                  Update->NumPageTableEntries,
                  Update->UpdateMode == DXGK_PAGETABLEUPDATE_GPU_PHYSICAL ?
                      Update->PageTableAddress.GpuPhysical.SegmentId : 0UL,
                  Update->FirstPteVirtualAddress,
                  Update->UpdateMode == DXGK_PAGETABLEUPDATE_GPU_PHYSICAL ?
                      Update->PageTableAddress.GpuPhysical.SegmentOffset : 0ULL,
                  Update->Reserved0,
                  (ULONG)Update->Flags.Repeat |
                      ((ULONG)Update->Flags.InitialUpdate << 1) |
                      ((ULONG)Update->Flags.NotifyEviction << 2) |
                      ((ULONG)Update->Flags.Use64KBPages << 3) |
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WDDM3_1)
                      ((ULONG)Update->Flags.NativeFence << 4) |
#endif
                      ((ULONG)Update->Flags.Reserved << 5),
                  Update->pPageTableEntries,
                  Update->pPageTableEntries != NULL ?
                      Update->pPageTableEntries[0].PageTablePageSize : 0U,
                  (ULONG)Status);
    return Status;
#else
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Update);
    return STATUS_NOT_SUPPORTED;
#endif
}

VOID
SoftGpuPlatformReleaseProcessPageTables(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ PSOFTGPU_PROCESS Process)
{
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    PPS4GPU_CONTEXT Context = Device->PlatformContext;
    ULONG Index;

    if (Context == NULL)
        return;

    /* Ordinary WDDM processes do not bind hardware VMIDs. */
    KeWaitForSingleObject(&Context->Hw.Gmc.AllocLock, Executive, KernelMode, FALSE, NULL);
    if (Context->NativeTableTracking != NULL)
    {
        for (Index = 0; Index < Context->NativeTableTracking->SlotCount; ++Index)
        {
            PS4_WDDM_TABLE_OWNER *Owner = &Context->NativeTableTracking->Owners[Index];

            if (Owner->Process == Process)
                RtlZeroMemory(Owner, sizeof(*Owner));
        }
    }
    KeReleaseMutex(&Context->Hw.Gmc.AllocLock, FALSE);
#else
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Process);
#endif
}

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
typedef enum _PS4_WDDM_GPUVA_STAGE
{
    Ps4WddmGpuVaPrepare = 1,
    Ps4WddmGpuVaCopy,
    Ps4WddmGpuVaDetach,
    Ps4WddmGpuVaFinished,
    Ps4WddmGpuVaTableReadback
} PS4_WDDM_GPUVA_STAGE;

static NTSTATUS
Ps4GpuRecordWddmGpuVaStage(
    _In_ HANDLE DriverKey,
    _In_ ULONG Mode,
    _In_ ULONG Run,
    _In_ PS4_WDDM_GPUVA_STAGE Stage,
    _In_ NTSTATUS Result,
    _In_opt_ const PS4_IH_VM_FAULT *Fault)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"WddmGpuVaProbeLast");
    ULONG Record[] = {
        Mode, Run, Stage, (ULONG)Result,
        Fault ? (ULONG)Fault->Address : 0,
        Fault ? (ULONG)(Fault->Address >> 32) : 0,
        Fault ? Fault->Status : 0,
        Fault ? Fault->Client : 0
    };
    NTSTATUS Status = ZwSetValueKey(DriverKey, &Name, 0, REG_BINARY, Record, sizeof(Record));

    if (NT_SUCCESS(Status))
        Status = ZwFlushKey(DriverKey);
    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA cannot persist stage %u (0x%08lx)\n", Stage, (ULONG)Status);
    return Status;
}

static NTSTATUS
Ps4GpuRetireWddmGpuVaSdma(
    _Inout_ PPS4GPU_CONTEXT Platform,
    _In_ ULONG Run,
    _In_ ULONGLONG Fence)
{
    BOOLEAN Cancelled = FALSE;
    NTSTATUS Status = Ps4Gfx7CheckDrained(&Platform->Hw.Gfx);

    if (Status == STATUS_SUCCESS)
        Status = Ps4SdmaRecoverVidMmFence(&Platform->Hw.Sdma, 0, Fence, &Cancelled);
    if (Status == STATUS_SUCCESS)
        Status = Ps4SdmaCheckDrained(&Platform->Hw.Sdma);
    Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA SDMA0 retirement run=%lu fence=%I64u status=0x%08lx cancelled=%u\n",
              Run, Fence, (ULONG)Status, Status == STATUS_SUCCESS && Cancelled);
    return Status;
}

static BOOLEAN
Ps4GpuWddmGpuVaLostInterrupts(
    _In_ const PS4_IH_VM_FAULT *Before,
    _In_ const PS4_IH_VM_FAULT *After,
    _In_z_ const CHAR *Stage,
    _In_ ULONG Run,
    _In_ ULONGLONG Fence)
{
    if (After->OverflowCount == Before->OverflowCount)
        return FALSE;

    Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA IH overflow stage=%s run=%lu fence=%I64u count=%I64u; fault history incomplete\n",
              Stage, Run, Fence, After->OverflowCount - Before->OverflowCount);
    return TRUE;
}

static NTSTATUS
Ps4GpuProbeGartVmid(
    _Inout_ PPS4GPU_CONTEXT Platform,
    _In_ HANDLE DriverKey,
    _In_ ULONG Mode,
    _Inout_ PULONG Run,
    _Out_ PS4_IH_VM_FAULT *LastFault)
{
    const ULONG Pattern = 0xC19D5682UL;
    PPS4_GMC7_STATE Gmc = &Platform->Hw.Gmc;
    PPS4_IH_STATE Ih = &Platform->Hw.Ih;
    PPS4_GPU_ALLOC Scratch = &Gmc->WddmVmProbeGart;
    const BOOLEAN EnableMaskedVmid = Mode == 16;
    ULONG SavedControl = 0, SavedDisable = 0;
    BOOLEAN DmaRetired = TRUE;
    NTSTATUS Status;
    const CHAR *Stage = "gart-drain";

    if (Scratch->Size != 0)
        return STATUS_DEVICE_BUSY;
    Status = Ps4Gfx7CheckDrained(&Platform->Hw.Gfx);
    if (Status != STATUS_SUCCESS)
        return Status;
    Status = Ps4SdmaCheckDrained(&Platform->Hw.Sdma);
    if (Status != STATUS_SUCCESS)
        return Status;
    Status = Ps4Gmc7PrepareGartProbe(Gmc, FALSE, EnableMaskedVmid, &SavedControl, &SavedDisable);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, *Run, Ps4WddmGpuVaPrepare, STATUS_PENDING, NULL);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = Ps4Gmc7GttAlloc(Gmc, 3ULL * PAGE_SIZE, TRUE, Scratch);
    if (!NT_SUCCESS(Status))
        return Status;

    Stage = "gart-invalidate";
    Status = Ps4Gmc7ConfirmGartTlb(Gmc);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    for (ULONG VmId = 0; VmId <= 1; ++VmId)
    {
        PULONG Ib = Scratch->CpuVa;
        volatile ULONG *Source = (PULONG)((PUCHAR)Scratch->CpuVa + PAGE_SIZE);
        volatile ULONG *Target = (PULONG)((PUCHAR)Scratch->CpuVa + 2 * PAGE_SIZE);
        const ULONGLONG Address = Scratch->GpuMcAddr;
        ULONGLONG Fence = 0;
        PS4_IH_VM_FAULT Before, After;

        *Run = VmId;
        if (VmId != 0)
        {
            Stage = "gart-bind";
            Status = Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, *Run, Ps4WddmGpuVaPrepare,
                                               STATUS_PENDING, NULL);
            if (!NT_SUCCESS(Status))
                goto Cleanup;
            Status = Ps4Gmc7PrepareGartProbe(Gmc, TRUE, EnableMaskedVmid, &SavedControl, &SavedDisable);
            if (!NT_SUCCESS(Status))
                goto Cleanup;
        }

        for (ULONG Word = 0; Word < PAGE_SIZE / sizeof(*Target); ++Word)
        {
            Source[Word] = Pattern ^ Word;
            Target[Word] = ~(Pattern ^ Word);
        }
        Stage = "gart-copy";
        Status = Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, *Run, Ps4WddmGpuVaCopy, STATUS_PENDING, NULL);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
        (VOID)Ps4IhDrain(Ih);
        Ps4IhGetVmFault(Ih, &Before);
        Status = Ps4SdmaProbeCopyIb(&Platform->Hw.Sdma, Ib, Address, Address + PAGE_SIZE,
                                    Address + 2 * PAGE_SIZE, VmId, FALSE, &Fence);
        (VOID)Ps4IhDrain(Ih);
        Ps4IhGetVmFault(Ih, &After);
        DmaRetired = NT_SUCCESS(Status) || Fence == 0;
        if (After.Count != Before.Count)
        {
            *LastFault = After;
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GART GPUVA fault vmid=%lu fence=%I64u addr=0x%I64x status=0x%08lx client=0x%08lx\n",
                      VmId, Fence, After.Address, After.Status, After.Client);
            if (NT_SUCCESS(Status))
                Status = STATUS_DATA_ERROR;
        }
        if (Ps4GpuWddmGpuVaLostInterrupts(&Before, &After, Stage, *Run, Fence) && NT_SUCCESS(Status))
            Status = STATUS_DATA_ERROR;
        if (!NT_SUCCESS(Status))
        {
            if (!DmaRetired)
                DmaRetired = Ps4GpuRetireWddmGpuVaSdma(Platform, *Run, Fence) == STATUS_SUCCESS;
            goto Cleanup;
        }

        Stage = "gart-verify";
        for (ULONG Word = 0; Word < PAGE_SIZE / sizeof(*Target); ++Word)
        {
            if (Target[Word] != (Pattern ^ Word))
            {
                Status = STATUS_DATA_ERROR;
                goto Cleanup;
            }
        }
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GART GPUVA copy PASSED vmid=%lu ib=0x%I64x fence=%I64u\n", VmId, Address, Fence);
    }

Cleanup:
    if (SavedControl != 0)
    {
        NTSTATUS Restore;

        (VOID)Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, *Run, Ps4WddmGpuVaDetach, Status, LastFault);
        Restore = Ps4Gmc7RestoreGartProbe(Gmc, SavedControl, SavedDisable, DmaRetired);
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GART GPUVA restore=0x%08lx\n", (ULONG)Restore);
        if (!NT_SUCCESS(Restore))
        {
            if (NT_SUCCESS(Status))
            {
                Stage = "gart-restore";
                Status = Restore;
            }
            DmaRetired = FALSE;
        }
    }
    if (DmaRetired)
        Ps4Gmc7GttFree(Gmc, Scratch);
    else
        Ps4GpuQuarantineStartupDma(Platform, "WDDM GART GPUVA scratch retained");
    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GART GPUVA FAILED stage=%s run=%lu status=0x%08lx\n",
                  Stage, *Run, (ULONG)Status);
    return Status;
}

static NTSTATUS
Ps4GpuPrepareProbePageTables(
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ PSOFTGPU_PROCESS Process,
    _In_ ULONG RootPage,
    _In_ ULONG LeafPage,
    _In_ ULONG DirectoryIndex,
    _Out_ DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE *Update,
    _Out_writes_(3) DXGK_PTE *Ptes)
{
    const ULONG Segment = SoftGpuLocalMemorySegmentId(Device);
    const ULONGLONG VirtualBase = (ULONGLONG)DirectoryIndex * PS4_GPUVM_PT_ENTRIES * PAGE_SIZE;
    NTSTATUS Status;

    RtlZeroMemory(Update, sizeof(*Update));
    RtlZeroMemory(Ptes, 3 * sizeof(*Ptes));
    Process->Magic = SOFTGPU_PROCESS_MAGIC;
    Process->Adapter = Device;
    Update->hProcess = Process;
    Update->UpdateMode = DXGK_PAGETABLEUPDATE_GPU_PHYSICAL;
    Update->PageTableAddress.GpuPhysical.SegmentId = Segment;
    Update->pPageTableEntries = Ptes;
    Update->Flags.InitialUpdate = TRUE;
    Update->Flags.Repeat = TRUE;
    for (ULONG Level = 0; Level <= 1; ++Level)
    {
        Update->PageTableLevel = Level;
        Update->PageTableAddress.GpuPhysical.SegmentOffset = (Level == 0 ? LeafPage : RootPage) * PAGE_SIZE;
        Update->FirstPteVirtualAddress = Level == 0 ? VirtualBase : 0;
        Update->NumPageTableEntries = PS4_GPUVM_PT_ENTRIES;
        Status = SoftGpuPlatformUpdatePageTable(Device, Update);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Update->Flags.InitialUpdate = FALSE;
    Update->Flags.Repeat = FALSE;
    Update->StartIndex = DirectoryIndex;
    Update->FirstPteVirtualAddress = VirtualBase;
    Update->NumPageTableEntries = 1;
    Ptes[0].Valid = 1;
    Ptes[0].Segment = Segment;
    Ptes[0].PageAddress = LeafPage;
    Status = SoftGpuPlatformUpdatePageTable(Device, Update);
    if (!NT_SUCCESS(Status))
        return Status;

    Update->PageTableLevel = 0;
    Update->PageTableAddress.GpuPhysical.SegmentOffset = LeafPage * PAGE_SIZE;
    Update->StartIndex = 1;
    Update->FirstPteVirtualAddress = VirtualBase + PAGE_SIZE;
    Update->NumPageTableEntries = 3;
    for (ULONG Index = 0; Index < 3; ++Index)
    {
        Ptes[Index].Valid = 1;
        Ptes[Index].Segment = Segment;
        Ptes[Index].ReadOnly = Index != 2;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4GpuProbeWddmPageTables(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ ULONG Mode)
{
    enum {
        RootPage = 0, LeafPage = 2, IbPage = 3, SourcePage = 4, TargetPage = 6,
        ReadbackPage = 7, TablePages = IbPage - RootPage, UnmappedLeafIndex = 4,
        PeerRootPage = 7, PeerLeafPage = 9, PeerSourcePage = 10, PeerTargetPage = 11,
        ReusedSourcePage = 12, ReusedTargetPage = 13, ReusedRootPage = 14, ReusedLeafPage = 16,
        PeerIbPage = 17, ReusedIbPage = 18, GuardSourcePage = 19,
        SourcePte = 1, PeerSourcePte = 3, ReusedSourcePte = 4, IsolationPteCount = 5,
        IsolationRuns = 6
    };
    const ULONG Patterns[] = {0x93E42175UL, 0xC19D5682UL, 0x5E31BA74UL, 0x8A18337CUL};
    PPS4GPU_CONTEXT Platform = Device->PlatformContext;
    PPS4_GMC7_STATE Gmc = &Platform->Hw.Gmc;
    PPS4_IH_STATE Ih = &Platform->Hw.Ih;
    SOFTGPU_PROCESS Process = {0};
    SOFTGPU_PROCESS PeerProcess = {0};
    DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE Update;
    DXGK_PTE Ptes[IsolationPteCount];
    PS4_IH_VM_FAULT LastFault = {0};
    HANDLE DriverKey = NULL;
    PUCHAR Memory = Device->LocalMemory;
    PVOID SystemPage = NULL;
    PULONG Ib;
    const ULONG Segment = SoftGpuLocalMemorySegmentId(Device);
    const BOOLEAN SystemIb = Mode == 2;
    const BOOLEAN SystemLeaf = Mode == 9;
    const BOOLEAN Flat = Mode == 10;
    const BOOLEAN GarlicFlush = Mode == 11;
    const BOOLEAN GfxPfpHold = Mode == 19 || Mode == 20;
    const BOOLEAN GfxTranslatedPfpHalt = Mode == 21;
    /* Both end in a timeout and a reset: 22 waits on memory inside a mapped
     * IB, 23 fetches the IB itself through an unmapped page. */
    const BOOLEAN GfxHardHang = Mode == 22;
    const BOOLEAN GfxFetchFault = Mode == 23;
    const BOOLEAN GfxTimeout = GfxHardHang || GfxFetchFault;
    const BOOLEAN GfxMcOnly = Mode == 12 || GfxPfpHold;
    const BOOLEAN GfxIsolation = Mode == 18;
    const BOOLEAN GfxCopy = GfxMcOnly || Mode == 13 || GfxIsolation ||
                            GfxTranslatedPfpHalt || GfxTimeout;
    const BOOLEAN EnableMaskedVmids = Mode == 17 || GfxIsolation ||
                                      GfxTranslatedPfpHalt || GfxTimeout;
    const BOOLEAN Isolation = Mode == 14 || Mode == 17 || GfxIsolation;
    const BOOLEAN RangeControl = Mode == 7;
    const BOOLEAN NegativeControl = RangeControl || Mode == 8;
    const ULONG DirectoryIndex = Mode == 5 ? 1 : 0;
    const ULONG RequestedVmId = NegativeControl || SystemLeaf || Flat || Isolation ||
                                 GfxTranslatedPfpHalt || GfxTimeout ? 1 : (Mode == 6 ? 8 : 0);
    const ULONGLONG VirtualBase = (ULONGLONG)DirectoryIndex * PS4_GPUVM_PT_ENTRIES * PAGE_SIZE;
    ULONG Run = 0, VmId = 0, PeerVmId = 0, SavedControl = 0;
    ULONG SavedDisable = 0;
    BOOLEAN DmaRetired = TRUE;
    BOOLEAN KeepSystemPage = FALSE;
    ULONGLONG SystemPde = 0, ProbeRootMc = 0;
    NTSTATUS Status;
    const CHAR *Stage = "initialize";

    /* The segment and these probe-only VAs are not yet accessible to VidMm. */
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL && Memory != NULL && Segment != 0);
    Stage = "progress-key";
    Status = IoOpenDeviceRegistryKey(Device->PhysicalDeviceObject, PLUGPLAY_REGKEY_DRIVER,
                                     KEY_SET_VALUE, &DriverKey);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    if (!Ih->Initialized || !Ih->Enabled)
    {
        Stage = "fault-monitor";
        Status = STATUS_DEVICE_NOT_READY;
        goto Cleanup;
    }
    if (Mode == 15 || Mode == 16)
    {
        Stage = "gart-control";
        Status = Ps4GpuProbeGartVmid(Platform, DriverKey, Mode, &Run, &LastFault);
        goto Cleanup;
    }
    if (GfxCopy)
    {
        Stage = "gfx-drain";
        if (!Platform->Hw.Gfx.Initialized)
        {
            Status = STATUS_DEVICE_NOT_READY;
            goto Cleanup;
        }
        Status = Ps4Gfx7CheckDrained(&Platform->Hw.Gfx);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }
    Stage = "initialize";
    if (Gmc->WddmVmProbeSystemPage != NULL)
    {
        Status = STATUS_DEVICE_BUSY;
        goto Cleanup;
    }
    if (Device->LocalMemorySize < (Isolation ? GuardSourcePage + 1 :
                                  Mode == 4 ? ReadbackPage + TablePages : TargetPage + 1) * PAGE_SIZE)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }
    Status = Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, Run, Ps4WddmGpuVaPrepare, STATUS_PENDING, NULL);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    Ib = (PULONG)(Memory + IbPage * PAGE_SIZE);
    Stage = "prepare-tables";
    Status = Ps4GpuPrepareProbePageTables(Device, &Process, RootPage, LeafPage,
                                         DirectoryIndex, &Update, Ptes);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Ptes[0].PageAddress = IbPage;
    Ptes[2].PageAddress = TargetPage;
    if (Isolation)
        RtlZeroMemory(Memory + GuardSourcePage * PAGE_SIZE, PAGE_SIZE);
    /* The MC control always uses VRAM. The independent RAM variant changes
     * only the IB leaf of the translated copy, not tables or data pages. */
    for (Run = 0; Run < (Isolation ? IsolationRuns : 3); ++Run)
    {
        const BOOLEAN Translate = Run != 0;
        const BOOLEAN Peer = Isolation && Run == 3;
        const BOOLEAN Reuse = Isolation && Run == 5;
        const ULONG CopyRootPage = Peer ? PeerRootPage : Reuse ? ReusedRootPage : RootPage;
        const ULONG CopyLeafPage = Peer ? PeerLeafPage : Reuse ? ReusedLeafPage : LeafPage;
        const ULONG CopyIbPage = Peer ? PeerIbPage : Reuse ? ReusedIbPage : IbPage;
        const ULONG CopySourcePte = Peer ? PeerSourcePte : Reuse ? ReusedSourcePte : SourcePte;
        const ULONG SourceIndex = Peer ? PeerSourcePage : Reuse ? ReusedSourcePage : SourcePage + (Run >= 2);
        const ULONG TargetIndex = Peer ? PeerTargetPage : Reuse ? ReusedTargetPage : TargetPage;
        const ULONG Pattern = Patterns[Peer || Reuse ? 3 : (Run >= 2 ? 2 : Run)] ^ (Reuse ? MAXULONG : 0);
        volatile ULONG *Source = (volatile ULONG *)(Memory + SourceIndex * PAGE_SIZE);
        volatile ULONG *Target = (volatile ULONG *)(Memory + TargetIndex * PAGE_SIZE);
        volatile ULONG *OtherTarget = NULL;
        ULONG OtherPattern = 0, CopyVmId;
        ULONGLONG CopyRootMc;
        ULONGLONG IbAddress = VirtualBase + PAGE_SIZE;
        ULONGLONG SrcAddress = VirtualBase + (CopySourcePte + 1) * PAGE_SIZE;
        ULONGLONG DstAddress = VirtualBase + 3 * PAGE_SIZE;
        PS4_IH_VM_FAULT Before, After;
        ULONGLONG Fence = 0, FetchAddress;

        if (Isolation)
            Ib = (PULONG)(Memory + CopyIbPage * PAGE_SIZE);
        if (Translate)
        {
            Stage = "progress-prepare";
            Status = Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, Run, Ps4WddmGpuVaPrepare, STATUS_PENDING, NULL);
            if (!NT_SUCCESS(Status))
                goto Cleanup;
            if (Run == 1 && (SystemIb || SystemLeaf))
            {
                PHYSICAL_ADDRESS Low = {0}, High, Boundary = {0};
                ULONGLONG Physical;

                Stage = SystemIb ? "system-ib" : "system-leaf";
                High.QuadPart = PS4_GMC7_DMA_MAX_ADDR;
                SystemPage = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, Low, High, Boundary, MmCached);
                if (SystemPage == NULL)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                    goto Cleanup;
                }
                Physical = (ULONGLONG)MmGetPhysicalAddress(SystemPage).QuadPart;
                if (Physical == 0 ||
                    !Ps4Gmc7EncodeVmEntry(Physical, PS4_GMC7_VM_PTE_SYSTEM | PS4_GMC7_VM_PTE_SNOOPED,
                                          &SystemPde))
                {
                    Status = STATUS_INVALID_ADDRESS;
                    goto Cleanup;
                }
                if (SystemIb)
                {
                    Ib = SystemPage;
                    Ptes[0].Segment = 0;
                    Ptes[0].CacheCoherent = TRUE;
                    Ptes[0].PageAddress = Physical >> PAGE_SHIFT;
                }
            }
            if (Peer || Reuse)
            {
                ASSERT(VmId != 0 && DmaRetired);
                if (Reuse)
                {
                    Stage = "progress-reuse-detach";
                    Status = Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, Run, Ps4WddmGpuVaDetach,
                                                       STATUS_PENDING, NULL);
                    if (!NT_SUCCESS(Status))
                        goto Cleanup;
                    Stage = "reuse-detach";
                    Status = Ps4Gmc7VmReleaseReservedRoot(Gmc, VmId, TRUE);
                    if (!NT_SUCCESS(Status))
                        goto Cleanup;
                    VmId = 0;
                    SoftGpuPlatformReleaseProcessPageTables(Device, &Process);
                    /* Reinitialize the probe-only process with an unpublished root. */
                    RtlZeroMemory(&Process, sizeof(Process));
                }
                Stage = Peer ? "peer-prepare" : "reuse-prepare";
                Status = Ps4GpuPrepareProbePageTables(Device, Peer ? &PeerProcess : &Process,
                    CopyRootPage, CopyLeafPage, DirectoryIndex, &Update, Ptes);
                if (!NT_SUCCESS(Status))
                    goto Cleanup;
                Ptes[0].PageAddress = CopyIbPage;
                Ptes[2].PageAddress = TargetIndex;
                OtherTarget = (volatile ULONG *)(Memory +
                    (Peer ? TargetPage : PeerTargetPage) * PAGE_SIZE);
                OtherPattern = Patterns[Peer ? 2 : 3];
            }
            else if (Run == 4)
            {
                OtherTarget = (volatile ULONG *)(Memory + PeerTargetPage * PAGE_SIZE);
                OtherPattern = Patterns[3];
            }
            if (Run != 4)
            {
                Stage = Run == 2 ? "remap" : "map";
                Ptes[SourcePte].PageAddress = SourceIndex;
                if (Run == 2)
                {
                    ASSERT(VmId != 0 && DmaRetired);
                    Update.StartIndex = SourcePte + 1;
                    Update.FirstPteVirtualAddress = SrcAddress;
                    Update.NumPageTableEntries = 1;
                    Update.pPageTableEntries = &Ptes[SourcePte];
                }
                else if (Isolation)
                {
                    /* A stale IB fetch must copy the wrong data, not fault:
                     * the other contexts' source VAs all read the guard page. */
                    Ptes[SourcePte].PageAddress = GuardSourcePage;
                    Ptes[PeerSourcePte] = Ptes[ReusedSourcePte] = Ptes[SourcePte];
                    Ptes[CopySourcePte].PageAddress = SourceIndex;
                    Update.NumPageTableEntries = IsolationPteCount;
                }
                Status = SoftGpuPlatformUpdatePageTable(Device, &Update);
                if (!NT_SUCCESS(Status))
                    goto Cleanup;
            }
            if (SystemLeaf)
            {
                /* Keep WDDM's encoder unchanged. Only the diagnostic PDE
                 * points to the snooped RAM copy of the native leaf. */
                volatile ULONGLONG *Root = (volatile ULONGLONG *)(Memory + RootPage * PAGE_SIZE);
                RtlCopyMemory(SystemPage, Memory + LeafPage * PAGE_SIZE, PAGE_SIZE);
                KeMemoryBarrier();
                if (Run == 1)
                    Root[DirectoryIndex] = SystemPde;
            }
        }
        else
        {
            const ULONGLONG Base = Gmc->WddmVramReserve.GpuMcAddr;

            IbAddress = Base + IbPage * PAGE_SIZE;
            SrcAddress = Base + SourceIndex * PAGE_SIZE;
            DstAddress = Base + TargetPage * PAGE_SIZE;
        }
        for (ULONG Word = 0; Word < PAGE_SIZE / sizeof(*Source); ++Word)
        {
            Source[Word] = Pattern ^ Word;
            Target[Word] = 0;
        }

        if (Translate && GarlicFlush)
        {
            Stage = "table-flush";
            Status = Ps4Gmc7FlushProbeTables(Gmc);
            if (!NT_SUCCESS(Status))
                goto Cleanup;
        }

        if (Run == 1)
        {
            if (EnableMaskedVmids)
            {
                Stage = "isolation-drain";
                Status = Ps4Gfx7CheckDrained(&Platform->Hw.Gfx);
                if (Status != STATUS_SUCCESS)
                    goto Cleanup;
                Status = Ps4SdmaCheckDrained(&Platform->Hw.Sdma);
                if (Status != STATUS_SUCCESS)
                    goto Cleanup;
                Stage = "isolation-unmask";
                Status = Ps4Gmc7SetIsolationProbeMask(Gmc, &SavedDisable, FALSE);
                if (!NT_SUCCESS(Status))
                    goto Cleanup;
            }
            if (Mode == 4)
            {
                const ULONGLONG ReadbackMc = Gmc->WddmVramReserve.GpuMcAddr + ReadbackPage * PAGE_SIZE;
                const volatile ULONG *Tables = (const volatile ULONG *)(Memory + RootPage * PAGE_SIZE);
                volatile ULONG *Readback = (volatile ULONG *)(Memory + ReadbackPage * PAGE_SIZE);
                const ULONG Bytes = TablePages * PAGE_SIZE;

                Stage = "table-readback";
                Status = Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, Run, Ps4WddmGpuVaTableReadback,
                                                   STATUS_PENDING, NULL);
                if (!NT_SUCCESS(Status))
                    goto Cleanup;
                for (ULONG Word = 0; Word < Bytes / sizeof(*Readback); ++Word)
                    Readback[Word] = ~Tables[Word];

                (VOID)Ps4IhDrain(Ih);
                Ps4IhGetVmFault(Ih, &Before);
                Status = Ps4SdmaProbeCopyMc(&Platform->Hw.Sdma, Process.NativeRootMcAddress,
                                          ReadbackMc, Bytes, &Fence);
                DmaRetired = NT_SUCCESS(Status) || Fence == 0;
                (VOID)Ps4IhDrain(Ih);
                Ps4IhGetVmFault(Ih, &After);
                if (After.Count != Before.Count)
                {
                    LastFault = After;
                    if (NT_SUCCESS(Status))
                        Status = STATUS_DATA_ERROR;
                }
                if (Ps4GpuWddmGpuVaLostInterrupts(&Before, &After, Stage, Run, Fence) && NT_SUCCESS(Status))
                    Status = STATUS_DATA_ERROR;
                if (!NT_SUCCESS(Status))
                    goto Cleanup;

                for (ULONG Word = 0; Word < Bytes / sizeof(*Readback); ++Word)
                {
                    ULONG Expected = Tables[Word];
                    ULONG Actual = Readback[Word];
                    if (Actual != Expected)
                    {
                        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA table readback mismatch word=%lu expected=%08lx actual=%08lx\n",
                                  Word, Expected, Actual);
                        Status = STATUS_DATA_ERROR;
                        goto Cleanup;
                    }
                }
                Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA MC table readback PASSED (root=0x%I64x bytes=%lu fence=%I64u)\n",
                          Process.NativeRootMcAddress, Bytes, Fence);
            }
            ProbeRootMc = Process.NativeRootMcAddress;
            if (Flat)
            {
                Stage = "flat-context";
                Status = Ps4Gmc7BeginFlatProbe(Gmc, &SavedControl);
                if (!NT_SUCCESS(Status))
                    goto Cleanup;
                ProbeRootMc += LeafPage * PAGE_SIZE;
            }
            Stage = "bind";
            Status = Ps4Gmc7VmBindReservedRoot(Gmc, ProbeRootMc, RequestedVmId, Flat, FALSE, &VmId);
            KeepSystemPage = SystemPage != NULL && VmId != 0;
            if (!NT_SUCCESS(Status))
                goto Cleanup;
        }
        else if (Run == 2)
        {
            Stage = "remap-invalidate";
            Status = Ps4Gmc7VmInvalidateReservedRoot(Gmc, VmId);
            if (!NT_SUCCESS(Status))
                goto Cleanup;
        }
        else if (Peer || Reuse)
        {
            Stage = Peer ? "peer-bind" : "reuse-bind";
            Status = Ps4Gmc7VmBindReservedRoot(Gmc,
                Peer ? PeerProcess.NativeRootMcAddress : Process.NativeRootMcAddress,
                Peer ? 2 : RequestedVmId, FALSE, TRUE, Peer ? &PeerVmId : &VmId);
            if (!NT_SUCCESS(Status))
                goto Cleanup;
        }
        if (NegativeControl && Translate)
        {
            const volatile ULONGLONG *Leaf = (const volatile ULONGLONG *)(Memory + LeafPage * PAGE_SIZE);
            const ULONG GuardIndex = RangeControl ? 0 : UnmappedLeafIndex;

            /* For the range control, leaf[0] is also the word just past the directory. */
            if (Leaf[GuardIndex] != 0)
            {
                Stage = "negative-control-guard";
                Status = STATUS_DATA_ERROR;
                goto Cleanup;
            }
            IbAddress = RangeControl ? IbAddress + PS4_GPUVM_MAX_BYTES : VirtualBase + GuardIndex * PAGE_SIZE;
        }
        FetchAddress = IbAddress;
        if (GfxFetchFault && Translate)
        {
            const volatile ULONGLONG *Leaf = (const volatile ULONGLONG *)(Memory + LeafPage * PAGE_SIZE);

            if (Leaf[UnmappedLeafIndex] != 0)
            {
                Stage = "fetch-fault-guard";
                Status = STATUS_DATA_ERROR;
                goto Cleanup;
            }
            FetchAddress = VirtualBase + UnmappedLeafIndex * PAGE_SIZE;
        }
        Stage = "vm-config";
        CopyVmId = Peer ? PeerVmId : VmId;
        CopyRootMc = Peer ? PeerProcess.NativeRootMcAddress : Reuse ? Process.NativeRootMcAddress : ProbeRootMc;
        Status = Ps4Gmc7CheckProbeVmState(Gmc, CopyVmId, CopyRootMc, Flat, SavedDisable);
        if (!NT_SUCCESS(Status))
            goto Cleanup;

        Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: WDDM GPUVA submit run=%lu vmid=%lu ib_domain=%s leaf_domain=%s ring_vm_flush=%u flat=%u garlic_flush=%u ib=0x%I64x src=0x%I64x dst=0x%I64x engine=%s\n",
                  Run, CopyVmId, Translate && SystemIb ? "system" : "vram",
                  Translate && SystemLeaf ? "system" : "vram", Translate && Mode == 3, Translate && Flat,
                  Translate && GarlicFlush, IbAddress, SrcAddress, DstAddress, GfxCopy ? "gfx" : "sdma0");
        if (Translate)
        {
            const volatile ULONGLONG *Root = (const volatile ULONGLONG *)(Memory +
                CopyRootPage * PAGE_SIZE);
            const volatile ULONGLONG *Leaf = SystemLeaf ? SystemPage :
                (const volatile ULONGLONG *)(Memory + CopyLeafPage * PAGE_SIZE);

            Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: WDDM GPUVA entries pde[%lu]=%I64x ib/src[%lu]/dst=%I64x/%I64x/%I64x\n",
                      DirectoryIndex, Flat ? 0ULL : Root[DirectoryIndex], CopySourcePte + 1,
                      Leaf[1], Leaf[CopySourcePte + 1], Leaf[3]);
        }
        Stage = "progress-copy";
        Status = Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, Run, Ps4WddmGpuVaCopy, STATUS_PENDING, NULL);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
        Stage = "copy";
        (VOID)Ps4IhDrain(Ih);
        Ps4IhGetVmFault(Ih, &Before);
        if (GfxCopy)
            Status = Ps4Gfx7ProbeCopyIb(&Platform->Hw.Gfx, Ib, FetchAddress, SrcAddress, DstAddress,
                                       CopyVmId,
                                       GfxPfpHold || (GfxTranslatedPfpHalt && Translate) ||
                                           (GfxHardHang && Translate),
                                       Mode == 20 || (GfxTranslatedPfpHalt && Translate),
                                       GfxHardHang && Translate, &Fence);
        else
            Status = Ps4SdmaProbeCopyIb(&Platform->Hw.Sdma, Ib, IbAddress, SrcAddress, DstAddress,
                                        CopyVmId, Translate && Mode == 3, &Fence);
        DmaRetired = NT_SUCCESS(Status) || Fence == 0;
        if (GfxCopy && !DmaRetired && Fence != 0)
        {
            /* A late fence plus a fresh drain permits cleanup, not a pass. */
            NTSTATUS DrainStatus = Ps4Gfx7CheckDrained(&Platform->Hw.Gfx);

            DmaRetired = DrainStatus == STATUS_SUCCESS;
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA GFX late retirement run=%lu fence=%I64u drain=0x%08lx\n",
                      Run, Fence, (ULONG)DrainStatus);
        }
        if (GfxFetchFault && Translate && DmaRetired && Fence != 0)
        {
            /* CP got past the fault, so this run says nothing about a reset. */
            Stage = "fetch-fault-no-stall";
            (VOID)Ps4IhDrain(Ih);
            Ps4IhGetVmFault(Ih, &After);
            if (After.Count != Before.Count)
                LastFault = After;
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA unmapped IB did not stall GFX fence=%I64u faults=%I64u\n",
                      Fence, After.Count - Before.Count);
            Status = STATUS_DATA_ERROR;
            goto Cleanup;
        }
        if (GfxTimeout && Translate && Status == STATUS_IO_TIMEOUT &&
            Fence != 0 && !DmaRetired)
        {
            NTSTATUS ResetStatus;
            NTSTATUS RecoveryStatus;

            Stage = "hard-hang-reset";
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: WDDM GPUVA hard hang reached TDR vmid=%lu fence=%I64u\n",
                      CopyVmId, Fence);
            ResetStatus = Ps4WddmDmaResetFromTimeout(
                &Platform->WddmDma, Device,
                &Platform->Hw.Gfx, &Platform->Hw.Sdma);
            if (!NT_SUCCESS(ResetStatus))
            {
                Status = ResetStatus;
                goto Cleanup;
            }
            Stage = "hard-hang-restart";
            ResetStatus = Ps4WddmDmaRestartFromTimeout(&Platform->WddmDma);
            if (!NT_SUCCESS(ResetStatus))
            {
                Status = ResetStatus;
                goto Cleanup;
            }
            DmaRetired = TRUE;

            if (GfxFetchFault)
            {
                const PS4_IH_VM_FAULT Submitted = Before;
                BOOLEAN Lost;

                /* The provoked fault is expected; the recovery copy must not add one. */
                (VOID)Ps4IhDrain(Ih);
                Ps4IhGetVmFault(Ih, &Before);
                Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA unmapped IB stalled GFX addr=0x%I64x status=0x%08lx client=0x%08lx faults=%I64u\n",
                          Before.Address, Before.Status, Before.Client, Before.Count - Submitted.Count);
                /* Before is the baseline of the recovery copy from here on, so
                 * an overflow during the fault or the reset is checked now. */
                Lost = Ps4GpuWddmGpuVaLostInterrupts(&Submitted, &Before, Stage, Run, Fence);
                if (Before.Count != Submitted.Count)
                    LastFault = Before;
                if (Lost || Before.Count == Submitted.Count ||
                    (Before.Address & ~(ULONGLONG)(PAGE_SIZE - 1)) != FetchAddress)
                {
                    Stage = "fetch-fault-unreported";
                    Status = STATUS_DATA_ERROR;
                    goto Cleanup;
                }
            }
            Stage = "hard-hang-recovery-submit";
            RecoveryStatus = Ps4Gfx7ProbeCopyIb(
                &Platform->Hw.Gfx, Ib, IbAddress, SrcAddress, DstAddress,
                CopyVmId, FALSE, FALSE, FALSE, &Fence);
            if (!NT_SUCCESS(RecoveryStatus))
            {
                Status = RecoveryStatus;
                goto Cleanup;
            }
            DmaRetired = TRUE;
            Status = STATUS_SUCCESS;
            Ps4GpuLog(Ps4GpuLogProbe,
                      "PS4GPU: WDDM GPUVA hard hang recovered vmid=%lu recovery-fence=%I64u tdr=%I64u\n",
                      CopyVmId, Fence,
                      (ULONGLONG)InterlockedCompareExchange64(
                          &Platform->WddmDma.TdrResets, 0, 0));
        }
        /* The fence can be visible while the fault IV still awaits its DPC. */
        (VOID)Ps4IhDrain(Ih);
        Ps4IhGetVmFault(Ih, &After);
        if (After.Count != Before.Count)
        {
            LastFault = After;
            Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA fault run=%lu fence=%I64u addr=0x%I64x status=0x%08lx client=0x%08lx count=%I64u\n",
                      Run, Fence, After.Address, After.Status, After.Client, After.Count - Before.Count);
        }
        if (Ps4GpuWddmGpuVaLostInterrupts(&Before, &After, Stage, Run, Fence) && NT_SUCCESS(Status))
            Status = STATUS_DATA_ERROR;
        if (!NT_SUCCESS(Status))
        {
            if (!DmaRetired)
            {
                Stage = "retire";
                if (Isolation && !GfxCopy && CopyVmId != 0)
                {
                    /* This SDMA IB is the only private submission at startup.
                     * Never release its roots based on the timeout alone. */
                    DmaRetired = Ps4GpuRetireWddmGpuVaSdma(Platform, Run, Fence) == STATUS_SUCCESS;
                }
            }
            goto Cleanup;
        }

        if (NegativeControl && Translate)
        {
            Stage = "negative-control";
            Status = STATUS_DATA_ERROR;
            if (After.Count == Before.Count)
                Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA negative control mode=%lu returned a fence without a fault\n",
                          Mode);
            goto Cleanup;
        }
        if (After.Count != Before.Count)
        {
            Stage = "fault";
            Status = STATUS_DATA_ERROR;
            goto Cleanup;
        }
        Stage = "verify";
        for (ULONG Word = 0; Word < PAGE_SIZE / sizeof(*Target); ++Word)
        {
            ULONG Expected = Pattern ^ Word;
            ULONG Actual = Target[Word];

            if (Actual != Expected)
            {
                Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA copy mismatch vmid=%lu fence=%I64u word=%lu expected=%08lx actual=%08lx\n",
                          CopyVmId, Fence, Word, Expected, Actual);
                Status = STATUS_DATA_ERROR;
                goto Cleanup;
            }
            if (OtherTarget != NULL && OtherTarget[Word] != (OtherPattern ^ Word))
            {
                Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA inactive target changed run=%lu vmid=%lu fence=%I64u word=%lu\n",
                          Run, CopyVmId, Fence, Word);
                Stage = "isolation";
                Status = STATUS_DATA_ERROR;
                goto Cleanup;
            }
        }
        if (!Translate)
            Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA MC control PASSED (fence=%I64u)\n", Fence);
        if (GfxMcOnly || (GfxTimeout && Translate))
            break;
    }

Cleanup:
    if (!DmaRetired)
        Ps4GpuQuarantineStartupDma(Platform, GfxCopy ? "WDDM GPUVA GFX fence unretired" :
                                                        "WDDM GPUVA SDMA fence unretired");

    if (VmId != 0 || PeerVmId != 0)
    {
        const ULONG BoundVmIds[] = {VmId, PeerVmId};

        (VOID)Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, Run, Ps4WddmGpuVaDetach, Status, &LastFault);
        for (ULONG Index = 0; Index < RTL_NUMBER_OF(BoundVmIds); ++Index)
        {
            ULONG BoundVmId = BoundVmIds[Index];
            NTSTATUS ReleaseStatus;

            if (BoundVmId == 0)
                continue;
            ReleaseStatus = Ps4Gmc7VmReleaseReservedRoot(Gmc, BoundVmId, DmaRetired);
            if (NT_SUCCESS(ReleaseStatus))
            {
                if (Index == 0)
                    KeepSystemPage = FALSE;
            }
            else
            {
                Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA root kept vmid=%lu detach=0x%08lx\n",
                          BoundVmId, (ULONG)ReleaseStatus);
                if (!Platform->StartupDmaQuarantined)
                    Ps4GpuQuarantineStartupDma(Platform, "WDDM GPUVA root detach unconfirmed");
                if (NT_SUCCESS(Status))
                {
                    Stage = Index == 0 ? "detach" : "peer-detach";
                    Status = ReleaseStatus;
                }
            }
        }
    }
    if (SavedControl != 0 && DmaRetired)
    {
        NTSTATUS RestoreStatus = Ps4Gmc7EndFlatProbe(Gmc, SavedControl);

        if (!NT_SUCCESS(RestoreStatus))
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA flat context restore unconfirmed (0x%08lx)\n",
                      (ULONG)RestoreStatus);
            Ps4GpuQuarantineStartupDma(Platform, "WDDM GPUVA flat context not restored");
            if (NT_SUCCESS(Status))
            {
                Stage = "flat-restore";
                Status = RestoreStatus;
            }
        }
    }
    if (SavedDisable != 0)
    {
        NTSTATUS RestoreStatus = DmaRetired
            ? Ps4Gmc7SetIsolationProbeMask(Gmc, &SavedDisable, TRUE) : STATUS_DEVICE_NOT_READY;

        if (!NT_SUCCESS(RestoreStatus))
        {
            Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA isolation mask restore unconfirmed (0x%08lx)\n",
                      (ULONG)RestoreStatus);
            Ps4GpuQuarantineStartupDma(Platform, "WDDM GPUVA isolation mask not restored");
            if (NT_SUCCESS(Status))
            {
                Stage = "isolation-mask-restore";
                Status = RestoreStatus;
            }
        }
    }
    if (SystemPage != NULL)
    {
        if (KeepSystemPage)
            Gmc->WddmVmProbeSystemPage = SystemPage;
        else
            MmFreeContiguousMemorySpecifyCache(SystemPage, PAGE_SIZE, MmCached);
    }
    SoftGpuPlatformReleaseProcessPageTables(Device, &Process);
    if (Isolation)
        SoftGpuPlatformReleaseProcessPageTables(Device, &PeerProcess);
    if (DriverKey != NULL)
    {
        NTSTATUS RecordStatus = Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, Run,
                                                           Ps4WddmGpuVaFinished, Status, &LastFault);
        ZwClose(DriverKey);
        if (NT_SUCCESS(Status) && !NT_SUCCESS(RecordStatus))
        {
            Stage = "progress-result";
            Status = RecordStatus;
        }
    }
    if (NT_SUCCESS(Status) && (Mode == 15 || Mode == 16))
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA probe PASSED: shared GART control only\n");
    else if (NT_SUCCESS(Status) && GfxPfpHold)
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA probe PASSED: physical GFX PFP hold, late fence and copy\n");
    else if (NT_SUCCESS(Status) && GfxTranslatedPfpHalt)
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA probe PASSED: translated GFX PFP halt/resume, remap and detach\n");
    else if (NT_SUCCESS(Status) && GfxHardHang)
        Ps4GpuLog(Ps4GpuLogProbe,
                  "PS4GPU: WDDM GPUVA probe PASSED: native GFX hard hang, reset, restart and recovery submit\n");
    else if (NT_SUCCESS(Status) && GfxFetchFault)
        Ps4GpuLog(Ps4GpuLogProbe,
                  "PS4GPU: WDDM GPUVA probe PASSED: unmapped GFX IB fault, reset, restart and recovery submit\n");
    else if (NT_SUCCESS(Status) && GfxMcOnly)
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA probe PASSED: GFX MC control only\n");
    else if (NT_SUCCESS(Status) && Isolation)
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA probe PASSED: copy, remap, same-VA IB/data isolation, detach and VMID reuse\n");
    else if (NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: WDDM GPUVA probe PASSED: MC control, native tables, full-page copy, remap, detach\n");
    else
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA probe FAILED stage=%s run=%lu status=0x%08lx\n",
                  Stage, Run, (ULONG)Status);
    return Status;
}

static BOOLEAN
Ps4GpuCanPublishVramAfterGpuVaProbe(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ ULONG Mode)
{
    HANDLE DriverKey;
    NTSTATUS Status;

    if (Mode == 0)
        return TRUE;
    if (Mode != 13 && Mode != 18)
        return NT_SUCCESS(Ps4GpuProbeWddmPageTables(Device, Mode));

    /* CIK has no KIQ-backed VMID preempt/reset path. A drained-RB0 reset or
     * PFP_HALT cannot prove that CP stopped an outstanding translated fetch.
     * Keep these modes blocked; the caller retains roots and command backing. */
    Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA mode %lu refused: no verified stop for a stalled translated GFX IB\n",
              Mode);
    Status = IoOpenDeviceRegistryKey(Device->PhysicalDeviceObject, PLUGPLAY_REGKEY_DRIVER,
                                     KEY_SET_VALUE, &DriverKey);
    if (NT_SUCCESS(Status))
    {
        Ps4GpuRecordWddmGpuVaStage(DriverKey, Mode, 0, Ps4WddmGpuVaFinished, STATUS_NOT_SUPPORTED, NULL);
        ZwClose(DriverKey);
    }
    else
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: WDDM GPUVA cannot persist refusal for mode %lu (0x%08lx)\n",
                  Mode, (ULONG)Status);

    return TRUE;
}
#endif

NTSTATUS
SoftGpuPlatformSetRootPageTable(
    _In_ const SOFTGPU_DEVICE *Device,
    _Inout_ PSOFTGPU_CONTEXT Context,
    _In_ const DXGKARG_SETROOTPAGETABLE *Args,
    _Out_ PULONGLONG CpuPhysicalAddress)
{
    *CpuPhysicalAddress = 0;
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    {
        PPS4GPU_CONTEXT Platform = (PPS4GPU_CONTEXT)Device->PlatformContext;
        ULONGLONG Mc;
        NTSTATUS Status;

        if (Platform == NULL || !Platform->Hw.Gmc.GartReady || Device->LocalMemory == NULL)
            return STATUS_DEVICE_NOT_READY;
        if (Args->NumEntries != PS4_GPUVM_PT_ENTRIES)
            return STATUS_INVALID_PARAMETER;
        Status = Ps4GpuResolveNativeTableAddress(Device, &Platform->Hw.Gmc.WddmVramReserve,
            &Args->Address, PS4_GPUVM_PDE_COUNT * sizeof(ULONGLONG), &Mc);
        if (!NT_SUCCESS(Status))
            return Status;
        if (Context->Process->NativeRootMcAddress != 0 &&
            Context->Process->NativeRootMcAddress != Mc)
        {
            Ps4GpuLog(Ps4GpuLogError,
                      "PS4GPU: GPUVA root publish mismatch process-mc=0x%I64x requested-mc=0x%I64x entries=%lu\n",
                      Context->Process->NativeRootMcAddress, Mc, Args->NumEntries);
            return STATUS_INVALID_ADDRESS;
        }

        if (Platform->NativeTableTracking != NULL)
        {
            const PS4_VRAM_RESERVATION *Range =
                &Platform->Hw.Gmc.WddmVramReserve;
            volatile ULONGLONG *Root =
                (volatile ULONGLONG *)((PUCHAR)Device->LocalMemory +
                                       (SIZE_T)Args->Address.SegmentOffset);

            Status = Ps4GpuRelinkNativeRootLeaves(
                Range, Platform->NativeTableTracking,
                Context->Process, Root, Mc);
            if (!NT_SUCCESS(Status))
                return Status;
            Ps4Gmc7FlushHdp((PPS4_GMC7_STATE)&Platform->Hw.Gmc);
        }

        /* The scheduler must acquire a hardware VMID before it emits work. */
        Context->Process->NativeRootMcAddress = Mc;
        Context->NativeRootMcAddress = Mc;
        *CpuPhysicalAddress =
            Platform->Hw.Gmc.WddmVramReserve.CpuPhys + Args->Address.SegmentOffset;
        Ps4GpuLog(Ps4GpuLogProbe,
                  "PS4GPU: GPUVA root published mc=0x%I64x cpu=0x%I64x entries=%lu\n",
                  Mc, *CpuPhysicalAddress, Args->NumEntries);
        return STATUS_SUCCESS;
    }
#else
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(Args);
    return STATUS_NOT_SUPPORTED;
#endif
}
#endif

NTSTATUS
SoftGpuPlatformAcquireRootPageTableLock(
    _In_ PSOFTGPU_DEVICE Device)
{
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    PPS4GPU_CONTEXT Platform;

    if (Device == NULL || Device->PlatformContext == NULL)
        return STATUS_INVALID_PARAMETER;
    Platform = (PPS4GPU_CONTEXT)Device->PlatformContext;
    KeWaitForSingleObject(&Platform->Hw.Gmc.AllocLock, Executive, KernelMode, FALSE, NULL);
    return STATUS_SUCCESS;
#else
    UNREFERENCED_PARAMETER(Device);
    return STATUS_NOT_SUPPORTED;
#endif
}

VOID
SoftGpuPlatformReleaseRootPageTableLock(
    _In_ PSOFTGPU_DEVICE Device)
{
#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    PPS4GPU_CONTEXT Platform = Device != NULL ? (PPS4GPU_CONTEXT)Device->PlatformContext : NULL;

    if (Platform != NULL)
        KeReleaseMutex(&Platform->Hw.Gmc.AllocLock, FALSE);
#endif
}

NTSTATUS
SoftGpuPlatformStopScanout(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    NTSTATUS Status;

    if (Device == NULL)
        return STATUS_SUCCESS;

    if (InterlockedCompareExchange(&Ps4WarmDmaSealed, 0, 0) != 0)
        return STATUS_DEVICE_NOT_READY;

    if (Device->PlatformContext != NULL)
    {
        Status = Ps4_2dWaitScanoutFence(
            &((PPS4GPU_CONTEXT)Device->PlatformContext)->Hw.Engine2d,
            2000UL);
        if (!NT_SUCCESS(Status))
            return Status;
        /* The next owner of the display and the next start expect the fixed scanout. */
        Ps4GpuRestoreScanout((PPS4GPU_CONTEXT)Device->PlatformContext);
    }

    InterlockedExchange(&Device->ScanoutVBlankAvailable, 0);
    return Ps4GpuCleanupContext(Device);
}

VOID
SoftGpuPlatformPrepareSystemDisplay(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;

    /* Do not trust Latest: the bugcheck can have stopped a flip halfway. */
    if (Context != NULL && Context->Flip.Ready)
        (VOID)Ps4Dce8QueueFlip(&Context->Dce8, Context->Flip.Buffer[0]);
}

NTSTATUS
SoftGpuPlatformSetPrimary(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ PHYSICAL_ADDRESS PrimaryAddress,
    _In_ ULONG Pitch,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ BOOLEAN Visible)
{
    PPS4GPU_CONTEXT Context;
    ULONGLONG McAddr = 0;
    NTSTATUS Status;

    if (Device == NULL || Device->PlatformContext == NULL ||
        InterlockedCompareExchange(&Ps4WarmDmaSealed, 0, 0) != 0)
        return STATUS_DEVICE_NOT_READY;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (!Context->Dce8.Initialized)
        return STATUS_DEVICE_NOT_READY;
    Status = Ps4_2dWaitScanoutFence(&Context->Hw.Engine2d, 200UL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Visible)
    {
        SIZE_T ClearBytes;
        KIRQL OldIrql;

        Ps4GpuRestoreScanout(Context);
        KeAcquireSpinLock(&Device->ScanoutLock, &OldIrql);
        ClearBytes = min(Device->ScanoutSize,
                         (SIZE_T)Device->ScanoutPitch * (SIZE_T)Device->Height);
        KeReleaseSpinLock(&Device->ScanoutLock, OldIrql);

        if (!Context->StartupDmaQuarantined &&
            Context->Hw.Engine2d.Initialized &&
            Context->Hw.Sdma.Initialized &&
            Context->ScanoutMcAddr != 0 &&
            ClearBytes != 0 &&
            ClearBytes <= (SIZE_T)MAXULONG &&
            KeGetCurrentIrql() == PASSIVE_LEVEL)
        {
            ULONGLONG Fence = 0;

            Status = Ps4SdmaFill(&Context->Hw.Sdma,
                                 Context->ScanoutMcAddr,
                                 0UL,
                                 (ULONG)ClearBytes,
                                 &Fence);
            if (NT_SUCCESS(Status))
            {
                Ps4_2dPublishScanoutFence(&Context->Hw.Engine2d, Fence);
                return Ps4_2dWaitScanoutFence(&Context->Hw.Engine2d, 200UL);
            }
        }

        if (Device->Scanout != NULL && ClearBytes != 0)
        {
            RtlZeroMemory(Device->Scanout, ClearBytes);
            KeMemoryBarrier();
            Ps4Dce8FlushHdp(&Context->Dce8);
        }
        return STATUS_SUCCESS;
    }

    if (Device->FrameBufferPhys.QuadPart != 0 &&
        Device->FrameBufferSize != 0 &&
        (ULONGLONG)PrimaryAddress.QuadPart >= (ULONGLONG)Device->FrameBufferPhys.QuadPart &&
        ((ULONGLONG)PrimaryAddress.QuadPart - (ULONGLONG)Device->FrameBufferPhys.QuadPart) <
            (ULONGLONG)Device->FrameBufferSize)
    {
        KIRQL OldIrql;
        ULONG DstWidth;
        ULONG DstHeight;
        ULONG DstPitch;
        PVOID ScanoutVa;
        SIZE_T ScanoutSize;
        ULONG CopyWidth;
        ULONG CopyHeight;
        ULONGLONG RowBytes;
        ULONGLONG SrcSpanBytes;
        ULONGLONG DstSpanBytes;
        ULONGLONG SrcMcAddr = 0;
        ULONGLONG PendingGfxFence = 0;
        ULONGLONG PendingSdmaFence = 0;
        SIZE_T SlabOffset = 0;

        KeAcquireSpinLock(&Device->ScanoutLock, &OldIrql);
        DstWidth = Device->Width;
        DstHeight = Device->Height;
        DstPitch = Device->ScanoutPitch;
        ScanoutVa = Device->Scanout;
        ScanoutSize = Device->ScanoutSize;
        KeReleaseSpinLock(&Device->ScanoutLock, OldIrql);

        if (Width == 0 || Height == 0 || Pitch == 0 ||
            DstWidth == 0 || DstHeight == 0 || DstPitch == 0)
        {
            return STATUS_INVALID_PARAMETER;
        }

        CopyWidth = min(Width, DstWidth);
        CopyHeight = min(Height, DstHeight);
        if (CopyWidth == 0 || CopyHeight == 0 ||
            CopyWidth > (ULONG)MAXLONG || CopyHeight > (ULONG)MAXLONG)
        {
            return STATUS_INVALID_PARAMETER;
        }

        RowBytes = (ULONGLONG)CopyWidth * SOFTGPU_DISPLAY_BYTES_PER_PIXEL;
        if (RowBytes > (ULONGLONG)Pitch || RowBytes > (ULONGLONG)DstPitch)
            return STATUS_INVALID_PARAMETER;

        SrcSpanBytes = ((ULONGLONG)(CopyHeight - 1UL) * (ULONGLONG)Pitch) + RowBytes;
        DstSpanBytes = ((ULONGLONG)(CopyHeight - 1UL) * (ULONGLONG)DstPitch) + RowBytes;
        if (SrcSpanBytes > (ULONGLONG)Device->FrameBufferSize ||
            DstSpanBytes > (ULONGLONG)ScanoutSize)
        {
            return STATUS_INVALID_BUFFER_SIZE;
        }

        if (Context->WddmDma.Enabled && KeGetCurrentIrql() == PASSIVE_LEVEL)
        {
            BOOLEAN HasPendingSlots;

            KeAcquireSpinLock(&Context->WddmDma.Lock, &OldIrql);
            PendingGfxFence = Context->WddmDma.LastGfxFence;
            if (Context->WddmDma.ScanoutTrack != NULL)
            {
                PendingGfxFence = Ps4ScanoutTrackPresent(Context->WddmDma.ScanoutTrack,
                                                         (ULONGLONG)PrimaryAddress.QuadPart,
                                                         SrcSpanBytes, PendingGfxFence);
            }
            PendingSdmaFence = Context->WddmDma.LastSdmaFence;
            HasPendingSlots = (Context->WddmDma.PendingHead != Context->WddmDma.PendingTail);
            KeReleaseSpinLock(&Context->WddmDma.Lock, OldIrql);

            /* Retire completed WDDM DMA fences immediately so DWM FinishGpuReads()
             * does not wait for a 15.6 ms watchdog timer tick after Present1. */
            if (HasPendingSlots)
                Ps4WddmDmaKickRetire(&Context->WddmDma);
        }

        /* DWM/dxgkrnl already pace Present1(SyncInterval=1) via VSync; do NOT
         * block a second time on a hardware VBlank here (which halves
         * UI frame rate to 20-30 FPS with beat-frequency stutter). */
        if (KeGetCurrentIrql() == PASSIVE_LEVEL && Ps4GpuLogTraceEnabled())
        {
            static volatile LONG PresentTelemetryCount = 0;
            LONG PresentNum = InterlockedIncrement(&PresentTelemetryCount);

            if (PresentNum == 5 || PresentNum == 60)
            {
                Ps4IhLogStatusSnapshot(&Context->Hw.Ih,
                                       (PresentNum == 5) ? "present5" : "present60");
                if (Context->WddmDma.Enabled)
                {
                    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: WDDM_DMA runtime (present=%ld): hwSubmits=%I64d gfx3d=%I64d draws=%I64d pumps=%I64d deferSw=%I64d wd=%I64d faults=%I64d\n",
                              PresentNum,
                              Context->WddmDma.HwSubmits,
                              Context->WddmDma.HwGfx3dSubmits,
                              Context->WddmDma.HwGfx3dDraws,
                              Context->WddmDma.QueuedHwPumps,
                              Context->WddmDma.DeferredSoftGpu,
                              Context->WddmDma.WatchdogTicks,
                              Context->WddmDma.DmaFaults);
                }
            }
        }

        if (Context->WddmDma.Enabled &&
            Context->Hw.Engine2d.Initialized &&
            Context->Hw.Sdma.Initialized &&
            Context->ScanoutMcAddr != 0 &&
            (Pitch & 3UL) == 0 &&
            (DstPitch & 3UL) == 0 &&
            KeGetCurrentIrql() == PASSIVE_LEVEL &&
            Ps4WddmDmaTranslateSlabAddr(&Context->WddmDma,
                                        (ULONGLONG)PrimaryAddress.QuadPart,
                                        SrcSpanBytes,
                                        &SrcMcAddr,
                                        &SlabOffset) &&
            (SrcMcAddr & 3ULL) == 0)
        {
            ULONGLONG Fence = 0;
            ULONGLONG WaitAddress;
            ULONGLONG DstMcAddr = Context->ScanoutMcAddr;
            ULONG WaitRef;
            ULONG FlipSlot = PS4_FLIP_NONE;

            Status = Ps4HwPrepareWaitGfxForSdma(&Context->Hw, PendingGfxFence,
                                                &WaitAddress, &WaitRef);
            if (!NT_SUCCESS(Status))
                return Status;

            /* A hidden buffer holds an old picture, so only a whole frame may go there. */
            if (CopyWidth == DstWidth && CopyHeight == DstHeight)
                FlipSlot = Ps4GpuBeginFlip(Context);
            if (FlipSlot != PS4_FLIP_NONE)
                DstMcAddr += Context->Flip.Buffer[FlipSlot] - Context->Flip.Buffer[0];
            else
                Ps4GpuRestoreScanout(Context);

            Status = Ps4SdmaCopy2DWithWait(&Context->Hw.Sdma,
                                          DstMcAddr,
                                          DstPitch,
                                          0UL,
                                          0UL,
                                          SrcMcAddr,
                                          Pitch,
                                          0UL,
                                          0UL,
                                          CopyWidth,
                                          CopyHeight,
                                          SOFTGPU_DISPLAY_BYTES_PER_PIXEL,
                                          WaitAddress,
                                          WaitRef,
                                          &Fence);
            if (NT_SUCCESS(Status))
            {
                const ULONGLONG Begin = Ps4WddmTimesBegin(&Context->WddmDma);

                /* The source and the scanout remain in use until SDMA retires. */
                Ps4_2dPublishScanoutFence(&Context->Hw.Engine2d, Fence);
                Status = Ps4_2dWaitScanoutFence(&Context->Hw.Engine2d, 200UL);
                Ps4WddmDmaCountPresentCopy(&Context->WddmDma, Begin);
                if (NT_SUCCESS(Status))
                {
                    if (FlipSlot != PS4_FLIP_NONE)
                        Ps4GpuEndFlip(Context, FlipSlot);
                    Ps4WddmDmaKickRetire(&Context->WddmDma);
                }
                return Status;
            }
            {
                static volatile LONG LoggedCopyFallback;

                if (InterlockedCompareExchange(&LoggedCopyFallback, 1, 0) == 0)
                    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA scanout submission failed (%#lx), trying CPU copy\n", Status);
            }
        }

        if (Device->PlatformDirectScanout &&
            ScanoutVa != NULL &&
            Device->FrameBuffer != NULL)
        {
            RECT CopyRect;

            if (KeGetCurrentIrql() == PASSIVE_LEVEL)
                Ps4GpuRestoreScanout(Context);
            if (PendingGfxFence != 0)
            {
                Status = Ps4Gfx7WaitFence(&Context->Hw.Gfx, FALSE, PendingGfxFence, 200UL);
                if (!NT_SUCCESS(Status))
                    return Status;
            }
            if (PendingSdmaFence != 0)
            {
                Status = Ps4SdmaWaitFence(&Context->Hw.Sdma, PendingSdmaFence, 200UL);
                if (!NT_SUCCESS(Status))
                    return Status;
            }

            Status = SoftGpu2dResolveSlabRange(
                         (ULONGLONG)Device->FrameBufferPhys.QuadPart,
                         Device->FrameBufferSize,
                         (ULONGLONG)PrimaryAddress.QuadPart,
                         SrcSpanBytes,
                         &SlabOffset);
            if (!NT_SUCCESS(Status))
                return Status;

            CopyRect.left = 0;
            CopyRect.top = 0;
            CopyRect.right = (LONG)CopyWidth;
            CopyRect.bottom = (LONG)CopyHeight;

            Status = SoftGpu2dCopyRect(
                         (const UCHAR *)Device->FrameBuffer + SlabOffset,
                         Device->FrameBufferSize - SlabOffset,
                         Pitch,
                         &CopyRect,
                         ScanoutVa,
                         ScanoutSize,
                         DstPitch,
                         &CopyRect);
            if (NT_SUCCESS(Status))
            {
                KeMemoryBarrier();
                Ps4Dce8FlushHdp(&Context->Dce8);
                return STATUS_SUCCESS;
            }
            return Status;
        }

        return STATUS_NOT_SUPPORTED;
    }

    /* DCE8 scans VRAM/Garlic addresses inside BAR0; reject non-BAR0 addresses. */
    if (!Ps4Dce8CpuPhysToMc(&Context->Dce8, (ULONGLONG)PrimaryAddress.QuadPart, &McAddr))
        return STATUS_NOT_SUPPORTED;

    Ps4Dce8FlushHdp(&Context->Dce8);
    Status = Ps4Dce8SetPrimary(&Context->Dce8,
                               (ULONGLONG)PrimaryAddress.QuadPart,
                               Pitch,
                               Width,
                               Height);
    if (NT_SUCCESS(Status))
        Ps4Dce8FlushHdp(&Context->Dce8);

    return Status;
}

NTSTATUS
SoftGpuPlatformPresentDisplayOnly(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGKARG_PRESENT_DISPLAYONLY *PresentDisplayOnly)
{
    PPS4GPU_CONTEXT Context;
    KIRQL OldIrql;
    ULONGLONG DestCpuPhys;
    ULONGLONG DestMcAddr;
    ULONG DestPitch;
    ULONG DestWidth;
    ULONG DestHeight;
    PVOID ScanoutVa;
    SIZE_T ScanoutSize;
    BOOLEAN DestValid;
    NTSTATUS Status;

    if (Device == NULL || Device->PlatformContext == NULL || PresentDisplayOnly == NULL)
        return STATUS_NOT_SUPPORTED;
    if (InterlockedCompareExchange(&Ps4WarmDmaSealed, 0, 0) != 0)
        return STATUS_DEVICE_NOT_READY;

    if (PresentDisplayOnly->VidPnSourceId != 0 ||
        PresentDisplayOnly->pSource == NULL ||
        PresentDisplayOnly->Pitch <= 0 ||
        PresentDisplayOnly->BytesPerPixel != SOFTGPU_DISPLAY_BYTES_PER_PIXEL ||
        PresentDisplayOnly->Flags.Rotate)
    {
        return STATUS_NOT_SUPPORTED;
    }

    if ((PresentDisplayOnly->NumMoves != 0 && PresentDisplayOnly->pMoves == NULL) ||
        (PresentDisplayOnly->NumDirtyRects != 0 && PresentDisplayOnly->pDirtyRect == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (!Context->Dce8.Initialized)
        return STATUS_NOT_SUPPORTED;
    Status = Ps4_2dWaitScanoutFence(&Context->Hw.Engine2d, 200UL);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Everything below and the callers' fallbacks update parts of the fixed scanout. */
    Ps4GpuRestoreScanout(Context);

    /* Fall back to CPU composite path when software cursor compositing is required */
    if (!Device->PlatformHardwarePointer)
        return STATUS_NOT_SUPPORTED;

    /*
     * Always target the live BAR0 VRAM scanout address (never system-RAM
     * Device->FrameBufferPhys + CurrentPrimaryOffset, which DCE8 does not scan).
     */
    KeAcquireSpinLock(&Device->ScanoutLock, &OldIrql);
    DestCpuPhys = (Context->ScanoutPhys.QuadPart != 0)
                      ? (ULONGLONG)Context->ScanoutPhys.QuadPart
                      : (ULONGLONG)Device->ScanoutPhys.QuadPart;
    DestValid = (DestCpuPhys != 0);
    DestPitch = Device->ScanoutPitch;
    DestWidth = Device->Width;
    DestHeight = Device->Height;
    ScanoutVa = Device->Scanout;
    ScanoutSize = Device->ScanoutSize;
    KeReleaseSpinLock(&Device->ScanoutLock, OldIrql);

    if (!DestValid || DestPitch == 0 || DestWidth == 0 || DestHeight == 0)
        return STATUS_NOT_SUPPORTED;

    /*
     * Fast path for small dirty-only updates (caret blink, hover, menu/text
     * redraws): direct write-combined BAR0 stores avoid the sDMA mutex, GTT
     * staging copy, ring submission, and fence wait round-trip. Keep sDMA for
     * screen-to-screen moves and larger updates (> 64 KiB).
     */
    if (PresentDisplayOnly->NumMoves == 0 &&
        PresentDisplayOnly->NumDirtyRects > 0 &&
        ScanoutVa != NULL &&
        ScanoutSize >= ((SIZE_T)DestHeight * (SIZE_T)DestPitch))
    {
        ULONGLONG TotalDirtyBytes = 0;
        ULONG RectIdx;

        for (RectIdx = 0; RectIdx < PresentDisplayOnly->NumDirtyRects; RectIdx++)
        {
            const RECT *R = &PresentDisplayOnly->pDirtyRect[RectIdx];
            LONG L = (R->left < 0) ? 0 : R->left;
            LONG T = (R->top < 0) ? 0 : R->top;
            LONG Rt = (R->right > (LONG)DestWidth) ? (LONG)DestWidth : R->right;
            LONG B = (R->bottom > (LONG)DestHeight) ? (LONG)DestHeight : R->bottom;
            if (L < Rt && T < B)
                TotalDirtyBytes += (ULONGLONG)(Rt - L) * (ULONGLONG)(B - T) * 4ULL;
        }

        if (TotalDirtyBytes == 0)
            return STATUS_SUCCESS;

        if (TotalDirtyBytes <= 65536ULL)
        {
            const UCHAR *SrcBase = (const UCHAR *)PresentDisplayOnly->pSource;
            PUCHAR DstBase = (PUCHAR)ScanoutVa;
            ULONG SrcPitch = (ULONG)PresentDisplayOnly->Pitch;

            for (RectIdx = 0; RectIdx < PresentDisplayOnly->NumDirtyRects; RectIdx++)
            {
                const RECT *R = &PresentDisplayOnly->pDirtyRect[RectIdx];
                LONG L = (R->left < 0) ? 0 : R->left;
                LONG T = (R->top < 0) ? 0 : R->top;
                LONG Rt = (R->right > (LONG)DestWidth) ? (LONG)DestWidth : R->right;
                LONG B = (R->bottom > (LONG)DestHeight) ? (LONG)DestHeight : R->bottom;
                SIZE_T RowBytes;
                LONG Y;

                if (L >= Rt || T >= B)
                    continue;

                RowBytes = (SIZE_T)(Rt - L) * 4U;
                for (Y = T; Y < B; Y++)
                {
                    RtlCopyMemory(DstBase + ((SIZE_T)Y * (SIZE_T)DestPitch) + ((SIZE_T)L * 4U),
                                  SrcBase + ((SIZE_T)Y * (SIZE_T)SrcPitch) + ((SIZE_T)L * 4U),
                                  RowBytes);
                }
            }

            KeMemoryBarrier();
            Ps4Dce8FlushHdp(&Context->Dce8);
            return STATUS_SUCCESS;
        }
    }

    if (!Context->StartupDmaQuarantined &&
        Context->Hw.Engine2d.Initialized &&
        Context->Hw.Engine2d.Enabled &&
        !Context->Hw.Engine2d.FallbackDisabled &&
        Ps4Dce8CpuPhysToMc(&Context->Dce8, DestCpuPhys, &DestMcAddr))
    {
        Status = Ps4_2dPresentDisplayOnly(&Context->Hw.Engine2d,
                                          DestMcAddr,
                                          DestPitch,
                                          DestWidth,
                                          DestHeight,
                                          PresentDisplayOnly->pSource,
                                          (ULONG)PresentDisplayOnly->Pitch,
                                          PresentDisplayOnly->BytesPerPixel,
                                          PresentDisplayOnly->NumMoves,
                                          PresentDisplayOnly->pMoves,
                                          PresentDisplayOnly->NumDirtyRects,
                                          PresentDisplayOnly->pDirtyRect);
        if (NT_SUCCESS(Status))
            return STATUS_SUCCESS;
        if (Status != STATUS_NOT_SUPPORTED)
            return Status;
    }

    /*
     * CRITICAL PlatformDirectScanout guard (vidpn.c:1900):
     * When PlatformDirectScanout is TRUE and CurrentPrimaryValid is TRUE,
     * returning STATUS_NOT_SUPPORTED would cause SoftGpuDdiPresentDisplayOnly
     * to copy updates into system-RAM Device->FrameBuffer instead of BAR0
     * Device->Scanout. Copy moves and dirty rects directly into BAR0 Scanout
     * and flush HDP instead.
     */
    if (Device->PlatformDirectScanout && ScanoutVa != NULL)
    {
        ULONG SrcPitch = (ULONG)PresentDisplayOnly->Pitch;
        SIZE_T SrcSize;
        ULONG RectIdx;

        if (SrcPitch < DestWidth * SOFTGPU_DISPLAY_BYTES_PER_PIXEL ||
            DestHeight > MAXULONG_PTR / SrcPitch)
        {
            return STATUS_INVALID_BUFFER_SIZE;
        }

        SrcSize = (SIZE_T)SrcPitch * (SIZE_T)DestHeight;

        for (RectIdx = 0; RectIdx < PresentDisplayOnly->NumMoves; RectIdx++)
        {
            const RECT *R = &PresentDisplayOnly->pMoves[RectIdx].DestRect;
            RECT Clipped;

            Clipped.left = (R->left < 0) ? 0 : R->left;
            Clipped.top = (R->top < 0) ? 0 : R->top;
            Clipped.right = (R->right > (LONG)DestWidth) ? (LONG)DestWidth : R->right;
            Clipped.bottom = (R->bottom > (LONG)DestHeight) ? (LONG)DestHeight : R->bottom;
            if (Clipped.left >= Clipped.right || Clipped.top >= Clipped.bottom)
                continue;

            Status = SoftGpu2dCopyRect(PresentDisplayOnly->pSource,
                                       SrcSize,
                                       SrcPitch,
                                       &Clipped,
                                       ScanoutVa,
                                       ScanoutSize,
                                       DestPitch,
                                       &Clipped);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        for (RectIdx = 0; RectIdx < PresentDisplayOnly->NumDirtyRects; RectIdx++)
        {
            const RECT *R = &PresentDisplayOnly->pDirtyRect[RectIdx];
            RECT Clipped;

            Clipped.left = (R->left < 0) ? 0 : R->left;
            Clipped.top = (R->top < 0) ? 0 : R->top;
            Clipped.right = (R->right > (LONG)DestWidth) ? (LONG)DestWidth : R->right;
            Clipped.bottom = (R->bottom > (LONG)DestHeight) ? (LONG)DestHeight : R->bottom;
            if (Clipped.left >= Clipped.right || Clipped.top >= Clipped.bottom)
                continue;

            Status = SoftGpu2dCopyRect(PresentDisplayOnly->pSource,
                                       SrcSize,
                                       SrcPitch,
                                       &Clipped,
                                       ScanoutVa,
                                       ScanoutSize,
                                       DestPitch,
                                       &Clipped);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        KeMemoryBarrier();
        Ps4Dce8FlushHdp(&Context->Dce8);
        return STATUS_SUCCESS;
    }

    /* Delegate unsupported acceleration to softgpu's CPU path. */
    return STATUS_NOT_SUPPORTED;
}

NTSTATUS
SoftGpuPlatformUpdatePointer(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PPS4GPU_CONTEXT Context;
    const ULONG *Pixels;
    ULONG PitchBytes;
    BOOLEAN Visible;
    NTSTATUS Status;

    if (Device == NULL || Device->PlatformContext == NULL)
        return STATUS_NOT_SUPPORTED;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (!Context->Dce8.Initialized || !Context->CursorReady)
        return STATUS_NOT_SUPPORTED;

    Visible = Device->PointerVisible && Device->PointerShapeValid && Device->ScanoutVisible;
    if (!Visible)
    {
        Ps4Dce8DisableCursor(&Context->Dce8);
        return STATUS_SUCCESS;
    }

    if (Device->PointerWidth == 0 || Device->PointerHeight == 0 ||
        Device->PointerWidth > PS4GPU_CURSOR_WIDTH ||
        Device->PointerHeight > PS4GPU_CURSOR_HEIGHT)
    {
        Ps4Dce8DisableCursor(&Context->Dce8);
        return STATUS_NOT_SUPPORTED;
    }

    /* Only re-upload the 64x64 ARGB sprite to WC VRAM when the shape generation changed. */
    if (Device->PointerShapeGeneration != Context->CursorShapeGeneration)
    {
        Pixels = Device->PointerPixels;
        PitchBytes = SOFTGPU_POINTER_MAX_WIDTH * sizeof(ULONG);
    }
    else
    {
        Pixels = NULL;
        PitchBytes = 0;
    }

    Status = Ps4Dce8UpdateCursor(&Context->Dce8,
                                 TRUE,
                                 Device->PointerX,
                                 Device->PointerY,
                                 Pixels,
                                 Device->PointerWidth,
                                 Device->PointerHeight,
                                 PitchBytes,
                                 Device->PointerHotX,
                                 Device->PointerHotY);
    if (NT_SUCCESS(Status) && Pixels != NULL)
        Context->CursorShapeGeneration = Device->PointerShapeGeneration;

    return Status;
}

VOID
SoftGpuPlatformScanoutWritten(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const RECT *Rect)
{
    PPS4GPU_CONTEXT Context;

    UNREFERENCED_PARAMETER(Rect);

    if (Device == NULL || Device->PlatformContext == NULL)
        return;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Context->Dce8.Initialized)
        Ps4Dce8FlushHdp(&Context->Dce8);
}

VOID
SoftGpuPlatformFillNodeMetadata(
    _In_ ULONG NodeOrdinal,
    _Out_ DXGKARG_GETNODEMETADATA *GetNodeMetadata)
{
    static const WCHAR FriendlyName[] = L"3D";

    UNREFERENCED_PARAMETER(NodeOrdinal);
    GetNodeMetadata->EngineType = DXGK_ENGINE_TYPE_3D;
    RtlCopyMemory(GetNodeMetadata->FriendlyName, FriendlyName, sizeof(FriendlyName));
}

VOID
SoftGpuPlatformFillUmdPrivateData(
    _In_ PSOFTGPU_DEVICE Device,
    _Inout_updates_bytes_(Size) PVOID Data,
    _In_ ULONG Size)
{
    PPS4GPU_UMD_PRIVATE_INFO Info = (PPS4GPU_UMD_PRIVATE_INFO)Data;
    const PS4GPU_CONTEXT *Context = Device->PlatformContext;

    if (Size < sizeof(*Info))
        return;
    Info->Magic = PS4GPU_UMD_PRIVATE_MAGIC;
    Info->Version = PS4GPU_UMD_PRIVATE_VERSION;
    Info->Fl11HardwareRequired = PS4GPU_FL11_HARDWARE_REQUIRED_MASK;
    /* No area has console evidence yet. */
    Info->Fl11HardwareQualified = 0UL;
    if (Context != NULL && Context->Hw.Gfx3d.ExperimentalSrvExtEnabled)
        Info->Features |= PS4GPU_UMD_FEATURE_EXPERIMENTAL_SRV_EXT;
    if (Context != NULL && Context->Hw.Gfx3d.ShaderScratchEnabled)
        Info->Features |= PS4GPU_UMD_FEATURE_SHADER_SCRATCH;
    if (Context != NULL && Context->Hw.Gfx3d.TextureFormatsEnabled)
        Info->Features |= PS4GPU_UMD_FEATURE_TEXTURE_FORMATS;
    if (Context != NULL && Context->WddmDma.Enabled)
        Info->Features |= PS4GPU_UMD_FEATURE_DEPTH_PLANES;
    if (Context != NULL && Context->Hw.Gfx3d.DepthMipsEnabled)
        Info->Features |= PS4GPU_UMD_FEATURE_DEPTH_MIPS;
    if (Context != NULL && Context->Hw.Gfx3d.HtileEnabled)
        Info->Features |= PS4GPU_UMD_FEATURE_HTILE;
    if (Context != NULL && Context->WddmDma.Enabled && Context->Hw.Gfx3d.DrawAutoProbePassed)
        Info->Features |= PS4GPU_UMD_FEATURE_DRAW_AUTO;
    if (Context->WddmDma.Enabled && Context->Hw.Gfx3d.GsSoProbePassed)
        Info->Features |= PS4GPU_UMD_FEATURE_GS_SO;
    if (Context->WddmDma.Enabled && Context->Hw.Gfx3d.SoStatsProbePassed)
        Info->Features |= PS4GPU_UMD_FEATURE_SO_STATS;
    if (Context->WddmDma.Enabled && Context->Hw.Gfx3d.TessProbePassed)
        Info->Features |= PS4GPU_UMD_FEATURE_TESS;
    if (Context->WddmDma.Enabled && Context->Hw.Gfx3d.TessGsProbePassed)
        Info->Features |= PS4GPU_UMD_FEATURE_TESS_GS;
    if (Context->Hw.Gfx3d.MsaaResolveProbePassed && Context->Hw.Gfx3d.MsaaFormatsProbePassed)
        Info->Features |= PS4GPU_UMD_FEATURE_MSAA_FORMATS;
    if (Context->Hw.Gfx3d.MsaaResolveProbePassed && Context->Hw.Gfx3d.MsaaOpaqueFormatsProbePassed)
        Info->Features |= PS4GPU_UMD_FEATURE_MSAA_OPAQUE_FORMATS;
    if (Context->WddmDma.Enabled && Context->Hw.Gfx3d.MsaaDepthProbePassed)
        Info->Features |= PS4GPU_UMD_FEATURE_MSAA_D24S8;
    if (Context->WddmDma.Enabled && Context->Hw.Gfx3d.ExperimentalPsUavsEnabled)
        Info->Features |= PS4GPU_UMD_FEATURE_PS_UAVS;
    if (Context->WddmDma.Enabled && Context->Hw.Gfx3d.MsaaTargetsEnabled)
        Info->Features |= PS4GPU_UMD_FEATURE_MSAA_TARGETS;
    if (Context->Hw.Gfx3d.FeatureLevel11TestEnabled)
        Info->Features |= PS4GPU_UMD_FEATURE_FL11_TEST;
}

ULONG
SoftGpuPlatformDmaBufferPrivateDataSize(VOID)
{
    return sizeof(PS4_WDDM_DMA_VIEW);
}

ULONG
SoftGpuPlatformDmaBufferSegmentSet(VOID)
{
    return 0;
}

VOID
SoftGpuPlatformInitializeTiming(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PPS4GPU_CONTEXT Context;
    LARGE_INTEGER Start, End, Frequency;
    ULONGLONG PeriodUs;

    if (Device == NULL)
        return;

    InterlockedExchange(&Device->ScanoutVBlankAvailable, 0);
    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Context == NULL || !Context->Dce8.Initialized)
        return;
    if (!Ps4IhHasDeliveredVblankIrqs(Context->Dce8.Ih))
    {
        Ps4GpuLog(Ps4GpuLogTrace,
                  "PS4GPU: VBlank IRQ cadence unavailable; using timer fallback\n");
        return;
    }

    if (!Ps4Dce8WaitForVBlank(&Context->Dce8, PS4GPU_VBLANK_TIMEOUT_MS))
        return;

    Start = KeQueryPerformanceCounter(&Frequency);
    if (!Ps4Dce8WaitForVBlank(&Context->Dce8, PS4GPU_VBLANK_TIMEOUT_MS))
        return;
    End = KeQueryPerformanceCounter(NULL);

    if (Frequency.QuadPart <= 0 || End.QuadPart <= Start.QuadPart)
        return;

    PeriodUs = ((ULONGLONG)(End.QuadPart - Start.QuadPart) * 1000000ULL) /
               (ULONGLONG)Frequency.QuadPart;
    if (PeriodUs >= PS4GPU_VBLANK_MIN_PERIOD_US &&
        PeriodUs <= PS4GPU_VBLANK_MAX_PERIOD_US)
    {
        InterlockedExchange(&Device->ScanoutVBlankAvailable, 1);
        Ps4GpuLog(Ps4GpuLogProbe, "PS4GPU: hardware VBlank cadence verified (%I64u us)\n", PeriodUs);
    }
    else
    {
        Ps4GpuLog(Ps4GpuLogError, "PS4GPU: VBlank period out of bounds (%I64u us), using timer fallback\n", PeriodUs);
    }
}

BOOLEAN
SoftGpuPlatformWaitForVerticalBlank(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PPS4GPU_CONTEXT Context;

    if (Device == NULL || Device->PlatformContext == NULL)
        return FALSE;

    if (InterlockedCompareExchange(&Device->ScanoutVBlankAvailable, 0, 0) == 0)
        return FALSE;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (!Context->Dce8.Initialized || !Context->Dce8.DisplayPoweredOn)
        return FALSE;

    return Ps4Dce8WaitForVBlank(&Context->Dce8, PS4GPU_VBLANK_TIMEOUT_MS);
}

typedef struct _PS4GPU_VSYNC_NOTIFICATION
{
    PSOFTGPU_DEVICE Device;
    PHYSICAL_ADDRESS Scanout;
} PS4GPU_VSYNC_NOTIFICATION;

static BOOLEAN NTAPI
Ps4GpuPublishVsync(
    _In_ PVOID SynchronizeContext)
{
    const PS4GPU_VSYNC_NOTIFICATION *Pulse = SynchronizeContext;
    const DXGK_INTERFACE *Interface = &Pulse->Device->DxgkInterface;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA NotifyData = {0};

    NotifyData.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC;
    NotifyData.CrtcVsync.VidPnTargetId = SOFTGPU_CHILD_UID;
    NotifyData.CrtcVsync.PhysicalAddress = Pulse->Scanout;
    Interface->DxgkCbNotifyInterrupt(Interface->DeviceHandle, &NotifyData);
    return TRUE;
}

VOID
SoftGpuPlatformNotifyVsync(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ BOOLEAN Hardware)
{
    PPS4GPU_CONTEXT Context;
    const DXGK_INTERFACE *Interface = &Device->DxgkInterface;
    PS4GPU_VSYNC_NOTIFICATION Pulse;
    ULONGLONG Now, Qpc;
    BOOLEAN CanDeliver;
    BOOLEAN Published = FALSE, SourceChanged = FALSE;
    KIRQL OldIrql;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;

    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);

    KeAcquireSpinLock(&Device->FenceLock, &OldIrql);
    Context = Device->PlatformContext;
    if (Context == NULL || Device->Stopped)
        goto Unlock;

    CanDeliver = SoftGpuVsyncCanDeliverNotification(
        InterlockedCompareExchange(&Device->VsyncPhaseEnabled, 0, 0) != 0,
        InterlockedCompareExchange(&Device->VsyncEnabled, 0, 0) != 0,
        Interface->DxgkCbNotifyInterrupt != NULL,
        Interface->DxgkCbQueueDpc != NULL);
    if (!Hardware && !CanDeliver)
        goto Unlock;

    Now = KeQueryInterruptTimePrecise(&Qpc);
    if (SoftGpuVsyncPreparePulse(Hardware, CanDeliver, Now,
                                &Context->LastHardwareVsync, Context->LastTimerVsync))
    {
        Pulse.Device = Device;
        Pulse.Scanout = Ps4Dce8GetScanoutAddress(&Context->Dce8, Context->ScanoutPhys);
        if (Interface->DxgkCbSynchronizeExecution != NULL)
            Status = Interface->DxgkCbSynchronizeExecution(Interface->DeviceHandle,
                         Ps4GpuPublishVsync, &Pulse, 0, &Published);
        if (Status == STATUS_UNSUCCESSFUL)
            Published = Ps4GpuPublishVsync(&Pulse);

        if (Published)
        {
            SourceChanged = Hardware != Context->VsyncOnHardware ||
                            (!Hardware && Context->LastTimerVsync == 0);
            Context->VsyncOnHardware = Hardware;
            if (Hardware)
                Context->LastHardwareVsync = Now;
            else
                Context->LastTimerVsync = Now;
        }
    }

Unlock:
    KeReleaseSpinLock(&Device->FenceLock, OldIrql);

    if (Published && !Hardware)
        Interface->DxgkCbQueueDpc(Interface->DeviceHandle);
    if (SourceChanged)
        Ps4GpuLog(Ps4GpuLogBoot, "PS4GPU: WDDM VSync source=%s\n", Hardware ? "DCE8 IRQ" : "timer fallback");
}

NTSTATUS
SoftGpuPlatformQueryScanLine(
    _In_ PSOFTGPU_DEVICE Device,
    _Inout_ PDXGKARG_GETSCANLINE GetScanLine)
{
    PPS4GPU_CONTEXT Context;
    ULONGLONG LastHardwareVsync;
    ULONGLONG Now;
    ULONG ScanLine = 0;
    BOOLEAN InVBlank = FALSE;
    NTSTATUS Status;

    if (Device == NULL || GetScanLine == NULL || GetScanLine->VidPnTargetId != SOFTGPU_CHILD_UID)
        return STATUS_INVALID_PARAMETER;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Context == NULL || !Context->Dce8.Initialized)
        return STATUS_NOT_SUPPORTED;

    Status = Ps4Dce8QueryScanLine(&Context->Dce8, &ScanLine, &InVBlank);
    if (!NT_SUCCESS(Status))
        return Status;

    LastHardwareVsync = (ULONGLONG)InterlockedCompareExchange64(
        (volatile LONG64 *)&Context->LastHardwareVsync, 0, 0);
    Now = KeQueryInterruptTimePrecise(NULL);
    if (Context->VsyncOnHardware &&
        SoftGpuVsyncInPublishedBlank(LastHardwareVsync, Now))
    {
        ScanLine = 0;
        InVBlank = TRUE;
    }

    GetScanLine->InVerticalBlank = InVBlank;
    GetScanLine->ScanLine = ScanLine;
    return STATUS_SUCCESS;
}

NTSTATUS
SoftGpuPlatformQueryDescriptor(
    _In_ PSOFTGPU_DEVICE Device,
    _Inout_ PDXGK_DEVICE_DESCRIPTOR DeviceDescriptor)
{
    PPS4GPU_CONTEXT Context;
    UCHAR EdidBuf[PS4_HDMI_MAX_EDID_SIZE];
    ULONG EdidLen = 0;
    ULONG CopyLen;
    NTSTATUS Status;

    if (Device == NULL || DeviceDescriptor == NULL)
        return STATUS_INVALID_PARAMETER;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Context == NULL)
        return STATUS_MONITOR_NO_DESCRIPTOR;

    Status = Ps4HdmiGetEdid(&Context->Hdmi, EdidBuf, sizeof(EdidBuf), &EdidLen);
    if (!NT_SUCCESS(Status) || EdidLen == 0)
        return STATUS_MONITOR_NO_DESCRIPTOR;

    if (DeviceDescriptor->DescriptorOffset >= EdidLen)
        return STATUS_MONITOR_NO_MORE_DESCRIPTOR_DATA;

    if (DeviceDescriptor->DescriptorBuffer == NULL)
        return STATUS_INVALID_PARAMETER;

    CopyLen = min(DeviceDescriptor->DescriptorLength,
                  EdidLen - DeviceDescriptor->DescriptorOffset);
    RtlCopyMemory(DeviceDescriptor->DescriptorBuffer,
                  EdidBuf + DeviceDescriptor->DescriptorOffset,
                  CopyLen);
    DeviceDescriptor->DescriptorLength = CopyLen;
    return STATUS_SUCCESS;
}

/*
 * Experiment: map the WDDM RAM segment cached, so that the CPU reads surfaces in it fast. The
 * type holds for the whole segment, because no page may have two of them. The GPU snoops the
 * segment unless UnsnoopedSlab is set, which needs a write-combined one. The display controller
 * does not snoop, but it only scans out copies in VRAM.
 */
MEMORY_CACHING_TYPE
SoftGpuPlatformSegmentCacheType(VOID)
{
    ULONG Value = 0;
    MEMORY_CACHING_TYPE CacheType;

    PAGED_CODE();

    CacheType = NT_SUCCESS(Ps4GpuReadParameterDword(L"WddmCachedRam", &Value)) && Value == 1 ?
                MmCached : MmWriteCombined;
    if (Value != 0)
        Ps4GpuLog(Ps4GpuLogBoot, "ps4gpu: WddmCachedRam=%lu: the CPU maps the RAM segment %s\n",
                  Value, CacheType == MmCached ? "cached" : "write-combined");
    return CacheType;
}

NTSTATUS
SoftGpuPlatformSetDisplayPower(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ BOOLEAN On)
{
    PPS4GPU_CONTEXT Context;
    NTSTATUS Status;

    if (Device == NULL || Device->PlatformContext == NULL)
        return STATUS_DEVICE_NOT_READY;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (!Context->Dce8.Initialized)
        return STATUS_DEVICE_NOT_READY;

    Ps4GpuLog(Ps4GpuLogTrace, "PS4GPU: SetDisplayPower(On=%u)\n", On ? 1U : 0U);

    if (!On)
    {
        Status = Ps4Dce8SetPower(&Context->Dce8, FALSE);
        return Status;
    }

    Status = Ps4Dce8SetPower(&Context->Dce8, TRUE);
    if (NT_SUCCESS(Status))
    {
        Ps4Dce8FlushHdp(&Context->Dce8);
    }

    return Status;
}

#if defined(SOFTGPU_PLATFORM_ADAPTER_POWER)
NTSTATUS
SoftGpuPlatformSetAdapterPower(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ BOOLEAN On)
{
    PPS4GPU_CONTEXT Context;
    NTSTATUS Status;

    if (Device == NULL || Device->PlatformContext == NULL)
        return STATUS_DEVICE_NOT_READY;
    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (On)
    {
        Status = Ps4WddmDmaResumeAfterPower(&Context->WddmDma);
        if (NT_SUCCESS(Status) && Context->Dce8.Initialized)
        {
            Status = Ps4Dce8SetPower(&Context->Dce8, TRUE);
            if (NT_SUCCESS(Status))
                Ps4Dce8FlushHdp(&Context->Dce8);
        }
        return Status;
    }

    Status = Ps4WddmDmaQuiesceForWarmRestart(
        &Context->WddmDma, &Context->Hw.Gfx, &Context->Hw.Sdma);
    if (NT_SUCCESS(Status) && Context->Dce8.Initialized)
        Status = Ps4Dce8SetPower(&Context->Dce8, FALSE);
    return Status;
}
#endif

#if defined(SOFTGPU_PLATFORM_NOTIFY_ACPI)
NTSTATUS
SoftGpuPlatformNotifyAcpiEvent(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ DXGK_EVENT_TYPE EventType,
    _In_ ULONG Event,
    _In_opt_ PVOID Argument,
    _Out_ PULONG AcpiFlags)
{
    UNREFERENCED_PARAMETER(Argument);
    *AcpiFlags = 0;
    if (Device == NULL || Device->Magic != SOFTGPU_DEVICE_MAGIC)
        return STATUS_INVALID_PARAMETER;

    if (EventType == DxgkAcpiEvent &&
        (Event == ACPI_NOTIFY_DEVICE_HOTPLUG ||
         Event == ACPI_NOTIFY_CYCLE_DISPLAY_HOTKEY ||
         Event == ACPI_NOTIFY_NEXT_DISPLAY_HOTKEY ||
         Event == ACPI_NOTIFY_PREV_DISPLAY_HOTKEY))
    {
        *AcpiFlags = DXGK_ACPI_POLL_DISPLAY_CHILDREN |
                     DXGK_ACPI_CHANGE_DISPLAY_TOPOLOGY;
    }
    return STATUS_SUCCESS;
}
#endif

static NTSTATUS
Ps4GpuCloseLiveUvd(PPS4GPU_CONTEXT Context)
{
    return Ps4GpuStopAndReleaseUvdProbe(Context, FALSE);
}

static NTSTATUS
Ps4GpuStartLiveUvd(PPS4GPU_CONTEXT Context, ULONG CpuSignature,
                   const PS4GPU_ESCAPE_UVD_H264_SESSION *Request,
                   PVOID Device, HANDLE Process, PULONG SlotOut)
{
    PS4_UVD_BOOT_BUFFERS *Buffers = &Context->UvdBoot;
    PS4_UVD_SESSION_COMMAND Scratch;
    PS4_UVD_H264_WORKSPACE *Workspace;
    ULONG Slot;
    NTSTATUS Status = Ps4GpuRequireUvdCrashPolicy();
    const BOOLEAN StartedBoot = Buffers->Gmc == NULL;

    Buffers->FirmwareLegalConsent = Context->VideoFirmwareLegalConsent;
    Buffers->Interrupts = &Context->Hw.Ih;
    if (Status == STATUS_SUCCESS && Buffers->Gmc == NULL)
    {
        Status = Ps4UvdPrepareLiverpoolBootBuffers(Context->PciVendorId, CpuSignature, &Context->Hw.Gmc,
                                                  TRUE, Buffers);
        if (Status == STATUS_SUCCESS)
            Status = Ps4UvdStartLiverpool(Context->PciVendorId, CpuSignature,
                                         Context->Hw.Gfx.Config.GbAddrConfig, Buffers);
    }
    Slot = Ps4GpuFindFreeUvdSlot(Context);
    if (Slot == PS4_HW_MAX_UVD_RESERVATIONS)
    {
        for (ULONG Index = 0; Index < PS4_HW_MAX_UVD_RESERVATIONS; ++Index)
        {
            PS4_UVD_H264_WORKSPACE *Candidate = Ps4GpuUvdWorkspace(Context, Index);
            if (*Ps4GpuUvdOwnerDevice(Context, Index) == NULL &&
                Candidate->Owner == Buffers &&
                Candidate->Session.State == Ps4UvdH264SessionClosed &&
                Candidate->Session.Description.CodedWidth == Request->CodedWidth &&
                Candidate->Session.Description.CodedHeight == Request->CodedHeight &&
                Candidate->MaxSliceBytes >= Request->MaxBitstreamBytes)
            {
                Slot = Index;
                break;
            }
        }
    }
    if (Status == STATUS_SUCCESS && Slot == PS4_HW_MAX_UVD_RESERVATIONS)
        Status = STATUS_INSUFFICIENT_RESOURCES;
    if (Status == STATUS_SUCCESS)
    {
        Workspace = Ps4GpuUvdWorkspace(Context, Slot);
        Buffers->Workspace = NULL;
        if (Workspace->Owner == NULL)
            Status = Ps4UvdPrepareLiverpoolH264Workspace(Buffers, Request->Session, Request->CodedWidth,
                                                        Request->CodedHeight, Request->MaxBitstreamBytes,
                                                        Workspace);
        else
        {
            Workspace->Session.Description.Handle = Request->Session;
            Buffers->Workspace = Workspace;
        }
    }
    if (Status == STATUS_SUCCESS)
        Status = Ps4UvdCommandLiverpoolH264Workspace(Context->PciVendorId, CpuSignature, Buffers,
                                                   Ps4UvdSessionCreate, &Scratch);
    if (Status == STATUS_SUCCESS)
    {
        *Ps4GpuUvdOwnerDevice(Context, Slot) = Device;
        *Ps4GpuUvdOwnerProcess(Context, Slot) = Process;
        Buffers->Workspace = NULL;
        *SlotOut = Slot;
    }
    else
    {
        if (StartedBoot || Buffers->DmaState == Ps4UvdDmaDrainRequired ||
            Buffers->DmaState == Ps4UvdDmaStopUnproven)
            (VOID)Ps4GpuCloseLiveUvd(Context);
        else
            Buffers->Workspace = NULL;
    }
    return Status;
}

static NTSTATUS
Ps4GpuDispatchLiveUvd(PPS4GPU_CONTEXT Context, const DXGKARG_ESCAPE *Escape, HANDLE Process)
{
    PS4GPU_ESCAPE_HEADER *Header = Escape->pPrivateDriverData;
    PS4GPU_ESCAPE_UVD_H264_SESSION *Session = Escape->pPrivateDriverData;
    const BOOLEAN Frame = Header->Op == PS4GPU_ESCAPE_OP_UVD_H264_FRAME;
    const BOOLEAN Reserve = Header->Op == PS4GPU_ESCAPE_OP_UVD_H264_RESERVE;
    const ULONG Size = Frame ? sizeof(PS4GPU_ESCAPE_UVD_H264_FRAME) : sizeof(*Session);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Escape->hDevice)
        return STATUS_INVALID_DEVICE_STATE;
    if (Escape->PrivateDriverDataSize != Size || Header->Size != Size ||
        Header->AbiVersion != PS4GPU_ESCAPE_ABI_VERSION || Header->Reserved != 0)
        return STATUS_INVALID_PARAMETER;
    if (Frame && !Escape->Flags.HardwareAccess)
        return STATUS_INVALID_PARAMETER;

    int CpuId[4];
    __cpuid(CpuId, 1);
    const PS4_HW_UVD_EXECUTION Execution = {.Owner = &Context->UvdBoot, .CpuSignature = (ULONG)CpuId[0]};
    KeWaitForSingleObject(&Context->UvdLock, Executive, KernelMode, FALSE, NULL);
    ULONG Slot = Frame ? Ps4GpuFindUvdSlot(Context,
            ((const PS4GPU_ESCAPE_UVD_H264_FRAME *)Escape->pPrivateDriverData)->Frame.Session) :
            (Reserve ? PS4_HW_MAX_UVD_RESERVATIONS : Ps4GpuFindUvdSlot(Context, Session->Session));
    NTSTATUS Status = STATUS_SUCCESS;
    const BOOLEAN Owns = Slot < PS4_HW_MAX_UVD_RESERVATIONS &&
        *Ps4GpuUvdOwnerDevice(Context, Slot) == Escape->hDevice &&
        *Ps4GpuUvdOwnerProcess(Context, Slot) == Process;
    if (!Context->UvdEnabled)
        Header->Status = STATUS_NOT_SUPPORTED;
    else if (!Reserve && !Owns)
        Header->Status = STATUS_ACCESS_DENIED;
    else if (Reserve && !Ps4UvdVideoCodedDimensionsSupported(Session->CodedWidth, Session->CodedHeight))
        Header->Status = STATUS_NOT_SUPPORTED;
    else if (Reserve && Ps4GpuUvdActiveSessions(Context) >= PS4_HW_MAX_UVD_RESERVATIONS)
        Header->Status = STATUS_INSUFFICIENT_RESOURCES;
    else
    {
        if (Frame)
            Context->UvdBoot.Workspace = Ps4GpuUvdWorkspace(Context, Slot);
        Status = Ps4HwHandleEscape(&Context->Hw, Frame ? &Execution : NULL,
                                   Escape->hDevice, Process, 0, 0, 0, 0, Header, Size);
        if (Status == STATUS_SUCCESS && Header->Status == STATUS_SUCCESS && Reserve)
        {
            Header->Status = Ps4GpuStartLiveUvd(Context, (ULONG)CpuId[0], Session,
                                                Escape->hDevice, Process, &Slot);
            if (Header->Status != STATUS_SUCCESS)
            {
                PS4GPU_ESCAPE_UVD_H264_SESSION Release = {
                    .Header = {.Magic = PS4GPU_ESCAPE_MAGIC, .Op = PS4GPU_ESCAPE_OP_UVD_H264_RELEASE,
                               .Size = sizeof(Release), .AbiVersion = PS4GPU_ESCAPE_ABI_VERSION},
                    .Session = Session->Session
                };
                const NTSTATUS ReleaseStatus = Ps4HwHandleEscape(&Context->Hw, NULL, Escape->hDevice, Process,
                                                                 0, 0, 0, 0, &Release, sizeof(Release));
                if (ReleaseStatus != STATUS_SUCCESS || Release.Header.Status != STATUS_SUCCESS)
                    Ps4GpuLog(Ps4GpuLogError, "PS4GPU: UVD failed reservation rollback: %08lx/%08lx\n",
                              (ULONG)ReleaseStatus, (ULONG)Release.Header.Status);
                Session->Session = 0;
            }
        }
        else if (Status == STATUS_SUCCESS && Header->Status == STATUS_SUCCESS && !Frame)
        {
            if (Ps4GpuUvdActiveSessions(Context) == 1)
            {
                NTSTATUS CloseStatus = Ps4GpuCloseLiveUvd(Context);
                if (!NT_SUCCESS(CloseStatus))
                {
                    Header->Status = CloseStatus;
                    Status = CloseStatus;
                }
            }
            else
            {
                PS4_UVD_SESSION_COMMAND Scratch;
                Context->UvdBoot.Workspace = Ps4GpuUvdWorkspace(Context, Slot);
                Header->Status = Ps4UvdCommandLiverpoolH264Workspace(Context->PciVendorId,
                    (ULONG)CpuId[0], &Context->UvdBoot, Ps4UvdSessionDestroy, &Scratch);
                Context->UvdBoot.Workspace = NULL;
                if (Header->Status == STATUS_SUCCESS)
                {
                    *Ps4GpuUvdOwnerDevice(Context, Slot) = NULL;
                    *Ps4GpuUvdOwnerProcess(Context, Slot) = NULL;
                }
                else
                {
                    NTSTATUS CloseStatus = Ps4GpuCloseLiveUvd(Context);
                    if (!NT_SUCCESS(CloseStatus))
                        Status = CloseStatus;
                }
            }
        }
        else if (Frame && Owns && Context->UvdBoot.DmaState == Ps4UvdDmaDrainRequired)
        {
            NTSTATUS CloseStatus = Ps4GpuCloseLiveUvd(Context);
            if (!NT_SUCCESS(CloseStatus))
            {
                Header->Status = CloseStatus;
                Status = CloseStatus;
            }
        }
        else if (Frame && Status == STATUS_SUCCESS && Header->Status == STATUS_NOT_SUPPORTED)
            Header->Status = STATUS_DEVICE_NOT_READY;
        if (Frame && Context->UvdBoot.DmaState == Ps4UvdDmaArmed)
            Context->UvdBoot.Workspace = NULL;
    }
    KeReleaseMutex(&Context->UvdLock, FALSE);
    return Status;
}

NTSTATUS
SoftGpuPlatformEscape(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ CONST DXGKARG_ESCAPE *Escape)
{
    PSOFTGPU_KMD_DEVICE KmdDevice;
    PPS4GPU_CONTEXT Context;
    const PS4GPU_ESCAPE_HEADER *Hdr;
    ULONG DisplayCaps;
    ULONG ScreenWidth;
    ULONG ScreenHeight;
    ULONG ScreenPitch;

    if (Device == NULL || Escape == NULL ||
        Escape->hContext != NULL ||
        Escape->pPrivateDriverData == NULL ||
        Escape->PrivateDriverDataSize < sizeof(PS4GPU_ESCAPE_HEADER) ||
        Escape->Flags.DriverKnownEscape)
    {
        return STATUS_NOT_SUPPORTED;
    }

    Hdr = (const PS4GPU_ESCAPE_HEADER *)Escape->pPrivateDriverData;
    if (Hdr->Magic != PS4GPU_ESCAPE_MAGIC)
        return STATUS_NOT_SUPPORTED;

    if (Escape->hDevice != NULL)
    {
        KmdDevice = (PSOFTGPU_KMD_DEVICE)Escape->hDevice;
        if (KmdDevice->Magic != SOFTGPU_KMD_DEVICE_MAGIC ||
            KmdDevice->Adapter != Device)
        {
            return STATUS_INVALID_PARAMETER;
        }
    }

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Context == NULL)
        return STATUS_DEVICE_NOT_READY;

    if (Hdr->Op == PS4GPU_ESCAPE_OP_QUERY_WDDM_STATE)
    {
        PPS4GPU_ESCAPE_QUERY_WDDM_STATE Output =
            (PPS4GPU_ESCAPE_QUERY_WDDM_STATE)Escape->pPrivateDriverData;
        PS4GPU_ESCAPE_QUERY_WDDM_STATE State;
        PS4_IH_VM_FAULT Fault;
        const SIZE_T MinimumSize =
            FIELD_OFFSET(PS4GPU_ESCAPE_QUERY_WDDM_STATE, TdrResets) +
            sizeof(State.TdrResets);

        if (Escape->PrivateDriverDataSize < MinimumSize ||
            Hdr->Size != Escape->PrivateDriverDataSize ||
            Hdr->AbiVersion != PS4GPU_ESCAPE_ABI_VERSION ||
            Hdr->Reserved != 0)
        {
            return STATUS_INVALID_PARAMETER;
        }

        RtlZeroMemory(&State, sizeof(State));
        Ps4WddmDmaQueryState(&Context->WddmDma, &State);
        if (Context->StartupDmaQuarantined)
            State.StateFlags |= PS4GPU_WDDM_STATE_QUARANTINED;
        if (InterlockedCompareExchange(&Ps4WarmDmaSealed, 0, 0) != 0)
            State.StateFlags |= PS4GPU_WDDM_STATE_WARM_DMA_SEALED;
        if (!Ps4GpuWarmRestartReady(Context))
            State.StateFlags |= PS4GPU_WDDM_STATE_WARM_RESTART_BLOCKED;
        if (Context->Hw.Ih.Initialized)
        {
            Ps4IhGetVmFault(&Context->Hw.Ih, &Fault);
            State.LastVmFaultAddress = Fault.Address;
            State.LastVmFaultStatus = Fault.Status;
            State.LastVmFaultClient = Fault.Client;
            State.VmFaultCount = Fault.Count;
            State.IhOverflowCount = Fault.OverflowCount;
        }
        State.Header.Magic = PS4GPU_ESCAPE_MAGIC;
        State.Header.Op = PS4GPU_ESCAPE_OP_QUERY_WDDM_STATE;
        State.Header.Size = (ULONG)Escape->PrivateDriverDataSize;
        State.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
        State.Header.Status = STATUS_SUCCESS;
        State.Header.Reserved = 0;
        RtlCopyMemory(Output, &State,
                      min(sizeof(State), Escape->PrivateDriverDataSize));
        return STATUS_SUCCESS;
    }

    if (Hdr->Op == PS4GPU_ESCAPE_OP_QUERY_WDDM_TIMES)
    {
        PPS4GPU_ESCAPE_QUERY_WDDM_TIMES Output =
            (PPS4GPU_ESCAPE_QUERY_WDDM_TIMES)Escape->pPrivateDriverData;
        PS4GPU_ESCAPE_QUERY_WDDM_TIMES Times = {0};

        if (Escape->PrivateDriverDataSize != sizeof(*Output) ||
            Hdr->Size != sizeof(*Output) ||
            Hdr->AbiVersion != PS4GPU_ESCAPE_ABI_VERSION ||
            Hdr->Reserved != 0)
        {
            return STATUS_INVALID_PARAMETER;
        }

        Times.Header.Magic = PS4GPU_ESCAPE_MAGIC;
        Times.Header.Op = PS4GPU_ESCAPE_OP_QUERY_WDDM_TIMES;
        Times.Header.Size = sizeof(Times);
        Times.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
        Times.Header.Status = Ps4WddmDmaQueryTimes(&Context->WddmDma, &Times);
        *Output = Times;
        return STATUS_SUCCESS;
    }

    if (Hdr->Op == PS4GPU_ESCAPE_OP_QUERY_WDDM_COUNTS)
    {
        PPS4GPU_ESCAPE_QUERY_WDDM_COUNTS Output =
            (PPS4GPU_ESCAPE_QUERY_WDDM_COUNTS)Escape->pPrivateDriverData;
        PS4GPU_ESCAPE_QUERY_WDDM_COUNTS Counts = {0};

        if (Escape->PrivateDriverDataSize != sizeof(*Output) ||
            Hdr->Size != sizeof(*Output) ||
            Hdr->AbiVersion != PS4GPU_ESCAPE_ABI_VERSION ||
            Hdr->Reserved != 0)
        {
            return STATUS_INVALID_PARAMETER;
        }

        Counts.Header.Magic = PS4GPU_ESCAPE_MAGIC;
        Counts.Header.Op = PS4GPU_ESCAPE_OP_QUERY_WDDM_COUNTS;
        Counts.Header.Size = sizeof(Counts);
        Counts.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
        Counts.Header.Status = Ps4WddmDmaQueryCounts(&Context->WddmDma, &Counts);
        *Output = Counts;
        return STATUS_SUCCESS;
    }

    if (Hdr->Op == PS4GPU_ESCAPE_OP_QUERY_VIDEO_CAPS)
    {
        PPS4GPU_ESCAPE_QUERY_VIDEO_CAPS Output =
            (PPS4GPU_ESCAPE_QUERY_VIDEO_CAPS)Escape->pPrivateDriverData;
        PS4GPU_ESCAPE_QUERY_VIDEO_CAPS Caps = {0};
        PS4_UVD_H264_LAYOUT Layout = {0};

        if (Escape->PrivateDriverDataSize != sizeof(*Output) ||
            Hdr->Size != sizeof(*Output) ||
            Hdr->AbiVersion != PS4GPU_ESCAPE_ABI_VERSION ||
            Hdr->Reserved != 0)
        {
            return STATUS_INVALID_PARAMETER;
        }
        KeWaitForSingleObject(&Context->UvdLock, Executive, KernelMode, FALSE, NULL);
        Caps.Header.Magic = PS4GPU_ESCAPE_MAGIC;
        Caps.Header.Op = PS4GPU_ESCAPE_OP_QUERY_VIDEO_CAPS;
        Caps.Header.Size = sizeof(Caps);
        Caps.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
        Caps.Header.Status = STATUS_SUCCESS;
        Caps.DmaState = Context->UvdBoot.DmaState;
        Caps.FirmwareVersion = PS4_UVD_LIVERPOOL_UCODE_VER;
        Caps.MaxActiveSessions = PS4_HW_MAX_UVD_RESERVATIONS;
        Caps.ActiveSessions = Ps4GpuUvdActiveSessions(Context);
        Caps.StateFlags = PS4GPU_VIDEO_STATE_FIRMWARE_PINNED;
        if (Context->VideoFirmwareLegalConsent)
            Caps.StateFlags |= PS4GPU_VIDEO_STATE_LEGAL_CONSENT;
        if (Context->UvdHardwareQualified)
            Caps.StateFlags |= PS4GPU_VIDEO_STATE_HARDWARE_QUALIFIED;
        if (Context->UvdEnabled)
        {
            Caps.CodecCaps = PS4GPU_VIDEO_CODEC_H264;
            Caps.FormatCaps = PS4GPU_VIDEO_FORMAT_NV12;
            Caps.MaxWidth = PS4_UVD_H264_HD_WIDTH;
            Caps.MaxHeight = PS4_UVD_H264_HD_CODED_HEIGHT;
            Caps.StateFlags |= PS4GPU_VIDEO_STATE_ENABLED |
                               PS4GPU_VIDEO_STATE_EXPERIMENTAL |
                               PS4GPU_VIDEO_STATE_HARDWARE_ACTIVE;
            Caps.MaxBitstreamBytes = PS4_UVD_H264_MAX_TRANSFER_BYTES;
            if (NT_SUCCESS(Ps4UvdGetLiverpoolH264Layout(Caps.MaxWidth, Caps.MaxHeight,
                                                        Caps.MaxBitstreamBytes, &Layout)))
                Caps.DpbBytes1080p = Layout.DpbBytes;
        }
        if (Context->UvdBoot.DmaState == Ps4UvdDmaDrainRequired ||
            Context->UvdBoot.DmaState == Ps4UvdDmaStopUnproven)
        {
            Caps.StateFlags |= PS4GPU_VIDEO_STATE_DMA_UNPROVEN |
                                PS4GPU_VIDEO_STATE_RECOVERY_REQUIRED;
        }
        /* No encoder in this driver: the Encode* fields stay zero. */
        RtlCopyMemory(Output, &Caps, sizeof(Caps));
        KeReleaseMutex(&Context->UvdLock, FALSE);
        return STATUS_SUCCESS;
    }

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
    if (Hdr->Op == PS4GPU_ESCAPE_OP_ARM_PREEMPT_PROBE)
    {
        PS4GPU_ESCAPE_HEADER *Header =
            (PS4GPU_ESCAPE_HEADER *)Escape->pPrivateDriverData;
        NTSTATUS Status;

        if (Escape->PrivateDriverDataSize != sizeof(*Header) ||
            Hdr->Size != sizeof(*Header) ||
            Hdr->AbiVersion != PS4GPU_ESCAPE_ABI_VERSION ||
            Hdr->Reserved != 0)
        {
            return STATUS_INVALID_PARAMETER;
        }
        Status = Ps4WddmDmaArmPreemptionProbe(&Context->WddmDma);
        Header->Status = Status;
        return Status;
    }
#endif

    if (Context->StartupDmaQuarantined ||
        InterlockedCompareExchange(&Ps4WarmDmaSealed, 0, 0) != 0)
        return STATUS_DEVICE_NOT_READY;

    if (Hdr->Op == PS4GPU_ESCAPE_OP_UVD_H264_RESERVE || Hdr->Op == PS4GPU_ESCAPE_OP_UVD_H264_RELEASE ||
        Hdr->Op == PS4GPU_ESCAPE_OP_UVD_H264_FRAME)
    {
        /* Preserve the existing diagnostic reservation ABI with the feature off. */
        if (Context->UvdEnabled)
            return Ps4GpuDispatchLiveUvd(Context, Escape, PsGetCurrentProcessId());
    }

    DisplayCaps = 0;
    if (Context->UvdEnabled)
        DisplayCaps |= PS4GPU_CAP_UVD_H264;
    if (Context->Dce8.Initialized)
        DisplayCaps |= PS4GPU_CAP_DCE8_DISPLAY;
    if (Context->Hdmi.BridgeReady)
        DisplayCaps |= PS4GPU_CAP_HDMI_BRIDGE;
    if (Context->CursorReady)
        DisplayCaps |= PS4GPU_CAP_HW_CURSOR;

    ScreenWidth = Device->Width ? Device->Width : Context->Dce8.ActiveWidth;
    ScreenHeight = Device->Height ? Device->Height : Context->Dce8.ActiveHeight;
    ScreenPitch = Device->ScanoutPitch ? Device->ScanoutPitch : Context->Dce8.ActivePitchBytes;

    if (Hdr->Op == PS4GPU_ESCAPE_OP_PRESENT_BO)
    {
        NTSTATUS Status;

        if (!ExAcquireRundownProtection(&Device->ScanoutRundown))
            return STATUS_DELETE_PENDING;
        Status = KeWaitForSingleObject(&Device->ScanoutMutex,
                                       Executive, KernelMode, FALSE, NULL);
        if (NT_SUCCESS(Status))
        {
            if (InterlockedCompareExchange(&Device->Stopped, 0, 0) != 0)
                Status = STATUS_DELETE_PENDING;
            else
                Status = Ps4HwHandleEscape(&Context->Hw,
                                           NULL,
                                           Escape->hDevice,
                                           PsGetCurrentProcessId(),
                                           DisplayCaps,
                                           ScreenWidth,
                                           ScreenHeight,
                                           ScreenPitch,
                                           Escape->pPrivateDriverData,
                                           Escape->PrivateDriverDataSize);
            KeReleaseMutex(&Device->ScanoutMutex, FALSE);
        }
        ExReleaseRundownProtection(&Device->ScanoutRundown);
        return Status;
    }

    return Ps4HwHandleEscape(&Context->Hw,
                             NULL,
                             Escape->hDevice,
                             PsGetCurrentProcessId(),
                             DisplayCaps,
                             ScreenWidth,
                             ScreenHeight,
                             ScreenPitch,
                             Escape->pPrivateDriverData,
                             Escape->PrivateDriverDataSize);
}

#if defined(SOFTGPU_PLATFORM_DEVICE_CONTEXT)
VOID
SoftGpuPlatformDestroyDevice(
    _Inout_ PSOFTGPU_KMD_DEVICE KmdDevice)
{
    PSOFTGPU_DEVICE Device;
    PPS4GPU_CONTEXT Context;

    if (KmdDevice == NULL)
        return;

    Device = KmdDevice->Adapter;
    if (Device == NULL || Device->PlatformContext == NULL)
        return;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Context->Hw.Initialized)
    {
        KeWaitForSingleObject(&Context->UvdLock, Executive, KernelMode, FALSE, NULL);
        Ps4GpuCloseUvdSessions(Context, KmdDevice, PsGetCurrentProcessId());
        Ps4HwCleanupDeviceResources(&Context->Hw, KmdDevice, PsGetCurrentProcessId());
        KeReleaseMutex(&Context->UvdLock, FALSE);
    }
}
#endif

#if defined(SOFTGPU_PLATFORM_HARDWARE_3D)
NTSTATUS
SoftGpuPlatformOpenAllocation(
    _Inout_ struct _SOFTGPU_OPENALLOC *OpenAllocation)
{
    if (OpenAllocation != NULL)
        OpenAllocation->PlatformAllocation = NULL;
    return STATUS_SUCCESS;
}

VOID
SoftGpuPlatformCloseAllocation(
    _Inout_ struct _SOFTGPU_OPENALLOC *OpenAllocation)
{
    if (OpenAllocation != NULL)
        OpenAllocation->PlatformAllocation = NULL;
}

static NTSTATUS
Ps4Validate3dOpenAllocation(
    _In_ PSOFTGPU_KMD_DEVICE KmdDevice,
    _In_ PSOFTGPU_OPENALLOC Open)
{
    if (KmdDevice == NULL ||
        KmdDevice->Magic != SOFTGPU_KMD_DEVICE_MAGIC ||
        KmdDevice->Adapter == NULL ||
        KmdDevice->Adapter->Magic != SOFTGPU_DEVICE_MAGIC ||
        Open == NULL ||
        Open->Magic != SOFTGPU_OPENALLOC_MAGIC ||
        Open->Device != KmdDevice)
    {
        return STATUS_INVALID_HANDLE;
    }

    if (Open->Size == 0 || Open->Size > KmdDevice->Adapter->FrameBufferSize)
        return STATUS_INVALID_BUFFER_SIZE;

    return STATUS_SUCCESS;
}

/* Whether RecordOffset is that of an address in an array of bindings, and of which one. */
static __inline BOOLEAN
Ps4BindingPatchIndex(
    _In_ UINT RecordOffset,
    _In_ UINT FirstAddress,
    _In_ UINT Stride,
    _In_ UINT Count,
    _Out_ UINT *Index)
{
    const UINT Delta = RecordOffset - FirstAddress;

    *Index = Delta / Stride;
    return RecordOffset >= FirstAddress && *Index < Count && Delta % Stride == 0U;
}

static __inline BOOLEAN
Ps4VbPatchIndex(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset,
    _Out_ UINT *Index)
{
    if (Ps4BindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, Vbs[0].Address),
                             sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_MAX_VBS, Index))
        return TRUE;
    if (!Ps4BindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs[0].Address),
                              sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_EXTENDED_VBS, Index))
        return FALSE;
    *Index += PS4_3D_MAX_VBS;
    return *Index < Ps4WddmVbCount(Cmd);
}

static const PS4_3D_RTV_BINDING *
Ps4MrtPatchTarget(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset)
{
    if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
    {
        for (UINT i = 0; i < RTL_NUMBER_OF(Cmd->Mrt.Rtvs); ++i)
            if (RecordOffset == Ps4WddmMrtPatchOffset(Cmd, i))
                return &Ps4WddmMrt(Cmd)->Rtvs[i];
    }
    return NULL;
}

static BOOLEAN
Ps4IsCsCounterPatchSlot(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset)
{
    if (!PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd))
        return FALSE;

    for (UINT i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
        if (RecordOffset == PS4_3D_CS_COUNTER_PATCH_OFFSET(i))
            return (Cmd->CsCounters.Mask & (1UL << i)) != 0;
    return FALSE;
}

static const PS4_3D_SRV_BINDING *
Ps4SeparateSrvPatchTarget(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset)
{
    UINT i;

    if (!PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd))
        return NULL;
    for (i = 0; i < PS4_3D_MAX_VS_SRVS; ++i)
        if (RecordOffset == PS4_3D_VS_SRV_PATCH_OFFSET(i))
            return &Cmd->VsSrvs[i];
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs) + i * sizeof(PS4_3D_SRV_BINDING) +
                            FIELD_OFFSET(PS4_3D_SRV_BINDING, Address))
            return &Cmd->PsSrvs[i];
    return NULL;
}

static BOOLEAN
Ps4IsValid3dPatchSlot(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset,
    _Out_ PBOOLEAN IsWriteTarget,
    _Out_ PBOOLEAN IsDsvSlot)
{
    UINT i;

    *IsWriteTarget = FALSE;
    *IsDsvSlot = FALSE;

    if (RecordOffset >= sizeof(*Cmd))
    {
        const PS4_3D_SRV_BINDING *Srv = Ps4WddmExtSrvPatchTarget(Cmd, RecordOffset);

        *IsWriteTarget = Srv != NULL && (Srv == Ps4WddmScratchRing(Cmd) || Ps4WddmIsExtPsUav(Cmd, Srv));
        return Srv != NULL;
    }

    if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd) &&
        RecordOffset == PS4_3D_DRAW_AUTO_CURSOR_PATCH_OFFSET)
        return TRUE;

    /* Before the other parts of the record, which reject the rest of the union. */
    if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
    {
        if (RecordOffset == PS4_3D_TESS_HS_PATCH_OFFSET(Cmd) || RecordOffset == PS4_3D_TESS_DS_PATCH_OFFSET(Cmd))
            return TRUE;
        if (RecordOffset == PS4_3D_TESS_RING_PATCH_OFFSET(Cmd))
        {
            *IsWriteTarget = TRUE;
            return TRUE;
        }
    }

    if (PS4_WDDM_3D_CMD_HAS_SO(Cmd))
    {
        if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO &&
            (RecordOffset == PS4_3D_SO_BUFFER_PATCH_OFFSET ||
             RecordOffset == PS4_3D_SO_CURSOR_PATCH_OFFSET))
        {
            *IsWriteTarget = TRUE;
            return TRUE;
        }
        for (i = 0; i < 4UL; ++i)
        {
            BOOLEAN Slots = PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) ==
                            PS4_WDDM_3D_CMD_VERSION_SO_SLOTS;
            BOOLEAN GsSo = PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd);
            UINT BufferOffset = Slots ? PS4_3D_SO_SLOTS_BUFFER_PATCH_OFFSET(i) :
                                PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(i);
            UINT CursorOffset = Slots ? PS4_3D_SO_SLOTS_CURSOR_PATCH_OFFSET(i) :
                                PS4_3D_GS_SO_CURSOR_PATCH_OFFSET(i);
            if ((Slots || GsSo) &&
                (RecordOffset == BufferOffset || RecordOffset == CursorOffset))
            {
                *IsWriteTarget = TRUE;
                return Slots ? Cmd->SoSlots[i].Enabled :
                               Cmd->GsSo.Targets[i].Enabled;
            }
        }
        if (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) && Cmd->GsSo.GeometryPresent)
        {
            if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.Gs.CodeAddress) ||
                RecordOffset ==
                    FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.GsCopyVs.CodeAddress))
                return TRUE;
            if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.RingAddress))
            {
                *IsWriteTarget = TRUE;
                return TRUE;
            }
        }
        if ((RecordOffset >= FIELD_OFFSET(PS4_WDDM_3D_CMD, So) &&
             RecordOffset < FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs)) ||
            (Cmd->GsSo.RasterizedStream == 0xFFFFFFFFUL &&
             (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress) ||
              RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress) ||
              RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Ps.CodeAddress))))
            return FALSE;
    }

    if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
    {
        if (RecordOffset == PS4_3D_POINT_GS_CODE_PATCH_OFFSET ||
            RecordOffset == PS4_3D_POINT_GS_COPY_CODE_PATCH_OFFSET)
            return TRUE;
        if (RecordOffset == PS4_3D_POINT_GS_RING_PATCH_OFFSET)
        {
            *IsWriteTarget = TRUE;
            return TRUE;
        }
        if (RecordOffset >= FIELD_OFFSET(PS4_WDDM_3D_CMD, PointGs) &&
            RecordOffset < FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs) &&
            Ps4MrtPatchTarget(Cmd, RecordOffset) == NULL)
            return FALSE;
    }

    if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
    {
        if ((RecordOffset >= FIELD_OFFSET(PS4_WDDM_3D_CMD, Tess) &&
             RecordOffset < FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs) &&
             Ps4MrtPatchTarget(Cmd, RecordOffset) == NULL) ||
            (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress) &&
             (Cmd->DrawFlags & PS4_3D_DRAW_INDEXED) == 0UL) ||
            (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress) &&
             (Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT) == 0UL))
            return FALSE;
    }

    if ((PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) && !PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) &&
         RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress)) ||
        (PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) && !PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) &&
         RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress)))
        return FALSE;

    if (Cmd->Op == PS4_3D_OP_TIMESTAMP)
    {
        *IsWriteTarget = RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress);
        return *IsWriteTarget;
    }
    if (Cmd->Op == PS4_3D_OP_RESOLVE_RGBA8 || Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8)
    {
        *IsWriteTarget = RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress);
        return *IsWriteTarget || RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress) ||
               (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) && RecordOffset == PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd));
    }
    if (Cmd->Op == PS4_3D_OP_REDUCE_OCCLUSION)
    {
        *IsWriteTarget = RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress);
        return *IsWriteTarget || (Cmd->CopyWidth != 0UL &&
            RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress));
    }
    if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) &&
        RecordOffset == PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd))
        return TRUE;

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress) ||
        RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress) ||
        (PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(Cmd) &&
         RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, PipelineStatsAddress)) ||
        Ps4MrtPatchTarget(Cmd, RecordOffset) != NULL ||
        Ps4IsCsCounterPatchSlot(Cmd, RecordOffset))
    {
        *IsWriteTarget = TRUE;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress))
    {
        *IsWriteTarget = TRUE;
        *IsDsvSlot = TRUE;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress) ||
        RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress) ||
        RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress) ||
        (!PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd) &&
         RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Vs.CodeAddress)) ||
        RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Ps.CodeAddress))
    {
        return TRUE;
    }

    if (Ps4VbPatchIndex(Cmd, RecordOffset, &i))
    {
        return TRUE;
    }

    if (Ps4BindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, VsCbs[0].Address),
                             sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_MAX_VS_CBS, &i))
    {
        return TRUE;
    }

    if (Ps4BindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, PsCbs[0].Address),
                             sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_MAX_PS_CBS, &i))
    {
        return TRUE;
    }

    if (Ps4BindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs[0].Address),
                             sizeof(PS4_3D_SRV_BINDING), PS4_3D_MAX_PS_SRVS, &i))
    {
        return TRUE;
    }

    if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
        return FALSE;

    if (PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd))
        return Ps4SeparateSrvPatchTarget(Cmd, RecordOffset) != NULL;

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs.CodeAddress))
        return TRUE;

    if (Ps4BindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, CsUavs[0].Address),
                             sizeof(PS4_3D_SRV_BINDING), PS4_3D_MAX_CS_UAVS, &i))
    {
        *IsWriteTarget = TRUE;
        return TRUE;
    }

    return FALSE;
}

static BOOLEAN
Ps4SafeMulU64(
    _In_ ULONGLONG A,
    _In_ ULONGLONG B,
    _Out_ PULONGLONG Out)
{
    if (A != 0ULL && B > MAXULONGLONG / A)
        return FALSE;
    *Out = A * B;
    return TRUE;
}

static BOOLEAN
Ps4SafeAddU64(
    _In_ ULONGLONG A,
    _In_ ULONGLONG B,
    _Out_ PULONGLONG Out)
{
    if (A > MAXULONGLONG - B)
        return FALSE;
    *Out = A + B;
    return TRUE;
}

static BOOLEAN
Ps4SafeAlignUpU64(
    _In_ ULONGLONG Value,
    _In_ ULONGLONG Align,
    _Out_ PULONGLONG Out)
{
    ULONGLONG Sum;

    if (!Ps4SafeAddU64(Value, Align - 1ULL, &Sum))
        return FALSE;
    *Out = Sum & ~(Align - 1ULL);
    return TRUE;
}

static VOID
Ps4Zero3dCmdAddresses(
    _Inout_ PPS4_WDDM_3D_CMD Cmd)
{
    const PS4_3D_EXT_SECTION *Section;
    UINT i;

    for (Section = Ps4WddmFirstExtSection(Cmd); Section != NULL;
         Section = Ps4WddmNextExtSection(Cmd, Section))
    {
        PS4_3D_SRV_BINDING *Srvs = (PS4_3D_SRV_BINDING *)Ps4WddmExtSrvs(Section);

        for (i = 0; i < Section->Count; ++i)
            Srvs[i].Address = 0ULL;
    }

    Cmd->RtvAddress = 0ULL;
    Cmd->DsvAddress = 0ULL;
    Cmd->SrcAddress = 0ULL;
    Cmd->DstAddress = 0ULL;
    if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) && !PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd))
        Cmd->PredicateAddress = 0ULL;
    Cmd->IndexBufferAddress = 0ULL;
    Cmd->IndirectBufferAddress = 0ULL;
    if (PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd))
        RtlZeroMemory(Cmd->CsCounters.Addresses, sizeof(Cmd->CsCounters.Addresses));
    else
        Cmd->Vs.CodeAddress = 0ULL;
    Cmd->Ps.CodeAddress = 0ULL;

    for (i = 0; i < Ps4WddmVbCount(Cmd); ++i)
        Ps4WddmVbMutable(Cmd, i)->Address = 0ULL;
    for (i = 0; i < PS4_3D_MAX_VS_CBS; ++i)
        Cmd->VsCbs[i].Address = 0ULL;
    for (i = 0; i < PS4_3D_MAX_PS_CBS; ++i)
        Cmd->PsCbs[i].Address = 0ULL;
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        Cmd->PsSrvs[i].Address = 0ULL;
    if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
    {
        for (i = 0; i < RTL_NUMBER_OF(Cmd->Mrt.Rtvs); ++i)
            Ps4WddmMrtMutable(Cmd)->Rtvs[i].Address = 0ULL;
    }
    if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
    {
        PS4_3D_TESS_DRAW *Tess = Ps4WddmTessMutable(Cmd);

        Tess->Hs.CodeAddress = 0ULL;
        Tess->Ds.CodeAddress = 0ULL;
        Tess->RingAddress = 0ULL;
    }
    if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
    {
        Cmd->PointGs.Gs.CodeAddress = 0ULL;
        Cmd->PointGs.GsCopyVs.CodeAddress = 0ULL;
        Cmd->PointGs.RingAddress = 0ULL;
    }
    else if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
    {
        /* Cleared above. */
    }
    else if (PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd))
    {
        for (i = 0; i < PS4_3D_MAX_VS_SRVS; ++i)
            Cmd->VsSrvs[i].Address = 0ULL;
    }
    else if (PS4_WDDM_3D_CMD_HAS_SO(Cmd))
    {
        if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO)
        {
            Cmd->So.BufferAddress = 0ULL;
            Cmd->So.CursorAddress = 0ULL;
        }
        else if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS)
            for (i = 0; i < 4UL; ++i)
            {
                Cmd->SoSlots[i].BufferAddress = 0ULL;
                Cmd->SoSlots[i].CursorAddress = 0ULL;
            }
        else
            for (i = 0; i < 4UL; ++i)
            {
                Cmd->GsSo.Targets[i].BufferAddress = 0ULL;
                Cmd->GsSo.Targets[i].CursorAddress = 0ULL;
                if (Cmd->GsSo.GeometryPresent)
                {
                    Cmd->GsSo.Geometry.Gs.CodeAddress = 0ULL;
                    Cmd->GsSo.Geometry.GsCopyVs.CodeAddress = 0ULL;
                    Cmd->GsSo.Geometry.RingAddress = 0ULL;
                }
            }
    }
    else if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd))
    {
        Cmd->DrawAuto.CursorAddress = 0ULL;
    }
    else if (!PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
    {
        Cmd->Cs.CodeAddress = 0ULL;
        for (i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
            Cmd->CsUavs[i].Address = 0ULL;
    }
}

static BOOLEAN
Ps4MsaaSrvPatchSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG OutSpan)
{
    if (Ps4WddmIsMsaaD32S8Srv(Srv->Format) || Ps4WddmMsaaDepthSrvBpp(Srv->Format))
        return Ps4Gfx7DepthSrvPatchSpan(Cmd, Srv, AllocationOffset, OutSpan);
    return Ps4Gfx7ColorSrvPatchSpan(Cmd, Srv, AllocationOffset, OutSpan);
}

/* The bytes behind the HS, DS and ring address of a tessellation draw. */
static BOOLEAN
Ps4TessPatchSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset,
    _Out_ PULONGLONG Span)
{
    *Span = 0ULL;
    if (!PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
        return FALSE;
    if (RecordOffset == PS4_3D_TESS_HS_PATCH_OFFSET(Cmd))
        *Span = Ps4WddmTess(Cmd)->Hs.CodeSizeBytes;
    else if (RecordOffset == PS4_3D_TESS_DS_PATCH_OFFSET(Cmd))
        *Span = Ps4WddmTess(Cmd)->Ds.CodeSizeBytes;
    else if (RecordOffset == PS4_3D_TESS_RING_PATCH_OFFSET(Cmd))
        *Span = PS4_GFX7_TESS_RING_BYTES;
    else
        return FALSE;
    return TRUE;
}

static BOOLEAN
Ps4Compute3dPatchSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG OutSpan)
{
    const PS4_3D_SRV_BINDING *SeparateSrv = Ps4SeparateSrvPatchTarget(Cmd, RecordOffset);
    ULONGLONG SoSpan;
    UINT i;

    *OutSpan = 0ULL;
    if (RecordOffset >= sizeof(*Cmd))
    {
        const PS4_3D_SRV_BINDING *Srv = Ps4WddmExtSrvPatchTarget(Cmd, RecordOffset);

        if (Srv == NULL)
            return FALSE;
        if (Ps4WddmIsExtPsUav(Cmd, Srv))
            return Ps4WddmValidPsUav(Srv, AllocationOffset, OutSpan);
        if (Srv == Ps4WddmScratchRing(Cmd) && (AllocationOffset & 255UL) != 0UL)
            return FALSE;
        if (Ps4WddmIsMsaaSrv(Srv))
            return Ps4MsaaSrvPatchSpan(Cmd, Srv, AllocationOffset, OutSpan);
        return ((Srv->Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL || (AllocationOffset & 255UL) == 0UL) &&
               Ps4Gfx3dExtSrvSpan(Cmd, Srv, OutSpan);
    }
    if (SeparateSrv != NULL)
        return (AllocationOffset & 255U) == 0 && Ps4WddmSeparateSrvSpan(SeparateSrv, OutSpan);
    if (Ps4WddmSoPatchSpan(Cmd, RecordOffset, AllocationOffset, &SoSpan))
    {
        *OutSpan = SoSpan;
        return TRUE;
    }

    if (Cmd->Op == PS4_3D_OP_RESOLVE_RGBA8 || Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8)
    {
        ULONGLONG Src, Dst;
        if (!Ps4Gfx7MsaaTransferSpans(Cmd, &Src, &Dst))
            return FALSE;
        if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress))
            *OutSpan = Src;
        else if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress))
            *OutSpan = Dst;
        else if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) && RecordOffset == PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd))
            *OutSpan = sizeof(ULONG);
        else
            return FALSE;
        return TRUE;
    }

    if (Cmd->Op == PS4_3D_OP_COPY_2D &&
        (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) ||
         PS4_WDDM_3D_CMD_COPY_2D_RAW(Cmd)) &&
        (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress) ||
         RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress)))
    {
        PS4_3D_COPY_RECT Rect;
        if (!Ps4WddmCopyRectLayout(Cmd, &Rect))
            return FALSE;
        *OutSpan = (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress)) ? Rect.SrcEnd : Rect.DstEnd;
        return TRUE;
    }

    if (Cmd->Op == PS4_3D_OP_REDUCE_OCCLUSION)
    {
        ULONGLONG Src, Dst;
        if (!Ps4WddmOcclusionReduceSpans(Cmd->CopyWidth, &Src, &Dst))
            return FALSE;
        if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress))
            *OutSpan = Dst;
        else if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress) && Src)
            *OutSpan = Src;
        else
            return FALSE;
        return TRUE;
    }

    if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) &&
        RecordOffset == PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd))
    {
        *OutSpan = sizeof(ULONG);
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress))
    {
        if (PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd))
        {
            PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
            if (!Ps4Gfx7Rgba8TargetLayout(Cmd, &Layout))
                return FALSE;
            *OutSpan = Layout.AllocationBytes;
            return TRUE;
        }
        if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
        {
            if (!Ps4Gfx3dMrtColorSpan(Cmd->RtvFormat, Cmd->RtvWidth, Cmd->RtvHeight,
                                      Cmd->RtvPitchBytes, OutSpan))
                return FALSE;
        }
        else if (!Ps4SafeMulU64((ULONGLONG)Cmd->RtvPitchBytes,
                                (ULONGLONG)Cmd->RtvHeight,
                                OutSpan))
            return FALSE;
        return Ps4WddmLayeredSpan(Cmd, Ps4WddmLayerBytes(Cmd->RtvPitchBytes, Cmd->RtvHeight, FALSE),
                                  OutSpan) != 0;
    }

    if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
    {
        const PS4_3D_RTV_BINDING *Rtv = Ps4MrtPatchTarget(Cmd, RecordOffset);
        if (Rtv != NULL && PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd))
        {
            PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
            if (!Ps4Gfx7MsaaTargetLayout(Cmd, Rtv->Format, Rtv->Width, Rtv->Height, Rtv->PitchBytes, &Layout))
                return FALSE;
            *OutSpan = Layout.AllocationBytes;
            return TRUE;
        }
        if (Rtv != NULL)
            return Ps4Gfx3dMrtColorSpan(Rtv->Format, Rtv->Width, Rtv->Height, Rtv->PitchBytes, OutSpan) &&
                   Ps4WddmLayeredSpan(Cmd, Ps4WddmLayerBytes(Rtv->PitchBytes, Rtv->Height, FALSE), OutSpan);
    }

    if (Ps4IsCsCounterPatchSlot(Cmd, RecordOffset))
    {
        *OutSpan = PS4_3D_CS_COUNTER_BYTES;
        return TRUE;
    }


    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress))
    {
        if (PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd))
        {
            PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;
            if (!Ps4Gfx7DsvMsaaLayout(Cmd, &Layout))
                return FALSE;
            *OutSpan = Layout.AllocationBytes;
            return TRUE;
        }
        ULONGLONG HeightAligned = 0ULL;
        ULONGLONG ZBytes = 0ULL;

        if ((Cmd->DrawFlags & PS4_3D_DRAW_HTILE) != 0UL)
        {
            ULONGLONG HtileOffset, HtileBytes;

            /* A depth plane at the start of a page keeps the alignment of the HTILE behind it. */
            if ((AllocationOffset & (PS4_3D_HTILE_ALIGN - 1UL)) != 0UL ||
                !Ps4WddmRecordHtile(Cmd, &HtileOffset, &HtileBytes))
                return FALSE;
            *OutSpan = HtileOffset + HtileBytes;
            return TRUE;
        }
        if (Cmd->DsvHeight != 0UL &&
            !Ps4SafeAlignUpU64((ULONGLONG)Cmd->DsvHeight, 8ULL, &HeightAligned))
        {
            return FALSE;
        }
        if (!Ps4SafeMulU64((ULONGLONG)Cmd->DsvPitchBytes, HeightAligned, &ZBytes))
            return FALSE;

        if (Ps4WddmDsvHasStencil(Cmd->DsvFormat))
        {
            ULONGLONG ZAligned = 0ULL;
            ULONGLONG StencilPitch = ((ULONGLONG)Cmd->DsvPitchBytes + 3ULL) / 4ULL;
            ULONGLONG StencilBytes = 0ULL;

            if (ZBytes != 0ULL && !Ps4SafeAlignUpU64(ZBytes, 256ULL, &ZAligned))
                return FALSE;
            if (ZAligned != 0ULL)
            {
                ZAligned = Ps4WddmDsvStencilStart(ZBytes, Cmd->DsvStencilOffset);
                if (ZAligned == 0ULL)
                    return FALSE;
            }
            if (!Ps4SafeMulU64(StencilPitch, HeightAligned, &StencilBytes))
                return FALSE;
            return Ps4SafeAddU64(ZAligned, StencilBytes, OutSpan);
        }

        *OutSpan = ZBytes;
        return Ps4WddmLayeredSpan(Cmd, ZBytes, OutSpan) != 0;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress))
    {
        if (PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(Cmd))
        {
            *OutSpan = sizeof(PS4_3D_PIPELINE_RESULT);
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_BLT_VOLUME_SLICE)
        {
            ULONGLONG DstBytes;
            return Ps4Gfx3dVolumeBlitSpans(Cmd, OutSpan, &DstBytes);
        }
        if (Cmd->Op == PS4_3D_OP_COPY_LINEAR)
        {
            *OutSpan = (ULONGLONG)Cmd->CopyWidth;
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_BLT_CONVERT)
        {
            ULONGLONG Rows = (Cmd->SrcHeight != 0UL)
                ? (ULONGLONG)Cmd->SrcHeight
                : (ULONGLONG)Cmd->CopyHeight;
            return Ps4SafeMulU64((ULONGLONG)Cmd->SrcPitchBytes, Rows, OutSpan);
        }
        {
            ULONGLONG EndRow = 0ULL;
            ULONGLONG Span = 0ULL;
            ULONG EffBpp = (Cmd->CopyBpp != 0UL)
                ? Cmd->CopyBpp
                : Ps4Gfx3dFormatBytesPerPixel(Cmd->CopyFormat);

            if (Cmd->SrcX < 0 || Cmd->SrcY < 0)
                return FALSE;
            if (!Ps4SafeAddU64((ULONGLONG)(ULONG)Cmd->SrcY, (ULONGLONG)Cmd->CopyHeight, &EndRow))
                return FALSE;
            if ((ULONGLONG)Cmd->SrcHeight > EndRow)
                EndRow = (ULONGLONG)Cmd->SrcHeight;
            if (!Ps4SafeMulU64((ULONGLONG)Cmd->SrcPitchBytes, EndRow, &Span))
                return FALSE;

            if (Cmd->CopyHeight != 0UL && Cmd->CopyWidth != 0UL && EffBpp != 0UL)
            {
                ULONGLONG LastRow = (ULONGLONG)(ULONG)Cmd->SrcY + (ULONGLONG)(Cmd->CopyHeight - 1UL);
                ULONGLONG LastRowOff = 0ULL;
                ULONGLONG EndX = 0ULL;
                ULONGLONG RowEndBytes = 0ULL;
                ULONGLONG ActualEnd = 0ULL;

                if (!Ps4SafeMulU64(LastRow, (ULONGLONG)Cmd->SrcPitchBytes, &LastRowOff) ||
                    !Ps4SafeAddU64((ULONGLONG)(ULONG)Cmd->SrcX, (ULONGLONG)Cmd->CopyWidth, &EndX) ||
                    !Ps4SafeMulU64(EndX, (ULONGLONG)EffBpp, &RowEndBytes) ||
                    !Ps4SafeAddU64(LastRowOff, RowEndBytes, &ActualEnd))
                {
                    return FALSE;
                }
                if (ActualEnd > Span)
                    Span = ActualEnd;
            }

            *OutSpan = Span;
            return TRUE;
        }
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress))
    {
        if (Cmd->Op == PS4_3D_OP_TIMESTAMP)
        {
            *OutSpan = PS4_3D_TIMESTAMP_BYTES;
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_BLT_VOLUME_SLICE)
        {
            ULONGLONG SrcBytes;
            return Ps4Gfx3dVolumeBlitSpans(Cmd, &SrcBytes, OutSpan);
        }
        if (Cmd->Op == PS4_3D_OP_DRAW &&
            (Cmd->DrawFlags & PS4_3D_DRAW_OCCLUSION) != 0)
        {
            *OutSpan = sizeof(PS4_3D_OCCLUSION_RESULT);
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_DRAW &&
            (Cmd->DrawFlags & PS4_3D_DRAW_SO_STATS) != 0)
        {
            *OutSpan = sizeof(PS4_3D_SO_STATS_RESULT);
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_COPY_LINEAR)
        {
            *OutSpan = (ULONGLONG)Cmd->CopyWidth;
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_BLT_CONVERT)
        {
            ULONGLONG Rows = (Cmd->DstHeight != 0UL)
                ? (ULONGLONG)Cmd->DstHeight
                : (ULONGLONG)Cmd->CopyHeight;
            return Ps4SafeMulU64((ULONGLONG)Cmd->DstPitchBytes, Rows, OutSpan);
        }
        {
            ULONGLONG EndRow = 0ULL;
            ULONGLONG Span = 0ULL;
            ULONG EffBpp = (Cmd->CopyBpp != 0UL)
                ? Cmd->CopyBpp
                : Ps4Gfx3dFormatBytesPerPixel(Cmd->CopyFormat);

            if (Cmd->DstX < 0 || Cmd->DstY < 0)
                return FALSE;
            if (!Ps4SafeAddU64((ULONGLONG)(ULONG)Cmd->DstY, (ULONGLONG)Cmd->CopyHeight, &EndRow))
                return FALSE;
            if ((ULONGLONG)Cmd->DstHeight > EndRow)
                EndRow = (ULONGLONG)Cmd->DstHeight;
            if (!Ps4SafeMulU64((ULONGLONG)Cmd->DstPitchBytes, EndRow, &Span))
                return FALSE;

            if (Cmd->CopyHeight != 0UL && Cmd->CopyWidth != 0UL && EffBpp != 0UL)
            {
                ULONGLONG LastRow = (ULONGLONG)(ULONG)Cmd->DstY + (ULONGLONG)(Cmd->CopyHeight - 1UL);
                ULONGLONG LastRowOff = 0ULL;
                ULONGLONG EndX = 0ULL;
                ULONGLONG RowEndBytes = 0ULL;
                ULONGLONG ActualEnd = 0ULL;

                if (!Ps4SafeMulU64(LastRow, (ULONGLONG)Cmd->DstPitchBytes, &LastRowOff) ||
                    !Ps4SafeAddU64((ULONGLONG)(ULONG)Cmd->DstX, (ULONGLONG)Cmd->CopyWidth, &EndX) ||
                    !Ps4SafeMulU64(EndX, (ULONGLONG)EffBpp, &RowEndBytes) ||
                    !Ps4SafeAddU64(LastRowOff, RowEndBytes, &ActualEnd))
                {
                    return FALSE;
                }
                if (ActualEnd > Span)
                    Span = ActualEnd;
            }

            *OutSpan = Span;
            return TRUE;
        }
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress))
    {
        *OutSpan = (ULONGLONG)Cmd->IndexBufferByteSize;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress))
    {
        *OutSpan = (Cmd->IndirectBufferByteSize != 0UL)
            ? (ULONGLONG)Cmd->IndirectBufferByteSize
            : 12ULL;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Vs.CodeAddress))
    {
        *OutSpan = (ULONGLONG)Cmd->Vs.CodeSizeBytes;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Ps.CodeAddress))
    {
        *OutSpan = (ULONGLONG)Cmd->Ps.CodeSizeBytes;
        return TRUE;
    }

    if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
    {
        if (RecordOffset == PS4_3D_POINT_GS_CODE_PATCH_OFFSET)
        {
            *OutSpan = (ULONGLONG)Cmd->PointGs.Gs.CodeSizeBytes;
            return *OutSpan != 0ULL && (AllocationOffset & 0xFFUL) == 0UL;
        }
        if (RecordOffset == PS4_3D_POINT_GS_COPY_CODE_PATCH_OFFSET)
        {
            *OutSpan = (ULONGLONG)Cmd->PointGs.GsCopyVs.CodeSizeBytes;
            return *OutSpan != 0ULL && (AllocationOffset & 0xFFUL) == 0UL;
        }
        if (RecordOffset == PS4_3D_POINT_GS_RING_PATCH_OFFSET)
        {
            ULONG EsGsBytes, GsVsBytes, TotalBytes;
            if ((AllocationOffset & 0x1FFUL) != 0UL ||
                !Ps4WddmGeometryGsRingSizes(Ps4WddmPointGsInputVertices(Cmd),
                                            Cmd->PointGs.EsItemDwords,
                                            Cmd->PointGs.GsVertexDwords,
                                            Cmd->PointGs.MaxVertices,
                                            &EsGsBytes, &GsVsBytes, &TotalBytes) ||
                TotalBytes != Cmd->PointGs.RingBytes)
                return FALSE;
            *OutSpan = TotalBytes;
            return TRUE;
        }
    }

    if (Ps4TessPatchSpan(Cmd, RecordOffset, OutSpan))
        return *OutSpan != 0ULL && (AllocationOffset & 0xFFUL) == 0UL;

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs.CodeAddress))
    {
        *OutSpan = (ULONGLONG)Cmd->Cs.CodeSizeBytes;
        return TRUE;
    }

    if (Ps4VbPatchIndex(Cmd, RecordOffset, &i))
    {
        *OutSpan = (ULONGLONG)Ps4WddmVb(Cmd, i)->ByteSize;
        return TRUE;
    }

    if (Ps4BindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, VsCbs[0].Address),
                             sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_MAX_VS_CBS, &i))
    {
        *OutSpan = (ULONGLONG)Cmd->VsCbs[i].ByteSize;
        return TRUE;
    }

    if (Ps4BindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, PsCbs[0].Address),
                             sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_MAX_PS_CBS, &i))
    {
        *OutSpan = (ULONGLONG)Cmd->PsCbs[i].ByteSize;
        return TRUE;
    }

    if (Ps4BindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs[0].Address),
                             sizeof(PS4_3D_SRV_BINDING), PS4_3D_MAX_PS_SRVS, &i))
    {
        if (Ps4WddmIsMsaaSrv(&Cmd->PsSrvs[i]))
            return Ps4MsaaSrvPatchSpan(Cmd, &Cmd->PsSrvs[i], AllocationOffset, OutSpan);
        if (!Ps4WddmValidResourceMinLod(&Cmd->PsSrvs[i]))
            return FALSE;
        if (Cmd->PsSrvs[i].Format == PS4_3D_FMT_S8_UINT_IN_Y)
            return Ps4Gfx3dStencilSrvSpan(&Cmd->PsSrvs[i], OutSpan);
        if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL)
            return Ps4Gfx3dNativeMipsSrvSpan(&Cmd->PsSrvs[i], OutSpan);
        if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_BC_1D) != 0UL)
            return Ps4Gfx3dBcTiledSrvSpan(Cmd, &Cmd->PsSrvs[i], OutSpan);
        if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_NATIVE_MIP2D) != 0UL)
            return Ps4Gfx3dNativeMip2dSrvSpan(&Cmd->PsSrvs[i], OutSpan);
        if (PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(Cmd) && PS4_3D_SRV_IS_VOLUME(Cmd->PsSrvs[i].Flags))
            return Ps4Gfx3dVolumeSrvSpan(&Cmd->PsSrvs[i], OutSpan);
        if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_BUFFER) != 0)
        {
            *OutSpan = (ULONGLONG)Cmd->PsSrvs[i].ByteSize;
            return TRUE;
        }
        else
        {
            ULONG HeightRows = Cmd->PsSrvs[i].Height;
            ULONG Slices = (Cmd->PsSrvs[i].DepthOrArray != 0UL)
                ? Cmd->PsSrvs[i].DepthOrArray
                : 1UL;
            ULONGLONG SliceBytes = 0ULL;
            ULONGLONG RectSpan = 0ULL;

            if (Ps4Gfx3dFormatIsBlockCompressed(Cmd->PsSrvs[i].Format))
                HeightRows = (HeightRows + 3UL) / 4UL;
            else if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_DEPTH_1D_TILED) != 0UL)
                HeightRows = (HeightRows + 7UL) & ~7UL;
            if (HeightRows == 0UL)
                HeightRows = 1UL;

            /* The image descriptor never uses a pitch below the width. */
            ULONG WidthElems = Ps4Gfx3dFormatIsBlockCompressed(Cmd->PsSrvs[i].Format)
                ? (Cmd->PsSrvs[i].Width + 3UL) / 4UL
                : Cmd->PsSrvs[i].Width;
            ULONGLONG PitchBytes = max((ULONGLONG)Cmd->PsSrvs[i].PitchBytes,
                (ULONGLONG)WidthElems *
                    Ps4Gfx3dFormatBytesPerPixel(Cmd->PsSrvs[i].Format));

            if (!Ps4SafeMulU64(PitchBytes,
                               (ULONGLONG)Ps4WddmSliceRows(&Cmd->PsSrvs[i], HeightRows),
                               &SliceBytes) ||
                !Ps4SafeMulU64(SliceBytes,
                               (ULONGLONG)Slices,
                               &RectSpan))
            {
                return FALSE;
            }
            *OutSpan = ((ULONGLONG)Cmd->PsSrvs[i].ByteSize > RectSpan)
                ? (ULONGLONG)Cmd->PsSrvs[i].ByteSize
                : RectSpan;
            return TRUE;
        }
    }

    if (Ps4BindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, CsUavs[0].Address),
                             sizeof(PS4_3D_SRV_BINDING), PS4_3D_MAX_CS_UAVS, &i))
    {
        if ((Cmd->CsUavs[i].Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL)
            return FALSE;
        if ((Cmd->CsUavs[i].Flags & PS4_3D_SRV_FLAG_BUFFER) != 0)
        {
            *OutSpan = (ULONGLONG)Cmd->CsUavs[i].ByteSize;
            return TRUE;
        }
        else
        {
            ULONG HeightRows = Cmd->CsUavs[i].Height;
            ULONG Slices = (Cmd->CsUavs[i].DepthOrArray != 0UL)
                ? Cmd->CsUavs[i].DepthOrArray
                : 1UL;
            ULONGLONG SliceBytes = 0ULL;
            ULONGLONG RectSpan = 0ULL;

            if (Ps4Gfx3dFormatIsBlockCompressed(Cmd->CsUavs[i].Format))
                HeightRows = (HeightRows + 3UL) / 4UL;
            else if ((Cmd->CsUavs[i].Flags & PS4_3D_SRV_FLAG_DEPTH_1D_TILED) != 0UL)
                HeightRows = (HeightRows + 7UL) & ~7UL;
            if (HeightRows == 0UL)
                HeightRows = 1UL;

            if (!Ps4SafeMulU64((ULONGLONG)Cmd->CsUavs[i].PitchBytes,
                               (ULONGLONG)Ps4WddmSliceRows(&Cmd->CsUavs[i], HeightRows),
                               &SliceBytes) ||
                !Ps4SafeMulU64(SliceBytes,
                               (ULONGLONG)Slices,
                               &RectSpan))
            {
                return FALSE;
            }
            *OutSpan = ((ULONGLONG)Cmd->CsUavs[i].ByteSize > RectSpan)
                ? (ULONGLONG)Cmd->CsUavs[i].ByteSize
                : RectSpan;
            return TRUE;
        }
    }

    return FALSE;
}

static NTSTATUS
Ps4ResolveWddmBoSlot(
    _Inout_ PPS4_HW_STATE Hw,
    _In_opt_ PVOID OwnerDevice,
    _In_ HANDLE OwnerPid,
    _In_ ULONGLONG Packed,
    _In_ ULONGLONG MinBytes,
    _In_ ULONGLONG AlignMask,
    _Inout_ PULONGLONG MaxGfxFence,
    _Inout_ PULONGLONG MaxSdmaFence,
    _Inout_ PBOOLEAN NeedHdpFlush,
    _Out_ PULONGLONG OutMcAddr)
{
    ULONG BoHandle = PS4_3D_UNPACK_BO_HANDLE(Packed);
    ULONG ByteOffset = PS4_3D_UNPACK_BO_OFFSET(Packed);
    PS4_GPU_ALLOC Alloc;
    ULONGLONG GfxFence = 0ULL;
    ULONGLONG SdmaFence = 0ULL;
    ULONGLONG Addr;
    NTSTATUS Status;

    *OutMcAddr = 0ULL;
    if (BoHandle == 0UL)
        return STATUS_SUCCESS;

    Status = Ps4HwAcquireBoFences(Hw,
                                  BoHandle,
                                  OwnerPid,
                                  OwnerDevice,
                                  &Alloc,
                                  &GfxFence,
                                  &SdmaFence);
    if (!NT_SUCCESS(Status))
        return Status;

    Ps4HwReleaseBo(Hw, BoHandle, PS4_HW_RING_NONE, 0ULL);

    if (Alloc.GpuMcAddr == 0ULL ||
        (ULONGLONG)ByteOffset > Alloc.Size ||
        MinBytes > (Alloc.Size - (ULONGLONG)ByteOffset))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Addr = Alloc.GpuMcAddr + (ULONGLONG)ByteOffset;
    if (AlignMask != 0ULL && (Addr & AlignMask) != 0ULL)
        return STATUS_INVALID_PARAMETER;

    if (GfxFence > *MaxGfxFence)
        *MaxGfxFence = GfxFence;
    if (SdmaFence > *MaxSdmaFence)
        *MaxSdmaFence = SdmaFence;
    if (Alloc.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
        *NeedHdpFlush = TRUE;

    *OutMcAddr = Addr;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4TranslateBo3dCmd(
    _Inout_ PPS4GPU_CONTEXT Context,
    _In_ struct _SOFTGPU_KMD_DEVICE *KmdDevice,
    _In_ HANDLE OwnerPid,
    _Inout_ PPS4_WDDM_3D_CMD Cmd)
{
    ULONGLONG PackedRtv = Cmd->RtvAddress;
    ULONGLONG PackedDsv = Cmd->DsvAddress;
    ULONGLONG PackedSrc = Cmd->SrcAddress;
    ULONGLONG PackedDst = Cmd->DstAddress;
    ULONGLONG PackedIb = Cmd->IndexBufferAddress;
    ULONGLONG PackedVs = Cmd->Vs.CodeAddress;
    ULONGLONG PackedPs = Cmd->Ps.CodeAddress;
    ULONGLONG PackedVbs[PS4_3D_MAX_VBS];
    ULONGLONG PackedVsCbs[PS4_3D_MAX_VS_CBS];
    ULONGLONG PackedPsCbs[PS4_3D_MAX_PS_CBS];
    ULONGLONG PackedPsSrvs[PS4_3D_MAX_PS_SRVS];
    ULONGLONG MaxGfxFence = 0ULL;
    ULONGLONG MaxSdmaFence = 0ULL;
    BOOLEAN NeedHdpFlush = FALSE;
    ULONG i;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Context == NULL || !Context->Hw.Initialized)
        return STATUS_DEVICE_NOT_READY;

    for (i = 0; i < PS4_3D_MAX_VBS; i++)
        PackedVbs[i] = Cmd->Vbs[i].Address;
    for (i = 0; i < PS4_3D_MAX_VS_CBS; i++)
        PackedVsCbs[i] = Cmd->VsCbs[i].Address;
    for (i = 0; i < PS4_3D_MAX_PS_CBS; i++)
        PackedPsCbs[i] = Cmd->PsCbs[i].Address;
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; i++)
        PackedPsSrvs[i] = Cmd->PsSrvs[i].Address;

    /* Zero every address field first so only validated BOs can populate MC addrs. */
    Ps4Zero3dCmdAddresses(Cmd);

    if (Cmd->Op == PS4_3D_OP_BO_COPY_2D)
    {
        ULONGLONG SrcRight, SrcBottom, DstRight, DstBottom;
        ULONGLONG SrcSpan, DstSpan;
        ULONGLONG WaitMemGpuAddr = 0ULL;
        ULONG WaitMemRef = 0UL;

        Cmd->ClearUavUint[0] = 0UL;
        Cmd->ClearUavUint[1] = 0UL;
        Cmd->ClearUavUint[2] = 0UL;
        Cmd->ClearUavUint[3] = 0UL;

        if (Cmd->CopyBpp != 4UL ||
            Cmd->CopyWidth == 0UL || Cmd->CopyHeight == 0UL ||
            Cmd->CopyWidth > 16384UL || Cmd->CopyHeight > 16384UL ||
            Cmd->SrcX < 0 || Cmd->SrcY < 0 ||
            Cmd->DstX < 0 || Cmd->DstY < 0 ||
            PS4_3D_UNPACK_BO_HANDLE(PackedSrc) == 0UL ||
            PS4_3D_UNPACK_BO_HANDLE(PackedDst) == 0UL)
        {
            return STATUS_INVALID_PARAMETER;
        }

        SrcRight = (ULONGLONG)(ULONG)Cmd->SrcX + (ULONGLONG)Cmd->CopyWidth;
        SrcBottom = (ULONGLONG)(ULONG)Cmd->SrcY + (ULONGLONG)Cmd->CopyHeight;
        DstRight = (ULONGLONG)(ULONG)Cmd->DstX + (ULONGLONG)Cmd->CopyWidth;
        DstBottom = (ULONGLONG)(ULONG)Cmd->DstY + (ULONGLONG)Cmd->CopyHeight;
        if (SrcRight > 16384ULL || SrcBottom > 16384ULL ||
            DstRight > 16384ULL || DstBottom > 16384ULL ||
            (ULONGLONG)Cmd->SrcPitchBytes < SrcRight * 4ULL ||
            (ULONGLONG)Cmd->DstPitchBytes < DstRight * 4ULL)
        {
            return STATUS_INVALID_PARAMETER;
        }

        SrcSpan = SrcBottom * (ULONGLONG)Cmd->SrcPitchBytes;
        DstSpan = DstBottom * (ULONGLONG)Cmd->DstPitchBytes;

        Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                      PackedSrc, SrcSpan, 0ULL,
                                      &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                      &Cmd->SrcAddress);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                      PackedDst, DstSpan, 0ULL,
                                      &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                      &Cmd->DstAddress);
        if (!NT_SUCCESS(Status))
            return Status;

        if (NeedHdpFlush)
            Ps4Gmc7FlushHdp(&Context->Hw.Gmc);

        Status = Ps4HwPrepareWaitGfxForSdma(&Context->Hw,
                                            MaxGfxFence,
                                            &WaitMemGpuAddr,
                                            &WaitMemRef);
        if (!NT_SUCCESS(Status))
            return Status;

        Cmd->ClearUavUint[0] = (ULONG)(WaitMemGpuAddr & 0xFFFFFFFFULL);
        Cmd->ClearUavUint[1] = (ULONG)(WaitMemGpuAddr >> 32);
        Cmd->ClearUavUint[2] = WaitMemRef;
        return STATUS_SUCCESS;
    }

    if (Cmd->Op == PS4_3D_OP_BO_PROG_DRAW &&
        (Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT) != 0UL)
    {
        return STATUS_NOT_SUPPORTED;
    }

    if (PS4_3D_UNPACK_BO_HANDLE(PackedRtv) != 0UL)
    {
        ULONGLONG RtvBytes;

        if (Cmd->RtvWidth == 0UL || Cmd->RtvHeight == 0UL ||
            Cmd->RtvWidth > 16384UL || Cmd->RtvHeight > 16384UL ||
            Cmd->RtvPitchBytes == 0UL)
        {
            return STATUS_INVALID_PARAMETER;
        }
        RtvBytes = (ULONGLONG)Cmd->RtvPitchBytes * (ULONGLONG)Cmd->RtvHeight;
        Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                      PackedRtv, RtvBytes, 0xFFULL,
                                      &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                      &Cmd->RtvAddress);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    else if (Cmd->Op == PS4_3D_OP_BO_CLEAR_RTV)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (PS4_3D_UNPACK_BO_HANDLE(PackedDsv) != 0UL)
    {
        ULONG HeightAligned;
        ULONGLONG ZBytes;
        ULONGLONG DsvBytes;

        if (Cmd->DsvWidth == 0UL || Cmd->DsvHeight == 0UL ||
            Cmd->DsvWidth > 16384UL || Cmd->DsvHeight > 16384UL ||
            Cmd->DsvPitchBytes == 0UL)
        {
            return STATUS_INVALID_PARAMETER;
        }
        HeightAligned = (Cmd->DsvHeight + 7UL) & ~7UL;
        ZBytes = (ULONGLONG)Cmd->DsvPitchBytes * (ULONGLONG)HeightAligned;
        DsvBytes = ZBytes;
        if (Ps4WddmDsvHasStencil(Cmd->DsvFormat))
        {
            ULONG PitchPixels = Cmd->DsvPitchBytes / 4UL;
            ULONGLONG ZAligned = Ps4WddmDsvStencilStart(ZBytes, Cmd->DsvStencilOffset);
            if (ZAligned == 0ULL)
                return STATUS_INVALID_PARAMETER;
            DsvBytes = ZAligned + (ULONGLONG)PitchPixels * (ULONGLONG)HeightAligned;
        }
        Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                      PackedDsv, DsvBytes, 0xFFULL,
                                      &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                      &Cmd->DsvAddress);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    else if (Cmd->Op == PS4_3D_OP_BO_CLEAR_DSV)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Cmd->Op == PS4_3D_OP_BO_PROG_DRAW)
    {
        if (PS4_3D_UNPACK_BO_HANDLE(PackedVs) == 0UL || Cmd->Vs.CodeSizeBytes == 0UL)
            return STATUS_INVALID_PARAMETER;

        Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                      PackedVs, Cmd->Vs.CodeSizeBytes, 0xFFULL,
                                      &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                      &Cmd->Vs.CodeAddress);
        if (!NT_SUCCESS(Status))
            return Status;

        if (PS4_3D_UNPACK_BO_HANDLE(PackedPs) != 0UL)
        {
            if (Cmd->Ps.CodeSizeBytes == 0UL)
                return STATUS_INVALID_PARAMETER;
            Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                          PackedPs, Cmd->Ps.CodeSizeBytes, 0xFFULL,
                                          &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                          &Cmd->Ps.CodeAddress);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        if (PS4_3D_UNPACK_BO_HANDLE(PackedIb) != 0UL)
        {
            Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                          PackedIb, Cmd->IndexBufferByteSize, 0x1ULL,
                                          &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                          &Cmd->IndexBufferAddress);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        for (i = 0; i < PS4_3D_MAX_VBS; i++)
        {
            if (PS4_3D_UNPACK_BO_HANDLE(PackedVbs[i]) != 0UL)
            {
                Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                              PackedVbs[i], Cmd->Vbs[i].ByteSize, 0ULL,
                                              &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                              &Cmd->Vbs[i].Address);
                if (!NT_SUCCESS(Status))
                    return Status;
            }
        }

        for (i = 0; i < PS4_3D_MAX_VS_CBS; i++)
        {
            if (PS4_3D_UNPACK_BO_HANDLE(PackedVsCbs[i]) != 0UL)
            {
                Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                              PackedVsCbs[i], Cmd->VsCbs[i].ByteSize, 0x3ULL,
                                              &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                              &Cmd->VsCbs[i].Address);
                if (!NT_SUCCESS(Status))
                    return Status;
            }
        }

        for (i = 0; i < PS4_3D_MAX_PS_CBS; i++)
        {
            if (PS4_3D_UNPACK_BO_HANDLE(PackedPsCbs[i]) != 0UL)
            {
                Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                              PackedPsCbs[i], Cmd->PsCbs[i].ByteSize, 0x3ULL,
                                              &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                              &Cmd->PsCbs[i].Address);
                if (!NT_SUCCESS(Status))
                    return Status;
            }
        }

        for (i = 0; i < PS4_3D_MAX_PS_SRVS; i++)
        {
            if (PS4_3D_UNPACK_BO_HANDLE(PackedPsSrvs[i]) != 0UL)
            {
                ULONGLONG SrvBytes = Cmd->PsSrvs[i].ByteSize;
                ULONGLONG AlignMask = ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL)
                    ? 0x3ULL : 0xFFULL;

                if (Ps4WddmIsMsaaD32S8Srv(Cmd->PsSrvs[i].Format))
                    return STATUS_INVALID_PARAMETER;
                if (Cmd->PsSrvs[i].Format == PS4_3D_FMT_S8_UINT_IN_Y &&
                    !Ps4Gfx3dStencilSrvSpan(&Cmd->PsSrvs[i], &SrvBytes))
                    return STATUS_INVALID_PARAMETER;
                if (SrvBytes == 0ULL && Cmd->PsSrvs[i].PitchBytes != 0UL && Cmd->PsSrvs[i].Height != 0UL)
                    SrvBytes = (ULONGLONG)Cmd->PsSrvs[i].PitchBytes * (ULONGLONG)Cmd->PsSrvs[i].Height;
                Status = Ps4ResolveWddmBoSlot(&Context->Hw, KmdDevice, OwnerPid,
                                              PackedPsSrvs[i], SrvBytes, AlignMask,
                                              &MaxGfxFence, &MaxSdmaFence, &NeedHdpFlush,
                                              &Cmd->PsSrvs[i].Address);
                if (!NT_SUCCESS(Status))
                    return Status;
            }
        }
    }

    if (NeedHdpFlush)
        Ps4Gmc7FlushHdp(&Context->Hw.Gmc);

    if (MaxSdmaFence != 0ULL && Context->Hw.Sdma.Initialized &&
        Context->Hw.Sdma.Engine[0].Ready &&
        Ps4SdmaQueryCompletedFence(&Context->Hw.Sdma) < MaxSdmaFence)
    {
        Status = Ps4SdmaWaitFence(&Context->Hw.Sdma, MaxSdmaFence, 2000UL);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_SUCCESS;
}

/* Every target of a draw or clear with samples. STATUS_INVALID_PARAMETER if one has no such
 * layout, STATUS_NOT_SUPPORTED if one has a format, or the draw a number of them, that a probe
 * or gate has not allowed. */
static NTSTATUS
Ps4CheckMsaaTargets(
    _In_ const PS4_GFX3D_STATE *Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd)
{
    const PS4_3D_RTV_BINDING *Rtvs = PS4_WDDM_3D_CMD_HAS_MRT(Cmd) ? Ps4WddmMrt(Cmd)->Rtvs : NULL;
    PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
    ULONG i;

    if (Rtvs != NULL && !Gfx3d->MsaaTargetsEnabled)
        return STATUS_NOT_SUPPORTED;
    if (Rtvs == NULL || Cmd->RtvFormat != PS4_3D_FMT_UNKNOWN)
    {
        if (!Ps4Gfx3dMsaaFormatQualified(Gfx3d, Cmd->RtvFormat))
            return STATUS_NOT_SUPPORTED;
        if (!Ps4Gfx7Rgba8TargetLayout(Cmd, &Layout))
            return STATUS_INVALID_PARAMETER;
    }
    for (i = 0; Rtvs != NULL && i < PS4_3D_MAX_RTVS - 1UL; ++i)
    {
        if (Rtvs[i].Format == PS4_3D_FMT_UNKNOWN)
            continue;
        if (!Ps4Gfx3dMsaaFormatQualified(Gfx3d, Rtvs[i].Format))
            return STATUS_NOT_SUPPORTED;
        if (!Ps4Gfx7MsaaTargetLayout(Cmd, Rtvs[i].Format, Rtvs[i].Width, Rtvs[i].Height,
                                     Rtvs[i].PitchBytes, &Layout))
            return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4MsaaSrvsQualified(
    _In_ const PS4_GFX3D_STATE *Gfx3d,
    _In_reads_(Count) const PS4_3D_SRV_BINDING *Srvs,
    _In_ ULONG Count)
{
    ULONG i;

    for (i = 0; i < Count; ++i)
        if (((Srvs[i].Flags & PS4_3D_SRV_MSAA_ARRAY) && !Ps4Gfx3dMsaaArrayEnabled(Gfx3d, Srvs[i].Format)) ||
            ((Srvs[i].Flags & PS4_3D_SRV_MSAA_MASK) &&
             !Ps4Gfx3dMsaaSrvFormatQualified(Gfx3d, Srvs[i].Format)))
            return FALSE;
    return TRUE;
}

/* FALSE if an image view has a format that images do not have, or if it needs a closed gate. */
static BOOLEAN
Ps4ImageFormatsQualified(
    _In_ const PS4_GFX3D_STATE *Gfx3d,
    _In_reads_(Count) const PS4_3D_SRV_BINDING *Views,
    _In_ ULONG Count,
    _In_ BOOLEAN Uavs)
{
    ULONG i;

    for (i = 0; i < Count; ++i)
        if (!Gfx3d->DepthMipsEnabled &&
            (~Views[i].Flags & (PS4_3D_SRV_FLAG_NATIVE_MIPS | PS4_3D_SRV_FLAG_DEPTH_1D_TILED)) == 0UL)
            return FALSE;
        else if ((Views[i].Flags & PS4_3D_SRV_FLAG_BUFFER) == 0UL &&
            (Ps4FormatInfo(Views[i].Format)->Flags & PS4_FMT_EXTRA) != 0U &&
            (Uavs || !Gfx3d->TextureFormatsEnabled ||
             /* The UMD pads 12-byte rows to 64 texels, except in a native mip chain. */
             (Views[i].Format != PS4_3D_FMT_R8G8_B8G8_UNORM && Views[i].Format != PS4_3D_FMT_G8R8_G8B8_UNORM &&
              (Views[i].Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) == 0UL &&
              ((Views[i].Flags & PS4_3D_SRV_FLAG_NATIVE_MIP2D) != 0UL ||
               Views[i].PitchBytes % 768UL != 0UL))))
            return FALSE;
    return TRUE;
}

static BOOLEAN
Ps4RecordImageFormatsQualified(
    _In_ const PS4_GFX3D_STATE *Gfx3d,
    _In_ const PS4_WDDM_3D_CMD *Cmd)
{
    const PS4_3D_EXT_SECTION *Section;

    if (!Ps4ImageFormatsQualified(Gfx3d, Cmd->PsSrvs, PS4_3D_MAX_PS_SRVS, FALSE) ||
        (PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd) &&
         !Ps4ImageFormatsQualified(Gfx3d, Cmd->VsSrvs, PS4_3D_MAX_VS_SRVS, FALSE)) ||
        (Cmd->Op == PS4_3D_OP_DISPATCH &&
         !Ps4ImageFormatsQualified(Gfx3d, Cmd->CsUavs, RTL_NUMBER_OF(Cmd->CsUavs), TRUE)))
        return FALSE;
    for (Section = Ps4WddmFirstExtSection(Cmd); Section != NULL; Section = Ps4WddmNextExtSection(Cmd, Section))
        if (Section->Stage < PS4_3D_EXT_STAGE_SCRATCH &&
            !Ps4ImageFormatsQualified(Gfx3d, Ps4WddmExtSrvs(Section), Section->Count, FALSE))
            return FALSE;
    return TRUE;
}

static NTSTATUS
Ps4RenderP43d(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ struct _SOFTGPU_KMD_DEVICE *KmdDevice,
    _Inout_ PDXGKARG_RENDER Render)
{
    const PS4GPU_CONTEXT *Platform;
    PUCHAR DmaBase;
    ULONG Magic;
    ULONG RecordSize;
    UINT Offset;
    UINT i;
    NTSTATUS Status;

    if (Device == NULL || KmdDevice == NULL || Render == NULL ||
        Render->pCommand == NULL || Render->pDmaBuffer == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Render->CommandLength < sizeof(ULONG))
        return STATUS_NOT_SUPPORTED;

    Magic = *(const ULONG UNALIGNED *)Render->pCommand;
    if (Magic != PS4_WDDM_3D_CMD_MAGIC)
        return STATUS_NOT_SUPPORTED;

    Platform = Device->PlatformContext;
    if (Platform != NULL && Platform->StartupDmaQuarantined)
        return STATUS_DEVICE_NOT_READY;

    if (Render->CommandLength > Render->DmaSize ||
        Render->PatchLocationListInSize > Render->PatchLocationListOutSize)
    {
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    }

    if (Render->CommandLength < sizeof(PS4_WDDM_3D_CMD))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Render->PatchLocationListInSize != 0 &&
        (Render->pPatchLocationListIn == NULL ||
         Render->pPatchLocationListOut == NULL ||
         Render->pAllocationList == NULL ||
         Render->AllocationListSize == 0))
    {
        return STATUS_INVALID_PARAMETER;
    }

    /* Copy into kernel DMA buffer FIRST so all validation runs against an
     * immutable kernel snapshot (eliminates user-mode TOCTOU). */
    DmaBase = (PUCHAR)Render->pDmaBuffer;
    RtlCopyMemory(DmaBase, Render->pCommand, Render->CommandLength);

    /* Validate every command record in DmaBase and zero every 64-bit address
     * field before applying patches so only validated WDDM allocations can
     * populate GPU addresses. */
    for (Offset = 0; Offset < Render->CommandLength; Offset += RecordSize)
    {
        PPS4_WDDM_3D_CMD Cmd = (PPS4_WDDM_3D_CMD)(DmaBase + Offset);

        RecordSize = Ps4WddmRecordSize(Cmd, Render->CommandLength - Offset);
        if (RecordSize == 0UL ||
            Cmd->Magic != PS4_WDDM_3D_CMD_MAGIC ||
            !PS4_WDDM_3D_CMD_VALID_VERSION(Cmd) ||
            !Ps4WddmValidExtLayout(Cmd) ||
            Cmd->Op < PS4_3D_OP_CLEAR_RTV ||
            Cmd->Op > PS4_3D_OP_COPY_MSAA_RGBA8 ||
            ((Cmd->DrawFlags & PS4_3D_DRAW_OCCLUSION) != 0 &&
             Cmd->Op != PS4_3D_OP_DRAW) ||
            ((Cmd->DrawFlags & PS4_3D_DRAW_SO_STATS) != 0 &&
             (Cmd->Op != PS4_3D_OP_DRAW || !PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd))))
        {
            return STATUS_INVALID_PARAMETER;
        }

        if (Cmd->Op >= PS4_3D_OP_BO_CLEAR_RTV &&
            Cmd->Op <= PS4_3D_OP_BO_COPY_2D)
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;

            Status = Ps4TranslateBo3dCmd(Context, KmdDevice, PsGetCurrentProcessId(), Cmd);
            if (!NT_SUCCESS(Status))
                return Status;
            continue;
        }
        if (PS4_WDDM_3D_CMD_HAS_EXT(Cmd))
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            if (Context == NULL || !Context->WddmDma.Enabled ||
                (Ps4WddmHasExtSrvs(Cmd) && !Context->Hw.Gfx3d.ExperimentalSrvExtEnabled) ||
                (Ps4WddmScratchRing(Cmd) != NULL && !Context->Hw.Gfx3d.ShaderScratchEnabled))
                return STATUS_NOT_SUPPORTED;
        }
        if ((Cmd->DrawFlags & (PS4_3D_DRAW_HTILE | PS4_3D_DRAW_HTILE_RESET)) != 0UL)
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            ULONGLONG HtileOffset, HtileBytes;

            if (Context == NULL || !Context->WddmDma.Enabled || !Context->Hw.Gfx3d.HtileEnabled)
                return STATUS_NOT_SUPPORTED;
            if (!Ps4WddmRecordHtile(Cmd, &HtileOffset, &HtileBytes))
                return STATUS_INVALID_PARAMETER;
        }
        if (Ps4WddmHasPsUavs(Cmd))
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            if (Context == NULL || !Context->WddmDma.Enabled || !Context->Hw.Gfx3d.ExperimentalPsUavsEnabled)
                return STATUS_NOT_SUPPORTED;
        }
        if (Cmd->Op == PS4_3D_OP_REDUCE_OCCLUSION)
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            if (Context == NULL || !Context->WddmDma.Enabled || !Context->Hw.Gfx3d.DrawPredicateProbePassed)
                return STATUS_NOT_SUPPORTED;
            if (Cmd->CopyWidth > PS4_3D_OCCLUSION_REDUCE_MAX_RECORDS ||
                (Cmd->CopyHeight & ~PS4_3D_OCCLUSION_REDUCE_ACCUMULATE))
                return STATUS_INVALID_PARAMETER;
        }
        if (PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd))
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            NTSTATUS Status;
            if (Context == NULL || !Context->WddmDma.Enabled || !Context->Hw.Gfx3d.MsaaResolveProbePassed)
                return STATUS_NOT_SUPPORTED;
            Status = Ps4CheckMsaaTargets(&Context->Hw.Gfx3d, Cmd);
            if (!NT_SUCCESS(Status))
                return Status;
        }
        if (Cmd->Op == PS4_3D_OP_RESOLVE_RGBA8 || Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8)
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            ULONGLONG Src, Dst;
            if (Context == NULL || !Context->WddmDma.Enabled || !Context->Hw.Gfx3d.MsaaResolveProbePassed)
                return STATUS_NOT_SUPPORTED;
            if (!Ps4Gfx3dMsaaFormatQualified(&Context->Hw.Gfx3d, Cmd->CopyFormat))
                return STATUS_NOT_SUPPORTED;
            if (Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8 && Ps4WddmIsMsaaDepthFormat(Cmd->CopyFormat) &&
                !Context->Hw.Gfx3d.MsaaDepthProbePassed)
                return STATUS_NOT_SUPPORTED;
            if (!Ps4Gfx7MsaaTransferSpans(Cmd, &Src, &Dst))
                return STATUS_INVALID_PARAMETER;
        }
        if (Cmd->Version & PS4_WDDM_3D_CMD_VERSION_MSAA_SRV)
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            const PS4_3D_EXT_SECTION *Section;

            if (Context == NULL || !Context->WddmDma.Enabled || !Context->Hw.Gfx3d.MsaaResolveProbePassed ||
                !Ps4MsaaSrvsQualified(&Context->Hw.Gfx3d, Cmd->PsSrvs, PS4_3D_MAX_PS_SRVS))
                return STATUS_NOT_SUPPORTED;
            for (Section = Ps4WddmFirstExtSection(Cmd); Section != NULL;
                 Section = Ps4WddmNextExtSection(Cmd, Section))
                if (!Ps4MsaaSrvsQualified(&Context->Hw.Gfx3d, Ps4WddmExtSrvs(Section), Section->Count))
                    return STATUS_NOT_SUPPORTED;
        }
        if (Cmd->Op == PS4_3D_OP_DRAW || Cmd->Op == PS4_3D_OP_DISPATCH)
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            if (Context != NULL && !Ps4RecordImageFormatsQualified(&Context->Hw.Gfx3d, Cmd))
                return STATUS_NOT_SUPPORTED;
        }
        if (PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd))
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            if (Context == NULL || !Context->WddmDma.Enabled || !Context->Hw.Gfx3d.SeparateVsSrvsProbePassed)
                return STATUS_NOT_SUPPORTED;
        }
        if (PS4_WDDM_3D_CMD_HAS_SO(Cmd))
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            if (Context == NULL || !Context->WddmDma.Enabled || !Context->Hw.Gfx3d.CompiledVsSoProbePassed)
                return STATUS_NOT_SUPPORTED;
            if ((PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS ||
                 PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd)) &&
                !Context->Hw.Gfx3d.MultiSlotSoProbePassed)
                return STATUS_NOT_SUPPORTED;
            if ((Ps4WddmSoNeedsGsProbe(Cmd) && !Context->Hw.Gfx3d.GsSoProbePassed) ||
                ((Cmd->DrawFlags & PS4_3D_DRAW_SO_STATS) != 0 && !Context->Hw.Gfx3d.SoStatsProbePassed))
                return STATUS_NOT_SUPPORTED;
            if (!Ps4WddmValidSoDrawShape(Cmd, FALSE))
                return STATUS_INVALID_PARAMETER;
        }
        if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd))
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            if (Context == NULL || !Context->WddmDma.Enabled ||
                !Context->Hw.Gfx3d.DrawAutoProbePassed)
                return STATUS_NOT_SUPPORTED;
            if (!Ps4WddmValidDrawAutoShape(Cmd, FALSE))
                return STATUS_INVALID_PARAMETER;
        }
        if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            if (Context == NULL || !Context->WddmDma.Enabled ||
                !Ps4WddmTessQualified(Cmd, Context->Hw.Gfx3d.TessProbePassed, Context->Hw.Gfx3d.TessGsProbePassed))
                return STATUS_NOT_SUPPORTED;
            if (!Ps4WddmValidTessDrawShape(Cmd, FALSE))
                return STATUS_INVALID_PARAMETER;
        }
        if (PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd))
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;
            if (Context == NULL || !Context->WddmDma.Enabled || !Context->Hw.Gfx3d.MsaaDepthProbePassed)
                return STATUS_NOT_SUPPORTED;
            if (!Ps4Gfx7DsvMsaaLayout(Cmd, &Layout) ||
                (PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) &&
                 (!PS4_WDDM_3D_CMD_HAS_MRT(Cmd) || Cmd->RtvFormat != PS4_3D_FMT_UNKNOWN) &&
                 (Cmd->DsvWidth != Cmd->RtvWidth || Cmd->DsvHeight != Cmd->RtvHeight)))
                return STATUS_INVALID_PARAMETER;
        }
        if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd))
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            if (Context == NULL || !Context->WddmDma.Enabled || !Context->Hw.Gfx3d.DrawPredicateProbePassed ||
                ((Cmd->Op == PS4_3D_OP_DISPATCH || Cmd->Op == PS4_3D_OP_RESOLVE_RGBA8) &&
                 !Context->Hw.Gfx3d.DispatchPredicateProbePassed) ||
                (PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd) && !Context->Hw.Gfx3d.ResourcePredicateProbePassed) ||
                ((Cmd->Op == PS4_3D_OP_COPY_LINEAR || Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8) &&
                 !Context->Hw.Gfx3d.LinearCopyPredicateProbePassed) ||
                (Cmd->Op == PS4_3D_OP_COPY_2D && !Context->Hw.Gfx3d.RectCopyPredicateProbePassed))
                return STATUS_NOT_SUPPORTED;
        }

        Ps4Zero3dCmdAddresses(Cmd);

        if (Cmd->Op == PS4_3D_OP_BLT_VOLUME_SLICE)
        {
            ULONGLONG SrcBytes, DstBytes;
            if (!Ps4Gfx3dVolumeBlitSpans(Cmd, &SrcBytes, &DstBytes))
                return STATUS_INVALID_PARAMETER;
        }

        if (Cmd->Op == PS4_3D_OP_COPY_FROM_BO)
        {
            PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
            PS4_GPU_ALLOC SrcAlloc;
            ULONGLONG LastGfxFence = 0ULL;
            ULONGLONG WaitMemGpuAddr = 0ULL;
            ULONG WaitMemRef = 0UL;
            ULONGLONG SrcRight;
            ULONGLONG SrcBottom;
            ULONGLONG SrcSpan;

            Cmd->ClearUavUint[0] = 0UL;
            Cmd->ClearUavUint[1] = 0UL;
            Cmd->ClearUavUint[2] = 0UL;
            Cmd->ClearUavUint[3] = 0UL;

            if (Context == NULL || !Context->Hw.Initialized)
                return STATUS_DEVICE_NOT_READY;

            if (Cmd->SrcWidth == 0UL ||
                Cmd->CopyBpp != 4UL ||
                Cmd->CopyWidth == 0UL || Cmd->CopyHeight == 0UL ||
                Cmd->CopyWidth > 16384UL || Cmd->CopyHeight > 16384UL ||
                Cmd->SrcX < 0 || Cmd->SrcY < 0 ||
                Cmd->DstX < 0 || Cmd->DstY < 0)
            {
                return STATUS_INVALID_PARAMETER;
            }

            SrcRight = (ULONGLONG)(ULONG)Cmd->SrcX + (ULONGLONG)Cmd->CopyWidth;
            SrcBottom = (ULONGLONG)(ULONG)Cmd->SrcY + (ULONGLONG)Cmd->CopyHeight;
            if (SrcRight > 16384ULL || SrcBottom > 16384ULL ||
                (ULONGLONG)Cmd->SrcPitchBytes < SrcRight * 4ULL)
            {
                return STATUS_INVALID_PARAMETER;
            }
            SrcSpan = SrcBottom * (ULONGLONG)Cmd->SrcPitchBytes;

            Status = Ps4HwAcquireBoEx(&Context->Hw,
                                      Cmd->SrcWidth,
                                      PsGetCurrentProcessId(),
                                      KmdDevice,
                                      &SrcAlloc,
                                      &LastGfxFence);
            if (!NT_SUCCESS(Status))
                return Status;

            if (SrcAlloc.GpuMcAddr == 0ULL || SrcSpan > SrcAlloc.Size)
            {
                Ps4HwReleaseBo(&Context->Hw, Cmd->SrcWidth, PS4_HW_RING_NONE, 0ULL);
                return STATUS_INVALID_PARAMETER;
            }

            Status = Ps4HwPrepareWaitGfxForSdma(&Context->Hw,
                                                LastGfxFence,
                                                &WaitMemGpuAddr,
                                                &WaitMemRef);
            Ps4HwReleaseBo(&Context->Hw, Cmd->SrcWidth, PS4_HW_RING_NONE, 0ULL);
            if (!NT_SUCCESS(Status))
                return Status;

            Cmd->SrcAddress = SrcAlloc.GpuMcAddr;
            Cmd->ClearUavUint[0] = (ULONG)(WaitMemGpuAddr & 0xFFFFFFFFULL);
            Cmd->ClearUavUint[1] = (ULONG)(WaitMemGpuAddr >> 32);
            Cmd->ClearUavUint[2] = WaitMemRef;
        }
    }

    Offset = 0;
    for (i = 0; i < Render->PatchLocationListInSize; ++i)
    {
        D3DDDI_PATCHLOCATIONLIST Patch = Render->pPatchLocationListIn[i];
        D3DDDI_PATCHLOCATIONLIST *PatchOut = &Render->pPatchLocationListOut[i];
        const DXGK_ALLOCATIONLIST *Allocation;
        PSOFTGPU_OPENALLOC Open;
        const PS4_WDDM_3D_CMD *Cmd;
        UINT RecordOffset;
        BOOLEAN IsWriteTarget = FALSE;
        BOOLEAN IsDsvSlot = FALSE;
        ULONGLONG RequiredSpan = 0ULL;
        ULONGLONG Placement = 0ULL;

        if (Patch.AllocationIndex >= Render->AllocationListSize)
            return STATUS_INVALID_PARAMETER;

        if (Patch.PatchOffset > Render->CommandLength - sizeof(ULONGLONG) ||
            (Patch.PatchOffset & 7U) != 0)
        {
            return STATUS_INVALID_USER_BUFFER;
        }

        /* The records are validated, so their sizes lead to the patched one. */
        if (Patch.PatchOffset < Offset)
            Offset = 0;
        for (;;)
        {
            Cmd = (const PS4_WDDM_3D_CMD *)(DmaBase + Offset);
            RecordOffset = Patch.PatchOffset - Offset;
            if (RecordOffset < Cmd->Size)
                break;
            Offset += Cmd->Size;
        }
        if (!Ps4IsValid3dPatchSlot(Cmd, RecordOffset, &IsWriteTarget, &IsDsvSlot))
            return STATUS_INVALID_PARAMETER;

        Allocation = &Render->pAllocationList[Patch.AllocationIndex];
        Open = (PSOFTGPU_OPENALLOC)Allocation->hDeviceSpecificAllocation;
        Status = Ps4Validate3dOpenAllocation(KmdDevice, Open);
        if (!NT_SUCCESS(Status))
            return Status;

        if (Cmd->Op >= PS4_3D_OP_BO_CLEAR_RTV &&
            Cmd->Op <= PS4_3D_OP_BO_COPY_2D)
        {
            return STATUS_INVALID_PARAMETER;
        }
        if (Cmd->Op == PS4_3D_OP_COPY_FROM_BO &&
            RecordOffset != FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress))
        {
            return STATUS_INVALID_PARAMETER;
        }
        if (Cmd->Op == PS4_3D_OP_BLT_VOLUME_SLICE &&
            ((RecordOffset != FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress) &&
              RecordOffset != FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress)) ||
             (Patch.AllocationOffset & 255U) != 0))
        {
            return STATUS_INVALID_PARAMETER;
        }
        if (IsWriteTarget)
        {
            /* RTV and Dst always write; DSV requires WriteOperation for CLEAR_DSV
             * and any DRAW with depth writes or stencil enabled. */
            BOOLEAN RequiresWrite = (!IsDsvSlot ||
                                     Cmd->Op == PS4_3D_OP_CLEAR_DSV ||
                                     (Cmd->DrawFlags & (PS4_3D_DRAW_HTILE |
                                                        PS4_3D_DRAW_DEPTH_WRITE |
                                                        PS4_3D_DRAW_STENCIL_ENABLE)) != 0);
            if (RequiresWrite && !Allocation->WriteOperation)
                return STATUS_INVALID_PARAMETER;
            if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd) && !IsDsvSlot &&
                RecordOffset != FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress) &&
                (Patch.AllocationOffset & 255U) != 0)
            {
                return STATUS_INVALID_PARAMETER;
            }
        }

        if (!Ps4Compute3dPatchSpan(Cmd, RecordOffset, Patch.AllocationOffset, &RequiredSpan))
            return STATUS_INVALID_PARAMETER;

        if ((Cmd->Op == PS4_3D_OP_TIMESTAMP ||
             (Cmd->Op == PS4_3D_OP_DRAW &&
              (Cmd->DrawFlags & (PS4_3D_DRAW_OCCLUSION | PS4_3D_DRAW_SO_STATS)) != 0)) &&
            RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress) &&
            (Patch.AllocationOffset & 7U) != 0)
        {
            return STATUS_INVALID_PARAMETER;
        }
        if (Cmd->Op == PS4_3D_OP_REDUCE_OCCLUSION &&
            (Patch.AllocationOffset & ((RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress)) ? 7U : 3U)))
            return STATUS_INVALID_PARAMETER;

        if (Ps4IsCsCounterPatchSlot(Cmd, RecordOffset) && (Patch.AllocationOffset & 3U) != 0)
            return STATUS_INVALID_PARAMETER;

        if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) &&
            RecordOffset == PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd) &&
            (Patch.AllocationOffset & (sizeof(ULONG) - 1U)) != 0)
            return STATUS_INVALID_PARAMETER;

        if (PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(Cmd) &&
            RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, PipelineStatsAddress) &&
            (Patch.AllocationOffset & 7U) != 0)
            return STATUS_INVALID_PARAMETER;

        if ((ULONGLONG)Patch.AllocationOffset > (ULONGLONG)Open->Size ||
            RequiredSpan > (ULONGLONG)Open->Size - (ULONGLONG)Patch.AllocationOffset)
        {
            return STATUS_INVALID_PARAMETER;
        }

        Status = SoftGpuResolveRenderPlacement(Device, Allocation, &Patch, Open, &Placement);
        if (!NT_SUCCESS(Status))
            return Status;

        RtlZeroMemory(PatchOut, sizeof(*PatchOut));
        PatchOut->AllocationIndex = Patch.AllocationIndex;
        PatchOut->AllocationOffset = Patch.AllocationOffset;
        PatchOut->PatchOffset = Patch.PatchOffset;
        *(ULONGLONG UNALIGNED *)(DmaBase + Patch.PatchOffset) = Placement;
    }

    Render->pDmaBuffer = DmaBase + Render->CommandLength;
    Render->pPatchLocationListOut += Render->PatchLocationListInSize;
    Render->MultipassOffset = 0;
    return STATUS_SUCCESS;
}

/* Tell the submission where the records are mapped, so that it need not map them again. */
static VOID
Ps4AttachDmaView(
    _Inout_ PDXGKARG_RENDER Render,
    _In_ const UCHAR *DmaBase)
{
    PPS4_WDDM_DMA_VIEW View = Render->pDmaBufferPrivateData;

    if (View == NULL || Render->DmaBufferPrivateDataSize < sizeof(*View))
        return;

    View->Magic = PS4_WDDM_DMA_VIEW_MAGIC;
    View->Bytes = Render->CommandLength;
    View->Phys = Render->DmaBufferPhysicalAddress;
    View->Va = DmaBase;
    Render->pDmaBufferPrivateData = View + 1;
    Render->DmaBufferPrivateDataSize -= sizeof(*View);
}

NTSTATUS
SoftGpuPlatformRender(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ struct _SOFTGPU_KMD_DEVICE *KmdDevice,
    _Inout_ PDXGKARG_RENDER Render)
{
    PPS4GPU_CONTEXT Context = Device != NULL ? (PPS4GPU_CONTEXT)Device->PlatformContext : NULL;
    const ULONGLONG Begin = Context != NULL ? Ps4WddmTimesBegin(&Context->WddmDma) : 0ULL;
    const UCHAR *DmaBase = Render != NULL ? Render->pDmaBuffer : NULL;
    const NTSTATUS Status = Ps4RenderP43d(Device, KmdDevice, Render);

    if (NT_SUCCESS(Status))
        Ps4AttachDmaView(Render, DmaBase);
    if (Begin != 0ULL)
        InterlockedAdd64(&Context->WddmDma.Times.RenderTicks,
                         (LONG64)(Ps4WddmTimesBegin(&Context->WddmDma) - Begin));
    return Status;
}

NTSTATUS
SoftGpuPlatformSubmitCommand(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGKARG_SUBMITCOMMAND *SubmitCommand)
{
    PPS4GPU_CONTEXT Context;

    if (Device == NULL || Device->PlatformContext == NULL || SubmitCommand == NULL)
        return STATUS_NOT_SUPPORTED;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (!Context->WddmDma.Enabled)
        return STATUS_NOT_SUPPORTED;

    if (Device->LocalMemory != NULL)
    {
        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(&Context->Hw.Gmc);
    }
    return Ps4WddmDmaSubmitCommand(&Context->WddmDma, Device, SubmitCommand);
}

#if defined(SOFTGPU_PLATFORM_VIRTUAL_SUBMIT)
NTSTATUS
SoftGpuPlatformSubmitCommandVirtual(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ PSOFTGPU_CONTEXT Context,
    _In_ const SOFTGPU_GPUVA_ROOT *Root,
    _In_ const DXGKARG_SUBMITCOMMANDVIRTUAL *SubmitCommand)
{
    PPS4GPU_CONTEXT Platform;

    if (Device == NULL || Device->PlatformContext == NULL ||
        Context == NULL || Root == NULL || SubmitCommand == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    Platform = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (!Platform->WddmDma.Enabled)
        return STATUS_NOT_SUPPORTED;
    return Ps4WddmDmaSubmitCommandVirtual(
        &Platform->WddmDma, Device, Context, Root, SubmitCommand);
}
#endif

#if defined(SOFTGPU_PLATFORM_PREEMPT_COMMAND)
/* Without SDMA firmware, or after a startup quarantine, every packet runs on
 * the software ring in ps4softgpu, which then owns preemption and reset. */
static BOOLEAN
Ps4GpuSoftwareQueueOnly(
    _In_ const PS4GPU_CONTEXT *Context)
{
    return !Context->WddmDma.Initialized || Context->StartupDmaQuarantined;
}

NTSTATUS
SoftGpuPlatformPreemptCommand(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGKARG_PREEMPTCOMMAND *PreemptCommand)
{
    PPS4GPU_CONTEXT Context;

    if (Device == NULL || Device->PlatformContext == NULL ||
        PreemptCommand == NULL)
        return STATUS_INVALID_PARAMETER;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Ps4GpuSoftwareQueueOnly(Context))
        return STATUS_NOT_SUPPORTED;
    return Ps4WddmDmaPreemptCommand(&Context->WddmDma, Device, PreemptCommand);
}

NTSTATUS
SoftGpuPlatformQueryDependentEngineGroup(
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ DXGKARG_QUERYDEPENDENTENGINEGROUP *QueryDependentEngineGroup)
{
    if (Device == NULL || QueryDependentEngineGroup == NULL ||
        QueryDependentEngineGroup->NodeOrdinal != SOFTGPU_NODE_3D ||
        QueryDependentEngineGroup->EngineOrdinal != 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    QueryDependentEngineGroup->DependentNodeOrdinalMask =
        1ULL << SOFTGPU_NODE_3D;
    return STATUS_SUCCESS;
}

NTSTATUS
SoftGpuPlatformQueryEngineStatus(
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ DXGKARG_QUERYENGINESTATUS *QueryEngineStatus)
{
    PPS4GPU_CONTEXT Context;

    if (Device == NULL || QueryEngineStatus == NULL ||
        QueryEngineStatus->NodeOrdinal != SOFTGPU_NODE_3D ||
        QueryEngineStatus->EngineOrdinal != 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Context == NULL)
        return STATUS_DEVICE_NOT_READY;
    QueryEngineStatus->EngineStatus.Value = 0;
    QueryEngineStatus->EngineStatus.Responsive =
        Ps4GpuSoftwareQueueOnly(Context) ||
        Ps4WddmDmaEngineResponsive(&Context->WddmDma) ? 1U : 0U;
    return STATUS_SUCCESS;
}

NTSTATUS
SoftGpuPlatformResetEngine(
    _Inout_ PSOFTGPU_DEVICE Device,
    _Inout_ DXGKARG_RESETENGINE *ResetEngine)
{
    PPS4GPU_CONTEXT Context;

    if (Device == NULL || ResetEngine == NULL)
        return STATUS_INVALID_PARAMETER;
    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Context == NULL)
        return STATUS_DEVICE_NOT_READY;
    if (Ps4GpuSoftwareQueueOnly(Context))
        return STATUS_NOT_SUPPORTED;
    return Ps4WddmDmaResetEngine(&Context->WddmDma, Device, ResetEngine);
}
#endif

#if defined(SOFTGPU_PLATFORM_CANCEL_COMMAND)
NTSTATUS
SoftGpuPlatformCancelCommand(
    _Inout_ PSOFTGPU_DEVICE Device,
    _In_ const DXGKARG_CANCELCOMMAND *CancelCommand)
{
    PPS4GPU_CONTEXT Context;

    if (Device == NULL || Device->PlatformContext == NULL ||
        CancelCommand == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    return Ps4WddmDmaCancelCommand(&Context->WddmDma, CancelCommand);
}
#endif

BOOLEAN
SoftGpuPlatformInterruptRoutine(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PPS4GPU_CONTEXT Context;
    PDXGK_INTERFACE DxgkIf = NULL;

    if (Device == NULL || Device->PlatformContext == NULL)
        return FALSE;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (!Context->Hw.Ih.Initialized || !Context->Hw.Ih.Enabled)
        return FALSE;

    if (Ps4IhIsr(&Context->Hw.Ih))
    {
        if (Device->DxgkInterface.DxgkCbQueueDpc != NULL &&
            Device->DxgkInterface.DeviceHandle != NULL)
        {
            DxgkIf = &Device->DxgkInterface;
        }
        else if (Context->DxgkInterface.DxgkCbQueueDpc != NULL &&
                 Context->DxgkInterface.DeviceHandle != NULL)
        {
            DxgkIf = &Context->DxgkInterface;
        }

        if (DxgkIf != NULL)
            DxgkIf->DxgkCbQueueDpc(DxgkIf->DeviceHandle);

        return TRUE;
    }

    return FALSE;
}

VOID
SoftGpuPlatformDpcRoutine(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PPS4GPU_CONTEXT Context;
    BOOLEAN Vsync = FALSE;

    if (Device == NULL || Device->PlatformContext == NULL)
        return;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    if (Context->Hw.Ih.Initialized && Context->Hw.Ih.Enabled)
        Vsync = Ps4IhDpc(&Context->Hw.Ih);

    if (Vsync)
    {
        /* Let dxgkrnl drain the VBlank before this DPC builds more command buffers. */
        SoftGpuPlatformNotifyVsync(Device, TRUE);
        Ps4WddmDmaKickRetire(&Context->WddmDma);
    }
    else if (Context->WddmDma.Enabled)
    {
        Ps4WddmDmaProcessDpc(&Context->WddmDma, Device);
    }
}
#endif

#if defined(SOFTGPU_PLATFORM_RESET_HOOK)
NTSTATUS
SoftGpuPlatformResetFromTimeout(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PPS4GPU_CONTEXT Context;
    NTSTATUS Status;

    if (Device == NULL || Device->PlatformContext == NULL ||
        InterlockedCompareExchange(&Ps4WarmDmaSealed, 0, 0) != 0)
        return STATUS_DEVICE_NOT_READY;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    KeWaitForSingleObject(&Context->UvdLock, Executive, KernelMode, FALSE, NULL);
    Status = Ps4GpuCloseUvdSessions(Context, NULL, NULL);
    KeReleaseMutex(&Context->UvdLock, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;
    return Ps4WddmDmaResetFromTimeout(&Context->WddmDma, Device,
                                     &Context->Hw.Gfx, &Context->Hw.Sdma);
}

NTSTATUS
SoftGpuPlatformRestartFromTimeout(
    _Inout_ PSOFTGPU_DEVICE Device)
{
    PPS4GPU_CONTEXT Context;

    if (Device == NULL || Device->PlatformContext == NULL ||
        InterlockedCompareExchange(&Ps4WarmDmaSealed, 0, 0) != 0)
        return STATUS_DEVICE_NOT_READY;

    Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    return Ps4WddmDmaRestartFromTimeout(&Context->WddmDma);
}
#endif
