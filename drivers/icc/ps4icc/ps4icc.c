/*
 * PROJECT:     LiberNT PlayStation 4 ICC / Hardware Monitor Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     PS4 EMC ICC mailbox, CPU/GPU/EMC temperatures, safe fan PID
 *              threshold control, front-panel LED control, and thermal zone
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include <ntddk.h>
#include <initguid.h>
#include <poclass.h>
#include <libernt/drivers/ps4icc.h>
#include <ps4/ps4icc_kif.h>

#define NDEBUG
#include <debug.h>

/* Sony Southbridge PCI IDs */
#define PS4_VENDOR_SONY          0x104D
#define PS4_DEV_BAIKAL_PCIE      0x90DB
#define PS4_DEV_BELIZE_PCIE      0x90CC
#define PS4_DEV_AEOLIA_PCIE      0x90A1

/* AMD CPU Northbridge & Liverpool GPU PCI IDs */
#define PS4_VENDOR_AMD           0x1022
#define PS4_VENDOR_ATI           0x1002
#define PS4_AMD_F3_TEMP_REG      0xA4

/* GPU BAR5 SMC indirect pair 1 (regs 0x82 / 0x83) avoids colliding with ps4gpu.sys on pair 0 (0x200 / 0x204) */
#define PS4_GPU_SMC_IND_INDEX    0x208UL
#define PS4_GPU_SMC_IND_DATA     0x20CUL
#define PS4_GPU_IX_APU_TEMP      0xC0300E0CUL /* CIK APU thermal register */
#define PS4_GPU_IX_MULT_THERM    0xC0300014UL /* CG_MULT_THERMAL_STATUS */

/* ICC mailbox register & SPM layout */
#define PS4_ICC_REG_DOORBELL     0x804UL
#define PS4_ICC_REG_STATUS       0x814UL
#define PS4_ICC_BIT_SEND         0x01UL
#define PS4_ICC_BIT_ACK          0x02UL

#define PS4_ICC_SPM_OFFSET       0x2C000ULL
#define PS4_ICC_SPM_REQUEST      0x000UL
#define PS4_ICC_SPM_REPLY        0x800UL
#define PS4_ICC_BUF_FULL         0x7F0UL
#define PS4_ICC_BUF_EMPTY        0x7F4UL

#define PS4_ICC_MAGIC            0x42
#define PS4_ICC_HDR_SIZE         12UL
#define PS4_ICC_MIN_SIZE         0x20UL
#define PS4_ICC_MAX_SIZE         0x7F0UL
#define PS4_ICC_FLAG_REPLY       0x4000
#define PS4_ICC_FLAG_EVENT       0x8000

/* ICC service / command IDs */
#define PS4_ICC_SVC_INIT         0x01
#define PS4_ICC_CMD_INIT_SVC     0x0000
#define PS4_ICC_SVC_SYS          0x02
#define PS4_ICC_CMD_FW_VERSION   0x0006
#define PS4_ICC_SVC_LED          0x09
#define PS4_ICC_CMD_LED_SET      0x0020
#define PS4_ICC_SVC_THERMAL      0x0A
#define PS4_ICC_CMD_FAN_SET_CFG  0x0006
#define PS4_ICC_CMD_FAN_GET_CFG  0x0007
#define PS4_ICC_CMD_FAN_STATUS   0x0008
#define PS4_ICC_SVC_SENSOR       0x0B
#define PS4_ICC_CMD_APU_TEMP     0x0001

#define PS4_FAN_CFG_SIZE         0x34UL /* 52-byte EMC PID config block */
#define PS4_FAN_CFG_THRESH_OFF   5UL

#define PS4_KELVIN_TENTHS(MilliC) ((ULONG)(((MilliC) + 273150) / 100))
#define PS4_THERM_PASSIVE_MC     85000
#define PS4_THERM_CRITICAL_MC    95000
#define PS4_THERM_SAMPLING_10THS 10UL

typedef struct _PS4ICC_EXTENSION
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT PhysicalDevice;
    PDEVICE_OBJECT LowerDevice;
    IO_REMOVE_LOCK RemoveLock;

    KMUTEX Lock;
    BOOLEAN Started;
    BOOLEAN ShuttingDown;
    BOOLEAN SymlinkCreated;
    BOOLEAN ShutdownRegistered;

    UNICODE_STRING ThermalInterface;
    ULONG ThermalStamp;
    LONG LastThermalMilliC;

    /* ICC mailbox mappings */
    PUCHAR IccRegs;
    PUCHAR Spm;
    ULONGLONG IccRegsPhys;
    ULONGLONG SpmPhys;
    USHORT SouthbridgeDeviceId;
    USHORT Cookie;
    BOOLEAN IccReady;
    UCHAR FwVersionLength;
    UCHAR FwVersion[16];

    /* Fan safety tracking */
    BOOLEAN FanSupported;
    BOOLEAN FanModified;
    UCHAR FactoryFanThresholdC;

    /* CPU thermal sensor PCI address */
    BOOLEAN CpuSensorFound;
    ULONG CpuSensorBus;
    ULONG CpuSensorSlot;
    USHORT CpuSensorDeviceId;

    /* GPU thermal sensor BAR5 mapping */
    PUCHAR GpuRegs;
    ULONGLONG GpuBar5Phys;
    USHORT GpuDeviceId;

    /* Safe software-timed LED blinking (sends only verified 35-byte packets) */
    KTIMER BlinkTimer;
    KDPC BlinkDpc;
    PIO_WORKITEM BlinkWorkItem;
    KEVENT BlinkIdleEvent;
    LONG BlinkRunning;
    BOOLEAN BlinkActive;
    BOOLEAN BlinkPhaseOn;
    ULONG BlinkOnMode;

    /* Scratch buffers for ICC transactions (guarded by Lock) */
    ULONG TxWords[PS4_ICC_MAX_SIZE / sizeof(ULONG)];
    UCHAR TransactInData[PS4ICC_TRANSACT_MAX_DATA];
} PS4ICC_EXTENSION, *PPS4ICC_EXTENSION;

DRIVER_INITIALIZE DriverEntry;

static ULONG
Ps4PciMakeSlot(
    _In_ ULONG Device,
    _In_ ULONG Function)
{
    PCI_SLOT_NUMBER Slot;

    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = Device;
    Slot.u.bits.FunctionNumber = Function;
    return Slot.u.AsULONG;
}

static ULONG
Ps4PciRead32(
    _In_ ULONG Bus,
    _In_ ULONG Slot,
    _In_ ULONG Offset)
{
    ULONG Value = MAXULONG;

    if (HalGetBusDataByOffset(PCIConfiguration, Bus, Slot, &Value, Offset, sizeof(Value)) != sizeof(Value))
        return MAXULONG;
    return Value;
}

static VOID
Ps4PciEnableMemSpace(
    _In_ ULONG Bus,
    _In_ ULONG Slot)
{
    USHORT Command = 0;

    if (HalGetBusDataByOffset(PCIConfiguration, Bus, Slot, &Command, 4, sizeof(Command)) != sizeof(Command))
        return;
    if (!(Command & PCI_ENABLE_MEMORY_SPACE))
    {
        Command |= PCI_ENABLE_MEMORY_SPACE;
        HalSetBusDataByOffset(PCIConfiguration, Bus, Slot, &Command, 4, sizeof(Command));
    }
}

static ULONGLONG
Ps4PciReadMemBar(
    _In_ ULONG Bus,
    _In_ ULONG Slot,
    _In_ ULONG BarIndex)
{
    ULONG Low, High;
    ULONGLONG Address;

    Low = Ps4PciRead32(Bus, Slot, 0x10 + BarIndex * 4);
    if (Low == MAXULONG || (Low & 1) != 0)
        return 0;

    Address = (ULONGLONG)(Low & ~0xFUL);
    if (((Low >> 1) & 3) == 2 && BarIndex < 5)
    {
        High = Ps4PciRead32(Bus, Slot, 0x14 + BarIndex * 4);
        if (High == MAXULONG)
            return 0;
        Address |= ((ULONGLONG)High) << 32;
    }
    return Address;
}

static ULONG
Ps4IccReadReg(
    _In_ PPS4ICC_EXTENSION Ext,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Ext->IccRegs + Offset));
}

static VOID
Ps4IccWriteReg(
    _In_ PPS4ICC_EXTENSION Ext,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Ext->IccRegs + Offset), Value);
}

static ULONG
Ps4IccReadSpm(
    _In_ PPS4ICC_EXTENSION Ext,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Ext->Spm + Offset));
}

static VOID
Ps4IccWriteSpm(
    _In_ PPS4ICC_EXTENSION Ext,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Ext->Spm + Offset), Value);
}

