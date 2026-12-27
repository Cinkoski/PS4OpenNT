/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Bluetooth transport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     MT7668 SDIO Function 2 Bluetooth BTHX transport definitions
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 */

#pragma once

#include <ntddk.h>
#include <csq.h>
#include <ntddsd.h>
#include <bthxddi.h>
#include <ntstrsafe.h>
#include <wdmguid.h>
#define NDEBUG
#include <debug.h>

/* Exported by ntoskrnl, but declared only in ntifs.h */
NTSYSAPI
NTSTATUS
NTAPI
ZwWaitForSingleObject(
    _In_ HANDLE Handle,
    _In_ BOOLEAN Alertable,
    _In_opt_ PLARGE_INTEGER Timeout);

#define BTMTK_TAG                       'kMtB'

/* SDIO Function 2 constants */
#define BTMTK_DEFAULT_FUNCTION          2
#define BTMTK_SDIO_BLOCK_SIZE           256
#define BTMTK_SDIO_MAX_ADDRESS          0x1FFFF
#define BTMTK_TX_BUFFER_SIZE            4096
#define BTMTK_RX_BUFFER_SIZE            4096
#define BTMTK_MAX_MDL_PAGES             ((BTMTK_TX_BUFFER_SIZE / PAGE_SIZE) + 2)

/* MT7668 SDIO Function 2 host interface registers */
#define MTK_REG_CHLPCR                  0x0004
#define MTK_REG_CSDIOCSR                0x0008
#define MTK_REG_CHCR                    0x000C
#define MTK_REG_CHISR                   0x0010
#define MTK_REG_CHIER                   0x0014
#define MTK_REG_CTDR                    0x0018
#define MTK_REG_CRDR                    0x001C
#define MTK_REG_CRPLR                   0x0024

/* CHLPCR bits */
#define MTK_C_INT_EN_SET                0x00000001UL
#define MTK_C_INT_EN_CLR                0x00000002UL
#define MTK_C_FW_OWN_REQ_SET            0x00000100UL
#define MTK_C_COM_DRV_OWN               0x00000100UL
#define MTK_C_FW_OWN_REQ_CLR            0x00000200UL

/* CSDIOCSR bits */
#define MTK_SDIO_RE_INIT_EN             0x00000001UL
#define MTK_SDIO_INT_CTL                0x00000004UL

/* CHCR bits */
#define MTK_C_INT_CLR_CTRL              0x00000002UL
#define MTK_BT_RST_DONE                 0x00000100UL

/* CHISR / CHIER bits */
#define MTK_FW_OWN_BACK_INT             0x00000001UL
#define MTK_RX_DONE_INT                 0x00000002UL
#define MTK_TX_EMPTY                    0x00000004UL
#define MTK_TX_FIFO_OVERFLOW            0x00000100UL
#define MTK_INT_MASK                    0x0000FFFFUL

/* CRPLR bitfield */
#define MTK_RX_PKT_LEN_SHIFT            16
#define MTK_RX_PKT_LEN_MASK             0xFFFF0000UL

/* HCI / WMT protocol constants */
#define BTMTK_PKT_COMMAND               0x01
#define BTMTK_PKT_ACL                   0x02
#define BTMTK_PKT_SCO                   0x03
#define BTMTK_PKT_EVENT                 0x04

#define BTMTK_HCI_OP_WMT                0xFC6F
#define BTMTK_HCI_OP_TCI_SLEEP          0xFC7A
#define BTMTK_HCI_EV_CMD_COMPLETE       0x0E
#define BTMTK_HCI_EV_WMT                0xE4

#define BTMTK_WMT_PATCH_DWNLD           0x01
#define BTMTK_WMT_FUNC_CTRL             0x06
#define BTMTK_WMT_RST                   0x07
#define BTMTK_WMT_SEMAPHORE             0x17

#define BTMTK_WMT_INVALID               0
#define BTMTK_WMT_PATCH_UNDONE          1
#define BTMTK_WMT_PATCH_PROGRESS        2
#define BTMTK_WMT_PATCH_DONE            3
#define BTMTK_WMT_ON_UNDONE             4
#define BTMTK_WMT_ON_DONE               5
#define BTMTK_WMT_ON_PROGRESS           6

#define BTMTK_PATCH_HEADER_SIZE         30
#define BTMTK_PATCH_CHUNK_SIZE          250
#define BTMTK_FIRMWARE_MAX_SIZE         (1024 * 1024)

#define BTMTK_FW_PRIMARY_PATH           L"\\SystemRoot\\System32\\drivers\\mediatek\\mt7668_patch_e2_hdr.bin"
#define BTMTK_FW_FALLBACK_PATH          L"\\SystemRoot\\System32\\drivers\\mediatek\\mt7668pr2h.bin"

