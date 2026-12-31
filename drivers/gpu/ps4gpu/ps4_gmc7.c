/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD CIK GMC v7.0 memory controller, GART, GPUVM, VRAM/GTT/WB
 *              allocators, MMIO/SMC helpers, and Liverpool SCLK unlock
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4_gmc7.h"
#include "ps4_log.h"
#include <ps4gpu_uapi.h>
#include <ps4/ps4gpu_model.h>

#define NDEBUG
#include <debug.h>

/* Pool tags (explicit 32-bit values avoid -Wfour-char-constants/-Wmultichar). */
#define PS4_GART_BMP_POOL_TAG                   0x62473450UL /* 'bG4P' */
#define PS4_GTT_POOL_TAG                        0x74473450UL /* 'tG4P' */
#define PS4_VM_POOL_TAG                         0x6D563450UL /* 'mV4P' */
#define PS4_GMC7_DMA_ADMISSION_SEALED           0x80000000UL
#define PS4_GMC7_DMA_ADMISSION_COUNT            0x7FFFFFFFUL

#define PS4_PCI_DEV_LIVERPOOL_0 PS4GPU_PCI_DEVICE_LIVERPOOL_FAT
#define PS4_PCI_DEV_LIVERPOOL_2 PS4GPU_PCI_DEVICE_LIVERPOOL_PLUS
#define PS4_PCI_DEV_LIVERPOOL_3 PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH
#define PS4_PCI_DEV_GLADIUS     PS4GPU_PCI_DEVICE_GLADIUS

BOOLEAN
Ps4Gmc7AcquireDmaAdmission(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    LONG Previous;

    if (Gmc == NULL || Gmc->GartMdlInvalidationFailed)
        return FALSE;

    for (;;)
    {
        Previous = InterlockedCompareExchange(&Gmc->DmaAdmissionState, 0, 0);
        if (((ULONG)Previous & PS4_GMC7_DMA_ADMISSION_SEALED) != 0 ||
            ((ULONG)Previous & PS4_GMC7_DMA_ADMISSION_COUNT) ==
                PS4_GMC7_DMA_ADMISSION_COUNT)
        {
            return FALSE;
        }
        if (InterlockedCompareExchange(&Gmc->DmaAdmissionState,
                                       Previous + 1,
                                       Previous) == Previous)
        {
            KeMemoryBarrier();
            if (Gmc->GartMdlInvalidationFailed)
            {
                Ps4Gmc7ReleaseDmaAdmission(Gmc);
                return FALSE;
            }
            return TRUE;
        }
    }
}

VOID
Ps4Gmc7ReleaseDmaAdmission(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    LONG Previous = InterlockedCompareExchange(
        &Gmc->DmaAdmissionState, 0, 0);

    ASSERT(((ULONG)Previous & PS4_GMC7_DMA_ADMISSION_COUNT) != 0);
    KeMemoryBarrier();
    (VOID)InterlockedDecrement(&Gmc->DmaAdmissionState);
}

BOOLEAN
Ps4Gmc7SealDmaAdmission(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    LARGE_INTEGER Delay;
    ULONGLONG Deadline;
    LONG Previous;

    if (Gmc == NULL || Gmc->GartMdlInvalidationFailed ||
        KeGetCurrentIrql() != PASSIVE_LEVEL)
    {
        return FALSE;
    }

    for (;;)
    {
        Previous = InterlockedCompareExchange(&Gmc->DmaAdmissionState, 0, 0);
        if (((ULONG)Previous & PS4_GMC7_DMA_ADMISSION_SEALED) != 0)
            return FALSE;
        if (InterlockedCompareExchange(
                &Gmc->DmaAdmissionState,
                (LONG)((ULONG)Previous | PS4_GMC7_DMA_ADMISSION_SEALED),
                Previous) == Previous)
        {
            break;
        }
    }

    Deadline = KeQueryInterruptTime() + 10000000ULL;
    Delay.QuadPart = -1000LL;
    for (;;)
    {
        ULONG Count = (ULONG)InterlockedCompareExchange(
                          &Gmc->DmaAdmissionState, 0, 0) &
                      PS4_GMC7_DMA_ADMISSION_COUNT;
        if (Count == 0)
        {
            KeMemoryBarrier();
            return TRUE;
        }
        if (KeQueryInterruptTime() >= Deadline)
        {
            Gmc->GartMdlInvalidationFailed = TRUE;
            KeMemoryBarrier();
            Ps4GpuLog(Ps4GpuLogError,
                      "ps4gpu: DMA admission did not drain before GART mutation\n");
            return FALSE;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }
}

VOID
Ps4Gmc7UnsealDmaAdmission(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    LONG Previous = InterlockedCompareExchange(
        &Gmc->DmaAdmissionState, 0, 0);

    ASSERT((ULONG)Previous == PS4_GMC7_DMA_ADMISSION_SEALED);
    ASSERT(!Gmc->GartMdlInvalidationFailed);
    KeMemoryBarrier();
    if (InterlockedCompareExchange(&Gmc->DmaAdmissionState,
                                   0,
                                   (LONG)PS4_GMC7_DMA_ADMISSION_SEALED) !=
        (LONG)PS4_GMC7_DMA_ADMISSION_SEALED)
    {
        Gmc->GartMdlInvalidationFailed = TRUE;
        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: DMA admission state changed while GART mutation completed\n");
    }
}

/* GMC v7.0 address space and allocator constants. */
#define PS4_GMC7_MIN_MMIO_LENGTH                0x6000UL
#define PS4_GMC7_MC_ADDR_LIMIT                  (1ULL << 40)
#ifndef PS4_GMC7_PAGE_ADDR_MASK
#define PS4_GMC7_PAGE_ADDR_MASK                 0x000000FFFFFFF000ULL
#endif
#define PS4_GMC7_BOOT_RESERVE_BYTES             (1ULL * 1024ULL * 1024ULL)
#define PS4_GMC7_GART_ALIGN_BYTES               (16ULL * 1024ULL * 1024ULL)
#define PS4_GMC7_GTT_CONTIG_THRESHOLD           (64ULL * 1024ULL)
#define PS4_GMC7_VM_FRAGMENT_SIZE               9UL
/* CIK minimum VM aperture used by gmc_v7_0_sw_init; probe VMID only. */
#define PS4_UVD_PROBE_VA_BYTES                  (64ULL << 30)
#define PS4_UVD_PROBE_VA_PAGES                  (PS4_UVD_PROBE_VA_BYTES >> PAGE_SHIFT)

/* BIF / MMIO / SMC / SRBM / HDP DWORD register offsets (CIK). */
#define mmMM_INDEX                              0x0000UL
#define mmMM_DATA                               0x0001UL
#define mmMM_INDEX_HI                           0x0006UL
#define mmSMC_IND_INDEX_0                       0x0080UL
#define mmSMC_IND_DATA_0                        0x0081UL
#define mmSRBM_STATUS                           0x0394UL
#define mmHDP_HOST_PATH_CNTL                    0x0B00UL
#define mmHDP_MISC_CNTL                         0x0BD3UL
#define mmHDP_MEM_COHERENCY_FLUSH_CNTL          0x1520UL
#define mmBIF_FB_EN                             0x1524UL
#define mmHDP_REG_COHERENCY_FLUSH_CNTL          0x1528UL
#define mmGARLIC_FLUSH_REQ                     0x1412UL /* CIK BIF 4.1 */
#define GARLIC_FLUSH_REQ__FLUSH_REQ_MASK        0x00000001UL

#define SRBM_STATUS__VMC_BUSY_MASK              0x00000100UL
#define SRBM_STATUS__MCB_BUSY_MASK              0x00000200UL
#define SRBM_STATUS__MCB_NON_DISPLAY_BUSY_MASK  0x00000400UL
#define SRBM_STATUS__MCC_BUSY_MASK              0x00000800UL
#define SRBM_STATUS__MCD_BUSY_MASK              0x00001000UL
#define SRBM_STATUS_MC_BUSY_MASK \
    (SRBM_STATUS__VMC_BUSY_MASK | SRBM_STATUS__MCB_BUSY_MASK | \
     SRBM_STATUS__MCB_NON_DISPLAY_BUSY_MASK | SRBM_STATUS__MCC_BUSY_MASK | \
     SRBM_STATUS__MCD_BUSY_MASK)

#define HDP_MISC_CNTL__FLUSH_INVALIDATE_CACHE_MASK 0x00000001UL
#define BIF_FB_EN__FB_READ_EN_MASK              0x00000001UL
#define BIF_FB_EN__FB_WRITE_EN_MASK             0x00000002UL

/* GMC v7.1 / VM DWORD register offsets (verified from gmc_7_1_d.h). */
#define mmVM_L2_CNTL                            0x0500UL
#define mmVM_L2_CNTL2                           0x0501UL
#define mmVM_L2_CNTL3                           0x0502UL
#define mmVM_CONTEXT0_CNTL                      0x0504UL
#define mmVM_CONTEXT1_CNTL                      0x0505UL
#define mmVM_CONTEXT0_CNTL2                     0x050CUL
#define mmVM_CONTEXT1_CNTL2                     0x050DUL
#define mmVM_CONTEXT8_PAGE_TABLE_BASE_ADDR      0x050EUL
#define mmVM_CONTEXT8_PAGE_TABLE_START_ADDR     0x0516UL
#define mmVM_INVALIDATE_REQUEST                 0x051EUL
#define mmVM_INVALIDATE_RESPONSE                0x051FUL
#define mmVM_CONTEXT8_PAGE_TABLE_END_ADDR       0x0524UL
#define mmVM_CONTEXTS_DISABLE                   0x0535UL
#define VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_1_MASK 0x00000002UL
#define VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_2_MASK 0x00000004UL
#define mmVM_CONTEXT1_PROTECTION_FAULT_STATUS   0x0537UL
#define mmVM_CONTEXT1_PROTECTION_FAULT_MCCLIENT 0x0539UL
#define mmVM_CONTEXT1_PROTECTION_FAULT_ADDR     0x053FUL
#define mmVM_CONTEXT0_PROTECTION_FAULT_DEFAULT_ADDR 0x0546UL
#define mmVM_CONTEXT1_PROTECTION_FAULT_DEFAULT_ADDR 0x0547UL
#define mmVM_CONTEXT0_PAGE_TABLE_BASE_ADDR      0x054FUL
#define mmVM_CONTEXT1_PAGE_TABLE_BASE_ADDR      0x0550UL
#define mmVM_CONTEXT0_PAGE_TABLE_START_ADDR     0x0557UL
#define mmVM_CONTEXT1_PAGE_TABLE_START_ADDR     0x0558UL
#define mmVM_CONTEXT0_PAGE_TABLE_END_ADDR       0x055FUL
#define mmVM_CONTEXT1_PAGE_TABLE_END_ADDR       0x0560UL
#define mmVM_CONTEXT_EXTRA_575                  0x0575UL
#define mmVM_CONTEXT_EXTRA_576                  0x0576UL
#define mmVM_CONTEXT_EXTRA_577                  0x0577UL

#define mmMC_VM_FB_LOCATION                     0x0809UL
#define mmMC_VM_FB_OFFSET                       0x081AUL
#define mmMC_VM_AGP_TOP                         0x080AUL
#define mmMC_VM_AGP_BOT                         0x080BUL
#define mmMC_VM_AGP_BASE                        0x080CUL
#define mmMC_VM_SYSTEM_APERTURE_LOW_ADDR        0x080DUL
#define mmMC_VM_SYSTEM_APERTURE_HIGH_ADDR       0x080EUL
#define mmMC_VM_SYSTEM_APERTURE_DEFAULT_ADDR    0x080FUL
#define mmMC_VM_MX_L1_TLB_CNTL                  0x0819UL

/* GMC v7.1 bitfield masks and shifts (verified from gmc_7_1_sh_mask.h). */
#define MC_VM_MX_L1_TLB_CNTL__ENABLE_L1_TLB_MASK                    0x00000001UL
#define MC_VM_MX_L1_TLB_CNTL__ENABLE_L1_FRAGMENT_PROCESSING_MASK    0x00000002UL
#define MC_VM_MX_L1_TLB_CNTL__SYSTEM_ACCESS_MODE_MASK               0x00000018UL
#define MC_VM_MX_L1_TLB_CNTL__SYSTEM_ACCESS_MODE__SHIFT             3U
#define MC_VM_MX_L1_TLB_CNTL__SYSTEM_APERTURE_UNMAPPED_ACCESS_MASK  0x00000020UL
#define MC_VM_MX_L1_TLB_CNTL__ENABLE_ADVANCED_DRIVER_MODEL_MASK     0x00000040UL

#define VM_L2_CNTL__ENABLE_L2_CACHE_MASK                            0x00000001UL
#define VM_L2_CNTL__ENABLE_L2_FRAGMENT_PROCESSING_MASK              0x00000002UL
#define VM_L2_CNTL__ENABLE_L2_PTE_CACHE_LRU_UPDATE_BY_WRITE_MASK    0x00000200UL
#define VM_L2_CNTL__ENABLE_L2_PDE0_CACHE_LRU_UPDATE_BY_WRITE_MASK   0x00000400UL
#define VM_L2_CNTL__ENABLE_DEFAULT_PAGE_OUT_TO_SYSTEM_MEMORY_MASK   0x00000800UL
#define VM_L2_CNTL__EFFECTIVE_L2_QUEUE_SIZE_MASK                    0x00038000UL
#define VM_L2_CNTL__EFFECTIVE_L2_QUEUE_SIZE__SHIFT                  15U
#define VM_L2_CNTL__CONTEXT1_IDENTITY_ACCESS_MODE_MASK              0x00180000UL
#define VM_L2_CNTL__CONTEXT1_IDENTITY_ACCESS_MODE__SHIFT            19U

#define VM_L2_CNTL2__INVALIDATE_ALL_L1_TLBS_MASK                    0x00000001UL
#define VM_L2_CNTL2__INVALIDATE_L2_CACHE_MASK                       0x00000002UL

#define VM_L2_CNTL3__BANK_SELECT_MASK                               0x0000003FUL
#define VM_L2_CNTL3__BANK_SELECT__SHIFT                             0U
#define VM_L2_CNTL3__L2_CACHE_BIGK_FRAGMENT_SIZE_MASK               0x000F8000UL
#define VM_L2_CNTL3__L2_CACHE_BIGK_FRAGMENT_SIZE__SHIFT             15U
#define VM_L2_CNTL3__L2_CACHE_BIGK_ASSOCIATIVITY_MASK               0x00100000UL

#define VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK                        0x00000001UL
#define VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH_MASK                      0x00000006UL
#define VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH__SHIFT                    1U
#define VM_CONTEXT_CNTL__RANGE_PROTECTION_FAULT_ENABLE_DEFAULT_MASK 0x00000010UL
#define VM_CONTEXT_CNTL__DUMMY_PAGE_PROTECTION_FAULT_ENABLE_DEFAULT_MASK 0x00000080UL
#define VM_CONTEXT_CNTL__PDE0_PROTECTION_FAULT_ENABLE_DEFAULT_MASK  0x00000400UL
#define VM_CONTEXT_CNTL__VALID_PROTECTION_FAULT_ENABLE_DEFAULT_MASK 0x00002000UL
#define VM_CONTEXT_CNTL__READ_PROTECTION_FAULT_ENABLE_DEFAULT_MASK  0x00010000UL
#define VM_CONTEXT_CNTL__WRITE_PROTECTION_FAULT_ENABLE_DEFAULT_MASK 0x00080000UL
#define VM_CONTEXT_CNTL__PAGE_TABLE_BLOCK_SIZE_MASK                 0x0F000000UL
#define VM_CONTEXT_CNTL__PAGE_TABLE_BLOCK_SIZE__SHIFT               24U

#define VM_CONTEXT1_FAULT_DEFAULTS_MASK \
    (VM_CONTEXT_CNTL__RANGE_PROTECTION_FAULT_ENABLE_DEFAULT_MASK | \
     VM_CONTEXT_CNTL__DUMMY_PAGE_PROTECTION_FAULT_ENABLE_DEFAULT_MASK | \
     VM_CONTEXT_CNTL__PDE0_PROTECTION_FAULT_ENABLE_DEFAULT_MASK | \
     VM_CONTEXT_CNTL__VALID_PROTECTION_FAULT_ENABLE_DEFAULT_MASK | \
     VM_CONTEXT_CNTL__READ_PROTECTION_FAULT_ENABLE_DEFAULT_MASK | \
     VM_CONTEXT_CNTL__WRITE_PROTECTION_FAULT_ENABLE_DEFAULT_MASK)

/* Liverpool SMC indirect registers & fuses (MIT liverpool_clk.c). */
#define PS4_SMC_LIVERPOOL_FUSE_BASE             0xC0100000UL
#define PS4_SMC_VDDNB_REQUEST                   0xC0200090UL
#define PS4_SMC_VDDNB_STATUS                    0xC0200094UL
#define PS4_SMC_GCK_SCLK_FUSES                  0xC0500004UL
#define PS4_SMC_GCK_SPLL_FUSES                  0xC050002CUL
#define PS4_SMC_CG_SCLK_CNTL                    0xC050008CUL
#define PS4_SMC_CG_SCLK_STATUS                  0xC0500090UL
#define PS4_SMC_CG_SPLL_FUNC_CNTL               0xC0500100UL
#define PS4_SMC_CG_SPLL_FUNC_CNTL_3             0xC0500108UL
#define PS4_SMC_CG_SPLL_STATUS                  0xC0500114UL
#define PS4_SMC_SCLK_STARTUP_DID                0xE000304CUL
#define PS4_REG_DENTIST_DISPCLK_CNTL            (0x0490UL / 4UL)

#define PS4_GCK_SCLK_FUSES_STARTUP_DID_MASK     0x0000007FUL
#define PS4_GCK_SPLL_FUSES_STARTUP_SHIFT        1U
#define PS4_GCK_SPLL_FUSES_STARTUP_MASK         (0x3FUL << 1)
#define PS4_GCK_SPLL_FUSES_MAX_SHIFT            7U
#define PS4_GCK_SPLL_FUSES_MAX_MASK             (0x3FUL << 7)

#define PS4_SCLK_DIVIDER_MASK                   0x0000007FUL
#define PS4_SCLK_DIRCNTL_EN                     (1UL << 8)
#define PS4_SCLK_DIRCNTL_TOG                    (1UL << 9)
#define PS4_SCLK_DIRCNTL_DIV_SHIFT              10U
#define PS4_SCLK_DIRCNTL_DIV_MASK               (0x7FUL << 10)

#define PS4_SCLK_STATUS_DONE                    (1UL << 0)
#define PS4_SCLK_DIRCNTL_DONE_TOG               (1UL << 3)

#define PS4_SPLL_PDIVA_SHIFT                    20U
#define PS4_SPLL_PDIVA_MASK                     (0x7FUL << 20)
#define PS4_SPLL_FB_DIV_MASK                    0x03FFFFFFUL
#define PS4_SPLL_UNLOCK_STICKY                  (1UL << 7)

#define PS4_LIVERPOOL_SCLK_LEVELS               5UL
#define PS4_LIVERPOOL_VID_MIN                   0x58UL
#define PS4_LIVERPOOL_VID_MAX                   0x74UL
#define PS4_LIVERPOOL_TARGET_DIRCNTL_DID        1UL
#define PS4_LIVERPOOL_POLL_US                   10UL
#define PS4_LIVERPOOL_POLL_ITERS                1000UL

/* Serializes MM_INDEX/MM_DATA and SMC_IND_INDEX_0/SMC_IND_DATA_0 pairs. */
static KSPIN_LOCK g_Ps4IndirectRegLock = 0;

VOID
Ps4Gmc7AcquireIndirectAccess(
    _Out_ PKIRQL OldIrql)
{
    KeAcquireSpinLock(&g_Ps4IndirectRegLock, OldIrql);
}

VOID
Ps4Gmc7ReleaseIndirectAccess(
    _In_ KIRQL OldIrql)
{
    KeReleaseSpinLock(&g_Ps4IndirectRegLock, OldIrql);
}

/* -------------------------------------------------------------------------
 * Register & SMC Indirect Accessors
 * ------------------------------------------------------------------------- */

ULONG
Ps4RegRead32(
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ ULONG RegDword)
{
    ULONGLONG ByteOffset;
    KIRQL OldIrql;
    ULONG Value;

    if (MmioBase == NULL)
        return 0;

    ByteOffset = (ULONGLONG)RegDword * 4ULL;
    if (ByteOffset + 4ULL <= (ULONGLONG)MmioLength)
        return READ_REGISTER_ULONG((volatile ULONG *)(MmioBase + ByteOffset));

    if (MmioLength < 8UL || ByteOffset > 0x7FFFFFFCULL)
        return 0;

    KeAcquireSpinLock(&g_Ps4IndirectRegLock, &OldIrql);
    if (MmioLength >= ((mmMM_INDEX_HI + 1UL) * 4UL))
        WRITE_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmMM_INDEX_HI * 4UL)), 0);
    WRITE_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmMM_INDEX * 4UL)), (ULONG)ByteOffset);
    (void)READ_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmMM_INDEX * 4UL)));
    Value = READ_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmMM_DATA * 4UL)));
    KeReleaseSpinLock(&g_Ps4IndirectRegLock, OldIrql);

    return Value;
}

