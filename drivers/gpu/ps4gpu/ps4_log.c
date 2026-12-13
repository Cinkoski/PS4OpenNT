/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Direct PS4 southbridge UART + \SystemRoot\ps4gpu.log + KD fallback
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4_log.h"
#include <ntstrsafe.h>
#include <stdarg.h>

#define PS4_PCIE_DEVICE             0x14
#define PS4_PCIE_FUNCTION           4
#define PS4_AEOLIA_PCIE_ID          0x909F104DUL
#define PS4_BELIZE_PCIE_ID          0x90B1104DUL
#define PS4_BAIKAL_PCIE_ID          0x90DB104DUL
#define PS4_UART_OFFSET             0x10E000ULL
#define PS4_UART_SIZE               0x20UL
#define PS4_UART_CHAR_WAIT_US       1000UL
#define PS4_UART_MAX_WAIT_US        40000UL

#define PS4GPU_LOG_FILE             L"\\SystemRoot\\ps4gpu.log"
#define PS4GPU_LOG_OPEN_RETRY_100NS 10000000ULL /* 1 s between early-boot file open retries */
#define PS4GPU_EARLY_LOG_CAP        8192UL

extern ULONG_PTR NTSYSAPI KiBugCheckData[5];

static volatile ULONG *g_Ps4GpuUart = NULL;
static volatile LONG g_Ps4GpuUartState = 0; /* 0=uninit, 1=probing, 2=done */
static KSPIN_LOCK g_Ps4GpuUartLock;
static KMUTEX g_Ps4GpuFileMutex;
static volatile LONG g_Ps4GpuLockInit = 0;
static volatile LONG g_Ps4GpuVerbose = 0;

static HANDLE g_Ps4GpuLogFileHandle = NULL;
static BOOLEAN g_Ps4GpuLogFileCreated = FALSE;
static ULONGLONG g_Ps4GpuLogFileLastAttempt = 0;
static CHAR g_Ps4GpuEarlyBuf[PS4GPU_EARLY_LOG_CAP];
static ULONG g_Ps4GpuEarlyLen = 0;
static KBUGCHECK_CALLBACK_RECORD g_Ps4GpuBugCheckRecord;
static volatile LONG g_Ps4GpuBugCheckRegistered = 0;

static VOID
Ps4GpuEnsureLockInit(VOID)
{
    if (InterlockedCompareExchange(&g_Ps4GpuLockInit, 1, 0) == 0)
    {
        KeInitializeSpinLock(&g_Ps4GpuUartLock);
        KeInitializeMutex(&g_Ps4GpuFileMutex, 0);
        InterlockedExchange(&g_Ps4GpuLockInit, 2);
    }
    else
    {
        while (InterlockedCompareExchange(&g_Ps4GpuLockInit, 2, 2) != 2)
            KeStallExecutionProcessor(1);
    }
}

static VOID
Ps4GpuUartProbe(VOID)
{
    PCI_SLOT_NUMBER Slot;
    PHYSICAL_ADDRESS Address;
    ULONG Id = 0, Low = 0, High = 0;
    volatile ULONG *Mapped = NULL;
    KIRQL OldIrql;

    if (InterlockedCompareExchange(&g_Ps4GpuUartState, 1, 0) != 0)
        return;

    Ps4GpuEnsureLockInit();

    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = PS4_PCIE_DEVICE;
    Slot.u.bits.FunctionNumber = PS4_PCIE_FUNCTION;
    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Id, 0, sizeof(Id)) != sizeof(Id) ||
        (Id != PS4_BAIKAL_PCIE_ID && Id != PS4_BELIZE_PCIE_ID && Id != PS4_AEOLIA_PCIE_ID))
    {
        InterlockedExchange(&g_Ps4GpuUartState, 2);
        return;
    }

    HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &Low, 0x18, sizeof(Low));
    if ((Low & 1UL) != 0)
    {
        InterlockedExchange(&g_Ps4GpuUartState, 2);
        return;
    }
    if (((Low >> 1) & 3UL) == 2UL)
        HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG, &High, 0x1C, sizeof(High));

    Address.QuadPart = ((ULONG64)High << 32) | (ULONG64)(Low & ~0xFUL);
    if (Address.QuadPart >= 0x100000ULL)
    {
        Address.QuadPart += PS4_UART_OFFSET;
        Mapped = (volatile ULONG *)MmMapIoSpace(Address, PS4_UART_SIZE, MmNonCached);
        if (Mapped != NULL)
        {
            KeAcquireSpinLock(&g_Ps4GpuUartLock, &OldIrql);
            g_Ps4GpuUart = Mapped;
            KeReleaseSpinLock(&g_Ps4GpuUartLock, OldIrql);
        }
    }

    InterlockedExchange(&g_Ps4GpuUartState, 2);
}

