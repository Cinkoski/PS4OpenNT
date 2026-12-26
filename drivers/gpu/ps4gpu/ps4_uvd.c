/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Prepare and inspect Liverpool Refresh UVD 5.0 bring-up
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

/*
 * Portions follow uvd_v5_0.c of the Linux amdgpu driver (MIT):
 * Copyright 2014 Advanced Micro Devices, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 */

#ifndef UNIT_TEST
#include <ntifs.h>
#include <ndk/rtlfuncs.h>
#endif
#include "ps4_uvd.h"
#ifndef UNIT_TEST
#include "ps4_ih.h"
#endif
#include <ps4/ps4gpu_model.h>
#include <ps4/ps4uvd_h264_bits.h>
#include "ps4_fw.h"
#include "ps4_log.h"

#define PS4_UVD_SRBM_STATUS            0x0394UL
#define PS4_UVD_SRBM_SOFT_RESET        0x0398UL
#define PS4_UVD_SRBM_BUSY              0x00080000UL
#define PS4_UVD_SRBM_REQUEST_PENDING   0x00000002UL
#define PS4_UVD_SRBM_RESET_ASSERTED    0x00040000UL
/* gmc_7_0_{d,sh_mask}.h: per-client outstanding transactions at the MC hub. */
#define PS4_UVD_MC_HUB_IDLE_STATUS     0x0847UL
#define PS4_UVD_MC_HUB_OUTSTANDING     0x00000C00UL
#define PS4_UVD_MC_HUB_OUTSTANDING_WRITE 0x00000800UL
#define PS4_UVD_MC_TRAFFIC_SAMPLES     1000UL
#define PS4_UVD_MC_HUB_READ_CONTROL    0x0861UL
#define PS4_UVD_MC_HUB_WRITE_CONTROL   0x0878UL
#define PS4_UVD_LIVERPOOL_FW_BYTES     (PS4_UVD_LIVERPOOL_UCODE_OFFSET + PS4_UVD_LIVERPOOL_UCODE_BYTES)
#define PS4_UVD_LIVERPOOL_RING_BYTES   (PS4_UVD_LIVERPOOL_RING_DWORDS * sizeof(ULONG))
#define PS4_UVD_LIVERPOOL_CACHE0_BYTES 0x7D000UL
#define PS4_UVD_LIVERPOOL_CACHE1_BYTES 0x40000UL
#define PS4_UVD_LIVERPOOL_CACHE2_BYTES 0x120800UL
#define PS4_UVD_LIVERPOOL_CACHE2_START (PS4_UVD_LIVERPOOL_CACHE0_BYTES + PS4_UVD_LIVERPOOL_CACHE1_BYTES)

#define PS4_UVD_GB_ADDR_CONFIG          0x263EUL
#define PS4_UVD_GPCOM_CMD               0x3BC3UL
#define PS4_UVD_GPCOM_DATA_LOW          0x3BC4UL
#define PS4_UVD_GPCOM_DATA_HIGH         0x3BC5UL
#define PS4_UVD_ENGINE_CNTL             0x3BC6UL
#define PS4_UVD_UDEC_ADDR_CONFIG        0x3BD3UL
#define PS4_UVD_UDEC_DB_ADDR_CONFIG     0x3BD4UL
#define PS4_UVD_UDEC_DBW_ADDR_CONFIG    0x3BD5UL
#define PS4_UVD_SUVD_CGC_GATE           0x3BE4UL
#define PS4_UVD_SUVD_CGC_STATUS         0x3BE5UL
#define PS4_UVD_NO_OP                   0x3BFFUL
#define PS4_UVD_IB_BASE_LOW             0x3C67UL
#define PS4_UVD_IB_BASE_HIGH            0x3C66UL
#define PS4_UVD_VCPU_CACHE_BASE_LOW     0x3C5FUL
#define PS4_UVD_VCPU_CACHE_BASE_HIGH    0x3C5EUL
#define PS4_UVD_RBC_RING_BASE_LOW       0x3C69UL
#define PS4_UVD_RBC_RING_BASE_HIGH      0x3C68UL
#define PS4_UVD_CGC_GATE                0x3D2AUL
#define PS4_UVD_CGC_STATUS              0x3D2BUL
#define PS4_UVD_LMI_CTRL2                0x3D3DUL
#define PS4_UVD_MASTINT_EN               0x3D40UL
#define PS4_UVD_LMI_STATUS               0x3D67UL
#define PS4_UVD_VCPU_CACHE_OFFSET0       0x3D82UL
#define PS4_UVD_VCPU_CACHE_SIZE0         0x3D83UL
#define PS4_UVD_VCPU_CACHE_OFFSET1       0x3D84UL
#define PS4_UVD_VCPU_CACHE_SIZE1         0x3D85UL
#define PS4_UVD_VCPU_CACHE_OFFSET2       0x3D86UL
#define PS4_UVD_VCPU_CACHE_SIZE2         0x3D87UL
#define PS4_UVD_VCPU_CNTL                0x3D98UL
#define PS4_UVD_SOFT_RESET               0x3DA0UL
#define PS4_UVD_RBC_IB_VMID             0x3DA1UL
#define PS4_UVD_IB_SIZE                 0x3DA2UL
#define PS4_UVD_RBC_RING_VMID           0x3DA3UL
#define PS4_UVD_RBC_RB_RPTR             0x3DA4UL
#define PS4_UVD_RBC_RB_WPTR             0x3DA5UL
#define PS4_UVD_RBC_RB_WPTR_CNTL         0x3DA6UL
#define PS4_UVD_RBC_RB_CNTL              0x3DA9UL
#define PS4_UVD_STATUS                   0x3DAFUL
#define PS4_UVD_CONTEXT_ID              0x3DBDUL
#define PS4_UVD_LIVERPOOL_TRAP_REG       0x3D7FUL
#define PS4_UVD_LIVERPOOL_FENCE_CMD      0x80000000UL
#define PS4_UVD_LIVERPOOL_MC_LIMIT      (1ULL << 40)
#define PS4_UVD_MESSAGE_BYTES          0xDE4UL
#define PS4_UVD_H264_CODEC_WORD        56UL
#define PS4_UVD_H264_EXTENSION_WORD    (PS4_UVD_H264_CODEC_WORD + 768UL)
#define PS4_UVD_H264_DPB_SLOTS         17UL
#define PS4_UVD_H264_BITSTREAM_ALIGN   128UL
#define PS4_UVD_H264_TARGET_ALIGN      256UL

#define PS4_UVD_CMD_MESSAGE            0x000UL
#define PS4_UVD_CMD_DPB                0x001UL
#define PS4_UVD_CMD_TARGET             0x002UL
#define PS4_UVD_CMD_FEEDBACK           0x003UL
#define PS4_UVD_CMD_BITSTREAM          0x100UL
#define PS4_UVD_BUFFER_COMMAND_DWORDS  6UL

#define PS4_UVD_MASTINT_VCPU_AND_SYS     0x0006UL
#define PS4_UVD_RBC_NO_FETCH            0x00010000UL
#define PS4_UVD_RBC_WPTR_POLL           0x00100000UL
#define PS4_UVD_RBC_NO_UPDATE           0x01000000UL
#define PS4_UVD_RBC_RPTR_WRITEBACK      0x10000000UL
#define PS4_UVD_RBC_RING_SIZE_MASK      0x0000001FUL
#define PS4_UVD_RBC_RING_SIZE_LOG2      12UL
#define PS4_UVD_RBC_BLOCK_SIZE_MASK     0x00001F00UL
#define PS4_UVD_RBC_BLOCK_SIZE_NATIVE   0x00000100UL
#define PS4_UVD_RBC_MMIO_POINTER_MODE   (PS4_UVD_RBC_NO_UPDATE | PS4_UVD_RBC_BLOCK_SIZE_NATIVE | \
                                        PS4_UVD_RBC_RING_SIZE_LOG2)
#define PS4_UVD_LIVERPOOL_UDEC_CONFIG   0x12011003UL
#define PS4_UVD_RBC_RING_VMID_MASK      0xFUL
#define PS4_UVD_STATUS_RBC_BUSY         0x0001UL
#define PS4_UVD_STATUS_VCPU_READY       0x0002UL
#define PS4_UVD_LMI_STALL_UMC            0x0100UL
#define PS4_UVD_LMI_UMC_RAW_CLEAN        0x0240UL
#define PS4_UVD_LMI_POST_RESET_CLEAN    0x003FUL
#define PS4_UVD_LIVERPOOL_LOCAL_RESET   0x20FFUL
#define PS4_UVD_VCPU_CLOCK_ENABLE       0x0200UL
#define PS4_UVD_STOP_POLLS              10000UL
#define PS4_UVD_STOP_POLL_STEP_US       10UL
#define PS4_UVD_ECHO_POLLS              1000UL
#define PS4_UVD_ECHO_POLL_STEP_US       10UL
#define PS4_UVD_WAIT_TIMEOUT_100NS      10000000ULL
#define PS4_UVD_WAIT_STEP_100NS         10000ULL

static DECLSPEC_ALIGN(8) volatile LONGLONG Ps4UvdBootEpoch;

C_ASSERT(sizeof(PS4_COMMON_FW_HEADER) == 32);
C_ASSERT(PS4_UVD_LIVERPOOL_UCODE_BYTES <= PS4_UVD_LIVERPOOL_CACHE0_BYTES);
C_ASSERT(PS4_UVD_LIVERPOOL_UCODE_BYTES % sizeof(ULONG) == 0);
C_ASSERT((PS4_UVD_LIVERPOOL_CACHE0_BYTES % 8) == 0);
C_ASSERT((PS4_UVD_LIVERPOOL_CACHE2_START % 8) == 0);
C_ASSERT(PS4_UVD_LIVERPOOL_CACHE2_START + PS4_UVD_LIVERPOOL_CACHE2_BYTES <= PS4_UVD_LIVERPOOL_VCPU_BYTES);
C_ASSERT(PS4_UVD_LIVERPOOL_VCPU_BYTES % PAGE_SIZE == 0);
C_ASSERT(PS4_UVD_LIVERPOOL_RING_BYTES == PAGE_SIZE);
C_ASSERT(PS4_UVD_LIVERPOOL_RING_BYTES == (1UL << PS4_UVD_RBC_RING_SIZE_LOG2));
C_ASSERT((PS4_UVD_LIVERPOOL_RING_DWORDS & (PS4_UVD_LIVERPOOL_RING_DWORDS - 1)) == 0);
C_ASSERT(PS4_UVD_LIVERPOOL_FETCH_DWORDS % 2 == 0);
C_ASSERT(PS4_UVD_LIVERPOOL_RING_DWORDS % PS4_UVD_LIVERPOOL_FETCH_DWORDS == 0);
C_ASSERT(PS4_UVD_MESSAGE_BYTES <= PAGE_SIZE);
C_ASSERT(sizeof(((PS4_UVD_SESSION_COMMAND *)0)->Message) == PAGE_SIZE);
C_ASSERT(sizeof(((PS4_UVD_H264_DECODE *)0)->Message) == PAGE_SIZE);
C_ASSERT((PS4_UVD_H264_EXTENSION_WORD + 65) * sizeof(ULONG) == PS4_UVD_MESSAGE_BYTES);
C_ASSERT(sizeof(((PS4_UVD_H264_DECODE *)0)->IndirectBuffer) ==
         (5 * PS4_UVD_BUFFER_COMMAND_DWORDS + 2) * sizeof(ULONG));
C_ASSERT(sizeof(PS4_UVD_H264_UPLOAD_HEADER) <= PS4_UVD_LIVERPOOL_H264_BITSTREAM_OFFSET);
C_ASSERT(offsetof(PS4_UVD_H264_UPLOAD_HEADER, Feedback) == PAGE_SIZE);
C_ASSERT(offsetof(PS4_UVD_H264_UPLOAD_HEADER, IndirectBuffer) % 256 == 0);

const PS4_UVD_VCPU_LAYOUT Ps4UvdLiverpoolVcpuLayout =
{
    {0, PS4_UVD_LIVERPOOL_CACHE0_BYTES / 8, PS4_UVD_LIVERPOOL_CACHE2_START / 8},
    {PS4_UVD_LIVERPOOL_CACHE0_BYTES, PS4_UVD_LIVERPOOL_CACHE1_BYTES, PS4_UVD_LIVERPOOL_CACHE2_BYTES}
};

static BOOLEAN
Ps4UvdIsLiverpoolRefresh(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature)
{
    PS4GPU_CORE_PCI_PROFILE Profile;

    return Ps4GpuCoreLookupPciProfile(PciVendorId, PciDeviceId, &Profile) &&
           Profile.Model == Ps4GpuCoreModelLiverpoolRefresh &&
           Ps4GpuCoreProfileMatchesCpu(&Profile, CpuSignature);
}

NTSTATUS
Ps4UvdReadLiverpoolBootState(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_reads_bytes_(MmioLength) volatile UCHAR *Mmio,
    _In_ ULONG MmioLength,
    _Out_ PS4_UVD_BOOT_STATE *State)
{
    ULONG SrbmStatus;
    ULONG SrbmSoftReset;

    if (!Ps4UvdIsLiverpoolRefresh(PciVendorId, PciDeviceId, CpuSignature))
        return STATUS_NOT_SUPPORTED;

    if (Mmio == NULL || State == NULL ||
        MmioLength < (PS4_UVD_SRBM_SOFT_RESET + 1) * sizeof(ULONG))
    {
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: UVD Liverpool boot snapshot requires a direct SRBM mapping and output buffer\n");
        return STATUS_INVALID_PARAMETER;
    }

    SrbmStatus = READ_REGISTER_ULONG((volatile ULONG *)Mmio + PS4_UVD_SRBM_STATUS);
    SrbmSoftReset = READ_REGISTER_ULONG((volatile ULONG *)Mmio + PS4_UVD_SRBM_SOFT_RESET);
    if (SrbmStatus == 0xFFFFFFFFUL || SrbmSoftReset == 0xFFFFFFFFUL)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: UVD Liverpool boot snapshot received an all-ones SRBM read\n");
        return STATUS_DEVICE_NOT_READY;
    }

    State->SrbmStatus = SrbmStatus;
    State->SrbmSoftReset = SrbmSoftReset;
    State->Busy = (SrbmStatus & PS4_UVD_SRBM_BUSY) != 0;
    State->RequestPending = (SrbmStatus & PS4_UVD_SRBM_REQUEST_PENDING) != 0;
    State->ResetAsserted = (SrbmSoftReset & PS4_UVD_SRBM_RESET_ASSERTED) != 0;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdReadLiverpoolRegisterSnapshot(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_reads_bytes_(MmioLength) volatile UCHAR *Mmio,
    _In_ ULONG MmioLength,
    _Out_ PS4_UVD_REGISTER_SNAPSHOT *Snapshot)
{
    PS4_UVD_BOOT_STATE Srbm;
    PS4_UVD_REGISTER_SNAPSHOT Sample;
    const struct
    {
        ULONG Register;
        ULONG *Value;
    } Reads[] =
    {
        {PS4_UVD_STATUS, &Sample.Status},
        {PS4_UVD_VCPU_CNTL, &Sample.VcpuControl},
        {PS4_UVD_SOFT_RESET, &Sample.SoftReset},
        {PS4_UVD_CGC_GATE, &Sample.CgcGate},
        {PS4_UVD_CGC_STATUS, &Sample.CgcStatus},
        {PS4_UVD_SUVD_CGC_GATE, &Sample.SuvdCgcGate},
        {PS4_UVD_SUVD_CGC_STATUS, &Sample.SuvdCgcStatus},
        {PS4_UVD_LMI_CTRL2, &Sample.LmiControl2},
        {PS4_UVD_LMI_STATUS, &Sample.LmiStatus},
        {PS4_UVD_MC_HUB_READ_CONTROL, &Sample.McHubReadControl},
        {PS4_UVD_MC_HUB_WRITE_CONTROL, &Sample.McHubWriteControl},
        {PS4_UVD_RBC_RB_CNTL, &Sample.RingControl},
        {PS4_UVD_RBC_IB_VMID, &Sample.IbVmid},
        {PS4_UVD_RBC_RING_VMID, &Sample.RingVmid},
        {PS4_UVD_RBC_RING_BASE_LOW, &Sample.RingBaseLow},
        {PS4_UVD_RBC_RING_BASE_HIGH, &Sample.RingBaseHigh},
        {PS4_UVD_RBC_RB_RPTR, &Sample.RingReadPointer},
        {PS4_UVD_RBC_RB_WPTR, &Sample.RingWritePointer},
        {PS4_UVD_GB_ADDR_CONFIG, &Sample.GbAddressConfig},
        {PS4_UVD_UDEC_ADDR_CONFIG, &Sample.UdecAddressConfig},
        {PS4_UVD_UDEC_DB_ADDR_CONFIG, &Sample.UdecDbAddressConfig},
        {PS4_UVD_UDEC_DBW_ADDR_CONFIG, &Sample.UdecDbwAddressConfig}
    };
    NTSTATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    if (Mmio == NULL || (ULONG_PTR)Mmio % sizeof(ULONG) != 0 || Snapshot == NULL ||
        MmioLength < (PS4_UVD_STATUS + 1) * sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;

    Status = Ps4UvdReadLiverpoolBootState(PciVendorId, PciDeviceId, CpuSignature,
                                         Mmio, MmioLength, &Srbm);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Srbm.Busy || Srbm.RequestPending || Srbm.ResetAsserted)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: UVD local registers not sampled: SRBM_STATUS=0x%08lx SRBM_SOFT_RESET=0x%08lx\n",
                  Srbm.SrbmStatus, Srbm.SrbmSoftReset);
        return STATUS_DEVICE_NOT_READY;
    }

    for (ULONG Index = 0; Index < RTL_NUMBER_OF(Reads); ++Index)
    {
        ULONG Value = READ_REGISTER_ULONG((volatile ULONG *)Mmio + Reads[Index].Register);

        if (Value == 0xFFFFFFFFUL)
        {
            Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: UVD local register 0x%04lx unreadable; snapshot abandoned\n",
                      Reads[Index].Register);
            return STATUS_DEVICE_NOT_READY;
        }
        *Reads[Index].Value = Value;
    }

    Sample.SrbmStatus = Srbm.SrbmStatus;
    Sample.SrbmSoftReset = Srbm.SrbmSoftReset;
    *Snapshot = Sample;
    return STATUS_SUCCESS;
}

typedef struct _PS4_UVD_STOP_REGISTERS
{
    volatile ULONG *Mmio;
    PULONG IoIndex;
    PULONG IoData;
} PS4_UVD_STOP_REGISTERS;

static ULONG
Ps4UvdAccessStopPortRegister(
    _In_ const PS4_UVD_STOP_REGISTERS *Registers,
    _In_ ULONG Offset,
    _In_ BOOLEAN Write,
    _In_ ULONG Value)
{
    const ULONG ByteOffset = Offset * sizeof(ULONG);
    ULONG Readback = 0xFFFFFFFFUL;
    ULONG SavedIndex;
    KIRQL OldIrql;

    Ps4Gmc7AcquireIndirectAccess(&OldIrql);
    SavedIndex = READ_PORT_ULONG(Registers->IoIndex);
    if (SavedIndex != 0xFFFFFFFFUL)
    {
        WRITE_PORT_ULONG(Registers->IoIndex, ByteOffset);
        if (READ_PORT_ULONG(Registers->IoIndex) == ByteOffset)
        {
            if (Write)
                WRITE_PORT_ULONG(Registers->IoData, Value);
            Readback = READ_PORT_ULONG(Registers->IoData);
        }
        WRITE_PORT_ULONG(Registers->IoIndex, SavedIndex);
        if (READ_PORT_ULONG(Registers->IoIndex) != SavedIndex)
            Readback = 0xFFFFFFFFUL;
    }
    Ps4Gmc7ReleaseIndirectAccess(OldIrql);
    return Readback;
}

static ULONG
Ps4UvdReadStopRegister(
    _In_ const PS4_UVD_STOP_REGISTERS *Registers,
    _In_ ULONG Offset)
{
    if (Registers->Mmio != NULL)
        return READ_REGISTER_ULONG(Registers->Mmio + Offset);
    return Ps4UvdAccessStopPortRegister(Registers, Offset, FALSE, 0);
}

