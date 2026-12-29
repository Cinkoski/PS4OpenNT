/*
 * PROJECT:     LiberNT PCI bus driver
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     PlayStation 4 power-off and reset through the EMC
 *
 * The southbridges (Aeolia, Belize, Baikal) have no reset or sleep registers
 * that work: no 8042, and the ACPI PM1 block reads back zero. The console is
 * powered off and reset by its EMC, asked through the ICC mailbox with command
 * 4:1, as the PS4 operating system and PS4 Linux do. The boot stub hides \_S5,
 * so ACPI does not try on its own.
 *
 * The root bus gets its S5 request after all PCI devices got theirs, with the
 * volumes written: that is when the request goes out. The kernel gives up on a
 * device level after 10 seconds, but it cannot leave a driver that does not return.
 * A timer started by the last-chance shutdown notification sends the request then.
 *
 * Mailbox: doorbell and status registers in 0:20.4 (Baikal BAR2 + 0x107800,
 * Aeolia and Belize BAR4 + 0x184000); request and reply buffers in the SPM,
 * 0:20.6 BAR5 + 0x2C000 and + 0x2C800, each with a FULL and an EMPTY word.
 * ps4icc.sys uses the same mailbox until the shutdown starts. This sender takes
 * no lock and only polls, because it also runs in a crashed system.
 */

#include "pci.h"
#include <ndk/ketypes.h>
#include <ps4/ps4coldreset.h>

#define NDEBUG
#include <debug.h>

#define PS4_GLUE_SLOT           (0x14 | (4 << 5)) /* 0:20.4 */
#define PS4_SPM_SLOT            (0x14 | (6 << 5)) /* 0:20.6 */
#define PS4_BAIKAL_GLUE_ID      0x90DB104DUL
#define PS4_SONY_VENDOR         0x104D

#define PS4_ICC_BAIKAL_OFFSET   0x107800ULL       /* in BAR2 */
#define PS4_ICC_AEOLIA_OFFSET   0x184000ULL       /* in BAR4, Belize too */
#define PS4_ICC_SPM_OFFSET      0x2C000ULL        /* in BAR5 */
#define PS4_ICC_REGISTERS_SIZE  0x818
#define PS4_ICC_MAILBOX_SIZE    0x1000

/* Registers */
#define PS4_ICC_DOORBELL        0x804
#define PS4_ICC_STATUS          0x814
#define PS4_ICC_SEND            0x01
#define PS4_ICC_ACK             0x02

/* Mailbox */
#define PS4_ICC_REQUEST         0x000
#define PS4_ICC_REPLY           0x800
#define PS4_ICC_FULL            0x7F0
#define PS4_ICC_EMPTY           0x7F4

/* Message: magic, major, minor (16), unused (16), cookie (16), size (16), byte sum (16) */
#define PS4_ICC_MAGIC           0x42
#define PS4_ICC_HEADER_SIZE     12
#define PS4_ICC_MESSAGE_SIZE    0x20              /* the smallest the EMC takes, enough here */
#define PS4_ICC_MINOR_REPLY     0x4000

#define PS4_ICC_IDLE_WAIT_US    200000
#define PS4_ICC_REPLY_WAIT_MS   1000
#define PS4_EMC_ACTION_WAIT_MS  5000
#define PS4_S5_DEADLINE_MS      30000
/* A warm restart goes on without a hung device: let the kernel give up on several levels */
#define PS4_WARM_S5_DEADLINE_MS 90000

/* PciPs4ShutdownState */
#define PS4_SHUTDOWN_IDLE       0
#define PS4_SHUTDOWN_WATCHED    1                 /* the timer runs */
#define PS4_SHUTDOWN_REACHED    2                 /* by the S5 request or by the timer */

static PUCHAR PciPs4IccRegisters;
static PUCHAR PciPs4IccMailbox;
static USHORT PciPs4IccCookie;
static PCALLBACK_OBJECT PciPs4ColdResetObject;
static PVOID PciPs4ColdResetRegistration;
static KBUGCHECK_CALLBACK_RECORD PciPs4BugCheckRecord;
static KTIMER PciPs4S5Timer;
static KDPC PciPs4S5Dpc;
static volatile LONG PciPs4ShutdownState;
static volatile LONG PciPs4Reset;                 /* the shutdown is known to be a restart */
static volatile LONG PciPs4ResetClaimed;          /* by the warm restart */