VOID
Ps4RegWrite32(
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ ULONG RegDword,
    _In_ ULONG Value)
{
    ULONGLONG ByteOffset;
    KIRQL OldIrql;

    if (MmioBase == NULL)
        return;

    ByteOffset = (ULONGLONG)RegDword * 4ULL;
    if (ByteOffset + 4ULL <= (ULONGLONG)MmioLength)
    {
        WRITE_REGISTER_ULONG((volatile ULONG *)(MmioBase + ByteOffset), Value);
        return;
    }

    if (MmioLength < 8UL || ByteOffset > 0x7FFFFFFCULL)
        return;

    KeAcquireSpinLock(&g_Ps4IndirectRegLock, &OldIrql);
    if (MmioLength >= ((mmMM_INDEX_HI + 1UL) * 4UL))
        WRITE_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmMM_INDEX_HI * 4UL)), 0);
    WRITE_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmMM_INDEX * 4UL)), (ULONG)ByteOffset);
    (void)READ_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmMM_INDEX * 4UL)));
    WRITE_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmMM_DATA * 4UL)), Value);
    KeReleaseSpinLock(&g_Ps4IndirectRegLock, OldIrql);
}

ULONG
Ps4SmcRead32(
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ ULONG SmcRegAddr)
{
    KIRQL OldIrql;
    ULONG Value;

    if (MmioBase == NULL || MmioLength < ((mmSMC_IND_DATA_0 + 1UL) * 4UL))
        return 0;

    KeAcquireSpinLock(&g_Ps4IndirectRegLock, &OldIrql);
    WRITE_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmSMC_IND_INDEX_0 * 4UL)), SmcRegAddr);
    (void)READ_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmSMC_IND_INDEX_0 * 4UL)));
    Value = READ_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmSMC_IND_DATA_0 * 4UL)));
    KeReleaseSpinLock(&g_Ps4IndirectRegLock, OldIrql);

    return Value;
}

VOID
Ps4SmcWrite32(
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ ULONG SmcRegAddr,
    _In_ ULONG Value)
{
    KIRQL OldIrql;

    if (MmioBase == NULL || MmioLength < ((mmSMC_IND_DATA_0 + 1UL) * 4UL))
        return;

    KeAcquireSpinLock(&g_Ps4IndirectRegLock, &OldIrql);
    WRITE_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmSMC_IND_INDEX_0 * 4UL)), SmcRegAddr);
    (void)READ_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmSMC_IND_INDEX_0 * 4UL)));
    WRITE_REGISTER_ULONG((volatile ULONG *)(MmioBase + (mmSMC_IND_DATA_0 * 4UL)), Value);
    KeReleaseSpinLock(&g_Ps4IndirectRegLock, OldIrql);
}

/* -------------------------------------------------------------------------
 * Internal Hardware Helpers
 * ------------------------------------------------------------------------- */

static __inline ULONG
Ps4VmBaseReg(
    _In_ ULONG VmId)
{
    return (VmId < 8UL)
        ? (mmVM_CONTEXT0_PAGE_TABLE_BASE_ADDR + VmId)
        : (mmVM_CONTEXT8_PAGE_TABLE_BASE_ADDR + (VmId - 8UL));
}

static __inline ULONG
Ps4VmStartReg(_In_ ULONG VmId)
{
    return (VmId < 8UL)
        ? (mmVM_CONTEXT0_PAGE_TABLE_START_ADDR + VmId)
        : (mmVM_CONTEXT8_PAGE_TABLE_START_ADDR + (VmId - 8UL));
}

VOID
Ps4Gmc7VmFlushRegisters(
    _In_ ULONG VmId,
    _Out_ PULONG BaseRegister,
    _Out_ PULONG InvalidateRegister)
{
    ASSERT(VmId != 0 && VmId < PS4_GMC7_MAX_VMIDS);
    *BaseRegister = Ps4VmBaseReg(VmId);
    *InvalidateRegister = mmVM_INVALIDATE_REQUEST;
}

static __inline ULONG
Ps4VmEndReg(_In_ ULONG VmId)
{
    return (VmId < 8UL)
        ? (mmVM_CONTEXT0_PAGE_TABLE_END_ADDR + VmId)
        : (mmVM_CONTEXT8_PAGE_TABLE_END_ADDR + (VmId - 8UL));
}

static __inline ULONGLONG
Ps4Gmc7MakeDummyPte(
    _In_ ULONGLONG DummyPagePhys)
{
    return (DummyPagePhys & PS4_GMC7_PAGE_ADDR_MASK) |
           PS4_GMC7_VM_PTE_VALID |
           PS4_GMC7_VM_PTE_SYSTEM |
           PS4_GMC7_VM_PTE_SNOOPED |
           PS4_GMC7_VM_PTE_READABLE |
           PS4_GMC7_VM_PTE_WRITEABLE;
}

static BOOLEAN
Ps4Gmc7WaitForMcIdle(
    _In_ PPS4_GMC7_STATE Gmc)
{
    ULONG Iter;

    for (Iter = 0; Iter < 200UL; Iter++)
    {
        ULONG Status = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmSRBM_STATUS);
        if ((Status & SRBM_STATUS_MC_BUSY_MASK) == 0)
            return TRUE;
        KeStallExecutionProcessor(10);
    }

    return FALSE;
}

/* -------------------------------------------------------------------------
 * Liverpool SCLK 800 MHz Unlock (MIT liverpool_clk.c logic)
 * ------------------------------------------------------------------------- */

static ULONG
Ps4LiverpoolFuseRead(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG Block,
    _In_ ULONG Bit,
    _In_ ULONG Width)
{
    ULONG Reg = PS4_SMC_LIVERPOOL_FUSE_BASE | (Block << 12) | ((Bit >> 5) * 4UL);
    ULONG Shift = Bit & 31UL;
    ULONGLONG Val = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, Reg);

    if (Shift + Width > 32UL)
        Val |= ((ULONGLONG)Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, Reg + 4UL)) << 32;

    return (ULONG)((Val >> Shift) & ((1ULL << Width) - 1ULL));
}

static ULONG
Ps4LiverpoolDidClock10Khz(
    _In_ ULONG Did)
{
    if (Did < 8UL)
        return 80000UL;
    if (Did < 0x40UL)
        return 1280000UL / Did;
    if (Did < 0x60UL)
        return 320000UL / (16UL + ((Did - 0x40UL) / 2UL));
    if (Did < 0x7FUL)
        return 320000UL / (Did - 0x40UL);
    return 2500UL;
}

static ULONG
Ps4LiverpoolClockLevel(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG Block,
    _In_ ULONG Bit,
    _In_ ULONG Levels,
    _In_ ULONG Did)
{
    ULONG Clock = Ps4LiverpoolDidClock10Khz(Did);
    ULONG k;

    for (k = 0; k + 1UL < Levels; k++)
    {
        ULONG FuseDid = Ps4LiverpoolFuseRead(Gmc, Block, Bit + (7UL * k), 7UL);
        if (Clock <= Ps4LiverpoolDidClock10Khz(FuseDid))
            break;
    }

    return k;
}

static ULONG
Ps4LiverpoolVidForClocks(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG SclkDid)
{
    static const struct
    {
        ULONG Reg;
        ULONG Block;
        ULONG BitSlim;
        ULONG BitEarly;
    } Clocks[] = {
        { 0xC05000DCUL, 4UL, 0x3E3UL, 0x3C2UL },
        { 0xC050009CUL, 7UL, 0x3B8UL, 0x3B8UL },
        { 0xC05000ACUL, 4UL, 0x3C7UL, 0x3A6UL },
        { 0xC0500094UL, 7UL, 0x398UL, 0x398UL },
        { 0xC05000E4UL, 4UL, 0x3FFUL, 0x3DEUL },
        { 0xC05000A4UL, 7UL, 0x3D4UL, 0x3D4UL },
    };
    BOOLEAN IsSlim = (Gmc->PciDeviceId == PS4_PCI_DEV_LIVERPOOL_3);
    ULONG Level;
    ULONG i;
    ULONG DispDid;
    ULONG Sel;

    Level = Ps4LiverpoolClockLevel(Gmc, 7UL, 0x349UL, PS4_LIVERPOOL_SCLK_LEVELS, SclkDid);
    for (i = 0; i < RTL_NUMBER_OF(Clocks); i++)
    {
        ULONG CurDid = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, Clocks[i].Reg) &
                       PS4_SCLK_DIVIDER_MASK;
        ULONG k = Ps4LiverpoolClockLevel(Gmc,
                                         Clocks[i].Block,
                                         IsSlim ? Clocks[i].BitSlim : Clocks[i].BitEarly,
                                         4UL,
                                         CurDid);
        if (k > Level)
            Level = k;
    }

    DispDid = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_REG_DENTIST_DISPCLK_CNTL) &
              PS4_SCLK_DIVIDER_MASK;
    {
        ULONG k = Ps4LiverpoolClockLevel(Gmc, 7UL, 0x37CUL, 4UL, DispDid);
        if (k > Level)
            Level = k;
    }

    Sel = Ps4LiverpoolFuseRead(Gmc, 7UL, 0x33FUL + (2UL * Level), 2UL);
    return Ps4LiverpoolFuseRead(Gmc, 4UL, 0x33UL + (8UL * Sel), 8UL);
}

static BOOLEAN
Ps4LiverpoolPollSmcBit0(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG SmcReg,
    _In_ ULONG MaxIters)
{
    ULONG i;

    for (i = 0; i < MaxIters; i++)
    {
        if ((Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, SmcReg) & 1UL) != 0)
            return TRUE;
        KeStallExecutionProcessor(PS4_LIVERPOOL_POLL_US);
    }

    return FALSE;
}

NTSTATUS
Ps4ClkUnlockLiverpool(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    ULONG SpllFuses;
    ULONG SclkFuses;
    ULONG SpllCntl;
    ULONG SpllFb;
    ULONG SpllStatus;
    ULONG Cntl;
    ULONG StatusReg;
    ULONG StartupDid;
    ULONG SclkStartupDid;
    ULONG CurrentDid;
    ULONG DirCntlDiv;
    ULONG SpllPdiva;
    ULONG SpllFbDiv;
    ULONG TopDid;
    ULONG CurrentMhz;
    ULONG MaxMhz;
    ULONG CurrentVid;
    ULONG TargetVid = 0;
    BOOLEAN HaveValidTop;
    BOOLEAN HaveValidVid = FALSE;
    BOOLEAN ExpectedDoneTog;
    ULONG i;

    if (Gmc == NULL || Gmc->MmioBase == NULL)
        return STATUS_INVALID_PARAMETER;

    Gmc->ClkUnlocked = FALSE;
    Gmc->SclkMhz = 0;

    if (Gmc->PciDeviceId == PS4_PCI_DEV_GLADIUS)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: Gladius (0x9924) detected; skipping Liverpool SCLK/SPLL unlock\n");
        return STATUS_SUCCESS;
    }

    if (Gmc->PciDeviceId != PS4_PCI_DEV_LIVERPOOL_0 &&
        Gmc->PciDeviceId != PS4_PCI_DEV_LIVERPOOL_2 &&
        Gmc->PciDeviceId != PS4_PCI_DEV_LIVERPOOL_3)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: unknown PCI device 0x%04x; skipping Liverpool SCLK unlock\n",
                (unsigned int)Gmc->PciDeviceId);
        return STATUS_SUCCESS;
    }

    SpllFuses      = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_GCK_SPLL_FUSES);
    SclkFuses      = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_GCK_SCLK_FUSES);
    SpllCntl       = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SPLL_FUNC_CNTL);
    SpllFb         = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SPLL_FUNC_CNTL_3);
    SpllStatus     = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SPLL_STATUS);
    SclkStartupDid = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_SCLK_STARTUP_DID) &
                     PS4_SCLK_DIVIDER_MASK;
    Cntl           = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SCLK_CNTL);
    CurrentVid     = (Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_VDDNB_STATUS) >> 1) &
                     0xFFUL;

    if (Cntl == 0xFFFFFFFFUL && SpllFuses == 0xFFFFFFFFUL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: Liverpool SMC indirect reads returned 0xFFFFFFFF; skipping SCLK unlock\n");
        return STATUS_SUCCESS;
    }

    StartupDid  = SclkFuses & PS4_GCK_SCLK_FUSES_STARTUP_DID_MASK;
    CurrentDid  = Cntl & PS4_SCLK_DIVIDER_MASK;
    DirCntlDiv  = (Cntl & PS4_SCLK_DIRCNTL_DIV_MASK) >> PS4_SCLK_DIRCNTL_DIV_SHIFT;
    SpllPdiva   = (SpllCntl & PS4_SPLL_PDIVA_MASK) >> PS4_SPLL_PDIVA_SHIFT;
    SpllFbDiv   = SpllFb & PS4_SPLL_FB_DIV_MASK;

    TopDid = Ps4LiverpoolFuseRead(Gmc,
                                  7UL,
                                  0x349UL + (7UL * (PS4_LIVERPOOL_SCLK_LEVELS - 1UL)),
                                  7UL);
    HaveValidTop = (TopDid >= 8UL && TopDid <= 0x3FUL);
    CurrentMhz = Ps4LiverpoolDidClock10Khz(CurrentDid) / 100UL;
    MaxMhz = HaveValidTop ? (12800UL / TopDid) : 800UL;
    Gmc->SclkMhz = CurrentMhz;

    if (HaveValidTop)
    {
        ULONG TargetDid = (CurrentDid < TopDid) ? CurrentDid : TopDid;
        TargetVid = Ps4LiverpoolVidForClocks(Gmc, TargetDid);
        HaveValidVid = (TargetVid >= PS4_LIVERPOOL_VID_MIN && TargetVid <= PS4_LIVERPOOL_VID_MAX);
    }

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: Liverpool CLK: SPLL startup_id=%lu max_id=%lu pdiva=%lu fbdiv=0x%lx "
            "SCLK startup_did=%lu cur_did=%lu(%lu MHz) top_did=%lu(%lu MHz) "
            "cntl=0x%08lx vid=0x%02lx/0x%02lx\n",
            (SpllFuses & PS4_GCK_SPLL_FUSES_STARTUP_MASK) >> PS4_GCK_SPLL_FUSES_STARTUP_SHIFT,
            (SpllFuses & PS4_GCK_SPLL_FUSES_MAX_MASK) >> PS4_GCK_SPLL_FUSES_MAX_SHIFT,
            SpllPdiva,
            SpllFbDiv,
            StartupDid,
            CurrentDid,
            CurrentMhz,
            TopDid,
            MaxMhz,
            Cntl,
            CurrentVid,
            TargetVid);
    UNREFERENCED_PARAMETER(SclkStartupDid);

    if (SpllPdiva > 4UL)
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: Liverpool CLK warning: SPLL PDIVA=%lu > 4\n", SpllPdiva);
    if ((SpllStatus & PS4_SPLL_UNLOCK_STICKY) != 0)
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: Liverpool CLK warning: SPLL unlock sticky set (0x%08lx)\n", SpllStatus);

    if ((Cntl & PS4_SCLK_DIRCNTL_EN) != 0 && DirCntlDiv == PS4_LIVERPOOL_TARGET_DIRCNTL_DID)
    {
        Gmc->SclkMhz = MaxMhz;
        Gmc->ClkUnlocked = TRUE;
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: Liverpool CLK already unlocked via DIRCNTL (DID=1, %lu MHz)\n", MaxMhz);
        return STATUS_SUCCESS;
    }

    if (HaveValidTop && CurrentDid <= TopDid)
    {
        Gmc->SclkMhz = CurrentMhz;
        Gmc->ClkUnlocked = TRUE;
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: Liverpool CLK already at/above fused top (%lu MHz)\n", CurrentMhz);
        return STATUS_SUCCESS;
    }

    /*
     * On AMD SVI2, a numerically smaller VID requests higher VDDNB voltage.
     * Raise voltage before raising SCLK; if direct SMC writes are blocked by
     * southbridge policy, leave SCLK untouched so we never undervolt the GPU.
     */
    if (HaveValidVid && TargetVid < CurrentVid)
    {
        ULONG AfterVid;

        Ps4SmcWrite32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_VDDNB_REQUEST,
                      (TargetVid * 2UL) + 1UL);
        (void)Ps4LiverpoolPollSmcBit0(Gmc, PS4_SMC_VDDNB_STATUS, PS4_LIVERPOOL_POLL_ITERS);
        AfterVid = (Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_VDDNB_STATUS) >> 1) &
                   0xFFUL;
        if (AfterVid > TargetVid)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: Liverpool CLK: direct VDDNB raise 0x%02lx->0x%02lx not applied "
                    "(got 0x%02lx); keeping safe SCLK=%lu MHz\n",
                    CurrentVid, TargetVid, AfterVid, Gmc->SclkMhz);
            return STATUS_SUCCESS;
        }
        CurrentVid = AfterVid;
    }

    if (!Ps4LiverpoolPollSmcBit0(Gmc, PS4_SMC_CG_SCLK_STATUS, PS4_LIVERPOOL_POLL_ITERS))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: Liverpool CLK: timed out waiting for SCLK idle (0x%08lx); "
                "keeping %lu MHz\n",
                Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SCLK_STATUS),
                Gmc->SclkMhz);
        return STATUS_SUCCESS;
    }

    if (HaveValidTop)
    {
        ULONG AfterCntl;

        if ((Cntl & PS4_SCLK_DIRCNTL_EN) != 0)
        {
            Ps4SmcWrite32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SCLK_CNTL,
                          Cntl & ~PS4_SCLK_DIRCNTL_EN);
            (void)Ps4LiverpoolPollSmcBit0(Gmc, PS4_SMC_CG_SCLK_STATUS, PS4_LIVERPOOL_POLL_ITERS);
        }

        Cntl = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SCLK_CNTL);
        Ps4SmcWrite32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SCLK_CNTL,
                      (Cntl & ~PS4_SCLK_DIVIDER_MASK) | TopDid);
        if (Ps4LiverpoolPollSmcBit0(Gmc, PS4_SMC_CG_SCLK_STATUS, PS4_LIVERPOOL_POLL_ITERS))
        {
            AfterCntl = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SCLK_CNTL);
            if ((AfterCntl & PS4_SCLK_DIVIDER_MASK) == TopDid)
            {
                Gmc->SclkMhz = Ps4LiverpoolDidClock10Khz(TopDid) / 100UL;
                Gmc->ClkUnlocked = TRUE;

                if (HaveValidVid && TargetVid > CurrentVid)
                {
                    Ps4SmcWrite32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_VDDNB_REQUEST,
                                  (TargetVid * 2UL) + 1UL);
                    (void)Ps4LiverpoolPollSmcBit0(Gmc, PS4_SMC_VDDNB_STATUS,
                                                  PS4_LIVERPOOL_POLL_ITERS);
                }

                Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: Liverpool CLK unlocked to fused top DID=%lu (%lu MHz)\n",
                        TopDid, Gmc->SclkMhz);
                return STATUS_SUCCESS;
            }
        }
    }

    /* Fallback: force DIRCNTL DID=1 via CG_SCLK_CNTL toggle (MIT liverpool_clk.c). */
    Cntl = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SCLK_CNTL);
    Cntl &= ~PS4_SCLK_DIRCNTL_DIV_MASK;
    Cntl |= (PS4_LIVERPOOL_TARGET_DIRCNTL_DID << PS4_SCLK_DIRCNTL_DIV_SHIFT) &
            PS4_SCLK_DIRCNTL_DIV_MASK;
    Cntl |= PS4_SCLK_DIRCNTL_EN;
    Cntl ^= PS4_SCLK_DIRCNTL_TOG;
    ExpectedDoneTog = ((Cntl & PS4_SCLK_DIRCNTL_TOG) != 0);
    Ps4SmcWrite32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SCLK_CNTL, Cntl);

    for (i = 0; i < PS4_LIVERPOOL_POLL_ITERS; i++)
    {
        StatusReg = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SCLK_STATUS);
        if (((StatusReg & PS4_SCLK_DIRCNTL_DONE_TOG) != 0) == ExpectedDoneTog)
            break;
        KeStallExecutionProcessor(PS4_LIVERPOOL_POLL_US);
    }

    Cntl = Ps4SmcRead32(Gmc->MmioBase, Gmc->MmioLength, PS4_SMC_CG_SCLK_CNTL);
    DirCntlDiv = (Cntl & PS4_SCLK_DIRCNTL_DIV_MASK) >> PS4_SCLK_DIRCNTL_DIV_SHIFT;
    if (i < PS4_LIVERPOOL_POLL_ITERS &&
        (Cntl & PS4_SCLK_DIRCNTL_EN) != 0 &&
        DirCntlDiv == PS4_LIVERPOOL_TARGET_DIRCNTL_DID)
    {
        Gmc->SclkMhz = MaxMhz;
        Gmc->ClkUnlocked = TRUE;
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: Liverpool CLK forced to max (%lu MHz, cntl=0x%08lx)\n",
                Gmc->SclkMhz, Cntl);
    }
    else
    {
        Gmc->SclkMhz = Ps4LiverpoolDidClock10Khz(Cntl & PS4_SCLK_DIVIDER_MASK) / 100UL;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: Liverpool CLK force did not complete (iters=%lu cntl=0x%08lx); "
                "continuing at %lu MHz\n",
                i, Cntl, Gmc->SclkMhz);
    }

    return STATUS_SUCCESS;
}