static NTSTATUS
Ps4UvdWriteStopControl(
    _In_ const PS4_UVD_STOP_REGISTERS *Registers,
    _In_ ULONG Offset,
    _In_ ULONG Value,
    _In_ ULONG Mask)
{
    ULONG Readback;

    if (Registers->Mmio != NULL)
    {
        WRITE_REGISTER_ULONG(Registers->Mmio + Offset, Value);
        Readback = READ_REGISTER_ULONG(Registers->Mmio + Offset);
    }
    else
        Readback = Ps4UvdAccessStopPortRegister(Registers, Offset, TRUE, Value);
    if (Readback != 0xFFFFFFFFUL && (Readback & Mask) == (Value & Mask))
        return STATUS_SUCCESS;

    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool stop register 0x%04lx readback 0x%08lx "
              "(wanted 0x%08lx, mask 0x%08lx); keep DMA buffers pinned\n",
              Offset, Readback, Value, Mask);
    return Readback == 0xFFFFFFFFUL ? STATUS_DEVICE_NOT_READY : STATUS_IO_DEVICE_ERROR;
}

static NTSTATUS
Ps4UvdWaitStopRegister(
    _In_ const PS4_UVD_STOP_REGISTERS *Registers,
    _In_ ULONG Offset,
    _In_ ULONG Mask,
    _In_ ULONG Expected)
{
    for (ULONG Poll = 0; Poll < PS4_UVD_STOP_POLLS; ++Poll)
    {
        ULONG Value = Ps4UvdReadStopRegister(Registers, Offset);

        if (Value == 0xFFFFFFFFUL)
            return STATUS_DEVICE_NOT_READY;
        if ((Value & Mask) == Expected)
            return STATUS_SUCCESS;

        KeStallExecutionProcessor(PS4_UVD_STOP_POLL_STEP_US);
    }

    return STATUS_IO_TIMEOUT;
}

static NTSTATUS
Ps4UvdValidateStop(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_opt_ const PS4_UVD_DMA_STATE *DmaState)
{
    if (!Ps4UvdIsLiverpoolRefresh(PciVendorId, PciDeviceId, CpuSignature))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD quiesce not supported on this revision\n");
        return STATUS_NOT_SUPPORTED;
    }

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool quiesce requires PASSIVE_LEVEL\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    if (DmaState == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool quiesce requires DMA state\n");
        return STATUS_INVALID_PARAMETER;
    }

    if (*DmaState != Ps4UvdDmaStopped && *DmaState != Ps4UvdDmaArmed &&
        *DmaState != Ps4UvdDmaDrainRequired)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool quiesce requires an armed or drain-required DMA state\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4UvdStopMmioRangeValid(
    _In_opt_ volatile UCHAR *Mmio,
    _In_ ULONG MmioLength)
{
    return Mmio != NULL && (ULONG_PTR)Mmio % sizeof(ULONG) == 0 &&
           MmioLength >= (PS4_UVD_STATUS + 1) * sizeof(ULONG);
}

static BOOLEAN
Ps4UvdIoRangeValid(
    _In_ ULONG_PTR IoBase,
    _In_ ULONG IoLength)
{
    return IoBase != 0 && IoBase % sizeof(ULONG) == 0 &&
           IoBase <= 0x10000UL - 2 * sizeof(ULONG) && IoLength >= 2 * sizeof(ULONG);
}

NTSTATUS
Ps4UvdReadLiverpoolSrbmViaIo(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_ ULONG_PTR IoBase,
    _In_ ULONG IoLength,
    _Out_ ULONG *SrbmStatus,
    _Out_ ULONG *SrbmReset)
{
    ULONG Status, Reset;

    if (!Ps4UvdIsLiverpoolRefresh(PciVendorId, PciDeviceId, CpuSignature))
        return STATUS_NOT_SUPPORTED;
    if (!Ps4UvdIoRangeValid(IoBase, IoLength) || SrbmStatus == NULL || SrbmReset == NULL)
        return STATUS_INVALID_PARAMETER;

    const PS4_UVD_STOP_REGISTERS Registers =
    {
        .IoIndex = (PULONG)IoBase,
        .IoData = (PULONG)(IoBase + sizeof(ULONG))
    };
    Status = Ps4UvdReadStopRegister(&Registers, PS4_UVD_SRBM_STATUS);
    Reset = Ps4UvdReadStopRegister(&Registers, PS4_UVD_SRBM_SOFT_RESET);
    if (Status == 0xFFFFFFFFUL || Reset == 0xFFFFFFFFUL)
        return STATUS_DEVICE_NOT_READY;

    *SrbmStatus = Status;
    *SrbmReset = Reset;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4UvdPulseLiverpoolSrbm(const PS4_UVD_STOP_REGISTERS *Registers, BOOLEAN PendingRing)
{
    const ULONG Original = Ps4UvdReadStopRegister(Registers, PS4_UVD_SRBM_SOFT_RESET);
    const ULONG Srbm = Ps4UvdReadStopRegister(Registers, PS4_UVD_SRBM_STATUS);
    const ULONG Hub = Ps4UvdReadStopRegister(Registers, PS4_UVD_MC_HUB_IDLE_STATUS);
    const ULONG BusyMask = PS4_UVD_SRBM_REQUEST_PENDING | (PendingRing ? 0 : PS4_UVD_SRBM_BUSY);
    if (Original == 0xFFFFFFFFUL || Srbm == 0xFFFFFFFFUL || Hub == 0xFFFFFFFFUL ||
        (Original & PS4_UVD_SRBM_RESET_ASSERTED) || (Srbm & BusyMask) ||
        (Hub & PS4_UVD_MC_HUB_OUTSTANDING))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD SRBM reset probe refused: reset=%08lx SRBM=%08lx hub=%08lx\n",
                  Original, Srbm, Hub);
        return STATUS_INVALID_DEVICE_STATE;
    }

    /* Bit and delay from Linux uvd_v5_0_soft_reset. */
    NTSTATUS Status = Ps4UvdWriteStopControl(Registers, PS4_UVD_SRBM_SOFT_RESET,
                                            Original | PS4_UVD_SRBM_RESET_ASSERTED, 0xFFFFFFFFUL);
    if (Status == STATUS_SUCCESS)
    {
        LARGE_INTEGER Delay;
        Delay.QuadPart = -50000;
        Status = KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        if (Status == STATUS_SUCCESS)
            Status = Ps4UvdWaitStopRegister(Registers, PS4_UVD_MC_HUB_IDLE_STATUS,
                                             PS4_UVD_MC_HUB_OUTSTANDING, 0);
        if (Status == STATUS_SUCCESS &&
            Ps4UvdReadStopRegister(Registers, PS4_UVD_SRBM_SOFT_RESET) != (Original | PS4_UVD_SRBM_RESET_ASSERTED))
            Status = STATUS_IO_DEVICE_ERROR;
    }
    const NTSTATUS Restore = Ps4UvdWriteStopControl(Registers, PS4_UVD_SRBM_SOFT_RESET, Original, 0xFFFFFFFFUL);
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD SRBM reset probe: assert/idle=0x%08lx restore=0x%08lx (%s)\n",
              (ULONG)Status, (ULONG)Restore, PendingRing ? "blocked ring" : "already stopped");
    return Restore == STATUS_SUCCESS ? Status : Restore;
}

NTSTATUS
Ps4UvdProbeLiverpoolSrbmReset(USHORT PciVendorId, USHORT PciDeviceId, ULONG CpuSignature,
                             ULONG_PTR IoBase, ULONG IoLength, PS4_UVD_DMA_STATE DmaState)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || DmaState != Ps4UvdDmaStopped)
        return STATUS_INVALID_DEVICE_STATE;
    if (!Ps4UvdIsLiverpoolRefresh(PciVendorId, PciDeviceId, CpuSignature))
        return STATUS_NOT_SUPPORTED;
    if (!Ps4UvdIoRangeValid(IoBase, IoLength))
        return STATUS_INVALID_PARAMETER;

    const PS4_UVD_STOP_REGISTERS Registers = {
        .IoIndex = (PULONG)IoBase, .IoData = (PULONG)(IoBase + sizeof(ULONG))
    };
    return Ps4UvdPulseLiverpoolSrbm(&Registers, FALSE);
}

static NTSTATUS
Ps4UvdQuiesceLiverpoolRegisters(
    _In_ const PS4_UVD_STOP_REGISTERS *Registers,
    _In_opt_ const PS4_UVD_STOP_REGISTERS *Fallback,
    _Inout_ PS4_UVD_DMA_STATE *DmaState)
{
    ULONG InterruptControl, RingControl, LmiControl, VcpuControl;
    NTSTATUS Status, ResetStatus;

    NT_ASSERT(*DmaState == Ps4UvdDmaArmed || *DmaState == Ps4UvdDmaDrainRequired);
    /* A retry after a failed stop must not mistake reset state for a successful drain. */
    *DmaState = Ps4UvdDmaStopUnproven;
    for (;;)
    {
        InterruptControl = Ps4UvdReadStopRegister(Registers, PS4_UVD_MASTINT_EN);
        RingControl = Ps4UvdReadStopRegister(Registers, PS4_UVD_RBC_RB_CNTL);
        LmiControl = Ps4UvdReadStopRegister(Registers, PS4_UVD_LMI_CTRL2);
        if (InterruptControl != 0xFFFFFFFFUL && RingControl != 0xFFFFFFFFUL && LmiControl != 0xFFFFFFFFUL)
            break;
        if (Fallback == NULL)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool stop controls unreadable; keep DMA buffers pinned\n");
            return STATUS_DEVICE_NOT_READY;
        }

        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool BAR4 stop controls unreadable; trying BAR5 before control writes\n");
        Registers = Fallback;
        Fallback = NULL;
    }

    Status = Ps4UvdWriteStopControl(Registers, PS4_UVD_MASTINT_EN,
                                   InterruptControl & ~PS4_UVD_MASTINT_VCPU_AND_SYS,
                                   PS4_UVD_MASTINT_VCPU_AND_SYS);
    if (Status != STATUS_SUCCESS)
        return Status;

    Status = Ps4UvdWriteStopControl(Registers, PS4_UVD_RBC_RB_CNTL,
                                   RingControl | PS4_UVD_RBC_NO_FETCH, PS4_UVD_RBC_NO_FETCH);
    if (Status != STATUS_SUCCESS)
        return Status;

    Status = Ps4UvdWriteStopControl(Registers, PS4_UVD_LMI_CTRL2,
                                   LmiControl | PS4_UVD_LMI_STALL_UMC, PS4_UVD_LMI_STALL_UMC);
    if (Status != STATUS_SUCCESS)
        return Status;

    Status = Ps4UvdWaitStopRegister(Registers, PS4_UVD_LMI_STATUS,
                                   PS4_UVD_LMI_UMC_RAW_CLEAN, PS4_UVD_LMI_UMC_RAW_CLEAN);
    if (Status != STATUS_SUCCESS)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool pre-reset UMC drain failed (0x%08lx); keep DMA buffers pinned\n",
                  (ULONG)Status);
    }
    else
    {
        Status = Ps4UvdWaitStopRegister(Registers, PS4_UVD_MC_HUB_IDLE_STATUS, PS4_UVD_MC_HUB_OUTSTANDING, 0);
        if (Status != STATUS_SUCCESS)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool pre-reset MC hub drain failed (0x%08lx); keep DMA buffers pinned\n",
                      (ULONG)Status);
        }
    }
    ResetStatus = STATUS_SUCCESS;
    if (Status == STATUS_SUCCESS || Status == STATUS_IO_TIMEOUT)
    {
        ResetStatus = Ps4UvdWriteStopControl(Registers, PS4_UVD_SOFT_RESET,
                                            PS4_UVD_LIVERPOOL_LOCAL_RESET, PS4_UVD_LIVERPOOL_LOCAL_RESET);
    }

    if (Status != STATUS_SUCCESS)
        return Status;
    if (ResetStatus != STATUS_SUCCESS)
        return ResetStatus;

    Status = Ps4UvdWaitStopRegister(Registers, PS4_UVD_LMI_STATUS,
                                   PS4_UVD_LMI_POST_RESET_CLEAN, PS4_UVD_LMI_POST_RESET_CLEAN);
    if (Status != STATUS_SUCCESS)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool post-reset LMI drain failed (0x%08lx); keep DMA buffers pinned\n",
                  (ULONG)Status);
        return Status;
    }

    VcpuControl = Ps4UvdReadStopRegister(Registers, PS4_UVD_VCPU_CNTL);
    if (VcpuControl == 0xFFFFFFFFUL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool VCPU control unreadable; keep DMA buffers pinned\n");
        return STATUS_DEVICE_NOT_READY;
    }

    Status = Ps4UvdWriteStopControl(Registers, PS4_UVD_VCPU_CNTL,
                                   VcpuControl & ~PS4_UVD_VCPU_CLOCK_ENABLE, PS4_UVD_VCPU_CLOCK_ENABLE);
    if (Status != STATUS_SUCCESS)
        return Status;

    Status = Ps4UvdWriteStopControl(Registers, PS4_UVD_STATUS, 0,
                                   PS4_UVD_STATUS_VCPU_READY | PS4_UVD_STATUS_RBC_BUSY);
    if (Status != STATUS_SUCCESS)
        return Status;

    Status = Ps4UvdWaitStopRegister(Registers, PS4_UVD_SRBM_STATUS,
                                   PS4_UVD_SRBM_BUSY | PS4_UVD_SRBM_REQUEST_PENDING, 0);
    if (Status != STATUS_SUCCESS)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool SRBM did not confirm idle (0x%08lx); keep DMA buffers pinned\n",
                  (ULONG)Status);
        return Status;
    }

    Status = Ps4UvdWaitStopRegister(Registers, PS4_UVD_MC_HUB_IDLE_STATUS, PS4_UVD_MC_HUB_OUTSTANDING, 0);
    if (Status != STATUS_SUCCESS)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool post-reset MC hub drain failed (0x%08lx); keep DMA buffers pinned\n",
                  (ULONG)Status);
        return Status;
    }

    NT_ASSERT(*DmaState == Ps4UvdDmaStopUnproven);
    *DmaState = Ps4UvdDmaStopped;
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD Liverpool MC hub drain verified before and after local reset (BAR%u)\n",
              Registers->Mmio != NULL ? 5U : 4U);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdQuiesceLiverpool(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _Inout_updates_bytes_(MmioLength) volatile UCHAR *Mmio,
    _In_ ULONG MmioLength,
    _Inout_ PS4_UVD_DMA_STATE *DmaState)
{
    const PS4_UVD_STOP_REGISTERS Registers = {.Mmio = (volatile ULONG *)Mmio};
    NTSTATUS Status = Ps4UvdValidateStop(PciVendorId, PciDeviceId, CpuSignature, DmaState);

    if (Status != STATUS_SUCCESS)
        return Status;
    if (!Ps4UvdStopMmioRangeValid(Mmio, MmioLength))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool quiesce requires a direct BAR5 mapping\n");
        return STATUS_INVALID_PARAMETER;
    }
    if (*DmaState == Ps4UvdDmaStopped)
        return STATUS_SUCCESS;
    return Ps4UvdQuiesceLiverpoolRegisters(&Registers, NULL, DmaState);
}

NTSTATUS
Ps4UvdQuiesceLiverpoolViaIo(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_ ULONG_PTR IoBase,
    _In_ ULONG IoLength,
    _Inout_updates_bytes_opt_(FallbackMmioLength) volatile UCHAR *FallbackMmio,
    _In_ ULONG FallbackMmioLength,
    _Inout_ PS4_UVD_DMA_STATE *DmaState)
{
    const PS4_UVD_STOP_REGISTERS Fallback = {.Mmio = (volatile ULONG *)FallbackMmio};
    const BOOLEAN HasMmio = Ps4UvdStopMmioRangeValid(FallbackMmio, FallbackMmioLength);
    NTSTATUS Status = Ps4UvdValidateStop(PciVendorId, PciDeviceId, CpuSignature, DmaState);

    if (Status != STATUS_SUCCESS)
        return Status;
    if (!Ps4UvdIoRangeValid(IoBase, IoLength))
    {
        if (HasMmio)
        {
            if (*DmaState == Ps4UvdDmaStopped)
                return STATUS_SUCCESS;
            Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: UVD Liverpool BAR4 resource unavailable; using BAR5 for stop\n");
            return Ps4UvdQuiesceLiverpoolRegisters(&Fallback, NULL, DmaState);
        }
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool quiesce requires a translated BAR4 or BAR5 resource\n");
        return STATUS_INVALID_PARAMETER;
    }
    if (*DmaState == Ps4UvdDmaStopped)
        return STATUS_SUCCESS;

    const PS4_UVD_STOP_REGISTERS Registers =
    {
        .IoIndex = (PULONG)IoBase,
        .IoData = (PULONG)(IoBase + sizeof(ULONG))
    };
    if (FallbackMmio != NULL && !HasMmio)
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool BAR5 fallback has an invalid mapping; using BAR4 only\n");
    return Ps4UvdQuiesceLiverpoolRegisters(&Registers, HasMmio ? &Fallback : NULL, DmaState);
}

static NTSTATUS
Ps4UvdValidateLiverpoolFirmware(
    _In_reads_bytes_(FirmwareBytes) const VOID *Firmware,
    _In_ SIZE_T FirmwareBytes,
    _Out_ const UCHAR **Payload)
{
    PS4_COMMON_FW_HEADER Header;
    const UCHAR *Data;

    if (Firmware == NULL || FirmwareBytes != PS4_UVD_LIVERPOOL_FW_BYTES)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool firmware file size mismatch\n");
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    RtlCopyMemory(&Header, Firmware, sizeof(Header));
    if (Header.SizeBytes != FirmwareBytes ||
        Header.HeaderSizeBytes != sizeof(Header) ||
        Header.HeaderVersionMajor != 1 || Header.HeaderVersionMinor != 0 ||
        Header.IpVersionMajor != 5 || Header.IpVersionMinor != 0 ||
        Header.UcodeVersion != PS4_UVD_LIVERPOOL_UCODE_VER ||
        Header.UcodeArrayOffsetBytes != PS4_UVD_LIVERPOOL_UCODE_OFFSET ||
        Header.UcodeSizeBytes != PS4_UVD_LIVERPOOL_UCODE_BYTES)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool firmware header mismatch\n");
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    Data = (const UCHAR *)Firmware + Header.UcodeArrayOffsetBytes;
    if (RtlComputeCrc32(0, Data, Header.UcodeSizeBytes) != Header.Crc32)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool firmware payload CRC32 mismatch\n");
        return STATUS_CRC_ERROR;
    }

    *Payload = Data;
    return STATUS_SUCCESS;
}

static VOID
Ps4UvdPopulateLiverpoolVcpu(
    _In_reads_bytes_(PS4_UVD_LIVERPOOL_UCODE_BYTES) const UCHAR *Payload,
    _Out_writes_bytes_(PS4_UVD_LIVERPOOL_VCPU_BYTES) PVOID Vcpu)
{
    RtlMoveMemory(Vcpu, Payload, PS4_UVD_LIVERPOOL_UCODE_BYTES);
    RtlZeroMemory((UCHAR *)Vcpu + PS4_UVD_LIVERPOOL_UCODE_BYTES,
                  PS4_UVD_LIVERPOOL_VCPU_BYTES - PS4_UVD_LIVERPOOL_UCODE_BYTES);
}

NTSTATUS
Ps4UvdPrepareLiverpoolVcpu(
    _In_reads_bytes_(FirmwareBytes) const VOID *Firmware,
    _In_ SIZE_T FirmwareBytes,
    _Out_writes_bytes_to_(VcpuBytes, PS4_UVD_LIVERPOOL_VCPU_BYTES) PVOID Vcpu,
    _In_ SIZE_T VcpuBytes)
{
    NTSTATUS Status;
    const UCHAR *Payload;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool image preparation requires PASSIVE_LEVEL\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    if (Firmware == NULL || Vcpu == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool image preparation requires both buffers\n");
        return STATUS_INVALID_PARAMETER;
    }

    if (VcpuBytes < PS4_UVD_LIVERPOOL_VCPU_BYTES)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool VCPU buffer is too small\n");
        return STATUS_BUFFER_TOO_SMALL;
    }

    Status = Ps4UvdValidateLiverpoolFirmware(Firmware, FirmwareBytes, &Payload);
    if (!NT_SUCCESS(Status))
        return Status;

    Ps4UvdPopulateLiverpoolVcpu(Payload, Vcpu);
    return STATUS_SUCCESS;
}

