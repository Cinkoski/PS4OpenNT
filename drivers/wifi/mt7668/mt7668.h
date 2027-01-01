/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Driver definitions for the MT7668 SDIO wireless adapter
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 * NOTES:       The host interface protocol (MCR registers, init commands,
 *              firmware download, scan/connect commands) follows the MediaTek
 *              gen4 hardware/firmware protocol; all code is original GPL-3.0.
 */

#pragma once

#include <ntddk.h>
#include <ndis.h>
#include <windot11.h>
#include <ntddsd.h>
#include <ntstrsafe.h>
#include "fw.h"

#define MT_TAG                          '8667'

#define MT_ADDRESS_LENGTH               6
#define MT_MTU_SIZE                     1500
#define MT_MAX_80211_FRAME              2346
#define MT_LINK_SPEED_BPS               150000000ULL
#define MT_TX_QUEUE_DEPTH               32
#define MT_RX_QUEUE_DEPTH               32

/* SDIO */
#define MT_SDIO_FUNCTION                1
#define MT_SDIO_BLOCK_SIZE              512
#define MT_BLOCK_MODE_MAX_FAILURES      3
#define MT_SDIO_MAX_ADDRESS             0x1FFFF
#define MT_IO_BUFFER_SIZE               0x1000
#define MT_RX_BUFFER_SIZE               0x2000
#define MT_TX_BUFFER_SIZE               0x2000
#define MT_CMD_MAX_PAYLOAD              1280

/* Function 1 MCR (host interface) registers */
#define MCR_WCIR                        0x0000
#define MCR_WHLPCR                      0x0004
#define MCR_WHCR                        0x000C
#define MCR_WHISR                       0x0010
#define MCR_WHIER                       0x0014
#define MCR_WASR                        0x0020
#define MCR_WSICR                       0x0024
#define MCR_WTDR1                       0x0034
#define MCR_WRDR0                       0x0050
#define MCR_WRDR1                       0x0054
#define MCR_H2DSM0R                     0x0070
#define MCR_D2HRM0R                     0x0078
#define MCR_D2HRM1R                     0x007C
#define MCR_WRPLR                       0x0090
#define MCR_X86_WORKAROUND              0x00C4
#define MCR_WTQCR0                      0x0130
#define MCR_SWPCDBGR                    0x0154

#define WCIR_WLAN_READY                 (1UL << 21)
#define WCIR_POR_INDICATOR              (1UL << 20)
#define WCIR_REVISION(v)                (((v) >> 16) & 0xF)
#define WCIR_CHIP_ID(v)                 ((v) & 0xFFFF)

#define WHLPCR_FW_OWN_REQ_CLR           (1UL << 9)
#define WHLPCR_FW_OWN_REQ_SET           (1UL << 8)
#define WHLPCR_IS_DRIVER_OWN            (1UL << 8)
#define WHLPCR_INT_EN_CLR               (1UL << 1)
#define WHLPCR_INT_EN_SET               (1UL << 0)

#define WHCR_RX_ENHANCE_MODE_EN         (1UL << 16)
#define WHCR_MAX_HIF_RX_LEN_NUM         (0x3FUL << 8)
#define WHCR_W_INT_CLR_CTRL             (1UL << 1)

/* PSE command header and the init (ROM) command set */
#define MT_CMD_HEADER_LENGTH            64
#define MT_CMD_PQ_ID                    0x8000
#define MT_CMD_PDA_PQ_ID                0xF800
#define MT_CMD_PACKET_TYPE_ID           0xA0
#define MT_PKT_FT_CMD                   2
#define MT_PKT_FT_PDA_FWDL              3
#define MT_S2D_INDEX_CMD_H2N_H2C        3

#define INIT_CMD_DOWNLOAD_CONFIG        0x01
#define INIT_CMD_WIFI_START             0x02
#define INIT_CMD_ACCESS_REG             0x03
#define INIT_CMD_PATCH_START            0x05
#define INIT_CMD_PATCH_FINISH           0x07
#define INIT_CMD_PATCH_SEMA_CONTROL     0x10

#define INIT_EVENT_CMD_RESULT           0x01
#define INIT_EVENT_ACCESS_REG           0x02
#define INIT_EVENT_PATCH_SEMA_CTRL      0x04

