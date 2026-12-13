/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     MT7668 HIF descriptor, firmware command/event, and 802.11 wire definitions
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 * NOTES:       All firmware command and descriptor layouts use standard C natural
 *              alignment matching the MT7668 N9/CR4 firmware ABI.
 */

#pragma once

#include <ntddk.h>

/* WHISR / WHIER interrupt bits */
#define WHISR_TX_DONE_INT               (1UL << 0)
#define WHISR_RX0_DONE_INT              (1UL << 1)
#define WHISR_RX1_DONE_INT              (1UL << 2)
#define WHISR_ABNORMAL_INT              (1UL << 3)
#define WHISR_D2H_SW_INT                (1UL << 31)
#define WHIER_DEFAULT_MASK              (WHISR_TX_DONE_INT | WHISR_RX0_DONE_INT | \
                                         WHISR_RX1_DONE_INT | WHISR_ABNORMAL_INT)

/* RAM firmware command IDs */
#define CMD_ID_BASIC_CONFIG             0x02
#define CMD_ID_SCAN_REQ_V2              0x03
#define CMD_ID_ADD_REMOVE_KEY           0x07
#define CMD_ID_DEFAULT_KEY_ID           0x08
#define CMD_ID_SET_RX_FILTER            0x0A
#define CMD_ID_SET_DOMAIN_INFO          0x0F
#define CMD_ID_BSS_ACTIVATE_CTRL        0x11
#define CMD_ID_SET_BSS_INFO             0x12
#define CMD_ID_UPDATE_STA_RECORD        0x13
#define CMD_ID_REMOVE_STA_RECORD        0x14
#define CMD_ID_INDICATE_PM_BSS_CONN     0x16
#define CMD_ID_INDICATE_PM_BSS_ABORT    0x17
#define CMD_ID_SCAN_CANCEL              0x1B
#define CMD_ID_CH_PRIVILEGE             0x1C
#define CMD_ID_SET_DBDC_PARMS           0x28

/* RAM firmware event IDs */
#define EVENT_ID_SCAN_DONE              0x0D
#define EVENT_ID_TX_DONE                0x0F
#define EVENT_ID_CH_PRIVILEGE           0x10

/* TX queue and page pool configuration */
#define MT_TC_AC0                       0
#define MT_TC_AC1                       1
#define MT_TC_AC2                       2
#define MT_TC_AC3                       3
#define MT_TC_CPU                       4
#define MT_TC_COUNT                     5

#define MT_TC0_INIT_PAGES               8
#define MT_TC1_INIT_PAGES               167
#define MT_TC2_INIT_PAGES               8
#define MT_TC3_INIT_PAGES               8
#define MT_TC4_INIT_PAGES               7

/* WTBL and BSS indices (AIS station uses BSS 0, OwnMAC 1; OwnMAC 0 is MBSS) */
#define MT_AIS_BSS_INDEX                0
#define MT_OWN_MAC_INDEX                1
#define MT_BMC_WLAN_INDEX               0
#define MT_AP_WLAN_INDEX                1
#define MT_AP_STA_INDEX                 0
#define MT_DEFAULT_WLAN_INDEX           31
#define MT_WTBL_RESERVED_ENTRY          255
#define MT_STA_REC_INVALID              0xFF

/* HIF TX descriptor fields (32-byte Long Format) */
#define MT_TXD_LONG_LENGTH              32
#define MT_TXD_APPEND_LENGTH            44
#define MT_TXD_PORT_LMAC                0
#define MT_TXD_PORT_MCU                 1
#define MT_TXD_LMAC_AC0                 0
#define MT_TXD_LMAC_AC1                 1
#define MT_TXD_MCU_Q0                   0
#define MT_TXD_MCU_Q1                   1
#define MT_TXD_PQ_BYTE(Port, Queue)     ((UCHAR)(((Port) << 7) | (((Queue) & 0x1F) << 2)))

