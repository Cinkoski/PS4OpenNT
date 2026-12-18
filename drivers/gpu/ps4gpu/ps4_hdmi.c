/*
 * PROJECT:     LiberNT PlayStation 4 GPU Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Clean-room Panasonic MN864729/MN86471A HDMI bridge & EDID support
 *              communicating over \Device\Ps4Icc (IOCTL_PS4ICC_TRANSACT)
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4_hdmi.h"
#include "ps4_log.h"
#include <ps4/ps4gpu_model.h>
#include <ps4/ps4icc_kif.h>

#define NDEBUG
#include <debug.h>

#define PS4_HDMI_POOL_TAG               'iH4P'

/* ICC service / command IDs */
#define PS4_ICC_SVC_INIT                0x01
#define PS4_ICC_CMD_INIT_SVC            0x0000
#define PS4_ICC_SVC_I2C                 0x10
#define PS4_ICC_CMD_I2C_QUEUE           0x0000

/* EMC I2C command queue opcodes */
#define PS4_I2C_OP_READ_MAJOR           1
#define PS4_I2C_OP_READ_MINOR           1
#define PS4_I2C_OP_WRITE_MAJOR          2
#define PS4_I2C_OP_WRITE_MINOR          2
#define PS4_I2C_OP_MASK_MAJOR           2
#define PS4_I2C_OP_MASK_MINOR           3
#define PS4_I2C_OP_DELAY_MAJOR          3
#define PS4_I2C_OP_DELAY_MINOR          1
#define PS4_I2C_OP_WAIT_SET_MAJOR       3
#define PS4_I2C_OP_WAIT_SET_MINOR       2
#define PS4_I2C_OP_WAIT_CLR_MAJOR       3
#define PS4_I2C_OP_WAIT_CLR_MINOR       3

/* Reply layout after ps4icc strips the 12-byte ICC header */
#define PS4_I2C_MIN_REPLY_LEN           5UL
#define PS4_I2C_READ_DATA_OFFSET        8UL

/* PCI IDs for bridge variant selection */
#define PS4_PCI_VENDOR_AMD              PS4GPU_PCI_VENDOR_AMD
#define PS4_PCI_VENDOR_SONY             0x104D
#define PS4_GPU_DEV_CUH_11XX            PS4GPU_PCI_DEVICE_LIVERPOOL_FAT
#define PS4_GPU_DEV_CUH_12XX            PS4GPU_PCI_DEVICE_LIVERPOOL_PLUS
#define PS4_GPU_DEV_CUH_2XXX            PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH
#define PS4_GPU_DEV_CUH_7XXX            PS4GPU_PCI_DEVICE_GLADIUS
#define PS4_SB_DEV_AEOLIA               0x90A1
#define PS4_SB_DEV_BELIZE               0x90CC
#define PS4_SB_DEV_BAIKAL               0x90DB

/* Bridge variants */
#define PS4_BRIDGE_UNKNOWN              0
#define PS4_BRIDGE_MN86471A             1
#define PS4_BRIDGE_MN864729             2

/* Panasonic MN86471A / MN864729 register definitions */
#define PS4_REG_TSYSCTRL                0x7005
#define PS4_TSYSCTRL_HDMI               0x80

#define PS4_REG_TSRST                   0x7006
#define PS4_TSRST_AVCSRST               0x01
#define PS4_TSRST_ENCSRST               0x02
#define PS4_TSRST_FIFOSRST              0x04
#define PS4_TSRST_CCSRST                0x08
#define PS4_TSRST_HDCPSRST              0x10
#define PS4_TSRST_AUDSRST               0x40
#define PS4_TSRST_VIFSRST               0x80

/* PS4 Linux ps4_bridge_detect: HDMI sink HPD level, not DP link status. */
#define PS4_REG_TMONREG                 0x7008
#define PS4_TMONREG_HPD                 0x08

#define PS4_REG_TDPCMODE                0x7009

#define PS4_REG_UPDCTRL                 0x7011
#define PS4_UPDCTRL_CSCUPD              0x01
#define PS4_UPDCTRL_VIFUPD              0x04
#define PS4_UPDCTRL_CLKUPD              0x10
#define PS4_UPDCTRL_AVIIUPD             0x40
#define PS4_UPDCTRL_ALLUPD              0x80

#define PS4_REG_VINCNT                  0x7040
#define PS4_VINCNT_VIF_FILEN            0x40

#define PS4_REG_VMUTECNT                0x705F
#define PS4_VMUTECNT_LINEWIDTH_90       0x10
#define PS4_VMUTECNT_MUTE_NORMAL        0x02
#define PS4_VMUTECNT_MUTE_MASK          0x03
#define PS4_VMUTECNT_CCVMUTE            0x80

#define PS4_REG_CSCMOD                  0x70C0
#define PS4_REG_C420SET                 0x70C2
#define PS4_REG_OUTWSET                 0x70C3

#define PS4_REG_PKTENA                  0x7202
#define PS4_REG_INFENA                  0x7203
#define PS4_INFENA_AVIEN                0x40

/* DDC / EDID / HDCP engine registers */
#define PS4_REG_EDIDCTRL0               0x7A80
#define PS4_REG_EDIDCTRL1               0x7A81
#define PS4_REG_EDIDCTRL2               0x7A82
#define PS4_REG_EDIDCTRL3               0x7A83
#define PS4_REG_AKESTA                  0x7A84
#define PS4_AKESTA_BUSY                 0x01
#define PS4_AKESTA_READY_MASK           0xA0
#define PS4_REG_AKESRST                 0x7A88
#define PS4_REG_HDCPEN                  0x7A8B
#define PS4_HDCPEN_ENC_DIS              0x05
#define PS4_REG_EDIDCTRL4               0x7A9C
#define PS4_REG_EDIDFIFO_START          0x7C00
#define PS4_REG_EDIDFIFO_CONT           0x7C80

/* Bridge clock limits (kHz) and retry parameters */
#define PS4_HDMI_MAX_CLOCK_KHZ          297000UL
#define PS4_HDMI_4K_MAX_CLOCK_KHZ       594000UL
#define PS4_HDMI_SCRAMBLE_KHZ           340000UL
#define PS4_MN864729_ENABLE_ATTEMPTS    3
#define PS4_MN864729_RETRY_DELAY_MS     120

/* EDID block geometry */
#define PS4_EDID_BLOCK_SIZE             128UL
#define PS4_EDID_FIFO_CHUNK_SIZE        8UL
#define PS4_EDID_CHUNKS_PER_BLOCK       (PS4_EDID_BLOCK_SIZE / PS4_EDID_FIFO_CHUNK_SIZE)

typedef struct _PS4_I2C_QUEUE {
    UCHAR Request[PS4ICC_TRANSACT_MAX_DATA];
    UCHAR Reply[PS4ICC_TRANSACT_MAX_DATA];
    ULONG Pos;
    ULONG CurrentCmdOffset;
    ULONG ReplyLength;
    BOOLEAN HasCmd;
    BOOLEAN Overflow;
} PS4_I2C_QUEUE, *PPS4_I2C_QUEUE;

/* Module-local bridge tracking (PS4_HDMI_STATE layout is fixed by public header) */
static ULONG g_BridgeVariant = PS4_BRIDGE_UNKNOWN;
static USHORT g_GpuDeviceId = 0;
static BOOLEAN g_IccUnavailableLogged = FALSE;
static BOOLEAN g_IccServiceInitialized = FALSE;
static BOOLEAN g_ModeConfigured = FALSE;
static BOOLEAN g_AvMuted = FALSE;
static ULONG g_ActiveWidth = 0;
static ULONG g_ActiveHeight = 0;
static ULONG g_ActiveRefreshHz = 0;
static ULONG g_ActivePixelClockKhz = 0;
static UCHAR g_ActiveVic = 0;

static VOID
Ps4HdmiDelayMs(
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000LL * (LONGLONG)Milliseconds;
    (VOID)KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static VOID
Ps4HdmiLogIccUnavailableOnce(
    _In_ PCSTR Context)
{
    if (!g_IccUnavailableLogged)
    {
        g_IccUnavailableLogged = TRUE;
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: %s: \\Device\\Ps4Icc not available yet\n", Context);
    }
}

/*
 * Detects PS4 GPU/southbridge PCI IDs to select MN86471A vs MN864729.
 */
static VOID
Ps4HdmiEnsureDetected(VOID)
{
    PCI_SLOT_NUMBER Slot;
    ULONG IdWord = 0;
    USHORT VendorId, DeviceId;

    if (g_BridgeVariant != PS4_BRIDGE_UNKNOWN)
        return;

    /* Probe primary GPU at PCI 0:1.0 */
    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = 1;
    Slot.u.bits.FunctionNumber = 0;
    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &IdWord, 0, sizeof(IdWord)) == sizeof(IdWord))
    {
        VendorId = (USHORT)(IdWord & 0xFFFF);
        DeviceId = (USHORT)((IdWord >> 16) & 0xFFFF);
        if (VendorId == PS4_PCI_VENDOR_AMD && (DeviceId & 0xFFF8) == 0x9920)
            g_GpuDeviceId = DeviceId;
    }

    /* Fallback to Sony southbridge PCI 0:20.4 */
    if (g_GpuDeviceId == 0)
    {
        IdWord = 0;
        Slot.u.AsULONG = 0;
        Slot.u.bits.DeviceNumber = 20;
        Slot.u.bits.FunctionNumber = 4;
        if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &IdWord, 0, sizeof(IdWord)) == sizeof(IdWord))
        {
            VendorId = (USHORT)(IdWord & 0xFFFF);
            DeviceId = (USHORT)((IdWord >> 16) & 0xFFFF);
            if (VendorId == PS4_PCI_VENDOR_SONY)
            {
                switch (DeviceId)
                {
                    case PS4_SB_DEV_AEOLIA:
                        g_GpuDeviceId = PS4_GPU_DEV_CUH_11XX;
                        break;
                    case PS4_SB_DEV_BELIZE:
                        g_GpuDeviceId = PS4_GPU_DEV_CUH_12XX;
                        break;
                    case PS4_SB_DEV_BAIKAL:
                        g_GpuDeviceId = PS4_GPU_DEV_CUH_2XXX;
                        break;
                    default:
                        break;
                }
            }
        }
    }

    if (g_GpuDeviceId == PS4_GPU_DEV_CUH_11XX)
    {
        g_BridgeVariant = PS4_BRIDGE_MN86471A;
    }
    else
    {
        if (g_GpuDeviceId == 0)
            g_GpuDeviceId = PS4_GPU_DEV_CUH_2XXX;
        g_BridgeVariant = PS4_BRIDGE_MN864729;
    }
}