#define MT_TOP_HVR_ADDR                 0x80021000UL
#define MT_TOP_FVR_ADDR                 0x80021004UL

#define PATCH_STATUS_NO_SEMA_NEED_PATCH 0
#define PATCH_STATUS_NO_NEED_TO_PATCH   1
#define PATCH_STATUS_GET_SEMA_NEED_PATCH 2

#define DL_MODE_ENCRYPTION              (1UL << 0)
#define DL_MODE_KEY_INDEX_MASK          (3UL << 1)
#define DL_MODE_RESET_OPTION            (1UL << 3)
#define DL_MODE_WORKING_PDA             (1UL << 4)
#define DL_MODE_ACK                     (1UL << 31)

#define START_WORKING_PDA_OPTION        (1UL << 2)

#define MT_PATCH_ADDRESS                0x000C8000
#define MT_PATCH_HEADER_LENGTH          30
#define MT_FW_TAILER_LENGTH             36
#define MT_FW_CHUNK_SIZE                1408

/* Normal (RAM firmware) commands and events */
#define CMD_ID_DUMMY                    0x00
#define CMD_ID_NIC_POWER_CTRL           0x04
#define CMD_ID_KEEP_FULL_PWR            0x2A
#define CMD_ID_GET_NIC_CAPABILITY       0x80
#define CMD_ID_GET_NIC_CAPABILITY_V2    0x8A
#define CMD_ID_LAYER_0_EXT_MAGIC_NUM    0xED
#define EXT_CMD_ID_EFUSE_BUFFER_MODE    0x21
#define EVENT_ID_NIC_CAPABILITY         0x01
#define EVENT_ID_NIC_CAPABILITY_V2      0xEC
#define EVENT_ID_LAYER_0_EXT_MAGIC_NUM  0xED
#define EXT_EVENT_ID_CMD_RESULT         0x00
#define MT_TAG_CAP_TX_EFUSEADDRESS      0x01
#define MT_EFUSE_DEFAULT_START          0x03A
#define MT_EFUSE_DEFAULT_END            0x1D9
#define MT_EFUSE_MAX_BUFFER_SIZE        1200
#define MT_EVENT_PACKET_TYPE            0xE000

/* RX event offsets (16-byte RXD first) */
#define MT_EVT_LENGTH                   16
#define MT_EVT_TYPE                     18
#define MT_EVT_EID                      20
#define MT_EVT_SEQ                      21
#define MT_INIT_EVT_BUFFER              24
#define MT_EVT_BUFFER                   28

/* Legacy location; C:\FW is searched first (ps4/ps4fw_path.h) */
#define MT_FIRMWARE_DIR                 L"\\SystemRoot\\System32\\drivers\\mediatek\\"
#define MT_PATCH_E1_FILE                MT_FIRMWARE_DIR L"mt7668_patch_e1_hdr.bin"
#define MT_PATCH_E2_FILE                MT_FIRMWARE_DIR L"mt7668_patch_e2_hdr.bin"
#define MT_N9_FILE                      MT_FIRMWARE_DIR L"WIFI_RAM_CODE_MT7668.bin"
#define MT_CR4_FILE                     MT_FIRMWARE_DIR L"WIFI_RAM_CODE2_SDIO_MT7668.bin"
#define MT_EEPROM_E1_FILE               MT_FIRMWARE_DIR L"EEPROM_MT7668_e1.bin"
#define MT_EEPROM_E2_FILE               MT_FIRMWARE_DIR L"EEPROM_MT7668.bin"
#define MT_FIRMWARE_MAX_SIZE            (2 * 1024 * 1024)

/* M6 / M7 limits */
#define MT_MAX_BSS_ENTRIES              64
#define MT_MAX_BSS_IE_LEN               1024
#define MT_MAX_ASSOC_BODY_LEN           512
#define MT_MAX_PRIVACY_EXEMPTIONS       16
#define MT_MAX_GTK_KEYS                 4

#define MT_CIPHER_MASK_TKIP             (1U << 0)
#define MT_CIPHER_MASK_CCMP             (1U << 1)
#define MT_AKM_MASK_8021X               (1U << 0)
#define MT_AKM_MASK_PSK                 (1U << 1)

