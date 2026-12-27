/*
 * PROJECT:     LiberNT Sony PS4 Baikal Gigabit Ethernet Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Polled NDIS 6.30 miniport for the PS4 Slim/Pro Baikal GbE (104D:90D8)
 * COPYRIGHT:   Copyright 2026 LiberNT Contributors
 */

#include "ps4gbe.h"

static NDIS_HANDLE Ps4GbeDriverHandle;

static const UCHAR Ps4GbeFallbackMac[ETH_LENGTH_OF_ADDRESS] =
{
    0x02, 0x50, 0x53, 0x34, 0x00, 0x01
};

static const NDIS_OID Ps4GbeSupportedOids[] =
{
    OID_GEN_SUPPORTED_LIST,
    OID_GEN_HARDWARE_STATUS,
    OID_GEN_MEDIA_SUPPORTED,
    OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_LOOKAHEAD,
    OID_GEN_MAXIMUM_FRAME_SIZE,
    OID_GEN_LINK_SPEED,
    OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_RECEIVE_BLOCK_SIZE,
    OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION,
    OID_GEN_CURRENT_PACKET_FILTER,
    OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_DRIVER_VERSION,
    OID_GEN_MAXIMUM_TOTAL_SIZE,
    OID_GEN_MAC_OPTIONS,
    OID_GEN_MEDIA_CONNECT_STATUS,
    OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_VENDOR_DRIVER_VERSION,
    OID_GEN_PHYSICAL_MEDIUM,
    OID_GEN_LINK_STATE,
    OID_GEN_STATISTICS,
    OID_GEN_INTERRUPT_MODERATION,
    OID_GEN_XMIT_OK,
    OID_GEN_RCV_OK,
    OID_GEN_XMIT_ERROR,
    OID_GEN_RCV_ERROR,
    OID_GEN_RCV_NO_BUFFER,
    OID_802_3_PERMANENT_ADDRESS,
    OID_802_3_CURRENT_ADDRESS,
    OID_802_3_MULTICAST_LIST,
    OID_802_3_MAXIMUM_LIST_SIZE
};

static __inline ULONG
Ps4GbeReadReg(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Adapter->Regs + Offset));
}

static __inline VOID
Ps4GbeWriteReg(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Adapter->Regs + Offset), Value);
}

static __inline BOOLEAN
Ps4GbeIsValidMac(
    _In_reads_bytes_(ETH_LENGTH_OF_ADDRESS) const UCHAR *Mac)
{
    ULONG i;
    BOOLEAN AllZero = TRUE;
    BOOLEAN AllOnes = TRUE;

    if (Mac[0] & 0x01)
        return FALSE;

    for (i = 0; i < ETH_LENGTH_OF_ADDRESS; i++)
    {
        if (Mac[i] != 0x00)
            AllZero = FALSE;
        if (Mac[i] != 0xFF)
            AllOnes = FALSE;
    }

    return !AllZero && !AllOnes;
}

static VOID
Ps4GbeWaitUs(
    _In_ ULONG Microseconds)
{
    if (KeGetCurrentIrql() == PASSIVE_LEVEL && Microseconds >= 1000)
        NdisMSleep(Microseconds);
    else
        KeStallExecutionProcessor(Microseconds);
}

static BOOLEAN
Ps4GbeStopDma(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ ULONG RegOffset,
    _In_ PCSTR Name,
    _In_ ULONG MaxMs)
{
    ULONG i;
    ULONG Value;
    BOOLEAN Passive = (KeGetCurrentIrql() == PASSIVE_LEVEL);
    ULONG StepUs = Passive ? 1000 : 100;
    ULONG Steps = Passive ? MaxMs : (MaxMs * 10);

    Ps4GbeWriteReg(Adapter, RegOffset, PS4GBE_DMA_STOP);

    for (i = 0; i < Steps; i++)
    {
        Value = Ps4GbeReadReg(Adapter, RegOffset);
        if ((Value & PS4GBE_DMA_STOP) == 0)
            return TRUE;
        Ps4GbeWaitUs(StepUs);
    }

    DbgPrint("ps4gbe: %s DMA stop timed out (reg 0x%02lx = 0x%08lx)\n",
             Name, RegOffset, Ps4GbeReadReg(Adapter, RegOffset));
    return FALSE;
}

static VOID
Ps4GbeLogGlueGate(VOID)
{
    PCI_SLOT_NUMBER Slot;
    ULONG Id = 0;
    USHORT Cmd = 0;
    ULONG BarLo = 0;
    ULONG BarHi = 0;
    PHYSICAL_ADDRESS GatePhys;
    PVOID Mapped;
    ULONG GateVal;

    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = PS4GBE_GLUE_DEV;
    Slot.u.bits.FunctionNumber = PS4GBE_GLUE_FN;

    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Id, 0, sizeof(Id)) != sizeof(Id) ||
        Id != PS4GBE_GLUE_ID)
    {
        DbgPrint("ps4gbe: glue 0:20.4 not found (id=0x%08lx)\n", Id);
        return;
    }

    HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Cmd, 0x04, sizeof(Cmd));
    HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &BarLo, 0x18, sizeof(BarLo));
    if (BarLo & 1)
    {
        DbgPrint("ps4gbe: glue 0:20.4 BAR2 is I/O (0x%08lx)\n", BarLo);
        return;
    }
    if (((BarLo >> 1) & 3) == 2)
        HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &BarHi, 0x1C, sizeof(BarHi));

    GatePhys.QuadPart = ((LONGLONG)BarHi << 32) | (LONGLONG)(BarLo & ~0xFUL);
    if (GatePhys.QuadPart == 0 || !(Cmd & PCI_ENABLE_MEMORY_SPACE))
    {
        DbgPrint("ps4gbe: glue 0:20.4 cmd=0x%04x BAR2=0x%08lx%08lx (unmapped)\n",
                 Cmd, BarHi, BarLo & ~0xFUL);
        return;
    }

    GatePhys.QuadPart += (LONGLONG)PS4GBE_GLUE_GATE_OFFSET;
    Mapped = MmMapIoSpace(GatePhys, sizeof(ULONG), MmNonCached);
    if (!Mapped)
    {
        DbgPrint("ps4gbe: glue 0:20.4 MmMapIoSpace failed\n");
        return;
    }

    GateVal = READ_REGISTER_ULONG((volatile ULONG *)Mapped);
    MmUnmapIoSpace(Mapped, sizeof(ULONG));
    DbgPrint("ps4gbe: glue 0:20.4 cmd=0x%04x gate[0x110450]=0x%08lx\n", Cmd, GateVal);
}

/* ============================================================================
 *  MDIO and MT7531 PHY access
 * ============================================================================ */

static BOOLEAN
Ps4GbeMdioOp(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ ULONG Command,
    _In_ BOOLEAN RereadData,
    _Out_opt_ PUSHORT ValueOut,
    _In_ ULONG MaxPolls)
{
    ULONG Raw;
    ULONG i;
    BOOLEAN Success = FALSE;

    /* Called at PASSIVE_LEVEL only. A spin lock would hold off DPCs for the whole
     * transaction, up to 10 ms with the initialization poll count. */
    ExAcquireFastMutex(&Adapter->MdioMutex);

    Raw = Ps4GbeReadReg(Adapter, PS4GBE_REG_MDIO);
    if (Raw == 0xFFFFFFFFUL || (Raw & PS4GBE_MDIO_BUSY))
        goto Cleanup;

    /* Clear latched DONE status before issuing the new transaction. */
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_MDIO, PS4GBE_MDIO_DONE);
    Raw = Ps4GbeReadReg(Adapter, PS4GBE_REG_MDIO);
    if (Raw == 0xFFFFFFFFUL || (Raw & (PS4GBE_MDIO_DONE | PS4GBE_MDIO_BUSY)))
        goto Cleanup;

    Ps4GbeWriteReg(Adapter, PS4GBE_REG_MDIO, Command);

    for (i = 0; i < MaxPolls; i++)
    {
        Raw = Ps4GbeReadReg(Adapter, PS4GBE_REG_MDIO);
        if (Raw == 0xFFFFFFFFUL)
            goto Cleanup;
        if ((Raw & PS4GBE_MDIO_DONE) && !(Raw & PS4GBE_MDIO_BUSY))
        {
            if (RereadData)
            {
                Raw = Ps4GbeReadReg(Adapter, PS4GBE_REG_MDIO);
                if (Raw == 0xFFFFFFFFUL || !(Raw & PS4GBE_MDIO_DONE) || (Raw & PS4GBE_MDIO_BUSY))
                    goto Cleanup;
            }
            if (ValueOut)
                *ValueOut = (USHORT)(Raw >> PS4GBE_MDIO_DATA_SHIFT);
            Success = TRUE;
            break;
        }
        KeStallExecutionProcessor(10);
    }

Cleanup:
    ExReleaseFastMutex(&Adapter->MdioMutex);
    return Success;
}

static BOOLEAN
Ps4GbePhyRead(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ UCHAR PhyAddr,
    _In_ UCHAR Reg,
    _Out_ PUSHORT ValueOut,
    _In_ ULONG MaxPolls)
{
    ULONG Cmd = PS4GBE_MDIO_C22_READ | (((ULONG)(Reg & 0x1F)) << 8) | ((ULONG)(PhyAddr & 0x1F));
    return Ps4GbeMdioOp(Adapter, Cmd, FALSE, ValueOut, MaxPolls);
}

static BOOLEAN
Ps4GbePhyReadMmd30Reg0147(
    _In_ PPS4GBE_ADAPTER Adapter,
    _Out_ PUSHORT ValueOut)
{
    ULONG AddrCmd = PS4GBE_PHY_MMD30_ADDR_0147 | ((ULONG)(Adapter->PhyAddr & 0x1F));
    ULONG ReadCmd = PS4GBE_PHY_MMD30_DATA_READ | ((ULONG)(Adapter->PhyAddr & 0x1F));

    if (!Ps4GbeMdioOp(Adapter, AddrCmd, FALSE, NULL, 1000))
        return FALSE;
    return Ps4GbeMdioOp(Adapter, ReadCmd, TRUE, ValueOut, 1000);
}

static BOOLEAN
Ps4GbePhyUnlockMmd30Reg0147(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    ULONG AddrCmd = PS4GBE_PHY_MMD30_ADDR_0147 | ((ULONG)(Adapter->PhyAddr & 0x1F));
    ULONG WriteCmd = PS4GBE_PHY_MMD30_DATA_WR0 | ((ULONG)(Adapter->PhyAddr & 0x1F));

    if (!Ps4GbeMdioOp(Adapter, AddrCmd, FALSE, NULL, 1000))
        return FALSE;
    return Ps4GbeMdioOp(Adapter, WriteCmd, FALSE, NULL, 1000);
}

static VOID
Ps4GbeProbeAndUnlockPhy(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    USHORT Id1 = 0xFFFF;
    USHORT Id2 = 0xFFFF;
    USHORT MmdBefore = 0;
    USHORT MmdAfter = 0;
    USHORT Bmcr = 0;
    USHORT Bmsr = 0;
    UCHAR Addr;

    Adapter->PhyAddr = 0;
    Adapter->PhyFound = FALSE;

    for (Addr = 0; Addr < 32; Addr++)
    {
        if (Ps4GbePhyRead(Adapter, Addr, PS4GBE_MII_PHYSID1, &Id1, 1000) &&
            Ps4GbePhyRead(Adapter, Addr, PS4GBE_MII_PHYSID2, &Id2, 1000) &&
            Id1 != 0xFFFF && Id1 != 0x0000)
        {
            Adapter->PhyAddr = Addr;
            Adapter->PhyFound = TRUE;
            break;
        }
    }

    if (!Adapter->PhyFound)
    {
        DbgPrint("ps4gbe: no MDIO PHY responded (mdio=0x%08lx)\n",
                 Ps4GbeReadReg(Adapter, PS4GBE_REG_MDIO));
        return;
    }

    Ps4GbePhyRead(Adapter, Adapter->PhyAddr, PS4GBE_MII_BMCR, &Bmcr, 1000);
    Ps4GbePhyRead(Adapter, Adapter->PhyAddr, PS4GBE_MII_BMSR, &Bmsr, 1000);
    Ps4GbePhyRead(Adapter, Adapter->PhyAddr, PS4GBE_MII_BMSR, &Bmsr, 1000);

    DbgPrint("ps4gbe: PHY addr=%u id=%04x%04x bmcr=0x%04x bmsr=0x%04x\n",
             Adapter->PhyAddr, Id1, Id2, Bmcr, Bmsr);

    /*
     * On PS4 Slim Baikal, the MT7531 PHY may enter kexec with MMD30 register
     * 0x0147 holding bit 0x0010 set, which keeps the link down until cleared.
     */
    if (!Ps4GbePhyReadMmd30Reg0147(Adapter, &MmdBefore))
    {
        DbgPrint("ps4gbe: PHY MMD30:0147 read failed\n");
        return;
    }

    DbgPrint("ps4gbe: PHY MMD30:0147 before=0x%04x\n", MmdBefore);
    if (MmdBefore == PS4GBE_PHY_MMD30_LOCK_BIT)
    {
        if (Ps4GbePhyUnlockMmd30Reg0147(Adapter))
        {
            Ps4GbeWaitUs(10000);
            if (Ps4GbePhyReadMmd30Reg0147(Adapter, &MmdAfter))
                DbgPrint("ps4gbe: PHY MMD30:0147 unlocked after=0x%04x\n", MmdAfter);
            else
                DbgPrint("ps4gbe: PHY MMD30:0147 post-unlock read failed\n");
        }
        else
        {
            DbgPrint("ps4gbe: PHY MMD30:0147 unlock write failed\n");
        }
    }
}

