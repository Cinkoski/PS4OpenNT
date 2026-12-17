/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Liverpool/Gladius VCE H.264 engine
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#ifndef UNIT_TEST
#include <ntifs.h>
#include "ps4_fw.h"
#include "ps4_ih.h"
#include "ps4_log.h"
#else
#include "ntddk.h"
#ifndef STATUS_INTEGER_OVERFLOW
#define STATUS_INTEGER_OVERFLOW ((NTSTATUS)0xC0000095)
#endif
#endif
#include "ps4_vce.h"
#include "ps4_vce_vectors.h"
#include "ps4_vce_sps.h"

#define PS4_VCE_PCI_VENDOR                  0x1002UL
#define PS4_VCE_PCI_LIVERPOOL              0x9923UL
#define PS4_VCE_PCI_GLADIUS                0x9924UL

#define PS4_VCE_SYS_INT_EN                 0x8340UL
#define PS4_VCE_SYS_INT_ACK                0x8341UL
#define PS4_VCE_STATUS                     0x8001UL
#define PS4_VCE_VCPU_CNTL                  0x8005UL
#define PS4_VCE_CACHE_OFFSET0              0x8009UL
#define PS4_VCE_CACHE_SIZE0                0x800AUL
#define PS4_VCE_CACHE_OFFSET1              0x800BUL
#define PS4_VCE_CACHE_SIZE1                0x800CUL
#define PS4_VCE_CACHE_OFFSET2              0x800DUL
#define PS4_VCE_CACHE_SIZE2                0x800EUL
#define PS4_VCE_RB_BASE_LO                 0x8060UL
#define PS4_VCE_RB_BASE_HI                 0x8061UL
#define PS4_VCE_RB_SIZE                    0x8062UL
#define PS4_VCE_RB_RPTR                    0x8063UL
#define PS4_VCE_RB_WPTR                    0x8064UL
#define PS4_VCE_RB_ARB_CTRL                0x809FUL
#define PS4_VCE_CLOCK_GATING_A             0x80BEUL
#define PS4_VCE_CLOCK_GATING_B             0x80BFUL
#define PS4_VCE_UENC_CLOCK_GATING          0x816FUL
#define PS4_VCE_UENC_REG_CLOCK_GATING      0x8170UL
#define PS4_VCE_LMI_STATUS                 0x83A7UL
#define PS4_VCE_LMI_CTRL                   0x83A6UL
#define PS4_VCE_LMI_CTRL2                  0x839DUL
#define PS4_VCE_LMI_SWAP_CNTL              0x83ADUL
#define PS4_VCE_LMI_SWAP_CNTL1             0x83AEUL
#define PS4_VCE_LMI_VM_CTRL                0x83A8UL
#define PS4_VCE_LMI_CACHE_CTRL             0x83BDUL
#define PS4_VCE_LMI_VCPU_CACHE_BAR         0x8397UL
#define PS4_VCE_SOFT_RESET                 0x8048UL
#define PS4_VCE_STATUS_READY               0x00000002UL
#define PS4_VCE_STATUS_BUSY_MASK           0x00000138UL
#define PS4_VCE_LMI_DRAINED                0x0000037FUL
#define PS4_VCE_LMI_STALLED                0x00000240UL

#define PS4_VCE_SRBM_SOFT_RESET            0x0398UL
#define PS4_VCE_WAIT_POLLS                 100000UL
#define PS4_VCE_WAIT_STEP_US               10UL
#define PS4_VCE_WAIT_TIMEOUT_100NS         10000000ULL

#define PS4_VCE_RB_BASE_LO2                0x805BUL
#define PS4_VCE_RB_BASE_HI2                0x805CUL
#define PS4_VCE_RB_SIZE2                   0x805DUL
#define PS4_VCE_RB_RPTR2                   0x805EUL
#define PS4_VCE_RB_WPTR2                   0x805FUL
#define PS4_VCE_GLADIUS_SYS_INT_EN         0x8540UL
#define PS4_VCE_GLADIUS_LMI_CTRL           0x85A6UL
#define PS4_VCE_GLADIUS_LMI_STATUS         0x85A7UL
#define PS4_VCE_GLADIUS_LMI_CTRL2          0x859DUL
#define PS4_VCE_GLADIUS_SWAP               0x85A8UL
#define PS4_VCE_GLADIUS_CACHE_BAR          0x8597UL

C_ASSERT(PS4_VCE_UPLOAD_BYTES == sizeof(PS4_VCE_UPLOAD_HEADER));
C_ASSERT(sizeof(PS4_VCE_RING_BATCH) == PS4_VCE_RING_BATCH_DWORDS * sizeof(ULONG));

static ULONG
Ps4VceAlignUp(ULONG Value, ULONG Alignment)
{
    const ULONG Mask = Alignment - 1;
    return (Value & ~Mask) + ((Value & Mask) != 0 ? Alignment : 0);
}

static ULONG
Ps4VceMax(ULONG Left, ULONG Right)
{
    return Left > Right ? Left : Right;
}

static BOOLEAN
Ps4VceAddMulFits(ULONG Left, ULONG Right, ULONG Extra, ULONG *Result)
{
    const ULONGLONG Product = (ULONGLONG)Left * Right;
    const ULONGLONG Sum = Product + Extra;
    if (Product > 0xFFFFFFFFULL || Sum > 0xFFFFFFFFULL)
        return FALSE;
    *Result = (ULONG)Sum;
    return TRUE;
}

static VOID
Ps4VceSetAddress(PULONG Words, ULONGLONG Address)
{
    Words[0] = (ULONG)(Address >> 32);
    Words[1] = (ULONG)Address;
}

static ULONG
Ps4VceLog2Ceil(ULONG Value)
{
    ULONG Result = 0;
    while ((1UL << Result) < Value && Result < 31)
        ++Result;
    return Result;
}

NTSTATUS
Ps4VceRevisionForDevice(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _Out_ PS4_VCE_REVISION *Revision)
{
    if (Revision == NULL)
        return STATUS_INVALID_PARAMETER;
    *Revision = Ps4VceRevisionUnsupported;
    if (PciVendorId != PS4_VCE_PCI_VENDOR)
        return STATUS_NOT_SUPPORTED;
    if (PciDeviceId == PS4_VCE_PCI_LIVERPOOL)
    {
        *Revision = Ps4VceRevisionLiverpool;
        return STATUS_SUCCESS;
    }
    if (PciDeviceId == PS4_VCE_PCI_GLADIUS)
    {
        *Revision = Ps4VceRevisionGladius;
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_SUPPORTED;
}

#ifndef UNIT_TEST
static BOOLEAN
Ps4VceCpuSupported(PS4_VCE_REVISION Revision, ULONG CpuSignature)
{
    return Revision == Ps4VceRevisionLiverpool ?
        CpuSignature == 0x00710FC0UL : Revision == Ps4VceRevisionGladius;
}
#endif

#ifndef UNIT_TEST
static BOOLEAN
Ps4VceAllocationValid(
    const PS4_GMC7_STATE *Gmc,
    const PS4_GPU_ALLOC *Allocation,
    SIZE_T Bytes)
{
    return Allocation != NULL && Allocation->Size >= Bytes &&
           Allocation->CpuVaMapped && Allocation->CpuVa != NULL &&
           Allocation->GpuMcAddr < (1ULL << 40) &&
           Allocation->Size <= (1ULL << 40) - Allocation->GpuMcAddr &&
           (Allocation->Domain == PS4_GPU_ALLOC_DOMAIN_VRAM ||
            (Gmc != NULL && Allocation->Domain == PS4_GPU_ALLOC_DOMAIN_GTT &&
             Allocation->GpuMcAddr >= Gmc->GartMcBase &&
             Allocation->GpuMcAddr + Allocation->Size <= Gmc->GartMcBase + Gmc->GartSize));
}

NTSTATUS
Ps4VcePrepareBootBuffers(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ BOOLEAN LegalConsentGranted,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers)
{
    const PS4_FW_PIN *Pin;
    PS4_FW_IMAGE Image = {0};
    PS4_VCE_BOOT_BUFFERS Prepared = {0};
    PS4_VCE_REVISION Revision;
    ULONG VcpuBytes;
    NTSTATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Buffers == NULL || Gmc == NULL ||
        Buffers->Gmc != NULL || Buffers->DmaState != Ps4VceDmaUnarmed)
        return STATUS_INVALID_DEVICE_STATE;
    Status = Ps4VceRevisionForDevice(PciVendorId, PciDeviceId, &Revision);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Gmc->Initialized || !Gmc->GartReady)
        return STATUS_DEVICE_NOT_READY;

    Pin = Revision == Ps4VceRevisionLiverpool ?
        &Ps4FwPinVceLiverpool : &Ps4FwPinVceGladius;
    VcpuBytes = Revision == Ps4VceRevisionLiverpool ?
        PS4_VCE_LIVERPOOL_VCPU_BYTES : PS4_VCE_GLADIUS_VCPU_BYTES;
    Status = Ps4FwLoadPinned(Pin, LegalConsentGranted, &Image);
    if (!NT_SUCCESS(Status))
        return Status;

    Prepared.FirmwareCodeBytes = Ps4VceAlignUp(Image.PayloadSize, 256);
    Prepared.FirmwareLegalConsent = LegalConsentGranted;
    Prepared.HardwareQualified = Buffers->HardwareQualified;
    Prepared.Interrupts = Buffers->Interrupts;
    Prepared.Revision = Revision;
    Status = Revision == Ps4VceRevisionLiverpool ?
        Ps4Gmc7VramAlloc(Gmc, VcpuBytes, PAGE_SIZE, TRUE, &Prepared.Vcpu) :
        Ps4Gmc7GttAlloc(Gmc, VcpuBytes, TRUE, &Prepared.Vcpu);
    if (!NT_SUCCESS(Status))
        goto FreeImage;
    if (!Ps4VceAllocationValid(Gmc, &Prepared.Vcpu, VcpuBytes))
    {
        Status = STATUS_INVALID_ADDRESS;
        goto FreeVcpu;
    }
    Status = Ps4Gmc7GttAlloc(Gmc, PS4_VCE_RING_BYTES, FALSE, &Prepared.Ring);
    if (!NT_SUCCESS(Status))
        goto FreeVcpu;
    if (!Ps4VceAllocationValid(Gmc, &Prepared.Ring, PS4_VCE_RING_BYTES))
    {
        Status = STATUS_INVALID_ADDRESS;
        goto FreeRing;
    }

    RtlZeroMemory(Prepared.Vcpu.CpuVa, Prepared.Vcpu.Size);
    RtlCopyMemory(Prepared.Vcpu.CpuVa, Image.Payload, Image.PayloadSize);
    RtlZeroMemory(Prepared.Ring.CpuVa, Prepared.Ring.Size);
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gmc);
    Prepared.Gmc = Gmc;
    Ps4VideoQueueReset(&Prepared.Queue);
    *Buffers = Prepared;
    Ps4FwFree(&Image);
    return STATUS_SUCCESS;