static BOOLEAN
Ps4GpuUartWrite(
    _In_z_ PCSTR String)
{
    volatile ULONG *Uart;
    KIRQL OldIrql;
    ULONG Wait;
    ULONG TotalWaitUs = 0;
    BOOLEAN Delivered = FALSE;

    if (KeGetCurrentIrql() >= DISPATCH_LEVEL)
        return FALSE;

    Ps4GpuEnsureLockInit();
    KeAcquireSpinLock(&g_Ps4GpuUartLock, &OldIrql);
    Uart = g_Ps4GpuUart;
    if (Uart != NULL)
    {
        for (; *String != '\0'; String++)
        {
            if (*String == '\n')
            {
                for (Wait = 0; Wait < PS4_UART_CHAR_WAIT_US && !(Uart[5] & 0x20); Wait++)
                {
                    KeStallExecutionProcessor(1);
                    if (++TotalWaitUs >= PS4_UART_MAX_WAIT_US)
                        goto Done;
                }
                Uart[0] = '\r';
            }
            for (Wait = 0; Wait < PS4_UART_CHAR_WAIT_US && !(Uart[5] & 0x20); Wait++)
            {
                KeStallExecutionProcessor(1);
                if (++TotalWaitUs >= PS4_UART_MAX_WAIT_US)
                    goto Done;
            }
            Uart[0] = (UCHAR)*String;
        }
        Delivered = TRUE;
    }
Done:
    KeReleaseSpinLock(&g_Ps4GpuUartLock, OldIrql);
    return Delivered;
}

static VOID
Ps4GpuUartCrashWrite(
    _In_z_ PCSTR String)
{
    volatile ULONG *Uart = g_Ps4GpuUart;
    ULONG Wait;
    ULONG TotalWaitUs = 0;

    if (Uart == NULL)
        return;

    for (; *String != '\0'; String++)
    {
        for (Wait = 0; Wait < PS4_UART_CHAR_WAIT_US && !(Uart[5] & 0x20); Wait++)
        {
            KeStallExecutionProcessor(1);
            if (++TotalWaitUs >= PS4_UART_MAX_WAIT_US)
                return;
        }
        if (*String == '\n')
            Uart[0] = '\r';
        Uart[0] = (UCHAR)*String;
    }
}

static VOID
Ps4GpuUartCrashWriteHex(
    _In_ ULONG_PTR Value,
    _In_ ULONG Digits)
{
    static const CHAR Hex[] = "0123456789ABCDEF";
    CHAR Buffer[17];
    ULONG Index;

    if (Digits > 16)
        Digits = 16;
    for (Index = Digits; Index != 0; --Index)
    {
        Buffer[Index - 1] = Hex[Value & 0xFUL];
        Value >>= 4;
    }
    Buffer[Digits] = '\0';
    Ps4GpuUartCrashWrite(Buffer);
}

static VOID
NTAPI
Ps4GpuBugCheckCallback(
    _In_opt_ PVOID Buffer,
    _In_ ULONG Length)
{
    ULONG Index;

    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Length);
    Ps4GpuUartCrashWrite("\nPS4GPU BUGCHECK ");
    Ps4GpuUartCrashWriteHex(KiBugCheckData[0], 8);
    for (Index = 1; Index < 5; ++Index)
    {
        Ps4GpuUartCrashWrite(Index == 1 ? " (" : ", ");
        Ps4GpuUartCrashWriteHex(KiBugCheckData[Index],
                                sizeof(ULONG_PTR) * 2);
    }
    Ps4GpuUartCrashWrite(") built " __DATE__ " " __TIME__ "\n");
}

