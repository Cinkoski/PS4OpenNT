#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     The PS4 UART log: register address, KDGPUONLY filter, ownership

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/bus/pci/ps4uart.c").read_text()
source = re.sub(r"^#include .*$", "", source, flags=re.MULTILINE)
store = "PciPs4Uart[PS4_UART_THR] = Character;"
assert source.count(store) == 1
source = source.replace(store, "Transmit(Character);")

fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uint8_t UCHAR, BOOLEAN;
typedef uint16_t USHORT, WCHAR;
typedef uint32_t ULONG;
typedef uint64_t ULONG64, ULONG_PTR;
typedef int32_t NTSTATUS;
typedef void *PVOID;
typedef const WCHAR *PCWSTR;
typedef struct { USHORT Length, MaximumLength; const WCHAR *Buffer; } UNICODE_STRING;
typedef const UNICODE_STRING *PCUNICODE_STRING;
typedef struct { USHORT Length, MaximumLength; const char *Buffer; } STRING, *PSTRING;
typedef union { int64_t QuadPart; } PHYSICAL_ADDRESS;
typedef struct
{
    USHORT VendorID, DeviceID, Command, Status;
    ULONG Other[2];
    union { struct { ULONG BaseAddresses[6]; } type0; } u;
} PCI_COMMON_CONFIG;

#define VOID void
#define NTAPI
#define TRUE 1
#define FALSE 0
#define _In_
#define CODE_SEG(x)
#define UNICODE_NULL 0
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define RTL_NUMBER_OF(x) (sizeof(x) / sizeof((x)[0]))
#define FIELD_OFFSET(type, field) offsetof(type, field)
#define PCIConfiguration 4
#define PCI_ENABLE_MEMORY_SPACE 2
#define PCI_ADDRESS_IO_SPACE 1
#define PCI_ADDRESS_MEMORY_TYPE_MASK 6
#define PCI_TYPE_64BIT 4
#define PCI_ADDRESS_MEMORY_ADDRESS_MASK 0xFFFFFFF0
#define MmNonCached 0
#define DPFLTR_IHVVIDEO_ID 78
#define DPFLTR_DEFAULT_ID 101

typedef VOID (*PRINT)(PSTRING, ULONG, ULONG);

static ULONG_PTR KiBugCheckData[5];
static ULONG Registers[8], BridgeId, Command, Bar2[2];
static ULONG64 MappedAddress;
static PRINT Callback;
static void *CurrentThread = &Registers;
static unsigned Stalls;
static char Sent[256];
static size_t SentLength;
static void (*OnStall)(void);

static void DPRINT1(const char *Format, ...) { (void)Format; }
static ULONG PciPs4SouthbridgeId(void) { return BridgeId; }
static PVOID KeGetCurrentThread(void) { return CurrentThread; }
static void Transmit(UCHAR Character) { Sent[SentLength++] = (char)Character; }

static void KeStallExecutionProcessor(ULONG Microseconds)
{
    assert(Microseconds == 1);
    ++Stalls;
    if (OnStall)
        OnStall();
}

static PVOID InterlockedCompareExchangePointer(PVOID volatile *Target, PVOID Value, PVOID Expected)
{
    PVOID Old = *Target;

    if (Old == Expected)
        *Target = Value;
    return Old;
}

static void InterlockedExchangePointer(PVOID volatile *Target, PVOID Value) { *Target = Value; }

static int _wcsnicmp(PCWSTR Left, PCWSTR Right, size_t Count)
{
    for (; Count; ++Left, ++Right, --Count)
    {
        WCHAR A = *Left, B = *Right;

        A -= A >= 'a' && A <= 'z' ? 32 : 0;
        B -= B >= 'a' && B <= 'z' ? 32 : 0;
        if (A != B)
            return A - B;
    }
    return 0;
}

