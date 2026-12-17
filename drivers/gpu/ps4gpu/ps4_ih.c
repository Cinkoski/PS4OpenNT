/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD CIK Interrupt Handler (IH v2.4) ring, ISR/DPC dispatch,
 *              and kernel event wakeups for GFX/Compute EOP, sDMA, VBlank, VM Fault
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include <ntddk.h>
#include "ps4_ih.h"
#include "ps4_log.h"

/*
 * CIK OSS v2.0 / IH v2.4 register DWORD offsets (all < 0x10000 -> direct BAR5 MMIO,
 * strictly DIRQL-safe without indirect MM_INDEX/MM_DATA access).
 */
#define PS4_REG_SRBM_STATUS                         0x0394UL
#define PS4_REG_VM_CONTEXT1_CNTL2                   0x050DUL
#define PS4_REG_VM_CONTEXT1_PROT_FAULT_STATUS       0x0537UL
#define PS4_REG_VM_CONTEXT1_PROT_FAULT_MCCLIENT     0x0539UL
#define PS4_REG_VM_CONTEXT1_PROT_FAULT_ADDR         0x053FUL
#define PS4_VM_FAULT_STATUS_VMID_SHIFT             25U
#define PS4_VM_FAULT_STATUS_VMID_MASK              0xFUL

#define PS4_REG_IH_RB_CNTL                          0x0F80UL
#define PS4_REG_IH_RB_BASE                          0x0F81UL
#define PS4_REG_IH_RB_RPTR                          0x0F82UL
#define PS4_REG_IH_RB_WPTR                          0x0F83UL
#define PS4_REG_IH_RB_WPTR_ADDR_HI                  0x0F84UL
#define PS4_REG_IH_RB_WPTR_ADDR_LO                  0x0F85UL
#define PS4_REG_IH_CNTL                             0x0F86UL

/* BIF v4.1 interrupt control registers */
#define PS4_REG_INTERRUPT_CNTL                      0x151AUL
#define PS4_REG_INTERRUPT_CNTL2                     0x151BUL

/* GFX7 CP interrupt control registers */
#define PS4_REG_CP_INT_CNTL_RING0                   0x306AUL
#define PS4_REG_CP_ME1_PIPE0_INT_CNTL               0x3085UL
#define PS4_CP_INT_CNTL_TIME_STAMP_ENABLE_MASK      0x04000000UL

/* CIK sDMA v2.4 trap interrupt control registers */
#define PS4_REG_SDMA0_CNTL                          0x3404UL
#define PS4_REG_SDMA0_F32_CNTL                      0x3412UL
#define PS4_REG_SDMA1_CNTL                          0x3604UL
#define PS4_REG_SDMA1_F32_CNTL                      0x3612UL
#define PS4_SDMA_CNTL_TRAP_ENABLE_MASK              0x00000001UL
#define PS4_SDMA_F32_CNTL_HALT_MASK                 0x00000001UL

/* DCE8 per-CRTC interrupt mask/ack registers (Pipe 0 base DWORD offsets) */
#define PS4_IH_DCE8_NUM_CRTC                        6UL
#define PS4_REG_DCE8_GRPH_INTERRUPT_STATUS          0x1A16UL
#define PS4_REG_DCE8_LB_INTERRUPT_MASK              0x1AC8UL
#define PS4_REG_DCE8_LB_VLINE_STATUS                0x1AC9UL
#define PS4_REG_DCE8_LB_VBLANK_STATUS               0x1ACBUL
#define PS4_REG_DCE8_CRTC_CONTROL                   0x1B9CUL

#define PS4_DCE8_CRTC_MASTER_EN_MASK                0x00000001UL
#define PS4_DCE8_LB_INT_VBLANK_MASK                 0x00000001UL
#define PS4_DCE8_LB_VLINE_ACK_MASK                  0x00000010UL
#define PS4_DCE8_LB_VBLANK_ACK_MASK                 0x00000010UL
#define PS4_DCE8_GRPH_PFLIP_INT_OCCURRED_MASK       0x00000001UL
#define PS4_DCE8_GRPH_PFLIP_INT_CLEAR_MASK          0x00000100UL

/* IH_RB_CNTL bitfields */
#define PS4_IH_RB_CNTL_RB_ENABLE_MASK               0x00000001UL
#define PS4_IH_RB_CNTL_RB_SIZE_SHIFT                1UL
#define PS4_IH_RB_CNTL_WPTR_WRITEBACK_ENABLE_MASK   0x00000100UL
#define PS4_IH_RB_CNTL_WPTR_OVERFLOW_ENABLE_MASK    0x00010000UL
#define PS4_IH_RB_CNTL_WPTR_OVERFLOW_CLEAR_MASK     0x80000000UL

/* log2(64 KiB / 4 bytes) = log2(16384) = 14 */
#define PS4_IH_RB_SIZE_LOG2_DWORDS                  14UL

/* IH_RB_WPTR bitfields */
#define PS4_IH_RB_WPTR_OVERFLOW_MASK                0x00000001UL

/* IH_CNTL bitfields */
#define PS4_IH_CNTL_ENABLE_INTR_MASK                0x00000001UL
#define PS4_IH_CNTL_RPTR_REARM_MASK                 0x00000010UL
#define PS4_IH_CNTL_MC_WRREQ_CREDIT_SHIFT           15UL
#define PS4_IH_CNTL_MC_WR_CLEAN_CNT_SHIFT           20UL
#define PS4_IH_CNTL_MC_VMID_SHIFT                   25UL

/* INTERRUPT_CNTL bitfields */
#define PS4_INTERRUPT_CNTL_DUMMY_RD_OVERRIDE_MASK   0x00000001UL
#define PS4_INTERRUPT_CNTL_REQ_NONSNOOP_EN_MASK     0x00000008UL

/* Additional CIK IV source IDs beyond ps4_ih.h */
#define PS4_IV_SRCID_DCE_CRTC6_VBLANK               6UL
#define PS4_IV_SRCID_CP_BAD_OPCODE                  183UL
#define PS4_IV_SRCID_CP_PRIV_INSTR                  185UL

/* Invalid writeback slot sentinel */
#define PS4_IH_INVALID_WB_SLOT                      0xFFFFFFFFUL

/* Bounded per-call drain budget to avoid DPC watchdog starvation */
#define PS4_IH_DPC_MAX_ENTRIES                      256UL
#define PS4_IH_VMFAULT_LOG_BURST                    16LL

