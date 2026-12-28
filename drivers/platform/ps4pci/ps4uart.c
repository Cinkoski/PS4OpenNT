/*
 * PROJECT:     LiberNT PCI bus driver
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     PlayStation 4 debug log: copies kernel debug prints to the UART
 *
 * The southbridge has an 8250 with 32-bit registers, already set up by the
 * firmware and used by the boot stub. No debugger has to be enabled. The load
 * option KDGPUONLY=1 lets only prints of the display drivers through, and
 * everything once the system has crashed.
 *
 * Prints from before this driver loads are not on the UART. The HAL writes its
 * own few messages there directly: before this driver loads, and when it
 * resets the console with every other processor frozen. The GPU, SDIO and
 * wireless drivers also write directly, each with a lock of its own, so their
 * lines can mix with these.
 */

#include "pci.h"
#include <ndk/ketypes.h>

#define NDEBUG
#include <debug.h>

#define PS4_GLUE_SLOT           (0x14 | (4 << 5)) /* 0:20.4 */
#define PS4_BAIKAL_GLUE_ID      0x90DB104DUL
#define PS4_BAIKAL_UART_OFFSET  0x10E000ULL       /* in BAR2 */
#define PS4_AEOLIA_UART         0xD0340000ULL     /* Belize too */
#define PS4_UART_SIZE           0x20
#define PS4_UART_THR            0
#define PS4_UART_LSR            5
#define PS4_UART_LSR_THRE       0x20
#define PS4_UART_CHAR_WAIT_US   10000
#define PS4_UART_LOCK_WAIT_US   20000

static volatile ULONG *PciPs4Uart;
static BOOLEAN PciPs4UartGpuOnly;
static PVOID volatile PciPs4UartOwner; /* the printing thread */

/* The last KDGPUONLY= counts, as a whole word that is exactly KDGPUONLY=1 */
BOOLEAN
PciPs4IsGpuOnlyLog(
    _In_ PCUNICODE_STRING Options)
{
    static const WCHAR Option[] = L"KDGPUONLY=";
    const ULONG NameLength = RTL_NUMBER_OF(Option) - 1;
    const ULONG Count = Options->Length / sizeof(WCHAR);
    PCWSTR Text = Options->Buffer;
    ULONG Start, End;
    BOOLEAN Enabled = FALSE;

    for (Start = 0; Start < Count; Start = End + 1)
    {
        for (End = Start; End < Count; End++)
        {
            if (Text[End] == L' ' || Text[End] == L'\t' || Text[End] == L'/' || Text[End] == UNICODE_NULL)
                break;
        }
        if (End - Start >= NameLength && !_wcsnicmp(Text + Start, Option, NameLength))
            Enabled = (End - Start == NameLength + 1 && Text[Start + NameLength] == L'1');
    }
    return Enabled;
}

static
BOOLEAN
PciPs4UartPutChar(
    _In_ UCHAR Character)
{
    ULONG Wait;

    for (Wait = 0; !(PciPs4Uart[PS4_UART_LSR] & PS4_UART_LSR_THRE); Wait++)
    {
        if (Wait == PS4_UART_CHAR_WAIT_US)
            return FALSE;
        KeStallExecutionProcessor(1);
    }
    PciPs4Uart[PS4_UART_THR] = Character;
    return TRUE;
}

/*
 * Runs at the IRQL of whoever prints, up to HIGH_LEVEL, so it takes no kernel
 * lock and prints nothing itself. The owner is a thread, not a processor: a
 * printing thread can be preempted and moved. An interrupt that prints over
 * its own thread goes through instead of waiting for it, and a waiter gives up
 * after a while, as the owner may be frozen. Lines can then mix.
 */
