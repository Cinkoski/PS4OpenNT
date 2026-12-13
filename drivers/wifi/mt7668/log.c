/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Bring-up log: debugger, PS4 southbridge UART, \SystemRoot\mt7668.log
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 */

#include "mt7668.h"

#define MT_LOG_FILE             L"\\SystemRoot\\mt7668.log"
#define PS4_UART_LOCK_NAME      L"\\Ps4UartLogLock"
#define PS4_BPCIE_DEVICE        0x14
#define PS4_BPCIE_FUNCTION      4
#define PS4_AEOLIA_PCIE_ID      0x909F104DUL
#define PS4_AEOLIA_SPM_ID       0x90A4104DUL
#define PS4_BELIZE_PCIE_ID      0x90B1104DUL
#define PS4_BAIKAL_PCIE_ID      0x90DB104DUL
#define PS4_UART_OFFSET         0x10E000ULL
#define PS4_UART_SIZE           0x20UL
#define PS4_UART_CHAR_WAIT_US   1000UL
#define PS4_UART_MAX_WAIT_US    16000UL
#define PS4_UART_LOCK_TIMEOUT   (-25LL * 10000LL) /* 25 ms */
#define MT_LOG_OPEN_RETRY_100NS 10000000ULL /* 1 s between early-boot file open retries */

static KSPIN_LOCK MtLogLock;
static KMUTEX MtLogFileMutex;
static volatile ULONG *MtUart;
static PKEVENT MtUartCrossLock;
static HANDLE MtUartCrossLockHandle;
static BOOLEAN MtUartProbed;
static HANDLE MtLogFileHandle;
static BOOLEAN MtLogFileCreated;
static ULONGLONG MtLogFileLastAttempt;
static BOOLEAN MtLogInitialized;

static
VOID
MtUartProbe(VOID)
{
    PCI_SLOT_NUMBER Slot;
    PHYSICAL_ADDRESS Address;
    UNICODE_STRING LockName;
    ULONG Id = 0, Low = 0, High = 0;
    volatile ULONG *Mapped;
    KIRQL OldIrql;

    if (MtUartProbed)
        return;
    MtUartProbed = TRUE;

    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = PS4_BPCIE_DEVICE;
    Slot.u.bits.FunctionNumber = PS4_BPCIE_FUNCTION;
    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Id, 0, sizeof(Id)) != sizeof(Id) ||
        (Id != PS4_BAIKAL_PCIE_ID && Id != PS4_BELIZE_PCIE_ID &&
         Id != PS4_AEOLIA_PCIE_ID && Id != PS4_AEOLIA_SPM_ID))
        return;

    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Low, 0x18, sizeof(Low)) != sizeof(Low) ||
        (Low & 1UL) != 0)
        return;
    if (((Low >> 1) & 3UL) == 2UL)
    {
        if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &High, 0x1C, sizeof(High)) != sizeof(High))
            return;
    }

    Address.QuadPart = ((ULONG64)High << 32) | (ULONG64)(Low & ~0xFUL);
    if (Address.QuadPart < 0x100000ULL)
        return;
    Address.QuadPart += PS4_UART_OFFSET;
    Mapped = MmMapIoSpace(Address, PS4_UART_SIZE, MmNonCached);
    if (Mapped)
    {
        RtlInitUnicodeString(&LockName, PS4_UART_LOCK_NAME);
        MtUartCrossLock = IoCreateSynchronizationEvent(&LockName, &MtUartCrossLockHandle);

        KeAcquireSpinLock(&MtLogLock, &OldIrql);
        MtUart = Mapped;
        KeReleaseSpinLock(&MtLogLock, OldIrql);
    }
}

VOID
MtLogInit(VOID)
{
    if (MtLogInitialized)
        return;

    KeInitializeSpinLock(&MtLogLock);
    KeInitializeMutex(&MtLogFileMutex, 0);
    MtUart = NULL;
    MtUartCrossLock = NULL;
    MtUartCrossLockHandle = NULL;
    MtUartProbed = FALSE;
    MtLogFileHandle = NULL;
    MtLogFileCreated = FALSE;
    MtLogFileLastAttempt = 0;
    MtLogInitialized = TRUE;

    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
        MtUartProbe();
}

VOID
MtLogCleanup(VOID)
{
    volatile ULONG *UartToUnmap;
    HANDLE LockToClose;
    HANDLE FileToClose;
    KIRQL OldIrql;

    if (!MtLogInitialized)
        return;

    MtLogInitialized = FALSE;

    KeAcquireSpinLock(&MtLogLock, &OldIrql);
    UartToUnmap = MtUart;
    MtUart = NULL;
    KeReleaseSpinLock(&MtLogLock, OldIrql);

    if (UartToUnmap)
        MmUnmapIoSpace((PVOID)UartToUnmap, PS4_UART_SIZE);

    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
    {
        LockToClose = MtUartCrossLockHandle;
        MtUartCrossLock = NULL;
        MtUartCrossLockHandle = NULL;
        if (LockToClose)
            ZwClose(LockToClose);

        KeWaitForSingleObject(&MtLogFileMutex, Executive, KernelMode, FALSE, NULL);
        FileToClose = MtLogFileHandle;
        MtLogFileHandle = NULL;
        KeReleaseMutex(&MtLogFileMutex, FALSE);

        if (FileToClose)
            ZwClose(FileToClose);
    }
}