static VOID
Ps4IccReleaseReply(
    _In_ PPS4ICC_EXTENSION Ext)
{
    Ps4IccWriteReg(Ext, PS4_ICC_REG_STATUS, PS4_ICC_BIT_SEND | PS4_ICC_BIT_ACK);
    Ps4IccWriteSpm(Ext, PS4_ICC_SPM_REPLY + PS4_ICC_BUF_FULL, 0);
    Ps4IccWriteSpm(Ext, PS4_ICC_SPM_REPLY + PS4_ICC_BUF_EMPTY, 1);
    Ps4IccWriteReg(Ext, PS4_ICC_REG_DOORBELL, PS4_ICC_BIT_ACK);
}

static VOID
Ps4IccWaitStep(
    _In_ ULONGLONG StartTime100ns)
{
    if ((KeQueryInterruptTime() - StartTime100ns) < 2500ULL)
    {
        KeStallExecutionProcessor(50);
    }
    else
    {
        LARGE_INTEGER OneMs;

        OneMs.QuadPart = -10000LL;
        KeDelayExecutionThread(KernelMode, FALSE, &OneMs);
    }
}

/*
 * Sends one polled ICC command while Ext->Lock is held.
 * Always drains and acknowledges replies/events so the mailbox stays idle.
 * Returns reply payload byte count (>= 0) or -1 on error/timeout.
 */
static LONG
Ps4IccCommandLockedEx(
    _In_ PPS4ICC_EXTENSION Ext,
    _In_ UCHAR Major,
    _In_ USHORT Minor,
    _In_reads_bytes_opt_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _Out_writes_bytes_opt_(ReplyLength) PUCHAR Reply,
    _In_ ULONG ReplyLength,
    _In_ ULONG TimeoutMs,
    _In_ BOOLEAN AllowDuringShutdown)
{
    PULONG TxWords = Ext->TxWords;
    ULONG RxHdr[3];
    PUCHAR TxBytes = (PUCHAR)TxWords;
    ULONG PacketSize, Index, ReplySize, PayloadLen;
    ULONGLONG StartTime, Deadline;
    USHORT Cookie, Sum = 0, ReplyMinor, ReplyCookie, ReplySum, ReplyExpectedSum;
    ULONG StatusBits;

    if ((!AllowDuringShutdown && Ext->ShuttingDown) || !Ext->IccRegs || !Ext->Spm)
        return -1;
    if (Length > PS4_ICC_MAX_SIZE - PS4_ICC_HDR_SIZE)
        return -1;

    /* Clear any stale status or unconsumed reply/event */
    StatusBits = Ps4IccReadReg(Ext, PS4_ICC_REG_STATUS);
    if (StatusBits & (PS4_ICC_BIT_SEND | PS4_ICC_BIT_ACK))
        Ps4IccWriteReg(Ext, PS4_ICC_REG_STATUS, StatusBits & (PS4_ICC_BIT_SEND | PS4_ICC_BIT_ACK));
    if (Ps4IccReadSpm(Ext, PS4_ICC_SPM_REPLY + PS4_ICC_BUF_FULL) == 1)
        Ps4IccReleaseReply(Ext);

    /* Wait for EMC to mark request buffer empty */
    StartTime = KeQueryInterruptTime();
    Deadline = StartTime + 2000000ULL; /* 200 ms */
    while (Ps4IccReadSpm(Ext, PS4_ICC_SPM_REQUEST + PS4_ICC_BUF_EMPTY) != 1 ||
           Ps4IccReadSpm(Ext, PS4_ICC_SPM_REQUEST + PS4_ICC_BUF_FULL) != 0)
    {
        if (KeQueryInterruptTime() >= Deadline)
            return -1;
        Ps4IccWaitStep(StartTime);
    }

    PacketSize = PS4_ICC_HDR_SIZE + Length;
    if (PacketSize < PS4_ICC_MIN_SIZE)
        PacketSize = PS4_ICC_MIN_SIZE;

    Cookie = ++Ext->Cookie;
    /* Pad the 32-bit mailbox writes, not the ICC length in the header. */
    RtlZeroMemory(TxWords, (PacketSize + 3UL) & ~3UL);
    TxBytes[0] = PS4_ICC_MAGIC;
    TxBytes[1] = Major;
    TxBytes[2] = (UCHAR)Minor;
    TxBytes[3] = (UCHAR)(Minor >> 8);
    TxBytes[6] = (UCHAR)Cookie;
    TxBytes[7] = (UCHAR)(Cookie >> 8);
    TxBytes[8] = (UCHAR)PacketSize;
    TxBytes[9] = (UCHAR)(PacketSize >> 8);
    if (Data && Length)
        RtlCopyMemory(TxBytes + PS4_ICC_HDR_SIZE, Data, Length);
    for (Index = 0; Index < PS4_ICC_HDR_SIZE + Length; Index++)
        Sum = (USHORT)(Sum + TxBytes[Index]);
    TxBytes[10] = (UCHAR)Sum;
    TxBytes[11] = (UCHAR)(Sum >> 8);

    Ps4IccWriteSpm(Ext, PS4_ICC_SPM_REQUEST + PS4_ICC_BUF_EMPTY, 0);
    for (Index = 0; Index < PacketSize; Index += 4)
        Ps4IccWriteSpm(Ext, PS4_ICC_SPM_REQUEST + Index, TxWords[Index / 4]);
    Ps4IccWriteSpm(Ext, PS4_ICC_SPM_REQUEST + PS4_ICC_BUF_FULL, 1);
    Ps4IccWriteReg(Ext, PS4_ICC_REG_STATUS, PS4_ICC_BIT_SEND | PS4_ICC_BIT_ACK);
    Ps4IccWriteReg(Ext, PS4_ICC_REG_DOORBELL, PS4_ICC_BIT_SEND);

    StartTime = KeQueryInterruptTime();
    Deadline = StartTime + (ULONGLONG)TimeoutMs * 10000ULL;
    for (;;)
    {
        if (Ps4IccReadSpm(Ext, PS4_ICC_SPM_REPLY + PS4_ICC_BUF_FULL) != 1)
        {
            if (KeQueryInterruptTime() >= Deadline)
                break;
            Ps4IccWaitStep(StartTime);
            continue;
        }

        RxHdr[0] = Ps4IccReadSpm(Ext, PS4_ICC_SPM_REPLY + 0);
        RxHdr[1] = Ps4IccReadSpm(Ext, PS4_ICC_SPM_REPLY + 4);
        RxHdr[2] = Ps4IccReadSpm(Ext, PS4_ICC_SPM_REPLY + 8);
        ReplySize = RxHdr[2] & 0xFFFFUL;
        if (ReplySize < PS4_ICC_HDR_SIZE)
            ReplySize = PS4_ICC_HDR_SIZE;
        if (ReplySize > PS4_ICC_MAX_SIZE)
            ReplySize = PS4_ICC_MAX_SIZE;

        PayloadLen = ReplySize - PS4_ICC_HDR_SIZE;
        ReplyExpectedSum = (USHORT)(RxHdr[2] >> 16);
        ReplySum = (USHORT)(
            (RxHdr[0] & 0xFFUL) +
            ((RxHdr[0] >> 8) & 0xFFUL) +
            ((RxHdr[0] >> 16) & 0xFFUL) +
            ((RxHdr[0] >> 24) & 0xFFUL) +
            (RxHdr[1] & 0xFFUL) +
            ((RxHdr[1] >> 8) & 0xFFUL) +
            ((RxHdr[1] >> 16) & 0xFFUL) +
            ((RxHdr[1] >> 24) & 0xFFUL) +
            (RxHdr[2] & 0xFFUL) +
            ((RxHdr[2] >> 8) & 0xFFUL));
        for (Index = PS4_ICC_HDR_SIZE; Index < ReplySize; Index += 4)
        {
            ULONG Word = Ps4IccReadSpm(Ext, PS4_ICC_SPM_REPLY + Index);
            ULONG Remaining = ReplySize - Index;

            ReplySum = (USHORT)(ReplySum + (Word & 0xFFUL));
            if (Remaining > 1)
                ReplySum = (USHORT)(ReplySum + ((Word >> 8) & 0xFFUL));
            if (Remaining > 2)
                ReplySum = (USHORT)(ReplySum + ((Word >> 16) & 0xFFUL));
            if (Remaining > 3)
                ReplySum = (USHORT)(ReplySum + ((Word >> 24) & 0xFFUL));
        }
        if (ReplySum != ReplyExpectedSum)
        {
            Ps4IccReleaseReply(Ext);
            DPRINT1("ps4icc: ICC reply checksum mismatch 0x%04X != 0x%04X\n",
                    ReplyExpectedSum, ReplySum);
            return -1;
        }
        if (Reply && ReplyLength)
        {
            ULONG CopyLen = min(PayloadLen, ReplyLength);
            ULONG Word = 0;

            for (Index = 0; Index < CopyLen; Index++)
            {
                ULONG ByteOff = PS4_ICC_HDR_SIZE + Index;

                if ((ByteOff & 3UL) == 0 || Index == 0)
                    Word = Ps4IccReadSpm(Ext, PS4_ICC_SPM_REPLY + (ByteOff & ~3UL));
                Reply[Index] = (UCHAR)(Word >> ((ByteOff & 3UL) * 8UL));
            }
        }

        /* Always release the reply slot back to the EMC */
        Ps4IccReleaseReply(Ext);

        ReplyMinor = (USHORT)(RxHdr[0] >> 16);
        ReplyCookie = (USHORT)(RxHdr[1] >> 16);
        if (ReplyMinor & PS4_ICC_FLAG_EVENT)
        {
            if (KeQueryInterruptTime() >= Deadline)
                break;
            continue;
        }

        if ((RxHdr[0] & 0xFFUL) == PS4_ICC_MAGIC &&
            ((RxHdr[0] >> 8) & 0xFFUL) == Major &&
            ReplyMinor == (USHORT)(Minor | PS4_ICC_FLAG_REPLY) &&
            ReplyCookie == Cookie)
        {
            return (LONG)PayloadLen;
        }

        if (KeQueryInterruptTime() >= Deadline)
            break;
    }

    return -1;
}