static VOID
Ps4GpuEarlyBufferAppend(
    _In_reads_bytes_(Length) PCSTR Data,
    _In_ ULONG Length)
{
    ULONG Room;

    if (g_Ps4GpuEarlyLen >= PS4GPU_EARLY_LOG_CAP || Length == 0)
        return;

    Room = PS4GPU_EARLY_LOG_CAP - g_Ps4GpuEarlyLen;
    if (Length > Room)
        Length = Room;

    RtlCopyMemory(g_Ps4GpuEarlyBuf + g_Ps4GpuEarlyLen, Data, Length);
    g_Ps4GpuEarlyLen += Length;
}

static VOID
Ps4GpuFileWrite(
    _In_reads_bytes_(Length) PCSTR String,
    _In_ ULONG Length)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Path;
    NTSTATUS Status;

    if (Length == 0 || KeGetCurrentIrql() != PASSIVE_LEVEL || KeAreAllApcsDisabled())
        return;

    Ps4GpuEnsureLockInit();
    KeWaitForSingleObject(&g_Ps4GpuFileMutex, Executive, KernelMode, FALSE, NULL);

    if (g_Ps4GpuLogFileHandle == NULL)
    {
        ULONGLONG Now = KeQueryInterruptTime();

        if (g_Ps4GpuLogFileLastAttempt != 0 &&
            Now - g_Ps4GpuLogFileLastAttempt < PS4GPU_LOG_OPEN_RETRY_100NS)
        {
            if (!g_Ps4GpuLogFileCreated)
                Ps4GpuEarlyBufferAppend(String, Length);
            KeReleaseMutex(&g_Ps4GpuFileMutex, FALSE);
            return;
        }
        g_Ps4GpuLogFileLastAttempt = Now;

        RtlInitUnicodeString(&Path, PS4GPU_LOG_FILE);
        InitializeObjectAttributes(&Attributes,
                                   &Path,
                                   OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                                   NULL,
                                   NULL);
        Status = ZwCreateFile(&g_Ps4GpuLogFileHandle,
                              (g_Ps4GpuLogFileCreated ? FILE_APPEND_DATA : GENERIC_WRITE) | SYNCHRONIZE,
                              &Attributes,
                              &IoStatus,
                              NULL,
                              FILE_ATTRIBUTE_NORMAL,
                              FILE_SHARE_READ,
                              g_Ps4GpuLogFileCreated ? FILE_OPEN_IF : FILE_OVERWRITE_IF,
                              FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                              NULL,
                              0);
        if (!NT_SUCCESS(Status))
        {
            g_Ps4GpuLogFileHandle = NULL;
            if (!g_Ps4GpuLogFileCreated)
                Ps4GpuEarlyBufferAppend(String, Length);
            KeReleaseMutex(&g_Ps4GpuFileMutex, FALSE);
            return;
        }
        g_Ps4GpuLogFileCreated = TRUE;

        if (g_Ps4GpuEarlyLen > 0)
        {
            (VOID)ZwWriteFile(g_Ps4GpuLogFileHandle,
                              NULL,
                              NULL,
                              NULL,
                              &IoStatus,
                              g_Ps4GpuEarlyBuf,
                              g_Ps4GpuEarlyLen,
                              NULL,
                              NULL);
            g_Ps4GpuEarlyLen = 0;
        }
    }

    Status = ZwWriteFile(g_Ps4GpuLogFileHandle,
                         NULL,
                         NULL,
                         NULL,
                         &IoStatus,
                         (PVOID)String,
                         Length,
                         NULL,
                         NULL);
    if (!NT_SUCCESS(Status))
    {
        ZwClose(g_Ps4GpuLogFileHandle);
        g_Ps4GpuLogFileHandle = NULL;
    }

    KeReleaseMutex(&g_Ps4GpuFileMutex, FALSE);
}

VOID
Ps4GpuLogSetVerbose(_In_ BOOLEAN Enabled)
{
    InterlockedExchange(&g_Ps4GpuVerbose, Enabled != FALSE);
}

BOOLEAN
Ps4GpuLogTraceEnabled(VOID)
{
    return InterlockedCompareExchange(&g_Ps4GpuVerbose, 0, 0) != 0;
}

