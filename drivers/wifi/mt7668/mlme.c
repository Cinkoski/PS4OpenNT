/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     PASSIVE_LEVEL HIF worker, M6 scanning/BSS cache, and M7 MLME/connection FSM
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 */

#include "mt7668.h"

#define MT_SCAN_TIMEOUT_MS          8000ULL
#define MT_CHPRIV_TIMEOUT_MS        1500ULL
#define MT_CHPRIV_MAX_RETRIES       2
#define MT_MGMT_RETRY_MS            500ULL
#define MT_MGMT_MAX_RETRIES         3
#define MT_CONN_FAST_POLL_WINDOW_MS 200ULL
#define MT_IDLE_SPIN_POLLS          8
#define MT_IDLE_SPIN_US             25
#define MT_ACTIVE_TIMER_RESOLUTION  10000 /* 1 ms in 100 ns units */
#define MT_100NS_PER_MS             10000ULL

static const UCHAR MtBroadcastMac[MT_ADDRESS_LENGTH] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static const UCHAR MtZeroMac[MT_ADDRESS_LENGTH]      = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
static const UCHAR MtRsnOui[3]                       = {0x00, 0x0F, 0xAC};
static const UCHAR MtWpaOui[3]                       = {0x00, 0x50, 0xF2};

static const UCHAR Mt5GNonDfsChannels[] = {36, 40, 44, 48, 149, 153, 157, 161, 165};

static __inline USHORT MtReadLe16(_In_ const UCHAR *p)
{
    return (USHORT)((USHORT)p[0] | ((USHORT)p[1] << 8));
}

static __inline ULONG MtReadLe32(_In_ const UCHAR *p)
{
    return (ULONG)p[0] | ((ULONG)p[1] << 8) | ((ULONG)p[2] << 16) | ((ULONG)p[3] << 24);
}

static __inline ULONGLONG MtReadLe64(_In_ const UCHAR *p)
{
    return (ULONGLONG)MtReadLe32(p) | ((ULONGLONG)MtReadLe32(p + 4) << 32);
}

static __inline VOID MtWriteLe16(_Out_writes_bytes_(2) UCHAR *p, _In_ USHORT v)
{
    p[0] = (UCHAR)(v & 0xFF);
    p[1] = (UCHAR)(v >> 8);
}

ULONG
MtChannelToFreqMHz(
    _In_ UCHAR Channel,
    _In_ UCHAR Band)
{
    if (Band == MT_BAND_5G || Channel > 14)
        return 5000UL + (ULONG)Channel * 5UL;
    if (Channel == 14)
        return 2484UL;
    if (Channel >= 1 && Channel <= 13)
        return 2407UL + (ULONG)Channel * 5UL;
    return 2412UL;
}

static
UCHAR
MtRssiToLinkQuality(
    _In_ LONG Rssi)
{
    if (Rssi <= -100)
        return 0;
    if (Rssi >= -50)
        return 100;
    return (UCHAR)((Rssi + 100) * 2);
}

static
BOOLEAN
MtMacEqual(
    _In_reads_bytes_(MT_ADDRESS_LENGTH) const UCHAR *A,
    _In_reads_bytes_(MT_ADDRESS_LENGTH) const UCHAR *B)
{
    return RtlCompareMemory(A, B, MT_ADDRESS_LENGTH) == MT_ADDRESS_LENGTH;
}

static
VOID
MtFormatSsid(
    _In_reads_bytes_(Len) const UCHAR *Ssid,
    _In_ ULONG Len,
    _Out_writes_z_(DOT11_SSID_MAX_LENGTH + 1) PCHAR Out)
{
    ULONG i;

    if (Len > DOT11_SSID_MAX_LENGTH)
        Len = DOT11_SSID_MAX_LENGTH;
    for (i = 0; i < Len; i++)
        Out[i] = (Ssid[i] >= 0x20 && Ssid[i] <= 0x7E) ? (CHAR)Ssid[i] : '?';
    Out[Len] = '\0';
}

/* ============================================================================
 * NDIS Native 802.11 status indications
 * ========================================================================== */

static
VOID
MtIndicateScanConfirm(
    _In_ PMT_ADAPTER Adapter,
    _In_ NDIS_STATUS Status)
{
    DOT11_STATUS_INDICATION Ind;

    RtlZeroMemory(&Ind, sizeof(Ind));
    Ind.uStatusType = DOT11_STATUS_SCAN_CONFIRM;
    Ind.ndisStatus = Status;
    MtIndicateStatus(Adapter, NDIS_STATUS_DOT11_SCAN_CONFIRM, &Ind, sizeof(Ind));
}

static
VOID
MtIndicateConnectionStart(
    _In_ PMT_ADAPTER Adapter)
{
    DOT11_CONNECTION_START_PARAMETERS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Revision = DOT11_CONNECTION_START_PARAMETERS_REVISION_1;
    Params.Header.Size = sizeof(Params);
    Params.BSSType = dot11_BSS_type_infrastructure;
    MtIndicateStatus(Adapter, NDIS_STATUS_DOT11_CONNECTION_START, &Params, sizeof(Params));
}

static
VOID
MtIndicateAssociationStart(
    _In_ PMT_ADAPTER Adapter,
    _In_ const MT_BSS_ENTRY *Bss)
{
    DOT11_ASSOCIATION_START_PARAMETERS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Revision = DOT11_ASSOCIATION_START_PARAMETERS_REVISION_1;
    Params.Header.Size = sizeof(Params);
    RtlCopyMemory(Params.MacAddr, Bss->Bssid, MT_ADDRESS_LENGTH);
    Params.SSID.uSSIDLength = min(Bss->SsidLen, (ULONG)DOT11_SSID_MAX_LENGTH);
    if (Params.SSID.uSSIDLength > 0)
        RtlCopyMemory(Params.SSID.ucSSID, Bss->Ssid, Params.SSID.uSSIDLength);
    MtIndicateStatus(Adapter, NDIS_STATUS_DOT11_ASSOCIATION_START, &Params, sizeof(Params));
}

static
VOID
MtIndicateAssociationCompletion(
    _In_ PMT_ADAPTER Adapter,
    _In_ const MT_BSS_ENTRY *Bss,
    _In_ DOT11_ASSOC_STATUS AssocStatus)
{
    ULONG PhyOffset, ReqOffset, RespOffset, TotalSize;
    PUCHAR Buf;
    PDOT11_ASSOCIATION_COMPLETION_PARAMETERS Params;
    ULONG ActivePhyId = 0;

    PhyOffset = sizeof(DOT11_ASSOCIATION_COMPLETION_PARAMETERS);
    ReqOffset = PhyOffset + sizeof(ULONG);
    RespOffset = ReqOffset + ((AssocStatus == DOT11_ASSOC_STATUS_SUCCESS) ? Adapter->AssocReqBodyLen : 0);
    TotalSize = RespOffset + ((AssocStatus == DOT11_ASSOC_STATUS_SUCCESS) ? Adapter->AssocRespBodyLen : 0);

    Buf = MtAllocate(TotalSize);
    if (!Buf)
        return;

    Params = (PDOT11_ASSOCIATION_COMPLETION_PARAMETERS)Buf;
    Params->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params->Header.Revision = DOT11_ASSOCIATION_COMPLETION_PARAMETERS_REVISION_1;
    Params->Header.Size = sizeof(DOT11_ASSOCIATION_COMPLETION_PARAMETERS);
    RtlCopyMemory(Params->MacAddr, Bss->Bssid, MT_ADDRESS_LENGTH);
    Params->uStatus = AssocStatus;
    Params->AuthAlgo = Adapter->AuthAlgorithm;
    Params->UnicastCipher = Adapter->UnicastCipher;
    Params->MulticastCipher = Adapter->MulticastCipher;
    Params->uActivePhyListOffset = PhyOffset;
    Params->uActivePhyListSize = sizeof(ULONG);
    Params->bPortAuthorized = (AssocStatus == DOT11_ASSOC_STATUS_SUCCESS &&
                               Adapter->AuthAlgorithm == DOT11_AUTH_ALGO_80211_OPEN)
                              ? TRUE : FALSE;
    Params->DSInfo = DOT11_DS_CHANGED;
    RtlCopyMemory(Buf + PhyOffset, &ActivePhyId, sizeof(ULONG));

    if (AssocStatus == DOT11_ASSOC_STATUS_SUCCESS)
    {
        if (Adapter->AssocReqBodyLen > 0)
        {
            Params->uAssocReqOffset = ReqOffset;
            Params->uAssocReqSize = Adapter->AssocReqBodyLen;
            RtlCopyMemory(Buf + ReqOffset, Adapter->AssocReqBody, Adapter->AssocReqBodyLen);
        }
        if (Adapter->AssocRespBodyLen > 0)
        {
            Params->uAssocRespOffset = RespOffset;
            Params->uAssocRespSize = Adapter->AssocRespBodyLen;
            RtlCopyMemory(Buf + RespOffset, Adapter->AssocRespBody, Adapter->AssocRespBodyLen);
        }
    }

    MtIndicateStatus(Adapter, NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION, Buf, TotalSize);
    MtFree(Buf);
}

static
VOID
MtIndicateConnectionCompletion(
    _In_ PMT_ADAPTER Adapter,
    _In_ DOT11_ASSOC_STATUS ConnStatus)
{
    DOT11_CONNECTION_COMPLETION_PARAMETERS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Revision = DOT11_CONNECTION_COMPLETION_PARAMETERS_REVISION_1;
    Params.Header.Size = sizeof(Params);
    Params.uStatus = ConnStatus;
    MtIndicateStatus(Adapter, NDIS_STATUS_DOT11_CONNECTION_COMPLETION, &Params, sizeof(Params));
}

static
VOID
MtIndicateDisassociation(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(MT_ADDRESS_LENGTH) const UCHAR *PeerAddr,
    _In_ DOT11_ASSOC_STATUS Reason)
{
    DOT11_DISASSOCIATION_PARAMETERS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Revision = DOT11_DISASSOCIATION_PARAMETERS_REVISION_1;
    Params.Header.Size = sizeof(Params);
    RtlCopyMemory(Params.MacAddr, PeerAddr, MT_ADDRESS_LENGTH);
    Params.uReason = Reason;
    MtIndicateStatus(Adapter, NDIS_STATUS_DOT11_DISASSOCIATION, &Params, sizeof(Params));
}

static
VOID
MtIndicateLinkQuality(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(MT_ADDRESS_LENGTH) const UCHAR *PeerAddr,
    _In_ LONG Rssi)
{
    struct
    {
        DOT11_LINK_QUALITY_PARAMETERS Header;
        DOT11_LINK_QUALITY_ENTRY Entry;
    } Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Header.Revision = DOT11_LINK_QUALITY_PARAMETERS_REVISION_1;
    Params.Header.Header.Size = sizeof(DOT11_LINK_QUALITY_PARAMETERS);
    Params.Header.uLinkQualityListOffset = sizeof(DOT11_LINK_QUALITY_PARAMETERS);
    Params.Header.uLinkQualityListSize = sizeof(DOT11_LINK_QUALITY_ENTRY);
    RtlCopyMemory(Params.Entry.PeerMacAddr, PeerAddr, MT_ADDRESS_LENGTH);
    Params.Entry.ucLinkQuality = MtRssiToLinkQuality(Rssi);
    MtIndicateStatus(Adapter, NDIS_STATUS_DOT11_LINK_QUALITY, &Params, sizeof(Params));
}

static
VOID
MtIndicatePhyStateChanged(
    _In_ PMT_ADAPTER Adapter,
    _In_ BOOLEAN RadioOn)
{
    DOT11_PHY_STATE_PARAMETERS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Params.Header.Revision = DOT11_PHY_STATE_PARAMETERS_REVISION_1;
    Params.Header.Size = sizeof(Params);
    Params.uPhyId = 0;
    Params.bHardwarePhyState = TRUE;
    Params.bSoftwarePhyState = RadioOn ? TRUE : FALSE;
    MtIndicateStatus(Adapter, NDIS_STATUS_DOT11_PHY_STATE_CHANGED, &Params, sizeof(Params));
}

VOID
MtIndicateLinkState(
    _In_ PMT_ADAPTER Adapter,
    _In_ BOOLEAN Connected)
{
    NDIS_LINK_STATE State;

    RtlZeroMemory(&State, sizeof(State));
    State.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    State.Header.Revision = NDIS_LINK_STATE_REVISION_1;
    State.Header.Size = sizeof(State);
    State.MediaConnectState = Connected ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    State.MediaDuplexState = MediaDuplexStateHalf;
    State.XmitLinkSpeed = Connected ? Adapter->LinkSpeed : NDIS_LINK_SPEED_UNKNOWN;
    State.RcvLinkSpeed = Connected ? Adapter->LinkSpeed : NDIS_LINK_SPEED_UNKNOWN;
    State.PauseFunctions = NdisPauseFunctionsUnsupported;
    MtIndicateStatus(Adapter, NDIS_STATUS_LINK_STATE, &State, sizeof(State));
}

/* ============================================================================
 * M6: IE parsing and BSS cache management
 * ========================================================================== */

VOID
MtFlushBssTable(
    _In_ PMT_ADAPTER Adapter)
{
    ULONG i;

    NdisAcquireSpinLock(&Adapter->Lock);
    for (i = 0; i < MT_MAX_BSS_ENTRIES; i++)
    {
        if (Adapter->Connected && Adapter->BssTable[i].Valid &&
            MtMacEqual(Adapter->BssTable[i].Bssid, Adapter->ActiveBssid))
            continue;
        Adapter->BssTable[i].Valid = FALSE;
    }
    NdisReleaseSpinLock(&Adapter->Lock);
}

static
UCHAR
MtMapOuiCipher(
    _In_reads_bytes_(4) const UCHAR *Suite,
    _In_reads_bytes_(3) const UCHAR *Oui)
{
    if (RtlCompareMemory(Suite, Oui, 3) != 3)
        return MT_CIPHER_NONE;
    switch (Suite[3])
    {
        case 2: return MT_CIPHER_TKIP;
        case 4: return MT_CIPHER_CCMP;
        default: return MT_CIPHER_NONE;
    }
}

