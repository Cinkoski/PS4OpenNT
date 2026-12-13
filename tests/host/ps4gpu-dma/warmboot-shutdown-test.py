#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
source = (args.root / "ntos/po/poshutdown.c").read_text()
restart = (args.root / "ntos/ke/amd64/ps4restart.c").read_text()

fixture = r"""
#include <assert.h>
#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef int BOOLEAN, LONG, NTSTATUS, POWER_ACTION;
typedef uint8_t UCHAR;
typedef uint16_t WCHAR;
typedef struct { UCHAR Bytes[16]; } GUID;
typedef void VOID, *PVOID;
#define FALSE 0
#define TRUE 1
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define NT_SUCCESS(status) ((status) >= 0)
#define NTAPI
#define _In_
#define PAGED_CODE()
#define ASSERT assert
#define UNREFERENCED_PARAMETER(context) ((void)(context))
#define DPRINT1(...) ((void)0)
#define DbgPrint(...) ((void)0)
#define APC_LEVEL 1
#define EFI_RESET_PLATFORM_SPECIFIC 3
#define RtlCopyMemory memcpy

enum { PowerActionShutdown, PowerActionShutdownOff, PowerActionShutdownReset };
enum { HalRebootRoutine, HalPowerDownRoutine, WarmRestart, Halted };
static jmp_buf ExitShutdown;
static POWER_ACTION PopShutdownAction;
static LONG PopShutdownStarted;
static BOOLEAN PopWarmRestartRequested, PopShutdownPowerOffPolicy;
static BOOLEAN Quiesced, Held, DevicesPoweredDown, ExpectQuiesce, WarmEntryReturns;
static NTSTATUS DmaStatus, VolumeStatus, DeviceStatus, PrepareStatus, HandoffStatus;
static int Destination;
static NTSTATUS (*PopPrepareWarmRestart)(BOOLEAN *);
static NTSTATUS (*PopQuiesceWarmRestart)(void);
static void (*PopEnterWarmRestart)(NTSTATUS);
static const GUID Ps4WarmGuid = {{ 0xA5 }};
static BOOLEAN Frozen, FreezeFailed, EfiCalled;

static LONG InterlockedExchange(LONG *target, LONG value)
{
    LONG old = *target;
    *target = value;
    return old;
}

static void PopProcessShutDownLists(void) {}
static void KdpLogWatchdogDisable(void) {}
static void KdShutdownBootLog(void) {}
static void KdStopPrintWriter(void) {}
static void PopRecordShutdownTime(void) {}
static void CmShutdownSystem(void) {}
static void CcShutdownSystem(void) {}
static void MmShutdownSystem(int phase) { assert(phase == 0); }
static void IoShutdownSystem(int phase) { assert(Held == (phase != 0)); }
static void KeFreezeExecution(void *a, void *b) { assert(!a && !b); Frozen = TRUE; }
static int KeGetCurrentIrql(void) { return 0; }
static int KeGetCurrentProcessorNumber(void) { return 0; }
static void KeSetSystemAffinityThreadEx(int affinity) { assert(affinity == 1); }
static BOOLEAN KiHasFreezeFailure(void) { return FreezeFailed; }
static NTSTATUS PopFlushVolumes(BOOLEAN shutdown) { assert(Held && shutdown); return VolumeStatus; }
static NTSTATUS PopShutdownSendDevices(POWER_ACTION action)
{
    assert(Held && action == PopShutdownAction);
    DevicesPoweredDown = TRUE;
    return DeviceStatus;
}
static void HalReturnToFirmware(int dest)
{
    Destination = dest;
    longjmp(ExitShutdown, 1);
}
static void HalHaltSystem(void) { assert(Frozen); HalReturnToFirmware(Halted); }
static void ResetSystem(int type, int status, size_t size, const UCHAR *data)
{
    assert(Frozen && type == EFI_RESET_PLATFORM_SPECIFIC && status == 0);
    assert(size == sizeof(WCHAR) + sizeof(GUID));
    assert(data[0] == 0 && data[1] == 0);
    assert(memcmp(data + sizeof(WCHAR), &Ps4WarmGuid, sizeof(GUID)) == 0);
    EfiCalled = TRUE;
    HalReturnToFirmware(WarmRestart);
}
static void (*Ps4WarmResetSystem)(int, int, size_t, const UCHAR *) = ResetSystem;
static NTSTATUS Prepare(BOOLEAN *requested)
{
    *requested = TRUE;
    return PrepareStatus;
}
static NTSTATUS Quiesce(void)
{
    assert(PopWarmRestartRequested && !Held && !Quiesced);
    Quiesced = TRUE;
    return DmaStatus;
}
static void PopHoldUserThreads(void)
{
    assert(Quiesced == ExpectQuiesce);
    Held = TRUE;
}
static void Enter(NTSTATUS status)
{
    assert(Held && DevicesPoweredDown);
    HandoffStatus = status;
    if (!WarmEntryReturns)
        HalReturnToFirmware(WarmRestart);
}
"""