#define MT_TXD_HDR_FMT_NON_80211        0
#define MT_TXD_HDR_FMT_CMD              1
#define MT_TXD_HDR_FMT_80211_NORMAL     2
#define MT_TXD_NON_80211_ETH_II         (1U << 4)
#define MT_TXD_FORMAT_LONG              (1U << 7)

#define MT_TXD_PKT_FMT_TXD              0
#define MT_TXD_PKT_FMT_CMD              2

#define MT_TXD_PWR_FIXED_RATE           (1U << 7)
#define MT_TXD_PROTECTED_FRAME          (1U << 1)
#define MT_TXD_SW_FORCE_TX              (1U << 4)
#define MT_TXD_REMAINING_TX_SHIFT       11
#define MT_TXD_DEFAULT_RETRY_LIMIT      30
#define MT_TXD_MGMT_REMAINING_TIME      61 /* 2000 ms in 32-TU units */
#define MT_TXD_TXS_TO_MCU               (1U << 1)
#define MT_TXD_PID_MIN                  1
#define MT_TXD_PID_MAX                  127

#define MT_TXD_APPEND_FLAG_CT_TXD       (1U << 0)

/* Fixed PHY rate codes (DW6 u2FixedRate / u2HwDefaultFixedRateCode) */
#define MT_RATE_CCK_1M                  0x0000
#define MT_RATE_OFDM_6M                 0x004B

/* HIF RX descriptor fields (16-byte base) */
#define MT_RXD_BASE_LENGTH              16
#define MT_RXD_PKT_TYPE_DATA            2
#define MT_RXD_PKT_TYPE_SW_DEFINED      7
#define MT_RXD_SW_EVENT_MASK            0xE00F
#define MT_RXD_SW_EVENT_VALUE           0xE000
#define MT_RXD_SW_MGMT_VALUE            0xE001

#define MT_RXD_GROUP1_BIT               (1U << 0)  /* 16 bytes (PN) */
#define MT_RXD_GROUP2_BIT               (1U << 1)  /* 8 bytes (Timestamp/CRC) */
#define MT_RXD_GROUP3_BIT               (1U << 2)  /* 24 bytes (RX vectors) */
#define MT_RXD_GROUP4_BIT               (1U << 3)  /* 16 bytes (HDR_TRAN) */

#define MT_RXD_HDR_OFFSET_BIT           (1U << 6)
#define MT_RXD_HDR_TRAN_BIT             (1U << 7)

#define MT_RXD_ERR_FCS                  (1U << 1)
#define MT_RXD_ERR_CIPHER_MISMATCH      (1U << 2)
#define MT_RXD_ERR_CIPHER_LEN           (1U << 3)
#define MT_RXD_ERR_ICV                  (1U << 4)
#define MT_RXD_ERR_TKIP_MIC             (1U << 5)
#define MT_RXD_ERR_EXT_MASK             0x03C0U    /* bits 6..9 (RXS_DW2_RX_nERR_BITMAP) */
#define MT_RXD_NULL_BIT                 (1U << 12)
#define MT_RXD_NDATA_MASK               0x3000
#define MT_RXD_NDATA_VALUE              0x2000
/* Deliberately exclude CIPHER_MISMATCH (bit 2): HW flags plaintext EAPOL frames with it.
 * Includes FCS (bit 1), CIPHER_LEN (bit 3), ICV (bit 4), TKIP_MIC (bit 5), and bits 6..9 = 0x03FA. */
#define MT_RXD_ERR_MASK                 (MT_RXD_ERR_FCS | MT_RXD_ERR_CIPHER_LEN | \
                                         MT_RXD_ERR_ICV | MT_RXD_ERR_TKIP_MIC | \
                                         MT_RXD_ERR_EXT_MASK)

/* Firmware enumerations */
#define MT_BAND_NULL                    0
#define MT_BAND_2G4                     1
#define MT_BAND_5G                      2