static LONG
Ps4IccCommandLocked(
    _In_ PPS4ICC_EXTENSION Ext,
    _In_ UCHAR Major,
    _In_ USHORT Minor,
    _In_reads_bytes_opt_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _Out_writes_bytes_opt_(ReplyLength) PUCHAR Reply,
    _In_ ULONG ReplyLength,
    _In_ ULONG TimeoutMs)
{
    return Ps4IccCommandLockedEx(Ext, Major, Minor, Data, Length, Reply, ReplyLength, TimeoutMs, FALSE);
}


#define PS4_FAN_CFG_REPLY_SIZE   0x52UL
#define PS4_FAN_STAT_REPLY_SIZE  0x52UL
#define PS4_FAN_RPM_INVALID_1    0xFFFFFFFFUL
#define PS4_FAN_RPM_INVALID_2    0x0FFFFFFFUL
#define PS4_LED_SCRIPT_LEN       35UL

static VOID
Ps4DetectCpuSensor(
    _Inout_ PPS4ICC_EXTENSION Ext)
{
    static const USHORT KnownIds[] = {
        0x1431, /* AMD Family 16h Liverpool / Starsha / Gladius NB F3 */
        0x1533, /* AMD Family 16h Kabini/Jaguar NB F3 */
        0x1583, /* AMD Family 16h Mullins NB F3 */
        0x141D, /* AMD Family 15h NB F3 */
        0x1403, /* AMD Family 15h NB F3 */
        0x1603, /* AMD Family 15h NB F3 */
        0x1703  /* AMD Family 15h NB F3 */
    };
    ULONG Slot = Ps4PciMakeSlot(0x18, 3);
    ULONG Id = Ps4PciRead32(0, Slot, 0);
    USHORT Vendor, Device;
    ULONG i;

    if (Id == MAXULONG)
        return;

    Vendor = (USHORT)(Id & 0xFFFFUL);
    Device = (USHORT)(Id >> 16);
    if (Vendor != PS4_VENDOR_AMD)
        return;

    for (i = 0; i < RTL_NUMBER_OF(KnownIds); i++)
    {
        if (Device == KnownIds[i])
        {
            Ext->CpuSensorFound = TRUE;
            Ext->CpuSensorBus = 0;
            Ext->CpuSensorSlot = Slot;
            Ext->CpuSensorDeviceId = Device;
            return;
        }
    }

    if (Ps4PciRead32(0, Slot, PS4_AMD_F3_TEMP_REG) != MAXULONG)
    {
        Ext->CpuSensorFound = TRUE;
        Ext->CpuSensorBus = 0;
        Ext->CpuSensorSlot = Slot;
        Ext->CpuSensorDeviceId = Device;
    }
}

static VOID
Ps4MapGpuSensor(
    _Inout_ PPS4ICC_EXTENSION Ext)
{
    ULONG Slot = Ps4PciMakeSlot(1, 0);
    ULONG Id = Ps4PciRead32(0, Slot, 0);
    USHORT Vendor, Device;
    ULONGLONG Bar5;
    PHYSICAL_ADDRESS Phys;

    if (Id == MAXULONG)
        return;

    Vendor = (USHORT)(Id & 0xFFFFUL);
    Device = (USHORT)(Id >> 16);
    if (Vendor != PS4_VENDOR_ATI)
        return;
    if (Device != 0x9920 && Device != 0x9922 && Device != 0x9923 && Device != 0x9924)
        return;

    Ps4PciEnableMemSpace(0, Slot);
    Bar5 = Ps4PciReadMemBar(0, Slot, 5);
    if (!Bar5)
        return;

    Phys.QuadPart = (LONGLONG)Bar5;
    Ext->GpuRegs = (PUCHAR)MmMapIoSpace(Phys, PAGE_SIZE, MmNonCached);
    if (Ext->GpuRegs)
    {
        Ext->GpuBar5Phys = Bar5;
        Ext->GpuDeviceId = Device;
    }
}

static BOOLEAN
Ps4ReadCpuTempLocked(
    _In_ PPS4ICC_EXTENSION Ext,
    _Out_ PLONG TempMilliC,
    _Out_ PULONG RawReg)
{
    ULONG Reg;
    LONG MilliC;

    *TempMilliC = 0;
    *RawReg = 0;
    if (!Ext->CpuSensorFound)
        return FALSE;

    Reg = Ps4PciRead32(Ext->CpuSensorBus, Ext->CpuSensorSlot, PS4_AMD_F3_TEMP_REG);
    *RawReg = Reg;
    if (Reg == MAXULONG || Reg == 0)
        return FALSE;

    MilliC = (LONG)((Reg >> 21) * 125UL);
    if ((Reg & 0x30000UL) == 0x30000UL)
        MilliC -= 49000;
    if (MilliC < 0)
        MilliC = 0;

    *TempMilliC = MilliC;
    return TRUE;
}

static ULONG
Ps4GpuReadSmcIndirect(
    _In_ PPS4ICC_EXTENSION Ext,
    _In_ ULONG SmcAddress)
{
    WRITE_REGISTER_ULONG((PULONG)(Ext->GpuRegs + PS4_GPU_SMC_IND_INDEX), SmcAddress);
    return READ_REGISTER_ULONG((PULONG)(Ext->GpuRegs + PS4_GPU_SMC_IND_DATA));
}

static BOOLEAN
Ps4ReadGpuTempLocked(
    _In_ PPS4ICC_EXTENSION Ext,
    _Out_ PLONG TempMilliC,
    _Out_ PULONG Source,
    _Out_ PULONG RawApu,
    _Out_ PULONG RawMult)
{
    ULONG ValApu, ValMult;

    *TempMilliC = 0;
    *Source = PS4_GPU_SRC_NONE;
    *RawApu = 0;
    *RawMult = 0;

    if (!Ext->GpuRegs)
        return FALSE;

    ValApu = Ps4GpuReadSmcIndirect(Ext, PS4_GPU_IX_APU_TEMP);
    ValMult = Ps4GpuReadSmcIndirect(Ext, PS4_GPU_IX_MULT_THERM);
    *RawApu = ValApu;
    *RawMult = ValMult;

    /* Primary CIK APU thermal register: (raw * 125) - 49000 mC */
    if (ValApu != MAXULONG && ValApu != 0)
    {
        LONG MilliC = (LONG)(ValApu & 0xFFFFUL) * 125 - 49000;
        if (MilliC >= 5000 && MilliC <= 125000)
        {
            *TempMilliC = MilliC;
            *Source = PS4_GPU_SRC_APU_SMC;
            return TRUE;
        }
    }

    /* Fallback CG_MULT_THERMAL_STATUS: 10-bit signed field in bits [18:9] */
    if (ValMult != MAXULONG && ValMult != 0)
    {
        ULONG Field = (ValMult >> 9) & 0x3FFUL;
        LONG MilliC = (Field & 0x200UL) ? 255000 : (LONG)(Field & 0x1FFUL) * 1000;
        if (MilliC >= 5000 && MilliC <= 125000)
        {
            *TempMilliC = MilliC;
            *Source = PS4_GPU_SRC_MULT_THERM;
            return TRUE;
        }
    }

    return FALSE;
}