/* -------------------------------------------------------------------------
 * HDP & VM TLB Flush
 * ------------------------------------------------------------------------- */

VOID
Ps4Gmc7FlushHdp(
    _In_ PPS4_GMC7_STATE Gmc)
{
    if (Gmc == NULL || Gmc->MmioBase == NULL)
        return;

    MemoryBarrier();
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmHDP_MEM_COHERENCY_FLUSH_CNTL, 1UL);
    (void)Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmHDP_MEM_COHERENCY_FLUSH_CNTL);
}

static NTSTATUS
Ps4Gmc7ClearTlbResponse(PPS4_GMC7_STATE Gmc, ULONG Mask, PULONG Response)
{
    *Response = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_INVALIDATE_RESPONSE);
    if (*Response == MAXULONG)
        return STATUS_DEVICE_NOT_CONNECTED;

    /* W1C: acknowledge only this VMID, leaving other responses intact. */
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_INVALIDATE_RESPONSE, Mask);
    *Response = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_INVALIDATE_RESPONSE);
    if (*Response == MAXULONG)
        return STATUS_DEVICE_NOT_CONNECTED;
    return (*Response & Mask) == 0 ? STATUS_SUCCESS : STATUS_DEVICE_HARDWARE_ERROR;
}

#define PS4_GMC7_TLB_ACK_SPIN_US 1000UL
#define PS4_GMC7_TLB_ACK_SLEEP_MS 250UL

static NTSTATUS
Ps4Gmc7RequestTlbInvalidate(PPS4_GMC7_STATE Gmc, ULONG Mask, PULONG Response)
{
    LARGE_INTEGER Delay;
    ULONGLONG Start;

    Ps4Gmc7FlushHdp(Gmc);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_INVALIDATE_REQUEST, Mask);
    for (ULONG Iter = 0; Iter < PS4_GMC7_TLB_ACK_SPIN_US; ++Iter)
    {
        *Response = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_INVALIDATE_RESPONSE);
        if (*Response == MAXULONG)
            return STATUS_DEVICE_NOT_CONNECTED;
        if ((*Response & Mask) == Mask)
            return STATUS_SUCCESS;
        KeStallExecutionProcessor(1);
    }

    /* Giving up closes DMA admission until the next boot, because a later
     * response could not be told apart from this one. Keep waiting for the
     * response to this same request before accepting that. */
    Delay.QuadPart = -10LL * 1000LL;
    Start = KeQueryInterruptTime();
    while (KeGetCurrentIrql() < DISPATCH_LEVEL &&
           KeQueryInterruptTime() - Start < PS4_GMC7_TLB_ACK_SLEEP_MS * 10000ULL)
    {
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
        *Response = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_INVALIDATE_RESPONSE);
        if (*Response == MAXULONG)
            return STATUS_DEVICE_NOT_CONNECTED;
        if ((*Response & Mask) == Mask)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: TLB invalidate confirmed late: mask=0x%08lx after %lu us\n",
                      Mask, PS4_GMC7_TLB_ACK_SPIN_US + (ULONG)((KeQueryInterruptTime() - Start) / 10ULL));
            return STATUS_SUCCESS;
        }
    }
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS
Ps4Gmc7InvalidateTlbFresh(PPS4_GMC7_STATE Gmc, ULONG Mask, PULONG Response)
{
    NTSTATUS Status = Ps4Gmc7ClearTlbResponse(Gmc, Mask, Response);

    if (!NT_SUCCESS(Status))
        return Status;
    return Ps4Gmc7RequestTlbInvalidate(Gmc, Mask, Response);
}

static VOID
Ps4Gmc7FlushGartTlbLocked(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    ULONG Response;
    NTSTATUS Status;

    if (Gmc->MmioBase == NULL)
        return;

    Status = Ps4Gmc7ClearTlbResponse(Gmc, 1UL, &Response);
    if (!NT_SUCCESS(Status))
    {
        /* Legacy VMID 0 still issues the request. Its response can no longer
         * be attributed safely, so checked MDL map/unmap must stay disabled. */
        Gmc->GartMdlInvalidationFailed = TRUE;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GART invalidate not attributable: response=0x%08lx status=0x%08lx\n",
                  Response, (ULONG)Status);
    }
    Status = Ps4Gmc7RequestTlbInvalidate(Gmc, 1UL, &Response);
    if (!NT_SUCCESS(Status))
    {
        Gmc->GartMdlInvalidationFailed = TRUE;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GART invalidate unconfirmed: response=0x%08lx status=0x%08lx\n",
                  Response, (ULONG)Status);
    }
}

VOID
Ps4Gmc7FlushGartTlb(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    Ps4Gmc7FlushGartTlbLocked(Gmc);
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
}

NTSTATUS
Ps4Gmc7ConfirmGartTlb(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    ULONG Response = 0;
    NTSTATUS Status;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (!Gmc->GartReady || Gmc->MmioBase == NULL || Gmc->GartMdlInvalidationFailed)
        Status = STATUS_DEVICE_NOT_READY;
    else
        Status = Ps4Gmc7InvalidateTlbFresh(Gmc, 1UL, &Response);
    if (!NT_SUCCESS(Status))
        Gmc->GartMdlInvalidationFailed = TRUE;
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GART invalidate not confirmed: response=0x%08lx status=0x%08lx\n",
                  Response, (ULONG)Status);
    return Status;
}

#define PS4_UVD_PROBE_VMID 1UL
#define PS4_UVD_PROBE_VM_MASK (1UL << PS4_UVD_PROBE_VMID)
#define PS4_UVD_ALIAS_VMID 15UL
#define PS4_UVD_ALIAS_VM_MASK (1UL << PS4_UVD_ALIAS_VMID)

NTSTATUS
Ps4Gmc7ProbeUvdTlb(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    ULONG Pass = 0, Resp = 0;
    NTSTATUS Status = STATUS_DEVICE_BUSY;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (Gmc == NULL || !Gmc->Initialized || Gmc->MmioBase == NULL)
        return STATUS_DEVICE_NOT_READY;

    /* Run before publishing the adapter, with no engine using this VMID. */
    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (!Gmc->Vms[PS4_UVD_PROBE_VMID].Active &&
        !Gmc->Vms[PS4_UVD_PROBE_VMID].RootQuarantined)
    {
        /* Leave the first completion set so the second request tests a stale bit. */
        for (; Pass < 2; ++Pass)
        {
            Status = Ps4Gmc7InvalidateTlbFresh(Gmc, PS4_UVD_PROBE_VM_MASK, &Resp);
            if (!NT_SUCCESS(Status))
                break;
        }
        if (NT_SUCCESS(Status))
            Status = Ps4Gmc7ClearTlbResponse(Gmc, PS4_UVD_PROBE_VM_MASK, &Resp);
        if (!NT_SUCCESS(Status))
            Gmc->Vms[PS4_UVD_PROBE_VMID].RootQuarantined = TRUE;
    }

    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD TLB probe failed pass=%lu vmid=%lu response=0x%08lx status=0x%08lx\n",
                  Pass + 1, PS4_UVD_PROBE_VMID, Resp, (ULONG)Status);
    return Status;
}

NTSTATUS
Ps4Gmc7ProbeUvdAlias(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ PS4_GMC7_PREPARE_UVD_ALIAS_PAGES PreparePages,
    _In_opt_ PS4_GMC7_RUN_UVD_ALIAS RunAndStop,
    _In_opt_ PVOID Context)
{
    const ULONG BaseReg = Ps4VmBaseReg(PS4_UVD_ALIAS_VMID);
    const ULONG StartReg = mmVM_CONTEXT8_PAGE_TABLE_START_ADDR + (PS4_UVD_ALIAS_VMID - 8);
    const ULONG EndReg = Ps4VmEndReg(PS4_UVD_ALIAS_VMID);
    const ULONG ProbeEnd = PS4_UVD_PROBE_VA_PAGES - 1;
    PS4_GPU_ALLOC *Pages, *Directory;
    ULONG Base, End, Pfn, Pde, Pte, Control, Response = 0;
    ULONGLONG TableMc, TargetMc, DirEntry, TableEntry;
    volatile ULONGLONG *Pd, *Pt;
    NTSTATUS Status, RestoreStatus;
    const CHAR *Stage = "allocate";
    BOOLEAN Keep = FALSE;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (Gmc == NULL || !Gmc->Initialized || Gmc->MmioBase == NULL || PreparePages == NULL)
        return STATUS_DEVICE_NOT_READY;

    Pages = &Gmc->UvdAliasPages;
    Directory = &Gmc->UvdAliasDirectory;
    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (Gmc->UvdAliasVmidReserved || Gmc->Vms[PS4_UVD_ALIAS_VMID].Active ||
        Gmc->Vms[PS4_UVD_ALIAS_VMID].RootQuarantined)
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_DEVICE_BUSY;
    }
    Gmc->UvdAliasVmidReserved = TRUE;
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    Status = Ps4Gmc7VramAlloc(Gmc, 3ULL * PAGE_SIZE, PAGE_SIZE, TRUE, Pages);
    if (!NT_SUCCESS(Status))
        goto Done;

    Stage = "address";
    if (Pages->GpuMcAddr < PS4_GPUVM_MAX_BYTES || Pages->GpuMcAddr >= PS4_UVD_PROBE_VA_BYTES ||
        Pages->GpuMcAddr >= PS4_GMC7_MC_ADDR_LIMIT ||
        Pages->Size > PS4_GMC7_MC_ADDR_LIMIT - Pages->GpuMcAddr)
    {
        Status = STATUS_INVALID_ADDRESS;
        goto Done;
    }
    Pfn = (ULONG)(Pages->GpuMcAddr >> PAGE_SHIFT);
    Pde = Pfn / PS4_GPUVM_PT_ENTRIES;
    Pte = Pfn % PS4_GPUVM_PT_ENTRIES;
    TargetMc = Pages->GpuMcAddr + PAGE_SIZE;
    TableMc = TargetMc + PAGE_SIZE;

    Stage = "directory";
    C_ASSERT(PS4_UVD_PROBE_VA_PAGES % PS4_GPUVM_PT_ENTRIES == 0);
    Status = Ps4Gmc7VramAlloc(Gmc, (PS4_UVD_PROBE_VA_PAGES / PS4_GPUVM_PT_ENTRIES) * sizeof(*Pd),
                             PAGE_SIZE, TRUE, Directory);
    if (!NT_SUCCESS(Status))
        goto Done;
    if (Directory->GpuMcAddr >= PS4_GMC7_MC_ADDR_LIMIT ||
        Directory->Size > PS4_GMC7_MC_ADDR_LIMIT - Directory->GpuMcAddr)
    {
        Status = STATUS_INVALID_ADDRESS;
        goto Done;
    }

    Pd = Directory->CpuVa;
    Pt = (volatile ULONGLONG *)((PUCHAR)Pages->CpuVa + 2 * PAGE_SIZE);
    RtlZeroMemory(Directory->CpuVa, (SIZE_T)Directory->Size);
    RtlZeroMemory((PVOID)Pt, PAGE_SIZE);
    Stage = "prepare-echo";
    Status = PreparePages(Pages->CpuVa);
    if (!NT_SUCCESS(Status))
        goto Done;
    DirEntry = TableMc | PS4_GMC7_VM_PTE_VALID;
    TableEntry = TargetMc | PS4_GMC7_VM_PTE_VALID | PS4_GMC7_VM_PTE_READABLE;
    Pd[Pde] = DirEntry;
    Pt[Pte] = TableEntry;
    Ps4Gmc7FlushHdp(Gmc);
    Stage = "cpu-readback";
    if (Pd[Pde] != DirEntry || Pt[Pte] != TableEntry)
    {
        Status = STATUS_DATA_ERROR;
        goto Done;
    }

    /* Boot only: no engine is programmed to use this context. */
    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    Stage = "context";
    Base = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, BaseReg);
    End = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, EndReg);
    Control = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT1_CNTL);
    if (Gmc->Vms[PS4_UVD_ALIAS_VMID].Active ||
        Gmc->Vms[PS4_UVD_ALIAS_VMID].RootQuarantined ||
        Base != (ULONG)(Gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT) ||
        End != PS4_GPUVM_MAX_PFN - 1UL ||
        Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, StartReg) != 0 ||
        (Control & (VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK |
                    VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH_MASK |
                    VM_CONTEXT_CNTL__PAGE_TABLE_BLOCK_SIZE_MASK)) !=
        (VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK | (1UL << VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH__SHIFT)))
    {
        Status = STATUS_INVALID_DEVICE_STATE;
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        goto Done;
    }

    Stage = "install";
    const ULONG DirectoryPfn = (ULONG)(Directory->GpuMcAddr >> PAGE_SHIFT);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, BaseReg, DirectoryPfn);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, EndReg, ProbeEnd);
    if (Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, BaseReg) == DirectoryPfn &&
        Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, EndReg) == ProbeEnd)
    {
        Status = Ps4Gmc7InvalidateTlbFresh(Gmc, PS4_UVD_ALIAS_VM_MASK, &Response);
        Keep = !NT_SUCCESS(Status);
    }
    else
        Status = STATUS_IO_DEVICE_ERROR;

    if (NT_SUCCESS(Status) && RunAndStop != NULL)
    {
        Stage = "hardware-echo";
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        const ULONG FaultAddrBefore = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength,
                                                   mmVM_CONTEXT1_PROTECTION_FAULT_ADDR);
        const ULONG FaultStatusBefore = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength,
                                                     mmVM_CONTEXT1_PROTECTION_FAULT_STATUS);
        const ULONG FaultClientBefore = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength,
                                                     mmVM_CONTEXT1_PROTECTION_FAULT_MCCLIENT);
        /* The callback must prove UVD stopped before returning, even on error. */
        Status = RunAndStop(Context, Pages->GpuMcAddr, PS4_UVD_ALIAS_VMID);
        const ULONG FaultAddrAfter = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength,
                                                  mmVM_CONTEXT1_PROTECTION_FAULT_ADDR);
        const ULONG FaultStatusAfter = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength,
                                                    mmVM_CONTEXT1_PROTECTION_FAULT_STATUS);
        const ULONG FaultClientAfter = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength,
                                                    mmVM_CONTEXT1_PROTECTION_FAULT_MCCLIENT);
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD alias GMC page=%08lx end=%08lx fault (addr/status/client): before=%08lx/%08lx/%08lx after=%08lx/%08lx/%08lx\n",
                  Pfn, ProbeEnd, FaultAddrBefore, FaultStatusBefore, FaultClientBefore,
                  FaultAddrAfter, FaultStatusAfter, FaultClientAfter);
        KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    }

    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, EndReg, End);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, BaseReg, Base);
    RestoreStatus = STATUS_IO_DEVICE_ERROR;
    if (Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, EndReg) == End &&
        Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, BaseReg) == Base && !Keep)
    {
        RestoreStatus = Ps4Gmc7InvalidateTlbFresh(Gmc, PS4_UVD_ALIAS_VM_MASK, &Response);
        if (NT_SUCCESS(RestoreStatus))
            RestoreStatus = Ps4Gmc7ClearTlbResponse(Gmc, PS4_UVD_ALIAS_VM_MASK, &Response);
    }
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    if (!NT_SUCCESS(RestoreStatus))
    {
        /* Do not reuse either the context or its pages on an ambiguous restore. */
        Keep = TRUE;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD alias restore unconfirmed; VMID %lu and pages reserved (0x%08lx)\n",
                  PS4_UVD_ALIAS_VMID, (ULONG)RestoreStatus);
        if (NT_SUCCESS(Status))
        {
            Stage = "restore";
            Status = RestoreStatus;
        }
    }
    if (NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: UVD alias tables verified: VMID=%lu GPUVA=0x%I64x direct=0x%I64x translated=0x%I64x PDE=%lu PTE=%lu; context restored\n",
                  PS4_UVD_ALIAS_VMID, Pages->GpuMcAddr, Pages->GpuMcAddr, TargetMc, Pde, Pte);

Done:
    if (!Keep)
    {
        Ps4Gmc7VramFree(Gmc, Directory);
        Ps4Gmc7VramFree(Gmc, Pages);
        KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
        Gmc->UvdAliasVmidReserved = FALSE;
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
    }
    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: UVD alias probe failed stage=%s response=0x%08lx status=0x%08lx\n",
                  Stage, Response, (ULONG)Status);
    return Status;
}


/* -------------------------------------------------------------------------
 * VRAM Allocator (first-fit with splitting & adjacent coalescing)
 * ------------------------------------------------------------------------- */

static NTSTATUS
Ps4Gmc7VramInsertBlock(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG Index,
    _In_ ULONGLONG Offset,
    _In_ ULONGLONG Size,
    _In_ BOOLEAN InUse)
{
    if (Gmc->VramBlockCount >= PS4_GMC7_MAX_VRAM_BLOCKS || Index > Gmc->VramBlockCount)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Index < Gmc->VramBlockCount)
    {
        RtlMoveMemory(&Gmc->VramBlocks[Index + 1UL],
                      &Gmc->VramBlocks[Index],
                      (SIZE_T)(Gmc->VramBlockCount - Index) * sizeof(PS4_VRAM_BLOCK));
    }

    Gmc->VramBlocks[Index].Offset = Offset;
    Gmc->VramBlocks[Index].Size   = Size;
    Gmc->VramBlocks[Index].InUse  = InUse;
    Gmc->VramBlockCount++;
    return STATUS_SUCCESS;
}

static VOID
Ps4Gmc7VramRemoveBlock(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG Index)
{
    if (Index >= Gmc->VramBlockCount)
        return;

    if (Index + 1UL < Gmc->VramBlockCount)
    {
        RtlMoveMemory(&Gmc->VramBlocks[Index],
                      &Gmc->VramBlocks[Index + 1UL],
                      (SIZE_T)(Gmc->VramBlockCount - Index - 1UL) * sizeof(PS4_VRAM_BLOCK));
    }

    Gmc->VramBlockCount--;
}

static NTSTATUS
Ps4Gmc7VramReserveRangeLocked(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG Offset,
    _In_ ULONGLONG Size)
{
    ULONGLONG End;
    ULONG i;

    if (Size == 0 || Offset >= Gmc->VramSize)
        return STATUS_SUCCESS;

    if (Size > Gmc->VramSize - Offset)
        Size = Gmc->VramSize - Offset;

    Offset &= ~((ULONGLONG)PAGE_SIZE - 1ULL);
    End = Offset + Size;
    if (End > Gmc->VramSize)
        End = Gmc->VramSize;
    End = (End + (PAGE_SIZE - 1ULL)) & ~((ULONGLONG)PAGE_SIZE - 1ULL);
    if (End > Gmc->VramSize)
        End = Gmc->VramSize;
    if (End <= Offset)
        return STATUS_SUCCESS;

    for (i = 0; i < Gmc->VramBlockCount; i++)
    {
        PS4_VRAM_BLOCK *Blk = &Gmc->VramBlocks[i];
        ULONGLONG BlkStart = Blk->Offset;
        ULONGLONG BlkEnd   = Blk->Offset + Blk->Size;
        ULONGLONG OvStart;
        ULONGLONG OvEnd;
        ULONGLONG PrefixSize;
        ULONGLONG SuffixSize;
        ULONG ExtraNeeded;

        if (Blk->InUse || BlkEnd <= Offset || BlkStart >= End)
            continue;

        OvStart     = (Offset > BlkStart) ? Offset : BlkStart;
        OvEnd       = (End < BlkEnd) ? End : BlkEnd;
        PrefixSize  = OvStart - BlkStart;
        SuffixSize  = BlkEnd - OvEnd;
        ExtraNeeded = ((PrefixSize != 0) ? 1UL : 0UL) + ((SuffixSize != 0) ? 1UL : 0UL);
        if (Gmc->VramBlockCount + ExtraNeeded > PS4_GMC7_MAX_VRAM_BLOCKS)
            return STATUS_INSUFFICIENT_RESOURCES;

        if (PrefixSize != 0)
        {
            Blk->Size = PrefixSize;
            (void)Ps4Gmc7VramInsertBlock(Gmc, i + 1UL, OvStart, OvEnd - OvStart, TRUE);
            i++;
        }
        else
        {
            Blk->Offset = OvStart;
            Blk->Size   = OvEnd - OvStart;
            Blk->InUse  = TRUE;
        }

        if (SuffixSize != 0)
        {
            (void)Ps4Gmc7VramInsertBlock(Gmc, i + 1UL, OvEnd, SuffixSize, FALSE);
        }

        Gmc->VramFreeBytes -= (OvEnd - OvStart);
    }

    return STATUS_SUCCESS;
}