#define MT_NET_TYPE_AIS                 0
#define MT_OP_MODE_INFRA                0
#define MT_MEDIA_CONNECTED              0
#define MT_MEDIA_DISCONNECTED           1

#define MT_AUTH_MODE_OPEN               0
#define MT_AUTH_MODE_WPA_PSK            4
#define MT_AUTH_MODE_WPA2_PSK           7

#define MT_ENC_DISABLED                 1
#define MT_ENC_TKIP_ENABLED             4
#define MT_ENC_CCMP_ENABLED             6

#define MT_CIPHER_NONE                  0
#define MT_CIPHER_WEP40                 1
#define MT_CIPHER_TKIP                  2
#define MT_CIPHER_CCMP                  4
#define MT_CIPHER_WEP104                5

#define MT_SCAN_TYPE_PASSIVE            0
#define MT_SCAN_TYPE_ACTIVE             1
#define MT_SCAN_SSID_WILDCARD           (1U << 0)
#define MT_SCAN_SSID_SPECIFIED          (1U << 2)
#define MT_SCAN_CHANNEL_SPECIFIED       4

#define MT_CH_ACTION_REQ                0
#define MT_CH_ACTION_ABORT              1
#define MT_CH_REQ_TYPE_JOIN             0

#define MT_STA_TYPE_LEGACY_AP           0x41

#define MT_PHY_IDX_HR_DSSS              0
#define MT_PHY_IDX_ERP                  1
#define MT_PHY_IDX_OFDM                 3
#define MT_PHY_IDX_HT                   4

#define MT_PHY_BIT_HR_DSSS              (1U << 0)
#define MT_PHY_BIT_ERP                  (1U << 1)
#define MT_PHY_BIT_OFDM                 (1U << 3)
#define MT_PHY_BIT_HT                   (1U << 4)

#define MT_RATE_BIT_1M                  (1U << 0)
#define MT_RATE_BIT_2M                  (1U << 1)
#define MT_RATE_BIT_5_5M                (1U << 2)
#define MT_RATE_BIT_11M                 (1U << 3)
#define MT_RATE_BIT_6M                  (1U << 6)
#define MT_RATE_BIT_9M                  (1U << 7)
#define MT_RATE_BIT_12M                 (1U << 8)
#define MT_RATE_BIT_18M                 (1U << 9)
#define MT_RATE_BIT_24M                 (1U << 10)
#define MT_RATE_BIT_36M                 (1U << 11)
#define MT_RATE_BIT_48M                 (1U << 12)
#define MT_RATE_BIT_54M                 (1U << 13)

#define MT_RATE_SET_OFDM                (MT_RATE_BIT_6M | MT_RATE_BIT_9M | MT_RATE_BIT_12M | \
                                         MT_RATE_BIT_18M | MT_RATE_BIT_24M | MT_RATE_BIT_36M | \
                                         MT_RATE_BIT_48M | MT_RATE_BIT_54M)
#define MT_RATE_SET_BASIC_OFDM          (MT_RATE_BIT_6M | MT_RATE_BIT_12M | MT_RATE_BIT_24M)
#define MT_RATE_SET_CCK                 (MT_RATE_BIT_1M | MT_RATE_BIT_2M | MT_RATE_BIT_5_5M | MT_RATE_BIT_11M)
#define MT_RATE_SET_ERP                 (MT_RATE_SET_CCK | MT_RATE_SET_OFDM)

#define MT_RX_FILTER_DIRECTED           (1UL << 0)
#define MT_RX_FILTER_MULTICAST          (1UL << 1)
#define MT_RX_FILTER_ALL_MULTICAST      (1UL << 2)
#define MT_RX_FILTER_BROADCAST          (1UL << 3)
#define MT_RX_FILTER_PROMISCUOUS        (1UL << 5)
#define MT_RX_FILTER_DEFAULT            (MT_RX_FILTER_DIRECTED | MT_RX_FILTER_MULTICAST | \
                                         MT_RX_FILTER_ALL_MULTICAST | MT_RX_FILTER_BROADCAST)

