/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD CIK sDMA v2.0/v2.4 ring engine, packet submission, and self-test
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4_sdma.h"
#include "ps4_ih.h"
#include "ps4_log.h"
#include "ps4_fw.h"
#include <ps4/ps4gpu_model.h>

#define NDEBUG
#include <debug.h>

/*
 * PS4 AMD Liverpool / Gladius PCI device IDs (CIK / GFX7 / OSS 2.0).
 */
#define PS4_PCI_DEV_LIVERPOOL_0 PS4GPU_PCI_DEVICE_LIVERPOOL_FAT
#define PS4_PCI_DEV_LIVERPOOL_1 PS4GPU_PCI_DEVICE_LIVERPOOL_PLUS
#define PS4_PCI_DEV_LIVERPOOL_2 PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH
#define PS4_PCI_DEV_GLADIUS     PS4GPU_PCI_DEVICE_GLADIUS

/*
 * AMD CIK (OSS 2.0) DWORD register indices -- passed directly to Ps4RegRead32/Write32.
 * Verified against MIT oss_2_0_d.h, oss_2_0_sh_mask.h, bif_4_1_d.h, gfx_7_2_d.h, cikd.h.
 */
#define PS4_SDMA0_REG_OFFSET                        0x0000UL
#define PS4_SDMA1_REG_OFFSET                        0x0200UL

#define PS4_REG_SRBM_GFX_CNTL                       0x0391UL
#define PS4_SRBM_GFX_CNTL_VMID_SHIFT                4UL
#define PS4_SRBM_GFX_CNTL_VMID_MASK                 0x000000F0UL

#define PS4_REG_SRBM_STATUS2                        0x0393UL
#define PS4_SRBM_STATUS2_SDMA0_PENDING_OR_BUSY      0x21UL /* oss_2_0_sh_mask.h: SDMA_RQ_PENDING | SDMA_BUSY */
#define PS4_SRBM_STATUS2_SDMA1_PENDING_OR_BUSY      0x44UL /* SDMA1_RQ_PENDING | SDMA1_BUSY */
#define PS4_REG_SRBM_SOFT_RESET                     0x0398UL
#define PS4_SRBM_SOFT_RESET_SDMA0                   0x00100000UL
#define PS4_SRBM_SOFT_RESET_SDMA1                   0x00000040UL /* oss_2_0_sh_mask.h: SOFT_RESET_SDMA1 */
#define PS4_REG_GB_ADDR_CONFIG                      0x263EUL

#define PS4_REG_SDMA0_UCODE_ADDR                    0x3400UL
#define PS4_REG_SDMA0_UCODE_DATA                    0x3401UL
#define PS4_REG_SDMA0_CNTL                          0x3404UL
#define PS4_SDMA_CNTL_TRAP_ENABLE                   0x00000001UL
#define PS4_SDMA_CNTL_AUTO_CTXSW_ENABLE             0x00040000UL

#define PS4_REG_SDMA0_TILING_CONFIG                 0x3406UL
#define PS4_SDMA_TILING_PIPE_INTERLEAVE_MASK        0x00000070UL

#define PS4_REG_SDMA0_SEM_INCOMPLETE_TIMER_CNTL     0x3408UL
#define PS4_REG_SDMA0_SEM_WAIT_FAIL_TIMER_CNTL      0x3409UL
#define PS4_REG_SDMA0_STATUS_REG                    0x340DUL
#define PS4_SDMA_STATUS_IDLE                        (1UL << 0) /* oss_2_0/2_4_sh_mask.h */
#define PS4_SDMA_STATUS_MC_WR_IDLE                  (1UL << 13)
#define PS4_SDMA_STATUS_MC_RD_IDLE                  (1UL << 19)
#define PS4_SDMA_STATUS_FULL_IDLE                   (PS4_SDMA_STATUS_IDLE | PS4_SDMA_STATUS_MC_WR_IDLE | PS4_SDMA_STATUS_MC_RD_IDLE)

#define PS4_REG_SDMA0_F32_CNTL                      0x3412UL
#define PS4_SDMA_F32_CNTL_HALT                      0x00000001UL

#define PS4_REG_SDMA0_GFX_RB_CNTL                   0x3480UL
#define PS4_SDMA_RB_CNTL_RB_ENABLE                  0x00000001UL
#define PS4_SDMA_RB_CNTL_RB_SIZE_SHIFT              1UL
#define PS4_SDMA_RB_CNTL_RB_SWAP_ENABLE             0x00000200UL
#define PS4_SDMA_RB_CNTL_RPTR_WB_ENABLE             0x00001000UL
#define PS4_SDMA_RB_CNTL_RPTR_WB_SWAP_ENABLE        0x00002000UL
#define PS4_SDMA_RB_CNTL_RB_VMID_SHIFT              24UL

#define PS4_REG_SDMA0_GFX_RB_BASE                   0x3481UL
#define PS4_REG_SDMA0_GFX_RB_BASE_HI                0x3482UL
#define PS4_REG_SDMA0_GFX_RB_RPTR                   0x3483UL
#define PS4_REG_SDMA0_GFX_RB_WPTR                   0x3484UL
#define PS4_REG_SDMA0_GFX_RB_WPTR_POLL_CNTL         0x3485UL
#define PS4_REG_SDMA0_GFX_RB_RPTR_ADDR_HI           0x3488UL
#define PS4_REG_SDMA0_GFX_RB_RPTR_ADDR_LO           0x3489UL
#define PS4_REG_SDMA0_GFX_IB_CNTL                   0x348AUL
#define PS4_SDMA_IB_CNTL_IB_ENABLE                  0x00000001UL
#define PS4_REG_SDMA0_GFX_IB_RPTR                   0x348BUL
#define PS4_REG_SDMA0_GFX_IB_OFFSET                 0x348CUL
#define PS4_REG_SDMA0_GFX_VIRTUAL_ADDR              0x34A7UL
#define PS4_REG_SDMA0_GFX_APE1_CNTL                 0x34A8UL

/*
 * Ring sizing and pointer masks.
 * CIK sDMA RB_SIZE = log2(ring_size_bytes / 4) = log2(16384) = 14.
 * CIK sDMA GFX_RB_RPTR and GFX_RB_WPTR are in BYTES (low 2 bits zero).
 */
#define PS4_SDMA_RB_SIZE_LOG2_DWORDS                14UL
#define PS4_SDMA_RING_BYTES_MASK                    (PS4_SDMA_RING_SIZE_BYTES - 1UL)
#define PS4_SDMA_RING_HW_PTR_MASK                   0x0003FFFCUL
#define PS4_SDMA_RING_BYTE_PTR_MASK                 (PS4_SDMA_RING_BYTES_MASK & ~3UL)
#define PS4_SDMA_RING_SAFETY_MARGIN_DWORDS          16UL
#define PS4_SDMA_INVALID_WB_SLOT                    0xFFFFFFFFUL

C_ASSERT((1UL << PS4_SDMA_RB_SIZE_LOG2_DWORDS) == PS4_SDMA_RING_DWORDS);
C_ASSERT((PS4_SDMA_RING_SIZE_BYTES & (PS4_SDMA_RING_SIZE_BYTES - 1UL)) == 0);

/*
 * CIK sDMA v2.0 packet definitions (MIT cikd.h / cik_sdma.c / iceland_sdma_pkt_open.h).
 */
#define PS4_SDMA_PACKET(Op, SubOp, Extra) \
    (((((ULONG)(Extra)) & 0xFFFFUL) << 16) | \
     ((((ULONG)(SubOp)) & 0xFFUL) << 8) | \
     (((ULONG)(Op)) & 0xFFUL))

#define PS4_SDMA_OPCODE_NOP                         0UL
#define PS4_SDMA_OPCODE_COPY                        1UL
#define PS4_SDMA_COPY_SUBOP_LINEAR                  0UL
#define PS4_SDMA_COPY_SUBOP_LINEAR_SUB_WINDOW       4UL
#define PS4_SDMA_OPCODE_INDIRECT_BUFFER             4UL
#define PS4_SDMA_OPCODE_FENCE                       5UL
#define PS4_SDMA_OPCODE_TRAP                        6UL
#define PS4_SDMA_OPCODE_POLL_REG_MEM                8UL
#define PS4_SDMA_OPCODE_CONSTANT_FILL               11UL
#define PS4_SDMA_OPCODE_SRBM_WRITE                  14UL
#define PS4_SDMA_SRBM_WRITE_ALL_BYTES               0xF000UL

/*
 * POLL_REG_MEM header extra bits (shifted << 16 into DW0[31:16]):
 *   OP[1:0]   = bits [11:10] (0 = wait reg/mem)
 *   FUNC[2:0] = bits [14:12] (5 = >=)
 *   M         = bit  [15]    (1 = memory poll)
 */
#define PS4_SDMA_POLL_REG_MEM_EXTRA_OP(x)           (((ULONG)(x) & 0x3UL) << 10)
#define PS4_SDMA_POLL_REG_MEM_EXTRA_FUNC(x)         (((ULONG)(x) & 0x7UL) << 12)
#define PS4_SDMA_POLL_REG_MEM_EXTRA_M               (1UL << 15)

/*
 * CONSTANT_FILL header bits [31:30] select fill element size via Extra << 14:
 *   0 = 8-bit byte fill (repeats low byte of FillValue32)
 *   2 = 32-bit DWORD fill (repeats full 32-bit FillValue32)
 * On CIK/Liverpool, COUNT is exact byte count (NOT count-1), max 0x1FFFFF.
 */
#define PS4_SDMA_CONST_FILL_EXTRA_SIZE(SizeCode)    (((ULONG)(SizeCode) & 0x3UL) << 14)
#define PS4_SDMA_CONST_FILL_SIZE_BYTE               0UL
#define PS4_SDMA_CONST_FILL_SIZE_DWORD              2UL

/* Packet lengths in DWORDs and CIK/VI hardware transfer limits. */
#define PS4_SDMA_PKT_FENCE_DWORDS                   4UL
#define PS4_SDMA_PKT_TRAP_CIK_DWORDS                1UL
#define PS4_SDMA_PKT_TRAP_VI_DWORDS                 2UL
#define PS4_SDMA_PKT_POLL_REG_MEM_DWORDS            6UL
#define PS4_SDMA_PKT_COPY_LINEAR_DWORDS             7UL
#define PS4_SDMA_PKT_COPY_SUBWIN_DWORDS             13UL
#define PS4_SDMA_PKT_CONST_FILL_DWORDS              5UL
#define PS4_SDMA_PKT_IB_DWORDS                      4UL
#define PS4_SDMA_PKT_SRBM_WRITE_DWORDS              3UL
#define PS4_SDMA_VM_FLUSH_DWORDS                    (2 * PS4_SDMA_PKT_SRBM_WRITE_DWORDS + PS4_SDMA_PKT_POLL_REG_MEM_DWORDS)

#define PS4_SDMA_COPY_MAX_BYTES                     0x001FFFFFUL
#define PS4_SDMA_COPY_CHUNK_BYTES                   0x001FFF00UL
#define PS4_SDMA_FILL_MAX_BYTES                     0x001FFFFFUL
#define PS4_SDMA_FILL_CHUNK_BYTES                   0x001FFF00UL
#define PS4_SDMA_SUBWIN_MAX_ELEMS_CIK               16383UL
#define PS4_SDMA_SUBWIN_MAX_ELEMS_VI                16384UL
#define PS4_SDMA_IB_MAX_DWORDS                      0x000FFFFFUL

/* Timing & self-test constants. */
#define PS4_SDMA_MAX_WAIT_TIMEOUT_MS                5000UL
#define PS4_SDMA_EVENT_WAIT_SLICE_US                2000ULL
#define PS4_SDMA_FENCE_ELEVATED_SPIN_US             2000ULL
#define PS4_SDMA_RING_SPACE_TIMEOUT_MS              200UL
#define PS4_SDMA_NONBLOCK_SPIN_US                   30ULL
#define PS4_SDMA_BLOCKING_SPIN_US                   100ULL
#define PS4_SDMA_SPIN_STEP_US                       5UL
#define PS4_SDMA_MAX_BATCH_FILL_ROWS                2800UL
#define PS4_SDMA_SELFTEST_BYTES                     4096UL
#define PS4_SDMA_SELFTEST_PATTERN                   0xA55A1234UL
#define PS4_SDMA_SELFTEST_POISON                    0xDEADC0DEUL
#define PS4_SDMA_SELFTEST_TIMEOUT_MS                250UL

static __inline ULONG
Ps4SdmaRegOffset(
    _In_ ULONG Instance)
{
    return (Instance == 0UL) ? PS4_SDMA0_REG_OFFSET : PS4_SDMA1_REG_OFFSET;
}

static __inline ULONG
Ps4SdmaReadReg(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG Instance,
    _In_ ULONG RegDword)
{
    return Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, RegDword + Ps4SdmaRegOffset(Instance));
}

static __inline VOID
Ps4SdmaWriteReg(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG Instance,
    _In_ ULONG RegDword,
    _In_ ULONG Value)
{
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, RegDword + Ps4SdmaRegOffset(Instance), Value);
}

static VOID
Ps4SdmaHaltInstance(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG Instance)
{
    ULONG Val;

    /* Disable context switching before stopping the ring. */
    Val = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_CNTL);
    Val &= ~(PS4_SDMA_CNTL_AUTO_CTXSW_ENABLE | PS4_SDMA_CNTL_TRAP_ENABLE);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_CNTL, Val);

    /* Stop GFX ring and IB processing (matches cik_sdma_gfx_stop). */
    Val = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_CNTL);
    Val &= ~PS4_SDMA_RB_CNTL_RB_ENABLE;
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_CNTL, Val);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_IB_CNTL, 0UL);

    /* Halt the F32 microcontroller (matches cik_sdma_enable(false)). */
    Val = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_F32_CNTL);
    Val |= PS4_SDMA_F32_CNTL_HALT;
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_F32_CNTL, Val);
}

static NTSTATUS
Ps4SdmaResetInstance(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG Instance,
    _Out_ const CHAR **OutStage);

static PCWSTR
Ps4SdmaSelectFirmwareName(
    _In_ USHORT PciDeviceId,
    _In_ ULONG Instance)
{
    PS4GPU_CORE_PCI_PROFILE Profile;

    if (!Ps4GpuCoreLookupPciProfile(PS4GPU_PCI_VENDOR_AMD,
                                    PciDeviceId,
                                    &Profile))
        return NULL;

    if (Profile.FirmwareFamily == Ps4GpuCoreFirmwareFamilyGladius)
    {
        return (Instance == 0UL) ? L"gladius_sdma.bin" : L"gladius_sdma1.bin";
    }

    if (Profile.FirmwareFamily == Ps4GpuCoreFirmwareFamilyLiverpool)
        return (Instance == 0UL) ? L"liverpool_sdma.bin" : L"liverpool_sdma1.bin";

    return NULL;
}