static const ULONG g_Ps4IhCrtcOffsets[PS4_IH_DCE8_NUM_CRTC] = {
    0x0000UL,
    0x0300UL,
    0x2600UL,
    0x2900UL,
    0x2C00UL,
    0x2F00UL
};

typedef struct _PS4_IH_DRAIN_SUMMARY
{
    ULONG     EntriesProcessed;
    BOOLEAN   SignalGfxEop;
    BOOLEAN   SignalComputeEop;
    BOOLEAN   SignalSdma;
    BOOLEAN   SignalVblank;
    BOOLEAN   SignalUvd;
    BOOLEAN   SignalVce;
    BOOLEAN   OverflowDetected;
    ULONG     OverflowOldRptr;
    ULONG     OverflowNewRptr;
    ULONG     OverflowWptr;
    BOOLEAN   VmFaultObserved;
    LONG64    VmFaultNumber;
    ULONG     VmFaultSrcId;
    ULONGLONG VmFaultAddr;
    ULONG     VmFaultStatus;
    ULONG     VmFaultClient;
    ULONG     VmFaultVmid;
} PS4_IH_DRAIN_SUMMARY, *PPS4_IH_DRAIN_SUMMARY;

/* Direct BAR5 MMIO helpers (strictly DIRQL-safe for offsets < MmioLength) */
static __inline ULONG
Ps4IhReadReg(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG RegDword)
{
    ULONG ByteOffset = RegDword << 2;

    if (Gmc == NULL || Gmc->MmioBase == NULL || (ByteOffset + sizeof(ULONG)) > Gmc->MmioLength)
    {
        return 0xFFFFFFFFUL;
    }

    return READ_REGISTER_ULONG((volatile ULONG *)(Gmc->MmioBase + ByteOffset));
}

static __inline VOID
Ps4IhWriteReg(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ ULONG RegDword,
    _In_ ULONG Value)
{
    ULONG ByteOffset = RegDword << 2;

    if (Gmc == NULL || Gmc->MmioBase == NULL || (ByteOffset + sizeof(ULONG)) > Gmc->MmioLength)
    {
        return;
    }

    WRITE_REGISTER_ULONG((volatile ULONG *)(Gmc->MmioBase + ByteOffset), Value);
}

static VOID
Ps4IhDisableHardware(
    _In_ const PS4_GMC7_STATE *Gmc)
{
    ULONG RbCntl;
    ULONG IhCntl;

    RbCntl = Ps4IhReadReg(Gmc, PS4_REG_IH_RB_CNTL);
    if (RbCntl != 0xFFFFFFFFUL)
    {
        RbCntl &= ~PS4_IH_RB_CNTL_RB_ENABLE_MASK;
        Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_CNTL, RbCntl);
    }

    IhCntl = Ps4IhReadReg(Gmc, PS4_REG_IH_CNTL);
    if (IhCntl != 0xFFFFFFFFUL)
    {
        IhCntl &= ~PS4_IH_CNTL_ENABLE_INTR_MASK;
        Ps4IhWriteReg(Gmc, PS4_REG_IH_CNTL, IhCntl);
    }

    Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_RPTR, 0UL);
    Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_WPTR, 0UL);
}

static VOID
Ps4IhConfigureInterruptSources(
    _In_ const PS4_GMC7_STATE *Gmc,
    _In_ BOOLEAN Enable,
    _Out_opt_ PULONG OutActiveCrtcMask)
{
    ULONG Val;
    ULONG Crtc;
    ULONG ActiveMask = 0UL;

    /* GFX ring0 EOP timestamp interrupt (non-destructive RMW) */
    Val = Ps4IhReadReg(Gmc, PS4_REG_CP_INT_CNTL_RING0);
    if (Val != 0xFFFFFFFFUL)
    {
        if (Enable)
            Val |= PS4_CP_INT_CNTL_TIME_STAMP_ENABLE_MASK;
        else
            Val &= ~PS4_CP_INT_CNTL_TIME_STAMP_ENABLE_MASK;
        Ps4IhWriteReg(Gmc, PS4_REG_CP_INT_CNTL_RING0, Val);
    }

    /* Compute ME1 Pipe0 EOP timestamp interrupt (non-destructive RMW) */
    Val = Ps4IhReadReg(Gmc, PS4_REG_CP_ME1_PIPE0_INT_CNTL);
    if (Val != 0xFFFFFFFFUL)
    {
        if (Enable)
            Val |= PS4_CP_INT_CNTL_TIME_STAMP_ENABLE_MASK;
        else
            Val &= ~PS4_CP_INT_CNTL_TIME_STAMP_ENABLE_MASK;
        Ps4IhWriteReg(Gmc, PS4_REG_CP_ME1_PIPE0_INT_CNTL, Val);
    }

    /* SDMA0 trap interrupt (only if F32 microcontroller is running) */
    Val = Ps4IhReadReg(Gmc, PS4_REG_SDMA0_F32_CNTL);
    if (Val != 0xFFFFFFFFUL && (Val & PS4_SDMA_F32_CNTL_HALT_MASK) == 0UL)
    {
        ULONG SdmaCntl = Ps4IhReadReg(Gmc, PS4_REG_SDMA0_CNTL);
        if (SdmaCntl != 0xFFFFFFFFUL)
        {
            if (Enable)
                SdmaCntl |= PS4_SDMA_CNTL_TRAP_ENABLE_MASK;
            else
                SdmaCntl &= ~PS4_SDMA_CNTL_TRAP_ENABLE_MASK;
            Ps4IhWriteReg(Gmc, PS4_REG_SDMA0_CNTL, SdmaCntl);
        }
    }

    /* SDMA1 trap interrupt (optional engine; touch only if running) */
    Val = Ps4IhReadReg(Gmc, PS4_REG_SDMA1_F32_CNTL);
    if (Val != 0xFFFFFFFFUL && (Val & PS4_SDMA_F32_CNTL_HALT_MASK) == 0UL)
    {
        ULONG SdmaCntl = Ps4IhReadReg(Gmc, PS4_REG_SDMA1_CNTL);
        if (SdmaCntl != 0xFFFFFFFFUL)
        {
            if (Enable)
                SdmaCntl |= PS4_SDMA_CNTL_TRAP_ENABLE_MASK;
            else
                SdmaCntl &= ~PS4_SDMA_CNTL_TRAP_ENABLE_MASK;
            Ps4IhWriteReg(Gmc, PS4_REG_SDMA1_CNTL, SdmaCntl);
        }
    }

    /*
     * DCE8 CRTC VBlank interrupt enable: touch ONLY CRTC pipes whose CRTC_MASTER_EN
     * is currently active so inactive/power-gated pipes and live HDMI scanout timing
     * are never disturbed.
     */
    for (Crtc = 0UL; Crtc < PS4_IH_DCE8_NUM_CRTC; Crtc++)
    {
        ULONG Offset = g_Ps4IhCrtcOffsets[Crtc];
        ULONG CrtcCtrl = Ps4IhReadReg(Gmc, PS4_REG_DCE8_CRTC_CONTROL + Offset);

        if (CrtcCtrl == 0xFFFFFFFFUL || (CrtcCtrl & PS4_DCE8_CRTC_MASTER_EN_MASK) == 0UL)
        {
            continue;
        }

        ActiveMask |= (1UL << Crtc);

        /* Clear any stale VBlank latch before unmasking */
        Ps4IhWriteReg(Gmc,
                      PS4_REG_DCE8_LB_VBLANK_STATUS + Offset,
                      PS4_DCE8_LB_VBLANK_ACK_MASK);

        Val = Ps4IhReadReg(Gmc, PS4_REG_DCE8_LB_INTERRUPT_MASK + Offset);
        if (Val != 0xFFFFFFFFUL)
        {
            if (Enable)
                Val |= PS4_DCE8_LB_INT_VBLANK_MASK;
            else
                Val &= ~PS4_DCE8_LB_INT_VBLANK_MASK;
            Ps4IhWriteReg(Gmc, PS4_REG_DCE8_LB_INTERRUPT_MASK + Offset, Val);
        }
    }

    if (OutActiveCrtcMask != NULL)
    {
        *OutActiveCrtcMask = ActiveMask;
    }
}