static
VOID
PciPs4ReleaseReply(VOID)
{
    WRITE_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REPLY + PS4_ICC_FULL), 0);
    WRITE_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REPLY + PS4_ICC_EMPTY), 1);
    WRITE_REGISTER_ULONG((PULONG)(PciPs4IccRegisters + PS4_ICC_DOORBELL), PS4_ICC_ACK);
}

/* Puts a request in the mailbox. The EMC takes it at the next doorbell write. */
static
VOID
PciPs4StageRequest(
    _In_ UCHAR Major,
    _In_ USHORT Minor,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Message[PS4_ICC_MESSAGE_SIZE / sizeof(ULONG)] = {0};
    PUCHAR Bytes = (PUCHAR)Message;
    ULONG Index, Wait;
    USHORT Sum = 0;

    ASSERT(PS4_ICC_HEADER_SIZE + Length <= sizeof(Message));

    ++PciPs4IccCookie;
    Bytes[0] = PS4_ICC_MAGIC;
    Bytes[1] = Major;
    Bytes[2] = (UCHAR)Minor;
    Bytes[3] = (UCHAR)(Minor >> 8);
    Bytes[6] = (UCHAR)PciPs4IccCookie;
    Bytes[7] = (UCHAR)(PciPs4IccCookie >> 8);
    Bytes[8] = PS4_ICC_MESSAGE_SIZE;
    for (Index = 0; Index < Length; Index++)
        Bytes[PS4_ICC_HEADER_SIZE + Index] = Data[Index];
    for (Index = 0; Index < PS4_ICC_HEADER_SIZE + Length; Index++)
        Sum += Bytes[Index];
    Bytes[10] = (UCHAR)Sum;
    Bytes[11] = (UCHAR)(Sum >> 8);

    /* Give back a reply or an event that nobody took, wait for the request buffer */
    WRITE_REGISTER_ULONG((PULONG)(PciPs4IccRegisters + PS4_ICC_STATUS), PS4_ICC_SEND | PS4_ICC_ACK);
    if (READ_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REPLY + PS4_ICC_FULL)) == 1)
        PciPs4ReleaseReply();
    for (Wait = 0; Wait < PS4_ICC_IDLE_WAIT_US; Wait += 10)
    {
        if (READ_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REQUEST + PS4_ICC_EMPTY)) == 1 &&
            READ_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REQUEST + PS4_ICC_FULL)) == 0)
        {
            break;
        }
        KeStallExecutionProcessor(10);
    }
    if (Wait >= PS4_ICC_IDLE_WAIT_US)
        DPRINT1("PCI: PS4: EMC mailbox busy, writing the request anyway\n");

    WRITE_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REQUEST + PS4_ICC_EMPTY), 0);
    for (Index = 0; Index < sizeof(Message); Index += sizeof(ULONG))
    {
        WRITE_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REQUEST + Index),
                             Message[Index / sizeof(ULONG)]);
    }
    WRITE_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REQUEST + PS4_ICC_FULL), 1);
    WRITE_REGISTER_ULONG((PULONG)(PciPs4IccRegisters + PS4_ICC_STATUS), PS4_ICC_SEND | PS4_ICC_ACK);
}