static
VOID
MtUartWrite(
    _In_z_ PCSTR String)
{
    PKEVENT CrossLock = MtUartCrossLock;
    BOOLEAN CrossLocked = FALSE;
    ULONG Wait;
    ULONG TotalWaitUs = 0;
    KIRQL OldIrql;

    if (KD_DEBUGGER_ENABLED || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;

    if (CrossLock)
    {
        LARGE_INTEGER Timeout;

        Timeout.QuadPart = PS4_UART_LOCK_TIMEOUT;
        CrossLocked = (KeWaitForSingleObject(CrossLock, Executive, KernelMode, FALSE, &Timeout) == STATUS_SUCCESS);
    }

    KeAcquireSpinLock(&MtLogLock, &OldIrql);
    if (MtUart)
    {
        for (; *String; String++)
        {
            if (*String == '\n')
            {
                for (Wait = 0; Wait < PS4_UART_CHAR_WAIT_US && !(MtUart[5] & 0x20); Wait++)
                {
                    KeStallExecutionProcessor(1);
                    if (++TotalWaitUs >= PS4_UART_MAX_WAIT_US)
                        goto Done;
                }
                MtUart[0] = '\r';
            }
            for (Wait = 0; Wait < PS4_UART_CHAR_WAIT_US && !(MtUart[5] & 0x20); Wait++)
            {
                KeStallExecutionProcessor(1);
                if (++TotalWaitUs >= PS4_UART_MAX_WAIT_US)
                    goto Done;
            }
            MtUart[0] = (UCHAR)*String;
        }
    }
Done:
    KeReleaseSpinLock(&MtLogLock, OldIrql);

    if (CrossLocked)
        KeSetEvent(CrossLock, IO_NO_INCREMENT, FALSE);
}

static
VOID
MtFileWrite(
    _In_z_ PCSTR String,
    _In_ ULONG Length)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Path;
    NTSTATUS Status;

    KeWaitForSingleObject(&MtLogFileMutex, Executive, KernelMode, FALSE, NULL);

    if (!MtLogFileHandle)
    {
        ULONGLONG Now = KeQueryInterruptTime();

        if (MtLogFileLastAttempt != 0 && Now - MtLogFileLastAttempt < MT_LOG_OPEN_RETRY_100NS)
        {
            KeReleaseMutex(&MtLogFileMutex, FALSE);
            return;
        }
        MtLogFileLastAttempt = Now;

        RtlInitUnicodeString(&Path, MT_LOG_FILE);
        InitializeObjectAttributes(&Attributes, &Path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        Status = ZwCreateFile(&MtLogFileHandle,
                              (MtLogFileCreated ? FILE_APPEND_DATA : GENERIC_WRITE) | SYNCHRONIZE,
                              &Attributes,
                              &IoStatus,
                              NULL,
                              FILE_ATTRIBUTE_NORMAL,
                              FILE_SHARE_READ,
                              MtLogFileCreated ? FILE_OPEN_IF : FILE_OVERWRITE_IF,
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                              NULL,
                              0);
        if (!NT_SUCCESS(Status))
        {
            MtLogFileHandle = NULL;
            KeReleaseMutex(&MtLogFileMutex, FALSE);
            return;
        }
        MtLogFileCreated = TRUE;
    }

    Status = ZwWriteFile(MtLogFileHandle, NULL, NULL, NULL, &IoStatus, (PVOID)String, Length, NULL, NULL);
    if (!NT_SUCCESS(Status))
    {
        ZwClose(MtLogFileHandle);
        MtLogFileHandle = NULL;
    }

    KeReleaseMutex(&MtLogFileMutex, FALSE);
}

VOID
__cdecl
MtLog(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    CHAR Line[256];
    va_list Arguments;
    size_t Length;
    KIRQL Irql;

    RtlCopyMemory(Line, "mt7668: ", 8);
    va_start(Arguments, Format);
    RtlStringCbVPrintfA(Line + 8, sizeof(Line) - 8, Format, Arguments);
    va_end(Arguments);
    Line[sizeof(Line) - 2] = 0;
    if (!NT_SUCCESS(RtlStringCbLengthA(Line, sizeof(Line), &Length)))
        Length = 0;
    if (Length == 0 || Line[Length - 1] != '\n')
    {
        Line[Length++] = '\n';
        Line[Length] = 0;
    }

    DbgPrint("%s", Line);

    if (!MtLogInitialized)
        return;

    Irql = KeGetCurrentIrql();
    if (Irql >= DISPATCH_LEVEL)
        return;

    MtUartWrite(Line);
    if (Irql == PASSIVE_LEVEL)
        MtFileWrite(Line, (ULONG)Length);
}