FreeRing:
    Ps4Gmc7GttFree(Gmc, &Prepared.Ring);
FreeVcpu:
    if (Revision == Ps4VceRevisionLiverpool)
        Ps4Gmc7VramFree(Gmc, &Prepared.Vcpu);
    else
        Ps4Gmc7GttFree(Gmc, &Prepared.Vcpu);
FreeImage:
    Ps4FwFree(&Image);
    return Status;
}

NTSTATUS
Ps4VceReleaseBootBuffers(_Inout_ PS4_VCE_BOOT_BUFFERS *Buffers)
{
    PPS4_GMC7_STATE Gmc;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Buffers == NULL || Buffers->Gmc == NULL)
        return STATUS_INVALID_DEVICE_STATE;
    if (Buffers->Workspace != NULL || Buffers->OpenSessionCount != 0 ||
        (Buffers->DmaState != Ps4VceDmaUnarmed && Buffers->DmaState != Ps4VceDmaStopped))
        return STATUS_INVALID_DEVICE_STATE;
    Gmc = Buffers->Gmc;
    Ps4Gmc7GttFree(Gmc, &Buffers->Ring);
    if (Buffers->Ring.Size != 0)
        return STATUS_DEVICE_NOT_READY;
    if (Buffers->Vcpu.Domain == PS4_GPU_ALLOC_DOMAIN_GTT)
        Ps4Gmc7GttFree(Gmc, &Buffers->Vcpu);
    else
        Ps4Gmc7VramFree(Gmc, &Buffers->Vcpu);
    RtlZeroMemory(Buffers, sizeof(*Buffers));
    return STATUS_SUCCESS;
}

typedef struct _PS4_VCE_REGISTERS
{
    volatile ULONG *Mmio;
    ULONG MmioLength;
    PULONG IoIndex;
    PULONG IoData;
    BOOLEAN Indirect;
} PS4_VCE_REGISTERS;

static VOID
Ps4VceInitRegisters(
    const PS4_VCE_BOOT_BUFFERS *Buffers,
    ULONG_PTR IoBase,
    ULONG IoLength,
    PS4_VCE_REVISION Revision,
    PS4_VCE_REGISTERS *Registers)
{
    RtlZeroMemory(Registers, sizeof(*Registers));
    Registers->Mmio = (volatile ULONG *)Buffers->Gmc->MmioBase;
    Registers->MmioLength = Buffers->Gmc->MmioLength;
    Registers->Indirect = Revision == Ps4VceRevisionGladius;
    if (Registers->Indirect && IoBase != 0 && IoLength >= 8)
    {
        Registers->IoIndex = (PULONG)IoBase;
        Registers->IoData = (PULONG)(IoBase + sizeof(ULONG));
    }
}

static ULONG
Ps4VceReadRegister(const PS4_VCE_REGISTERS *Registers, ULONG Index)
{
    if (!Registers->Indirect)
    {
        if (Registers->Mmio == NULL ||
            Registers->MmioLength < (Index + 1) * sizeof(ULONG))
            return 0xFFFFFFFFUL;
        return READ_REGISTER_ULONG(Registers->Mmio + Index);
    }
    if (Registers->IoIndex == NULL)
        return 0xFFFFFFFFUL;
    KIRQL OldIrql;
    const ULONG Offset = Index * sizeof(ULONG);
    ULONG Value = 0xFFFFFFFFUL;
    Ps4Gmc7AcquireIndirectAccess(&OldIrql);
    const ULONG Saved = READ_PORT_ULONG(Registers->IoIndex);
    if (Saved != 0xFFFFFFFFUL)
    {
        WRITE_PORT_ULONG(Registers->IoIndex, Offset);
        if (READ_PORT_ULONG(Registers->IoIndex) == Offset)
            Value = READ_PORT_ULONG(Registers->IoData);
        WRITE_PORT_ULONG(Registers->IoIndex, Saved);
        if (READ_PORT_ULONG(Registers->IoIndex) != Saved)
            Value = 0xFFFFFFFFUL;
    }
    Ps4Gmc7ReleaseIndirectAccess(OldIrql);
    return Value;
}

static NTSTATUS
Ps4VceWriteRegister(
    const PS4_VCE_REGISTERS *Registers,
    ULONG Index,
    ULONG Value,
    ULONG Mask)
{
    ULONG Readback;
    if (!Registers->Indirect)
    {
        if (Registers->Mmio == NULL ||
            Registers->MmioLength < (Index + 1) * sizeof(ULONG))
            return STATUS_DEVICE_NOT_READY;
        WRITE_REGISTER_ULONG(Registers->Mmio + Index, Value);
        Readback = READ_REGISTER_ULONG(Registers->Mmio + Index);
    }
    else
    {
        if (Registers->IoIndex == NULL)
            return STATUS_DEVICE_NOT_READY;
        KIRQL OldIrql;
        const ULONG Offset = Index * sizeof(ULONG);
        ULONG Saved;
        Ps4Gmc7AcquireIndirectAccess(&OldIrql);
        Saved = READ_PORT_ULONG(Registers->IoIndex);
        Readback = 0xFFFFFFFFUL;
        if (Saved != 0xFFFFFFFFUL)
        {
            WRITE_PORT_ULONG(Registers->IoIndex, Offset);
            if (READ_PORT_ULONG(Registers->IoIndex) == Offset)
            {
                WRITE_PORT_ULONG(Registers->IoData, Value);
                Readback = READ_PORT_ULONG(Registers->IoData);
            }
            WRITE_PORT_ULONG(Registers->IoIndex, Saved);
            if (READ_PORT_ULONG(Registers->IoIndex) != Saved)
                Readback = 0xFFFFFFFFUL;
        }
        Ps4Gmc7ReleaseIndirectAccess(OldIrql);
    }
    return Readback != 0xFFFFFFFFUL && (Readback & Mask) == (Value & Mask) ?
        STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
}

static NTSTATUS
Ps4VceUpdateRegister(
    const PS4_VCE_REGISTERS *Registers,
    ULONG Index,
    ULONG Clear,
    ULONG Set)
{
    const ULONG Value = Ps4VceReadRegister(Registers, Index);
    if (Value == 0xFFFFFFFFUL)
        return STATUS_DEVICE_NOT_READY;
    return Ps4VceWriteRegister(Registers, Index,
                               (Value & ~Clear) | Set, Clear | Set);
}