static VOID
Ps4QueryTempsLocked(
    _Inout_ PPS4ICC_EXTENSION Ext,
    _Out_ PPS4_ICC_TEMPS Out)
{
    UCHAR Reply0B[16];
    UCHAR Reply0A[PS4_FAN_STAT_REPLY_SIZE];
    LONG Len, HottestMilliC = 0;
    BOOLEAN HaveHottest = FALSE;

    RtlZeroMemory(Out, sizeof(*Out));

    if (Ps4ReadCpuTempLocked(Ext, &Out->CpuTempMilliC, &Out->RawCpuF3xA4))
    {
        Out->ValidMask |= PS4_TEMP_VALID_CPU;
        HottestMilliC = Out->CpuTempMilliC;
        HaveHottest = TRUE;
    }

    if (Ps4ReadGpuTempLocked(Ext, &Out->GpuTempMilliC, &Out->GpuSource,
                             &Out->RawGpuApuSmc, &Out->RawGpuMultTherm))
    {
        Out->ValidMask |= PS4_TEMP_VALID_GPU;
        if (!HaveHottest || Out->GpuTempMilliC > HottestMilliC)
        {
            HottestMilliC = Out->GpuTempMilliC;
            HaveHottest = TRUE;
        }
    }

    if (Ext->IccReady && !Ext->ShuttingDown)
    {
        RtlZeroMemory(Reply0B, sizeof(Reply0B));
        Len = Ps4IccCommandLocked(Ext, PS4_ICC_SVC_SENSOR, PS4_ICC_CMD_APU_TEMP,
                                  NULL, 0, Reply0B, sizeof(Reply0B), 500);
        if (Len >= 4)
        {
            RtlCopyMemory(Out->RawEmc0B01, Reply0B, min((ULONG)Len, (ULONG)sizeof(Out->RawEmc0B01)));
            if (Reply0B[0] == 0 && Reply0B[3] >= 5 && Reply0B[3] <= 125)
            {
                Out->EmcTempMilliC = (LONG)Reply0B[3] * 1000;
                Out->ValidMask |= PS4_TEMP_VALID_EMC;
                if (!HaveHottest || Out->EmcTempMilliC > HottestMilliC)
                {
                    HottestMilliC = Out->EmcTempMilliC;
                    HaveHottest = TRUE;
                }
            }
        }

        RtlZeroMemory(Reply0A, sizeof(Reply0A));
        Len = Ps4IccCommandLocked(Ext, PS4_ICC_SVC_THERMAL, PS4_ICC_CMD_FAN_STATUS,
                                  NULL, 0, Reply0A, sizeof(Reply0A), 500);
        Out->RawEmc0A08Status = Len;
        if (Len >= 18 && Reply0A[0] == 0)
        {
            USHORT Temp8_8 = (USHORT)Reply0A[16] | ((USHORT)Reply0A[17] << 8);
            LONG TempMilliC = ((LONG)Temp8_8 * 1000) / 256;

            Out->RawEmc0A08Duty = Reply0A[5];
            Out->RawEmc0A08Rpm16_16 = (ULONG)Reply0A[8] |
                                      ((ULONG)Reply0A[9] << 8) |
                                      ((ULONG)Reply0A[10] << 16) |
                                      ((ULONG)Reply0A[11] << 24);
            if (TempMilliC >= 5000 && TempMilliC <= 125000)
            {
                Out->EmcExtTempMilliC = TempMilliC;
                Out->ValidMask |= PS4_TEMP_VALID_EMC_EXT;
            }
        }
    }

    if (HaveHottest)
        Ext->LastThermalMilliC = HottestMilliC;
}

static NTSTATUS
Ps4QueryFanLocked(
    _In_ PPS4ICC_EXTENSION Ext,
    _Out_ PPS4_ICC_FAN_STATE Out)
{
    UCHAR CfgReply[PS4_FAN_CFG_REPLY_SIZE];
    UCHAR StatReply[PS4_FAN_STAT_REPLY_SIZE];
    LONG Len;

    RtlZeroMemory(Out, sizeof(*Out));
    Out->FactoryTempC = Ext->FactoryFanThresholdC ? Ext->FactoryFanThresholdC : PS4_FAN_TEMP_DEFAULT_C;
    Out->MinSafeTempC = PS4_FAN_TEMP_MIN_C;
    Out->MaxSafeTempC = PS4_FAN_TEMP_MAX_C;

    if (!Ext->IccReady || Ext->ShuttingDown)
        return STATUS_DEVICE_NOT_READY;

    RtlZeroMemory(CfgReply, sizeof(CfgReply));
    Len = Ps4IccCommandLocked(Ext, PS4_ICC_SVC_THERMAL, PS4_ICC_CMD_FAN_GET_CFG,
                              NULL, 0, CfgReply, sizeof(CfgReply), 500);
    if (Len >= (LONG)(PS4_FAN_CFG_THRESH_OFF + 1) && CfgReply[0] == 0)
    {
        Out->Flags |= PS4_FAN_FLAG_CFG_VALID;
        Out->TargetTempC = CfgReply[PS4_FAN_CFG_THRESH_OFF];
        if (!Ext->FanModified || Out->TargetTempC == Out->FactoryTempC)
            Out->Flags |= PS4_FAN_FLAG_AUTO;
        Out->RawConfigLen = min((ULONG)Len, (ULONG)sizeof(Out->RawConfig));
        RtlCopyMemory(Out->RawConfig, CfgReply, Out->RawConfigLen);
    }

    RtlZeroMemory(StatReply, sizeof(StatReply));
    Len = Ps4IccCommandLocked(Ext, PS4_ICC_SVC_THERMAL, PS4_ICC_CMD_FAN_STATUS,
                              NULL, 0, StatReply, sizeof(StatReply), 500);
    if (Len >= 12 && StatReply[0] == 0)
    {
        ULONG RpmFixed = (ULONG)StatReply[8] |
                         ((ULONG)StatReply[9] << 8) |
                         ((ULONG)StatReply[10] << 16) |
                         ((ULONG)StatReply[11] << 24);
        Out->Flags |= PS4_FAN_FLAG_STAT_VALID;
        Out->DutyRaw = StatReply[5];
        if (RpmFixed != 0 && RpmFixed != PS4_FAN_RPM_INVALID_1 && RpmFixed != PS4_FAN_RPM_INVALID_2)
        {
            Out->Rpm = RpmFixed >> 16;
            Out->Flags |= PS4_FAN_FLAG_RPM_VALID;
        }
    }

    return (Out->Flags & (PS4_FAN_FLAG_CFG_VALID | PS4_FAN_FLAG_STAT_VALID))
        ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
}

static NTSTATUS
Ps4SetFanThresholdLocked(
    _Inout_ PPS4ICC_EXTENSION Ext,
    _In_ UCHAR TargetTempC,
    _In_ BOOLEAN IsAutoRestore,
    _In_ ULONG TimeoutMs,
    _In_ BOOLEAN AllowDuringShutdown)
{
    UCHAR Cfg[PS4_FAN_CFG_REPLY_SIZE];
    UCHAR SetReply[0x20];
    LONG Len;

    if (!Ext->IccReady)
        return STATUS_DEVICE_NOT_READY;

    /* Kernel-enforced hardware safety clamp */
    if (TargetTempC < PS4_FAN_TEMP_MIN_C || TargetTempC > PS4_FAN_TEMP_MAX_C)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Cfg, sizeof(Cfg));
    Len = Ps4IccCommandLockedEx(Ext, PS4_ICC_SVC_THERMAL, PS4_ICC_CMD_FAN_GET_CFG,
                                NULL, 0, Cfg, sizeof(Cfg), TimeoutMs, AllowDuringShutdown);
    if (Len < (LONG)PS4_FAN_CFG_SIZE || Cfg[0] != 0)
        return STATUS_IO_DEVICE_ERROR;

    /* Modify ONLY byte [5]; preserve factory PID bytes ([9]=0x08, [12]=0x80, etc.) */
    Cfg[PS4_FAN_CFG_THRESH_OFF] = TargetTempC;

    RtlZeroMemory(SetReply, sizeof(SetReply));
    Len = Ps4IccCommandLockedEx(Ext, PS4_ICC_SVC_THERMAL, PS4_ICC_CMD_FAN_SET_CFG,
                                Cfg, PS4_FAN_CFG_SIZE, SetReply, sizeof(SetReply), TimeoutMs,
                                AllowDuringShutdown);
    if (Len < 1 || SetReply[0] != 0)
        return STATUS_IO_DEVICE_ERROR;

    Ext->FanModified = !IsAutoRestore;
    return STATUS_SUCCESS;
}