/* IEEE 802.11 frame and IE definitions */
#define IEEE80211_FC_TYPE_MASK          0x0C
#define IEEE80211_FC_SUBTYPE_MASK       0xF0
#define IEEE80211_FC_TYPE_MGMT          0x00
#define IEEE80211_FC_TYPE_DATA          0x08

#define IEEE80211_FC0_ASSOC_REQ         0x00
#define IEEE80211_FC0_ASSOC_RESP        0x10
#define IEEE80211_FC0_PROBE_RESP        0x50
#define IEEE80211_FC0_BEACON            0x80
#define IEEE80211_FC0_DISASSOC          0xA0
#define IEEE80211_FC0_AUTH              0xB0
#define IEEE80211_FC0_DEAUTH            0xC0
#define IEEE80211_FC0_DATA              0x08
#define IEEE80211_FC0_QOS_DATA          0x88

#define IEEE80211_FC1_DIR_MASK          0x03
#define IEEE80211_FC1_TODS              0x01
#define IEEE80211_FC1_FROMDS            0x02
#define IEEE80211_FC1_PROTECTED         0x40

#define IEEE80211_IE_SSID               0
#define IEEE80211_IE_SUPP_RATES         1
#define IEEE80211_IE_DS_PARAM           3
#define IEEE80211_IE_TIM                5
#define IEEE80211_IE_HT_CAP             45
#define IEEE80211_IE_RSN                48
#define IEEE80211_IE_EXT_RATES          50
#define IEEE80211_IE_VENDOR             221

#define IEEE80211_ETHERTYPE_EAPOL       0x888E
#define IEEE80211_ETHERTYPE_ARP         0x0806
#define IEEE80211_ETHERTYPE_IPV4        0x0800
#define IEEE80211_ETHERTYPE_IPV6        0x86DD

#define MT_ETH_HDR_LEN                  14
#define MT_DOT11_HDR_LEN                24
#define MT_SNAP_HDR_LEN                 8

/* Naturally-aligned HIF descriptors and firmware command payloads */

typedef struct _MT_TX_DESC
{
    USHORT TxByteCount;
    UCHAR EtherOffset;
    UCHAR PortQueue;
    UCHAR WlanIdx;
    UCHAR HeaderFormat;
    UCHAR HeaderPadding;
    UCHAR OwnMac;
    UCHAR TypeSubType;
    UCHAR Frag;
    UCHAR RemainingTxTime;
    UCHAR PowerOffset;
    USHORT TxCountLimit;
    USHORT SeqNum;
    ULONG PnPart1;
    UCHAR PacketId;
    UCHAR TxStatus;
    USHORT PnPart2;
    USHORT AntId;
    USHORT FixedRate;
    USHORT SwTxTime;
    USHORT PseFid;
} MT_TX_DESC, *PMT_TX_DESC;

C_ASSERT(sizeof(MT_TX_DESC) == 32);

typedef struct _MT_TX_DESC_APPEND
{
    USHORT PktFlags;
    USHORT MsduToken;
    UCHAR BssIndex;
    UCHAR Reserved[2];
    UCHAR BufNum;
    ULONG BufPtr[6];
    USHORT BufLen[6];
} MT_TX_DESC_APPEND, *PMT_TX_DESC_APPEND;

C_ASSERT(sizeof(MT_TX_DESC_APPEND) == 44);

typedef struct _MT_RX_DESC
{
    USHORT RxByteCount;
    USHORT PktType;
    UCHAR MatchPacket;
    UCHAR ChanFreq;
    UCHAR HeaderLen;
    UCHAR Bssid;
    UCHAR WlanIdx;
    UCHAR TidSecMode;
    USHORT StatusFlag;
    ULONG PatternFilterInfo;
} MT_RX_DESC, *PMT_RX_DESC;