/*
 * Executes one synchronous kernel-only ICC transaction against \Device\Ps4Icc.
 */
static NTSTATUS
Ps4HdmiIccTransact(
    _In_ UCHAR Service,
    _In_ USHORT Command,
    _In_reads_bytes_opt_(TxLength) const UCHAR *TxData,
    _In_ USHORT TxLength,
    _Out_writes_bytes_opt_(RxCapacity) PUCHAR RxData,
    _In_ ULONG RxCapacity,
    _Out_opt_ PULONG RxLength)
{
    UNICODE_STRING DeviceName;
    PFILE_OBJECT FileObject = NULL;
    PDEVICE_OBJECT DeviceObject = NULL;
    PPS4ICC_TRANSACT_IN InBuf = NULL;
    PPS4ICC_TRANSACT_OUT OutBuf = NULL;
    ULONG InSize, OutSize, MaxRx;
    KEVENT Event;
    IO_STATUS_BLOCK IoStatus;
    PIRP Irp;
    NTSTATUS Status;

    if (RxLength)
        *RxLength = 0;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;

    if (TxLength > PS4ICC_TRANSACT_MAX_DATA)
        return STATUS_INVALID_PARAMETER;

    if (TxLength > 0 && !TxData)
        return STATUS_INVALID_PARAMETER;

    RtlInitUnicodeString(&DeviceName, PS4ICC_KERNEL_DEVICE_NAME);
    Status = IoGetDeviceObjectPointer(&DeviceName,
                                      FILE_READ_DATA | FILE_WRITE_DATA,
                                      &FileObject,
                                      &DeviceObject);
    if (!NT_SUCCESS(Status))
        return STATUS_DEVICE_NOT_READY;

    MaxRx = min(RxCapacity, (ULONG)PS4ICC_TRANSACT_MAX_DATA);
    InSize = FIELD_OFFSET(PS4ICC_TRANSACT_IN, Data) + (ULONG)TxLength;
    OutSize = FIELD_OFFSET(PS4ICC_TRANSACT_OUT, Data) + MaxRx;

    InBuf = (PPS4ICC_TRANSACT_IN)ExAllocatePoolZero(NonPagedPoolNx, InSize, PS4_HDMI_POOL_TAG);
    OutBuf = (PPS4ICC_TRANSACT_OUT)ExAllocatePoolZero(NonPagedPoolNx, OutSize, PS4_HDMI_POOL_TAG);
    if (!InBuf || !OutBuf)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    InBuf->Service = Service;
    InBuf->Command = Command;
    InBuf->DataLength = TxLength;
    if (TxLength > 0)
        RtlCopyMemory(InBuf->Data, TxData, TxLength);

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    RtlZeroMemory(&IoStatus, sizeof(IoStatus));

    Irp = IoBuildDeviceIoControlRequest(IOCTL_PS4ICC_TRANSACT,
                                        DeviceObject,
                                        InBuf,
                                        InSize,
                                        OutBuf,
                                        OutSize,
                                        TRUE,
                                        &Event,
                                        &IoStatus);
    if (!Irp)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Cleanup;
    }

    Status = IoCallDriver(DeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        (VOID)KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }

    if (NT_SUCCESS(Status))
    {
        ULONG CopyLen = 0;

        if (OutBuf->ReplyLength > 0)
            CopyLen = min((ULONG)OutBuf->ReplyLength, MaxRx);

        if (RxData && CopyLen > 0)
            RtlCopyMemory(RxData, OutBuf->Data, CopyLen);

        if (RxLength)
            *RxLength = CopyLen;
    }

Cleanup:
    if (OutBuf)
        ExFreePoolWithTag(OutBuf, PS4_HDMI_POOL_TAG);
    if (InBuf)
        ExFreePoolWithTag(InBuf, PS4_HDMI_POOL_TAG);
    if (FileObject)
        ObDereferenceObject(FileObject);

    return Status;
}

/*
 * EMC I2C command queue helpers (ICC service 0x10, command 0x0000).
 */
static VOID
Ps4I2cQueueInit(
    _Out_ PPS4_I2C_QUEUE Queue,
    _In_ UCHAR QueueCode)
{
    Queue->Request[0] = QueueCode;
    Queue->Request[1] = 0;
    Queue->Request[2] = 0;
    Queue->Request[3] = 0;
    Queue->Pos = 4;
    Queue->CurrentCmdOffset = 0;
    Queue->ReplyLength = 0;
    Queue->HasCmd = FALSE;
    Queue->Overflow = FALSE;
}

static VOID
Ps4I2cQueueCloseBlock(
    _Inout_ PPS4_I2C_QUEUE Queue)
{
    ULONG BlockLen;

    if (!Queue->HasCmd)
        return;

    BlockLen = Queue->Pos - Queue->CurrentCmdOffset;
    if (BlockLen > 0xFFUL)
    {
        Queue->Overflow = TRUE;
        return;
    }

    Queue->Request[Queue->CurrentCmdOffset + 1] = (UCHAR)BlockLen;
}

static VOID
Ps4I2cQueueAppendItem(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ UCHAR Major,
    _In_ UCHAR Minor,
    _In_reads_bytes_(ItemLen) const UCHAR *ItemData,
    _In_ ULONG ItemLen)
{
    BOOLEAN NeedNewBlock = TRUE;

    if (Queue->Overflow)
        return;

    if (Queue->HasCmd)
    {
        PUCHAR CmdHdr = &Queue->Request[Queue->CurrentCmdOffset];
        ULONG CurLen = Queue->Pos - Queue->CurrentCmdOffset;

        if (CmdHdr[0] == Major &&
            CmdHdr[2] == Minor &&
            CmdHdr[3] < 0xFF &&
            CurLen + ItemLen <= 0xFFUL)
        {
            NeedNewBlock = FALSE;
        }
    }

    if (NeedNewBlock)
    {
        if (Queue->Request[3] == 0xFF || Queue->Pos + 4UL + ItemLen > sizeof(Queue->Request))
        {
            Queue->Overflow = TRUE;
            return;
        }

        if (Queue->HasCmd)
            Ps4I2cQueueCloseBlock(Queue);

        Queue->CurrentCmdOffset = Queue->Pos;
        Queue->Request[Queue->Pos + 0] = Major;
        Queue->Request[Queue->Pos + 1] = 0;
        Queue->Request[Queue->Pos + 2] = Minor;
        Queue->Request[Queue->Pos + 3] = 1;
        Queue->Request[3]++;
        Queue->Pos += 4UL;
        Queue->HasCmd = TRUE;
    }
    else
    {
        if (Queue->Pos + ItemLen > sizeof(Queue->Request))
        {
            Queue->Overflow = TRUE;
            return;
        }

        Queue->Request[Queue->CurrentCmdOffset + 3]++;
    }

    RtlCopyMemory(&Queue->Request[Queue->Pos], ItemData, ItemLen);
    Queue->Pos += ItemLen;
}

static VOID
Ps4I2cAddRead(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ USHORT Addr,
    _In_ UCHAR Count)
{
    UCHAR Item[4];

    Item[0] = Count;
    Item[1] = (UCHAR)(Addr >> 8);
    Item[2] = (UCHAR)(Addr & 0xFF);
    Item[3] = 0;
    Ps4I2cQueueAppendItem(Queue, PS4_I2C_OP_READ_MAJOR, PS4_I2C_OP_READ_MINOR, Item, sizeof(Item));
}

static VOID
Ps4I2cAddWriteReg(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ USHORT Addr,
    _In_ UCHAR Value)
{
    UCHAR Item[4];

    Item[0] = 1;
    Item[1] = (UCHAR)(Addr >> 8);
    Item[2] = (UCHAR)(Addr & 0xFF);
    Item[3] = Value;
    Ps4I2cQueueAppendItem(Queue, PS4_I2C_OP_WRITE_MAJOR, PS4_I2C_OP_WRITE_MINOR, Item, sizeof(Item));
}