static VOID
Ps4UvdPadPackets(
    _Out_writes_(DwordCount) ULONG *Words,
    _In_ ULONG DwordCount)
{
    NT_ASSERT((DwordCount % 2) == 0);
    for (ULONG Index = 0; Index < DwordCount; Index += 2)
    {
        Words[Index] = PS4_UVD_NO_OP;
        Words[Index + 1] = 0;
    }
}

static BOOLEAN
Ps4UvdMcRangeValid(
    _In_ ULONGLONG Base,
    _In_ SIZE_T Bytes,
    _In_ ULONG Alignment)
{
    return Base != 0 && (Base % Alignment) == 0 &&
           Base < PS4_UVD_LIVERPOOL_MC_LIMIT &&
           Bytes <= PS4_UVD_LIVERPOOL_MC_LIMIT - Base;
}

static BOOLEAN
Ps4UvdMcRangesOverlap(
    _In_ ULONGLONG First,
    _In_ SIZE_T FirstBytes,
    _In_ ULONGLONG Second,
    _In_ SIZE_T SecondBytes)
{
    return First < Second + SecondBytes && Second < First + FirstBytes;
}

static BOOLEAN
Ps4UvdBootAllocationValid(
    _In_ const PS4_GPU_ALLOC *Alloc,
    _In_ SIZE_T Bytes,
    _In_ ULONGLONG ApertureBase,
    _In_ ULONGLONG ApertureSize)
{
    return Alloc->CpuVaMapped && Alloc->CpuVa != NULL &&
           (ULONG_PTR)Alloc->CpuVa % sizeof(ULONG) == 0 &&
           Alloc->Size == Bytes &&
           Ps4UvdMcRangeValid(Alloc->GpuMcAddr, Bytes, PAGE_SIZE) &&
           Alloc->GpuMcAddr >= ApertureBase && Bytes <= ApertureSize &&
           Alloc->GpuMcAddr - ApertureBase <= ApertureSize - Bytes;
}

static BOOLEAN
Ps4UvdVramMappingValid(const PS4_GMC7_STATE *Gmc, const PS4_GPU_ALLOC *Alloc, SIZE_T Bytes)
{
    return Gmc->Initialized && Bytes != 0 && Bytes % PAGE_SIZE == 0 &&
           Alloc->Domain == PS4_GPU_ALLOC_DOMAIN_VRAM && Alloc->PageCount == Bytes / PAGE_SIZE &&
           Ps4UvdBootAllocationValid(Alloc, Bytes, Gmc->McFbBase, Gmc->McFbSize) &&
           Alloc->CpuPhys >= Gmc->VramPhysBase &&
           Alloc->CpuPhys - Gmc->VramPhysBase == Alloc->GpuMcAddr - Gmc->McFbBase;
}

static NTSTATUS
Ps4UvdVerifyLiverpoolRing(
    _In_reads_(PS4_UVD_LIVERPOOL_RING_DWORDS) const volatile ULONG *Ring,
    _In_opt_ const PS4_UVD_RING_BATCH *Batch,
    _In_ ULONG BatchOffset)
{
    for (ULONG Index = 0; Index < PS4_UVD_LIVERPOOL_RING_DWORDS; ++Index)
    {
        ULONG Expected = (Index % 2 == 0) ? PS4_UVD_NO_OP : 0;

        if (Batch != NULL && Index >= BatchOffset &&
            Index - BatchOffset < PS4_UVD_LIVERPOOL_FETCH_DWORDS)
        {
            Expected = Batch->Words[Index - BatchOffset];
        }
        if (Ring[Index] != Expected)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool ring readback mismatch at DWORD %lu\n", Index);
            return STATUS_IO_DEVICE_ERROR;
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4UvdVerifyLiverpoolStaging(
    _In_reads_bytes_(PS4_UVD_LIVERPOOL_UCODE_BYTES) const UCHAR *Payload,
    _In_ const PS4_UVD_BOOT_BUFFERS *Buffers)
{
    const volatile ULONG *Vcpu = Buffers->Vcpu.CpuVa;
    const ULONG PayloadDwords = PS4_UVD_LIVERPOOL_UCODE_BYTES / sizeof(ULONG);
    ULONG Expected;

    for (ULONG Index = 0; Index < PayloadDwords; ++Index)
    {
        RtlCopyMemory(&Expected, Payload + Index * sizeof(Expected), sizeof(Expected));
        if (Vcpu[Index] != Expected)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool payload readback mismatch at DWORD %lu\n", Index);
            return STATUS_IO_DEVICE_ERROR;
        }
    }

    for (ULONG Index = PayloadDwords; Index < PS4_UVD_LIVERPOOL_VCPU_BYTES / sizeof(ULONG); ++Index)
    {
        if (Vcpu[Index] != 0)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool VCPU tail readback nonzero at DWORD %lu\n", Index);
            return STATUS_IO_DEVICE_ERROR;
        }
    }

    return Ps4UvdVerifyLiverpoolRing(Buffers->Ring.CpuVa, NULL, 0);
}

NTSTATUS
Ps4UvdPrepareLiverpoolBootBuffers(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ BOOLEAN VramRing,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers)
{
    PS4_FW_IMAGE Image;
    const BOOLEAN FirmwareLegalConsent = Buffers != NULL && Buffers->FirmwareLegalConsent;
    PS4_UVD_BOOT_BUFFERS Prepared =
    {
        .FirmwareLegalConsent = FirmwareLegalConsent,
        .Interrupts = Buffers != NULL ? Buffers->Interrupts : NULL
    };
    const UCHAR *Payload;
    NTSTATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Gmc == NULL || Buffers == NULL ||
        Buffers->Gmc != NULL || Buffers->DmaState != Ps4UvdDmaUnarmed ||
        Buffers->Vcpu.Size != 0 || Buffers->Ring.Size != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD boot buffer preparation requires an empty owner at PASSIVE_LEVEL\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    if (!Ps4UvdIsLiverpoolRefresh(PciVendorId, Gmc->PciDeviceId, CpuSignature))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD boot buffer preparation not supported on this revision\n");
        return STATUS_NOT_SUPPORTED;
    }

    if (!Gmc->Initialized || !Gmc->GartReady)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD boot buffer preparation requires an active GMC and GART\n");
        return STATUS_DEVICE_NOT_READY;
    }

#ifdef UNIT_TEST
    Status = Ps4FwLoadExpected(L"liverpool_refresh_uvd.bin",
                               5, 0, PS4_UVD_LIVERPOOL_UCODE_VER,
                               &Image);
#else
    Status = Ps4FwLoadPinned(&Ps4FwPinUvdLiverpool, FirmwareLegalConsent, &Image);
#endif
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool firmware load failed (0x%08lx)\n", (ULONG)Status);
        return Status;
    }

    Status = Ps4UvdValidateLiverpoolFirmware(Image.RawBuffer, Image.RawSize, &Payload);
    if (!NT_SUCCESS(Status))
        goto FreeImage;

    Status = Ps4Gmc7VramAlloc(Gmc, PS4_UVD_LIVERPOOL_VCPU_BYTES, PAGE_SIZE, TRUE, &Prepared.Vcpu);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool VCPU allocation failed (0x%08lx)\n", (ULONG)Status);
        goto FreeImage;
    }
    if (!Ps4UvdVramMappingValid(Gmc, &Prepared.Vcpu, PS4_UVD_LIVERPOOL_VCPU_BYTES))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool VCPU allocation lacks a usable CPU or VRAM mapping\n");
        Status = STATUS_INVALID_ADDRESS;
        goto FreeVcpu;
    }

    Status = VramRing ?
        Ps4Gmc7VramAlloc(Gmc, PS4_UVD_LIVERPOOL_RING_BYTES, PAGE_SIZE, TRUE, &Prepared.Ring) :
        Ps4Gmc7GttAlloc(Gmc, PS4_UVD_LIVERPOOL_RING_BYTES, FALSE, &Prepared.Ring);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool ring allocation failed (0x%08lx)\n", (ULONG)Status);
        goto FreeVcpu;
    }
    if (VramRing ? !Ps4UvdVramMappingValid(Gmc, &Prepared.Ring, PS4_UVD_LIVERPOOL_RING_BYTES) :
                   !Ps4UvdBootAllocationValid(&Prepared.Ring, PS4_UVD_LIVERPOOL_RING_BYTES,
                                             Gmc->GartMcBase, Gmc->GartSize))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool ring allocation lacks a usable mapping\n");
        Status = STATUS_INVALID_ADDRESS;
        goto FreeRing;
    }
    if (Ps4UvdMcRangesOverlap(Prepared.Vcpu.GpuMcAddr, Prepared.Vcpu.Size,
                             Prepared.Ring.GpuMcAddr, Prepared.Ring.Size))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool allocated overlapping VCPU and ring ranges\n");
        Status = STATUS_INVALID_ADDRESS;
        goto FreeRing;
    }

    Ps4UvdPopulateLiverpoolVcpu(Payload, Prepared.Vcpu.CpuVa);
    Ps4UvdPadPackets(Prepared.Ring.CpuVa, PS4_UVD_LIVERPOOL_RING_DWORDS);
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gmc);

    Status = Ps4UvdVerifyLiverpoolStaging(Payload, &Prepared);
    if (!NT_SUCCESS(Status))
        goto FreeRing;

    Prepared.Gmc = Gmc;
    Ps4VideoQueueReset(&Prepared.Queue);
    *Buffers = Prepared;
    Ps4FwFree(&Image);
    return STATUS_SUCCESS;

FreeRing:
    if (VramRing)
        Ps4Gmc7VramFree(Gmc, &Prepared.Ring);
    else
        Ps4Gmc7GttFree(Gmc, &Prepared.Ring);
FreeVcpu:
    Ps4Gmc7VramFree(Gmc, &Prepared.Vcpu);
FreeImage:
    Ps4FwFree(&Image);
    return Status;
}

NTSTATUS
Ps4UvdReleaseLiverpoolBootBuffers(
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers)
{
    PPS4_GMC7_STATE Gmc;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Buffers == NULL || Buffers->Gmc == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD boot buffer release requires a live owner at PASSIVE_LEVEL\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    Gmc = Buffers->Gmc;
    if (!Gmc->Initialized || !Gmc->GartReady || Buffers->Workspace != NULL ||
        (Buffers->DmaState != Ps4UvdDmaUnarmed && Buffers->DmaState != Ps4UvdDmaStopped))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool boot buffers cannot be released; keep memory and mappings pinned\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    NT_ASSERT(Buffers->Vcpu.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM && Buffers->Vcpu.Size != 0);
    NT_ASSERT((Buffers->Ring.Domain == PS4_GPU_ALLOC_DOMAIN_GTT ||
               Buffers->Ring.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM) && Buffers->Ring.Size != 0);

    if (Buffers->Ring.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
        Ps4Gmc7VramFree(Gmc, &Buffers->Ring);
    else
    {
        Ps4Gmc7GttFree(Gmc, &Buffers->Ring);
        if (Buffers->Ring.Size != 0)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD ring GART invalidation unconfirmed; retaining boot buffers\n");
            return STATUS_DEVICE_NOT_READY;
        }
    }
    Ps4Gmc7VramFree(Gmc, &Buffers->Vcpu);
    RtlZeroMemory(Buffers, sizeof(*Buffers));
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdBuildLiverpoolEcho(
    _In_ ULONG EchoValue,
    _Out_ PS4_UVD_RING_BATCH *Batch)
{
    if (Batch == NULL || EchoValue == 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool echo requires a batch and nonzero token\n");
        return STATUS_INVALID_PARAMETER;
    }

    Batch->Words[0] = PS4_UVD_CONTEXT_ID;
    Batch->Words[1] = EchoValue;
    Ps4UvdPadPackets(Batch->Words + 2, PS4_UVD_LIVERPOOL_FETCH_DWORDS - 2);
    return STATUS_SUCCESS;
}

static const ULONG Ps4UvdAliasEchoTokens[2][2] =
{
    {0x7E5591UL, 0x7E5592UL}, {0x7E5593UL, 0x7E5594UL}
};

NTSTATUS
Ps4UvdPrepareLiverpoolAliasEchoPages(_Inout_updates_bytes_(2 * PAGE_SIZE) PVOID Pages)
{
    const ULONG (*Tokens)[2] = Ps4UvdAliasEchoTokens;
    ULONG *Words = Pages;

    if (Words == NULL || (ULONG_PTR)Words % sizeof(ULONG) != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool alias echo requires two aligned ring pages\n");
        return STATUS_INVALID_PARAMETER;
    }

    /* Either page must contain a distinguishable packet at each probe pointer. */
    for (ULONG Page = 0; Page < RTL_NUMBER_OF(Ps4UvdAliasEchoTokens); ++Page)
    {
        ULONG *Ring = Words + Page * PS4_UVD_LIVERPOOL_RING_DWORDS;
        const volatile ULONG *Readback = Ring;

        Ps4UvdPadPackets(Ring, PS4_UVD_LIVERPOOL_RING_DWORDS);
        for (ULONG Phase = 0; Phase < RTL_NUMBER_OF(Tokens[Page]); ++Phase)
        {
            PS4_UVD_RING_BATCH Batch;
            NTSTATUS Status = Ps4UvdBuildLiverpoolEcho(Tokens[Page][Phase], &Batch);
            if (!NT_SUCCESS(Status))
                return Status;
            RtlCopyMemory(Ring + Phase * PS4_UVD_LIVERPOOL_FETCH_DWORDS, Batch.Words, sizeof(Batch.Words));
        }

        KeMemoryBarrier();
        for (ULONG Index = 0; Index < PS4_UVD_LIVERPOOL_RING_DWORDS; ++Index)
        {
            const ULONG Phase = Index / PS4_UVD_LIVERPOOL_FETCH_DWORDS;
            const ULONG Slot = Index % PS4_UVD_LIVERPOOL_FETCH_DWORDS;
            ULONG Expected = (Index % 2 == 0) ? PS4_UVD_NO_OP : 0;
            if (Phase < RTL_NUMBER_OF(Tokens[Page]))
            {
                if (Slot == 0)
                    Expected = PS4_UVD_CONTEXT_ID;
                else if (Slot == 1)
                    Expected = Tokens[Page][Phase];
            }
            if (Readback[Index] != Expected)
            {
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD alias echo readback mismatch: page=%lu dword=%lu\n", Page, Index);
                return STATUS_IO_DEVICE_ERROR;
            }
        }
    }
    return STATUS_SUCCESS;
}

typedef struct _PS4_UVD_RANGE_REQUIREMENT
{
    const PS4_UVD_BUFFER_RANGE *Range;
    SIZE_T RequiredBytes;
    ULONG Alignment;
} PS4_UVD_RANGE_REQUIREMENT;

static NTSTATUS
Ps4UvdValidateLiverpoolRanges(
    _In_reads_(Count) const PS4_UVD_RANGE_REQUIREMENT *Ranges,
    _In_ ULONG Count)
{
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        const PS4_UVD_BUFFER_RANGE *Range = Ranges[Index].Range;
        SIZE_T Bytes = Ranges[Index].RequiredBytes;

        if (Range->Bytes < Bytes)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool buffer %lu is too small\n", Index);
            return STATUS_BUFFER_TOO_SMALL;
        }
        if (!Ps4UvdMcRangeValid(Range->McAddress, Bytes, Ranges[Index].Alignment))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool buffer %lu has an invalid MC range\n", Index);
            return STATUS_INVALID_ADDRESS;
        }
        for (ULONG Other = 0; Other < Index; ++Other)
        {
            if (Ps4UvdMcRangesOverlap(Range->McAddress, Bytes, Ranges[Other].Range->McAddress,
                                     Ranges[Other].RequiredBytes))
            {
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool MC buffers %lu and %lu overlap\n", Index, Other);
                return STATUS_INVALID_ADDRESS;
            }
        }
    }
    return STATUS_SUCCESS;
}

static VOID
Ps4UvdWriteBufferCommand(
    _Out_writes_(PS4_UVD_BUFFER_COMMAND_DWORDS) ULONG *Words,
    _In_ ULONGLONG Address,
    _In_ ULONG Command)
{
    Words[0] = PS4_UVD_GPCOM_DATA_LOW;
    Words[1] = (ULONG)Address;
    Words[2] = PS4_UVD_GPCOM_DATA_HIGH;
    Words[3] = (ULONG)(Address >> 32);
    Words[4] = PS4_UVD_GPCOM_CMD;
    Words[5] = Command << 1;
}

static VOID
Ps4UvdBuildIbFenceBatch(
    _In_ ULONGLONG IbMcAddress,
    _In_ ULONG IbDwords,
    _In_ ULONGLONG FenceMcAddress,
    _In_ ULONG FenceValue,
    _Out_ PS4_UVD_RING_BATCH *Batch)
{
    const ULONG Packet[] =
    {
        PS4_UVD_IB_BASE_LOW,       (ULONG)IbMcAddress,
        PS4_UVD_IB_BASE_HIGH,      (ULONG)(IbMcAddress >> 32),
        PS4_UVD_IB_SIZE,           IbDwords,
        PS4_UVD_CONTEXT_ID,        FenceValue,
        PS4_UVD_GPCOM_DATA_LOW,    (ULONG)FenceMcAddress,
        PS4_UVD_GPCOM_DATA_HIGH,   (ULONG)(FenceMcAddress >> 32),
        PS4_UVD_GPCOM_CMD,         PS4_UVD_LIVERPOOL_FENCE_CMD,
        PS4_UVD_LIVERPOOL_TRAP_REG, 0
    };

    RtlCopyMemory(Batch->Words, Packet, sizeof(Packet));
    Ps4UvdPadPackets(Batch->Words + RTL_NUMBER_OF(Packet),
                     PS4_UVD_LIVERPOOL_FETCH_DWORDS - RTL_NUMBER_OF(Packet));
}

static ULONG
Ps4UvdAlign(
    _In_ ULONG Value,
    _In_ ULONG Boundary)
{
    return (Value + (Boundary - 1)) & ~(Boundary - 1);
}