static VOID
Ps4Gmc7VramReleaseRangeLocked(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG Offset,
    _In_ ULONGLONG Size)
{
    ULONG i;

    for (i = 0; i < Gmc->VramBlockCount; i++)
    {
        if (Gmc->VramBlocks[i].InUse &&
            Gmc->VramBlocks[i].Offset == Offset &&
            Gmc->VramBlocks[i].Size == Size)
        {
            Gmc->VramBlocks[i].InUse = FALSE;
            Gmc->VramFreeBytes += Size;

            if (i + 1UL < Gmc->VramBlockCount &&
                !Gmc->VramBlocks[i + 1UL].InUse &&
                Gmc->VramBlocks[i].Offset + Gmc->VramBlocks[i].Size ==
                    Gmc->VramBlocks[i + 1UL].Offset)
            {
                Gmc->VramBlocks[i].Size += Gmc->VramBlocks[i + 1UL].Size;
                Ps4Gmc7VramRemoveBlock(Gmc, i + 1UL);
            }

            if (i > 0 &&
                !Gmc->VramBlocks[i - 1UL].InUse &&
                Gmc->VramBlocks[i - 1UL].Offset + Gmc->VramBlocks[i - 1UL].Size ==
                    Gmc->VramBlocks[i].Offset)
            {
                Gmc->VramBlocks[i - 1UL].Size += Gmc->VramBlocks[i].Size;
                Ps4Gmc7VramRemoveBlock(Gmc, i);
            }

            return;
        }
    }

    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: VRAM free block not found (off=0x%I64x size=0x%I64x)\n", Offset, Size);
}

NTSTATUS
Ps4Gmc7VramAlloc(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG Size,
    _In_ ULONGLONG Alignment,
    _In_ BOOLEAN MapCpuVa,
    _Out_ PPS4_GPU_ALLOC Alloc)
{
    ULONGLONG AllocSize;
    ULONGLONG Align;
    ULONGLONG ChosenOffset = 0;
    BOOLEAN Found = FALSE;
    PVOID CpuVa = NULL;
    ULONG i;

    if (Gmc == NULL || Alloc == NULL || Size == 0 || Gmc->VramSize == 0)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Alloc, sizeof(*Alloc));

    if (Size > Gmc->VramSize || Size > (MAXULONGLONG - (PAGE_SIZE - 1ULL)))
        return STATUS_INSUFFICIENT_RESOURCES;

    AllocSize = (Size + (PAGE_SIZE - 1ULL)) & ~((ULONGLONG)PAGE_SIZE - 1ULL);
    if (AllocSize == 0 || AllocSize > Gmc->VramSize)
        return STATUS_INSUFFICIENT_RESOURCES;

    Align = (Alignment < PAGE_SIZE) ? (ULONGLONG)PAGE_SIZE : Alignment;
    if ((Align & (Align - 1ULL)) != 0)
        return STATUS_INVALID_PARAMETER;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

    for (i = 0; i < Gmc->VramBlockCount; i++)
    {
        PS4_VRAM_BLOCK *Blk = &Gmc->VramBlocks[i];
        ULONGLONG BlkStart;
        ULONGLONG BlkEnd;
        ULONGLONG AlignedOff;
        ULONGLONG PrefixSize;
        ULONGLONG SuffixSize;
        ULONG ExtraNeeded;

        if (Blk->InUse || Blk->Size < AllocSize)
            continue;

        BlkStart = Blk->Offset;
        BlkEnd   = Blk->Offset + Blk->Size;
        if (BlkStart > (MAXULONGLONG - (Align - 1ULL)))
            continue;

        AlignedOff = (BlkStart + (Align - 1ULL)) & ~(Align - 1ULL);
        if (AlignedOff > BlkEnd || (BlkEnd - AlignedOff) < AllocSize)
            continue;

        PrefixSize  = AlignedOff - BlkStart;
        SuffixSize  = BlkEnd - (AlignedOff + AllocSize);
        ExtraNeeded = ((PrefixSize != 0) ? 1UL : 0UL) + ((SuffixSize != 0) ? 1UL : 0UL);
        if (Gmc->VramBlockCount + ExtraNeeded > PS4_GMC7_MAX_VRAM_BLOCKS)
            continue;

        if (PrefixSize != 0)
        {
            Blk->Size = PrefixSize;
            (void)Ps4Gmc7VramInsertBlock(Gmc, i + 1UL, AlignedOff, AllocSize, TRUE);
            i++;
        }
        else
        {
            Blk->Offset = AlignedOff;
            Blk->Size   = AllocSize;
            Blk->InUse  = TRUE;
        }

        if (SuffixSize != 0)
        {
            (void)Ps4Gmc7VramInsertBlock(Gmc, i + 1UL, AlignedOff + AllocSize, SuffixSize, FALSE);
        }

        Gmc->VramFreeBytes -= AllocSize;
        ChosenOffset = AlignedOff;
        Found = TRUE;
        break;
    }

    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    if (!Found)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (MapCpuVa)
    {
        PHYSICAL_ADDRESS PhysAddr;

        PhysAddr.QuadPart = (LONGLONG)(Gmc->VramPhysBase + ChosenOffset);
        CpuVa = MmMapIoSpace(PhysAddr, (SIZE_T)AllocSize, MmWriteCombined);
        if (CpuVa == NULL)
            CpuVa = MmMapIoSpace(PhysAddr, (SIZE_T)AllocSize, MmNonCached);

        if (CpuVa == NULL)
        {
            KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
            Ps4Gmc7VramReleaseRangeLocked(Gmc, ChosenOffset, AllocSize);
            KeReleaseMutex(&Gmc->AllocLock, FALSE);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    Alloc->Domain        = PS4_GPU_ALLOC_DOMAIN_VRAM;
    Alloc->Size          = AllocSize;
    Alloc->CpuPhys       = Gmc->VramPhysBase + ChosenOffset;
    Alloc->GpuMcAddr     = Gmc->McFbBase + ChosenOffset;
    Alloc->CpuVa         = CpuVa;
    Alloc->GartStartPage = 0;
    Alloc->PageCount     = (ULONG)(AllocSize >> PAGE_SHIFT);
    Alloc->CpuVaMapped   = (CpuVa != NULL);

    return STATUS_SUCCESS;
}

VOID
Ps4Gmc7VramFree(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_GPU_ALLOC Alloc)
{
    PVOID CpuVa;
    ULONGLONG Size;
    ULONGLONG Offset;

    if (Gmc == NULL || Alloc == NULL ||
        Alloc->Domain != PS4_GPU_ALLOC_DOMAIN_VRAM ||
        Alloc->Size == 0)
    {
        return;
    }

    if (Alloc->GpuMcAddr < Gmc->McFbBase)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: VRAM free invalid GpuMcAddr 0x%I64x\n", Alloc->GpuMcAddr);
        return;
    }

    CpuVa  = Alloc->CpuVa;
    Size   = Alloc->Size;
    Offset = Alloc->GpuMcAddr - Gmc->McFbBase;

    if (Alloc->CpuVaMapped && CpuVa != NULL)
        MmUnmapIoSpace(CpuVa, (SIZE_T)Size);

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    Ps4Gmc7VramReleaseRangeLocked(Gmc, Offset, Size);
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    RtlZeroMemory(Alloc, sizeof(*Alloc));
}

#ifdef PS4GPU_RESERVE_WDDM_VRAM
NTSTATUS
Ps4Gmc7ReserveWddmVram(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    PS4_VRAM_RESERVATION Planned;
    PPHYSICAL_MEMORY_RANGE Ram;
    ULONGLONG TailOffset = 0;
    ULONGLONG TailSize = 0;
    ULONG FbOffset;
    ULONG Index;
    SIZE_T MappableTailSize;
    BOOLEAN Found = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    if (Gmc == NULL || !Gmc->Initialized)
        return STATUS_INVALID_DEVICE_STATE;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (Gmc->WddmVramReserve.Size != 0)
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_SUCCESS;
    }

    for (Index = 0; Index < Gmc->VramBlockCount; ++Index)
    {
        const PS4_VRAM_BLOCK *Block = &Gmc->VramBlocks[Index];

        if (!Block->InUse && Block->Size != 0 &&
            Block->Offset <= Gmc->VramSize &&
            Block->Size == Gmc->VramSize - Block->Offset)
        {
            TailOffset = Block->Offset;
            TailSize = Block->Size;
            Found = TRUE;
            break;
        }
    }
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    if (!Found)
        return STATUS_INSUFFICIENT_RESOURCES;
    MappableTailSize = (SIZE_T)TailSize;
    if ((ULONGLONG)MappableTailSize != TailSize)
        return STATUS_INSUFFICIENT_RESOURCES;
    FbOffset = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength,
                            mmMC_VM_FB_OFFSET);
    if (FbOffset == MAXULONG ||
        ((ULONGLONG)(FbOffset & 0x3FFFFUL) << 22) !=
            Gmc->VramPhysBase)
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    if (!Ps4VramPlanReservation(Gmc->VramPhysBase, Gmc->VramSize,
                                Gmc->McFbBase, Gmc->McFbSize,
                                Gmc->GartMcBase, Gmc->GartSize,
                                PS4_GMC7_MC_ADDR_LIMIT,
                                TailOffset, TailSize, &Planned))
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Ram = MmGetPhysicalMemoryRanges();
    if (Ram == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (!Ps4VramRangeIsDisjointFromRam(&Planned, Ram))
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    ExFreePool(Ram);
    if (!NT_SUCCESS(Status))
        return Status;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (Gmc->WddmVramReserve.Size != 0)
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_SUCCESS;
    }
    Found = FALSE;
    for (Index = 0; Index < Gmc->VramBlockCount; ++Index)
    {
        PS4_VRAM_BLOCK *Block = &Gmc->VramBlocks[Index];

        if (!Block->InUse &&
            Block->Offset == TailOffset && Block->Size == TailSize)
        {
            if (TailSize > Gmc->VramFreeBytes)
            {
                Status = STATUS_INVALID_DEVICE_STATE;
            }
            else
            {
                Block->InUse = TRUE;
                Gmc->VramFreeBytes -= TailSize;
                Gmc->WddmVramReserve = Planned;
                Found = TRUE;
            }
            break;
        }
    }
    if (NT_SUCCESS(Status) && !Found)
        Status = STATUS_DEVICE_BUSY;
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    if (NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogTrace,
                  "ps4gpu: private WDDM VRAM tail: CPU=0x%I64x MC=0x%I64x "
                  "size=0x%I64x (%I64u MiB)\n",
                  Planned.CpuPhys, Planned.GpuMcAddr, Planned.Size,
                  Planned.Size >> 20);
    }
    return Status;
}
#endif

/* -------------------------------------------------------------------------
 * GTT / GART Allocator (system RAM mapped into VMID 0 GART aperture)
 * ------------------------------------------------------------------------- */

static __inline BOOLEAN
Ps4GartBitTest(
    _In_ const ULONG *Bitmap,
    _In_ ULONG Bit)
{
    return (Bitmap[Bit >> 5] & (1UL << (Bit & 31UL))) != 0;
}

static __inline VOID
Ps4GartBitSet(
    _Inout_ ULONG *Bitmap,
    _In_ ULONG Bit)
{
    Bitmap[Bit >> 5] |= (1UL << (Bit & 31UL));
}

static __inline VOID
Ps4GartBitClear(
    _Inout_ ULONG *Bitmap,
    _In_ ULONG Bit)
{
    Bitmap[Bit >> 5] &= ~(1UL << (Bit & 31UL));
}

static BOOLEAN
Ps4GartAllocPagesLocked(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG PageCount,
    _Out_ PULONG FirstPage)
{
    ULONG RunStart = 0;
    ULONG RunLen = 0;
    ULONG Bit;

    if (Gmc->GartBitmap == NULL || PageCount == 0 || PageCount > PS4_GMC7_GART_PAGE_COUNT)
        return FALSE;

    for (Bit = 0; Bit < PS4_GMC7_GART_PAGE_COUNT; Bit++)
    {
        if (!Ps4GartBitTest(Gmc->GartBitmap, Bit))
        {
            if (RunLen == 0)
                RunStart = Bit;
            RunLen++;
            if (RunLen == PageCount)
            {
                ULONG k;
                for (k = 0; k < PageCount; k++)
                    Ps4GartBitSet(Gmc->GartBitmap, RunStart + k);
                Gmc->GartUsedPages += PageCount;
                Gmc->GartPeakUsedPages = max(Gmc->GartPeakUsedPages, Gmc->GartUsedPages);
                Gmc->GartPeakEndPage = max(Gmc->GartPeakEndPage, RunStart + PageCount);
                *FirstPage = RunStart;
                return TRUE;
            }
        }
        else
        {
            RunLen = 0;
        }
    }

    if (Gmc->GartFailedFits != MAXULONG)
        Gmc->GartFailedFits++;
    return FALSE;
}

NTSTATUS
Ps4Gmc7QueryGart(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4GPU_ESCAPE_QUERY_GART Request)
{
    RTL_BITMAP Bitmap;
    ULONG Start;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_DEVICE_STATE;
    if (!Gmc->Initialized)
        return STATUS_DEVICE_NOT_READY;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (!Gmc->GartReady || Gmc->GartBitmap == NULL || Gmc->GartMdlInvalidationFailed)
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }
    RtlInitializeBitMap(&Bitmap, Gmc->GartBitmap, PS4_GMC7_GART_PAGE_COUNT);
    Request->CapacityPages = PS4_GMC7_GART_PAGE_COUNT;
    Request->UsedPages = Gmc->GartUsedPages;
    Request->LargestFreePages = RtlFindLongestRunClear(&Bitmap, &Start);
    Request->PeakUsedPages = Gmc->GartPeakUsedPages;
    Request->PeakEndPage = Gmc->GartPeakEndPage;
    Request->FailedFits = Gmc->GartFailedFits;
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Gmc7GttAlloc(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG Size,
    _In_ BOOLEAN ZeroInit,
    _Out_ PPS4_GPU_ALLOC Alloc)
{
    ULONGLONG AllocSize;
    ULONG PageCount;
    PVOID CpuVa = NULL;
    ULONGLONG BasePhys = 0;
    BOOLEAN IsContiguous = FALSE;
    ULONG FirstPage = 0;
    ULONG Response = 0;
    volatile ULONGLONG *GartPt;
    ULONG p;
    NTSTATUS Status;

    if (Gmc == NULL || Alloc == NULL || Size == 0)
        return STATUS_INVALID_PARAMETER;

    if (Gmc->GartBitmap == NULL || Gmc->GartPtVa == NULL)
        return STATUS_DEVICE_NOT_READY;

    RtlZeroMemory(Alloc, sizeof(*Alloc));

    if (Size > PS4_GMC7_GART_SIZE_BYTES || Size > (MAXULONGLONG - (PAGE_SIZE - 1ULL)))
        return STATUS_INSUFFICIENT_RESOURCES;

    AllocSize = (Size + (PAGE_SIZE - 1ULL)) & ~((ULONGLONG)PAGE_SIZE - 1ULL);
    PageCount = (ULONG)(AllocSize >> PAGE_SHIFT);
    if (PageCount == 0 || PageCount > PS4_GMC7_GART_PAGE_COUNT)
        return STATUS_INSUFFICIENT_RESOURCES;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (Gmc->GartMdlInvalidationFailed || (Gmc->GartReady && Gmc->MmioBase == NULL))
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    if (AllocSize <= PS4_GMC7_GTT_CONTIG_THRESHOLD)
    {
        PHYSICAL_ADDRESS LowAddr;
        PHYSICAL_ADDRESS HighAddr;
        PHYSICAL_ADDRESS BoundaryAddr;

        LowAddr.QuadPart      = 0;
        HighAddr.QuadPart     = (LONGLONG)PS4_GMC7_DMA_MAX_ADDR;
        BoundaryAddr.QuadPart = 0;

        CpuVa = MmAllocateContiguousMemorySpecifyCache((SIZE_T)AllocSize,
                                                       LowAddr,
                                                       HighAddr,
                                                       BoundaryAddr,
                                                       MmCached);
        if (CpuVa != NULL)
        {
            BasePhys = (ULONGLONG)MmGetPhysicalAddress(CpuVa).QuadPart;
            if (BasePhys != 0 &&
                (BasePhys & ((ULONGLONG)PAGE_SIZE - 1ULL)) == 0 &&
                (BasePhys + AllocSize - 1ULL) <= PS4_GMC7_DMA_MAX_ADDR)
            {
                IsContiguous = TRUE;
            }
            else
            {
                MmFreeContiguousMemorySpecifyCache(CpuVa, (SIZE_T)AllocSize, MmCached);
                CpuVa = NULL;
                BasePhys = 0;
            }
        }
    }

    if (CpuVa == NULL)
    {
        CpuVa = ExAllocatePoolWithTag(NonPagedPool, (SIZE_T)AllocSize, PS4_GTT_POOL_TAG);
        if (CpuVa == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        if (((ULONG_PTR)CpuVa & ((ULONG_PTR)PAGE_SIZE - 1U)) != 0)
        {
            ExFreePoolWithTag(CpuVa, PS4_GTT_POOL_TAG);
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        for (p = 0; p < PageCount; p++)
        {
            ULONGLONG PagePhys = (ULONGLONG)MmGetPhysicalAddress(
                (PUCHAR)CpuVa + ((SIZE_T)p << PAGE_SHIFT)).QuadPart;
            if (PagePhys == 0 || PagePhys > PS4_GMC7_DMA_MAX_ADDR)
            {
                ExFreePoolWithTag(CpuVa, PS4_GTT_POOL_TAG);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
        }

        IsContiguous = FALSE;
        BasePhys = 0;
    }

    if (ZeroInit)
        RtlZeroMemory(CpuVa, (SIZE_T)AllocSize);

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

    if (Gmc->GartMdlInvalidationFailed || (Gmc->GartReady && Gmc->MmioBase == NULL))
    {
        Status = STATUS_DEVICE_NOT_READY;
        goto FreeUnmapped;
    }
    if (!Ps4Gmc7SealDmaAdmission(Gmc))
    {
        Status = STATUS_DEVICE_NOT_READY;
        goto FreeUnmapped;
    }
    if (!Ps4GartAllocPagesLocked(Gmc, PageCount, &FirstPage))
    {
        Ps4Gmc7UnsealDmaAdmission(Gmc);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto FreeUnmapped;
    }

    GartPt = (volatile ULONGLONG *)Gmc->GartPtVa;
    for (p = 0; p < PageCount; p++)
    {
        ULONGLONG PagePhys;
        ULONGLONG Pte;

        if (IsContiguous)
            PagePhys = BasePhys + ((ULONGLONG)p << PAGE_SHIFT);
        else
            PagePhys = (ULONGLONG)MmGetPhysicalAddress(
                (PUCHAR)CpuVa + ((SIZE_T)p << PAGE_SHIFT)).QuadPart;

        Pte = (PagePhys & PS4_GMC7_PAGE_ADDR_MASK) |
              PS4_GMC7_VM_PTE_VALID |
              PS4_GMC7_VM_PTE_SYSTEM |
              PS4_GMC7_VM_PTE_SNOOPED |
              PS4_GMC7_VM_PTE_READABLE |
              PS4_GMC7_VM_PTE_WRITEABLE;
        GartPt[FirstPage + p] = Pte;
    }

    if (Gmc->GartReady)
    {
        Status = Ps4Gmc7InvalidateTlbFresh(Gmc, 1UL, &Response);
        if (!NT_SUCCESS(Status))
        {
            Gmc->GartQuarantinedAlloc.Domain = PS4_GPU_ALLOC_DOMAIN_GTT;
            Gmc->GartQuarantinedAlloc.Size = AllocSize;
            Gmc->GartQuarantinedAlloc.CpuPhys = IsContiguous ? BasePhys : 0ULL;
            Gmc->GartQuarantinedAlloc.GpuMcAddr =
                Gmc->GartMcBase + ((ULONGLONG)FirstPage << PAGE_SHIFT);
            Gmc->GartQuarantinedAlloc.CpuVa = CpuVa;
            Gmc->GartQuarantinedAlloc.GartStartPage = FirstPage;
            Gmc->GartQuarantinedAlloc.PageCount = PageCount;
            Gmc->GartQuarantinedAlloc.CpuVaMapped = TRUE;
            Gmc->GartMdlInvalidationFailed = TRUE;
            for (p = 0; p < PageCount; p++)
                GartPt[FirstPage + p] = Ps4Gmc7MakeDummyPte(Gmc->DummyPagePhys);
            Ps4Gmc7FlushHdp(Gmc);
            KeReleaseMutex(&Gmc->AllocLock, FALSE);
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GTT allocation quarantined: response=0x%08lx status=0x%08lx\n",
                      Response, (ULONG)Status);
            return Status;
        }
    }

    Ps4Gmc7UnsealDmaAdmission(Gmc);
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    Alloc->Domain        = PS4_GPU_ALLOC_DOMAIN_GTT;
    Alloc->Size          = AllocSize;
    Alloc->CpuPhys       = IsContiguous ? BasePhys : 0ULL;
    Alloc->GpuMcAddr     = Gmc->GartMcBase + ((ULONGLONG)FirstPage << PAGE_SHIFT);
    Alloc->CpuVa         = CpuVa;
    Alloc->GartStartPage = FirstPage;
    Alloc->PageCount     = PageCount;
    Alloc->CpuVaMapped   = TRUE;

    return STATUS_SUCCESS;

FreeUnmapped:
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    if (IsContiguous)
        MmFreeContiguousMemorySpecifyCache(CpuVa, (SIZE_T)AllocSize, MmCached);
    else
        ExFreePoolWithTag(CpuVa, PS4_GTT_POOL_TAG);
    return Status;
}

VOID
Ps4Gmc7GttFree(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_GPU_ALLOC Alloc)
{
    PVOID CpuVa;
    ULONGLONG CpuPhys;
    ULONGLONG Size;
    ULONG FirstPage;
    ULONG PageCount;
    ULONG p;
    ULONG Response = 0;
    NTSTATUS Status;

    if (Gmc == NULL || Alloc == NULL ||
        Alloc->Domain != PS4_GPU_ALLOC_DOMAIN_GTT ||
        Alloc->Size == 0)
    {
        return;
    }

    CpuVa     = Alloc->CpuVa;
    CpuPhys   = Alloc->CpuPhys;
    Size      = Alloc->Size;
    FirstPage = Alloc->GartStartPage;
    PageCount = Alloc->PageCount;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

    if (Gmc->GartMdlInvalidationFailed || (Gmc->GartReady && Gmc->MmioBase == NULL))
    {
        Gmc->GartMdlInvalidationFailed = TRUE;
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GTT free quarantined: GART invalidation unavailable\n");
        return;
    }

    if (!Ps4Gmc7SealDmaAdmission(Gmc))
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GTT free quarantined: DMA admission unavailable\n");
        return;
    }

    if (Gmc->GartBitmap != NULL &&
        Gmc->GartPtVa != NULL &&
        PageCount > 0 &&
        FirstPage < PS4_GMC7_GART_PAGE_COUNT &&
        PageCount <= PS4_GMC7_GART_PAGE_COUNT - FirstPage)
    {
        volatile ULONGLONG *GartPt = (volatile ULONGLONG *)Gmc->GartPtVa;
        ULONGLONG DummyPte = Ps4Gmc7MakeDummyPte(Gmc->DummyPagePhys);

        for (p = 0; p < PageCount; p++)
            GartPt[FirstPage + p] = DummyPte;

        if (Gmc->GartReady)
        {
            Status = Ps4Gmc7InvalidateTlbFresh(Gmc, 1UL, &Response);
            if (!NT_SUCCESS(Status))
            {
                Gmc->GartMdlInvalidationFailed = TRUE;
                KeReleaseMutex(&Gmc->AllocLock, FALSE);
                Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GTT free quarantined: response=0x%08lx status=0x%08lx\n",
                          Response, (ULONG)Status);
                return;
            }
        }
        for (p = 0; p < PageCount; p++)
            Ps4GartBitClear(Gmc->GartBitmap, FirstPage + p);
        ASSERT(Gmc->GartUsedPages >= PageCount);
        Gmc->GartUsedPages -= PageCount;
    }
    else if (Gmc->GartReady)
    {
        Gmc->GartMdlInvalidationFailed = TRUE;
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GTT free quarantined: invalid GART allocation\n");
        return;
    }

    Ps4Gmc7UnsealDmaAdmission(Gmc);
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    if (CpuVa != NULL)
    {
        if (CpuPhys != 0)
            MmFreeContiguousMemorySpecifyCache(CpuVa, (SIZE_T)Size, MmCached);
        else
            ExFreePoolWithTag(CpuVa, PS4_GTT_POOL_TAG);
    }

    RtlZeroMemory(Alloc, sizeof(*Alloc));
}