/* BTHX limits and queues */
#define BTMTK_MAX_ACL_IN                1021
#define BTMTK_MAX_TX_PAYLOAD            2048
#define BTMTK_MAX_TX_ATTEMPTS           3
#define BTMTK_MAX_QUEUED_TX             128
#define BTMTK_MAX_QUEUED_RX             64

/*
 * Worker pacing. A wait shorter than the clock tick (up to 15.6 ms) lasts until
 * the next tick, so a response that is due shortly is polled for without
 * sleeping. All intervals are software policy, not chip requirements.
 */
#define BTMTK_BUSY_POLL_US              1000
#define BTMTK_BUSY_POLL_STEP_US         25
#define BTMTK_WAIT_BUSY_MS              1
#define BTMTK_WAIT_RECENT_MS            5
#define BTMTK_WAIT_IDLE_MS              20
#define BTMTK_RECENT_PASSES             16
#define BTMTK_MAX_SERVICE_PASSES        64
#define BTMTK_SETUP_TIMER_RESOLUTION    10000 /* 1 ms in 100 ns units */

/* Child PDO identity strings */
#define BTMTK_PDO_DEVICE_ID             L"BTMTKSDIO\\MT7668_BT"
#define BTMTK_PDO_INSTANCE_ID           L"00"
#define BTMTK_PDO_HARDWARE_IDS          L"BTH\\MS_BTHX_BTHMINI\0BTMTKSDIO\\MT7668_BT\0"
#define BTMTK_PDO_COMPATIBLE_IDS        L"MS_BTHX_BTHMINI\0"
#define BTMTK_PDO_DESCRIPTION           L"MediaTek MT7668 Bluetooth Radio"
#define BTMTK_PDO_LOCATION              L"SDIO Function 2"

#pragma pack(push, 1)

typedef struct _MTK_SDIO_HDR
{
    USHORT Length;
    USHORT Reserved;
    UCHAR BtType;
} MTK_SDIO_HDR, *PMTK_SDIO_HDR;

typedef struct _MTK_WMT_HDR
{
    UCHAR Dir;
    UCHAR Op;
    USHORT Dlen;
    UCHAR Flag;
} MTK_WMT_HDR, *PMTK_WMT_HDR;

typedef struct _MTK_HCI_CMD_HDR
{
    USHORT Opcode;
    UCHAR ParamLen;
} MTK_HCI_CMD_HDR, *PMTK_HCI_CMD_HDR;

typedef struct _MTK_HCI_EVT_HDR
{
    UCHAR EventCode;
    UCHAR ParamLen;
} MTK_HCI_EVT_HDR, *PMTK_HCI_EVT_HDR;

typedef struct _MTK_HCI_WMT_EVT
{
    MTK_HCI_EVT_HDR HciHdr;
    MTK_WMT_HDR WmtHdr;
} MTK_HCI_WMT_EVT, *PMTK_HCI_WMT_EVT;

typedef struct _MTK_TCI_SLEEP_CMD
{
    UCHAR Mode;
    USHORT Duration;
    USHORT HostDuration;
    UCHAR HostWakeupPin;
    UCHAR TimeCompensation;
} MTK_TCI_SLEEP_CMD, *PMTK_TCI_SLEEP_CMD;

#pragma pack(pop)

C_ASSERT(sizeof(MTK_SDIO_HDR) == 5);
C_ASSERT(sizeof(MTK_WMT_HDR) == 5);
C_ASSERT(sizeof(MTK_HCI_CMD_HDR) == 3);
C_ASSERT(sizeof(MTK_HCI_EVT_HDR) == 2);
C_ASSERT(sizeof(MTK_HCI_WMT_EVT) == 7);
C_ASSERT(sizeof(MTK_TCI_SLEEP_CMD) == 7);

typedef struct _BTMTK_LOCAL_MDL
{
    MDL Mdl;
    PFN_NUMBER Pages[BTMTK_MAX_MDL_PAGES];
} BTMTK_LOCAL_MDL, *PBTMTK_LOCAL_MDL;

typedef enum _BTMTK_RX_CHANNEL_INDEX
{
    BtMtkRxEvent = 0,
    BtMtkRxAcl = 1,
    BtMtkRxChannelCount = 2
} BTMTK_RX_CHANNEL_INDEX;

typedef enum _BTMTK_WAIT_MODE
{
    BtMtkWaitNone = 0,
    BtMtkWaitWmtEvent = 1,
    BtMtkWaitCmdComplete = 2
} BTMTK_WAIT_MODE;

