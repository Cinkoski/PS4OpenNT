#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     PS4 power-off and reset: ICC messages against a mailbox model, and who sends them when

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/bus/pci/ps4emc.c").read_text()
source = re.sub(r"^#include .*$", "", source, flags=re.MULTILINE)
claim = (args.root / "sdk/include/ps4/ps4coldreset.h").read_text().replace("#pragma once", "")

fixture = r'''
#include <assert.h>
#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t UCHAR, BOOLEAN, *PUCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG, *PULONG;
typedef int32_t LONG, NTSTATUS;
typedef uint64_t ULONG64, ULONG_PTR;
typedef void *PVOID;
typedef const char *UNICODE_STRING;
typedef union { int64_t QuadPart; } PHYSICAL_ADDRESS, LARGE_INTEGER;
typedef struct { int Attributes; } OBJECT_ATTRIBUTES;
typedef struct { int References; } CALLBACK_OBJECT, *PCALLBACK_OBJECT;
typedef struct { int Registered; } KBUGCHECK_CALLBACK_RECORD;
typedef struct { ULONG Flags; } *PDEVICE_OBJECT;
typedef struct KDPC KDPC, *PKDPC;
typedef struct { BOOLEAN Active; } KTIMER;
typedef enum { PowerActionShutdown = 4, PowerActionShutdownReset, PowerActionShutdownOff } POWER_ACTION;
typedef struct
{
    USHORT VendorID, DeviceID, Command, Status;
    ULONG Other[2];
    union
    {
        struct { ULONG BaseAddresses[6], Cis, SubId, Rom; UCHAR CapabilitiesPtr; } type0;
    } u;
} PCI_COMMON_CONFIG;

#define VOID void
#define NTAPI
#define TRUE 1
#define FALSE 0
#define _In_
#define _In_opt_
#define _Out_writes_opt_(x)
#define _In_reads_bytes_(x)
#define _In_reads_bytes_opt_(x)
#define CODE_SEG(x)
#define ASSERT assert
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define RTL_NUMBER_OF(x) (sizeof(x) / sizeof((x)[0]))
#define RTL_CONSTANT_STRING(x) "callback"
#define FIELD_OFFSET(type, field) offsetof(type, field)
#define NT_SUCCESS(x) ((x) >= 0)
#define RtlCopyMemory memcpy
#define PCIConfiguration 4
#define PCI_COMMON_HDR_LENGTH 0x40
#define PCI_STATUS_CAPABILITIES_LIST 0x10
#define PCI_CAPABILITY_ID_POWER_MANAGEMENT 1
#define PCI_ENABLE_MEMORY_SPACE 2
#define PCI_ADDRESS_IO_SPACE 1
#define PCI_ADDRESS_MEMORY_TYPE_MASK 6
#define PCI_TYPE_64BIT 4
#define PCI_ADDRESS_MEMORY_ADDRESS_MASK 0xFFFFFFF0
#define DO_SHUTDOWN_REGISTERED 0x800
#define OBJ_CASE_INSENSITIVE 1
#define OBJ_KERNEL_HANDLE 2
#define OBJ_PERMANENT 4
#define MmNonCached 0
#define InitializeObjectAttributes(a, n, f, r, s) ((void)(n), (a)->Attributes = (f))
#define KeInitializeCallbackRecord(r) ((r)->Registered = 0)

typedef VOID (*DEFERRED)(PKDPC, PVOID, PVOID, PVOID);
typedef VOID (*CALLBACK)(PVOID, PVOID, PVOID);
typedef VOID (*BUGCHECK)(PVOID, ULONG);
struct KDPC { DEFERRED Routine; };

/* CLAIM */

static void DPRINT1(const char *Format, ...) { (void)Format; }

/* ---- the console ---- */

enum { Nothing, PowerOff, Reset };
static union { UCHAR Bytes[0x1000]; ULONG Words[0x400]; } Spm;
static ULONG_PTR KiBugCheckData[5];
static ULONG Id, Glue[0x40], SpmFunction[0x40];
static ULONG64 MappedRegisters, MappedMailbox;
static BOOLEAN EmcDead, EmcRefuses, EmcEvent, NoConfig, Busy;
static int Action, Requests;
static ULONG64 Microseconds;
static jmp_buf Died;
static KTIMER *Timer;
static long long TimerDue;
static PKDPC TimerDpc;
static CALLBACK Callback;
static BUGCHECK BugCheck;
static ULONG LastChance;

/* A register window and the SPM, told apart by the address */
static UCHAR Registers[0x818];

static void Answer(USHORT Minor, USHORT Cookie)
{
    ULONG Offset = 0x800;

    Spm.Bytes[Offset] = 0x42;
    Spm.Bytes[Offset + 1] = Spm.Bytes[1];
    memcpy(Spm.Bytes + Offset + 2, &Minor, 2);
    memcpy(Spm.Bytes + Offset + 6, &Cookie, 2);
    Spm.Words[(Offset + 8) / 4] = 0x20;
    Spm.Words[(Offset + 12) / 4] = 0x11223344;
    Spm.Words[(Offset + 16) / 4] = 0x55667788;
    Spm.Words[(Offset + 0x7F4) / 4] = 0;
    Spm.Words[(Offset + 0x7F0) / 4] = 1;
}

static void TakeRequest(void)
{
    static const UCHAR Power[5] = { 0, 2, 0, 1, 0 };
    USHORT Minor, Cookie, Size, Sum, Expected = 0;
    unsigned Index;

    if (EmcDead || Spm.Words[0x7F0 / 4] != 1)
        return;
    assert(Spm.Words[0x7F4 / 4] == 0);
    memcpy(&Minor, Spm.Bytes + 2, 2);
    memcpy(&Cookie, Spm.Bytes + 6, 2);
    memcpy(&Size, Spm.Bytes + 8, 2);
    memcpy(&Sum, Spm.Bytes + 10, 2);
    for (Index = 0; Index < Size; ++Index)
        Expected += Index == 10 || Index == 11 ? 0 : Spm.Bytes[Index];
    assert(Spm.Bytes[0] == 0x42 && Size == 0x20 && Sum == Expected && Cookie);
    ++Requests;
    Spm.Words[0x7F0 / 4] = 0;
    Spm.Words[0x7F4 / 4] = 1;
    if (Spm.Bytes[1] == 2)
    {
        assert(Minor == 6);
        Answer(6 | 0x4000, Cookie);
        return;
    }
    assert(Spm.Bytes[1] == 4 && Minor == 1);
    assert(Spm.Bytes[12] == 0 && Spm.Bytes[13] <= 1 && !memcmp(Spm.Bytes + 14, Power + 1, 4));
    if (EmcRefuses)
        return;
    Action = Spm.Bytes[13] ? Reset : PowerOff;
    if (EmcEvent)
        Answer(0x8001, 0);
    else
        Answer(1 | 0x4000, Cookie);
}

static ULONG READ_REGISTER_ULONG(PULONG Address)
{
    ULONG_PTR Offset = (PUCHAR)Address - Spm.Bytes;

    if (Offset >= sizeof(Spm))
        assert(!"only the mailbox is read");
    if (Busy && Offset == 0x7F4)
        return 0;
    return Spm.Words[Offset / 4];
}

static void WRITE_REGISTER_ULONG(PULONG Address, ULONG Value)
{
    ULONG_PTR Offset = (PUCHAR)Address - Spm.Bytes;

    if (Offset < sizeof(Spm))
    {
        Spm.Words[Offset / 4] = Value;
        return;
    }
    Offset = (PUCHAR)Address - Registers;
    assert(Offset == 0x804 || Offset == 0x814);
    if (Offset == 0x804 && (Value & 1))
        TakeRequest();
}

static void KeStallExecutionProcessor(ULONG Time)
{
    Microseconds += Time;
    /* The console dies a while after the EMC said yes */
    if (Action && Microseconds > 50000)
        longjmp(Died, 1);
}

static PULONG Function(ULONG Slot)
{
    assert(!NoConfig);
    assert(Slot == (0x14 | 4 << 5) || Slot == (0x14 | 6 << 5));
    return Slot == (0x14 | 4 << 5) ? Glue : SpmFunction;
}

static ULONG HalGetBusDataByOffset(int Type, ULONG Bus, ULONG Slot, void *Buffer, ULONG Offset, ULONG Length)
{
    assert(Type == PCIConfiguration && Bus == 0 && Offset + Length <= 0x100);
    memcpy(Buffer, (PUCHAR)Function(Slot) + Offset, Length);
    return Length;
}

static ULONG HalSetBusDataByOffset(int Type, ULONG Bus, ULONG Slot, void *Buffer, ULONG Offset, ULONG Length)
{
    PULONG Config = Function(Slot);

    assert(Type == PCIConfiguration && Bus == 0 && Offset + Length <= 0x100);
    memcpy((PUCHAR)Config + Offset, Buffer, Length);
    if (Offset == 0x54)
        memset(Config + 4, 0, 24);          /* D3 to D0 loses the BARs */
    return Length;
}

static ULONG PciPs4SouthbridgeId(void) { return Id; }

static PVOID MmMapIoSpace(PHYSICAL_ADDRESS Address, size_t Size, int Cache)
{
    assert(Cache == MmNonCached);
    if (Size == 0x818)
    {
        MappedRegisters = (ULONG64)Address.QuadPart;
        return Registers;
    }
    assert(Size == 0x1000);
    MappedMailbox = (ULONG64)Address.QuadPart;
    return Spm.Bytes;
}
static void MmUnmapIoSpace(PVOID Address, size_t Size) { (void)Address, (void)Size; }

static LONG InterlockedExchange(volatile LONG *Target, LONG Value)
{
    LONG Old = *Target;
    *Target = Value;
    return Old;
}
static LONG InterlockedCompareExchange(volatile LONG *Target, LONG Value, LONG Expected)
{
    LONG Old = *Target;
    if (Old == Expected)
        *Target = Value;
    return Old;
}

static void KeInitializeTimer(KTIMER *T) { T->Active = FALSE; }
static void KeInitializeDpc(PKDPC Dpc, DEFERRED Routine, PVOID Context) { assert(!Context); Dpc->Routine = Routine; }
static BOOLEAN KeSetTimer(KTIMER *T, LARGE_INTEGER Due, PKDPC Dpc)
{
    assert(!T->Active);
    TimerDue = Due.QuadPart;
    T->Active = TRUE;
    Timer = T;
    TimerDpc = Dpc;
    return FALSE;
}
static BOOLEAN KeCancelTimer(KTIMER *T) { BOOLEAN Old = T->Active; T->Active = FALSE; return Old; }
static void KeFlushQueuedDpcs(void) {}
static BOOLEAN KeRegisterBugCheckCallback(KBUGCHECK_CALLBACK_RECORD *Record, BUGCHECK Routine, PVOID Buffer,
                                          ULONG Length, PUCHAR Component)
{
    assert(!Buffer && !Length && Component && !Record->Registered);
    Record->Registered = 1;
    BugCheck = Routine;
    return TRUE;
}
static BOOLEAN KeDeregisterBugCheckCallback(KBUGCHECK_CALLBACK_RECORD *Record)
{
    BugCheck = NULL;
    return Record->Registered--;
}

static CALLBACK_OBJECT CallbackObject;
static NTSTATUS ExCreateCallback(PCALLBACK_OBJECT *Object, OBJECT_ATTRIBUTES *Attributes, BOOLEAN Create, BOOLEAN Many)
{
    /* Without OBJ_PERMANENT the name goes with the handle, before anyone opens it */
    assert(Attributes->Attributes == (OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE | OBJ_PERMANENT) && Create && !Many);
    *Object = &CallbackObject;
    return 0;
}
static PVOID ExRegisterCallback(PCALLBACK_OBJECT Object, CALLBACK Routine, PVOID Context)
{
    assert(!Context);
    Callback = Routine;
    return Object;
}
static void ExUnregisterCallback(PVOID Registration) { assert(Registration == &CallbackObject); Callback = NULL; }
static void ObDereferenceObject(PVOID Object) { (void)Object; }
static NTSTATUS IoRegisterLastChanceShutdownNotification(PDEVICE_OBJECT Device)
{
    Device->Flags |= DO_SHUTDOWN_REGISTERED;
    ++LastChance;
    return 0;
}

#define KBUGCHECK_CALLBACK_ROUTINE FN_BUGCHECK
#define CALLBACK_FUNCTION FN_CALLBACK
#define KDEFERRED_ROUTINE FN_DEFERRED
typedef VOID FN_BUGCHECK(PVOID, ULONG);
typedef VOID FN_CALLBACK(PVOID, PVOID, PVOID);
typedef VOID FN_DEFERRED(PKDPC, PVOID, PVOID, PVOID);

/* IMPLEMENTATION */

/* ---- tests ---- */

static void Boot(ULONG Bridge)
{
    PciPs4StopEmc();
    memset(&Spm, 0, sizeof(Spm));
    memset(Glue, 0, sizeof(Glue));
    memset(SpmFunction, 0, sizeof(SpmFunction));
    Spm.Words[0x7F4 / 4] = Spm.Words[0xFF4 / 4] = 1;
    Id = Bridge;
    Glue[0] = Bridge;
    SpmFunction[0] = 0x90DD104D;
    Glue[1] = SpmFunction[1] = 0x00100002;
    Glue[4 + 2] = 0xC8800004;               /* BAR2 */
    Glue[4 + 3] = 1;
    Glue[4 + 4] = 0xD0000004;               /* BAR4 */
    SpmFunction[4 + 5] = 0xCA000000;        /* BAR5 */
    Glue[0x34 / 4] = SpmFunction[0x34 / 4] = 0x48;
    Glue[0x48 / 4] = SpmFunction[0x48 / 4] = 0x5005;    /* MSI, then PM */
    Glue[0x50 / 4] = SpmFunction[0x50 / 4] = 0x0001;
    PciPs4IccRegisters = PciPs4IccMailbox = NULL;
    PciPs4ColdResetObject = NULL;
    PciPs4ColdResetRegistration = NULL;
    PciPs4ShutdownState = PciPs4Reset = PciPs4ResetClaimed = 0;
    MappedRegisters = MappedMailbox = Microseconds = 0;
    EmcDead = EmcRefuses = EmcEvent = NoConfig = Busy = FALSE;
    Action = Nothing;
    Timer = NULL;
    memset(KiBugCheckData, 0, sizeof(KiBugCheckData));
    PciPs4StartEmc();
    Requests = 0;
    Microseconds = 0;
}

/* What the EMC did, and whether the call came back */
#define DO(Call, Expected, Survives) do { \
    volatile BOOLEAN Returned = FALSE; \
    if (!setjmp(Died)) { Call; Returned = TRUE; } \
    assert(Action == (Expected) && Returned == (Survives)); } while (0)

static void TestStart(void)
{
    struct { ULONG Flags; } Bus = { 0 };

    Boot(0);                                /* not a PS4: nothing is touched or registered */
    assert(!MappedRegisters && !Callback && !BugCheck);
    PciPs4RegisterShutdown((PDEVICE_OBJECT)&Bus);
    PciPs4WatchShutdown();
    assert(!Bus.Flags && !Timer);
    DO(PciPs4ShutdownRootBus(PowerActionShutdownOff), Nothing, TRUE);

    Boot(0x90DB104D);
    assert(MappedRegisters == 0x1C8907800 && MappedMailbox == 0xCA02C000 && Callback && BugCheck);
    PciPs4RegisterShutdown((PDEVICE_OBJECT)&Bus);
    PciPs4RegisterShutdown((PDEVICE_OBJECT)&Bus);
    assert(LastChance == 1);
    Boot(0x90A1104D);
    assert(MappedRegisters == 0xD0184000 && MappedMailbox == 0xCA02C000);
    Boot(0x90CC104D);
    assert(MappedRegisters == 0xD0184000);
}

static void TestShutdown(void)
{
    static const ULONG Consoles[] = { 0x90DB104D, 0x90A1104D, 0x90CC104D };
    unsigned Index;

    for (Index = 0; Index < 3; ++Index)
    {
        Boot(Consoles[Index]);
        PciPs4WatchShutdown();
        PciPs4NoteShutdownAction(PowerActionShutdownOff);
        DO(PciPs4ShutdownRootBus(PowerActionShutdownOff), PowerOff, FALSE);
        assert(!Timer->Active && Requests == 1);
        Boot(Consoles[Index]);
        DO(PciPs4ShutdownRootBus(PowerActionShutdown), PowerOff, FALSE);
        Boot(Consoles[Index]);
        DO(PciPs4ShutdownRootBus(PowerActionShutdownReset), Reset, FALSE);
    }

    /* Both functions in D3 with decoding off: powered up, BARs restored, PME status kept */
    Boot(0x90DB104D);
    Glue[0x54 / 4] = SpmFunction[0x54 / 4] = 0x810B;
    Glue[1] = SpmFunction[1] = 0x00100000;
    DO(PciPs4ShutdownRootBus(PowerActionShutdownOff), PowerOff, FALSE);
    assert(Glue[0x54 / 4] == 0x0108 && SpmFunction[0x54 / 4] == 0x0108);
    assert(Glue[6] == 0xC8800004 && Glue[7] == 1 && SpmFunction[9] == 0xCA000000);
    assert((Glue[1] & 2) && (SpmFunction[1] & 2));

    /* A reply nobody took, an event instead of an answer, a request buffer that stays busy */
    Boot(0x90DB104D);
    Spm.Words[0xFF0 / 4] = 1;
    Spm.Words[0xFF4 / 4] = 0;
    EmcEvent = TRUE;
    DO(PciPs4ShutdownRootBus(PowerActionShutdownOff), PowerOff, FALSE);
    Boot(0x90DB104D);
    Busy = TRUE;
    DO(PciPs4ShutdownRootBus(PowerActionShutdownOff), PowerOff, FALSE);

    /* An EMC that does not do it: the shutdown goes on, within 7 s */
    Boot(0x90DB104D);
    EmcRefuses = TRUE;
    DO(PciPs4ShutdownRootBus(PowerActionShutdownReset), Nothing, TRUE);
    assert(Requests == 1 && Microseconds < 7000000);
    Boot(0x90DB104D);
    EmcDead = TRUE;
    DO(PciPs4ShutdownRootBus(PowerActionShutdownReset), Nothing, TRUE);
}

static void Expire(void)
{
    assert(Timer && Timer->Active);
    Timer->Active = FALSE;
    TimerDpc->Routine(TimerDpc, NULL, NULL, NULL);
}

static void TestWatchdog(void)
{
    /* Hung before any PCI device got its request: power-off. The DPC does not wait. */
    Boot(0x90DB104D);
    PciPs4WatchShutdown();
    assert(TimerDue == -300000000LL);
    DO(Expire(), PowerOff, TRUE);
    assert(Microseconds < 300000);
    PciPs4WatchShutdown();
    assert(!Timer->Active);
    /* The root bus gets its request after all */
    DO(PciPs4ShutdownRootBus(PowerActionShutdownOff), PowerOff, TRUE);
    assert(Requests == 1);

    Boot(0x90DB104D);
    PciPs4WatchShutdown();
    PciPs4NoteShutdownAction(PowerActionShutdownReset);
    DO(Expire(), Reset, TRUE);

    /* The timer went off while the root bus was at it */
    Boot(0x90DB104D);
    PciPs4WatchShutdown();
    EmcRefuses = TRUE;
    DO(PciPs4ShutdownRootBus(PowerActionShutdownOff), Nothing, TRUE);
    TimerDpc->Routine(TimerDpc, NULL, NULL, NULL);
    assert(Requests == 1);
}

static void TestWarmRestart(void)
{
    PS4_COLD_RESET_CLAIM Claim = { NULL };

    Boot(0x90DB104D);
    Callback(NULL, NULL, NULL);
    assert(!PciPs4ResetClaimed);
    Callback(NULL, &Claim, NULL);
    assert(Claim.ColdReset);
    PciPs4WatchShutdown();
    Glue[0x54 / 4] = 3;
    DO(PciPs4ShutdownRootBus(PowerActionShutdownReset), Nothing, TRUE);
    assert(!Requests && !Timer->Active && !Glue[0x54 / 4]);
    NoConfig = TRUE;                        /* the other processors are frozen */
    DO(Claim.ColdReset(), Reset, FALSE);

    /* A device hangs on the way to the warm restart */
    Boot(0x90DB104D);
    Callback(NULL, &Claim, NULL);
    PciPs4WatchShutdown();
    assert(TimerDue == -900000000LL);       /* the kernel first goes on without it */
    DO(Expire(), Reset, TRUE);
}

static void TestCrash(void)
{
    Boot(0x90DB104D);
    KiBugCheckData[0] = 0x1E;
    NoConfig = TRUE;
    DO(BugCheck(NULL, 0), Nothing, TRUE);   /* the dump is still to be written */
    assert(!Requests);
    TakeRequest();                          /* the HAL writes the reset register */
    assert(Action == Reset);
}

int main(void)
{
    TestStart();
    TestShutdown();
    TestWatchdog();
    TestWarmRestart();
    TestCrash();
    return 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    source_path = Path(directory) / "pci-emc.c"
    binary_path = Path(directory) / "pci-emc"
    source_path.write_text(fixture.replace("/* CLAIM */", claim).replace("/* IMPLEMENTATION */", source))
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-Wno-unknown-warning-option", "-Wno-clobbered",
                    "-Wno-unused-but-set-variable",
                    str(source_path), "-o", str(binary_path)], check=True)
    subprocess.run([str(binary_path)], check=True)

print("PASS: pci.sys powers off and resets the PS4 once, in time and as asked")
