/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     NDIS 6.20 and Native 802.11 OID handling (M6 scan + M7 connect/keys)
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 */

#include "mt7668.h"

NDIS_OID MtSupportedOids[] =
{
    OID_GEN_SUPPORTED_LIST,
    OID_GEN_HARDWARE_STATUS,
    OID_GEN_MEDIA_SUPPORTED,
    OID_GEN_MEDIA_IN_USE,
    OID_GEN_MAXIMUM_FRAME_SIZE,
    OID_GEN_MAXIMUM_TOTAL_SIZE,
    OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_RECEIVE_BLOCK_SIZE,
    OID_GEN_TRANSMIT_BUFFER_SPACE,
    OID_GEN_RECEIVE_BUFFER_SPACE,
    OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION,
    OID_GEN_VENDOR_DRIVER_VERSION,
    OID_GEN_DRIVER_VERSION,
    OID_GEN_PHYSICAL_MEDIUM,
    OID_GEN_CURRENT_PACKET_FILTER,
    OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_MAXIMUM_LOOKAHEAD,
    OID_GEN_LINK_SPEED,
    OID_GEN_MEDIA_CONNECT_STATUS,
    OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_MAC_OPTIONS,
    OID_GEN_XMIT_OK,
    OID_GEN_RCV_OK,
    OID_GEN_XMIT_ERROR,
    OID_GEN_RCV_ERROR,
    OID_GEN_RCV_NO_BUFFER,
    OID_DOT11_MPDU_MAX_LENGTH,
    OID_DOT11_OPERATION_MODE_CAPABILITY,
    OID_DOT11_CURRENT_OPERATION_MODE,
    OID_DOT11_EXTSTA_CAPABILITY,
    OID_DOT11_CURRENT_PACKET_FILTER,
    OID_DOT11_CURRENT_PHY_TYPE,
    OID_DOT11_SUPPORTED_PHY_TYPES,
    OID_DOT11_NIC_POWER_STATE,
    OID_DOT11_HARDWARE_PHY_STATE,
    OID_DOT11_MAC_ADDRESS,
    OID_DOT11_PERMANENT_ADDRESS,
    OID_DOT11_CURRENT_ADDRESS,
    OID_DOT11_OPERATIONAL_RATE_SET,
    OID_DOT11_BEACON_PERIOD,
    OID_DOT11_CURRENT_CHANNEL_NUMBER,
    OID_DOT11_CURRENT_CHANNEL,
    OID_DOT11_CURRENT_FREQUENCY,
    OID_DOT11_RTS_THRESHOLD,
    OID_DOT11_FRAGMENTATION_THRESHOLD,
    OID_DOT11_AUTO_CONFIG_ENABLED,
    OID_DOT11_SCAN_REQUEST,
    OID_DOT11_ENUM_BSS_LIST,
    OID_DOT11_FLUSH_BSS_LIST,
    OID_DOT11_DESIRED_SSID_LIST,
    OID_DOT11_DESIRED_BSSID_LIST,
    OID_DOT11_DESIRED_BSS_TYPE,
    OID_DOT11_CONNECT_REQUEST,
    OID_DOT11_DISCONNECT_REQUEST,
    OID_DOT11_RESET_REQUEST,
    OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM,
    OID_DOT11_SUPPORTED_UNICAST_ALGORITHM_PAIR,
    OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM,
    OID_DOT11_SUPPORTED_MULTICAST_ALGORITHM_PAIR,
    OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM,
    OID_DOT11_CIPHER_DEFAULT_KEY_ID,
    OID_DOT11_CIPHER_DEFAULT_KEY,
    OID_DOT11_CIPHER_KEY_MAPPING_KEY,
    OID_DOT11_EXCLUDE_UNENCRYPTED,
    OID_DOT11_PRIVACY_EXEMPTION_LIST,
};

ULONG MtSupportedOidCount = RTL_NUMBER_OF(MtSupportedOids);

static const DOT11_AUTH_CIPHER_PAIR MtSupportedAuthCipherPairs[] =
{
    { DOT11_AUTH_ALGO_80211_OPEN, DOT11_CIPHER_ALGO_NONE },
    { DOT11_AUTH_ALGO_RSNA_PSK,   DOT11_CIPHER_ALGO_CCMP },
    { DOT11_AUTH_ALGO_RSNA_PSK,   DOT11_CIPHER_ALGO_TKIP },
    { DOT11_AUTH_ALGO_WPA_PSK,    DOT11_CIPHER_ALGO_CCMP },
    { DOT11_AUTH_ALGO_WPA_PSK,    DOT11_CIPHER_ALGO_TKIP },
};

VOID
MtIndicateStatus(
    _In_ PMT_ADAPTER Adapter,
    _In_ NDIS_STATUS StatusCode,
    _In_reads_bytes_opt_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    NDIS_STATUS_INDICATION Indication;

    RtlZeroMemory(&Indication, sizeof(Indication));
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = sizeof(NDIS_STATUS_INDICATION);
    Indication.SourceHandle = Adapter->MiniportAdapterHandle;
    Indication.StatusCode = StatusCode;
    Indication.StatusBuffer = Buffer;
    Indication.StatusBufferSize = Size;
    NdisMIndicateStatusEx(Adapter->MiniportAdapterHandle, &Indication);
}