C_ASSERT(sizeof(MT_RX_DESC) == 16);

typedef struct _MT_RX_GROUP3
{
    ULONG RxVector[6];
} MT_RX_GROUP3, *PMT_RX_GROUP3;

C_ASSERT(sizeof(MT_RX_GROUP3) == 24);

typedef struct _MT_CMD_BASIC_CONFIG
{
    UCHAR Native80211;
    UCHAR AssertPath;
    UCHAR DebugLevel;
    UCHAR Reserved1;
    USHORT RxChecksum;
    USHORT TxChecksum;
    UCHAR SegmentCtrl;
    UCHAR Reserved2[3];
} MT_CMD_BASIC_CONFIG;

C_ASSERT(sizeof(MT_CMD_BASIC_CONFIG) == 12);

typedef struct _MT_CMD_SUBBAND
{
    UCHAR RegClass;
    UCHAR Band;
    UCHAR ChannelSpan;
    UCHAR FirstChannel;
    UCHAR NumChannels;
    UCHAR Reserved[3];
} MT_CMD_SUBBAND;

typedef struct _MT_CMD_SET_DOMAIN_INFO
{
    USHORT CountryCode;
    USHORT SetPassiveScan;
    MT_CMD_SUBBAND SubBand[6];
    UCHAR Bw2G4;
    UCHAR Bw5G;
    UCHAR Reserved[2];
} MT_CMD_SET_DOMAIN_INFO;

C_ASSERT(sizeof(MT_CMD_SET_DOMAIN_INFO) == 56);

typedef struct _MT_CMD_BSS_ACTIVATE
{
    UCHAR BssIndex;
    UCHAR Active;
    UCHAR NetworkType;
    UCHAR OwnMacIndex;
    UCHAR BssMacAddr[6];
    UCHAR BmcWlanIndex;
    UCHAR Reserved;
} MT_CMD_BSS_ACTIVATE;

C_ASSERT(sizeof(MT_CMD_BSS_ACTIVATE) == 12);

typedef struct _MT_CMD_RX_FILTER
{
    ULONG Filter;
    UCHAR Reserved[64];
} MT_CMD_RX_FILTER;

C_ASSERT(sizeof(MT_CMD_RX_FILTER) == 68);

typedef struct _MT_CMD_SCAN_SSID
{
    ULONG SsidLen;
    UCHAR Ssid[32];
} MT_CMD_SCAN_SSID;

typedef struct _MT_CMD_CHAN_INFO
{
    UCHAR Band;
    UCHAR ChannelNum;
} MT_CMD_CHAN_INFO;

typedef struct _MT_CMD_SCAN_REQ_V2
{
    UCHAR SeqNum;
    UCHAR BssIndex;
    UCHAR ScanType;
    UCHAR SsidType;
    UCHAR SsidNum;
    UCHAR NumProbeReq;
    UCHAR Reserved1[2];
    MT_CMD_SCAN_SSID Ssid[4];
    USHORT ProbeDelayTime;
    USHORT ChannelDwellTime;
    USHORT TimeoutValue;
    UCHAR ChannelType;
    UCHAR ChannelListNum;
    MT_CMD_CHAN_INFO ChannelList[32];
    USHORT IeLen;
    UCHAR Ie[600];
    UCHAR ScnCtrlFlag;
    UCHAR Reserved2;
    MT_CMD_CHAN_INFO ChannelListExt[32];
    UCHAR PerChanCtrl[32];
    UCHAR PerExtChanCtrl[32];
    UCHAR ListenTime;
    UCHAR Reserved3[3];
} MT_CMD_SCAN_REQ_V2;

C_ASSERT(FIELD_OFFSET(MT_CMD_SCAN_REQ_V2, Ie) == 226);
C_ASSERT(sizeof(MT_CMD_SCAN_REQ_V2) == 960);