static ULONG
Ps4IhReadWptrLocked(
    _Inout_ PPS4_IH_STATE Ih,
    _Inout_ PULONG LocalRptr,
    _Inout_ PPS4_IH_DRAIN_SUMMARY Summary)
{
    PPS4_GMC7_STATE Gmc = Ih->Gmc;
    ULONG Wptr;
    ULONG CurRptr = (*LocalRptr) & PS4_IH_RING_MASK;

    Wptr = Ps4Gmc7WbRead32(Gmc, Ih->WptrWbSlot);
    if ((Wptr & PS4_IH_RB_WPTR_OVERFLOW_MASK) == 0UL &&
        (Wptr & PS4_IH_RING_MASK) == CurRptr)
    {
        /* Cross-check hardware MMIO WPTR if writeback matches RPTR */
        ULONG MmioWptr = Ps4IhReadReg(Gmc, PS4_REG_IH_RB_WPTR);
        if (MmioWptr != 0xFFFFFFFFUL)
        {
            Wptr = MmioWptr;
        }
    }

    if ((Wptr & PS4_IH_RB_WPTR_OVERFLOW_MASK) != 0UL)
    {
        ULONG CleanWptr = (Wptr & ~PS4_IH_RB_WPTR_OVERFLOW_MASK) & PS4_IH_RING_MASK;
        ULONG NewRptr = (CleanWptr + PS4_IH_ENTRY_BYTES) & PS4_IH_RING_MASK;
        ULONG RbCntl;

        ++Ih->RingOverflowCount;
        Summary->OverflowDetected = TRUE;
        Summary->OverflowOldRptr = CurRptr;
        Summary->OverflowNewRptr = NewRptr;
        Summary->OverflowWptr = CleanWptr;

        /* Advance local RPTR past overwritten tail (published together with MMIO RPTR) */
        *LocalRptr = NewRptr;

        /* Pulse WPTR_OVERFLOW_CLEAR 1 -> 0 so future overflows are latched */
        RbCntl = Ps4IhReadReg(Gmc, PS4_REG_IH_RB_CNTL);
        if (RbCntl != 0xFFFFFFFFUL)
        {
            Ps4IhWriteReg(Gmc,
                          PS4_REG_IH_RB_CNTL,
                          RbCntl | PS4_IH_RB_CNTL_WPTR_OVERFLOW_CLEAR_MASK);
            Ps4IhWriteReg(Gmc,
                          PS4_REG_IH_RB_CNTL,
                          RbCntl & ~PS4_IH_RB_CNTL_WPTR_OVERFLOW_CLEAR_MASK);
        }

        Wptr = CleanWptr;
    }

    /* Enforce 16-byte IV entry alignment within the 64 KiB ring */
    return (Wptr & PS4_IH_RING_MASK) & ~(PS4_IH_ENTRY_BYTES - 1UL);
}