static NTSTATUS
Ps4SdmaLoadMicrocode(
    _In_ const PS4_GMC7_STATE *Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng)
{
    ULONG Instance = Eng->Instance;
    PPS4_FW_IMAGE Image = &Eng->Firmware;
    PCWSTR FwName;
    NTSTATUS Status;

    FwName = Ps4SdmaSelectFirmwareName(Gmc->PciDeviceId, Instance);
    if (FwName == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: unsupported PCI device 0x%04x for SDMA firmware selection\n",
                  (unsigned int)Gmc->PciDeviceId);
        return STATUS_NOT_SUPPORTED;
    }
    Status = Ps4FwLoadExpected(FwName, 2, 1, 0x4cUL, Image);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA%lu firmware load '%S' failed (0x%08lX)\n",
                Instance, FwName, (ULONG)Status);
        return Status;
    }

    if (Image->Payload == NULL ||
        Image->PayloadSize == 0UL ||
        (Image->PayloadSize & 3UL) != 0UL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA%lu firmware '%S' invalid payload size %lu\n",
                Instance, FwName, Image->PayloadSize);
        Ps4FwFree(Image);
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    Eng->UcodeVersion = Image->UcodeVersion;
    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: SDMA%lu read '%S' (%lu dwords, ver=0x%lx, feat=%lu)\n",
            Instance, FwName, Image->PayloadSize / (ULONG)sizeof(ULONG),
            Image->UcodeVersion, Image->FeatureVersion);
    return STATUS_SUCCESS;
}

static VOID
Ps4SdmaProgramMicrocode(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ const PS4_SDMA_ENGINE *Eng)
{
    ULONG Instance = Eng->Instance;
    ULONG DwordCount = Eng->Firmware.PayloadSize / sizeof(ULONG);
    const UCHAR *Payload = Eng->Firmware.Payload;

    /* Ensure GFX ring is stopped and F32 MCU is halted prior to ucode upload. */
    Ps4SdmaHaltInstance(Gmc, Instance);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_UCODE_ADDR, 0UL);
    for (ULONG Index = 0UL; Index < DwordCount; Index++)
    {
        ULONG Word = ((ULONG)Payload[0]) |
                     ((ULONG)Payload[1] << 8) |
                     ((ULONG)Payload[2] << 16) |
                     ((ULONG)Payload[3] << 24);
        Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_UCODE_DATA, Word);
        Payload += 4;
    }
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_UCODE_ADDR, 0UL);
}

static VOID
Ps4SdmaCleanupInstance(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng)
{
    if (Gmc != NULL && Gmc->MmioBase != NULL && (Eng->Ready || Eng->RingVa != NULL))
    {
        Ps4SdmaHaltInstance(Gmc, Eng->Instance);
    }

    Eng->Ready = FALSE;

    if (Gmc != NULL)
    {
        if (Eng->RingVa != NULL || Eng->RingAlloc.CpuVa != NULL)
        {
            Ps4Gmc7GttFree(Gmc, &Eng->RingAlloc);
        }
        Eng->RingVa = NULL;

        if (Eng->RptrWbSlot != PS4_SDMA_INVALID_WB_SLOT)
        {
            Ps4Gmc7WbFree(Gmc, Eng->RptrWbSlot);
            Eng->RptrWbSlot = PS4_SDMA_INVALID_WB_SLOT;
        }

        if (Eng->FenceWbSlot != PS4_SDMA_INVALID_WB_SLOT)
        {
            Ps4Gmc7WbFree(Gmc, Eng->FenceWbSlot);
            Eng->FenceWbSlot = PS4_SDMA_INVALID_WB_SLOT;
        }
    }
    else
    {
        Eng->RingVa = NULL;
    }

    Eng->WptrBytes = 0UL;
    Ps4FwFree(&Eng->Firmware);
}

static VOID
Ps4SdmaProgramInstance(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ BOOLEAN EnableTrap)
{
    ULONG Instance = Eng->Instance;
    ULONGLONG RptrGpuAddr;
    ULONGLONG RingMcAddr;
    ULONG GbAddrConfig;
    ULONG RbCntl;
    ULONG SdmaCntl;
    ULONG MeCntl;
    ULONG Vmid;

    /* Halt MCU and stop GFX RB/IB before programming ring registers. */
    Ps4SdmaHaltInstance(Gmc, Instance);

    /* Enable SDMA context switching; TRAP is polled until IH is configured. */
    SdmaCntl = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_CNTL);
    SdmaCntl |= PS4_SDMA_CNTL_AUTO_CTXSW_ENABLE;
    if (EnableTrap)
        SdmaCntl |= PS4_SDMA_CNTL_TRAP_ENABLE;
    else
        SdmaCntl &= ~PS4_SDMA_CNTL_TRAP_ENABLE;
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_CNTL, SdmaCntl);

    /* Clear per-VMID GFX virtual address / aperture registers (matches cik_sdma_gfx_resume). */
    for (Vmid = 0UL; Vmid < PS4_GMC7_MAX_VMIDS; Vmid++)
    {
        Ps4RegWrite32(Gmc->MmioBase,
                      Gmc->MmioLength,
                      PS4_REG_SRBM_GFX_CNTL,
                      (Vmid << PS4_SRBM_GFX_CNTL_VMID_SHIFT) & PS4_SRBM_GFX_CNTL_VMID_MASK);
        Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_VIRTUAL_ADDR, 0UL);
        Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_APE1_CNTL, 0UL);
    }
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, PS4_REG_SRBM_GFX_CNTL, 0UL);

    /* Program tiling pipe interleave from GB_ADDR_CONFIG and disable semaphore timers. */
    GbAddrConfig = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_REG_GB_ADDR_CONFIG);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_TILING_CONFIG,
                    GbAddrConfig & PS4_SDMA_TILING_PIPE_INTERLEAVE_MASK);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_SEM_INCOMPLETE_TIMER_CNTL, 0UL);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_SEM_WAIT_FAIL_TIMER_CNTL, 0UL);

    /* Ensure memory WPTR polling is disabled (commit is via MMIO GFX_RB_WPTR). */
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_WPTR_POLL_CNTL, 0UL);

    /*
     * Configure RB_SIZE = log2(64 KiB / 4) = 14, little-endian (swap bits 0),
     * RB_VMID = 0 (kernel GART). Keep RB_ENABLE = 0 while resetting pointers.
     */
    RbCntl = (PS4_SDMA_RB_SIZE_LOG2_DWORDS << PS4_SDMA_RB_CNTL_RB_SIZE_SHIFT);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_CNTL, RbCntl);

    /* Zero ring and IB pointers. */
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_RPTR, 0UL);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_WPTR, 0UL);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_IB_RPTR, 0UL);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_IB_OFFSET, 0UL);

    /* Program RPTR writeback GPU address (4-byte aligned) and enable writeback. */
    RptrGpuAddr = Ps4Gmc7WbGpuAddr(Gmc, Eng->RptrWbSlot);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_RPTR_ADDR_HI,
                    (ULONG)(RptrGpuAddr >> 32));
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_RPTR_ADDR_LO,
                    (ULONG)(RptrGpuAddr & 0xFFFFFFFCULL));
    RbCntl |= PS4_SDMA_RB_CNTL_RPTR_WB_ENABLE;

    /* Program ring base address (256-byte shifted per CIK GFX_RB_BASE encoding). */
    RingMcAddr = Eng->RingAlloc.GpuMcAddr;
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_BASE,
                    (ULONG)(RingMcAddr >> 8));
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_BASE_HI,
                    (ULONG)(RingMcAddr >> 40));

    /*
     * CIK OSS 2.0 has no GFX ring doorbell register (doorbells exist only for
     * RLC compute queues); GFX submissions commit directly via GFX_RB_WPTR.
     */
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_WPTR, 0UL);

    /* Enable GFX ring buffer and indirect buffers. */
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_CNTL,
                    RbCntl | PS4_SDMA_RB_CNTL_RB_ENABLE);
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_GFX_IB_CNTL,
                    PS4_SDMA_IB_CNTL_IB_ENABLE);

    /* Unhalt the F32 microcontroller so the engine starts fetching commands. */
    MeCntl = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_F32_CNTL);
    MeCntl &= ~PS4_SDMA_F32_CNTL_HALT;
    Ps4SdmaWriteReg(Gmc, Instance, PS4_REG_SDMA0_F32_CNTL, MeCntl);

    Eng->WptrBytes = 0UL;
}

static NTSTATUS
Ps4SdmaStartInstance(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ ULONG Instance)
{
    NTSTATUS Status;
    const CHAR *ResetStage;

    /* Load microcode first so optional SDMA1 avoids GTT/WB churn if missing. */
    Status = Ps4SdmaLoadMicrocode(Gmc, Eng);
    if (!NT_SUCCESS(Status))
        return Status;

    /*
     * A warm restart leaves the F32 controller halted but retains its private
     * state. Clear that state before uploading firmware and programming a new
     * ring; halting the old ring alone is not equivalent to a full SDMA reset.
     */
    Status = Ps4SdmaResetInstance(Gmc, Instance, &ResetStage);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: SDMA%lu startup reset unconfirmed: %s (0x%08lx)\n",
                  Instance, ResetStage, (ULONG)Status);
        goto Fail;
    }

    Ps4SdmaProgramMicrocode(Gmc, Eng);

    Status = Ps4Gmc7GttAlloc(Gmc, PS4_SDMA_RING_SIZE_BYTES, TRUE, &Eng->RingAlloc);
    if (!NT_SUCCESS(Status) || Eng->RingAlloc.CpuVa == NULL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA%lu GTT ring alloc failed (0x%08lX)\n", Instance, (ULONG)Status);
        if (NT_SUCCESS(Status))
            Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }
    Eng->RingVa = (PULONG)Eng->RingAlloc.CpuVa;

    Status = Ps4Gmc7WbAlloc(Gmc, &Eng->RptrWbSlot);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA%lu RPTR WB slot alloc failed (0x%08lX)\n", Instance, (ULONG)Status);
        goto Fail;
    }
    Status = Ps4Gmc7WbAlloc(Gmc, &Eng->FenceWbSlot);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA%lu fence WB slot alloc failed (0x%08lX)\n", Instance, (ULONG)Status);
        goto Fail;
    }

    Ps4Gmc7WbWrite32(Gmc, Eng->RptrWbSlot, 0UL);
    Ps4Gmc7WbWrite32(Gmc, Eng->FenceWbSlot, 0UL);
    KeMemoryBarrier();
    Ps4SdmaProgramInstance(Gmc, Eng, FALSE);
    Eng->Ready = TRUE;

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: SDMA%lu ready (ring MC=0x%I64x, rptrWB=0x%I64x, fenceWB=0x%I64x, ucode=0x%lx)\n",
            Instance,
            Eng->RingAlloc.GpuMcAddr,
            Ps4Gmc7WbGpuAddr(Gmc, Eng->RptrWbSlot),
            Ps4Gmc7WbGpuAddr(Gmc, Eng->FenceWbSlot),
            Eng->UcodeVersion);

    return STATUS_SUCCESS;

Fail:
    Ps4SdmaCleanupInstance(Gmc, Eng);
    return Status;
}

static ULONGLONG
Ps4SdmaElapsedUs(
    _In_ LARGE_INTEGER StartTicks,
    _In_ LARGE_INTEGER PerfFreq)
{
    LARGE_INTEGER Now;
    LONGLONG Delta;

    if (PerfFreq.QuadPart <= 0)
    {
        return 0ULL;
    }

    Now = KeQueryPerformanceCounter(NULL);
    Delta = Now.QuadPart - StartTicks.QuadPart;
    if (Delta <= 0)
    {
        return 0ULL;
    }

    return ((ULONGLONG)Delta * 1000000ULL) / (ULONGLONG)PerfFreq.QuadPart;
}

static ULONG
Ps4SdmaRingFreeDwords(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ const PS4_SDMA_ENGINE *Eng)
{
    ULONG RptrBytes;
    ULONG UsedBytes;
    ULONG FreeBytes;

    /*
     * Always read the authoritative hardware MMIO GFX_RB_RPTR register rather
     * than writeback RAM; a stale writeback RPTR can alias WptrBytes after a
     * ring wraparound and under-report UsedBytes, risking ring overwrite.
     */
    RptrBytes = Ps4SdmaReadReg(Gmc, Eng->Instance, PS4_REG_SDMA0_GFX_RB_RPTR);
    RptrBytes &= PS4_SDMA_RING_BYTE_PTR_MASK;
    UsedBytes = (Eng->WptrBytes - RptrBytes) & PS4_SDMA_RING_BYTES_MASK;
    FreeBytes = PS4_SDMA_RING_SIZE_BYTES - UsedBytes;
    return FreeBytes >> 2;
}

static VOID
Ps4SdmaCommitRingLocked(
    _In_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng)
{
    Eng->PreviousSubmittedFence = Eng->LastSubmittedFence;
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gmc);
    InterlockedExchange64((volatile LONG64 *)&Eng->LastSubmittedFence,
                          (LONG64)Eng->NextFence);
    Ps4SdmaWriteReg(Gmc,
                    Eng->Instance,
                    PS4_REG_SDMA0_GFX_RB_WPTR,
                    Eng->WptrBytes & PS4_SDMA_RING_HW_PTR_MASK);
}

static NTSTATUS
Ps4SdmaRingReserveLocked(
    _In_ PPS4_GMC7_STATE Gmc,
    _In_ const PS4_SDMA_ENGINE *Eng,
    _In_ ULONG NumDwords,
    _In_ BOOLEAN NonBlocking)
{
    ULONG RequiredDwords = NumDwords + PS4_SDMA_RING_SAFETY_MARGIN_DWORDS;
    ULONG FreeDwords;
    LARGE_INTEGER PerfFreq;
    LARGE_INTEGER StartTicks;
    ULONGLONG MaxSpinUs = NonBlocking ? PS4_SDMA_NONBLOCK_SPIN_US : PS4_SDMA_BLOCKING_SPIN_US;

    if (RequiredDwords >= PS4_SDMA_RING_DWORDS)
    {
        return STATUS_INVALID_PARAMETER;
    }

    FreeDwords = Ps4SdmaRingFreeDwords(Gmc, Eng);
    if (FreeDwords >= RequiredDwords)
    {
        return STATUS_SUCCESS;
    }

    /*
     * Never commit partial packets mid-batch (so caller rollback via SavedWptrBytes
     * remains atomic) and never spin for milliseconds while holding RingLock.
     */
    StartTicks = KeQueryPerformanceCounter(&PerfFreq);
    for (;;)
    {
        FreeDwords = Ps4SdmaRingFreeDwords(Gmc, Eng);
        if (FreeDwords >= RequiredDwords)
        {
            return STATUS_SUCCESS;
        }

        if (Ps4SdmaElapsedUs(StartTicks, PerfFreq) >= MaxSpinUs)
        {
            return STATUS_DEVICE_BUSY;
        }

        KeStallExecutionProcessor(PS4_SDMA_SPIN_STEP_US);
    }
}