for name in ("PopGracefulShutdown", "PopShutdownSystem"):
    fixture += re.search(r"^(?:VOID|NTSTATUS)\nNTAPI\n" + name + r"\(.*?^\}",
                         source, re.M | re.S).group() + "\n"
fixture += re.search(r"^static\nVOID\nNTAPI\nKiPs4EnterWarmRestart\(.*?^\}",
                     restart, re.M | re.S).group() + "\n"

fixture += r"""
static void RunShutdown(POWER_ACTION action, int target)
{
    Quiesced = Held = DevicesPoweredDown = FALSE;
    Destination = -1;
    if (setjmp(ExitShutdown) == 0)
    {
        PopShutdownSystem(action);
        assert(0);
    }
    assert(Destination == target);
    PopShutdownStarted = PopWarmRestartRequested = FALSE;
}

static void RunFirmwareHandoff(NTSTATUS status, BOOLEAN freezeFailed, int target)
{
    FreezeFailed = freezeFailed;
    Frozen = EfiCalled = FALSE;
    Destination = -1;
    if (setjmp(ExitShutdown) == 0)
        KiPs4EnterWarmRestart(status);
    assert(Frozen && Destination == target && EfiCalled == (target == WarmRestart));
}

int main(void)
{
    PopPrepareWarmRestart = Prepare;
    PopQuiesceWarmRestart = Quiesce;
    PopEnterWarmRestart = Enter;
    ExpectQuiesce = TRUE;
    RunShutdown(PowerActionShutdownReset, WarmRestart);
    assert(HandoffStatus == STATUS_SUCCESS);
    DmaStatus = -2;
    DeviceStatus = -3;
    VolumeStatus = -4;
    RunShutdown(PowerActionShutdownReset, WarmRestart);
    assert(HandoffStatus == DmaStatus);
    DmaStatus = 0;
    RunShutdown(PowerActionShutdownReset, WarmRestart);
    assert(HandoffStatus == VolumeStatus);
    VolumeStatus = 0;
    RunShutdown(PowerActionShutdownReset, WarmRestart);
    assert(HandoffStatus == DeviceStatus);
    PopQuiesceWarmRestart = NULL;
    ExpectQuiesce = FALSE;
    RunShutdown(PowerActionShutdownReset, WarmRestart);
    assert(HandoffStatus == STATUS_NOT_SUPPORTED);
    WarmEntryReturns = TRUE;
    Quiesced = Held = DevicesPoweredDown = FALSE;
    Destination = -1;
    if (setjmp(ExitShutdown) == 0)
        assert(PopShutdownSystem(PowerActionShutdownReset) == STATUS_SUCCESS);
    assert(Destination == -1 && HandoffStatus == STATUS_NOT_SUPPORTED);
    PopShutdownStarted = PopWarmRestartRequested = FALSE;
    PrepareStatus = -5;
    Held = DevicesPoweredDown = FALSE;
    assert(PopShutdownSystem(PowerActionShutdownReset) == PrepareStatus);
    assert(!Held && !DevicesPoweredDown && !PopShutdownStarted && !PopWarmRestartRequested);
    RunShutdown(PowerActionShutdownOff, HalPowerDownRoutine);
    PopPrepareWarmRestart = NULL;
    RunShutdown(PowerActionShutdownReset, HalRebootRoutine);
    RunFirmwareHandoff(-2, FALSE, Halted);
    RunFirmwareHandoff(STATUS_SUCCESS, TRUE, Halted);
    RunFirmwareHandoff(STATUS_SUCCESS, FALSE, WarmRestart);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "warmboot-shutdown.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