static
VOID
MtParseRsnBody(
    _In_reads_bytes_(Len) const UCHAR *Body,
    _In_ ULONG Len,
    _In_reads_bytes_(3) const UCHAR *Oui,
    _Out_ PUCHAR GroupCipher,
    _Out_ PUCHAR PairwiseMask,
    _Out_ PUCHAR AkmMask)
{
    ULONG Pos = 0;
    USHORT Count, i;

    *GroupCipher = MT_CIPHER_CCMP;
    *PairwiseMask = 0;
    *AkmMask = 0;

    if (Len < 2)
        return;
    if (MtReadLe16(Body) != 1)
        return;
    Pos = 2;

    if (Pos + 4 > Len)
        return;
    *GroupCipher = MtMapOuiCipher(Body + Pos, Oui);
    Pos += 4;

    if (Pos + 2 > Len)
        return;
    Count = MtReadLe16(Body + Pos);
    Pos += 2;
    for (i = 0; i < Count && Pos + 4 <= Len; i++, Pos += 4)
    {
        UCHAR C = MtMapOuiCipher(Body + Pos, Oui);
        if (C == MT_CIPHER_TKIP)
            *PairwiseMask |= MT_CIPHER_MASK_TKIP;
        else if (C == MT_CIPHER_CCMP)
            *PairwiseMask |= MT_CIPHER_MASK_CCMP;
    }

    if (Pos + 2 > Len)
        return;
    Count = MtReadLe16(Body + Pos);
    Pos += 2;
    for (i = 0; i < Count && Pos + 4 <= Len; i++, Pos += 4)
    {
        if (RtlCompareMemory(Body + Pos, Oui, 3) == 3)
        {
            if (Body[Pos + 3] == 1)
                *AkmMask |= MT_AKM_MASK_8021X;
            else if (Body[Pos + 3] == 2)
                *AkmMask |= MT_AKM_MASK_PSK;
        }
    }
}

/* Access points hide their SSID with a zero length or with NUL bytes in its place */
static
BOOLEAN
MtIsHiddenSsid(
    _In_reads_bytes_(Length) const UCHAR *Ssid,
    _In_ ULONG Length)
{
    ULONG i;

    for (i = 0; i < Length; i++)
    {
        if (Ssid[i] != 0)
            return FALSE;
    }
    return TRUE;
}

static
VOID
MtParseBeaconIes(
    _Inout_ PMT_BSS_ENTRY Entry,
    _In_reads_bytes_(IeLen) const UCHAR *Ies,
    _In_ ULONG IeLen,
    _In_ BOOLEAN IsProbeResp)
{
    ULONG Pos = 0;

    Entry->HasWmm = FALSE;
    Entry->HasHt = FALSE;
    Entry->HasRsn = FALSE;
    Entry->HasWpa = FALSE;
    Entry->RsnGroupCipher = MT_CIPHER_NONE;
    Entry->RsnPairwiseMask = 0;
    Entry->RsnAkmMask = 0;
    Entry->WpaGroupCipher = MT_CIPHER_NONE;
    Entry->WpaPairwiseMask = 0;
    Entry->WpaAkmMask = 0;

    while (Pos + 2 <= IeLen)
    {
        UCHAR Id = Ies[Pos];
        UCHAR Len = Ies[Pos + 1];
        const UCHAR *Val = Ies + Pos + 2;

        if (Pos + 2 + Len > IeLen)
            break;

        switch (Id)
        {
            case IEEE80211_IE_SSID:
                if (Len <= DOT11_SSID_MAX_LENGTH)
                {
                    BOOLEAN Hidden = MtIsHiddenSsid(Val, Len);

                    /* Never wipe a known SSID with a hidden beacon SSID */
                    if (!Hidden || !Entry->Valid || IsProbeResp)
                    {
                        if (!Hidden)
                        {
                            RtlCopyMemory(Entry->Ssid, Val, Len);
                            Entry->SsidLen = Len;
                        }
                        else if (!Entry->Valid)
                        {
                            Entry->SsidLen = 0;
                        }
                    }
                }
                break;

            case IEEE80211_IE_DS_PARAM:
                if (Len >= 1 && Val[0] >= 1 && Val[0] <= 14)
                {
                    Entry->Channel = Val[0];
                    Entry->Band = MT_BAND_2G4;
                }
                break;

            case IEEE80211_IE_TIM:
                if (Len >= 2 && Val[1] > 0)
                    Entry->DtimPeriod = Val[1];
                break;

            case IEEE80211_IE_HT_CAP:
                if (Len >= 26)
                {
                    Entry->HasHt = TRUE;
                    Entry->HtCapInfo = MtReadLe16(Val);
                    Entry->AmpduParam = Val[2];
                }
                break;

            case IEEE80211_IE_RSN:
                Entry->HasRsn = TRUE;
                MtParseRsnBody(Val, Len, MtRsnOui,
                               &Entry->RsnGroupCipher,
                               &Entry->RsnPairwiseMask,
                               &Entry->RsnAkmMask);
                break;

            case IEEE80211_IE_VENDOR:
                if (Len >= 4 && RtlCompareMemory(Val, MtWpaOui, 3) == 3)
                {
                    if (Val[3] == 2)
                    {
                        Entry->HasWmm = TRUE;
                    }
                    else if (Val[3] == 1 && Len >= 6)
                    {
                        Entry->HasWpa = TRUE;
                        MtParseRsnBody(Val + 4, Len - 4, MtWpaOui,
                                       &Entry->WpaGroupCipher,
                                       &Entry->WpaPairwiseMask,
                                       &Entry->WpaAkmMask);
                    }
                }
                break;
        }

        Pos += 2 + Len;
    }
}

static
VOID
MtHandleBeaconOrProbeResp(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(FrameLen) const UCHAR *Frame,
    _In_ ULONG FrameLen,
    _In_ UCHAR Channel,
    _In_ UCHAR Band,
    _In_ UCHAR Rcpi,
    _In_ LONG Rssi,
    _In_ BOOLEAN IsProbeResp)
{
    const UCHAR *Bssid;
    const UCHAR *Body;
    ULONG BodyLen, IeLen;
    ULONGLONG Now;
    ULONG i, Slot = MT_MAX_BSS_ENTRIES, OldestSlot = 0;
    ULONGLONG OldestTime = MAXULONGLONG;
    PMT_BSS_ENTRY Entry;

    if (FrameLen < MT_DOT11_HDR_LEN + 12)
        return;

    Bssid = Frame + 16;
    if (MtMacEqual(Bssid, MtZeroMac) || MtMacEqual(Bssid, MtBroadcastMac))
        return;

    Body = Frame + MT_DOT11_HDR_LEN;
    BodyLen = FrameLen - MT_DOT11_HDR_LEN;
    IeLen = BodyLen - 12;
    Now = KeQueryInterruptTime();

    if (Adapter->ScanInProgress)
        Adapter->ScanRxMgmtCount++;

    /* Track RSSI of currently connected AP from its beacons */
    if (Adapter->Connected && MtMacEqual(Bssid, Adapter->ActiveBssid))
        Adapter->LastRssi = Rssi;

    NdisAcquireSpinLock(&Adapter->Lock);

    for (i = 0; i < MT_MAX_BSS_ENTRIES; i++)
    {
        if (Adapter->BssTable[i].Valid && MtMacEqual(Adapter->BssTable[i].Bssid, Bssid))
        {
            Slot = i;
            break;
        }
        if (!Adapter->BssTable[i].Valid && Slot == MT_MAX_BSS_ENTRIES)
        {
            Slot = i;
        }
        else if (Adapter->BssTable[i].Valid)
        {
            if (Adapter->Connected && MtMacEqual(Adapter->BssTable[i].Bssid, Adapter->ActiveBssid))
                continue;
            if (Adapter->BssTable[i].HostTimestamp < OldestTime)
            {
                OldestTime = Adapter->BssTable[i].HostTimestamp;
                OldestSlot = i;
            }
        }
    }

    if (Slot == MT_MAX_BSS_ENTRIES)
        Slot = OldestSlot;

    Entry = &Adapter->BssTable[Slot];
    if (!Entry->Valid || !MtMacEqual(Entry->Bssid, Bssid))
    {
        RtlZeroMemory(Entry, sizeof(*Entry));
        RtlCopyMemory(Entry->Bssid, Bssid, MT_ADDRESS_LENGTH);
        Entry->DtimPeriod = 1;
    }

    Entry->Timestamp = MtReadLe64(Body);
    Entry->BeaconInterval = MtReadLe16(Body + 8);
    if (Entry->BeaconInterval == 0)
        Entry->BeaconInterval = 100;
    Entry->Capability = MtReadLe16(Body + 10);
    if (Channel > 0)
    {
        Entry->Channel = Channel;
        Entry->Band = Band;
    }
    Entry->Rcpi = Rcpi;
    Entry->Rssi = Rssi;
    Entry->HostTimestamp = Now;

    MtParseBeaconIes(Entry, Body + 12, IeLen, IsProbeResp);

    /* Preserve full IEs from a Probe Response over a hidden-SSID Beacon */
    if (IeLen > 0)
    {
        BOOLEAN IncomingHiddenBeacon = (!IsProbeResp && Entry->Valid && Entry->SsidLen > 0 &&
                                        IeLen >= 2 && Body[12] == IEEE80211_IE_SSID &&
                                        (ULONG)Body[13] + 2 <= IeLen &&
                                        MtIsHiddenSsid(Body + 14, Body[13]));
        if (!IncomingHiddenBeacon)
        {
            ULONG CopyLen = min(IeLen, (ULONG)MT_MAX_BSS_IE_LEN);
            RtlCopyMemory(Entry->IeBuf, Body + 12, CopyLen);
            Entry->IeLen = (USHORT)CopyLen;
        }
    }

    Entry->Valid = TRUE;
    NdisReleaseSpinLock(&Adapter->Lock);
}