static
NDIS_STATUS
MtQueryBuffer(
    _In_ PNDIS_OID_REQUEST Request,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    if (Request->DATA.QUERY_INFORMATION.InformationBufferLength < Length)
    {
        Request->DATA.QUERY_INFORMATION.BytesNeeded = Length;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }

    RtlCopyMemory(Request->DATA.QUERY_INFORMATION.InformationBuffer, Data, Length);
    Request->DATA.QUERY_INFORMATION.BytesWritten = Length;
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
MtQueryUlong(
    _In_ PNDIS_OID_REQUEST Request,
    _In_ ULONG Value)
{
    return MtQueryBuffer(Request, &Value, sizeof(Value));
}

static
NDIS_STATUS
MtQueryCounter(
    _In_ PNDIS_OID_REQUEST Request,
    _In_ ULONG64 Value)
{
    if (Request->DATA.QUERY_INFORMATION.InformationBufferLength >= sizeof(ULONG64))
        return MtQueryBuffer(Request, &Value, sizeof(ULONG64));

    return MtQueryUlong(Request, (ULONG)Value);
}

static
BOOLEAN
MtIsBroadcastOrZeroMac(
    _In_reads_bytes_(MT_ADDRESS_LENGTH) const UCHAR *Mac)
{
    BOOLEAN AllZero = TRUE, AllOnes = TRUE;
    ULONG i;

    for (i = 0; i < MT_ADDRESS_LENGTH; i++)
    {
        if (Mac[i] != 0x00)
            AllZero = FALSE;
        if (Mac[i] != 0xFF)
            AllOnes = FALSE;
    }
    return (AllZero || AllOnes) ? TRUE : FALSE;
}

static
ULONG
MtRssiToLinkQuality(
    _In_ LONG Rssi)
{
    if (Rssi <= -100)
        return 0;
    if (Rssi >= -50)
        return 100;
    return (ULONG)((Rssi + 100) * 2);
}

static
UCHAR
MtMapDot11Cipher(
    _In_ DOT11_CIPHER_ALGORITHM Cipher)
{
    switch (Cipher)
    {
        case DOT11_CIPHER_ALGO_CCMP: return MT_CIPHER_CCMP;
        case DOT11_CIPHER_ALGO_TKIP: return MT_CIPHER_TKIP;
        default: return MT_CIPHER_NONE;
    }
}

/* Pack the cached scan results into a DOT11_BYTE_ARRAY of DOT11_BSS_ENTRY records */
static
NDIS_STATUS
MtEnumBssList(
    _In_ PMT_ADAPTER Adapter,
    _Out_writes_bytes_opt_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_ PULONG Written,
    _Out_ PULONG Needed)
{
    PDOT11_BYTE_ARRAY Array = (PDOT11_BYTE_ARRAY)Buffer;
    ULONG HeaderLen = FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer);
    ULONG PayloadBytes = 0;
    ULONG i;
    PUCHAR Cursor;

    *Written = 0;

    NdisAcquireSpinLock(&Adapter->Lock);

    for (i = 0; i < MT_MAX_BSS_ENTRIES; i++)
    {
        const MT_BSS_ENTRY *Bss = &Adapter->BssTable[i];
        if (!Bss->Valid)
            continue;
        PayloadBytes += FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer) + Bss->IeLen;
    }

    *Needed = HeaderLen + PayloadBytes;
    if (!Buffer || Length < *Needed)
    {
        NdisReleaseSpinLock(&Adapter->Lock);
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }

    RtlZeroMemory(Array, HeaderLen);
    Array->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Array->Header.Revision = DOT11_BSS_ENTRY_BYTE_ARRAY_REVISION_1;
    Array->Header.Size = sizeof(DOT11_BYTE_ARRAY);
    Array->uNumOfBytes = PayloadBytes;
    Array->uTotalNumOfBytes = PayloadBytes;

    Cursor = Array->ucBuffer;
    for (i = 0; i < MT_MAX_BSS_ENTRIES; i++)
    {
        const MT_BSS_ENTRY *Bss = &Adapter->BssTable[i];
        PDOT11_BSS_ENTRY Out;
        ULONG EntryLen;

        if (!Bss->Valid)
            continue;

        Out = (PDOT11_BSS_ENTRY)Cursor;
        EntryLen = FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer) + Bss->IeLen;

        RtlZeroMemory(Out, FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer));
        Out->uPhyId = 0;
        Out->PhySpecificInfo.uChCenterFrequency = MtChannelToFreqMHz(Bss->Channel, Bss->Band);
        RtlCopyMemory(Out->dot11BSSID, Bss->Bssid, MT_ADDRESS_LENGTH);
        Out->dot11BSSType = dot11_BSS_type_infrastructure;
        Out->lRSSI = Bss->Rssi;
        Out->uLinkQuality = MtRssiToLinkQuality(Bss->Rssi);
        Out->bInRegDomain = TRUE;
        Out->usBeaconPeriod = Bss->BeaconInterval;
        Out->ullTimestamp = Bss->Timestamp;
        Out->ullHostTimestamp = Bss->HostTimestamp;
        Out->usCapabilityInformation = Bss->Capability;
        Out->uBufferLength = Bss->IeLen;
        if (Bss->IeLen > 0)
            RtlCopyMemory(Out->ucBuffer, Bss->IeBuf, Bss->IeLen);

        Cursor += EntryLen;
    }

    NdisReleaseSpinLock(&Adapter->Lock);

    *Written = *Needed;
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
MtQueueScanRequest(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_reads_bytes_opt_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    MT_WORK_ITEM Item;

    if (!Adapter->RadioOn)
        return NDIS_STATUS_DOT11_POWER_STATE_INVALID;
    if (!Adapter->HardwareReady || Adapter->Halting)
        return NDIS_STATUS_ADAPTER_NOT_READY;

    RtlZeroMemory(&Item, sizeof(Item));
    Item.Op = MtWorkScan;
    Item.PendingOid = Request;
    Item.OidBytesRead = Length;

    if (Buffer && Length >= FIELD_OFFSET(DOT11_SCAN_REQUEST_V2, ucBuffer))
    {
        PDOT11_SCAN_REQUEST_V2 Req = (PDOT11_SCAN_REQUEST_V2)Buffer;
        ULONG SsidBase = FIELD_OFFSET(DOT11_SCAN_REQUEST_V2, ucBuffer) + Req->udot11SSIDsOffset;
        if (Req->uNumOfdot11SSIDs >= 1 && SsidBase + sizeof(DOT11_SSID) <= Length)
        {
            PDOT11_SSID Ssid = (PDOT11_SSID)((PUCHAR)Buffer + SsidBase);
            if (Ssid->uSSIDLength > 0 && Ssid->uSSIDLength <= DOT11_SSID_MAX_LENGTH)
            {
                Item.u.Scan.HasSsid = TRUE;
                Item.u.Scan.SsidLen = Ssid->uSSIDLength;
                RtlCopyMemory(Item.u.Scan.Ssid, Ssid->ucSSID, Ssid->uSSIDLength);
            }
        }
    }

    return MtSubmitWork(Adapter, &Item, FALSE);
}

static
NDIS_STATUS
MtQueueConnectRequest(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_ ULONG Length)
{
    MT_WORK_ITEM Item;

    if (!Adapter->RadioOn)
        return NDIS_STATUS_DOT11_POWER_STATE_INVALID;
    if (!Adapter->HardwareReady || Adapter->Halting)
        return NDIS_STATUS_ADAPTER_NOT_READY;

    RtlZeroMemory(&Item, sizeof(Item));
    Item.Op = MtWorkConnect;
    Item.PendingOid = Request;
    Item.OidBytesRead = Length;
    return MtSubmitWork(Adapter, &Item, FALSE);
}

static
NDIS_STATUS
MtQueueDisconnectRequest(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_ ULONG Length)
{
    MT_WORK_ITEM Item;

    if (!Adapter->HardwareReady || Adapter->Halting)
        return NDIS_STATUS_SUCCESS;

    RtlZeroMemory(&Item, sizeof(Item));
    Item.Op = MtWorkDisconnect;
    Item.PendingOid = Request;
    Item.OidBytesRead = Length;
    return MtSubmitWork(Adapter, &Item, FALSE);
}