/*
 * Encodes a verified 35-byte PS4 front-panel LED packet for ICC 0x09/0x20.
 * Wire layout: 4-byte header (03 01 00 00) + channel 0x10 (Blue, 1 op) +
 * channel 0x11 (White, 1 op) + channel 0x02 (Orange, 3 ops).
 * Only verified EMC LED opcodes are emitted so invalid commands are never sent.
 */
static BOOLEAN
Ps4EncodeLedPacket(
    _In_ ULONG StaticMode,
    _Out_writes_bytes_(PS4_LED_SCRIPT_LEN) PUCHAR Packet)
{
    /* Standard orange-channel 3-op tail (orange brightness at byte [26]) */
    static const UCHAR OrangeStdTail[15] = {
        0x01, 0x00, 0x04, 0x01, 0xBF,
        0x02, 0x00, 0x05, 0x01, 0xFF,
        0x02, 0x00, 0x05, 0x01, 0xFF
    };
    /* Solid full-orange 3-op tail */
    static const UCHAR OrangeSolidTail[15] = {
        0x02, 0xFF, 0x02, 0x01, 0x00,
        0x02, 0xFF, 0x05, 0x01, 0xFF,
        0x02, 0xFF, 0x05, 0x01, 0x00
    };
    /* Hardware pulsating-orange 3-op tail */
    static const UCHAR OrangePulseTail[15] = {
        0x01, 0xFF, 0x04, 0x01, 0x00,
        0x02, 0xFF, 0x05, 0x01, 0xFF,
        0x02, 0xFF, 0x05, 0x01, 0x00
    };
    UCHAR BlueLevel = 0, WhiteLevel = 0, OrangeLevel = 0;
    const UCHAR *OrangeTail = OrangeStdTail;

    switch (StaticMode)
    {
        case PS4_LED_OFF:          break;
        case PS4_LED_WHITE:        WhiteLevel = 0xFF; break;
        case PS4_LED_BLUE:         BlueLevel = 0xFF; break;
        case PS4_LED_ORANGE:       OrangeTail = OrangeSolidTail; break;
        case PS4_LED_PURPLE:       BlueLevel = 0xFF; OrangeLevel = 0x80; break;
        case PS4_LED_WHITE_BLUE:   BlueLevel = 0xFF; WhiteLevel = 0xFF; break;
        case PS4_LED_ORANGE_BLUE:  BlueLevel = 0xFF; OrangeLevel = 0xFF; break;
        case PS4_LED_ORANGE_WHITE: WhiteLevel = 0xFF; OrangeLevel = 0xFF; break;
        case PS4_LED_PULSE_ORANGE: OrangeTail = OrangePulseTail; break;
        default:
            return FALSE;
    }

    /* Header: 3 channels, mode 1 */
    Packet[0] = 0x03; Packet[1] = 0x01; Packet[2] = 0x00; Packet[3] = 0x00;
    /* Channel 0x10 (Blue): 1 op */
    Packet[4] = 0x10; Packet[5] = 0x01; Packet[6] = 0x02; Packet[7] = BlueLevel;
    Packet[8] = 0x02; Packet[9] = 0x01; Packet[10] = 0x00;
    /* Channel 0x11 (White): 1 op */
    Packet[11] = 0x11; Packet[12] = 0x01; Packet[13] = 0x02; Packet[14] = WhiteLevel;
    Packet[15] = 0x02; Packet[16] = 0x01; Packet[17] = 0x00;
    /* Channel 0x02 (Orange): 3 ops */
    Packet[18] = 0x02; Packet[19] = 0x03;
    RtlCopyMemory(Packet + 20, OrangeTail, sizeof(OrangeStdTail));
    if (OrangeTail == OrangeStdTail)
        Packet[26] = OrangeLevel;

    return TRUE;
}

static NTSTATUS
Ps4SendStaticLedLocked(
    _In_ PPS4ICC_EXTENSION Ext,
    _In_ ULONG StaticMode)
{
    UCHAR Packet[PS4_LED_SCRIPT_LEN];
    UCHAR Reply[0x30];
    LONG Len;

    if (!Ext->IccReady || Ext->ShuttingDown)
        return STATUS_DEVICE_NOT_READY;
    if (!Ps4EncodeLedPacket(StaticMode, Packet))
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(Reply, sizeof(Reply));
    Len = Ps4IccCommandLocked(Ext, PS4_ICC_SVC_LED, PS4_ICC_CMD_LED_SET,
                              Packet, sizeof(Packet), Reply, sizeof(Reply), 500);
    if (Len < 2 || Reply[0] != 0 || Reply[1] != 0)
    {
        /* Retry once after ICC service 1:0 { 0x10 } init if EMC returned non-zero */
        static const UCHAR InitPayload[1] = { 0x10 };
        UCHAR InitReply[0x30];

        (VOID)Ps4IccCommandLocked(Ext, PS4_ICC_SVC_INIT, PS4_ICC_CMD_INIT_SVC,
                                  InitPayload, sizeof(InitPayload),
                                  InitReply, sizeof(InitReply), 500);
        RtlZeroMemory(Reply, sizeof(Reply));
        Len = Ps4IccCommandLocked(Ext, PS4_ICC_SVC_LED, PS4_ICC_CMD_LED_SET,
                                  Packet, sizeof(Packet), Reply, sizeof(Reply), 500);
    }

    if (Len < 2 || Reply[0] != 0 || Reply[1] != 0)
        return STATUS_IO_DEVICE_ERROR;
    return STATUS_SUCCESS;
}

static VOID NTAPI
Ps4BlinkWorkRoutine(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    PPS4ICC_EXTENSION Ext = (PPS4ICC_EXTENSION)Context;

    UNREFERENCED_PARAMETER(DeviceObject);

    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    if (Ext->Started && Ext->BlinkActive && !Ext->ShuttingDown && Ext->IccReady)
    {
        ULONG NextMode = Ext->BlinkPhaseOn ? PS4_LED_OFF : Ext->BlinkOnMode;
        if (NT_SUCCESS(Ps4SendStaticLedLocked(Ext, NextMode)))
            Ext->BlinkPhaseOn = !Ext->BlinkPhaseOn;
    }
    KeReleaseMutex(&Ext->Lock, FALSE);

    InterlockedExchange(&Ext->BlinkRunning, 0);
    KeSetEvent(&Ext->BlinkIdleEvent, IO_NO_INCREMENT, FALSE);
}

static VOID NTAPI
Ps4BlinkDpcRoutine(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PPS4ICC_EXTENSION Ext = (PPS4ICC_EXTENSION)DeferredContext;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (!Ext->Started || !Ext->BlinkActive || Ext->ShuttingDown || !Ext->BlinkWorkItem)
        return;

    if (InterlockedCompareExchange(&Ext->BlinkRunning, 1, 0) == 0)
    {
        KeClearEvent(&Ext->BlinkIdleEvent);
        IoQueueWorkItem(Ext->BlinkWorkItem, Ps4BlinkWorkRoutine, DelayedWorkQueue, Ext);
    }
}

static VOID
Ps4StopLedBlink(
    _Inout_ PPS4ICC_EXTENSION Ext)
{
    Ext->BlinkActive = FALSE;
    KeCancelTimer(&Ext->BlinkTimer);
    KeFlushQueuedDpcs();
    KeWaitForSingleObject(&Ext->BlinkIdleEvent, Executive, KernelMode, FALSE, NULL);
}

