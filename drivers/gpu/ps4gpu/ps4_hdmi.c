/*
 * PROJECT:     LiberNT PlayStation 4 GPU Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * SPDX-License-Identifier: GPL-3.0-or-later
 * PURPOSE:     Panasonic MN864729/MN86471A HDMI bridge and EDID interface
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

/*
 * The bridge sits on an I2C bus of the EMC. Register operations are collected
 * in a queue, which the EMC executes as one ICC transaction. All entry points
 * run at PASSIVE_LEVEL; the caller serializes them.
 */

#include "ps4_hdmi.h"
#include "ps4_log.h"
#include "ps4/ps4icc_kif.h"

#define PS4_HDMI_POOL_TAG           'mdHP'

/* ICC services */
#define ICC_SERVICE_INIT            0x01
#define ICC_SERVICE_I2C             0x10
#define ICC_INIT_I2C_ARGUMENT       0x10
#define ICC_INIT_REPLY_SIZE         32

/* I2C queue format */
#define QUEUE_CODE                  4
#define QUEUE_HEADER_SIZE           4
#define QUEUE_MAX_COMMANDS          255
#define COMMAND_HEADER_SIZE         4
#define COMMAND_MAX_SIZE            255
#define ITEM_MAX_SIZE               5
#define REPLY_STATUS_SIZE           5
#define REPLY_DATA_OFFSET           8

/* Bridge registers used outside the sequence tables */
#define REG_TSYSCTRL                0x7005
#define REG_HOTPLUG                 0x7008
#define REG_VMUTECNT                0x705F
#define REG_UHD_FORMAT              0x7074
#define REG_PKT_BUSY                0x7204
#define REG_A_VIC                   0x7217
#define REG_B_VIC                   0x7227
#define REG_A_DP_STATUS             0x76E1
#define REG_HDCPEN                  0x7A8B
#define REG_EDID_FIFO_FIRST         0x7C00
#define REG_EDID_FIFO_NEXT          0x7C80
#define REG_B_UPDATE_STATUS         0x10F6

#define TSYSCTRL_HDMI               0x80
#define HOTPLUG_LEVEL               0x08
#define VMUTE_CC                    0x80
#define VMUTE_VIDEO                 0x03
#define VMUTE_LINK_MODE             0x0F
#define VMUTE_ON                    0x12
#define VMUTE_OFF                   0x10

/* GPU PCI device ids that select a console variant */
#define GPU_ID_FAT                  0x9920
#define GPU_ID_PLUS                 0x9922
#define GPU_ID_REFRESH              0x9923
#define GPU_ID_PRO                  0x9924
#define GPU_ID_LAST                 0x9927

#define MAX_HD_PIXEL_CLOCK_KHZ      297000
#define MAX_UHD_PIXEL_CLOCK_KHZ     594000
#define SCRAMBLE_PIXEL_CLOCK_KHZ    340000

#define VIDEO_ATTEMPTS_B            3
#define VIDEO_RETRY_DELAY_MS        120

#define EDID_BLOCK_SIZE             128
#define EDID_READ_SIZE              8
#define EDID_FIRST_DESCRIPTOR       54
#define EDID_DESCRIPTOR_SIZE        18
#define EDID_DESCRIPTOR_COUNT       4
#define EDID_EXTENSION_COUNT        126

/* The transport reports this status only when the ICC device cannot be opened. */
#define ICC_ABSENT(Status)          ((Status) == STATUS_DEVICE_NOT_READY)

typedef enum _PS4_HDMI_OPCODE {
    OpRead,
    OpWrite,
    OpMaskedWrite,
    OpDelay,
    OpWaitSet,
    OpWaitClear
} PS4_HDMI_OPCODE;

/* Condition bits of a table row; a row runs when all its bits are present. */
#define WHEN_ALWAYS                 0x00
#define WHEN_UHD                    0x01
#define WHEN_HD                     0x02
#define WHEN_HIGH_RATE              0x04
#define WHEN_SCRAMBLED              0x08
#define WHEN_UNSCRAMBLED            0x10

/* Run-time value that is ORed into the constant of a table row. */
typedef enum _PS4_HDMI_PARAMETER {
    ParamNone,          /* always 0 */
    ParamVic,
    ParamAviVic,        /* VIC, 0 for UHD formats */
    ParamUhdFormat,
    ParamInfoFrames,
    ParamPlusQuirk,
    ParamDp0,
    ParamDp1,
    ParamDp2,
    ParamCount
} PS4_HDMI_PARAMETER;

typedef struct _PS4_HDMI_OP {
    UCHAR Op;
    UCHAR When;
    UCHAR Parameter;
    UCHAR Mask;
    USHORT Address;
    USHORT Value;       /* register value or delay in ms */
} PS4_HDMI_OP;

typedef struct _PS4_HDMI_SEQUENCE_CONTEXT {
    ULONG Conditions;
    UCHAR Parameters[ParamCount];
} PS4_HDMI_SEQUENCE_CONTEXT;

typedef struct _PS4_HDMI_QUEUE {
    NTSTATUS BuildStatus;
    BOOLEAN Quiet;              /* connection poll: no service init, no error log */
    UCHAR LastMajor;
    UCHAR LastMinor;
    ULONG CommandOffset;        /* 0: no open command */
    ULONG CommandCount;
    ULONG Length;
    UCHAR ReadLength;           /* byte count if the queue is a single read */
    UCHAR Request[PS4ICC_TRANSACT_MAX_DATA];
    PS4ICC_TRANSACT_IN In;
    PS4ICC_TRANSACT_OUT Out;
} PS4_HDMI_QUEUE;

typedef struct _PS4_HDMI_UHD_FORMAT {
    UCHAR Vic;
    UCHAR Format;
    UCHAR InfoFrames;
    BOOLEAN HighRate;
} PS4_HDMI_UHD_FORMAT;

typedef struct _PS4_HDMI_MODE {
    ULONG Width;
    ULONG Height;
    ULONG RefreshHz;
    ULONG PixelClockKhz;
    UCHAR Vic;
} PS4_HDMI_MODE;

/* Module state */
static ULONG Ps4HdmiGpuId;              /* 0: not detected yet */
static BOOLEAN Ps4HdmiChipA;
static BOOLEAN Ps4HdmiAbsentLogged;
static BOOLEAN Ps4HdmiServiceReady;     /* a queue succeeded or the init was sent */
static BOOLEAN Ps4HdmiEverConfigured;
static BOOLEAN Ps4HdmiModeValid;
static PS4_HDMI_MODE Ps4HdmiMode;
static BOOLEAN Ps4HdmiMuted;

static UCHAR Ps4HdmiInferVic(ULONG Width, ULONG Height, ULONG RefreshHz);
static BOOLEAN Ps4HdmiIsModeAllowed(UCHAR Vic, ULONG PixelClockKhz);

/* ---- Register sequences ------------------------------------------------- */