static VOID
Ps4I2cAddMaskReg(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ USHORT Addr,
    _In_ UCHAR Value,
    _In_ UCHAR Mask)
{
    UCHAR Item[5];

    Item[0] = 1;
    Item[1] = (UCHAR)(Addr >> 8);
    Item[2] = (UCHAR)(Addr & 0xFF);
    Item[3] = Value;
    Item[4] = Mask;
    Ps4I2cQueueAppendItem(Queue, PS4_I2C_OP_MASK_MAJOR, PS4_I2C_OP_MASK_MINOR, Item, sizeof(Item));
}

static VOID
Ps4I2cAddDelayMs(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ USHORT Milliseconds)
{
    UCHAR Item[4];

    Item[0] = 0;
    Item[1] = (UCHAR)(Milliseconds & 0xFF);
    Item[2] = (UCHAR)(Milliseconds >> 8);
    Item[3] = 0;
    Ps4I2cQueueAppendItem(Queue, PS4_I2C_OP_DELAY_MAJOR, PS4_I2C_OP_DELAY_MINOR, Item, sizeof(Item));
}

static VOID
Ps4I2cAddWaitSet(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ USHORT Addr,
    _In_ UCHAR Mask)
{
    UCHAR Item[4];

    Item[0] = 0;
    Item[1] = (UCHAR)(Addr >> 8);
    Item[2] = (UCHAR)(Addr & 0xFF);
    Item[3] = Mask;
    Ps4I2cQueueAppendItem(Queue, PS4_I2C_OP_WAIT_SET_MAJOR, PS4_I2C_OP_WAIT_SET_MINOR, Item, sizeof(Item));
}

static VOID
Ps4I2cAddWaitClear(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ USHORT Addr,
    _In_ UCHAR Mask)
{
    UCHAR Item[4];

    Item[0] = 0;
    Item[1] = (UCHAR)(Addr >> 8);
    Item[2] = (UCHAR)(Addr & 0xFF);
    Item[3] = Mask;
    Ps4I2cQueueAppendItem(Queue, PS4_I2C_OP_WAIT_CLR_MAJOR, PS4_I2C_OP_WAIT_CLR_MINOR, Item, sizeof(Item));
}

static NTSTATUS
Ps4I2cQueueExecEx(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ BOOLEAN AllowServiceInit)
{
    ULONG RxLen = 0;
    NTSTATUS Status;

    if (!Queue->HasCmd)
        return STATUS_SUCCESS;

    Ps4I2cQueueCloseBlock(Queue);
    if (Queue->Overflow)
        return STATUS_BUFFER_OVERFLOW;

    Queue->Request[1] = (UCHAR)(Queue->Pos & 0xFF);
    Queue->Request[2] = (UCHAR)((Queue->Pos >> 8) & 0xFF);
    Queue->ReplyLength = 0;

    Status = Ps4HdmiIccTransact(PS4_ICC_SVC_I2C,
                                PS4_ICC_CMD_I2C_QUEUE,
                                Queue->Request,
                                (USHORT)Queue->Pos,
                                Queue->Reply,
                                sizeof(Queue->Reply),
                                &RxLen);
    if (!NT_SUCCESS(Status))
        return Status;

    if (AllowServiceInit &&
        RxLen >= PS4_I2C_MIN_REPLY_LEN &&
        (Queue->Reply[0] != 0 || Queue->Reply[1] != 0) &&
        !g_IccServiceInitialized)
    {
        /* One-time ICC service 1:0 { 0x10 } initialization retry if EMC requires it */
        static const UCHAR InitSvc = PS4_ICC_SVC_I2C;
        UCHAR InitReply[32];
        ULONG InitRx = 0;

        g_IccServiceInitialized = TRUE;
        (VOID)Ps4HdmiIccTransact(PS4_ICC_SVC_INIT,
                                 PS4_ICC_CMD_INIT_SVC,
                                 &InitSvc,
                                 sizeof(InitSvc),
                                 InitReply,
                                 sizeof(InitReply),
                                 &InitRx);

        RxLen = 0;
        Status = Ps4HdmiIccTransact(PS4_ICC_SVC_I2C,
                                    PS4_ICC_CMD_I2C_QUEUE,
                                    Queue->Request,
                                    (USHORT)Queue->Pos,
                                    Queue->Reply,
                                    sizeof(Queue->Reply),
                                    &RxLen);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (RxLen < PS4_I2C_MIN_REPLY_LEN)
        return STATUS_DEVICE_PROTOCOL_ERROR;

    if (Queue->Reply[0] != 0 || Queue->Reply[1] != 0)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: EMC I2C queue returned status %02X %02X (%lu reply bytes)\n",
                  Queue->Reply[0], Queue->Reply[1], RxLen);
        return STATUS_IO_DEVICE_ERROR;
    }

    if (AllowServiceInit)
        g_IccServiceInitialized = TRUE;
    Queue->ReplyLength = RxLen;
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4I2cQueueExec(
    _Inout_ PPS4_I2C_QUEUE Queue)
{
    return Ps4I2cQueueExecEx(Queue, TRUE);
}

static NTSTATUS
Ps4I2cReadRegsEx(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ USHORT Addr,
    _Out_writes_bytes_(Count) PUCHAR Buffer,
    _In_ UCHAR Count,
    _In_ BOOLEAN AllowServiceInit)
{
    NTSTATUS Status;

    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddRead(Queue, Addr, Count);
    Status = Ps4I2cQueueExecEx(Queue, AllowServiceInit);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Queue->ReplyLength < PS4_I2C_READ_DATA_OFFSET + (ULONG)Count)
        return STATUS_DEVICE_PROTOCOL_ERROR;

    RtlCopyMemory(Buffer, Queue->Reply + PS4_I2C_READ_DATA_OFFSET, Count);
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4I2cReadRegs(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ USHORT Addr,
    _Out_writes_bytes_(Count) PUCHAR Buffer,
    _In_ UCHAR Count)
{
    return Ps4I2cReadRegsEx(Queue, Addr, Buffer, Count, TRUE);
}

/*
 * EDID validation and Detailed Timing Descriptor parsing.
 */
static BOOLEAN
Ps4HdmiValidateEdidMagic(
    _In_reads_bytes_(PS4_EDID_BLOCK_SIZE) const UCHAR *Block)
{
    static const UCHAR Magic[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };

    return (RtlCompareMemory(Block, Magic, sizeof(Magic)) == sizeof(Magic));
}

static BOOLEAN
Ps4HdmiValidateEdidChecksum(
    _In_reads_bytes_(PS4_EDID_BLOCK_SIZE) const UCHAR *Block)
{
    ULONG Index;
    UCHAR Sum = 0;

    for (Index = 0; Index < PS4_EDID_BLOCK_SIZE; Index++)
        Sum = (UCHAR)(Sum + Block[Index]);

    return (Sum == 0);
}

static BOOLEAN
Ps4HdmiParseDtdSlot(
    _In_reads_bytes_(18) const UCHAR *Dtd,
    _Out_ PULONG Width,
    _Out_ PULONG Height,
    _Out_ PULONG RefreshHz,
    _Out_ PULONG PixelClockKhz)
{
    ULONG PixClk10Khz;
    ULONG HActive, HBlank, VActive, VBlank;
    ULONG HTotal, VTotal;
    ULONGLONG TotalPixels, Refresh;
    BOOLEAN Interlaced;

    PixClk10Khz = (ULONG)Dtd[0] | ((ULONG)Dtd[1] << 8);
    if (PixClk10Khz == 0)
        return FALSE;

    HActive = (ULONG)Dtd[2] | (((ULONG)(Dtd[4] & 0xF0)) << 4);
    HBlank = (ULONG)Dtd[3] | (((ULONG)(Dtd[4] & 0x0F)) << 8);
    VActive = (ULONG)Dtd[5] | (((ULONG)(Dtd[7] & 0xF0)) << 4);
    VBlank = (ULONG)Dtd[6] | (((ULONG)(Dtd[7] & 0x0F)) << 8);
    Interlaced = ((Dtd[17] & 0x80) != 0);

    HTotal = HActive + HBlank;
    VTotal = VActive + VBlank;
    if (HActive < 320 || VActive < 200 || HTotal == 0 || VTotal == 0)
        return FALSE;

    TotalPixels = (ULONGLONG)HTotal * (ULONGLONG)VTotal;
    Refresh = ((ULONGLONG)PixClk10Khz * 10000ULL + (TotalPixels / 2ULL)) / TotalPixels;

    *Width = HActive;
    *Height = Interlaced ? (VActive * 2UL) : VActive;
    *PixelClockKhz = PixClk10Khz * 10UL;
    *RefreshHz = (Refresh > 0 && Refresh <= 240) ? (ULONG)Refresh : 60UL;
    return TRUE;
}

static VOID
Ps4HdmiParsePreferredEdidTiming(
    _In_reads_bytes_(PS4_EDID_BLOCK_SIZE) const UCHAR *Edid,
    _Out_ PULONG Width,
    _Out_ PULONG Height,
    _Out_ PULONG RefreshHz,
    _Out_ PULONG PixelClockKhz)
{
    ULONG Slot;

    *Width = 0;
    *Height = 0;
    *RefreshHz = 0;
    *PixelClockKhz = 0;

    /* Preferred timing is DTD slot 0 (bytes 54..71); fall back to slots 1..3 if needed */
    for (Slot = 0; Slot < 4; Slot++)
    {
        if (Ps4HdmiParseDtdSlot(Edid + 54UL + (Slot * 18UL),
                                Width,
                                Height,
                                RefreshHz,
                                PixelClockKhz))
        {
            return;
        }
    }
}