typedef struct _MT_CMD_SCAN_CANCEL
{
    UCHAR SeqNum;
    UCHAR IsExtChannel;
    UCHAR Reserved[2];
} MT_CMD_SCAN_CANCEL;

C_ASSERT(sizeof(MT_CMD_SCAN_CANCEL) == 4);

typedef struct _MT_CMD_CH_PRIVILEGE
{
    UCHAR BssIndex;
    UCHAR TokenId;
    UCHAR Action;
    UCHAR PrimaryChannel;
    UCHAR RfSco;
    UCHAR RfBand;
    UCHAR RfChannelWidth;
    UCHAR RfCenterFreqSeg1;
    UCHAR RfCenterFreqSeg2;
    UCHAR ReqType;
    UCHAR DbdcBand;
    UCHAR Reserved1;
    ULONG MaxInterval;
    UCHAR Reserved2[8];
} MT_CMD_CH_PRIVILEGE;

C_ASSERT(sizeof(MT_CMD_CH_PRIVILEGE) == 24);

typedef struct _MT_CMD_BSS_RLM_PARAM
{
    UCHAR BssIndex;
    UCHAR RfBand;
    UCHAR PrimaryChannel;
    UCHAR RfSco;
    UCHAR ErpProtectMode;
    UCHAR HtProtectMode;
    UCHAR GfOperationMode;
    UCHAR TxRifsMode;
    USHORT HtOpInfo3;
    USHORT HtOpInfo2;
    UCHAR HtOpInfo1;
    UCHAR UseShortPreamble;
    UCHAR UseShortSlotTime;
    UCHAR VhtChannelWidth;
    UCHAR VhtChannelFreqS1;
    UCHAR VhtChannelFreqS2;
    USHORT VhtBasicMcsSet;
    UCHAR Nss;
} MT_CMD_BSS_RLM_PARAM;

C_ASSERT(sizeof(MT_CMD_BSS_RLM_PARAM) == 22);

typedef struct _MT_CMD_SET_BSS_INFO
{
    UCHAR BssIndex;
    UCHAR ConnectionState;
    UCHAR CurrentOpMode;
    UCHAR SsidLen;
    UCHAR Ssid[32];
    UCHAR Bssid[6];
    UCHAR IsQbss;
    UCHAR Reserved1;
    USHORT OperationalRateSet;
    USHORT BssBasicRateSet;
    UCHAR StaRecIdxOfAp;
    /* 1-byte natural padding before USHORT HwDefaultFixedRateCode */
    USHORT HwDefaultFixedRateCode;
    UCHAR NonHtBasicPhyType;
    UCHAR AuthMode;
    UCHAR EncStatus;
    UCHAR PhyTypeSet;
    UCHAR WapiMode;
    UCHAR IsApMode;
    UCHAR BmcWlanIndex;
    UCHAR HiddenSsidMode;
    UCHAR DisconnectDetectTh;
    ULONG PrivateData;
    MT_CMD_BSS_RLM_PARAM BssRlmParam;
    UCHAR DbdcBand;
    UCHAR WmmSet;
    UCHAR DbdcAction;
    UCHAR Nss;
    UCHAR Reserved2[20];
} MT_CMD_SET_BSS_INFO;

C_ASSERT(FIELD_OFFSET(MT_CMD_SET_BSS_INFO, HwDefaultFixedRateCode) == 50);
C_ASSERT(FIELD_OFFSET(MT_CMD_SET_BSS_INFO, PrivateData) == 64);
C_ASSERT(FIELD_OFFSET(MT_CMD_SET_BSS_INFO, BssRlmParam) == 68);
C_ASSERT(sizeof(MT_CMD_SET_BSS_INFO) == 116);