#define W(a, v)             { OpWrite, WHEN_ALWAYS, ParamNone, 0, a, v }
#define W_PARAM(a, p, v)    { OpWrite, WHEN_ALWAYS, p, 0, a, v }
#define W_IF(c, a, v)       { OpWrite, c, ParamNone, 0, a, v }
#define W_PARAM_IF(c, a, p) { OpWrite, c, p, 0, a, 0 }
#define M(a, v, m)          { OpMaskedWrite, WHEN_ALWAYS, ParamNone, m, a, v }
#define M_PARAM_IF(c, a, p, m) { OpMaskedWrite, c, p, m, a, 0 }
#define DELAY(ms)           { OpDelay, WHEN_ALWAYS, ParamNone, 0, 0, ms }
#define DELAY_IF(c, ms)     { OpDelay, c, ParamNone, 0, 0, ms }
#define SET(a, m)           { OpWaitSet, WHEN_ALWAYS, ParamNone, m, a, 0 }
#define CLEAR(a, m)         { OpWaitClear, WHEN_ALWAYS, ParamNone, m, a, 0 }
#define CLEAR_IF(c, a, m)   { OpWaitClear, c, ParamNone, m, a, 0 }

/* InfoFrames off, soft resets, encryption off, authentication engine idle. */
static const PS4_HDMI_OP Ps4HdmiSeqPrepare[] = {
    W(0x7203, 0x00),
    W(0x7006, 0x12),
    W(REG_HDCPEN, 0x05),
    W(0x7A88, 0xFF),
    CLEAR(0x7A84, 0x01),
};

static const PS4_HDMI_OP Ps4HdmiSeqVideoA[] = {
    /* DisplayPort receiver */
    SET(0x761E, 0x77),
    SET(0x761F, 0x77),
    SET(0x7669, 0x01),
    W_PARAM(0x76D9, ParamDp0, 0x00),
    W_PARAM(0x76DA, ParamDp1, 0x00),
    W_PARAM(0x76DB, ParamDp2, 0x00),
    W(0x76E4, 0x01),
    /* HDMI output format */
    W(REG_TSYSCTRL, 0x80),
    W(0x7040, 0x40),
    W(0x7071, 0x00),
    W_PARAM(0x7062, ParamVic, 0x00),
    W(0x765A, 0x00),
    W_PARAM(0x7062, ParamVic, 0x80),
    W(0x7215, 0x28),
    W_PARAM(REG_A_VIC, ParamVic, 0x00),
    W(0x7218, 0x00),
    W(0x70C0, 0xDC),
    W(0x70C2, 0xAA),
    W(0x7009, 0x4A),
    W(0x70C3, 0x00),
    W(0x70C4, 0x08),
    W(0x70C5, 0x08),
    W(0x7096, 0xFF),
    W(0x7027, 0x00),
    W(0x7020, 0x20),
    W(0x700B, 0x01),
    W(0x7202, 0x20),
    W(0x7096, 0xFF),
    W(0x7203, 0x40),
    W(0x7011, 0xD5),
    SET(0x7096, 0x80),
    M(0x7216, 0x00, 0x80),
    W(0x7218, 0x00),
    W(0x7096, 0xFF),
    /* Mute while the output restarts */
    W(REG_VMUTECNT, 0x12),
    W(0x7016, 0x04),
    W(0x7A88, 0xFF),
    W(0x7A83, 0x88),
    W(REG_PKT_BUSY, 0x40),
    SET(0x7096, 0x80),
    W(0x7006, 0x02),
    W(0x7020, 0x21),
    W(REG_HDCPEN, 0x00),
    W(0x7020, 0x21),
    W(REG_VMUTECNT, 0x10),
};

static const PS4_HDMI_OP Ps4HdmiSeqAudioA0[] = {
    W(0x70B3, 0x00),
    W(0x70B7, 0x0B),
    W(0x70A8, 0x24),
    M(0x70B9, 0x06, 0x06),
    M(0x70B6, 0x02, 0x0F),
    M(0x70BA, 0x40, 0x70),
    M(0x70B2, 0x20, 0xE0),
    M(0x7257, 0x00, 0xFF),
    M(0x70B0, 0x01, 0x21),
    M(0x70BA, 0x00, 0x88),
    M(0x70B9, 0x01, 0x01),
};

static const PS4_HDMI_OP Ps4HdmiSeqAudioA1[] = {
    W(0x7ED8, 0x01),
    M(0x70B4, 0x00, 0x3E),
    M(0x70B5, 0x79, 0xFF),
    M(0x70AB, 0x00, 0xFF),
    M(0x70B6, 0x02, 0x3F),
    M(0x70B7, 0x0B, 0x0F),
    M(0x70AC, 0x00, 0xFF),
    M(0x70BD, 0x00, 0xFF),
    W(REG_PKT_BUSY, 0x10),
    W(0x7011, 0xA2),
    SET(0x7096, 0x80),
    W(0x7096, 0xFF),
    M(0x7203, 0x10, 0x10),
    W(0x70B1, 0xC0),
};

static const PS4_HDMI_OP Ps4HdmiSeqVideoB[] = {
    /* DisplayPort receiver */
    M(0x6005, 0x01, 0x01),
    DELAY(2),
    W(0x6A03, 0x47),
    DELAY(10),
    SET(0x60F8, 0xFF),
    SET(0x60F9, 0x01),
    W(0x6A01, 0x4D),
    SET(0x60F9, 0x1A),
    /* Output stage off */
    M(0x1E00, 0x00, 0x21),
    M(0x1E02, 0x00, 0x70),
    DELAY(300),
    W(0x6020, 0x00),
    DELAY(50),
    W(0x7402, 0x1C),
    W(0x6020, 0x04),
    /* HDMI output format */
    W(REG_TSYSCTRL, 0x80),
    W(0x10C7, 0x30),
    W(0x1E02, 0x88),
    W(0x1E00, 0x66),
    W(0x100C, 0x01),
    W(REG_TSYSCTRL, 0x80),
    W(0x7009, 0x00),
    W(0x7040, 0x42),
    W(0x7225, 0x28),
    W_PARAM(REG_B_VIC, ParamAviVic, 0x00),
    W(0x7228, 0x00),
    W_PARAM(0x7070, ParamAviVic, 0x00),
    W_PARAM(0x7071, ParamAviVic, 0x80),
    W(0x7072, 0x00),
    W(0x7073, 0x00),
    W(REG_UHD_FORMAT, 0x00),
    W(0x7075, 0x00),
    W(0x70C0, 0xDC),
    W(0x70C4, 0x08),
    W(0x70C5, 0x08),
    W(0x70C2, 0x00),
    W(0x70FE, 0x12),
    W(0x70C3, 0x00),
    W_PARAM(0x10C5, ParamPlusQuirk, 0x00),
    /* InfoFrames */
    W(REG_B_UPDATE_STATUS, 0xFF),
    W(0x7202, 0x20),
    W_IF(WHEN_UHD, 0x7072, 0x01),
    W_PARAM_IF(WHEN_UHD, REG_UHD_FORMAT, ParamUhdFormat),
    W_IF(WHEN_UHD, 0x7206, 0x80),
    W_PARAM_IF(WHEN_UHD, 0x7203, ParamInfoFrames),
    W_IF(WHEN_HIGH_RATE, 0x7070, 0x00),
    W_IF(WHEN_HIGH_RATE, 0x7071, 0x00),
    W_IF(WHEN_UHD, 0x7011, 0xFF),
    W_IF(WHEN_HD, 0x7203, 0x70),
    W_IF(WHEN_HD, 0x7011, 0xD5),
    SET(REG_B_UPDATE_STATUS, 0x80),
    M_PARAM_IF(WHEN_HIGH_RATE, REG_B_VIC, ParamVic, 0xFF),
    M(0x7226, 0x00, 0x80),
    M(0x7228, 0x00, 0xFF),
    W(REG_PKT_BUSY, 0x40),
    CLEAR(REG_PKT_BUSY, 0x40),
    DELAY(10),
    /* Scrambling, which the sink is told about over DDC */
    W_IF(WHEN_SCRAMBLED, 0x10C7, 0x31),
    W(REG_HDCPEN, 0x05),
    W_IF(WHEN_SCRAMBLED, REG_EDID_FIFO_FIRST, 0x03),
    W_IF(WHEN_SCRAMBLED, 0x7A80, 0xA8),
    W_IF(WHEN_SCRAMBLED, 0x7A81, 0x20),
    W_IF(WHEN_SCRAMBLED, 0x7A82, 0x00),
    W_IF(WHEN_SCRAMBLED, 0x7A83, 0x80),
    CLEAR_IF(WHEN_SCRAMBLED, 0x7A84, 0x01),
    /* Output stage on */
    M(0x1E02, 0x70, 0x70),
    M(0x1034, 0x02, 0x02),
    M(0x1E00, 0x01, 0x01),
    W(REG_VMUTECNT, 0x10),
    DELAY_IF(WHEN_SCRAMBLED, 700),
    DELAY_IF(WHEN_UNSCRAMBLED, 500),
    W(REG_HDCPEN, 0x00),
};