static NTSTATUS
Ps4UvdGetLiverpoolH264DpbSize(
    _In_ ULONG CodedWidth,
    _In_ ULONG CodedHeight,
    _Out_ ULONG *DpbBytes)
{
    ULONG Pixels, Macroblocks, ReferenceBytes, ContextBytes, ItBytes;

    if (CodedWidth < 16 || CodedHeight < 16 ||
        CodedWidth > PS4_UVD_H264_MAX_DIMENSION || CodedHeight > PS4_UVD_H264_MAX_DIMENSION ||
        CodedWidth % 16 != 0 || CodedHeight % 16 != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: invalid UVD Liverpool H.264 coded dimensions\n");
        return STATUS_INVALID_PARAMETER;
    }

    Pixels = CodedWidth * CodedHeight;
    Macroblocks = (CodedWidth / 16) * Ps4UvdAlign(CodedHeight / 16, 2);
    ReferenceBytes = Ps4UvdAlign(Pixels + Pixels / 2, 1024);
    ContextBytes = Ps4UvdAlign(Macroblocks * 192, 64);
    ItBytes = Ps4UvdAlign(Macroblocks * 32, 64);

    *DpbBytes = PS4_UVD_H264_DPB_SLOTS * (ReferenceBytes + ContextBytes) + ItBytes;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdBuildLiverpoolH264Session(
    _In_ PS4_UVD_SESSION_OP Operation,
    _In_ const PS4_UVD_H264_SESSION *Session,
    _In_ const PS4_UVD_COMMAND_BUFFERS *Buffers,
    _In_ ULONG FenceValue,
    _Out_ PS4_UVD_SESSION_COMMAND *Command)
{
    ULONG DpbBytes;
    NTSTATUS Status;

    if (Session == NULL || Session->Handle == 0 || Buffers == NULL || Command == NULL || FenceValue == 0 ||
        (Operation != Ps4UvdSessionCreate && Operation != Ps4UvdSessionDestroy))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: invalid UVD Liverpool H.264 session command\n");
        return STATUS_INVALID_PARAMETER;
    }

    Status = Ps4UvdGetLiverpoolH264DpbSize(Session->CodedWidth, Session->CodedHeight, &DpbBytes);
    if (!NT_SUCCESS(Status))
        return Status;

    const PS4_UVD_RANGE_REQUIREMENT Ranges[] =
    {
        {&Buffers->Message, sizeof(Command->Message), PAGE_SIZE},
        {&Session->Dpb, DpbBytes, PAGE_SIZE},
        {&Buffers->IndirectBuffer, sizeof(Command->IndirectBuffer), 256},
        {&Buffers->Fence, sizeof(ULONG), sizeof(ULONG)}
    };
    Status = Ps4UvdValidateLiverpoolRanges(Ranges, RTL_NUMBER_OF(Ranges));
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(Command->Message, sizeof(Command->Message));
    Command->Message[0] = PS4_UVD_MESSAGE_BYTES;
    Command->Message[1] = (ULONG)Operation;
    Command->Message[2] = Session->Handle;
    if (Operation == Ps4UvdSessionCreate)
    {
        Command->Message[7] = Session->CodedWidth;
        Command->Message[8] = Session->CodedHeight;
        Command->Message[10] = DpbBytes;
    }

    Ps4UvdWriteBufferCommand(Command->IndirectBuffer, Buffers->Message.McAddress, PS4_UVD_CMD_MESSAGE);
    Ps4UvdPadPackets(Command->IndirectBuffer + PS4_UVD_BUFFER_COMMAND_DWORDS,
                     RTL_NUMBER_OF(Command->IndirectBuffer) - PS4_UVD_BUFFER_COMMAND_DWORDS);
    Ps4UvdBuildIbFenceBatch(Buffers->IndirectBuffer.McAddress, RTL_NUMBER_OF(Command->IndirectBuffer),
                           Buffers->Fence.McAddress, FenceValue, &Command->Batch);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdGetLiverpoolH264Layout(
    _In_ ULONG CodedWidth,
    _In_ ULONG CodedHeight,
    _In_ ULONG BitstreamBytes,
    _Out_ PS4_UVD_H264_LAYOUT *Layout)
{
    ULONG TargetHeight;
    NTSTATUS Status;

    if (Layout == NULL || BitstreamBytes == 0 ||
        BitstreamBytes > 0xFFFFFFFFUL - (PS4_UVD_H264_BITSTREAM_ALIGN - 1))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: invalid UVD Liverpool H.264 output layout or bitstream size\n");
        return STATUS_INVALID_PARAMETER;
    }

    Status = Ps4UvdGetLiverpoolH264DpbSize(CodedWidth, CodedHeight, &Layout->DpbBytes);
    if (!NT_SUCCESS(Status))
        return Status;

    Layout->PaddedBitstreamBytes = Ps4UvdAlign(BitstreamBytes, PS4_UVD_H264_BITSTREAM_ALIGN);
    Layout->TargetPitch = Ps4UvdAlign(CodedWidth, PS4_UVD_H264_TARGET_ALIGN);
    TargetHeight = Ps4UvdAlign(CodedHeight, 32);
    Layout->TargetChromaOffset = Layout->TargetPitch * TargetHeight;
    Layout->TargetBytes = Layout->TargetChromaOffset + Layout->TargetChromaOffset / 2;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdBuildLiverpoolH264Decode(
    _In_ const PS4_UVD_H264_SESSION *Session,
    _In_ const PS4_UVD_H264_PICTURE *Picture,
    _In_ const PS4_UVD_H264_BUFFERS *Buffers,
    _In_ ULONG FeedbackNumber,
    _In_ ULONG FenceValue,
    _Out_ PS4_UVD_H264_DECODE *Decode)
{
    PS4_UVD_H264_LAYOUT Layout;
    ULONG *Message, *Codec, *Ib;
    NTSTATUS Status;

    if (Session == NULL || Session->Handle == 0 || Picture == NULL || Buffers == NULL || Decode == NULL ||
        FeedbackNumber == 0 || FenceValue == 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool decode requires a picture, buffers, session and nonzero completion tokens\n");
        return STATUS_INVALID_PARAMETER;
    }

    if (Picture->CodedWidth != Session->CodedWidth || Picture->CodedHeight != Session->CodedHeight)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool H.264 coded dimensions differ from the session\n");
        return STATUS_INVALID_PARAMETER;
    }

    if ((Picture->ProfileIdc != 66 && Picture->ProfileIdc != 77) ||
        Picture->LevelIdc < 10 || Picture->LevelIdc > 51 ||
        Picture->Log2MaxFrameNumMinus4 > 12 || Picture->PocType > 2 ||
        Picture->Log2MaxPocLsbMinus4 > 12 ||
        (Picture->PocType != 0 && Picture->Log2MaxPocLsbMinus4 != 0) ||
        (Picture->PocType != 1 && Picture->DeltaPocAlwaysZero) ||
        Picture->FrameNum >= (1UL << (4 + Picture->Log2MaxFrameNumMinus4)) ||
        (Picture->PpsFlags & ~0x1FEUL) != 0 || (Picture->PpsFlags & 0x30) == 0x30 ||
        (Picture->ProfileIdc == 66 && (Picture->PpsFlags & 0x170) != 0) ||
        Picture->InitQpMinus26 < -26 || Picture->InitQpMinus26 > 25 ||
        Picture->ChromaQpOffset < -12 || Picture->ChromaQpOffset > 12 ||
        Picture->SecondChromaQpOffset < -12 || Picture->SecondChromaQpOffset > 12 ||
        Picture->NumRefFrames > 16 || Picture->NumRefIdxL0Minus1 > 15 || Picture->NumRefIdxL1Minus1 > 15)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: unsupported or invalid UVD Liverpool H.264 picture parameters\n");
        return STATUS_INVALID_PARAMETER;
    }

    Status = Ps4UvdGetLiverpoolH264Layout(Picture->CodedWidth, Picture->CodedHeight,
                                        Picture->BitstreamBytes, &Layout);
    if (!NT_SUCCESS(Status))
        return Status;

    const PS4_UVD_RANGE_REQUIREMENT Ranges[] =
    {
        {&Buffers->Command.Message, sizeof(Decode->Message) + sizeof(Decode->Feedback), PAGE_SIZE},
        {&Session->Dpb, Layout.DpbBytes, PAGE_SIZE},
        {&Buffers->Bitstream, Layout.PaddedBitstreamBytes, PAGE_SIZE},
        {&Buffers->Target, Layout.TargetBytes, PAGE_SIZE},
        {&Buffers->Command.IndirectBuffer, sizeof(Decode->IndirectBuffer), 256},
        {&Buffers->Command.Fence, sizeof(ULONG), sizeof(ULONG)}
    };
    Status = Ps4UvdValidateLiverpoolRanges(Ranges, RTL_NUMBER_OF(Ranges));
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(Decode, sizeof(*Decode));
    /* The legacy AVC message uses little-endian DWORDs and byte-packed codec fields. */
    Message = Decode->Message;
    Message[0] = PS4_UVD_MESSAGE_BYTES;
    Message[1] = 1; /* Decode; stream type 0 is legacy AVC. */
    Message[2] = Session->Handle;
    Message[3] = FeedbackNumber;
    Message[5] = 1;
    Message[6] = Picture->CodedWidth;
    Message[7] = Picture->CodedHeight;
    Message[9] = Layout.DpbBytes;
    Message[13] = Picture->CodedWidth;
    Message[22] = Layout.PaddedBitstreamBytes;
    Message[28] = Layout.TargetPitch;
    Message[34] = Message[35] = Layout.TargetChromaOffset;
    Message[PS4_UVD_H264_EXTENSION_WORD] = 1;

    Codec = Message + PS4_UVD_H264_CODEC_WORD;
    Codec[0] = Picture->ProfileIdc == 66 ? 0 : 1;
    Codec[1] = Picture->LevelIdc;
    Codec[2] = 4 | (Picture->Direct8x8Inference ? 1 : 0) | (Picture->DeltaPocAlwaysZero ? 8 : 0);
    Codec[3] = Picture->PpsFlags;
    Codec[4] = 1 | ((ULONG)Picture->Log2MaxFrameNumMinus4 << 24);
    Codec[5] = Picture->PocType | ((ULONG)Picture->Log2MaxPocLsbMinus4 << 8) |
               ((ULONG)Picture->NumRefFrames << 16);
    Codec[6] = (UCHAR)Picture->InitQpMinus26 | ((ULONG)(UCHAR)Picture->ChromaQpOffset << 16) |
               ((ULONG)(UCHAR)Picture->SecondChromaQpOffset << 24);
    Codec[7] = ((ULONG)Picture->NumRefIdxL0Minus1 << 16) |
               ((ULONG)Picture->NumRefIdxL1Minus1 << 24);
    RtlCopyMemory(Codec + 9, Picture->Scaling4x4, sizeof(Picture->Scaling4x4));
    RtlCopyMemory(Codec + 33, Picture->Scaling8x8, sizeof(Picture->Scaling8x8));
    Codec[65] = Picture->FrameNum;
    RtlCopyMemory(Codec + 66, Picture->RefFrameNum, sizeof(Picture->RefFrameNum));
    RtlCopyMemory(Codec + 82, Picture->Poc, sizeof(Picture->Poc));
    RtlCopyMemory(Codec + 84, Picture->RefPoc, sizeof(Picture->RefPoc));
    Codec[116] = Picture->FrameNum;

    Decode->Feedback[0] = sizeof(Decode->Feedback);
    Ib = Decode->IndirectBuffer;
    Ps4UvdWriteBufferCommand(Ib, Buffers->Command.Message.McAddress, PS4_UVD_CMD_MESSAGE);
    Ps4UvdWriteBufferCommand(Ib + 6, Session->Dpb.McAddress, PS4_UVD_CMD_DPB);
    Ps4UvdWriteBufferCommand(Ib + 12, Buffers->Bitstream.McAddress, PS4_UVD_CMD_BITSTREAM);
    Ps4UvdWriteBufferCommand(Ib + 18, Buffers->Target.McAddress, PS4_UVD_CMD_TARGET);
    Ps4UvdWriteBufferCommand(Ib + 24, Buffers->Command.Message.McAddress + sizeof(Decode->Message),
                             PS4_UVD_CMD_FEEDBACK);
    Ib[30] = PS4_UVD_ENGINE_CNTL;
    Ib[31] = 1;
    Ps4UvdBuildIbFenceBatch(Buffers->Command.IndirectBuffer.McAddress, RTL_NUMBER_OF(Decode->IndirectBuffer),
                           Buffers->Command.Fence.McAddress, FenceValue, &Decode->Batch);
    return STATUS_SUCCESS;
}

static ULONG
Ps4UvdLiverpoolVclPrefix(const UCHAR *Data, ULONG Bytes)
{
    if (Data == NULL || Bytes < 5 || Data[0] != 0 || Data[1] != 0)
        return 0;
    if (Data[2] == 1)
        return 3;
    return Bytes >= 6 && Data[2] == 0 && Data[3] == 1 ? 4 : 0;
}

static BOOLEAN
Ps4UvdIsLiverpoolH264Picture(const UCHAR *Data, ULONG Bytes, const PS4_UVD_H264_PICTURE *Picture)
{
    const ULONG Macroblocks = (Picture->CodedWidth / 16) * (Picture->CodedHeight / 16);
    ULONG Offset = 0, PreviousMb = 0, PictureType = 0;
    ULONG PicturePps = 0, PictureIdrId = 0, PictureDelta[2] = {0};
    BOOLEAN PictureReference = FALSE;
    const BOOLEAN BottomPocPresent = (Picture->PpsFlags & 0x80) != 0;

    if (Picture->Log2MaxFrameNumMinus4 > 12 || Picture->PocType > 2 ||
        Picture->Log2MaxPocLsbMinus4 > 12)
        return FALSE;

    while (Offset < Bytes)
    {
        ULONG Nal, End, FirstMb, SliceType, Pps, FrameNum, IdrId = 0;
        const ULONG Prefix = Ps4UvdLiverpoolVclPrefix(Data + Offset, Bytes - Offset);
        if (Prefix == 0)
            return FALSE;
        Nal = Offset + Prefix;

        const UCHAR Header = Data[Nal];
        const ULONG Type = Header & 0x1F;
        const BOOLEAN Reference = (Header & 0x60) != 0;
        if ((Header & 0x80) != 0 || (Type != 1 && Type != 5) ||
            (Type == 5 && (!Reference || Picture->FrameNum != 0)))
            return FALSE;
        for (End = Nal + 1; End < Bytes - 2; ++End)
            if (Data[End] == 0 && Data[End + 1] == 0 && Data[End + 2] == 1)
                break;
        if (End >= Bytes - 2)
            End = Bytes;
        else if (End > Nal + 1 && Data[End - 1] == 0)
            --End;

        PS4_UVD_H264_BITS Bits = {.Cursor = Data + Nal + 1, .End = Data + End};
        if (!Ps4UvdReadH264Ue(&Bits, &FirstMb) || FirstMb >= Macroblocks ||
            !Ps4UvdReadH264Ue(&Bits, &SliceType) || SliceType > 9 ||
            !Ps4UvdReadH264Ue(&Bits, &Pps) || Pps > 255 ||
            !Ps4UvdReadH264Bits(&Bits, Picture->Log2MaxFrameNumMinus4 + 4, &FrameNum) ||
            FrameNum != Picture->FrameNum)
            return FALSE;
        SliceType %= 5;
        if (SliceType > 2 || (SliceType == 1 && Picture->ProfileIdc == 66) ||
            (Type == 5 && (SliceType != 2 || !Ps4UvdReadH264Ue(&Bits, &IdrId) || IdrId > 65535)))
            return FALSE;

        ULONG Delta[2] = {0};
        if (Picture->PocType == 0)
        {
            const ULONG PocBits = Picture->Log2MaxPocLsbMinus4 + 4;
            ULONG PocLsb;

            if (!Ps4UvdReadH264Bits(&Bits, PocBits, &PocLsb) ||
                PocLsb != ((ULONG)Picture->Poc[0] & ((1UL << PocBits) - 1)))
                return FALSE;
            if (BottomPocPresent)
            {
                if (!Ps4UvdReadH264Ue(&Bits, &Delta[0]))
                    return FALSE;
                const LONG BottomDelta = (Delta[0] & 1) ? (LONG)((Delta[0] + 1) / 2) : -(LONG)(Delta[0] / 2);
                if (BottomDelta != (LONGLONG)Picture->Poc[1] - Picture->Poc[0])
                    return FALSE;
            }
        }
        else if (Picture->PocType == 1 && !Picture->DeltaPocAlwaysZero)
        {
            /* The type-1 deltas must agree across slices; the SPS cycle is not in the descriptor. */
            if (!Ps4UvdReadH264Ue(&Bits, &Delta[0]) ||
                (BottomPocPresent && !Ps4UvdReadH264Ue(&Bits, &Delta[1])))
                return FALSE;
        }

        if (Offset == 0)
        {
            if (FirstMb != 0)
                return FALSE;
            PictureType = Type;
            PictureReference = Reference;
            PicturePps = Pps;
            PictureIdrId = IdrId;
            PictureDelta[0] = Delta[0];
            PictureDelta[1] = Delta[1];
        }
        else if (FirstMb <= PreviousMb || Type != PictureType || Reference != PictureReference ||
                 Pps != PicturePps || IdrId != PictureIdrId ||
                 Delta[0] != PictureDelta[0] || Delta[1] != PictureDelta[1])
            return FALSE;
        PreviousMb = FirstMb;
        Offset = End;
    }
    return TRUE;
}