static
VOID
MtLogBssSummary(
    _In_ PMT_ADAPTER Adapter)
{
    ULONG i, Count = 0;

    NdisAcquireSpinLock(&Adapter->Lock);
    for (i = 0; i < MT_MAX_BSS_ENTRIES; i++)
    {
        if (Adapter->BssTable[i].Valid)
            Count++;
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    MtLog("scan done: %lu mgmt frames, %lu unique BSSes", Adapter->ScanRxMgmtCount, Count);

    for (i = 0; i < MT_MAX_BSS_ENTRIES; i++)
    {
        MT_BSS_ENTRY Snap;
        CHAR SsidStr[DOT11_SSID_MAX_LENGTH + 1];
        PCSTR SecStr;

        NdisAcquireSpinLock(&Adapter->Lock);
        if (!Adapter->BssTable[i].Valid)
        {
            NdisReleaseSpinLock(&Adapter->Lock);
            continue;
        }
        Snap = Adapter->BssTable[i];
        NdisReleaseSpinLock(&Adapter->Lock);

        MtFormatSsid(Snap.Ssid, Snap.SsidLen, SsidStr);
        if (Snap.HasRsn)
            SecStr = (Snap.RsnAkmMask & MT_AKM_MASK_PSK) ? "WPA2-PSK" : "WPA2";
        else if (Snap.HasWpa)
            SecStr = (Snap.WpaAkmMask & MT_AKM_MASK_PSK) ? "WPA-PSK" : "WPA";
        else if (Snap.Capability & 0x0010)
            SecStr = "WEP";
        else
            SecStr = "Open";

        DbgPrint("mt7668:   BSS[%02lu] '%s' %02x:%02x:%02x:%02x:%02x:%02x ch=%u rssi=%ld %s\n",
                 i, SsidStr[0] ? SsidStr : "<hidden>",
                 Snap.Bssid[0], Snap.Bssid[1], Snap.Bssid[2],
                 Snap.Bssid[3], Snap.Bssid[4], Snap.Bssid[5],
                 Snap.Channel, Snap.Rssi, SecStr);
    }
}

/* ============================================================================
 * M6: Scan command start / cancel / completion
 * ========================================================================== */

static
NTSTATUS
MtStartScanCmd(
    _In_ PMT_ADAPTER Adapter,
    _In_ BOOLEAN HasSsid,
    _In_reads_bytes_opt_(SsidLen) const UCHAR *Ssid,
    _In_ ULONG SsidLen)
{
    MT_CMD_SCAN_REQ_V2 Req;
    ULONG ChIdx = 0, i;
    NTSTATUS Status;

    RtlZeroMemory(&Req, sizeof(Req));
    Req.SeqNum = ++Adapter->ScanSeq;
    Req.BssIndex = MT_AIS_BSS_INDEX;
    Req.ScanType = MT_SCAN_TYPE_ACTIVE;
    Req.NumProbeReq = 2;
    Req.ProbeDelayTime = 0;
    Req.ChannelDwellTime = 60;
    Req.TimeoutValue = 0;

    if (HasSsid && Ssid && SsidLen > 0 && SsidLen <= DOT11_SSID_MAX_LENGTH)
    {
        Req.SsidType = MT_SCAN_SSID_WILDCARD | MT_SCAN_SSID_SPECIFIED;
        Req.SsidNum = 1;
        Req.Ssid[0].SsidLen = SsidLen;
        RtlCopyMemory(Req.Ssid[0].Ssid, Ssid, SsidLen);
    }
    else
    {
        Req.SsidType = MT_SCAN_SSID_WILDCARD;
        Req.SsidNum = 0;
    }

    Req.ChannelType = MT_SCAN_CHANNEL_SPECIFIED;
    for (i = 1; i <= 13 && ChIdx < 32; i++)
    {
        Req.ChannelList[ChIdx].Band = MT_BAND_2G4;
        Req.ChannelList[ChIdx].ChannelNum = (UCHAR)i;
        ChIdx++;
    }
    if (!Adapter->Disable5G)
    {
        for (i = 0; i < RTL_NUMBER_OF(Mt5GNonDfsChannels) && ChIdx < 32; i++)
        {
            Req.ChannelList[ChIdx].Band = MT_BAND_5G;
            Req.ChannelList[ChIdx].ChannelNum = Mt5GNonDfsChannels[i];
            ChIdx++;
        }
    }
    Req.ChannelListNum = (UCHAR)ChIdx;
    Req.IeLen = 0;

    Adapter->ScanInProgress = TRUE;
    Adapter->ScanStartTime = KeQueryInterruptTime();
    Adapter->ScanRxMgmtCount = 0;

    MtLog("scan start: seq=%u channels=%lu (5G=%s)",
          Req.SeqNum, ChIdx, Adapter->Disable5G ? "off" : "on");

    Status = MtSendFwCmd(Adapter,
                         CMD_ID_SCAN_REQ_V2,
                         TRUE,
                         &Req,
                         FIELD_OFFSET(MT_CMD_SCAN_REQ_V2, Ie));
    if (!NT_SUCCESS(Status))
    {
        Adapter->ScanInProgress = FALSE;
        MtLog("CMD_ID_SCAN_REQ_V2 failed 0x%08lx", Status);
    }
    return Status;
}

static
VOID
MtSendScanCancel(
    _In_ PMT_ADAPTER Adapter)
{
    MT_CMD_SCAN_CANCEL Cancel;
    NTSTATUS Status;

    RtlZeroMemory(&Cancel, sizeof(Cancel));
    Cancel.SeqNum = Adapter->ScanSeq;
    Status = MtSendFwCmd(Adapter, CMD_ID_SCAN_CANCEL, TRUE, &Cancel, sizeof(Cancel));
    if (!NT_SUCCESS(Status))
        MtLog("CMD_ID_SCAN_CANCEL failed 0x%08lx", Status);
}

static
VOID
MtCancelScanCmd(
    _In_ PMT_ADAPTER Adapter)
{
    if (!Adapter->ScanInProgress)
        return;

    MtSendScanCancel(Adapter);
    Adapter->ScanInProgress = FALSE;
}

/* Forward declaration for connect-after-prescan */
static VOID MtBeginJoinFromCache(_In_ PMT_ADAPTER Adapter, _In_ BOOLEAN AllowPreScan);

static
VOID
MtFinishScan(
    _In_ PMT_ADAPTER Adapter,
    _In_ NDIS_STATUS Status)
{
    BOOLEAN ForConnect;

    if (!Adapter->ScanInProgress)
        return;

    Adapter->ScanInProgress = FALSE;
    ForConnect = Adapter->ScanForConnect;
    Adapter->ScanForConnect = FALSE;

    if (Status == NDIS_STATUS_SUCCESS)
        MtLogBssSummary(Adapter);

    if (ForConnect)
    {
        if (Adapter->ConnState == MtConnPreScan)
        {
            ASSERT(Adapter->ConnectionStarted);
            if (Status == NDIS_STATUS_SUCCESS)
            {
                MtBeginJoinFromCache(Adapter, FALSE);
            }
            else
            {
                Adapter->ConnState = MtConnIdle;
                Adapter->ConnectionStarted = FALSE;
                MtIndicateConnectionCompletion(Adapter, DOT11_CONNECTION_STATUS_FAILURE);
            }
        }
    }
    else
    {
        MtIndicateScanConfirm(Adapter, Status);
    }
}

/* ============================================================================
 * M7: Firmware programming helpers (CH_PRIVILEGE, STA_REC, BSS_INFO, PM, KEY)
 * ========================================================================== */

static
NTSTATUS
MtSendChPrivilege(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR Channel,
    _In_ UCHAR Band,
    _In_ BOOLEAN Acquire)
{
    MT_CMD_CH_PRIVILEGE Cmd;

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    Cmd.BssIndex = MT_AIS_BSS_INDEX;
    if (Acquire)
    {
        Adapter->ActiveChPrivToken = ++Adapter->ChPrivToken;
        Cmd.TokenId = Adapter->ActiveChPrivToken;
        Cmd.Action = MT_CH_ACTION_REQ;
        Cmd.PrimaryChannel = Channel;
        Cmd.RfSco = 0; /* 20 MHz primary */
        Cmd.RfBand = Band;
        Cmd.RfChannelWidth = 0; /* 20/40 MHz */
        Cmd.ReqType = MT_CH_REQ_TYPE_JOIN;
        Cmd.MaxInterval = 4000;
        Adapter->ChPrivHeld = TRUE;
        Adapter->ChPrivGranted = FALSE;
    }
    else
    {
        if (!Adapter->ChPrivHeld)
            return STATUS_SUCCESS;
        Cmd.TokenId = Adapter->ActiveChPrivToken;
        Cmd.Action = MT_CH_ACTION_ABORT;
        Cmd.PrimaryChannel = Channel;
        Cmd.RfBand = Band;
        Adapter->ChPrivHeld = FALSE;
        Adapter->ChPrivGranted = FALSE;
    }

    return MtSendFwCmd(Adapter, CMD_ID_CH_PRIVILEGE, TRUE, &Cmd, sizeof(Cmd));
}

static
UCHAR
MtMapFwAuthMode(
    _In_ DOT11_AUTH_ALGORITHM Auth)
{
    switch (Auth)
    {
        case DOT11_AUTH_ALGO_RSNA_PSK:
        case DOT11_AUTH_ALGO_RSNA:
            return MT_AUTH_MODE_WPA2_PSK;
        case DOT11_AUTH_ALGO_WPA_PSK:
        case DOT11_AUTH_ALGO_WPA:
            return MT_AUTH_MODE_WPA_PSK;
        default:
            return MT_AUTH_MODE_OPEN;
    }
}

static
UCHAR
MtMapFwEncStatus(
    _In_ DOT11_CIPHER_ALGORITHM Cipher)
{
    switch (Cipher)
    {
        case DOT11_CIPHER_ALGO_CCMP:
            return MT_ENC_CCMP_ENABLED;
        case DOT11_CIPHER_ALGO_TKIP:
            return MT_ENC_TKIP_ENABLED;
        default:
            return MT_ENC_DISABLED;
    }
}

static
NTSTATUS
MtSendStaRecUpdate(
    _In_ PMT_ADAPTER Adapter,
    _In_ const MT_BSS_ENTRY *Bss,
    _In_ UCHAR StaState,
    _In_ USHORT AssocId)
{
    MT_CMD_UPDATE_STA_RECORD Cmd;
    BOOLEAN Is5G = (Bss->Band == MT_BAND_5G);

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    Cmd.StaIndex = MT_AP_STA_INDEX;
    Cmd.StaType = MT_STA_TYPE_LEGACY_AP;
    RtlCopyMemory(Cmd.MacAddr, Bss->Bssid, MT_ADDRESS_LENGTH);
    Cmd.AssocId = AssocId;
    Cmd.ListenInterval = 10;
    Cmd.BssIndex = MT_AIS_BSS_INDEX;

    if (Is5G)
    {
        Cmd.DesiredPhyTypeSet = (UCHAR)(MT_PHY_BIT_OFDM | (Bss->HasHt ? MT_PHY_BIT_HT : 0));
        Cmd.DesiredNonHtRateSet = MT_RATE_SET_OFDM;
        Cmd.BssBasicRateSet = MT_RATE_SET_BASIC_OFDM;
        Cmd.HwDefaultFixedRateCode = MT_RATE_OFDM_6M;
    }
    else
    {
        Cmd.DesiredPhyTypeSet = (UCHAR)(MT_PHY_BIT_HR_DSSS | MT_PHY_BIT_ERP |
                                        (Bss->HasHt ? MT_PHY_BIT_HT : 0));
        Cmd.DesiredNonHtRateSet = MT_RATE_SET_ERP;
        Cmd.BssBasicRateSet = MT_RATE_SET_CCK;
        Cmd.HwDefaultFixedRateCode = MT_RATE_CCK_1M;
    }

    Cmd.IsQoS = Bss->HasWmm ? 1 : 0;
    Cmd.StaState = StaState;

    if (Bss->HasHt)
    {
        Cmd.McsSet = 0xFF;
        Cmd.RxMcsBitmask[0] = 0xFF;
        Cmd.HtCapInfo = Bss->HtCapInfo & 0x016E;
        Cmd.AmpduParam = Bss->AmpduParam;
        Cmd.TxAmpdu = 1;
        Cmd.RxAmpdu = 1;
        Cmd.TxBaSize = 7;
        Cmd.RxBaSize = 7;
    }

    Cmd.Rcpi = Bss->Rcpi ? Bss->Rcpi : 120;
    Cmd.WlanIndex = MT_AP_WLAN_INDEX;
    Cmd.BmcWlanIndex = MT_WTBL_RESERVED_ENTRY;
    Cmd.TxBfPfmuInfo.PfmuId = 0xFFFF; /* Mandatory sentinel for non-TxBF peers */

    return MtSendFwCmd(Adapter, CMD_ID_UPDATE_STA_RECORD, TRUE, &Cmd, sizeof(Cmd));
}

static
NTSTATUS
MtSendRemoveStaRec(
    _In_ PMT_ADAPTER Adapter)
{
    MT_CMD_REMOVE_STA_RECORD Cmd;

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    Cmd.ActionType = 0;
    Cmd.StaIndex = MT_AP_STA_INDEX;
    Cmd.BssIndex = MT_AIS_BSS_INDEX;
    return MtSendFwCmd(Adapter, CMD_ID_REMOVE_STA_RECORD, TRUE, &Cmd, sizeof(Cmd));
}

static
NTSTATUS
MtSendBssInfoUpdate(
    _In_ PMT_ADAPTER Adapter,
    _In_opt_ const MT_BSS_ENTRY *Bss,
    _In_ BOOLEAN Connected)
{
    MT_CMD_SET_BSS_INFO Cmd;
    BOOLEAN Is5G = (Bss && Bss->Band == MT_BAND_5G);

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    Cmd.BssIndex = MT_AIS_BSS_INDEX;
    Cmd.ConnectionState = Connected ? MT_MEDIA_CONNECTED : MT_MEDIA_DISCONNECTED;
    Cmd.CurrentOpMode = MT_OP_MODE_INFRA;
    Cmd.BmcWlanIndex = MT_BMC_WLAN_INDEX;
    Cmd.StaRecIdxOfAp = Connected ? MT_AP_STA_INDEX : MT_STA_REC_INVALID;
    Cmd.DisconnectDetectTh = 20;
    Cmd.Nss = 1;

    if (Bss)
    {
        Cmd.SsidLen = (UCHAR)min(Bss->SsidLen, (ULONG)DOT11_SSID_MAX_LENGTH);
        if (Cmd.SsidLen > 0)
            RtlCopyMemory(Cmd.Ssid, Bss->Ssid, Cmd.SsidLen);
        RtlCopyMemory(Cmd.Bssid, Bss->Bssid, MT_ADDRESS_LENGTH);
        Cmd.IsQbss = Bss->HasWmm ? 1 : 0;

        if (Is5G)
        {
            Cmd.OperationalRateSet = MT_RATE_SET_OFDM;
            Cmd.BssBasicRateSet = MT_RATE_SET_BASIC_OFDM;
            Cmd.HwDefaultFixedRateCode = MT_RATE_OFDM_6M;
            Cmd.NonHtBasicPhyType = MT_PHY_IDX_OFDM;
            Cmd.PhyTypeSet = (UCHAR)(MT_PHY_BIT_OFDM | (Bss->HasHt ? MT_PHY_BIT_HT : 0));
        }
        else
        {
            Cmd.OperationalRateSet = MT_RATE_SET_ERP;
            Cmd.BssBasicRateSet = MT_RATE_SET_CCK;
            Cmd.HwDefaultFixedRateCode = MT_RATE_CCK_1M;
            Cmd.NonHtBasicPhyType = MT_PHY_IDX_ERP;
            Cmd.PhyTypeSet = (UCHAR)(MT_PHY_BIT_HR_DSSS | MT_PHY_BIT_ERP |
                                     (Bss->HasHt ? MT_PHY_BIT_HT : 0));
        }

        Cmd.AuthMode = MtMapFwAuthMode(Adapter->AuthAlgorithm);
        Cmd.EncStatus = MtMapFwEncStatus(Adapter->UnicastCipher);

        Cmd.BssRlmParam.BssIndex = MT_AIS_BSS_INDEX;
        Cmd.BssRlmParam.RfBand = Bss->Band;
        Cmd.BssRlmParam.PrimaryChannel = Bss->Channel;
        Cmd.BssRlmParam.RfSco = 0;
        Cmd.BssRlmParam.UseShortPreamble = (!Is5G && (Bss->Capability & 0x0020)) ? 1 : 0;
        Cmd.BssRlmParam.UseShortSlotTime = (Is5G || (Bss->Capability & 0x0400)) ? 1 : 0;
        Cmd.BssRlmParam.VhtBasicMcsSet = Cmd.BssBasicRateSet;
        Cmd.BssRlmParam.Nss = 1;
    }

    return MtSendFwCmd(Adapter, CMD_ID_SET_BSS_INFO, TRUE, &Cmd, sizeof(Cmd));
}

static
NTSTATUS
MtSendPmBssConnected(
    _In_ PMT_ADAPTER Adapter,
    _In_ const MT_BSS_ENTRY *Bss,
    _In_ USHORT AssocId)
{
    MT_CMD_PM_BSS_CONNECTED Cmd;

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    Cmd.BssIndex = MT_AIS_BSS_INDEX;
    Cmd.DtimPeriod = Bss->DtimPeriod ? Bss->DtimPeriod : 1;
    Cmd.AssocId = AssocId;
    Cmd.BeaconInterval = Bss->BeaconInterval ? Bss->BeaconInterval : 100;
    return MtSendFwCmd(Adapter, CMD_ID_INDICATE_PM_BSS_CONN, TRUE, &Cmd, sizeof(Cmd));
}

static
NTSTATUS
MtSendPmBssAbort(
    _In_ PMT_ADAPTER Adapter)
{
    MT_CMD_PM_BSS_ABORT Cmd;

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    Cmd.BssIndex = MT_AIS_BSS_INDEX;
    return MtSendFwCmd(Adapter, CMD_ID_INDICATE_PM_BSS_ABORT, TRUE, &Cmd, sizeof(Cmd));
}

static
UCHAR
MtAllocateGtkWlanIndex(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR KeyId)
{
    UCHAR SlotIdx = KeyId & 3;
    UCHAR Candidate, i;

    if (Adapter->GtkSlotUsed[SlotIdx])
        return Adapter->GtkWlanIndex[SlotIdx];

    /* First installed GTK uses MT_BMC_WLAN_INDEX (0); subsequent distinct KeyIds use 2..4 */
    Candidate = MT_BMC_WLAN_INDEX;
    for (i = 0; i < MT_MAX_GTK_KEYS; i++)
    {
        if (Adapter->GtkSlotUsed[i] && Adapter->GtkWlanIndex[i] == Candidate)
        {
            Candidate = (Candidate == MT_BMC_WLAN_INDEX) ? 2 : (Candidate + 1);
            i = (UCHAR)-1;
        }
    }

    Adapter->GtkSlotUsed[SlotIdx] = TRUE;
    Adapter->GtkWlanIndex[SlotIdx] = Candidate;
    return Candidate;
}

static
VOID
MtClearAllKeys(
    _In_ PMT_ADAPTER Adapter,
    _In_ BOOLEAN NotifyHw)
{
    MT_CMD_KEY Cmd;
    ULONG i;

    if (Adapter->SurpriseRemoved)
        NotifyHw = FALSE;

    if (NotifyHw && Adapter->PtkInstalled)
    {
        RtlZeroMemory(&Cmd, sizeof(Cmd));
        Cmd.AddRemove = 0;
        Cmd.KeyType = 1;
        Cmd.BssIdx = MT_AIS_BSS_INDEX;
        Cmd.WlanIndex = MT_AP_WLAN_INDEX;
        RtlCopyMemory(Cmd.PeerAddr, Adapter->ActiveBssid, MT_ADDRESS_LENGTH);
        MtSendFwCmd(Adapter, CMD_ID_ADD_REMOVE_KEY, TRUE, &Cmd, sizeof(Cmd));
    }

    for (i = 0; i < MT_MAX_GTK_KEYS; i++)
    {
        if (NotifyHw && Adapter->GtkSlotUsed[i])
        {
            RtlZeroMemory(&Cmd, sizeof(Cmd));
            Cmd.AddRemove = 0;
            Cmd.KeyType = 0;
            Cmd.BssIdx = MT_AIS_BSS_INDEX;
            Cmd.KeyId = (UCHAR)i;
            Cmd.WlanIndex = Adapter->GtkWlanIndex[i];
            RtlCopyMemory(Cmd.PeerAddr, Adapter->ActiveBssid, MT_ADDRESS_LENGTH);
            MtSendFwCmd(Adapter, CMD_ID_ADD_REMOVE_KEY, TRUE, &Cmd, sizeof(Cmd));
        }
        Adapter->GtkSlotUsed[i] = FALSE;
        Adapter->GtkWlanIndex[i] = 0;
    }

    Adapter->PtkInstalled = FALSE;
    Adapter->GtkInstalled = FALSE;
}

static
NDIS_STATUS
MtInstallHwKey(
    _In_ PMT_ADAPTER Adapter,
    _In_ const MT_KEY_PARAMS *Params)
{
    MT_CMD_KEY Cmd;
    NTSTATUS Status;
    UCHAR WlanIdx;
    UCHAR SlotIdx = Params->KeyId & 3;
    BOOLEAN PrevGtkUsed = FALSE;
    UCHAR PrevGtkWlanIdx = 0;

    RtlZeroMemory(&Cmd, sizeof(Cmd));
    Cmd.AddRemove = Params->Add ? 1 : 0;
    Cmd.BssIdx = MT_AIS_BSS_INDEX;
    Cmd.AlgorithmId = Params->AlgorithmId;
    Cmd.KeyId = Params->KeyId;
    Cmd.KeyLen = Params->KeyLen;

    if (Params->IsPairwise)
    {
        Cmd.KeyType = 1;
        Cmd.TxKey = Params->Add ? 1 : 0;
        WlanIdx = MT_AP_WLAN_INDEX;
        if (!MtMacEqual(Params->PeerAddr, MtZeroMac))
            RtlCopyMemory(Cmd.PeerAddr, Params->PeerAddr, MT_ADDRESS_LENGTH);
        else
            RtlCopyMemory(Cmd.PeerAddr, Adapter->ActiveBssid, MT_ADDRESS_LENGTH);
    }
    else
    {
        Cmd.KeyType = 0;
        Cmd.TxKey = 0;
        if (!Params->Add)
        {
            /* Delete only an existing GTK slot; never allocate a slot on delete */
            if (!Adapter->GtkSlotUsed[SlotIdx])
                return NDIS_STATUS_SUCCESS;
            WlanIdx = Adapter->GtkWlanIndex[SlotIdx];
        }
        else
        {
            PrevGtkUsed = Adapter->GtkSlotUsed[SlotIdx];
            PrevGtkWlanIdx = Adapter->GtkWlanIndex[SlotIdx];
            WlanIdx = MtAllocateGtkWlanIndex(Adapter, Params->KeyId);
        }
        /* Firmware requires AP BSSID for AIS GTK entries, never all-zeros */
        if (!MtMacEqual(Params->PeerAddr, MtZeroMac) && !MtMacEqual(Params->PeerAddr, MtBroadcastMac))
            RtlCopyMemory(Cmd.PeerAddr, Params->PeerAddr, MT_ADDRESS_LENGTH);
        else
            RtlCopyMemory(Cmd.PeerAddr, Adapter->ActiveBssid, MT_ADDRESS_LENGTH);
    }

    Cmd.WlanIndex = WlanIdx;
    if (Params->Add && Params->KeyLen > 0 && Params->KeyLen <= sizeof(Cmd.KeyMaterial))
        RtlCopyMemory(Cmd.KeyMaterial, Params->KeyMaterial, Params->KeyLen);

    Status = MtSendFwCmd(Adapter, CMD_ID_ADD_REMOVE_KEY, TRUE, &Cmd, sizeof(Cmd));
    if (!NT_SUCCESS(Status))
    {
        if (!Params->IsPairwise && Params->Add)
        {
            Adapter->GtkSlotUsed[SlotIdx] = PrevGtkUsed;
            Adapter->GtkWlanIndex[SlotIdx] = PrevGtkWlanIdx;
        }
        MtLog("key %s (%s id=%u algo=%u len=%u) failed 0x%08lx",
              Params->Add ? "add" : "del",
              Params->IsPairwise ? "PTK" : "GTK",
              Params->KeyId, Params->AlgorithmId, Params->KeyLen, Status);
        return NDIS_STATUS_FAILURE;
    }

    if (Params->IsPairwise)
    {
        Adapter->PtkInstalled = Params->Add;
    }
    else
    {
        ULONG i;
        BOOLEAN AnyGtk = FALSE;

        if (!Params->Add)
        {
            Adapter->GtkSlotUsed[SlotIdx] = FALSE;
            Adapter->GtkWlanIndex[SlotIdx] = 0;
        }
        for (i = 0; i < MT_MAX_GTK_KEYS; i++)
        {
            if (Adapter->GtkSlotUsed[i])
            {
                AnyGtk = TRUE;
                break;
            }
        }
        Adapter->GtkInstalled = AnyGtk;
    }

    MtLog("key %s OK: %s id=%u algo=%u len=%u widx=%u",
          Params->Add ? "add" : "del",
          Params->IsPairwise ? "PTK" : "GTK",
          Params->KeyId, Params->AlgorithmId, Params->KeyLen, WlanIdx);
    return NDIS_STATUS_SUCCESS;
}

/* ============================================================================
 * M7: 802.11 Management frame builders (Auth, AssocReq, Deauth)
 * ========================================================================== */

static
VOID
MtFillMgmtHeader(
    _In_ PMT_ADAPTER Adapter,
    _Out_writes_bytes_(MT_DOT11_HDR_LEN) UCHAR *Hdr,
    _In_ UCHAR Subtype,
    _In_reads_bytes_(MT_ADDRESS_LENGTH) const UCHAR *Bssid)
{
    USHORT Seq = (USHORT)((++Adapter->MgmtSeq & 0x0FFF) << 4);

    RtlZeroMemory(Hdr, MT_DOT11_HDR_LEN);
    Hdr[0] = Subtype;
    Hdr[1] = 0x00;
    RtlCopyMemory(Hdr + 4, Bssid, MT_ADDRESS_LENGTH);
    RtlCopyMemory(Hdr + 10, Adapter->CurrentAddress, MT_ADDRESS_LENGTH);
    RtlCopyMemory(Hdr + 16, Bssid, MT_ADDRESS_LENGTH);
    MtWriteLe16(Hdr + 22, Seq);
}

static
NTSTATUS
MtSendAuthReq(
    _In_ PMT_ADAPTER Adapter)
{
    UCHAR Frame[MT_DOT11_HDR_LEN + 6];

    MtFillMgmtHeader(Adapter, Frame, IEEE80211_FC0_AUTH, Adapter->TargetBss.Bssid);
    MtWriteLe16(Frame + 24, 0); /* Open System authentication */
    MtWriteLe16(Frame + 26, 1); /* Transaction sequence 1 */
    MtWriteLe16(Frame + 28, 0); /* Status = Success */

    return MtSendMgmtFrame(Adapter, Frame, sizeof(Frame), MT_AP_WLAN_INDEX, Adapter->TargetBss.Band);
}

static
ULONG
MtAppendRsnOrWpaIe(
    _In_ PMT_ADAPTER Adapter,
    _In_ const MT_BSS_ENTRY *Bss,
    _Out_writes_bytes_(32) UCHAR *Out)
{
    UCHAR GroupCode, PairwiseCode, AkmCode;

    if (Adapter->AuthAlgorithm == DOT11_AUTH_ALGO_RSNA_PSK ||
        Adapter->AuthAlgorithm == DOT11_AUTH_ALGO_RSNA)
    {
        GroupCode = (Bss->RsnGroupCipher == MT_CIPHER_TKIP ||
                     Adapter->MulticastCipher == DOT11_CIPHER_ALGO_TKIP) ? 2 : 4;
        PairwiseCode = (Adapter->UnicastCipher == DOT11_CIPHER_ALGO_TKIP) ? 2 : 4;
        AkmCode = (Adapter->AuthAlgorithm == DOT11_AUTH_ALGO_RSNA) ? 1 : 2;

        Out[0] = IEEE80211_IE_RSN;
        Out[1] = 20;
        Out[2] = 0x01; Out[3] = 0x00; /* Version 1 */
        Out[4] = 0x00; Out[5] = 0x0F; Out[6] = 0xAC; Out[7] = GroupCode;
        Out[8] = 0x01; Out[9] = 0x00; /* Pairwise count 1 */
        Out[10] = 0x00; Out[11] = 0x0F; Out[12] = 0xAC; Out[13] = PairwiseCode;
        Out[14] = 0x01; Out[15] = 0x00; /* AKM count 1 */
        Out[16] = 0x00; Out[17] = 0x0F; Out[18] = 0xAC; Out[19] = AkmCode;
        Out[20] = 0x00; Out[21] = 0x00; /* RSN capabilities */
        return 22;
    }

    if (Adapter->AuthAlgorithm == DOT11_AUTH_ALGO_WPA_PSK ||
        Adapter->AuthAlgorithm == DOT11_AUTH_ALGO_WPA)
    {
        GroupCode = (Bss->WpaGroupCipher == MT_CIPHER_CCMP &&
                     Adapter->MulticastCipher == DOT11_CIPHER_ALGO_CCMP) ? 4 : 2;
        PairwiseCode = (Adapter->UnicastCipher == DOT11_CIPHER_ALGO_CCMP) ? 4 : 2;
        AkmCode = (Adapter->AuthAlgorithm == DOT11_AUTH_ALGO_WPA) ? 1 : 2;

        Out[0] = IEEE80211_IE_VENDOR;
        Out[1] = 22;
        Out[2] = 0x00; Out[3] = 0x50; Out[4] = 0xF2; Out[5] = 0x01; /* WPA OUI */
        Out[6] = 0x01; Out[7] = 0x00; /* Version 1 */
        Out[8] = 0x00; Out[9] = 0x50; Out[10] = 0xF2; Out[11] = GroupCode;
        Out[12] = 0x01; Out[13] = 0x00;
        Out[14] = 0x00; Out[15] = 0x50; Out[16] = 0xF2; Out[17] = PairwiseCode;
        Out[18] = 0x01; Out[19] = 0x00;
        Out[20] = 0x00; Out[21] = 0x50; Out[22] = 0xF2; Out[23] = AkmCode;
        return 24;
    }

    return 0;
}

static
NTSTATUS
MtSendAssocReq(
    _In_ PMT_ADAPTER Adapter)
{
    static const UCHAR Rates2G[]   = {0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24};
    static const UCHAR ExtRates2G[]= {0x30, 0x48, 0x60, 0x6C};
    static const UCHAR Rates5G[]   = {0x8C, 0x12, 0x98, 0x24, 0xB0, 0x48, 0x60, 0x6C};
    static const UCHAR WmmInfo[]   = {0x00, 0x50, 0xF2, 0x02, 0x00, 0x01, 0x00};

    UCHAR Frame[MT_DOT11_HDR_LEN + MT_MAX_ASSOC_BODY_LEN];
    const MT_BSS_ENTRY *Bss = &Adapter->TargetBss;
    ULONG Pos = MT_DOT11_HDR_LEN;
    USHORT Cap;
    ULONG BodyLen;

    MtFillMgmtHeader(Adapter, Frame, IEEE80211_FC0_ASSOC_REQ, Bss->Bssid);

    Cap = 0x0401; /* ESS | Short Slot Time */
    if (Bss->Band == MT_BAND_2G4)
        Cap |= 0x0020; /* Short Preamble */
    if (Adapter->AuthAlgorithm != DOT11_AUTH_ALGO_80211_OPEN)
        Cap |= 0x0010; /* Privacy */

    MtWriteLe16(Frame + Pos, Cap); Pos += 2;
    MtWriteLe16(Frame + Pos, 10);  Pos += 2; /* Listen Interval */

    /* SSID IE */
    Frame[Pos++] = IEEE80211_IE_SSID;
    Frame[Pos++] = (UCHAR)Bss->SsidLen;
    if (Bss->SsidLen > 0)
    {
        RtlCopyMemory(Frame + Pos, Bss->Ssid, Bss->SsidLen);
        Pos += Bss->SsidLen;
    }

    /* Supported Rates + Extended Supported Rates */
    if (Bss->Band == MT_BAND_5G)
    {
        Frame[Pos++] = IEEE80211_IE_SUPP_RATES;
        Frame[Pos++] = sizeof(Rates5G);
        RtlCopyMemory(Frame + Pos, Rates5G, sizeof(Rates5G));
        Pos += sizeof(Rates5G);
    }
    else
    {
        Frame[Pos++] = IEEE80211_IE_SUPP_RATES;
        Frame[Pos++] = sizeof(Rates2G);
        RtlCopyMemory(Frame + Pos, Rates2G, sizeof(Rates2G));
        Pos += sizeof(Rates2G);

        Frame[Pos++] = IEEE80211_IE_EXT_RATES;
        Frame[Pos++] = sizeof(ExtRates2G);
        RtlCopyMemory(Frame + Pos, ExtRates2G, sizeof(ExtRates2G));
        Pos += sizeof(ExtRates2G);
    }

    /* RSN or WPA IE (for WPA2-PSK / WPA-PSK) */
    Pos += MtAppendRsnOrWpaIe(Adapter, Bss, Frame + Pos);

    /* HT Capabilities IE (conservative 20 MHz 1x1 MCS 0..7) */
    if (Bss->HasHt)
    {
        UCHAR *Ht;

        Frame[Pos++] = IEEE80211_IE_HT_CAP;
        Frame[Pos++] = 26;
        Ht = Frame + Pos;
        RtlZeroMemory(Ht, 26);
        MtWriteLe16(Ht, 0x012C); /* Short GI 20MHz, Rx STBC 1-stream, 20MHz */
        Ht[2] = 0x17;            /* Max A-MPDU 64K, spacing 4us */
        Ht[3] = 0xFF;            /* MCS 0..7 supported */
        Pos += 26;
    }

    /* WMM Info IE */
    if (Bss->HasWmm)
    {
        Frame[Pos++] = IEEE80211_IE_VENDOR;
        Frame[Pos++] = sizeof(WmmInfo);
        RtlCopyMemory(Frame + Pos, WmmInfo, sizeof(WmmInfo));
        Pos += sizeof(WmmInfo);
    }

    /* Save exact AssocReq body (fixed 4 bytes + IEs) for ASSOCIATION_COMPLETION */
    BodyLen = Pos - MT_DOT11_HDR_LEN;
    Adapter->AssocReqBodyLen = min(BodyLen, (ULONG)MT_MAX_ASSOC_BODY_LEN);
    RtlCopyMemory(Adapter->AssocReqBody, Frame + MT_DOT11_HDR_LEN, Adapter->AssocReqBodyLen);

    return MtSendMgmtFrame(Adapter, Frame, Pos, MT_AP_WLAN_INDEX, Bss->Band);
}

static
VOID
MtSendDeauthFrame(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(MT_ADDRESS_LENGTH) const UCHAR *Bssid,
    _In_ UCHAR Band,
    _In_ USHORT ReasonCode)
{
    UCHAR Frame[MT_DOT11_HDR_LEN + 2];

    MtFillMgmtHeader(Adapter, Frame, IEEE80211_FC0_DEAUTH, Bssid);
    MtWriteLe16(Frame + 24, ReasonCode);
    MtSendMgmtFrame(Adapter, Frame, sizeof(Frame), MT_AP_WLAN_INDEX, Band);
}

/* ============================================================================
 * M7: Connection teardown, candidate selection, and join state machine
 * ========================================================================== */

static
VOID
MtDisconnectInternal(
    _In_ PMT_ADAPTER Adapter,
    _In_ BOOLEAN SendDeauth,
    _In_ BOOLEAN Indicate,
    _In_ DOT11_ASSOC_STATUS Reason)
{
    UCHAR OldBssid[MT_ADDRESS_LENGTH];
    UCHAR OldBand;
    BOOLEAN WasConnected = Adapter->Connected;
    BOOLEAN WasConnStarted = Adapter->ConnectionStarted;
    BOOLEAN WasAssocStarted = Adapter->AssocStarted;
    BOOLEAN HadStaRec = Adapter->StaRecCreated;

    RtlCopyMemory(OldBssid,
                  WasConnected ? Adapter->ActiveBssid : Adapter->TargetBss.Bssid,
                  MT_ADDRESS_LENGTH);
    OldBand = WasConnected ? Adapter->ActiveBand : Adapter->TargetBss.Band;

    if (Adapter->ScanForConnect)
    {
        if (!Adapter->SurpriseRemoved)
            MtCancelScanCmd(Adapter);
        else
            Adapter->ScanInProgress = FALSE;
        Adapter->ScanForConnect = FALSE;
    }

    if (!Adapter->SurpriseRemoved)
    {
        if (WasConnected && SendDeauth)
            MtSendDeauthFrame(Adapter, OldBssid, OldBand, 3); /* Deauth leaving */

        if (WasConnected || HadStaRec)
        {
            MtClearAllKeys(Adapter, TRUE);
            if (WasConnected)
                MtSendPmBssAbort(Adapter);
            MtSendBssInfoUpdate(Adapter, NULL, FALSE);
            MtSendRemoveStaRec(Adapter);
        }

        if (Adapter->ChPrivHeld)
            MtSendChPrivilege(Adapter, Adapter->TargetBss.Channel, Adapter->TargetBss.Band, FALSE);
    }
    else
    {
        MtClearAllKeys(Adapter, FALSE);
        Adapter->ChPrivHeld = FALSE;
        Adapter->ChPrivGranted = FALSE;
    }

    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->Connected = FALSE;
    NdisReleaseSpinLock(&Adapter->Lock);

    MtDrainTxQueue(Adapter, Adapter->SurpriseRemoved
                            ? NDIS_STATUS_ADAPTER_REMOVED
                            : NDIS_STATUS_MEDIA_DISCONNECTED);

    Adapter->ConnState = MtConnIdle;
    Adapter->ConnectionStarted = FALSE;
    Adapter->AssocStarted = FALSE;
    Adapter->StaRecCreated = FALSE;
    Adapter->AssocId = 0;
    Adapter->AssocReqBodyLen = 0;
    Adapter->AssocRespBodyLen = 0;
    RtlZeroMemory(Adapter->ActiveBssid, MT_ADDRESS_LENGTH);
    Adapter->ActiveSsidLen = 0;

    if (Indicate && WasConnected)
    {
        MtLog("disconnected from %02x:%02x:%02x:%02x:%02x:%02x (reason 0x%08lx)",
              OldBssid[0], OldBssid[1], OldBssid[2], OldBssid[3], OldBssid[4], OldBssid[5],
              Reason);
        MtIndicateDisassociation(Adapter, OldBssid, Reason);
        MtIndicateLinkState(Adapter, FALSE);
    }
    else if (Indicate && WasAssocStarted)
    {
        DOT11_ASSOC_STATUS ConnStatus = DOT11_CONNECTION_STATUS_FAILURE;

        if (Reason == DOT11_DISASSOC_REASON_OS)
            ConnStatus = DOT11_CONNECTION_STATUS_CANCELLED;
        else if (Reason == DOT11_DISASSOC_REASON_RADIO_OFF)
            ConnStatus = DOT11_CONNECTION_STATUS_PHY_POWER_DOWN;

        MtIndicateAssociationCompletion(Adapter, &Adapter->TargetBss, Reason);
        if (WasConnStarted)
            MtIndicateConnectionCompletion(Adapter, ConnStatus);
    }
    else if (Indicate && WasConnStarted)
    {
        DOT11_ASSOC_STATUS ConnStatus = (Reason == DOT11_DISASSOC_REASON_RADIO_OFF)
                                        ? DOT11_CONNECTION_STATUS_PHY_POWER_DOWN
                                        : DOT11_CONNECTION_STATUS_CANCELLED;
        MtIndicateConnectionCompletion(Adapter, ConnStatus);
    }
}

static
BOOLEAN
MtBssMatchesSecurity(
    _In_ PMT_ADAPTER Adapter,
    _In_ const MT_BSS_ENTRY *Bss)
{
    switch (Adapter->AuthAlgorithm)
    {
        case DOT11_AUTH_ALGO_80211_OPEN:
            return !(Bss->Capability & 0x0010) && !Bss->HasRsn && !Bss->HasWpa;
        case DOT11_AUTH_ALGO_RSNA_PSK:
        case DOT11_AUTH_ALGO_RSNA:
            return Bss->HasRsn;
        case DOT11_AUTH_ALGO_WPA_PSK:
        case DOT11_AUTH_ALGO_WPA:
            return Bss->HasWpa;
        default:
            return TRUE;
    }
}

static
BOOLEAN
MtFindBestCandidate(
    _In_ PMT_ADAPTER Adapter,
    _Out_ PMT_BSS_ENTRY OutBss)
{
    ULONG i;
    BOOLEAN Found = FALSE;
    LONG BestRssi = -1000;
    DOT11_SSID DesiredSsid;
    UCHAR DesiredBssid[MT_ADDRESS_LENGTH];
    BOOLEAN HasBssid;

    NdisAcquireSpinLock(&Adapter->Lock);
    DesiredSsid = Adapter->DesiredSsid;
    RtlCopyMemory(DesiredBssid, Adapter->DesiredBssid, MT_ADDRESS_LENGTH);
    HasBssid = Adapter->HasDesiredBssid &&
               !MtMacEqual(DesiredBssid, MtBroadcastMac) &&
               !MtMacEqual(DesiredBssid, MtZeroMac);

    for (i = 0; i < MT_MAX_BSS_ENTRIES; i++)
    {
        const MT_BSS_ENTRY *B = &Adapter->BssTable[i];
        if (!B->Valid)
            continue;
        if (HasBssid && !MtMacEqual(B->Bssid, DesiredBssid))
            continue;
        if (DesiredSsid.uSSIDLength > 0)
        {
            if (B->SsidLen != DesiredSsid.uSSIDLength ||
                RtlCompareMemory(B->Ssid, DesiredSsid.ucSSID, DesiredSsid.uSSIDLength) != DesiredSsid.uSSIDLength)
                continue;
        }
        if (!MtBssMatchesSecurity(Adapter, B))
            continue;
        if (!Found || B->Rssi > BestRssi)
        {
            *OutBss = *B;
            BestRssi = B->Rssi;
            Found = TRUE;
        }
    }
    NdisReleaseSpinLock(&Adapter->Lock);
    return Found;
}

static
VOID
MtStartAuthStep(
    _In_ PMT_ADAPTER Adapter)
{
    NTSTATUS Status;

    /* Create the AP STA record / WTBL entry after channel privilege is granted
     * (never send SET_BSS_INFO(DISCONNECTED) afterwards, as FW frees BSS STA_RECs). */
    Status = MtSendStaRecUpdate(Adapter, &Adapter->TargetBss, 1, 0);
    if (!NT_SUCCESS(Status))
    {
        MtLog("STA_REC(1) update failed 0x%08lx", Status);
        MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
        return;
    }
    Adapter->StaRecCreated = TRUE;

    Adapter->ConnState = MtConnWaitAuth;
    Adapter->ConnRetryCount = 0;
    Adapter->ConnStepTime = KeQueryInterruptTime();

    Status = MtSendAuthReq(Adapter);
    if (!NT_SUCCESS(Status))
    {
        MtLog("AuthReq TX failed 0x%08lx", Status);
        MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
    }
}

static
VOID
MtBeginJoinFromCache(
    _In_ PMT_ADAPTER Adapter,
    _In_ BOOLEAN AllowPreScan)
{
    MT_BSS_ENTRY Candidate;
    CHAR SsidStr[DOT11_SSID_MAX_LENGTH + 1];
    NTSTATUS Status;

    if (!Adapter->ConnectionStarted)
    {
        MtIndicateConnectionStart(Adapter);
        Adapter->ConnectionStarted = TRUE;
    }

    if (!MtFindBestCandidate(Adapter, &Candidate))
    {
        if (AllowPreScan && Adapter->DesiredSsid.uSSIDLength > 0)
        {
            MtFormatSsid(Adapter->DesiredSsid.ucSSID, Adapter->DesiredSsid.uSSIDLength, SsidStr);
            MtLog("connect: '%s' not cached yet, running targeted scan", SsidStr);
            Adapter->ConnState = MtConnPreScan;
            Adapter->ScanForConnect = TRUE;
            Status = MtStartScanCmd(Adapter, TRUE,
                                    Adapter->DesiredSsid.ucSSID,
                                    Adapter->DesiredSsid.uSSIDLength);
            if (NT_SUCCESS(Status))
                return;
            Adapter->ScanForConnect = FALSE;
            Adapter->ConnState = MtConnIdle;
        }

        MtFormatSsid(Adapter->DesiredSsid.ucSSID, Adapter->DesiredSsid.uSSIDLength, SsidStr);
        MtLog("connect failed: no matching AP for '%s' (auth=%u cipher=%u)",
              SsidStr, Adapter->AuthAlgorithm, Adapter->UnicastCipher);
        Adapter->ConnState = MtConnIdle;
        Adapter->ConnectionStarted = FALSE;
        MtIndicateConnectionCompletion(Adapter, DOT11_CONNECTION_STATUS_CANDIDATE_LIST_EXHAUSTED);
        return;
    }

    Adapter->TargetBss = Candidate;
    Adapter->AssocReqBodyLen = 0;
    Adapter->AssocRespBodyLen = 0;
    Adapter->ConnDiagLogCount = 0;
    Adapter->AuthTxdLogged = FALSE;
    Adapter->AssocTxdLogged = FALSE;
    MtFormatSsid(Candidate.Ssid, Candidate.SsidLen, SsidStr);
    MtLog("connect start: '%s' %02x:%02x:%02x:%02x:%02x:%02x ch=%u rssi=%ld auth=%u cipher=%u/%u",
          SsidStr,
          Candidate.Bssid[0], Candidate.Bssid[1], Candidate.Bssid[2],
          Candidate.Bssid[3], Candidate.Bssid[4], Candidate.Bssid[5],
          Candidate.Channel, Candidate.Rssi,
          Adapter->AuthAlgorithm, Adapter->UnicastCipher, Adapter->MulticastCipher);

    MtIndicateAssociationStart(Adapter, &Candidate);
    Adapter->AssocStarted = TRUE;

    /* Stage 1: request channel privilege first; STA_REC is created on grant */
    Adapter->ConnState = MtConnWaitChPriv;
    Adapter->ConnRetryCount = 0;
    Adapter->ConnStepTime = KeQueryInterruptTime();
    Status = MtSendChPrivilege(Adapter, Candidate.Channel, Candidate.Band, TRUE);
    if (!NT_SUCCESS(Status))
    {
        MtLog("CH_PRIVILEGE request failed 0x%08lx", Status);
        MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
    }
}

static
VOID
MtHandleAuthResp(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(FrameLen) const UCHAR *Frame,
    _In_ ULONG FrameLen)
{
    USHORT AuthAlg, AuthSeq, StatusCode;
    NTSTATUS Status;

    if (Adapter->ConnState != MtConnWaitAuth || FrameLen < MT_DOT11_HDR_LEN + 6)
        return;
    if (!MtMacEqual(Frame + 4, Adapter->CurrentAddress) ||
        !MtMacEqual(Frame + 16, Adapter->TargetBss.Bssid))
        return;

    AuthAlg = MtReadLe16(Frame + MT_DOT11_HDR_LEN);
    AuthSeq = MtReadLe16(Frame + MT_DOT11_HDR_LEN + 2);
    StatusCode = MtReadLe16(Frame + MT_DOT11_HDR_LEN + 4);
    if (AuthAlg != 0 || AuthSeq != 2)
        return;

    if (StatusCode != 0)
    {
        MtLog("Auth rejected by AP: status=%u", StatusCode);
        MtDisconnectInternal(Adapter, FALSE, TRUE,
                             DOT11_ASSOC_STATUS_ASSOCIATION_RESPONSE_START | StatusCode);
        return;
    }

    MtLog("Auth OK (seq 2, status 0)");
    Status = MtSendStaRecUpdate(Adapter, &Adapter->TargetBss, 2, 0);
    if (!NT_SUCCESS(Status))
    {
        MtLog("STA_REC(2) update failed 0x%08lx", Status);
        MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
        return;
    }

    Adapter->ConnState = MtConnWaitAssoc;
    Adapter->ConnRetryCount = 0;
    Adapter->ConnStepTime = KeQueryInterruptTime();

    Status = MtSendAssocReq(Adapter);
    if (!NT_SUCCESS(Status))
    {
        MtLog("AssocReq TX failed 0x%08lx", Status);
        MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
    }
}

static
VOID
MtHandleAssocResp(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(FrameLen) const UCHAR *Frame,
    _In_ ULONG FrameLen)
{
    USHORT StatusCode, Aid;
    ULONG BodyLen;
    NTSTATUS Status;

    if (Adapter->ConnState != MtConnWaitAssoc || FrameLen < MT_DOT11_HDR_LEN + 6)
        return;
    if (!MtMacEqual(Frame + 4, Adapter->CurrentAddress) ||
        !MtMacEqual(Frame + 16, Adapter->TargetBss.Bssid))
        return;

    StatusCode = MtReadLe16(Frame + MT_DOT11_HDR_LEN + 2);
    Aid = MtReadLe16(Frame + MT_DOT11_HDR_LEN + 4) & 0x3FFF;
    if (StatusCode != 0)
    {
        MtLog("Assoc rejected by AP: status=%u", StatusCode);
        MtDisconnectInternal(Adapter, FALSE, TRUE,
                             DOT11_ASSOC_STATUS_ASSOCIATION_RESPONSE_START | StatusCode);
        return;
    }

    BodyLen = FrameLen - MT_DOT11_HDR_LEN;
    Adapter->AssocRespBodyLen = min(BodyLen, (ULONG)MT_MAX_ASSOC_BODY_LEN);
    RtlCopyMemory(Adapter->AssocRespBody, Frame + MT_DOT11_HDR_LEN, Adapter->AssocRespBodyLen);

    /* Stage 2: promote STA record to state 3, update BSS_INFO to connected, notify PM */
    Status = MtSendStaRecUpdate(Adapter, &Adapter->TargetBss, 3, Aid);
    if (!NT_SUCCESS(Status))
    {
        MtLog("STA_REC(3) update failed 0x%08lx", Status);
        MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
        return;
    }

    Status = MtSendBssInfoUpdate(Adapter, &Adapter->TargetBss, TRUE);
    if (!NT_SUCCESS(Status))
    {
        MtLog("BSS_INFO(CONNECTED) failed 0x%08lx", Status);
        MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
        return;
    }

    Status = MtSendPmBssConnected(Adapter, &Adapter->TargetBss, Aid);
    if (!NT_SUCCESS(Status))
    {
        MtLog("PM_BSS_CONNECTED failed 0x%08lx", Status);
        MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
        return;
    }

    Status = MtSendChPrivilege(Adapter, Adapter->TargetBss.Channel, Adapter->TargetBss.Band, FALSE);
    if (!NT_SUCCESS(Status))
    {
        MtLog("CH_PRIVILEGE(ABORT) failed 0x%08lx", Status);
        MtSendPmBssAbort(Adapter);
        MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
        return;
    }

    RtlCopyMemory(Adapter->ActiveBssid, Adapter->TargetBss.Bssid, MT_ADDRESS_LENGTH);
    RtlCopyMemory(Adapter->ActiveSsid, Adapter->TargetBss.Ssid, Adapter->TargetBss.SsidLen);
    Adapter->ActiveSsidLen = Adapter->TargetBss.SsidLen;
    Adapter->ActiveChannel = Adapter->TargetBss.Channel;
    Adapter->ActiveBand = Adapter->TargetBss.Band;
    Adapter->AssocId = Aid;
    Adapter->LastRssi = Adapter->TargetBss.Rssi;
    Adapter->LinkSpeed = Adapter->TargetBss.HasHt ? 72200000ULL : 54000000ULL;
    Adapter->TxLogCount = 0;
    Adapter->RxLogCount = 0;
    Adapter->ConnState = MtConnConnected;

    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->Connected = TRUE;
    NdisReleaseSpinLock(&Adapter->Lock);

    MtLog("Assoc OK: AID=%u ch=%u %s (awaiting %s)",
          Aid, Adapter->ActiveChannel,
          Adapter->TargetBss.HasHt ? "HT" : "legacy",
          (Adapter->AuthAlgorithm == DOT11_AUTH_ALGO_80211_OPEN) ? "IP" : "4-way handshake");

    MtIndicateAssociationCompletion(Adapter, &Adapter->TargetBss, DOT11_ASSOC_STATUS_SUCCESS);
    MtIndicateConnectionCompletion(Adapter, DOT11_CONNECTION_STATUS_SUCCESS);
    Adapter->ConnectionStarted = FALSE;
    Adapter->AssocStarted = FALSE;
    MtIndicateLinkQuality(Adapter, Adapter->ActiveBssid, Adapter->LastRssi);
    MtIndicateLinkState(Adapter, TRUE);
}

static
VOID
MtHandleDeauthOrDisassoc(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(FrameLen) const UCHAR *Frame,
    _In_ ULONG FrameLen,
    _In_ BOOLEAN IsDeauth)
{
    USHORT ReasonCode;
    DOT11_ASSOC_STATUS StatusReason;

    if (FrameLen < MT_DOT11_HDR_LEN + 2)
        return;

    if (!MtMacEqual(Frame + 4, Adapter->CurrentAddress) &&
        !MtMacEqual(Frame + 4, MtBroadcastMac))
        return;

    if (Adapter->Connected)
    {
        if (!MtMacEqual(Frame + 16, Adapter->ActiveBssid))
            return;
    }
    else if (Adapter->ConnState == MtConnWaitAuth || Adapter->ConnState == MtConnWaitAssoc)
    {
        if (!MtMacEqual(Frame + 16, Adapter->TargetBss.Bssid))
            return;
    }
    else
    {
        return;
    }

    ReasonCode = MtReadLe16(Frame + MT_DOT11_HDR_LEN);
    MtLog("RX %s from AP (reason=%u)", IsDeauth ? "Deauth" : "Disassoc", ReasonCode);
    StatusReason = (IsDeauth ? DOT11_ASSOC_STATUS_PEER_DEAUTHENTICATED_START
                             : DOT11_ASSOC_STATUS_PEER_DISASSOCIATED_START) | ReasonCode;
    MtDisconnectInternal(Adapter, FALSE, TRUE, StatusReason);
}

/* ============================================================================
 * HIF event and management frame dispatchers (called by MtPollHif)
 * ========================================================================== */

VOID
MtHandleFwEvent(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR EventId,
    _In_reads_bytes_(PayloadLen) const UCHAR *Payload,
    _In_ ULONG PayloadLen)
{
    switch (EventId)
    {
        case EVENT_ID_SCAN_DONE:
            if (PayloadLen >= 1 && Payload[0] == Adapter->ScanSeq)
                MtFinishScan(Adapter, NDIS_STATUS_SUCCESS);
            break;

        case EVENT_ID_TX_DONE:
            if (PayloadLen >= 12)
            {
                const MT_EVENT_TX_DONE *Ev = (const MT_EVENT_TX_DONE *)Payload;
                if (Ev->Status != 0 && Adapter->ConnDiagLogCount < 24)
                {
                    Adapter->ConnDiagLogCount++;
                    MtLog("EV TX_DONE err: pid=%u st=%u seq=%u widx=%u txcnt=%u rate=0x%04x flag=0x%02x",
                          Ev->PacketSeq, Ev->Status, Ev->SequenceNumber,
                          Ev->WlanIndex, Ev->TxCount, Ev->TxRate, Ev->Flag);
                }
                else
                {
                    DbgPrint("mt7668: EV TX_DONE: pid=%u st=%u seq=%u widx=%u txcnt=%u rate=0x%04x flag=0x%02x\n",
                             Ev->PacketSeq, Ev->Status, Ev->SequenceNumber,
                             Ev->WlanIndex, Ev->TxCount, Ev->TxRate, Ev->Flag);
                }
            }
            break;

        case EVENT_ID_CH_PRIVILEGE:
        {
            UCHAR Token = (PayloadLen >= 2) ? Payload[1] : Adapter->ActiveChPrivToken;
            UCHAR EvStatus = (PayloadLen >= 3) ? Payload[2] : 0;

            if (PayloadLen >= 16)
            {
                const MT_EVENT_CH_PRIVILEGE *Ev = (const MT_EVENT_CH_PRIVILEGE *)Payload;
                Token = Ev->TokenId;
                EvStatus = Ev->Status;
                MtLog("EV CH_PRIV: bss=%u tok=%u st=%u ch=%u band=%u grant=%lums (exp=%u state=%u)",
                      Ev->BssIndex, Ev->TokenId, Ev->Status,
                      Ev->PrimaryChannel, Ev->RfBand, Ev->GrantInterval,
                      Adapter->ActiveChPrivToken, Adapter->ConnState);
            }
            if (Adapter->ConnState == MtConnWaitChPriv && Token == Adapter->ActiveChPrivToken)
            {
                if (EvStatus != 0)
                {
                    MtLog("CH_PRIVILEGE rejected by FW: tok=%u status=%u", Token, EvStatus);
                    Adapter->ChPrivHeld = FALSE;
                    Adapter->ChPrivGranted = FALSE;
                    MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
                }
                else
                {
                    Adapter->ChPrivGranted = TRUE;
                    MtStartAuthStep(Adapter);
                }
            }
            break;
        }

        default:
            break;
    }
}

VOID
MtHandleRxMgmt(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(FrameLen) const UCHAR *Frame,
    _In_ ULONG FrameLen,
    _In_ UCHAR Channel,
    _In_ UCHAR Band,
    _In_ UCHAR Rcpi,
    _In_ LONG Rssi)
{
    UCHAR Subtype;

    if (FrameLen < MT_DOT11_HDR_LEN)
        return;

    if ((Frame[0] & IEEE80211_FC_TYPE_MASK) != IEEE80211_FC_TYPE_MGMT)
        return;

    Subtype = Frame[0] & IEEE80211_FC_SUBTYPE_MASK;
    if (Subtype != IEEE80211_FC0_BEACON &&
        Subtype != IEEE80211_FC0_PROBE_RESP &&
        Adapter->ConnState != MtConnIdle &&
        Adapter->ConnDiagLogCount < 24)
    {
        USHORT F0 = (FrameLen >= MT_DOT11_HDR_LEN + 2) ? MtReadLe16(Frame + MT_DOT11_HDR_LEN) : 0;
        USHORT F1 = (FrameLen >= MT_DOT11_HDR_LEN + 4) ? MtReadLe16(Frame + MT_DOT11_HDR_LEN + 2) : 0;
        USHORT F2 = (FrameLen >= MT_DOT11_HDR_LEN + 6) ? MtReadLe16(Frame + MT_DOT11_HDR_LEN + 4) : 0;
        Adapter->ConnDiagLogCount++;
        DbgPrint("mt7668: RX mgmt sub=0x%02x len=%lu ch=%u rssi=%ld sa=%02x:%02x:%02x:%02x:%02x:%02x bssid=%02x:%02x:%02x:%02x:%02x:%02x f=%04x/%04x/%04x\n",
                 Subtype, FrameLen, Channel, Rssi,
                 Frame[10], Frame[11], Frame[12], Frame[13], Frame[14], Frame[15],
                 Frame[16], Frame[17], Frame[18], Frame[19], Frame[20], Frame[21],
                 F0, F1, F2);
    }

    switch (Subtype)
    {
        case IEEE80211_FC0_BEACON:
            MtHandleBeaconOrProbeResp(Adapter, Frame, FrameLen, Channel, Band, Rcpi, Rssi, FALSE);
            break;

        case IEEE80211_FC0_PROBE_RESP:
            MtHandleBeaconOrProbeResp(Adapter, Frame, FrameLen, Channel, Band, Rcpi, Rssi, TRUE);
            break;

        case IEEE80211_FC0_AUTH:
            MtHandleAuthResp(Adapter, Frame, FrameLen);
            break;

        case IEEE80211_FC0_ASSOC_RESP:
            MtHandleAssocResp(Adapter, Frame, FrameLen);
            break;

        case IEEE80211_FC0_DEAUTH:
            MtHandleDeauthOrDisassoc(Adapter, Frame, FrameLen, TRUE);
            break;

        case IEEE80211_FC0_DISASSOC:
            MtHandleDeauthOrDisassoc(Adapter, Frame, FrameLen, FALSE);
            break;

        default:
            break;
    }
}

/* ============================================================================
 * Worker item execution and periodic timeout checks
 * ========================================================================== */

static
VOID
MtCheckTimeouts(
    _In_ PMT_ADAPTER Adapter)
{
    ULONGLONG Now = KeQueryInterruptTime();

    if (Adapter->ScanInProgress &&
        Now - Adapter->ScanStartTime > MT_SCAN_TIMEOUT_MS * MT_100NS_PER_MS)
    {
        MtLog("scan timeout after %lu ms", (ULONG)MT_SCAN_TIMEOUT_MS);
        MtSendScanCancel(Adapter);
        MtFinishScan(Adapter, NDIS_STATUS_FAILURE);
    }

    switch (Adapter->ConnState)
    {
        case MtConnWaitChPriv:
            if (Now - Adapter->ConnStepTime > MT_CHPRIV_TIMEOUT_MS * MT_100NS_PER_MS)
            {
                if (++Adapter->ConnRetryCount >= MT_CHPRIV_MAX_RETRIES)
                {
                    MtLog("CH_PRIVILEGE timeout after %u attempts", MT_CHPRIV_MAX_RETRIES);
                    MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_UNREACHABLE);
                }
                else
                {
                    NTSTATUS Status;

                    MtLog("CH_PRIVILEGE timeout, retrying (%lu/%u)",
                          Adapter->ConnRetryCount + 1, MT_CHPRIV_MAX_RETRIES);
                    MtSendChPrivilege(Adapter, Adapter->TargetBss.Channel, Adapter->TargetBss.Band, FALSE);
                    Adapter->ConnStepTime = Now;
                    Status = MtSendChPrivilege(Adapter, Adapter->TargetBss.Channel, Adapter->TargetBss.Band, TRUE);
                    if (!NT_SUCCESS(Status))
                    {
                        MtLog("CH_PRIVILEGE retry failed 0x%08lx", Status);
                        MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_FAILURE);
                    }
                }
            }
            break;

        case MtConnWaitAuth:
            if (Now - Adapter->ConnStepTime > MT_MGMT_RETRY_MS * MT_100NS_PER_MS)
            {
                if (++Adapter->ConnRetryCount >= MT_MGMT_MAX_RETRIES)
                {
                    MtLog("Auth timeout after %u attempts", MT_MGMT_MAX_RETRIES);
                    MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_UNREACHABLE);
                }
                else
                {
                    Adapter->ConnStepTime = Now;
                    MtSendAuthReq(Adapter);
                }
            }
            break;

        case MtConnWaitAssoc:
            if (Now - Adapter->ConnStepTime > MT_MGMT_RETRY_MS * MT_100NS_PER_MS)
            {
                if (++Adapter->ConnRetryCount >= MT_MGMT_MAX_RETRIES)
                {
                    MtLog("Assoc timeout after %u attempts", MT_MGMT_MAX_RETRIES);
                    MtDisconnectInternal(Adapter, FALSE, TRUE, DOT11_ASSOC_STATUS_UNREACHABLE);
                }
                else
                {
                    Adapter->ConnStepTime = Now;
                    MtSendAssocReq(Adapter);
                }
            }
            break;

        default:
            break;
    }
}