static VOID
Ps4IhHandleIvEntryLocked(
    _Inout_ PPS4_IH_STATE Ih,
    _In_ ULONG Dw0,
    _In_ ULONG Dw1,
    _In_ ULONG Dw2,
    _Inout_ PPS4_IH_DRAIN_SUMMARY Summary)
{
    PPS4_GMC7_STATE Gmc = Ih->Gmc;
    ULONG SrcId = Dw0 & 0xFFUL;
    ULONG SrcData = Dw1 & 0x0FFFFFFFUL;
    ULONG RingId = Dw2 & 0xFFUL;
    ULONG VmId = (Dw2 >> 8) & 0xFFUL;

    InterlockedIncrement64(&Ih->IrqTotalCount);

    if (SrcId >= PS4_IV_SRCID_DCE_CRTC1_VBLANK && SrcId <= PS4_IV_SRCID_DCE_CRTC6_VBLANK)
    {
        ULONG Crtc = SrcId - 1UL;
        ULONG Offset = g_Ps4IhCrtcOffsets[Crtc];

        if (SrcData == 0UL)
        {
            Ps4IhWriteReg(Gmc,
                          PS4_REG_DCE8_LB_VBLANK_STATUS + Offset,
                          PS4_DCE8_LB_VBLANK_ACK_MASK);
            if (Crtc == Ih->VblankCrtc)
            {
                InterlockedIncrement64(&Ih->IrqVblankCount);
                Summary->SignalVblank = TRUE;
            }
        }
        else if (SrcData == 1UL)
        {
            Ps4IhWriteReg(Gmc,
                          PS4_REG_DCE8_LB_VLINE_STATUS + Offset,
                          PS4_DCE8_LB_VLINE_ACK_MASK);
        }
        return;
    }

    if (SrcId >= PS4_IV_SRCID_DCE_PFLIP_MIN && SrcId <= PS4_IV_SRCID_DCE_PFLIP_MAX)
    {
        ULONG Crtc = (SrcId - PS4_IV_SRCID_DCE_PFLIP_MIN) >> 1;
        if (Crtc < PS4_IH_DCE8_NUM_CRTC)
        {
            ULONG Offset = g_Ps4IhCrtcOffsets[Crtc];
            ULONG Status = Ps4IhReadReg(Gmc, PS4_REG_DCE8_GRPH_INTERRUPT_STATUS + Offset);
            if (Status != 0xFFFFFFFFUL &&
                (Status & PS4_DCE8_GRPH_PFLIP_INT_OCCURRED_MASK) != 0UL)
            {
                Ps4IhWriteReg(Gmc,
                              PS4_REG_DCE8_GRPH_INTERRUPT_STATUS + Offset,
                              PS4_DCE8_GRPH_PFLIP_INT_CLEAR_MASK);
            }
        }
        return;
    }

    switch (SrcId)
    {
        case PS4_IV_SRCID_CP_EOP_GFX:
        {
            /*
             * On CIK, CP EOP IVs (src_id 181) carry ME_ID in RingId[3:2]:
             *   ME_ID == 0: 3D/GFX ring
             *   ME_ID == 1 or 2: Compute MEC1/MEC2 pipe
             */
            ULONG MeId = (RingId >> 2) & 0x3UL;
            if (MeId == 0UL)
            {
                InterlockedIncrement64(&Ih->IrqGfxEopCount);
                Summary->SignalGfxEop = TRUE;
            }
            else
            {
                InterlockedIncrement64(&Ih->IrqComputeEopCount);
                Summary->SignalComputeEop = TRUE;
            }
            break;
        }

        case PS4_IV_SRCID_CP_EOP_COMPUTE:
        {
            InterlockedIncrement64(&Ih->IrqComputeEopCount);
            Summary->SignalComputeEop = TRUE;
            break;
        }

        case PS4_IV_SRCID_CP_BAD_OPCODE:
        case PS4_IV_SRCID_CP_PRIV_INSTR:
        {
            /* Wake waiters so bad command submissions do not hang indefinitely */
            InterlockedIncrement64(&Ih->IrqGfxEopCount);
            Summary->SignalGfxEop = TRUE;
            break;
        }

        case PS4_IV_SRCID_SDMA0_TRAP:
        case PS4_IV_SRCID_SDMA1_TRAP:
        {
            InterlockedIncrement64(&Ih->IrqSdmaCount);
            Summary->SignalSdma = TRUE;
            break;
        }

        case PS4_IV_SRCID_UVD_SYSTEM:
        {
            InterlockedIncrement64(&Ih->IrqUvdCount);
            Summary->SignalUvd = TRUE;
            break;
        }

        case PS4_IV_SRCID_VCE_TRAP:
        {
            InterlockedIncrement64(&Ih->IrqVceCount);
            Summary->SignalVce = TRUE;
            break;
        }

        case PS4_IV_SRCID_GFX_VM_FAULT:
        case PS4_IV_SRCID_MC_VM_FAULT:
        {
            ULONG FaultAddrPage = Ps4IhReadReg(Gmc, PS4_REG_VM_CONTEXT1_PROT_FAULT_ADDR);
            ULONG FaultStatus = Ps4IhReadReg(Gmc, PS4_REG_VM_CONTEXT1_PROT_FAULT_STATUS);
            ULONG FaultClient = Ps4IhReadReg(Gmc, PS4_REG_VM_CONTEXT1_PROT_FAULT_MCCLIENT);
            ULONG Cntl2 = Ps4IhReadReg(Gmc, PS4_REG_VM_CONTEXT1_CNTL2);
            LONG64 FaultNum;

            /* Clear latched VM fault address/status */
            if (Cntl2 != 0xFFFFFFFFUL)
            {
                Ps4IhWriteReg(Gmc, PS4_REG_VM_CONTEXT1_CNTL2, Cntl2 | 1UL);
            }

            FaultNum = InterlockedIncrement64(&Ih->IrqVmFaultCount);
            Ih->LastVmFaultAddr = ((ULONGLONG)FaultAddrPage) << 12;
            Ih->LastVmFaultStatus = FaultStatus;
            Ih->LastVmFaultClient = FaultClient;

            Summary->VmFaultObserved = TRUE;
            Summary->VmFaultNumber = FaultNum;
            Summary->VmFaultSrcId = SrcId;
            Summary->VmFaultAddr = Ih->LastVmFaultAddr;
            Summary->VmFaultStatus = FaultStatus;
            Summary->VmFaultClient = FaultClient;
            Summary->VmFaultVmid = (FaultStatus != 0xFFFFFFFFUL) ?
                ((FaultStatus >> PS4_VM_FAULT_STATUS_VMID_SHIFT) & PS4_VM_FAULT_STATUS_VMID_MASK) : VmId;
            break;
        }

        default:
            break;
    }
}

static ULONG
Ps4IhDrainPassLocked(
    _Inout_ PPS4_IH_STATE Ih,
    _In_ ULONG MaxEntries,
    _Inout_ PPS4_IH_DRAIN_SUMMARY Summary)
{
    ULONG Rptr;
    ULONG InitialRptr;
    ULONG Wptr;
    ULONG Processed = 0UL;

    if (!Ih->Initialized || Ih->RingVa == NULL || Ih->Gmc == NULL)
    {
        return 0UL;
    }

    /* Caller MUST hold Ih->Lock with IH_CNTL.ENABLE_INTR masked (0). */
    Rptr = Ih->RptrBytes & PS4_IH_RING_MASK;
    InitialRptr = Rptr;

    Wptr = Ps4IhReadWptrLocked(Ih, &Rptr, Summary);
    if (Wptr == Rptr && Rptr == InitialRptr)
    {
        return 0UL;
    }

    /* Order IV ring payload reads after observing updated WPTR */
    KeMemoryBarrier();

    while (Rptr != Wptr && Processed < MaxEntries)
    {
        ULONG DwordIdx = Rptr >> 2;
        ULONG Dw0 = Ih->RingVa[DwordIdx + 0UL];
        ULONG Dw1 = Ih->RingVa[DwordIdx + 1UL];
        ULONG Dw2 = Ih->RingVa[DwordIdx + 2UL];

        Rptr = (Rptr + PS4_IH_ENTRY_BYTES) & PS4_IH_RING_MASK;
        Processed++;

        Ps4IhHandleIvEntryLocked(Ih, Dw0, Dw1, Dw2, Summary);
    }

    Summary->EntriesProcessed += Processed;

    /*
     * Publish hardware RPTR BEFORE updating software RptrBytes while ENABLE_INTR == 0,
     * so the DIRQL ISR can never observe an advanced software RptrBytes against a stale
     * hardware IH_RB_RPTR (which would livelock level-triggered INTx).
     */
    Ps4IhWriteReg(Ih->Gmc, PS4_REG_IH_RB_RPTR, Rptr);
    Ih->RptrBytes = Rptr;
    KeMemoryBarrier();

    return Processed;
}