NTSTATUS
Ps4UvdValidateLiverpoolH264Bitstream(
    _In_ const PS4_UVD_H264_PICTURE *Picture,
    _In_reads_bytes_(Bytes) const UCHAR *Data,
    _In_ ULONG Bytes)
{
    if (Picture == NULL || Data == NULL || Bytes == 0 || Bytes != Picture->BitstreamBytes ||
        Picture->CodedWidth < 16 || Picture->CodedHeight < 16 ||
        Picture->CodedWidth > PS4_UVD_H264_MAX_DIMENSION ||
        Picture->CodedHeight > PS4_UVD_H264_MAX_DIMENSION ||
        Picture->CodedWidth % 16 != 0 || Picture->CodedHeight % 16 != 0 ||
        !Ps4UvdIsLiverpoolH264Picture(Data, Bytes, Picture))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool decode requires ordered Annex B VCL slices\n");
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdStageLiverpoolH264Decode(
    _In_ const PS4_UVD_H264_SESSION *Session,
    _In_ const PS4_UVD_H264_PICTURE *Picture,
    _In_reads_bytes_(SliceBytes) const UCHAR *Slice,
    _In_ ULONG SliceBytes,
    _In_ const PS4_GPU_ALLOC *Upload,
    _In_ const PS4_UVD_BUFFER_RANGE *Target,
    _In_ ULONG FeedbackNumber,
    _In_ ULONG FenceValue,
    _Out_ PS4_UVD_H264_DECODE *Scratch)
{
    PS4_UVD_H264_LAYOUT Layout;
    PS4_UVD_H264_BUFFERS Buffers;
    PS4_UVD_H264_UPLOAD_HEADER *Header;
    UCHAR *Bitstream;
    NTSTATUS Status;
    ULONGLONG Base, Required;

    if (Picture == NULL || Slice == NULL || SliceBytes != Picture->BitstreamBytes ||
        Upload == NULL ||
        (Upload->Domain != PS4_GPU_ALLOC_DOMAIN_GTT && Upload->Domain != PS4_GPU_ALLOC_DOMAIN_VRAM) ||
        !Upload->CpuVaMapped ||
        Upload->CpuVa == NULL || (ULONG_PTR)Upload->CpuVa % sizeof(ULONG) != 0 ||
        Target == NULL || Scratch == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool decode staging requires a mapped upload and matching slice size\n");
        return STATUS_INVALID_PARAMETER;
    }
    Status = Ps4UvdGetLiverpoolH264Layout(Picture->CodedWidth, Picture->CodedHeight, SliceBytes, &Layout);
    if (Status != STATUS_SUCCESS)
        return Status;

    Required = (ULONGLONG)PS4_UVD_LIVERPOOL_H264_BITSTREAM_OFFSET + Layout.PaddedBitstreamBytes;
    if (Required > Upload->Size || Required > (SIZE_T)-1)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool decode upload buffer is too small\n");
        return STATUS_BUFFER_TOO_SMALL;
    }
    Status = Ps4UvdValidateLiverpoolH264Bitstream(Picture, Slice, SliceBytes);
    if (Status != STATUS_SUCCESS)
        return Status;
    Base = Upload->GpuMcAddr;
    if (!Ps4UvdMcRangeValid(Base, (SIZE_T)Required, PAGE_SIZE))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool decode upload has an invalid MC range\n");
        return STATUS_INVALID_ADDRESS;
    }

    Header = Upload->CpuVa;
    Buffers.Command.Message = (PS4_UVD_BUFFER_RANGE){Base, sizeof(Header->Message) + sizeof(Header->Feedback)};
    Buffers.Command.IndirectBuffer = (PS4_UVD_BUFFER_RANGE){
        Base + offsetof(PS4_UVD_H264_UPLOAD_HEADER, IndirectBuffer), sizeof(Header->IndirectBuffer)};
    Buffers.Command.Fence = (PS4_UVD_BUFFER_RANGE){
        Base + offsetof(PS4_UVD_H264_UPLOAD_HEADER, Fence), sizeof(Header->Fence)};
    Buffers.Bitstream = (PS4_UVD_BUFFER_RANGE){
        Base + PS4_UVD_LIVERPOOL_H264_BITSTREAM_OFFSET, Layout.PaddedBitstreamBytes};
    Buffers.Target = *Target;

    Status = Ps4UvdBuildLiverpoolH264Decode(Session, Picture, &Buffers, FeedbackNumber, FenceValue, Scratch);
    if (Status != STATUS_SUCCESS)
        return Status;

    RtlCopyMemory(Header->Message, Scratch->Message, sizeof(Header->Message));
    RtlCopyMemory(Header->Feedback, Scratch->Feedback, sizeof(Header->Feedback));
    RtlCopyMemory(Header->IndirectBuffer, Scratch->IndirectBuffer, sizeof(Header->IndirectBuffer));
    Header->Fence = 0;
    Bitstream = (UCHAR *)Header + PS4_UVD_LIVERPOOL_H264_BITSTREAM_OFFSET;
    RtlCopyMemory(Bitstream, Slice, SliceBytes);
    RtlZeroMemory(Bitstream + SliceBytes, Layout.PaddedBitstreamBytes - SliceBytes);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdStageLiverpoolBatch(
    _In_ const PS4_UVD_RING_BATCH *Batch,
    _Inout_updates_(RingDwords) ULONG *Ring,
    _In_ ULONG RingDwords,
    _In_ ULONG ReadPointer,
    _In_ ULONG WritePointer,
    _Out_ ULONG *NextWritePointer)
{
    ULONG Mask;

    if (Batch == NULL || Ring == NULL || NextWritePointer == NULL ||
        RingDwords != PS4_UVD_LIVERPOOL_RING_DWORDS ||
        ReadPointer >= RingDwords || WritePointer >= RingDwords ||
        (WritePointer % PS4_UVD_LIVERPOOL_FETCH_DWORDS) != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: invalid UVD Liverpool ring geometry or pointers\n");
        return STATUS_INVALID_PARAMETER;
    }

    Mask = RingDwords - 1;
    if (((ReadPointer - WritePointer - 1) & Mask) < PS4_UVD_LIVERPOOL_FETCH_DWORDS)
        return STATUS_DEVICE_BUSY;

    RtlMoveMemory(Ring + WritePointer, Batch->Words, sizeof(Batch->Words));
    *NextWritePointer = (WritePointer + PS4_UVD_LIVERPOOL_FETCH_DWORDS) & Mask;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4UvdVerifyLiverpoolGttMapping(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ const PS4_GPU_ALLOC *Alloc)
{
    const ULONGLONG GttFlags = PS4_GMC7_VM_PTE_VALID | PS4_GMC7_VM_PTE_SYSTEM |
                               PS4_GMC7_VM_PTE_SNOOPED | PS4_GMC7_VM_PTE_READABLE |
                               PS4_GMC7_VM_PTE_WRITEABLE;
    ULONGLONG PteCount = Gmc->GartPtAlloc.Size / sizeof(ULONGLONG);

    if (!Gmc->Initialized || !Gmc->GartReady || Gmc->GartPtVa == NULL ||
        Alloc->Domain != PS4_GPU_ALLOC_DOMAIN_GTT || Alloc->PageCount == 0 ||
        Alloc->GartStartPage >= PS4_GMC7_GART_PAGE_COUNT ||
        Alloc->PageCount > PS4_GMC7_GART_PAGE_COUNT - Alloc->GartStartPage ||
        Alloc->GartStartPage >= PteCount || Alloc->PageCount > PteCount - Alloc->GartStartPage ||
        Alloc->Size != (ULONGLONG)Alloc->PageCount * PAGE_SIZE || Alloc->Size > (SIZE_T)-1 ||
        !Ps4UvdBootAllocationValid(Alloc, (SIZE_T)Alloc->Size, Gmc->GartMcBase, Gmc->GartSize) ||
        Alloc->GpuMcAddr - Gmc->GartMcBase != (ULONGLONG)Alloc->GartStartPage * PAGE_SIZE ||
        (ULONG_PTR)Alloc->CpuVa % PAGE_SIZE != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool GART mapping metadata mismatch\n");
        return STATUS_INVALID_ADDRESS;
    }

    for (ULONG Page = 0; Page < Alloc->PageCount; ++Page)
    {
        ULONGLONG Phys = (ULONGLONG)MmGetPhysicalAddress((UCHAR *)Alloc->CpuVa + (SIZE_T)Page * PAGE_SIZE).QuadPart;
        ULONGLONG Pte = ((const volatile ULONGLONG *)Gmc->GartPtVa)[Alloc->GartStartPage + Page];
        if (!Ps4UvdMcRangeValid(Phys, PAGE_SIZE, PAGE_SIZE) || Pte != (Phys | GttFlags))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool GART PTE mismatch at page %lu\n", Alloc->GartStartPage + Page);
            return STATUS_IO_DEVICE_ERROR;
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4UvdVerifyLiverpoolRingMapping(
    _In_ const PS4_UVD_BOOT_BUFFERS *Buffers)
{
    if (Buffers->Ring.PageCount != 1 || Buffers->Ring.Size != PS4_UVD_LIVERPOOL_RING_BYTES)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool ring requires exactly one page\n");
        return STATUS_INVALID_ADDRESS;
    }
    if (Buffers->Ring.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
    {
        if (Ps4UvdVramMappingValid(Buffers->Gmc, &Buffers->Ring, PS4_UVD_LIVERPOOL_RING_BYTES))
            return STATUS_SUCCESS;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool VRAM ring mapping metadata mismatch\n");
        return STATUS_INVALID_ADDRESS;
    }
    return Ps4UvdVerifyLiverpoolGttMapping(Buffers->Gmc, &Buffers->Ring);
}

NTSTATUS
Ps4UvdBuildLiverpoolBootRegisterImage(
    _In_ const PS4_UVD_BOOT_BUFFERS *Buffers,
    _In_ ULONG GfxGbAddrConfig,
    _Out_ PS4_UVD_BOOT_REGISTER_IMAGE *Image)
{
    const PS4_GMC7_STATE *Gmc;
    ULONGLONG VcpuBase, RingBase;
    NTSTATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Buffers == NULL || Buffers->Gmc == NULL ||
        Buffers->DmaState != Ps4UvdDmaUnarmed || Image == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD boot register image requires unarmed buffers at PASSIVE_LEVEL\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    /* Use the validated GFX7 geometry, not the raw GB_ADDR_CONFIG readback. */
    if (GfxGbAddrConfig != PS4_UVD_LIVERPOOL_UDEC_CONFIG)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool boot register image has unsupported GFX geometry 0x%08lx\n",
                  GfxGbAddrConfig);
        return STATUS_NOT_SUPPORTED;
    }

    Gmc = Buffers->Gmc;
    if (!Ps4UvdVramMappingValid(Gmc, &Buffers->Vcpu, PS4_UVD_LIVERPOOL_VCPU_BYTES))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool boot register image has an invalid VCPU mapping\n");
        return STATUS_INVALID_ADDRESS;
    }
    Status = Ps4UvdVerifyLiverpoolRingMapping(Buffers);
    if (!NT_SUCCESS(Status))
        return Status;

    VcpuBase = Buffers->Vcpu.GpuMcAddr;
    RingBase = Buffers->Ring.GpuMcAddr;
    if (Ps4UvdMcRangesOverlap(VcpuBase, Buffers->Vcpu.Size, RingBase, Buffers->Ring.Size))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool boot register image has overlapping VCPU and ring MC ranges\n");
        return STATUS_INVALID_ADDRESS;
    }

    /* Static subset of Liverpool start; offsets and masks from AMD uvd_5_0_{d,sh_mask}.h. */
    const PS4_UVD_REGISTER_VALUE Entries[] =
    {
        {PS4_UVD_UDEC_ADDR_CONFIG, GfxGbAddrConfig},
        {PS4_UVD_UDEC_DB_ADDR_CONFIG, GfxGbAddrConfig},
        {PS4_UVD_UDEC_DBW_ADDR_CONFIG, GfxGbAddrConfig},
        {PS4_UVD_VCPU_CACHE_BASE_LOW, (ULONG)VcpuBase},
        {PS4_UVD_VCPU_CACHE_BASE_HIGH, (ULONG)(VcpuBase >> 32)},
        {PS4_UVD_VCPU_CACHE_OFFSET0, Ps4UvdLiverpoolVcpuLayout.CacheOffsetInQwords[0]},
        {PS4_UVD_VCPU_CACHE_SIZE0, Ps4UvdLiverpoolVcpuLayout.CacheSizeBytes[0]},
        {PS4_UVD_VCPU_CACHE_OFFSET1, Ps4UvdLiverpoolVcpuLayout.CacheOffsetInQwords[1]},
        {PS4_UVD_VCPU_CACHE_SIZE1, Ps4UvdLiverpoolVcpuLayout.CacheSizeBytes[1]},
        {PS4_UVD_VCPU_CACHE_OFFSET2, Ps4UvdLiverpoolVcpuLayout.CacheOffsetInQwords[2]},
        {PS4_UVD_VCPU_CACHE_SIZE2, Ps4UvdLiverpoolVcpuLayout.CacheSizeBytes[2]},
        {PS4_UVD_RBC_RB_CNTL, PS4_UVD_RBC_MMIO_POINTER_MODE | PS4_UVD_RBC_NO_FETCH},
        {PS4_UVD_RBC_IB_VMID, 0},
        {PS4_UVD_RBC_RING_VMID, 0},
        {PS4_UVD_RBC_RING_BASE_LOW, (ULONG)RingBase},
        {PS4_UVD_RBC_RING_BASE_HIGH, (ULONG)(RingBase >> 32)},
        {PS4_UVD_RBC_RB_WPTR_CNTL, 0},
        {PS4_UVD_RBC_RB_RPTR, 0},
        {PS4_UVD_RBC_RB_WPTR, 0}
    };
    C_ASSERT(sizeof(Entries) == sizeof(Image->Entries));
    RtlCopyMemory(Image->Entries, Entries, sizeof(Entries));
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4UvdUpdateLiverpoolControl(
    const PS4_UVD_STOP_REGISTERS *Registers,
    ULONG Register,
    ULONG Clear,
    ULONG Set)
{
    ULONG Value = Ps4UvdReadStopRegister(Registers, Register);

    if (Value == 0xFFFFFFFFUL)
        return STATUS_DEVICE_NOT_READY;
    return Ps4UvdWriteStopControl(Registers, Register, (Value & ~Clear) | Set, Clear | Set);
}

static NTSTATUS
Ps4UvdWaitLiverpoolPoll(ULONGLONG Deadline)
{
    const ULONGLONG Now = KeQueryInterruptTime();
    LARGE_INTEGER Delay;

    if (Now >= Deadline)
        return STATUS_IO_TIMEOUT;
    const ULONGLONG Remaining = Deadline - Now;
    Delay.QuadPart = -(LONGLONG)(Remaining < PS4_UVD_WAIT_STEP_100NS ? Remaining : PS4_UVD_WAIT_STEP_100NS);
    const NTSTATUS Status = KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    return Status != STATUS_SUCCESS && NT_SUCCESS(Status) ? STATUS_IO_DEVICE_ERROR : Status;
}

NTSTATUS
Ps4UvdStartLiverpool(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _In_ ULONG GfxGbAddrConfig,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers)
{
    static const PS4_UVD_REGISTER_VALUE NativeControls[] =
    {
        {0x3D6D, 0}, {0x3D6F, 0},                 /* LMI and MP byte swap */
        {0x3D66, 0x203108},                       /* LMI control */
        {0x3D77, 0x10}, {0x3D79, 0x40C2040}, {0x3D7A, 0},
        {0x3D7B, 0x40C2040}, {0x3D7C, 0}, {0x3D7E, 0}, {0x3D7D, 0x88},
        {0x3D3C, 0}, {0x3D26, 0},               /* LMI extension addressing */
        {0x3DAC, 0x10}, {0x3DAB, 3}, {0x3DAA, 0}
    };
    static const struct
    {
        ULONG Index, Clear;
    } ContextControls[] =
    {
        {0x99, 0x00FFFFFF}, {0x9A, 0xFFFFFFFF}, {0x162, 0x0000FFFF}, {0x9B, 0x10}
    };
    const ULONG ContextIndex = 0x3D28, ContextData = 0x3D29;
    PS4_UVD_BOOT_REGISTER_IMAGE Image;
    PS4_UVD_STOP_REGISTERS Registers = {0};
    ULONG Engine, Srbm;
    LARGE_INTEGER Delay;
    NTSTATUS Status;

    Status = Ps4UvdBuildLiverpoolBootRegisterImage(Buffers, GfxGbAddrConfig, &Image);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Ps4UvdIsLiverpoolRefresh(PciVendorId, Buffers->Gmc->PciDeviceId, CpuSignature))
        return STATUS_NOT_SUPPORTED;
    Registers.Mmio = (volatile ULONG *)Buffers->Gmc->MmioBase;
    if (Registers.Mmio == NULL || (ULONG_PTR)Registers.Mmio % sizeof(ULONG) != 0 ||
        Buffers->Gmc->MmioLength < (PS4_UVD_CONTEXT_ID + 1) * sizeof(ULONG))
        return STATUS_INVALID_ADDRESS;

    Engine = Ps4UvdReadStopRegister(&Registers, PS4_UVD_STATUS);
    Srbm = Ps4UvdReadStopRegister(&Registers, PS4_UVD_SRBM_STATUS);
    if (Engine == 0xFFFFFFFFUL || Srbm == 0xFFFFFFFFUL ||
        (Engine & (PS4_UVD_STATUS_RBC_BUSY | PS4_UVD_STATUS_VCPU_READY)) != 0 ||
        (Srbm & (PS4_UVD_SRBM_BUSY | PS4_UVD_SRBM_REQUEST_PENDING)) != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool start refused: status=0x%08lx SRBM=0x%08lx\n", Engine, Srbm);
        return STATUS_DEVICE_BUSY;
    }

    /* Any unconfirmed write from here on requires an explicit stop. */
    Buffers->DmaState = Ps4UvdDmaDrainRequired;
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_MASTINT_EN, PS4_UVD_MASTINT_VCPU_AND_SYS, 0);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_RBC_RB_CNTL, 0, PS4_UVD_RBC_NO_FETCH);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_LMI_CTRL2, 0, PS4_UVD_LMI_STALL_UMC);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4UvdWriteStopControl(&Registers, PS4_UVD_SOFT_RESET,
                                   PS4_UVD_LIVERPOOL_LOCAL_RESET, PS4_UVD_LIVERPOOL_LOCAL_RESET);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Delay.QuadPart = -50000;
    Status = KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    if (Status != STATUS_SUCCESS)
        goto Failed;
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_CGC_GATE, 0x000FFFF7, 0);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_SUVD_CGC_GATE, 0x1FFF, 0);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_SRBM_SOFT_RESET, PS4_UVD_SRBM_RESET_ASSERTED, 0);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    if (Status != STATUS_SUCCESS)
        goto Failed;
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_VCPU_CNTL, 0x40000, PS4_UVD_VCPU_CLOCK_ENABLE);
    if (!NT_SUCCESS(Status))
        goto Failed;
    for (ULONG I = 0; I < RTL_NUMBER_OF(NativeControls); ++I)
    {
        Status = Ps4UvdWriteStopControl(&Registers, NativeControls[I].RegisterDword,
                                       NativeControls[I].Value, 0xFFFFFFFFUL);
        if (!NT_SUCCESS(Status))
            goto Failed;
    }
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, 0x3D65, 0xF, 0);
    if (!NT_SUCCESS(Status))
        goto Failed;
    for (ULONG I = 0; I < RTL_NUMBER_OF(ContextControls); ++I)
    {
        Status = Ps4UvdWriteStopControl(&Registers, ContextIndex, ContextControls[I].Index, 0x1FF);
        if (!NT_SUCCESS(Status))
            goto Failed;
        Status = Ps4UvdUpdateLiverpoolControl(&Registers, ContextData, ContextControls[I].Clear, 0);
        if (!NT_SUCCESS(Status))
            goto Failed;
    }
    for (ULONG I = 0; I < RTL_NUMBER_OF(Image.Entries); ++I)
    {
        Status = Ps4UvdWriteStopControl(&Registers, Image.Entries[I].RegisterDword,
                                       Image.Entries[I].Value, 0xFFFFFFFFUL);
        if (!NT_SUCCESS(Status))
            goto Failed;
    }

    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Buffers->Gmc);
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_STATUS, 0, 4);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4UvdWriteStopControl(&Registers, PS4_UVD_SOFT_RESET, 8, PS4_UVD_LIVERPOOL_LOCAL_RESET);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    if (Status != STATUS_SUCCESS)
        goto Failed;
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_LMI_CTRL2, PS4_UVD_LMI_STALL_UMC, 0);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4UvdWriteStopControl(&Registers, PS4_UVD_SOFT_RESET, 0, PS4_UVD_LIVERPOOL_LOCAL_RESET);
    if (!NT_SUCCESS(Status))
        goto Failed;

    const ULONGLONG Deadline = KeQueryInterruptTime() + PS4_UVD_WAIT_TIMEOUT_100NS;
    for (;;)
    {
        Engine = Ps4UvdReadStopRegister(&Registers, PS4_UVD_STATUS);
        if (Engine == 0xFFFFFFFFUL)
        {
            Status = STATUS_DEVICE_NOT_READY;
            goto Failed;
        }
        if ((Engine & PS4_UVD_STATUS_VCPU_READY) != 0)
        {
            Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_STATUS, 4, 0);
            if (!NT_SUCCESS(Status))
                goto Failed;
            Status = Ps4UvdWriteStopControl(&Registers, PS4_UVD_RBC_RB_CNTL,
                                           PS4_UVD_RBC_MMIO_POINTER_MODE, 0xFFFFFFFFUL);
            if (!NT_SUCCESS(Status))
                goto Failed;
            Buffers->BootEpoch = (ULONGLONG)InterlockedIncrement64(&Ps4UvdBootEpoch);
            Buffers->DmaState = Ps4UvdDmaArmed;
            return STATUS_SUCCESS;
        }
        Status = Ps4UvdWaitLiverpoolPoll(Deadline);
        if (Status != STATUS_SUCCESS)
            goto Failed;
    }

Failed:
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool start failed (0x%08lx); drain required\n", (ULONG)Status);
    return NT_SUCCESS(Status) ? STATUS_IO_DEVICE_ERROR : Status;
}

NTSTATUS
Ps4UvdProbeLiverpoolRing(
    _In_ const PS4_UVD_BOOT_BUFFERS *Buffers)
{
    const ULONG LastBatch = PS4_UVD_LIVERPOOL_RING_DWORDS - PS4_UVD_LIVERPOOL_FETCH_DWORDS;
    PS4_UVD_RING_BATCH Batch;
    const PS4_GPU_ALLOC *Ring;
    ULONG Next = PS4_UVD_LIVERPOOL_RING_DWORDS;
    NTSTATUS Status, RestoreStatus;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Buffers == NULL ||
        Buffers->Gmc == NULL || Buffers->DmaState != Ps4UvdDmaUnarmed)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool ring probe requires unarmed buffers at PASSIVE_LEVEL\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    Status = Ps4UvdVerifyLiverpoolRingMapping(Buffers);
    if (!NT_SUCCESS(Status))
        return Status;
    Ring = &Buffers->Ring;
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD Liverpool ring GART PTE readback passed (MC=0x%I64x page=%lu; CPU only)\n",
              Ring->GpuMcAddr, Ring->GartStartPage);

    Status = Ps4UvdBuildLiverpoolEcho(0x7E5591UL, &Batch);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = Ps4UvdStageLiverpoolBatch(&Batch, Ring->CpuVa, PS4_UVD_LIVERPOOL_RING_DWORDS,
                                      0, LastBatch, &Next);
    if (Status != STATUS_DEVICE_BUSY || Next != PS4_UVD_LIVERPOOL_RING_DWORDS)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool full ring did not reject staging (status=0x%08lx next=%lu)\n",
                  (ULONG)Status, Next);
        Status = STATUS_IO_DEVICE_ERROR;
        goto RestoreRing;
    }
    Status = Ps4UvdVerifyLiverpoolRing(Ring->CpuVa, NULL, 0);
    if (!NT_SUCCESS(Status))
        goto RestoreRing;

    /* Only the software pointer wraps; no UVD registers or doorbells are written. */
    Status = Ps4UvdStageLiverpoolBatch(&Batch, Ring->CpuVa, PS4_UVD_LIVERPOOL_RING_DWORDS,
                                      1, LastBatch, &Next);
    if (!NT_SUCCESS(Status) || Next != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool staging did not wrap (status=0x%08lx next=%lu)\n",
                  (ULONG)Status, Next);
        Status = STATUS_IO_DEVICE_ERROR;
        goto RestoreRing;
    }
    KeMemoryBarrier();
    Status = Ps4UvdVerifyLiverpoolRing(Ring->CpuVa, &Batch, LastBatch);