static NTSTATUS
Ps4Gmc7GartMapExternalPages(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG BasePhys,
    _In_opt_ const PFN_NUMBER *Pfns,
    _In_ ULONG PageCount,
    _In_ BOOLEAN Writable,
    _In_ BOOLEAN Snooped,
    _Out_ PPS4_GPU_ALLOC Alloc,
    _Out_ PBOOLEAN RetainBacking)
{
    ULONG FirstPage = 0;
    volatile ULONGLONG *GartPt;
    ULONG p;
    NTSTATUS Status;

    if (Gmc == NULL || Alloc == NULL || PageCount == 0)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(Alloc, sizeof(*Alloc));
    if (PageCount > PS4_GMC7_GART_PAGE_COUNT)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (!Gmc->Initialized || !Gmc->GartReady || Gmc->GartBitmap == NULL || Gmc->GartPtVa == NULL)
        return STATUS_DEVICE_NOT_READY;

    if (Pfns == NULL)
    {
        if (BasePhys == 0 || (BasePhys & (PAGE_SIZE - 1)) != 0)
            return STATUS_INVALID_PARAMETER;
        if (BasePhys > PS4_GMC7_DMA_MAX_ADDR ||
            (((ULONGLONG)PageCount << PAGE_SHIFT) - 1) > PS4_GMC7_DMA_MAX_ADDR - BasePhys)
            return STATUS_INVALID_ADDRESS;
    }
    else
    {
        for (p = 0; p < PageCount; ++p)
        {
            if (Pfns[p] == 0 || (ULONGLONG)Pfns[p] > (PS4_GMC7_DMA_MAX_ADDR >> PAGE_SHIFT))
                return STATUS_INVALID_ADDRESS;
        }
    }

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

    if (Gmc->MmioBase == NULL || Gmc->GartMdlInvalidationFailed)
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }
    if (!Ps4Gmc7SealDmaAdmission(Gmc))
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }
    if (!Ps4GartAllocPagesLocked(Gmc, PageCount, &FirstPage))
    {
        Ps4Gmc7UnsealDmaAdmission(Gmc);
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    GartPt = (volatile ULONGLONG *)Gmc->GartPtVa;
    for (p = 0UL; p < PageCount; p++)
    {
        ULONGLONG PagePhys = Pfns != NULL ? (ULONGLONG)Pfns[p] << PAGE_SHIFT :
                                          BasePhys + ((ULONGLONG)p << PAGE_SHIFT);
        ULONGLONG Pte = (PagePhys & PS4_GMC7_PAGE_ADDR_MASK) |
                        PS4_GMC7_VM_PTE_VALID |
                        PS4_GMC7_VM_PTE_SYSTEM |
                        (Snooped ? PS4_GMC7_VM_PTE_SNOOPED : 0) |
                        PS4_GMC7_VM_PTE_READABLE |
                        (Writable ? PS4_GMC7_VM_PTE_WRITEABLE : 0);
        GartPt[FirstPage + p] = Pte;
    }

    {
        ULONG Response;

        Status = Ps4Gmc7InvalidateTlbFresh(Gmc, 1UL, &Response);
        if (!NT_SUCCESS(Status))
        {
            /* Don't publish an address or reuse its slots after an unconfirmed invalidate. */
            Gmc->GartMdlInvalidationFailed = TRUE;
            *RetainBacking = TRUE;
            for (p = 0; p < PageCount; ++p)
                GartPt[FirstPage + p] = Ps4Gmc7MakeDummyPte(Gmc->DummyPagePhys);
            Ps4Gmc7FlushHdp(Gmc);
            KeReleaseMutex(&Gmc->AllocLock, FALSE);
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GART external map quarantined: response=0x%08lx status=0x%08lx\n",
                      Response, (ULONG)Status);
            return Status;
        }
    }

    Ps4Gmc7UnsealDmaAdmission(Gmc);
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    Alloc->Domain        = PS4_GPU_ALLOC_DOMAIN_GTT;
    Alloc->Size          = (ULONGLONG)PageCount << PAGE_SHIFT;
    Alloc->CpuPhys       = BasePhys;
    Alloc->GpuMcAddr     = Gmc->GartMcBase + ((ULONGLONG)FirstPage << PAGE_SHIFT);
    Alloc->CpuVa         = NULL;
    Alloc->GartStartPage = FirstPage;
    Alloc->PageCount     = PageCount;
    Alloc->CpuVaMapped   = FALSE;

    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Gmc7GartMapExternalContiguous(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG BasePhys,
    _In_ ULONGLONG Size,
    _Out_ PPS4_GPU_ALLOC Alloc,
    _Out_ PBOOLEAN RetainBacking)
{
    if (RetainBacking == NULL)
        return STATUS_INVALID_PARAMETER;
    *RetainBacking = FALSE;
    if (Alloc == NULL)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(Alloc, sizeof(*Alloc));
    if (Size == 0)
        return STATUS_INVALID_PARAMETER;
    if (Size > PS4_GMC7_GART_SIZE_BYTES)
        return STATUS_INSUFFICIENT_RESOURCES;
    return Ps4Gmc7GartMapExternalPages(Gmc, BasePhys, NULL,
                                      (ULONG)((Size + PAGE_SIZE - 1) >> PAGE_SHIFT), TRUE,
                                      !Gmc->UnsnoopedSlab, Alloc, RetainBacking);
}

NTSTATUS
Ps4Gmc7GartMapExternalMdl(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ PMDL Mdl,
    _In_ ULONG Offset,
    _In_ ULONG Size,
    _In_ BOOLEAN Writable,
    _Out_ PPS4_GPU_ALLOC Alloc,
    _Out_ PULONGLONG DmaAddress,
    _Out_ PBOOLEAN RetainBacking)
{
    ULONGLONG Start;
    ULONG ByteOffset, PageCount;
    NTSTATUS Status;

    if (RetainBacking == NULL)
        return STATUS_INVALID_PARAMETER;
    *RetainBacking = FALSE;
    if (Alloc == NULL || DmaAddress == NULL)
        return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(Alloc, sizeof(*Alloc));
    *DmaAddress = 0;
    if (Mdl == NULL || (Mdl->MdlFlags & MDL_IO_SPACE) ||
        !(Mdl->MdlFlags & (MDL_PAGES_LOCKED | MDL_SOURCE_IS_NONPAGED_POOL)) ||
        Size == 0 || Offset >= MmGetMdlByteCount(Mdl) || Size > MmGetMdlByteCount(Mdl) - Offset)
        return STATUS_INVALID_PARAMETER;

    Start = (ULONGLONG)MmGetMdlByteOffset(Mdl) + Offset;
    ByteOffset = (ULONG)(Start & (PAGE_SIZE - 1));
    PageCount = (ULONG)(((ULONGLONG)ByteOffset + Size + PAGE_SIZE - 1) >> PAGE_SHIFT);
    Status = Ps4Gmc7GartMapExternalPages(Gmc, 0, MmGetMdlPfnArray(Mdl) + (Start >> PAGE_SHIFT),
                                        PageCount, Writable, TRUE, Alloc, RetainBacking);
    if (NT_SUCCESS(Status))
        *DmaAddress = Alloc->GpuMcAddr + ByteOffset;
    return Status;
}

NTSTATUS
Ps4Gmc7GartUnmapExternal(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PPS4_GPU_ALLOC Alloc)
{
    ULONG First, Count, Response;
    volatile ULONGLONG *GartPt;
    ULONGLONG DummyPte;
    NTSTATUS Status;

    if (Gmc == NULL || Alloc == NULL || Alloc->Domain != PS4_GPU_ALLOC_DOMAIN_GTT ||
        Alloc->Size == 0 || Alloc->CpuVa != NULL || Alloc->CpuVaMapped)
        return STATUS_INVALID_PARAMETER;
    First = Alloc->GartStartPage;
    Count = Alloc->PageCount;
    if (Count == 0 || First >= PS4_GMC7_GART_PAGE_COUNT ||
        Count > PS4_GMC7_GART_PAGE_COUNT - First)
        return STATUS_INVALID_PARAMETER;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (!Gmc->GartReady || Gmc->GartPtVa == NULL || Gmc->GartBitmap == NULL ||
        Gmc->MmioBase == NULL || Gmc->GartMdlInvalidationFailed)
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }
    if (!Ps4Gmc7SealDmaAdmission(Gmc))
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }
    GartPt = (volatile ULONGLONG *)Gmc->GartPtVa;
    DummyPte = Ps4Gmc7MakeDummyPte(Gmc->DummyPagePhys);
    for (ULONG p = 0; p < Count; ++p)
        GartPt[First + p] = DummyPte;
    Status = Ps4Gmc7InvalidateTlbFresh(Gmc, 1UL, &Response);
    if (NT_SUCCESS(Status))
    {
        for (ULONG p = 0; p < Count; ++p)
            Ps4GartBitClear(Gmc->GartBitmap, First + p);
        ASSERT(Gmc->GartUsedPages >= Count);
        Gmc->GartUsedPages -= Count;
        RtlZeroMemory(Alloc, sizeof(*Alloc));
    }
    else
    {
        Gmc->GartMdlInvalidationFailed = TRUE;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GART external unmap quarantined: response=0x%08lx status=0x%08lx\n",
                  Response, (ULONG)Status);
    }
    if (NT_SUCCESS(Status))
        Ps4Gmc7UnsealDmaAdmission(Gmc);
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}

/* -------------------------------------------------------------------------
 * Writeback (WB) Coherent 32-bit Slot Allocator
 * ------------------------------------------------------------------------- */

NTSTATUS
Ps4Gmc7WbAlloc(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Out_ PULONG SlotIndex)
{
    ULONG Slot;

    if (Gmc == NULL || SlotIndex == NULL || Gmc->WbVa == NULL)
        return STATUS_INVALID_PARAMETER;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

    for (Slot = 0; Slot < PS4_GMC7_WB_SLOTS; Slot++)
    {
        ULONG Word = Slot >> 5;
        ULONG Bit  = 1UL << (Slot & 31UL);

        if ((Gmc->WbUsedMask[Word] & Bit) == 0)
        {
            Gmc->WbUsedMask[Word] |= Bit;
            Gmc->WbVa[Slot] = 0;
            MemoryBarrier();
            KeReleaseMutex(&Gmc->AllocLock, FALSE);
            *SlotIndex = Slot;
            return STATUS_SUCCESS;
        }
    }

    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return STATUS_INSUFFICIENT_RESOURCES;
}

VOID
Ps4Gmc7WbFree(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG SlotIndex)
{
    if (Gmc == NULL || SlotIndex >= PS4_GMC7_WB_SLOTS)
        return;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    Gmc->WbUsedMask[SlotIndex >> 5] &= ~(1UL << (SlotIndex & 31UL));
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
}

ULONG
Ps4Gmc7WbRead32(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG SlotIndex)
{
    if (Gmc == NULL || Gmc->WbVa == NULL || SlotIndex >= PS4_GMC7_WB_SLOTS)
        return 0;

    MemoryBarrier();
    return Gmc->WbVa[SlotIndex];
}

VOID
Ps4Gmc7WbWrite32(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG SlotIndex,
    _In_ ULONG Value)
{
    if (Gmc == NULL || Gmc->WbVa == NULL || SlotIndex >= PS4_GMC7_WB_SLOTS)
        return;

    Gmc->WbVa[SlotIndex] = Value;
    MemoryBarrier();
}

ULONGLONG
Ps4Gmc7WbGpuAddr(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG SlotIndex)
{
    if (Gmc == NULL || Gmc->WbGpuAddr == 0 || SlotIndex >= PS4_GMC7_WB_SLOTS)
        return 0;

    return Gmc->WbGpuAddr + ((ULONGLONG)SlotIndex * sizeof(ULONG));
}

/* -------------------------------------------------------------------------
 * Per-Process 2-Level GPUVM (VMIDs 1..15)
 * ------------------------------------------------------------------------- */

static ULONGLONG
Ps4Gmc7DecodeVmAccessFlags(
    _In_ ULONG Flags)
{
    ULONGLONG PteFlags = 0;

    if ((Flags & (PS4_GMC7_VM_PTE_READABLE | PS4_GMC7_VM_PTE_WRITEABLE)) != 0)
    {
        if ((Flags & PS4_GMC7_VM_PTE_READABLE) != 0)
            PteFlags |= PS4_GMC7_VM_PTE_READABLE;
        if ((Flags & PS4_GMC7_VM_PTE_WRITEABLE) != 0)
            PteFlags |= PS4_GMC7_VM_PTE_WRITEABLE;
        return PteFlags;
    }

    if ((Flags & (PS4GPU_VM_FLAG_READABLE | PS4GPU_VM_FLAG_WRITEABLE)) != 0)
    {
        if ((Flags & PS4GPU_VM_FLAG_READABLE) != 0)
            PteFlags |= PS4_GMC7_VM_PTE_READABLE;
        if ((Flags & PS4GPU_VM_FLAG_WRITEABLE) != 0)
            PteFlags |= PS4_GMC7_VM_PTE_WRITEABLE;
        return PteFlags;
    }

    return PS4_GMC7_VM_PTE_READABLE | PS4_GMC7_VM_PTE_WRITEABLE;
}

/* CIK walks 64-bit entries with a 40-bit, 4 KiB-aligned address. */
BOOLEAN
Ps4Gmc7EncodeVmEntry(
    _In_ ULONGLONG Address,
    _In_ ULONGLONG Flags,
    _Out_ PULONGLONG Entry)
{
    *Entry = 0;
    if ((Address & ~PS4_GMC7_PAGE_ADDR_MASK) != 0)
        return FALSE;
    *Entry = Address | PS4_GMC7_VM_PTE_VALID | Flags;
    return TRUE;
}

static ULONGLONG
Ps4Gmc7VmBackingPageAddress(
    _In_ const PS4_GPU_ALLOC *Alloc,
    _In_ ULONGLONG Offset)
{
    if (Alloc->CpuPhys != 0)
        return Alloc->CpuPhys + Offset;
    return (ULONGLONG)MmGetPhysicalAddress((PUCHAR)Alloc->CpuVa + (SIZE_T)Offset).QuadPart;
}

static NTSTATUS
Ps4Gmc7InvalidateVmLocked(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId)
{
    ULONG Response = 0;
    NTSTATUS Status = Ps4Gmc7InvalidateTlbFresh(Gmc, 1UL << VmId, &Response);

    if (!NT_SUCCESS(Status))
    {
        /* A late response cannot be attributed to any later request. */
        Gmc->Vms[VmId].RootQuarantined = TRUE;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GMC7 VMID %lu quarantined, response=%08lx status=%08lx\n",
                  VmId, Response, (ULONG)Status);
    }
    return Status;
}

static NTSTATUS
Ps4Gmc7SwitchVmRootLocked(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId,
    _In_ const PS4_GPU_ALLOC *Root)
{
    ULONG Reg = Ps4VmBaseReg(VmId);
    ULONG Pfn;

    ASSERT(VmId != 0 && VmId < PS4_GMC7_MAX_VMIDS);
    if (!Gmc->GartReady || Gmc->MmioBase == NULL)
        return STATUS_DEVICE_NOT_READY;
    if (Root->Domain != PS4_GPU_ALLOC_DOMAIN_VRAM ||
        Root->Size < PAGE_SIZE ||
        Root->GpuMcAddr == 0 || (Root->GpuMcAddr & ~PS4_GMC7_PAGE_ADDR_MASK) != 0)
        return STATUS_INVALID_ADDRESS;

    Pfn = (ULONG)(Root->GpuMcAddr >> PAGE_SHIFT);
    Ps4Gmc7FlushHdp(Gmc);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, Reg, Pfn);
    if (Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, Reg) != Pfn)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GMC7 root write unconfirmed vmid=%lu pfn=%08lx\n", VmId, Pfn);
        return STATUS_IO_DEVICE_ERROR;
    }
    return Ps4Gmc7InvalidateVmLocked(Gmc, VmId);
}

static BOOLEAN
Ps4Gmc7VmidAvailableLocked(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG VmId)
{
    ASSERT(VmId != 0 && VmId < PS4_GMC7_MAX_VMIDS);
    return !Gmc->Vms[VmId].Active && !Gmc->Vms[VmId].RootQuarantined &&
           (VmId != PS4_UVD_ALIAS_VMID || !Gmc->UvdAliasVmidReserved);
}

static ULONG
Ps4Gmc7FindFreeVmidLocked(_In_ const PS4_GMC7_STATE *Gmc)
{
    for (ULONG VmId = 1; VmId < PS4_GMC7_MAX_VMIDS; ++VmId)
    {
        if (Ps4Gmc7VmidAvailableLocked(Gmc, VmId))
            return VmId;
    }
    return 0;
}

#ifdef PS4GPU_ENABLE_VIDMM_VRAM
NTSTATUS
Ps4Gmc7FlushProbeTables(
    _In_ PPS4_GMC7_STATE Gmc)
{
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (Gmc->PciDeviceId != PS4_PCI_DEV_LIVERPOOL_3)
        return STATUS_NOT_SUPPORTED;
    if (!Gmc->GartReady || Gmc->MmioBase == NULL)
        return STATUS_DEVICE_NOT_READY;

    /* Isolate the extra BIF request used by Linux's PS4 SAMU VM path.
     * The read orders the write; it does not report flush completion. */
    Ps4Gmc7FlushHdp(Gmc);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmGARLIC_FLUSH_REQ,
                  GARLIC_FLUSH_REQ__FLUSH_REQ_MASK);
    if (Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT1_CNTL) == MAXULONG)
        return STATUS_DEVICE_NOT_CONNECTED;
    return STATUS_SUCCESS;
}

#define PS4_PROBE_VM_CONTROL_MASK (VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK | \
                                   VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH_MASK | \
                                   VM_CONTEXT_CNTL__PAGE_TABLE_BLOCK_SIZE_MASK)
