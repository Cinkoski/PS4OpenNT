/*
 * PROJECT:     LiberNT PCI bus driver
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     PlayStation 4 (Sony Baikal southbridge) config space view
 *
 * The Baikal southbridge (104D:90DB at 0:14.4) answers config cycles of
 * every device number on bus 0 with its own functions, so 0:3.x .. 0:1F.x
 * (and any free function of 0:0/0:1) repeat the 0:14.x functions. Those
 * aliases are reported as absent.
 *
 * Its USB function 0:14.7 (104D:90DE, class 08/80/07) holds two xHCI
 * controllers (BAR0/1 and BAR4/5, 64-bit) and AHCI (BAR2/3); interrupts
 * only reach the CPU as an MSI demultiplexed by the southbridge glue. Both
 * controllers are shown as plain xHCI functions (0C/03/30) with one BAR, no
 * capability list and no interrupt pin, so usbport runs them polled:
 *   0:14.7  xHCI controller 0, BAR0/1 of 0:14.7
 *   0:15.0  xHCI controller 1, its BAR0/1 are BAR4/5 of 0:14.7 (multifunction
 *           bit set so 0:15.1 is enumerated)
 *   0:15.1  AHCI controller (class 01/06/01), its BAR0/1 are BAR2/3 of 0:14.7
 *           (every config access is redirected to 0:14.7)
 * The three BAR pairs are disjoint and the command register is shared, so
 * the memory decode and bus master bits are kept set: stopping one controller
 * must not cut off the others.
 *
 * Built with PCI_PS4_TEST_QEMU_XHCI, the controller 0 view applies to
 * qemu-xhci (1B36:000D) instead, to exercise the polled path in QEMU, and
 * sdhci-pci (1B36:0007) reads as the Baikal SD host (104D:90DA, class 08/80).
 */

#include "pci.h"

#define NDEBUG
#include <debug.h>

#define PS4_SONY_VENDOR      0x104D
#define PS4_SB_DEVICE        0x14
#define PS4_SB_GLUE_FUNCTION 4
#define PS4_SB_GLUE_ID       0x90DB104DUL
#define PS4_AEOLIA_GLUE_ID   0x90A1104DUL
#define PS4_BELIZE_GLUE_ID   0x90CC104DUL
#define PS4_SB_XHCI_FUNCTION 7
#define PS4_SB_XHCI_ID       0x90DE104DUL
#define PS4_XHCI1_DEVICE     0x15
#define PS4_AHCI_FUNCTION    1
#define PS4_QEMU_XHCI_ID     0x000D1B36UL
#define PS4_QEMU_SDHCI_ID    0x00071B36UL

#define PS4_VIEW_NONE  0
#define PS4_VIEW_XHCI0 1
#define PS4_VIEW_XHCI1 2
#define PS4_VIEW_AHCI  3

static LONG PciPs4State; /* 0 unknown, 1 PS4, -1 other */
static volatile LONG PciPs4CommandState[3] = {-1, -1, -1};
#ifndef PCI_PS4_TEST_QEMU_XHCI
static volatile LONG PciPs4AliasProbed[8]; /* 256 bus-0 (dev,fn) slots */
static volatile LONG PciPs4AliasSony[8];
#endif

static ULONG
PciPs4RawId(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber)
{
    ULONG Id = MAXULONG;

    if (HalGetBusDataByOffset(PCIConfiguration, BusNumber, SlotNumber, &Id, 0, sizeof(Id)) != sizeof(Id))
        return MAXULONG;
    return Id;
}

static ULONG
PciPs4Slot(
    _In_ ULONG Device,
    _In_ ULONG Function)
{
    PCI_SLOT_NUMBER Slot;

    Slot.u.AsULONG = 0;
    Slot.u.bits.DeviceNumber = Device;
    Slot.u.bits.FunctionNumber = Function;
    return Slot.u.AsULONG;
}

/* For what all consoles share; the config space view is for Baikal alone */
ULONG
PciPs4SouthbridgeId(VOID)
{
    ULONG Id = PciPs4RawId(0, PciPs4Slot(PS4_SB_DEVICE, PS4_SB_GLUE_FUNCTION));

    return (Id == PS4_SB_GLUE_ID || Id == PS4_AEOLIA_GLUE_ID || Id == PS4_BELIZE_GLUE_ID) ? Id : 0;
}