typedef struct _MT_TXBF_PFMU_STA_INFO
{
    USHORT PfmuId;
    UCHAR SuMu;
    UCHAR ETxBfCap;
    UCHAR SoundingPhy;
    UCHAR NdpaRate;
    UCHAR NdpRate;
    UCHAR ReptPollRate;
    UCHAR TxMode;
    UCHAR Nc;
    UCHAR Nr;
    UCHAR Cbw;
    UCHAR TotMemRequire;
    UCHAR MemRequire20M;
    UCHAR MemRow0;
    UCHAR MemCol0;
    UCHAR MemRow1;
    UCHAR MemCol1;
    UCHAR MemRow2;
    UCHAR MemCol2;
    UCHAR MemRow3;
    UCHAR MemCol3;
    USHORT SmartAnt;
    UCHAR SeIdx;
    UCHAR IBfTimeOut;
    UCHAR IBfDbw;
    UCHAR IBfNcol;
    UCHAR IBfNrow;
    UCHAR Reserved[3];
} MT_TXBF_PFMU_STA_INFO;

C_ASSERT(sizeof(MT_TXBF_PFMU_STA_INFO) == 32);

typedef struct _MT_CMD_UPDATE_STA_RECORD
{
    UCHAR StaIndex;
    UCHAR StaType;
    UCHAR MacAddr[6];
    USHORT AssocId;
    USHORT ListenInterval;
    UCHAR BssIndex;
    UCHAR DesiredPhyTypeSet;
    USHORT DesiredNonHtRateSet;
    USHORT BssBasicRateSet;
    UCHAR IsQoS;
    UCHAR IsUapsdSupported;
    UCHAR StaState;
    UCHAR McsSet;
    UCHAR SupMcs32;
    UCHAR Reserved1;
    UCHAR RxMcsBitmask[10];
    USHORT RxHighestSupportedRate;
    ULONG TxRateInfo;
    USHORT HtCapInfo;
    USHORT HtExtendedCap;
    ULONG TxBeamformingCap;
    UCHAR AmpduParam;
    UCHAR AselCap;
    UCHAR Rcpi;
    UCHAR NeedResp;
    UCHAR UapsdAc;
    UCHAR UapsdSp;
    UCHAR WlanIndex;
    UCHAR BmcWlanIndex;
    ULONG VhtCapInfo;
    USHORT VhtRxMcsMap;
    USHORT VhtRxHighestRate;
    USHORT VhtTxMcsMap;
    USHORT VhtTxHighestRate;
    UCHAR RtsPolicy;
    UCHAR VhtOpMode;
    UCHAR TrafficDataType;
    UCHAR TxGfMode;
    UCHAR TxSgiMode;
    UCHAR TxStbcMode;
    USHORT HwDefaultFixedRateCode;
    UCHAR TxAmpdu;
    UCHAR RxAmpdu;
    ULONG FixedPhyRate;
    USHORT MaxLinkSpeed;
    USHORT MinLinkSpeed;
    ULONG Flags;
    UCHAR TxBaSize;
    UCHAR RxBaSize;
    UCHAR Reserved3[2];
    MT_TXBF_PFMU_STA_INFO TxBfPfmuInfo;
    UCHAR TxAmsduInAmpdu;
    UCHAR RxAmsduInAmpdu;
    UCHAR Reserved5[2];
    ULONG TxMaxAmsduInAmpduLen;
} MT_CMD_UPDATE_STA_RECORD;

C_ASSERT(FIELD_OFFSET(MT_CMD_UPDATE_STA_RECORD, WlanIndex) == 54);
C_ASSERT(FIELD_OFFSET(MT_CMD_UPDATE_STA_RECORD, VhtCapInfo) == 56);
C_ASSERT(FIELD_OFFSET(MT_CMD_UPDATE_STA_RECORD, HwDefaultFixedRateCode) == 74);
C_ASSERT(FIELD_OFFSET(MT_CMD_UPDATE_STA_RECORD, TxBfPfmuInfo) == 96);
C_ASSERT(sizeof(MT_CMD_UPDATE_STA_RECORD) == 136);