static const PS4_HDMI_OP Ps4HdmiSeqAudioB0[] = {
    W(0x70AA, 0x00),
    W(0x70AF, 0x07),
    W(0x70A9, 0x5A),
    M(0x70AF, 0x06, 0x06),
    M(0x70AF, 0x02, 0x0F),
    M(0x70B3, 0x02, 0x0F),
    M(0x70AE, 0x80, 0xE0),
    M(0x70AE, 0x01, 0x07),
    M(0x70AC, 0x01, 0x21),
    M(0x70AB, 0x80, 0x88),
    M(0x70A9, 0x01, 0x01),
};

static const PS4_HDMI_OP Ps4HdmiSeqAudioB1a[] = {
    W(0x70B0, 0x01),
    M(0x70B0, 0x00, 0xFF),
    M(0x70B1, 0x79, 0xFF),
    M(0x70B2, 0x00, 0xFF),
    M(0x70B3, 0x02, 0xFF),
    M(0x70B4, 0x0B, 0x0F),
    M(0x70B5, 0x00, 0xFF),
    M(0x70B6, 0x00, 0xFF),
    W(REG_B_UPDATE_STATUS, 0xFF),
    W(0x7011, 0xA2),
    SET(REG_B_UPDATE_STATUS, 0xA2),
};

static const PS4_HDMI_OP Ps4HdmiSeqAudioB1b[] = {
    M(0x7267, 0x00, 0xFF),
    W(REG_PKT_BUSY, 0x10),
    CLEAR(REG_PKT_BUSY, 0x10),
};

static const PS4_HDMI_OP Ps4HdmiSeqAudioB1c[] = {
    W(REG_B_UPDATE_STATUS, 0xFF),
    M(0x7203, 0x10, 0x10),
    W(0x70A8, 0xC0),
};

/* Reset the DDC engine, then fetch 256 bytes of segment 0 into the FIFO. */
static const PS4_HDMI_OP Ps4HdmiSeqEdidStart[] = {
    W(0x7A88, 0xFF),
    W(0x7A83, 0x88),
    SET(0x7A84, 0xA0),
    CLEAR(0x7A84, 0x01),
    W(0x7A9C, 0x0A),
    W(0x7A80, 0x00),
    W(0x7A81, 0x00),
    W(0x7A82, 0xFF),
    W(0x7A83, 0x82),
    SET(0x7A84, 0xA0),
    CLEAR(0x7A84, 0x01),
};

#undef W
#undef W_PARAM
#undef W_IF
#undef W_PARAM_IF
#undef M
#undef M_PARAM_IF
#undef DELAY
#undef DELAY_IF
#undef SET
#undef CLEAR
#undef CLEAR_IF

/* ---- ICC transport ------------------------------------------------------ */

/*
 * Send one ICC message. On success Queue->Out.Data holds *ReplyLength valid
 * bytes, at most ReplyCapacity.
 */
static NTSTATUS
Ps4HdmiTransact(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _In_ UCHAR Service,
    _In_reads_bytes_(DataLength) const UCHAR *Data,
    _In_ ULONG DataLength,
    _In_ ULONG ReplyCapacity,
    _Out_ PULONG ReplyLength)
{
    UNICODE_STRING DeviceName;
    PFILE_OBJECT FileObject;
    PDEVICE_OBJECT DeviceObject;
    IO_STATUS_BLOCK IoStatus;
    KEVENT Event;
    PIRP Irp;
    NTSTATUS Status;

    *ReplyLength = 0;

    RtlInitUnicodeString(&DeviceName, PS4ICC_KERNEL_DEVICE_NAME);
    Status = IoGetDeviceObjectPointer(&DeviceName,
                                      FILE_READ_DATA | FILE_WRITE_DATA,
                                      &FileObject,
                                      &DeviceObject);
    if (!NT_SUCCESS(Status))
    {
        if (!Ps4HdmiAbsentLogged)
        {
            Ps4HdmiAbsentLogged = TRUE;
            Ps4GpuLog(Ps4GpuLogBoot,
                      "HDMI: ICC device is not available (0x%08lx)\n",
                      Status);
        }
        return STATUS_DEVICE_NOT_READY;
    }

    RtlZeroMemory(&Queue->In, sizeof(Queue->In));
    RtlZeroMemory(&Queue->Out, sizeof(Queue->Out));
    Queue->In.Service = Service;
    Queue->In.Command = 0;
    Queue->In.DataLength = (USHORT)DataLength;
    RtlCopyMemory(Queue->In.Data, Data, DataLength);

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    RtlZeroMemory(&IoStatus, sizeof(IoStatus));
    Irp = IoBuildDeviceIoControlRequest(
        IOCTL_PS4ICC_TRANSACT,
        DeviceObject,
        &Queue->In,
        FIELD_OFFSET(PS4ICC_TRANSACT_IN, Data) + DataLength,
        &Queue->Out,
        FIELD_OFFSET(PS4ICC_TRANSACT_OUT, Data) + ReplyCapacity,
        TRUE,
        &Event,
        &IoStatus);
    if (Irp == NULL)
    {
        ObDereferenceObject(FileObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = IoCallDriver(DeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = IoStatus.Status;
    }
    ObDereferenceObject(FileObject);

    if (!NT_SUCCESS(Status))
        return Status;

    if (Queue->Out.ReplyLength > 0)
    {
        *ReplyLength = (ULONG)Queue->Out.ReplyLength;
        if (*ReplyLength > ReplyCapacity)
            *ReplyLength = ReplyCapacity;
    }
    return Status;
}

/* ---- I2C command queue -------------------------------------------------- */

static VOID
Ps4HdmiQueueReset(
    _Inout_ PS4_HDMI_QUEUE *Queue)
{
    Queue->BuildStatus = STATUS_SUCCESS;
    Queue->LastMajor = 0;
    Queue->LastMinor = 0;
    Queue->CommandOffset = 0;
    Queue->CommandCount = 0;
    Queue->Length = QUEUE_HEADER_SIZE;
    Queue->ReadLength = 0;
}

static PS4_HDMI_QUEUE *
Ps4HdmiQueueAllocate(VOID)
{
    PS4_HDMI_QUEUE *Queue;

    Queue = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Queue), PS4_HDMI_POOL_TAG);
    if (Queue != NULL)
    {
        Ps4HdmiQueueReset(Queue);
    }
    return Queue;
}