#ifdef PCI_PS4_TEST_QEMU_XHCI
BOOLEAN
PciPs4ScanFunctions(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber)
{
    UNREFERENCED_PARAMETER(BusNumber);
    UNREFERENCED_PARAMETER(SlotNumber);
    return FALSE;
}
#else
static BOOLEAN
PciPs4IsPs4(VOID)
{
    LONG State = PciPs4State;

    if (State == 0)
    {
        State = (PciPs4RawId(0, PciPs4Slot(PS4_SB_DEVICE, PS4_SB_GLUE_FUNCTION)) == PS4_SB_GLUE_ID) ? 1 : -1;
        if (State > 0)
            DPRINT1("PCI: Sony Baikal southbridge at 0:14.4: aliases hidden, xHCI 0:14.7/0:15.0 and AHCI 0:15.1 (BAR2) polled\n");
        InterlockedExchange(&PciPs4State, State);
    }
    return State > 0;
}

BOOLEAN
PciPs4ScanFunctions(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber)
{
    PCI_SLOT_NUMBER Slot;

    Slot.u.AsULONG = SlotNumber;
    return BusNumber == 0 &&
           Slot.u.bits.DeviceNumber == PS4_SB_DEVICE &&
           Slot.u.bits.FunctionNumber == 0 &&
           PciPs4IsPs4() &&
           PciPs4RawId(0, PciPs4Slot(PS4_SB_DEVICE, PS4_SB_XHCI_FUNCTION)) == PS4_SB_XHCI_ID;
}

static BOOLEAN
PciPs4IsSonyAlias(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber,
    _In_reads_bytes_(Size) const VOID *Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Size)
{
    PCI_SLOT_NUMBER Slot;
    ULONG Index, Word;
    LONG Bit;
    BOOLEAN IsSony;

    Slot.u.AsULONG = SlotNumber;
    Index = ((ULONG)Slot.u.bits.DeviceNumber << 3) | (ULONG)Slot.u.bits.FunctionNumber;
    Word = Index >> 5;
    Bit = 1L << (Index & 31);

    if (PciPs4AliasProbed[Word] & Bit)
        return (PciPs4AliasSony[Word] & Bit) != 0;

    if (Offset == 0 && Size >= 2)
    {
        const UCHAR *Bytes = (const UCHAR *)Buffer;
        USHORT VendorId = (USHORT)((USHORT)Bytes[0] | ((USHORT)Bytes[1] << 8));
        IsSony = (VendorId == PS4_SONY_VENDOR);
    }
    else
    {
        IsSony = ((PciPs4RawId(BusNumber, SlotNumber) & 0xFFFF) == PS4_SONY_VENDOR);
    }

    if (IsSony)
        InterlockedOr(&PciPs4AliasSony[Word], Bit);
    InterlockedOr(&PciPs4AliasProbed[Word], Bit);
    return IsSony;
}
#endif

/* Which xHCI view a function is, and the function that really holds it */
static ULONG
PciPs4View(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber,
    _Out_ PULONG RealSlot)
{
    PCI_SLOT_NUMBER Slot;

    *RealSlot = SlotNumber;
    if (BusNumber != 0)
        return PS4_VIEW_NONE;
#ifdef PCI_PS4_TEST_QEMU_XHCI
    UNREFERENCED_PARAMETER(Slot);
    return PciPs4RawId(BusNumber, SlotNumber) == PS4_QEMU_XHCI_ID ? PS4_VIEW_XHCI0 : PS4_VIEW_NONE;
#else
    Slot.u.AsULONG = SlotNumber;
    if (Slot.u.bits.DeviceNumber == PS4_SB_DEVICE && Slot.u.bits.FunctionNumber == PS4_SB_XHCI_FUNCTION)
    {
        if (PciPs4IsPs4() && PciPs4RawId(0, SlotNumber) == PS4_SB_XHCI_ID)
            return PS4_VIEW_XHCI0;
    }
    else if (Slot.u.bits.DeviceNumber == PS4_XHCI1_DEVICE &&
             (Slot.u.bits.FunctionNumber == 0 || Slot.u.bits.FunctionNumber == PS4_AHCI_FUNCTION))
    {
        ULONG Xhci = PciPs4Slot(PS4_SB_DEVICE, PS4_SB_XHCI_FUNCTION);

        if (PciPs4IsPs4() && PciPs4RawId(0, Xhci) == PS4_SB_XHCI_ID)
        {
            *RealSlot = Xhci;
            return (Slot.u.bits.FunctionNumber == PS4_AHCI_FUNCTION) ? PS4_VIEW_AHCI : PS4_VIEW_XHCI1;
        }
    }
    return PS4_VIEW_NONE;
#endif
}

static USHORT
PciPs4GetCommand(
    _In_ ULONG View,
    _In_ ULONG RealSlot)
{
    LONG State = InterlockedCompareExchange(&PciPs4CommandState[View - 1], 0, 0);

    if (State < 0)
    {
        USHORT Command = 0;

        HalGetBusDataByOffset(PCIConfiguration, 0, RealSlot,
                              &Command, FIELD_OFFSET(PCI_COMMON_CONFIG, Command),
                              sizeof(Command));
        State = InterlockedCompareExchange(&PciPs4CommandState[View - 1],
                                           (LONG)Command, -1);
        if (State == -1)
            State = Command;
    }
    return (USHORT)State;
}