#define PS4_PROBE_VM_TWO_LEVELS (1UL << VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH__SHIFT)
#define PS4_PROBE_VM_ISOLATION_MASK (VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_1_MASK | \
                                     VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_2_MASK)

static BOOLEAN
Ps4Gmc7ProbeVmRegistersMatch(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG VmId,
    _In_ ULONG Base,
    _In_ ULONG Start,
    _In_ ULONG End)
{
    return Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, Ps4VmBaseReg(VmId)) == Base &&
           Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, Ps4VmStartReg(VmId)) == Start &&
           Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, Ps4VmEndReg(VmId)) == End;
}

NTSTATUS
Ps4Gmc7ConfirmGartForGfxReset(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    NTSTATUS Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONG Response = 0;
    ULONG InvalidateMask = 1UL;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (Gmc->GartMdlInvalidationFailed)
    {
        Status = STATUS_DEVICE_NOT_READY;
        goto Exit;
    }
    if (!Gmc->GartReady || Gmc->MmioBase == NULL ||
        Gmc->GartPtAlloc.Domain != PS4_GPU_ALLOC_DOMAIN_VRAM || Gmc->GartPtAlloc.GpuMcAddr == 0 ||
        Gmc->GartSize == 0 ||
        !Ps4Gmc7ProbeVmRegistersMatch(Gmc, 0, (ULONG)(Gmc->GartPtAlloc.GpuMcAddr >> PAGE_SHIFT),
                                    (ULONG)(Gmc->GartMcBase >> PAGE_SHIFT),
                                    (ULONG)((Gmc->GartMcBase + Gmc->GartSize - 1) >> PAGE_SHIFT)) ||
        (Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT0_CNTL) &
         (VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK | VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH_MASK)) !=
            VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK)
        goto Exit;

    for (ULONG VmId = 1; VmId < PS4_GMC7_MAX_VMIDS; ++VmId)
    {
        if (!Ps4Gmc7VmidAvailableLocked(Gmc, VmId))
        {
            const PS4_GPU_VM *Vm = &Gmc->Vms[VmId];

            if (!Vm->Active || Vm->RootQuarantined ||
                Vm->PageTables != NULL ||
                Vm->PageDir.Domain != PS4_GPU_ALLOC_DOMAIN_VRAM ||
                Vm->PageDir.Size < PAGE_SIZE ||
                Vm->PageDir.GpuMcAddr == 0 ||
                Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength,
                             Ps4VmBaseReg(VmId)) !=
                    (ULONG)(Vm->PageDir.GpuMcAddr >> PAGE_SHIFT))
            {
                Status = STATUS_DEVICE_BUSY;
                goto Exit;
            }
            InvalidateMask |= 1UL << VmId;
        }
    }

    Status = Ps4Gmc7InvalidateTlbFresh(Gmc, InvalidateMask, &Response);
    if (!NT_SUCCESS(Status))
        Gmc->GartMdlInvalidationFailed = TRUE;

Exit:
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    if (!NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GFX7 reset GART proof failed (0x%08lx response=%08lx)\n", (ULONG)Status, Response);
    return Status;
}

NTSTATUS
Ps4Gmc7SetIsolationProbeMask(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Inout_ PULONG SavedDisable,
    _In_ BOOLEAN Restore)
{
    volatile UCHAR *Mmio = Gmc->MmioBase;
    const ULONG Size = Gmc->MmioLength;
    const ULONGLONG IdleRoot = Gmc->IdleVmPageDir.GpuMcAddr;
    ULONG Disable, Expected, Readback;
    NTSTATUS Status = STATUS_DEVICE_CONFIGURATION_ERROR;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL && Restore == (*SavedDisable != 0));
    if (Gmc->PciDeviceId != PS4_PCI_DEV_LIVERPOOL_3)
        return STATUS_NOT_SUPPORTED;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (!Gmc->GartReady || Mmio == NULL || IdleRoot == 0 ||
        (Ps4RegRead32(Mmio, Size, mmVM_CONTEXT1_CNTL) & PS4_PROBE_VM_CONTROL_MASK) !=
            (VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK | PS4_PROBE_VM_TWO_LEVELS))
        goto Exit;

    /* Both roots must be idle, including after a failed bind or detach. */
    for (ULONG VmId = 1; VmId <= 2; ++VmId)
    {
        const PS4_GPU_VM *Vm = &Gmc->Vms[VmId];

        if (!Ps4Gmc7VmidAvailableLocked(Gmc, VmId) || Vm->PageDir.Size != 0 ||
            Vm->InFlightSubmits != 0 || Vm->MutationPending ||
            !Ps4Gmc7ProbeVmRegistersMatch(Gmc, VmId, (ULONG)(IdleRoot >> PAGE_SHIFT),
                                         0, PS4_GPUVM_MAX_PFN - 1))
        {
            Status = STATUS_DEVICE_BUSY;
            goto Exit;
        }
    }

    Disable = Ps4RegRead32(Mmio, Size, mmVM_CONTEXTS_DISABLE);
    if (Disable == MAXULONG)
        goto Exit;
    if (!Restore)
    {
        if ((Disable & PS4_PROBE_VM_ISOLATION_MASK) != PS4_PROBE_VM_ISOLATION_MASK)
        {
            Status = STATUS_NOT_SUPPORTED;
            goto Exit;
        }
        *SavedDisable = Disable;
    }
    /* Root switches provide the fresh TLB acknowledgements while unmasked. */
    Expected = Restore ? *SavedDisable : Disable & ~PS4_PROBE_VM_ISOLATION_MASK;
    Ps4RegWrite32(Mmio, Size, mmVM_CONTEXTS_DISABLE, Expected);
    Readback = Ps4RegRead32(Mmio, Size, mmVM_CONTEXTS_DISABLE);
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GMC7 isolation probe contexts-disable=%08lx expected=%08lx readback=%08lx restore=%u\n",
              Disable, Expected, Readback, Restore);
    Status = Readback == Expected ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
Exit:
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gmc7PrepareGartProbe(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ BOOLEAN Bind,
    _In_ BOOLEAN EnableMaskedVmid,
    _Out_ PULONG SavedControl,
    _Out_ PULONG SavedDisable)
{
    volatile UCHAR *Mmio = Gmc->MmioBase;
    const ULONG Size = Gmc->MmioLength;
    ULONG Base, Start, End, Control, GartControl, Disable;
    NTSTATUS Status = STATUS_DEVICE_CONFIGURATION_ERROR;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    *SavedControl = 0;
    *SavedDisable = 0;
    if (Gmc->PciDeviceId != PS4_PCI_DEV_LIVERPOOL_3)
        return STATUS_NOT_SUPPORTED;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (!Gmc->GartReady || Gmc->GartMdlInvalidationFailed || Mmio == NULL ||
        Gmc->GartPtAlloc.Domain != PS4_GPU_ALLOC_DOMAIN_VRAM ||
        Gmc->GartPtAlloc.GpuMcAddr == 0 || Gmc->GartSize == 0 ||
        Gmc->GartMcBase >= PS4_GMC7_MC_ADDR_LIMIT ||
        Gmc->GartSize > PS4_GMC7_MC_ADDR_LIMIT - Gmc->GartMcBase ||
        ((Gmc->GartMcBase | Gmc->GartSize) & (PAGE_SIZE - 1)) != 0 ||
        (Gmc->GartPtAlloc.GpuMcAddr & ~PS4_GMC7_PAGE_ADDR_MASK) != 0 ||
        Gmc->GartPtAlloc.Size < (Gmc->GartSize >> PAGE_SHIFT) * sizeof(ULONGLONG) ||
        Gmc->IdleVmPageDir.GpuMcAddr == 0)
        goto Exit;

    /* This borrows the live GART, so no client may own a nonzero VMID. */
    for (ULONG VmId = 1; VmId < PS4_GMC7_MAX_VMIDS; ++VmId)
    {
        if (!Ps4Gmc7VmidAvailableLocked(Gmc, VmId) || Gmc->Vms[VmId].PageDir.Size != 0 ||
            Gmc->Vms[VmId].InFlightSubmits != 0 || Gmc->Vms[VmId].MutationPending ||
            !Ps4Gmc7ProbeVmRegistersMatch(Gmc, VmId, (ULONG)(Gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT),
                                         0, PS4_GPUVM_MAX_PFN - 1))
        {
            Status = STATUS_DEVICE_BUSY;
            goto Exit;
        }
    }

    Base = (ULONG)(Gmc->GartPtAlloc.GpuMcAddr >> PAGE_SHIFT);
    Start = (ULONG)(Gmc->GartMcBase >> PAGE_SHIFT);
    End = (ULONG)((Gmc->GartMcBase + Gmc->GartSize - 1) >> PAGE_SHIFT);
    GartControl = Ps4RegRead32(Mmio, Size, mmVM_CONTEXT0_CNTL);
    Control = Ps4RegRead32(Mmio, Size, mmVM_CONTEXT1_CNTL);
    Disable = Ps4RegRead32(Mmio, Size, mmVM_CONTEXTS_DISABLE);
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GMC7 GART probe contexts-disable=%08lx enable-vmid1=%u bind=%u\n",
              Disable, EnableMaskedVmid, Bind);
    if (Disable == MAXULONG)
        goto Exit;
    if (EnableMaskedVmid && !(Disable & VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_1_MASK))
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }
    if (!Ps4Gmc7ProbeVmRegistersMatch(Gmc, 0, Base, Start, End) ||
        (GartControl & (VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK | VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH_MASK)) !=
            VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK ||
        (Control & PS4_PROBE_VM_CONTROL_MASK) !=
            (VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK | PS4_PROBE_VM_TWO_LEVELS))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GMC7 GART probe unexpected VM geometry: cntl0=%08lx cntl1=%08lx\n",
                  GartControl, Control);
        (VOID)Ps4Gmc7CheckProbeVmState(Gmc, 0, 0, FALSE, 0);
        goto Exit;
    }

    if (!Bind)
    {
        Status = STATUS_SUCCESS;
        goto Exit;
    }

    *SavedControl = Control;
    if (EnableMaskedVmid)
        *SavedDisable = Disable;
    /* VMID 0 retains the firmware block-size bits even with a flat table. */
    Control = (Control & ~PS4_PROBE_VM_CONTROL_MASK) | (GartControl & PS4_PROBE_VM_CONTROL_MASK);
    Ps4Gmc7FlushHdp(Gmc);
    Ps4RegWrite32(Mmio, Size, Ps4VmBaseReg(1), Base);
    Ps4RegWrite32(Mmio, Size, Ps4VmStartReg(1), Start);
    Ps4RegWrite32(Mmio, Size, Ps4VmEndReg(1), End);
    Ps4RegWrite32(Mmio, Size, mmVM_CONTEXT1_CNTL, Control);
    if (!Ps4Gmc7ProbeVmRegistersMatch(Gmc, 1, Base, Start, End) ||
        Ps4RegRead32(Mmio, Size, mmVM_CONTEXT1_CNTL) != Control)
        goto Exit;

    if (EnableMaskedVmid)
    {
        ULONG Enabled = Disable & ~VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_1_MASK;

        Ps4RegWrite32(Mmio, Size, mmVM_CONTEXTS_DISABLE, Enabled);
        if (Ps4RegRead32(Mmio, Size, mmVM_CONTEXTS_DISABLE) != Enabled)
            goto Exit;
    }
    Status = Ps4Gmc7InvalidateVmLocked(Gmc, 1);
    if (NT_SUCCESS(Status))
    {
        Gmc->Vms[1].VmId = 1;
        Gmc->Vms[1].Active = TRUE;
        Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GMC7 GART probe mirrored base/start/end=%08lx/%08lx/%08lx cntl=%08lx\n",
                  Base, Start, End, Control);
    }
Exit:
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gmc7RestoreGartProbe(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG SavedControl,
    _In_ ULONG SavedDisable,
    _In_ BOOLEAN DmaRetired)
{
    volatile UCHAR *Mmio = Gmc->MmioBase;
    const ULONG Size = Gmc->MmioLength;
    const ULONG Base = (ULONG)(Gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT);
    PPS4_GPU_VM Vm = &Gmc->Vms[1];
    NTSTATUS Status = STATUS_DEVICE_NOT_READY;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL && SavedControl != 0);
    ASSERT(Vm->PageTables == NULL && Vm->PageDir.Size == 0);
    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (!DmaRetired || Vm->InFlightSubmits != 0 || !Gmc->GartReady || Mmio == NULL)
        goto Exit;

    if (SavedDisable != 0)
        Ps4RegWrite32(Mmio, Size, mmVM_CONTEXTS_DISABLE, SavedDisable);
    Ps4RegWrite32(Mmio, Size, Ps4VmBaseReg(1), Base);
    Ps4RegWrite32(Mmio, Size, Ps4VmStartReg(1), 0);
    Ps4RegWrite32(Mmio, Size, Ps4VmEndReg(1), PS4_GPUVM_MAX_PFN - 1);
    Ps4RegWrite32(Mmio, Size, mmVM_CONTEXT1_CNTL, SavedControl);
    Status = STATUS_IO_DEVICE_ERROR;
    if (Ps4Gmc7ProbeVmRegistersMatch(Gmc, 1, Base, 0, PS4_GPUVM_MAX_PFN - 1) &&
        Ps4RegRead32(Mmio, Size, mmVM_CONTEXT1_CNTL) == SavedControl &&
        (SavedDisable == 0 || Ps4RegRead32(Mmio, Size, mmVM_CONTEXTS_DISABLE) == SavedDisable))
    {
        /* Remove the alias even after a bind timeout, but never accept a late
         * acknowledgement as proof that the restored context was invalidated. */
        Status = Vm->RootQuarantined ? STATUS_DEVICE_NOT_READY : Ps4Gmc7InvalidateVmLocked(Gmc, 1);
    }
    if (NT_SUCCESS(Status))
        RtlZeroMemory(Vm, sizeof(*Vm));