static NTSTATUS
Ps4SdmaWaitForRingSpaceUnlocked(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ const PS4_SDMA_ENGINE *Eng,
    _In_ LARGE_INTEGER StartTicks,
    _In_ LARGE_INTEGER PerfFreq)
{
    ULONGLONG ElapsedUs;
    ULONGLONG TimeoutUs = (ULONGLONG)PS4_SDMA_RING_SPACE_TIMEOUT_MS * 1000ULL;

    if (!Sdma->Initialized || !Eng->Ready)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    ElapsedUs = Ps4SdmaElapsedUs(StartTicks, PerfFreq);

    if (ElapsedUs >= TimeoutUs)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA%lu ring full timeout (wptr=0x%lx, rptr_mmio=0x%lx, status=0x%08lx)\n",
                  Eng->Instance,
                  Eng->WptrBytes,
                  Ps4SdmaReadReg(Sdma->Gmc, Eng->Instance, PS4_REG_SDMA0_GFX_RB_RPTR),
                  Ps4SdmaReadReg(Sdma->Gmc, Eng->Instance, PS4_REG_SDMA0_STATUS_REG));
        return STATUS_IO_TIMEOUT;
    }

    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
    {
        LARGE_INTEGER Delay;

        if (Ps4IhHasDeliveredIrqs(Sdma->Ih))
        {
            Delay.QuadPart = -10000LL; /* 1 ms */
            (VOID)KeResetEvent(&Sdma->Ih->SdmaEvent);
            (VOID)KeWaitForSingleObject(&Sdma->Ih->SdmaEvent,
                                        Executive,
                                        KernelMode,
                                        FALSE,
                                        &Delay);
        }
        else
        {
            Delay.QuadPart = -10000LL; /* 1 ms */
            (VOID)KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        }
        return STATUS_SUCCESS;
    }

    return STATUS_DEVICE_BUSY;
}

static __inline VOID
Ps4SdmaRingWrite32Locked(
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ ULONG Value)
{
    ULONG DwordIdx = (Eng->WptrBytes >> 2) & PS4_SDMA_RING_MASK;

    Eng->RingVa[DwordIdx] = Value;
    Eng->WptrBytes = (Eng->WptrBytes + sizeof(ULONG)) & PS4_SDMA_RING_BYTES_MASK;
}