/* ============================================================================
 *  Link state probing and NDIS indication
 * ============================================================================ */

static VOID
Ps4GbeIndicateLinkState(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    NDIS_STATUS_INDICATION Indication;
    NDIS_LINK_STATE LinkState;

    RtlZeroMemory(&LinkState, sizeof(LinkState));
    LinkState.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    LinkState.Header.Revision = NDIS_LINK_STATE_REVISION_1;
    LinkState.Header.Size = sizeof(NDIS_LINK_STATE);
    LinkState.MediaConnectState = Adapter->MediaConnectState;
    LinkState.MediaDuplexState = Adapter->MediaDuplexState;
    LinkState.XmitLinkSpeed = Adapter->LinkSpeed;
    LinkState.RcvLinkSpeed = Adapter->LinkSpeed;
    LinkState.PauseFunctions = NdisPauseFunctionsUnsupported;

    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    Indication.SourceHandle = Adapter->MiniportHandle;
    Indication.StatusCode = NDIS_STATUS_LINK_STATE;
    Indication.StatusBuffer = &LinkState;
    Indication.StatusBufferSize = sizeof(LinkState);

    NdisMIndicateStatusEx(Adapter->MiniportHandle, &Indication);
}

static VOID
Ps4GbeUpdateLink(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ BOOLEAN Indicate)
{
    ULONG MacStatus;
    USHORT Bmsr = 0;
    USHORT Anar = 0;
    USHORT Lpa = 0;
    USHORT Ctrl1000 = 0;
    USHORT Stat1000 = 0;
    BOOLEAN PhyOk = FALSE;
    BOOLEAN LinkUp;
    NDIS_MEDIA_CONNECT_STATE ConnectState;
    NDIS_MEDIA_DUPLEX_STATE DuplexState;
    ULONG64 Speed;
    ULONG PollBudget = Indicate ? 50 : 500;

    MacStatus = Ps4GbeReadReg(Adapter, PS4GBE_REG_MAC_STATUS);
    if (MacStatus == 0xFFFFFFFFUL)
        return;

    LinkUp = ((MacStatus & PS4GBE_MAC_STAT_LINK) != 0);

    if (LinkUp && Adapter->MediaConnectState == MediaConnectStateConnected)
        return;
    if (!LinkUp && Adapter->MediaConnectState == MediaConnectStateDisconnected)
        return;

    if (LinkUp)
    {
        ConnectState = MediaConnectStateConnected;
        DuplexState = MediaDuplexStateFull;
        Speed = 1000000000ULL;

        if (Adapter->PhyFound &&
            Ps4GbePhyRead(Adapter, Adapter->PhyAddr, PS4GBE_MII_BMSR, &Bmsr, PollBudget) &&
            Ps4GbePhyRead(Adapter, Adapter->PhyAddr, PS4GBE_MII_BMSR, &Bmsr, PollBudget) &&
            Bmsr != 0xFFFF)
        {
            PhyOk = TRUE;
        }

        if (PhyOk &&
            Ps4GbePhyRead(Adapter, Adapter->PhyAddr, PS4GBE_MII_ANAR, &Anar, PollBudget) &&
            Ps4GbePhyRead(Adapter, Adapter->PhyAddr, PS4GBE_MII_LPA, &Lpa, PollBudget) &&
            Ps4GbePhyRead(Adapter, Adapter->PhyAddr, PS4GBE_MII_CTRL1000, &Ctrl1000, PollBudget) &&
            Ps4GbePhyRead(Adapter, Adapter->PhyAddr, PS4GBE_MII_STAT1000, &Stat1000, PollBudget))
        {
            USHORT Common = Anar & Lpa;
            if ((Ctrl1000 & PS4GBE_CTRL1000_1000F) && (Stat1000 & PS4GBE_STAT1000_1000F))
            {
                Speed = 1000000000ULL;
                DuplexState = MediaDuplexStateFull;
            }
            else if ((Ctrl1000 & PS4GBE_CTRL1000_1000H) && (Stat1000 & PS4GBE_STAT1000_1000H))
            {
                Speed = 1000000000ULL;
                DuplexState = MediaDuplexStateHalf;
            }
            else if (Common & PS4GBE_ANAR_100F)
            {
                Speed = 100000000ULL;
                DuplexState = MediaDuplexStateFull;
            }
            else if (Common & PS4GBE_ANAR_100H)
            {
                Speed = 100000000ULL;
                DuplexState = MediaDuplexStateHalf;
            }
            else if (Common & PS4GBE_ANAR_10F)
            {
                Speed = 10000000ULL;
                DuplexState = MediaDuplexStateFull;
            }
            else if (Common & PS4GBE_ANAR_10H)
            {
                Speed = 10000000ULL;
                DuplexState = MediaDuplexStateHalf;
            }
        }
    }
    else
    {
        ConnectState = MediaConnectStateDisconnected;
        DuplexState = MediaDuplexStateUnknown;
        Speed = NDIS_LINK_SPEED_UNKNOWN;
    }

    if (ConnectState == Adapter->MediaConnectState &&
        DuplexState == Adapter->MediaDuplexState &&
        Speed == Adapter->LinkSpeed)
    {
        return;
    }

    Adapter->MediaConnectState = ConnectState;
    Adapter->MediaDuplexState = DuplexState;
    Adapter->LinkSpeed = Speed;

    if (ConnectState == MediaConnectStateConnected)
    {
        DbgPrint("ps4gbe: link UP %lu Mbps %s (mac04=0x%08lx bmsr=0x%04x)\n",
                 (ULONG)(Speed / 1000000ULL),
                 (DuplexState == MediaDuplexStateHalf) ? "half" : "full",
                 MacStatus, Bmsr);
    }
    else
    {
        DbgPrint("ps4gbe: link DOWN (mac04=0x%08lx bmsr=0x%04x)\n", MacStatus, Bmsr);
    }

    if (Indicate)
        Ps4GbeIndicateLinkState(Adapter);
}

/* ============================================================================
 *  32-bit DMA ring and bounce-buffer allocation
 * ============================================================================ */

static PVOID
Ps4GbeAllocLowContiguous(
    _In_ SIZE_T Length,
    _Out_ PPHYSICAL_ADDRESS PhysicalOut)
{
    PHYSICAL_ADDRESS Low;
    PHYSICAL_ADDRESS High;
    PHYSICAL_ADDRESS Boundary;
    PVOID Va;
    PHYSICAL_ADDRESS Phys;

    Low.QuadPart = 0;
    High.QuadPart = (LONGLONG)PS4GBE_DMA_LIMIT;
    Boundary.QuadPart = 0;

    Va = MmAllocateContiguousMemorySpecifyCache(Length, Low, High, Boundary, MmCached);
    if (!Va)
    {
        PhysicalOut->QuadPart = 0;
        return NULL;
    }

    Phys = MmGetPhysicalAddress(Va);
    if ((ULONG64)Phys.QuadPart + Length > PS4GBE_DMA_LIMIT + 1ULL)
    {
        MmFreeContiguousMemorySpecifyCache(Va, Length, MmCached);
        PhysicalOut->QuadPart = 0;
        return NULL;
    }

    *PhysicalOut = Phys;
    return Va;
}