Exit:
    if (!NT_SUCCESS(Status))
        Vm->RootQuarantined = TRUE;
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gmc7BeginFlatProbe(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Out_ PULONG SavedControl)
{
    volatile UCHAR *Mmio = Gmc->MmioBase;
    ULONG Size = Gmc->MmioLength;
    const ULONG EndReg = Ps4VmEndReg(1);
    ULONG Control, FlatControl;
    NTSTATUS Status = STATUS_DEVICE_CONFIGURATION_ERROR;

    *SavedControl = 0;
    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    for (ULONG VmId = 1; VmId < PS4_GMC7_MAX_VMIDS; ++VmId)
    {
        if (!Ps4Gmc7VmidAvailableLocked(Gmc, VmId) ||
            Ps4RegRead32(Mmio, Size, Ps4VmBaseReg(VmId)) != Gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT)
        {
            Status = STATUS_DEVICE_BUSY;
            goto Exit;
        }
    }
    Control = Ps4RegRead32(Mmio, Size, mmVM_CONTEXT1_CNTL);
    if ((Control & PS4_PROBE_VM_CONTROL_MASK) !=
            (VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK | PS4_PROBE_VM_TWO_LEVELS) ||
        Ps4RegRead32(Mmio, Size, Ps4VmStartReg(1)) != 0 ||
        Ps4RegRead32(Mmio, Size, EndReg) != PS4_GPUVM_MAX_PFN - 1)
        goto Exit;

    *SavedControl = Control;
    FlatControl = Control & ~VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH_MASK;
    Ps4RegWrite32(Mmio, Size, EndReg, PS4_GPUVM_PT_ENTRIES - 1);
    Ps4RegWrite32(Mmio, Size, mmVM_CONTEXT1_CNTL, FlatControl);
    if (Ps4RegRead32(Mmio, Size, EndReg) == PS4_GPUVM_PT_ENTRIES - 1 &&
        Ps4RegRead32(Mmio, Size, mmVM_CONTEXT1_CNTL) == FlatControl)
        Status = STATUS_SUCCESS; /* The following root bind invalidates VMID 1. */

Exit:
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gmc7EndFlatProbe(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG SavedControl)
{
    volatile UCHAR *Mmio = Gmc->MmioBase;
    ULONG Size = Gmc->MmioLength;
    const ULONG EndReg = Ps4VmEndReg(1);
    NTSTATUS Status = STATUS_DEVICE_CONFIGURATION_ERROR;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    if (Ps4Gmc7VmidAvailableLocked(Gmc, 1) &&
        Ps4RegRead32(Mmio, Size, Ps4VmBaseReg(1)) == Gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT)
    {
        Ps4RegWrite32(Mmio, Size, mmVM_CONTEXT1_CNTL, SavedControl);
        Ps4RegWrite32(Mmio, Size, EndReg, PS4_GPUVM_MAX_PFN - 1);
        if (Ps4RegRead32(Mmio, Size, mmVM_CONTEXT1_CNTL) == SavedControl &&
            Ps4RegRead32(Mmio, Size, EndReg) == PS4_GPUVM_MAX_PFN - 1)
            Status = Ps4Gmc7InvalidateVmLocked(Gmc, 1);
    }
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gmc7CheckProbeVmState(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG VmId,
    _In_ ULONGLONG RootMc,
    _In_ BOOLEAN Flat,
    _In_ ULONG SavedDisable)
{
    volatile UCHAR *Mmio = Gmc->MmioBase;
    ULONG Size = Gmc->MmioLength;
    ULONG Base, Start, End, Control;

    ASSERT(VmId < PS4_GMC7_MAX_VMIDS);
    Base = Ps4RegRead32(Mmio, Size, Ps4VmBaseReg(VmId));
    Start = Ps4RegRead32(Mmio, Size, Ps4VmStartReg(VmId));
    End = Ps4RegRead32(Mmio, Size, Ps4VmEndReg(VmId));
    Control = Ps4RegRead32(Mmio, Size, VmId != 0 ? mmVM_CONTEXT1_CNTL : mmVM_CONTEXT0_CNTL);
    Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GMC7 probe vmid=%lu base/start/end=%08lx/%08lx/%08lx cntl=%08lx l2=%08lx l1=%08lx\n",
              VmId, Base, Start, End, Control,
              Ps4RegRead32(Mmio, Size, mmVM_L2_CNTL),
              Ps4RegRead32(Mmio, Size, mmMC_VM_MX_L1_TLB_CNTL));
    if (SavedDisable != 0)
    {
        ULONG Disable = Ps4RegRead32(Mmio, Size, mmVM_CONTEXTS_DISABLE);

        if (Disable != (SavedDisable & ~PS4_PROBE_VM_ISOLATION_MASK))
        {
            Ps4GpuLog(Ps4GpuLogProbe, "ps4gpu: GMC7 isolation probe mask changed vmid=%lu contexts-disable=%08lx\n",
                      VmId, Disable);
            return STATUS_IO_DEVICE_ERROR;
        }
    }
    if (VmId != 0 &&
        (Base != RootMc >> PAGE_SHIFT || Start != 0 ||
         End != (Flat ? PS4_GPUVM_PT_ENTRIES : PS4_GPUVM_MAX_PFN) - 1 ||
         (Control & PS4_PROBE_VM_CONTROL_MASK) !=
             (VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK | (Flat ? 0 : PS4_PROBE_VM_TWO_LEVELS))))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Gmc7VmBindReservedRoot(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONGLONG RootMc,
    _In_ ULONG RequestedVmId,
    _In_ BOOLEAN Flat,
    _In_ BOOLEAN IsolationProbe,
    _Out_ PULONG OutVmId)
{
    const PS4_VRAM_RESERVATION *Range = &Gmc->WddmVramReserve;
    PS4_GPU_ALLOC Root = {0};
    ULONG VmId;
    NTSTATUS Status;

    *OutVmId = 0;
    if (RequestedVmId >= PS4_GMC7_MAX_VMIDS || (Flat && RequestedVmId != 1) ||
        (IsolationProbe && (Flat || RequestedVmId == 0)))
        return STATUS_INVALID_PARAMETER;

    Root.Domain = PS4_GPU_ALLOC_DOMAIN_VRAM;
    Root.Size = (Flat ? PS4_GPUVM_PT_ENTRIES : PS4_GPUVM_PDE_COUNT) * sizeof(ULONGLONG);
    Root.GpuMcAddr = RootMc;
    if (RootMc == 0 || (RootMc & ~PS4_GMC7_PAGE_ADDR_MASK) != 0 ||
        RootMc < Range->GpuMcAddr || Root.Size > Range->Size ||
        RootMc - Range->GpuMcAddr > Range->Size - Root.Size)
        return STATUS_INVALID_ADDRESS;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    for (VmId = 1; VmId < PS4_GMC7_MAX_VMIDS; ++VmId)
    {
        const PS4_GPU_VM *Vm = &Gmc->Vms[VmId];

        /* Only the two-level isolation probe may keep another reserved
         * root active. Never alias its directory or bypass quarantine. */
        if (Vm->PageTables == NULL && Vm->PageDir.Size != 0 &&
            (!IsolationProbe || !Vm->Active || Vm->RootQuarantined ||
             Vm->PageDir.Size != Root.Size ||
             (RootMc < Vm->PageDir.GpuMcAddr + Vm->PageDir.Size &&
              Vm->PageDir.GpuMcAddr < RootMc + Root.Size)))
        {
            KeReleaseMutex(&Gmc->AllocLock, FALSE);
            return STATUS_DEVICE_BUSY;
        }
    }
    VmId = RequestedVmId != 0 ? RequestedVmId : Ps4Gmc7FindFreeVmidLocked(Gmc);
    if (VmId == 0)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    else if (!Ps4Gmc7VmidAvailableLocked(Gmc, VmId))
    {
        Status = STATUS_DEVICE_BUSY;
    }
    else
    {
        PPS4_GPU_VM Vm = &Gmc->Vms[VmId];

        ASSERT(Vm->PageTables == NULL && Vm->PageDir.Size == 0);
        Status = Ps4Gmc7SwitchVmRootLocked(Gmc, VmId, &Root);
        if (NT_SUCCESS(Status))
        {
            Vm->VmId = VmId;
            Vm->PageDir = Root;
            Vm->Active = TRUE;
            *OutVmId = VmId;
        }
        else if (Status != STATUS_DEVICE_NOT_READY)
        {
            Vm->VmId = VmId;
            Vm->PageDir = Root;
            Vm->RootQuarantined = TRUE;
            *OutVmId = VmId;
        }
    }
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gmc7VmInvalidateReservedRoot(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId)
{
    const PS4_GPU_VM *Vm;
    NTSTATUS Status;

    if (VmId == 0 || VmId >= PS4_GMC7_MAX_VMIDS)
        return STATUS_INVALID_PARAMETER;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    Vm = &Gmc->Vms[VmId];
    if (!Vm->Active || Vm->PageTables != NULL || Vm->PageDir.Size == 0)
        Status = STATUS_INVALID_HANDLE;
    else if (!Gmc->GartReady || Gmc->MmioBase == NULL || Vm->RootQuarantined || Vm->InFlightSubmits != 0)
        Status = STATUS_DEVICE_NOT_READY;
    else
        Status = Ps4Gmc7InvalidateVmLocked(Gmc, VmId);
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gmc7VmReleaseReservedRoot(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId,
    _In_ BOOLEAN DmaRetired)
{
    PPS4_GPU_VM Vm;
    NTSTATUS Status;

    if (VmId == 0 || VmId >= PS4_GMC7_MAX_VMIDS)
        return STATUS_INVALID_PARAMETER;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
    Vm = &Gmc->Vms[VmId];
    if (Vm->PageTables != NULL || Vm->PageDir.Size == 0 ||
        (!Vm->Active && !Vm->RootQuarantined))
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else if (!DmaRetired || Vm->InFlightSubmits != 0 || Vm->RootQuarantined)
    {
        Vm->RootQuarantined = TRUE;
        Status = STATUS_DEVICE_NOT_READY;
    }
    else
    {
        Status = Ps4Gmc7SwitchVmRootLocked(Gmc, VmId, &Gmc->IdleVmPageDir);
        if (NT_SUCCESS(Status))
            RtlZeroMemory(Vm, sizeof(*Vm));
        else
            Vm->RootQuarantined = TRUE;
    }
    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}
#endif

NTSTATUS
Ps4Gmc7VmCreate(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _Out_ PULONG OutVmId)
{
    PS4_GPU_ALLOC PdAlloc;
    PS4_GPU_ALLOC *PageTables;
    NTSTATUS Status;
    ULONG VmId;

    if (Gmc == NULL || OutVmId == NULL || !Gmc->GartReady)
        return STATUS_INVALID_PARAMETER;

    *OutVmId = 0;
    RtlZeroMemory(&PdAlloc, sizeof(PdAlloc));

    Status = Ps4Gmc7VramAlloc(Gmc,
                              (ULONGLONG)PS4_GPUVM_PDE_COUNT * sizeof(ULONGLONG),
                              PAGE_SIZE,
                              TRUE,
                              &PdAlloc);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(PdAlloc.CpuVa, (SIZE_T)PdAlloc.Size);

    PageTables = (PS4_GPU_ALLOC *)ExAllocatePoolWithTag(
        NonPagedPool,
        PS4_GPUVM_PDE_COUNT * sizeof(PS4_GPU_ALLOC),
        PS4_VM_POOL_TAG);
    if (PageTables == NULL)
    {
        Ps4Gmc7VramFree(Gmc, &PdAlloc);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(PageTables, PS4_GPUVM_PDE_COUNT * sizeof(PS4_GPU_ALLOC));

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

    VmId = Ps4Gmc7FindFreeVmidLocked(Gmc);
    if (VmId == 0)
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        ExFreePoolWithTag(PageTables, PS4_VM_POOL_TAG);
        Ps4Gmc7VramFree(Gmc, &PdAlloc);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    ASSERT(Gmc->Vms[VmId].PageTables == NULL);
    Gmc->Vms[VmId].VmId       = VmId;
    Gmc->Vms[VmId].PageDir    = PdAlloc;
    Gmc->Vms[VmId].PageTables = PageTables;

    Status = Ps4Gmc7SwitchVmRootLocked(Gmc, VmId, &PdAlloc);
    if (!NT_SUCCESS(Status))
        Gmc->Vms[VmId].RootQuarantined = TRUE;
    else
    {
        Gmc->Vms[VmId].Active = TRUE;
        *OutVmId = VmId;
    }

    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}

NTSTATUS
Ps4Gmc7VmDestroy(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId)
{
    PS4_GPU_ALLOC PdAlloc;
    PS4_GPU_ALLOC *PageTables;
    PPS4_GPU_VM Vm;
    ULONG i;
    NTSTATUS Status;

    if (Gmc == NULL || VmId == 0 || VmId >= PS4_GMC7_MAX_VMIDS)
        return STATUS_INVALID_PARAMETER;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

    Vm = &Gmc->Vms[VmId];
    if (Vm->PageTables == NULL)
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_INVALID_HANDLE;
    }

    if (Gmc->GartReady)
    {
        if (Vm->InFlightSubmits != 0)
        {
            KeReleaseMutex(&Gmc->AllocLock, FALSE);
            return STATUS_DEVICE_BUSY;
        }
        Status = Vm->RootQuarantined ? STATUS_DEVICE_NOT_READY :
            Ps4Gmc7SwitchVmRootLocked(Gmc, VmId, &Gmc->IdleVmPageDir);
        if (!NT_SUCCESS(Status))
        {
            Vm->RootQuarantined = TRUE;
            KeReleaseMutex(&Gmc->AllocLock, FALSE);
            return Status;
        }
    }

    PdAlloc    = Vm->PageDir;
    PageTables = Vm->PageTables;
    RtlZeroMemory(Vm, sizeof(*Vm));
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    for (i = 0; i < PS4_GPUVM_PDE_COUNT; i++)
    {
        if (PageTables[i].Size != 0)
            Ps4Gmc7VramFree(Gmc, &PageTables[i]);
    }
    ExFreePoolWithTag(PageTables, PS4_VM_POOL_TAG);
    if (PdAlloc.Size != 0)
        Ps4Gmc7VramFree(Gmc, &PdAlloc);
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Gmc7VmMap(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId,
    _In_ ULONGLONG GpuVa,
    _In_ const PS4_GPU_ALLOC *Alloc,
    _In_ ULONGLONG AllocOffset,
    _In_ ULONGLONG Size,
    _In_ ULONG Flags)
{
    NTSTATUS Status;
    ULONGLONG AccessFlags;
    ULONGLONG StartPfn;
    ULONGLONG TotalPages;
    ULONGLONG Page;

    if ((Flags & PS4GPU_VM_FLAG_UNMAP) != 0)
        return Ps4Gmc7VmUnmap(Gmc, VmId, GpuVa, Size);

    if (Gmc == NULL || Alloc == NULL || !Gmc->GartReady ||
        VmId == 0 || VmId >= PS4_GMC7_MAX_VMIDS || Size == 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (((GpuVa | AllocOffset | Size) & ((ULONGLONG)PAGE_SIZE - 1ULL)) != 0)
        return STATUS_INVALID_PARAMETER;

    if (GpuVa >= PS4_GPUVM_MAX_BYTES || Size > PS4_GPUVM_MAX_BYTES - GpuVa)
        return STATUS_INVALID_PARAMETER;

    if (Alloc->Size == 0 || AllocOffset >= Alloc->Size || Size > Alloc->Size - AllocOffset)
        return STATUS_INVALID_PARAMETER;

    if (Alloc->Domain != PS4_GPU_ALLOC_DOMAIN_VRAM &&
        Alloc->Domain != PS4_GPU_ALLOC_DOMAIN_GTT)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Alloc->CpuPhys == 0 &&
        (Alloc->Domain == PS4_GPU_ALLOC_DOMAIN_VRAM || Alloc->CpuVa == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    AccessFlags = Ps4Gmc7DecodeVmAccessFlags(Flags);
    StartPfn    = GpuVa >> PAGE_SHIFT;
    TotalPages  = Size >> PAGE_SHIFT;

    if (Alloc->Domain == PS4_GPU_ALLOC_DOMAIN_GTT)
        AccessFlags |= PS4_GMC7_VM_PTE_SYSTEM | PS4_GMC7_VM_PTE_SNOOPED;
    if (Alloc->CpuPhys != 0)
    {
        ULONGLONG Base = Alloc->CpuPhys;

        if ((Base & ~PS4_GMC7_PAGE_ADDR_MASK) != 0 ||
            AllocOffset >= PS4_GMC7_MC_ADDR_LIMIT - Base ||
            Size > PS4_GMC7_MC_ADDR_LIMIT - Base - AllocOffset)
            return STATUS_INVALID_ADDRESS;
    }
    else
    {
        if (AllocOffset + Size - 1 > MAXULONG_PTR - (ULONG_PTR)Alloc->CpuVa)
            return STATUS_INVALID_ADDRESS;
        for (Page = 0; Page < TotalPages; ++Page)
        {
            ULONGLONG Entry;
            ULONGLONG Physical = Ps4Gmc7VmBackingPageAddress(Alloc, AllocOffset + (Page << PAGE_SHIFT));

            if (Physical == 0 || !Ps4Gmc7EncodeVmEntry(Physical, AccessFlags, &Entry))
                return STATUS_INVALID_ADDRESS;
        }
    }

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

    /* Prepare all child tables before publishing any live leaf entries. */
    for (Page = 0; Page < TotalPages;)
    {
        PS4_GPU_VM *Vm = &Gmc->Vms[VmId];
        ULONGLONG CurPfn = StartPfn + Page;
        ULONG PdeIdx = (ULONG)(CurPfn / PS4_GPUVM_PT_ENTRIES);
        ULONG PteIdx = (ULONG)(CurPfn % PS4_GPUVM_PT_ENTRIES);

        if (!Vm->Active || Vm->RootQuarantined || Vm->PageDir.CpuVa == NULL || Vm->PageTables == NULL)
        {
            KeReleaseMutex(&Gmc->AllocLock, FALSE);
            return STATUS_INVALID_HANDLE;
        }

        if (Vm->PageTables[PdeIdx].CpuVa == NULL)
        {
            PS4_GPU_ALLOC NewPt;
            ULONGLONG Pde;

            KeReleaseMutex(&Gmc->AllocLock, FALSE);

            RtlZeroMemory(&NewPt, sizeof(NewPt));
            Status = Ps4Gmc7VramAlloc(Gmc, PAGE_SIZE, PAGE_SIZE, TRUE, &NewPt);
            if (!NT_SUCCESS(Status))
                return Status;

            if (!Ps4Gmc7EncodeVmEntry(NewPt.GpuMcAddr, 0, &Pde))
            {
                Ps4Gmc7VramFree(Gmc, &NewPt);
                return STATUS_INVALID_ADDRESS;
            }
            RtlZeroMemory(NewPt.CpuVa, PAGE_SIZE);

            KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

            Vm = &Gmc->Vms[VmId];
            if (!Vm->Active || Vm->RootQuarantined || Vm->PageDir.CpuVa == NULL || Vm->PageTables == NULL)
            {
                KeReleaseMutex(&Gmc->AllocLock, FALSE);
                Ps4Gmc7VramFree(Gmc, &NewPt);
                return STATUS_INVALID_HANDLE;
            }

            if (Vm->PageTables[PdeIdx].CpuVa == NULL)
            {
                volatile ULONGLONG *PdVa = (volatile ULONGLONG *)Vm->PageDir.CpuVa;
                Vm->PageTables[PdeIdx] = NewPt;
                Ps4Gmc7FlushHdp(Gmc);
                PdVa[PdeIdx] = Pde;
            }
            else
            {
                KeReleaseMutex(&Gmc->AllocLock, FALSE);
                Ps4Gmc7VramFree(Gmc, &NewPt);
                KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);
                continue;
            }
        }

        Page += PS4_GPUVM_PT_ENTRIES - PteIdx;
    }
    for (Page = 0; Page < TotalPages; ++Page)
    {
        ULONGLONG Pfn = StartPfn + Page;
        PPS4_GPU_ALLOC Table = &Gmc->Vms[VmId].PageTables[Pfn / PS4_GPUVM_PT_ENTRIES];
        volatile ULONGLONG *Pt = Table->CpuVa;
        ULONGLONG Address = Ps4Gmc7VmBackingPageAddress(Alloc, AllocOffset + (Page << PAGE_SHIFT));
        ULONGLONG Entry;

        if (!Ps4Gmc7EncodeVmEntry(Address, AccessFlags, &Entry))
        {
            ASSERT(FALSE); /* The caller owns stable backing throughout this operation. */
            KeReleaseMutex(&Gmc->AllocLock, FALSE);
            return STATUS_INVALID_ADDRESS;
        }
        Pt[Pfn % PS4_GPUVM_PT_ENTRIES] = Entry;
    }

    Status = Ps4Gmc7InvalidateVmLocked(Gmc, VmId);
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    return Status;
}

NTSTATUS
Ps4Gmc7VmUnmap(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId,
    _In_ ULONGLONG GpuVa,
    _In_ ULONGLONG Size)
{
    PS4_GPU_VM *Vm;
    ULONGLONG StartPfn;
    ULONGLONG TotalPages;
    ULONGLONG UnmappedPages = 0;
    NTSTATUS Status;

    if (Gmc == NULL || !Gmc->GartReady ||
        VmId == 0 || VmId >= PS4_GMC7_MAX_VMIDS || Size == 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (((GpuVa | Size) & ((ULONGLONG)PAGE_SIZE - 1ULL)) != 0)
        return STATUS_INVALID_PARAMETER;

    if (GpuVa >= PS4_GPUVM_MAX_BYTES || Size > PS4_GPUVM_MAX_BYTES - GpuVa)
        return STATUS_INVALID_PARAMETER;

    StartPfn   = GpuVa >> PAGE_SHIFT;
    TotalPages = Size >> PAGE_SHIFT;

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

    Vm = &Gmc->Vms[VmId];
    if (!Vm->Active || Vm->RootQuarantined || Vm->PageTables == NULL)
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_INVALID_HANDLE;
    }

    while (UnmappedPages < TotalPages)
    {
        ULONGLONG CurPfn = StartPfn + UnmappedPages;
        ULONG PdeIdx = (ULONG)(CurPfn / PS4_GPUVM_PT_ENTRIES);
        ULONG PteIdx = (ULONG)(CurPfn % PS4_GPUVM_PT_ENTRIES);
        ULONG ChunkPages = PS4_GPUVM_PT_ENTRIES - PteIdx;

        if ((ULONGLONG)ChunkPages > TotalPages - UnmappedPages)
            ChunkPages = (ULONG)(TotalPages - UnmappedPages);

        if (Vm->PageTables[PdeIdx].CpuVa != NULL)
        {
            volatile ULONGLONG *PtVa = (volatile ULONGLONG *)Vm->PageTables[PdeIdx].CpuVa;
            ULONG k;
            for (k = 0; k < ChunkPages; k++)
                PtVa[PteIdx + k] = 0ULL;
        }

        UnmappedPages += ChunkPages;
    }

    Status = Ps4Gmc7InvalidateVmLocked(Gmc, VmId);
    KeReleaseMutex(&Gmc->AllocLock, FALSE);

    return Status;
}

NTSTATUS
Ps4Gmc7VmUnmapAlloc(
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ ULONG VmId,
    _In_ const PS4_GPU_ALLOC *Alloc)
{
    PS4_GPU_VM *Vm;
    BOOLEAN Changed = FALSE;
    ULONG PdeIdx;
    ULONG PteIdx;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Gmc == NULL || Alloc == NULL || Alloc->Size == 0 || !Gmc->GartReady ||
        VmId == 0 || VmId >= PS4_GMC7_MAX_VMIDS)
    {
        return STATUS_INVALID_PARAMETER;
    }

    KeWaitForSingleObject(&Gmc->AllocLock, Executive, KernelMode, FALSE, NULL);

    Vm = &Gmc->Vms[VmId];
    if (!Vm->Active || Vm->RootQuarantined || Vm->PageTables == NULL)
    {
        KeReleaseMutex(&Gmc->AllocLock, FALSE);
        return STATUS_DEVICE_NOT_READY;
    }

    for (PdeIdx = 0; PdeIdx < PS4_GPUVM_PDE_COUNT; PdeIdx++)
    {
        volatile ULONGLONG *PtVa;

        if (Vm->PageTables[PdeIdx].CpuVa == NULL)
            continue;

        PtVa = (volatile ULONGLONG *)Vm->PageTables[PdeIdx].CpuVa;
        for (PteIdx = 0; PteIdx < PS4_GPUVM_PT_ENTRIES; PteIdx++)
        {
            ULONGLONG Pte = PtVa[PteIdx];
            ULONGLONG PageAddr;
            BOOLEAN Match = FALSE;

            if ((Pte & PS4_GMC7_VM_PTE_VALID) == 0)
                continue;

            PageAddr = Pte & PS4_GMC7_PAGE_ADDR_MASK;
            if (Alloc->Domain == PS4_GPU_ALLOC_DOMAIN_VRAM)
            {
                if ((Pte & PS4_GMC7_VM_PTE_SYSTEM) == 0 &&
                    PageAddr >= Alloc->CpuPhys &&
                    PageAddr - Alloc->CpuPhys < Alloc->Size)
                {
                    Match = TRUE;
                }
            }
            else if (Alloc->Domain == PS4_GPU_ALLOC_DOMAIN_GTT &&
                     (Pte & PS4_GMC7_VM_PTE_SYSTEM) != 0)
            {
                if (Alloc->CpuPhys != 0)
                {
                    if (PageAddr >= Alloc->CpuPhys &&
                        PageAddr < Alloc->CpuPhys + Alloc->Size)
                    {
                        Match = TRUE;
                    }
                }
                else if (Gmc->GartPtVa != NULL &&
                         Alloc->GartStartPage < PS4_GMC7_GART_PAGE_COUNT &&
                         Alloc->PageCount <= PS4_GMC7_GART_PAGE_COUNT - Alloc->GartStartPage)
                {
                    ULONG p;
                    for (p = 0; p < Alloc->PageCount; p++)
                    {
                        ULONGLONG GartPhys = Gmc->GartPtVa[Alloc->GartStartPage + p] &
                                             PS4_GMC7_PAGE_ADDR_MASK;
                        if (PageAddr == GartPhys)
                        {
                            Match = TRUE;
                            break;
                        }
                    }
                }
            }

            if (Match)
            {
                PtVa[PteIdx] = 0ULL;
                Changed = TRUE;
            }
        }
    }

    if (Changed)
        Status = Ps4Gmc7InvalidateVmLocked(Gmc, VmId);

    KeReleaseMutex(&Gmc->AllocLock, FALSE);
    return Status;
}

/* -------------------------------------------------------------------------
 * GMC v7.0 Initialization & Shutdown
 * ------------------------------------------------------------------------- */

static VOID
Ps4Gmc7ProgramHardware(
    _In_ PPS4_GMC7_STATE Gmc)
{
    ULONG Tmp;
    ULONG GartBasePfn;
    ULONG DummyPfn;
    ULONG VramScratchPfn;
    ULONG Vmid;

    (void)Ps4Gmc7WaitForMcIdle(Gmc);

    /* Ensure BIF allows FB reads/writes; do not touch MC_VM_FB_LOCATION/OFFSET. */
    Tmp = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmBIF_FB_EN);
    Tmp |= BIF_FB_EN__FB_READ_EN_MASK | BIF_FB_EN__FB_WRITE_EN_MASK;
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmBIF_FB_EN, Tmp);

    Tmp = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmHDP_MISC_CNTL);
    Tmp &= ~HDP_MISC_CNTL__FLUSH_INVALIDATE_CACHE_MASK;
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmHDP_MISC_CNTL, Tmp);

    Tmp = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmHDP_HOST_PATH_CNTL);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmHDP_HOST_PATH_CNTL, Tmp);

    /* Disable AGP aperture and program system aperture to existing VRAM FB. */
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmMC_VM_AGP_BASE, 0UL);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmMC_VM_AGP_TOP, 0UL);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmMC_VM_AGP_BOT, 0x0FFFFFFFUL);

    DummyPfn = (ULONG)(Gmc->DummyPagePhys >> PAGE_SHIFT);
    VramScratchPfn = (Gmc->VramScratchAlloc.Size != 0)
        ? (ULONG)(Gmc->VramScratchAlloc.GpuMcAddr >> PAGE_SHIFT)
        : (ULONG)(Gmc->McFbBase >> PAGE_SHIFT);
    Ps4RegWrite32(Gmc->MmioBase,
                  Gmc->MmioLength,
                  mmMC_VM_SYSTEM_APERTURE_LOW_ADDR,
                  (ULONG)(Gmc->McFbBase >> PAGE_SHIFT));
    Ps4RegWrite32(Gmc->MmioBase,
                  Gmc->MmioLength,
                  mmMC_VM_SYSTEM_APERTURE_HIGH_ADDR,
                  (ULONG)((Gmc->McFbBase + Gmc->McFbSize - 1ULL) >> PAGE_SHIFT));
    Ps4RegWrite32(Gmc->MmioBase,
                  Gmc->MmioLength,
                  mmMC_VM_SYSTEM_APERTURE_DEFAULT_ADDR,
                  VramScratchPfn);

    /* Configure MX L1 TLB and VM L2 cache (exact CIK gmc_v7_0_gart_enable values). */
    Tmp = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmMC_VM_MX_L1_TLB_CNTL);
    Tmp |= MC_VM_MX_L1_TLB_CNTL__ENABLE_L1_TLB_MASK |
           MC_VM_MX_L1_TLB_CNTL__ENABLE_L1_FRAGMENT_PROCESSING_MASK |
           MC_VM_MX_L1_TLB_CNTL__ENABLE_ADVANCED_DRIVER_MODEL_MASK;
    Tmp = (Tmp & ~MC_VM_MX_L1_TLB_CNTL__SYSTEM_ACCESS_MODE_MASK) |
          (3UL << MC_VM_MX_L1_TLB_CNTL__SYSTEM_ACCESS_MODE__SHIFT);
    Tmp &= ~MC_VM_MX_L1_TLB_CNTL__SYSTEM_APERTURE_UNMAPPED_ACCESS_MASK;
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmMC_VM_MX_L1_TLB_CNTL, Tmp);

    Tmp = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_L2_CNTL);
    Tmp |= VM_L2_CNTL__ENABLE_L2_CACHE_MASK |
           VM_L2_CNTL__ENABLE_L2_FRAGMENT_PROCESSING_MASK |
           VM_L2_CNTL__ENABLE_L2_PTE_CACHE_LRU_UPDATE_BY_WRITE_MASK |
           VM_L2_CNTL__ENABLE_L2_PDE0_CACHE_LRU_UPDATE_BY_WRITE_MASK |
           VM_L2_CNTL__ENABLE_DEFAULT_PAGE_OUT_TO_SYSTEM_MEMORY_MASK;
    Tmp = (Tmp & ~VM_L2_CNTL__EFFECTIVE_L2_QUEUE_SIZE_MASK) |
          (7UL << VM_L2_CNTL__EFFECTIVE_L2_QUEUE_SIZE__SHIFT);
    Tmp = (Tmp & ~VM_L2_CNTL__CONTEXT1_IDENTITY_ACCESS_MODE_MASK) |
          (1UL << VM_L2_CNTL__CONTEXT1_IDENTITY_ACCESS_MODE__SHIFT);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_L2_CNTL, Tmp);

    Ps4RegWrite32(Gmc->MmioBase,
                  Gmc->MmioLength,
                  mmVM_L2_CNTL2,
                  VM_L2_CNTL2__INVALIDATE_ALL_L1_TLBS_MASK |
                  VM_L2_CNTL2__INVALIDATE_L2_CACHE_MASK);

    Tmp = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_L2_CNTL3);
    Tmp |= VM_L2_CNTL3__L2_CACHE_BIGK_ASSOCIATIVITY_MASK;
    Tmp = (Tmp & ~VM_L2_CNTL3__BANK_SELECT_MASK) |
          (PS4_GMC7_VM_FRAGMENT_SIZE << VM_L2_CNTL3__BANK_SELECT__SHIFT);
    Tmp = (Tmp & ~VM_L2_CNTL3__L2_CACHE_BIGK_FRAGMENT_SIZE_MASK) |
          (PS4_GMC7_VM_FRAGMENT_SIZE << VM_L2_CNTL3__L2_CACHE_BIGK_FRAGMENT_SIZE__SHIFT);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_L2_CNTL3, Tmp);

    /* Configure VM Context 0 (1-level GART page table). */
    GartBasePfn = (ULONG)(Gmc->GartPtAlloc.GpuMcAddr >> PAGE_SHIFT);
    Ps4RegWrite32(Gmc->MmioBase,
                  Gmc->MmioLength,
                  mmVM_CONTEXT0_PAGE_TABLE_START_ADDR,
                  (ULONG)(Gmc->GartMcBase >> PAGE_SHIFT));
    Ps4RegWrite32(Gmc->MmioBase,
                  Gmc->MmioLength,
                  mmVM_CONTEXT0_PAGE_TABLE_END_ADDR,
                  (ULONG)((Gmc->GartMcBase + Gmc->GartSize - 1ULL) >> PAGE_SHIFT));
    Ps4RegWrite32(Gmc->MmioBase,
                  Gmc->MmioLength,
                  mmVM_CONTEXT0_PAGE_TABLE_BASE_ADDR,
                  GartBasePfn);
    Ps4RegWrite32(Gmc->MmioBase,
                  Gmc->MmioLength,
                  mmVM_CONTEXT0_PROTECTION_FAULT_DEFAULT_ADDR,
                  DummyPfn);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT0_CNTL2, 0UL);

    Tmp = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT0_CNTL);
    Tmp |= VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK |
           VM_CONTEXT_CNTL__RANGE_PROTECTION_FAULT_ENABLE_DEFAULT_MASK;
    Tmp &= ~VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH_MASK;
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT0_CNTL, Tmp);

    /* PS4 Liverpool/Gladius extra context registers (gmc_v7_0.c). */
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT_EXTRA_575, 0UL);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT_EXTRA_576, 0UL);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT_EXTRA_577, 0UL);

    /*
     * Program START_ADDR, END_ADDR, and BASE_ADDR for ALL contexts 1..15
     * BEFORE enabling VM_CONTEXT1_CNTL (honors PS4 Liverpool/Gladius per-VMID
     * range quirk and non-contiguous CIK VMID 0..7 vs 8..15 register offsets).
     */
    for (Vmid = 1UL; Vmid < PS4_GMC7_MAX_VMIDS; Vmid++)
    {
        ULONG StartReg = Ps4VmStartReg(Vmid);
        ULONG EndReg = Ps4VmEndReg(Vmid);

        Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, StartReg, 0UL);
        Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, EndReg, PS4_GPUVM_MAX_PFN - 1UL);
        Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, Ps4VmBaseReg(Vmid),
                      (ULONG)(Gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT));
    }

    /* Enable VM Contexts 1..15 (2-level GPUVM page tables). */
    Ps4RegWrite32(Gmc->MmioBase,
                  Gmc->MmioLength,
                  mmVM_CONTEXT1_PROTECTION_FAULT_DEFAULT_ADDR,
                  DummyPfn);
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT1_CNTL2, 4UL);

    Tmp = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT1_CNTL);
    Tmp |= VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK | VM_CONTEXT1_FAULT_DEFAULTS_MASK;
    Tmp = (Tmp & ~VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH_MASK) |
          (1UL << VM_CONTEXT_CNTL__PAGE_TABLE_DEPTH__SHIFT);
    Tmp &= ~VM_CONTEXT_CNTL__PAGE_TABLE_BLOCK_SIZE_MASK;
    Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT1_CNTL, Tmp);
}