static VOID
Ps4HdmiQueueFree(
    _In_ PS4_HDMI_QUEUE *Queue)
{
    ExFreePoolWithTag(Queue, PS4_HDMI_POOL_TAG);
}

/* Append one item, extending the open command when it has the same type. */
static VOID
Ps4HdmiQueueItem(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _In_ UCHAR Major,
    _In_ UCHAR Minor,
    _In_reads_bytes_(ItemSize) const UCHAR *Item,
    _In_ ULONG ItemSize)
{
    PUCHAR Command;
    BOOLEAN Extend;
    ULONG Needed;

    if (!NT_SUCCESS(Queue->BuildStatus))
        return;

    Extend = Queue->CommandOffset != 0 &&
             Queue->LastMajor == Major &&
             Queue->LastMinor == Minor &&
             Queue->Request[Queue->CommandOffset + 1] + ItemSize <= COMMAND_MAX_SIZE;

    Needed = ItemSize + (Extend ? 0 : COMMAND_HEADER_SIZE);
    if (Queue->Length + Needed > sizeof(Queue->Request) ||
        (!Extend && Queue->CommandCount == QUEUE_MAX_COMMANDS))
    {
        Queue->BuildStatus = STATUS_BUFFER_OVERFLOW;
        return;
    }

    if (!Extend)
    {
        Queue->CommandOffset = Queue->Length;
        Queue->CommandCount++;
        Queue->LastMajor = Major;
        Queue->LastMinor = Minor;

        Command = &Queue->Request[Queue->CommandOffset];
        Command[0] = Major;
        Command[1] = COMMAND_HEADER_SIZE;
        Command[2] = Minor;
        Command[3] = 0;
        Queue->Length += COMMAND_HEADER_SIZE;
    }

    Command = &Queue->Request[Queue->CommandOffset];
    RtlCopyMemory(&Queue->Request[Queue->Length], Item, ItemSize);
    Queue->Length += ItemSize;
    Command[1] = (UCHAR)(Command[1] + ItemSize);
    Command[3]++;
}

/* Value: register value, read byte count or delay in ms, depending on Op. */
static VOID
Ps4HdmiQueueOp(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _In_ UCHAR Op,
    _In_ USHORT Address,
    _In_ USHORT Value,
    _In_ UCHAR Mask)
{
    UCHAR Item[ITEM_MAX_SIZE];

    Item[1] = (UCHAR)(Address >> 8);
    Item[2] = (UCHAR)Address;

    switch (Op)
    {
    case OpRead:
        Item[0] = (UCHAR)Value;
        Item[3] = 0;
        Ps4HdmiQueueItem(Queue, 1, 1, Item, 4);
        break;
    case OpWrite:
        Item[0] = 1;
        Item[3] = (UCHAR)Value;
        Ps4HdmiQueueItem(Queue, 2, 2, Item, 4);
        break;
    case OpMaskedWrite:
        Item[0] = 1;
        Item[3] = (UCHAR)Value;
        Item[4] = Mask;
        Ps4HdmiQueueItem(Queue, 2, 3, Item, 5);
        break;
    case OpDelay:
        Item[0] = 0;
        Item[1] = (UCHAR)Value;
        Item[2] = (UCHAR)(Value >> 8);
        Item[3] = 0;
        Ps4HdmiQueueItem(Queue, 3, 1, Item, 4);
        break;
    case OpWaitSet:
    case OpWaitClear:
        Item[0] = 0;
        Item[3] = Mask;
        Ps4HdmiQueueItem(Queue, 3, Op == OpWaitSet ? 2 : 3, Item, 4);
        break;
    default:
        Queue->BuildStatus = STATUS_INVALID_PARAMETER;
        break;
    }
}

/* Send the queue once and classify the answer. */
static NTSTATUS
Ps4HdmiQueueSend(
    _Inout_ PS4_HDMI_QUEUE *Queue)
{
    const UCHAR *Reply = Queue->Out.Data;
    ULONG ReplyLength;
    NTSTATUS Status;

    Status = Ps4HdmiTransact(Queue,
                             ICC_SERVICE_I2C,
                             Queue->Request,
                             Queue->Length,
                             PS4ICC_TRANSACT_MAX_DATA,
                             &ReplyLength);
    if (!NT_SUCCESS(Status))
        return Status;

    if (ReplyLength < REPLY_STATUS_SIZE)
        return STATUS_DEVICE_PROTOCOL_ERROR;

    if (Reply[0] != 0 || Reply[1] != 0)
    {
        Ps4GpuLog(Queue->Quiet ? Ps4GpuLogTrace : Ps4GpuLogError,
                  "HDMI: I2C queue status %02x %02x, info %02x %02x, count %u\n",
                  Reply[0], Reply[1], Reply[2], Reply[3], Reply[4]);
        return STATUS_IO_DEVICE_ERROR;
    }

    if (Queue->ReadLength != 0 &&
        ReplyLength < (ULONG)REPLY_DATA_OFFSET + Queue->ReadLength)
    {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4HdmiQueueExecute(
    _Inout_ PS4_HDMI_QUEUE *Queue)
{
    static const UCHAR InitArgument[1] = { ICC_INIT_I2C_ARGUMENT };
    ULONG ReplyLength;
    NTSTATUS Status;

    if (!NT_SUCCESS(Queue->BuildStatus))
        return Queue->BuildStatus;

    Queue->Request[0] = QUEUE_CODE;
    Queue->Request[1] = (UCHAR)Queue->Length;
    Queue->Request[2] = (UCHAR)(Queue->Length >> 8);
    Queue->Request[3] = (UCHAR)Queue->CommandCount;

    Status = Ps4HdmiQueueSend(Queue);
    if (Queue->Quiet)
        return Status;

    if (Status == STATUS_IO_DEVICE_ERROR &&
        !Ps4HdmiServiceReady &&
        (Queue->Out.Data[0] != 0 || Queue->Out.Data[1] != 0))
    {
        /* The I2C service may not have been started yet: do that once. */
        Ps4HdmiServiceReady = TRUE;
        (VOID)Ps4HdmiTransact(Queue,
                              ICC_SERVICE_INIT,
                              InitArgument,
                              sizeof(InitArgument),
                              ICC_INIT_REPLY_SIZE,
                              &ReplyLength);
        Status = Ps4HdmiQueueSend(Queue);
    }

    if (NT_SUCCESS(Status))
        Ps4HdmiServiceReady = TRUE;
    return Status;
}

/* Read Count consecutive bytes with a queue of its own. */
static NTSTATUS
Ps4HdmiRead(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _In_ USHORT Address,
    _Out_writes_bytes_(Count) PUCHAR Data,
    _In_ UCHAR Count)
{
    NTSTATUS Status;

    Ps4HdmiQueueReset(Queue);
    Ps4HdmiQueueOp(Queue, OpRead, Address, Count, 0);
    Queue->ReadLength = Count;
    Status = Ps4HdmiQueueExecute(Queue);
    if (NT_SUCCESS(Status))
        RtlCopyMemory(Data, &Queue->Out.Data[REPLY_DATA_OFFSET], Count);
    return Status;
}

/* Write one register with a queue of its own. */
static NTSTATUS
Ps4HdmiWrite(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _In_ USHORT Address,
    _In_ UCHAR Value)
{
    Ps4HdmiQueueReset(Queue);
    Ps4HdmiQueueOp(Queue, OpWrite, Address, Value, 0);
    return Ps4HdmiQueueExecute(Queue);
}

/* Run a sequence table as one queue. Context may be NULL for constant tables. */
static NTSTATUS
Ps4HdmiRunSequence(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _In_reads_(Count) const PS4_HDMI_OP *Sequence,
    _In_ ULONG Count,
    _In_opt_ const PS4_HDMI_SEQUENCE_CONTEXT *Context,
    _In_z_ PCSTR Name)
{
    ULONG Conditions = Context != NULL ? Context->Conditions : 0;
    USHORT Value;
    NTSTATUS Status;
    ULONG Index;

    Ps4HdmiQueueReset(Queue);
    for (Index = 0; Index < Count; Index++)
    {
        const PS4_HDMI_OP *Op = &Sequence[Index];

        if ((Op->When & Conditions) != Op->When)
            continue;

        Value = Op->Value;
        if (Context != NULL)
            Value |= Context->Parameters[Op->Parameter];
        Ps4HdmiQueueOp(Queue, Op->Op, Op->Address, Value, Op->Mask);
    }

    Status = Ps4HdmiQueueExecute(Queue);
    if (!NT_SUCCESS(Status) && !ICC_ABSENT(Status))
    {
        Ps4GpuLog(Ps4GpuLogError,
                  "HDMI: sequence %s failed (0x%08lx)\n",
                  Name, Status);
    }
    return Status;
}

#define RUN_SEQUENCE(Queue, Sequence, Context, Name) \
    Ps4HdmiRunSequence(Queue, Sequence, RTL_NUMBER_OF(Sequence), Context, Name)

/* ---- Console detection -------------------------------------------------- */

static ULONG
Ps4HdmiReadPciId(
    _In_ ULONG Device,
    _In_ ULONG Function)
{
    PCI_SLOT_NUMBER Slot;
    ULONG Id = 0;

    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = Device;
    Slot.u.bits.FunctionNumber = Function;
    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG,
                              &Id, 0, sizeof(Id)) != sizeof(Id))
    {
        return 0;
    }
    return Id;
}