/*
 * CEA-861 VIC helpers and 4K register lookup for MN864729.
 */
static const UCHAR g_Bridge4kInfEnaTable[10] = {
    0x64, 0x64, 0x64, 0x64, 0x64, 0x64, 0x60, 0x60, 0x60, 0x60
};

static LONG
Ps4HdmiGet4kTableIndex(
    _In_ UCHAR Vic)
{
    switch (Vic)
    {
        case 95:  return 0;
        case 94:  return 1;
        case 93:  return 2;
        case 98:  return 3;
        case 97:  return 6;
        case 96:  return 7;
        case 102: return 8;
        case 101: return 9;
        default:  return -1;
    }
}

static BOOLEAN
Ps4HdmiIsVicSupported(
    _In_ UCHAR Vic)
{
    return ((Vic >= 1 && Vic <= 6) ||
            (Vic >= 16 && Vic <= 21) ||
            (Vic >= 31 && Vic <= 34) ||
            (Vic >= 46 && Vic <= 49) ||
            Vic == 63 || Vic == 64 ||
            Vic == 96 || Vic == 97 ||
            Vic == 101 || Vic == 102);
}

static UCHAR
Ps4HdmiInferVic(
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG RefreshHz)
{
    if (Width == 1920 && Height == 1080)
    {
        if (RefreshHz == 50) return 31;
        if (RefreshHz == 23 || RefreshHz == 24) return 32;
        if (RefreshHz == 25) return 33;
        if (RefreshHz == 29 || RefreshHz == 30) return 34;
        return 16;
    }
    if (Width == 1280 && Height == 720)
        return (RefreshHz == 50) ? 19 : 4;
    if (Width == 720 && Height == 480)
        return 2;
    if (Width == 720 && Height == 576)
        return 17;
    if (Width == 640 && Height == 480)
        return 1;
    if (Width == 3840 && Height == 2160)
    {
        if (RefreshHz == 23 || RefreshHz == 24) return 93;
        if (RefreshHz == 25) return 94;
        if (RefreshHz == 29 || RefreshHz == 30) return 95;
        if (RefreshHz == 50) return 96;
        return 97;
    }
    return 0;
}

static BOOLEAN
Ps4HdmiVicMatchesMode(
    _In_ UCHAR Vic,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG RefreshHz)
{
    UCHAR InferredVic = Ps4HdmiInferVic(Width, Height, RefreshHz);

    return InferredVic != 0 && Vic == InferredVic;
}

static BOOLEAN
Ps4HdmiIsModeAllowed(
    _In_ UCHAR Vic,
    _In_ ULONG PixelClockKhz)
{
    if (Ps4HdmiGet4kTableIndex(Vic) >= 0)
    {
        if (g_GpuDeviceId != PS4_GPU_DEV_CUH_7XXX)
            return FALSE;
        if (PixelClockKhz > PS4_HDMI_4K_MAX_CLOCK_KHZ)
            return FALSE;
        return TRUE;
    }

    if (!Ps4HdmiIsVicSupported(Vic))
        return FALSE;

    if (PixelClockKhz > PS4_HDMI_MAX_CLOCK_KHZ)
        return FALSE;

    return TRUE;
}

/*
 * Checks (read-only) whether the live bridge is already transmitting the exact
 * requested VIC in HDMI mode without AV mute, so UEFI handoff stays glitch-free.
 */
static BOOLEAN
Ps4HdmiIsLiveLinkMatching(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ UCHAR TargetVic)
{
    UCHAR SysCtrl = 0;
    UCHAR MuteCtrl = 0;
    UCHAR CurrentVic = 0;
    LONG Idx4k;

    if (!NT_SUCCESS(Ps4I2cReadRegs(Queue, PS4_REG_TSYSCTRL, &SysCtrl, 1)))
        return FALSE;
    if ((SysCtrl & PS4_TSYSCTRL_HDMI) == 0)
        return FALSE;

    if (!NT_SUCCESS(Ps4I2cReadRegs(Queue, PS4_REG_VMUTECNT, &MuteCtrl, 1)))
        return FALSE;
    if ((MuteCtrl & (PS4_VMUTECNT_MUTE_MASK |
                     PS4_VMUTECNT_CCVMUTE)) != 0)
        return FALSE;

    if (g_BridgeVariant == PS4_BRIDGE_MN86471A)
    {
        if (!NT_SUCCESS(Ps4I2cReadRegs(Queue, 0x7217, &CurrentVic, 1)))
            return FALSE;
        return (CurrentVic == TargetVic);
    }

    if (!NT_SUCCESS(Ps4I2cReadRegs(Queue, 0x7227, &CurrentVic, 1)))
        return FALSE;

    Idx4k = Ps4HdmiGet4kTableIndex(TargetVic);
    if (Idx4k >= 0 && Idx4k < 6)
    {
        UCHAR VsifCode = 0;

        if (CurrentVic != 0)
            return FALSE;
        if (!NT_SUCCESS(Ps4I2cReadRegs(Queue, 0x7074, &VsifCode, 1)))
            return FALSE;
        return (VsifCode == (UCHAR)(Idx4k + 1));
    }

    return (CurrentVic == TargetVic);
}

/*
 * Pre-enable reset of InfoFrames and HDCP/AKE logic before mode programming.
 */
static NTSTATUS
Ps4HdmiPreEnable(
    _Inout_ PPS4_I2C_QUEUE Queue)
{
    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddWriteReg(Queue, PS4_REG_INFENA, 0x00);
    Ps4I2cAddWriteReg(Queue, PS4_REG_TSRST, PS4_TSRST_ENCSRST | PS4_TSRST_HDCPSRST);
    Ps4I2cAddWriteReg(Queue, PS4_REG_HDCPEN, PS4_HDCPEN_ENC_DIS);
    Ps4I2cAddWriteReg(Queue, PS4_REG_AKESRST, 0xFF);
    Ps4I2cAddWaitClear(Queue, PS4_REG_AKESTA, PS4_AKESTA_BUSY);
    return Ps4I2cQueueExec(Queue);
}

static NTSTATUS
Ps4HdmiProgramMn86471aAudio(
    _Inout_ PPS4_I2C_QUEUE Queue)
{
    NTSTATUS Status0;
    NTSTATUS Status1;

    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddWriteReg(Queue, 0x70B3, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x70B7, 0x0B);
    Ps4I2cAddWriteReg(Queue, 0x70A8, 0x24);
    Ps4I2cAddMaskReg(Queue, 0x70B9, 0x06, 0x06);
    Ps4I2cAddMaskReg(Queue, 0x70B6, 0x02, 0x0F);
    Ps4I2cAddMaskReg(Queue, 0x70BA, 0x40, 0x70);
    Ps4I2cAddMaskReg(Queue, 0x70B2, 0x20, 0xE0);
    Ps4I2cAddMaskReg(Queue, 0x7257, 0x00, 0xFF);
    Ps4I2cAddMaskReg(Queue, 0x70B0, 0x01, 0x21);
    Ps4I2cAddMaskReg(Queue, 0x70BA, 0x00, 0x88);
    Ps4I2cAddMaskReg(Queue, 0x70B9, 0x01, 0x01);
    Status0 = Ps4I2cQueueExec(Queue);
    if (!NT_SUCCESS(Status0))
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: MN86471A HDMI audio seq 0 failed (0x%08lX)\n", Status0);

    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddWriteReg(Queue, 0x7ED8, 0x01);
    Ps4I2cAddMaskReg(Queue, 0x70B4, 0x00, 0x3E);
    Ps4I2cAddMaskReg(Queue, 0x70B5, 0x79, 0xFF);
    Ps4I2cAddMaskReg(Queue, 0x70AB, 0x00, 0xFF);
    Ps4I2cAddMaskReg(Queue, 0x70B6, 0x02, 0x3F);
    Ps4I2cAddMaskReg(Queue, 0x70B7, 0x0B, 0x0F);
    Ps4I2cAddMaskReg(Queue, 0x70AC, 0x00, 0xFF);
    Ps4I2cAddMaskReg(Queue, 0x70BD, 0x00, 0xFF);
    Ps4I2cAddWriteReg(Queue, 0x7204, 0x10);
    Ps4I2cAddWriteReg(Queue, PS4_REG_UPDCTRL, 0xA2);
    Ps4I2cAddWaitSet(Queue, 0x7096, 0x80);
    Ps4I2cAddWriteReg(Queue, 0x7096, 0xFF);
    Ps4I2cAddMaskReg(Queue, PS4_REG_INFENA, 0x10, 0x10);
    Ps4I2cAddWriteReg(Queue, 0x70B1, 0xC0);
    Status1 = Ps4I2cQueueExec(Queue);
    if (!NT_SUCCESS(Status1))
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: MN86471A HDMI audio seq 1 failed (0x%08lX)\n", Status1);

    return NT_SUCCESS(Status0) ? Status1 : Status0;
}

/*
 * Panasonic MN86471A (CUH-10xx/11xx) video and audio programming sequence.
 */