/* Cached BSS entry populated from received Beacons and Probe Responses */
typedef struct _MT_BSS_ENTRY
{
    BOOLEAN Valid;
    UCHAR Bssid[MT_ADDRESS_LENGTH];
    UCHAR Ssid[DOT11_SSID_MAX_LENGTH];
    ULONG SsidLen;
    UCHAR Channel;
    UCHAR Band;
    UCHAR Rcpi;
    UCHAR DtimPeriod;
    LONG Rssi;
    USHORT BeaconInterval;
    USHORT Capability;
    ULONGLONG Timestamp;
    ULONGLONG HostTimestamp;
    BOOLEAN HasWmm;
    BOOLEAN HasHt;
    BOOLEAN HasRsn;
    BOOLEAN HasWpa;
    USHORT HtCapInfo;
    UCHAR AmpduParam;
    UCHAR RsnGroupCipher;
    UCHAR RsnPairwiseMask;
    UCHAR RsnAkmMask;
    UCHAR WpaGroupCipher;
    UCHAR WpaPairwiseMask;
    UCHAR WpaAkmMask;
    USHORT IeLen;
    UCHAR IeBuf[MT_MAX_BSS_IE_LEN];
} MT_BSS_ENTRY, *PMT_BSS_ENTRY;

/* MLME connection state (owned by worker thread) */
typedef enum _MT_CONN_STATE
{
    MtConnIdle = 0,
    MtConnPreScan,
    MtConnWaitChPriv,
    MtConnWaitAuth,
    MtConnWaitAssoc,
    MtConnConnected
} MT_CONN_STATE;

/* PASSIVE_LEVEL worker operations */
typedef enum _MT_WORK_OP
{
    MtWorkScan = 1,
    MtWorkConnect,
    MtWorkDisconnect,
    MtWorkReset,
    MtWorkSetKey,
    MtWorkSetKeys,
    MtWorkSetDefaultKeyId,
    MtWorkSetRxFilter,
    MtWorkSetRadioState
} MT_WORK_OP;

typedef struct _MT_KEY_PARAMS
{
    BOOLEAN Add;
    BOOLEAN IsPairwise;
    UCHAR PeerAddr[MT_ADDRESS_LENGTH];
    UCHAR AlgorithmId;      /* MT_CIPHER_* */
    UCHAR KeyId;
    UCHAR KeyLen;
    UCHAR KeyMaterial[32];
} MT_KEY_PARAMS, *PMT_KEY_PARAMS;

typedef struct _MT_WORK_ITEM
{
    LIST_ENTRY Link;
    MT_WORK_OP Op;
    KEVENT DoneEvent;
    BOOLEAN Synchronous;
    NDIS_STATUS Result;
    PNDIS_OID_REQUEST PendingOid;
    ULONG OidBytesRead;
    union
    {
        struct
        {
            BOOLEAN HasSsid;
            UCHAR Ssid[DOT11_SSID_MAX_LENGTH];
            ULONG SsidLen;
        } Scan;
        MT_KEY_PARAMS Key;
        struct
        {
            ULONG Count;
            PMT_KEY_PARAMS Keys;
        } KeyBatch;
        ULONG DefaultKeyId;
        ULONG PacketFilter;
        BOOLEAN RadioOn;
        struct
        {
            BOOLEAN SetDefaultMib;
        } Reset;
    } u;
} MT_WORK_ITEM, *PMT_WORK_ITEM;

/* Queued TX NBL entry */
typedef struct _MT_TX_ENTRY
{
    LIST_ENTRY Link;
    PNET_BUFFER_LIST Nbl;
    PNET_BUFFER NextNb;
} MT_TX_ENTRY, *PMT_TX_ENTRY;

/* Reusable small MDL storage for byte-mode SDIO transfers (avoids IoAllocateMdl churn) */
typedef struct _MT_PIECE_MDL
{
    MDL Mdl;
    PFN_NUMBER Pages[4];
} MT_PIECE_MDL, *PMT_PIECE_MDL;

