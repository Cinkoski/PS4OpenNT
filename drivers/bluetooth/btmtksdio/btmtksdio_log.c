/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Bluetooth transport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Milestone logger: DbgPrint and direct PS4 southbridge COM1 UART
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 */

#include "btmtksdio.h"
#include <stdarg.h>

#define PS4_PCIE_DEVICE         0x14
#define PS4_PCIE_FUNCTION       4
#define PS4_AEOLIA_PCIE_ID      0x909F104DUL
#define PS4_AEOLIA_SPM_ID       0x90A4104DUL
#define PS4_BELIZE_PCIE_ID      0x90B1104DUL
#define PS4_BAIKAL_PCIE_ID      0x90DB104DUL
#define PS4_UART_OFFSET         0x10E000ULL
#define PS4_UART_SIZE           0x20UL
#define PS4_UART_CHAR_WAIT_US   1000UL
#define PS4_UART_MAX_WAIT_US    16000UL
#define PS4_UART_LOCK_NAME      L"\\Ps4UartLogLock"
#define PS4_UART_LOCK_TIMEOUT   (-25LL * 10000LL) /* 25 ms */

static volatile ULONG *g_BtmtkUart = NULL;
static PKEVENT g_BtmtkUartCrossLock = NULL;
static HANDLE g_BtmtkUartCrossLockHandle = NULL;
static volatile LONG g_BtmtkUartState = 0; /* 0=uninit, 1=probing, 2=done */
static KSPIN_LOCK g_BtmtkUartLock;
static volatile LONG g_BtmtkLockInit = 0; /* 0=uninit, 1=initing, 2=ready */

static
VOID
BtmtkEnsureLockInit(VOID)
{
    if (InterlockedCompareExchange(&g_BtmtkLockInit, 1, 0) == 0)
    {
        KeInitializeSpinLock(&g_BtmtkUartLock);
        InterlockedExchange(&g_BtmtkLockInit, 2);
    }
    else
    {
        while (InterlockedCompareExchange(&g_BtmtkLockInit, 2, 2) != 2)
            KeStallExecutionProcessor(1);
    }
}

static
VOID
BtmtkUartProbe(VOID)
{
    PCI_SLOT_NUMBER Slot;
    PHYSICAL_ADDRESS Address;
    ULONG Id = 0, Low = 0, High = 0;
    volatile ULONG *Mapped;
    KIRQL OldIrql;

    if (InterlockedCompareExchange(&g_BtmtkUartState, 1, 0) != 0)
        return;

    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = PS4_PCIE_DEVICE;
    Slot.u.bits.FunctionNumber = PS4_PCIE_FUNCTION;
    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG,
                              &Id, 0, sizeof(Id)) != sizeof(Id) ||
        (Id != PS4_BAIKAL_PCIE_ID && Id != PS4_BELIZE_PCIE_ID &&
         Id != PS4_AEOLIA_PCIE_ID && Id != PS4_AEOLIA_SPM_ID))
    {
        InterlockedExchange(&g_BtmtkUartState, 2);
        return;
    }

    if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG,
                              &Low, 0x18, sizeof(Low)) != sizeof(Low) ||
        (Low & 1UL) != 0)
    {
        InterlockedExchange(&g_BtmtkUartState, 2);
        return;
    }

    if (((Low >> 1) & 3UL) == 2UL)
    {
        if (HalGetBusDataByOffset(PCIConfiguration, 0, Slot.u.AsULONG,
                                  &High, 0x1C, sizeof(High)) != sizeof(High))
        {
            InterlockedExchange(&g_BtmtkUartState, 2);
            return;
        }
    }

    Address.QuadPart = ((ULONG64)High << 32) | (ULONG64)(Low & ~0xFUL);
    if (Address.QuadPart >= 0x100000ULL)
    {
        Address.QuadPart += PS4_UART_OFFSET;
        Mapped = (volatile ULONG *)MmMapIoSpace(Address, PS4_UART_SIZE, MmNonCached);
        if (Mapped != NULL)
        {
            UNICODE_STRING LockName;

            RtlInitUnicodeString(&LockName, PS4_UART_LOCK_NAME);
            g_BtmtkUartCrossLock = IoCreateSynchronizationEvent(&LockName,
                                                                &g_BtmtkUartCrossLockHandle);

            BtmtkEnsureLockInit();
            KeAcquireSpinLock(&g_BtmtkUartLock, &OldIrql);
            g_BtmtkUart = Mapped;
            KeReleaseSpinLock(&g_BtmtkUartLock, OldIrql);
        }
    }

    InterlockedExchange(&g_BtmtkUartState, 2);
}