static
NDIS_STATUS
MtQueueResetRequest(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_ BOOLEAN ResetMib,
    _In_ ULONG Length)
{
    MT_WORK_ITEM Item;

    if (!Adapter->HardwareReady || Adapter->Halting)
    {
        if (Request->RequestType == NdisRequestMethod)
        {
            if (Request->DATA.METHOD_INFORMATION.InformationBuffer &&
                Request->DATA.METHOD_INFORMATION.OutputBufferLength >= sizeof(DOT11_STATUS_INDICATION))
            {
                PDOT11_STATUS_INDICATION Confirm =
                    (PDOT11_STATUS_INDICATION)Request->DATA.METHOD_INFORMATION.InformationBuffer;
                Confirm->uStatusType = DOT11_STATUS_RESET_CONFIRM;
                Confirm->ndisStatus = NDIS_STATUS_SUCCESS;
                Request->DATA.METHOD_INFORMATION.BytesWritten = sizeof(DOT11_STATUS_INDICATION);
            }
            else
            {
                Request->DATA.METHOD_INFORMATION.BytesWritten = 0;
            }
        }
        return NDIS_STATUS_SUCCESS;
    }

    RtlZeroMemory(&Item, sizeof(Item));
    Item.Op = MtWorkReset;
    Item.PendingOid = Request;
    Item.OidBytesRead = Length;
    Item.u.Reset.SetDefaultMib = ResetMib;
    return MtSubmitWork(Adapter, &Item, FALSE);
}

static
NDIS_STATUS
MtQueueDefaultKeyIdRequest(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_ ULONG KeyId,
    _In_ ULONG Length)
{
    MT_WORK_ITEM Item;

    RtlZeroMemory(&Item, sizeof(Item));
    Item.Op = MtWorkSetDefaultKeyId;
    Item.PendingOid = Request;
    Item.OidBytesRead = Length;
    Item.u.DefaultKeyId = KeyId;
    return MtSubmitWork(Adapter, &Item, FALSE);
}

static
NDIS_STATUS
MtQueueRxFilterRequest(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_ ULONG PacketFilter,
    _In_ ULONG Length)
{
    MT_WORK_ITEM Item;

    RtlZeroMemory(&Item, sizeof(Item));
    Item.Op = MtWorkSetRxFilter;
    Item.PendingOid = Request;
    Item.OidBytesRead = Length;
    Item.u.PacketFilter = PacketFilter;
    return MtSubmitWork(Adapter, &Item, FALSE);
}

static
NDIS_STATUS
MtQueueRadioStateRequest(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_ BOOLEAN RadioOn,
    _In_ ULONG Length)
{
    MT_WORK_ITEM Item;

    RtlZeroMemory(&Item, sizeof(Item));
    Item.Op = MtWorkSetRadioState;
    Item.PendingOid = Request;
    Item.OidBytesRead = Length;
    Item.u.RadioOn = RadioOn;
    return MtSubmitWork(Adapter, &Item, FALSE);
}

static
BOOLEAN
MtUnpackKeyMaterial(
    _In_ DOT11_CIPHER_ALGORITHM Cipher,
    _In_reads_bytes_(RawLen) const UCHAR *RawKey,
    _In_ USHORT RawLen,
    _Out_writes_bytes_(32) PUCHAR KeyOut,
    _Out_ PUCHAR KeyLenOut)
{
    RtlZeroMemory(KeyOut, 32);
    *KeyLenOut = 0;

    if (Cipher == DOT11_CIPHER_ALGO_CCMP)
    {
        const DOT11_KEY_ALGO_CCMP *Ccmp;
        ULONG Need;

        if (RawLen < FIELD_OFFSET(DOT11_KEY_ALGO_CCMP, ucCCMPKey))
            return FALSE;
        Ccmp = (const DOT11_KEY_ALGO_CCMP *)RawKey;
        Need = FIELD_OFFSET(DOT11_KEY_ALGO_CCMP, ucCCMPKey) + Ccmp->ulCCMPKeyLength;
        if (Ccmp->ulCCMPKeyLength != 16 || RawLen < Need)
            return FALSE;

        RtlCopyMemory(KeyOut, Ccmp->ucCCMPKey, 16);
        *KeyLenOut = 16;
        return TRUE;
    }

    if (Cipher == DOT11_CIPHER_ALGO_TKIP)
    {
        const DOT11_KEY_ALGO_TKIP_MIC *Tkip;
        ULONG TotalLen, Need;

        if (RawLen < FIELD_OFFSET(DOT11_KEY_ALGO_TKIP_MIC, ucTKIPMICKeys))
            return FALSE;
        Tkip = (const DOT11_KEY_ALGO_TKIP_MIC *)RawKey;
        TotalLen = Tkip->ulTKIPKeyLength + Tkip->ulMICKeyLength;
        Need = FIELD_OFFSET(DOT11_KEY_ALGO_TKIP_MIC, ucTKIPMICKeys) + TotalLen;
        if (Tkip->ulTKIPKeyLength != 16 || Tkip->ulMICKeyLength != 16 || RawLen < Need)
            return FALSE;

        /* DOT11_KEY_ALGO_TKIP_MIC layout: TK(16) + RxMIC(8) + TxMIC(8) */
        RtlCopyMemory(KeyOut, Tkip->ucTKIPMICKeys, 32);
        *KeyLenOut = 32;
        return TRUE;
    }

    return FALSE;
}