typedef struct _BTMTK_PACKET
{
    LIST_ENTRY Link;
    UCHAR Type;
    UCHAR TxAttempts;
    ULONG Length;
    UCHAR Data[ANYSIZE_ARRAY];
} BTMTK_PACKET, *PBTMTK_PACKET;

typedef struct _BTMTK_RX_CHANNEL
{
    KSPIN_LOCK Lock;
    IO_CSQ ReadCsq;
    LIST_ENTRY ReadIrpList;
    LIST_ENTRY PacketList;
    ULONG PacketCount;
    BOOLEAN Pumping;
    BOOLEAN Open;
    struct _BTMTK_FDO_EXT *FdoExt;
} BTMTK_RX_CHANNEL, *PBTMTK_RX_CHANNEL;

typedef struct _BTMTK_COMMON_EXT
{
    BOOLEAN IsFdo;
    PDEVICE_OBJECT Self;
} BTMTK_COMMON_EXT, *PBTMTK_COMMON_EXT;

struct _BTMTK_PDO_EXT;

typedef struct _BTMTK_FDO_EXT
{
    BTMTK_COMMON_EXT Common;
    PDEVICE_OBJECT PhysicalDeviceObject;
    PDEVICE_OBJECT LowerDevice;
    IO_REMOVE_LOCK RemoveLock;

    /* Child BTHX PDO */
    PDEVICE_OBJECT ChildPdo;
    struct _BTMTK_PDO_EXT *ChildExt;

    /* SDIO bus state */
    SDBUS_INTERFACE_STANDARD SdBus;
    BOOLEAN SdBusOpen;
    BOOLEAN InterruptRegistered;
    BOOLEAN DriverOwnAcquired;
    BOOLEAN ByteModeOnly;
    UCHAR FunctionNumber;
    ULONG IoErrors;

    /* Non-paged DMA/PIO scratch buffers */
    PUCHAR RegBuffer;
    PMDL RegMdl;
    PUCHAR TxBuffer;
    PUCHAR RxBuffer;
    BTMTK_LOCAL_MDL PieceMdl;

    /* Worker thread and TX queue */
    PKTHREAD WorkerThread;
    KEVENT WorkerEvent;
    volatile LONG IrqPending;
    volatile BOOLEAN StopWorker;
    volatile BOOLEAN HwTxReady;
    BOOLEAN ChipIntEnabled;     /* CHLPCR interrupt enable, owned by the worker once it runs */
    volatile BOOLEAN HwStarted;
    volatile BOOLEAN RadioReady;
    volatile BOOLEAN SurpriseRemoved;
    volatile BOOLEAN Removing;

    KSPIN_LOCK TxLock;
    LIST_ENTRY TxQueue;
    ULONG TxQueueCount;

    /* Synchronous init WMT / HCI command waiter */
    KSPIN_LOCK WaitLock;
    KEVENT WaitEvent;
    BTMTK_WAIT_MODE WaitMode;
    USHORT WaitOpcode;
    BOOLEAN WaitCompleted;
    ULONG WaitResponseLen;
    UCHAR WaitResponse[260];

    /* BTHX RX channels (Event + ACL) */
    BTMTK_RX_CHANNEL RxChannels[BtMtkRxChannelCount];
} BTMTK_FDO_EXT, *PBTMTK_FDO_EXT;

typedef struct _BTMTK_PDO_EXT
{
    BTMTK_COMMON_EXT Common;
    PBTMTK_FDO_EXT FdoExt;
    BOOLEAN Started;
    BOOLEAN Present;
    BOOLEAN Enumerated;
    BOOLEAN RemovedByPnp;
    BOOLEAN ParentRemoved;
    BOOLEAN ReportedMissing;
} BTMTK_PDO_EXT, *PBTMTK_PDO_EXT;

/* btmtksdio.c */
VOID
BtMtkDeliverRxPacket(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ UCHAR BtType,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length);

VOID
BtMtkOpenRxChannels(
    _In_ PBTMTK_FDO_EXT FdoExt);

VOID
BtMtkCancelAllReads(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ NTSTATUS CancelStatus,
    _In_ BOOLEAN CloseChannels);

/* btmtksdio_hw.c */
NTSTATUS
BtMtkHwStart(
    _In_ PBTMTK_FDO_EXT FdoExt);

VOID
BtMtkHwStop(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ BOOLEAN PowerDownChip);

NTSTATUS
BtMtkEnqueueTxPacket(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ UCHAR BtType,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ BOOLEAN BypassReadyCheck);

/* btmtksdio_log.c */
VOID
__cdecl
BtmtkLog(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...);

VOID
BtmtkLogCleanup(VOID);