static NTSTATUS
Ps4SdmaEmitPollMemGeLocked(
    _In_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ ULONGLONG MemGpuAddr,
    _In_ ULONG RefSeq,
    _In_ BOOLEAN NonBlocking)
{
    NTSTATUS Status;
    ULONG Header;

    Status = Ps4SdmaRingReserveLocked(Gmc, Eng, PS4_SDMA_PKT_POLL_REG_MEM_DWORDS, NonBlocking);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Header = PS4_SDMA_PACKET(PS4_SDMA_OPCODE_POLL_REG_MEM,
                             0UL,
                             PS4_SDMA_POLL_REG_MEM_EXTRA_OP(0UL) |
                             PS4_SDMA_POLL_REG_MEM_EXTRA_FUNC(5UL) |
                             PS4_SDMA_POLL_REG_MEM_EXTRA_M);

    /* CIK/VI SDMA_OPCODE_POLL_REG_MEM (6 DWORDs): wait until *(u32 *)MemGpuAddr >= RefSeq. */
    Ps4SdmaRingWrite32Locked(Eng, Header);
    Ps4SdmaRingWrite32Locked(Eng, (ULONG)(MemGpuAddr & 0xFFFFFFFCULL));
    Ps4SdmaRingWrite32Locked(Eng, (ULONG)(MemGpuAddr >> 32));
    Ps4SdmaRingWrite32Locked(Eng, RefSeq);
    Ps4SdmaRingWrite32Locked(Eng, 0xFFFFFFFFUL);
    Ps4SdmaRingWrite32Locked(Eng, (0xFFFUL << 16) | 4UL);

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4SdmaEmitFenceLocked(
    _In_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ BOOLEAN EmitTrap,
    _In_ BOOLEAN NonBlocking,
    _Out_ PULONGLONG OutFence)
{
    NTSTATUS Status;
    ULONGLONG FenceVal;
    ULONGLONG FenceGpuAddr;
    BOOLEAN IsGladius = (Gmc->PciDeviceId == PS4_PCI_DEV_GLADIUS);
    ULONG TrapDwords = EmitTrap ? (IsGladius ? PS4_SDMA_PKT_TRAP_VI_DWORDS : PS4_SDMA_PKT_TRAP_CIK_DWORDS) : 0UL;

    Status = Ps4SdmaRingReserveLocked(Gmc, Eng, PS4_SDMA_PKT_FENCE_DWORDS + TrapDwords, NonBlocking);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    FenceVal = ++Eng->NextFence;
    FenceGpuAddr = Ps4Gmc7WbGpuAddr(Gmc, Eng->FenceWbSlot);

    /* CIK SDMA_OPCODE_FENCE (4 DWORDs) writes 32-bit sequence to WB RAM. */
    Ps4SdmaRingWrite32Locked(Eng, PS4_SDMA_PACKET(PS4_SDMA_OPCODE_FENCE, 0UL, 0UL));
    Ps4SdmaRingWrite32Locked(Eng, (ULONG)(FenceGpuAddr & 0xFFFFFFFFULL));
    Ps4SdmaRingWrite32Locked(Eng, (ULONG)(FenceGpuAddr >> 32));
    Ps4SdmaRingWrite32Locked(Eng, (ULONG)(FenceVal & 0xFFFFFFFFULL));

    if (EmitTrap)
    {
        /*
         * Emit SDMA_OPCODE_TRAP after fence writeback so IH signals SdmaEvent:
         * CIK SDMA v2.0 (Liverpool) uses 1 DWORD; VI SDMA v2.4+ (Gladius) uses 2 DWORDs.
         */
        Ps4SdmaRingWrite32Locked(Eng, PS4_SDMA_PACKET(PS4_SDMA_OPCODE_TRAP, 0UL, 0UL));
        if (IsGladius)
        {
            Ps4SdmaRingWrite32Locked(Eng, 0UL);
        }
    }

    *OutFence = FenceVal;
    return STATUS_SUCCESS;
}

static VOID
Ps4SdmaBuildCopyLinear(
    _Out_writes_(PS4_SDMA_PKT_COPY_LINEAR_DWORDS) PULONG Packet,
    _In_ ULONGLONG Dst,
    _In_ ULONGLONG Src,
    _In_ ULONG Bytes)
{
    /* CIK COPY / LINEAR uses the exact byte count. */
    Packet[0] = PS4_SDMA_PACKET(PS4_SDMA_OPCODE_COPY, PS4_SDMA_COPY_SUBOP_LINEAR, 0UL);
    Packet[1] = Bytes;
    Packet[2] = 0; /* no endian swap */
    Packet[3] = (ULONG)Src;
    Packet[4] = (ULONG)(Src >> 32);
    Packet[5] = (ULONG)Dst;
    Packet[6] = (ULONG)(Dst >> 32);
}

static NTSTATUS
Ps4SdmaEmitCopyLinearLocked(
    _In_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONGLONG ByteCount,
    _In_ BOOLEAN NonBlocking)
{
    ULONGLONG Remaining = ByteCount;
    ULONGLONG Src = SrcMcAddr;
    ULONGLONG Dst = DstMcAddr;

    while (Remaining > 0ULL)
    {
        ULONG Packet[PS4_SDMA_PKT_COPY_LINEAR_DWORDS];
        ULONG Chunk;
        NTSTATUS Status;

        if (Remaining > (ULONGLONG)PS4_SDMA_COPY_MAX_BYTES)
        {
            Chunk = PS4_SDMA_COPY_CHUNK_BYTES;
        }
        else
        {
            Chunk = (ULONG)Remaining;
        }

        Status = Ps4SdmaRingReserveLocked(Gmc, Eng, PS4_SDMA_PKT_COPY_LINEAR_DWORDS, NonBlocking);
        if (!NT_SUCCESS(Status))
        {
            return Status;
        }

        Ps4SdmaBuildCopyLinear(Packet, Dst, Src, Chunk);
        for (ULONG Index = 0; Index < RTL_NUMBER_OF(Packet); ++Index)
            Ps4SdmaRingWrite32Locked(Eng, Packet[Index]);

        Src += Chunk;
        Dst += Chunk;
        Remaining -= Chunk;
    }

    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4SdmaBppToLog2(
    _In_ ULONG BytesPerPixel,
    _Out_ PULONG OutLog2)
{
    switch (BytesPerPixel)
    {
        case 1UL:  *OutLog2 = 0UL; return TRUE;
        case 2UL:  *OutLog2 = 1UL; return TRUE;
        case 4UL:  *OutLog2 = 2UL; return TRUE;
        case 8UL:  *OutLog2 = 3UL; return TRUE;
        case 16UL: *OutLog2 = 4UL; return TRUE;
        default:   return FALSE;
    }
}

static BOOLEAN
Ps4SdmaIsUniformBytePattern(
    _In_ ULONG Value32)
{
    ULONG Byte0 = Value32 & 0xFFUL;
    ULONG Replicated = Byte0 | (Byte0 << 8) | (Byte0 << 16) | (Byte0 << 24);
    return (Value32 == Replicated);
}

static NTSTATUS
Ps4SdmaEmitCopy2DLocked(
    _In_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG BytesPerPixel,
    _In_ BOOLEAN NonBlocking)
{
    ULONG ElemLog2 = 0UL;
    ULONG SrcPitchElems = 0UL;
    ULONG DstPitchElems = 0UL;
    BOOLEAN UseSubWindow = FALSE;
    BOOLEAN IsGladius = (Gmc->PciDeviceId == PS4_PCI_DEV_GLADIUS);
    ULONG MaxSubWinElems = IsGladius ? PS4_SDMA_SUBWIN_MAX_ELEMS_VI : PS4_SDMA_SUBWIN_MAX_ELEMS_CIK;
    NTSTATUS Status;

    if (BytesPerPixel == 0UL || SrcPitchBytes == 0UL || DstPitchBytes == 0UL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (WidthPixels == 0UL || HeightPixels == 0UL)
    {
        return STATUS_SUCCESS;
    }

    if (Ps4SdmaBppToLog2(BytesPerPixel, &ElemLog2) &&
        (SrcMcAddr % BytesPerPixel) == 0ULL &&
        (DstMcAddr % BytesPerPixel) == 0ULL &&
        (SrcPitchBytes % BytesPerPixel) == 0UL &&
        (DstPitchBytes % BytesPerPixel) == 0UL)
    {
        SrcPitchElems = SrcPitchBytes / BytesPerPixel;
        DstPitchElems = DstPitchBytes / BytesPerPixel;

        if (SrcPitchElems >= 1UL && SrcPitchElems <= MaxSubWinElems &&
            DstPitchElems >= 1UL && DstPitchElems <= MaxSubWinElems &&
            WidthPixels <= MaxSubWinElems &&
            HeightPixels <= MaxSubWinElems &&
            SrcX < MaxSubWinElems &&
            SrcY < MaxSubWinElems &&
            DstX < MaxSubWinElems &&
            DstY < MaxSubWinElems &&
            ((ULONGLONG)SrcX + (ULONGLONG)WidthPixels) <= (ULONGLONG)SrcPitchElems &&
            ((ULONGLONG)DstX + (ULONGLONG)WidthPixels) <= (ULONGLONG)DstPitchElems &&
            ((ULONGLONG)SrcY + (ULONGLONG)HeightPixels) <= (ULONGLONG)MaxSubWinElems &&
            ((ULONGLONG)DstY + (ULONGLONG)HeightPixels) <= (ULONGLONG)MaxSubWinElems)
        {
            UseSubWindow = TRUE;
        }
    }

    if (UseSubWindow)
    {
        ULONG Header;
        ULONG Dw11;
        ULONG Dw12;

        Status = Ps4SdmaRingReserveLocked(Gmc, Eng, PS4_SDMA_PKT_COPY_SUBWIN_DWORDS, NonBlocking);
        if (!NT_SUCCESS(Status))
        {
            return Status;
        }

        Header = PS4_SDMA_PACKET(PS4_SDMA_OPCODE_COPY,
                                 PS4_SDMA_COPY_SUBOP_LINEAR_SUB_WINDOW,
                                 0UL) |
                 ((ElemLog2 & 0x7UL) << 29);

        if (IsGladius)
        {
            Dw11 = ((WidthPixels - 1UL) & 0x3FFFUL) |
                   (((HeightPixels - 1UL) & 0x3FFFUL) << 16);
            Dw12 = 0UL;
        }
        else
        {
            Dw11 = (WidthPixels & 0x3FFFUL) |
                   ((HeightPixels & 0x3FFFUL) << 16);
            Dw12 = 1UL;
        }

        Ps4SdmaRingWrite32Locked(Eng, Header);
        Ps4SdmaRingWrite32Locked(Eng, (ULONG)(SrcMcAddr & 0xFFFFFFFFULL));
        Ps4SdmaRingWrite32Locked(Eng, (ULONG)(SrcMcAddr >> 32));
        Ps4SdmaRingWrite32Locked(Eng, (SrcX & 0x3FFFUL) | ((SrcY & 0x3FFFUL) << 16));
        Ps4SdmaRingWrite32Locked(Eng, ((SrcPitchElems - 1UL) & 0x3FFFUL) << 16);
        Ps4SdmaRingWrite32Locked(Eng, 0UL);
        Ps4SdmaRingWrite32Locked(Eng, (ULONG)(DstMcAddr & 0xFFFFFFFFULL));
        Ps4SdmaRingWrite32Locked(Eng, (ULONG)(DstMcAddr >> 32));
        Ps4SdmaRingWrite32Locked(Eng, (DstX & 0x3FFFUL) | ((DstY & 0x3FFFUL) << 16));
        Ps4SdmaRingWrite32Locked(Eng, ((DstPitchElems - 1UL) & 0x3FFFUL) << 16);
        Ps4SdmaRingWrite32Locked(Eng, 0UL);
        Ps4SdmaRingWrite32Locked(Eng, Dw11);
        Ps4SdmaRingWrite32Locked(Eng, Dw12);
        return STATUS_SUCCESS;
    }

    {
        ULONGLONG RowBytes = (ULONGLONG)WidthPixels * (ULONGLONG)BytesPerPixel;
        ULONGLONG SrcRowAddr = SrcMcAddr +
                               ((ULONGLONG)SrcY * (ULONGLONG)SrcPitchBytes) +
                               ((ULONGLONG)SrcX * (ULONGLONG)BytesPerPixel);
        ULONGLONG DstRowAddr = DstMcAddr +
                               ((ULONGLONG)DstY * (ULONGLONG)DstPitchBytes) +
                               ((ULONGLONG)DstX * (ULONGLONG)BytesPerPixel);
        ULONG Row;

        for (Row = 0UL; Row < HeightPixels; Row++)
        {
            Status = Ps4SdmaEmitCopyLinearLocked(Gmc,
                                                 Eng,
                                                 DstRowAddr,
                                                 SrcRowAddr,
                                                 RowBytes,
                                                 NonBlocking);
            if (!NT_SUCCESS(Status))
            {
                return Status;
            }
            SrcRowAddr += SrcPitchBytes;
            DstRowAddr += DstPitchBytes;
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4SdmaEmitFillLinearLocked(
    _In_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG FillValue32,
    _In_ ULONGLONG ByteCount,
    _In_ BOOLEAN NonBlocking)
{
    ULONG ExtraSize;
    ULONGLONG Remaining;
    ULONGLONG Dst;
    NTSTATUS Status;

    if (ByteCount == 0ULL)
    {
        return STATUS_SUCCESS;
    }

    if ((DstMcAddr & 3ULL) == 0ULL && (ByteCount & 3ULL) == 0ULL)
    {
        ExtraSize = PS4_SDMA_CONST_FILL_EXTRA_SIZE(PS4_SDMA_CONST_FILL_SIZE_DWORD);
    }
    else if (Ps4SdmaIsUniformBytePattern(FillValue32))
    {
        ExtraSize = PS4_SDMA_CONST_FILL_EXTRA_SIZE(PS4_SDMA_CONST_FILL_SIZE_BYTE);
    }
    else
    {
        return STATUS_INVALID_PARAMETER;
    }

    Remaining = ByteCount;
    Dst = DstMcAddr;
    while (Remaining > 0ULL)
    {
        ULONG Chunk;

        if (Remaining > (ULONGLONG)PS4_SDMA_FILL_MAX_BYTES)
        {
            Chunk = PS4_SDMA_FILL_CHUNK_BYTES;
        }
        else
        {
            Chunk = (ULONG)Remaining;
        }

        Status = Ps4SdmaRingReserveLocked(Gmc, Eng, PS4_SDMA_PKT_CONST_FILL_DWORDS, NonBlocking);
        if (!NT_SUCCESS(Status))
        {
            return Status;
        }

        Ps4SdmaRingWrite32Locked(Eng, PS4_SDMA_PACKET(PS4_SDMA_OPCODE_CONSTANT_FILL, 0UL, ExtraSize));
        Ps4SdmaRingWrite32Locked(Eng, (ULONG)(Dst & 0xFFFFFFFFULL));
        Ps4SdmaRingWrite32Locked(Eng, (ULONG)(Dst >> 32));
        Ps4SdmaRingWrite32Locked(Eng, FillValue32);
        Ps4SdmaRingWrite32Locked(Eng, Chunk);

        Dst += Chunk;
        Remaining -= Chunk;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4SdmaEmitFill2DLocked(
    _In_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG FillValue32,
    _In_ BOOLEAN NonBlocking)
{
    ULONGLONG RowBytes;
    ULONGLONG BaseAddr;
    ULONG Row;
    NTSTATUS Status;

    if (DstPitchBytes == 0UL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (WidthPixels == 0UL || HeightPixels == 0UL)
    {
        return STATUS_SUCCESS;
    }

    RowBytes = (ULONGLONG)WidthPixels * 4ULL;
    BaseAddr = DstMcAddr +
               ((ULONGLONG)DstY * (ULONGLONG)DstPitchBytes) +
               ((ULONGLONG)DstX * 4ULL);

    /* Full-width contiguous rectangle collapses into one linear CONSTANT_FILL. */
    if (DstX == 0UL && RowBytes == (ULONGLONG)DstPitchBytes)
    {
        return Ps4SdmaEmitFillLinearLocked(Gmc,
                                           Eng,
                                           BaseAddr,
                                           FillValue32,
                                           (ULONGLONG)HeightPixels * (ULONGLONG)DstPitchBytes,
                                           NonBlocking);
    }

    if (HeightPixels > PS4_SDMA_MAX_BATCH_FILL_ROWS)
    {
        return STATUS_BUFFER_TOO_SMALL;
    }

    for (Row = 0UL; Row < HeightPixels; Row++)
    {
        Status = Ps4SdmaEmitFillLinearLocked(Gmc,
                                             Eng,
                                             BaseAddr,
                                             FillValue32,
                                             RowBytes,
                                             NonBlocking);
        if (!NT_SUCCESS(Status))
        {
            return Status;
        }
        BaseAddr += DstPitchBytes;
    }

    return STATUS_SUCCESS;
}

static ULONGLONG
Ps4SdmaUpdateCompletedFence(
    _In_ const PS4_GMC7_STATE *Gmc,
    _Inout_ PPS4_SDMA_ENGINE Eng)
{
    if (Gmc->WbVa == NULL || Eng->FenceWbSlot >= PS4_GMC7_WB_SLOTS)
        return (ULONGLONG)InterlockedCompareExchange64((volatile LONG64 *)&Eng->CompletedFence, 0, 0);

    for (;;)
    {
        LONGLONG PrevSigned = InterlockedCompareExchange64(
            (volatile LONG64 *)&Eng->CompletedFence, 0LL, 0LL);
        ULONGLONG Prev = (ULONGLONG)PrevSigned;
        ULONGLONG LastSubmitted = (ULONGLONG)InterlockedCompareExchange64(
            (volatile LONG64 *)&Eng->LastSubmittedFence, 0LL, 0LL);
        ULONG HwSeq = Ps4Gmc7WbRead32(Gmc, Eng->FenceWbSlot);
        ULONG Delta = HwSeq - (ULONG)(Prev & 0xFFFFFFFFULL);
        ULONGLONG Next;

        if (Delta == 0UL || (LONG)Delta < 0 ||
            Prev > LastSubmitted || Delta > LastSubmitted - Prev)
        {
            return Prev;
        }

        Next = Prev + (ULONGLONG)Delta;
        /* Rearming preserves sequence numbers but does not retire cancelled work. */
        if (Next <= (ULONGLONG)InterlockedCompareExchange64(
                        (volatile LONG64 *)&Eng->CancelledThroughFence, 0LL, 0LL))
            return Prev;

        if (InterlockedCompareExchange64(
                (volatile LONG64 *)&Eng->CompletedFence,
                (LONG64)Next,
                PrevSigned) == PrevSigned)
        {
            return Next;
        }
    }
}

NTSTATUS
Ps4SdmaInit(
    _Out_ PPS4_SDMA_STATE Sdma,
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    NTSTATUS Status;
    NTSTATUS Sdma1Status;

    if (Sdma == NULL || Gmc == NULL || !Gmc->Initialized || !Gmc->GartReady || Gmc->MmioBase == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Sdma, sizeof(*Sdma));
    Sdma->Gmc = Gmc;
    KeInitializeMutex(&Sdma->SelfTestLock, 0);
    Sdma->SelfTestStatus = STATUS_UNSUCCESSFUL;
    Sdma->Engine[0].Instance = 0UL;
    Sdma->Engine[0].RptrWbSlot = PS4_SDMA_INVALID_WB_SLOT;
    Sdma->Engine[0].FenceWbSlot = PS4_SDMA_INVALID_WB_SLOT;
    KeInitializeSpinLock(&Sdma->Engine[0].RingLock);
    Sdma->Engine[1].Instance = 1UL;
    Sdma->Engine[1].RptrWbSlot = PS4_SDMA_INVALID_WB_SLOT;
    Sdma->Engine[1].FenceWbSlot = PS4_SDMA_INVALID_WB_SLOT;
    KeInitializeSpinLock(&Sdma->Engine[1].RingLock);

    /* SDMA0 is mandatory. */
    Status = Ps4SdmaStartInstance(Gmc, &Sdma->Engine[0], 0UL);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA0 initialization failed (0x%08lX)\n", (ULONG)Status);
        Ps4SdmaShutdown(Sdma);
        return Status;
    }

    /* SDMA1 is best-effort; keep SDMA0 operational if SDMA1 firmware/init fails. */
    Sdma1Status = Ps4SdmaStartInstance(Gmc, &Sdma->Engine[1], 1UL);
    if (!NT_SUCCESS(Sdma1Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA1 optional bring-up skipped/failed (0x%08lX); continuing with SDMA0\n",
                (ULONG)Sdma1Status);
        Ps4SdmaCleanupInstance(Gmc, &Sdma->Engine[1]);
    }

    Sdma->Initialized = TRUE;

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: sDMA initialized (dev=0x%04x, SDMA0=ready[0x%lx], SDMA1=%s[0x%lx])\n",
            Gmc->PciDeviceId,
            Sdma->Engine[0].UcodeVersion,
            Sdma->Engine[1].Ready ? "ready" : "disabled",
            Sdma->Engine[1].UcodeVersion);

    return STATUS_SUCCESS;
}

VOID
Ps4SdmaShutdown(
    _Inout_ PPS4_SDMA_STATE Sdma)
{
    ULONG Index;

    if (Sdma == NULL)
    {
        return;
    }

    /*
     * Fence out concurrent producers holding RingLock before halting hardware
     * or freeing ring/writeback allocations. Clearing Ready/Initialized inside
     * RingLock ensures any in-flight ring writes finish first and any subsequent
     * producer immediately observes shutdown and aborts.
     */
    for (Index = 0UL; Index < 2UL; Index++)
    {
        PPS4_SDMA_ENGINE Eng = &Sdma->Engine[Index];

        if (Eng->Ready || Eng->RingVa != NULL || (Index == 0UL && Sdma->Initialized))
        {
            KIRQL OldIrql;
            KeAcquireSpinLock(&Eng->RingLock, &OldIrql);
            Eng->Ready = FALSE;
            if (Index == 0UL)
            {
                Sdma->Initialized = FALSE;
            }
            KeReleaseSpinLock(&Eng->RingLock, OldIrql);
        }
        else
        {
            Eng->Ready = FALSE;
            if (Index == 0UL)
            {
                Sdma->Initialized = FALSE;
            }
        }
    }

    for (Index = 0UL; Index < 2UL; Index++)
    {
        Ps4SdmaCleanupInstance(Sdma->Gmc, &Sdma->Engine[Index]);
    }
}

BOOLEAN
Ps4SdmaReadBusy(
    _In_ const PS4_SDMA_STATE *Sdma,
    _In_ ULONG Instance,
    _Out_ PBOOLEAN Busy)
{
    ULONG Status;

    ASSERT(Busy != NULL);
    *Busy = FALSE;
    if (!Sdma->Initialized || Sdma->Gmc == NULL ||
        !Sdma->Gmc->Initialized || Sdma->Gmc->MmioBase == NULL || Sdma->Gmc->MmioLength < 8 ||
        Instance >= RTL_NUMBER_OF(Sdma->Engine) || !Sdma->Engine[Instance].Ready)
        return FALSE;

    Status = Ps4SdmaReadReg(Sdma->Gmc, Instance, PS4_REG_SDMA0_STATUS_REG);
    if (Status == MAXULONG)
        return FALSE;

    *Busy = (Status & PS4_SDMA_STATUS_IDLE) == 0;
    return TRUE;
}

static NTSTATUS
Ps4SdmaCheckQueueStopped(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG Instance)
{
    ULONG Srbm = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_REG_SRBM_STATUS2);
    ULONG F32 = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_F32_CNTL);
    ULONG Ring = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_CNTL);
    ULONG Ib = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_GFX_IB_CNTL);
    ULONG Status = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_STATUS_REG);
    ULONG BusyMask = Instance == 0 ? PS4_SRBM_STATUS2_SDMA0_PENDING_OR_BUSY
                                   : PS4_SRBM_STATUS2_SDMA1_PENDING_OR_BUSY;

    if (Srbm == MAXULONG || F32 == MAXULONG || Ring == MAXULONG ||
        Ib == MAXULONG || Status == MAXULONG ||
        (F32 & PS4_SDMA_F32_CNTL_HALT) == 0 ||
        (Ring & PS4_SDMA_RB_CNTL_RB_ENABLE) != 0 ||
        (Ib & PS4_SDMA_IB_CNTL_IB_ENABLE) != 0)
        return STATUS_DEVICE_NOT_READY;
    if ((Srbm & BusyMask) != 0 ||
        (Status & PS4_SDMA_STATUS_FULL_IDLE) != PS4_SDMA_STATUS_FULL_IDLE)
        return STATUS_DEVICE_BUSY;

    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4SdmaCanStopQueue(
    _In_ const PS4_GMC7_STATE *Gmc)
{
    return Gmc->PciDeviceId == PS4_PCI_DEV_LIVERPOOL_0 ||
           Gmc->PciDeviceId == PS4_PCI_DEV_LIVERPOOL_1 ||
           Gmc->PciDeviceId == PS4_PCI_DEV_LIVERPOOL_2;
}

/* The caller has closed this engine under RingLock. */
static NTSTATUS
Ps4SdmaResetInstance(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG Instance,
    _Out_ const CHAR **OutStage)
{
    ULONG Original, Asserted;
    ULONG ResetMask = Instance == 0 ? PS4_SRBM_SOFT_RESET_SDMA0 : PS4_SRBM_SOFT_RESET_SDMA1;
    NTSTATUS Status = STATUS_DEVICE_NOT_READY;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(Instance < 2UL);
    *OutStage = "prerequisites";
    if (Gmc == NULL || !Gmc->Initialized || Gmc->MmioBase == NULL)
        return Status;

    ASSERT(Ps4SdmaCanStopQueue(Gmc));

    *OutStage = "reset-read";
    Original = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_REG_SRBM_SOFT_RESET);
    if (Original == MAXULONG || (Original & ResetMask) != 0 ||
        Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_CNTL) == MAXULONG ||
        Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_F32_CNTL) == MAXULONG ||
        Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_CNTL) == MAXULONG)
        return Status;

    Ps4SdmaHaltInstance(Gmc, Instance);
    *OutStage = "reset-assert";
    Asserted = Original | ResetMask;
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, PS4_REG_SRBM_SOFT_RESET, Asserted);
    if (Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_REG_SRBM_SOFT_RESET) != Asserted)
        return Status;
    KeStallExecutionProcessor(50);

    *OutStage = "reset-release";
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, PS4_REG_SRBM_SOFT_RESET, Original);
    if (Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_REG_SRBM_SOFT_RESET) != Original)
        return Status;
    KeStallExecutionProcessor(50);

    *OutStage = "post-reset-halt";
    if (Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_CNTL) == MAXULONG ||
        Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_F32_CNTL) == MAXULONG ||
        Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_CNTL) == MAXULONG)
        return Status;
    Ps4SdmaHaltInstance(Gmc, Instance);

    *OutStage = "idle";
    for (ULONG Attempt = 0; Attempt < 100; ++Attempt)
    {
        Status = Ps4SdmaCheckQueueStopped(Gmc, Instance);
        if (Status != STATUS_DEVICE_BUSY)
            break;
        KeStallExecutionProcessor(10);
    }
    if (Status != STATUS_SUCCESS)
    {
        if (Status == STATUS_DEVICE_BUSY)
            Status = STATUS_IO_TIMEOUT;
        return Status;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4SdmaStopQueue(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG Instance)
{
    const CHAR *Stage = "prerequisites";
    NTSTATUS Status = Ps4SdmaResetInstance(Gmc, Instance, &Stage);

    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA%lu stop unconfirmed: %s (0x%08lx)\n",
                  Instance, Stage, (ULONG)Status);
    return Status;
}

NTSTATUS
Ps4SdmaStopStartupQueue(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG Instance)
{
    PPS4_SDMA_ENGINE Eng;
    KIRQL OldIrql;
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (Instance >= RTL_NUMBER_OF(Sdma->Engine))
        return STATUS_INVALID_PARAMETER;
    Eng = &Sdma->Engine[Instance];
    if (!Sdma->Initialized || !Eng->Ready || Sdma->Gmc == NULL ||
        !Sdma->Gmc->Initialized || Sdma->Gmc->MmioBase == NULL)
        return STATUS_DEVICE_NOT_READY;
    if (!Ps4SdmaCanStopQueue(Sdma->Gmc))
        return STATUS_NOT_SUPPORTED;
    KeAcquireSpinLock(&Eng->RingLock, &OldIrql);
    Eng->Ready = FALSE;
    KeReleaseSpinLock(&Eng->RingLock, OldIrql);

    Status = Ps4SdmaStopQueue(Sdma->Gmc, Instance);
    if (NT_SUCCESS(Status))
    {
        Eng->StartupQueueStopped = TRUE;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA%lu startup queue stopped via reset; no fence advanced\n", Instance);
    }
    return Status;
}