static NTSTATUS
Ps4HdmiProgramMn86471a(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ UCHAR Vic,
    _Out_ PBOOLEAN AudioOk)
{
    UCHAR DpStat[3];
    NTSTATUS Status;

    *AudioOk = FALSE;

    Status = Ps4I2cReadRegs(Queue, 0x76E1, DpStat, sizeof(DpStat));
    if (!NT_SUCCESS(Status))
        return Status;

    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddWaitSet(Queue, 0x761E, 0x77);
    Ps4I2cAddWaitSet(Queue, 0x761F, 0x77);
    Ps4I2cAddWaitSet(Queue, 0x7669, 0x01);

    Ps4I2cAddWriteReg(Queue, 0x76D9, (UCHAR)((DpStat[0] & 0x1F) | (DpStat[0] << 5)));
    Ps4I2cAddWriteReg(Queue, 0x76DA, (UCHAR)((DpStat[1] & 0x7C) | ((DpStat[0] >> 3) & 0x03) | ((DpStat[1] << 5) & 0x80)));
    Ps4I2cAddWriteReg(Queue, 0x76DB, (UCHAR)(0x80 | ((DpStat[1] >> 3) & 0x0F)));
    Ps4I2cAddWriteReg(Queue, 0x76E4, 0x01);

    Ps4I2cAddWriteReg(Queue, PS4_REG_TSYSCTRL, PS4_TSYSCTRL_HDMI);
    Ps4I2cAddWriteReg(Queue, PS4_REG_VINCNT, PS4_VINCNT_VIF_FILEN);
    Ps4I2cAddWriteReg(Queue, 0x7071, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x7062, Vic);
    Ps4I2cAddWriteReg(Queue, 0x765A, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x7062, (UCHAR)(Vic | 0x80));
    Ps4I2cAddWriteReg(Queue, 0x7215, 0x28);
    Ps4I2cAddWriteReg(Queue, 0x7217, Vic);
    Ps4I2cAddWriteReg(Queue, 0x7218, 0x00);

    Ps4I2cAddWriteReg(Queue, PS4_REG_CSCMOD, 0xDC);
    Ps4I2cAddWriteReg(Queue, PS4_REG_C420SET, 0xAA);
    Ps4I2cAddWriteReg(Queue, PS4_REG_TDPCMODE, 0x4A);
    Ps4I2cAddWriteReg(Queue, PS4_REG_OUTWSET, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x70C4, 0x08);
    Ps4I2cAddWriteReg(Queue, 0x70C5, 0x08);
    Ps4I2cAddWriteReg(Queue, 0x7096, 0xFF);
    Ps4I2cAddWriteReg(Queue, 0x7027, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x7020, 0x20);
    Ps4I2cAddWriteReg(Queue, 0x700B, 0x01);
    Ps4I2cAddWriteReg(Queue, PS4_REG_PKTENA, 0x20);
    Ps4I2cAddWriteReg(Queue, 0x7096, 0xFF);
    Ps4I2cAddWriteReg(Queue, PS4_REG_INFENA, PS4_INFENA_AVIEN);
    Ps4I2cAddWriteReg(Queue, PS4_REG_UPDCTRL,
                      PS4_UPDCTRL_ALLUPD | PS4_UPDCTRL_AVIIUPD |
                      PS4_UPDCTRL_CLKUPD | PS4_UPDCTRL_VIFUPD | PS4_UPDCTRL_CSCUPD);
    Ps4I2cAddWaitSet(Queue, 0x7096, 0x80);

    Ps4I2cAddMaskReg(Queue, 0x7216, 0x00, 0x80);
    Ps4I2cAddWriteReg(Queue, 0x7218, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x7096, 0xFF);
    Ps4I2cAddWriteReg(Queue, PS4_REG_VMUTECNT, PS4_VMUTECNT_LINEWIDTH_90 | PS4_VMUTECNT_MUTE_NORMAL);
    Ps4I2cAddWriteReg(Queue, 0x7016, 0x04);
    Ps4I2cAddWriteReg(Queue, PS4_REG_AKESRST, 0xFF);
    Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL3, 0x88);
    Ps4I2cAddWriteReg(Queue, 0x7204, 0x40);
    Ps4I2cAddWaitSet(Queue, 0x7096, 0x80);

    Ps4I2cAddWriteReg(Queue, PS4_REG_TSRST, 0x02);
    Ps4I2cAddWriteReg(Queue, 0x7020, 0x21);
    Ps4I2cAddWriteReg(Queue, PS4_REG_HDCPEN, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x7020, 0x21);
    Ps4I2cAddWriteReg(Queue, PS4_REG_VMUTECNT, PS4_VMUTECNT_LINEWIDTH_90);

    Status = Ps4I2cQueueExec(Queue);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Non-fatal HDMI audio routing setup */
    *AudioOk = NT_SUCCESS(Ps4HdmiProgramMn86471aAudio(Queue));

    return STATUS_SUCCESS;
}

/*
 * Panasonic MN864729 (Belize / Baikal Slim / Pro) video programming attempt.
 */
static NTSTATUS
Ps4HdmiProgramMn864729VideoOnce(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ UCHAR Vic,
    _In_ ULONG PixelClockKhz)
{
    LONG Idx4k = Ps4HdmiGet4kTableIndex(Vic);
    UCHAR AviVic = (Idx4k >= 0) ? 0 : Vic;
    BOOLEAN Scramble = (Idx4k >= 6) || (PixelClockKhz > PS4_HDMI_SCRAMBLE_KHZ);

    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddMaskReg(Queue, 0x6005, 0x01, 0x01);
    Ps4I2cAddDelayMs(Queue, 2);
    Ps4I2cAddWriteReg(Queue, 0x6A03, 0x47);
    Ps4I2cAddDelayMs(Queue, 10);

    Ps4I2cAddWaitSet(Queue, 0x60F8, 0xFF);
    Ps4I2cAddWaitSet(Queue, 0x60F9, 0x01);
    Ps4I2cAddWriteReg(Queue, 0x6A01, 0x4D);
    Ps4I2cAddWaitSet(Queue, 0x60F9, 0x1A);

    Ps4I2cAddMaskReg(Queue, 0x1E00, 0x00, 0x21);
    Ps4I2cAddMaskReg(Queue, 0x1E02, 0x00, 0x70);
    Ps4I2cAddDelayMs(Queue, 300);
    Ps4I2cAddWriteReg(Queue, 0x6020, 0x00);
    Ps4I2cAddDelayMs(Queue, 50);

    Ps4I2cAddWriteReg(Queue, 0x7402, 0x1C);
    Ps4I2cAddWriteReg(Queue, 0x6020, 0x04);
    Ps4I2cAddWriteReg(Queue, PS4_REG_TSYSCTRL, PS4_TSYSCTRL_HDMI);
    Ps4I2cAddWriteReg(Queue, 0x10C7, 0x30);
    Ps4I2cAddWriteReg(Queue, 0x1E02, 0x88);
    Ps4I2cAddWriteReg(Queue, 0x1E00, 0x66);
    Ps4I2cAddWriteReg(Queue, 0x100C, 0x01);
    Ps4I2cAddWriteReg(Queue, PS4_REG_TSYSCTRL, PS4_TSYSCTRL_HDMI);

    Ps4I2cAddWriteReg(Queue, PS4_REG_TDPCMODE, 0x00);
    Ps4I2cAddWriteReg(Queue, PS4_REG_VINCNT, 0x42);
    Ps4I2cAddWriteReg(Queue, 0x7225, 0x28);
    Ps4I2cAddWriteReg(Queue, 0x7227, AviVic);
    Ps4I2cAddWriteReg(Queue, 0x7228, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x7070, AviVic);
    Ps4I2cAddWriteReg(Queue, 0x7071, (UCHAR)(AviVic | 0x80));
    Ps4I2cAddWriteReg(Queue, 0x7072, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x7073, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x7074, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x7075, 0x00);
    Ps4I2cAddWriteReg(Queue, PS4_REG_CSCMOD, 0xDC);
    Ps4I2cAddWriteReg(Queue, 0x70C4, 0x08);
    Ps4I2cAddWriteReg(Queue, 0x70C5, 0x08);
    Ps4I2cAddWriteReg(Queue, PS4_REG_C420SET, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x70FE, 0x12);
    Ps4I2cAddWriteReg(Queue, PS4_REG_OUTWSET, 0x00);

    Ps4I2cAddWriteReg(Queue, 0x10C5, (g_GpuDeviceId == PS4_GPU_DEV_CUH_12XX) ? 0x03 : 0x00);

    Ps4I2cAddWriteReg(Queue, 0x10F6, 0xFF);
    Ps4I2cAddWriteReg(Queue, PS4_REG_PKTENA, 0x20);
    if (Idx4k >= 0)
    {
        Ps4I2cAddWriteReg(Queue, 0x7072, 0x01);
        Ps4I2cAddWriteReg(Queue, 0x7074, (UCHAR)(Idx4k + 1));
        Ps4I2cAddWriteReg(Queue, 0x7206, 0x80);
        Ps4I2cAddWriteReg(Queue, PS4_REG_INFENA, g_Bridge4kInfEnaTable[Idx4k]);
        if (Idx4k >= 6)
        {
            Ps4I2cAddWriteReg(Queue, 0x7070, 0x00);
            Ps4I2cAddWriteReg(Queue, 0x7071, 0x00);
        }
        Ps4I2cAddWriteReg(Queue, PS4_REG_UPDCTRL, 0xFF);
    }
    else
    {
        Ps4I2cAddWriteReg(Queue, PS4_REG_INFENA, 0x70);
        Ps4I2cAddWriteReg(Queue, PS4_REG_UPDCTRL, 0xD5);
    }

    Ps4I2cAddWaitSet(Queue, 0x10F6, 0x80);
    if (Idx4k >= 6)
        Ps4I2cAddMaskReg(Queue, 0x7227, Vic, 0xFF);
    Ps4I2cAddMaskReg(Queue, 0x7226, 0x00, 0x80);
    Ps4I2cAddMaskReg(Queue, 0x7228, 0x00, 0xFF);
    Ps4I2cAddWriteReg(Queue, 0x7204, 0x40);
    Ps4I2cAddWaitClear(Queue, 0x7204, 0x40);
    Ps4I2cAddDelayMs(Queue, 10);

    if (Scramble)
        Ps4I2cAddWriteReg(Queue, 0x10C7, 0x31);

    Ps4I2cAddWriteReg(Queue, PS4_REG_HDCPEN, PS4_HDCPEN_ENC_DIS);
    if (Scramble)
    {
        /* HDMI 2.0 SCDC TMDS_Config (slave 0xA8, reg 0x20): enable scrambling & 1/40 clock ratio */
        Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDFIFO_START, 0x03);
        Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL0, 0xA8);
        Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL1, 0x20);
        Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL2, 0x00);
        Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL3, 0x80);
        Ps4I2cAddWaitClear(Queue, PS4_REG_AKESTA, PS4_AKESTA_BUSY);
    }

    Ps4I2cAddMaskReg(Queue, 0x1E02, 0x70, 0x70);
    Ps4I2cAddMaskReg(Queue, 0x1034, 0x02, 0x02);
    Ps4I2cAddMaskReg(Queue, 0x1E00, 0x01, 0x01);
    Ps4I2cAddWriteReg(Queue, PS4_REG_VMUTECNT, PS4_VMUTECNT_LINEWIDTH_90);
    Ps4I2cAddDelayMs(Queue, Scramble ? 700 : 500);
    Ps4I2cAddWriteReg(Queue, PS4_REG_HDCPEN, 0x00);

    return Ps4I2cQueueExec(Queue);
}