static
VOID
NTAPI
PciPs4UartPrint(
    _In_ PSTRING Output,
    _In_ ULONG ComponentId,
    _In_ ULONG Level)
{
    const BOOLEAN Crashed = KiBugCheckData[0] != 0;
    PVOID Me = KeGetCurrentThread();
    BOOLEAN Acquired = FALSE;
    ULONG Index, Wait;

    UNREFERENCED_PARAMETER(Level);

    if (PciPs4UartGpuOnly && ComponentId != DPFLTR_IHVVIDEO_ID && !Crashed)
        return;
    if (!Output || !Output->Buffer)
        return;

    if (!Crashed && PciPs4UartOwner != Me)
    {
        for (Wait = 0; Wait < PS4_UART_LOCK_WAIT_US; Wait++)
        {
            Acquired = InterlockedCompareExchangePointer(&PciPs4UartOwner, Me, NULL) == NULL;
            if (Acquired)
                break;
            KeStallExecutionProcessor(1);
        }
    }

    for (Index = 0; Index < Output->Length; Index++)
    {
        const UCHAR Character = (UCHAR)Output->Buffer[Index];

        if (Character == '\n' && (Index == 0 || Output->Buffer[Index - 1] != '\r') &&
            !PciPs4UartPutChar('\r'))
        {
            break;
        }
        /* A transmitter that is stuck must not hold up the system for every character */
        if (!PciPs4UartPutChar(Character))
            break;
    }

    if (Acquired)
        InterlockedExchangePointer(&PciPs4UartOwner, NULL);
}

/* Physical address of the UART registers, 0 = none that can be reached */
static
CODE_SEG("INIT")
ULONG64
PciPs4LocateUart(VOID)
{
    ULONG Id = PciPs4SouthbridgeId();
    ULONG Command = 0, Bar[2] = {0, 0};

    if (Id == 0)
        return 0;
    HalGetBusDataByOffset(PCIConfiguration, 0, PS4_GLUE_SLOT, &Command,
                          FIELD_OFFSET(PCI_COMMON_CONFIG, Command), sizeof(USHORT));
    if (!(Command & PCI_ENABLE_MEMORY_SPACE))
        return 0;
    if (Id != PS4_BAIKAL_GLUE_ID)
        return PS4_AEOLIA_UART;

    HalGetBusDataByOffset(PCIConfiguration, 0, PS4_GLUE_SLOT, Bar,
                          FIELD_OFFSET(PCI_COMMON_CONFIG, u.type0.BaseAddresses[2]), sizeof(Bar));
    if (Bar[0] & PCI_ADDRESS_IO_SPACE)
        return 0;
    if ((Bar[0] & PCI_ADDRESS_MEMORY_TYPE_MASK) != PCI_TYPE_64BIT)
        Bar[1] = 0;
    Bar[0] &= PCI_ADDRESS_MEMORY_ADDRESS_MASK;
    if (Bar[0] == 0 && Bar[1] == 0)
        return 0;
    return (((ULONG64)Bar[1] << 32) | Bar[0]) + PS4_BAIKAL_UART_OFFSET;
}

CODE_SEG("INIT")
VOID
PciPs4StartUartLog(
    _In_ BOOLEAN GpuOnly)
{
    PHYSICAL_ADDRESS Address;
    NTSTATUS Status;

    Address.QuadPart = PciPs4LocateUart();
    if (Address.QuadPart == 0)
        return;

    PciPs4Uart = MmMapIoSpace(Address, PS4_UART_SIZE, MmNonCached);
    if (!PciPs4Uart)
    {
        DPRINT1("PCI: cannot map the PS4 UART at 0x%I64x\n", Address.QuadPart);
        return;
    }

    PciPs4UartGpuOnly = GpuOnly;
    Status = DbgSetDebugPrintCallback(PciPs4UartPrint, TRUE);
    DPRINT1("PCI: debug prints go to the PS4 UART at 0x%I64x (0x%08lx)\n", Address.QuadPart, Status);
}

/* The mapping stays: another processor may be printing */
VOID
PciPs4StopUartLog(VOID)
{
    if (PciPs4Uart)
        DbgSetDebugPrintCallback(PciPs4UartPrint, FALSE);
}