static ULONG HalGetBusDataByOffset(int Type, ULONG Bus, ULONG Slot, void *Buffer, ULONG Offset, ULONG Length)
{
    assert(Type == PCIConfiguration && Bus == 0 && Slot == (0x14 | 4 << 5));
    if (Offset == 4)
    {
        assert(Length == 2);
        memcpy(Buffer, &Command, 2);
    }
    else
    {
        assert(Offset == 0x18 && Length == 8);
        memcpy(Buffer, Bar2, 8);
    }
    return Length;
}

static PVOID MmMapIoSpace(PHYSICAL_ADDRESS Address, size_t Size, int Cache)
{
    assert(Size == 0x20 && Cache == MmNonCached);
    MappedAddress = (ULONG64)Address.QuadPart;
    return Registers;
}

static NTSTATUS DbgSetDebugPrintCallback(PRINT Function, BOOLEAN Enable)
{
    assert(Enable ? !Callback : Callback == Function);
    Callback = Enable ? Function : NULL;
    return 0;
}

/* IMPLEMENTATION */

static BOOLEAN Option(PCWSTR Text)
{
    UNICODE_STRING String = { 0, 0, Text };

    while (Text && Text[String.Length / 2])
        String.Length += 2;
    return PciPs4IsGpuOnlyLog(&String);
}

/* Prints through the callback; returns what went out */
static const char *Print(ULONG ComponentId, const char *Text)
{
    STRING Output = { (USHORT)strlen(Text), (USHORT)strlen(Text), Text };

    memset(Sent, 0, sizeof(Sent));
    SentLength = 0;
    Stalls = 0;
    Callback(&Output, ComponentId, 0);
    return Sent;
}

static ULONG64 Start(ULONG Id, ULONG Low, ULONG High, BOOLEAN GpuOnly)
{
    if (Callback)
        PciPs4StopUartLog();
    assert(!Callback);
    MappedAddress = 0;
    BridgeId = Id;
    Bar2[0] = Low;
    Bar2[1] = High;
    PciPs4StartUartLog(GpuOnly);
    assert(!Callback == !MappedAddress);
    return MappedAddress;
}

static void ReleaseOwner(void)
{
    if (Stalls == 100)
        PciPs4UartOwner = NULL;
}

static void TestOptions(void)
{
    assert(!Option(NULL));
    assert(!Option(L"KDWATCHDOG=0"));
    assert(!Option(L"KDWATCHDOG=0 NOTKDGPUONLY=1"));
    assert(!Option(L"KDGPUONLY"));
    assert(!Option(L"KDGPUONLY="));
    assert(!Option(L"KDGPUONLY=0"));
    assert(!Option(L"KDGPUONLY=10"));
    assert(!Option(L"KDGPUONLY=1extra"));
    assert(!Option(L"/KDGPUONLY=1 /KDGPUONLY=0"));
    assert(!Option(L"  / \t"));
    assert(Option(L"KDGPUONLY=1"));
    assert(Option(L"KDWATCHDOG=0 KDGPUONLY=1"));
    assert(Option(L"KDWATCHDOG=0\t /kdgpuonly=1/  "));
    assert(Option(L"KDGPUONLY=0 KDGPUONLY=1"));

    UNICODE_STRING Terminated = { 24, 24, L"KDGPUONLY=1" };     /* a REG_SZ counts its terminator */
    assert(PciPs4IsGpuOnlyLog(&Terminated));
    Terminated.Length = 20;                                     /* not a byte past the length */
    assert(!PciPs4IsGpuOnlyLog(&Terminated));
}