/* Check SRBM as well as the ring, including for optional SDMA1. */
static NTSTATUS
Ps4SdmaCheckQueuesDrained(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG SkipInstance)
{
    ULONG Index, SrbmStatus;
    ULONG BusyMask = 0;

    if (Sdma->Gmc == NULL || !Sdma->Gmc->Initialized || Sdma->Gmc->MmioBase == NULL ||
        Sdma->Gmc->MmioLength < 8 || Sdma->Gmc->WbVa == NULL)
        return STATUS_DEVICE_NOT_READY;
    for (Index = 0; Index < RTL_NUMBER_OF(Sdma->Engine); Index++)
    {
        PPS4_SDMA_ENGINE Eng = &Sdma->Engine[Index];
        ULONG Rptr, Wptr, Status;

        if (Index == SkipInstance)
            continue;
        BusyMask |= Index == 0 ? PS4_SRBM_STATUS2_SDMA0_PENDING_OR_BUSY
                              : PS4_SRBM_STATUS2_SDMA1_PENDING_OR_BUSY;
        if (!Eng->Ready)
        {
            if (Eng->StartupQueueStopped)
            {
                NTSTATUS StopStatus = Ps4SdmaCheckQueueStopped(Sdma->Gmc, Index);
                if (StopStatus != STATUS_SUCCESS)
                    return StopStatus;
            }
            else if (Index == 0 || Eng->RingVa != NULL)
                return STATUS_DEVICE_NOT_READY;
            continue;
        }
        if (Eng->FenceWbSlot >= PS4_GMC7_WB_SLOTS)
            return STATUS_DEVICE_NOT_READY;

        Rptr = Ps4SdmaReadReg(Sdma->Gmc, Index, PS4_REG_SDMA0_GFX_RB_RPTR);
        Wptr = Ps4SdmaReadReg(Sdma->Gmc, Index, PS4_REG_SDMA0_GFX_RB_WPTR);
        if (Rptr == MAXULONG || Wptr == MAXULONG)
            return STATUS_DEVICE_NOT_READY;
        if (Eng->VidMmWithheldFence != 0 ||
            (Rptr & PS4_SDMA_RING_BYTE_PTR_MASK) != Eng->WptrBytes ||
            (Wptr & PS4_SDMA_RING_HW_PTR_MASK) != Eng->WptrBytes ||
            Ps4SdmaUpdateCompletedFence(Sdma->Gmc, Eng) != Eng->LastSubmittedFence)
            return STATUS_DEVICE_BUSY;
        Status = Ps4SdmaReadReg(Sdma->Gmc, Index, PS4_REG_SDMA0_STATUS_REG);
        if (Status == MAXULONG)
            return STATUS_DEVICE_NOT_READY;
        if ((Status & PS4_SDMA_STATUS_FULL_IDLE) != PS4_SDMA_STATUS_FULL_IDLE)
            return STATUS_DEVICE_BUSY;
    }

    SrbmStatus = Ps4RegRead32(Sdma->Gmc->MmioBase, Sdma->Gmc->MmioLength,
                            PS4_REG_SRBM_STATUS2);
    if (SrbmStatus == MAXULONG)
        return STATUS_DEVICE_NOT_READY;
    return (SrbmStatus & BusyMask) != 0 ?
        STATUS_DEVICE_BUSY : STATUS_SUCCESS;
}

NTSTATUS
Ps4SdmaCheckDrained(
    _Inout_ PPS4_SDMA_STATE Sdma)
{
    return Sdma->Initialized ? Ps4SdmaCheckQueuesDrained(Sdma, MAXULONG) : STATUS_SUCCESS;
}

/* KMD-exclusive recovery can abandon only the private VidMm fence. */
NTSTATUS
Ps4SdmaRecoverVidMmFence(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG Instance,
    _In_ ULONGLONG Fence,
    _Out_ PBOOLEAN Cancelled)
{
    PPS4_GMC7_STATE Gmc = Sdma->Gmc;
    PPS4_SDMA_ENGINE Eng;
    ULONGLONG Completed, Submitted, Previous;
    KIRQL OldIrql;
    ULONG F32, Ring, Ib, Cntl, Trap;
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    *Cancelled = FALSE;
    if (Instance >= RTL_NUMBER_OF(Sdma->Engine))
        return STATUS_INVALID_PARAMETER;
    Eng = &Sdma->Engine[Instance];
    if (!Sdma->Initialized || Fence == 0 || Eng->RingVa == NULL || Eng->Firmware.Payload == NULL ||
        Eng->FenceWbSlot >= PS4_GMC7_WB_SLOTS || Eng->RptrWbSlot >= PS4_GMC7_WB_SLOTS)
        return STATUS_DEVICE_NOT_READY;
    Status = Ps4SdmaCheckQueuesDrained(Sdma, Instance);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Ps4SdmaCanStopQueue(Gmc))
        return STATUS_NOT_SUPPORTED;

    KeAcquireSpinLock(&Eng->RingLock, &OldIrql);
    if (!Eng->Ready)
    {
        KeReleaseSpinLock(&Eng->RingLock, OldIrql);
        return STATUS_DEVICE_NOT_READY;
    }
    Completed = Ps4SdmaUpdateCompletedFence(Gmc, Eng);
    Submitted = Eng->LastSubmittedFence;
    Previous = Eng->PreviousSubmittedFence;
    if (Completed >= Fence)
    {
        KeReleaseSpinLock(&Eng->RingLock, OldIrql);
        return STATUS_SUCCESS;
    }
    if (Eng->VidMmWithheldFence != 0 ?
        (Fence != Eng->VidMmWithheldFence || (Completed != Submitted && Completed != Previous)) :
        (Fence != Submitted || Completed != Previous))
    {
        KeReleaseSpinLock(&Eng->RingLock, OldIrql);
        return STATUS_DEVICE_BUSY;
    }
    Cntl = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_CNTL);
    if (Cntl == MAXULONG)
    {
        KeReleaseSpinLock(&Eng->RingLock, OldIrql);
        return STATUS_DEVICE_NOT_READY;
    }
    Trap = Cntl & PS4_SDMA_CNTL_TRAP_ENABLE;
    Eng->Ready = FALSE;
    KeReleaseSpinLock(&Eng->RingLock, OldIrql);

    Status = Ps4SdmaStopQueue(Gmc, Instance);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Count a real writeback that raced the stop, never the reset itself. */
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gmc);
    Completed = Ps4SdmaUpdateCompletedFence(Gmc, Eng);
    if (Completed != Submitted && Completed != Previous)
        return STATUS_DEVICE_NOT_READY;
    Status = Ps4Gmc7ConfirmGartTlb(Gmc);
    if (!NT_SUCCESS(Status))
        return Status;
    Ps4SdmaProgramMicrocode(Gmc, Eng);

    RtlZeroMemory(Eng->RingVa, PS4_SDMA_RING_SIZE_BYTES);
    Ps4Gmc7WbWrite32(Gmc, Eng->RptrWbSlot, 0);
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gmc);
    Ps4SdmaProgramInstance(Gmc, Eng, Trap != 0);
    F32 = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_F32_CNTL);
    Ring = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_CNTL);
    Ib = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_GFX_IB_CNTL);
    Cntl = Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_CNTL);
    if (F32 == MAXULONG || Ring == MAXULONG || Ib == MAXULONG || Cntl == MAXULONG ||
        (Cntl & PS4_SDMA_CNTL_TRAP_ENABLE) != Trap ||
        (F32 & PS4_SDMA_F32_CNTL_HALT) != 0 ||
        (Ring & PS4_SDMA_RB_CNTL_RB_ENABLE) == 0 ||
        (Ib & PS4_SDMA_IB_CNTL_IB_ENABLE) == 0 ||
        Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_RPTR) != 0 ||
        Ps4SdmaReadReg(Gmc, Instance, PS4_REG_SDMA0_GFX_RB_WPTR) != 0)
        return STATUS_DEVICE_NOT_READY;

    KeAcquireSpinLock(&Eng->RingLock, &OldIrql);
    /* Keep the sequence, but the empty ring drains at the last real writeback. */
    if (Completed != Fence)
        InterlockedExchange64((volatile LONG64 *)&Eng->CancelledThroughFence,
                              (LONG64)Fence);
    InterlockedExchange64((volatile LONG64 *)&Eng->LastSubmittedFence, (LONG64)Completed);
    Eng->VidMmWithheldFence = 0;
    Eng->Ready = TRUE;
    KeReleaseSpinLock(&Eng->RingLock, OldIrql);
    *Cancelled = Completed != Fence;
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA%lu recovered VidMm fence=%I64u completed=%I64u cancelled=%u\n",
              Instance, Fence, Completed, *Cancelled);
    return STATUS_SUCCESS;
}

ULONGLONG
Ps4SdmaQueryCompletedFence(
    _Inout_ PPS4_SDMA_STATE Sdma)
{
    if (Sdma == NULL || !Sdma->Initialized || Sdma->Gmc == NULL || !Sdma->Engine[0].Ready)
    {
        return 0ULL;
    }

    return Ps4SdmaUpdateCompletedFence(Sdma->Gmc, &Sdma->Engine[0]);
}

NTSTATUS
Ps4SdmaWaitFenceOnEngine(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG Instance,
    _In_ ULONGLONG Fence,
    _In_ ULONG TimeoutMs)
{
    PPS4_SDMA_ENGINE Eng;
    LARGE_INTEGER PerfFreq;
    LARGE_INTEGER StartTicks;
    ULONGLONG TimeoutUs;
    ULONGLONG SpinUs;
    ULONGLONG Completed;
    BOOLEAN CanBlock;

    if (Sdma == NULL || !Sdma->Initialized || Sdma->Gmc == NULL ||
        Instance >= RTL_NUMBER_OF(Sdma->Engine) || !Sdma->Engine[Instance].Ready)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (Fence == 0ULL)
    {
        return STATUS_SUCCESS;
    }

    Eng = &Sdma->Engine[Instance];
    Completed = Ps4SdmaUpdateCompletedFence(Sdma->Gmc, Eng);
    if (Completed >= Fence)
    {
        return STATUS_SUCCESS;
    }

    if (TimeoutMs == 0)
        return STATUS_IO_TIMEOUT;

    if (TimeoutMs > PS4_SDMA_MAX_WAIT_TIMEOUT_MS)
    {
        TimeoutMs = PS4_SDMA_MAX_WAIT_TIMEOUT_MS;
    }

    CanBlock = (KeGetCurrentIrql() == PASSIVE_LEVEL);
    SpinUs = CanBlock ? PS4_SDMA_NONBLOCK_SPIN_US : PS4_SDMA_FENCE_ELEVATED_SPIN_US;
    TimeoutUs = (ULONGLONG)TimeoutMs * 1000ULL;
    StartTicks = KeQueryPerformanceCounter(&PerfFreq);

    for (;;)
    {
        ULONGLONG ElapsedUs;

        if (!Sdma->Initialized || !Eng->Ready)
        {
            return STATUS_DEVICE_NOT_READY;
        }

        Completed = Ps4SdmaUpdateCompletedFence(Sdma->Gmc, Eng);
        if (Completed >= Fence)
        {
            if (CanBlock && Fence >= 4ULL && Sdma->Ih != NULL && !Ps4IhHasDeliveredSdmaIrqs(Sdma->Ih))
            {
                Ps4IhLogZeroIrqDiagnosticOnce(Sdma->Ih, "sdma_fence");
            }
            return STATUS_SUCCESS;
        }

        ElapsedUs = Ps4SdmaElapsedUs(StartTicks, PerfFreq);
        if (ElapsedUs >= TimeoutUs)
        {
            break;
        }

        if (ElapsedUs < SpinUs)
        {
            /* Fast path for short blits; polling only above PASSIVE_LEVEL. */
            YieldProcessor();
        }
        else if (!CanBlock)
        {
            return STATUS_IO_TIMEOUT;
        }
        else if (Sdma->Ih != NULL && Sdma->Ih->Initialized && Sdma->Ih->Enabled)
        {
            ULONGLONG RemainingUs = TimeoutUs - ElapsedUs;
            ULONGLONG SliceUs = (RemainingUs < PS4_SDMA_EVENT_WAIT_SLICE_US)
                                    ? RemainingUs
                                    : PS4_SDMA_EVENT_WAIT_SLICE_US;
            LARGE_INTEGER WaitInterval;

            (VOID)KeResetEvent(&Sdma->Ih->SdmaEvent);

            /* The shared event is a hint; only this engine's writeback completes its fence. */
            Completed = Ps4SdmaUpdateCompletedFence(Sdma->Gmc, Eng);
            if (Completed >= Fence)
            {
                return STATUS_SUCCESS;
            }

            if (SliceUs < 1ULL)
            {
                SliceUs = 1ULL;
            }
            WaitInterval.QuadPart = -((LONGLONG)SliceUs * 10LL);
            (VOID)KeWaitForSingleObject(&Sdma->Ih->SdmaEvent,
                                        Executive,
                                        KernelMode,
                                        FALSE,
                                        &WaitInterval);
        }
        else
        {
            LARGE_INTEGER Delay;
            Delay.QuadPart = -10000LL; /* 1 ms polling fallback when sDMA IRQ is inactive */
            (VOID)KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        }
    }

    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA%lu fence timeout (want=%I64u, done=%I64u, wbFence=%lu, rptrWB=0x%lx, rptr=0x%lx, wptr=0x%lx, f32=0x%08lx, status=0x%08lx, srbm2=0x%08lx)\n",
            Instance,
            Fence,
            Completed,
            Ps4Gmc7WbRead32(Sdma->Gmc, Eng->FenceWbSlot),
            Ps4Gmc7WbRead32(Sdma->Gmc, Eng->RptrWbSlot),
            Ps4SdmaReadReg(Sdma->Gmc, Instance, PS4_REG_SDMA0_GFX_RB_RPTR),
            Ps4SdmaReadReg(Sdma->Gmc, Instance, PS4_REG_SDMA0_GFX_RB_WPTR),
            Ps4SdmaReadReg(Sdma->Gmc, Instance, PS4_REG_SDMA0_F32_CNTL),
            Ps4SdmaReadReg(Sdma->Gmc, Instance, PS4_REG_SDMA0_STATUS_REG),
            Ps4RegRead32(Sdma->Gmc->MmioBase, Sdma->Gmc->MmioLength, PS4_REG_SRBM_STATUS2));

    return STATUS_IO_TIMEOUT;
}

NTSTATUS
Ps4SdmaWaitFence(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG Fence,
    _In_ ULONG TimeoutMs)
{
    return Ps4SdmaWaitFenceOnEngine(Sdma, 0, Fence, TimeoutMs);
}