static NTSTATUS
Ps4VceWaitRegister(
    const PS4_VCE_REGISTERS *Registers,
    ULONG Index,
    ULONG Mask,
    ULONG Expected)
{
    for (ULONG Poll = 0; Poll < PS4_VCE_WAIT_POLLS; ++Poll)
    {
        const ULONG Value = Ps4VceReadRegister(Registers, Index);
        if (Value == 0xFFFFFFFFUL)
            return STATUS_DEVICE_NOT_READY;
        if ((Value & Mask) == Expected)
            return STATUS_SUCCESS;
        KeStallExecutionProcessor(PS4_VCE_WAIT_STEP_US);
    }
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS
Ps4VceDelay(ULONG Microseconds)
{
    LARGE_INTEGER Delay;
    Delay.QuadPart = -(LONGLONG)Microseconds * 10;
    return KeDelayExecutionThread(KernelMode, FALSE, &Delay);
}
#endif /* UNIT_TEST */
#ifndef UNIT_TEST
static NTSTATUS
Ps4VceStartLiverpool(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers,
    _In_ const PS4_VCE_REGISTERS *Registers)
{
    const ULONGLONG Vcpu = Buffers->Vcpu.GpuMcAddr;
    const ULONGLONG Ring = Buffers->Ring.GpuMcAddr;
    ULONG Value;
    NTSTATUS Status;

    Buffers->DmaState = Ps4VceDmaDrainRequired;
#define PS4_VCE_WRITE(index, value, mask) \
    do { Status = Ps4VceWriteRegister(Registers, (index), (value), (mask)); \
         if (!NT_SUCCESS(Status)) goto Failed; } while (0)
#define PS4_VCE_UPDATE(index, clear, set) \
    do { Status = Ps4VceUpdateRegister(Registers, (index), (clear), (set)); \
         if (!NT_SUCCESS(Status)) goto Failed; } while (0)

    PS4_VCE_UPDATE(PS4_VCE_SYS_INT_EN, 8, 0);
    PS4_VCE_UPDATE(PS4_VCE_SOFT_RESET, 0, 1);
    PS4_VCE_UPDATE(PS4_VCE_STATUS, 0, 1);
    PS4_VCE_UPDATE(PS4_VCE_SRBM_SOFT_RESET, 0x01000000UL, 0);
    PS4_VCE_UPDATE(PS4_VCE_CLOCK_GATING_A, 0x00010000UL, 0);
    Value = Ps4VceReadRegister(Registers, PS4_VCE_UENC_CLOCK_GATING);
    if (Value == 0xFFFFFFFFUL)
    {
        Status = STATUS_DEVICE_NOT_READY;
        goto Failed;
    }
    PS4_VCE_WRITE(PS4_VCE_UENC_CLOCK_GATING,
                  (Value & 0xC0F81FFFUL) | 0x0007E000UL, 0xFFFFFFFFUL);
    PS4_VCE_UPDATE(PS4_VCE_UENC_REG_CLOCK_GATING, 0, 0xFE);
    PS4_VCE_UPDATE(PS4_VCE_CLOCK_GATING_B, 0x00200020UL, 0);
    PS4_VCE_WRITE(PS4_VCE_LMI_SWAP_CNTL, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_LMI_SWAP_CNTL1, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_LMI_VM_CTRL, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_LMI_CTRL, 0x00200000UL, 0xFFFFFFFFUL);
    PS4_VCE_UPDATE(PS4_VCE_LMI_CACHE_CTRL, 1, 0);
    PS4_VCE_WRITE(0x83BBUL, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_LMI_VCPU_CACHE_BAR, (ULONG)(Vcpu >> 8), 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_OFFSET0, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_SIZE0, Buffers->FirmwareCodeBytes, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_OFFSET1, Buffers->FirmwareCodeBytes, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_SIZE1, 0x40000UL, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_OFFSET2, Buffers->FirmwareCodeBytes + 0x40000UL,
                  0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_SIZE2, 0x80000UL, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_BASE_LO, (ULONG)Ring, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_BASE_HI, (ULONG)(Ring >> 32), 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_SIZE, PS4_VCE_RING_DWORDS, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_RPTR, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_WPTR, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_BASE_LO2, (ULONG)(Vcpu + 0x0CD000UL), 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_BASE_HI2, (ULONG)((Vcpu + 0x0CD000UL) >> 32), 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_SIZE2, 128, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_RPTR2, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_WPTR2, 0, 0xFFFFFFFFUL);
    PS4_VCE_UPDATE(PS4_VCE_LMI_CTRL2, 0x100UL, 0);
    Ps4Gmc7FlushHdp(Buffers->Gmc);
    PS4_VCE_UPDATE(PS4_VCE_VCPU_CNTL, 0, 1);
    Status = Ps4VceDelay(10000);
    if (!NT_SUCCESS(Status))
        goto Failed;
    PS4_VCE_UPDATE(PS4_VCE_SOFT_RESET, 1, 0);
    Status = Ps4VceWaitRegister(Registers, PS4_VCE_STATUS,
                                PS4_VCE_STATUS_READY, PS4_VCE_STATUS_READY);
    if (!NT_SUCCESS(Status))
        goto Failed;
    PS4_VCE_UPDATE(PS4_VCE_SYS_INT_EN, 0, 8);
    PS4_VCE_UPDATE(PS4_VCE_STATUS, 1, 0);
    Buffers->DmaState = Ps4VceDmaArmed;
    ++Buffers->BootEpoch;
    return STATUS_SUCCESS;

Failed:
    Buffers->DmaState = Ps4VceDmaDrainRequired;
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: Liverpool VCE start failed (0x%08lx); stop required\n",
              (ULONG)Status);
    return Status;
#undef PS4_VCE_WRITE
#undef PS4_VCE_UPDATE
}