static NDIS_STATUS
Ps4GbeAllocAlignedRing(
    _Out_ PVOID *RawOut,
    _Out_ PPS4GBE_DESC *RingOut,
    _Out_ PPHYSICAL_ADDRESS PhysicalOut)
{
    PHYSICAL_ADDRESS RawPhys;
    PVOID Raw;
    ULONG64 Misalign;
    SIZE_T Offset;

    *RawOut = NULL;
    *RingOut = NULL;
    PhysicalOut->QuadPart = 0;

    Raw = Ps4GbeAllocLowContiguous(PS4GBE_RING_ALLOC_BYTES, &RawPhys);
    if (!Raw)
        return NDIS_STATUS_RESOURCES;

    Misalign = (ULONG64)RawPhys.QuadPart & (PS4GBE_RING_ALIGN - 1);
    Offset = Misalign ? (SIZE_T)(PS4GBE_RING_ALIGN - Misalign) : 0;
    if (Offset + PS4GBE_RING_BYTES > PS4GBE_RING_ALLOC_BYTES)
    {
        MmFreeContiguousMemorySpecifyCache(Raw, PS4GBE_RING_ALLOC_BYTES, MmCached);
        return NDIS_STATUS_RESOURCES;
    }

    RtlZeroMemory(Raw, PS4GBE_RING_ALLOC_BYTES);
    *RawOut = Raw;
    *RingOut = (PPS4GBE_DESC)((PUCHAR)Raw + Offset);
    PhysicalOut->QuadPart = RawPhys.QuadPart + (LONGLONG)Offset;
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS
Ps4GbeAllocBufferPool(
    _Out_writes_(PS4GBE_BUF_PAGE_COUNT) PVOID *Pages,
    _Out_writes_(PS4GBE_RING_SIZE) PVOID BuffersBase,
    _In_ SIZE_T EntryStride)
{
    ULONG Page;

    for (Page = 0; Page < PS4GBE_BUF_PAGE_COUNT; Page++)
    {
        PHYSICAL_ADDRESS PagePhys;
        ULONG Part;

        Pages[Page] = Ps4GbeAllocLowContiguous(PAGE_SIZE, &PagePhys);
        if (!Pages[Page])
            return NDIS_STATUS_RESOURCES;

        RtlZeroMemory(Pages[Page], PAGE_SIZE);
        for (Part = 0; Part < PS4GBE_BUFS_PER_PAGE; Part++)
        {
            ULONG Index = Page * PS4GBE_BUFS_PER_PAGE + Part;
            PPS4GBE_BUFFER Buf = (PPS4GBE_BUFFER)((PUCHAR)BuffersBase + Index * EntryStride);

            Buf->VirtualAddress = (PUCHAR)Pages[Page] + Part * PS4GBE_BUF_SIZE;
            Buf->PhysicalAddress.QuadPart = PagePhys.QuadPart + (LONGLONG)(Part * PS4GBE_BUF_SIZE);
        }
    }

    return NDIS_STATUS_SUCCESS;
}

static VOID
Ps4GbeInitTxRing(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    ULONG i;

    /* Initialize TX descriptors to CPU-owned idle state with sentinel. */
    for (i = 0; i < PS4GBE_RING_SIZE; i++)
    {
        PPS4GBE_DESC Desc = &Adapter->TxRing[i];
        ULONG Eor = (i == PS4GBE_RING_MASK) ? PS4GBE_DESC_EOR : 0;

        Desc->Word1 = (ULONG)Adapter->TxBuffers[i].PhysicalAddress.QuadPart;
        Desc->Word2 = PS4GBE_TX_SENTINEL;
        Desc->Word3 = 0;
        Desc->Word0 = PS4GBE_DESC_COWN | Eor;
    }

    Adapter->TxHead = 0;
    Adapter->TxTail = 0;
    Adapter->TxInFlight = 0;
}

static NDIS_STATUS
Ps4GbeAllocateDatapath(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    NET_BUFFER_LIST_POOL_PARAMETERS PoolParams;
    NDIS_STATUS Status;
    ULONG i;

    Status = Ps4GbeAllocAlignedRing(&Adapter->TxRingRaw, &Adapter->TxRing, &Adapter->TxRingPhysical);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Status = Ps4GbeAllocAlignedRing(&Adapter->RxRingRaw, &Adapter->RxRing, &Adapter->RxRingPhysical);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Status = Ps4GbeAllocBufferPool(Adapter->TxPages, Adapter->TxBuffers, sizeof(PS4GBE_BUFFER));
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    Status = Ps4GbeAllocBufferPool(Adapter->RxPages, &Adapter->RxSlots[0].Buffer, sizeof(PS4GBE_RX_SLOT));
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    RtlZeroMemory(&PoolParams, sizeof(PoolParams));
    PoolParams.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    PoolParams.Header.Revision = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    PoolParams.Header.Size = sizeof(PoolParams);
    PoolParams.ProtocolId = NDIS_PROTOCOL_ID_DEFAULT;
    PoolParams.fAllocateNetBuffer = TRUE;
    PoolParams.PoolTag = PS4GBE_TAG;

    Adapter->RxNblPool = NdisAllocateNetBufferListPool(Adapter->MiniportHandle, &PoolParams);
    if (!Adapter->RxNblPool)
        return NDIS_STATUS_RESOURCES;

    for (i = 0; i < PS4GBE_RING_SIZE; i++)
    {
        PPS4GBE_RX_SLOT Slot = &Adapter->RxSlots[i];

        Slot->Mdl = IoAllocateMdl(Slot->Buffer.VirtualAddress, PS4GBE_BUF_SIZE, FALSE, FALSE, NULL);
        if (!Slot->Mdl)
            return NDIS_STATUS_RESOURCES;
        MmBuildMdlForNonPagedPool(Slot->Mdl);

        Slot->NetBufferList = NdisAllocateNetBufferAndNetBufferList(Adapter->RxNblPool, 0, 0, Slot->Mdl, 0, 0);
        if (!Slot->NetBufferList)
            return NDIS_STATUS_RESOURCES;
    }

    Ps4GbeInitTxRing(Adapter);

    /* Arm all RX descriptors as hardware-owned (COWN = 0). */
    for (i = 0; i < PS4GBE_RING_SIZE; i++)
    {
        PPS4GBE_DESC Desc = &Adapter->RxRing[i];
        ULONG Eor = (i == PS4GBE_RING_MASK) ? PS4GBE_DESC_EOR : 0;

        Desc->Word1 = (ULONG)Adapter->RxSlots[i].Buffer.PhysicalAddress.QuadPart;
        Desc->Word2 = 0;
        Desc->Word3 = 0;
        KeMemoryBarrier();
        Desc->Word0 = PS4GBE_BUF_SIZE | Eor;
    }

    Adapter->RxIndex = 0;

    DbgPrint("ps4gbe: rings tx=0x%08lx rx=0x%08lx txbuf0=0x%08lx rxbuf0=0x%08lx\n",
             (ULONG)Adapter->TxRingPhysical.QuadPart,
             (ULONG)Adapter->RxRingPhysical.QuadPart,
             (ULONG)Adapter->TxBuffers[0].PhysicalAddress.QuadPart,
             (ULONG)Adapter->RxSlots[0].Buffer.PhysicalAddress.QuadPart);

    return NDIS_STATUS_SUCCESS;
}

static VOID
Ps4GbeFreeDatapath(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    ULONG i;

    for (i = 0; i < PS4GBE_RING_SIZE; i++)
    {
        if (Adapter->RxSlots[i].NetBufferList)
        {
            NdisFreeNetBufferList(Adapter->RxSlots[i].NetBufferList);
            Adapter->RxSlots[i].NetBufferList = NULL;
        }
        if (Adapter->RxSlots[i].Mdl)
        {
            IoFreeMdl(Adapter->RxSlots[i].Mdl);
            Adapter->RxSlots[i].Mdl = NULL;
        }
    }

    if (Adapter->RxNblPool)
    {
        NdisFreeNetBufferListPool(Adapter->RxNblPool);
        Adapter->RxNblPool = NULL;
    }

    for (i = 0; i < PS4GBE_BUF_PAGE_COUNT; i++)
    {
        if (Adapter->TxPages[i])
        {
            MmFreeContiguousMemorySpecifyCache(Adapter->TxPages[i], PAGE_SIZE, MmCached);
            Adapter->TxPages[i] = NULL;
        }
        if (Adapter->RxPages[i])
        {
            MmFreeContiguousMemorySpecifyCache(Adapter->RxPages[i], PAGE_SIZE, MmCached);
            Adapter->RxPages[i] = NULL;
        }
    }

    if (Adapter->RxRingRaw)
    {
        MmFreeContiguousMemorySpecifyCache(Adapter->RxRingRaw, PS4GBE_RING_ALLOC_BYTES, MmCached);
        Adapter->RxRingRaw = NULL;
        Adapter->RxRing = NULL;
    }

    if (Adapter->TxRingRaw)
    {
        MmFreeContiguousMemorySpecifyCache(Adapter->TxRingRaw, PS4GBE_RING_ALLOC_BYTES, MmCached);
        Adapter->TxRingRaw = NULL;
        Adapter->TxRing = NULL;
    }
}

/* ============================================================================
 *  Polled TX reclaim and RX indication
 * ============================================================================ */

static VOID
Ps4GbeReclaimTxLocked(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    while (Adapter->TxInFlight > 0)
    {
        ULONG Slot = Adapter->TxTail;
        PPS4GBE_DESC Desc = &Adapter->TxRing[Slot];
        ULONG Word0 = *(volatile ULONG *)&Desc->Word0;
        ULONG Word2;

        if (!(Word0 & PS4GBE_DESC_COWN))
            break;

        KeMemoryBarrier();
        Word2 = *(volatile ULONG *)&Desc->Word2;
        if (Word2 > PS4GBE_TX_DONE_MAX)
            break;

        Desc->Word2 = PS4GBE_TX_SENTINEL;
        Desc->Word3 = 0;
        Desc->Word0 = PS4GBE_DESC_COWN | ((Slot == PS4GBE_RING_MASK) ? PS4GBE_DESC_EOR : 0);

        Adapter->TxTail = (Slot + 1) & PS4GBE_RING_MASK;
        Adapter->TxInFlight--;
        Adapter->TxReclaimed++;
    }
}

static VOID
Ps4GbeKickTxLocked(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    KeMemoryBarrier();
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_TX_DMA_CTRL,
                   Ps4GbeReadReg(Adapter, PS4GBE_REG_TX_DMA_CTRL) | PS4GBE_DMA_RESUME);
    (VOID)Ps4GbeReadReg(Adapter, PS4GBE_REG_TX_DMA_CTRL);
}

/*
 * Runs on every link poll. The kick on submission is the only one a frame gets,
 * so repeat it when the ring holds frames but completed none since the last poll.
 */
static VOID
Ps4GbeCheckTxStallLocked(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    if (Adapter->TxInFlight == 0 ||
        Adapter->TxReclaimed != Adapter->TxStallMark ||
        Adapter->MediaConnectState != MediaConnectStateConnected)
    {
        Adapter->TxStallMark = Adapter->TxReclaimed;
        Adapter->TxStallTicks = 0;
        Adapter->TxWedged = FALSE;
        return;
    }

    Adapter->TxStallTicks++;
    if (Adapter->Running && !Adapter->Halting)
        Ps4GbeKickTxLocked(Adapter);
}

/*
 * Restarts a transmitter that ignored repeated kicks, with the same stop and
 * programming sequence as initialization. The frames in the ring are lost.
 */
static VOID
Ps4GbeRecoverTx(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    NdisAcquireSpinLock(&Adapter->TxLock);

    if (Adapter->Running && !Adapter->Halting &&
        Adapter->TxStallTicks >= PS4GBE_TX_STALL_TICKS)
    {
        DbgPrint("ps4gbe: TX stalled, inflight=%lu tail=%lu ctrl=0x%08lx dptr=0x%08lx\n",
                 Adapter->TxInFlight, Adapter->TxTail,
                 Ps4GbeReadReg(Adapter, PS4GBE_REG_TX_DMA_CTRL),
                 Ps4GbeReadReg(Adapter, PS4GBE_REG_TX_DPTR));

        Adapter->TxStallTicks = 0;

        /* The descriptors may only be rewritten once the engine let go of them. */
        if (Ps4GbeStopDma(Adapter, PS4GBE_REG_TX_DMA_CTRL, "TX", 5))
        {
            Adapter->TxErrors += Adapter->TxInFlight;
            Ps4GbeInitTxRing(Adapter);
            KeMemoryBarrier();
            Ps4GbeWriteReg(Adapter, PS4GBE_REG_TX_BASE, (ULONG)Adapter->TxRingPhysical.QuadPart);
            Ps4GbeWriteReg(Adapter, PS4GBE_REG_TX_DPTR, (ULONG)Adapter->TxRingPhysical.QuadPart);
            Adapter->TxWedged = FALSE;
        }
        else
        {
            /* Fail waiting sends, or a drain by NDIS could wait for them forever. */
            Adapter->TxWedged = TRUE;
        }

        /* If the stop timed out, keep the ring; the link poll goes on kicking it. */
        Ps4GbeWriteReg(Adapter, PS4GBE_REG_TX_DMA_CTRL,
                       (Ps4GbeReadReg(Adapter, PS4GBE_REG_TX_DMA_CTRL) & ~PS4GBE_DMA_STOP) |
                       PS4GBE_DMA_ENABLE);
    }

    NdisReleaseSpinLock(&Adapter->TxLock);
}

static PNET_BUFFER_LIST
Ps4GbeSubmitPendingLocked(
    _In_ PPS4GBE_ADAPTER Adapter);

static BOOLEAN
Ps4GbeFilterAcceptsFrame(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_reads_bytes_(ETH_LENGTH_OF_ADDRESS) const UCHAR *DstMac,
    _Out_ PBOOLEAN IsBroadcast,
    _Out_ PBOOLEAN IsMulticast)
{
    ULONG Filter = Adapter->PacketFilter;
    BOOLEAN Bcast;
    BOOLEAN Mcast;

    Bcast = (DstMac[0] == 0xFF && DstMac[1] == 0xFF && DstMac[2] == 0xFF &&
             DstMac[3] == 0xFF && DstMac[4] == 0xFF && DstMac[5] == 0xFF);
    Mcast = !Bcast && ((DstMac[0] & 0x01) != 0);

    *IsBroadcast = Bcast;
    *IsMulticast = Mcast;

    if (Filter == 0)
        return FALSE;
    if (Filter & NDIS_PACKET_TYPE_PROMISCUOUS)
        return TRUE;
    if (Bcast)
        return (Filter & NDIS_PACKET_TYPE_BROADCAST) != 0;
    if (Mcast)
    {
        if (Filter & NDIS_PACKET_TYPE_ALL_MULTICAST)
            return TRUE;
        if (Filter & NDIS_PACKET_TYPE_MULTICAST)
        {
            ULONG i;
            for (i = 0; i < Adapter->MulticastCount; i++)
            {
                if (RtlEqualMemory(DstMac,
                                   Adapter->MulticastList + (i * ETH_LENGTH_OF_ADDRESS),
                                   ETH_LENGTH_OF_ADDRESS))
                {
                    return TRUE;
                }
            }
        }
        return FALSE;
    }

    if (!(Filter & NDIS_PACKET_TYPE_DIRECTED))
        return FALSE;

    return RtlEqualMemory(DstMac, Adapter->CurrentMacAddress, ETH_LENGTH_OF_ADDRESS) != FALSE;
}

/* Takes one batch off the ring, indicates it and rearms its descriptors.
 * Returns the number of descriptors processed. */