static VOID
Ps4HdmiLogAudioRegister(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ USHORT Register)
{
    UCHAR Value;
    NTSTATUS Status = Ps4I2cReadRegs(Queue, Register, &Value, 1);

    if (NT_SUCCESS(Status))
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: MN864729 HDMI audio register 0x%04X = 0x%02X\n", Register, Value);
    else
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: MN864729 HDMI audio register 0x%04X read failed (0x%08lX)\n", Register, Status);
}

static NTSTATUS
Ps4HdmiProgramMn864729Audio(
    _Inout_ PPS4_I2C_QUEUE Queue)
{
    NTSTATUS Status0;
    NTSTATUS Status1a;
    NTSTATUS Status1b;
    NTSTATUS Status1c;

    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddWriteReg(Queue, 0x70AA, 0x00);
    Ps4I2cAddWriteReg(Queue, 0x70AF, 0x07);
    Ps4I2cAddWriteReg(Queue, 0x70A9, 0x5A);
    Ps4I2cAddMaskReg(Queue, 0x70AF, 0x06, 0x06);
    Ps4I2cAddMaskReg(Queue, 0x70AF, 0x02, 0x0F);
    Ps4I2cAddMaskReg(Queue, 0x70B3, 0x02, 0x0F);
    Ps4I2cAddMaskReg(Queue, 0x70AE, 0x80, 0xE0);
    Ps4I2cAddMaskReg(Queue, 0x70AE, 0x01, 0x07);
    Ps4I2cAddMaskReg(Queue, 0x70AC, 0x01, 0x21);
    Ps4I2cAddMaskReg(Queue, 0x70AB, 0x80, 0x88);
    Ps4I2cAddMaskReg(Queue, 0x70A9, 0x01, 0x01);
    Status0 = Ps4I2cQueueExec(Queue);
    if (!NT_SUCCESS(Status0))
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: MN864729 HDMI audio seq 0 failed (0x%08lX)\n", Status0);

    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddWriteReg(Queue, 0x70B0, 0x01);
    Ps4I2cAddMaskReg(Queue, 0x70B0, 0x00, 0xFF);
    Ps4I2cAddMaskReg(Queue, 0x70B1, 0x79, 0xFF);
    Ps4I2cAddMaskReg(Queue, 0x70B2, 0x00, 0xFF);
    Ps4I2cAddMaskReg(Queue, 0x70B3, 0x02, 0xFF);
    Ps4I2cAddMaskReg(Queue, 0x70B4, 0x0B, 0x0F);
    Ps4I2cAddMaskReg(Queue, 0x70B5, 0x00, 0xFF);
    Ps4I2cAddMaskReg(Queue, 0x70B6, 0x00, 0xFF);
    Ps4I2cAddWriteReg(Queue, 0x10F6, 0xFF);
    Ps4I2cAddWriteReg(Queue, PS4_REG_UPDCTRL, 0xA2);
    Ps4I2cAddWaitSet(Queue, 0x10F6, 0xA2);
    Status1a = Ps4I2cQueueExec(Queue);
    if (!NT_SUCCESS(Status1a))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: MN864729 HDMI audio seq 1a failed (0x%08lX)\n", Status1a);
        Ps4HdmiLogAudioRegister(Queue, 0x10F6);
    }

    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddMaskReg(Queue, 0x7267, 0x00, 0xFF);
    Ps4I2cAddWriteReg(Queue, 0x7204, 0x10);
    Ps4I2cAddWaitClear(Queue, 0x7204, 0x10);
    Status1b = Ps4I2cQueueExec(Queue);
    if (!NT_SUCCESS(Status1b))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: MN864729 HDMI audio seq 1b failed (0x%08lX)\n", Status1b);
        Ps4HdmiLogAudioRegister(Queue, 0x7204);
    }

    /* Attempt the final writes even after a failed queue, but preserve the first error. */
    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddWriteReg(Queue, 0x10F6, 0xFF);
    Ps4I2cAddMaskReg(Queue, PS4_REG_INFENA, 0x10, 0x10);
    Ps4I2cAddWriteReg(Queue, 0x70A8, 0xC0);
    Status1c = Ps4I2cQueueExec(Queue);
    if (!NT_SUCCESS(Status1c))
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: MN864729 HDMI audio seq 1c failed (0x%08lX)\n", Status1c);

    if (!NT_SUCCESS(Status0))
        return Status0;
    if (!NT_SUCCESS(Status1a))
        return Status1a;
    if (!NT_SUCCESS(Status1b))
        return Status1b;
    return Status1c;
}

static NTSTATUS
Ps4HdmiProgramMn864729(
    _Inout_ PPS4_I2C_QUEUE Queue,
    _In_ UCHAR Vic,
    _In_ ULONG PixelClockKhz,
    _Out_ PBOOLEAN AudioOk)
{
    NTSTATUS Status = STATUS_UNSUCCESSFUL;
    ULONG Attempt;

    *AudioOk = FALSE;

    for (Attempt = 0; Attempt < PS4_MN864729_ENABLE_ATTEMPTS; Attempt++)
    {
        Status = Ps4HdmiProgramMn864729VideoOnce(Queue, Vic, PixelClockKhz);
        if (NT_SUCCESS(Status))
            break;
        if (Status == STATUS_DEVICE_NOT_READY)
            return Status;

        if (Attempt + 1 < PS4_MN864729_ENABLE_ATTEMPTS)
            Ps4HdmiDelayMs(PS4_MN864729_RETRY_DELAY_MS);
    }

    if (!NT_SUCCESS(Status))
        return Status;

    /* Non-fatal audio routing after video link settles */
    *AudioOk = NT_SUCCESS(Ps4HdmiProgramMn864729Audio(Queue));
    return STATUS_SUCCESS;
}

/*
 * Public API
 */

VOID
Ps4HdmiInit(
    _Out_ PPS4_HDMI_STATE State)
{
    if (!State)
        return;

    RtlZeroMemory(State, sizeof(*State));
    g_IccUnavailableLogged = FALSE;
}

NTSTATUS
Ps4HdmiQueryConnection(
    _Out_ PBOOLEAN Connected)
{
    PPS4_I2C_QUEUE Queue;
    UCHAR Value;
    NTSTATUS Status;

    if (!Connected)
        return STATUS_INVALID_PARAMETER;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;

    Queue = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Queue), PS4_HDMI_POOL_TAG);
    if (!Queue)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = Ps4I2cReadRegsEx(Queue, PS4_REG_TMONREG, &Value, 1, FALSE);
    ExFreePoolWithTag(Queue, PS4_HDMI_POOL_TAG);
    if (NT_SUCCESS(Status))
        *Connected = (Value & PS4_TMONREG_HPD) != 0;

    return Status;
}