static VOID
Ps4HdmiDetectConsole(VOID)
{
    ULONG GpuId = GPU_ID_REFRESH;
    ULONG Id;

    if (Ps4HdmiGpuId != 0)
        return;

    Id = Ps4HdmiReadPciId(1, 0);
    if ((Id & 0xFFFF) == 0x1002 &&
        (Id >> 16) >= GPU_ID_FAT && (Id >> 16) <= GPU_ID_LAST)
    {
        GpuId = Id >> 16;
    }
    else
    {
        /* GPU not visible: the southbridge tells the console generation. */
        switch (Ps4HdmiReadPciId(0x14, 4))
        {
        case 0x90A1104D:
            GpuId = GPU_ID_FAT;
            break;
        case 0x90CC104D:
            GpuId = GPU_ID_PLUS;
            break;
        case 0x90DB104D:
        default:
            GpuId = GPU_ID_REFRESH;
            break;
        }
    }

    Ps4HdmiChipA = GpuId == GPU_ID_FAT;
    Ps4HdmiGpuId = GpuId;
    Ps4GpuLog(Ps4GpuLogBoot, "HDMI: GPU %04lx, bridge %s\n",
              GpuId, Ps4HdmiChipA ? "MN86471A" : "MN864729");
}

/* ---- Modes -------------------------------------------------------------- */

static const PS4_HDMI_UHD_FORMAT Ps4HdmiUhdFormats[] = {
    {  95, 0x01, 0x64, FALSE },
    {  94, 0x02, 0x64, FALSE },
    {  93, 0x03, 0x64, FALSE },
    {  98, 0x04, 0x64, FALSE },
    {  97, 0x07, 0x60, TRUE },
    {  96, 0x08, 0x60, TRUE },
    { 102, 0x09, 0x60, TRUE },
    { 101, 0x0A, 0x60, TRUE },
};

static const PS4_HDMI_UHD_FORMAT *
Ps4HdmiFindUhdFormat(
    _In_ UCHAR Vic)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Ps4HdmiUhdFormats); Index++)
    {
        if (Ps4HdmiUhdFormats[Index].Vic == Vic)
            return &Ps4HdmiUhdFormats[Index];
    }
    return NULL;
}

static BOOLEAN
Ps4HdmiVicMatchesMode(UCHAR Vic, ULONG Width, ULONG Height, ULONG RefreshHz)
{
    return Vic != 0 && Vic == Ps4HdmiInferVic(Width, Height, RefreshHz);
}

static UCHAR Ps4HdmiInferVic(ULONG Width, ULONG Height, ULONG RefreshHz)
{
    if (Width == 1920 && Height == 1080)
    {
        switch (RefreshHz)
        {
        case 23:
        case 24:
            return 32;
        case 25:
            return 33;
        case 29:
        case 30:
            return 34;
        case 50:
            return 31;
        default:
            return 16;
        }
    }
    if (Width == 3840 && Height == 2160)
    {
        switch (RefreshHz)
        {
        case 23:
        case 24:
            return 93;
        case 25:
            return 94;
        case 29:
        case 30:
            return 95;
        case 50:
            return 96;
        default:
            return 97;
        }
    }
    if (Width == 1280 && Height == 720)
        return RefreshHz == 50 ? 19 : 4;
    if (Width == 720 && Height == 480)
        return 2;
    if (Width == 720 && Height == 576)
        return 17;
    if (Width == 640 && Height == 480)
        return 1;
    return 0;
}

static BOOLEAN Ps4HdmiIsModeAllowed(UCHAR Vic, ULONG PixelClockKhz)
{
    if (Ps4HdmiFindUhdFormat(Vic) != NULL)
    {
        return Ps4HdmiGpuId == GPU_ID_PRO &&
               PixelClockKhz <= MAX_UHD_PIXEL_CLOCK_KHZ;
    }

    if ((Vic >= 1 && Vic <= 6) ||
        (Vic >= 16 && Vic <= 21) ||
        (Vic >= 31 && Vic <= 34) ||
        (Vic >= 46 && Vic <= 49) ||
        Vic == 63 || Vic == 64)
    {
        return PixelClockKhz <= MAX_HD_PIXEL_CLOCK_KHZ;
    }
    return FALSE;
}

static VOID
Ps4HdmiRecordMode(
    _In_ const PS4_HDMI_MODE *Mode)
{
    Ps4HdmiMode = *Mode;
    Ps4HdmiModeValid = TRUE;
    Ps4HdmiEverConfigured = TRUE;
    Ps4HdmiMuted = FALSE;
}