static ULONG
Ps4GbePollRx(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ BOOLEAN Indicate,
    _In_ BOOLEAN PeriodicKick)
{
    ULONG ConsumedSlots[PS4GBE_RX_BATCH];
    ULONG Consumed = 0;
    PNET_BUFFER_LIST Head = NULL;
    PNET_BUFFER_LIST Tail = NULL;
    ULONG Indicated = 0;
    ULONG k;

    NdisAcquireSpinLock(&Adapter->RxLock);

    while (Consumed < PS4GBE_RX_BATCH)
    {
        ULONG SlotIdx = Adapter->RxIndex;
        PPS4GBE_DESC Desc = &Adapter->RxRing[SlotIdx];
        ULONG Word0 = *(volatile ULONG *)&Desc->Word0;
        ULONG Length;
        PPS4GBE_RX_SLOT Slot;
        PUCHAR Data;
        BOOLEAN IsBcast = FALSE;
        BOOLEAN IsMcast = FALSE;
        PNET_BUFFER Nb;

        if (!(Word0 & PS4GBE_DESC_COWN))
            break;

        KeMemoryBarrier();
        ConsumedSlots[Consumed++] = SlotIdx;
        Adapter->RxIndex = (SlotIdx + 1) & PS4GBE_RING_MASK;

        if (!Indicate || !Adapter->Running || Adapter->PacketFilter == 0)
            continue;

        Length = Word0 & PS4GBE_RX_LEN_MASK;
        if ((Word0 & (PS4GBE_DESC_FS | PS4GBE_DESC_LS)) != (PS4GBE_DESC_FS | PS4GBE_DESC_LS) ||
            (Word0 & (PS4GBE_RX_CRC_ERR | PS4GBE_RX_OVERSIZE | PS4GBE_RX_VLAN_TAG)) != 0 ||
            Length < PS4GBE_ETH_HEADER_SIZE || Length > PS4GBE_BUF_SIZE)
        {
            Adapter->RxErrors++;
            if (Adapter->ErrLogCount < 16)
            {
                Adapter->ErrLogCount++;
                DbgPrint("ps4gbe: rx err slot=%lu w0=0x%08lx len=%lu\n", SlotIdx, Word0, Length);
            }
            continue;
        }

        Slot = &Adapter->RxSlots[SlotIdx];
        Data = Slot->Buffer.VirtualAddress;

        if (!Ps4GbeFilterAcceptsFrame(Adapter, Data, &IsBcast, &IsMcast))
            continue;

        Nb = NET_BUFFER_LIST_FIRST_NB(Slot->NetBufferList);
        NET_BUFFER_CURRENT_MDL(Nb) = Slot->Mdl;
        NET_BUFFER_CURRENT_MDL_OFFSET(Nb) = 0;
        NET_BUFFER_DATA_OFFSET(Nb) = 0;
        NET_BUFFER_DATA_LENGTH(Nb) = Length;
        NET_BUFFER_LIST_STATUS(Slot->NetBufferList) = NDIS_STATUS_SUCCESS;
        NET_BUFFER_LIST_NEXT_NBL(Slot->NetBufferList) = NULL;
        Slot->NetBufferList->SourceHandle = Adapter->MiniportHandle;

        if (Tail)
            NET_BUFFER_LIST_NEXT_NBL(Tail) = Slot->NetBufferList;
        else
            Head = Slot->NetBufferList;
        Tail = Slot->NetBufferList;
        Indicated++;

        Adapter->RxPackets++;
        Adapter->RxBytes += Length;
        if (IsBcast)
            Adapter->RxBcastPackets++;
        else if (IsMcast)
            Adapter->RxMcastPackets++;
        else
            Adapter->RxUcastPackets++;

        if (Adapter->RxLogCount < 8)
        {
            USHORT EtherType = (USHORT)(((USHORT)Data[12] << 8) | Data[13]);
            Adapter->RxLogCount++;
            DbgPrint("ps4gbe: rx #%lu len=%lu type=0x%04x dst=%02x:%02x:%02x:%02x:%02x:%02x\n",
                     Adapter->RxLogCount, Length, EtherType,
                     Data[0], Data[1], Data[2], Data[3], Data[4], Data[5]);
        }
    }

    NdisReleaseSpinLock(&Adapter->RxLock);

    if (Head)
    {
        ULONG Flags = NDIS_RECEIVE_FLAGS_RESOURCES;
        if (KeGetCurrentIrql() == DISPATCH_LEVEL)
            Flags |= NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL;

        /* NDIS_RECEIVE_FLAGS_RESOURCES retains NBL/buffer ownership synchronously. */
        NdisMIndicateReceiveNetBufferLists(Adapter->MiniportHandle,
                                           Head,
                                           NDIS_DEFAULT_PORT_NUMBER,
                                           Indicated,
                                           Flags);
    }

    if (Consumed > 0 || PeriodicKick)
    {
        NdisAcquireSpinLock(&Adapter->RxLock);

        for (k = 0; k < Consumed; k++)
        {
            ULONG SlotIdx = ConsumedSlots[k];
            PPS4GBE_DESC Desc = &Adapter->RxRing[SlotIdx];
            ULONG Eor = (SlotIdx == PS4GBE_RING_MASK) ? PS4GBE_DESC_EOR : 0;

            Desc->Word0 = PS4GBE_DESC_COWN | PS4GBE_BUF_SIZE;
            Desc->Word1 = (ULONG)Adapter->RxSlots[SlotIdx].Buffer.PhysicalAddress.QuadPart;
            Desc->Word2 = 0;
            Desc->Word3 = 0;
            KeMemoryBarrier();
            Desc->Word0 = PS4GBE_BUF_SIZE | Eor;
        }

        if (Adapter->Running && !Adapter->Halting)
        {
            KeMemoryBarrier();
            Ps4GbeWriteReg(Adapter, PS4GBE_REG_RX_DMA_CTRL,
                           Ps4GbeReadReg(Adapter, PS4GBE_REG_RX_DMA_CTRL) | PS4GBE_DMA_RESUME);
            (VOID)Ps4GbeReadReg(Adapter, PS4GBE_REG_RX_DMA_CTRL);
        }

        NdisReleaseSpinLock(&Adapter->RxLock);
    }

    return Consumed;
}

/*
 * A timer expires on a clock tick, and the default tick is up to 15.6 ms. A full
 * ring holds only about 3 ms of traffic at 1 Gbps, so ask for a 1 ms tick while
 * the link is up and give it back when the link goes down.
 */
static VOID
Ps4GbeRaiseClock(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ BOOLEAN Raise)
{
    if (Adapter->ClockRaised == Raise)
        return;

    Adapter->ClockRaised = Raise;
    ExSetTimerResolution(Raise ? PS4GBE_CLOCK_RESOLUTION : 0, Raise);
}

static VOID
Ps4GbeUpdatePollTimerPeriod(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    ULONG TargetPeriodMs;
    LARGE_INTEGER DueTime;

    if (!Adapter->PollTimer || !Adapter->Running || Adapter->Halting)
        return;

    TargetPeriodMs = (Adapter->MediaConnectState == MediaConnectStateConnected)
                     ? PS4GBE_POLL_PERIOD_MS
                     : PS4GBE_POLL_IDLE_PERIOD_MS;

    if (Adapter->CurrentPollPeriodMs == TargetPeriodMs)
        return;

    Ps4GbeRaiseClock(Adapter, TargetPeriodMs == PS4GBE_POLL_PERIOD_MS);
    Adapter->CurrentPollPeriodMs = TargetPeriodMs;
    DueTime.QuadPart = -(LONGLONG)TargetPeriodMs * 10000LL;
    NdisSetTimerObject(Adapter->PollTimer, DueTime, TargetPeriodMs, Adapter);
}

static VOID NTAPI
Ps4GbeLinkWorkRoutine(
    _In_opt_ PVOID WorkItemContext,
    _In_ NDIS_HANDLE NdisIoWorkItemHandle)
{
    PPS4GBE_ADAPTER Adapter = (PPS4GBE_ADAPTER)WorkItemContext;

    UNREFERENCED_PARAMETER(NdisIoWorkItemHandle);

    if (Adapter && Adapter->Running && !Adapter->Halting)
    {
        Ps4GbeUpdateLink(Adapter, TRUE);
        Ps4GbeRecoverTx(Adapter);
        Ps4GbeUpdatePollTimerPeriod(Adapter);
    }

    if (Adapter)
    {
        /* Both under the lock: a poll that queued the item again in between
         * would have its cleared event set by this older instance. */
        NdisAcquireSpinLock(&Adapter->LinkWorkLock);
        Adapter->LinkWorkPending = FALSE;
        KeSetEvent(&Adapter->LinkWorkIdleEvent, IO_NO_INCREMENT, FALSE);
        NdisReleaseSpinLock(&Adapter->LinkWorkLock);
    }
}

static VOID NTAPI
Ps4GbePollTimerCallback(
    _In_ PVOID SystemSpecific1,
    _In_ PVOID FunctionContext,
    _In_ PVOID SystemSpecific2,
    _In_ PVOID SystemSpecific3)
{
    PPS4GBE_ADAPTER Adapter = (PPS4GBE_ADAPTER)FunctionContext;

    UNREFERENCED_PARAMETER(SystemSpecific1);
    UNREFERENCED_PARAMETER(SystemSpecific2);
    UNREFERENCED_PARAMETER(SystemSpecific3);

    if (!Adapter || !Adapter->Running || Adapter->Halting)
        return;

    if (InterlockedCompareExchange(&Adapter->PollActive, 1, 0) != 0)
        return;

    if (Adapter->Running && !Adapter->Halting)
    {
        ULONG64 Now = KeQueryInterruptTime();
        BOOLEAN LinkTick;
        BOOLEAN Active;
        PNET_BUFFER_LIST Completed = NULL;
        ULONG Batch;

        /* Measured in time, not polls: the timer runs no faster than the system
         * clock tick, which can be many times the requested period. */
        LinkTick = Adapter->CurrentPollPeriodMs >= PS4GBE_POLL_IDLE_PERIOD_MS ||
                   Now - Adapter->LastLinkPoll >= PS4GBE_LINK_POLL_100NS;

        /* While paused, frames are still taken off the ring but not indicated. */
        Active = ExAcquireRundownProtection(&Adapter->DatapathRundown);

        NdisAcquireSpinLock(&Adapter->TxLock);
        Ps4GbeReclaimTxLocked(Adapter);
        if (LinkTick)
            Ps4GbeCheckTxStallLocked(Adapter);
        if (Active)
            Completed = Ps4GbeSubmitPendingLocked(Adapter);
        NdisReleaseSpinLock(&Adapter->TxLock);

        if (Completed)
        {
            NdisMSendNetBufferListsComplete(Adapter->MiniportHandle,
                                            Completed,
                                            NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL);
        }

        for (Batch = 0; Batch < PS4GBE_RX_POLL_BATCHES; Batch++)
        {
            if (Ps4GbePollRx(Adapter, Active, LinkTick && Batch == 0) < PS4GBE_RX_BATCH)
                break;
        }
        if (Active)
            ExReleaseRundownProtection(&Adapter->DatapathRundown);

        if (LinkTick)
        {
            Adapter->LastLinkPoll = Now;
            NdisAcquireSpinLock(&Adapter->LinkWorkLock);
            if (Adapter->LinkWorkItem && !Adapter->Halting && !Adapter->LinkWorkPending)
            {
                Adapter->LinkWorkPending = TRUE;
                KeClearEvent(&Adapter->LinkWorkIdleEvent);
                NdisQueueIoWorkItem(Adapter->LinkWorkItem,
                                    Ps4GbeLinkWorkRoutine,
                                    Adapter);
            }
            NdisReleaseSpinLock(&Adapter->LinkWorkLock);
        }
    }

    InterlockedExchange(&Adapter->PollActive, 0);
}

/* ============================================================================
 *  TX datapath
 * ============================================================================ */

static NDIS_STATUS
Ps4GbeCopyNetBuffer(
    _In_ PNET_BUFFER NetBuffer,
    _Out_writes_bytes_(DestinationLength) PUCHAR Destination,
    _In_ ULONG DestinationLength,
    _Out_ PULONG BytesCopied)
{
    PMDL Mdl = NET_BUFFER_CURRENT_MDL(NetBuffer);
    ULONG Offset = NET_BUFFER_CURRENT_MDL_OFFSET(NetBuffer);
    ULONG Remaining = NET_BUFFER_DATA_LENGTH(NetBuffer);
    ULONG Copied = 0;

    *BytesCopied = 0;
    if (Remaining < PS4GBE_ETH_HEADER_SIZE || Remaining > DestinationLength)
        return NDIS_STATUS_INVALID_LENGTH;

    while (Remaining > 0)
    {
        PUCHAR Source;
        ULONG MdlBytes;
        ULONG Chunk;

        if (!Mdl)
            return NDIS_STATUS_INVALID_PACKET;

        MdlBytes = MmGetMdlByteCount(Mdl);
        if (Offset >= MdlBytes)
        {
            Offset -= MdlBytes;
            Mdl = Mdl->Next;
            continue;
        }

        Source = (PUCHAR)MmGetSystemAddressForMdlSafe(Mdl, NormalPagePriority);
        if (!Source)
            return NDIS_STATUS_RESOURCES;

        Chunk = min(MdlBytes - Offset, Remaining);
        RtlCopyMemory(Destination + Copied, Source + Offset, Chunk);
        Copied += Chunk;
        Remaining -= Chunk;
        Offset = 0;
        Mdl = Mdl->Next;
    }

    *BytesCopied = Copied;
    return NDIS_STATUS_SUCCESS;
}