RestoreRing:
    Ps4UvdPadPackets(Ring->CpuVa, PS4_UVD_LIVERPOOL_RING_DWORDS);
    KeMemoryBarrier();
    RestoreStatus = Ps4UvdVerifyLiverpoolRing(Ring->CpuVa, NULL, 0);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!NT_SUCCESS(RestoreStatus))
        return RestoreStatus;

    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD Liverpool ring echo staging passed (full queue rejected, wrap and NOP restore verified; CPU only)\n");
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4UvdGetLiverpoolIdleRing(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _In_ const PS4_UVD_BOOT_BUFFERS *Buffers,
    _Out_ ULONG *WritePointer)
{
    const ULONG RingMask = PS4_UVD_RBC_RING_SIZE_MASK | PS4_UVD_RBC_BLOCK_SIZE_MASK | PS4_UVD_RBC_NO_FETCH |
                           PS4_UVD_RBC_WPTR_POLL | PS4_UVD_RBC_NO_UPDATE | PS4_UVD_RBC_RPTR_WRITEBACK;
    const ULONG RingExpected = PS4_UVD_RBC_MMIO_POINTER_MODE;
    PPS4_GMC7_STATE Gmc;
    volatile ULONG *Registers;
    ULONG Engine, Reset, Vcpu, Lmi, RingControl;
    ULONG Vmid, IbVmid, BaseLow, BaseHigh, Rptr, Wptr;
    NTSTATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Buffers == NULL ||
        Buffers->Gmc == NULL || Buffers->DmaState != Ps4UvdDmaArmed)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool submission requires an armed owner at PASSIVE_LEVEL\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    Gmc = Buffers->Gmc;
    if (!Ps4UvdIsLiverpoolRefresh(PciVendorId, Gmc->PciDeviceId, CpuSignature))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD submission not supported on this revision\n");
        return STATUS_NOT_SUPPORTED;
    }
    if (Gmc->MmioBase == NULL || (ULONG_PTR)Gmc->MmioBase % sizeof(ULONG) != 0 ||
        Gmc->MmioLength < (PS4_UVD_CONTEXT_ID + 1) * sizeof(ULONG))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool submission requires direct BAR5 mapping\n");
        return STATUS_INVALID_PARAMETER;
    }
    Status = Ps4UvdVerifyLiverpoolRingMapping(Buffers);
    if (!NT_SUCCESS(Status))
        return Status;

    Registers = (volatile ULONG *)Gmc->MmioBase;
    Engine = READ_REGISTER_ULONG(Registers + PS4_UVD_STATUS);
    Reset = READ_REGISTER_ULONG(Registers + PS4_UVD_SOFT_RESET);
    Vcpu = READ_REGISTER_ULONG(Registers + PS4_UVD_VCPU_CNTL);
    Lmi = READ_REGISTER_ULONG(Registers + PS4_UVD_LMI_CTRL2);
    if ((Engine & (PS4_UVD_STATUS_VCPU_READY | PS4_UVD_STATUS_RBC_BUSY)) != PS4_UVD_STATUS_VCPU_READY ||
        (Reset & PS4_UVD_LIVERPOOL_LOCAL_RESET) != 0 ||
        Vcpu == 0xFFFFFFFFUL || (Vcpu & PS4_UVD_VCPU_CLOCK_ENABLE) == 0 ||
        (Lmi & PS4_UVD_LMI_STALL_UMC) != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool submission requires a ready idle VCPU and unblocked LMI\n");
        return STATUS_DEVICE_NOT_READY;
    }

    RingControl = READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RB_CNTL);
    Vmid = READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RING_VMID);
    IbVmid = READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_IB_VMID);
    BaseLow = READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RING_BASE_LOW);
    BaseHigh = READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RING_BASE_HIGH);
    if ((RingControl & RingMask) != RingExpected ||
        ((Vmid | IbVmid) & PS4_UVD_RBC_RING_VMID_MASK) != 0 ||
        (((ULONGLONG)BaseHigh << 32) | BaseLow) != Buffers->Ring.GpuMcAddr)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool submission ring does not match the owned page or MMIO pointer mode "
                  "(RB_CNTL=0x%08lx RB_VMID=0x%08lx IB_VMID=0x%08lx)\n", RingControl, Vmid, IbVmid);
        return STATUS_INVALID_DEVICE_STATE;
    }

    Rptr = READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RB_RPTR);
    Wptr = READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RB_WPTR);
    if (Rptr != Wptr || Wptr >= PS4_UVD_LIVERPOOL_RING_DWORDS ||
        Wptr % PS4_UVD_LIVERPOOL_FETCH_DWORDS != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool submission requires an empty aligned ring\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    *WritePointer = Wptr;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4UvdPublishLiverpoolBatch(
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers,
    _In_ const PS4_UVD_RING_BATCH *Batch,
    _In_ ULONG WritePointer,
    _Out_ ULONG *Next)
{
    volatile ULONG *Registers = (volatile ULONG *)Buffers->Gmc->MmioBase;
    NTSTATUS Status;

    NT_ASSERT(Buffers->DmaState == Ps4UvdDmaArmed);
#ifndef UNIT_TEST
    if (Buffers->Interrupts != NULL && Buffers->Interrupts->Initialized && Buffers->Interrupts->Enabled)
        KeClearEvent(&Buffers->Interrupts->UvdEvent);
#endif
#ifndef UNIT_TEST
    if (!Ps4Gmc7AcquireDmaAdmission(Buffers->Gmc))
        return STATUS_DEVICE_NOT_READY;
#endif
    Status = Ps4UvdStageLiverpoolBatch(Batch, Buffers->Ring.CpuVa,
                                      PS4_UVD_LIVERPOOL_RING_DWORDS, WritePointer, WritePointer, Next);
    if (!NT_SUCCESS(Status))
    {
#ifndef UNIT_TEST
        Ps4Gmc7ReleaseDmaAdmission(Buffers->Gmc);
#endif
        return Status;
    }

    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Buffers->Gmc);
    /* A failed publication or completion still requires quiesce before reuse. */
    Buffers->DmaState = Ps4UvdDmaDrainRequired;
    WRITE_REGISTER_ULONG(Registers + PS4_UVD_RBC_RB_WPTR, *Next);
    if (READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RB_WPTR) != *Next)
    {
#ifndef UNIT_TEST
        Ps4Gmc7ReleaseDmaAdmission(Buffers->Gmc);
#endif
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool WPTR write not confirmed; drain required\n");
        return STATUS_IO_DEVICE_ERROR;
    }
#ifndef UNIT_TEST
    Ps4Gmc7ReleaseDmaAdmission(Buffers->Gmc);
#endif
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4UvdRunLiverpoolEcho(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers,
    _In_ BOOLEAN BlockFetch)
{
    PS4_UVD_RING_BATCH Batch;
    volatile ULONG *Registers;
    ULONG Rptr, Wptr, ContextId, OriginalContext, Token, Next;
    NTSTATUS Status = Ps4UvdGetLiverpoolIdleRing(PciVendorId, CpuSignature, Buffers, &Wptr);

    if (!NT_SUCCESS(Status))
        return Status;
    Registers = (volatile ULONG *)Buffers->Gmc->MmioBase;
    ContextId = READ_REGISTER_ULONG(Registers + PS4_UVD_CONTEXT_ID);
    if (ContextId == 0xFFFFFFFFUL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool hardware echo requires a readable context ID\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    OriginalContext = ContextId;
    Token = OriginalContext == 0x7E5591UL ? 0x7E5592UL : 0x7E5591UL;
    Status = Ps4UvdBuildLiverpoolEcho(Token, &Batch);
    if (!NT_SUCCESS(Status))
        return Status;
    if (BlockFetch)
    {
        const PS4_UVD_STOP_REGISTERS Direct = {.Mmio = Registers};
        Status = Ps4UvdUpdateLiverpoolControl(&Direct, PS4_UVD_RBC_RB_CNTL, 0, PS4_UVD_RBC_NO_FETCH);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    Status = Ps4UvdPublishLiverpoolBatch(Buffers, &Batch, Wptr, &Next);
    if (!NT_SUCCESS(Status))
        return Status;

    for (ULONG Poll = 0; Poll < PS4_UVD_ECHO_POLLS; ++Poll)
    {
        Rptr = READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RB_RPTR);
        ContextId = READ_REGISTER_ULONG(Registers + PS4_UVD_CONTEXT_ID);
        if (Rptr >= PS4_UVD_LIVERPOOL_RING_DWORDS || ContextId == 0xFFFFFFFFUL)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool hardware echo lost MMIO or ring state; drain required\n");
            return STATUS_IO_DEVICE_ERROR;
        }
        if (BlockFetch && (Rptr != Wptr || ContextId != OriginalContext))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool blocked ring advanced unexpectedly; drain required\n");
            return STATUS_IO_DEVICE_ERROR;
        }
        if (Rptr == Next && ContextId == Token)
        {
            Buffers->DmaState = Ps4UvdDmaArmed;
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD Liverpool hardware echo passed (token=0x%08lx rptr=%lu)\n",
                      Token, Rptr);
            return STATUS_SUCCESS;
        }
        KeStallExecutionProcessor(PS4_UVD_ECHO_POLL_STEP_US);
    }

    if (BlockFetch)
    {
        const ULONG Control = READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RB_CNTL);
        if (Control == 0xFFFFFFFFUL || (Control & PS4_UVD_RBC_NO_FETCH) == 0 ||
            READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RB_WPTR) != Next)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool blocked ring lost its pending batch; drain required\n");
            return STATUS_IO_DEVICE_ERROR;
        }
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD Liverpool blocked-ring timeout verified (rptr=%lu wptr=%lu)\n", Rptr, Next);
    }
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool hardware echo timed out (rptr=%lu context=0x%08lx); drain required\n",
              Rptr, ContextId);
    return STATUS_IO_TIMEOUT;
}

NTSTATUS
Ps4UvdRunLiverpoolRingEcho(USHORT PciVendorId, ULONG CpuSignature, PS4_UVD_BOOT_BUFFERS *Buffers)
{
    return Ps4UvdRunLiverpoolEcho(PciVendorId, CpuSignature, Buffers, FALSE);
}

NTSTATUS
Ps4UvdProbeLiverpoolBlockedRing(USHORT PciVendorId, ULONG CpuSignature, PS4_UVD_BOOT_BUFFERS *Buffers)
{
    return Ps4UvdRunLiverpoolEcho(PciVendorId, CpuSignature, Buffers, TRUE);
}

NTSTATUS
Ps4UvdProbeLiverpoolSrbmBlocked(USHORT PciVendorId, ULONG CpuSignature,
                               ULONG_PTR IoBase, ULONG IoLength, const PS4_UVD_BOOT_BUFFERS *Owner)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Owner || !Owner->Gmc ||
        Owner->DmaState != Ps4UvdDmaDrainRequired || Owner->ActiveSession || Owner->Workspace)
        return STATUS_INVALID_DEVICE_STATE;
    if (!Ps4UvdIsLiverpoolRefresh(PciVendorId, Owner->Gmc->PciDeviceId, CpuSignature))
        return STATUS_NOT_SUPPORTED;
    if (!Ps4UvdIoRangeValid(IoBase, IoLength))
        return STATUS_INVALID_PARAMETER;

    const PS4_UVD_STOP_REGISTERS Registers = {
        .IoIndex = (PULONG)IoBase, .IoData = (PULONG)(IoBase + sizeof(ULONG))
    };
    const ULONG Control = Ps4UvdReadStopRegister(&Registers, PS4_UVD_RBC_RB_CNTL);
    const ULONG Rptr = Ps4UvdReadStopRegister(&Registers, PS4_UVD_RBC_RB_RPTR);
    const ULONG Wptr = Ps4UvdReadStopRegister(&Registers, PS4_UVD_RBC_RB_WPTR);
    const ULONG Context = Ps4UvdReadStopRegister(&Registers, PS4_UVD_CONTEXT_ID);
    if (Control == 0xFFFFFFFFUL || !(Control & PS4_UVD_RBC_NO_FETCH) || Context == 0xFFFFFFFFUL ||
        Rptr >= PS4_UVD_LIVERPOOL_RING_DWORDS ||
        Wptr != (Rptr + PS4_UVD_LIVERPOOL_FETCH_DWORDS) % PS4_UVD_LIVERPOOL_RING_DWORDS)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD SRBM reset probe requires one blocked batch and readable controls\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    const NTSTATUS Status = Ps4UvdPulseLiverpoolSrbm(&Registers, TRUE);
    if (Status != STATUS_SUCCESS)
        return Status;

    const ULONG AfterRead = Ps4UvdReadStopRegister(&Registers, PS4_UVD_RBC_RB_RPTR);
    const ULONG AfterWrite = Ps4UvdReadStopRegister(&Registers, PS4_UVD_RBC_RB_WPTR);
    const ULONG AfterContext = Ps4UvdReadStopRegister(&Registers, PS4_UVD_CONTEXT_ID);
    const ULONG EchoToken = Context == 0x7E5591UL ? 0x7E5592UL : 0x7E5591UL;
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD SRBM blocked batch: before=%lu/%lu/%08lx after=%lu/%lu/%08lx\n",
              Rptr, Wptr, Context, AfterRead, AfterWrite, AfterContext);
    /* Still require normal quiesce, even if the pending packet disappeared. */
    if (AfterRead >= PS4_UVD_LIVERPOOL_RING_DWORDS || AfterRead != AfterWrite ||
        AfterContext == 0xFFFFFFFFUL || AfterContext == EchoToken)
        return STATUS_IO_DEVICE_ERROR;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdRunLiverpoolAliasEcho(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers,
    _In_ ULONGLONG RingAddress,
    _In_ ULONG VmId)
{
    PS4_UVD_STOP_REGISTERS Registers = {0};
    const ULONG Marker = 0xCAFEDEADUL;
    const ULONG Expected = Ps4UvdAliasEchoTokens[VmId != 0][0];
    const ULONG Alternate = Ps4UvdAliasEchoTokens[VmId == 0][0];
    const ULONG Next = PS4_UVD_LIVERPOOL_FETCH_DWORDS;
    ULONG Wptr, Rptr, Token;
    NTSTATUS Status;

    if (VmId > PS4_UVD_RBC_RING_VMID_MASK ||
        !Ps4UvdMcRangeValid(RingAddress, PAGE_SIZE, PAGE_SIZE))
        return STATUS_INVALID_PARAMETER;

    Status = Ps4UvdGetLiverpoolIdleRing(PciVendorId, CpuSignature, Buffers, &Wptr);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Wptr != 0)
        return STATUS_INVALID_DEVICE_STATE;
    Registers.Mmio = (volatile ULONG *)Buffers->Gmc->MmioBase;

    /* From the first ring change onward the caller must stop UVD before restoring VMID. */
    Buffers->DmaState = Ps4UvdDmaDrainRequired;
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_RBC_RB_CNTL, 0, PS4_UVD_RBC_NO_FETCH);
    if (!NT_SUCCESS(Status))
        return Status;
    const PS4_UVD_REGISTER_VALUE Setup[] =
    {
        {PS4_UVD_CONTEXT_ID, Marker},
        {PS4_UVD_RBC_RING_BASE_LOW, (ULONG)RingAddress},
        {PS4_UVD_RBC_RING_BASE_HIGH, (ULONG)(RingAddress >> 32)},
        {PS4_UVD_RBC_RING_VMID, VmId},
        {PS4_UVD_RBC_RB_WPTR, Next}
    };
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(Setup); ++Index)
    {
        Status = Ps4UvdWriteStopControl(&Registers, Setup[Index].RegisterDword, Setup[Index].Value,
                                       Setup[Index].RegisterDword == PS4_UVD_RBC_RING_VMID ?
                                       PS4_UVD_RBC_RING_VMID_MASK : 0xFFFFFFFFUL);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    Status = Ps4UvdUpdateLiverpoolControl(&Registers, PS4_UVD_RBC_RB_CNTL, PS4_UVD_RBC_NO_FETCH, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = STATUS_IO_TIMEOUT;
    for (ULONG Poll = 0; Poll < PS4_UVD_ECHO_POLLS; ++Poll)
    {
        Rptr = Ps4UvdReadStopRegister(&Registers, PS4_UVD_RBC_RB_RPTR);
        Token = Ps4UvdReadStopRegister(&Registers, PS4_UVD_CONTEXT_ID);
        if (Rptr > Next || Token == 0xFFFFFFFFUL || (Rptr == Next && Token == Alternate))
        {
            Status = STATUS_IO_DEVICE_ERROR;
            break;
        }
        if (Rptr == Next && Token == Expected)
        {
            Status = STATUS_SUCCESS;
            break;
        }
        KeStallExecutionProcessor(PS4_UVD_ECHO_POLL_STEP_US);
    }
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD alias echo VMID=%lu token=0x%08lx expected=0x%08lx RPTR=%lu WPTR=%lu status=0x%08lx\n",
              VmId, Token, Expected, Rptr, Next, (ULONG)Status);
    return Status;
}

static VOID
Ps4UvdSampleLiverpoolTraffic(const PS4_UVD_BOOT_BUFFERS *Owner, const volatile ULONG *FenceAddress)
{
    volatile ULONG *Registers = (volatile ULONG *)Owner->Gmc->MmioBase;
    ULONG Observed = 0, Samples;

    for (Samples = 0; Samples < PS4_UVD_MC_TRAFFIC_SAMPLES && *FenceAddress == 0; ++Samples)
    {
        const ULONG Hub = READ_REGISTER_ULONG(Registers + PS4_UVD_MC_HUB_IDLE_STATUS);
        if (Hub == 0xFFFFFFFFUL)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD GMC traffic sample unreadable after %lu samples\n", Samples);
            return;
        }
        Observed |= Hub & PS4_UVD_MC_HUB_OUTSTANDING;
        if (Observed == PS4_UVD_MC_HUB_OUTSTANDING)
        {
            ++Samples;
            break;
        }
        KeStallExecutionProcessor(1);
    }
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD GMC traffic before fence: samples=%lu observed=%08lx\n", Samples, Observed);
}

static VOID
Ps4UvdReadResetWatch(PPS4_GMC7_STATE Gmc, const PS4_GPU_ALLOC *const *Buffers, ULONG Count, ULONG *Crc)
{
    Ps4Gmc7FlushHdp(Gmc);
    for (ULONG Index = 0; Index < Count; ++Index)
        Crc[Index] = RtlComputeCrc32(0, Buffers[Index]->CpuVa, (ULONG)Buffers[Index]->Size);
}