/* RX NBL packet container returned via MiniportReturnNetBufferLists */
typedef struct _MT_RX_PACKET
{
    struct _MT_ADAPTER *Adapter;
    PNET_BUFFER_LIST Nbl;
    PMDL Mdl;
    DOT11_EXTSTA_RECV_CONTEXT RecvContext;
    UCHAR Buffer[MT_MAX_80211_FRAME];
} MT_RX_PACKET, *PMT_RX_PACKET;

typedef struct _MT_ADAPTER
{
    NDIS_HANDLE MiniportAdapterHandle;
    PDEVICE_OBJECT PhysicalDeviceObject;
    PDEVICE_OBJECT LowerDeviceObject;

    SDBUS_INTERFACE_STANDARD SdBus;
    BOOLEAN SdBusOpened;
    BOOLEAN ByteModeOnly;
    UCHAR BlockModeFailures;
    BOOLEAN DriverOwn;
    BOOLEAN FirmwareRunning;
    BOOLEAN HardwareReady;
    BOOLEAN Disable5G;
    BOOLEAN DataPathRunning;
    BOOLEAN Pausing;
    BOOLEAN WorkerPaused;
    BOOLEAN PauseBarrierPending;
    BOOLEAN Halting;
    BOOLEAN SurpriseRemoved;
    BOOLEAN RxMorePending;

    PUCHAR IoBuffer;
    PMDL IoMdl;
    PUCHAR RxBuffer;
    PMDL RxMdl;
    ULONG RxLength;
    PUCHAR TxBuffer;
    PMDL TxMdl;
    MT_PIECE_MDL PieceMdl;
    ULONG IoErrors;
    ULONG BadRxLogCount;

    UCHAR CmdSeq;
    UCHAR ScanSeq;
    UCHAR ChPrivToken;
    UCHAR TxPid;
    USHORT MgmtSeq;

    /* TX credit counters (init uses TxCredits; runtime uses TcCredits[]) */
    ULONG TxCredits;
    ULONG TcCredits[MT_TC_COUNT];
    ULONG TcMaxCredits[MT_TC_COUNT];

    ULONG ChipId;
    ULONG ChipRevision;
    USHORT FwVersion;
    USHORT ProductId;

    UCHAR PermanentAddress[MT_ADDRESS_LENGTH];
    UCHAR CurrentAddress[MT_ADDRESS_LENGTH];

    /* Synchronisation and PASSIVE_LEVEL SDIO worker thread */
    NDIS_SPIN_LOCK Lock;
    LIST_ENTRY WorkQueue;
    LIST_ENTRY TxQueue;
    KEVENT WorkerEvent;
    KEVENT StopEvent;
    KEVENT WorkerStartEvent;
    KEVENT WorkerExitEvent;
    KEVENT RxDrainEvent;
    PETHREAD WorkerThreadObj;
    BOOLEAN WorkerRunning;
    BOOLEAN WorkerAccepting;

    /* NDIS RX NBL pool and packet lookaside */
    NDIS_HANDLE RxNblPool;
    NPAGED_LOOKASIDE_LIST RxPacketLookaside;
    BOOLEAN RxLookasideInit;
    LONG PendingRxNbls;

    /* Preallocated TX scratch buffers (owned exclusively by MtWorkerThread) */
    UCHAR TxRawBuf[MT_MAX_80211_FRAME];
    UCHAR TxEthBuf[MT_MAX_80211_FRAME];

    /* Native 802.11 MIB state (protected by Adapter->Lock) */
    ULONG OperationMode;
    DOT11_PHY_TYPE CurrentPhyType;
    ULONG PacketFilter;
    ULONG RtsThreshold;
    ULONG FragmentationThreshold;
    BOOLEAN RadioOn;
    BOOLEAN AutoConfigEnabled;
    DOT11_BSS_TYPE DesiredBssType;
    DOT11_SSID DesiredSsid;
    UCHAR DesiredBssid[MT_ADDRESS_LENGTH];
    BOOLEAN HasDesiredBssid;
    DOT11_AUTH_ALGORITHM AuthAlgorithm;
    DOT11_CIPHER_ALGORITHM UnicastCipher;
    DOT11_CIPHER_ALGORITHM MulticastCipher;
    BOOLEAN ExcludeUnencrypted;
    ULONG PrivacyExemptionCount;
    DOT11_PRIVACY_EXEMPTION PrivacyExemptions[MT_MAX_PRIVACY_EXEMPTIONS];
    ULONG DefaultKeyId;

    /* M6 Scan state and BSS cache */
    BOOLEAN ScanInProgress;
    BOOLEAN ScanForConnect;
    ULONGLONG ScanStartTime;
    ULONG ScanRxMgmtCount;
    MT_BSS_ENTRY BssTable[MT_MAX_BSS_ENTRIES];

    /* M7 Connection & security state */
    MT_CONN_STATE ConnState;
    BOOLEAN Connected;
    BOOLEAN ConnectionStarted;
    BOOLEAN AssocStarted;
    BOOLEAN StaRecCreated;
    BOOLEAN PtkInstalled;
    BOOLEAN GtkInstalled;
    UCHAR GtkWlanIndex[MT_MAX_GTK_KEYS];
    BOOLEAN GtkSlotUsed[MT_MAX_GTK_KEYS];
    BOOLEAN ChPrivHeld;
    BOOLEAN ChPrivGranted;
    UCHAR ActiveChPrivToken;
    ULONG ConnRetryCount;
    ULONGLONG ConnStepTime;
    MT_BSS_ENTRY TargetBss;
    UCHAR ActiveBssid[MT_ADDRESS_LENGTH];
    UCHAR ActiveSsid[DOT11_SSID_MAX_LENGTH];
    ULONG ActiveSsidLen;
    UCHAR ActiveChannel;
    UCHAR ActiveBand;
    USHORT AssocId;
    LONG LastRssi;
    ULONG64 LinkSpeed;

    /* Saved AssocReq/AssocResp bodies for NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION */
    ULONG AssocReqBodyLen;
    UCHAR AssocReqBody[MT_MAX_ASSOC_BODY_LEN];
    ULONG AssocRespBodyLen;
    UCHAR AssocRespBody[MT_MAX_ASSOC_BODY_LEN];

    /* Statistics and rate-limited diagnostics */
    ULONG64 TxOk;
    ULONG64 RxOk;
    ULONG64 TxError;
    ULONG64 RxError;
    ULONG64 RxNoBuffer;
    ULONG TxLogCount;
    ULONG RxLogCount;
    ULONG ConnDiagLogCount;
    BOOLEAN AuthTxdLogged;
    BOOLEAN AssocTxdLogged;
} MT_ADAPTER, *PMT_ADAPTER;