/* Returns NDIS_STATUS_PENDING, with nothing queued, while the ring lacks space. */
static NDIS_STATUS
Ps4GbeQueueNetBufferListLocked(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST NetBufferList,
    _Inout_ PBOOLEAN QueuedAny)
{
    PNET_BUFFER Nb;
    ULONG NbCount = 0;
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;

    if (Adapter->Paused || Adapter->Halting)
        return NDIS_STATUS_PAUSED;
    if (!Adapter->Running || Adapter->MediaConnectState != MediaConnectStateConnected)
        return NDIS_STATUS_MEDIA_DISCONNECTED;

    for (Nb = NET_BUFFER_LIST_FIRST_NB(NetBufferList); Nb; Nb = NET_BUFFER_NEXT_NB(Nb))
    {
        ULONG Len = NET_BUFFER_DATA_LENGTH(Nb);
        if (Len < PS4GBE_ETH_HEADER_SIZE || Len > PS4GBE_MAX_FRAME_SIZE)
            return NDIS_STATUS_INVALID_LENGTH;
        NbCount++;
    }

    if (NbCount == 0)
        return NDIS_STATUS_INVALID_PACKET;

    if (NbCount > PS4GBE_RING_SIZE)
        return NDIS_STATUS_RESOURCES;

    if (PS4GBE_RING_SIZE - Adapter->TxInFlight < NbCount)
    {
        Ps4GbeReclaimTxLocked(Adapter);
        if (PS4GBE_RING_SIZE - Adapter->TxInFlight < NbCount)
            return Adapter->TxWedged ? NDIS_STATUS_RESOURCES : NDIS_STATUS_PENDING;
    }

    for (Nb = NET_BUFFER_LIST_FIRST_NB(NetBufferList); Nb; Nb = NET_BUFFER_NEXT_NB(Nb))
    {
        ULONG SlotIdx = Adapter->TxHead;
        PPS4GBE_BUFFER Buf = &Adapter->TxBuffers[SlotIdx];
        PPS4GBE_DESC Desc = &Adapter->TxRing[SlotIdx];
        ULONG Eor = (SlotIdx == PS4GBE_RING_MASK) ? PS4GBE_DESC_EOR : 0;
        ULONG FrameLen = 0;
        ULONG PaddedLen;
        ULONG Flags;

        Status = Ps4GbeCopyNetBuffer(Nb, Buf->VirtualAddress, PS4GBE_MAX_FRAME_SIZE, &FrameLen);
        if (Status != NDIS_STATUS_SUCCESS)
            break;

        PaddedLen = FrameLen;
        if (PaddedLen < PS4GBE_ETH_MIN_FRAME)
        {
            RtlZeroMemory(Buf->VirtualAddress + PaddedLen, PS4GBE_ETH_MIN_FRAME - PaddedLen);
            PaddedLen = PS4GBE_ETH_MIN_FRAME;
        }

        Flags = Eor | PS4GBE_DESC_FS | PS4GBE_DESC_LS | PaddedLen;

        /* Stage metadata with COWN still set, then release ownership to DMA last. */
        Desc->Word0 = PS4GBE_DESC_COWN | Flags;
        Desc->Word1 = (ULONG)Buf->PhysicalAddress.QuadPart;
        Desc->Word2 = 0;
        Desc->Word3 = 0;
        KeMemoryBarrier();
        Desc->Word0 = Flags;

        Adapter->TxHead = (SlotIdx + 1) & PS4GBE_RING_MASK;
        Adapter->TxInFlight++;
        Adapter->TxPackets++;
        Adapter->TxBytes += FrameLen;
        if (Buf->VirtualAddress[0] == 0xFF && Buf->VirtualAddress[1] == 0xFF &&
            Buf->VirtualAddress[2] == 0xFF && Buf->VirtualAddress[3] == 0xFF &&
            Buf->VirtualAddress[4] == 0xFF && Buf->VirtualAddress[5] == 0xFF)
        {
            Adapter->TxBcastPackets++;
        }
        else if (Buf->VirtualAddress[0] & 0x01)
        {
            Adapter->TxMcastPackets++;
        }
        else
        {
            Adapter->TxUcastPackets++;
        }

        if (Adapter->TxLogCount < 8)
        {
            USHORT EtherType = (USHORT)(((USHORT)Buf->VirtualAddress[12] << 8) | Buf->VirtualAddress[13]);
            Adapter->TxLogCount++;
            DbgPrint("ps4gbe: tx #%lu len=%lu (pad=%lu) type=0x%04x slot=%lu\n",
                     Adapter->TxLogCount, FrameLen, PaddedLen, EtherType, SlotIdx);
        }

        *QueuedAny = TRUE;
    }

    return Status;
}

/*
 * Moves waiting NBLs to the ring in order until it is full, then kicks DMA once.
 * Returns the finished NBLs; the caller completes them after dropping the lock.
 */
static PNET_BUFFER_LIST
Ps4GbeSubmitPendingLocked(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    PNET_BUFFER_LIST Head = NULL;
    PNET_BUFFER_LIST Tail = NULL;
    BOOLEAN QueuedAny = FALSE;

    while (Adapter->TxPendingHead)
    {
        PNET_BUFFER_LIST Nbl = Adapter->TxPendingHead;
        NDIS_STATUS Status = Ps4GbeQueueNetBufferListLocked(Adapter, Nbl, &QueuedAny);

        if (Status == NDIS_STATUS_PENDING)
            break;

        Adapter->TxPendingHead = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        if (!Adapter->TxPendingHead)
            Adapter->TxPendingTail = NULL;
        Adapter->TxPendingCount--;

        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
        NET_BUFFER_LIST_STATUS(Nbl) = Status;
        if (Status != NDIS_STATUS_SUCCESS)
            Adapter->TxErrors++;

        if (Tail)
            NET_BUFFER_LIST_NEXT_NBL(Tail) = Nbl;
        else
            Head = Nbl;
        Tail = Nbl;
    }

    if (QueuedAny && Adapter->Running && !Adapter->Halting)
        Ps4GbeKickTxLocked(Adapter);

    return Head;
}

/* ============================================================================
 *  Hardware bring-up, teardown, and NDIS attributes
 * ============================================================================ */

static NDIS_STATUS
Ps4GbeSetRegistrationAttributes(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES Attrs;

    RtlZeroMemory(&Attrs, sizeof(Attrs));
    Attrs.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    Attrs.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Attrs.Header.Size = sizeof(Attrs);
    Attrs.MiniportAdapterContext = Adapter;
    Attrs.AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_HARDWARE_DEVICE |
                           NDIS_MINIPORT_ATTRIBUTES_BUS_MASTER;
    Attrs.CheckForHangTimeInSeconds = 4;
    Attrs.InterfaceType = NdisInterfacePci;

    return NdisMSetMiniportAttributes(Adapter->MiniportHandle,
                                      (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Attrs);
}

static NDIS_STATUS
Ps4GbeSetGeneralAttributes(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES Attrs;

    RtlZeroMemory(&Attrs, sizeof(Attrs));
    Attrs.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES;
    Attrs.Header.Revision = NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_1;
    Attrs.Header.Size = NDIS_SIZEOF_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_1;
    Attrs.MediaType = NdisMedium802_3;
    Attrs.PhysicalMediumType = NdisPhysicalMedium802_3;
    Attrs.MtuSize = PS4GBE_MTU;
    Attrs.MaxXmitLinkSpeed = 1000000000ULL;
    Attrs.MaxRcvLinkSpeed = 1000000000ULL;
    Attrs.XmitLinkSpeed = Adapter->LinkSpeed;
    Attrs.RcvLinkSpeed = Adapter->LinkSpeed;
    Attrs.MediaConnectState = Adapter->MediaConnectState;
    Attrs.MediaDuplexState = Adapter->MediaDuplexState;
    Attrs.LookaheadSize = Adapter->Lookahead;
    Attrs.MacOptions = PS4GBE_MAC_OPTIONS;
    Attrs.SupportedPacketFilters = PS4GBE_SUPPORTED_FILTERS;
    Attrs.MaxMulticastListSize = PS4GBE_MAX_MULTICAST;
    Attrs.MacAddressLength = ETH_LENGTH_OF_ADDRESS;
    RtlCopyMemory(Attrs.PermanentMacAddress, Adapter->PermanentMacAddress, ETH_LENGTH_OF_ADDRESS);
    RtlCopyMemory(Attrs.CurrentMacAddress, Adapter->CurrentMacAddress, ETH_LENGTH_OF_ADDRESS);
    Attrs.AccessType = NET_IF_ACCESS_BROADCAST;
    Attrs.DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    Attrs.ConnectionType = NET_IF_CONNECTION_DEDICATED;
    Attrs.IfType = IF_TYPE_ETHERNET_CSMACD;
    Attrs.IfConnectorPresent = TRUE;
    Attrs.SupportedPauseFunctions = NdisPauseFunctionsUnsupported;
    Attrs.SupportedOidList = (PNDIS_OID)Ps4GbeSupportedOids;
    Attrs.SupportedOidListLength = sizeof(Ps4GbeSupportedOids);
    Attrs.SupportedStatistics = NDIS_STATISTICS_XMIT_OK_SUPPORTED |
                                NDIS_STATISTICS_RCV_OK_SUPPORTED |
                                NDIS_STATISTICS_XMIT_ERROR_SUPPORTED |
                                NDIS_STATISTICS_RCV_ERROR_SUPPORTED |
                                NDIS_STATISTICS_RCV_NO_BUFFER_SUPPORTED |
                                NDIS_STATISTICS_DIRECTED_FRAMES_RCV_SUPPORTED |
                                NDIS_STATISTICS_MULTICAST_FRAMES_RCV_SUPPORTED |
                                NDIS_STATISTICS_BROADCAST_FRAMES_RCV_SUPPORTED |
                                NDIS_STATISTICS_DIRECTED_FRAMES_XMIT_SUPPORTED |
                                NDIS_STATISTICS_MULTICAST_FRAMES_XMIT_SUPPORTED |
                                NDIS_STATISTICS_BROADCAST_FRAMES_XMIT_SUPPORTED;

    return NdisMSetMiniportAttributes(Adapter->MiniportHandle,
                                      (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Attrs);
}

static NDIS_STATUS
Ps4GbeMapBar0(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_opt_ PNDIS_RESOURCE_LIST ResourceList)
{
    ULONG i;
    NDIS_STATUS Status;

    if (ResourceList)
    {
        for (i = 0; i < ResourceList->Count; i++)
        {
            PCM_PARTIAL_RESOURCE_DESCRIPTOR Desc = &ResourceList->PartialDescriptors[i];
            if (Desc->Type != CmResourceTypeMemory)
                continue;
            if (Desc->u.Memory.Length < PS4GBE_MMIO_MIN_LENGTH)
                continue;

            Adapter->RegsPhysical = Desc->u.Memory.Start;
            Adapter->RegsLength = Desc->u.Memory.Length;
            break;
        }
    }

    if (Adapter->RegsPhysical.QuadPart == 0)
    {
        ULONG BarLo = 0;
        ULONG BarHi = 0;

        if (NdisMGetBusData(Adapter->MiniportHandle, PCI_WHICHSPACE_CONFIG, 0x10, &BarLo, sizeof(BarLo)) == sizeof(BarLo) &&
            !(BarLo & 1))
        {
            if (((BarLo >> 1) & 3) != 2 ||
                NdisMGetBusData(Adapter->MiniportHandle, PCI_WHICHSPACE_CONFIG, 0x14, &BarHi, sizeof(BarHi)) == sizeof(BarHi))
            {
                Adapter->RegsPhysical.QuadPart = ((LONGLONG)BarHi << 32) | (LONGLONG)(BarLo & ~0xFUL);
                Adapter->RegsLength = PAGE_SIZE;
            }
        }
    }

    if (Adapter->RegsPhysical.QuadPart == 0 || Adapter->RegsLength < PS4GBE_MMIO_MIN_LENGTH)
    {
        DbgPrint("ps4gbe: no usable BAR0 memory resource\n");
        return NDIS_STATUS_RESOURCES;
    }

    Status = NdisMMapIoSpace((PVOID *)&Adapter->Regs,
                             Adapter->MiniportHandle,
                             Adapter->RegsPhysical,
                             Adapter->RegsLength);
    if (Status != NDIS_STATUS_SUCCESS || !Adapter->Regs)
    {
        DbgPrint("ps4gbe: NdisMMapIoSpace failed (0x%08lx)\n", Status);
        return NDIS_STATUS_RESOURCES;
    }

    DbgPrint("ps4gbe: BAR0 phys=0x%08lx%08lx len=0x%lx va=%p\n",
             (ULONG)(Adapter->RegsPhysical.QuadPart >> 32),
             (ULONG)Adapter->RegsPhysical.QuadPart,
             Adapter->RegsLength,
             Adapter->Regs);
    return NDIS_STATUS_SUCCESS;
}

static VOID
Ps4GbeSetPciCommand(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ USHORT SetMask,
    _In_ USHORT ClearMask)
{
    USHORT Cmd = 0;
    USHORT NewCmd;

    if (NdisMGetBusData(Adapter->MiniportHandle, PCI_WHICHSPACE_CONFIG, 0x04, &Cmd, sizeof(Cmd)) != sizeof(Cmd))
        return;

    NewCmd = (USHORT)((Cmd | SetMask) & ~ClearMask);
    if (NewCmd != Cmd)
        NdisMSetBusData(Adapter->MiniportHandle, PCI_WHICHSPACE_CONFIG, 0x04, &NewCmd, sizeof(NewCmd));
}

static NDIS_STATUS
Ps4GbeInitHardware(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    ULONG Mac14;
    ULONG Mac18;
    ULONG MacStat;
    ULONG MacCfg;
    ULONG ArlCfg;
    ULONG TxCtrl;
    ULONG RxCtrl;
    ULONG IntStat;
    ULONG IntMask;
    NDIS_STATUS Status;

    /* Enable MMIO decode while keeping PCI Bus Master OFF until clean rings are programmed. */
    Ps4GbeSetPciCommand(Adapter, PCI_ENABLE_MEMORY_SPACE, PCI_ENABLE_BUS_MASTER);

    MacStat = Ps4GbeReadReg(Adapter, PS4GBE_REG_MAC_STATUS);
    MacCfg = Ps4GbeReadReg(Adapter, PS4GBE_REG_MAC_CFG);
    ArlCfg = Ps4GbeReadReg(Adapter, PS4GBE_REG_ARL_CFG);
    Mac14 = Ps4GbeReadReg(Adapter, PS4GBE_REG_MAC_HIGH);
    Mac18 = Ps4GbeReadReg(Adapter, PS4GBE_REG_MAC_LOW);
    TxCtrl = Ps4GbeReadReg(Adapter, PS4GBE_REG_TX_DMA_CTRL);
    RxCtrl = Ps4GbeReadReg(Adapter, PS4GBE_REG_RX_DMA_CTRL);
    IntStat = Ps4GbeReadReg(Adapter, PS4GBE_REG_INT_STATUS);
    IntMask = Ps4GbeReadReg(Adapter, PS4GBE_REG_INT_MASK);

    if (MacStat == 0xFFFFFFFFUL && MacCfg == 0xFFFFFFFFUL)
    {
        DbgPrint("ps4gbe: BAR0 reads all-FF, hardware unresponsive\n");
        return NDIS_STATUS_ADAPTER_NOT_FOUND;
    }

    DbgPrint("ps4gbe: init regs stat=0x%08lx cfg=0x%08lx arl=0x%08lx tx=0x%08lx rx=0x%08lx is=0x%08lx im=0x%08lx\n",
             MacStat, MacCfg, ArlCfg, TxCtrl, RxCtrl, IntStat, IntMask);

    Ps4GbeLogGlueGate();

    /* Extract big-endian MAC address inherited from Orbis (0x14 high 16 bits, 0x18 low 32 bits). */
    Adapter->PermanentMacAddress[0] = (UCHAR)((Mac14 >> 8) & 0xFF);
    Adapter->PermanentMacAddress[1] = (UCHAR)(Mac14 & 0xFF);
    Adapter->PermanentMacAddress[2] = (UCHAR)((Mac18 >> 24) & 0xFF);
    Adapter->PermanentMacAddress[3] = (UCHAR)((Mac18 >> 16) & 0xFF);
    Adapter->PermanentMacAddress[4] = (UCHAR)((Mac18 >> 8) & 0xFF);
    Adapter->PermanentMacAddress[5] = (UCHAR)(Mac18 & 0xFF);

    if (!Ps4GbeIsValidMac(Adapter->PermanentMacAddress))
    {
        RtlCopyMemory(Adapter->PermanentMacAddress, Ps4GbeFallbackMac, ETH_LENGTH_OF_ADDRESS);
        Mac14 = ((ULONG)Adapter->PermanentMacAddress[0] << 8) | Adapter->PermanentMacAddress[1];
        Mac18 = ((ULONG)Adapter->PermanentMacAddress[2] << 24) |
                ((ULONG)Adapter->PermanentMacAddress[3] << 16) |
                ((ULONG)Adapter->PermanentMacAddress[4] << 8) |
                Adapter->PermanentMacAddress[5];
        Ps4GbeWriteReg(Adapter, PS4GBE_REG_MAC_HIGH, Mac14);
        Ps4GbeWriteReg(Adapter, PS4GBE_REG_MAC_LOW, Mac18);
        DbgPrint("ps4gbe: invalid inherited MAC, programmed fallback\n");
    }

    RtlCopyMemory(Adapter->CurrentMacAddress, Adapter->PermanentMacAddress, ETH_LENGTH_OF_ADDRESS);
    DbgPrint("ps4gbe: MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
             Adapter->PermanentMacAddress[0], Adapter->PermanentMacAddress[1],
             Adapter->PermanentMacAddress[2], Adapter->PermanentMacAddress[3],
             Adapter->PermanentMacAddress[4], Adapter->PermanentMacAddress[5]);

    /* Mask all MAC interrupts and stop any stale Orbis TX/RX DMA before allocating rings. */
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_INT_MASK, PS4GBE_INT_MASK_ALL);
    Ps4GbeStopDma(Adapter, PS4GBE_REG_TX_DMA_CTRL, "TX", 500);
    Ps4GbeStopDma(Adapter, PS4GBE_REG_RX_DMA_CTRL, "RX", 500);

    /* Probe MT7531 PHY via MDIO and clear MMD30:0147 lock bit if set. */
    Ps4GbeProbeAndUnlockPhy(Adapter);

    /* Allocate 32-bit (< 2 GiB) aligned descriptor rings and bounce buffers. */
    Status = Ps4GbeAllocateDatapath(Adapter);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DbgPrint("ps4gbe: datapath allocation failed (0x%08lx)\n", Status);
        return Status;
    }

    /* Program ring base/pointer registers and standard MAC/ARL configuration. */
    KeMemoryBarrier();
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_TX_BASE, (ULONG)Adapter->TxRingPhysical.QuadPart);
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_TX_DPTR, (ULONG)Adapter->TxRingPhysical.QuadPart);
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_RX_BASE, (ULONG)Adapter->RxRingPhysical.QuadPart);
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_RX_DPTR, (ULONG)Adapter->RxRingPhysical.QuadPart);
    if (MacCfg != PS4GBE_MAC_CFG_DEFAULT)
        Ps4GbeWriteReg(Adapter, PS4GBE_REG_MAC_CFG, PS4GBE_MAC_CFG_DEFAULT);
    if (ArlCfg != PS4GBE_ARL_CFG_DEFAULT)
        Ps4GbeWriteReg(Adapter, PS4GBE_REG_ARL_CFG, PS4GBE_ARL_CFG_DEFAULT);
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_INT_MASK, PS4GBE_INT_MASK_ALL);
    KeMemoryBarrier();

    /* Only now enable PCI Bus Master so DMA uses our clean 32-bit rings. */
    Ps4GbeSetPciCommand(Adapter, PCI_ENABLE_MEMORY_SPACE | PCI_ENABLE_BUS_MASTER, 0);
    Adapter->BusMasterEnabled = TRUE;

    /* Enable TX and RX DMA engines and kick RX. */
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_TX_DMA_CTRL,
                   Ps4GbeReadReg(Adapter, PS4GBE_REG_TX_DMA_CTRL) | PS4GBE_DMA_ENABLE);
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_RX_DMA_CTRL,
                   Ps4GbeReadReg(Adapter, PS4GBE_REG_RX_DMA_CTRL) | PS4GBE_DMA_ENABLE);
    Ps4GbeWriteReg(Adapter, PS4GBE_REG_RX_DMA_CTRL,
                   Ps4GbeReadReg(Adapter, PS4GBE_REG_RX_DMA_CTRL) | PS4GBE_DMA_RESUME);

    DbgPrint("ps4gbe: DMA armed tx_ctrl=0x%08lx rx_ctrl=0x%08lx\n",
             Ps4GbeReadReg(Adapter, PS4GBE_REG_TX_DMA_CTRL),
             Ps4GbeReadReg(Adapter, PS4GBE_REG_RX_DMA_CTRL));

    Adapter->Running = TRUE;
    Ps4GbeUpdateLink(Adapter, FALSE);
    return NDIS_STATUS_SUCCESS;
}