static NTSTATUS
Ps4VceStartGladius(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers,
    _In_ const PS4_VCE_REGISTERS *Registers)
{
    const ULONGLONG Vcpu = Buffers->Vcpu.GpuMcAddr;
    const ULONGLONG Ring = Buffers->Ring.GpuMcAddr;
    NTSTATUS Status;

    Buffers->DmaState = Ps4VceDmaDrainRequired;
#define PS4_VCE_WRITE(index, value, mask) \
    do { Status = Ps4VceWriteRegister(Registers, (index), (value), (mask)); \
         if (!NT_SUCCESS(Status)) goto Failed; } while (0)
#define PS4_VCE_UPDATE(index, clear, set) \
    do { Status = Ps4VceUpdateRegister(Registers, (index), (clear), (set)); \
         if (!NT_SUCCESS(Status)) goto Failed; } while (0)

    PS4_VCE_UPDATE(0xF802UL, 0, 5);
    PS4_VCE_UPDATE(PS4_VCE_SRBM_SOFT_RESET, 0, 0x01000000UL);
    Status = Ps4VceDelay(5000);
    if (!NT_SUCCESS(Status))
        goto Failed;
    PS4_VCE_UPDATE(PS4_VCE_SRBM_SOFT_RESET, 0x01000000UL, 0);
    PS4_VCE_UPDATE(PS4_VCE_SOFT_RESET, 0, 1);
    Status = Ps4VceDelay(5000);
    if (!NT_SUCCESS(Status))
        goto Failed;
    PS4_VCE_UPDATE(PS4_VCE_GLADIUS_SYS_INT_EN, 8, 0);
    PS4_VCE_WRITE(PS4_VCE_GLADIUS_SWAP, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(0x85BBUL, 0x1111UL, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_GLADIUS_CACHE_BAR, (ULONG)(Vcpu >> 8), 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_OFFSET0, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_SIZE0, 0x24B00UL, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_OFFSET1, 0x24B00UL, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_SIZE1, 0x40000UL, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_OFFSET2, 0x64B00UL, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_CACHE_SIZE2, 0x80000UL, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_BASE_LO, (ULONG)Ring, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_BASE_HI, (ULONG)(Ring >> 32), 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_SIZE, PS4_VCE_RING_DWORDS, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_WPTR, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_RPTR, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_BASE_LO2, (ULONG)(Vcpu + 0xE4D00UL), 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_BASE_HI2, (ULONG)((Vcpu + 0xE4D00UL) >> 32),
                  0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_SIZE2, 128, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_WPTR2, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_RB_RPTR2, 0, 0xFFFFFFFFUL);
    PS4_VCE_UPDATE(PS4_VCE_RB_ARB_CTRL, 0, 0x10000UL);
    PS4_VCE_UPDATE(PS4_VCE_STATUS, 0, 1);
    PS4_VCE_WRITE(0x8392UL, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(0x8393UL, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(0x83A5UL, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_GLADIUS_LMI_CTRL, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(0x85ADUL, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(0x85AEUL, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_GLADIUS_SWAP, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(PS4_VCE_GLADIUS_LMI_CTRL, 0x00200000UL, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(0x85B5UL, 250, 0xFFFFFFFFUL);
    PS4_VCE_UPDATE(0x85BDUL, 1, 0);
    PS4_VCE_UPDATE(PS4_VCE_VCPU_CNTL, 0, 1);
    PS4_VCE_UPDATE(0x85BDUL, 1, 0);
    PS4_VCE_UPDATE(PS4_VCE_GLADIUS_LMI_CTRL2, 0x100UL, 0);
    PS4_VCE_WRITE(0x85BBUL, 0, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(0x1520UL, 1, 0xFFFFFFFFUL);
    PS4_VCE_WRITE(0x0501UL, 3, 0xFFFFFFFFUL);
    PS4_VCE_UPDATE(PS4_VCE_SOFT_RESET, 1, 0);
    Status = Ps4VceDelay(16500);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceWaitRegister(Registers, PS4_VCE_STATUS,
                                PS4_VCE_STATUS_READY, PS4_VCE_STATUS_READY);
    if (!NT_SUCCESS(Status))
        goto Failed;
    PS4_VCE_UPDATE(PS4_VCE_STATUS, 1, 0);
    PS4_VCE_WRITE(PS4_VCE_GLADIUS_SYS_INT_EN, 8, 8);
    Buffers->DmaState = Ps4VceDmaArmed;
    ++Buffers->BootEpoch;
    return STATUS_SUCCESS;

Failed:
    Buffers->DmaState = Ps4VceDmaDrainRequired;
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: Gladius VCE start failed (0x%08lx); stop required\n",
              (ULONG)Status);
    return Status;
#undef PS4_VCE_WRITE
#undef PS4_VCE_UPDATE
}

NTSTATUS
Ps4VceStart(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_ ULONG_PTR IoBase,
    _In_ ULONG IoLength,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers)
{
    PS4_VCE_REGISTERS Registers;
    PS4_VCE_REVISION Revision;
    NTSTATUS Status = Ps4VceRevisionForDevice(PciVendorId, PciDeviceId, &Revision);

    if (!NT_SUCCESS(Status))
        return Status;
    if (Buffers == NULL || Buffers->Gmc == NULL || Buffers->Revision != Revision ||
        Buffers->DmaState != Ps4VceDmaUnarmed || !Ps4VceCpuSupported(Revision, CpuSignature))
        return STATUS_INVALID_DEVICE_STATE;
    Ps4VceInitRegisters(Buffers, IoBase, IoLength, Revision, &Registers);
    Buffers->IoBase = IoBase;
    Buffers->IoLength = IoLength;
    return Revision == Ps4VceRevisionLiverpool ?
        Ps4VceStartLiverpool(Buffers, &Registers) :
        Ps4VceStartGladius(Buffers, &Registers);
}

static NTSTATUS
Ps4VceStopLiverpool(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers,
    _In_ const PS4_VCE_REGISTERS *Registers)
{
    NTSTATUS Status;
    ULONG Value;

    Status = Ps4VceUpdateRegister(Registers, PS4_VCE_SYS_INT_EN, 8, 0);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceWaitRegister(Registers, PS4_VCE_LMI_STATUS, 0xF, 0xF);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Value = Ps4VceReadRegister(Registers, PS4_VCE_STATUS);
    if (Value == 0xFFFFFFFFUL || (Value & PS4_VCE_STATUS_BUSY_MASK) != 0)
    {
        Status = Value == 0xFFFFFFFFUL ? STATUS_DEVICE_NOT_READY : STATUS_DEVICE_BUSY;
        goto Failed;
    }
    Status = Ps4VceUpdateRegister(Registers, PS4_VCE_LMI_CTRL2, 0, 0x100UL);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceWaitRegister(Registers, PS4_VCE_LMI_STATUS, 0x240UL, 0x240UL);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceUpdateRegister(Registers, PS4_VCE_SOFT_RESET, 0, 1);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceWaitRegister(Registers, PS4_VCE_LMI_STATUS, 0x337FUL, 0x337FUL);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceUpdateRegister(Registers, PS4_VCE_VCPU_CNTL, 1, 0);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceWriteRegister(Registers, PS4_VCE_STATUS, 0, 0xFFFFFFFFUL);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Buffers->DmaState = Ps4VceDmaStopped;
    return STATUS_SUCCESS;

Failed:
    Buffers->DmaState = Ps4VceDmaStopUnproven;
    return Status;
}

static NTSTATUS
Ps4VceStopGladius(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers,
    _In_ const PS4_VCE_REGISTERS *Registers)
{
    NTSTATUS Status;
    ULONG Value;

    Status = Ps4VceUpdateRegister(Registers, PS4_VCE_GLADIUS_SYS_INT_EN, 8, 0);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceWaitRegister(Registers, PS4_VCE_GLADIUS_LMI_STATUS,
                                0x3FFFUL, 0x337FUL);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Value = Ps4VceReadRegister(Registers, PS4_VCE_STATUS);
    if (Value == 0xFFFFFFFFUL || (Value & 0x3C) != 0)
    {
        Status = Value == 0xFFFFFFFFUL ? STATUS_DEVICE_NOT_READY : STATUS_DEVICE_BUSY;
        goto Failed;
    }
    Status = Ps4VceUpdateRegister(Registers, PS4_VCE_VCPU_CNTL, 1, 0);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceWriteRegister(Registers, PS4_VCE_SOFT_RESET,
                                 0x000FFFFFUL, 0xFFFFFFFFUL);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceWriteRegister(Registers, PS4_VCE_SOFT_RESET, 1, 1);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4VceWriteRegister(Registers, PS4_VCE_STATUS, 0, 0xFFFFFFFFUL);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Value = Ps4VceReadRegister(Registers, PS4_VCE_SOFT_RESET);
    if ((Ps4VceReadRegister(Registers, PS4_VCE_VCPU_CNTL) & 1) != 0 ||
        Value == 0xFFFFFFFFUL || (Value & 1) == 0)
    {
        Status = STATUS_IO_DEVICE_ERROR;
        goto Failed;
    }
    Status = Ps4VceWaitRegister(Registers, PS4_VCE_GLADIUS_LMI_STATUS,
                                0x3FFFUL, 0x337FUL);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Buffers->DmaState = Ps4VceDmaStopped;
    return STATUS_SUCCESS;

Failed:
    Buffers->DmaState = Ps4VceDmaStopUnproven;
    return Status;
}

NTSTATUS
Ps4VceStop(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_ ULONG_PTR IoBase,
    _In_ ULONG IoLength,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers)
{
    PS4_VCE_REGISTERS Registers;
    PS4_VCE_REVISION Revision;
    NTSTATUS Status = Ps4VceRevisionForDevice(PciVendorId, PciDeviceId, &Revision);

    if (!NT_SUCCESS(Status))
        return Status;
    if (Buffers == NULL || Buffers->Gmc == NULL || Buffers->Revision != Revision ||
        !Ps4VceCpuSupported(Revision, CpuSignature))
        return STATUS_INVALID_DEVICE_STATE;
    if (Buffers->DmaState == Ps4VceDmaStopped || Buffers->DmaState == Ps4VceDmaUnarmed)
        return STATUS_SUCCESS;
    Ps4VceInitRegisters(Buffers, IoBase, IoLength, Revision, &Registers);
    return Revision == Ps4VceRevisionLiverpool ?
        Ps4VceStopLiverpool(Buffers, &Registers) :
        Ps4VceStopGladius(Buffers, &Registers);
}
#endif /* UNIT_TEST */

NTSTATUS
Ps4VceGetWorkspaceLayout(
    _In_ PS4_VCE_REVISION Revision,
    _In_ const PS4_VCE_H264_CONFIG *Config,
    _Out_ PS4_VCE_WORKSPACE_LAYOUT *Layout)
{
    ULONG Frame, Input, End, CodedRows;
    PS4_VCE_WORKSPACE_LAYOUT Result = {0};

    if (!Ps4VceValidH264Config(Config) || Layout == NULL)
        return STATUS_INVALID_PARAMETER;
    Result.Pitch = Ps4VceAlignUp(Config->CodedWidth,
                                 Revision == Ps4VceRevisionGladius ? 32UL : 64UL);
    Result.InputRows = Ps4VceAlignUp(Config->CodedHeight, 16);
    if (!Ps4VceAddMulFits(Result.Pitch, Result.InputRows, 0, &Input) ||
        Input > 0x15555555UL)
        return STATUS_INTEGER_OVERFLOW;
    Result.InputBytes = Input * 3 / 2;

    CodedRows = Ps4VceAlignUp(Config->CodedHeight, 32);
    if (!Ps4VceAddMulFits(Result.Pitch, CodedRows, 0, &Frame) || Frame > 0x15555555UL)
        return STATUS_INTEGER_OVERFLOW;
    Frame = Frame * 3 / 2;
    if (Revision == Ps4VceRevisionLiverpool)
    {
        Result.MetadataOffset = Ps4VceAlignUp(Frame * 2, 256);
        Result.BitstreamOffset = Result.MetadataOffset + 0xB00UL;
        Result.HeaderOffset = Result.BitstreamOffset + PS4_VCE_LIVERPOOL_POOL_BYTES;
        Result.PoolBytes = PS4_VCE_LIVERPOOL_POOL_BYTES;
        Result.RecordBytes = 512;
        End = Result.HeaderOffset + PAGE_SIZE;
    }
    else if (Revision == Ps4VceRevisionGladius)
    {
        Result.MetadataOffset = Ps4VceAlignUp(Frame * 2, PAGE_SIZE);
        Result.BitstreamOffset = Result.MetadataOffset + PAGE_SIZE;
        Result.HeaderOffset = Result.BitstreamOffset + PS4_VCE_GLADIUS_POOL_BYTES;
        Result.FeedbackOffset = Result.HeaderOffset + PS4_VCE_GLADIUS_POOL_BYTES;
        Result.DirectBitstreamOffset = Result.FeedbackOffset + PAGE_SIZE;
        Result.PoolBytes = PS4_VCE_GLADIUS_POOL_BYTES;
        Result.RecordBytes = 0x300;
        End = Result.DirectBitstreamOffset + PS4_VCE_GLADIUS_POOL_BYTES;
    }
    else
        return STATUS_NOT_SUPPORTED;
    Result.PrivateBytes = Ps4VceAlignUp(End, PAGE_SIZE);
    if (Result.PrivateBytes < End || Result.InputBytes > 0x02000000UL)
        return STATUS_INTEGER_OVERFLOW;
    *Layout = Result;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4VceValidateWorkspace(
    const PS4_VCE_H264_WORKSPACE *Workspace,
    const PS4_VCE_BOOT_BUFFERS *Owner)
{
    if (Workspace == NULL || Owner == NULL || Workspace->Owner != Owner ||
        Workspace->Handle == 0 || !Ps4VceValidH264Config(&Workspace->Config) ||
        !Workspace->Private.CpuVaMapped || !Workspace->Input.CpuVaMapped ||
        !Workspace->Upload.CpuVaMapped ||
        Workspace->Private.Size < Workspace->Layout.PrivateBytes ||
        Workspace->Input.Size < Workspace->Layout.InputBytes ||
        Workspace->Upload.Size < sizeof(PS4_VCE_UPLOAD_HEADER))
        return STATUS_INVALID_DEVICE_STATE;
    return STATUS_SUCCESS;
}

#ifndef UNIT_TEST
NTSTATUS
Ps4VcePrepareH264Workspace(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _In_ ULONG Handle,
    _In_ const PS4_VCE_H264_CONFIG *Config,
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace)
{
    PS4_VCE_H264_WORKSPACE Prepared = {0};
    NTSTATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Owner == NULL || Owner->Gmc == NULL ||
        Owner->DmaState != Ps4VceDmaArmed || Owner->Workspace != NULL ||
        Owner->OpenSessionCount >= PS4_VCE_MAX_SESSIONS ||
        Handle == 0 || !Ps4VceValidH264Config(Config) || Workspace == NULL ||
        Workspace->Owner != NULL)
        return STATUS_INVALID_DEVICE_STATE;
    Status = Ps4VceGetWorkspaceLayout(Owner->Revision, Config, &Prepared.Layout);
    if (!NT_SUCCESS(Status))
        return Status;

    Prepared.Owner = Owner;
    Prepared.Handle = Handle;
    Prepared.NativeHandle = Handle;
    Prepared.Config = *Config;
    Prepared.State = Ps4VceSessionClosed;
    Status = Owner->Revision == Ps4VceRevisionLiverpool ?
        Ps4Gmc7VramAlloc(Owner->Gmc, Prepared.Layout.PrivateBytes, PAGE_SIZE,
                         TRUE, &Prepared.Private) :
        Ps4Gmc7GttAlloc(Owner->Gmc, Prepared.Layout.PrivateBytes, TRUE, &Prepared.Private);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4Gmc7GttAlloc(Owner->Gmc, Prepared.Layout.InputBytes, TRUE, &Prepared.Input);
    if (!NT_SUCCESS(Status))
        goto FreePrivate;
    Status = Ps4Gmc7GttAlloc(Owner->Gmc, sizeof(PS4_VCE_UPLOAD_HEADER), FALSE,
                             &Prepared.Upload);
    if (!NT_SUCCESS(Status))
        goto FreeInput;
    if (!Ps4VceAllocationValid(Owner->Gmc, &Prepared.Private, Prepared.Layout.PrivateBytes) ||
        !Ps4VceAllocationValid(Owner->Gmc, &Prepared.Input, Prepared.Layout.InputBytes) ||
        !Ps4VceAllocationValid(Owner->Gmc, &Prepared.Upload, sizeof(PS4_VCE_UPLOAD_HEADER)))
    {
        Status = STATUS_INVALID_ADDRESS;
        goto FreeUpload;
    }

    RtlZeroMemory(Prepared.Private.CpuVa, Prepared.Private.Size);
    RtlZeroMemory(Prepared.Input.CpuVa, Prepared.Input.Size);
    RtlZeroMemory(Prepared.Upload.CpuVa, Prepared.Upload.Size);
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Owner->Gmc);
    *Workspace = Prepared;
    Owner->Workspace = Workspace;
    return STATUS_SUCCESS;

FreeUpload:
    Ps4Gmc7GttFree(Owner->Gmc, &Prepared.Upload);
FreeInput:
    Ps4Gmc7GttFree(Owner->Gmc, &Prepared.Input);
FreePrivate:
    if (Owner->Revision == Ps4VceRevisionLiverpool)
        Ps4Gmc7VramFree(Owner->Gmc, &Prepared.Private);
    else
        Ps4Gmc7GttFree(Owner->Gmc, &Prepared.Private);
Failed:
    return Status;
}

NTSTATUS
Ps4VceReleaseH264Workspace(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Owner == NULL || Owner->Gmc == NULL ||
        Workspace == NULL || Workspace->Owner != Owner ||
        !Ps4VceWorkspaceMayRelease(Workspace->State, Owner->DmaState))
        return STATUS_INVALID_DEVICE_STATE;
    if (Owner->DmaState == Ps4VceDmaArmed && Owner->Queue.Count != 0)
        return STATUS_DEVICE_NOT_READY;
    if (Owner->DmaState == Ps4VceDmaStopped)
        Workspace->State = Ps4VceSessionClosed;

    Ps4Gmc7GttFree(Owner->Gmc, &Workspace->Upload);
    if (Workspace->Upload.Size != 0)
        return STATUS_DEVICE_NOT_READY;
    Ps4Gmc7GttFree(Owner->Gmc, &Workspace->Input);
    if (Workspace->Input.Size != 0)
        return STATUS_DEVICE_NOT_READY;
    if (Owner->Revision == Ps4VceRevisionLiverpool)
        Ps4Gmc7VramFree(Owner->Gmc, &Workspace->Private);
    else
        Ps4Gmc7GttFree(Owner->Gmc, &Workspace->Private);
    if (Workspace->Private.Size != 0)
        return STATUS_DEVICE_NOT_READY;
    for (ULONG Index = 0; Index < PS4_VCE_MAX_SESSIONS; ++Index)
        if (Owner->OpenSessions[Index] == Workspace)
        {
            Owner->OpenSessions[Index] = NULL;
            if (Owner->OpenSessionCount != 0)
                --Owner->OpenSessionCount;
            break;
        }
    if (Owner->Workspace == Workspace)
        Owner->Workspace = NULL;
    RtlZeroMemory(Workspace, sizeof(*Workspace));
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4VceWaitFence(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _In_ const volatile ULONG *FenceAddress,
    _In_ ULONG Fence,
    _In_ ULONG NextWritePointer)
{
    PS4_VCE_REGISTERS Registers;
    ULONGLONG Deadline = KeQueryInterruptTime() + PS4_VCE_WAIT_TIMEOUT_100NS;

    Ps4VceInitRegisters(Owner, Owner->IoBase, Owner->IoLength,
                        Owner->Revision, &Registers);
    for (;;)
    {
        const ULONG Rptr = Ps4VceReadRegister(&Registers, PS4_VCE_RB_RPTR);
        const ULONG Published = *FenceAddress;
        if (Rptr >= PS4_VCE_RING_DWORDS || (Published != 0 && Published != Fence))
            return STATUS_IO_DEVICE_ERROR;
        if (Rptr == NextWritePointer && Published == Fence)
        {
            KeMemoryBarrier();
            return STATUS_SUCCESS;
        }
        const ULONGLONG Now = KeQueryInterruptTime();
        if (Now >= Deadline)
            break;
        if (Owner->Interrupts != NULL && Owner->Interrupts->Initialized &&
            Owner->Interrupts->Enabled)
        {
            LARGE_INTEGER Timeout;
            const ULONGLONG Remaining = Deadline - Now;
            Timeout.QuadPart = -(LONGLONG)((Remaining < 100000ULL) ? Remaining : 100000ULL);
            NTSTATUS Wait = KeWaitForSingleObject(&Owner->Interrupts->VceEvent,
                                                  Executive, KernelMode, FALSE, &Timeout);
            if (Wait == STATUS_SUCCESS)
                KeClearEvent(&Owner->Interrupts->VceEvent);
            else if (Wait != STATUS_TIMEOUT)
                return Wait;
        }
        else
        {
            LARGE_INTEGER Delay;
            Delay.QuadPart = -10000;
            NTSTATUS Wait = KeDelayExecutionThread(KernelMode, FALSE, &Delay);
            if (Wait != STATUS_SUCCESS)
                return Wait;
        }
    }
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS
Ps4VceSubmitCommand(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _In_ PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ const PS4_VCE_COMMAND_IMAGE *Command)
{
    PS4_VCE_UPLOAD_HEADER *Upload;
    PS4_VCE_RING_BATCH Batch = {0};
    PS4_VCE_REGISTERS Registers;
    ULONG Fence, Wptr, Rptr, Next;
    ULONGLONG FenceAddress;
    NTSTATUS Status;

    if (Owner->DmaState != Ps4VceDmaArmed ||
        Command == NULL || Command->Dwords == 0 || Command->Dwords > PS4_VCE_IB_DWORDS)
        return STATUS_INVALID_DEVICE_STATE;
    Status = Ps4VceValidateWorkspace(Workspace, Owner);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Ps4VideoQueueSubmit(&Owner->Queue, &Fence))
        return STATUS_INSUFFICIENT_RESOURCES;

    Upload = Workspace->Upload.CpuVa;
    RtlZeroMemory(Upload, sizeof(*Upload));
    RtlCopyMemory(Upload->IndirectBuffer, Command->Words, Command->Dwords * sizeof(ULONG));
    FenceAddress = Workspace->Upload.GpuMcAddr +
                   FIELD_OFFSET(PS4_VCE_UPLOAD_HEADER, Fence);
    Batch.Words[0] = 2;
    Batch.Words[1] = (ULONG)Workspace->Upload.GpuMcAddr;
    Batch.Words[2] = (ULONG)(Workspace->Upload.GpuMcAddr >> 32);
    Batch.Words[3] = Command->Dwords;
    Batch.Words[4] = 3;
    Batch.Words[5] = (ULONG)FenceAddress;
    Batch.Words[6] = (ULONG)(FenceAddress >> 32);
    Batch.Words[7] = Fence;
    Batch.Words[8] = 4;
    Batch.Words[9] = 1;

    Ps4VceInitRegisters(Owner, Owner->IoBase, Owner->IoLength,
                        Owner->Revision, &Registers);
    Rptr = Ps4VceReadRegister(&Registers, PS4_VCE_RB_RPTR);
    Wptr = Ps4VceReadRegister(&Registers, PS4_VCE_RB_WPTR);
    if (Rptr == 0xFFFFFFFFUL || Wptr == 0xFFFFFFFFUL ||
        Rptr != Wptr || Wptr >= PS4_VCE_RING_DWORDS ||
        (Wptr & (PS4_VCE_RING_BATCH_DWORDS - 1)) != 0)
    {
        Status = STATUS_DEVICE_NOT_READY;
        goto Complete;
    }
    Next = (Wptr + PS4_VCE_RING_BATCH_DWORDS) % PS4_VCE_RING_DWORDS;
    RtlCopyMemory((ULONG *)Owner->Ring.CpuVa + Wptr, Batch.Words, sizeof(Batch));
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Owner->Gmc);
    if (Owner->Interrupts != NULL && Owner->Interrupts->Initialized &&
        Owner->Interrupts->Enabled)
        KeClearEvent(&Owner->Interrupts->VceEvent);
    if (!Ps4Gmc7AcquireDmaAdmission(Owner->Gmc))
    {
        Status = STATUS_DEVICE_NOT_READY;
        goto Complete;
    }
    Owner->DmaState = Ps4VceDmaDrainRequired;
    if (Owner->Revision == Ps4VceRevisionGladius)
    {
        Status = Ps4VceWriteRegister(&Registers, 0x1520UL, 1, 1);
        if (!NT_SUCCESS(Status))
        {
            Ps4Gmc7ReleaseDmaAdmission(Owner->Gmc);
            goto Complete;
        }
    }
    Status = Ps4VceWriteRegister(&Registers, PS4_VCE_RB_WPTR, Next, 0xFFFFFFFFUL);
    Ps4Gmc7ReleaseDmaAdmission(Owner->Gmc);
    if (!NT_SUCCESS(Status))
        goto Complete;
    Status = Ps4VceWaitFence(Owner, &Upload->Fence, Fence, Next);
    if (NT_SUCCESS(Status))
        Owner->DmaState = Ps4VceDmaArmed;

Complete:
    if (!NT_SUCCESS(Status) && Owner->DmaState == Ps4VceDmaArmed)
    {
        if (!Ps4VideoQueueCancel(&Owner->Queue, Fence))
            Ps4VideoQueueQuarantine(&Owner->Queue,
                                    PS4_VIDEO_FENCE_STATUS_QUARANTINED);
    }
    else if (!Ps4VideoQueueComplete(&Owner->Queue, Fence, Status))
        Ps4VideoQueueQuarantine(&Owner->Queue, PS4_VIDEO_FENCE_STATUS_QUARANTINED);
    if (!NT_SUCCESS(Status) && Owner->DmaState != Ps4VceDmaArmed)
        Ps4VideoQueueQuarantine(&Owner->Queue, Status);
    return Status;
}

NTSTATUS
Ps4VceCreateH264Session(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace,
    _Out_ PS4_VCE_COMMAND_IMAGE *Scratch)
{
    PS4_VCE_REVISION Revision;
    NTSTATUS Status = Ps4VceRevisionForDevice(PciVendorId, PciDeviceId, &Revision);

    if (!NT_SUCCESS(Status))
        return Status;
    if (Owner->Revision != Revision || Workspace->State != Ps4VceSessionClosed)
        return STATUS_INVALID_DEVICE_STATE;
    Status = Revision == Ps4VceRevisionLiverpool ?
        Ps4VceBuildLiverpoolCreate(Workspace, Workspace->NativeHandle, Scratch) :
        Ps4VceBuildGladiusCreate(Workspace, Workspace->NativeHandle, Scratch);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = Ps4VceSubmitCommand(Owner, Workspace, Scratch);
    if (!NT_SUCCESS(Status))
    {
        Workspace->State = Ps4VceSessionAfterSubmissionFailure(
            Workspace->State, Owner->DmaState);
        return Status;
    }
    for (ULONG Index = 0; Index < PS4_VCE_MAX_SESSIONS; ++Index)
    {
        if (Owner->OpenSessions[Index] == NULL)
        {
            Owner->OpenSessions[Index] = Workspace;
            ++Owner->OpenSessionCount;
            Workspace->State = Ps4VceSessionOpen;
            Workspace->Started = TRUE;
            return STATUS_SUCCESS;
        }
    }
    return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS
Ps4VceDestroyH264Session(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace,
    _Out_ PS4_VCE_COMMAND_IMAGE *Scratch)
{
    PS4_VCE_REVISION Revision;
    NTSTATUS Status = Ps4VceRevisionForDevice(PciVendorId, PciDeviceId, &Revision);
    ULONG Count;

    if (!NT_SUCCESS(Status))
        return Status;
    if (Owner->Revision != Revision || Workspace->State != Ps4VceSessionOpen ||
        Scratch == NULL)
        return STATUS_INVALID_DEVICE_STATE;
    RtlZeroMemory(Scratch, sizeof(*Scratch));
    if (Revision == Ps4VceRevisionLiverpool)
    {
        static const ULONG Destroy[] = {12, 1, 0, 8, 5};
        RtlCopyMemory(Scratch->Words, Destroy, sizeof(Destroy));
        Scratch->Words[2] = Workspace->NativeHandle;
        Count = RTL_NUMBER_OF(Destroy);
    }
    else
    {
        static const ULONG Destroy[] =
            {12, 1, 0, 20, 2, 1, 10, 1, 8, 0x02000001};
        RtlCopyMemory(Scratch->Words, Destroy, sizeof(Destroy));
        Scratch->Words[2] = Workspace->NativeHandle;
        Count = RTL_NUMBER_OF(Destroy);
    }
    Scratch->Dwords = Count;
    Status = Ps4VceSubmitCommand(Owner, Workspace, Scratch);
    if (!NT_SUCCESS(Status))
    {
        Workspace->State = Ps4VceSessionAfterSubmissionFailure(
            Workspace->State, Owner->DmaState);
        return Status;
    }
    for (ULONG Index = 0; Index < PS4_VCE_MAX_SESSIONS; ++Index)
    {
        if (Owner->OpenSessions[Index] == Workspace)
        {
            Owner->OpenSessions[Index] = NULL;
            --Owner->OpenSessionCount;
            break;
        }
    }
    Workspace->State = Ps4VceSessionClosed;
    Workspace->Started = FALSE;
    return STATUS_SUCCESS;
}
#endif /* UNIT_TEST */

NTSTATUS
Ps4VceBuildLiverpoolCreate(
    _In_ const PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ ULONG SessionHandle,
    _Out_ PS4_VCE_COMMAND_IMAGE *Image)
{
    const ULONGLONG Base = Workspace != NULL ? Workspace->Private.GpuMcAddr : 0;
    NTSTATUS Status;
    ULONG *Words;

    if (Image == NULL || SessionHandle == 0 || Workspace == NULL ||
        Workspace->Owner == NULL)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(Image, sizeof(*Image));
    if (Workspace->Config.ProfileIdc == PS4_VCE_H264_PROFILE_HIGH)
        return STATUS_NOT_SUPPORTED;
    Status = Ps4VceValidateWorkspace(Workspace, Workspace->Owner);
    if (!NT_SUCCESS(Status))
        return Status;
    if (RTL_NUMBER_OF(Ps4VceLiverpoolCreateWords) > PS4_VCE_IB_DWORDS)
        return STATUS_INTEGER_OVERFLOW;

    Words = Image->Words;
    RtlCopyMemory(Words, Ps4VceLiverpoolCreateWords, sizeof(Ps4VceLiverpoolCreateWords));
    Words[2] = SessionHandle;
    Words[6] = Workspace->Config.ProfileIdc;
    Words[7] = Workspace->Config.LevelIdc;
    Words[11] = Workspace->Config.CodedWidth;
    Words[12] = Workspace->Config.CodedHeight;
    Words[13] = Words[14] = Workspace->Layout.Pitch;
    Words[15] = Ps4VceAlignUp(Workspace->Config.CodedHeight, 32) / 8;
    Ps4VceSetAddress(Words + 17, Base + Workspace->Layout.BitstreamOffset);
    Ps4VceSetAddress(Words + 20, Base + Workspace->Layout.MetadataOffset);
    Ps4VceSetAddress(Words + 48, Base + Workspace->Layout.HeaderOffset);
    Ps4VceSetAddress(Words + 53, Base + Workspace->Layout.HeaderOffset);
    Image->Dwords = RTL_NUMBER_OF(Ps4VceLiverpoolCreateWords);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4VceBuildGladiusCreate(
    _In_ const PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ ULONG SessionHandle,
    _Out_ PS4_VCE_COMMAND_IMAGE *Image)
{
    const ULONGLONG Base = Workspace != NULL ? Workspace->Private.GpuMcAddr : 0;
    NTSTATUS Status;
    ULONG *Words;

    if (Image == NULL || SessionHandle == 0 || Workspace == NULL || Workspace->Owner == NULL)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(Image, sizeof(*Image));
    if (Workspace->Config.ProfileIdc == PS4_VCE_H264_PROFILE_HIGH)
        return STATUS_NOT_SUPPORTED;
    Status = Ps4VceValidateWorkspace(Workspace, Workspace->Owner);
    if (!NT_SUCCESS(Status))
        return Status;
    if (RTL_NUMBER_OF(Ps4VceGladiusCreateWords) > PS4_VCE_IB_DWORDS)
        return STATUS_INTEGER_OVERFLOW;

    Words = Image->Words;
    RtlCopyMemory(Words, Ps4VceGladiusCreateWords, sizeof(Ps4VceGladiusCreateWords));
    Words[2] = SessionHandle;
    Words[25] = Workspace->Config.ProfileIdc;
    Words[26] = Workspace->Config.LevelIdc;
    Words[28] = Workspace->Config.CodedWidth;
    Words[29] = Workspace->Config.CodedHeight;
    Ps4VceSetAddress(Words + 10, Base + Workspace->Layout.MetadataOffset);
    Ps4VceSetAddress(Words + 15, Base);
    Ps4VceSetAddress(Words + 19, Base + Workspace->Layout.BitstreamOffset);
    Words[21] = Workspace->Layout.PoolBytes;
    Ps4VceSetAddress(Words + 31, Base + Workspace->Layout.HeaderOffset);
    Words[33] = Workspace->Layout.PoolBytes;
    Ps4VceSetAddress(Words + 40, Base + Workspace->Layout.FeedbackOffset);
    Image->Dwords = RTL_NUMBER_OF(Ps4VceGladiusCreateWords);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4VceBuildLiverpoolEncode(
    _In_ const PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ const PS4_VCE_H264_PICTURE *Picture,
    _In_ ULONGLONG InputGpuAddress,
    _Out_ PS4_VCE_COMMAND_IMAGE *Image)
{
    const PS4_VCE_H264_CONFIG *Config;
    NTSTATUS Status;
    ULONG FrameRate, Macroblocks, *Words;
    ULONGLONG Base, Chroma;

    if (Workspace == NULL || Workspace->Owner == NULL || Picture == NULL || Image == NULL ||
        InputGpuAddress == 0 || !Ps4VceValidH264Picture(Picture))
        return STATUS_INVALID_PARAMETER;
    Status = Ps4VceValidateWorkspace(Workspace, Workspace->Owner);
    if (!NT_SUCCESS(Status))
        return Status;
    if (RTL_NUMBER_OF(Ps4VceLiverpoolEncodeWords) > PS4_VCE_IB_DWORDS)
        return STATUS_INTEGER_OVERFLOW;
    Config = &Workspace->Config;
    FrameRate = Config->FrameRateNumerator / Config->FrameRateDenominator;
    if (!FrameRate)
        return STATUS_INTEGER_OVERFLOW;
    Macroblocks = (Config->CodedWidth / 16) * (Config->CodedHeight / 16);
    Base = Workspace->Private.GpuMcAddr;
    Chroma = InputGpuAddress + (ULONGLONG)Workspace->Layout.Pitch * Workspace->Layout.InputRows;

    RtlZeroMemory(Image, sizeof(*Image));
    Words = Image->Words;
    RtlCopyMemory(Words, Ps4VceLiverpoolEncodeWords, sizeof(Ps4VceLiverpoolEncodeWords));
    Words[2] = Workspace->NativeHandle;
    Words[6] = Config->ProfileIdc != PS4_VCE_H264_PROFILE_BASELINE;
    Words[8] = (Picture->Flags & PS4_VCE_H264_FLAG_INSERT_HEADERS) != 0;
    Words[14] = Words[15] = Words[16] = Words[17] = 0;
    Words[18] = Macroblocks;
    Words[30] = Macroblocks;
    Words[59] = Config->FrameRateNumerator;
    Words[61] = Config->QpI ? Config->QpI : Config->QpP;
    Words[62] = Config->QpP ? Config->QpP : Config->QpI;
    Words[65] = Config->FrameRateDenominator;
    Words[70] = Words[57] / FrameRate;
    Words[74] = Words[61];
    Words[76] = Words[62];
    Words[266] = Words[267] =
        Ps4VceLog2Ceil(Ps4VceMax(Config->CodedWidth, Config->CodedHeight)) + 3;
    Words[295] = Picture->PictureType;
    Words[299] = Picture->FrameNumber;
    Words[300] = Picture->PictureOrderCount;
    Ps4VceSetAddress(Words + 301, InputGpuAddress);
    Ps4VceSetAddress(Words + 303, Chroma);
    Ps4VceSetAddress(Words + 305, Base);
    Words[307] = Config->CodedHeight;
    Words[308] = Workspace->Layout.Pitch;
    Words[309] = Workspace->Layout.Pitch;
    Ps4VceSetAddress(Words + 312, Base + Workspace->Layout.BitstreamOffset);
    Ps4VceSetAddress(Words + 314, Base + Workspace->Layout.MetadataOffset);
    Ps4VceSetAddress(Words + 316, Base + Workspace->Layout.HeaderOffset);
    Ps4VceSetAddress(Words + 318, Base + Workspace->Layout.HeaderOffset);
    Image->Dwords = RTL_NUMBER_OF(Ps4VceLiverpoolEncodeWords);
    return STATUS_SUCCESS;
}

static VOID
Ps4VcePatchGladiusPacket(
    ULONG *Packet,
    const PS4_VCE_H264_WORKSPACE *Workspace,
    const PS4_VCE_H264_PICTURE *Picture,
    ULONGLONG InputGpuAddress)
{
    const PS4_VCE_H264_CONFIG *Config = &Workspace->Config;
    const ULONG Macroblocks =
        (Config->CodedWidth / 16) * (Config->CodedHeight / 16);
    const ULONG FrameRate = Config->FrameRateNumerator / Config->FrameRateDenominator;
    const ULONGLONG Chroma =
        InputGpuAddress + (ULONGLONG)Workspace->Layout.Pitch * Workspace->Layout.InputRows;

    switch (Packet[1])
    {
        case 0x04000002:
            Packet[0x3C / 4] = Macroblocks;
            Packet[0x7C / 4] = Macroblocks;
            break;
        case 0x04000004:
            Packet[0x08 / 4] = 0;
            Packet[0x14 / 4] = Config->FrameRateNumerator;
            Packet[0x1C / 4] = Config->QpI ? Config->QpI : Config->QpP;
            Packet[0x20 / 4] = Config->QpP ? Config->QpP : Config->QpI;
            Packet[0x24 / 4] = Packet[0x20 / 4];
            Packet[0x2C / 4] = Config->FrameRateDenominator;
            Packet[0x34 / 4] = Config->CodedWidth * Config->CodedHeight * 2;
            Packet[0x3C / 4] = FrameRate ? Packet[0x0C / 4] / FrameRate : 0;
            break;
        case 0x04000007:
            Packet[0x210 / 4] = Packet[0x214 / 4] =
                Ps4VceLog2Ceil(Ps4VceMax(Config->CodedWidth, Config->CodedHeight)) + 3;
            break;
        case 0x03000001:
            Packet[0x10 / 4] = Config->MaxBitstreamBytes;
            Packet[0x18 / 4] = Picture->FrameNumber;
            Packet[0x1C / 4] = Picture->PictureOrderCount;
            Packet[0x20 / 4] = Picture->PictureType;
            Ps4VceSetAddress(Packet + 0x28 / 4, InputGpuAddress);
            Ps4VceSetAddress(Packet + 0x30 / 4, Chroma);
            for (ULONG Index = 0; Index < 5; ++Index)
            {
                const ULONG Stride = Index ? Ps4VceAlignUp(Config->CodedWidth, 32) :
                                             Workspace->Layout.Pitch;
                Packet[(0x38 + Index * 0x24) / 4] = Stride;
                Packet[(0x3C + Index * 0x24) / 4] = Stride;
            }
            Packet[0xD8 / 4] = 1;
            Packet[0xDC / 4] = 1;
            Ps4VceSetAddress(Packet + 0xE4 / 4,
                             Workspace->Private.GpuMcAddr + Workspace->Layout.HeaderOffset);
            Packet[0xEC / 4] = Config->CodedWidth;
            Packet[0xF0 / 4] = Config->CodedHeight;
            break;
    }
}

NTSTATUS
Ps4VceBuildGladiusEncode(
    _In_ const PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ const PS4_VCE_H264_PICTURE *Picture,
    _In_ ULONGLONG InputGpuAddress,
    _In_ BOOLEAN Initial,
    _In_ BOOLEAN RateChanged,
    _Out_ PS4_VCE_COMMAND_IMAGE *Image)
{
    const ULONG *Template = NULL;
    ULONG TemplateDwords, Count, Offset;
    NTSTATUS Status;

    if (RateChanged)
        return STATUS_NOT_SUPPORTED;
    if (Workspace == NULL || Workspace->Owner == NULL || Picture == NULL || Image == NULL ||
        InputGpuAddress == 0 || !Ps4VceValidH264Picture(Picture))
        return STATUS_INVALID_PARAMETER;
    Status = Ps4VceValidateWorkspace(Workspace, Workspace->Owner);
    if (!NT_SUCCESS(Status))
        return Status;
    Template = Initial ? Ps4VceGladiusPictureWords : Ps4VceGladiusPWords;
    TemplateDwords = Initial ? RTL_NUMBER_OF(Ps4VceGladiusPictureWords) :
                               RTL_NUMBER_OF(Ps4VceGladiusPWords);
    if (TemplateDwords > PS4_VCE_IB_DWORDS)
        return STATUS_INTEGER_OVERFLOW;

    RtlZeroMemory(Image, sizeof(*Image));
    RtlCopyMemory(Image->Words, Template, TemplateDwords * sizeof(ULONG));
    Image->Words[2] = Workspace->NativeHandle;
    Count = TemplateDwords;
    for (Offset = 8; Offset < Count;)
    {
        ULONG Length = Image->Words[Offset] / sizeof(ULONG);
        if (Length < 2 || Length > Count - Offset)
            return STATUS_INVALID_IMAGE_FORMAT;
        if (Image->Words[Offset + 1] == 0x05000004)
        {
            Count -= Length;
            RtlMoveMemory(Image->Words + Offset, Image->Words + Offset + Length,
                          (Count - Offset) * sizeof(ULONG));
            continue;
        }
        Ps4VcePatchGladiusPacket(Image->Words + Offset, Workspace, Picture, InputGpuAddress);
        Offset += Length;
    }
    Image->Words[6] = Count * sizeof(ULONG);
    Image->Dwords = Count;
    return STATUS_SUCCESS;
}

#ifndef UNIT_TEST
static VOID
Ps4VceCopyNv12Input(
    _In_ const PS4_VCE_H264_WORKSPACE *Workspace,
    _In_reads_bytes_(InputBytes) const UCHAR *Input,
    _In_ ULONG InputBytes)
{
    const ULONG Width = Workspace->Config.CodedWidth;
    const ULONG Height = Workspace->Config.CodedHeight;
    const ULONG Pitch = Workspace->Layout.Pitch;
    const UCHAR *SourceY = Input;
    const UCHAR *SourceUv = Input + (SIZE_T)Width * Height;
    volatile UCHAR *TargetY = Workspace->Input.CpuVa;
    volatile UCHAR *TargetUv =
        (volatile UCHAR *)Workspace->Input.CpuVa +
        (SIZE_T)Pitch * Workspace->Layout.InputRows;

    RtlZeroMemory(Workspace->Input.CpuVa, Workspace->Input.Size);
    for (ULONG Row = 0; Row < Height; ++Row)
        RtlCopyMemory((PVOID)(TargetY + (SIZE_T)Row * Pitch),
                      SourceY + (SIZE_T)Row * Width, Width);
    for (ULONG Row = 0; Row < Height / 2; ++Row)
        RtlCopyMemory((PVOID)(TargetUv + (SIZE_T)Row * Pitch),
                      SourceUv + (SIZE_T)Row * Width, Width);
}

static BOOLEAN
Ps4VceIsAnnexB(const UCHAR *Data, ULONG Bytes)
{
    return Bytes >= 4 &&
           ((Data[0] == 0 && Data[1] == 0 && Data[2] == 1) ||
            (Data[0] == 0 && Data[1] == 0 && Data[2] == 0 && Data[3] == 1));
}

static NTSTATUS
Ps4VceReadOutputRecord(
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace,
    _Out_ ULONG *Start,
    _Out_ ULONG *Bytes)
{
    volatile UCHAR *Private = Workspace->Private.CpuVa;
    volatile UCHAR *Metadata = Private + Workspace->Layout.MetadataOffset;
    volatile UCHAR *Record = Metadata + 8 +
        (SIZE_T)Workspace->Record * Workspace->Layout.RecordBytes;
    const BOOLEAN Gladius = Workspace->Owner->Revision == Ps4VceRevisionGladius;
    ULONG Producer, Padding, Size, RingStart;

    for (ULONG Poll = 0; Poll < 10000; ++Poll)
    {
        KeMemoryBarrier();
        Producer = READ_REGISTER_ULONG((volatile ULONG *)Metadata + 1);
        RingStart = READ_REGISTER_ULONG((volatile ULONG *)Record +
            (Gladius ? 0x10 : 0x0C) / sizeof(ULONG));
        Size = READ_REGISTER_ULONG((volatile ULONG *)Record +
            (Gladius ? 0x14 : 0x10) / sizeof(ULONG));
        Padding = READ_REGISTER_ULONG((volatile ULONG *)Record + 0x1C / sizeof(ULONG));
        if ((!Gladius || Producer < 5) && Producer != Workspace->Record &&
            Size > Padding)
            break;
        KeStallExecutionProcessor(100);
    }
    if (Producer == Workspace->Record || Size <= Padding)
        return STATUS_IO_TIMEOUT;
    if (RingStart >= Workspace->Layout.PoolBytes ||
        Size - Padding > Workspace->Layout.PoolBytes)
        return STATUS_IO_DEVICE_ERROR;
    *Start = RingStart;
    *Bytes = Size - Padding;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4VceCopyOutput(
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ ULONG Start,
    _In_ ULONG Bytes,
    _Out_writes_bytes_to_(OutputBytes, *EncodedBytes) UCHAR *Output,
    _In_ ULONG OutputBytes,
    _Out_ ULONG *EncodedBytes)
{
    const volatile UCHAR *Pool = (const volatile UCHAR *)Workspace->Private.CpuVa +
                                   Workspace->Layout.BitstreamOffset;
    ULONG First, Second;
    volatile UCHAR *Metadata = (volatile UCHAR *)Workspace->Private.CpuVa +
                               Workspace->Layout.MetadataOffset;
    volatile ULONG *Record = (volatile ULONG *)(Metadata + 8 +
        (SIZE_T)Workspace->Record * Workspace->Layout.RecordBytes);

    *EncodedBytes = 0;
    if (Bytes == 0 || Bytes > OutputBytes || Start >= Workspace->Layout.PoolBytes)
        return STATUS_BUFFER_TOO_SMALL;
    First = min(Bytes, Workspace->Layout.PoolBytes - Start);
    Second = Bytes - First;
    RtlCopyMemory(Output, (const VOID *)(Pool + Start), First);
    if (Second)
        RtlCopyMemory(Output + First, (const VOID *)Pool, Second);
    if (!Ps4VceIsAnnexB(Output, Bytes))
        return STATUS_IO_DEVICE_ERROR;
    if (Workspace->Owner->Revision == Ps4VceRevisionLiverpool)
    {
        ULONG PatchedBytes = 0;
        NTSTATUS Status = Ps4VcePatchLiverpoolSps(
            Output, Bytes, OutputBytes,
            Workspace->Config.CodedWidth, Workspace->Config.CodedHeight,
            Workspace->Config.VisibleWidth, Workspace->Config.VisibleHeight,
            Workspace->Config.FrameRateNumerator, Workspace->Config.FrameRateDenominator,
            Workspace->Config.ProfileIdc, &PatchedBytes);
        if (!NT_SUCCESS(Status))
            return Status;
        Bytes = PatchedBytes;
    }
    *EncodedBytes = Bytes;
    Record[(Workspace->Owner->Revision == Ps4VceRevisionGladius ? 0x14 : 0x10) /
           sizeof(ULONG)] = 0;
    ((volatile ULONG *)Metadata)[0] = (Workspace->Record + 1) % 5;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4VceEncodeH264Packed(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ const PS4_VCE_H264_PICTURE *Picture,
    _In_reads_bytes_(InputBytes) const UCHAR *Input,
    _In_ ULONG InputBytes,
    _Out_writes_bytes_to_(OutputBytes, *EncodedBytes) UCHAR *Output,
    _In_ ULONG OutputBytes,
    _Out_ ULONG *EncodedBytes,
    _Out_ PS4_VCE_COMMAND_IMAGE *Scratch)
{
    PS4_VCE_REVISION Revision;
    PS4_VCE_COMMAND_IMAGE Command;
    ULONG Start, Bytes;
    NTSTATUS Status = Ps4VceRevisionForDevice(PciVendorId, PciDeviceId, &Revision);

    if (EncodedBytes == NULL)
        return STATUS_INVALID_PARAMETER;
    *EncodedBytes = 0;
    if (!NT_SUCCESS(Status))
        return Status;
    if (Owner == NULL || Workspace == NULL || Workspace->Owner != Owner ||
        Owner->Revision != Revision || Workspace->State != Ps4VceSessionOpen ||
        Owner->DmaState != Ps4VceDmaArmed || Picture == NULL || Input == NULL ||
        Output == NULL || Scratch == NULL || OutputBytes == 0 ||
        !Ps4VceValidH264Picture(Picture) ||
        InputBytes != Ps4VceGetPackedNv12Bytes(Workspace->Config.CodedWidth,
                                               Workspace->Config.CodedHeight) ||
        OutputBytes < Workspace->Config.MaxBitstreamBytes)
        return STATUS_INVALID_PARAMETER;
    if (!Workspace->HasEncodedPicture &&
        Picture->PictureType != PS4_VCE_H264_PICTURE_IDR)
        return STATUS_INVALID_PARAMETER;

    Ps4VceCopyNv12Input(Workspace, Input, InputBytes);
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Owner->Gmc);
    RtlZeroMemory(&Command, sizeof(Command));
    Status = Revision == Ps4VceRevisionLiverpool ?
        Ps4VceBuildLiverpoolEncode(Workspace, Picture, Workspace->Input.GpuMcAddr, &Command) :
        Ps4VceBuildGladiusEncode(Workspace, Picture, Workspace->Input.GpuMcAddr,
                                 !Workspace->HasEncodedPicture, FALSE, &Command);
    if (!NT_SUCCESS(Status))
        return Status;
    *Scratch = Command;
    Status = Ps4VceSubmitCommand(Owner, Workspace, Scratch);
    if (!NT_SUCCESS(Status))
    {
        Workspace->State = Ps4VceSessionAfterSubmissionFailure(
            Workspace->State, Owner->DmaState);
        return Status;
    }
    Status = Ps4VceReadOutputRecord(Workspace, &Start, &Bytes);
    if (!NT_SUCCESS(Status))
    {
        Workspace->State = Ps4VceSessionUnproven;
        Owner->DmaState = Ps4VceDmaDrainRequired;
        Ps4VideoQueueQuarantine(&Owner->Queue, Status);
        return Status;
    }
    Status = Ps4VceCopyOutput(Workspace, Start, Bytes, Output, OutputBytes, EncodedBytes);
    if (!NT_SUCCESS(Status))
    {
        Workspace->State = Ps4VceSessionUnproven;
        Owner->DmaState = Ps4VceDmaDrainRequired;
        Ps4VideoQueueQuarantine(&Owner->Queue, Status);
        return Status;
    }
    Workspace->Record = (Workspace->Record + 1) % 5;
    Workspace->HasEncodedPicture = TRUE;
    return STATUS_SUCCESS;
}
#endif /* UNIT_TEST */