/* log.c */
VOID MtLogInit(VOID);
VOID MtLogCleanup(VOID);
VOID __cdecl MtLog(_In_z_ _Printf_format_string_ PCSTR Format, ...);

/* sdio.c */
PVOID MtAllocate(_In_ SIZE_T Size);
VOID MtFree(_In_opt_ PVOID Buffer);
VOID MtSleep(_In_ ULONG Milliseconds);
NTSTATUS MtSdioOpen(_In_ PMT_ADAPTER Adapter);
VOID MtSdioClose(_In_ PMT_ADAPTER Adapter);
NTSTATUS MtReadMcr(_In_ PMT_ADAPTER Adapter, _In_ ULONG Register, _Out_ PULONG Value);
NTSTATUS MtWriteMcr(_In_ PMT_ADAPTER Adapter, _In_ ULONG Register, _In_ ULONG Value);
NTSTATUS MtReadMcrBlock(_In_ PMT_ADAPTER Adapter, _In_ ULONG Register, _Out_writes_bytes_(Length) PVOID Buffer, _In_ ULONG Length);
NTSTATUS MtPortWrite(_In_ PMT_ADAPTER Adapter, _In_reads_bytes_(Length) const VOID *Data, _In_ ULONG Length);
NTSTATUS MtPortRead(_In_ PMT_ADAPTER Adapter, _In_ ULONG Port, _In_ ULONG Length);
NTSTATUS MtPortDrain(_In_ PMT_ADAPTER Adapter, _In_ ULONG Port, _In_ ULONG Length);