NTSTATUS
Ps4HdmiProbeAndReadEdid(
    _Inout_ PPS4_HDMI_STATE State)
{
    PPS4_I2C_QUEUE Queue;
    UCHAR SysCtrl = 0;
    UCHAR Block0[PS4_EDID_BLOCK_SIZE];
    UCHAR Block1[PS4_EDID_BLOCK_SIZE];
    ULONG Chunk;
    ULONG EdidLen;
    NTSTATUS Status;

    if (!State)
        return STATUS_INVALID_PARAMETER;

    if (State->LiveLinkPreserved)
        return STATUS_SUCCESS;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;

    Ps4HdmiEnsureDetected();

    Queue = (PPS4_I2C_QUEUE)ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Queue), PS4_HDMI_POOL_TAG);
    if (!Queue)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Step 1: Safe read-only probe of TSYSCTRL/VMUTECNT without disturbing live UEFI HDMI link */
    Status = Ps4I2cReadRegs(Queue, PS4_REG_TSYSCTRL, &SysCtrl, 1);
    if (!NT_SUCCESS(Status))
    {
        if (Status == STATUS_DEVICE_NOT_READY)
            Ps4HdmiLogIccUnavailableOnce("Ps4HdmiProbeAndReadEdid");
        goto Cleanup;
    }

    State->BridgeReady = TRUE;

    {
        UCHAR MuteCtrl = 0xFF;
        NTSTATUS MuteStatus = Ps4I2cReadRegs(Queue, PS4_REG_VMUTECNT, &MuteCtrl, 1);

        /*
         * CRITICAL: Writing AKESRST (0x7A88) = 0xFF to fetch EDID resets the
         * MN864729/MN86471A AKE/HDCP block mid-stream. On a live UEFI-trained
         * HDMI link (TSYSCTRL HDMI=1, VMUTECNT unmuted), doing so without a
         * full DP link retrain + bridge re-enable causes HDCP/TMDS desync
         * (black screen with periodic white-noise flashes). Preserve the live
         * link untouched and leave mode selection on the active DCE8 geometry.
         */
        if ((SysCtrl & PS4_TSYSCTRL_HDMI) != 0 &&
            NT_SUCCESS(MuteStatus) &&
            (MuteCtrl & 0x0F) == 0)
        {
            if ((MuteCtrl & PS4_VMUTECNT_CCVMUTE) != 0)
            {
                UCHAR Unmuted = 0xFF;

                Ps4GpuLog(Ps4GpuLogBoot,
                          "ps4gpu: HDMI live link has stale CCVMUTE "
                          "(VMUTECNT=0x%02X); clearing without AKESRST\n",
                          MuteCtrl);
                Ps4I2cQueueInit(Queue, 4);
                Ps4I2cAddWriteReg(Queue,
                                  PS4_REG_VMUTECNT,
                                  PS4_VMUTECNT_LINEWIDTH_90);
                Status = Ps4I2cQueueExec(Queue);
                if (!NT_SUCCESS(Status))
                {
                    Ps4GpuLog(Ps4GpuLogError,
                              "ps4gpu: HDMI CCVMUTE clear failed "
                              "(0x%08lX)\n",
                              Status);
                    goto Cleanup;
                }
                Status = Ps4I2cReadRegs(Queue,
                                        PS4_REG_VMUTECNT,
                                        &Unmuted,
                                        1);
                if (!NT_SUCCESS(Status) ||
                    (Unmuted & (PS4_VMUTECNT_MUTE_MASK |
                                PS4_VMUTECNT_CCVMUTE)) != 0)
                {
                    Ps4GpuLog(Ps4GpuLogError,
                              "ps4gpu: HDMI CCVMUTE clear unconfirmed "
                              "(status=0x%08lX VMUTECNT=0x%02X)\n",
                              Status,
                              Unmuted);
                    if (NT_SUCCESS(Status))
                        Status = STATUS_DEVICE_NOT_READY;
                    goto Cleanup;
                }
                MuteCtrl = Unmuted;
                Ps4GpuLog(Ps4GpuLogBoot,
                          "ps4gpu: HDMI live link unmuted "
                          "(VMUTECNT=0x%02X)\n",
                          MuteCtrl);
            }
            Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: HDMI bridge live (TSYSCTRL=0x%02X VMUTECNT=0x%02X); "
                     "preserving UEFI HDMI link (skipping AKESRST EDID reset)\n",
                     SysCtrl, MuteCtrl);
            State->EdidValid = FALSE;
            State->EdidLength = 0;
            State->LiveLinkPreserved = TRUE;
            Status = STATUS_SUCCESS;
            goto Cleanup;
        }
    }

    /* Step 2: Kick DDC/EDID engine for E-DDC segment 0 (256 bytes = blocks 0 and 1) */
    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddWriteReg(Queue, PS4_REG_AKESRST, 0xFF);
    Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL3, 0x88);
    Ps4I2cAddWaitSet(Queue, PS4_REG_AKESTA, PS4_AKESTA_READY_MASK);
    Ps4I2cAddWaitClear(Queue, PS4_REG_AKESTA, PS4_AKESTA_BUSY);
    Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL4, 0x0A);
    Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL0, 0x00);
    Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL1, 0x00);
    Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL2, 0xFF);
    Ps4I2cAddWriteReg(Queue, PS4_REG_EDIDCTRL3, 0x82);
    Ps4I2cAddWaitSet(Queue, PS4_REG_AKESTA, PS4_AKESTA_READY_MASK);
    Ps4I2cAddWaitClear(Queue, PS4_REG_AKESTA, PS4_AKESTA_BUSY);

    Status = Ps4I2cQueueExec(Queue);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: HDMI DDC EDID fetch failed (0x%08lX)\n", Status);
        goto Cleanup;
    }

    /* Read base EDID block 0 (128 bytes) in 8-byte FIFO stream chunks */
    for (Chunk = 0; Chunk < PS4_EDID_CHUNKS_PER_BLOCK; Chunk++)
    {
        USHORT FifoAddr = (Chunk == 0) ? PS4_REG_EDIDFIFO_START : PS4_REG_EDIDFIFO_CONT;

        Status = Ps4I2cReadRegs(Queue,
                                FifoAddr,
                                Block0 + (Chunk * PS4_EDID_FIFO_CHUNK_SIZE),
                                (UCHAR)PS4_EDID_FIFO_CHUNK_SIZE);
        if (!NT_SUCCESS(Status))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: HDMI EDID block 0 read failed at chunk %lu (0x%08lX)\n", Chunk, Status);
            goto Cleanup;
        }
    }

    if (!Ps4HdmiValidateEdidMagic(Block0) || !Ps4HdmiValidateEdidChecksum(Block0))
    {
        State->EdidValid = FALSE;
        State->EdidLength = 0;
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: HDMI EDID block 0 invalid (hdr=%02X %02X %02X %02X)\n",
                Block0[0], Block0[1], Block0[2], Block0[3]);
        Status = STATUS_DATA_ERROR;
        goto Cleanup;
    }

    RtlCopyMemory(State->Edid, Block0, PS4_EDID_BLOCK_SIZE);
    EdidLen = PS4_EDID_BLOCK_SIZE;

    /* Read CEA extension block 1 if advertised by base block byte 126 */
    if (Block0[126] >= 1)
    {
        BOOLEAN Block1Ok = TRUE;

        for (Chunk = 0; Chunk < PS4_EDID_CHUNKS_PER_BLOCK; Chunk++)
        {
            Status = Ps4I2cReadRegs(Queue,
                                    PS4_REG_EDIDFIFO_CONT,
                                    Block1 + (Chunk * PS4_EDID_FIFO_CHUNK_SIZE),
                                    (UCHAR)PS4_EDID_FIFO_CHUNK_SIZE);
            if (!NT_SUCCESS(Status))
            {
                Block1Ok = FALSE;
                break;
            }
        }

        if (Block1Ok && Ps4HdmiValidateEdidChecksum(Block1))
        {
            RtlCopyMemory(State->Edid + PS4_EDID_BLOCK_SIZE, Block1, PS4_EDID_BLOCK_SIZE);
            EdidLen = PS4_HDMI_MAX_EDID_SIZE;
        }
    }

    /* Keep HDCP disabled after AKESRST soft reset */
    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddWriteReg(Queue, PS4_REG_HDCPEN, 0x00);
    (VOID)Ps4I2cQueueExec(Queue);

    Ps4HdmiParsePreferredEdidTiming(State->Edid,
                                    &State->PreferredWidth,
                                    &State->PreferredHeight,
                                    &State->PreferredRefreshHz,
                                    &State->PreferredPixelClockKhz);
    State->EdidLength = EdidLen;
    State->EdidValid = TRUE;

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: HDMI EDID %lu bytes, preferred %lux%lu@%luHz\n",
            State->EdidLength,
            State->PreferredWidth,
            State->PreferredHeight,
            State->PreferredRefreshHz);

    Status = STATUS_SUCCESS;

Cleanup:
    ExFreePoolWithTag(Queue, PS4_HDMI_POOL_TAG);
    return Status;
}