#ifndef UNIT_TEST
static
#endif
NTSTATUS
Ps4UvdProbeResetDuringWrite(const PS4_UVD_BOOT_BUFFERS *Owner, const volatile ULONG *Fence,
                            const PS4_GPU_ALLOC *Target, const PS4_GPU_ALLOC *Dpb,
                            const PS4_GPU_ALLOC *Upload)
{
    static const LONG WatchDelays[] = {-10000, -100000, -1000000};
    const PS4_GPU_ALLOC *const WatchBuffers[] = {Target, Dpb, Upload};
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(WatchBuffers); ++Index)
        if (!WatchBuffers[Index]->CpuVa || !WatchBuffers[Index]->Size ||
            WatchBuffers[Index]->Size > 0xFFFFFFFFULL)
            return STATUS_INVALID_PARAMETER;

    const PS4_UVD_STOP_REGISTERS Registers = {.Mmio = (volatile ULONG *)Owner->Gmc->MmioBase};
    const ULONG Original = Ps4UvdReadStopRegister(&Registers, PS4_UVD_SRBM_SOFT_RESET);
    if (Original == 0xFFFFFFFFUL || (Original & PS4_UVD_SRBM_RESET_ASSERTED))
        return STATUS_INVALID_DEVICE_STATE;
    const ULONG Asserted = Original | PS4_UVD_SRBM_RESET_ASSERTED;

    for (ULONG Sample = 0; Sample < PS4_UVD_MC_TRAFFIC_SAMPLES && *Fence == 0; ++Sample)
    {
        const ULONG Before = Ps4UvdReadStopRegister(&Registers, PS4_UVD_MC_HUB_IDLE_STATUS);
        if (Before == 0xFFFFFFFFUL)
            return STATUS_DEVICE_NOT_READY;
        if ((Before & PS4_UVD_MC_HUB_OUTSTANDING_WRITE) && *Fence == 0)
        {
            /* Sample and write are not atomic; a transaction can retire between them. */
            ULONG WhileReset = 0xFFFFFFFFUL, AfterRestore = 0xFFFFFFFFUL;
            ULONG BeforeRestore[RTL_NUMBER_OF(WatchBuffers)], AfterWatch[RTL_NUMBER_OF(WatchBuffers)];
            NTSTATUS Status = Ps4UvdWriteStopControl(&Registers, PS4_UVD_SRBM_SOFT_RESET, Asserted, 0xFFFFFFFFUL);
            if (Status == STATUS_SUCCESS)
            {
                WhileReset = Ps4UvdReadStopRegister(&Registers, PS4_UVD_MC_HUB_IDLE_STATUS);
                LARGE_INTEGER Delay;
                Delay.QuadPart = -50000;
                Status = KeDelayExecutionThread(KernelMode, FALSE, &Delay);
                if (Status == STATUS_SUCCESS)
                    Status = Ps4UvdWaitStopRegister(&Registers, PS4_UVD_MC_HUB_IDLE_STATUS,
                                                    PS4_UVD_MC_HUB_OUTSTANDING, 0);
                if (Status == STATUS_SUCCESS &&
                    Ps4UvdReadStopRegister(&Registers, PS4_UVD_SRBM_SOFT_RESET) != Asserted)
                    Status = STATUS_IO_DEVICE_ERROR;
                if (Status == STATUS_SUCCESS)
                    Ps4UvdReadResetWatch(Owner->Gmc, WatchBuffers, RTL_NUMBER_OF(WatchBuffers), BeforeRestore);
            }
            const NTSTATUS Restore = Ps4UvdWriteStopControl(&Registers, PS4_UVD_SRBM_SOFT_RESET,
                                                            Original, 0xFFFFFFFFUL);
            if (Restore == STATUS_SUCCESS)
                AfterRestore = Ps4UvdReadStopRegister(&Registers, PS4_UVD_MC_HUB_IDLE_STATUS);
            const ULONG AfterFence = *Fence;
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD SRBM traffic probe: sample=%lu hub=%08lx/%08lx/%08lx drain=%08lx restore=%08lx fence=%08lx\n",
                      Sample + 1, Before, WhileReset, AfterRestore, (ULONG)Status, (ULONG)Restore, AfterFence);
            if (Restore != STATUS_SUCCESS)
                return Restore;
            if (Status != STATUS_SUCCESS)
                return Status;
            if (WhileReset == 0xFFFFFFFFUL || AfterRestore == 0xFFFFFFFFUL)
                return STATUS_DEVICE_NOT_READY;
            if (AfterFence != 0 || (AfterRestore & PS4_UVD_MC_HUB_OUTSTANDING))
                return STATUS_IO_DEVICE_ERROR;
            for (ULONG Index = 0; Index < RTL_NUMBER_OF(WatchDelays); ++Index)
            {
                LARGE_INTEGER WatchDelay;
                WatchDelay.QuadPart = WatchDelays[Index];
                Status = KeDelayExecutionThread(KernelMode, FALSE, &WatchDelay);
                if (Status != STATUS_SUCCESS)
                    return Status;
                const ULONG AfterWindow = Ps4UvdReadStopRegister(&Registers, PS4_UVD_MC_HUB_IDLE_STATUS);
                if (AfterWindow == 0xFFFFFFFFUL)
                    return STATUS_DEVICE_NOT_READY;
                Ps4UvdReadResetWatch(Owner->Gmc, WatchBuffers, RTL_NUMBER_OF(WatchBuffers), AfterWatch);
                ULONG Changed = 0;
                for (ULONG Buffer = 0; Buffer < RTL_NUMBER_OF(WatchBuffers); ++Buffer)
                    if (BeforeRestore[Buffer] != AfterWatch[Buffer])
                        Changed |= 1UL << Buffer;
                const ULONG WindowFence = *Fence;
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD SRBM DMA observation: interval-ms=%ld hub=%08lx fence=%08lx bytes=%I64u/%I64u/%I64u changed=%lx\n",
                          -WatchDelays[Index] / 10000, AfterWindow, WindowFence,
                          Target->Size, Dpb->Size, Upload->Size, Changed);
                if (Changed || WindowFence != 0 || (AfterWindow & PS4_UVD_MC_HUB_OUTSTANDING))
                    return STATUS_IO_DEVICE_ERROR;
            }
            /* A boot probe result, not authorization to release DMA memory. */
            return STATUS_CANCELLED;
        }
        KeStallExecutionProcessor(1);
    }
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD SRBM traffic probe saw no pending write before the fence or sample limit\n");
    return STATUS_DEVICE_NOT_READY;
}

static NTSTATUS
Ps4UvdWaitLiverpoolFence(
    PS4_UVD_BOOT_BUFFERS *Owner,
    const volatile ULONG *FenceAddress,
    ULONG FenceValue,
    ULONG Next)
{
    const ULONGLONG Deadline = KeQueryInterruptTime() + PS4_UVD_WAIT_TIMEOUT_100NS;
    volatile ULONG *Registers = (volatile ULONG *)Owner->Gmc->MmioBase;
    ULONG Rptr, Fence;
    NTSTATUS Status;

    for (;;)
    {
        Rptr = READ_REGISTER_ULONG(Registers + PS4_UVD_RBC_RB_RPTR);
        Fence = *FenceAddress;
        if (Rptr >= PS4_UVD_LIVERPOOL_RING_DWORDS || (Fence != 0 && Fence != FenceValue))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool lost MMIO or saw an unexpected fence; drain required\n");
            return STATUS_IO_DEVICE_ERROR;
        }
        if (Rptr == Next && Fence == FenceValue)
        {
            KeMemoryBarrier();
            return STATUS_SUCCESS;
        }
#ifndef UNIT_TEST
        if (Owner->Interrupts != NULL && Owner->Interrupts->Initialized && Owner->Interrupts->Enabled)
        {
            LARGE_INTEGER Timeout;
            ULONGLONG Wait100ns;
            if (!Ps4VideoGetWaitInterval(KeQueryInterruptTime(), Deadline,
                                         PS4_UVD_WAIT_STEP_100NS * 10, &Wait100ns))
            {
                Status = STATUS_IO_TIMEOUT;
                break;
            }
            Timeout.QuadPart = -(LONGLONG)Wait100ns;
            Status = KeWaitForSingleObject(&Owner->Interrupts->UvdEvent,
                                           Executive, KernelMode, FALSE, &Timeout);
            Status = Ps4VideoResolveWaitTimeout(
                KeQueryInterruptTime(), Deadline, Status);
            if (Status == STATUS_IO_TIMEOUT)
                break;
            if (Status == STATUS_TIMEOUT)
            {
                if (!Ps4VideoGetWaitInterval(KeQueryInterruptTime(), Deadline,
                                             PS4_UVD_WAIT_STEP_100NS * 10, &Wait100ns))
                {
                    Status = STATUS_IO_TIMEOUT;
                    break;
                }
                Status = STATUS_SUCCESS;
            }
            else if (Status == STATUS_SUCCESS)
                KeClearEvent(&Owner->Interrupts->UvdEvent);
        }
        else
#endif
            Status = Ps4UvdWaitLiverpoolPoll(Deadline);
        if (Status == STATUS_IO_TIMEOUT)
            break;
        if (Status != STATUS_SUCCESS)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool fence wait interrupted; drain required\n");
            return Status;
        }
    }

    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool fence timed out (rptr=%lu fence=0x%08lx); drain required\n",
              Rptr, Fence);
    return STATUS_IO_TIMEOUT;
}

static BOOLEAN
Ps4UvdLiverpoolWorkRangeValid(
    const PS4_UVD_BOOT_BUFFERS *Owner,
    const PS4_UVD_BUFFER_RANGE *Range)
{
    if (!Ps4UvdMcRangeValid(Range->McAddress, Range->Bytes, PAGE_SIZE) ||
        Ps4UvdMcRangesOverlap(Range->McAddress, Range->Bytes, Owner->Ring.GpuMcAddr, Owner->Ring.Size) ||
        Ps4UvdMcRangesOverlap(Range->McAddress, Range->Bytes, Owner->Vcpu.GpuMcAddr, Owner->Vcpu.Size))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool DMA range is invalid or aliases boot buffers\n");
        return FALSE;
    }
    return TRUE;
}

static NTSTATUS
Ps4UvdVerifyLiverpoolVramSurface(
    const PS4_UVD_BOOT_BUFFERS *Owner,
    const PS4_GPU_ALLOC *Allocation,
    const PS4_UVD_BUFFER_RANGE *Range)
{
    if (Allocation == NULL ||
        Allocation->GpuMcAddr != Range->McAddress || Allocation->Size != Range->Bytes ||
        !Ps4UvdVramMappingValid(Owner->Gmc, Allocation, Range->Bytes) ||
        !Ps4UvdLiverpoolWorkRangeValid(Owner, Range))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool surface requires an owned VRAM mapping\n");
        return STATUS_INVALID_ADDRESS;
    }
    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4UvdLiverpoolSessionIsOpen(
    const PS4_UVD_BOOT_BUFFERS *Owner,
    const PS4_UVD_H264_LIVE_SESSION *Session)
{
    const PS4_UVD_H264_SESSION *Description = &Session->Description;
    const PS4_UVD_H264_SESSION *Open = &Session->OpenDescription;
    BOOLEAN Registered = FALSE;

    if (Owner != NULL && Session != NULL)
        for (ULONG Index = 0; Index < PS4_UVD_LIVERPOOL_MAX_SESSIONS; ++Index)
            if (Owner->OpenSessions[Index] == Session)
            {
                Registered = TRUE;
                break;
            }
    return Registered && Owner->BootEpoch != 0 &&
           Session->State == Ps4UvdH264SessionOpen &&
           Session->Owner == Owner && Session->BootEpoch == Owner->BootEpoch &&
           Session->DpbAllocation == Session->OpenDpbAllocation &&
           Description->Handle == Open->Handle && Description->CodedWidth == Open->CodedWidth &&
           Description->CodedHeight == Open->CodedHeight && Description->Dpb.McAddress == Open->Dpb.McAddress &&
           Description->Dpb.Bytes == Open->Dpb.Bytes;
}

static NTSTATUS
Ps4UvdVerifyLiverpoolUpload(const PS4_UVD_BOOT_BUFFERS *Owner, const PS4_GPU_ALLOC *Upload)
{
    if (Owner->Ring.Domain == PS4_GPU_ALLOC_DOMAIN_GTT)
        return Ps4UvdVerifyLiverpoolGttMapping(Owner->Gmc, Upload);
    if (Ps4UvdVramMappingValid(Owner->Gmc, Upload, (SIZE_T)Upload->Size))
        return STATUS_SUCCESS;
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool VRAM upload mapping metadata mismatch\n");
    return STATUS_INVALID_ADDRESS;
}

NTSTATUS
Ps4UvdPrepareLiverpoolH264Workspace(
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _In_ ULONG Handle,
    _In_ ULONG CodedWidth,
    _In_ ULONG CodedHeight,
    _In_ ULONG MaxSliceBytes,
    _Inout_ PS4_UVD_H264_WORKSPACE *Workspace)
{
    PS4_UVD_H264_LAYOUT Layout;
    NTSTATUS Status;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Owner == NULL || Owner->Gmc == NULL ||
        Owner->BootEpoch == 0 || Owner->DmaState != Ps4UvdDmaArmed ||
        Owner->ActiveSession != NULL || Owner->Workspace != NULL ||
        Workspace == NULL || Workspace->Owner != NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD H.264 workspace requires an empty workspace and an armed idle owner\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (Handle == 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD H.264 workspace requires a nonzero firmware handle\n");
        return STATUS_INVALID_PARAMETER;
    }
    Status = Ps4UvdGetLiverpoolH264Layout(CodedWidth, CodedHeight, MaxSliceBytes, &Layout);
    if (!NT_SUCCESS(Status))
        return Status;

    PPS4_GMC7_STATE Gmc = Owner->Gmc;
    const ULONGLONG UploadBytes = PS4_UVD_LIVERPOOL_H264_BITSTREAM_OFFSET + (ULONGLONG)Layout.PaddedBitstreamBytes;
    Status = Ps4Gmc7VramAlloc(Gmc, Layout.DpbBytes, PAGE_SIZE, TRUE, &Workspace->Dpb);
    if (!NT_SUCCESS(Status))
        goto Failed;
    Status = Ps4Gmc7VramAlloc(Gmc, Layout.TargetBytes, PAGE_SIZE, TRUE, &Workspace->Target);
    if (!NT_SUCCESS(Status))
        goto FreeDpb;
    Status = Owner->Ring.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM ?
        Ps4Gmc7VramAlloc(Gmc, UploadBytes, PAGE_SIZE, TRUE, &Workspace->Upload) :
        Ps4Gmc7GttAlloc(Gmc, UploadBytes, TRUE, &Workspace->Upload);
    if (!NT_SUCCESS(Status))
        goto FreeTarget;

    const PS4_UVD_BUFFER_RANGE Dpb = {Workspace->Dpb.GpuMcAddr, (SIZE_T)Workspace->Dpb.Size};
    const PS4_UVD_BUFFER_RANGE Target = {Workspace->Target.GpuMcAddr, (SIZE_T)Workspace->Target.Size};
    const PS4_UVD_BUFFER_RANGE Upload = {Workspace->Upload.GpuMcAddr, (SIZE_T)Workspace->Upload.Size};
    if (Dpb.Bytes < Layout.DpbBytes || Target.Bytes < Layout.TargetBytes || Upload.Bytes < UploadBytes ||
        !NT_SUCCESS(Ps4UvdVerifyLiverpoolVramSurface(Owner, &Workspace->Dpb, &Dpb)) ||
        !NT_SUCCESS(Ps4UvdVerifyLiverpoolVramSurface(Owner, &Workspace->Target, &Target)) ||
        !NT_SUCCESS(Ps4UvdVerifyLiverpoolUpload(Owner, &Workspace->Upload)) ||
        !Ps4UvdLiverpoolWorkRangeValid(Owner, &Upload) ||
        Ps4UvdMcRangesOverlap(Dpb.McAddress, Dpb.Bytes, Target.McAddress, Target.Bytes) ||
        Ps4UvdMcRangesOverlap(Dpb.McAddress, Dpb.Bytes, Upload.McAddress, Upload.Bytes) ||
        Ps4UvdMcRangesOverlap(Target.McAddress, Target.Bytes, Upload.McAddress, Upload.Bytes))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD H.264 workspace mappings are invalid or overlap\n");
        Status = STATUS_INVALID_ADDRESS;
        goto FreeUpload;
    }

    Workspace->Session.Description = (PS4_UVD_H264_SESSION){
        .Handle = Handle, .CodedWidth = CodedWidth, .CodedHeight = CodedHeight,
        .Dpb = Dpb
    };
    Workspace->Session.DpbAllocation = &Workspace->Dpb;
    Workspace->MaxSliceBytes = MaxSliceBytes;
    Workspace->Owner = Owner;
    Owner->Workspace = Workspace;
    return STATUS_SUCCESS;

FreeUpload:
    if (Owner->Ring.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
        Ps4Gmc7VramFree(Gmc, &Workspace->Upload);
    else
        Ps4Gmc7GttFree(Gmc, &Workspace->Upload);
FreeTarget:
    Ps4Gmc7VramFree(Gmc, &Workspace->Target);
FreeDpb:
    Ps4Gmc7VramFree(Gmc, &Workspace->Dpb);
Failed:
    RtlZeroMemory(Workspace, sizeof(*Workspace));
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD H.264 workspace allocation failed (0x%08lx)\n", (ULONG)Status);
    return Status;
}

NTSTATUS
Ps4UvdReleaseLiverpoolH264Workspace(
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _Inout_ PS4_UVD_H264_WORKSPACE *Workspace)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Owner == NULL || Owner->Gmc == NULL ||
        Owner->DmaState != Ps4UvdDmaStopped || Workspace == NULL || Owner->Workspace != Workspace ||
        Workspace->Owner != Owner ||
        Workspace->Session.DpbAllocation != &Workspace->Dpb)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD H.264 workspace release requires its original stopped owner\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    PPS4_GMC7_STATE Gmc = Owner->Gmc;
    if (Workspace->Upload.Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
        Ps4Gmc7VramFree(Gmc, &Workspace->Upload);
    else
    {
        Ps4Gmc7GttFree(Gmc, &Workspace->Upload);
        if (Workspace->Upload.Size != 0)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD upload GART invalidation unconfirmed; retaining workspace\n");
            return STATUS_DEVICE_NOT_READY;
        }
    }
    Ps4Gmc7VramFree(Gmc, &Workspace->Target);
    Ps4Gmc7VramFree(Gmc, &Workspace->Dpb);
    if (Owner->ActiveSession == &Workspace->Session)
        Owner->ActiveSession = NULL;
    Owner->Workspace = NULL;
    RtlZeroMemory(Workspace, sizeof(*Workspace));
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdStopAndReleaseLiverpool(USHORT PciVendorId, USHORT PciDeviceId, ULONG CpuSignature,
                             ULONG_PTR IoBase, ULONG IoLength, volatile UCHAR *Mmio,
                             ULONG MmioLength, PS4_UVD_BOOT_BUFFERS *Owner)
{
    if (!Owner || KeGetCurrentIrql() != PASSIVE_LEVEL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD stop and release requires an owner at PASSIVE_LEVEL\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (Owner->DmaState != Ps4UvdDmaUnarmed && Owner->DmaState != Ps4UvdDmaStopped)
    {
        const NTSTATUS Status = Ps4UvdQuiesceLiverpoolViaIo(PciVendorId, PciDeviceId, CpuSignature,
                                                            IoBase, IoLength, Mmio, MmioLength, &Owner->DmaState);
        if (Status != STATUS_SUCCESS)
            return Status;
        if (Owner->DmaState != Ps4UvdDmaStopped)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD stop returned without proving DMA quiescence\n");
            return STATUS_INVALID_DEVICE_STATE;
        }
    }
    if (Owner->Workspace)
    {
        const NTSTATUS Status = Ps4UvdReleaseLiverpoolH264Workspace(Owner, Owner->Workspace);
        if (Status != STATUS_SUCCESS)
            return Status;
    }
    return Ps4UvdReleaseLiverpoolBootBuffers(Owner);
}