static VOID
Ps4IhDispatchPostDrain(
    _Inout_ PPS4_IH_STATE Ih,
    _In_ const PS4_IH_DRAIN_SUMMARY *Summary)
{
    static volatile LONG LoggedFirstGfxEop = 0;
    static volatile LONG LoggedFirstSdma = 0;

    if (Summary->SignalGfxEop)
    {
        (VOID)KeSetEvent(&Ih->GfxEopEvent, IO_NO_INCREMENT, FALSE);
        if (InterlockedCompareExchange(&LoggedFirstGfxEop, 1, 0) == 0)
        {
            Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: IH first GFX EOP IRQ delivered\n");
        }
    }

    if (Summary->SignalComputeEop)
    {
        (VOID)KeSetEvent(&Ih->ComputeEopEvent, IO_NO_INCREMENT, FALSE);
    }

    if (Summary->SignalSdma)
    {
        (VOID)KeSetEvent(&Ih->SdmaEvent, IO_NO_INCREMENT, FALSE);
        if (InterlockedCompareExchange(&LoggedFirstSdma, 1, 0) == 0)
        {
            Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: IH first sDMA IRQ delivered\n");
        }
    }

    if (Summary->SignalVblank)
    {
        (VOID)KeSetEvent(&Ih->VblankEvent, IO_NO_INCREMENT, FALSE);
    }

    if (Summary->SignalUvd)
        (VOID)KeSetEvent(&Ih->UvdEvent, IO_NO_INCREMENT, FALSE);
    if (Summary->SignalVce)
        (VOID)KeSetEvent(&Ih->VceEvent, IO_NO_INCREMENT, FALSE);

    if (Summary->OverflowDetected)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: IH ring overflow (wptr=0x%05lx old_rptr=0x%05lx new_rptr=0x%05lx)\n",
                  Summary->OverflowWptr,
                  Summary->OverflowOldRptr,
                  Summary->OverflowNewRptr);
    }

    if (Summary->VmFaultObserved &&
        (Summary->VmFaultNumber <= PS4_IH_VMFAULT_LOG_BURST ||
         (Summary->VmFaultNumber & 63LL) == 0LL))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: IH VM fault #%I64d src=%lu addr=0x%I64x status=0x%08lx client=0x%08lx vmid=%lu\n",
                  Summary->VmFaultNumber,
                  Summary->VmFaultSrcId,
                  Summary->VmFaultAddr,
                  Summary->VmFaultStatus,
                  Summary->VmFaultClient,
                  Summary->VmFaultVmid);
    }
}

static ULONG
Ps4IhBuildIhCntl(
    _In_ BOOLEAN IsMsi,
    _In_ BOOLEAN EnableIntr)
{
    ULONG IhCntl;

    IhCntl = (0x10UL << PS4_IH_CNTL_MC_WRREQ_CREDIT_SHIFT) |
             (0x10UL << PS4_IH_CNTL_MC_WR_CLEAN_CNT_SHIFT) |
             (0x00UL << PS4_IH_CNTL_MC_VMID_SHIFT);

    /* IH_CNTL.RPTR_REARM is valid ONLY for MSI (matching CIK cik_ih.c) */
    if (IsMsi)
    {
        IhCntl |= PS4_IH_CNTL_RPTR_REARM_MASK;
    }

    if (EnableIntr)
    {
        IhCntl |= PS4_IH_CNTL_ENABLE_INTR_MASK;
    }

    return IhCntl;
}