/* Whether the EMC answered the request; the first payload words go to Reply */
static
BOOLEAN
PciPs4SendRequest(
    _In_ UCHAR Major,
    _In_ USHORT Minor,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ ULONG TimeoutMs,
    _Out_writes_opt_(2) PULONG Reply)
{
    ULONG Header[PS4_ICC_HEADER_SIZE / sizeof(ULONG)];
    ULONG Payload[2];
    ULONG Index, Wait;

    PciPs4StageRequest(Major, Minor, Data, Length);
    WRITE_REGISTER_ULONG((PULONG)(PciPs4IccRegisters + PS4_ICC_DOORBELL), PS4_ICC_SEND);

    for (Wait = 0; Wait < TimeoutMs * 100; Wait++)
    {
        if (READ_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REPLY + PS4_ICC_FULL)) != 1)
        {
            KeStallExecutionProcessor(10);
            continue;
        }

        for (Index = 0; Index < RTL_NUMBER_OF(Header); Index++)
        {
            Header[Index] = READ_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REPLY +
                                                         Index * sizeof(ULONG)));
        }
        for (Index = 0; Index < RTL_NUMBER_OF(Payload); Index++)
        {
            Payload[Index] = READ_REGISTER_ULONG((PULONG)(PciPs4IccMailbox + PS4_ICC_REPLY +
                                                          PS4_ICC_HEADER_SIZE + Index * sizeof(ULONG)));
        }
        WRITE_REGISTER_ULONG((PULONG)(PciPs4IccRegisters + PS4_ICC_STATUS), PS4_ICC_SEND | PS4_ICC_ACK);
        PciPs4ReleaseReply();

        /* Anything else is an event or a late reply to another request */
        if (Header[0] == ((ULONG)(Minor | PS4_ICC_MINOR_REPLY) << 16 | (ULONG)Major << 8 | PS4_ICC_MAGIC) &&
            (USHORT)(Header[1] >> 16) == PciPs4IccCookie)
        {
            if (Reply)
                RtlCopyMemory(Reply, Payload, sizeof(Payload));
            return TRUE;
        }
    }
    return FALSE;
}

static const UCHAR PciPs4PowerOffData[6] = {0, 0, 2, 0, 1, 0};
static const UCHAR PciPs4ResetData[6] = {0, 1, 2, 0, 1, 0};

/* Returns only if the console is still running */
static
VOID
PciPs4RequestEmc(
    _In_ BOOLEAN Reset)
{
    ULONG Wait;
    BOOLEAN Answered;

    DPRINT1("PCI: PS4: %s through the EMC (ICC 4:1)\n", Reset ? "reset" : "power-off");
    Answered = PciPs4SendRequest(4, 1, Reset ? PciPs4ResetData : PciPs4PowerOffData, sizeof(PciPs4ResetData),
                                 PS4_ICC_REPLY_WAIT_MS, NULL);
    DPRINT1("PCI: PS4: the EMC %s, waiting\n", Answered ? "acknowledged" : "did not answer");
    for (Wait = 0; Wait < PS4_EMC_ACTION_WAIT_MS; Wait++)
        KeStallExecutionProcessor(1000);
    DPRINT1("PCI: PS4: still running after the EMC request\n");
}

/* The shutdown may have put a function in D3 or stopped its decoding */
static
VOID
PciPs4PowerUpFunction(
    _In_ ULONG Slot)
{
    ULONG Bars[6];
    ULONG Loops;
    USHORT Value;
    UCHAR Capability[2] = {0, 0};

    HalGetBusDataByOffset(PCIConfiguration, 0, Slot, &Value,
                          FIELD_OFFSET(PCI_COMMON_CONFIG, Status), sizeof(Value));
    if (Value & PCI_STATUS_CAPABILITIES_LIST)
    {
        HalGetBusDataByOffset(PCIConfiguration, 0, Slot, &Capability[1],
                              FIELD_OFFSET(PCI_COMMON_CONFIG, u.type0.CapabilitiesPtr), sizeof(UCHAR));
    }
    for (Loops = 0; (Capability[1] & 0xFC) >= PCI_COMMON_HDR_LENGTH && Loops < 48; Loops++)
    {
        const ULONG Offset = Capability[1] & 0xFC;

        HalGetBusDataByOffset(PCIConfiguration, 0, Slot, Capability, Offset, sizeof(Capability));
        if (Capability[0] != PCI_CAPABILITY_ID_POWER_MANAGEMENT)
            continue;

        HalGetBusDataByOffset(PCIConfiguration, 0, Slot, &Value, Offset + 4, sizeof(Value));
        if (Value & 3)
        {
            /* The BARs may be lost on the way to D0. PME status (bit 15) is cleared by a one. */
            HalGetBusDataByOffset(PCIConfiguration, 0, Slot, Bars,
                                  FIELD_OFFSET(PCI_COMMON_CONFIG, u.type0.BaseAddresses), sizeof(Bars));
            Value &= ~0x8003;
            HalSetBusDataByOffset(PCIConfiguration, 0, Slot, &Value, Offset + 4, sizeof(Value));
            KeStallExecutionProcessor(10000);
            HalSetBusDataByOffset(PCIConfiguration, 0, Slot, Bars,
                                  FIELD_OFFSET(PCI_COMMON_CONFIG, u.type0.BaseAddresses), sizeof(Bars));
            DPRINT1("PCI: PS4: function 0:20.%lu powered up for the EMC request\n", Slot >> 5);
        }
        break;
    }

    HalGetBusDataByOffset(PCIConfiguration, 0, Slot, &Value,
                          FIELD_OFFSET(PCI_COMMON_CONFIG, Command), sizeof(Value));
    if (!(Value & PCI_ENABLE_MEMORY_SPACE))
    {
        Value |= PCI_ENABLE_MEMORY_SPACE;
        HalSetBusDataByOffset(PCIConfiguration, 0, Slot, &Value,
                              FIELD_OFFSET(PCI_COMMON_CONFIG, Command), sizeof(Value));
    }
}