/* TRUE when the bridge already sends Vic, unmuted, in HDMI mode. */
static BOOLEAN
Ps4HdmiLinkSendsVic(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _In_ UCHAR Vic)
{
    const PS4_HDMI_UHD_FORMAT *Uhd = Ps4HdmiFindUhdFormat(Vic);
    UCHAR Value;

    if (!NT_SUCCESS(Ps4HdmiRead(Queue, REG_TSYSCTRL, &Value, 1)) ||
        !(Value & TSYSCTRL_HDMI))
    {
        return FALSE;
    }
    if (!NT_SUCCESS(Ps4HdmiRead(Queue, REG_VMUTECNT, &Value, 1)) ||
        (Value & (VMUTE_CC | VMUTE_VIDEO)))
    {
        return FALSE;
    }

    if (Ps4HdmiChipA)
    {
        return NT_SUCCESS(Ps4HdmiRead(Queue, REG_A_VIC, &Value, 1)) &&
               Value == Vic;
    }

    if (!NT_SUCCESS(Ps4HdmiRead(Queue, REG_B_VIC, &Value, 1)))
        return FALSE;
    if (Uhd == NULL || Uhd->HighRate)
        return Value == Vic;

    /* The AVI InfoFrame carries no VIC for these formats. */
    return Value == 0 &&
           NT_SUCCESS(Ps4HdmiRead(Queue, REG_UHD_FORMAT, &Value, 1)) &&
           Value == Uhd->Format;
}

/* ---- Video and audio bring-up ------------------------------------------- */

static NTSTATUS
Ps4HdmiVideoA(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _In_ UCHAR Vic)
{
    PS4_HDMI_SEQUENCE_CONTEXT Context;
    UCHAR Dp[3];
    NTSTATUS Status;

    Status = Ps4HdmiRead(Queue, REG_A_DP_STATUS, Dp, sizeof(Dp));
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&Context, sizeof(Context));
    Context.Parameters[ParamVic] = Vic;
    /* Redistribute the DisplayPort lane status over the three registers. */
    Context.Parameters[ParamDp0] = (UCHAR)(((Dp[0] & 0x04) << 5) |
                                           ((Dp[0] & 0x03) << 5) |
                                           (Dp[0] & 0x1F));
    Context.Parameters[ParamDp1] = (UCHAR)(((Dp[1] & 0x04) << 5) |
                                           (Dp[1] & 0x7C) |
                                           ((Dp[0] >> 3) & 0x03));
    Context.Parameters[ParamDp2] = (UCHAR)(0x80 |
                                           ((Dp[1] >> 3) & 0x0C) |
                                           ((Dp[1] >> 3) & 0x03));

    return RUN_SEQUENCE(Queue, Ps4HdmiSeqVideoA, &Context, "video A");
}

static NTSTATUS
Ps4HdmiVideoB(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _In_ UCHAR Vic,
    _In_ ULONG PixelClockKhz)
{
    const PS4_HDMI_UHD_FORMAT *Uhd = Ps4HdmiFindUhdFormat(Vic);
    BOOLEAN Scrambled = PixelClockKhz > SCRAMBLE_PIXEL_CLOCK_KHZ;
    PS4_HDMI_SEQUENCE_CONTEXT Context;
    LARGE_INTEGER Delay;
    NTSTATUS Status;
    ULONG Attempt;

    RtlZeroMemory(&Context, sizeof(Context));
    Context.Parameters[ParamVic] = Vic;
    if (Ps4HdmiGpuId == GPU_ID_PLUS)
        Context.Parameters[ParamPlusQuirk] = 0x03;

    if (Uhd != NULL)
    {
        Context.Conditions |= WHEN_UHD;
        Context.Parameters[ParamUhdFormat] = Uhd->Format;
        Context.Parameters[ParamInfoFrames] = Uhd->InfoFrames;
        if (Uhd->HighRate)
        {
            Context.Conditions |= WHEN_HIGH_RATE;
            Scrambled = TRUE;
        }
    }
    else
    {
        Context.Conditions |= WHEN_HD;
        Context.Parameters[ParamAviVic] = Vic;
    }
    Context.Conditions |= Scrambled ? WHEN_SCRAMBLED : WHEN_UNSCRAMBLED;

    for (Attempt = 1; ; Attempt++)
    {
        Status = RUN_SEQUENCE(Queue, Ps4HdmiSeqVideoB, &Context, "video B");
        if (NT_SUCCESS(Status) || ICC_ABSENT(Status) || Attempt == VIDEO_ATTEMPTS_B)
            return Status;

        Delay.QuadPart = -10000LL * VIDEO_RETRY_DELAY_MS;
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }
}

/* Every sequence is sent; the first failure is reported. */
static NTSTATUS
Ps4HdmiAudio(
    _Inout_ PS4_HDMI_QUEUE *Queue)
{
    NTSTATUS Result;
    NTSTATUS Status;
    UCHAR Value;

    if (Ps4HdmiChipA)
    {
        Result = RUN_SEQUENCE(Queue, Ps4HdmiSeqAudioA0, NULL, "audio A0");
        Status = RUN_SEQUENCE(Queue, Ps4HdmiSeqAudioA1, NULL, "audio A1");
        return NT_SUCCESS(Result) ? Status : Result;
    }

    Result = RUN_SEQUENCE(Queue, Ps4HdmiSeqAudioB0, NULL, "audio B0");

    Status = RUN_SEQUENCE(Queue, Ps4HdmiSeqAudioB1a, NULL, "audio B1a");
    if (!NT_SUCCESS(Status))
    {
        if (NT_SUCCESS(Ps4HdmiRead(Queue, REG_B_UPDATE_STATUS, &Value, 1)))
            Ps4GpuLog(Ps4GpuLogError, "HDMI: update status %02x\n", Value);
        if (NT_SUCCESS(Result))
            Result = Status;
    }

    Status = RUN_SEQUENCE(Queue, Ps4HdmiSeqAudioB1b, NULL, "audio B1b");
    if (!NT_SUCCESS(Status))
    {
        if (NT_SUCCESS(Ps4HdmiRead(Queue, REG_PKT_BUSY, &Value, 1)))
            Ps4GpuLog(Ps4GpuLogError, "HDMI: packet status %02x\n", Value);
        if (NT_SUCCESS(Result))
            Result = Status;
    }

    Status = RUN_SEQUENCE(Queue, Ps4HdmiSeqAudioB1c, NULL, "audio B1c");
    return NT_SUCCESS(Result) ? Status : Result;
}

/* ---- EDID --------------------------------------------------------------- */