static BOOLEAN
Ps4SdmaVidMmProbeQueueIdleLocked(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ ULONG PreviousWptr)
{
    PPS4_GMC7_STATE Gmc = Sdma->Gmc;
    ULONG F32, Status, Srbm;

    ASSERT(Eng->Instance == 1);
    if (!Ps4SdmaCanStopQueue(Gmc) || Gmc->WbVa == NULL ||
        Eng->FenceWbSlot >= PS4_GMC7_WB_SLOTS ||
        Ps4SdmaUpdateCompletedFence(Gmc, Eng) != Eng->LastSubmittedFence ||
        Ps4SdmaReadReg(Gmc, 1, PS4_REG_SDMA0_GFX_RB_RPTR) != PreviousWptr ||
        Ps4SdmaReadReg(Gmc, 1, PS4_REG_SDMA0_GFX_RB_WPTR) != PreviousWptr)
        return FALSE;
    F32 = Ps4SdmaReadReg(Gmc, 1, PS4_REG_SDMA0_F32_CNTL);
    Status = Ps4SdmaReadReg(Gmc, 1, PS4_REG_SDMA0_STATUS_REG);
    Srbm = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_REG_SRBM_STATUS2);
    return F32 != MAXULONG && (F32 & PS4_SDMA_F32_CNTL_HALT) == 0 &&
           Status != MAXULONG && (Status & PS4_SDMA_STATUS_FULL_IDLE) == PS4_SDMA_STATUS_FULL_IDLE &&
           Srbm != MAXULONG && (Srbm & PS4_SRBM_STATUS2_SDMA1_PENDING_OR_BUSY) == 0;
}

static BOOLEAN
Ps4SdmaPauseVidMmProbeLocked(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ ULONG PreviousWptr)
{
    ULONG F32;

    if (!Ps4SdmaVidMmProbeQueueIdleLocked(Sdma, Eng, PreviousWptr))
        return FALSE;
    F32 = Ps4SdmaReadReg(Sdma->Gmc, Eng->Instance, PS4_REG_SDMA0_F32_CNTL);
    if (F32 == MAXULONG)
        return FALSE;
    Ps4SdmaWriteReg(Sdma->Gmc, Eng->Instance, PS4_REG_SDMA0_F32_CNTL, F32 | PS4_SDMA_F32_CNTL_HALT);
    return Ps4SdmaReadReg(Sdma->Gmc, Eng->Instance, PS4_REG_SDMA0_F32_CNTL) ==
           (F32 | PS4_SDMA_F32_CNTL_HALT);
}

static NTSTATUS
Ps4SdmaCopyLinearInternal(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG Instance,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG ByteCount,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _In_ PS4_SDMA_VIDMM_PROBE Probe,
    _Out_opt_ PULONGLONG OutFence)
{
    PPS4_SDMA_ENGINE Eng;
    LARGE_INTEGER PerfFreq;
    LARGE_INTEGER StartTicks;
    ULONGLONG Fence = 0ULL;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Sdma == NULL || !Sdma->Initialized || Sdma->Gmc == NULL ||
        Instance >= RTL_NUMBER_OF(Sdma->Engine) || !Sdma->Engine[Instance].Ready)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    Eng = &Sdma->Engine[Instance];
    if (ByteCount == 0UL)
    {
        if (OutFence != NULL)
        {
            *OutFence = Ps4SdmaUpdateCompletedFence(Sdma->Gmc, Eng);
        }
        return STATUS_SUCCESS;
    }

    StartTicks = KeQueryPerformanceCounter(&PerfFreq);

    for (;;)
    {
        KIRQL OldIrql;
        ULONG SavedWptrBytes;

        KeAcquireSpinLock(&Eng->RingLock, &OldIrql);
        if (!Sdma->Initialized || !Eng->Ready || Eng->VidMmWithheldFence != 0)
        {
            KeReleaseSpinLock(&Eng->RingLock, OldIrql);
            return STATUS_DEVICE_NOT_READY;
        }
        SavedWptrBytes = Eng->WptrBytes;
        Status = STATUS_SUCCESS;

        if (Probe == Ps4SdmaVidMmAfterPrefix &&
            !Ps4SdmaVidMmProbeQueueIdleLocked(Sdma, Eng, SavedWptrBytes))
        {
            KeReleaseSpinLock(&Eng->RingLock, OldIrql);
            return STATUS_DEVICE_BUSY;
        }

        if (WaitMemGpuAddr != 0ULL)
        {
            Status = Ps4SdmaEmitPollMemGeLocked(Sdma->Gmc, Eng, WaitMemGpuAddr, WaitMemRef, FALSE);
        }

        if (NT_SUCCESS(Status))
        {
            Status = Ps4SdmaEmitCopyLinearLocked(Sdma->Gmc, Eng, DstMcAddr, SrcMcAddr,
                                                 Probe == Ps4SdmaVidMmAfterPrefix ? PAGE_SIZE : ByteCount, FALSE);
        }

        if (NT_SUCCESS(Status))
        {
            Status = Ps4SdmaEmitFenceLocked(Sdma->Gmc,
                                            Eng,
                                            (Sdma->Ih != NULL && Sdma->Ih->Enabled),
                                            FALSE,
                                            &Fence);
        }

        if (NT_SUCCESS(Status))
        {
            if (!Ps4Gmc7AcquireDmaAdmission(Sdma->Gmc))
                Status = STATUS_DEVICE_NOT_READY;
        }
        if (NT_SUCCESS(Status))
        {
            BOOLEAN Paused = FALSE, Published = FALSE;
            ULONGLONG PreviousFence = Eng->LastSubmittedFence;

            /* Do not pause until the entire copy and fence can be published.
             * After touching HALT, always let the real fence wait own the result. */
            if (Probe == Ps4SdmaVidMmBeforeFetch)
                Paused = Ps4SdmaPauseVidMmProbeLocked(Sdma, Eng, SavedWptrBytes);
            Ps4SdmaCommitRingLocked(Sdma->Gmc, Eng);
            if (Probe == Ps4SdmaVidMmAfterPrefix)
            {
                /* The prefix has its own hardware fence. The full transfer
                 * never reaches the doorbell or the writeback bound. */
                Fence = Eng->VidMmWithheldFence = ++Eng->NextFence;
            }
            if (Paused)
                Published = Ps4SdmaReadReg(Sdma->Gmc, 1, PS4_REG_SDMA0_GFX_RB_WPTR) == Eng->WptrBytes &&
                            Ps4SdmaReadReg(Sdma->Gmc, 1, PS4_REG_SDMA0_GFX_RB_RPTR) == SavedWptrBytes &&
                            Ps4SdmaUpdateCompletedFence(Sdma->Gmc, Eng) == PreviousFence;
            KeReleaseSpinLock(&Eng->RingLock, OldIrql);
            if (Probe == Ps4SdmaVidMmBeforeFetch)
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: SDMA1 pending VidMm probe fence=%I64u previous=%I64u halted=%u published=%u\n",
                          Fence, PreviousFence, Paused, Published);
            else if (Probe == Ps4SdmaVidMmAfterPrefix)
                Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: SDMA1 partial VidMm probe fence=%I64u prefix_fence=%I64u previous=%I64u prefix_bytes=%lu\n",
                          Fence, Fence - 1, PreviousFence, PAGE_SIZE);
            if (OutFence != NULL)
            {
                *OutFence = Fence;
            }
            Ps4Gmc7ReleaseDmaAdmission(Sdma->Gmc);
            return STATUS_SUCCESS;
        }

        Eng->WptrBytes = SavedWptrBytes;
        KeReleaseSpinLock(&Eng->RingLock, OldIrql);

        if (Status != STATUS_DEVICE_BUSY)
        {
            return Status;
        }

        Status = Ps4SdmaWaitForRingSpaceUnlocked(Sdma, Eng, StartTicks, PerfFreq);
        if (!NT_SUCCESS(Status))
        {
            return Status;
        }
    }
}

NTSTATUS
Ps4SdmaCopyLinearOnEngine(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONG Instance,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG ByteCount,
    _In_ PS4_SDMA_VIDMM_PROBE Probe,
    _Out_opt_ PULONGLONG OutFence)
{
    if ((Probe != Ps4SdmaVidMmNoProbe && Instance != 1) ||
        (Probe == Ps4SdmaVidMmAfterPrefix && ByteCount <= PAGE_SIZE))
        return STATUS_INVALID_PARAMETER;
    return Ps4SdmaCopyLinearInternal(Sdma, Instance, DstMcAddr, SrcMcAddr, ByteCount, 0, 0,
                                     Probe, OutFence);
}

NTSTATUS
Ps4SdmaCopyLinearWithWait(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG ByteCount,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_opt_ PULONGLONG OutFence)
{
    return Ps4SdmaCopyLinearInternal(Sdma, 0, DstMcAddr, SrcMcAddr, ByteCount,
                                     WaitMemGpuAddr, WaitMemRef, Ps4SdmaVidMmNoProbe, OutFence);
}

NTSTATUS
Ps4SdmaCopyLinear(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG ByteCount,
    _Out_opt_ PULONGLONG OutFence)
{
    return Ps4SdmaCopyLinearWithWait(Sdma,
                                     DstMcAddr,
                                     SrcMcAddr,
                                     ByteCount,
                                     0ULL,
                                     0UL,
                                     OutFence);
}

NTSTATUS
Ps4SdmaCopy2DWithWait(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG BytesPerPixel,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_opt_ PULONGLONG OutFence)
{
    PPS4_SDMA_ENGINE Eng;
    LARGE_INTEGER PerfFreq;
    LARGE_INTEGER StartTicks;
    ULONGLONG Fence = 0ULL;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Sdma == NULL || !Sdma->Initialized || Sdma->Gmc == NULL || !Sdma->Engine[0].Ready)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (BytesPerPixel == 0UL || SrcPitchBytes == 0UL || DstPitchBytes == 0UL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (WidthPixels == 0UL || HeightPixels == 0UL)
    {
        if (OutFence != NULL)
        {
            *OutFence = Ps4SdmaQueryCompletedFence(Sdma);
        }
        return STATUS_SUCCESS;
    }

    Eng = &Sdma->Engine[0];
    StartTicks = KeQueryPerformanceCounter(&PerfFreq);

    for (;;)
    {
        KIRQL OldIrql;
        ULONG SavedWptrBytes;

        KeAcquireSpinLock(&Eng->RingLock, &OldIrql);
        if (!Sdma->Initialized || !Eng->Ready)
        {
            KeReleaseSpinLock(&Eng->RingLock, OldIrql);
            return STATUS_DEVICE_NOT_READY;
        }
        SavedWptrBytes = Eng->WptrBytes;
        Status = STATUS_SUCCESS;

        if (WaitMemGpuAddr != 0ULL)
        {
            Status = Ps4SdmaEmitPollMemGeLocked(Sdma->Gmc, Eng, WaitMemGpuAddr, WaitMemRef, FALSE);
        }

        if (NT_SUCCESS(Status))
        {
            Status = Ps4SdmaEmitCopy2DLocked(Sdma->Gmc,
                                             Eng,
                                             DstMcAddr,
                                             DstPitchBytes,
                                             DstX,
                                             DstY,
                                             SrcMcAddr,
                                             SrcPitchBytes,
                                             SrcX,
                                             SrcY,
                                             WidthPixels,
                                             HeightPixels,
                                             BytesPerPixel,
                                             FALSE);
        }

        if (NT_SUCCESS(Status))
        {
            Status = Ps4SdmaEmitFenceLocked(Sdma->Gmc,
                                            Eng,
                                            (Sdma->Ih != NULL && Sdma->Ih->Enabled),
                                            FALSE,
                                            &Fence);
        }

        if (NT_SUCCESS(Status))
        {
            if (!Ps4Gmc7AcquireDmaAdmission(Sdma->Gmc))
                Status = STATUS_DEVICE_NOT_READY;
        }
        if (NT_SUCCESS(Status))
        {
            Ps4SdmaCommitRingLocked(Sdma->Gmc, Eng);
            KeReleaseSpinLock(&Eng->RingLock, OldIrql);
            if (OutFence != NULL)
            {
                *OutFence = Fence;
            }
            Ps4Gmc7ReleaseDmaAdmission(Sdma->Gmc);
            return STATUS_SUCCESS;
        }

        Eng->WptrBytes = SavedWptrBytes;
        KeReleaseSpinLock(&Eng->RingLock, OldIrql);

        if (Status != STATUS_DEVICE_BUSY)
        {
            return Status;
        }

        Status = Ps4SdmaWaitForRingSpaceUnlocked(Sdma, Eng, StartTicks, PerfFreq);
        if (!NT_SUCCESS(Status))
        {
            return Status;
        }
    }
}

NTSTATUS
Ps4SdmaCopy2D(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG BytesPerPixel,
    _Out_opt_ PULONGLONG OutFence)
{
    return Ps4SdmaCopy2DWithWait(Sdma,
                                 DstMcAddr,
                                 DstPitchBytes,
                                 DstX,
                                 DstY,
                                 SrcMcAddr,
                                 SrcPitchBytes,
                                 SrcX,
                                 SrcY,
                                 WidthPixels,
                                 HeightPixels,
                                 BytesPerPixel,
                                 0ULL,
                                 0UL,
                                 OutFence);
}

NTSTATUS
Ps4SdmaFillWithWait(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG FillValue32,
    _In_ ULONG ByteCount,
    _In_ ULONGLONG WaitMemGpuAddr,
    _In_ ULONG WaitMemRef,
    _Out_opt_ PULONGLONG OutFence)
{
    PPS4_SDMA_ENGINE Eng;
    LARGE_INTEGER PerfFreq;
    LARGE_INTEGER StartTicks;
    ULONGLONG Fence = 0ULL;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Sdma == NULL || !Sdma->Initialized || Sdma->Gmc == NULL || !Sdma->Engine[0].Ready)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    if (ByteCount == 0UL)
    {
        if (OutFence != NULL)
        {
            *OutFence = Ps4SdmaQueryCompletedFence(Sdma);
        }
        return STATUS_SUCCESS;
    }

    if (((DstMcAddr & 3ULL) != 0ULL || (ByteCount & 3UL) != 0UL) &&
        !Ps4SdmaIsUniformBytePattern(FillValue32))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Eng = &Sdma->Engine[0];
    StartTicks = KeQueryPerformanceCounter(&PerfFreq);

    for (;;)
    {
        KIRQL OldIrql;
        ULONG SavedWptrBytes;

        KeAcquireSpinLock(&Eng->RingLock, &OldIrql);
        if (!Sdma->Initialized || !Eng->Ready)
        {
            KeReleaseSpinLock(&Eng->RingLock, OldIrql);
            return STATUS_DEVICE_NOT_READY;
        }
        SavedWptrBytes = Eng->WptrBytes;
        Status = STATUS_SUCCESS;

        if (WaitMemGpuAddr != 0ULL)
        {
            Status = Ps4SdmaEmitPollMemGeLocked(Sdma->Gmc, Eng, WaitMemGpuAddr, WaitMemRef, FALSE);
        }

        if (NT_SUCCESS(Status))
        {
            Status = Ps4SdmaEmitFillLinearLocked(Sdma->Gmc,
                                                 Eng,
                                                 DstMcAddr,
                                                 FillValue32,
                                                 (ULONGLONG)ByteCount,
                                                 FALSE);
        }

        if (NT_SUCCESS(Status))
        {
            Status = Ps4SdmaEmitFenceLocked(Sdma->Gmc,
                                            Eng,
                                            (Sdma->Ih != NULL && Sdma->Ih->Enabled),
                                            FALSE,
                                            &Fence);
        }

        if (NT_SUCCESS(Status))
        {
            if (!Ps4Gmc7AcquireDmaAdmission(Sdma->Gmc))
                Status = STATUS_DEVICE_NOT_READY;
        }
        if (NT_SUCCESS(Status))
        {
            Ps4SdmaCommitRingLocked(Sdma->Gmc, Eng);
            KeReleaseSpinLock(&Eng->RingLock, OldIrql);
            if (OutFence != NULL)
            {
                *OutFence = Fence;
            }
            Ps4Gmc7ReleaseDmaAdmission(Sdma->Gmc);
            return STATUS_SUCCESS;
        }

        Eng->WptrBytes = SavedWptrBytes;
        KeReleaseSpinLock(&Eng->RingLock, OldIrql);

        if (Status != STATUS_DEVICE_BUSY)
        {
            return Status;
        }

        Status = Ps4SdmaWaitForRingSpaceUnlocked(Sdma, Eng, StartTicks, PerfFreq);
        if (!NT_SUCCESS(Status))
        {
            return Status;
        }
    }
}