static VOID
Ps4GbeStopHardware(
    _In_ PPS4GBE_ADAPTER Adapter,
    _In_ BOOLEAN ClearBusMaster)
{
    BOOLEAN Stopped = TRUE;

    Adapter->Halting = TRUE;
    Adapter->Running = FALSE;
    Adapter->Paused = TRUE;

    /*
     * A poll or send that saw Running set may be about to write RESUME, which
     * would restart the DMA stopped below. Wait for it by passing through both
     * locks. At bugcheck IRQL the locks are unusable and nothing else runs.
     */
    if (KeGetCurrentIrql() <= DISPATCH_LEVEL)
    {
        NdisAcquireSpinLock(&Adapter->TxLock);
        NdisReleaseSpinLock(&Adapter->TxLock);
        NdisAcquireSpinLock(&Adapter->RxLock);
        NdisReleaseSpinLock(&Adapter->RxLock);
    }

    if (Adapter->Regs)
    {
        Ps4GbeWriteReg(Adapter, PS4GBE_REG_INT_MASK, PS4GBE_INT_MASK_ALL);
        if (!Ps4GbeStopDma(Adapter, PS4GBE_REG_TX_DMA_CTRL, "TX", 50))
            Stopped = FALSE;
        if (!Ps4GbeStopDma(Adapter, PS4GBE_REG_RX_DMA_CTRL, "RX", 50))
            Stopped = FALSE;
    }

    /* An engine that did not stop must not keep writing to memory after shutdown. */
    if (!Stopped && KeGetCurrentIrql() <= DISPATCH_LEVEL)
        ClearBusMaster = TRUE;

    if (ClearBusMaster && Adapter->BusMasterEnabled)
    {
        Ps4GbeSetPciCommand(Adapter, 0, PCI_ENABLE_BUS_MASTER);
        Adapter->BusMasterEnabled = FALSE;
    }
}

static VOID
Ps4GbeRelease(
    _In_ PPS4GBE_ADAPTER Adapter)
{
    ULONG WaitCount;

    Adapter->Halting = TRUE;
    Adapter->Running = FALSE;
    Adapter->Paused = TRUE;

    if (Adapter->PollTimer)
    {
        NdisCancelTimerObject(Adapter->PollTimer);
        KeFlushQueuedDpcs();
    }

    for (WaitCount = 0; WaitCount < 1000 && InterlockedCompareExchange(&Adapter->PollActive, 0, 0) != 0; WaitCount++)
        Ps4GbeWaitUs(100);

    if (Adapter->LinkWorkItem)
    {
        KeWaitForSingleObject(&Adapter->LinkWorkIdleEvent,
                              Executive,
                              KernelMode,
                              FALSE,
                              NULL);
        /* The routine signals the event with the lock held; let it leave. */
        NdisAcquireSpinLock(&Adapter->LinkWorkLock);
        NdisReleaseSpinLock(&Adapter->LinkWorkLock);
        NdisFreeIoWorkItem(Adapter->LinkWorkItem);
        Adapter->LinkWorkItem = NULL;
    }

    /* The link work may have set the timer again after the cancel above. */
    if (Adapter->PollTimer)
    {
        NdisCancelTimerObject(Adapter->PollTimer);
        KeFlushQueuedDpcs();
        NdisFreeTimerObject(Adapter->PollTimer);
        Adapter->PollTimer = NULL;
    }

    Ps4GbeRaiseClock(Adapter, FALSE);

    Ps4GbeStopHardware(Adapter, TRUE);
    Ps4GbeFreeDatapath(Adapter);

    if (Adapter->Regs)
    {
        NdisMUnmapIoSpace(Adapter->MiniportHandle, Adapter->Regs, Adapter->RegsLength);
        Adapter->Regs = NULL;
    }

    NdisFreeSpinLock(&Adapter->LinkWorkLock);
    NdisFreeSpinLock(&Adapter->RxLock);
    NdisFreeSpinLock(&Adapter->TxLock);
    ExFreePoolWithTag(Adapter, PS4GBE_TAG);
}

/* ============================================================================
 *  OID handling
 * ============================================================================ */