/* hw.c */
NTSTATUS MtHardwareStart(_In_ PMT_ADAPTER Adapter);
VOID MtHardwareStop(_In_ PMT_ADAPTER Adapter);
NTSTATUS MtNicPostInit(_In_ PMT_ADAPTER Adapter);
VOID MtRefreshTxCredits(_In_ PMT_ADAPTER Adapter);
NTSTATUS MtSendFwCmd(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR Cid,
    _In_ BOOLEAN SetCmd,
    _In_reads_bytes_opt_(PayloadLength) const VOID *Payload,
    _In_ ULONG PayloadLength);
NTSTATUS MtSendMgmtFrame(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(FrameLength) const UCHAR *Frame,
    _In_ ULONG FrameLength,
    _In_ UCHAR WlanIdx,
    _In_ UCHAR Band);
NTSTATUS MtSendSecurityFrame(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(EthLength) const UCHAR *EthFrame,
    _In_ ULONG EthLength,
    _In_ BOOLEAN Protected);
NTSTATUS MtSendDataFrame(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(EthLength) const UCHAR *EthFrame,
    _In_ ULONG EthLength,
    _In_ BOOLEAN Protected);
ULONG MtPollHif(_In_ PMT_ADAPTER Adapter);

/* mlme.c */
NTSTATUS MtWorkerStart(_In_ PMT_ADAPTER Adapter);
VOID MtWorkerStop(_In_ PMT_ADAPTER Adapter);
NDIS_STATUS MtSubmitWork(_In_ PMT_ADAPTER Adapter, _Inout_ PMT_WORK_ITEM Item, _In_ BOOLEAN Synchronous);
VOID MtFlushBssTable(_In_ PMT_ADAPTER Adapter);
ULONG MtChannelToFreqMHz(_In_ UCHAR Channel, _In_ UCHAR Band);
VOID MtHandleFwEvent(
    _In_ PMT_ADAPTER Adapter,
    _In_ UCHAR EventId,
    _In_reads_bytes_(PayloadLen) const UCHAR *Payload,
    _In_ ULONG PayloadLen);
VOID MtHandleRxMgmt(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(FrameLen) const UCHAR *Frame,
    _In_ ULONG FrameLen,
    _In_ UCHAR Channel,
    _In_ UCHAR Band,
    _In_ UCHAR Rcpi,
    _In_ LONG Rssi);
VOID MtIndicateLinkState(_In_ PMT_ADAPTER Adapter, _In_ BOOLEAN Connected);

/* datapath.c */
NTSTATUS MtDatapathInit(_In_ PMT_ADAPTER Adapter);
VOID MtDatapathShutdown(_In_ PMT_ADAPTER Adapter);
VOID MtCompleteTxList(_In_ PMT_ADAPTER Adapter, _Inout_ PLIST_ENTRY ListHead, _In_ NDIS_STATUS Status);
VOID MtDrainTxQueue(_In_ PMT_ADAPTER Adapter, _In_ NDIS_STATUS Status);
ULONG MtProcessTxQueue(_In_ PMT_ADAPTER Adapter);
VOID MtHandleRxData(
    _In_ PMT_ADAPTER Adapter,
    _In_reads_bytes_(FrameLen) const UCHAR *Frame,
    _In_ ULONG FrameLen,
    _In_ BOOLEAN HeaderTranslated,
    _In_ UCHAR SecMode,
    _In_ UCHAR Channel,
    _In_ UCHAR Band,
    _In_ LONG Rssi);
MINIPORT_SEND_NET_BUFFER_LISTS MtMiniportSendNetBufferLists;
MINIPORT_CANCEL_SEND MtMiniportCancelSend;
MINIPORT_RETURN_NET_BUFFER_LISTS MtMiniportReturnNetBufferLists;

/* oid.c */
extern NDIS_OID MtSupportedOids[];
extern ULONG MtSupportedOidCount;
MINIPORT_OID_REQUEST MtMiniportOidRequest;
MINIPORT_CANCEL_OID_REQUEST MtMiniportCancelOidRequest;
VOID MtIndicateStatus(_In_ PMT_ADAPTER Adapter, _In_ NDIS_STATUS StatusCode, _In_reads_bytes_opt_(Size) PVOID Buffer, _In_ ULONG Size);
VOID MtCancelPendingOid(_In_ PMT_ADAPTER Adapter, _In_ PVOID RequestId);