static
VOID
PciPs4PowerUpMailbox(VOID)
{
    PciPs4PowerUpFunction(PS4_GLUE_SLOT);
    PciPs4PowerUpFunction(PS4_SPM_SLOT);
}

/* Some device did not complete its S5 request, so the one for the root bus never came */
static KDEFERRED_ROUTINE PciPs4S5Timeout;
static
VOID
NTAPI
PciPs4S5Timeout(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    const BOOLEAN Reset = PciPs4Reset != FALSE;
    const ULONG DeadlineMs = PciPs4ResetClaimed ? PS4_WARM_S5_DEADLINE_MS : PS4_S5_DEADLINE_MS;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);

    if (InterlockedCompareExchange(&PciPs4ShutdownState, PS4_SHUTDOWN_REACHED, PS4_SHUTDOWN_WATCHED) !=
        PS4_SHUTDOWN_WATCHED)
    {
        return;
    }

    DPRINT1("PCI: PS4: the devices did not power down in %u s, %s through the EMC\n",
            DeadlineMs / 1000, Reset ? "reset" : "power-off");
    PciPs4PowerUpMailbox();
    /* No wait for the answer: this processor has other work if the console stays on */
    PciPs4SendRequest(4, 1, Reset ? PciPs4ResetData : PciPs4PowerOffData, sizeof(PciPs4ResetData), 0, NULL);
}

/* The volumes are written and the devices are about to get their S5 requests */
VOID
PciPs4WatchShutdown(VOID)
{
    LARGE_INTEGER DueTime;

    if (!PciPs4IccMailbox ||
        InterlockedCompareExchange(&PciPs4ShutdownState, PS4_SHUTDOWN_WATCHED, PS4_SHUTDOWN_IDLE) !=
        PS4_SHUTDOWN_IDLE)
    {
        return;
    }
    DueTime.QuadPart = -((PciPs4ResetClaimed ? PS4_WARM_S5_DEADLINE_MS : PS4_S5_DEADLINE_MS) * 10000LL);
    KeSetTimer(&PciPs4S5Timer, DueTime, &PciPs4S5Dpc);
}

/* The last-chance notification reaches PciShutdown with the root bus */
VOID
PciPs4RegisterShutdown(
    _In_ PDEVICE_OBJECT RootBus)
{
    NTSTATUS Status;

    if (!PciPs4IccMailbox || (RootBus->Flags & DO_SHUTDOWN_REGISTERED))
        return;
    Status = IoRegisterLastChanceShutdownNotification(RootBus);
    if (!NT_SUCCESS(Status))
        DPRINT1("PCI: PS4: a shutdown that hangs will not be ended (0x%08lx)\n", Status);
}

/* Called for every S5 request: says early whether this is a restart. Until one
 * comes a power-off is assumed: a console that is off is what a person can always
 * act on, and a failed power-off must not become a restart. */
VOID
PciPs4NoteShutdownAction(
    _In_ POWER_ACTION Action)
{
    if (Action == PowerActionShutdownReset)
        InterlockedExchange(&PciPs4Reset, TRUE);
}