NTSTATUS
Ps4IhInit(
    _Out_ PPS4_IH_STATE Ih,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ BOOLEAN IsMsi)
{
    NTSTATUS Status;
    ULONGLONG DummyAddr;
    ULONGLONG WptrGpuAddr;
    ULONG InterruptCntl;
    ULONG RbCntl;
    ULONG IhCntl;

    if (Ih == NULL || Gmc == NULL || !Gmc->Initialized || !Gmc->GartReady || Gmc->MmioBase == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    RtlZeroMemory(Ih, sizeof(*Ih));
    Ih->Gmc = Gmc;
    Ih->IsMsi = IsMsi;
    Ih->WptrWbSlot = PS4_IH_INVALID_WB_SLOT;

    KeInitializeSpinLock(&Ih->Lock);
    KeInitializeEvent(&Ih->GfxEopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Ih->ComputeEopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Ih->SdmaEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Ih->VblankEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Ih->UvdEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Ih->VceEvent, NotificationEvent, FALSE);

    /* Allocate coherent 64 KiB GTT ring buffer (4096 * 16-byte IV entries) */
    Status = Ps4Gmc7GttAlloc(Gmc, PS4_IH_RING_SIZE_BYTES, TRUE, &Ih->RingAlloc);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: IH ring GTT alloc failed (0x%08lX)\n", (ULONG)Status);
        return Status;
    }

    Ih->RingVa = (volatile ULONG *)Ih->RingAlloc.CpuVa;

    /* Allocate coherent WB slot for hardware WPTR writeback */
    Status = Ps4Gmc7WbAlloc(Gmc, &Ih->WptrWbSlot);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: IH WPTR WB slot alloc failed (0x%08lX)\n", (ULONG)Status);
        Ps4Gmc7GttFree(Gmc, &Ih->RingAlloc);
        Ih->RingVa = NULL;
        return Status;
    }

    Ps4Gmc7WbWrite32(Gmc, Ih->WptrWbSlot, 0UL);
    WptrGpuAddr = Ps4Gmc7WbGpuAddr(Gmc, Ih->WptrWbSlot);

    /* Step 1: Ensure IH and hardware sources are disabled before reprogramming */
    Ps4IhConfigureInterruptSources(Gmc, FALSE, NULL);
    Ps4IhDisableHardware(Gmc);
    Ih->RptrBytes = 0UL;

    /*
     * Step 2: Program BIF dummy-read target (DMA physical address >> 8) and clear
     * override/nonsnoop bits for coherent GTT ring writes. Never touch FB location regs.
     */
    DummyAddr = (Gmc->DummyPagePhys != 0ULL) ? Gmc->DummyPagePhys : Gmc->McFbBase;
    Ps4IhWriteReg(Gmc, PS4_REG_INTERRUPT_CNTL2, (ULONG)(DummyAddr >> 8));

    InterruptCntl = Ps4IhReadReg(Gmc, PS4_REG_INTERRUPT_CNTL);
    if (InterruptCntl != 0xFFFFFFFFUL)
    {
        InterruptCntl &= ~(PS4_INTERRUPT_CNTL_DUMMY_RD_OVERRIDE_MASK |
                           PS4_INTERRUPT_CNTL_REQ_NONSNOOP_EN_MASK);
        Ps4IhWriteReg(Gmc, PS4_REG_INTERRUPT_CNTL, InterruptCntl);
    }

    /* Step 3: Program IH ring base (256-byte aligned GPU MC address >> 8) */
    Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_BASE, (ULONG)(Ih->RingAlloc.GpuMcAddr >> 8));

    /* Step 4: Program hardware WPTR writeback GPU MC address (40-bit) */
    Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_WPTR_ADDR_LO, (ULONG)(WptrGpuAddr & 0xFFFFFFFCULL));
    Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_WPTR_ADDR_HI, (ULONG)((WptrGpuAddr >> 32) & 0xFFULL));

    /*
     * Step 5: Configure IH_RB_CNTL (64 KiB ring, WB enabled, overflow enabled & cleared),
     * keeping RB_ENABLE=0 until Ps4IhEnableInterrupts is called after DxgkInterface is ready.
     */
    RbCntl = (PS4_IH_RB_SIZE_LOG2_DWORDS << PS4_IH_RB_CNTL_RB_SIZE_SHIFT) |
             PS4_IH_RB_CNTL_WPTR_WRITEBACK_ENABLE_MASK |
             PS4_IH_RB_CNTL_WPTR_OVERFLOW_ENABLE_MASK |
             PS4_IH_RB_CNTL_WPTR_OVERFLOW_CLEAR_MASK;
    Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_CNTL, RbCntl);
    RbCntl &= ~PS4_IH_RB_CNTL_WPTR_OVERFLOW_CLEAR_MASK;
    Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_CNTL, RbCntl);

    /* Step 6: Zero RPTR/WPTR and ensure ring/WB memory visibility */
    Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_RPTR, 0UL);
    Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_WPTR, 0UL);
    KeMemoryBarrier();

    /* Step 7: Program IH_CNTL with ENABLE_INTR=0 (RPTR_REARM only if MSI) */
    IhCntl = Ps4IhBuildIhCntl(IsMsi, FALSE);
    Ps4IhWriteReg(Gmc, PS4_REG_IH_CNTL, IhCntl);

    /* Leave IH armed-in-software but disabled in hardware until StartScanout */
    Ih->Initialized = TRUE;
    Ih->Enabled = FALSE;
    KeMemoryBarrier();

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: IH v2.4 prepared (ringMC=0x%I64x, wptrMC=0x%I64x, dummy=0x%I64x, msi=%u, armed=0)\n",
              Ih->RingAlloc.GpuMcAddr,
              WptrGpuAddr,
              DummyAddr,
              IsMsi ? 1U : 0U);

    return STATUS_SUCCESS;
}

VOID
Ps4IhEnableInterrupts(
    _Inout_ PPS4_IH_STATE Ih,
    _In_ ULONG VblankCrtc)
{
    KIRQL OldIrql;
    PPS4_GMC7_STATE Gmc;
    ULONG RbCntl;
    ULONG IhCntl;
    ULONG ActiveCrtcMask = 0UL;
    ULONG SrbmStatus = 0UL;
    BOOLEAN NewlyEnabled = FALSE;

    if (Ih == NULL || !Ih->Initialized || Ih->Gmc == NULL)
    {
        return;
    }

    Gmc = Ih->Gmc;

    KeAcquireSpinLock(&Ih->Lock, &OldIrql);
    if (Ih->Initialized && !Ih->Enabled && Ih->Gmc != NULL)
    {
        ASSERT(VblankCrtc < PS4_IH_DCE8_NUM_CRTC);
        Ih->VblankCrtc = VblankCrtc;
        /* Reset ring pointers & WB slot cleanly before enabling delivery */
        Ih->RptrBytes = 0UL;
        Ps4Gmc7WbWrite32(Gmc, Ih->WptrWbSlot, 0UL);
        Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_RPTR, 0UL);
        Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_WPTR, 0UL);

        RbCntl = (PS4_IH_RB_SIZE_LOG2_DWORDS << PS4_IH_RB_CNTL_RB_SIZE_SHIFT) |
                 PS4_IH_RB_CNTL_WPTR_WRITEBACK_ENABLE_MASK |
                 PS4_IH_RB_CNTL_WPTR_OVERFLOW_ENABLE_MASK |
                 PS4_IH_RB_CNTL_WPTR_OVERFLOW_CLEAR_MASK;
        Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_CNTL, RbCntl);
        RbCntl &= ~PS4_IH_RB_CNTL_WPTR_OVERFLOW_CLEAR_MASK;
        Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_CNTL, RbCntl);

        /* Publish Enabled=TRUE before hardware unmask so ISR accepts immediate IRQs */
        Ih->Enabled = TRUE;
        KeMemoryBarrier();

        IhCntl = Ps4IhBuildIhCntl(Ih->IsMsi, TRUE);
        Ps4IhWriteReg(Gmc, PS4_REG_IH_CNTL, IhCntl);
        Ps4IhWriteReg(Gmc, PS4_REG_IH_RB_CNTL, RbCntl | PS4_IH_RB_CNTL_RB_ENABLE_MASK);

        /* Enable safe hardware sources (CP EOP, running sDMA traps, active CRTC VBlank) */
        Ps4IhConfigureInterruptSources(Gmc, TRUE, &ActiveCrtcMask);
        SrbmStatus = Ps4IhReadReg(Gmc, PS4_REG_SRBM_STATUS);
        NewlyEnabled = TRUE;
    }
    KeReleaseSpinLock(&Ih->Lock, OldIrql);

    if (NewlyEnabled)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: IH v2.4 interrupts enabled (msi=%u, crtcMask=0x%lx, srbm=0x%08lx)\n",
                  Ih->IsMsi ? 1U : 0U,
                  ActiveCrtcMask,
                  SrbmStatus);
    }
}