static NDIS_STATUS
Ps4GbeCopyQuery(
    _Inout_ PNDIS_OID_REQUEST OidRequest,
    _In_reads_bytes_(Length) const VOID *Source,
    _In_ ULONG Length)
{
    OidRequest->DATA.QUERY_INFORMATION.BytesWritten = 0;
    OidRequest->DATA.QUERY_INFORMATION.BytesNeeded = 0;

    if (OidRequest->DATA.QUERY_INFORMATION.InformationBufferLength < Length)
    {
        OidRequest->DATA.QUERY_INFORMATION.BytesNeeded = Length;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }

    RtlCopyMemory(OidRequest->DATA.QUERY_INFORMATION.InformationBuffer, Source, Length);
    OidRequest->DATA.QUERY_INFORMATION.BytesWritten = Length;
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS
Ps4GbeCopyCounter(
    _Inout_ PNDIS_OID_REQUEST OidRequest,
    _In_ ULONG64 Counter)
{
    if (OidRequest->DATA.QUERY_INFORMATION.InformationBufferLength == sizeof(ULONG))
    {
        ULONG Val32 = (ULONG)Counter;
        return Ps4GbeCopyQuery(OidRequest, &Val32, sizeof(Val32));
    }
    return Ps4GbeCopyQuery(OidRequest, &Counter, sizeof(Counter));
}

static NDIS_STATUS
Ps4GbeQueryInformation(
    _In_ PPS4GBE_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST OidRequest)
{
    union
    {
        ULONG Ulong;
        USHORT Ushort;
        NDIS_MEDIUM Medium;
        NDIS_HARDWARE_STATUS HardwareStatus;
        NDIS_MEDIA_STATE MediaState;
        NDIS_PHYSICAL_MEDIUM PhysicalMedium;
        NDIS_LINK_STATE LinkState;
        NDIS_STATISTICS_INFO Stats;
        NDIS_INTERRUPT_MODERATION_PARAMETERS Moderation;
    } Data;

    RtlZeroMemory(&Data, sizeof(Data));

    switch (OidRequest->DATA.QUERY_INFORMATION.Oid)
    {
        case OID_GEN_SUPPORTED_LIST:
            return Ps4GbeCopyQuery(OidRequest, Ps4GbeSupportedOids, sizeof(Ps4GbeSupportedOids));

        case OID_GEN_HARDWARE_STATUS:
            Data.HardwareStatus = NdisHardwareStatusReady;
            return Ps4GbeCopyQuery(OidRequest, &Data.HardwareStatus, sizeof(Data.HardwareStatus));

        case OID_GEN_MEDIA_SUPPORTED:
        case OID_GEN_MEDIA_IN_USE:
            Data.Medium = NdisMedium802_3;
            return Ps4GbeCopyQuery(OidRequest, &Data.Medium, sizeof(Data.Medium));

        case OID_GEN_PHYSICAL_MEDIUM:
            Data.PhysicalMedium = NdisPhysicalMedium802_3;
            return Ps4GbeCopyQuery(OidRequest, &Data.PhysicalMedium, sizeof(Data.PhysicalMedium));

        case OID_GEN_MAXIMUM_LOOKAHEAD:
        case OID_GEN_MAXIMUM_FRAME_SIZE:
            Data.Ulong = PS4GBE_MTU;
            return Ps4GbeCopyQuery(OidRequest, &Data.Ulong, sizeof(Data.Ulong));

        case OID_GEN_CURRENT_LOOKAHEAD:
            Data.Ulong = Adapter->Lookahead;
            return Ps4GbeCopyQuery(OidRequest, &Data.Ulong, sizeof(Data.Ulong));

        case OID_GEN_MAXIMUM_TOTAL_SIZE:
        case OID_GEN_TRANSMIT_BLOCK_SIZE:
        case OID_GEN_RECEIVE_BLOCK_SIZE:
            Data.Ulong = PS4GBE_MAX_FRAME_SIZE;
            return Ps4GbeCopyQuery(OidRequest, &Data.Ulong, sizeof(Data.Ulong));

        case OID_GEN_MAXIMUM_SEND_PACKETS:
            Data.Ulong = PS4GBE_RING_SIZE;
            return Ps4GbeCopyQuery(OidRequest, &Data.Ulong, sizeof(Data.Ulong));

        case OID_GEN_LINK_SPEED:
            Data.Ulong = (Adapter->LinkSpeed == NDIS_LINK_SPEED_UNKNOWN) ? 0 : (ULONG)(Adapter->LinkSpeed / 100ULL);
            return Ps4GbeCopyQuery(OidRequest, &Data.Ulong, sizeof(Data.Ulong));

        case OID_GEN_VENDOR_ID:
            Data.Ulong = ((ULONG)Adapter->PermanentMacAddress[0] << 16) |
                         ((ULONG)Adapter->PermanentMacAddress[1] << 8) |
                         Adapter->PermanentMacAddress[2];
            return Ps4GbeCopyQuery(OidRequest, &Data.Ulong, sizeof(Data.Ulong));

        case OID_GEN_VENDOR_DESCRIPTION:
        {
            static const CHAR Description[] = "Sony PS4 Baikal Gigabit Ethernet";
            return Ps4GbeCopyQuery(OidRequest, Description, sizeof(Description));
        }

        case OID_GEN_DRIVER_VERSION:
            Data.Ushort = (6 << 8) | 30;
            return Ps4GbeCopyQuery(OidRequest, &Data.Ushort, sizeof(Data.Ushort));

        case OID_GEN_VENDOR_DRIVER_VERSION:
            if (OidRequest->DATA.QUERY_INFORMATION.InformationBufferLength == sizeof(USHORT))
            {
                Data.Ushort = PS4GBE_DRIVER_VERSION;
                return Ps4GbeCopyQuery(OidRequest, &Data.Ushort, sizeof(Data.Ushort));
            }
            Data.Ulong = 0x00010000UL;
            return Ps4GbeCopyQuery(OidRequest, &Data.Ulong, sizeof(Data.Ulong));

        case OID_GEN_CURRENT_PACKET_FILTER:
            Data.Ulong = Adapter->PacketFilter;
            return Ps4GbeCopyQuery(OidRequest, &Data.Ulong, sizeof(Data.Ulong));

        case OID_GEN_MAC_OPTIONS:
            Data.Ulong = PS4GBE_MAC_OPTIONS;
            return Ps4GbeCopyQuery(OidRequest, &Data.Ulong, sizeof(Data.Ulong));

        case OID_GEN_MEDIA_CONNECT_STATUS:
            Data.MediaState = (Adapter->MediaConnectState == MediaConnectStateConnected) ?
                              NdisMediaStateConnected : NdisMediaStateDisconnected;
            return Ps4GbeCopyQuery(OidRequest, &Data.MediaState, sizeof(Data.MediaState));

        case OID_GEN_LINK_STATE:
            Data.LinkState.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            Data.LinkState.Header.Revision = NDIS_LINK_STATE_REVISION_1;
            Data.LinkState.Header.Size = sizeof(NDIS_LINK_STATE);
            Data.LinkState.MediaConnectState = Adapter->MediaConnectState;
            Data.LinkState.MediaDuplexState = Adapter->MediaDuplexState;
            Data.LinkState.XmitLinkSpeed = Adapter->LinkSpeed;
            Data.LinkState.RcvLinkSpeed = Adapter->LinkSpeed;
            Data.LinkState.PauseFunctions = NdisPauseFunctionsUnsupported;
            return Ps4GbeCopyQuery(OidRequest, &Data.LinkState, sizeof(Data.LinkState));

        case OID_GEN_STATISTICS:
            Data.Stats.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            Data.Stats.Header.Revision = NDIS_STATISTICS_INFO_REVISION_1;
            Data.Stats.Header.Size = NDIS_SIZEOF_STATISTICS_INFO_REVISION_1;
            Data.Stats.SupportedStatistics = NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_RCV |
                                             NDIS_STATISTICS_FLAGS_VALID_MULTICAST_FRAMES_RCV |
                                             NDIS_STATISTICS_FLAGS_VALID_BROADCAST_FRAMES_RCV |
                                             NDIS_STATISTICS_FLAGS_VALID_BYTES_RCV |
                                             NDIS_STATISTICS_FLAGS_VALID_RCV_ERROR |
                                             NDIS_STATISTICS_FLAGS_VALID_RCV_DISCARDS |
                                             NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_XMIT |
                                             NDIS_STATISTICS_FLAGS_VALID_MULTICAST_FRAMES_XMIT |
                                             NDIS_STATISTICS_FLAGS_VALID_BROADCAST_FRAMES_XMIT |
                                             NDIS_STATISTICS_FLAGS_VALID_BYTES_XMIT |
                                             NDIS_STATISTICS_FLAGS_VALID_XMIT_ERROR;
            Data.Stats.ifInDiscards = Adapter->RxNoBuffer;
            Data.Stats.ifInErrors = Adapter->RxErrors;
            Data.Stats.ifHCInOctets = Adapter->RxBytes;
            Data.Stats.ifHCInUcastPkts = Adapter->RxUcastPackets;
            Data.Stats.ifHCInMulticastPkts = Adapter->RxMcastPackets;
            Data.Stats.ifHCInBroadcastPkts = Adapter->RxBcastPackets;
            Data.Stats.ifHCOutOctets = Adapter->TxBytes;
            Data.Stats.ifHCOutUcastPkts = Adapter->TxUcastPackets;
            Data.Stats.ifHCOutMulticastPkts = Adapter->TxMcastPackets;
            Data.Stats.ifHCOutBroadcastPkts = Adapter->TxBcastPackets;
            Data.Stats.ifOutErrors = Adapter->TxErrors;
            return Ps4GbeCopyQuery(OidRequest, &Data.Stats, NDIS_SIZEOF_STATISTICS_INFO_REVISION_1);

        case OID_GEN_INTERRUPT_MODERATION:
            Data.Moderation.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            Data.Moderation.Header.Revision = NDIS_INTERRUPT_MODERATION_PARAMETERS_REVISION_1;
            Data.Moderation.Header.Size = NDIS_SIZEOF_INTERRUPT_MODERATION_PARAMETERS_REVISION_1;
            Data.Moderation.Flags = 0;
            Data.Moderation.InterruptModeration = NdisInterruptModerationNotSupported;
            return Ps4GbeCopyQuery(OidRequest, &Data.Moderation, NDIS_SIZEOF_INTERRUPT_MODERATION_PARAMETERS_REVISION_1);

        case OID_GEN_XMIT_OK:
            return Ps4GbeCopyCounter(OidRequest, Adapter->TxPackets);

        case OID_GEN_RCV_OK:
            return Ps4GbeCopyCounter(OidRequest, Adapter->RxPackets);

        case OID_GEN_XMIT_ERROR:
            return Ps4GbeCopyCounter(OidRequest, Adapter->TxErrors);

        case OID_GEN_RCV_ERROR:
            return Ps4GbeCopyCounter(OidRequest, Adapter->RxErrors);

        case OID_GEN_RCV_NO_BUFFER:
            return Ps4GbeCopyCounter(OidRequest, Adapter->RxNoBuffer);

        case OID_802_3_PERMANENT_ADDRESS:
            return Ps4GbeCopyQuery(OidRequest, Adapter->PermanentMacAddress, ETH_LENGTH_OF_ADDRESS);

        case OID_802_3_CURRENT_ADDRESS:
            return Ps4GbeCopyQuery(OidRequest, Adapter->CurrentMacAddress, ETH_LENGTH_OF_ADDRESS);

        case OID_802_3_MULTICAST_LIST:
            return Ps4GbeCopyQuery(OidRequest, Adapter->MulticastList,
                                   Adapter->MulticastCount * ETH_LENGTH_OF_ADDRESS);

        case OID_802_3_MAXIMUM_LIST_SIZE:
            Data.Ulong = PS4GBE_MAX_MULTICAST;
            return Ps4GbeCopyQuery(OidRequest, &Data.Ulong, sizeof(Data.Ulong));
    }

    return NDIS_STATUS_NOT_SUPPORTED;
}

static NDIS_STATUS
Ps4GbeSetInformation(
    _In_ PPS4GBE_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST OidRequest)
{
    PVOID Buffer = OidRequest->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = OidRequest->DATA.SET_INFORMATION.InformationBufferLength;

    OidRequest->DATA.SET_INFORMATION.BytesRead = 0;
    OidRequest->DATA.SET_INFORMATION.BytesNeeded = 0;

    switch (OidRequest->DATA.SET_INFORMATION.Oid)
    {
        case OID_GEN_CURRENT_PACKET_FILTER:
        {
            ULONG NewFilter;
            if (Length < sizeof(ULONG))
            {
                OidRequest->DATA.SET_INFORMATION.BytesNeeded = sizeof(ULONG);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            NewFilter = *(PULONG)Buffer;
            if (NewFilter & ~PS4GBE_SUPPORTED_FILTERS)
                return NDIS_STATUS_NOT_SUPPORTED;
            NdisAcquireSpinLock(&Adapter->RxLock);
            Adapter->PacketFilter = NewFilter;
            NdisReleaseSpinLock(&Adapter->RxLock);
            if (!Adapter->FilterLogged && NewFilter != 0)
            {
                Adapter->FilterLogged = TRUE;
                DbgPrint("ps4gbe: packet filter=0x%08lx\n", NewFilter);
            }
            OidRequest->DATA.SET_INFORMATION.BytesRead = sizeof(ULONG);
            return NDIS_STATUS_SUCCESS;
        }

        case OID_GEN_CURRENT_LOOKAHEAD:
            if (Length < sizeof(ULONG))
            {
                OidRequest->DATA.SET_INFORMATION.BytesNeeded = sizeof(ULONG);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            Adapter->Lookahead = min(*(PULONG)Buffer, PS4GBE_MTU);
            OidRequest->DATA.SET_INFORMATION.BytesRead = sizeof(ULONG);
            return NDIS_STATUS_SUCCESS;

        case OID_802_3_MULTICAST_LIST:
            if ((Length % ETH_LENGTH_OF_ADDRESS) != 0)
                return NDIS_STATUS_INVALID_LENGTH;
            if (Length > sizeof(Adapter->MulticastList))
                return NDIS_STATUS_MULTICAST_FULL;
            NdisAcquireSpinLock(&Adapter->RxLock);
            if (Length > 0)
                RtlCopyMemory(Adapter->MulticastList, Buffer, Length);
            Adapter->MulticastCount = Length / ETH_LENGTH_OF_ADDRESS;
            NdisReleaseSpinLock(&Adapter->RxLock);
            OidRequest->DATA.SET_INFORMATION.BytesRead = Length;
            return NDIS_STATUS_SUCCESS;
    }

    return NDIS_STATUS_NOT_SUPPORTED;
}

/* ============================================================================
 *  NDIS 6.30 Miniport entry points
 * ============================================================================ */

static NDIS_STATUS NTAPI
Ps4GbeInitializeEx(
    _In_ NDIS_HANDLE MiniportAdapterHandle,
    _In_ NDIS_HANDLE MiniportDriverContext,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS MiniportInitParameters)
{
    PPS4GBE_ADAPTER Adapter;
    NDIS_TIMER_CHARACTERISTICS TimerChars;
    LARGE_INTEGER DueTime;
    NDIS_STATUS Status;

    UNREFERENCED_PARAMETER(MiniportDriverContext);

    DbgPrint("ps4gbe: InitializeEx start\n");

    Adapter = (PPS4GBE_ADAPTER)ExAllocatePoolWithTag(NonPagedPool, sizeof(*Adapter), PS4GBE_TAG);
    if (!Adapter)
        return NDIS_STATUS_RESOURCES;

    RtlZeroMemory(Adapter, sizeof(*Adapter));
    Adapter->MiniportHandle = MiniportAdapterHandle;
    Adapter->Paused = TRUE;
    Adapter->Lookahead = PS4GBE_MTU;
    Adapter->MediaConnectState = MediaConnectStateDisconnected;
    Adapter->MediaDuplexState = MediaDuplexStateUnknown;
    Adapter->LinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    KeInitializeEvent(&Adapter->LinkWorkIdleEvent, NotificationEvent, TRUE);

    NdisAllocateSpinLock(&Adapter->TxLock);
    NdisAllocateSpinLock(&Adapter->RxLock);
    NdisAllocateSpinLock(&Adapter->LinkWorkLock);
    ExInitializeFastMutex(&Adapter->MdioMutex);

    /* The adapter starts out paused, so begin with the datapath run down. */
    ExInitializeRundownProtection(&Adapter->DatapathRundown);
    ExWaitForRundownProtectionRelease(&Adapter->DatapathRundown);

    Status = Ps4GbeSetRegistrationAttributes(Adapter);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = Ps4GbeMapBar0(Adapter, (PNDIS_RESOURCE_LIST)MiniportInitParameters->AllocatedResources);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = Ps4GbeInitHardware(Adapter);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = Ps4GbeSetGeneralAttributes(Adapter);

    if (Status == NDIS_STATUS_SUCCESS)
    {
        Adapter->LinkWorkItem = NdisAllocateIoWorkItem(Adapter->MiniportHandle);
        if (!Adapter->LinkWorkItem)
            Status = NDIS_STATUS_RESOURCES;
    }

    if (Status == NDIS_STATUS_SUCCESS)
    {
        RtlZeroMemory(&TimerChars, sizeof(TimerChars));
        TimerChars.Header.Type = NDIS_OBJECT_TYPE_TIMER_CHARACTERISTICS;
        TimerChars.Header.Revision = NDIS_TIMER_CHARACTERISTICS_REVISION_1;
        TimerChars.Header.Size = NDIS_SIZEOF_TIMER_CHARACTERISTICS_REVISION_1;
        TimerChars.AllocationTag = PS4GBE_TAG;
        TimerChars.TimerFunction = Ps4GbePollTimerCallback;
        TimerChars.FunctionContext = Adapter;

        Status = NdisAllocateTimerObject(Adapter->MiniportHandle, &TimerChars, &Adapter->PollTimer);
    }

    if (Status != NDIS_STATUS_SUCCESS)
    {
        DbgPrint("ps4gbe: InitializeEx failed 0x%08lx\n", Status);
        Ps4GbeRelease(Adapter);
        return Status;
    }

    Adapter->CurrentPollPeriodMs = (Adapter->MediaConnectState == MediaConnectStateConnected)
                                   ? PS4GBE_POLL_PERIOD_MS
                                   : PS4GBE_POLL_IDLE_PERIOD_MS;
    Ps4GbeRaiseClock(Adapter, Adapter->CurrentPollPeriodMs == PS4GBE_POLL_PERIOD_MS);
    DueTime.QuadPart = -(LONGLONG)Adapter->CurrentPollPeriodMs * 10000LL;
    NdisSetTimerObject(Adapter->PollTimer, DueTime, Adapter->CurrentPollPeriodMs, Adapter);

    DbgPrint("ps4gbe: InitializeEx ready (polled %ums, no IRQ required)\n",
             Adapter->CurrentPollPeriodMs);
    return NDIS_STATUS_SUCCESS;
}

static VOID NTAPI
Ps4GbeHaltEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_HALT_ACTION HaltAction)
{
    PPS4GBE_ADAPTER Adapter = (PPS4GBE_ADAPTER)MiniportAdapterContext;

    DbgPrint("ps4gbe: HaltEx action=%u tx=%lu rx=%lu txerr=%lu rxerr=%lu\n",
             (ULONG)HaltAction,
             (ULONG)Adapter->TxPackets,
             (ULONG)Adapter->RxPackets,
             (ULONG)Adapter->TxErrors,
             (ULONG)Adapter->RxErrors);
    Ps4GbeRelease(Adapter);
}

static NDIS_STATUS NTAPI
Ps4GbePause(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS PauseParameters)
{
    PPS4GBE_ADAPTER Adapter = (PPS4GBE_ADAPTER)MiniportAdapterContext;

    PNET_BUFFER_LIST Pending;
    PNET_BUFFER_LIST Nbl;

    UNREFERENCED_PARAMETER(PauseParameters);

    /* Paused is set under the lock, so no send can queue after this. */
    NdisAcquireSpinLock(&Adapter->TxLock);
    Adapter->Paused = TRUE;
    Pending = Adapter->TxPendingHead;
    Adapter->TxPendingHead = NULL;
    Adapter->TxPendingTail = NULL;
    Adapter->TxPendingCount = 0;
    NdisReleaseSpinLock(&Adapter->TxLock);

    if (Pending)
    {
        for (Nbl = Pending; Nbl; Nbl = NET_BUFFER_LIST_NEXT_NBL(Nbl))
            NET_BUFFER_LIST_STATUS(Nbl) = NDIS_STATUS_PAUSED;
        NdisMSendNetBufferListsComplete(Adapter->MiniportHandle, Pending, 0);
    }

    /* Wait for running receive indications, sends and send completions. */
    ExWaitForRundownProtectionRelease(&Adapter->DatapathRundown);
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS NTAPI
Ps4GbeRestart(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_RESTART_PARAMETERS RestartParameters)
{
    PPS4GBE_ADAPTER Adapter = (PPS4GBE_ADAPTER)MiniportAdapterContext;

    UNREFERENCED_PARAMETER(RestartParameters);
    Adapter->Paused = FALSE;
    ExReInitializeRundownProtection(&Adapter->DatapathRundown);
    DbgPrint("ps4gbe: Restart (active)\n");
    return NDIS_STATUS_SUCCESS;
}

static VOID NTAPI
Ps4GbeSendNetBufferLists(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG SendFlags)
{
    PPS4GBE_ADAPTER Adapter = (PPS4GBE_ADAPTER)MiniportAdapterContext;
    PNET_BUFFER_LIST Nbl = NetBufferLists;
    PNET_BUFFER_LIST Completed;
    PNET_BUFFER_LIST Rejected;
    ULONG CompleteFlags = 0;

    UNREFERENCED_PARAMETER(PortNumber);

    if (NDIS_TEST_SEND_AT_DISPATCH_LEVEL(SendFlags))
        CompleteFlags |= NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL;

    if (!ExAcquireRundownProtection(&Adapter->DatapathRundown))
    {
        for (; Nbl; Nbl = NET_BUFFER_LIST_NEXT_NBL(Nbl))
            NET_BUFFER_LIST_STATUS(Nbl) = NDIS_STATUS_PAUSED;
        NdisMSendNetBufferListsComplete(Adapter->MiniportHandle, NetBufferLists, CompleteFlags);
        return;
    }

    NdisAcquireSpinLock(&Adapter->TxLock);
    Ps4GbeReclaimTxLocked(Adapter);

    /* What does not fit in the ring stays pending; the poll timer submits it. */
    while (Nbl && Adapter->TxPendingCount < PS4GBE_TX_PENDING_MAX)
    {
        PNET_BUFFER_LIST Next = NET_BUFFER_LIST_NEXT_NBL(Nbl);

        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
        if (Adapter->TxPendingTail)
            NET_BUFFER_LIST_NEXT_NBL(Adapter->TxPendingTail) = Nbl;
        else
            Adapter->TxPendingHead = Nbl;
        Adapter->TxPendingTail = Nbl;
        Adapter->TxPendingCount++;
        Nbl = Next;
    }

    Rejected = Nbl;
    for (; Nbl; Nbl = NET_BUFFER_LIST_NEXT_NBL(Nbl))
    {
        NET_BUFFER_LIST_STATUS(Nbl) = NDIS_STATUS_RESOURCES;
        Adapter->TxErrors++;
    }

    Completed = Ps4GbeSubmitPendingLocked(Adapter);
    NdisReleaseSpinLock(&Adapter->TxLock);

    if (Completed)
        NdisMSendNetBufferListsComplete(Adapter->MiniportHandle, Completed, CompleteFlags);
    if (Rejected)
        NdisMSendNetBufferListsComplete(Adapter->MiniportHandle, Rejected, CompleteFlags);

    ExReleaseRundownProtection(&Adapter->DatapathRundown);
}

static VOID NTAPI
Ps4GbeReturnNetBufferLists(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG ReturnFlags)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(NetBufferLists);
    UNREFERENCED_PARAMETER(ReturnFlags);
}

static VOID NTAPI
Ps4GbeCancelSend(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PVOID CancelId)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(CancelId);
}

static BOOLEAN NTAPI
Ps4GbeCheckForHang(
    _In_ NDIS_HANDLE MiniportAdapterContext)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    return FALSE;
}