static NTSTATUS
Ps4HdmiReadEdidBlock(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _In_ USHORT FirstAddress,
    _Out_writes_bytes_(EDID_BLOCK_SIZE) PUCHAR Block)
{
    USHORT Address = FirstAddress;
    NTSTATUS Status;
    ULONG Offset;

    for (Offset = 0; Offset < EDID_BLOCK_SIZE; Offset += EDID_READ_SIZE)
    {
        Status = Ps4HdmiRead(Queue, Address, &Block[Offset], EDID_READ_SIZE);
        if (!NT_SUCCESS(Status))
            return Status;
        Address = REG_EDID_FIFO_NEXT;
    }
    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4HdmiEdidChecksumValid(
    _In_reads_bytes_(EDID_BLOCK_SIZE) const UCHAR *Block)
{
    UCHAR Sum = 0;
    ULONG Index;

    for (Index = 0; Index < EDID_BLOCK_SIZE; Index++)
        Sum = (UCHAR)(Sum + Block[Index]);
    return Sum == 0;
}

static BOOLEAN
Ps4HdmiEdidHeaderValid(
    _In_reads_bytes_(EDID_BLOCK_SIZE) const UCHAR *Block)
{
    ULONG Index;

    for (Index = 1; Index < 7; Index++)
    {
        if (Block[Index] != 0xFF)
            return FALSE;
    }
    return Block[0] == 0 && Block[7] == 0;
}

/* Use one 18-byte descriptor as preferred timing if it is a usable one. */
static BOOLEAN
Ps4HdmiParseDetailedTiming(
    _Inout_ PPS4_HDMI_STATE State,
    _In_reads_bytes_(EDID_DESCRIPTOR_SIZE) const UCHAR *Timing)
{
    ULONG Clock10Khz = Timing[0] | ((ULONG)Timing[1] << 8);
    ULONG Width = Timing[2] | ((ULONG)(Timing[4] & 0xF0) << 4);
    ULONG HTotal = Width + (Timing[3] | ((ULONG)(Timing[4] & 0x0F) << 8));
    ULONG Height = Timing[5] | ((ULONG)(Timing[7] & 0xF0) << 4);
    ULONG VTotal = Height + (Timing[6] | ((ULONG)(Timing[7] & 0x0F) << 8));
    ULONG Total = HTotal * VTotal;      /* below 2^26 */
    ULONG RefreshHz;

    if (Clock10Khz == 0 || Width < 320 || Height < 200 || Total == 0)
        return FALSE;

    RefreshHz = (Clock10Khz * 10000 + Total / 2) / Total;
    if (RefreshHz == 0 || RefreshHz > 240)
        RefreshHz = 60;

    State->PreferredWidth = Width;
    State->PreferredHeight = (Timing[17] & 0x80) ? Height * 2 : Height;
    State->PreferredRefreshHz = RefreshHz;
    State->PreferredPixelClockKhz = Clock10Khz * 10;
    return TRUE;
}

static VOID
Ps4HdmiFindPreferredTiming(
    _Inout_ PPS4_HDMI_STATE State)
{
    ULONG Index;

    State->PreferredWidth = 0;
    State->PreferredHeight = 0;
    State->PreferredRefreshHz = 0;
    State->PreferredPixelClockKhz = 0;

    for (Index = 0; Index < EDID_DESCRIPTOR_COUNT; Index++)
    {
        if (Ps4HdmiParseDetailedTiming(
                State,
                &State->Edid[EDID_FIRST_DESCRIPTOR + Index * EDID_DESCRIPTOR_SIZE]))
        {
            return;
        }
    }
}

/*
 * The firmware left a working picture: starting an EDID transfer now would
 * break its HDCP state, so only a stale mute is removed.
 */
static NTSTATUS
Ps4HdmiKeepLiveLink(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _Inout_ PPS4_HDMI_STATE State,
    _In_ UCHAR Mute)
{
    NTSTATUS Status;

    if (Mute & VMUTE_CC)
    {
        Status = Ps4HdmiWrite(Queue, REG_VMUTECNT, VMUTE_OFF);
        if (!NT_SUCCESS(Status))
            return Status;
        Status = Ps4HdmiRead(Queue, REG_VMUTECNT, &Mute, 1);
        if (!NT_SUCCESS(Status))
            return Status;
        if (Mute & (VMUTE_CC | VMUTE_VIDEO))
        {
            Ps4GpuLog(Ps4GpuLogError, "HDMI: mute %02x does not clear\n", Mute);
            return STATUS_DEVICE_NOT_READY;
        }
    }

    State->EdidValid = FALSE;
    State->EdidLength = 0;
    State->LiveLinkPreserved = TRUE;
    Ps4GpuLog(Ps4GpuLogBoot, "HDMI: firmware link preserved, EDID not read\n");
    return STATUS_SUCCESS;
}

static NTSTATUS
Ps4HdmiProbe(
    _Inout_ PS4_HDMI_QUEUE *Queue,
    _Inout_ PPS4_HDMI_STATE State)
{
    UCHAR Block[EDID_BLOCK_SIZE];
    UCHAR System;
    UCHAR Mute;
    NTSTATUS Status;

    Status = Ps4HdmiRead(Queue, REG_TSYSCTRL, &System, 1);
    if (!NT_SUCCESS(Status))
        return Status;
    State->BridgeReady = TRUE;

    if (NT_SUCCESS(Ps4HdmiRead(Queue, REG_VMUTECNT, &Mute, 1)) &&
        (System & TSYSCTRL_HDMI) &&
        !(Mute & VMUTE_LINK_MODE))
    {
        return Ps4HdmiKeepLiveLink(Queue, State, Mute);
    }

    Status = RUN_SEQUENCE(Queue, Ps4HdmiSeqEdidStart, NULL, "EDID start");
    if (!NT_SUCCESS(Status))
        return Status;

    Status = Ps4HdmiReadEdidBlock(Queue, REG_EDID_FIFO_FIRST, Block);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Ps4HdmiEdidHeaderValid(Block) || !Ps4HdmiEdidChecksumValid(Block))
    {
        State->EdidValid = FALSE;
        State->EdidLength = 0;
        Ps4GpuLog(Ps4GpuLogError, "HDMI: EDID block 0 is invalid\n");
        return STATUS_DATA_ERROR;
    }

    RtlZeroMemory(State->Edid, sizeof(State->Edid));
    RtlCopyMemory(State->Edid, Block, EDID_BLOCK_SIZE);
    State->EdidLength = EDID_BLOCK_SIZE;

    if (State->Edid[EDID_EXTENSION_COUNT] != 0 &&
        NT_SUCCESS(Ps4HdmiReadEdidBlock(Queue, REG_EDID_FIFO_NEXT, Block)) &&
        Ps4HdmiEdidChecksumValid(Block))
    {
        RtlCopyMemory(&State->Edid[EDID_BLOCK_SIZE], Block, EDID_BLOCK_SIZE);
        State->EdidLength = 2 * EDID_BLOCK_SIZE;
    }

    (VOID)Ps4HdmiWrite(Queue, REG_HDCPEN, 0x00);

    Ps4HdmiFindPreferredTiming(State);
    State->EdidValid = TRUE;
    Ps4GpuLog(Ps4GpuLogBoot,
              "HDMI: EDID %lu bytes, preferred %lux%lu@%lu, %lu kHz\n",
              State->EdidLength,
              State->PreferredWidth,
              State->PreferredHeight,
              State->PreferredRefreshHz,
              State->PreferredPixelClockKhz);
    return STATUS_SUCCESS;
}

/* ---- Public functions --------------------------------------------------- */

/* Checks shared by the entry points: required pointer first, then the IRQL. */
static NTSTATUS
Ps4HdmiCheckCall(
    _In_opt_ const VOID *RequiredPointer)
{
    if (RequiredPointer == NULL)
        return STATUS_INVALID_PARAMETER;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return STATUS_INVALID_LEVEL;
    return STATUS_SUCCESS;
}

VOID
Ps4HdmiInit(
    _Out_ PPS4_HDMI_STATE State)
{
    if (State == NULL)
        return;

    RtlZeroMemory(State, sizeof(*State));
    Ps4HdmiAbsentLogged = FALSE;
}