NTSTATUS
Ps4HdmiGetEdid(
    _Inout_ PPS4_HDMI_STATE State,
    _Out_writes_bytes_(BufferSize) PVOID Buffer,
    _In_ ULONG BufferSize,
    _Out_ PULONG BytesCopied)
{
    ULONG ToCopy;

    if (!BytesCopied)
        return STATUS_INVALID_PARAMETER;

    *BytesCopied = 0;

    if (!State || (BufferSize > 0 && !Buffer))
        return STATUS_INVALID_PARAMETER;

    if (!State->EdidValid && !State->LiveLinkPreserved)
        (VOID)Ps4HdmiProbeAndReadEdid(State);

    if (!State->EdidValid || State->EdidLength == 0)
        return STATUS_DEVICE_NOT_READY;

    ToCopy = min(BufferSize, State->EdidLength);
    if (ToCopy > 0)
        RtlCopyMemory(Buffer, State->Edid, ToCopy);

    *BytesCopied = ToCopy;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4HdmiConfigureMode(
    _Inout_ PPS4_HDMI_STATE State,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ ULONG RefreshHz,
    _In_ ULONG PixelClockKhz,
    _In_ UCHAR Vic)
{
    PPS4_I2C_QUEUE Queue;
    UCHAR EffectiveVic;
    UCHAR SysCtrl = 0;
    NTSTATUS Status;

    if (!State)
        return STATUS_INVALID_PARAMETER;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;

    Ps4HdmiEnsureDetected();

    EffectiveVic = Vic ? Vic : Ps4HdmiInferVic(Width, Height, RefreshHz);
    if (Vic != 0 && !Ps4HdmiVicMatchesMode(Vic, Width, Height, RefreshHz))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: HDMI VIC %u does not match mode %lux%lu@%luHz\n",
                  Vic, Width, Height, RefreshHz);
        return STATUS_INVALID_PARAMETER;
    }
    if (EffectiveVic == 0 || !Ps4HdmiIsModeAllowed(EffectiveVic, PixelClockKhz))
    {
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: HDMI mode %lux%lu@%luHz (%lu kHz, VIC %u) unsupported by bridge\n",
                Width, Height, RefreshHz, PixelClockKhz, EffectiveVic);
        return STATUS_NOT_SUPPORTED;
    }

    /* Fast path: identical mode already configured by this driver */
    if (g_ModeConfigured &&
        g_ActiveWidth == Width &&
        g_ActiveHeight == Height &&
        g_ActiveRefreshHz == RefreshHz &&
        (PixelClockKhz == 0 || g_ActivePixelClockKhz == PixelClockKhz) &&
        g_ActiveVic == EffectiveVic)
    {
        if (g_AvMuted)
            return Ps4HdmiSetAvMute(State, FALSE);
        return STATUS_SUCCESS;
    }

    Queue = (PPS4_I2C_QUEUE)ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Queue), PS4_HDMI_POOL_TAG);
    if (!Queue)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Probe bridge reachability first; graceful no-op if \Device\Ps4Icc isn't up yet */
    Status = Ps4I2cReadRegs(Queue, PS4_REG_TSYSCTRL, &SysCtrl, 1);
    if (Status == STATUS_DEVICE_NOT_READY)
    {
        Ps4HdmiLogIccUnavailableOnce("Ps4HdmiConfigureMode");
        Status = STATUS_SUCCESS;
        goto Cleanup;
    }
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    State->BridgeReady = TRUE;

    /* Preserve live HDMI link if bridge is already active at this exact VIC */
    if (!g_ModeConfigured && Ps4HdmiIsLiveLinkMatching(Queue, EffectiveVic))
    {
        g_ModeConfigured = TRUE;
        g_AvMuted = FALSE;
        g_ActiveWidth = Width;
        g_ActiveHeight = Height;
        g_ActiveRefreshHz = RefreshHz;
        g_ActivePixelClockKhz = PixelClockKhz;
        g_ActiveVic = EffectiveVic;

        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: HDMI link already active at %lux%lu@%luHz (VIC %u), preserving\n",
                Width, Height, RefreshHz, EffectiveVic);
        Status = STATUS_SUCCESS;
        goto Cleanup;
    }

    State->AudioConfigured = FALSE;
    Status = Ps4HdmiPreEnable(Queue);
    if (!NT_SUCCESS(Status))
    {
        if (Status == STATUS_DEVICE_NOT_READY)
        {
            Ps4HdmiLogIccUnavailableOnce("Ps4HdmiConfigureMode");
            Status = STATUS_SUCCESS;
        }
        goto Cleanup;
    }

    BOOLEAN AudioOk = FALSE;

    if (g_BridgeVariant == PS4_BRIDGE_MN86471A)
        Status = Ps4HdmiProgramMn86471a(Queue, EffectiveVic, &AudioOk);
    else
        Status = Ps4HdmiProgramMn864729(Queue, EffectiveVic, PixelClockKhz, &AudioOk);

    if (Status == STATUS_DEVICE_NOT_READY)
    {
        Ps4HdmiLogIccUnavailableOnce("Ps4HdmiConfigureMode");
        Status = STATUS_SUCCESS;
        goto Cleanup;
    }

    if (NT_SUCCESS(Status))
    {
        g_ModeConfigured = TRUE;
        g_AvMuted = FALSE;
        g_ActiveWidth = Width;
        g_ActiveHeight = Height;
        g_ActiveRefreshHz = RefreshHz;
        g_ActivePixelClockKhz = PixelClockKhz;
        g_ActiveVic = EffectiveVic;
        State->AudioConfigured = AudioOk;

        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: HDMI configured %lux%lu@%luHz (VIC %u, %s)\n",
                Width, Height, RefreshHz, EffectiveVic,
                (g_BridgeVariant == PS4_BRIDGE_MN86471A) ? "MN86471A" : "MN864729");
    }
    else
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: HDMI mode configure failed for VIC %u (0x%08lX)\n",
                EffectiveVic, Status);
    }

Cleanup:
    ExFreePoolWithTag(Queue, PS4_HDMI_POOL_TAG);
    return Status;
}

NTSTATUS
Ps4HdmiSetAvMute(
    _Inout_ PPS4_HDMI_STATE State,
    _In_ BOOLEAN Mute)
{
    PPS4_I2C_QUEUE Queue;
    UCHAR MuteReg;
    NTSTATUS Status;

    if (!State)
        return STATUS_INVALID_PARAMETER;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;

    Queue = (PPS4_I2C_QUEUE)ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Queue), PS4_HDMI_POOL_TAG);
    if (!Queue)
        return STATUS_INSUFFICIENT_RESOURCES;

    MuteReg = Mute ? (PS4_VMUTECNT_LINEWIDTH_90 | PS4_VMUTECNT_MUTE_NORMAL)
                   : PS4_VMUTECNT_LINEWIDTH_90;

    Ps4I2cQueueInit(Queue, 4);
    Ps4I2cAddWriteReg(Queue, PS4_REG_VMUTECNT, MuteReg);
    Status = Ps4I2cQueueExec(Queue);

    if (Status == STATUS_DEVICE_NOT_READY)
    {
        Ps4HdmiLogIccUnavailableOnce("Ps4HdmiSetAvMute");
        Status = STATUS_SUCCESS;
    }
    else if (NT_SUCCESS(Status))
    {
        State->BridgeReady = TRUE;
        g_AvMuted = Mute;
    }

    ExFreePoolWithTag(Queue, PS4_HDMI_POOL_TAG);
    return Status;
}

NTSTATUS
Ps4HdmiConfigureAudio(
    _Inout_ PPS4_HDMI_STATE State)
{
    PPS4_I2C_QUEUE Queue;
    UCHAR SysCtrl = 0;
    NTSTATUS Status;

    if (!State)
        return STATUS_INVALID_PARAMETER;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;

    State->AudioConfigured = FALSE;
    Ps4HdmiEnsureDetected();

    Queue = (PPS4_I2C_QUEUE)ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Queue), PS4_HDMI_POOL_TAG);
    if (!Queue)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Probe bridge reachability first; never disturb video/HDCP/AKESRST. */
    Status = Ps4I2cReadRegs(Queue, PS4_REG_TSYSCTRL, &SysCtrl, 1);
    if (Status == STATUS_DEVICE_NOT_READY)
    {
        Ps4HdmiLogIccUnavailableOnce("Ps4HdmiConfigureAudio");
        goto Cleanup;
    }
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    State->BridgeReady = TRUE;

    if ((SysCtrl & PS4_TSYSCTRL_HDMI) == 0)
    {
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: HDMI bridge not in HDMI mode (TSYSCTRL=0x%02X); skipping bridge audio init\n",
                  SysCtrl);
        Status = STATUS_DEVICE_NOT_READY;
        goto Cleanup;
    }

    if (g_BridgeVariant == PS4_BRIDGE_MN86471A)
        Status = Ps4HdmiProgramMn86471aAudio(Queue);
    else
        Status = Ps4HdmiProgramMn864729Audio(Queue);

    if (NT_SUCCESS(Status))
    {
        State->AudioConfigured = TRUE;
        Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: %s HDMI audio routing enabled (TSYSCTRL=0x%02X)\n",
                  (g_BridgeVariant == PS4_BRIDGE_MN86471A) ? "MN86471A" : "MN864729",
                  SysCtrl);
    }
    else
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: %s HDMI audio routing failed (0x%08lX, TSYSCTRL=0x%02X)\n",
                  (g_BridgeVariant == PS4_BRIDGE_MN86471A) ? "MN86471A" : "MN864729",
                  Status, SysCtrl);
    }

Cleanup:
    ExFreePoolWithTag(Queue, PS4_HDMI_POOL_TAG);
    return Status;
}