static VOID
Ps4InitHardware(
    _Inout_ PPS4ICC_EXTENSION Ext)
{
    ULONG SlotIcc, SlotSpm, IdIcc, IdSpm;
    USHORT DevIcc, DevSpm;
    ULONGLONG RegsPhys = 0, SpmPhys = 0;
    PHYSICAL_ADDRESS Phys;
    UCHAR Reply[PS4_FAN_CFG_REPLY_SIZE];
    LONG Len;

    Ext->FactoryFanThresholdC = PS4_FAN_TEMP_DEFAULT_C;
    Ext->LastThermalMilliC = 45000;
    Ext->ThermalStamp = 1;

    /* Locate PS4 southbridge PCIe/ICC (0:20.4) and SPM (0:20.6) */
    SlotIcc = Ps4PciMakeSlot(20, 4);
    SlotSpm = Ps4PciMakeSlot(20, 6);
    IdIcc = Ps4PciRead32(0, SlotIcc, 0);
    IdSpm = Ps4PciRead32(0, SlotSpm, 0);

    if (IdIcc != MAXULONG && (IdIcc & 0xFFFFUL) == PS4_VENDOR_SONY &&
        IdSpm != MAXULONG && (IdSpm & 0xFFFFUL) == PS4_VENDOR_SONY)
    {
        DevIcc = (USHORT)(IdIcc >> 16);
        DevSpm = (USHORT)(IdSpm >> 16);
        Ext->SouthbridgeDeviceId = DevIcc;

        Ps4PciEnableMemSpace(0, SlotIcc);
        Ps4PciEnableMemSpace(0, SlotSpm);

        if (DevIcc == PS4_DEV_BAIKAL_PCIE)
        {
            ULONGLONG Bar2 = Ps4PciReadMemBar(0, SlotIcc, 2);
            if (Bar2)
                RegsPhys = Bar2 + 0x107800ULL;
        }
        else if (DevIcc == PS4_DEV_BELIZE_PCIE || DevIcc == PS4_DEV_AEOLIA_PCIE)
        {
            ULONGLONG Bar4 = Ps4PciReadMemBar(0, SlotIcc, 4);
            if (Bar4)
                RegsPhys = Bar4 + 0x184000ULL;
        }

        if (DevSpm == 0x90DD || DevSpm == 0x90CF || DevSpm == 0x90A4)
        {
            ULONGLONG Bar5 = Ps4PciReadMemBar(0, SlotSpm, 5);
            if (Bar5)
                SpmPhys = Bar5 + PS4_ICC_SPM_OFFSET;
        }

        if (RegsPhys && SpmPhys)
        {
            Phys.QuadPart = (LONGLONG)RegsPhys;
            Ext->IccRegs = (PUCHAR)MmMapIoSpace(Phys, PAGE_SIZE, MmNonCached);
            Phys.QuadPart = (LONGLONG)SpmPhys;
            Ext->Spm = (PUCHAR)MmMapIoSpace(Phys, PAGE_SIZE, MmNonCached);

            if (Ext->IccRegs && Ext->Spm)
            {
                Ext->IccRegsPhys = RegsPhys;
                Ext->SpmPhys = SpmPhys;

                RtlZeroMemory(Reply, sizeof(Reply));
                Len = Ps4IccCommandLocked(Ext, PS4_ICC_SVC_SYS, PS4_ICC_CMD_FW_VERSION,
                                          NULL, 0, Reply, sizeof(Reply), 500);
                if (Len >= 2)
                {
                    Ext->IccReady = TRUE;
                    Ext->FwVersionLength = (UCHAR)min((ULONG)Len, (ULONG)sizeof(Ext->FwVersion));
                    RtlCopyMemory(Ext->FwVersion, Reply, Ext->FwVersionLength);

                    /* Read factory EMC PID fan threshold without modifying it */
                    RtlZeroMemory(Reply, sizeof(Reply));
                    Len = Ps4IccCommandLocked(Ext, PS4_ICC_SVC_THERMAL, PS4_ICC_CMD_FAN_GET_CFG,
                                              NULL, 0, Reply, sizeof(Reply), 500);
                    if (Len >= (LONG)PS4_FAN_CFG_SIZE && Reply[0] == 0)
                    {
                        UCHAR Thresh = Reply[PS4_FAN_CFG_THRESH_OFF];
                        Ext->FanSupported = TRUE;
                        if (Thresh >= PS4_FAN_TEMP_MIN_C && Thresh <= PS4_FAN_TEMP_MAX_C)
                            Ext->FactoryFanThresholdC = Thresh;
                    }
                }
            }
            else
            {
                if (Ext->IccRegs)
                {
                    MmUnmapIoSpace(Ext->IccRegs, PAGE_SIZE);
                    Ext->IccRegs = NULL;
                }
                if (Ext->Spm)
                {
                    MmUnmapIoSpace(Ext->Spm, PAGE_SIZE);
                    Ext->Spm = NULL;
                }
            }
        }
    }

    Ps4DetectCpuSensor(Ext);
    Ps4MapGpuSensor(Ext);

    DPRINT1("ps4icc: sb=104D:%04X icc=%u cpu=1022:%04X gpu=1002:%04X fan=%u(def=%uC)\n",
            Ext->SouthbridgeDeviceId, Ext->IccReady ? 1 : 0,
            Ext->CpuSensorDeviceId, Ext->GpuDeviceId,
            Ext->FanSupported ? 1 : 0, Ext->FactoryFanThresholdC);
}

static VOID
Ps4ReleaseHardware(
    _Inout_ PPS4ICC_EXTENSION Ext)
{
    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    Ext->Started = FALSE;
    Ext->BlinkActive = FALSE;
    KeReleaseMutex(&Ext->Lock, FALSE);

    Ps4StopLedBlink(Ext);

    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    if (Ext->FanModified && Ext->IccReady && !Ext->ShuttingDown)
    {
        UCHAR RestoreC = Ext->FactoryFanThresholdC ? Ext->FactoryFanThresholdC : PS4_FAN_TEMP_DEFAULT_C;
        (VOID)Ps4SetFanThresholdLocked(Ext, RestoreC, TRUE, 250, FALSE);
    }

    Ext->IccReady = FALSE;

    if (Ext->IccRegs)
    {
        MmUnmapIoSpace(Ext->IccRegs, PAGE_SIZE);
        Ext->IccRegs = NULL;
    }
    if (Ext->Spm)
    {
        MmUnmapIoSpace(Ext->Spm, PAGE_SIZE);
        Ext->Spm = NULL;
    }
    if (Ext->GpuRegs)
    {
        MmUnmapIoSpace(Ext->GpuRegs, PAGE_SIZE);
        Ext->GpuRegs = NULL;
    }
    KeReleaseMutex(&Ext->Lock, FALSE);
}