static
NDIS_STATUS
MtSetDefaultKeyOid(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    PDOT11_CIPHER_DEFAULT_KEY_VALUE DefKey;
    MT_WORK_ITEM Item;

    if (Length < FIELD_OFFSET(DOT11_CIPHER_DEFAULT_KEY_VALUE, ucKey))
        return NDIS_STATUS_INVALID_LENGTH;

    DefKey = (PDOT11_CIPHER_DEFAULT_KEY_VALUE)Buffer;
    if (DefKey->uKeyIndex >= 4)
        return NDIS_STATUS_INVALID_DATA;

    /*
     * nwifi probes fullmac PMK offload by sending DOT11_CIPHER_ALGO_NONE here.
     * Returning NDIS_STATUS_NOT_SUPPORTED tells nwifi to run the 4-way handshake
     * in software and push down the derived PTK/GTK.
     */
    if (DefKey->AlgorithmId == DOT11_CIPHER_ALGO_NONE)
        return NDIS_STATUS_NOT_SUPPORTED;

    /* BIP (IGTK for 802.11w PMF) is optional; accept as a no-op */
    if (DefKey->AlgorithmId == DOT11_CIPHER_ALGO_BIP)
        return NDIS_STATUS_SUCCESS;

    if (Length < FIELD_OFFSET(DOT11_CIPHER_DEFAULT_KEY_VALUE, ucKey) + DefKey->usKeyLength)
        return NDIS_STATUS_INVALID_LENGTH;

    RtlZeroMemory(&Item, sizeof(Item));
    Item.Op = MtWorkSetKey;
    Item.PendingOid = Request;
    Item.OidBytesRead = Length;
    Item.u.Key.Add = DefKey->bDelete ? FALSE : TRUE;
    Item.u.Key.IsPairwise = FALSE;
    Item.u.Key.KeyId = (UCHAR)DefKey->uKeyIndex;
    Item.u.Key.AlgorithmId = MtMapDot11Cipher(DefKey->AlgorithmId);
    RtlCopyMemory(Item.u.Key.PeerAddr, DefKey->MacAddr, MT_ADDRESS_LENGTH);

    if (Item.u.Key.Add)
    {
        if (Item.u.Key.AlgorithmId == MT_CIPHER_NONE ||
            !MtUnpackKeyMaterial(DefKey->AlgorithmId,
                                 DefKey->ucKey,
                                 DefKey->usKeyLength,
                                 Item.u.Key.KeyMaterial,
                                 &Item.u.Key.KeyLen))
        {
            MtLog("GTK unpack failed algo=%u len=%u", DefKey->AlgorithmId, DefKey->usKeyLength);
            return NDIS_STATUS_INVALID_DATA;
        }
    }

    return MtSubmitWork(Adapter, &Item, FALSE);
}

static
NDIS_STATUS
MtSetKeyMappingKeyOid(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    PDOT11_BYTE_ARRAY ByteArray;
    ULONG Offset = 0;
    ULONG Count = 0;
    MT_WORK_ITEM Item;
    PMT_KEY_PARAMS Keys = NULL;
    ULONG Index = 0;
    NDIS_STATUS Status;

    if (Length < FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer))
        return NDIS_STATUS_INVALID_LENGTH;

    ByteArray = (PDOT11_BYTE_ARRAY)Buffer;
    if (FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer) + ByteArray->uNumOfBytes > Length)
        return NDIS_STATUS_INVALID_LENGTH;

    /* Pass 1: validate framing and count entries */
    while (Offset + FIELD_OFFSET(DOT11_CIPHER_KEY_MAPPING_KEY_VALUE, ucKey) <= ByteArray->uNumOfBytes)
    {
        PDOT11_CIPHER_KEY_MAPPING_KEY_VALUE Entry =
            (PDOT11_CIPHER_KEY_MAPPING_KEY_VALUE)(ByteArray->ucBuffer + Offset);
        ULONG EntryLen = FIELD_OFFSET(DOT11_CIPHER_KEY_MAPPING_KEY_VALUE, ucKey) + Entry->usKeyLength;

        if (Offset + EntryLen > ByteArray->uNumOfBytes)
            return NDIS_STATUS_INVALID_LENGTH;
        Count++;
        Offset += EntryLen;
    }

    if (Count == 0)
        return NDIS_STATUS_SUCCESS;

    RtlZeroMemory(&Item, sizeof(Item));
    Item.PendingOid = Request;
    Item.OidBytesRead = Length;

    if (Count == 1)
    {
        Item.Op = MtWorkSetKey;
    }
    else
    {
        Keys = MtAllocate(Count * sizeof(MT_KEY_PARAMS));
        if (!Keys)
            return NDIS_STATUS_RESOURCES;
        Item.Op = MtWorkSetKeys;
        Item.u.KeyBatch.Count = Count;
        Item.u.KeyBatch.Keys = Keys;
    }

    /* Pass 2: unpack all key entries */
    Offset = 0;
    while (Index < Count)
    {
        PDOT11_CIPHER_KEY_MAPPING_KEY_VALUE Entry =
            (PDOT11_CIPHER_KEY_MAPPING_KEY_VALUE)(ByteArray->ucBuffer + Offset);
        ULONG EntryLen = FIELD_OFFSET(DOT11_CIPHER_KEY_MAPPING_KEY_VALUE, ucKey) + Entry->usKeyLength;
        PMT_KEY_PARAMS Dst = (Count == 1) ? &Item.u.Key : &Keys[Index];

        Dst->Add = Entry->bDelete ? FALSE : TRUE;
        Dst->IsPairwise = TRUE;
        Dst->KeyId = 0;
        Dst->AlgorithmId = MtMapDot11Cipher(Entry->AlgorithmId);
        RtlCopyMemory(Dst->PeerAddr, Entry->PeerMacAddr, MT_ADDRESS_LENGTH);

        if (Dst->Add)
        {
            if (Dst->AlgorithmId == MT_CIPHER_NONE ||
                !MtUnpackKeyMaterial(Entry->AlgorithmId,
                                     Entry->ucKey,
                                     Entry->usKeyLength,
                                     Dst->KeyMaterial,
                                     &Dst->KeyLen))
            {
                MtLog("PTK unpack failed algo=%u len=%u", Entry->AlgorithmId, Entry->usKeyLength);
                MtFree(Keys);
                return NDIS_STATUS_INVALID_DATA;
            }
        }

        Index++;
        Offset += EntryLen;
    }

    Status = MtSubmitWork(Adapter, &Item, FALSE);
    if (Status != NDIS_STATUS_PENDING)
        MtFree(Keys);
    return Status;
}