static void TestLocation(void)
{
    PciPs4StopUartLog();                /* never started */
    Command = 6;
    assert(Start(0, 0xC8800004, 0, FALSE) == 0);
    assert(Start(0x90A1104D, 0, 0, FALSE) == 0xD0340000);
    assert(Start(0x90CC104D, 0, 0, FALSE) == 0xD0340000);
    assert(Start(0x90DB104D, 0xC8800004, 0, FALSE) == 0xC890E000);
    assert(Start(0x90DB104D, 0xC880000C, 1, FALSE) == 0x1C890E000);
    assert(Start(0x90DB104D, 0xC8800000, 1, FALSE) == 0xC890E000);
    assert(Start(0x90DB104D, 0x0000E001, 0, FALSE) == 0);
    assert(Start(0x90DB104D, 0x00000004, 0, FALSE) == 0);
    Command = 4;                        /* memory decoding is off */
    assert(Start(0x90DB104D, 0xC8800004, 0, FALSE) == 0);
    assert(Start(0x90A1104D, 0, 0, FALSE) == 0);
    Command = 6;
}

static void TestPrint(void)
{
    int Other;

    Registers[5] = 0x20;
    assert(Start(0x90DB104D, 0xC8800004, 0, FALSE));
    assert(!strcmp(Print(DPFLTR_DEFAULT_ID, "one\ntwo\r\n\n"), "one\r\ntwo\r\n\r\n"));
    assert(Stalls == 0 && !PciPs4UartOwner);
    assert(!strcmp(Print(DPFLTR_IHVVIDEO_ID, "gpu\n"), "gpu\r\n"));
    Callback(NULL, 0, 0);
    Callback(&(STRING){ 4, 4, NULL }, 0, 0);

    /* Another thread prints: wait for it, but not for ever */
    PciPs4UartOwner = &Other;
    OnStall = ReleaseOwner;
    assert(!strcmp(Print(DPFLTR_DEFAULT_ID, "x"), "x"));
    assert(Stalls == 100 && !PciPs4UartOwner);
    PciPs4UartOwner = &Other;
    OnStall = NULL;
    assert(!strcmp(Print(DPFLTR_DEFAULT_ID, "x"), "x"));
    assert(Stalls == 20000 && PciPs4UartOwner == (PVOID)&Other);

    /* An interrupt over the printing thread goes through and leaves it the owner */
    PciPs4UartOwner = CurrentThread;
    assert(!strcmp(Print(DPFLTR_DEFAULT_ID, "x"), "x"));
    assert(Stalls == 0 && PciPs4UartOwner == CurrentThread);
    PciPs4UartOwner = NULL;

    /* A stuck transmitter costs one wait for a whole message */
    Registers[5] = 0;
    assert(!strcmp(Print(DPFLTR_DEFAULT_ID, "lost\n"), ""));
    assert(Stalls == 10000 && !PciPs4UartOwner);
    Registers[5] = 0x20;

    assert(Start(0x90DB104D, 0xC8800004, 0, TRUE));
    assert(!strcmp(Print(DPFLTR_DEFAULT_ID, "x"), ""));
    assert(!strcmp(Print(DPFLTR_IHVVIDEO_ID, "gpu\n"), "gpu\r\n"));

    /* After a crash everything goes out, and nobody is waited for */
    KiBugCheckData[0] = 0x1E;
    PciPs4UartOwner = &Other;
    assert(!strcmp(Print(DPFLTR_DEFAULT_ID, "*** STOP\n"), "*** STOP\r\n"));
    assert(Stalls == 0 && PciPs4UartOwner == (PVOID)&Other);
}

int main(void)
{
    TestOptions();
    TestLocation();
    TestPrint();
    return 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    source_path = Path(directory) / "pci-uart-log.c"
    binary_path = Path(directory) / "pci-uart-log"
    source_path.write_text(fixture.replace("/* IMPLEMENTATION */", source))
    subprocess.run([args.cc, "-std=gnu11", "-fshort-wchar", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-Wno-unused-but-set-variable",
                    "-Wno-builtin-declaration-mismatch", "-Wno-unknown-warning-option",
                    str(source_path), "-o", str(binary_path)], check=True)
    subprocess.run([str(binary_path)], check=True)

print("PASS: the PS4 UART log finds its registers and filters, serializes and gives up")
