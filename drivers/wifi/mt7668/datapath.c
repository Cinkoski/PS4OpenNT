/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NDIS 6.20 Native 802.11 TX/RX data path and 802.11 <-> Ethernet II conversion
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 */

#include "mt7668.h"

#define MT_ETHERTYPE_AARP           0x80F3
#define MT_ETHERTYPE_IPX            0x8137
#define MT_MAX_DATA_LOG_COUNT       10

NTSTATUS
MtDatapathInit(
    _In_ PMT_ADAPTER Adapter)
{
    NET_BUFFER_LIST_POOL_PARAMETERS PoolParams;

    ExInitializeNPagedLookasideList(&Adapter->RxPacketLookaside,
                                    NULL,
                                    NULL,
                                    0,
                                    sizeof(MT_RX_PACKET),
                                    MT_TAG,
                                    0);
    Adapter->RxLookasideInit = TRUE;

    RtlZeroMemory(&PoolParams, sizeof(PoolParams));
    PoolParams.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    PoolParams.Header.Revision = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    PoolParams.Header.Size = sizeof(PoolParams);
    PoolParams.ProtocolId = NDIS_PROTOCOL_ID_DEFAULT;
    PoolParams.fAllocateNetBuffer = TRUE;
    PoolParams.ContextSize = 0;
    PoolParams.PoolTag = MT_TAG;
    PoolParams.DataSize = 0;

    Adapter->RxNblPool = NdisAllocateNetBufferListPool(Adapter->MiniportAdapterHandle, &PoolParams);
    if (!Adapter->RxNblPool)
    {
        MtLog("NdisAllocateNetBufferListPool failed");
        ExDeleteNPagedLookasideList(&Adapter->RxPacketLookaside);
        Adapter->RxLookasideInit = FALSE;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    return STATUS_SUCCESS;
}

VOID
MtDatapathShutdown(
    _In_ PMT_ADAPTER Adapter)
{
    MtDrainTxQueue(Adapter, NDIS_STATUS_ADAPTER_REMOVED);

    /* Unconditionally wait until all indicated RX NBLs have been returned before freeing pools */
    KeWaitForSingleObject(&Adapter->RxDrainEvent, Executive, KernelMode, FALSE, NULL);

    if (Adapter->RxNblPool)
    {
        NdisFreeNetBufferListPool(Adapter->RxNblPool);
        Adapter->RxNblPool = NULL;
    }

    if (Adapter->RxLookasideInit)
    {
        ExDeleteNPagedLookasideList(&Adapter->RxPacketLookaside);
        Adapter->RxLookasideInit = FALSE;
    }
}

VOID
MtCompleteTxList(
    _In_ PMT_ADAPTER Adapter,
    _Inout_ PLIST_ENTRY ListHead,
    _In_ NDIS_STATUS Status)
{
    PNET_BUFFER_LIST Head = NULL, Tail = NULL;

    while (!IsListEmpty(ListHead))
    {
        PLIST_ENTRY Entry = RemoveHeadList(ListHead);
        PMT_TX_ENTRY TxEntry = CONTAINING_RECORD(Entry, MT_TX_ENTRY, Link);
        PNET_BUFFER_LIST Nbl = TxEntry->Nbl;

        MtFree(TxEntry);
        NET_BUFFER_LIST_STATUS(Nbl) = Status;
        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
        if (Tail)
            NET_BUFFER_LIST_NEXT_NBL(Tail) = Nbl;
        else
            Head = Nbl;
        Tail = Nbl;
    }

    if (Head)
        NdisMSendNetBufferListsComplete(Adapter->MiniportAdapterHandle, Head, 0);
}

VOID
MtDrainTxQueue(
    _In_ PMT_ADAPTER Adapter,
    _In_ NDIS_STATUS Status)
{
    LIST_ENTRY LocalList;
    PLIST_ENTRY Entry;

    InitializeListHead(&LocalList);

    NdisAcquireSpinLock(&Adapter->Lock);
    while (!IsListEmpty(&Adapter->TxQueue))
    {
        Entry = RemoveHeadList(&Adapter->TxQueue);
        InsertTailList(&LocalList, Entry);
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    MtCompleteTxList(Adapter, &LocalList, Status);
}

static
ULONG
MtLinearizeNetBuffer(
    _In_ PNET_BUFFER NetBuffer,
    _Out_writes_bytes_(MaxLength) PUCHAR Dest,
    _In_ ULONG MaxLength)
{
    PMDL Mdl = NET_BUFFER_CURRENT_MDL(NetBuffer);
    ULONG Offset = NET_BUFFER_CURRENT_MDL_OFFSET(NetBuffer);
    ULONG Remaining = NET_BUFFER_DATA_LENGTH(NetBuffer);
    ULONG Copied = 0;

    if (Remaining > MaxLength)
        return 0;

    while (Mdl && Remaining > 0)
    {
        PUCHAR Va = MmGetSystemAddressForMdlSafe(Mdl, LowPagePriority);
        ULONG MdlLen = MmGetMdlByteCount(Mdl);
        ULONG Chunk;

        if (!Va)
            return 0;

        if (Offset >= MdlLen)
        {
            Offset -= MdlLen;
            Mdl = Mdl->Next;
            continue;
        }

        Chunk = min(MdlLen - Offset, Remaining);
        RtlCopyMemory(Dest + Copied, Va + Offset, Chunk);
        Copied += Chunk;
        Remaining -= Chunk;
        Offset = 0;
        Mdl = Mdl->Next;
    }

    return Copied;
}

static
BOOLEAN
MtDot11ToEthII(
    _In_reads_bytes_(InLen) const UCHAR *In,
    _In_ ULONG InLen,
    _Out_writes_bytes_(MT_MAX_80211_FRAME) PUCHAR Eth,
    _Out_ PULONG OutLen,
    _Out_ PUSHORT EtherType)
{
    ULONG HdrLen = MT_DOT11_HDR_LEN;
    UCHAR Fc0, Fc1, Dir;
    const UCHAR *Da;
    const UCHAR *Sa;
    const UCHAR *Snap;
    ULONG PayloadLen;

    if (InLen < MT_DOT11_HDR_LEN + MT_SNAP_HDR_LEN)
        return FALSE;

    Fc0 = In[0];
    Fc1 = In[1];
    if ((Fc0 & IEEE80211_FC_TYPE_MASK) != IEEE80211_FC_TYPE_DATA)
        return FALSE;

    /* Account for optional 4th address and QoS control field */
    Dir = Fc1 & IEEE80211_FC1_DIR_MASK;
    if (Dir == (IEEE80211_FC1_TODS | IEEE80211_FC1_FROMDS))
        HdrLen += 6;
    if (Fc0 & 0x80)
        HdrLen += 2;

    if (InLen < HdrLen + MT_SNAP_HDR_LEN)
        return FALSE;

    if (Dir == IEEE80211_FC1_TODS)
    {
        Da = In + 16; /* Address3 = DA */
        Sa = In + 10; /* Address2 = SA */
    }
    else if (Dir == 0)
    {
        Da = In + 4;  /* Address1 = DA */
        Sa = In + 10; /* Address2 = SA */
    }
    else
    {
        return FALSE;
    }

    Snap = In + HdrLen;
    if (Snap[0] != 0xAA || Snap[1] != 0xAA || Snap[2] != 0x03)
        return FALSE;

    PayloadLen = InLen - HdrLen - MT_SNAP_HDR_LEN;
    if (MT_ETH_HDR_LEN + PayloadLen > MT_MAX_80211_FRAME)
        return FALSE;

    RtlCopyMemory(Eth, Da, MT_ADDRESS_LENGTH);
    RtlCopyMemory(Eth + MT_ADDRESS_LENGTH, Sa, MT_ADDRESS_LENGTH);
    Eth[12] = Snap[6];
    Eth[13] = Snap[7];
    if (PayloadLen > 0)
        RtlCopyMemory(Eth + MT_ETH_HDR_LEN, Snap + MT_SNAP_HDR_LEN, PayloadLen);

    *EtherType = (USHORT)(((USHORT)Snap[6] << 8) | Snap[7]);
    *OutLen = MT_ETH_HDR_LEN + PayloadLen;
    return TRUE;
}

static
BOOLEAN
MtIsExemptFrame(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNET_BUFFER_LIST Nbl,
    _In_ USHORT EtherType,
    _In_ BOOLEAN IsMulticast)
{
    PDOT11_EXTSTA_SEND_CONTEXT SendCtx;
    USHORT NetEtherType;
    ULONG i;

    SendCtx = (PDOT11_EXTSTA_SEND_CONTEXT)NET_BUFFER_LIST_INFO(Nbl, MediaSpecificInformation);
    if (SendCtx)
    {
        if (SendCtx->usExemptionActionType == DOT11_EXEMPT_ALWAYS)
            return TRUE;
        if (SendCtx->usExemptionActionType == DOT11_EXEMPT_ON_KEY_MAPPING_KEY_UNAVAILABLE &&
            !Adapter->PtkInstalled)
            return TRUE;
    }

    NetEtherType = RtlUshortByteSwap(EtherType);
    NdisAcquireSpinLock(&Adapter->Lock);
    for (i = 0; i < Adapter->PrivacyExemptionCount; i++)
    {
        const DOT11_PRIVACY_EXEMPTION *Ex = &Adapter->PrivacyExemptions[i];
        BOOLEAN TypeMatch = (Ex->usEtherType == NetEtherType || Ex->usEtherType == EtherType);
        BOOLEAN PktMatch = (Ex->usExemptionPacketType == DOT11_EXEMPT_BOTH) ||
                           (IsMulticast && Ex->usExemptionPacketType == DOT11_EXEMPT_MULTICAST) ||
                           (!IsMulticast && Ex->usExemptionPacketType == DOT11_EXEMPT_UNICAST);

        if (TypeMatch && PktMatch)
        {
            BOOLEAN Exempt = (Ex->usExemptionActionType == DOT11_EXEMPT_ALWAYS) ||
                             (Ex->usExemptionActionType == DOT11_EXEMPT_ON_KEY_MAPPING_KEY_UNAVAILABLE &&
                              !Adapter->PtkInstalled);
            NdisReleaseSpinLock(&Adapter->Lock);
            return Exempt;
        }
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    return FALSE;
}

static
BOOLEAN
MtIsRxExempt(
    _In_ PMT_ADAPTER Adapter,
    _In_ USHORT EtherType,
    _In_ BOOLEAN IsMulticast)
{
    USHORT NetEtherType = RtlUshortByteSwap(EtherType);
    ULONG i;

    NdisAcquireSpinLock(&Adapter->Lock);
    for (i = 0; i < Adapter->PrivacyExemptionCount; i++)
    {
        const DOT11_PRIVACY_EXEMPTION *Ex = &Adapter->PrivacyExemptions[i];
        BOOLEAN TypeMatch = (Ex->usEtherType == NetEtherType || Ex->usEtherType == EtherType);
        BOOLEAN PktMatch = (Ex->usExemptionPacketType == DOT11_EXEMPT_BOTH) ||
                           (IsMulticast && Ex->usExemptionPacketType == DOT11_EXEMPT_MULTICAST) ||
                           (!IsMulticast && Ex->usExemptionPacketType == DOT11_EXEMPT_UNICAST);

        if (TypeMatch && PktMatch)
        {
            BOOLEAN Exempt = (Ex->usExemptionActionType == DOT11_EXEMPT_ALWAYS) ||
                             (Ex->usExemptionActionType == DOT11_EXEMPT_ON_KEY_MAPPING_KEY_UNAVAILABLE &&
                              !Adapter->PtkInstalled);
            NdisReleaseSpinLock(&Adapter->Lock);
            return Exempt;
        }
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    return FALSE;
}

/* Called at PASSIVE_LEVEL by MtWorkerThread */
ULONG
MtProcessTxQueue(
    _In_ PMT_ADAPTER Adapter)
{
    ULONG Sent = 0;
    PUCHAR RawBuf = Adapter->TxRawBuf;
    PUCHAR EthBuf = Adapter->TxEthBuf;

    while (Sent < 16)
    {
        PMT_TX_ENTRY TxEntry = NULL;
        PNET_BUFFER_LIST Nbl;
        PNET_BUFFER Nb;
        NDIS_STATUS CompleteStatus = NDIS_STATUS_SUCCESS;
        BOOLEAN Requeue = FALSE;

        NdisAcquireSpinLock(&Adapter->Lock);
        if (Adapter->Connected && Adapter->DataPathRunning && !Adapter->Pausing &&
            !Adapter->Halting && Adapter->RadioOn && !IsListEmpty(&Adapter->TxQueue))
        {
            PLIST_ENTRY Entry = RemoveHeadList(&Adapter->TxQueue);
            TxEntry = CONTAINING_RECORD(Entry, MT_TX_ENTRY, Link);
        }
        NdisReleaseSpinLock(&Adapter->Lock);

        if (!TxEntry)
            break;

        Nbl = TxEntry->Nbl;
        Nb = TxEntry->NextNb;

        while (Nb)
        {
            ULONG RawLen, EthLen = 0;
            USHORT EtherType = 0;
            BOOLEAN IsMulticast, Exempt, Protected;
            NTSTATUS Status;

            RawLen = MtLinearizeNetBuffer(Nb, RawBuf, MT_MAX_80211_FRAME);
            if (RawLen == 0 || !MtDot11ToEthII(RawBuf, RawLen, EthBuf, &EthLen, &EtherType))
            {
                Adapter->TxError++;
                CompleteStatus = NDIS_STATUS_INVALID_PACKET;
                break;
            }

            IsMulticast = (EthBuf[0] & 0x01) != 0;
            Exempt = MtIsExemptFrame(Adapter, Nbl, EtherType, IsMulticast);
            if (Adapter->ExcludeUnencrypted && !Exempt && !Adapter->PtkInstalled)
            {
                /* Never leak plaintext when ExcludeUnencrypted is enabled and PTK is not installed */
                Adapter->TxError++;
                CompleteStatus = NDIS_STATUS_FAILURE;
                break;
            }

            Protected = (!Exempt && Adapter->PtkInstalled) ? TRUE : FALSE;

            if (EtherType == IEEE80211_ETHERTYPE_EAPOL)
            {
                Status = MtSendSecurityFrame(Adapter, EthBuf, EthLen, Protected);
            }
            else
            {
                Status = MtSendDataFrame(Adapter, EthBuf, EthLen, Protected);
                if (NT_SUCCESS(Status) && Adapter->TxLogCount < MT_MAX_DATA_LOG_COUNT)
                {
                    Adapter->TxLogCount++;
                    MtLog("TX data #%lu eth=0x%04x len=%lu prot=%u",
                          Adapter->TxLogCount, EtherType, EthLen, Protected ? 1 : 0);
                }
            }

            /*
             * The non-blocking credit acquire reports a missing credit as busy.
             * STATUS_IO_TIMEOUT is a failed bus write; resending it would block
             * the queue on the same frame for as long as the write fails.
             */
            if (Status == STATUS_DEVICE_BUSY)
            {
                /* Out of TX credits: resume from this exact NB after HIF poll unless pausing/halting */
                NdisAcquireSpinLock(&Adapter->Lock);
                if (!Adapter->Halting && !Adapter->Pausing && Adapter->DataPathRunning &&
                    Adapter->Connected && Adapter->RadioOn)
                {
                    TxEntry->NextNb = Nb;
                    InsertHeadList(&Adapter->TxQueue, &TxEntry->Link);
                    Requeue = TRUE;
                }
                else if (Adapter->Halting)
                {
                    CompleteStatus = NDIS_STATUS_ADAPTER_REMOVED;
                }
                else if (!Adapter->RadioOn)
                {
                    CompleteStatus = NDIS_STATUS_DOT11_POWER_STATE_INVALID;
                }
                else if (Adapter->Pausing || !Adapter->DataPathRunning)
                {
                    CompleteStatus = NDIS_STATUS_PAUSED;
                }
                else
                {
                    CompleteStatus = NDIS_STATUS_MEDIA_DISCONNECTED;
                }
                NdisReleaseSpinLock(&Adapter->Lock);
                break;
            }

            if (NT_SUCCESS(Status))
            {
                Adapter->TxOk++;
                Sent++;
                Nb = NET_BUFFER_NEXT_NB(Nb);
                TxEntry->NextNb = Nb;
            }
            else
            {
                Adapter->TxError++;
                CompleteStatus = NDIS_STATUS_FAILURE;
                MtLog("TX failed eth=0x%04x status=0x%08lx", EtherType, Status);
                break;
            }
        }

        if (Requeue)
            break;

        MtFree(TxEntry);
        NET_BUFFER_LIST_STATUS(Nbl) = CompleteStatus;
        NdisMSendNetBufferListsComplete(Adapter->MiniportAdapterHandle, Nbl, 0);
    }

    return Sent;
}

/* Called at PASSIVE_LEVEL by MtPollHif when a data frame arrives */
VOID
MtHandleRxData(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(FrameLen) const UCHAR *Frame,
    _In_ ULONG FrameLen,
    _In_ BOOLEAN HeaderTranslated,
    _In_ UCHAR SecMode,
    _In_ UCHAR Channel,
    _In_ UCHAR Band,
    _In_ LONG Rssi)
{
    PMT_RX_PACKET Pkt;
    ULONG Dot11Len;
    USHORT EtherType = 0;
    BOOLEAN IsMulticast = FALSE;
    BOOLEAN CanIndicate;

    if (!Adapter->RxLookasideInit)
        return;

    if (HeaderTranslated)
    {
        if (FrameLen < MT_ETH_HDR_LEN)
            return;
        Dot11Len = MT_DOT11_HDR_LEN + MT_SNAP_HDR_LEN + (FrameLen - MT_ETH_HDR_LEN);
        if (Dot11Len > MT_MAX_80211_FRAME)
            return;
        IsMulticast = (Frame[0] & 0x01) != 0;
        EtherType = (USHORT)(((USHORT)Frame[12] << 8) | Frame[13]);
    }
    else
    {
        ULONG HdrLen = MT_DOT11_HDR_LEN;
        UCHAR Dir;

        if (FrameLen < MT_DOT11_HDR_LEN || FrameLen > MT_MAX_80211_FRAME)
            return;
        Dot11Len = FrameLen;
        IsMulticast = (Frame[4] & 0x01) != 0;
        Dir = Frame[1] & IEEE80211_FC1_DIR_MASK;
        if (Dir == (IEEE80211_FC1_TODS | IEEE80211_FC1_FROMDS))
            HdrLen += 6;
        if (Frame[0] & 0x80)
            HdrLen += 2;
        if (FrameLen >= HdrLen + MT_SNAP_HDR_LEN &&
            Frame[HdrLen] == 0xAA && Frame[HdrLen + 1] == 0xAA && Frame[HdrLen + 2] == 0x03)
        {
            EtherType = (USHORT)(((USHORT)Frame[HdrLen + 6] << 8) | Frame[HdrLen + 7]);
        }
    }

    if (Adapter->ExcludeUnencrypted && SecMode == 0 &&
        !MtIsRxExempt(Adapter, EtherType, IsMulticast))
    {
        Adapter->RxError++;
        return;
    }

    Pkt = (PMT_RX_PACKET)ExAllocateFromNPagedLookasideList(&Adapter->RxPacketLookaside);
    if (!Pkt)
    {
        Adapter->RxNoBuffer++;
        return;
    }
    Pkt->Adapter = Adapter;
    Pkt->Nbl = NULL;
    Pkt->Mdl = NULL;

    if (HeaderTranslated)
    {
        PUCHAR Out = Pkt->Buffer;
        ULONG PayloadLen = FrameLen - MT_ETH_HDR_LEN;

        /* Build 802.11 FromDS data frame: A1=DA, A2=BSSID, A3=SA + RFC 1042 SNAP */
        RtlZeroMemory(Out, MT_DOT11_HDR_LEN);
        Out[0] = IEEE80211_FC0_DATA;
        Out[1] = IEEE80211_FC1_FROMDS;
        RtlCopyMemory(Out + 4, Frame, MT_ADDRESS_LENGTH);
        RtlCopyMemory(Out + 10, Adapter->ActiveBssid, MT_ADDRESS_LENGTH);
        RtlCopyMemory(Out + 16, Frame + MT_ADDRESS_LENGTH, MT_ADDRESS_LENGTH);

        Out[24] = 0xAA;
        Out[25] = 0xAA;
        Out[26] = 0x03;
        Out[27] = 0x00;
        Out[28] = 0x00;
        Out[29] = (EtherType == MT_ETHERTYPE_AARP || EtherType == MT_ETHERTYPE_IPX) ? 0xF8 : 0x00;
        Out[30] = Frame[12];
        Out[31] = Frame[13];

        if (PayloadLen > 0)
            RtlCopyMemory(Out + MT_DOT11_HDR_LEN + MT_SNAP_HDR_LEN, Frame + MT_ETH_HDR_LEN, PayloadLen);
    }
    else
    {
        RtlCopyMemory(Pkt->Buffer, Frame, FrameLen);
        /* Clear Protected bit because HW has already decrypted the payload */
        Pkt->Buffer[1] &= (UCHAR)~IEEE80211_FC1_PROTECTED;
    }

    Pkt->Mdl = IoAllocateMdl(Pkt->Buffer, Dot11Len, FALSE, FALSE, NULL);
    if (!Pkt->Mdl)
    {
        Adapter->RxNoBuffer++;
        ExFreeToNPagedLookasideList(&Adapter->RxPacketLookaside, Pkt);
        return;
    }
    MmBuildMdlForNonPagedPool(Pkt->Mdl);

    Pkt->Nbl = NdisAllocateNetBufferAndNetBufferList(Adapter->RxNblPool,
                                                     0,
                                                     0,
                                                     Pkt->Mdl,
                                                     0,
                                                     Dot11Len);
    if (!Pkt->Nbl)
    {
        Adapter->RxNoBuffer++;
        IoFreeMdl(Pkt->Mdl);
        ExFreeToNPagedLookasideList(&Adapter->RxPacketLookaside, Pkt);
        return;
    }

    RtlZeroMemory(&Pkt->RecvContext, sizeof(Pkt->RecvContext));
    Pkt->RecvContext.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Pkt->RecvContext.Header.Revision = DOT11_EXTSTA_RECV_CONTEXT_REVISION_1;
    Pkt->RecvContext.Header.Size = sizeof(Pkt->RecvContext);
    Pkt->RecvContext.uPhyId = 0;
    Pkt->RecvContext.uChCenterFrequency = MtChannelToFreqMHz(Channel ? Channel : Adapter->ActiveChannel,
                                                             Channel ? Band : Adapter->ActiveBand);
    Pkt->RecvContext.usNumberOfMPDUsReceived = 1;
    Pkt->RecvContext.lRSSI = Rssi;
    Pkt->RecvContext.ullTimestamp = KeQueryInterruptTime();

    Pkt->Nbl->SourceHandle = Adapter->MiniportAdapterHandle;
    Pkt->Nbl->MiniportReserved[0] = Pkt;
    NET_BUFFER_LIST_INFO(Pkt->Nbl, MediaSpecificInformation) = &Pkt->RecvContext;

    NdisAcquireSpinLock(&Adapter->Lock);
    CanIndicate = Adapter->Connected && Adapter->DataPathRunning && !Adapter->Pausing &&
                  !Adapter->Halting && Adapter->RadioOn && (Adapter->RxNblPool != NULL);
    if (CanIndicate)
    {
        if (Adapter->PendingRxNbls == 0)
            KeClearEvent(&Adapter->RxDrainEvent);
        Adapter->PendingRxNbls++;
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    if (!CanIndicate)
    {
        NdisFreeNetBufferList(Pkt->Nbl);
        IoFreeMdl(Pkt->Mdl);
        ExFreeToNPagedLookasideList(&Adapter->RxPacketLookaside, Pkt);
        return;
    }

    Adapter->RxOk++;
    Adapter->LastRssi = Rssi;

    if (EtherType == IEEE80211_ETHERTYPE_EAPOL)
    {
        MtLog("RX EAPOL len=%lu rssi=%ld sec=%u", FrameLen, Rssi, SecMode);
    }
    else if (Adapter->RxLogCount < MT_MAX_DATA_LOG_COUNT)
    {
        Adapter->RxLogCount++;
        MtLog("RX data #%lu %s eth=0x%04x len=%lu rssi=%ld sec=%u",
              Adapter->RxLogCount,
              HeaderTranslated ? "hdrtran" : "raw80211",
              EtherType, FrameLen, Rssi, SecMode);
    }

    NdisMIndicateReceiveNetBufferLists(Adapter->MiniportAdapterHandle,
                                       Pkt->Nbl,
                                       NDIS_DEFAULT_PORT_NUMBER,
                                       1,
                                       0);
}

/* ============================================================================
 * NDIS 6.20 Miniport TX / RX callbacks
 * ========================================================================== */

VOID
NTAPI
MtMiniportSendNetBufferLists(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ NDIS_PORT_NUMBER PortNumber,
    _In_ ULONG SendFlags)
{
    PMT_ADAPTER Adapter = (PMT_ADAPTER)MiniportAdapterContext;
    PNET_BUFFER_LIST Nbl = NetBufferLists;
    PNET_BUFFER_LIST FailHead = NULL, FailTail = NULL;
    LIST_ENTRY LocalTxList;
    ULONG CompleteFlags = (SendFlags & NDIS_SEND_FLAGS_DISPATCH_LEVEL)
                          ? NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0;
    NDIS_STATUS RejectStatus = NDIS_STATUS_MEDIA_DISCONNECTED;

    UNREFERENCED_PARAMETER(PortNumber);

    InitializeListHead(&LocalTxList);

    while (Nbl)
    {
        PNET_BUFFER_LIST Next = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        PMT_TX_ENTRY TxEntry;

        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
        TxEntry = MtAllocate(sizeof(MT_TX_ENTRY));
        if (!TxEntry)
        {
            NET_BUFFER_LIST_STATUS(Nbl) = NDIS_STATUS_RESOURCES;
            if (FailTail)
                NET_BUFFER_LIST_NEXT_NBL(FailTail) = Nbl;
            else
                FailHead = Nbl;
            FailTail = Nbl;
        }
        else
        {
            TxEntry->Nbl = Nbl;
            TxEntry->NextNb = NET_BUFFER_LIST_FIRST_NB(Nbl);
            InsertTailList(&LocalTxList, &TxEntry->Link);
        }

        Nbl = Next;
    }

    if (!IsListEmpty(&LocalTxList))
    {
        NdisAcquireSpinLock(&Adapter->Lock);
        if (Adapter->HardwareReady && Adapter->DataPathRunning && !Adapter->Pausing &&
            !Adapter->Halting && Adapter->Connected && Adapter->RadioOn)
        {
            while (!IsListEmpty(&LocalTxList))
            {
                PLIST_ENTRY Entry = RemoveHeadList(&LocalTxList);
                InsertTailList(&Adapter->TxQueue, Entry);
            }
            /* Under the lock: once the NBLs complete, the adapter may be halted */
            KeSetEvent(&Adapter->WorkerEvent, IO_NO_INCREMENT, FALSE);
        }
        else if (Adapter->Halting)
        {
            RejectStatus = NDIS_STATUS_ADAPTER_REMOVED;
        }
        else if (!Adapter->RadioOn)
        {
            RejectStatus = NDIS_STATUS_DOT11_POWER_STATE_INVALID;
        }
        else if (Adapter->Pausing || !Adapter->DataPathRunning)
        {
            RejectStatus = NDIS_STATUS_PAUSED;
        }
        else
        {
            RejectStatus = NDIS_STATUS_MEDIA_DISCONNECTED;
        }
        NdisReleaseSpinLock(&Adapter->Lock);

        while (!IsListEmpty(&LocalTxList))
        {
            PLIST_ENTRY Entry = RemoveHeadList(&LocalTxList);
            PMT_TX_ENTRY TxEntry = CONTAINING_RECORD(Entry, MT_TX_ENTRY, Link);
            PNET_BUFFER_LIST RejNbl = TxEntry->Nbl;

            MtFree(TxEntry);
            NET_BUFFER_LIST_STATUS(RejNbl) = RejectStatus;
            NET_BUFFER_LIST_NEXT_NBL(RejNbl) = NULL;
            if (FailTail)
                NET_BUFFER_LIST_NEXT_NBL(FailTail) = RejNbl;
            else
                FailHead = RejNbl;
            FailTail = RejNbl;
        }
    }

    if (FailHead)
        NdisMSendNetBufferListsComplete(Adapter->MiniportAdapterHandle, FailHead, CompleteFlags);
}

VOID
NTAPI
MtMiniportCancelSend(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PVOID CancelId)
{
    PMT_ADAPTER Adapter = (PMT_ADAPTER)MiniportAdapterContext;
    LIST_ENTRY CancelList;
    PLIST_ENTRY Entry, Next;

    InitializeListHead(&CancelList);

    NdisAcquireSpinLock(&Adapter->Lock);
    for (Entry = Adapter->TxQueue.Flink; Entry != &Adapter->TxQueue; Entry = Next)
    {
        PMT_TX_ENTRY TxEntry = CONTAINING_RECORD(Entry, MT_TX_ENTRY, Link);
        Next = Entry->Flink;
        if (NDIS_GET_NET_BUFFER_LIST_CANCEL_ID(TxEntry->Nbl) == CancelId)
        {
            RemoveEntryList(Entry);
            InsertTailList(&CancelList, Entry);
        }
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    MtCompleteTxList(Adapter, &CancelList, NDIS_STATUS_REQUEST_ABORTED);
}

VOID
NTAPI
MtMiniportReturnNetBufferLists(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_BUFFER_LIST NetBufferLists,
    _In_ ULONG ReturnFlags)
{
    PMT_ADAPTER Adapter = (PMT_ADAPTER)MiniportAdapterContext;
    PNET_BUFFER_LIST Nbl = NetBufferLists;
    ULONG Returned = 0;
    BOOLEAN CompletePause = FALSE;

    UNREFERENCED_PARAMETER(ReturnFlags);

    while (Nbl)
    {
        PNET_BUFFER_LIST Next = NET_BUFFER_LIST_NEXT_NBL(Nbl);
        PMT_RX_PACKET Pkt = (PMT_RX_PACKET)Nbl->MiniportReserved[0];

        NET_BUFFER_LIST_NEXT_NBL(Nbl) = NULL;
        NdisFreeNetBufferList(Nbl);

        if (Pkt)
        {
            if (Pkt->Mdl)
                IoFreeMdl(Pkt->Mdl);
            ExFreeToNPagedLookasideList(&Adapter->RxPacketLookaside, Pkt);
        }

        Returned++;
        Nbl = Next;
    }

    if (Returned > 0)
    {
        NdisAcquireSpinLock(&Adapter->Lock);
        Adapter->PendingRxNbls -= (LONG)Returned;
        if (Adapter->PendingRxNbls <= 0)
        {
            Adapter->PendingRxNbls = 0;
            KeSetEvent(&Adapter->RxDrainEvent, IO_NO_INCREMENT, FALSE);
            if (Adapter->Pausing && Adapter->WorkerPaused)
            {
                Adapter->Pausing = FALSE;
                CompletePause = TRUE;
            }
        }
        NdisReleaseSpinLock(&Adapter->Lock);

        if (CompletePause)
            NdisMPauseComplete(Adapter->MiniportAdapterHandle);
    }
}