static USHORT
PciPs4SetCommand(
    _In_ ULONG View,
    _In_ ULONG RealSlot,
    _In_ USHORT Command)
{
    ULONG Index;
    USHORT Physical = 0;

    InterlockedExchange(&PciPs4CommandState[View - 1], (LONG)Command);
    for (Index = 0; Index < RTL_NUMBER_OF(PciPs4CommandState); ++Index)
    {
        LONG State = InterlockedCompareExchange(&PciPs4CommandState[Index], 0, 0);

        if (State < 0)
        {
            if (Index + 1 == PS4_VIEW_XHCI0)
                State = PciPs4GetCommand(Index + 1, RealSlot);
            else
                State = 0;
        }
        Physical |= (USHORT)State;
    }
    HalSetBusDataByOffset(PCIConfiguration, 0, RealSlot, &Physical,
                          FIELD_OFFSET(PCI_COMMON_CONFIG, Command), sizeof(Physical));
    return Physical;
}

/* Register of the real function behind a view register, or -1 if hidden */
static LONG
PciPs4MapReg(
    _In_ ULONG View,
    _In_ ULONG Reg)
{
    if (Reg >= 0x18 && Reg < 0x28)
        return -1;
    if (View == PS4_VIEW_XHCI1 && Reg >= 0x10 && Reg < 0x18)
        return Reg + 0x10;
    if (View == PS4_VIEW_AHCI && Reg >= 0x10 && Reg < 0x18)
        return Reg + 0x08;
    return Reg;
}

ULONG
PciPs4FilterRead(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber,
    _Inout_updates_bytes_(Size) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Size)
{
    PUCHAR Bytes = Buffer;
    UCHAR Bar[8];
    ULONG View, RealSlot, i;

    if (BusNumber != 0 || Size == 0)
        return Size;

    View = PciPs4View(BusNumber, SlotNumber, &RealSlot);
    if (View == PS4_VIEW_NONE)
    {
#ifndef PCI_PS4_TEST_QEMU_XHCI
        PCI_SLOT_NUMBER Slot;

        Slot.u.AsULONG = SlotNumber;
        if (Slot.u.bits.DeviceNumber != PS4_SB_DEVICE &&
            PciPs4IsPs4() &&
            PciPs4IsSonyAlias(BusNumber, SlotNumber, Buffer, Offset, Size))
        {
            RtlFillMemory(Buffer, Size, 0xFF);
        }
#else
        /* sdhci-pci shown with the Baikal SD host's IDs and class 08/80 */
        if (Offset < 0x0C && PciPs4RawId(BusNumber, SlotNumber) == PS4_QEMU_SDHCI_ID)
        {
            static const UCHAR Baikal[0x0C] = { 0x4D, 0x10, 0xDA, 0x90, 0, 0, 0, 0, 0, 0, 0x80, 0x08 };

            for (i = 0; i < Size && Offset + i < 0x0C; i++)
            {
                if (Offset + i < 0x04 || Offset + i >= 0x0A)
                    Bytes[i] = Baikal[Offset + i];
            }
        }
#endif
        return Size;
    }

    ULONG BarBase = (View == PS4_VIEW_AHCI) ? 0x18 : 0x20;

    Size = HalGetBusDataByOffset(PCIConfiguration, 0, RealSlot, Buffer, Offset, Size);
    if (View == PS4_VIEW_XHCI1 || View == PS4_VIEW_AHCI)
    {
        RtlFillMemory(Bar, sizeof(Bar), 0);
        if (Offset < 0x18 && Offset + Size > 0x10)
            HalGetBusDataByOffset(PCIConfiguration, 0, RealSlot, Bar, BarBase, sizeof(Bar));
    }

    for (i = 0; i < Size && Offset + i < PCI_COMMON_HDR_LENGTH; i++)
    {
        ULONG Reg = Offset + i;
        LONG Real = PciPs4MapReg(View, Reg);

        if (Reg == 0x04 || Reg == 0x05)
        {
            USHORT Command = PciPs4GetCommand(View, RealSlot);
            Bytes[i] = (UCHAR)(Command >> ((Reg - 0x04) * 8));
        }
        else if (Reg == 0x06)
            Bytes[i] &= ~PCI_STATUS_CAPABILITIES_LIST;
        else if (Reg == 0x09)
            Bytes[i] = (View == PS4_VIEW_AHCI) ? 0x01 : 0x30;
        else if (Reg == 0x0A)
            Bytes[i] = (View == PS4_VIEW_AHCI) ? PCI_SUBCLASS_MSC_AHCI_CTLR : PCI_SUBCLASS_SB_USB;
        else if (Reg == 0x0B)
            Bytes[i] = (View == PS4_VIEW_AHCI) ? PCI_CLASS_MASS_STORAGE_CTLR : PCI_CLASS_SERIAL_BUS_CTLR;
        else if (Reg == 0x0E && View == PS4_VIEW_XHCI1)
            Bytes[i] |= PCI_MULTIFUNCTION;
        else if (Reg == 0x0E && View == PS4_VIEW_AHCI)
            Bytes[i] &= ~PCI_MULTIFUNCTION;
        else if (Reg == 0x3C && View == PS4_VIEW_AHCI)
            Bytes[i] = 0xFF;
        else if (Real < 0 || Reg == 0x34 || Reg == 0x3D)
            Bytes[i] = 0;
        else if ((ULONG)Real != Reg)
            Bytes[i] = Bar[Real - BarBase];
    }
    return Size;
}