NTSTATUS
Ps4SdmaFill(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG FillValue32,
    _In_ ULONG ByteCount,
    _Out_opt_ PULONGLONG OutFence)
{
    return Ps4SdmaFillWithWait(Sdma,
                               DstMcAddr,
                               FillValue32,
                               ByteCount,
                               0ULL,
                               0UL,
                               OutFence);
}

/* The POLL is a CIK register read barrier, not a second TLB acknowledgement. */
static VOID
Ps4SdmaEmitProbeVmFlushLocked(
    _Inout_ PPS4_SDMA_ENGINE Eng,
    _In_ ULONG VmId,
    _In_ ULONG RootPfn)
{
    ULONG BaseRegister, InvalidateRegister;

    Ps4Gmc7VmFlushRegisters(VmId, &BaseRegister, &InvalidateRegister);
    Ps4SdmaRingWrite32Locked(Eng, PS4_SDMA_PACKET(PS4_SDMA_OPCODE_SRBM_WRITE, 0, PS4_SDMA_SRBM_WRITE_ALL_BYTES));
    Ps4SdmaRingWrite32Locked(Eng, BaseRegister);
    Ps4SdmaRingWrite32Locked(Eng, RootPfn);
    Ps4SdmaRingWrite32Locked(Eng, PS4_SDMA_PACKET(PS4_SDMA_OPCODE_SRBM_WRITE, 0, PS4_SDMA_SRBM_WRITE_ALL_BYTES));
    Ps4SdmaRingWrite32Locked(Eng, InvalidateRegister);
    Ps4SdmaRingWrite32Locked(Eng, 1UL << VmId);
    Ps4SdmaRingWrite32Locked(Eng, PS4_SDMA_PACKET(PS4_SDMA_OPCODE_POLL_REG_MEM, 0, 0));
    Ps4SdmaRingWrite32Locked(Eng, InvalidateRegister * sizeof(ULONG));
    Ps4SdmaRingWrite32Locked(Eng, 0); /* Register address high, reference, mask. */
    Ps4SdmaRingWrite32Locked(Eng, 0);
    Ps4SdmaRingWrite32Locked(Eng, 0);
    Ps4SdmaRingWrite32Locked(Eng, 0x0FFF000AUL); /* Retry count and interval. */
}

static NTSTATUS
Ps4SdmaSubmitIbInternal(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG IbGpuAddr,
    _In_ ULONG IbDwords,
    _In_ ULONG Vmid,
    _In_ BOOLEAN FlushVmInRing,
    _Out_ PULONGLONG OutFence)
{
    PPS4_SDMA_ENGINE Eng;
    LARGE_INTEGER PerfFreq;
    LARGE_INTEGER StartTicks;
    ULONGLONG Fence = 0ULL;
    ULONG RootPfn = 0;
    ULONG FlushDwords = 0;
    NTSTATUS Status;

    if (OutFence == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }
    *OutFence = 0ULL;

    if (Sdma == NULL || !Sdma->Initialized || Sdma->Gmc == NULL || !Sdma->Engine[0].Ready)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    /* CIK SDMA IB base must be 32-byte aligned; length is a 20-bit DWORD count. */
    if (IbGpuAddr == 0ULL ||
        (IbGpuAddr & 0x1FULL) != 0ULL ||
        IbDwords == 0UL ||
        IbDwords > PS4_SDMA_IB_MAX_DWORDS ||
        Vmid >= PS4_GMC7_MAX_VMIDS)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Vmid != 0 && (!Sdma->Gmc->Vms[Vmid].Active || Sdma->Gmc->Vms[Vmid].RootQuarantined))
        return STATUS_INVALID_PARAMETER;

    if (FlushVmInRing)
    {
        /* The boot probe owns this bound root and no other client can mutate it. */
        if (Vmid == 0 || Sdma->Gmc->Vms[Vmid].PageTables != NULL ||
            Sdma->Gmc->Vms[Vmid].PageDir.GpuMcAddr == 0)
            return STATUS_INVALID_PARAMETER;
        if (Sdma->Gmc->PciDeviceId != PS4_PCI_DEV_LIVERPOOL_2)
            return STATUS_NOT_SUPPORTED;

        RootPfn = (ULONG)(Sdma->Gmc->Vms[Vmid].PageDir.GpuMcAddr >> PAGE_SHIFT);
        FlushDwords = PS4_SDMA_VM_FLUSH_DWORDS;
    }

    Eng = &Sdma->Engine[0];
    StartTicks = KeQueryPerformanceCounter(&PerfFreq);

    for (;;)
    {
        KIRQL OldIrql;
        ULONG SavedWptrBytes;
        ULONG WptrDwords;
        ULONG PadNops;
        ULONG Index;
        BOOLEAN EmitTrap;
        ULONG TrapDwords;

        KeAcquireSpinLock(&Eng->RingLock, &OldIrql);
        if (!Sdma->Initialized || !Eng->Ready)
        {
            KeReleaseSpinLock(&Eng->RingLock, OldIrql);
            return STATUS_DEVICE_NOT_READY;
        }
        SavedWptrBytes = Eng->WptrBytes;

        /*
         * CIK sDMA INDIRECT_BUFFER (4 DWORDs) must end on an 8-DW ring boundary
         * (matches cik_sdma_ring_emit_ib: pad = (4 - wptr_dw) & 7).
         * Liverpool/Gladius SDMA feature_version is 9 (< 20), so emit single-DW NOPs.
         */
        WptrDwords = (Eng->WptrBytes >> 2) + FlushDwords;
        PadNops = (4UL - WptrDwords) & 7UL;

        EmitTrap = (Sdma->Ih != NULL && Sdma->Ih->Enabled);
        TrapDwords = EmitTrap
            ? ((Sdma->Gmc->PciDeviceId == PS4_PCI_DEV_GLADIUS)
                   ? PS4_SDMA_PKT_TRAP_VI_DWORDS
                   : PS4_SDMA_PKT_TRAP_CIK_DWORDS)
            : 0UL;

        Status = Ps4SdmaRingReserveLocked(Sdma->Gmc,
                                          Eng,
                                          FlushDwords + PadNops + PS4_SDMA_PKT_IB_DWORDS +
                                          PS4_SDMA_PKT_FENCE_DWORDS + TrapDwords,
                                          FALSE);
        if (NT_SUCCESS(Status))
        {
            if (FlushVmInRing)
                Ps4SdmaEmitProbeVmFlushLocked(Eng, Vmid, RootPfn);

            for (Index = 0UL; Index < PadNops; Index++)
            {
                Ps4SdmaRingWrite32Locked(Eng, PS4_SDMA_PACKET(PS4_SDMA_OPCODE_NOP, 0UL, 0UL));
            }

            /* DW0: op=4, sub_op=0, extra[3:0] = vmid -> header bits [19:16]. */
            Ps4SdmaRingWrite32Locked(Eng, PS4_SDMA_PACKET(PS4_SDMA_OPCODE_INDIRECT_BUFFER,
                                                          0UL,
                                                          Vmid & 0xFUL));
            Ps4SdmaRingWrite32Locked(Eng, (ULONG)(IbGpuAddr & 0xFFFFFFE0ULL));
            Ps4SdmaRingWrite32Locked(Eng, (ULONG)(IbGpuAddr >> 32));
            Ps4SdmaRingWrite32Locked(Eng, IbDwords);

            Status = Ps4SdmaEmitFenceLocked(Sdma->Gmc, Eng, EmitTrap, FALSE, &Fence);
        }

        if (NT_SUCCESS(Status))
        {
            if (!Ps4Gmc7AcquireDmaAdmission(Sdma->Gmc))
                Status = STATUS_DEVICE_NOT_READY;
        }
        if (NT_SUCCESS(Status))
        {
            Ps4SdmaCommitRingLocked(Sdma->Gmc, Eng);
            KeReleaseSpinLock(&Eng->RingLock, OldIrql);
            *OutFence = Fence;
            Ps4Gmc7ReleaseDmaAdmission(Sdma->Gmc);
            return STATUS_SUCCESS;
        }

        Eng->WptrBytes = SavedWptrBytes;
        KeReleaseSpinLock(&Eng->RingLock, OldIrql);

        if (Status != STATUS_DEVICE_BUSY)
        {
            return Status;
        }

        Status = Ps4SdmaWaitForRingSpaceUnlocked(Sdma, Eng, StartTicks, PerfFreq);
        if (!NT_SUCCESS(Status))
        {
            return Status;
        }
    }
}

NTSTATUS
Ps4SdmaSubmitIb(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG IbGpuAddr,
    _In_ ULONG IbDwords,
    _In_ ULONG Vmid,
    _Out_ PULONGLONG OutFence)
{
    return Ps4SdmaSubmitIbInternal(Sdma, IbGpuAddr, IbDwords, Vmid, FALSE, OutFence);
}