#ifndef UNIT_TEST
static
#endif
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdSubmitLiverpoolH264Session(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _In_ PS4_UVD_SESSION_OP Operation,
    _Inout_ PS4_UVD_H264_LIVE_SESSION *Session,
    _In_ const PS4_GPU_ALLOC *Upload,
    _In_ ULONG FenceValue,
    _Out_ PS4_UVD_SESSION_COMMAND *Scratch)
{
    ULONG Wptr, Next;
    NTSTATUS Status;
    PS4_UVD_H264_UPLOAD_HEADER *Header;

    if (Owner == NULL || Session == NULL || Upload == NULL || Scratch == NULL)
        return STATUS_INVALID_PARAMETER;
    if (Owner->Workspace != NULL &&
        (Session != &Owner->Workspace->Session || Upload != &Owner->Workspace->Upload ||
         Session->DpbAllocation != &Owner->Workspace->Dpb))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD H.264 session buffers do not belong to the active workspace\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (Operation == Ps4UvdSessionCreate)
    {
        if (Owner->OpenSessionCount >= PS4_UVD_LIVERPOOL_MAX_SESSIONS)
            return STATUS_INSUFFICIENT_RESOURCES;
        for (ULONG Index = 0; Index < PS4_UVD_LIVERPOOL_MAX_SESSIONS; ++Index)
            if (Owner->OpenSessions[Index] != NULL &&
                Owner->OpenSessions[Index]->Description.Handle == Session->Description.Handle)
                return STATUS_INVALID_DEVICE_STATE;
    }
    if (!((Operation == Ps4UvdSessionCreate && Owner->BootEpoch != 0 && Owner->ActiveSession == NULL &&
           Session->State == Ps4UvdH264SessionClosed && Session->Owner == NULL && Session->BootEpoch == 0) ||
          (Operation == Ps4UvdSessionDestroy && Ps4UvdLiverpoolSessionIsOpen(Owner, Session))))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool invalid H.264 session transition\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    Status = Ps4UvdGetLiverpoolIdleRing(PciVendorId, CpuSignature, Owner, &Wptr);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = Ps4UvdVerifyLiverpoolUpload(Owner, Upload);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = Ps4UvdVerifyLiverpoolVramSurface(Owner, Session->DpbAllocation, &Session->Description.Dpb);
    if (!NT_SUCCESS(Status))
        return Status;

    const PS4_UVD_BUFFER_RANGE Range = {Upload->GpuMcAddr, (SIZE_T)Upload->Size};
    if (Upload->Size < sizeof(*Header) || !Ps4UvdLiverpoolWorkRangeValid(Owner, &Range) ||
        Ps4UvdMcRangesOverlap(Range.McAddress, Range.Bytes,
                             Session->Description.Dpb.McAddress, Session->Description.Dpb.Bytes))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool invalid H.264 session DMA buffers\n");
        return STATUS_INVALID_ADDRESS;
    }

    const PS4_UVD_COMMAND_BUFFERS Buffers = {
        .Message = {Range.McAddress, sizeof(Header->Message)},
        .IndirectBuffer = {Range.McAddress + offsetof(PS4_UVD_H264_UPLOAD_HEADER, IndirectBuffer),
                           sizeof(Header->IndirectBuffer)},
        .Fence = {Range.McAddress + offsetof(PS4_UVD_H264_UPLOAD_HEADER, Fence), sizeof(Header->Fence)}
    };
    Status = Ps4UvdBuildLiverpoolH264Session(Operation, &Session->Description, &Buffers, FenceValue, Scratch);
    if (!NT_SUCCESS(Status))
        return Status;

    /* A new firmware session must not inherit reference data from a previous one. */
    if (Operation == Ps4UvdSessionCreate)
        RtlZeroMemory(Session->DpbAllocation->CpuVa, Session->Description.Dpb.Bytes);
    Header = Upload->CpuVa;
    RtlZeroMemory(Header, sizeof(*Header));
    RtlCopyMemory(Header->Message, Scratch->Message, sizeof(Scratch->Message));
    RtlCopyMemory(Header->IndirectBuffer, Scratch->IndirectBuffer, sizeof(Scratch->IndirectBuffer));
    Status = Ps4UvdPublishLiverpoolBatch(Owner, &Scratch->Batch, Wptr, &Next);
    if (Owner->DmaState == Ps4UvdDmaDrainRequired)
    {
        Session->State = Ps4UvdH264SessionUnproven;
        Session->Owner = Owner;
        Session->BootEpoch = Owner->BootEpoch;
        Owner->ActiveSession = Session;
    }
    if (!NT_SUCCESS(Status))
        return Status;
    Status = Ps4UvdWaitLiverpoolFence(Owner, &Header->Fence, FenceValue, Next);
    if (!NT_SUCCESS(Status))
        return Status;

    Owner->DmaState = Ps4UvdDmaArmed;
    if (Operation == Ps4UvdSessionCreate)
    {
        Session->OpenDescription = Session->Description;
        Session->OpenDpbAllocation = Session->DpbAllocation;
        for (ULONG Index = 0; Index < PS4_UVD_LIVERPOOL_MAX_SESSIONS; ++Index)
            if (Owner->OpenSessions[Index] == NULL)
            {
                Owner->OpenSessions[Index] = Session;
                ++Owner->OpenSessionCount;
                break;
            }
    }
    else
    {
        RtlZeroMemory(&Session->OpenDescription, sizeof(Session->OpenDescription));
        Session->OpenDpbAllocation = NULL;
        for (ULONG Index = 0; Index < PS4_UVD_LIVERPOOL_MAX_SESSIONS; ++Index)
            if (Owner->OpenSessions[Index] == Session)
            {
                Owner->OpenSessions[Index] = NULL;
                --Owner->OpenSessionCount;
                break;
            }
    }
    Session->State = Operation == Ps4UvdSessionCreate ? Ps4UvdH264SessionOpen : Ps4UvdH264SessionClosed;
    Session->HasDecodedPicture = FALSE;
    Session->Owner = Operation == Ps4UvdSessionCreate ? Owner : NULL;
    Session->BootEpoch = Operation == Ps4UvdSessionCreate ? Owner->BootEpoch : 0;
    Owner->ActiveSession = NULL;
    return STATUS_SUCCESS;
}

static VOID
Ps4UvdCopyLiverpoolNv12(const PS4_GPU_ALLOC *Target, const PS4_UVD_H264_LAYOUT *Layout,
                       const PS4_UVD_NV12_READBACK *Readback)
{
    const ULONG Width = Readback->Width, Height = Readback->Height;

    for (ULONG Plane = 0; Plane < 2; ++Plane)
    {
        const volatile UCHAR *Pixels = (const volatile UCHAR *)Target->CpuVa +
                                      (Plane == 0 ? 0 : Layout->TargetChromaOffset);
        UCHAR *Output = Readback->Destination + (Plane == 0 ? 0 : Readback->ChromaOffset);
        const ULONG OutputPitch = Plane == 0 ? Readback->LumaPitch : Readback->ChromaPitch;
        for (ULONG Y = 0; Y < (Plane == 0 ? Height : Height / 2); ++Y)
        {
            UCHAR *OutputRow = Output + (SIZE_T)Y * OutputPitch;
            const volatile UCHAR *SourceRow = Pixels + (SIZE_T)Y * Layout->TargetPitch;
            for (ULONG X = 0; X < Width; ++X)
                OutputRow[X] = SourceRow[X];
        }
    }
}

#ifndef UNIT_TEST
static
#endif
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdSubmitLiverpoolH264Decode(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _Inout_ PS4_UVD_H264_LIVE_SESSION *Session,
    _In_ const PS4_UVD_H264_PICTURE *Picture,
    _In_reads_bytes_(SliceBytes) const UCHAR *Slice,
    _In_ ULONG SliceBytes,
    _In_ const PS4_GPU_ALLOC *Upload,
    _In_ const PS4_GPU_ALLOC *Target,
    _In_ ULONG FeedbackNumber,
    _In_ ULONG FenceValue,
    _In_opt_ const PS4_UVD_NV12_READBACK *Readback,
    _Out_ PS4_UVD_H264_DECODE *Scratch)
{
    const volatile PS4_UVD_H264_UPLOAD_HEADER *Header;
    PS4_UVD_H264_LAYOUT ReadbackLayout;
    ULONG Wptr, Next;
    NTSTATUS Status;

    if (Session == NULL || Picture == NULL || Upload == NULL || Target == NULL)
        return STATUS_INVALID_PARAMETER;
    if (!Ps4UvdLiverpoolSessionIsOpen(Owner, Session))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool submission requires an open H.264 session\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (Owner->Workspace != NULL &&
        (Session != &Owner->Workspace->Session || Upload != &Owner->Workspace->Upload ||
         Session->DpbAllocation != &Owner->Workspace->Dpb ||
         Target != &Owner->Workspace->Target))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD H.264 decode buffers do not belong to the active workspace\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    if (Owner->Workspace != NULL && SliceBytes > Owner->Workspace->MaxSliceBytes)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD H.264 picture exceeds the session's bitstream capacity\n");
        return STATUS_BUFFER_TOO_SMALL;
    }
    if (!Session->HasDecodedPicture)
    {
        const ULONG Prefix = Ps4UvdLiverpoolVclPrefix(Slice, SliceBytes);
        if (Prefix == 0 || (Slice[Prefix] & 0x1F) != 5)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD H.264 session requires an IDR as its first picture\n");
            return STATUS_INVALID_PARAMETER;
        }
    }
    Status = Ps4UvdGetLiverpoolIdleRing(PciVendorId, CpuSignature, Owner, &Wptr);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = Ps4UvdVerifyLiverpoolUpload(Owner, Upload);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = Ps4UvdVerifyLiverpoolVramSurface(Owner, Session->DpbAllocation, &Session->Description.Dpb);
    if (!NT_SUCCESS(Status))
        return Status;

    const PS4_UVD_BUFFER_RANGE Range = {Upload->GpuMcAddr, (SIZE_T)Upload->Size};
    const PS4_UVD_BUFFER_RANGE TargetRange = {Target->GpuMcAddr, (SIZE_T)Target->Size};
    Status = Ps4UvdVerifyLiverpoolVramSurface(Owner, Target, &TargetRange);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Ps4UvdLiverpoolWorkRangeValid(Owner, &Range))
        return STATUS_INVALID_ADDRESS;
    const PS4_UVD_BUFFER_RANGE *Dpb = &Session->Description.Dpb;
    if (Ps4UvdMcRangesOverlap(TargetRange.McAddress, TargetRange.Bytes, Dpb->McAddress, Dpb->Bytes) ||
        Ps4UvdMcRangesOverlap(Range.McAddress, Range.Bytes, Dpb->McAddress, Dpb->Bytes) ||
        Ps4UvdMcRangesOverlap(Range.McAddress, Range.Bytes, TargetRange.McAddress, TargetRange.Bytes))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool decode allocations overlap\n");
        return STATUS_INVALID_ADDRESS;
    }

    if (Readback != NULL)
    {
        const ULONG Width = Readback->Width, Height = Readback->Height;
        const ULONG LumaPitch = Readback->LumaPitch, ChromaPitch = Readback->ChromaPitch;
        if (Readback->Destination == NULL || Width == 0 || Height == 0 ||
            ((Width | Height) & 1) != 0 || Width > Picture->CodedWidth || Height > Picture->CodedHeight)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD NV12 readback has an invalid visible rectangle or buffer\n");
            return STATUS_INVALID_PARAMETER;
        }
        Status = Ps4UvdGetLiverpoolH264Layout(Picture->CodedWidth, Picture->CodedHeight, SliceBytes, &ReadbackLayout);
        if (!NT_SUCCESS(Status))
            return Status;
        if (LumaPitch < Width || ChromaPitch < Width ||
            ((LumaPitch | ChromaPitch | Readback->ChromaOffset) & 1) != 0 ||
            Readback->ChromaOffset < (ULONGLONG)LumaPitch * Height)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD NV12 readback has an invalid pitch or chroma offset\n");
            return STATUS_INVALID_PARAMETER;
        }
        const ULONGLONG ChromaBytes = (ULONGLONG)ChromaPitch * (Height / 2 - 1) + Width;
        if (Readback->ChromaOffset > Readback->DestinationBytes ||
            ChromaBytes > Readback->DestinationBytes - Readback->ChromaOffset)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD NV12 readback destination is too small\n");
            return STATUS_BUFFER_TOO_SMALL;
        }
    }

    Status = Ps4UvdStageLiverpoolH264Decode(&Session->Description, Picture, Slice, SliceBytes,
                                           Upload, &TargetRange, FeedbackNumber, FenceValue, Scratch);
    if (!NT_SUCCESS(Status))
        return Status;
    Owner->ActiveSession = Session;
    Status = Ps4UvdPublishLiverpoolBatch(Owner, &Scratch->Batch, Wptr, &Next);
    if (!NT_SUCCESS(Status))
    {
        if (Owner->DmaState != Ps4UvdDmaDrainRequired)
            Owner->ActiveSession = NULL;
        return Status;
    }

    Header = Upload->CpuVa;
    if (Owner->ProbeSrbmTraffic)
        return Ps4UvdProbeResetDuringWrite(Owner, &Header->Fence, Target, Session->DpbAllocation, Upload);
    if (Owner->ProbeMcTraffic)
        Ps4UvdSampleLiverpoolTraffic(Owner, &Header->Fence);
    Status = Ps4UvdWaitLiverpoolFence(Owner, &Header->Fence, FenceValue, Next);
    if (!NT_SUCCESS(Status))
    {
        if (Owner->DmaState != Ps4UvdDmaDrainRequired)
            Owner->ActiveSession = NULL;
        return Status;
    }

    /* Successful Liverpool 0x01005C2B reports observed for Baseline and Main. */
    const ULONG Bytes = Header->Feedback[0], Number = Header->Feedback[1],
                Result = Header->Feedback[2], Pictures = Header->Feedback[3];
    if (Bytes != sizeof(Header->Feedback) || Number != FeedbackNumber || Result != 0 || Pictures != 1)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD Liverpool decode report %08lx %08lx %08lx %08lx (expected number %lu); drain required\n",
                  Bytes, Number, Result, Pictures, FeedbackNumber);
        Owner->DmaState = Ps4UvdDmaDrainRequired;
        return STATUS_IO_DEVICE_ERROR;
    }
    if (Readback != NULL)
    {
        Ps4Gmc7FlushHdp(Owner->Gmc);
        Ps4UvdCopyLiverpoolNv12(Target, &ReadbackLayout, Readback);
    }
    Session->HasDecodedPicture = TRUE;
    Owner->DmaState = Ps4UvdDmaArmed;
    if (Owner->ActiveSession == Session)
        Owner->ActiveSession = NULL;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4UvdGetWorkspaceTokens(
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _Out_ PS4_UVD_H264_WORKSPACE **Workspace,
    _Out_ ULONG *Fence,
    _Out_opt_ ULONG *Feedback)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || Owner == NULL || Owner->Workspace == NULL ||
        Owner->Workspace->Owner != Owner || Owner->DmaState != Ps4UvdDmaArmed)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD requires the armed owner's H.264 workspace at PASSIVE_LEVEL\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    PS4_UVD_H264_WORKSPACE *Active = Owner->Workspace;
    if (Active->LastFence == ~(ULONG)0 ||
        (Feedback != NULL && Active->LastFeedback == ~(ULONG)0) ||
        !Ps4VideoQueueSubmit(&Owner->Queue, Fence))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD H.264 completion queue is exhausted or quarantined\n");
        return STATUS_INVALID_DEVICE_STATE;
    }

    *Workspace = Active;
    if (Feedback != NULL)
        *Feedback = Active->LastFeedback + 1;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4UvdCommandLiverpoolH264Workspace(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _In_ PS4_UVD_SESSION_OP Operation,
    _Out_ PS4_UVD_SESSION_COMMAND *Scratch)
{
    PS4_UVD_H264_WORKSPACE *Workspace;
    ULONG Fence;
    NTSTATUS Status = Ps4UvdGetWorkspaceTokens(Owner, &Workspace, &Fence, NULL);

    if (Status != STATUS_SUCCESS)
        return Status;
    Status = Ps4UvdSubmitLiverpoolH264Session(PciVendorId, CpuSignature, Owner, Operation, &Workspace->Session,
                                             &Workspace->Upload, Fence, Scratch);
    if (!NT_SUCCESS(Status) && Owner->DmaState == Ps4UvdDmaArmed)
    {
        if (!Ps4VideoQueueCancel(&Owner->Queue, Fence))
            Ps4VideoQueueQuarantine(&Owner->Queue,
                                    PS4_VIDEO_FENCE_STATUS_QUARANTINED);
    }
    else if (!Ps4VideoQueueComplete(&Owner->Queue, Fence, Status))
        Ps4VideoQueueQuarantine(&Owner->Queue, PS4_VIDEO_FENCE_STATUS_QUARANTINED);
    if (Status == STATUS_SUCCESS || Owner->DmaState == Ps4UvdDmaDrainRequired)
        Workspace->LastFence = Fence;
    if (Owner->DmaState == Ps4UvdDmaDrainRequired || Status == STATUS_IO_TIMEOUT)
        Ps4VideoQueueQuarantine(&Owner->Queue, Status);
    return Status;
}

NTSTATUS
Ps4UvdDecodeLiverpoolH264Workspace(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _In_ const PS4_UVD_H264_PICTURE *Picture,
    _In_reads_bytes_(SliceBytes) const UCHAR *Slice,
    _In_ ULONG SliceBytes,
    _In_opt_ const PS4_UVD_NV12_READBACK *Readback,
    _Out_ PS4_UVD_H264_DECODE *Scratch)
{
    PS4_UVD_H264_WORKSPACE *Workspace;
    ULONG Fence, Feedback;
    NTSTATUS Status = Ps4UvdGetWorkspaceTokens(Owner, &Workspace, &Fence, &Feedback);

    if (Status != STATUS_SUCCESS)
        return Status;
    Status = Ps4UvdSubmitLiverpoolH264Decode(PciVendorId, CpuSignature, Owner, &Workspace->Session, Picture,
                                            Slice, SliceBytes, &Workspace->Upload, &Workspace->Target,
                                            Feedback, Fence, Readback, Scratch);
    if (!NT_SUCCESS(Status) && Owner->DmaState == Ps4UvdDmaArmed)
    {
        if (!Ps4VideoQueueCancel(&Owner->Queue, Fence))
            Ps4VideoQueueQuarantine(&Owner->Queue,
                                    PS4_VIDEO_FENCE_STATUS_QUARANTINED);
    }
    else if (!Ps4VideoQueueComplete(&Owner->Queue, Fence, Status))
        Ps4VideoQueueQuarantine(&Owner->Queue, PS4_VIDEO_FENCE_STATUS_QUARANTINED);
    if (Status == STATUS_SUCCESS || Owner->DmaState == Ps4UvdDmaDrainRequired)
    {
        Workspace->LastFence = Fence;
        Workspace->LastFeedback = Feedback;
    }
    if (Owner->DmaState == Ps4UvdDmaDrainRequired || Status == STATUS_IO_TIMEOUT)
        Ps4VideoQueueQuarantine(&Owner->Queue, Status);
    return Status;
}

NTSTATUS
Ps4UvdDecodeLiverpoolH264Packed(
    USHORT PciVendorId,
    ULONG CpuSignature,
    PS4_UVD_BOOT_BUFFERS *Owner,
    const PS4_UVD_H264_FRAME_TRANSFER *Frame,
    const UCHAR *Slice,
    ULONG SliceBytes,
    UCHAR *Destination,
    SIZE_T DestinationBytes,
    PS4_UVD_H264_DECODE *Scratch)
{
    if (!Frame || !Slice || SliceBytes != Frame->Picture.BitstreamBytes || !Destination || !Scratch)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD invalid packed H.264 transfer\n");
        return STATUS_INVALID_PARAMETER;
    }
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Owner || Owner->DmaState != Ps4UvdDmaArmed ||
        !Owner->Workspace || !Ps4UvdLiverpoolSessionIsOpen(Owner, &Owner->Workspace->Session) ||
        Owner->Workspace->Session.Description.Handle != Frame->Session)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD packed transfer requires the matching open workspace\n");
        return STATUS_INVALID_DEVICE_STATE;
    }
    const ULONG Width = Frame->VisibleWidth, Height = Frame->VisibleHeight;
    const ULONG RequiredBytes = Ps4UvdGetPackedNv12Bytes(Width, Height);
    if (!RequiredBytes || Width > Frame->Picture.CodedWidth || Height > Frame->Picture.CodedHeight)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD invalid packed NV12 geometry\n");
        return STATUS_INVALID_PARAMETER;
    }
    if (DestinationBytes < RequiredBytes)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD packed NV12 destination is too small\n");
        return STATUS_BUFFER_TOO_SMALL;
    }

    const PS4_UVD_NV12_READBACK Readback = {
        .Destination = Destination, .DestinationBytes = RequiredBytes,
        .ChromaOffset = (SIZE_T)Width * Height, .Width = Width, .Height = Height,
        .LumaPitch = Width, .ChromaPitch = Width
    };
    return Ps4UvdDecodeLiverpoolH264Workspace(PciVendorId, CpuSignature, Owner, &Frame->Picture,
                                              Slice, SliceBytes, &Readback, Scratch);
}