NTSTATUS
Ps4Gmc7Init(
    _Out_ PPS4_GMC7_STATE Gmc,
    _In_ volatile UCHAR *MmioBase,
    _In_ ULONG MmioLength,
    _In_ USHORT PciDeviceId,
    _In_ ULONGLONG VramPhysBase,
    _In_ ULONGLONG VramSize,
    _In_ ULONGLONG ReservedDisplayOffset,
    _In_ ULONGLONG ReservedDisplaySize)
{
    NTSTATUS Status;
    ULONG FbLoc;
    ULONGLONG FbStart;
    ULONGLONG FbEnd;
    ULONGLONG ApertureSize;
    ULONGLONG GartCandidate;
    PHYSICAL_ADDRESS LowAddr;
    PHYSICAL_ADDRESS HighAddr;
    PHYSICAL_ADDRESS BoundaryAddr;
    ULONGLONG DummyPte;
    ULONG i;

    if (Gmc == NULL || MmioBase == NULL || MmioLength < PS4_GMC7_MIN_MMIO_LENGTH ||
        VramPhysBase == 0 || VramSize < (2ULL * 1024ULL * 1024ULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Gmc, sizeof(*Gmc));
    Gmc->MmioBase     = MmioBase;
    Gmc->MmioLength   = MmioLength;
    Gmc->PciDeviceId  = PciDeviceId;
    Gmc->VramPhysBase = VramPhysBase;
    Gmc->VramSize     = VramSize;
    KeInitializeMutex(&Gmc->AllocLock, 0);

    /* Preserve the boot/DCE8 MC_VM_FB_LOCATION aperture without modifying it. */
    FbLoc   = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmMC_VM_FB_LOCATION);
    FbStart = (ULONGLONG)(FbLoc & 0xFFFFUL) << 24;
    FbEnd   = (((ULONGLONG)((FbLoc >> 16) & 0xFFFFUL)) + 1ULL) << 24;
    if (FbLoc == 0 || FbLoc == MAXULONG ||
        FbStart == 0 || FbEnd <= FbStart)
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "ps4gpu: invalid MC_VM_FB_LOCATION=0x%08lx\n", FbLoc);
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        goto Fail;
    }
    ApertureSize = FbEnd - FbStart;
    Gmc->McFbBase = FbStart;
    Gmc->McFbSize = (ApertureSize < VramSize) ? ApertureSize : VramSize;

    /* Place 256 MiB GART immediately above VRAM (or below if near 40-bit top). */
    Gmc->GartSize = PS4_GMC7_GART_SIZE_BYTES;
    GartCandidate = (Gmc->McFbBase + Gmc->McFbSize + (PS4_GMC7_GART_ALIGN_BYTES - 1ULL)) &
                    ~(PS4_GMC7_GART_ALIGN_BYTES - 1ULL);
    if (GartCandidate + Gmc->GartSize <= PS4_GMC7_MC_ADDR_LIMIT)
    {
        Gmc->GartMcBase = GartCandidate;
    }
    else if (Gmc->McFbBase >= Gmc->GartSize)
    {
        Gmc->GartMcBase = (Gmc->McFbBase - Gmc->GartSize) & ~(PS4_GMC7_GART_ALIGN_BYTES - 1ULL);
    }
    else
    {
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        goto Fail;
    }

    /* Seed VRAM allocator and protect boot scratch + Phase 1 DCE8 scanout slab. */
    Gmc->VramBlocks[0].Offset = 0ULL;
    Gmc->VramBlocks[0].Size   = VramSize;
    Gmc->VramBlocks[0].InUse  = FALSE;
    Gmc->VramBlockCount       = 1UL;
    Gmc->VramFreeBytes        = VramSize;

    Status = Ps4Gmc7VramReserveRangeLocked(Gmc, 0ULL, PS4_GMC7_BOOT_RESERVE_BYTES);
    if (!NT_SUCCESS(Status))
        goto Fail;

    if (ReservedDisplaySize != 0)
    {
        Status = Ps4Gmc7VramReserveRangeLocked(Gmc, ReservedDisplayOffset, ReservedDisplaySize);
        if (!NT_SUCCESS(Status))
            goto Fail;
    }

    /* Best-effort Liverpool SCLK 800 MHz unlock (non-fatal). */
    (void)Ps4ClkUnlockLiverpool(Gmc);

    /* Allocate 4 KiB dummy scratch page for unmapped GART & fault defaults. */
    LowAddr.QuadPart      = 0;
    HighAddr.QuadPart     = (LONGLONG)PS4_GMC7_DMA_MAX_ADDR;
    BoundaryAddr.QuadPart = 0;

    Gmc->DummyPageVa = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE,
                                                              LowAddr,
                                                              HighAddr,
                                                              BoundaryAddr,
                                                              MmCached);
    if (Gmc->DummyPageVa == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    RtlZeroMemory(Gmc->DummyPageVa, PAGE_SIZE);
    Gmc->DummyPagePhys = (ULONGLONG)MmGetPhysicalAddress(Gmc->DummyPageVa).QuadPart;
    if (Gmc->DummyPagePhys == 0 || Gmc->DummyPagePhys > PS4_GMC7_DMA_MAX_ADDR)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    /* Allocate 512 KiB GART page table in VRAM and 8 KiB allocation bitmap. */
    Status = Ps4Gmc7VramAlloc(Gmc,
                              PS4_GMC7_GART_PAGE_COUNT * sizeof(ULONGLONG),
                              PAGE_SIZE,
                              TRUE,
                              &Gmc->GartPtAlloc);
    if (!NT_SUCCESS(Status))
        goto Fail;
    Gmc->GartPtVa = (PULONGLONG)Gmc->GartPtAlloc.CpuVa;

    /* An unassigned two-level context must not point at the one-level GART. */
    Status = Ps4Gmc7VramAlloc(Gmc, (ULONGLONG)PS4_GPUVM_PDE_COUNT * sizeof(ULONGLONG),
                              PAGE_SIZE, TRUE, &Gmc->IdleVmPageDir);
    if (!NT_SUCCESS(Status))
        goto Fail;
    RtlZeroMemory(Gmc->IdleVmPageDir.CpuVa, (SIZE_T)Gmc->IdleVmPageDir.Size);

    Gmc->GartBitmapWords = PS4_GMC7_GART_PAGE_COUNT / 32UL;
    Gmc->GartBitmap = (PULONG)ExAllocatePoolWithTag(
        NonPagedPool,
        (SIZE_T)Gmc->GartBitmapWords * sizeof(ULONG),
        PS4_GART_BMP_POOL_TAG);
    if (Gmc->GartBitmap == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }
    RtlZeroMemory(Gmc->GartBitmap, (SIZE_T)Gmc->GartBitmapWords * sizeof(ULONG));

    /* Allocate dedicated 4 KiB VRAM scratch page for MC_VM_SYSTEM_APERTURE_DEFAULT_ADDR. */
    Status = Ps4Gmc7VramAlloc(Gmc, PAGE_SIZE, PAGE_SIZE, TRUE, &Gmc->VramScratchAlloc);
    if (!NT_SUCCESS(Status))
        goto Fail;
    if (Gmc->VramScratchAlloc.CpuVa != NULL)
        RtlZeroMemory(Gmc->VramScratchAlloc.CpuVa, PAGE_SIZE);

    /* Pre-fill all 65536 GART PTEs with the valid dummy scratch page. */
    DummyPte = Ps4Gmc7MakeDummyPte(Gmc->DummyPagePhys);
    for (i = 0; i < PS4_GMC7_GART_PAGE_COUNT; i++)
        ((volatile ULONGLONG *)Gmc->GartPtVa)[i] = DummyPte;

    Ps4Gmc7FlushHdp(Gmc);
    Ps4Gmc7ProgramHardware(Gmc);
    /* Private VMIDs receive their first invalidate when a root is bound. */
    Ps4Gmc7FlushGartTlb(Gmc);
    Gmc->GartReady = TRUE;

    /* Allocate 4 KiB coherent Writeback (WB) page in GART. */
    Status = Ps4Gmc7GttAlloc(Gmc, PAGE_SIZE, TRUE, &Gmc->WbAlloc);
    if (!NT_SUCCESS(Status))
        goto Fail;

    Gmc->WbVa      = (volatile ULONG *)Gmc->WbAlloc.CpuVa;
    Gmc->WbGpuAddr = Gmc->WbAlloc.GpuMcAddr;
    Gmc->Initialized = TRUE;

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: GMC7 init ok: FB=0x%I64x+0x%I64x GART=0x%I64x+0x%I64x "
            "WB=0x%I64x VramFree=%I64u MiB SCLK=%lu MHz (unlocked=%u)\n",
            Gmc->McFbBase,
            Gmc->McFbSize,
            Gmc->GartMcBase,
            Gmc->GartSize,
            Gmc->WbGpuAddr,
            Gmc->VramFreeBytes >> 20,
            Gmc->SclkMhz,
            Gmc->ClkUnlocked ? 1U : 0U);

    return STATUS_SUCCESS;

Fail:
    Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GMC7 init failed (status=0x%08lx)\n", (ULONG)Status);
    Ps4Gmc7Shutdown(Gmc);
    return Status;
}

VOID
Ps4Gmc7Shutdown(
    _Inout_ PPS4_GMC7_STATE Gmc)
{
    ULONG Vmid;

    if (Gmc == NULL)
        return;

    if (Gmc->GartMdlInvalidationFailed)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GMC shutdown blocked by GART quarantine\n");
        return;
    }

    if (Gmc->WbAlloc.Size != 0)
    {
        Ps4Gmc7GttFree(Gmc, &Gmc->WbAlloc);
        if (Gmc->WbAlloc.Size != 0)
        {
            Gmc->GartMdlInvalidationFailed = TRUE;
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: GMC shutdown retained writeback backing\n");
            return;
        }
    }
    Gmc->WbVa      = NULL;
    Gmc->WbGpuAddr = 0;
    RtlZeroMemory(Gmc->WbUsedMask, sizeof(Gmc->WbUsedMask));

    /* Disable VM contexts/L1/L2 without disturbing DCE8's MC_VM_FB_LOCATION. */
    if (Gmc->MmioBase != NULL && Gmc->GartReady)
    {
        ULONG Tmp;

        Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT1_CNTL, 0UL);
        Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_CONTEXT0_CNTL, 0UL);

        Tmp = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmMC_VM_MX_L1_TLB_CNTL);
        Tmp &= ~(MC_VM_MX_L1_TLB_CNTL__ENABLE_L1_TLB_MASK |
                 MC_VM_MX_L1_TLB_CNTL__ENABLE_L1_FRAGMENT_PROCESSING_MASK |
                 MC_VM_MX_L1_TLB_CNTL__ENABLE_ADVANCED_DRIVER_MODEL_MASK);
        Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmMC_VM_MX_L1_TLB_CNTL, Tmp);

        Tmp = Ps4RegRead32(Gmc->MmioBase, Gmc->MmioLength, mmVM_L2_CNTL);
        Tmp &= ~VM_L2_CNTL__ENABLE_L2_CACHE_MASK;
        Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_L2_CNTL, Tmp);
        Ps4RegWrite32(Gmc->MmioBase, Gmc->MmioLength, mmVM_L2_CNTL2, 0UL);

        Ps4Gmc7FlushHdp(Gmc);
    }

    Gmc->GartReady = FALSE;

    for (Vmid = 1UL; Vmid < PS4_GMC7_MAX_VMIDS; Vmid++)
    {
        if (Gmc->Vms[Vmid].PageTables != NULL)
            (VOID)Ps4Gmc7VmDestroy(Gmc, Vmid);
    }
    Ps4Gmc7VramFree(Gmc, &Gmc->IdleVmPageDir);
    Ps4Gmc7VramFree(Gmc, &Gmc->SdmaSelfTestVram);
    Ps4Gmc7GttFree(Gmc, &Gmc->SdmaSelfTestResult);
    Ps4Gmc7VramFree(Gmc, &Gmc->SdmaVmProbeVram);
    Ps4Gmc7GttFree(Gmc, &Gmc->SdmaVmProbeResult);
    Ps4Gmc7GttFree(Gmc, &Gmc->WddmVmProbeGart);
    if (Gmc->WddmVmProbeSystemPage != NULL)
    {
        MmFreeContiguousMemorySpecifyCache(Gmc->WddmVmProbeSystemPage, PAGE_SIZE, MmCached);
        Gmc->WddmVmProbeSystemPage = NULL;
    }
    Ps4Gmc7VramFree(Gmc, &Gmc->UvdAliasDirectory);
    Ps4Gmc7VramFree(Gmc, &Gmc->UvdAliasPages);

    if (Gmc->GartBitmap != NULL)
    {
        ExFreePoolWithTag(Gmc->GartBitmap, PS4_GART_BMP_POOL_TAG);
        Gmc->GartBitmap = NULL;
        Gmc->GartBitmapWords = 0;
    }

    if (Gmc->GartPtAlloc.Size != 0)
        Ps4Gmc7VramFree(Gmc, &Gmc->GartPtAlloc);
    Gmc->GartPtVa = NULL;

    if (Gmc->VramScratchAlloc.Size != 0)
        Ps4Gmc7VramFree(Gmc, &Gmc->VramScratchAlloc);

    if (Gmc->DummyPageVa != NULL)
    {
        MmFreeContiguousMemorySpecifyCache(Gmc->DummyPageVa, PAGE_SIZE, MmCached);
        Gmc->DummyPageVa   = NULL;
        Gmc->DummyPagePhys = 0;
    }

    Gmc->Initialized = FALSE;
#ifdef PS4GPU_RESERVE_WDDM_VRAM
    Gmc->VramBlockCount = 0;
    Gmc->VramFreeBytes = 0;
    RtlZeroMemory(&Gmc->WddmVramReserve, sizeof(Gmc->WddmVramReserve));
#endif
}