static
ULONG
MtBuildHwRxFilter(
    _In_ ULONG PacketFilter)
{
    ULONG Filter = MT_RX_FILTER_DEFAULT;

    if (PacketFilter & (NDIS_PACKET_TYPE_PROMISCUOUS |
                        NDIS_PACKET_TYPE_802_11_PROMISCUOUS_DATA |
                        NDIS_PACKET_TYPE_802_11_PROMISCUOUS_MGMT))
    {
        Filter |= MT_RX_FILTER_PROMISCUOUS;
    }
    return Filter;
}

static
VOID
MtCompleteWorkItem(
    _In_ PMT_ADAPTER Adapter,
    _In_ PMT_WORK_ITEM Item)
{
    if (Item->Op == MtWorkSetKeys && Item->u.KeyBatch.Keys)
    {
        MtFree(Item->u.KeyBatch.Keys);
        Item->u.KeyBatch.Keys = NULL;
    }

    if (Item->PendingOid)
    {
        PNDIS_OID_REQUEST Req = Item->PendingOid;
        NDIS_STATUS CompleteStatus = Item->Result;

        if (Req->RequestType == NdisRequestSetInformation)
        {
            if (CompleteStatus == NDIS_STATUS_SUCCESS)
                Req->DATA.SET_INFORMATION.BytesRead = Item->OidBytesRead;
        }
        else if (Req->RequestType == NdisRequestMethod)
        {
            Req->DATA.METHOD_INFORMATION.BytesRead = Item->OidBytesRead;
            if (Item->Op == MtWorkReset &&
                CompleteStatus != NDIS_STATUS_REQUEST_ABORTED &&
                CompleteStatus != NDIS_STATUS_ADAPTER_REMOVED)
            {
                if (Req->DATA.METHOD_INFORMATION.InformationBuffer &&
                    Req->DATA.METHOD_INFORMATION.OutputBufferLength >= sizeof(DOT11_STATUS_INDICATION))
                {
                    PDOT11_STATUS_INDICATION Confirm =
                        (PDOT11_STATUS_INDICATION)Req->DATA.METHOD_INFORMATION.InformationBuffer;
                    Confirm->uStatusType = DOT11_STATUS_RESET_CONFIRM;
                    Confirm->ndisStatus = CompleteStatus;
                    Req->DATA.METHOD_INFORMATION.BytesWritten = sizeof(DOT11_STATUS_INDICATION);
                }
                else
                {
                    Req->DATA.METHOD_INFORMATION.BytesWritten = 0;
                }
                CompleteStatus = NDIS_STATUS_SUCCESS;
            }
            else
            {
                Req->DATA.METHOD_INFORMATION.BytesWritten = 0;
            }
        }

        NdisMOidRequestComplete(Adapter->MiniportAdapterHandle, Req, CompleteStatus);
        MtFree(Item);
        return;
    }

    if (Item->Synchronous)
        KeSetEvent(&Item->DoneEvent, IO_NO_INCREMENT, FALSE);
    else
        MtFree(Item);
}