static
VOID
BtmtkUartWrite(
    _In_z_ PCSTR String)
{
    PKEVENT CrossLock = g_BtmtkUartCrossLock;
    BOOLEAN CrossLocked = FALSE;
    volatile ULONG *Uart;
    KIRQL OldIrql;
    ULONG Wait;
    ULONG TotalWaitUs = 0;

    if (InterlockedCompareExchange(&g_BtmtkLockInit, 2, 2) != 2)
        return;

    if (CrossLock != NULL)
    {
        LARGE_INTEGER Timeout;

        Timeout.QuadPart = PS4_UART_LOCK_TIMEOUT;
        CrossLocked = (KeWaitForSingleObject(CrossLock, Executive, KernelMode,
                                             FALSE, &Timeout) == STATUS_SUCCESS);
    }

    KeAcquireSpinLock(&g_BtmtkUartLock, &OldIrql);
    Uart = g_BtmtkUart;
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
    }
Done:
    KeReleaseSpinLock(&g_BtmtkUartLock, OldIrql);

    if (CrossLocked)
        KeSetEvent(CrossLock, IO_NO_INCREMENT, FALSE);
}

VOID
__cdecl
BtmtkLog(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    CHAR Line[256];
    va_list Args;
    size_t Length;

    RtlCopyMemory(Line, "btmtksdio: ", 11);
    va_start(Args, Format);
    RtlStringCbVPrintfA(Line + 11, sizeof(Line) - 11, Format, Args);
    va_end(Args);
    Line[sizeof(Line) - 2] = '\0';
    if (!NT_SUCCESS(RtlStringCbLengthA(Line, sizeof(Line) - 1, &Length)))
        Length = 0;
    if (Length == 0 || Line[Length - 1] != '\n')
    {
        Line[Length++] = '\n';
        Line[Length] = '\0';
    }

    DbgPrint("%s", Line);

    if (KD_DEBUGGER_ENABLED || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;

    if (InterlockedCompareExchange(&g_BtmtkUartState, 0, 0) == 0)
        BtmtkUartProbe();

    if (InterlockedCompareExchange(&g_BtmtkUartState, 2, 2) == 2)
        BtmtkUartWrite(Line);
}

VOID
BtmtkLogCleanup(VOID)
{
    volatile ULONG *UartToUnmap = NULL;
    HANDLE LockToClose = NULL;
    KIRQL OldIrql;

    if (InterlockedCompareExchange(&g_BtmtkLockInit, 2, 2) == 2)
    {
        KeAcquireSpinLock(&g_BtmtkUartLock, &OldIrql);
        UartToUnmap = g_BtmtkUart;
        g_BtmtkUart = NULL;
        KeReleaseSpinLock(&g_BtmtkUartLock, OldIrql);
    }

    InterlockedExchange(&g_BtmtkUartState, 0);

    if (UartToUnmap != NULL)
        MmUnmapIoSpace((PVOID)UartToUnmap, PS4_UART_SIZE);

    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
    {
        LockToClose = g_BtmtkUartCrossLockHandle;
        g_BtmtkUartCrossLock = NULL;
        g_BtmtkUartCrossLockHandle = NULL;
        if (LockToClose != NULL)
            ZwClose(LockToClose);
    }
}
