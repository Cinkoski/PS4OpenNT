/*
 * PROJECT:     PS4 GPU shared hardware model contract
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Shared PCI, target and firmware-family identity for LiberNT
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#ifndef PS4GPU_MODEL_H
#define PS4GPU_MODEL_H

#define PS4GPU_CORE_MODEL_ABI_VERSION       1u

#define PS4GPU_PCI_VENDOR_AMD               0x1002u
#define PS4GPU_PCI_DEVICE_LIVERPOOL_FAT     0x9920u
#define PS4GPU_PCI_DEVICE_LIVERPOOL_PLUS    0x9922u
#define PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH 0x9923u
#define PS4GPU_PCI_DEVICE_GLADIUS           0x9924u

#define PS4GPU_CPU_SIGNATURE_LIVERPOOL_REFRESH 0x00710FC0u

#define PS4GPU_CORE_LIBERNT_WDDM_LEVEL       3200u
#define PS4GPU_CORE_LIBERNT_WDDM_DDI_VERSION 0x11007u

#if defined(REACTOS_WDDM_TARGET_LEVEL) && \
    (REACTOS_WDDM_TARGET_LEVEL != PS4GPU_CORE_LIBERNT_WDDM_LEVEL)
#error "PS4GPU model and LiberNT WDDM target level disagree"
#endif
#if defined(REACTOS_WDDM_TARGET_INTERFACE_VERSION) && \
    (REACTOS_WDDM_TARGET_INTERFACE_VERSION != PS4GPU_CORE_LIBERNT_WDDM_DDI_VERSION)
#error "PS4GPU model and LiberNT WDDM DDI version disagree"
#endif

typedef enum _PS4GPU_CORE_ADAPTER_KIND
{
    PS4GPU_CORE_ADAPTER_NONE = 0,
    PS4GPU_CORE_ADAPTER_LIBERNT = 1
} PS4GPU_CORE_ADAPTER_KIND;

typedef enum _PS4GPU_CORE_CLIENT_ARCH
{
    PS4GPU_CORE_CLIENT_ARCH_NONE = 0,
    PS4GPU_CORE_CLIENT_ARCH_AMD64 = (1 << 0),
    PS4GPU_CORE_CLIENT_ARCH_I386_WOW64 = (1 << 1)
} PS4GPU_CORE_CLIENT_ARCH;

typedef enum _PS4GPU_CORE_API_TARGET
{
    PS4GPU_CORE_API_TARGET_NONE = 0,
    PS4GPU_CORE_API_TARGET_D3D9 = (1 << 0),
    PS4GPU_CORE_API_TARGET_D3D10 = (1 << 1),
    PS4GPU_CORE_API_TARGET_D3D11 = (1 << 2),
    PS4GPU_CORE_API_TARGET_OPENGL1 = (1 << 3),
    PS4GPU_CORE_API_TARGET_OPENGL2 = (1 << 4),
    PS4GPU_CORE_API_TARGET_OPENGL3 = (1 << 5),
    PS4GPU_CORE_API_TARGET_H264_DECODE = (1 << 6),
    PS4GPU_CORE_API_TARGET_H264_ENCODE = (1 << 7)
} PS4GPU_CORE_API_TARGET;

typedef enum _PS4GPU_CORE_MODEL
{
    Ps4GpuCoreModelUnknown = 0,
    Ps4GpuCoreModelLiverpoolFat = 1,
    Ps4GpuCoreModelLiverpoolPlus = 2,
    Ps4GpuCoreModelLiverpoolRefresh = 3,
    Ps4GpuCoreModelGladius = 4
} PS4GPU_CORE_MODEL;

typedef enum _PS4GPU_CORE_FIRMWARE_FAMILY
{
    Ps4GpuCoreFirmwareFamilyUnknown = 0,
    Ps4GpuCoreFirmwareFamilyLiverpool = 1,
    Ps4GpuCoreFirmwareFamilyGladius = 2
} PS4GPU_CORE_FIRMWARE_FAMILY;

typedef struct _PS4GPU_CORE_PCI_PROFILE
{
    unsigned short VendorId;
    unsigned short DeviceId;
    unsigned char Model;
    unsigned char FirmwareFamily;
    unsigned char RequiresCpuSignature;
    unsigned char RequiresExternalFirmware;
    unsigned int CpuSignature;
} PS4GPU_CORE_PCI_PROFILE;

typedef struct _PS4GPU_CORE_BUILD_TARGET
{
    unsigned int WddmLevel;
    unsigned int WddmDdiVersion;
    unsigned int AdapterKind;
    unsigned int ClientArchMask;
    unsigned int ApiMask;
} PS4GPU_CORE_BUILD_TARGET;

static __inline int
Ps4GpuCoreGetBuildTarget(
    PS4GPU_CORE_BUILD_TARGET *Target)
{
    if (Target == 0)
        return 0;

    Target->WddmLevel = PS4GPU_CORE_LIBERNT_WDDM_LEVEL;
    Target->WddmDdiVersion = PS4GPU_CORE_LIBERNT_WDDM_DDI_VERSION;
    Target->AdapterKind = PS4GPU_CORE_ADAPTER_LIBERNT;
    Target->ClientArchMask = PS4GPU_CORE_CLIENT_ARCH_AMD64 |
                             PS4GPU_CORE_CLIENT_ARCH_I386_WOW64;
    Target->ApiMask =
        PS4GPU_CORE_API_TARGET_D3D9 |
        PS4GPU_CORE_API_TARGET_D3D10 |
        PS4GPU_CORE_API_TARGET_D3D11 |
        PS4GPU_CORE_API_TARGET_OPENGL1 |
        PS4GPU_CORE_API_TARGET_OPENGL2 |
        PS4GPU_CORE_API_TARGET_OPENGL3 |
        PS4GPU_CORE_API_TARGET_H264_DECODE |
        PS4GPU_CORE_API_TARGET_H264_ENCODE;
    return 1;
}

static __inline int
Ps4GpuCoreLookupPciProfile(
    unsigned int VendorId,
    unsigned int DeviceId,
    PS4GPU_CORE_PCI_PROFILE *Profile)
{
    PS4GPU_CORE_PCI_PROFILE Result = {0};

    if (Profile == 0)
        return 0;
    *Profile = Result;
    if (VendorId != PS4GPU_PCI_VENDOR_AMD)
        return 0;

    Result.VendorId = (unsigned short)VendorId;
    Result.DeviceId = (unsigned short)DeviceId;

    switch (DeviceId)
    {
    case PS4GPU_PCI_DEVICE_LIVERPOOL_FAT:
        Result.Model = Ps4GpuCoreModelLiverpoolFat;
        Result.FirmwareFamily = Ps4GpuCoreFirmwareFamilyLiverpool;
        Result.RequiresExternalFirmware = 1;
        break;
    case PS4GPU_PCI_DEVICE_LIVERPOOL_PLUS:
        Result.Model = Ps4GpuCoreModelLiverpoolPlus;
        Result.FirmwareFamily = Ps4GpuCoreFirmwareFamilyLiverpool;
        Result.RequiresExternalFirmware = 1;
        break;
    case PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH:
        Result.Model = Ps4GpuCoreModelLiverpoolRefresh;
        Result.FirmwareFamily = Ps4GpuCoreFirmwareFamilyLiverpool;
        Result.RequiresCpuSignature = 1;
        Result.RequiresExternalFirmware = 1;
        Result.CpuSignature = PS4GPU_CPU_SIGNATURE_LIVERPOOL_REFRESH;
        break;
    case PS4GPU_PCI_DEVICE_GLADIUS:
        Result.Model = Ps4GpuCoreModelGladius;
        Result.FirmwareFamily = Ps4GpuCoreFirmwareFamilyGladius;
        Result.RequiresExternalFirmware = 1;
        break;
    default:
        return 0;
    }

    *Profile = Result;
    return 1;
}

static __inline int
Ps4GpuCoreProfileMatchesCpu(
    const PS4GPU_CORE_PCI_PROFILE *Profile,
    unsigned int CpuSignature)
{
    return Profile != 0 &&
           (!Profile->RequiresCpuSignature ||
            Profile->CpuSignature == CpuSignature);
}

static __inline int
Ps4GpuCoreIsLiberntTarget(
    unsigned int VendorId,
    unsigned int DeviceId)
{
    PS4GPU_CORE_PCI_PROFILE Profile;

    return Ps4GpuCoreLookupPciProfile(VendorId, DeviceId, &Profile) &&
           (Profile.Model == Ps4GpuCoreModelLiverpoolRefresh ||
            Profile.Model == Ps4GpuCoreModelGladius);
}

#endif /* PS4GPU_MODEL_H */