static NTSTATUS NTAPI
Ps4CreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
Ps4Shutdown(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PPS4ICC_EXTENSION Ext = (PPS4ICC_EXTENSION)DeviceObject->DeviceExtension;
    BOOLEAN NeedFanRestore = FALSE;
    NTSTATUS LockStatus;

    LockStatus = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (!NT_SUCCESS(LockStatus))
    {
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_SUCCESS;
    }

    KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
    if (!Ext->ShuttingDown)
    {
        NeedFanRestore = (Ext->FanModified && Ext->IccReady);
        /* Reject all future ICC commands and blink re-arming before draining timer/workitem */
        Ext->ShuttingDown = TRUE;
        Ext->BlinkActive = FALSE;
    }
    KeReleaseMutex(&Ext->Lock, FALSE);

    Ps4StopLedBlink(Ext);

    if (NeedFanRestore)
    {
        KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
        if (Ext->FanModified && Ext->IccReady)
        {
            UCHAR RestoreC = Ext->FactoryFanThresholdC ? Ext->FactoryFanThresholdC : PS4_FAN_TEMP_DEFAULT_C;
            (VOID)Ps4SetFanThresholdLocked(Ext, RestoreC, TRUE, 250, TRUE);
        }
        KeReleaseMutex(&Ext->Lock, FALSE);
    }

    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
Ps4DeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PPS4ICC_EXTENSION Ext = (PPS4ICC_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    ULONG InLen = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutLen = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR Info = 0;

    Status = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    Status = STATUS_INVALID_DEVICE_REQUEST;

    switch (Code)
    {
        case IOCTL_PS4_GET_INFO:
        {
            PPS4_ICC_INFO Out;

            if (OutLen < sizeof(PS4_ICC_INFO))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Out = (PPS4_ICC_INFO)Buffer;
            RtlZeroMemory(Out, sizeof(*Out));

            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            if (!Ext->Started || Ext->ShuttingDown)
            {
                KeReleaseMutex(&Ext->Lock, FALSE);
                Status = STATUS_DEVICE_NOT_READY;
                break;
            }
            Out->Version = PS4ICC_ABI_VERSION;
            if (Ext->IccReady)
                Out->Flags |= PS4_INFO_FLAG_ICC_OK | PS4_INFO_FLAG_EMC_SENSOR | PS4_INFO_FLAG_LED_CTRL;
            if (Ext->FanSupported)
                Out->Flags |= PS4_INFO_FLAG_FAN_CTRL;
            if (Ext->CpuSensorFound)
                Out->Flags |= PS4_INFO_FLAG_CPU_SENSOR;
            if (Ext->GpuRegs)
                Out->Flags |= PS4_INFO_FLAG_GPU_SENSOR;
            Out->SouthbridgeDeviceId = Ext->SouthbridgeDeviceId;
            Out->CpuSensorDeviceId = Ext->CpuSensorDeviceId;
            Out->GpuDeviceId = Ext->GpuDeviceId;
            Out->FactoryFanThresholdC = Ext->FactoryFanThresholdC;
            Out->FwVersionLength = Ext->FwVersionLength;
            RtlCopyMemory(Out->FwVersion, Ext->FwVersion, sizeof(Out->FwVersion));
            Out->IccRegsPhys = Ext->IccRegsPhys;
            Out->SpmPhys = Ext->SpmPhys;
            Out->GpuBar5Phys = Ext->GpuBar5Phys;
            KeReleaseMutex(&Ext->Lock, FALSE);

            Status = STATUS_SUCCESS;
            Info = sizeof(*Out);
            break;
        }

        case IOCTL_PS4_GET_TEMPS:
        {
            if (OutLen < sizeof(PS4_ICC_TEMPS))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            if (!Ext->Started || Ext->ShuttingDown)
            {
                KeReleaseMutex(&Ext->Lock, FALSE);
                Status = STATUS_DEVICE_NOT_READY;
                break;
            }
            Ps4QueryTempsLocked(Ext, (PPS4_ICC_TEMPS)Buffer);
            KeReleaseMutex(&Ext->Lock, FALSE);

            Status = STATUS_SUCCESS;
            Info = sizeof(PS4_ICC_TEMPS);
            break;
        }

        case IOCTL_PS4_GET_FAN:
        {
            if (OutLen < sizeof(PS4_ICC_FAN_STATE))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            if (!Ext->Started || Ext->ShuttingDown)
            {
                KeReleaseMutex(&Ext->Lock, FALSE);
                Status = STATUS_DEVICE_NOT_READY;
                break;
            }
            Status = Ps4QueryFanLocked(Ext, (PPS4_ICC_FAN_STATE)Buffer);
            KeReleaseMutex(&Ext->Lock, FALSE);

            if (NT_SUCCESS(Status))
                Info = sizeof(PS4_ICC_FAN_STATE);
            break;
        }

        case IOCTL_PS4_SET_FAN:
        {
            PS4_ICC_FAN_SET Req;
            UCHAR TargetC;
            BOOLEAN IsAuto;

            if (InLen < sizeof(PS4_ICC_FAN_SET))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            RtlCopyMemory(&Req, Buffer, sizeof(Req));

            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            if (!Ext->Started || Ext->ShuttingDown)
            {
                KeReleaseMutex(&Ext->Lock, FALSE);
                Status = STATUS_DEVICE_NOT_READY;
                break;
            }
            if (Req.Mode == PS4_FAN_MODE_AUTO)
            {
                TargetC = Ext->FactoryFanThresholdC ? Ext->FactoryFanThresholdC : PS4_FAN_TEMP_DEFAULT_C;
                IsAuto = TRUE;
                Status = Ps4SetFanThresholdLocked(Ext, TargetC, IsAuto, 500, FALSE);
            }
            else if (Req.Mode == PS4_FAN_MODE_TARGET_TEMP)
            {
                TargetC = Req.TargetTempC;
                IsAuto = FALSE;
                Status = Ps4SetFanThresholdLocked(Ext, TargetC, IsAuto, 500, FALSE);
            }
            else
            {
                Status = STATUS_INVALID_PARAMETER;
            }

            if (NT_SUCCESS(Status) && OutLen >= sizeof(PS4_ICC_FAN_STATE))
            {
                if (NT_SUCCESS(Ps4QueryFanLocked(Ext, (PPS4_ICC_FAN_STATE)Buffer)))
                    Info = sizeof(PS4_ICC_FAN_STATE);
            }
            KeReleaseMutex(&Ext->Lock, FALSE);
            break;
        }

        case IOCTL_PS4_SET_LED:
        {
            PS4_ICC_LED_SET Req;

            if (InLen < sizeof(PS4_ICC_LED_SET))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            RtlCopyMemory(&Req, Buffer, sizeof(Req));
            if (Req.Mode > PS4_LED_MODE_MAX)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            while (Ext->BlinkActive && Ext->Started && !Ext->ShuttingDown)
            {
                Ext->BlinkActive = FALSE;
                KeReleaseMutex(&Ext->Lock, FALSE);
                Ps4StopLedBlink(Ext);
                KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            }
            if (!Ext->Started || Ext->ShuttingDown)
            {
                KeReleaseMutex(&Ext->Lock, FALSE);
                Status = STATUS_DEVICE_NOT_READY;
                break;
            }
            if (Req.Mode == PS4_LED_BLINK_WHITE || Req.Mode == PS4_LED_BLINK_BLUE)
            {
                ULONG OnMode = (Req.Mode == PS4_LED_BLINK_BLUE) ? PS4_LED_BLUE : PS4_LED_WHITE;
                Status = Ps4SendStaticLedLocked(Ext, OnMode);
                if (NT_SUCCESS(Status))
                {
                    LARGE_INTEGER Due;

                    Due.QuadPart = -5000000LL; /* 500 ms */
                    Ext->BlinkOnMode = OnMode;
                    Ext->BlinkPhaseOn = TRUE;
                    Ext->BlinkActive = TRUE;
                    KeSetTimerEx(&Ext->BlinkTimer, Due, 500, &Ext->BlinkDpc);
                }
            }
            else
            {
                Status = Ps4SendStaticLedLocked(Ext, Req.Mode);
            }
            KeReleaseMutex(&Ext->Lock, FALSE);
            break;
        }

        case IOCTL_THERMAL_QUERY_INFORMATION:
        {
            PTHERMAL_INFORMATION Out;
            PS4_ICC_TEMPS Temps;

            if (OutLen < sizeof(THERMAL_INFORMATION))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            if (!Ext->Started || Ext->ShuttingDown)
            {
                KeReleaseMutex(&Ext->Lock, FALSE);
                Status = STATUS_DEVICE_NOT_READY;
                break;
            }
            Ps4QueryTempsLocked(Ext, &Temps);
            Out = (PTHERMAL_INFORMATION)Buffer;
            RtlZeroMemory(Out, sizeof(*Out));
            Out->ThermalStamp = ++Ext->ThermalStamp;
            Out->ThermalConstant1 = 1;
            Out->ThermalConstant2 = 1;
            Out->Processors = KeQueryActiveProcessors();
            Out->SamplingPeriod = PS4_THERM_SAMPLING_10THS;
            Out->CurrentTemperature = PS4_KELVIN_TENTHS(Ext->LastThermalMilliC);
            Out->PassiveTripPoint = PS4_KELVIN_TENTHS(PS4_THERM_PASSIVE_MC);
            Out->CriticalTripPoint = PS4_KELVIN_TENTHS(PS4_THERM_CRITICAL_MC);
            KeReleaseMutex(&Ext->Lock, FALSE);

            Status = STATUS_SUCCESS;
            Info = sizeof(*Out);
            break;
        }

        case IOCTL_THERMAL_READ_TEMPERATURE:
        {
            PS4_ICC_TEMPS Temps;

            if (OutLen < sizeof(ULONG))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }

            KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
            if (!Ext->Started || Ext->ShuttingDown)
            {
                KeReleaseMutex(&Ext->Lock, FALSE);
                Status = STATUS_DEVICE_NOT_READY;
                break;
            }
            Ps4QueryTempsLocked(Ext, &Temps);
            *(PULONG)Buffer = PS4_KELVIN_TENTHS(Ext->LastThermalMilliC);
            KeReleaseMutex(&Ext->Lock, FALSE);

            Status = STATUS_SUCCESS;
            Info = sizeof(ULONG);
            break;
        }

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS NTAPI
Ps4IccInternalDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PPS4ICC_EXTENSION Ext = (PPS4ICC_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;
    ULONG InLen = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutLen = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR Info = 0;

    Status = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    Status = STATUS_INVALID_DEVICE_REQUEST;

    if (Code == IOCTL_PS4ICC_TRANSACT)
    {
        const ULONG InHeaderSize = FIELD_OFFSET(PS4ICC_TRANSACT_IN, Data);
        const ULONG OutHeaderSize = FIELD_OFFSET(PS4ICC_TRANSACT_OUT, Data);

        if (!Buffer || InLen < InHeaderSize || OutLen < OutHeaderSize)
        {
            Status = STATUS_BUFFER_TOO_SMALL;
        }
        else
        {
            PPS4ICC_TRANSACT_IN In = (PPS4ICC_TRANSACT_IN)Buffer;
            PPS4ICC_TRANSACT_OUT Out = (PPS4ICC_TRANSACT_OUT)Buffer;
            UCHAR Service = In->Service;
            USHORT Command = In->Command;
            USHORT DataLength = In->DataLength;

            if (DataLength > PS4ICC_TRANSACT_MAX_DATA)
            {
                Status = STATUS_INVALID_PARAMETER;
            }
            else if (InLen < InHeaderSize + (ULONG)DataLength)
            {
                Status = STATUS_BUFFER_TOO_SMALL;
            }
            else
            {
                ULONG MaxReplyBytes = OutLen - OutHeaderSize;
                ULONG TimeoutMs = (Service == 0x10) ? 15000UL : 5000UL;
                LONG ReplyLen;

                if (MaxReplyBytes > PS4ICC_TRANSACT_MAX_DATA)
                    MaxReplyBytes = PS4ICC_TRANSACT_MAX_DATA;

                KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
                if (!Ext->Started || Ext->ShuttingDown || !Ext->IccReady)
                {
                    Status = STATUS_DEVICE_NOT_READY;
                }
                else
                {
                    if (DataLength > 0)
                        RtlCopyMemory(Ext->TransactInData, In->Data, DataLength);

                    Out->ReplyLength = 0;
                    Out->ResultCode = 0;
                    Out->Reserved = 0;

                    ReplyLen = Ps4IccCommandLocked(
                        Ext,
                        Service,
                        Command,
                        DataLength ? Ext->TransactInData : NULL,
                        DataLength,
                        MaxReplyBytes ? Out->Data : NULL,
                        MaxReplyBytes,
                        TimeoutMs);

                    if (ReplyLen < 0)
                    {
                        Status = STATUS_IO_DEVICE_ERROR;
                    }
                    else
                    {
                        ULONG Copied = min((ULONG)ReplyLen, MaxReplyBytes);

                        Out->ReplyLength = (LONG)Copied;
                        if (Copied >= 2)
                            Out->ResultCode = (USHORT)((USHORT)Out->Data[0] | ((USHORT)Out->Data[1] << 8));
                        else if (Copied == 1)
                            Out->ResultCode = Out->Data[0];
                        else
                            Out->ResultCode = 0;

                        Status = STATUS_SUCCESS;
                        Info = OutHeaderSize + (Out->ReplyLength > 0 ? (ULONG)Out->ReplyLength : 0UL);
                    }
                }
                KeReleaseMutex(&Ext->Lock, FALSE);
            }
        }
    }

    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static NTSTATUS NTAPI
Ps4ForwardCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    if (Context)
        KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS
Ps4ForwardSync(
    _In_ PPS4ICC_EXTENSION Ext,
    _Inout_ PIRP Irp)
{
    KEVENT Event;
    NTSTATUS Status;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, Ps4ForwardCompletion, &Event, TRUE, TRUE, TRUE);
    Status = IoCallDriver(Ext->LowerDevice, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Irp->IoStatus.Status;
    }
    return Status;
}

static NTSTATUS NTAPI
Ps4Pnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PPS4ICC_EXTENSION Ext = (PPS4ICC_EXTENSION)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
        {
            Status = Ps4ForwardSync(Ext, Irp);
            if (NT_SUCCESS(Status))
            {
                UNICODE_STRING DevName, SymName;

                KeWaitForSingleObject(&Ext->Lock, Executive, KernelMode, FALSE, NULL);
                Ps4InitHardware(Ext);
                Ext->Started = TRUE;
                KeReleaseMutex(&Ext->Lock, FALSE);

                if (!Ext->SymlinkCreated)
                {
                    RtlInitUnicodeString(&DevName, PS4ICC_DEVICE_NAME);
                    RtlInitUnicodeString(&SymName, PS4ICC_SYMLINK_NAME);
                    if (NT_SUCCESS(IoCreateSymbolicLink(&SymName, &DevName)))
                        Ext->SymlinkCreated = TRUE;
                }

                if (!Ext->ThermalInterface.Buffer)
                {
                    if (NT_SUCCESS(IoRegisterDeviceInterface(Ext->PhysicalDevice,
                                                             &GUID_DEVICE_THERMAL_ZONE,
                                                             NULL,
                                                             &Ext->ThermalInterface)))
                    {
                        (VOID)IoSetDeviceInterfaceState(&Ext->ThermalInterface, TRUE);
                    }
                }

                if (!Ext->ShutdownRegistered)
                {
                    if (NT_SUCCESS(IoRegisterShutdownNotification(DeviceObject)))
                        Ext->ShutdownRegistered = TRUE;
                }
            }
            IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
        }

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Ext->LowerDevice, Irp);
            IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
            return Status;

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            if (Ext->ThermalInterface.Buffer)
                (VOID)IoSetDeviceInterfaceState(&Ext->ThermalInterface, FALSE);
            Ps4ReleaseHardware(Ext);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Ext->LowerDevice, Irp);
            IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
            return Status;

        case IRP_MN_REMOVE_DEVICE:
        {
            UNICODE_STRING SymName;

            if (Ext->ShutdownRegistered)
            {
                IoUnregisterShutdownNotification(DeviceObject);
                Ext->ShutdownRegistered = FALSE;
            }
            if (Ext->ThermalInterface.Buffer)
            {
                (VOID)IoSetDeviceInterfaceState(&Ext->ThermalInterface, FALSE);
                RtlFreeUnicodeString(&Ext->ThermalInterface);
            }
            if (Ext->SymlinkCreated)
            {
                RtlInitUnicodeString(&SymName, PS4ICC_SYMLINK_NAME);
                IoDeleteSymbolicLink(&SymName);
                Ext->SymlinkCreated = FALSE;
            }

            IoReleaseRemoveLockAndWait(&Ext->RemoveLock, Irp);

            Ps4ReleaseHardware(Ext);

            if (Ext->BlinkWorkItem)
            {
                IoFreeWorkItem(Ext->BlinkWorkItem);
                Ext->BlinkWorkItem = NULL;
            }

            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Ext->LowerDevice, Irp);
            IoDetachDevice(Ext->LowerDevice);
            IoDeleteDevice(DeviceObject);
            return Status;
        }

        default:
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Ext->LowerDevice, Irp);
            IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
            return Status;
    }
}