static
VOID
MtCheckPauseBarrier(
    _In_ PMT_ADAPTER Adapter)
{
    BOOLEAN CompletePause = FALSE;

    NdisAcquireSpinLock(&Adapter->Lock);
    if (Adapter->PauseBarrierPending)
    {
        Adapter->PauseBarrierPending = FALSE;
        Adapter->WorkerPaused = TRUE;
        if (Adapter->Pausing && Adapter->PendingRxNbls == 0)
        {
            Adapter->Pausing = FALSE;
            CompletePause = TRUE;
        }
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    if (CompletePause)
        NdisMPauseComplete(Adapter->MiniportAdapterHandle);
}

static
VOID
MtExecuteWorkItem(
    _In_ PMT_ADAPTER Adapter,
    _Inout_ PMT_WORK_ITEM Item)
{
    Item->Result = NDIS_STATUS_SUCCESS;

    if (!Adapter->HardwareReady || Adapter->Halting || Adapter->SurpriseRemoved)
    {
        Item->Result = NDIS_STATUS_ADAPTER_NOT_READY;
        return;
    }

    switch (Item->Op)
    {
        case MtWorkScan:
            if (!Adapter->RadioOn)
            {
                Item->Result = NDIS_STATUS_DOT11_POWER_STATE_INVALID;
                break;
            }
            /* Taking over a connect scan would report its end to the join, never to the OS */
            if (Adapter->ScanInProgress && Adapter->ScanForConnect)
            {
                Item->Result = NDIS_STATUS_DOT11_MEDIA_IN_USE;
                break;
            }
            if (Adapter->ScanInProgress)
                MtCancelScanCmd(Adapter);
            if (!NT_SUCCESS(MtStartScanCmd(Adapter,
                                           Item->u.Scan.HasSsid,
                                           Item->u.Scan.Ssid,
                                           Item->u.Scan.SsidLen)))
            {
                Item->Result = NDIS_STATUS_FAILURE;
            }
            break;

        case MtWorkConnect:
            if (!Adapter->RadioOn)
            {
                Item->Result = NDIS_STATUS_DOT11_POWER_STATE_INVALID;
                break;
            }
            if (Adapter->ScanInProgress)
            {
                MtCancelScanCmd(Adapter);
                if (!Adapter->ScanForConnect)
                    MtIndicateScanConfirm(Adapter, NDIS_STATUS_REQUEST_ABORTED);
                Adapter->ScanForConnect = FALSE;
            }
            if (Adapter->Connected || Adapter->ConnState != MtConnIdle)
                MtDisconnectInternal(Adapter, TRUE, FALSE, DOT11_DISASSOC_REASON_OS);
            MtBeginJoinFromCache(Adapter, TRUE);
            break;

        case MtWorkDisconnect:
            MtDisconnectInternal(Adapter, TRUE, TRUE, DOT11_DISASSOC_REASON_OS);
            break;

        case MtWorkReset:
            if (Adapter->ScanInProgress)
            {
                MtCancelScanCmd(Adapter);
                if (!Adapter->ScanForConnect)
                    MtIndicateScanConfirm(Adapter, NDIS_STATUS_REQUEST_ABORTED);
                Adapter->ScanForConnect = FALSE;
            }
            MtDisconnectInternal(Adapter, TRUE, FALSE, DOT11_ASSOC_STATUS_DISASSOCIATED_BY_RESET);
            if (Item->u.Reset.SetDefaultMib)
            {
                NdisAcquireSpinLock(&Adapter->Lock);
                Adapter->DesiredSsid.uSSIDLength = 0;
                Adapter->HasDesiredBssid = FALSE;
                Adapter->AuthAlgorithm = DOT11_AUTH_ALGO_80211_OPEN;
                Adapter->UnicastCipher = DOT11_CIPHER_ALGO_NONE;
                Adapter->MulticastCipher = DOT11_CIPHER_ALGO_NONE;
                Adapter->ExcludeUnencrypted = FALSE;
                Adapter->PrivacyExemptionCount = 0;
                Adapter->DefaultKeyId = 0;
                NdisReleaseSpinLock(&Adapter->Lock);
            }
            break;

        case MtWorkSetKey:
            Item->Result = MtInstallHwKey(Adapter, &Item->u.Key);
            break;

        case MtWorkSetKeys:
        {
            ULONG i;

            for (i = 0; i < Item->u.KeyBatch.Count; i++)
            {
                NDIS_STATUS KeyStatus = MtInstallHwKey(Adapter, &Item->u.KeyBatch.Keys[i]);
                if (KeyStatus != NDIS_STATUS_SUCCESS)
                {
                    Item->Result = KeyStatus;
                    break;
                }
            }
            break;
        }

        case MtWorkSetDefaultKeyId:
        {
            MT_CMD_DEFAULT_KEY Cmd;
            UCHAR SlotIdx = (UCHAR)(Item->u.DefaultKeyId & 3);
            NTSTATUS Status;

            NdisAcquireSpinLock(&Adapter->Lock);
            Adapter->DefaultKeyId = Item->u.DefaultKeyId;
            NdisReleaseSpinLock(&Adapter->Lock);

            RtlZeroMemory(&Cmd, sizeof(Cmd));
            Cmd.BssIdx = MT_AIS_BSS_INDEX;
            Cmd.KeyId = SlotIdx;
            Cmd.WlanIndex = Adapter->GtkSlotUsed[SlotIdx]
                            ? Adapter->GtkWlanIndex[SlotIdx]
                            : MT_BMC_WLAN_INDEX;
            Cmd.Multicast = 1;
            Status = MtSendFwCmd(Adapter, CMD_ID_DEFAULT_KEY_ID, TRUE, &Cmd, sizeof(Cmd));
            if (!NT_SUCCESS(Status))
                Item->Result = NDIS_STATUS_FAILURE;
            break;
        }

        case MtWorkSetRxFilter:
        {
            MT_CMD_RX_FILTER Cmd;
            NTSTATUS Status;

            NdisAcquireSpinLock(&Adapter->Lock);
            Adapter->PacketFilter = Item->u.PacketFilter;
            NdisReleaseSpinLock(&Adapter->Lock);

            if (Adapter->RadioOn)
            {
                RtlZeroMemory(&Cmd, sizeof(Cmd));
                Cmd.Filter = MtBuildHwRxFilter(Item->u.PacketFilter);
                Status = MtSendFwCmd(Adapter, CMD_ID_SET_RX_FILTER, TRUE, &Cmd, sizeof(Cmd));
                if (!NT_SUCCESS(Status))
                    Item->Result = NDIS_STATUS_FAILURE;
            }
            break;
        }

        case MtWorkSetRadioState:
        {
            BOOLEAN OldState;
            BOOLEAN NewState = Item->u.RadioOn ? TRUE : FALSE;
            MT_CMD_RX_FILTER Cmd;

            NdisAcquireSpinLock(&Adapter->Lock);
            OldState = Adapter->RadioOn;
            Adapter->RadioOn = NewState;
            NdisReleaseSpinLock(&Adapter->Lock);

            if (!NewState)
            {
                if (Adapter->ScanInProgress)
                {
                    MtCancelScanCmd(Adapter);
                    if (!Adapter->ScanForConnect)
                        MtIndicateScanConfirm(Adapter, NDIS_STATUS_DOT11_POWER_STATE_INVALID);
                    Adapter->ScanForConnect = FALSE;
                }
                if (Adapter->Connected || Adapter->ConnState != MtConnIdle)
                    MtDisconnectInternal(Adapter, TRUE, TRUE, DOT11_DISASSOC_REASON_RADIO_OFF);
                MtDrainTxQueue(Adapter, NDIS_STATUS_DOT11_POWER_STATE_INVALID);

                RtlZeroMemory(&Cmd, sizeof(Cmd));
                Cmd.Filter = 0;
                MtSendFwCmd(Adapter, CMD_ID_SET_RX_FILTER, TRUE, &Cmd, sizeof(Cmd));
            }
            else
            {
                RtlZeroMemory(&Cmd, sizeof(Cmd));
                Cmd.Filter = MtBuildHwRxFilter(Adapter->PacketFilter);
                MtSendFwCmd(Adapter, CMD_ID_SET_RX_FILTER, TRUE, &Cmd, sizeof(Cmd));
            }

            if (NewState != OldState)
                MtIndicatePhyStateChanged(Adapter, NewState);
            break;
        }
    }
}

static
VOID
NTAPI
MtWorkerThread(
    _In_ PVOID Context)
{
    PMT_ADAPTER Adapter = (PMT_ADAPTER)Context;
    PVOID WaitObjects[2];
    LIST_ENTRY RemainingWork;
    BOOLEAN CompletePause = FALSE;
    ULONGLONG LastActivityTime = 0;
    ULONG IdlePolls = MT_IDLE_SPIN_POLLS;
    BOOLEAN TimerRaised = FALSE;

    WaitObjects[0] = &Adapter->StopEvent;
    WaitObjects[1] = &Adapter->WorkerEvent;
    InitializeListHead(&RemainingWork);

    /* Wait until MtWorkerStart finishes referencing this thread (or signals abort) */
    KeWaitForSingleObject(&Adapter->WorkerStartEvent, Executive, KernelMode, FALSE, NULL);

    if (!Adapter->Halting)
        MtLog("SDIO worker thread started");

    while (!Adapter->Halting)
    {
        ULONG Activity = 0;
        LARGE_INTEGER Timeout;
        LONGLONG WaitMs;

        /* 1. Drain all queued MLME / OID control items */
        for (;;)
        {
            PMT_WORK_ITEM Item = NULL;
            PLIST_ENTRY Entry;

            NdisAcquireSpinLock(&Adapter->Lock);
            if (!IsListEmpty(&Adapter->WorkQueue))
            {
                Entry = RemoveHeadList(&Adapter->WorkQueue);
                Item = CONTAINING_RECORD(Entry, MT_WORK_ITEM, Link);
            }
            NdisReleaseSpinLock(&Adapter->Lock);

            if (!Item)
                break;

            MtExecuteWorkItem(Adapter, Item);
            Activity++;
            MtCompleteWorkItem(Adapter, Item);
        }

        if (Adapter->Halting)
            break;

        /* 2. Drain RX frames, firmware events, and TX credit releases */
        Activity += MtPollHif(Adapter);

        /* 3. Transmit queued 802.11 data / EAPOL frames */
        Activity += MtProcessTxQueue(Adapter);

        /* 4. Check scan / join timeouts */
        MtCheckTimeouts(Adapter);

        /* 5. Satisfy any pending NDIS pause barrier now that TX/RX iteration quiesced */
        MtCheckPauseBarrier(Adapter);

        if (Activity > 0)
        {
            LastActivityTime = KeQueryInterruptTime();
            IdlePolls = 0;
            continue;
        }

        /* The peer often answers within a fraction of a tick, so look again a
         * few times after a burst before giving up the processor. */
        if (Adapter->ConnState != MtConnIdle && IdlePolls < MT_IDLE_SPIN_POLLS)
        {
            IdlePolls++;
            KeStallExecutionProcessor(MT_IDLE_SPIN_US);
            continue;
        }

        /* Waits end on a clock tick; the default tick is far longer than the
         * polling intervals below. */
        if (TimerRaised != (Adapter->ScanInProgress || Adapter->ConnState != MtConnIdle))
        {
            TimerRaised = !TimerRaised;
            ExSetTimerResolution(TimerRaised ? MT_ACTIVE_TIMER_RESOLUTION : 0, TimerRaised);
        }

        /*
         * Adaptive idle sleep: keep 2 ms during scan and join, 1 ms during
         * active traffic bursts, and relax to 15 ms when connected and idle to
         * reduce shared SDIO bus contention with Bluetooth (FN2) on PIO-only
         * hosts.
         */
        if (Adapter->ScanInProgress ||
            (Adapter->ConnState != MtConnIdle && Adapter->ConnState != MtConnConnected))
        {
            WaitMs = 2;
        }
        else if (Adapter->ConnState == MtConnConnected)
        {
            ULONGLONG Now = KeQueryInterruptTime();

            WaitMs = (LastActivityTime != 0 &&
                      Now - LastActivityTime < MT_CONN_FAST_POLL_WINDOW_MS * MT_100NS_PER_MS)
                     ? 1 : 15;
        }
        else
        {
            WaitMs = 20;
        }

        Timeout.QuadPart = -WaitMs * (LONGLONG)MT_100NS_PER_MS;
        KeWaitForMultipleObjects(2, WaitObjects, WaitAny, Executive, KernelMode, FALSE, &Timeout, NULL);
    }

    if (TimerRaised)
        ExSetTimerResolution(0, FALSE);

    /* Cleanly disconnect (skipping all SDIO I/O on surprise removal) */
    if (Adapter->HardwareReady && !Adapter->SurpriseRemoved)
    {
        MtDisconnectInternal(Adapter, TRUE, FALSE, DOT11_DISASSOC_REASON_OS);
    }
    else
    {
        MtDrainTxQueue(Adapter, NDIS_STATUS_ADAPTER_REMOVED);
        MtClearAllKeys(Adapter, FALSE);
    }

    /* Close work admission atomically under lock, satisfy pause barrier, and splice remaining items */
    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->WorkerAccepting = FALSE;
    if (Adapter->PauseBarrierPending)
    {
        /* An unarmed pause sees WorkerAccepting clear and completes by itself */
        Adapter->PauseBarrierPending = FALSE;
        Adapter->WorkerPaused = TRUE;
        if (Adapter->Pausing && Adapter->PendingRxNbls == 0)
        {
            Adapter->Pausing = FALSE;
            CompletePause = TRUE;
        }
    }
    while (!IsListEmpty(&Adapter->WorkQueue))
    {
        PLIST_ENTRY Entry = RemoveHeadList(&Adapter->WorkQueue);
        InsertTailList(&RemainingWork, Entry);
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    if (CompletePause)
        NdisMPauseComplete(Adapter->MiniportAdapterHandle);

    while (!IsListEmpty(&RemainingWork))
    {
        PLIST_ENTRY Entry = RemoveHeadList(&RemainingWork);
        PMT_WORK_ITEM Item = CONTAINING_RECORD(Entry, MT_WORK_ITEM, Link);

        Item->Result = NDIS_STATUS_ADAPTER_REMOVED;
        MtCompleteWorkItem(Adapter, Item);
    }

    MtLog("SDIO worker thread exiting");
    KeSetEvent(&Adapter->WorkerExitEvent, IO_NO_INCREMENT, FALSE);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

NTSTATUS
MtWorkerStart(
    _In_ PMT_ADAPTER Adapter)
{
    HANDLE ThreadHandle = NULL;
    NTSTATUS Status;

    KeInitializeEvent(&Adapter->WorkerEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Adapter->StopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Adapter->WorkerStartEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Adapter->WorkerExitEvent, NotificationEvent, FALSE);

    Status = PsCreateSystemThread(&ThreadHandle,
                                  THREAD_ALL_ACCESS,
                                  NULL,
                                  NULL,
                                  NULL,
                                  MtWorkerThread,
                                  Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObReferenceObjectByHandle(ThreadHandle,
                                       THREAD_ALL_ACCESS,
                                       *PsThreadType,
                                       KernelMode,
                                       (PVOID *)&Adapter->WorkerThreadObj,
                                       NULL);
    ZwClose(ThreadHandle);
    if (!NT_SUCCESS(Status))
    {
        /* Release gated thread into immediate exit and wait so Adapter is never freed under it */
        NdisAcquireSpinLock(&Adapter->Lock);
        Adapter->Halting = TRUE;
        Adapter->WorkerAccepting = FALSE;
        NdisReleaseSpinLock(&Adapter->Lock);

        KeSetEvent(&Adapter->StopEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&Adapter->WorkerStartEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(&Adapter->WorkerExitEvent, Executive, KernelMode, FALSE, NULL);
        return Status;
    }

    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->WorkerRunning = TRUE;
    Adapter->WorkerAccepting = TRUE;
    NdisReleaseSpinLock(&Adapter->Lock);

    KeSetEvent(&Adapter->WorkerStartEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

VOID
MtWorkerStop(
    _In_ PMT_ADAPTER Adapter)
{
    if (!Adapter->WorkerRunning)
        return;

    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->Halting = TRUE;
    NdisReleaseSpinLock(&Adapter->Lock);

    KeSetEvent(&Adapter->WorkerStartEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&Adapter->StopEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&Adapter->WorkerEvent, IO_NO_INCREMENT, FALSE);

    if (Adapter->WorkerThreadObj)
    {
        KeWaitForSingleObject(Adapter->WorkerThreadObj, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Adapter->WorkerThreadObj);
        Adapter->WorkerThreadObj = NULL;
    }

    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->WorkerRunning = FALSE;
    Adapter->WorkerAccepting = FALSE;
    NdisReleaseSpinLock(&Adapter->Lock);
}

NDIS_STATUS
MtSubmitWork(
    _In_ PMT_ADAPTER Adapter,
    _Inout_ PMT_WORK_ITEM Item,
    _In_ BOOLEAN Synchronous)
{
    if (Item->PendingOid)
    {
        PMT_WORK_ITEM Copy = MtAllocate(sizeof(MT_WORK_ITEM));
        BOOLEAN Accepted = FALSE;

        if (!Copy)
            return NDIS_STATUS_RESOURCES;

        RtlCopyMemory(Copy, Item, sizeof(MT_WORK_ITEM));
        Copy->Synchronous = FALSE;

        NdisAcquireSpinLock(&Adapter->Lock);
        if (Adapter->WorkerAccepting && !Adapter->Halting)
        {
            InsertTailList(&Adapter->WorkQueue, &Copy->Link);
            Accepted = TRUE;
        }
        NdisReleaseSpinLock(&Adapter->Lock);

        if (!Accepted)
        {
            MtFree(Copy);
            return NDIS_STATUS_ADAPTER_NOT_READY;
        }

        KeSetEvent(&Adapter->WorkerEvent, IO_NO_INCREMENT, FALSE);
        return NDIS_STATUS_PENDING;
    }

    /* Avoid deadlocking if called recursively from the worker thread itself */
    if (Synchronous && PsGetCurrentThread() == Adapter->WorkerThreadObj)
    {
        if (Adapter->Halting)
            return NDIS_STATUS_ADAPTER_NOT_READY;
        Item->Synchronous = TRUE;
        MtExecuteWorkItem(Adapter, Item);
        return Item->Result;
    }

    if (Synchronous)
    {
        BOOLEAN Accepted = FALSE;

        /* Never silently downgrade synchronous work above PASSIVE_LEVEL */
        if (KeGetCurrentIrql() > PASSIVE_LEVEL)
            return NDIS_STATUS_ADAPTER_NOT_READY;

        Item->Synchronous = TRUE;
        KeInitializeEvent(&Item->DoneEvent, NotificationEvent, FALSE);

        NdisAcquireSpinLock(&Adapter->Lock);
        if (Adapter->WorkerAccepting && !Adapter->Halting)
        {
            InsertTailList(&Adapter->WorkQueue, &Item->Link);
            Accepted = TRUE;
        }
        NdisReleaseSpinLock(&Adapter->Lock);

        if (!Accepted)
            return NDIS_STATUS_ADAPTER_NOT_READY;

        KeSetEvent(&Adapter->WorkerEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(&Item->DoneEvent, Executive, KernelMode, FALSE, NULL);
        return Item->Result;
    }

    /* Fire-and-forget asynchronous submission */
    {
        PMT_WORK_ITEM Copy = MtAllocate(sizeof(MT_WORK_ITEM));
        BOOLEAN Accepted = FALSE;

        if (!Copy)
            return NDIS_STATUS_RESOURCES;

        RtlCopyMemory(Copy, Item, sizeof(MT_WORK_ITEM));
        Copy->Synchronous = FALSE;

        NdisAcquireSpinLock(&Adapter->Lock);
        if (Adapter->WorkerAccepting && !Adapter->Halting)
        {
            InsertTailList(&Adapter->WorkQueue, &Copy->Link);
            Accepted = TRUE;
        }
        NdisReleaseSpinLock(&Adapter->Lock);

        if (!Accepted)
        {
            MtFree(Copy);
            return NDIS_STATUS_ADAPTER_NOT_READY;
        }

        KeSetEvent(&Adapter->WorkerEvent, IO_NO_INCREMENT, FALSE);
        return NDIS_STATUS_SUCCESS;
    }
}

VOID
MtCancelPendingOid(
    _In_ PMT_ADAPTER Adapter,
    _In_ PVOID RequestId)
{
    LIST_ENTRY CancelList;
    PLIST_ENTRY Entry, Next;

    InitializeListHead(&CancelList);

    NdisAcquireSpinLock(&Adapter->Lock);
    for (Entry = Adapter->WorkQueue.Flink; Entry != &Adapter->WorkQueue; Entry = Next)
    {
        PMT_WORK_ITEM Item = CONTAINING_RECORD(Entry, MT_WORK_ITEM, Link);
        Next = Entry->Flink;
        if (Item->PendingOid && Item->PendingOid->RequestId == RequestId)
        {
            RemoveEntryList(Entry);
            InsertTailList(&CancelList, Entry);
        }
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    while (!IsListEmpty(&CancelList))
    {
        PMT_WORK_ITEM Item;

        Entry = RemoveHeadList(&CancelList);
        Item = CONTAINING_RECORD(Entry, MT_WORK_ITEM, Link);
        Item->Result = NDIS_STATUS_REQUEST_ABORTED;
        MtCompleteWorkItem(Adapter, Item);
    }
}