static
NDIS_STATUS
MtDot11Query(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request)
{
    switch (Request->DATA.QUERY_INFORMATION.Oid)
    {
        case OID_DOT11_MPDU_MAX_LENGTH:
            return MtQueryUlong(Request, MT_MAX_80211_FRAME);

        case OID_DOT11_OPERATION_MODE_CAPABILITY:
        {
            DOT11_OPERATION_MODE_CAPABILITY Capability;

            RtlZeroMemory(&Capability, sizeof(Capability));
            Capability.uMajorVersion = 2;
            Capability.uNumOfTXBuffers = MT_TX_QUEUE_DEPTH;
            Capability.uNumOfRXBuffers = MT_RX_QUEUE_DEPTH;
            Capability.uOpModeCapability = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;
            return MtQueryBuffer(Request, &Capability, sizeof(Capability));
        }

        case OID_DOT11_CURRENT_OPERATION_MODE:
        {
            DOT11_CURRENT_OPERATION_MODE Mode;

            RtlZeroMemory(&Mode, sizeof(Mode));
            Mode.uCurrentOpMode = Adapter->OperationMode;
            return MtQueryBuffer(Request, &Mode, sizeof(Mode));
        }

        case OID_DOT11_EXTSTA_CAPABILITY:
        {
            DOT11_EXTSTA_CAPABILITY Cap;

            RtlZeroMemory(&Cap, sizeof(Cap));
            Cap.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            Cap.Header.Revision = DOT11_EXTSTA_CAPABILITY_REVISION_1;
            Cap.Header.Size = sizeof(Cap);
            Cap.uScanSSIDListSize = 1;
            Cap.uDesiredBSSIDListSize = 1;
            Cap.uDesiredSSIDListSize = 1;
            Cap.uExcludedMacAddressListSize = 4;
            Cap.uPrivacyExemptionListSize = MT_MAX_PRIVACY_EXEMPTIONS;
            Cap.uKeyMappingTableSize = 32;
            Cap.uDefaultKeyTableSize = 4;
            Cap.uWEPKeyValueMaxLength = 13;
            Cap.uPMKIDCacheSize = 0;
            Cap.uMaxNumPerSTADefaultKeyTables = 0;
            return MtQueryBuffer(Request, &Cap, sizeof(Cap));
        }

        case OID_DOT11_CURRENT_PHY_TYPE:
            return MtQueryUlong(Request, (ULONG)Adapter->CurrentPhyType);

        case OID_DOT11_SUPPORTED_PHY_TYPES:
        {
            UCHAR Buffer[FIELD_OFFSET(DOT11_SUPPORTED_PHY_TYPES, dot11PHYType) + 3 * sizeof(DOT11_PHY_TYPE)];
            PDOT11_SUPPORTED_PHY_TYPES List = (PDOT11_SUPPORTED_PHY_TYPES)Buffer;

            RtlZeroMemory(Buffer, sizeof(Buffer));
            List->uNumOfEntries = 3;
            List->uTotalNumOfEntries = 3;
            List->dot11PHYType[0] = dot11_phy_type_erp;
            List->dot11PHYType[1] = dot11_phy_type_ofdm;
            List->dot11PHYType[2] = dot11_phy_type_ht;
            return MtQueryBuffer(Request, Buffer, sizeof(Buffer));
        }

        case OID_DOT11_CURRENT_PACKET_FILTER:
            return MtQueryUlong(Request, Adapter->PacketFilter);

        case OID_DOT11_CURRENT_CHANNEL_NUMBER:
        case OID_DOT11_CURRENT_CHANNEL:
            return MtQueryUlong(Request, Adapter->ActiveChannel ? Adapter->ActiveChannel : 1);

        case OID_DOT11_CURRENT_FREQUENCY:
            return MtQueryUlong(Request,
                                MtChannelToFreqMHz(Adapter->ActiveChannel ? Adapter->ActiveChannel : 1,
                                                   Adapter->ActiveChannel ? Adapter->ActiveBand : MT_BAND_2G4));

        case OID_DOT11_RTS_THRESHOLD:
            return MtQueryUlong(Request, Adapter->RtsThreshold);

        case OID_DOT11_FRAGMENTATION_THRESHOLD:
            return MtQueryUlong(Request, Adapter->FragmentationThreshold);

        case OID_DOT11_BEACON_PERIOD:
            return MtQueryUlong(Request,
                                (Adapter->Connected && Adapter->TargetBss.BeaconInterval)
                                ? Adapter->TargetBss.BeaconInterval : 100);

        case OID_DOT11_NIC_POWER_STATE:
        case OID_DOT11_HARDWARE_PHY_STATE:
        {
            BOOLEAN On = Adapter->RadioOn;
            return MtQueryBuffer(Request, &On, sizeof(On));
        }

        case OID_DOT11_AUTO_CONFIG_ENABLED:
            return MtQueryUlong(Request, Adapter->AutoConfigEnabled ? 1 : 0);

        case OID_DOT11_MAC_ADDRESS:
        case OID_DOT11_CURRENT_ADDRESS:
            return MtQueryBuffer(Request, Adapter->CurrentAddress, MT_ADDRESS_LENGTH);

        case OID_DOT11_PERMANENT_ADDRESS:
            return MtQueryBuffer(Request, Adapter->PermanentAddress, MT_ADDRESS_LENGTH);

        case OID_DOT11_OPERATIONAL_RATE_SET:
        {
            static const UCHAR Rates[] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };
            DOT11_RATE_SET RateSet;

            RtlZeroMemory(&RateSet, sizeof(RateSet));
            RateSet.uRateSetLength = sizeof(Rates);
            RtlCopyMemory(RateSet.ucRateSet, Rates, sizeof(Rates));
            return MtQueryBuffer(Request, &RateSet, sizeof(RateSet));
        }

        case OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM:
        {
            DOT11_AUTH_ALGORITHM_LIST List;

            RtlZeroMemory(&List, sizeof(List));
            List.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            List.Header.Revision = DOT11_AUTH_ALGORITHM_LIST_REVISION_1;
            List.Header.Size = sizeof(List);
            List.uNumOfEntries = 1;
            List.uTotalNumOfEntries = 1;
            List.AlgorithmIds[0] = Adapter->AuthAlgorithm;
            return MtQueryBuffer(Request, &List, sizeof(List));
        }

        case OID_DOT11_SUPPORTED_UNICAST_ALGORITHM_PAIR:
        case OID_DOT11_SUPPORTED_MULTICAST_ALGORITHM_PAIR:
        {
            UCHAR Buffer[FIELD_OFFSET(DOT11_AUTH_CIPHER_PAIR_LIST, AuthCipherPairs) +
                         sizeof(MtSupportedAuthCipherPairs)];
            PDOT11_AUTH_CIPHER_PAIR_LIST List = (PDOT11_AUTH_CIPHER_PAIR_LIST)Buffer;

            RtlZeroMemory(Buffer, sizeof(Buffer));
            List->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            List->Header.Revision = DOT11_AUTH_CIPHER_PAIR_LIST_REVISION_1;
            List->Header.Size = sizeof(DOT11_AUTH_CIPHER_PAIR_LIST);
            List->uNumOfEntries = RTL_NUMBER_OF(MtSupportedAuthCipherPairs);
            List->uTotalNumOfEntries = List->uNumOfEntries;
            RtlCopyMemory(List->AuthCipherPairs, MtSupportedAuthCipherPairs, sizeof(MtSupportedAuthCipherPairs));
            return MtQueryBuffer(Request, Buffer, sizeof(Buffer));
        }

        case OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM:
        case OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM:
        {
            DOT11_CIPHER_ALGORITHM_LIST List;

            RtlZeroMemory(&List, sizeof(List));
            List.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
            List.Header.Revision = DOT11_CIPHER_ALGORITHM_LIST_REVISION_1;
            List.Header.Size = sizeof(List);
            List.uNumOfEntries = 1;
            List.uTotalNumOfEntries = 1;
            List.AlgorithmIds[0] =
                (Request->DATA.QUERY_INFORMATION.Oid == OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM)
                ? Adapter->UnicastCipher
                : Adapter->MulticastCipher;
            return MtQueryBuffer(Request, &List, sizeof(List));
        }

        case OID_DOT11_CIPHER_DEFAULT_KEY_ID:
            return MtQueryUlong(Request, Adapter->DefaultKeyId);

        case OID_DOT11_EXCLUDE_UNENCRYPTED:
        {
            BOOLEAN Exclude = Adapter->ExcludeUnencrypted;
            return MtQueryBuffer(Request, &Exclude, sizeof(Exclude));
        }

        case OID_DOT11_DESIRED_BSS_TYPE:
            return MtQueryUlong(Request, (ULONG)Adapter->DesiredBssType);

        case OID_DOT11_ENUM_BSS_LIST:
        {
            ULONG Written, Needed;
            NDIS_STATUS Status;

            Status = MtEnumBssList(Adapter,
                                   Request->DATA.QUERY_INFORMATION.InformationBuffer,
                                   Request->DATA.QUERY_INFORMATION.InformationBufferLength,
                                   &Written,
                                   &Needed);
            Request->DATA.QUERY_INFORMATION.BytesWritten = Written;
            Request->DATA.QUERY_INFORMATION.BytesNeeded = Needed;
            return Status;
        }

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

static
NDIS_STATUS
MtOidQuery(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request)
{
    switch (Request->DATA.QUERY_INFORMATION.Oid)
    {
        case OID_GEN_SUPPORTED_LIST:
            return MtQueryBuffer(Request, MtSupportedOids, MtSupportedOidCount * sizeof(NDIS_OID));

        case OID_GEN_HARDWARE_STATUS:
            return MtQueryUlong(Request, Adapter->HardwareReady ? NdisHardwareStatusReady : NdisHardwareStatusNotReady);

        case OID_GEN_MEDIA_SUPPORTED:
        case OID_GEN_MEDIA_IN_USE:
            return MtQueryUlong(Request, NdisMediumNative802_11);

        case OID_GEN_PHYSICAL_MEDIUM:
            return MtQueryUlong(Request, NdisPhysicalMediumNative802_11);

        case OID_GEN_MAXIMUM_FRAME_SIZE:
            return MtQueryUlong(Request, MT_MTU_SIZE);

        case OID_GEN_MAXIMUM_TOTAL_SIZE:
        case OID_GEN_TRANSMIT_BLOCK_SIZE:
        case OID_GEN_RECEIVE_BLOCK_SIZE:
        case OID_GEN_CURRENT_LOOKAHEAD:
        case OID_GEN_MAXIMUM_LOOKAHEAD:
            return MtQueryUlong(Request, MT_MAX_80211_FRAME);

        case OID_GEN_TRANSMIT_BUFFER_SPACE:
            return MtQueryUlong(Request, MT_MAX_80211_FRAME * MT_TX_QUEUE_DEPTH);

        case OID_GEN_RECEIVE_BUFFER_SPACE:
            return MtQueryUlong(Request, MT_MAX_80211_FRAME * MT_RX_QUEUE_DEPTH);

        case OID_GEN_VENDOR_ID:
            return MtQueryUlong(Request,
                                ((ULONG)Adapter->PermanentAddress[0] << 16) |
                                    ((ULONG)Adapter->PermanentAddress[1] << 8) |
                                    Adapter->PermanentAddress[2]);

        case OID_GEN_VENDOR_DESCRIPTION:
        {
            static const CHAR Description[] = "MediaTek MT7668 Wireless LAN SDIO Adapter";
            return MtQueryBuffer(Request, Description, sizeof(Description));
        }

        case OID_GEN_VENDOR_DRIVER_VERSION:
            return MtQueryUlong(Request, 0x00000100);

        case OID_GEN_DRIVER_VERSION:
        {
            USHORT Version = (6 << 8) | 20;
            return MtQueryBuffer(Request, &Version, sizeof(Version));
        }

        case OID_GEN_CURRENT_PACKET_FILTER:
            return MtQueryUlong(Request, Adapter->PacketFilter);

        case OID_GEN_LINK_SPEED:
        {
            ULONG64 Speed = Adapter->LinkSpeed ? Adapter->LinkSpeed : MT_LINK_SPEED_BPS;
            return MtQueryUlong(Request, Adapter->Connected ? (ULONG)(Speed / 100ULL) : 0);
        }

        case OID_GEN_MEDIA_CONNECT_STATUS:
            return MtQueryUlong(Request,
                                Adapter->Connected ? NdisMediaStateConnected : NdisMediaStateDisconnected);

        case OID_GEN_MAXIMUM_SEND_PACKETS:
            return MtQueryUlong(Request, MT_TX_QUEUE_DEPTH);

        case OID_GEN_MAC_OPTIONS:
            return MtQueryUlong(Request,
                                NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA |
                                    NDIS_MAC_OPTION_TRANSFERS_NOT_PEND |
                                    NDIS_MAC_OPTION_NO_LOOPBACK);

        case OID_GEN_XMIT_OK:
            return MtQueryCounter(Request, Adapter->TxOk);

        case OID_GEN_RCV_OK:
            return MtQueryCounter(Request, Adapter->RxOk);

        case OID_GEN_XMIT_ERROR:
            return MtQueryCounter(Request, Adapter->TxError);

        case OID_GEN_RCV_ERROR:
            return MtQueryCounter(Request, Adapter->RxError);

        case OID_GEN_RCV_NO_BUFFER:
            return MtQueryCounter(Request, Adapter->RxNoBuffer);

        default:
            return MtDot11Query(Adapter, Request);
    }
}

static
NDIS_STATUS
MtDot11Set(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request)
{
    PVOID Buffer = Request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength;
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;

    switch (Request->DATA.SET_INFORMATION.Oid)
    {
        case OID_DOT11_CURRENT_PHY_TYPE:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            Adapter->CurrentPhyType = (DOT11_PHY_TYPE)*(PULONG)Buffer;
            break;

        case OID_DOT11_CURRENT_PACKET_FILTER:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            return MtQueueRxFilterRequest(Adapter, Request, *(PULONG)Buffer, Length);

        case OID_DOT11_CURRENT_OPERATION_MODE:
            if (Length < sizeof(DOT11_CURRENT_OPERATION_MODE))
                return NDIS_STATUS_INVALID_LENGTH;
            if (((PDOT11_CURRENT_OPERATION_MODE)Buffer)->uCurrentOpMode != DOT11_OPERATION_MODE_EXTENSIBLE_STATION)
                return NDIS_STATUS_INVALID_DATA;
            Adapter->OperationMode = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;
            break;

        case OID_DOT11_NIC_POWER_STATE:
            if (Length < sizeof(BOOLEAN))
                return NDIS_STATUS_INVALID_LENGTH;
            return MtQueueRadioStateRequest(Adapter, Request, (*(PBOOLEAN)Buffer) ? TRUE : FALSE, Length);

        case OID_DOT11_RTS_THRESHOLD:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            Adapter->RtsThreshold = *(PULONG)Buffer;
            break;

        case OID_DOT11_FRAGMENTATION_THRESHOLD:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            Adapter->FragmentationThreshold = *(PULONG)Buffer;
            break;

        case OID_DOT11_AUTO_CONFIG_ENABLED:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            Adapter->AutoConfigEnabled = *(PULONG)Buffer != 0;
            break;

        case OID_DOT11_BEACON_PERIOD:
        case OID_DOT11_CURRENT_CHANNEL_NUMBER:
        case OID_DOT11_CURRENT_CHANNEL:
        case OID_DOT11_CURRENT_FREQUENCY:
        case OID_DOT11_OPERATIONAL_RATE_SET:
            break;

        case OID_DOT11_FLUSH_BSS_LIST:
            MtFlushBssTable(Adapter);
            break;

        case OID_DOT11_DESIRED_SSID_LIST:
        {
            PDOT11_SSID_LIST List = (PDOT11_SSID_LIST)Buffer;

            if (Length < FIELD_OFFSET(DOT11_SSID_LIST, SSIDs))
                return NDIS_STATUS_INVALID_LENGTH;

            NdisAcquireSpinLock(&Adapter->Lock);
            RtlZeroMemory(&Adapter->DesiredSsid, sizeof(Adapter->DesiredSsid));
            if (List->uNumOfEntries >= 1 &&
                Length >= FIELD_OFFSET(DOT11_SSID_LIST, SSIDs) + sizeof(DOT11_SSID))
            {
                ULONG SsidLen = List->SSIDs[0].uSSIDLength;
                if (SsidLen > DOT11_SSID_MAX_LENGTH)
                    SsidLen = DOT11_SSID_MAX_LENGTH;
                Adapter->DesiredSsid.uSSIDLength = SsidLen;
                if (SsidLen > 0)
                    RtlCopyMemory(Adapter->DesiredSsid.ucSSID, List->SSIDs[0].ucSSID, SsidLen);
            }
            NdisReleaseSpinLock(&Adapter->Lock);
            break;
        }

        case OID_DOT11_DESIRED_BSSID_LIST:
        {
            PDOT11_BSSID_LIST List = (PDOT11_BSSID_LIST)Buffer;

            if (Length < FIELD_OFFSET(DOT11_BSSID_LIST, BSSIDs))
                return NDIS_STATUS_INVALID_LENGTH;

            NdisAcquireSpinLock(&Adapter->Lock);
            Adapter->HasDesiredBssid = FALSE;
            RtlZeroMemory(Adapter->DesiredBssid, MT_ADDRESS_LENGTH);
            if (List->uNumOfEntries >= 1 &&
                Length >= FIELD_OFFSET(DOT11_BSSID_LIST, BSSIDs) + MT_ADDRESS_LENGTH &&
                !MtIsBroadcastOrZeroMac(List->BSSIDs[0]))
            {
                RtlCopyMemory(Adapter->DesiredBssid, List->BSSIDs[0], MT_ADDRESS_LENGTH);
                Adapter->HasDesiredBssid = TRUE;
            }
            NdisReleaseSpinLock(&Adapter->Lock);
            break;
        }

        case OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM:
        {
            PDOT11_AUTH_ALGORITHM_LIST List = (PDOT11_AUTH_ALGORITHM_LIST)Buffer;

            if (Length < FIELD_OFFSET(DOT11_AUTH_ALGORITHM_LIST, AlgorithmIds) + sizeof(DOT11_AUTH_ALGORITHM) ||
                List->uNumOfEntries < 1)
                return NDIS_STATUS_INVALID_LENGTH;
            if (List->AlgorithmIds[0] != DOT11_AUTH_ALGO_80211_OPEN &&
                List->AlgorithmIds[0] != DOT11_AUTH_ALGO_RSNA_PSK &&
                List->AlgorithmIds[0] != DOT11_AUTH_ALGO_WPA_PSK)
                return NDIS_STATUS_NOT_SUPPORTED;
            Adapter->AuthAlgorithm = List->AlgorithmIds[0];
            break;
        }

        case OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM:
        case OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM:
        {
            PDOT11_CIPHER_ALGORITHM_LIST List = (PDOT11_CIPHER_ALGORITHM_LIST)Buffer;

            if (Length < FIELD_OFFSET(DOT11_CIPHER_ALGORITHM_LIST, AlgorithmIds) + sizeof(DOT11_CIPHER_ALGORITHM) ||
                List->uNumOfEntries < 1)
                return NDIS_STATUS_INVALID_LENGTH;
            if (Request->DATA.SET_INFORMATION.Oid == OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM)
                Adapter->UnicastCipher = List->AlgorithmIds[0];
            else
                Adapter->MulticastCipher = List->AlgorithmIds[0];
            break;
        }

        case OID_DOT11_DESIRED_BSS_TYPE:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            if (*(PULONG)Buffer != dot11_BSS_type_infrastructure &&
                *(PULONG)Buffer != dot11_BSS_type_any)
                return NDIS_STATUS_NOT_SUPPORTED;
            Adapter->DesiredBssType = (DOT11_BSS_TYPE)*(PULONG)Buffer;
            break;

        case OID_DOT11_CIPHER_DEFAULT_KEY_ID:
            if (Length < sizeof(ULONG) || *(PULONG)Buffer >= 4)
                return NDIS_STATUS_INVALID_DATA;
            return MtQueueDefaultKeyIdRequest(Adapter, Request, *(PULONG)Buffer, Length);

        case OID_DOT11_EXCLUDE_UNENCRYPTED:
            if (Length < sizeof(BOOLEAN))
                return NDIS_STATUS_INVALID_LENGTH;
            Adapter->ExcludeUnencrypted = *(PBOOLEAN)Buffer ? TRUE : FALSE;
            break;

        case OID_DOT11_PRIVACY_EXEMPTION_LIST:
        {
            PDOT11_PRIVACY_EXEMPTION_LIST List = (PDOT11_PRIVACY_EXEMPTION_LIST)Buffer;
            ULONG Count;

            if (Length < FIELD_OFFSET(DOT11_PRIVACY_EXEMPTION_LIST, PrivacyExemptionEntries))
                return NDIS_STATUS_INVALID_LENGTH;
            Count = List->uNumOfEntries;
            if (Count > MT_MAX_PRIVACY_EXEMPTIONS)
                Count = MT_MAX_PRIVACY_EXEMPTIONS;
            if (Length < FIELD_OFFSET(DOT11_PRIVACY_EXEMPTION_LIST, PrivacyExemptionEntries) +
                         Count * sizeof(DOT11_PRIVACY_EXEMPTION))
                return NDIS_STATUS_INVALID_LENGTH;

            NdisAcquireSpinLock(&Adapter->Lock);
            Adapter->PrivacyExemptionCount = Count;
            if (Count > 0)
            {
                RtlCopyMemory(Adapter->PrivacyExemptions,
                              List->PrivacyExemptionEntries,
                              Count * sizeof(DOT11_PRIVACY_EXEMPTION));
            }
            NdisReleaseSpinLock(&Adapter->Lock);
            break;
        }

        case OID_DOT11_CIPHER_DEFAULT_KEY:
            Status = MtSetDefaultKeyOid(Adapter, Request, Buffer, Length);
            break;

        case OID_DOT11_CIPHER_KEY_MAPPING_KEY:
            Status = MtSetKeyMappingKeyOid(Adapter, Request, Buffer, Length);
            break;

        case OID_DOT11_SCAN_REQUEST:
            Status = MtQueueScanRequest(Adapter, Request, Buffer, Length);
            break;

        case OID_DOT11_CONNECT_REQUEST:
            Status = MtQueueConnectRequest(Adapter, Request, Length);
            break;

        case OID_DOT11_DISCONNECT_REQUEST:
            Status = MtQueueDisconnectRequest(Adapter, Request, Length);
            break;

        case OID_DOT11_RESET_REQUEST:
        {
            BOOLEAN ResetMib = FALSE;
            if (Buffer && Length >= sizeof(DOT11_RESET_REQUEST))
                ResetMib = ((PDOT11_RESET_REQUEST)Buffer)->bSetDefaultMIB;
            Status = MtQueueResetRequest(Adapter, Request, ResetMib, Length);
            break;
        }

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }

    if (Status == NDIS_STATUS_SUCCESS)
        Request->DATA.SET_INFORMATION.BytesRead = Length;
    return Status;
}

static
NDIS_STATUS
MtOidSet(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request)
{
    PVOID Buffer = Request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength;

    switch (Request->DATA.SET_INFORMATION.Oid)
    {
        case OID_GEN_CURRENT_PACKET_FILTER:
            if (Length < sizeof(ULONG))
            {
                Request->DATA.SET_INFORMATION.BytesNeeded = sizeof(ULONG);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            return MtQueueRxFilterRequest(Adapter, Request, *(PULONG)Buffer, sizeof(ULONG));

        case OID_GEN_CURRENT_LOOKAHEAD:
            if (Length < sizeof(ULONG))
            {
                Request->DATA.SET_INFORMATION.BytesNeeded = sizeof(ULONG);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            Request->DATA.SET_INFORMATION.BytesRead = sizeof(ULONG);
            return NDIS_STATUS_SUCCESS;

        case OID_GEN_NETWORK_LAYER_ADDRESSES:
        case OID_PNP_SET_POWER:
        case OID_PNP_ADD_WAKE_UP_PATTERN:
        case OID_PNP_REMOVE_WAKE_UP_PATTERN:
            Request->DATA.SET_INFORMATION.BytesRead = Length;
            return NDIS_STATUS_SUCCESS;

        default:
            return MtDot11Set(Adapter, Request);
    }
}

static
NDIS_STATUS
MtOidMethod(
    _In_ PMT_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request)
{
    switch (Request->DATA.METHOD_INFORMATION.Oid)
    {
        case OID_DOT11_ENUM_BSS_LIST:
        {
            ULONG Written, Needed;
            NDIS_STATUS Status;

            Status = MtEnumBssList(Adapter,
                                   Request->DATA.METHOD_INFORMATION.InformationBuffer,
                                   Request->DATA.METHOD_INFORMATION.OutputBufferLength,
                                   &Written,
                                   &Needed);
            Request->DATA.METHOD_INFORMATION.BytesWritten = Written;
            Request->DATA.METHOD_INFORMATION.BytesNeeded = Needed;
            return Status;
        }

        case OID_DOT11_SCAN_REQUEST:
            Request->DATA.METHOD_INFORMATION.BytesWritten = 0;
            return MtQueueScanRequest(Adapter,
                                      Request,
                                      Request->DATA.METHOD_INFORMATION.InformationBuffer,
                                      Request->DATA.METHOD_INFORMATION.InputBufferLength);

        case OID_DOT11_CONNECT_REQUEST:
            Request->DATA.METHOD_INFORMATION.BytesWritten = 0;
            return MtQueueConnectRequest(Adapter,
                                         Request,
                                         Request->DATA.METHOD_INFORMATION.InputBufferLength);

        case OID_DOT11_DISCONNECT_REQUEST:
            Request->DATA.METHOD_INFORMATION.BytesWritten = 0;
            return MtQueueDisconnectRequest(Adapter,
                                            Request,
                                            Request->DATA.METHOD_INFORMATION.InputBufferLength);

        case OID_DOT11_RESET_REQUEST:
        {
            BOOLEAN ResetMib = FALSE;

            if (Request->DATA.METHOD_INFORMATION.InformationBuffer &&
                Request->DATA.METHOD_INFORMATION.InputBufferLength >= sizeof(DOT11_RESET_REQUEST))
            {
                ResetMib = ((PDOT11_RESET_REQUEST)Request->DATA.METHOD_INFORMATION.InformationBuffer)->bSetDefaultMIB;
            }

            return MtQueueResetRequest(Adapter,
                                       Request,
                                       ResetMib,
                                       Request->DATA.METHOD_INFORMATION.InputBufferLength);
        }

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

NDIS_STATUS
NTAPI
MtMiniportOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_OID_REQUEST OidRequest)
{
    PMT_ADAPTER Adapter = (PMT_ADAPTER)MiniportAdapterContext;

    switch (OidRequest->RequestType)
    {
        case NdisRequestQueryInformation:
        case NdisRequestQueryStatistics:
            return MtOidQuery(Adapter, OidRequest);

        case NdisRequestSetInformation:
            return MtOidSet(Adapter, OidRequest);

        case NdisRequestMethod:
            return MtOidMethod(Adapter, OidRequest);

        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}

VOID
NTAPI
MtMiniportCancelOidRequest(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PVOID RequestId)
{
    MtCancelPendingOid((PMT_ADAPTER)MiniportAdapterContext, RequestId);
}