static NTSTATUS NTAPI
Ps4Power(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PPS4ICC_EXTENSION Ext = (PPS4ICC_EXTENSION)DeviceObject->DeviceExtension;
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&Ext->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        PoStartNextPowerIrp(Irp);
        Irp->IoStatus.Status = Status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    Status = PoCallDriver(Ext->LowerDevice, Irp);
    IoReleaseRemoveLock(&Ext->RemoveLock, Irp);
    return Status;
}

static NTSTATUS NTAPI
Ps4AddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    UNICODE_STRING DevName;
    PDEVICE_OBJECT DeviceObject = NULL;
    PPS4ICC_EXTENSION Ext;
    NTSTATUS Status;

    RtlInitUnicodeString(&DevName, PS4ICC_DEVICE_NAME);
    Status = IoCreateDevice(DriverObject,
                            sizeof(PS4ICC_EXTENSION),
                            &DevName,
                            FILE_DEVICE_PS4ICC,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Ext = (PPS4ICC_EXTENSION)DeviceObject->DeviceExtension;
    RtlZeroMemory(Ext, sizeof(*Ext));
    Ext->Self = DeviceObject;
    Ext->PhysicalDevice = PhysicalDeviceObject;
    IoInitializeRemoveLock(&Ext->RemoveLock, '4ISP', 0, 0);
    KeInitializeMutex(&Ext->Lock, 0);
    KeInitializeTimer(&Ext->BlinkTimer);
    KeInitializeDpc(&Ext->BlinkDpc, Ps4BlinkDpcRoutine, Ext);
    KeInitializeEvent(&Ext->BlinkIdleEvent, NotificationEvent, TRUE);
    Ext->BlinkWorkItem = IoAllocateWorkItem(DeviceObject);
    if (!Ext->BlinkWorkItem)
    {
        IoDeleteDevice(DeviceObject);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Ext->LowerDevice = IoAttachDeviceToDeviceStack(DeviceObject, PhysicalDeviceObject);
    if (!Ext->LowerDevice)
    {
        IoFreeWorkItem(Ext->BlinkWorkItem);
        IoDeleteDevice(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }

    DeviceObject->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static VOID NTAPI
Ps4Unload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->DriverExtension->AddDevice = Ps4AddDevice;
    DriverObject->DriverUnload = Ps4Unload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = Ps4CreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = Ps4CreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = Ps4DeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = Ps4IccInternalDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = Ps4Pnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = Ps4Power;
    DriverObject->MajorFunction[IRP_MJ_SHUTDOWN] = Ps4Shutdown;

    return STATUS_SUCCESS;
}