BOOLEAN
PciPs4FilterWrite(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length)
{
    const UCHAR *Bytes = Buffer;
    UCHAR Run[PCI_COMMON_HDR_LENGTH];
    ULONG View, RealSlot, i, RunStart = 0, RunLength = 0;
    USHORT Command;
    BOOLEAN CommandWrite = FALSE;

    if (BusNumber != 0 || Length == 0)
        return FALSE;
    View = PciPs4View(BusNumber, SlotNumber, &RealSlot);
    if (View == PS4_VIEW_NONE)
        return FALSE;

    /* Outside the header the second view goes to the same register of 0:14.7 */
    if (Offset >= PCI_COMMON_HDR_LENGTH)
    {
        if (View == PS4_VIEW_XHCI0)
            return FALSE;
        HalSetBusDataByOffset(PCIConfiguration, 0, RealSlot, Buffer, Offset, Length);
        return TRUE;
    }
    if (View == PS4_VIEW_XHCI0 && Offset > 0x04 && (Offset >= 0x28 || Offset + Length <= 0x18))
        return FALSE;

    if (Offset <= FIELD_OFFSET(PCI_COMMON_CONFIG, Command) + sizeof(Command) &&
        Offset + Length > FIELD_OFFSET(PCI_COMMON_CONFIG, Command))
    {
        Command = PciPs4GetCommand(View, RealSlot);
        for (i = 0; i < Length; ++i)
        {
            ULONG Reg = Offset + i;

            if (Reg == FIELD_OFFSET(PCI_COMMON_CONFIG, Command) ||
                Reg == FIELD_OFFSET(PCI_COMMON_CONFIG, Command) + 1)
            {
                ULONG Shift = (Reg - FIELD_OFFSET(PCI_COMMON_CONFIG, Command)) * 8;
                Command = (USHORT)((Command & ~(0xFF << Shift)) |
                                   ((USHORT)Bytes[i] << Shift));
                CommandWrite = TRUE;
            }
        }
        if (CommandWrite)
            PciPs4SetCommand(View, RealSlot, Command);
    }

    /* Header bytes in runs of consecutive real registers */
    for (i = 0; i <= Length; i++)
    {
        LONG Real = -1;
        UCHAR Value = 0;

        if (i < Length && Offset + i < PCI_COMMON_HDR_LENGTH)
        {
            Real = PciPs4MapReg(View, Offset + i);
            Value = Bytes[i];
            if (View == PS4_VIEW_AHCI && Offset + i == 0x3C)
                Real = -1;
            else if (Offset + i == FIELD_OFFSET(PCI_COMMON_CONFIG, Command) ||
                     Offset + i == FIELD_OFFSET(PCI_COMMON_CONFIG, Command) + 1)
                Real = -1;
        }
        if (RunLength && (Real < 0 || (ULONG)Real != RunStart + RunLength || RunLength == sizeof(Run)))
        {
            HalSetBusDataByOffset(PCIConfiguration, 0, RealSlot, Run, RunStart, RunLength);
            RunLength = 0;
        }
        if (Real < 0)
            continue;
        if (!RunLength)
            RunStart = Real;
        Run[RunLength++] = Value;
    }

    /* The rest of a write that crosses the end of the header */
    if (Offset + Length > PCI_COMMON_HDR_LENGTH)
    {
        HalSetBusDataByOffset(PCIConfiguration, 0, RealSlot, (PUCHAR)Bytes + (PCI_COMMON_HDR_LENGTH - Offset),
                              PCI_COMMON_HDR_LENGTH, Offset + Length - PCI_COMMON_HDR_LENGTH);
    }
    return TRUE;
}