typedef struct _MT_CMD_REMOVE_STA_RECORD
{
    UCHAR ActionType;
    UCHAR StaIndex;
    UCHAR BssIndex;
    UCHAR Reserved;
} MT_CMD_REMOVE_STA_RECORD;

C_ASSERT(sizeof(MT_CMD_REMOVE_STA_RECORD) == 4);

typedef struct _MT_CMD_PM_BSS_CONNECTED
{
    UCHAR BssIndex;
    UCHAR DtimPeriod;
    USHORT AssocId;
    USHORT BeaconInterval;
    USHORT AtimWindow;
    UCHAR IsUapsdConnection;
    UCHAR BmpDeliveryAc;
    UCHAR BmpTriggerAc;
    UCHAR Reserved;
} MT_CMD_PM_BSS_CONNECTED;

C_ASSERT(sizeof(MT_CMD_PM_BSS_CONNECTED) == 12);

typedef struct _MT_CMD_PM_BSS_ABORT
{
    UCHAR BssIndex;
    UCHAR Reserved[3];
} MT_CMD_PM_BSS_ABORT;

C_ASSERT(sizeof(MT_CMD_PM_BSS_ABORT) == 4);

typedef struct _MT_CMD_KEY
{
    UCHAR AddRemove;
    UCHAR TxKey;
    UCHAR KeyType;
    UCHAR IsAuthenticator;
    UCHAR PeerAddr[6];
    UCHAR BssIdx;
    UCHAR AlgorithmId;
    UCHAR KeyId;
    UCHAR KeyLen;
    UCHAR WlanIndex;
    UCHAR MgmtProtection;
    UCHAR KeyMaterial[32];
    UCHAR KeyRsc[16];
} MT_CMD_KEY;

C_ASSERT(sizeof(MT_CMD_KEY) == 64);

typedef struct _MT_CMD_DEFAULT_KEY
{
    UCHAR BssIdx;
    UCHAR KeyId;
    UCHAR WlanIndex;
    UCHAR Multicast;
} MT_CMD_DEFAULT_KEY;

C_ASSERT(sizeof(MT_CMD_DEFAULT_KEY) == 4);

typedef struct _MT_CMD_DBDC_SETTING
{
    UCHAR DbdcEn;
    UCHAR WmmBandBitmap;
    UCHAR UpdateSettingNextChReq;
    UCHAR Reserved1;
    UCHAR Reserved2[32];
} MT_CMD_DBDC_SETTING;

C_ASSERT(sizeof(MT_CMD_DBDC_SETTING) == 36);

typedef struct _MT_EVENT_CH_PRIVILEGE
{
    UCHAR BssIndex;
    UCHAR TokenId;
    UCHAR Status;
    UCHAR PrimaryChannel;
    UCHAR RfSco;
    UCHAR RfBand;
    UCHAR RfChannelWidth;
    UCHAR RfCenterFreqSeg1;
    UCHAR RfCenterFreqSeg2;
    UCHAR ReqType;
    UCHAR DbdcBand;
    UCHAR Reserved1;
    ULONG GrantInterval;
    UCHAR Reserved2[8];
} MT_EVENT_CH_PRIVILEGE;

C_ASSERT(sizeof(MT_EVENT_CH_PRIVILEGE) == 24);

typedef struct _MT_EVENT_TX_DONE
{
    UCHAR PacketSeq;
    UCHAR Status;
    USHORT SequenceNumber;
    UCHAR WlanIndex;
    UCHAR TxCount;
    USHORT TxRate;
    UCHAR Flag;
    UCHAR Tid;
    UCHAR RspRate;
    UCHAR RateTableIdx;
    UCHAR Bandwidth;
    UCHAR TxPower;
    UCHAR Reserved0[2];
    ULONG TxDelay;
    ULONG Timestamp;
    ULONG AppliedFlag;
    UCHAR RawTxS[28];
    UCHAR Reserved1[32];
} MT_EVENT_TX_DONE;

C_ASSERT(sizeof(MT_EVENT_TX_DONE) == 88);