VOID
Ps4IhDisableInterrupts(
    _Inout_ PPS4_IH_STATE Ih)
{
    KIRQL OldIrql;

    if (Ih == NULL || !Ih->Initialized)
    {
        return;
    }

    KeAcquireSpinLock(&Ih->Lock, &OldIrql);
    Ih->Enabled = FALSE;
    KeMemoryBarrier();
    if (Ih->Gmc != NULL)
    {
        Ps4IhConfigureInterruptSources(Ih->Gmc, FALSE, NULL);
        Ps4IhDisableHardware(Ih->Gmc);
    }
    KeReleaseSpinLock(&Ih->Lock, OldIrql);
}

VOID
Ps4IhShutdown(
    _Inout_ PPS4_IH_STATE Ih)
{
    KIRQL OldIrql;

    if (Ih == NULL || !Ih->Initialized)
    {
        return;
    }

    KeAcquireSpinLock(&Ih->Lock, &OldIrql);
    Ih->Enabled = FALSE;
    if (Ih->Gmc != NULL)
    {
        Ps4IhConfigureInterruptSources(Ih->Gmc, FALSE, NULL);
        Ps4IhDisableHardware(Ih->Gmc);
    }
    Ih->Initialized = FALSE;
    KeReleaseSpinLock(&Ih->Lock, OldIrql);

    /* Allow any in-flight PCIe interrupt write to settle before freeing ring memory */
    KeStallExecutionProcessor(1000UL);

    if (Ih->Gmc != NULL)
    {
        if (Ih->WptrWbSlot != PS4_IH_INVALID_WB_SLOT)
        {
            Ps4Gmc7WbFree(Ih->Gmc, Ih->WptrWbSlot);
            Ih->WptrWbSlot = PS4_IH_INVALID_WB_SLOT;
        }

        if (Ih->RingAlloc.CpuVa != NULL)
        {
            Ps4Gmc7GttFree(Ih->Gmc, &Ih->RingAlloc);
        }
    }

    Ih->RingVa = NULL;
    Ih->RptrBytes = 0UL;
}

BOOLEAN
Ps4IhIsr(
    _Inout_ PPS4_IH_STATE Ih)
{
    PPS4_GMC7_STATE Gmc;
    ULONG Wptr;
    ULONG Rptr;
    ULONG IhCntl;

    /* Strictly DIRQL-safe: direct MMIO + coherent WB reads only, no locks/logs */
    if (Ih == NULL || !Ih->Initialized || !Ih->Enabled || Ih->Gmc == NULL)
    {
        return FALSE;
    }

    Gmc = Ih->Gmc;
    Rptr = Ih->RptrBytes & PS4_IH_RING_MASK;

    Wptr = Ps4Gmc7WbRead32(Gmc, Ih->WptrWbSlot);
    if ((Wptr & PS4_IH_RB_WPTR_OVERFLOW_MASK) == 0UL &&
        (Wptr & PS4_IH_RING_MASK) == Rptr)
    {
        /* Cross-check MMIO WPTR in case writeback is still in flight */
        Wptr = Ps4IhReadReg(Gmc, PS4_REG_IH_RB_WPTR);
        if (Wptr == 0xFFFFFFFFUL ||
            ((Wptr & PS4_IH_RB_WPTR_OVERFLOW_MASK) == 0UL &&
             (Wptr & PS4_IH_RING_MASK) == Rptr))
        {
            return FALSE;
        }
    }

    /*
     * Mask IH interrupt delivery while keeping the ring enabled so hardware
     * continues appending IVs without re-triggering level-sensitive INTx before
     * Ps4IhDpc drains the ring and re-enables IH_CNTL.ENABLE_INTR.
     */
    IhCntl = Ps4IhReadReg(Gmc, PS4_REG_IH_CNTL);
    if (IhCntl != 0xFFFFFFFFUL && (IhCntl & PS4_IH_CNTL_ENABLE_INTR_MASK) != 0UL)
    {
        Ps4IhWriteReg(Gmc, PS4_REG_IH_CNTL, IhCntl & ~PS4_IH_CNTL_ENABLE_INTR_MASK);
    }

    return TRUE;
}

BOOLEAN
Ps4IhDpc(
    _Inout_ PPS4_IH_STATE Ih)
{
    PS4_IH_DRAIN_SUMMARY Summary;
    ULONG IhCntl;
    ULONG Pass;

    if (Ih == NULL || !Ih->Initialized || Ih->Gmc == NULL)
    {
        return FALSE;
    }

    RtlZeroMemory(&Summary, sizeof(Summary));

    KeAcquireSpinLockAtDpcLevel(&Ih->Lock);

    if (Ih->Initialized && Ih->Gmc != NULL)
    {
        /* Keep ENABLE_INTR masked throughout EVERY drain pass to avoid INTx livelock */
        IhCntl = Ps4IhReadReg(Ih->Gmc, PS4_REG_IH_CNTL);
        if (IhCntl != 0xFFFFFFFFUL && (IhCntl & PS4_IH_CNTL_ENABLE_INTR_MASK) != 0UL)
        {
            Ps4IhWriteReg(Ih->Gmc, PS4_REG_IH_CNTL, IhCntl & ~PS4_IH_CNTL_ENABLE_INTR_MASK);
        }

        for (Pass = 0UL; Pass < 2UL && Summary.EntriesProcessed < PS4_IH_DPC_MAX_ENTRIES; Pass++)
        {
            ULONG Count = Ps4IhDrainPassLocked(Ih,
                                               PS4_IH_DPC_MAX_ENTRIES - Summary.EntriesProcessed,
                                               &Summary);
            if (Count == 0UL)
            {
                break;
            }
        }

        if (Ih->Enabled)
        {
            /* Re-enable IH delivery ONLY after draining and RPTR writeback completed */
            Ps4IhWriteReg(Ih->Gmc,
                          PS4_REG_IH_CNTL,
                          Ps4IhBuildIhCntl(Ih->IsMsi, TRUE));

            if (Ih->IsMsi)
            {
                /* Re-arm MSI edge delivery via RPTR write after ENABLE_INTR is active */
                Ps4IhWriteReg(Ih->Gmc, PS4_REG_IH_RB_RPTR, Ih->RptrBytes & PS4_IH_RING_MASK);
            }
        }
    }

    KeReleaseSpinLockFromDpcLevel(&Ih->Lock);

    Ps4IhDispatchPostDrain(Ih, &Summary);
    return Summary.SignalVblank;
}