VOID
Ps4GpuLogInitialize(VOID)
{
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;

    Ps4GpuEnsureLockInit();
    if (InterlockedCompareExchange(&g_Ps4GpuUartState, 0, 0) == 0)
        Ps4GpuUartProbe();
    if (g_Ps4GpuUart != NULL &&
        InterlockedCompareExchange(&g_Ps4GpuBugCheckRegistered, 1, 0) == 0 &&
        !KeRegisterBugCheckCallback(&g_Ps4GpuBugCheckRecord,
                                    Ps4GpuBugCheckCallback,
                                    NULL,
                                    0,
                                    (PUCHAR)"PS4GPU"))
    {
        InterlockedExchange(&g_Ps4GpuBugCheckRegistered, 0);
    }
}

VOID
__cdecl
Ps4GpuLog(
    _In_ PS4_GPU_LOG_LEVEL Level,
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    CHAR Line[384];
    va_list Args;
    size_t Length = 0;
    KIRQL Irql;
    BOOLEAN Serial, File, Delivered = FALSE;

    if (Level == Ps4GpuLogTrace && !Ps4GpuLogTraceEnabled())
        return;

    Irql = KeGetCurrentIrql();
    Serial = Level == Ps4GpuLogBoot || Level == Ps4GpuLogError;
    File = Irql == PASSIVE_LEVEL && !KeAreAllApcsDisabled();

    va_start(Args, Format);
    RtlStringCbVPrintfA(Line, sizeof(Line) - 1, Format, Args);
    va_end(Args);
    Line[sizeof(Line) - 2] = '\0';

    if (!NT_SUCCESS(RtlStringCbLengthA(Line, sizeof(Line) - 1, &Length)))
        Length = 0;
    if (Length == 0 || Line[Length - 1] != '\n')
    {
        Line[Length++] = '\n';
        Line[Length] = '\0';
    }

    /*
     * The PS4 southbridge UART is not COM1. Keep it for boot milestones and
     * errors; use KD as a fallback when a message has no safe PS4 sink.
     */
    if (Serial && Irql < DISPATCH_LEVEL)
    {
        if (Irql == PASSIVE_LEVEL &&
            InterlockedCompareExchange(&g_Ps4GpuUartState, 0, 0) == 0)
        {
            Ps4GpuUartProbe();
        }
        if (InterlockedCompareExchange(&g_Ps4GpuUartState, 2, 2) == 2)
            Delivered = Ps4GpuUartWrite(Line);
    }

    if ((Serial && !Delivered) || (!Serial && !File))
    {
        DbgPrintEx(DPFLTR_IHVVIDEO_ID,
                   Level == Ps4GpuLogError ? DPFLTR_ERROR_LEVEL : DPFLTR_INFO_LEVEL,
                   "%s", Line);
    }

    if (File)
        Ps4GpuFileWrite(Line, (ULONG)Length);
}

VOID
Ps4GpuLogCleanup(VOID)
{
    volatile ULONG *UartToUnmap = NULL;
    HANDLE FileToClose = NULL;
    KIRQL OldIrql;

    if (InterlockedCompareExchange(&g_Ps4GpuLockInit, 2, 2) != 2)
        return;

    if (InterlockedCompareExchange(&g_Ps4GpuBugCheckRegistered, 0, 0) != 0)
    {
        (VOID)KeDeregisterBugCheckCallback(&g_Ps4GpuBugCheckRecord);
        InterlockedExchange(&g_Ps4GpuBugCheckRegistered, 0);
    }

    while (InterlockedCompareExchange(&g_Ps4GpuUartState, 1, 1) == 1)
        KeStallExecutionProcessor(10);

    KeAcquireSpinLock(&g_Ps4GpuUartLock, &OldIrql);
    UartToUnmap = g_Ps4GpuUart;
    g_Ps4GpuUart = NULL;
    KeReleaseSpinLock(&g_Ps4GpuUartLock, OldIrql);

    InterlockedExchange(&g_Ps4GpuUartState, 0);

    if (UartToUnmap != NULL)
        MmUnmapIoSpace((PVOID)UartToUnmap, PS4_UART_SIZE);

    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
    {
        KeWaitForSingleObject(&g_Ps4GpuFileMutex, Executive, KernelMode, FALSE, NULL);
        FileToClose = g_Ps4GpuLogFileHandle;
        g_Ps4GpuLogFileHandle = NULL;
        KeReleaseMutex(&g_Ps4GpuFileMutex, FALSE);

        if (FileToClose != NULL)
            ZwClose(FileToClose);
    }
}