static NDIS_STATUS NTAPI
Ps4GbeReset(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _Out_ PBOOLEAN AddressingReset)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    *AddressingReset = FALSE;
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS NTAPI
Ps4GbeOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _Inout_ PNDIS_OID_REQUEST OidRequest)
{
    PPS4GBE_ADAPTER Adapter = (PPS4GBE_ADAPTER)MiniportAdapterContext;

    switch (OidRequest->RequestType)
    {
        case NdisRequestQueryInformation:
        case NdisRequestQueryStatistics:
            return Ps4GbeQueryInformation(Adapter, OidRequest);

        case NdisRequestSetInformation:
            return Ps4GbeSetInformation(Adapter, OidRequest);

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

static VOID NTAPI
Ps4GbeCancelOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PVOID RequestId)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(RequestId);
}

static VOID NTAPI
Ps4GbeDevicePnPEventNotify(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_DEVICE_PNP_EVENT NetDevicePnPEvent)
{
    UNREFERENCED_PARAMETER(MiniportAdapterContext);
    UNREFERENCED_PARAMETER(NetDevicePnPEvent);
}

static VOID NTAPI
Ps4GbeShutdownEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_SHUTDOWN_ACTION ShutdownAction)
{
    PPS4GBE_ADAPTER Adapter = (PPS4GBE_ADAPTER)MiniportAdapterContext;

    Adapter->Halting = TRUE;
    Adapter->Running = FALSE;
    Adapter->Paused = TRUE;

    if (ShutdownAction != NdisShutdownBugCheck && Adapter->PollTimer)
        NdisCancelTimerObject(Adapter->PollTimer);

    Ps4GbeStopHardware(Adapter, FALSE);
}

static VOID NTAPI
Ps4GbeUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);

    if (Ps4GbeDriverHandle)
    {
        NdisMDeregisterMiniportDriver(Ps4GbeDriverHandle);
        Ps4GbeDriverHandle = NULL;
    }
}

NTSTATUS NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS Characteristics;

    RtlZeroMemory(&Characteristics, sizeof(Characteristics));
    Characteristics.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    Characteristics.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Characteristics.Header.Size = NDIS_SIZEOF_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Characteristics.MajorNdisVersion = 6;
    Characteristics.MinorNdisVersion = 30;
    Characteristics.MajorDriverVersion = 1;
    Characteristics.MinorDriverVersion = 0;
    Characteristics.InitializeHandlerEx = Ps4GbeInitializeEx;
    Characteristics.HaltHandlerEx = Ps4GbeHaltEx;
    Characteristics.UnloadHandler = Ps4GbeUnload;
    Characteristics.PauseHandler = Ps4GbePause;
    Characteristics.RestartHandler = Ps4GbeRestart;
    Characteristics.OidRequestHandler = Ps4GbeOidRequest;
    Characteristics.SendNetBufferListsHandler = Ps4GbeSendNetBufferLists;
    Characteristics.ReturnNetBufferListsHandler = Ps4GbeReturnNetBufferLists;
    Characteristics.CancelSendHandler = Ps4GbeCancelSend;
    Characteristics.CheckForHangHandlerEx = Ps4GbeCheckForHang;
    Characteristics.ResetHandlerEx = Ps4GbeReset;
    Characteristics.DevicePnPEventNotifyHandler = Ps4GbeDevicePnPEventNotify;
    Characteristics.ShutdownHandlerEx = Ps4GbeShutdownEx;
    Characteristics.CancelOidRequestHandler = Ps4GbeCancelOidRequest;

    return NdisMRegisterMiniportDriver(DriverObject,
                                       RegistryPath,
                                       NULL,
                                       &Characteristics,
                                       &Ps4GbeDriverHandle);
}