VOID
Ps4IhGetVmFault(
    _Inout_ PPS4_IH_STATE Ih,
    _Out_ PS4_IH_VM_FAULT *Fault)
{
    KIRQL OldIrql;

    RtlZeroMemory(Fault, sizeof(*Fault));
    if (!Ih->Initialized)
        return;

    KeAcquireSpinLock(&Ih->Lock, &OldIrql);
    Fault->Count = (ULONGLONG)Ih->IrqVmFaultCount;
    Fault->Address = Ih->LastVmFaultAddr;
    Fault->Status = Ih->LastVmFaultStatus;
    Fault->Client = Ih->LastVmFaultClient;
    Fault->OverflowCount = Ih->RingOverflowCount;
    KeReleaseSpinLock(&Ih->Lock, OldIrql);
}

ULONG
Ps4IhDrain(
    _Inout_ PPS4_IH_STATE Ih)
{
    PS4_IH_DRAIN_SUMMARY Summary;
    KIRQL OldIrql;
    ULONG IhCntl;

    if (Ih == NULL || !Ih->Initialized || Ih->Gmc == NULL)
    {
        return 0UL;
    }

    RtlZeroMemory(&Summary, sizeof(Summary));

    KeAcquireSpinLock(&Ih->Lock, &OldIrql);
    if (Ih->Initialized && Ih->Gmc != NULL)
    {
        /* Mask ENABLE_INTR before draining so ISR cannot race with RPTR updates */
        IhCntl = Ps4IhReadReg(Ih->Gmc, PS4_REG_IH_CNTL);
        if (IhCntl != 0xFFFFFFFFUL && (IhCntl & PS4_IH_CNTL_ENABLE_INTR_MASK) != 0UL)
        {
            Ps4IhWriteReg(Ih->Gmc, PS4_REG_IH_CNTL, IhCntl & ~PS4_IH_CNTL_ENABLE_INTR_MASK);
        }

        (VOID)Ps4IhDrainPassLocked(Ih, PS4_IH_DPC_MAX_ENTRIES, &Summary);

        if (Ih->Enabled)
        {
            Ps4IhWriteReg(Ih->Gmc,
                          PS4_REG_IH_CNTL,
                          Ps4IhBuildIhCntl(Ih->IsMsi, TRUE));

            if (Ih->IsMsi)
            {
                Ps4IhWriteReg(Ih->Gmc, PS4_REG_IH_RB_RPTR, Ih->RptrBytes & PS4_IH_RING_MASK);
            }
        }
    }
    KeReleaseSpinLock(&Ih->Lock, OldIrql);

    Ps4IhDispatchPostDrain(Ih, &Summary);
    return Summary.EntriesProcessed;
}

VOID
Ps4IhLogStatusSnapshot(
    _In_ const PS4_IH_STATE *Ih,
    _In_ PCSTR ContextTag)
{
    PPS4_GMC7_STATE Gmc;
    ULONG WptrMmio;
    ULONG WptrWb;
    ULONG RptrMmio;
    ULONG RbCntl;
    ULONG IhCntl;
    ULONG IntCntl;
    ULONG IntCntl2;
    ULONG SrbmStatus;
    ULONG CpIntCntl;
    ULONG Sdma0Cntl;
    LONG64 TotalCount;
    LONG64 VblankCount;
    LONG64 GfxEopCount;
    LONG64 ComputeEopCount;
    LONG64 SdmaCount;
    LONG64 VmFaultCount;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL ||
        Ih == NULL ||
        !Ih->Initialized ||
        Ih->Gmc == NULL)
    {
        return;
    }

    Gmc = Ih->Gmc;
    WptrMmio = Ps4IhReadReg(Gmc, PS4_REG_IH_RB_WPTR);
    WptrWb = (Ih->WptrWbSlot != PS4_IH_INVALID_WB_SLOT)
                 ? Ps4Gmc7WbRead32(Gmc, Ih->WptrWbSlot)
                 : 0UL;
    RptrMmio = Ps4IhReadReg(Gmc, PS4_REG_IH_RB_RPTR);
    RbCntl = Ps4IhReadReg(Gmc, PS4_REG_IH_RB_CNTL);
    IhCntl = Ps4IhReadReg(Gmc, PS4_REG_IH_CNTL);
    IntCntl = Ps4IhReadReg(Gmc, PS4_REG_INTERRUPT_CNTL);
    IntCntl2 = Ps4IhReadReg(Gmc, PS4_REG_INTERRUPT_CNTL2);
    SrbmStatus = Ps4IhReadReg(Gmc, PS4_REG_SRBM_STATUS);
    CpIntCntl = Ps4IhReadReg(Gmc, PS4_REG_CP_INT_CNTL_RING0);
    Sdma0Cntl = Ps4IhReadReg(Gmc, PS4_REG_SDMA0_CNTL);

    TotalCount = InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqTotalCount, 0, 0);
    VblankCount = InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqVblankCount, 0, 0);
    GfxEopCount = InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqGfxEopCount, 0, 0);
    ComputeEopCount = InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqComputeEopCount, 0, 0);
    SdmaCount = InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqSdmaCount, 0, 0);
    VmFaultCount = InterlockedCompareExchange64((volatile LONG64 *)&Ih->IrqVmFaultCount, 0, 0);

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: IH status (%s): en=%u msi=%u irq[tot=%I64d vb=%I64d gfx=%I64d cmp=%I64d sdma=%I64d vmf=%I64d] wptr=0x%lx/wb=0x%lx rptr=0x%lx/sw=0x%lx rb=0x%08lx ih=0x%08lx ic=0x%08lx ic2=0x%08lx srbm=0x%08lx cp=0x%08lx sdma0=0x%08lx\n",
              (ContextTag != NULL) ? ContextTag : "unknown",
              Ih->Enabled ? 1U : 0U,
              Ih->IsMsi ? 1U : 0U,
              TotalCount,
              VblankCount,
              GfxEopCount,
              ComputeEopCount,
              SdmaCount,
              VmFaultCount,
              WptrMmio,
              WptrWb,
              RptrMmio,
              Ih->RptrBytes,
              RbCntl,
              IhCntl,
              IntCntl,
              IntCntl2,
              SrbmStatus,
              CpIntCntl,
              Sdma0Cntl);
}

VOID
Ps4IhLogZeroIrqDiagnosticOnce(
    _Inout_ PPS4_IH_STATE Ih,
    _In_ PCSTR ContextTag)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL ||
        Ih == NULL ||
        !Ih->Initialized ||
        !Ih->Enabled ||
        Ih->Gmc == NULL)
    {
        return;
    }

    if (InterlockedCompareExchange(&Ih->DiagZeroIrqLogged, 1, 0) != 0)
    {
        return;
    }

    Ps4IhLogStatusSnapshot(Ih, (ContextTag != NULL) ? ContextTag : "zero_irq");
}