NTSTATUS
Ps4HdmiQueryConnection(
    _Out_ PBOOLEAN Connected)
{
    PS4_HDMI_QUEUE *Queue;
    UCHAR Value;
    NTSTATUS Status;

    Status = Ps4HdmiCheckCall(Connected);
    if (!NT_SUCCESS(Status))
        return Status;

    Queue = Ps4HdmiQueueAllocate();
    if (Queue == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Queue->Quiet = TRUE;
    Status = Ps4HdmiRead(Queue, REG_HOTPLUG, &Value, 1);
    if (NT_SUCCESS(Status))
        *Connected = (Value & HOTPLUG_LEVEL) != 0;

    Ps4HdmiQueueFree(Queue);
    return Status;
}

NTSTATUS
Ps4HdmiProbeAndReadEdid(
    _Inout_ PPS4_HDMI_STATE State)
{
    PS4_HDMI_QUEUE *Queue;
    NTSTATUS Status;

    if (State != NULL && State->LiveLinkPreserved)
        return STATUS_SUCCESS;

    Status = Ps4HdmiCheckCall(State);
    if (!NT_SUCCESS(Status))
        return Status;

    Queue = Ps4HdmiQueueAllocate();
    if (Queue == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Ps4HdmiDetectConsole();
    Status = Ps4HdmiProbe(Queue, State);

    Ps4HdmiQueueFree(Queue);
    return Status;
}

NTSTATUS
Ps4HdmiGetEdid(
    _Inout_ PPS4_HDMI_STATE State,
    _Out_writes_bytes_(BufferSize) PVOID Buffer,
    _In_ ULONG BufferSize,
    _Out_ PULONG BytesCopied)
{
    ULONG Length;

    if (BytesCopied == NULL)
        return STATUS_INVALID_PARAMETER;
    *BytesCopied = 0;
    if (State == NULL || (Buffer == NULL && BufferSize > 0))
        return STATUS_INVALID_PARAMETER;

    if (!State->EdidValid && !State->LiveLinkPreserved)
        (VOID)Ps4HdmiProbeAndReadEdid(State);
    if (!State->EdidValid)
        return STATUS_DEVICE_NOT_READY;

    Length = State->EdidLength < BufferSize ? State->EdidLength : BufferSize;
    if (Length != 0)
        RtlCopyMemory(Buffer, State->Edid, Length);
    *BytesCopied = Length;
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
    PS4_HDMI_QUEUE *Queue;
    PS4_HDMI_MODE Mode;
    UCHAR EffectiveVic;
    UCHAR Value;
    NTSTATUS Status;

    Status = Ps4HdmiCheckCall(State);
    if (!NT_SUCCESS(Status))
        return Status;

    Ps4HdmiDetectConsole();

    EffectiveVic = Vic;
    if (Vic == 0)
        EffectiveVic = Ps4HdmiInferVic(Width, Height, RefreshHz);
    else if (!Ps4HdmiVicMatchesMode(Vic, Width, Height, RefreshHz))
        return STATUS_INVALID_PARAMETER;

    if (EffectiveVic == 0 || !Ps4HdmiIsModeAllowed(EffectiveVic, PixelClockKhz))
        return STATUS_NOT_SUPPORTED;

    if (Ps4HdmiModeValid &&
        Ps4HdmiMode.Width == Width &&
        Ps4HdmiMode.Height == Height &&
        Ps4HdmiMode.RefreshHz == RefreshHz &&
        Ps4HdmiMode.Vic == EffectiveVic &&
        (PixelClockKhz == 0 || Ps4HdmiMode.PixelClockKhz == PixelClockKhz))
    {
        return Ps4HdmiMuted ? Ps4HdmiSetAvMute(State, FALSE) : STATUS_SUCCESS;
    }

    Mode.Width = Width;
    Mode.Height = Height;
    Mode.RefreshHz = RefreshHz;
    Mode.PixelClockKhz = PixelClockKhz;
    Mode.Vic = EffectiveVic;

    Queue = Ps4HdmiQueueAllocate();
    if (Queue == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = Ps4HdmiRead(Queue, REG_TSYSCTRL, &Value, 1);
    if (!NT_SUCCESS(Status))
        goto Exit;
    State->BridgeReady = TRUE;

    if (!Ps4HdmiEverConfigured && Ps4HdmiLinkSendsVic(Queue, EffectiveVic))
    {
        Ps4HdmiRecordMode(&Mode);
        Ps4GpuLog(Ps4GpuLogBoot, "HDMI: firmware mode kept, VIC %u\n", EffectiveVic);
        goto Exit;
    }

    State->AudioConfigured = FALSE;
    Status = RUN_SEQUENCE(Queue, Ps4HdmiSeqPrepare, NULL, "prepare");
    if (!NT_SUCCESS(Status))
        goto Exit;

    /* From here on the bridge no longer sends the previous mode. */
    Ps4HdmiModeValid = FALSE;

    if (Ps4HdmiChipA)
        Status = Ps4HdmiVideoA(Queue, EffectiveVic);
    else
        Status = Ps4HdmiVideoB(Queue, EffectiveVic, PixelClockKhz);
    if (!NT_SUCCESS(Status))
        goto Exit;

    State->AudioConfigured = NT_SUCCESS(Ps4HdmiAudio(Queue));
    Ps4HdmiRecordMode(&Mode);
    Ps4GpuLog(Ps4GpuLogBoot,
              "HDMI: %lux%lu@%lu configured, VIC %u, %lu kHz, audio %s\n",
              Width, Height, RefreshHz, EffectiveVic, PixelClockKhz,
              State->AudioConfigured ? "on" : "off");

Exit:
    Ps4HdmiQueueFree(Queue);
    /* Without the ICC there is no bridge to program; that is not an error. */
    return ICC_ABSENT(Status) ? STATUS_SUCCESS : Status;
}

NTSTATUS
Ps4HdmiSetAvMute(
    _Inout_ PPS4_HDMI_STATE State,
    _In_ BOOLEAN Mute)
{
    PS4_HDMI_QUEUE *Queue;
    NTSTATUS Status;

    Status = Ps4HdmiCheckCall(State);
    if (!NT_SUCCESS(Status))
        return Status;

    Queue = Ps4HdmiQueueAllocate();
    if (Queue == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = Ps4HdmiWrite(Queue, REG_VMUTECNT, Mute ? VMUTE_ON : VMUTE_OFF);
    if (NT_SUCCESS(Status))
    {
        State->BridgeReady = TRUE;
        Ps4HdmiMuted = Mute != FALSE;
    }
    else if (ICC_ABSENT(Status))
    {
        Status = STATUS_SUCCESS;
    }

    Ps4HdmiQueueFree(Queue);
    return Status;
}

NTSTATUS
Ps4HdmiConfigureAudio(
    _Inout_ PPS4_HDMI_STATE State)
{
    PS4_HDMI_QUEUE *Queue;
    UCHAR Value;
    NTSTATUS Status;

    Status = Ps4HdmiCheckCall(State);
    if (!NT_SUCCESS(Status))
        return Status;

    Queue = Ps4HdmiQueueAllocate();
    if (Queue == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    State->AudioConfigured = FALSE;
    Ps4HdmiDetectConsole();

    Status = Ps4HdmiRead(Queue, REG_TSYSCTRL, &Value, 1);
    if (NT_SUCCESS(Status))
    {
        State->BridgeReady = TRUE;
        if (Value & TSYSCTRL_HDMI)
            Status = Ps4HdmiAudio(Queue);
        else
            Status = STATUS_DEVICE_NOT_READY;
    }
    if (NT_SUCCESS(Status))
        State->AudioConfigured = TRUE;

    Ps4HdmiQueueFree(Queue);
    return Status;
}
