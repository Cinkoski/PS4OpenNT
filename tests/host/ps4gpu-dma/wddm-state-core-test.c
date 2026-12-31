/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Exercise PS4 WDDM page-table adoption and virtual DMA ownership
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

typedef void VOID;
typedef void *PVOID;
typedef size_t SIZE_T, *PSIZE_T;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int BOOLEAN;

#ifndef NULL
#define NULL ((void *)0)
#endif
#define TRUE 1
#define FALSE 0
#define _In_
#define _In_opt_
#define _Inout_
#define _Out_
#define _In_reads_(count)
#define __inline inline

#include "ps4_wddm_state_core.h"
#include "ps4gpu_model.h"

int main(void)
{
    int ProcessA, ProcessB;
    PS4_WDDM_TABLE_OWNER Owners[2] = {{0}};
    PS4_WDDM_SLOT_STATE SlotState = Ps4WddmSlotFree;
    PS4GPU_CORE_BUILD_TARGET BuildTarget;
    PS4GPU_CORE_PCI_PROFILE Profile;
    PVOID Copy, Stored = NULL;
    SIZE_T StoredSize = 0;

    assert(Ps4GpuCoreGetBuildTarget(&BuildTarget));
    assert(BuildTarget.WddmLevel == PS4GPU_CORE_WDDM_LEVEL);
    assert(BuildTarget.WddmDdiVersion ==
           PS4GPU_CORE_WDDM_DDI_VERSION);
    assert(BuildTarget.AdapterKind == PS4GPU_CORE_ADAPTER_WDDM);
    assert((BuildTarget.ClientArchMask & PS4GPU_CORE_CLIENT_ARCH_AMD64) != 0);
    assert((BuildTarget.ClientArchMask &
            PS4GPU_CORE_CLIENT_ARCH_I386_WOW64) != 0);
    assert((BuildTarget.ApiMask & PS4GPU_CORE_API_TARGET_D3D9) != 0);
    assert((BuildTarget.ApiMask & PS4GPU_CORE_API_TARGET_D3D10) != 0);
    assert((BuildTarget.ApiMask & PS4GPU_CORE_API_TARGET_D3D11) != 0);
    assert((BuildTarget.ApiMask & PS4GPU_CORE_API_TARGET_OPENGL3) != 0);
    assert((BuildTarget.ApiMask & PS4GPU_CORE_API_TARGET_H264_DECODE) != 0);
    assert(!Ps4GpuCoreGetBuildTarget(NULL));

    assert(Ps4GpuCoreLookupPciProfile(
               PS4GPU_PCI_VENDOR_AMD,
               PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH,
               &Profile));
    assert(Profile.Model == Ps4GpuCoreModelLiverpoolRefresh);
    assert(Profile.FirmwareFamily == Ps4GpuCoreFirmwareFamilyLiverpool);
    assert(Profile.RequiresCpuSignature);
    assert(Profile.RequiresExternalFirmware);
    assert(Ps4GpuCoreProfileMatchesCpu(
               &Profile, PS4GPU_CPU_SIGNATURE_LIVERPOOL_REFRESH));
    assert(!Ps4GpuCoreProfileMatchesCpu(
               &Profile, PS4GPU_CPU_SIGNATURE_LIVERPOOL_REFRESH + 1u));
    assert(Ps4GpuCoreIsLiberntTarget(
               PS4GPU_PCI_VENDOR_AMD,
               PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH));

    assert(Ps4GpuCoreLookupPciProfile(
               PS4GPU_PCI_VENDOR_AMD,
               PS4GPU_PCI_DEVICE_GLADIUS,
               &Profile));
    assert(Profile.Model == Ps4GpuCoreModelGladius);
    assert(Profile.FirmwareFamily == Ps4GpuCoreFirmwareFamilyGladius);
    assert(!Profile.RequiresCpuSignature);
    assert(Profile.RequiresExternalFirmware);
    assert(Ps4GpuCoreProfileMatchesCpu(&Profile, 0));
    assert(Ps4GpuCoreIsLiberntTarget(
               PS4GPU_PCI_VENDOR_AMD,
               PS4GPU_PCI_DEVICE_GLADIUS));

    assert(!Ps4GpuCoreLookupPciProfile(
               0x8086, PS4GPU_PCI_DEVICE_GLADIUS, &Profile));
    assert(!Ps4GpuCoreLookupPciProfile(
               PS4GPU_PCI_VENDOR_AMD,
               PS4GPU_PCI_DEVICE_GLADIUS,
               NULL));
    assert(!Ps4GpuCoreLookupPciProfile(
               PS4GPU_PCI_VENDOR_AMD, 0x9999, &Profile));
    assert(Profile.Model == Ps4GpuCoreModelUnknown);
    assert(Profile.FirmwareFamily == Ps4GpuCoreFirmwareFamilyUnknown);
    assert(!Profile.RequiresCpuSignature);
    assert(!Profile.RequiresExternalFirmware);
    assert(!Ps4GpuCoreIsLiberntTarget(
               PS4GPU_PCI_VENDOR_AMD,
               PS4GPU_PCI_DEVICE_LIVERPOOL_FAT));

    assert(Ps4WddmSetSlotState(
               &SlotState, Ps4WddmSlotQueuedHw));
    assert(Ps4WddmSetSlotState(
               &SlotState, Ps4WddmSlotHwInFlight));
    assert(!Ps4WddmSetSlotState(
               &SlotState, Ps4WddmSlotQueuedSoftGpu));
    assert(SlotState == Ps4WddmSlotHwInFlight);
    assert(Ps4WddmSetSlotState(
               &SlotState, Ps4WddmSlotQueuedHw));
    assert(Ps4WddmSetSlotState(
               &SlotState, Ps4WddmSlotQueuedSoftGpu));
    assert(!Ps4WddmSetSlotState(
               &SlotState, Ps4WddmSlotQueuedHw));
    assert(Ps4WddmSetSlotState(
               &SlotState, Ps4WddmSlotFree));
    assert(!Ps4WddmSetSlotState(
               NULL, Ps4WddmSlotQueuedHw));

    assert(Ps4WddmClassifyTableOwnership(
               Owners, 2, &ProcessA, FALSE, 0x400000) ==
           Ps4WddmTableOwnershipAdoptable);

    Owners[0].Process = &ProcessA;
    Owners[0].CoverageBase = 0x400000;
    assert(Ps4WddmClassifyTableOwnership(
               Owners, 2, &ProcessA, FALSE, 0x400000) ==
           Ps4WddmTableOwnershipAdoptable);

    Owners[0].Initialized = TRUE;
    assert(Ps4WddmClassifyTableOwnership(
               Owners, 2, &ProcessA, FALSE, 0x400000) ==
           Ps4WddmTableOwnershipConflict);

    Owners[1] = Owners[0];
    assert(Ps4WddmClassifyTableOwnership(
               Owners, 2, &ProcessA, FALSE, 0x400000) ==
           Ps4WddmTableOwnershipInitialized);

    Owners[1].Process = &ProcessB;
    assert(Ps4WddmClassifyTableOwnership(
               Owners, 2, &ProcessA, FALSE, 0x400000) ==
           Ps4WddmTableOwnershipConflict);

    /* Nothing to wait for. */
    assert(Ps4WddmPlanEngineWait(0, 0, 0, 0x1000) == Ps4WddmEngineWaitNone);
    assert(Ps4WddmPlanEngineWait(7, 7, 0, 0x1000) == Ps4WddmEngineWaitNone);
    assert(Ps4WddmPlanEngineWait(7, 6, 7, 0x1000) == Ps4WddmEngineWaitNone);
    /* An earlier wait does not cover newer work. */
    assert(Ps4WddmPlanEngineWait(8, 6, 7, 0x1000) == Ps4WddmEngineWaitGpu);
    assert(Ps4WddmPlanEngineWait(0xFFFEFFFFULL, 6, 0, 0x1000) == Ps4WddmEngineWaitGpu);
    assert(Ps4WddmPlanEngineWait(0x100000005ULL, 0x100000004ULL, 0, 0x1000) == Ps4WddmEngineWaitGpu);
    /* The ring cannot compare across the wrap of the low half. */
    assert(Ps4WddmPlanEngineWait(0xFFFF0000ULL, 6, 0, 0x1000) == Ps4WddmEngineWaitCpu);
    assert(Ps4WddmPlanEngineWait(0x100000005ULL, 0xFFFFFFFFULL, 0, 0x1000) == Ps4WddmEngineWaitCpu);
    assert(Ps4WddmPlanEngineWait(0x100000005ULL, 0x100000005ULL, 0, 0x1000) == Ps4WddmEngineWaitNone);
    assert(Ps4WddmPlanEngineWait(7, 6, 0, 0) == Ps4WddmEngineWaitCpu);
    assert(Ps4WddmPlanEngineWait(7, 6, 0, 0x1002) == Ps4WddmEngineWaitCpu);

    Copy = &ProcessA;
    Ps4WddmClaimVirtualDmaCopy(&Stored, &StoredSize, &Copy, 0x1000);
    assert(Copy == NULL && Stored == &ProcessA && StoredSize == 0x1000);
    assert(Ps4WddmTakeVirtualDmaCopy(&Stored, &StoredSize) == &ProcessA);
    assert(Stored == NULL && StoredSize == 0);
    assert(Ps4WddmTakeVirtualDmaCopy(&Stored, &StoredSize) == NULL);

    Copy = &ProcessB;
    Stored = &ProcessA;
    StoredSize = 0x1000;
    Ps4WddmClaimVirtualDmaCopy(&Stored, &StoredSize, &Copy, 0x2000);
    assert(Copy == &ProcessB && Stored == &ProcessA && StoredSize == 0x1000);
    return 0;
}