/* S5 of the root bus: all PCI devices have had theirs. Returns if there is
 * nothing to ask of the EMC here, or if it did not do it. */
VOID
PciPs4ShutdownRootBus(
    _In_ POWER_ACTION Action)
{
    LONG State;

    if (!PciPs4IccMailbox)
        return;

    PciPs4NoteShutdownAction(Action);
    State = InterlockedExchange(&PciPs4ShutdownState, PS4_SHUTDOWN_REACHED);
    KeCancelTimer(&PciPs4S5Timer);
    if (State == PS4_SHUTDOWN_REACHED)
        return;

    PciPs4PowerUpMailbox();
    if (Action == PowerActionShutdownReset && PciPs4ResetClaimed)
    {
        DPRINT1("PCI: PS4: the reset is left to the warm restart\n");
        return;
    }
    PciPs4RequestEmc(Action == PowerActionShutdownReset);
}

/* No configuration access: a frozen processor may hold the lock of the HAL.
 * The S5 request of the root bus powered the functions up. */
static
VOID
NTAPI
PciPs4ColdReset(VOID)
{
    PciPs4RequestEmc(TRUE);
}

static CALLBACK_FUNCTION PciPs4ClaimReset;
static
VOID
NTAPI
PciPs4ClaimReset(
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PPS4_COLD_RESET_CLAIM Claim = Argument1;

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Argument2);

    if (!Claim)
        return;
    InterlockedExchange(&PciPs4Reset, TRUE);
    InterlockedExchange(&PciPs4ResetClaimed, TRUE);
    Claim->ColdReset = PciPs4ColdReset;
}

/*
 * The dump is written after this, so it must not reset yet. It leaves the reset
 * request in the mailbox without ringing the doorbell. The boot stub gives the
 * doorbell as the ACPI reset register, which the HAL writes if it is to restart
 * the system after the dump.
 */
static KBUGCHECK_CALLBACK_ROUTINE PciPs4BugCheck;
static
VOID
NTAPI
PciPs4BugCheck(
    _In_reads_bytes_opt_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Length);

    DPRINT1("PCI: PS4: BugCheck %08lx (%p, %p, %p, %p)\n", (ULONG)KiBugCheckData[0],
            (PVOID)KiBugCheckData[1], (PVOID)KiBugCheckData[2],
            (PVOID)KiBugCheckData[3], (PVOID)KiBugCheckData[4]);
    PciPs4StageRequest(4, 1, PciPs4ResetData, sizeof(PciPs4ResetData));
}

/* Physical address in a 64-bit memory BAR, 0 = none */
static
CODE_SEG("INIT")
ULONG64
PciPs4MemoryBar(
    _In_ ULONG Slot,
    _In_ ULONG Index)
{
    ULONG Bar[2] = {0, 0};

    /* BAR5 is the last one and cannot be 64 bits wide */
    HalGetBusDataByOffset(PCIConfiguration, 0, Slot, Bar,
                          FIELD_OFFSET(PCI_COMMON_CONFIG, u.type0.BaseAddresses) + Index * sizeof(ULONG),
                          Index < 5 ? sizeof(Bar) : sizeof(ULONG));
    if (Bar[0] & PCI_ADDRESS_IO_SPACE)
        return 0;
    if ((Bar[0] & PCI_ADDRESS_MEMORY_TYPE_MASK) != PCI_TYPE_64BIT)
        Bar[1] = 0;
    return ((ULONG64)Bar[1] << 32) | (Bar[0] & PCI_ADDRESS_MEMORY_ADDRESS_MASK);
}