NTSTATUS
Ps4SdmaBatchBegin(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _Out_ PPS4_SDMA_BATCH Batch)
{
    PPS4_SDMA_ENGINE Eng;

    if (Batch == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Batch, sizeof(*Batch));

    if (Sdma == NULL || !Sdma->Initialized || Sdma->Gmc == NULL || !Sdma->Engine[0].Ready)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    Eng = &Sdma->Engine[0];
    KeAcquireSpinLock(&Eng->RingLock, &Batch->SavedIrql);
    if (!Sdma->Initialized || !Eng->Ready)
    {
        KeReleaseSpinLock(&Eng->RingLock, Batch->SavedIrql);
        return STATUS_DEVICE_NOT_READY;
    }

    if (!Ps4Gmc7AcquireDmaAdmission(Sdma->Gmc))
    {
        KeReleaseSpinLock(&Eng->RingLock, Batch->SavedIrql);
        return STATUS_DEVICE_NOT_READY;
    }

    Batch->Sdma = Sdma;
    Batch->Eng = Eng;
    Batch->SavedWptrBytes = Eng->WptrBytes;
    Batch->DmaAdmissionAcquired = TRUE;
    Batch->Active = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4SdmaBatchPollMemGe(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG GpuMcAddr,
    _In_ ULONG RefValue,
    _In_ BOOLEAN NonBlocking)
{
    if (Batch == NULL || !Batch->Active || Batch->Sdma == NULL || Batch->Eng == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    return Ps4SdmaEmitPollMemGeLocked(Batch->Sdma->Gmc,
                                      Batch->Eng,
                                      GpuMcAddr,
                                      RefValue,
                                      NonBlocking);
}

NTSTATUS
Ps4SdmaBatchCopyLinear(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONGLONG ByteCount,
    _In_ BOOLEAN NonBlocking)
{
    if (Batch == NULL || !Batch->Active || Batch->Sdma == NULL || Batch->Eng == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    return Ps4SdmaEmitCopyLinearLocked(Batch->Sdma->Gmc,
                                       Batch->Eng,
                                       DstMcAddr,
                                       SrcMcAddr,
                                       ByteCount,
                                       NonBlocking);
}

NTSTATUS
Ps4SdmaBatchCopy2D(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONGLONG SrcMcAddr,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG SrcX,
    _In_ ULONG SrcY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG BytesPerPixel,
    _In_ BOOLEAN NonBlocking)
{
    if (Batch == NULL || !Batch->Active || Batch->Sdma == NULL || Batch->Eng == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    return Ps4SdmaEmitCopy2DLocked(Batch->Sdma->Gmc,
                                   Batch->Eng,
                                   DstMcAddr,
                                   DstPitchBytes,
                                   DstX,
                                   DstY,
                                   SrcMcAddr,
                                   SrcPitchBytes,
                                   SrcX,
                                   SrcY,
                                   WidthPixels,
                                   HeightPixels,
                                   BytesPerPixel,
                                   NonBlocking);
}

NTSTATUS
Ps4SdmaBatchFillLinear(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG FillValue32,
    _In_ ULONGLONG ByteCount,
    _In_ BOOLEAN NonBlocking)
{
    if (Batch == NULL || !Batch->Active || Batch->Sdma == NULL || Batch->Eng == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    return Ps4SdmaEmitFillLinearLocked(Batch->Sdma->Gmc,
                                       Batch->Eng,
                                       DstMcAddr,
                                       FillValue32,
                                       ByteCount,
                                       NonBlocking);
}

NTSTATUS
Ps4SdmaBatchFill2D(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ ULONGLONG DstMcAddr,
    _In_ ULONG DstPitchBytes,
    _In_ ULONG DstX,
    _In_ ULONG DstY,
    _In_ ULONG WidthPixels,
    _In_ ULONG HeightPixels,
    _In_ ULONG FillValue32,
    _In_ BOOLEAN NonBlocking)
{
    if (Batch == NULL || !Batch->Active || Batch->Sdma == NULL || Batch->Eng == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    return Ps4SdmaEmitFill2DLocked(Batch->Sdma->Gmc,
                                   Batch->Eng,
                                   DstMcAddr,
                                   DstPitchBytes,
                                   DstX,
                                   DstY,
                                   WidthPixels,
                                   HeightPixels,
                                   FillValue32,
                                   NonBlocking);
}

NTSTATUS
Ps4SdmaBatchCommit(
    _Inout_ PPS4_SDMA_BATCH Batch,
    _In_ BOOLEAN NonBlocking,
    _Out_opt_ PULONGLONG OutFence)
{
    NTSTATUS Status;
    ULONGLONG Fence = 0ULL;

    if (Batch == NULL || !Batch->Active || Batch->Sdma == NULL || Batch->Eng == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Status = Ps4SdmaEmitFenceLocked(Batch->Sdma->Gmc,
                                    Batch->Eng,
                                    (Batch->Sdma->Ih != NULL && Batch->Sdma->Ih->Enabled),
                                    NonBlocking,
                                    &Fence);
    if (NT_SUCCESS(Status))
    {
        Ps4SdmaCommitRingLocked(Batch->Sdma->Gmc, Batch->Eng);
        Batch->Active = FALSE;
        if (Batch->DmaAdmissionAcquired)
        {
            Ps4Gmc7ReleaseDmaAdmission(Batch->Sdma->Gmc);
            Batch->DmaAdmissionAcquired = FALSE;
        }
        KeReleaseSpinLock(&Batch->Eng->RingLock, Batch->SavedIrql);
        if (OutFence != NULL)
        {
            *OutFence = Fence;
        }
        return STATUS_SUCCESS;
    }

    Batch->Eng->WptrBytes = Batch->SavedWptrBytes;
    Batch->Active = FALSE;
    if (Batch->DmaAdmissionAcquired)
    {
        Ps4Gmc7ReleaseDmaAdmission(Batch->Sdma->Gmc);
        Batch->DmaAdmissionAcquired = FALSE;
    }
    KeReleaseSpinLock(&Batch->Eng->RingLock, Batch->SavedIrql);
    return Status;
}

VOID
Ps4SdmaBatchAbort(
    _Inout_ PPS4_SDMA_BATCH Batch)
{
    if (Batch == NULL || !Batch->Active || Batch->Eng == NULL)
    {
        return;
    }

    Batch->Eng->WptrBytes = Batch->SavedWptrBytes;
    Batch->Active = FALSE;
    if (Batch->DmaAdmissionAcquired)
    {
        Ps4Gmc7ReleaseDmaAdmission(Batch->Sdma->Gmc);
        Batch->DmaAdmissionAcquired = FALSE;
    }
    KeReleaseSpinLock(&Batch->Eng->RingLock, Batch->SavedIrql);
}

NTSTATUS
Ps4SdmaSelfTest(
    _Inout_ PPS4_SDMA_STATE Sdma)
{
    PPS4_GMC7_STATE Gmc;
    PPS4_GPU_ALLOC VramAlloc, GttAlloc;
    PS4_SDMA_BATCH Batch;
    LARGE_INTEGER PerfFreq;
    LARGE_INTEGER StartTicks;
    ULONGLONG Fence = 0ULL;
    ULONG VerifyWord = 0UL;
    ULONG DurationUs = 0UL;
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (Sdma == NULL || !Sdma->Initialized || Sdma->Gmc == NULL || !Sdma->Engine[0].Ready)
    {
        return STATUS_DEVICE_NOT_READY;
    }

    Gmc = Sdma->Gmc;
    VramAlloc = &Gmc->SdmaSelfTestVram;
    GttAlloc = &Gmc->SdmaSelfTestResult;
    KeWaitForSingleObject(&Sdma->SelfTestLock, Executive, KernelMode, FALSE, NULL);
    StartTicks = KeQueryPerformanceCounter(&PerfFreq);

    /* Never reinitialize either page until the last submitted batch retired. */
    Fence = Sdma->SelfTestFence;
    if (Fence != 0)
    {
        Status = Ps4SdmaWaitFence(Sdma, Fence, 0);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }
    Sdma->SelfTestFence = 0ULL;
    Fence = 0;

    if (VramAlloc->Size == 0)
    {
        Status = Ps4Gmc7VramAlloc(Gmc, PS4_SDMA_SELFTEST_BYTES, PAGE_SIZE, TRUE, VramAlloc);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }
    if (GttAlloc->Size == 0)
    {
        Status = Ps4Gmc7GttAlloc(Gmc, PS4_SDMA_SELFTEST_BYTES, TRUE, GttAlloc);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }
    if (VramAlloc->CpuVa == NULL || GttAlloc->CpuVa == NULL)
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        goto Cleanup;
    }

    for (ULONG Index = 0; Index < PS4_SDMA_SELFTEST_BYTES / sizeof(ULONG); ++Index)
        ((volatile ULONG *)VramAlloc->CpuVa)[Index] = PS4_SDMA_SELFTEST_POISON;
    RtlZeroMemory(GttAlloc->CpuVa, PS4_SDMA_SELFTEST_BYTES);
    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gmc);

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    Status = (!Gmc->GartReady || Gmc->GartMdlInvalidationFailed) ?
        STATUS_DEVICE_NOT_READY : Ps4SdmaBatchBegin(Sdma, &Batch);
    if (NT_SUCCESS(Status))
    {
        Status = Ps4SdmaBatchFillLinear(&Batch, VramAlloc->GpuMcAddr, PS4_SDMA_SELFTEST_PATTERN,
                                      PS4_SDMA_SELFTEST_BYTES, FALSE);
        if (NT_SUCCESS(Status))
            Status = Ps4SdmaBatchCopyLinear(&Batch, GttAlloc->GpuMcAddr, VramAlloc->GpuMcAddr,
                                          PS4_SDMA_SELFTEST_BYTES, FALSE);
        if (NT_SUCCESS(Status))
            Status = Ps4SdmaBatchCommit(&Batch, FALSE, &Fence);
        else
            Ps4SdmaBatchAbort(&Batch);
    }
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    ASSERT(Fence != 0);
    Sdma->SelfTestFence = Fence;

    /* 3) Wait up to 250 ms for SDMA0 fence completion. */
    Status = Ps4SdmaWaitFence(Sdma, Fence, PS4_SDMA_SELFTEST_TIMEOUT_MS);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA self-test fence wait failed (0x%08lX, fence=%I64u)\n",
                (ULONG)Status, Fence);
        goto Cleanup;
    }

    KeMemoryBarrier();
    Ps4Gmc7FlushHdp(Gmc);

    /* 4) Verify all 1024 DWORDs in coherent GTT buffer equal 0xA55A1234. */
    {
        const volatile ULONG *GttWords = GttAlloc->CpuVa;
        ULONG WordCount = PS4_SDMA_SELFTEST_BYTES / sizeof(ULONG);
        ULONG Index;

        VerifyWord = GttWords[0];
        for (Index = 0UL; Index < WordCount; Index++)
        {
            ULONG Actual = GttWords[Index];
            if (Actual != PS4_SDMA_SELFTEST_PATTERN)
            {
                VerifyWord = Actual;
                Status = STATUS_DATA_ERROR;
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA self-test mismatch at dw[%lu]: got 0x%08lx expected 0x%08lx\n",
                        Index, Actual, PS4_SDMA_SELFTEST_PATTERN);
                break;
            }
        }
    }

Cleanup:
    DurationUs = (ULONG)Ps4SdmaElapsedUs(StartTicks, PerfFreq);
    Sdma->SelfTestStatus = Status;
    Sdma->SelfTestVerifyWord = VerifyWord;
    Sdma->SelfTestDurationUs = DurationUs;

    if (NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: SDMA self-test PASSED (word=0x%08lx, fence=%I64u, %lu us)\n",
                VerifyWord, Fence, DurationUs);
    }
    else
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA self-test FAILED (status=0x%08lX, word=0x%08lx, fence=%I64u, %lu us)\n",
                (ULONG)Status, VerifyWord, Fence, DurationUs);
    }

    KeReleaseMutex(&Sdma->SelfTestLock, FALSE);
    return Status;
}

NTSTATUS
Ps4SdmaRunStartupSelfTest(
    _Inout_ PPS4_SDMA_STATE Sdma)
{
    PPS4_GMC7_STATE Gmc = Sdma->Gmc;
    NTSTATUS Status = Ps4SdmaSelfTest(Sdma);
    NTSTATUS RecoveryStatus;

    if (NT_SUCCESS(Status) || Gmc->PciDeviceId != PS4_PCI_DEV_LIVERPOOL_2)
        return Status;

    /* No callers outside startup own these fences or have submitted work. */
    RecoveryStatus = Ps4SdmaStopStartupQueue(Sdma, 0);
    if (!NT_SUCCESS(RecoveryStatus) || Status != STATUS_IO_TIMEOUT)
        return Status;

    RecoveryStatus = Ps4SdmaCheckDrained(Sdma);
    if (NT_SUCCESS(RecoveryStatus))
        RecoveryStatus = Ps4Gmc7ConfirmGartTlb(Gmc);
    if (!NT_SUCCESS(RecoveryStatus))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA0 startup retry blocked (0x%08lx)\n", (ULONG)RecoveryStatus);
        return Status;
    }

    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA0 retrying startup after verified stop and GART invalidate\n");
    Ps4SdmaShutdown(Sdma);
    Status = Ps4SdmaInit(Sdma, Gmc);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = Ps4SdmaSelfTest(Sdma);
    if (!NT_SUCCESS(Status))
        (VOID)Ps4SdmaStopStartupQueue(Sdma, 0);
    return Status;
}

static NTSTATUS
Ps4SdmaWaitProbeCopy(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG Fence)
{
    NTSTATUS Status;

    ASSERT(Fence != 0);
    Status = Ps4SdmaWaitFence(Sdma, Fence, PS4_SDMA_SELFTEST_TIMEOUT_MS);
    if (NT_SUCCESS(Status))
    {
        KeMemoryBarrier();
        Ps4Gmc7FlushHdp(Sdma->Gmc);
    }
    return Status;
}

NTSTATUS
Ps4SdmaProbeCopyMc(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _In_ ULONGLONG SrcMc,
    _In_ ULONGLONG DstMc,
    _In_ ULONG Bytes,
    _Out_ PULONGLONG Fence)
{
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL && Bytes != 0);
    *Fence = 0;
    Ps4Gmc7FlushHdp(Sdma->Gmc);
    Status = Ps4SdmaCopyLinear(Sdma, DstMc, SrcMc, Bytes, Fence);
    return NT_SUCCESS(Status) ? Ps4SdmaWaitProbeCopy(Sdma, *Fence) : Status;
}

NTSTATUS
Ps4SdmaProbeCopyIb(
    _Inout_ PPS4_SDMA_STATE Sdma,
    _Out_writes_(8) PULONG Ib,
    _In_ ULONGLONG IbAddress,
    _In_ ULONGLONG SrcAddress,
    _In_ ULONGLONG DstAddress,
    _In_ ULONG VmId,
    _In_ BOOLEAN FlushVmInRing,
    _Out_ PULONGLONG Fence)
{
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    Ps4SdmaBuildCopyLinear(Ib, DstAddress, SrcAddress, PAGE_SIZE);
    Ib[PS4_SDMA_PKT_COPY_LINEAR_DWORDS] = PS4_SDMA_PACKET(PS4_SDMA_OPCODE_NOP, 0, 0);
    Ps4Gmc7FlushHdp(Sdma->Gmc);
    Status = Ps4SdmaSubmitIbInternal(Sdma, IbAddress, PS4_SDMA_PKT_COPY_LINEAR_DWORDS + 1,
                                     VmId, FlushVmInRing, Fence);
    return NT_SUCCESS(Status) ? Ps4SdmaWaitProbeCopy(Sdma, *Fence) : Status;
}

NTSTATUS
Ps4SdmaProbeGpuVa(
    _Inout_ PPS4_SDMA_STATE Sdma)
{
    const ULONGLONG IbVa = PAGE_SIZE, SrcVa = 2ULL * PAGE_SIZE, DstVa = 3ULL * PAGE_SIZE;
    const ULONG Patterns[] = {0xC19D5682UL, 0x5E31BA74UL};
    PPS4_GMC7_STATE Gmc;
    PPS4_GPU_ALLOC Vram, Result;
    ULONG VmIds[2] = {0}, PendingVm = 0, Pass = 0;
    ULONG *Ib;
    ULONGLONG Fence = 0;
    NTSTATUS Status;
    BOOLEAN KeepPages = FALSE;
    const CHAR *Stage = "allocate";

    /* Boot-only; neither test VM has been handed to a client. */
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (Sdma == NULL || !Sdma->Initialized || Sdma->Gmc == NULL)
        return STATUS_DEVICE_NOT_READY;
    Gmc = Sdma->Gmc;
    Vram = &Gmc->SdmaVmProbeVram;
    Result = &Gmc->SdmaVmProbeResult;
    if (Vram->Size != 0 || Result->Size != 0)
        return STATUS_DEVICE_BUSY;

    Status = Ps4Gmc7VramAlloc(Gmc, 3ULL * PAGE_SIZE, PAGE_SIZE, TRUE, Vram);
    if (!NT_SUCCESS(Status))
        goto Cleanup;
    Status = Ps4Gmc7GttAlloc(Gmc, PAGE_SIZE, TRUE, Result);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    Ib = Vram->CpuVa;
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(Patterns); ++Index)
    {
        volatile ULONG *Source = (volatile ULONG *)((PUCHAR)Vram->CpuVa + (Index + 1) * PAGE_SIZE);

        for (ULONG Word = 0; Word < PAGE_SIZE / sizeof(*Source); ++Word)
            Source[Word] = Patterns[Index] ^ Word;
        Stage = "bind";
        Status = Ps4Gmc7VmCreate(Gmc, &VmIds[Index]);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
        Stage = "map";
        Status = Ps4Gmc7VmMap(Gmc, VmIds[Index], IbVa, Vram, 0, PAGE_SIZE, PS4_GMC7_VM_PTE_READABLE);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
        Status = Ps4Gmc7VmMap(Gmc, VmIds[Index], SrcVa, Vram, (Index + 1) * PAGE_SIZE,
                              PAGE_SIZE, PS4_GMC7_VM_PTE_READABLE);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
        Status = Ps4Gmc7VmMap(Gmc, VmIds[Index], DstVa, Result, 0, PAGE_SIZE, PS4_GMC7_VM_PTE_WRITEABLE);
        if (!NT_SUCCESS(Status))
            goto Cleanup;
    }

    for (Pass = 0; Pass < 3; ++Pass)
    {
        ULONG VmId = VmIds[Pass % 2];
        ULONG Pattern = Patterns[Pass == 0 ? 0 : 1];
        const volatile ULONG *Data = Result->CpuVa;

        if (Pass == 2)
        {
            Stage = "remap";
            Status = Ps4Gmc7VmMap(Gmc, VmId, SrcVa, Vram, 2 * PAGE_SIZE,
                                  PAGE_SIZE, PS4_GMC7_VM_PTE_READABLE);
            if (!NT_SUCCESS(Status))
                goto Cleanup;
        }
        RtlZeroMemory(Result->CpuVa, PAGE_SIZE);
        Stage = "submit";
        Status = Ps4SdmaProbeCopyIb(Sdma, Ib, IbVa, SrcVa, DstVa, VmId, FALSE, &Fence);
        if (!NT_SUCCESS(Status))
        {
            if (Fence != 0)
            {
                Stage = "retire";
                PendingVm = VmId;
            }
            goto Cleanup;
        }
        Stage = "verify";
        for (ULONG Word = 0; Word < PAGE_SIZE / sizeof(*Data); ++Word)
        {
            if (Data[Word] != (Pattern ^ Word))
            {
                Status = STATUS_DATA_ERROR;
                goto Cleanup;
            }
        }
    }

Cleanup:
    if (PendingVm != 0)
    {
        KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
        Gmc->Vms[PendingVm].RootQuarantined = TRUE;
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        KeepPages = TRUE;
    }
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(VmIds); ++Index)
    {
        NTSTATUS DetachStatus;

        if (VmIds[Index] == 0 || VmIds[Index] == PendingVm)
            continue;
        DetachStatus = Ps4Gmc7VmDestroy(Gmc, VmIds[Index]);
        if (!NT_SUCCESS(DetachStatus))
        {
            KeepPages = TRUE;
            if (NT_SUCCESS(Status))
            {
                Status = DetachStatus;
                Stage = "detach";
            }
        }
    }
    if (!KeepPages)
    {
        Ps4Gmc7GttFree(Gmc, Result);
        Ps4Gmc7VramFree(Gmc, Vram);
    }
    if (NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: SDMA GPUVA probe PASSED: distinct VMIDs, full-page copy, remap, detach\n");
    else
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: SDMA GPUVA probe FAILED stage=%s pass=%lu fence=%I64u status=0x%08lx retained=%u\n",
                  Stage, Pass, Fence, (ULONG)Status, KeepPages);
    return Status;
}