static
CODE_SEG("INIT")
BOOLEAN
PciPs4MapMailbox(VOID)
{
    PHYSICAL_ADDRESS Registers, Mailbox;
    const ULONG Id = PciPs4SouthbridgeId();
    USHORT SpmVendor = 0;

    if (Id == 0)
        return FALSE;
    HalGetBusDataByOffset(PCIConfiguration, 0, PS4_SPM_SLOT, &SpmVendor, 0, sizeof(SpmVendor));
    if (SpmVendor != PS4_SONY_VENDOR)
        return FALSE;

    PciPs4PowerUpMailbox();
    Registers.QuadPart = PciPs4MemoryBar(PS4_GLUE_SLOT, Id == PS4_BAIKAL_GLUE_ID ? 2 : 4);
    Mailbox.QuadPart = PciPs4MemoryBar(PS4_SPM_SLOT, 5);
    if (Registers.QuadPart == 0 || Mailbox.QuadPart == 0)
        return FALSE;
    Registers.QuadPart += Id == PS4_BAIKAL_GLUE_ID ? PS4_ICC_BAIKAL_OFFSET : PS4_ICC_AEOLIA_OFFSET;
    Mailbox.QuadPart += PS4_ICC_SPM_OFFSET;

    PciPs4IccRegisters = MmMapIoSpace(Registers, PS4_ICC_REGISTERS_SIZE, MmNonCached);
    if (!PciPs4IccRegisters)
        return FALSE;
    PciPs4IccMailbox = MmMapIoSpace(Mailbox, PS4_ICC_MAILBOX_SIZE, MmNonCached);
    if (!PciPs4IccMailbox)
    {
        MmUnmapIoSpace(PciPs4IccRegisters, PS4_ICC_REGISTERS_SIZE);
        PciPs4IccRegisters = NULL;
        return FALSE;
    }
    DPRINT1("PCI: PS4: EMC mailbox registers at 0x%I64x, buffers at 0x%I64x\n",
            Registers.QuadPart, Mailbox.QuadPart);
    return TRUE;
}

/* ps4icc.sys is not loaded yet, so the mailbox is free for a first query */
CODE_SEG("INIT")
VOID
PciPs4StartEmc(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(PS4_COLD_RESET_CALLBACK);
    OBJECT_ATTRIBUTES ObjectAttributes;
    ULONG Firmware[2];
    NTSTATUS Status;

    if (!PciPs4MapMailbox())
    {
        if (PciPs4SouthbridgeId() != 0)
            DPRINT1("PCI: PS4: WARNING: no EMC mailbox, the console cannot power off or restart\n");
        return;
    }

    KeInitializeTimer(&PciPs4S5Timer);
    KeInitializeDpc(&PciPs4S5Dpc, PciPs4S5Timeout, NULL);

    /* Firmware version, a query without effect, over the path of the shutdown */
    if (PciPs4SendRequest(2, 6, NULL, 0, PS4_ICC_REPLY_WAIT_MS, Firmware))
        DPRINT1("PCI: PS4: the EMC answers, firmware %08lx %08lx\n", Firmware[0], Firmware[1]);
    else
        DPRINT1("PCI: PS4: WARNING: the EMC did not answer, power-off and restart may fail\n");

    KeInitializeCallbackRecord(&PciPs4BugCheckRecord);
    if (!KeRegisterBugCheckCallback(&PciPs4BugCheckRecord, PciPs4BugCheck, NULL, 0, (PUCHAR)"PS4EMC"))
        DPRINT1("PCI: PS4: no bug check callback, no restart after a crash\n");

    InitializeObjectAttributes(&ObjectAttributes, &Name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE | OBJ_PERMANENT, NULL, NULL);
    Status = ExCreateCallback(&PciPs4ColdResetObject, &ObjectAttributes, TRUE, FALSE);
    if (NT_SUCCESS(Status))
        PciPs4ColdResetRegistration = ExRegisterCallback(PciPs4ColdResetObject, PciPs4ClaimReset, NULL);
    if (!PciPs4ColdResetRegistration)
        DPRINT1("PCI: PS4: no cold reset callback, no warm restart (0x%08lx)\n", Status);
}

/* The mappings stay, like the one of the UART */
VOID
PciPs4StopEmc(VOID)
{
    if (!PciPs4IccMailbox)
        return;
    if (PciPs4ColdResetRegistration)
        ExUnregisterCallback(PciPs4ColdResetRegistration);
    if (PciPs4ColdResetObject)
        ObDereferenceObject(PciPs4ColdResetObject);
    KeDeregisterBugCheckCallback(&PciPs4BugCheckRecord);
    KeCancelTimer(&PciPs4S5Timer);
    KeFlushQueuedDpcs();
}
