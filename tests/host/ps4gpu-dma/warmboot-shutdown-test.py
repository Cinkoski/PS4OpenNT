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
sleep = (args.root / "ntos/po/sleep.c").read_text()
power = (args.root / "ntos/po/posystem.c").read_text()
volumes = (args.root / "ntos/po/povolumes.c").read_text()
adapter = (args.root / "drivers/directx/dxgkrnl/adapter.c").read_text()
ps4ctl = (args.root / "base/applications/cmdutils/ps4ctl/ps4ctl.c").read_text()

pin_restart = re.search(
    r"^static\nBOOLEAN\nKiPs4PinWarmRestartToBsp\(.*?^\}", restart, re.M | re.S
)
if not pin_restart:
    raise RuntimeError("Could not extract warm restart BSP pin")
pin = pin_restart.group()
prepare_restart = re.search(
    r"^static\nNTSTATUS\nNTAPI\nKiPs4PrepareWarmRestart\(.*?^\}", restart, re.M | re.S
)
if not prepare_restart:
    raise RuntimeError("Could not extract warm restart preparation")
prepare = prepare_restart.group()
if prepare.index("KiPs4PinWarmRestartToBsp()") > prepare.index(
    "KiPs4RequestWarmDma(IOCTL_PS4_WARM_DMA_QUERY)"
):
    raise RuntimeError("Warm restart does not pin BSP before querying the miniport")
claim_reset = re.search(
    r"^static\nNTSTATUS\nKiPs4ClaimColdReset\(.*?^\}", restart, re.M | re.S
)
if not claim_reset:
    raise RuntimeError("Could not extract the claim of the cold reset")
enter_restart = re.search(
    r"^static\nVOID\nNTAPI\nKiPs4EnterWarmRestart\(.*?^\}", restart, re.M | re.S
)
if not enter_restart:
    raise RuntimeError("Could not extract warm restart entry")
if "KeSetSystemAffinityThreadEx(1)" in enter_restart.group():
    raise RuntimeError("Warm restart still changes affinity at the firmware handoff")
if "KeGetCurrentProcessorNumber() != 0" not in enter_restart.group():
    raise RuntimeError("Warm restart accepts a non-BSP firmware handoff")

try_adapter = re.search(
    r"^static BOOL\nPs4GpuTryAdapter\(.*?^\}", ps4ctl, re.M | re.S
)
if not try_adapter:
    raise RuntimeError("Could not extract PS4GPU adapter verifier")
if "Ps4GpuEscape(Session, &Query, sizeof(Query))" not in try_adapter.group():
    raise RuntimeError("PS4GPU fallback does not verify the private query ABI")

open_gpu = re.search(r"^static BOOL\nPs4GpuOpen\(.*?^\}", ps4ctl, re.M | re.S)
if not open_gpu:
    raise RuntimeError("Could not extract PS4GPU adapter discovery")
open_source = open_gpu.group()
if 'GetProcAddress(\n            Session->hGdi32, "D3DKMTOpenAdapterFromHdc")' not in open_source:
    raise RuntimeError("PS4GPU adapter discovery has no HDC fallback")
if "GetDc(NULL)" not in open_source or "ReleaseDc(NULL, ScreenDc)" not in open_source:
    raise RuntimeError("PS4GPU adapter discovery does not safely use the primary HDC")
if open_source.count("Ps4GpuTryAdapter(") < 2:
    raise RuntimeError("PS4GPU display and HDC paths do not share ABI verification")

sleep_level = re.search(
    r"^static\nNTSTATUS\nPopSleepSendToLevel\(.*?^\}", sleep, re.M | re.S
)
if not sleep_level:
    raise RuntimeError("Could not extract S5 device-level wait")
level = sleep_level.group()
if "Traverse->SystemState == PowerSystemShutdown" not in level:
    raise RuntimeError("S5 device power wait is not scoped to terminal shutdown")
if "STATUS_IO_TIMEOUT" not in level or "WaitTimeout" not in level:
    raise RuntimeError("S5 device power wait cannot time out")

sleep_devices = re.search(
    r"^static\nNTSTATUS\nPopSleepSendDevices\(.*?^\}", sleep, re.M | re.S
)
if not sleep_devices:
    raise RuntimeError("Could not extract S5 device traversal")
devices = sleep_devices.group()
shutdown_loop = devices.split(
    "terminal-only traversal alive while lower", 1
)[1].split("Status = PopSleepSendToPowerDevice(&StackTraverse);", 1)[0]
if "ExAllocatePoolWithTag(NonPagedPool, sizeof(*Traverse), POP_SLEEP_TAG)" not in shutdown_loop:
    raise RuntimeError("Timed S5 levels do not own independent completion storage")
if "RtlCopyMemory(Traverse, &StackTraverse, sizeof(*Traverse))" not in shutdown_loop:
    raise RuntimeError("Timed S5 levels do not inherit the terminal power request")
if "if (Status == STATUS_IO_TIMEOUT)" not in shutdown_loop:
    raise RuntimeError("Terminal S5 traversal does not distinguish a timed-out level")
if "continuing S5 teardown below timed-out level" not in shutdown_loop:
    raise RuntimeError("Terminal S5 traversal stops instead of draining lower levels")
if shutdown_loop.index("if (Status == STATUS_IO_TIMEOUT)") > shutdown_loop.index(
    "ExFreePoolWithTag(Traverse, POP_SLEEP_TAG)"
):
    raise RuntimeError("Timed-out S5 completion storage is freed before IRPs finish")

ask_context = re.search(
    r"^typedef struct _POP_ASK_DEVICE_CONTEXT.*?PPOP_ASK_DEVICE_CONTEXT;",
    power,
    re.M | re.S,
)
if not ask_context:
    raise RuntimeError("Could not extract system power completion context")
ask_device = re.search(r"^static\nNTSTATUS\nPopAskDevice\(.*?^\}", power, re.M | re.S)
if not ask_device:
    raise RuntimeError("Could not extract system power device request")
ask = ask_device.group()
if "ExAllocatePoolWithTag(NonPagedPool" not in ask:
    raise RuntimeError("System power request still stores terminal completion state on the stack")
if "WaitStatus == STATUS_TIMEOUT" not in ask or "STATUS_IO_TIMEOUT" not in ask:
    raise RuntimeError("System power request cannot time out")

fixture = r"""
#include <assert.h>
#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef int BOOLEAN, LONG, NTSTATUS, POWER_ACTION;
typedef uint8_t UCHAR, KIRQL;
typedef uint16_t WCHAR;
typedef struct { UCHAR Bytes[16]; } GUID;
typedef void VOID, *PVOID;
#define FALSE 0
#define TRUE 1
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define STATUS_IO_TIMEOUT (-6)
#define NT_SUCCESS(status) ((status) >= 0)
#define NTAPI
#define DECLSPEC_NORETURN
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
enum { HalRebootRoutine, HalPowerDownRoutine, WarmRestart };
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
static BOOLEAN Frozen, FreezeFailed, EfiCalled, EfiRefuses, DisplayCallback;
static int CurrentProcessor, ColdResets;
static KIRQL Irql;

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
static void KeRaiseIrql(KIRQL irql, KIRQL *old) { *old = Irql; Irql = irql; }
static void InbvNotifyDisplayOwnershipLost(void *callback)
{
    /* At PASSIVE_LEVEL it would also capture the screen of a powered down GPU. */
    assert(!callback && !Frozen && Irql == APC_LEVEL);
    DisplayCallback = FALSE;
}
static void KeFreezeExecution(void *a, void *b) { assert(!a && !b); Frozen = TRUE; }
static int KeGetCurrentIrql(void) { return Irql; }
static int KeGetCurrentProcessorNumber(void) { return CurrentProcessor; }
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
/* The EMC did not do it: the HAL gets its try. */
static void ColdReset(void)
{
    assert(DisplayCallback == !Frozen);
    ColdResets++;
}
static struct { void (*ColdReset)(void); } Ps4ColdResetClaim = { ColdReset };
static void HalHaltSystem(void) { assert(!"warm restart halted the console"); }
static void ResetSystem(int type, int status, size_t size, const UCHAR *data)
{
    assert(Frozen && type == EFI_RESET_PLATFORM_SPECIFIC && status == 0);
    assert(size == sizeof(WCHAR) + sizeof(GUID));
    assert(data[0] == 0 && data[1] == 0);
    assert(memcmp(data + sizeof(WCHAR), &Ps4WarmGuid, sizeof(GUID)) == 0);
    EfiCalled = TRUE;
    if (!EfiRefuses)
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
cold_reset = re.search(r"^static\nDECLSPEC_NORETURN\nVOID\nKiPs4ColdReset\(.*?^\}",
                       restart, re.M | re.S)
if not cold_reset:
    raise RuntimeError("Could not extract warm restart cold reset fallback")
fixture += cold_reset.group() + "\n"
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

static void RunFirmwareHandoff(NTSTATUS status, int target, BOOLEAN frozen, BOOLEAN efi)
{
    Frozen = EfiCalled = FALSE;
    DisplayCallback = TRUE;
    Irql = 0;
    ColdResets = 0;
    Destination = -1;
    if (setjmp(ExitShutdown) == 0)
    {
        KiPs4EnterWarmRestart(status);
        assert(0);
    }
    assert(Destination == target && Frozen == frozen && EfiCalled == efi);
    assert(ColdResets == (target == HalRebootRoutine));
    /* A reboot from the frozen state must not call back into the display driver. */
    assert(DisplayCallback == !frozen);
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
    /* The stub stops DMA itself, so no device power status refuses the handoff. */
    VolumeStatus = 0;
    RunShutdown(PowerActionShutdownReset, WarmRestart);
    assert(HandoffStatus == STATUS_SUCCESS);
    DeviceStatus = STATUS_IO_TIMEOUT;
    RunShutdown(PowerActionShutdownReset, WarmRestart);
    assert(HandoffStatus == STATUS_SUCCESS);
    DeviceStatus = 0;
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
    /* Every refused handoff resets the console instead of halting it. */
    RunFirmwareHandoff(-2, HalRebootRoutine, FALSE, FALSE);
    CurrentProcessor = 1;
    RunFirmwareHandoff(STATUS_SUCCESS, HalRebootRoutine, FALSE, FALSE);
    CurrentProcessor = 0;
    FreezeFailed = TRUE;
    RunFirmwareHandoff(STATUS_SUCCESS, HalRebootRoutine, TRUE, FALSE);
    FreezeFailed = FALSE;
    EfiRefuses = TRUE;
    RunFirmwareHandoff(STATUS_SUCCESS, HalRebootRoutine, TRUE, TRUE);
    EfiRefuses = FALSE;
    RunFirmwareHandoff(STATUS_SUCCESS, WarmRestart, TRUE, TRUE);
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

pin_fixture = r"""
#include <assert.h>

typedef int BOOLEAN;
typedef void VOID;
typedef unsigned int ULONG;
typedef struct { long long QuadPart; } LARGE_INTEGER;
#define FALSE 0
#define TRUE 1
#define KernelMode 0
static int CurrentProcessor;
static int DelayCalls;

static void KeSetSystemAffinityThreadEx(unsigned int affinity)
{
    assert(affinity == 1);
}

static int KeGetCurrentProcessorNumber(void)
{
    return CurrentProcessor;
}

static void KeDelayExecutionThread(int Mode, int Alertable, LARGE_INTEGER *Interval)
{
    assert(Mode == KernelMode && !Alertable);
    assert(Interval->QuadPart == -10000LL);
    DelayCalls++;
    if (DelayCalls == 2)
        CurrentProcessor = 0;
}

""" + pin + r"""

int main(void)
{
    CurrentProcessor = 6;
    DelayCalls = 0;
    assert(KiPs4PinWarmRestartToBsp());
    assert(CurrentProcessor == 0 && DelayCalls == 2);

    CurrentProcessor = 0;
    DelayCalls = 0;
    assert(KiPs4PinWarmRestartToBsp());
    assert(DelayCalls == 0);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "warmboot-bsp-pin.c"
    binary = path.with_suffix("")
    path.write_text(pin_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

level_fixture = r"""
#include <assert.h>
#include <stddef.h>

typedef int BOOLEAN, LONG, NTSTATUS, ULONG, SYSTEM_POWER_STATE;
typedef void VOID, *PVOID;
typedef struct { long long QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER;
typedef struct { int Signaled; } KEVENT, *PKEVENT;
typedef NTSTATUS (*PDEVICE_TRAVERSE_CALLBACK)(PVOID, PVOID);
typedef struct _POP_SLEEP_TRAVERSE
{
    SYSTEM_POWER_STATE SystemState;
    ULONG Level;
    NTSTATUS Status;
    volatile LONG Pending;
    KEVENT Event;
} POP_SLEEP_TRAVERSE, *PPOP_SLEEP_TRAVERSE;
typedef struct _DEVICETREE_TRAVERSE_CONTEXT
{
    PPOP_SLEEP_TRAVERSE Traverse;
} DEVICETREE_TRAVERSE_CONTEXT;

#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_TIMEOUT 1
#define STATUS_IO_TIMEOUT (-6)
#define Executive 0
#define KernelMode 0
#define _In_
#define _Inout_
#define POP_SHUTDOWN_DEVICE_TIMEOUT_100NS (10LL * 1000 * 10000LL)
#define DPRINT1(...) ConsumeDebug(__VA_ARGS__)

enum
{
    PowerSystemWorking,
    PowerSystemSleeping1,
    PowerSystemSleeping2,
    PowerSystemSleeping3,
    PowerSystemHibernate,
    PowerSystemShutdown
};

static PVOID IopRootDeviceNode;
static NTSTATUS WaitStatus;
static BOOLEAN WaitCalled, WaitTimed;
static long long WaitTicks;

static VOID ConsumeDebug(const char *Format, ...)
{
    (void)Format;
}

static LONG InterlockedIncrement(volatile LONG *Value)
{
    return ++*Value;
}

static LONG InterlockedDecrement(volatile LONG *Value)
{
    return --*Value;
}

static LONG InterlockedCompareExchange(volatile LONG *Value, LONG Exchange, LONG Comparand)
{
    LONG Old = *Value;
    if (Old == Comparand)
        *Value = Exchange;
    return Old;
}

static VOID KeClearEvent(PKEVENT Event)
{
    Event->Signaled = 0;
}

static NTSTATUS KeWaitForSingleObject(PVOID Object, int WaitReason, int Mode,
                                      BOOLEAN Alertable, PLARGE_INTEGER Timeout)
{
    (void)Object;
    (void)WaitReason;
    (void)Mode;
    (void)Alertable;
    WaitCalled = 1;
    WaitTimed = Timeout != 0;
    WaitTicks = WaitTimed ? Timeout->QuadPart : 0;
    return WaitStatus;
}

static NTSTATUS PopSleepDeviceTraverse(PVOID Node, PVOID Context)
{
    (void)Node;
    (void)Context;
    return STATUS_SUCCESS;
}

static VOID IopInitDeviceTreeTraverseContext(
    DEVICETREE_TRAVERSE_CONTEXT *Context,
    PVOID Root,
    PDEVICE_TRAVERSE_CALLBACK Callback,
    PVOID UserContext)
{
    (void)Root;
    (void)Callback;
    Context->Traverse = UserContext;
}

static VOID IopTraverseDeviceTree(DEVICETREE_TRAVERSE_CONTEXT *Context)
{
    InterlockedIncrement(&Context->Traverse->Pending);
}

""" + level + r"""

int main(void)
{
    POP_SLEEP_TRAVERSE Traverse = {0};

    Traverse.SystemState = PowerSystemShutdown;
    WaitStatus = STATUS_TIMEOUT;
    assert(PopSleepSendToLevel(&Traverse, 7) == STATUS_IO_TIMEOUT);
    assert(WaitCalled && WaitTimed);
    assert(WaitTicks == -POP_SHUTDOWN_DEVICE_TIMEOUT_100NS);

    WaitCalled = WaitTimed = 0;
    Traverse.SystemState = PowerSystemSleeping3;
    WaitStatus = STATUS_SUCCESS;
    assert(PopSleepSendToLevel(&Traverse, 6) == STATUS_SUCCESS);
    assert(WaitCalled && !WaitTimed);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "shutdown-power-timeout.c"
    binary = path.with_suffix("")
    path.write_text(level_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

ask_fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdlib.h>

typedef int BOOLEAN, LONG, NTSTATUS, POWER_ACTION, SYSTEM_POWER_STATE;
typedef unsigned char UCHAR;
typedef unsigned long ULONG;
typedef void VOID, *PVOID;
typedef struct { long long QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER;
typedef struct { int Signaled; } KEVENT, *PKEVENT;
typedef struct { NTSTATUS Status; ULONG Information; } IO_STATUS_BLOCK;
typedef struct { PVOID Unused; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct
{
    UCHAR MajorFunction;
    UCHAR MinorFunction;
    struct
    {
        struct
        {
            ULONG Type;
            union { SYSTEM_POWER_STATE SystemState; } State;
            POWER_ACTION ShutdownType;
        } Power;
    } Parameters;
} IO_STACK_LOCATION, *PIO_STACK_LOCATION;
typedef struct _IRP
{
    IO_STACK_LOCATION Stack;
} IRP, *PIRP;

#define FALSE 0
#define TRUE 1
#define STATUS_SUCCESS 0
#define STATUS_TIMEOUT 1
#define STATUS_PENDING 3
#define STATUS_INSUFFICIENT_RESOURCES (-1)
#define STATUS_IO_TIMEOUT (-6)
#define IRP_MJ_FLUSH_BUFFERS 0x1b
#define IRP_MJ_POWER 0x16
#define IRP_MN_SET_POWER 2
#define SystemPowerState 1
#define NonPagedPool 0
#define NotificationEvent 0
#define Executive 0
#define KernelMode 0
#define _In_
#define PAGED_CODE() ((void)0)
#define POP_ASK_DEVICE_TAG 0x61506f50UL
#define POP_SYSTEM_POWER_TIMEOUT_100NS (10LL * 1000 * 10000LL)
#define DPRINT1(...) ((void)0)

enum
{
    PowerSystemWorking,
    PowerSystemSleeping1,
    PowerSystemSleeping2,
    PowerSystemSleeping3,
    PowerSystemHibernate,
    PowerSystemShutdown
};
enum
{
    PowerActionShutdownOff = 5
};

""" + ask_context.group() + r"""

static NTSTATUS DriverStatus;
static NTSTATUS WaitStatus;
static NTSTATUS CompletionStatus;
static BOOLEAN WaitCalled, WaitTimed;
static long long WaitTicks;
static ULONG PoolAllocations, PoolFrees, Dereferences;
static PVOID LastAllocation;
static PKEVENT LastEvent;
static IO_STATUS_BLOCK *LastIoStatus;
static IRP PendingIrp;

static PDEVICE_OBJECT IoGetAttachedDeviceReference(PDEVICE_OBJECT DeviceObject)
{
    return DeviceObject;
}

static VOID ObDereferenceObject(PVOID Object)
{
    (void)Object;
    Dereferences++;
}

static PVOID ExAllocatePoolWithTag(int PoolType, ULONG Size, ULONG Tag)
{
    (void)PoolType;
    (void)Tag;
    PoolAllocations++;
    LastAllocation = malloc(Size);
    return LastAllocation;
}

static VOID ExFreePoolWithTag(PVOID Pointer, ULONG Tag)
{
    (void)Tag;
    PoolFrees++;
    free(Pointer);
}

static VOID KeInitializeEvent(PKEVENT Event, int Type, BOOLEAN State)
{
    (void)Type;
    Event->Signaled = State;
}

static PIRP IoBuildSynchronousFsdRequest(
    ULONG MajorFunction,
    PDEVICE_OBJECT DeviceObject,
    PVOID Buffer,
    ULONG Length,
    PLARGE_INTEGER StartingOffset,
    PKEVENT Event,
    IO_STATUS_BLOCK *IoStatus)
{
    (void)MajorFunction;
    (void)DeviceObject;
    (void)Buffer;
    (void)Length;
    (void)StartingOffset;
    LastEvent = Event;
    LastIoStatus = IoStatus;
    return &PendingIrp;
}

static PIO_STACK_LOCATION IoGetNextIrpStackLocation(PIRP Irp)
{
    return &Irp->Stack;
}

static NTSTATUS IoCallDriver(PDEVICE_OBJECT DeviceObject, PIRP Irp)
{
    (void)DeviceObject;
    (void)Irp;
    return DriverStatus;
}

static NTSTATUS KeWaitForSingleObject(PVOID Object, int WaitReason, int Mode,
                                      BOOLEAN Alertable, PLARGE_INTEGER Timeout)
{
    (void)Object;
    (void)WaitReason;
    (void)Mode;
    (void)Alertable;
    WaitCalled = TRUE;
    WaitTimed = Timeout != NULL;
    WaitTicks = WaitTimed ? Timeout->QuadPart : 0;
    if (WaitStatus == STATUS_SUCCESS)
        LastIoStatus->Status = CompletionStatus;
    return WaitStatus;
}

""" + ask + r"""

int main(void)
{
    DEVICE_OBJECT Device = {0};

    DriverStatus = STATUS_PENDING;
    WaitStatus = STATUS_TIMEOUT;
    assert(PopAskDevice(&Device,
                        IRP_MN_SET_POWER,
                        PowerSystemShutdown,
                        PowerActionShutdownOff) == STATUS_IO_TIMEOUT);
    assert(WaitCalled && WaitTimed);
    assert(WaitTicks == -POP_SYSTEM_POWER_TIMEOUT_100NS);
    assert(PoolAllocations == 1 && PoolFrees == 0 && Dereferences == 0);
    assert(LastEvent != NULL && LastIoStatus != NULL);
    LastIoStatus->Status = STATUS_SUCCESS;
    free(LastAllocation);

    WaitCalled = WaitTimed = FALSE;
    PoolAllocations = PoolFrees = Dereferences = 0;
    WaitStatus = STATUS_SUCCESS;
    CompletionStatus = STATUS_SUCCESS;
    assert(PopAskDevice(&Device,
                        IRP_MN_SET_POWER,
                        PowerSystemShutdown,
                        PowerActionShutdownOff) == STATUS_SUCCESS);
    assert(WaitTimed);
    assert(PoolAllocations == 1 && PoolFrees == 1 && Dereferences == 1);

    WaitCalled = WaitTimed = FALSE;
    PoolAllocations = PoolFrees = Dereferences = 0;
    assert(PopAskDevice(&Device,
                        IRP_MN_SET_POWER,
                        PowerSystemSleeping3,
                        PowerActionShutdownOff) == STATUS_SUCCESS);
    assert(WaitCalled && !WaitTimed);
    assert(PoolAllocations == 0 && PoolFrees == 0 && Dereferences == 1);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "shutdown-system-power-timeout.c"
    binary = path.with_suffix("")
    path.write_text(ask_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

at_risk = re.search(r"^static\nBOOLEAN\nPopIsVolumeDataAtRisk\(.*?^\}", volumes, re.M | re.S)
flush_volumes = re.search(r"^NTSTATUS\nNTAPI\nPopFlushVolumes\(.*?^\}", volumes, re.M | re.S)
if not at_risk or not flush_volumes:
    raise RuntimeError("Could not extract shutdown volume flush")

volume_fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdlib.h>

typedef int BOOLEAN, NTSTATUS;
typedef unsigned long ULONG;
typedef void VOID, *PVOID;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef struct { NTSTATUS Status; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct
{
    LIST_ENTRY Volume;
    PDEVICE_OBJECT DeviceObject;
} DEVICE_OBJECT_POWER_EXTENSION, *PDEVICE_OBJECT_POWER_EXTENSION;

#define NTAPI
#define _In_
#define PAGED_CODE() ((void)0)
#define DPRINT(...) ((void)0)
#define DPRINT1(...) ((void)0)
#define TRUE 1
#define FALSE 0
#define NonPagedPool 0
#define NT_SUCCESS(status) ((status) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_INSUFFICIENT_RESOURCES (-1)
#define STATUS_INVALID_DEVICE_REQUEST (-2)
#define STATUS_NOT_IMPLEMENTED (-3)
#define STATUS_NOT_SUPPORTED (-4)
#define STATUS_MEDIA_WRITE_PROTECTED (-5)
#define STATUS_IO_DEVICE_ERROR (-6)
#define CONTAINING_RECORD(address, type, field) \
    ((type *)((char *)(address) - offsetof(type, field)))
#define KeAcquireGuardedMutex(lock) ((void)(lock))
#define KeReleaseGuardedMutex(lock) ((void)(lock))
#define ObReferenceObject(object) ((void)(object))
#define ObDereferenceObject(object) ((void)(object))
#define ExAllocatePoolWithTag(type, size, tag) malloc(size)
#define ExFreePoolWithTag(pointer, tag) free(pointer)

static LIST_ENTRY PopVolumeDevices;
static int PopVolumeLock, Written;

static NTSTATUS PopWriteOutVolume(PDEVICE_OBJECT Volume, BOOLEAN ShuttingDown)
{
    assert(ShuttingDown);
    Written++;
    return Volume->Status;
}

""" + at_risk.group() + "\n" + flush_volumes.group() + r"""

static NTSTATUS Flush(NTSTATUS First, NTSTATUS Second)
{
    DEVICE_OBJECT Devices[2] = {{First}, {Second}};
    DEVICE_OBJECT_POWER_EXTENSION Dopes[2];

    PopVolumeDevices.Flink = &Dopes[0].Volume;
    Dopes[0].Volume.Flink = &Dopes[1].Volume;
    Dopes[1].Volume.Flink = &PopVolumeDevices;
    Dopes[0].DeviceObject = &Devices[0];
    Dopes[1].DeviceObject = &Devices[1];
    Written = 0;
    NTSTATUS Status = PopFlushVolumes(TRUE);
    assert(Written == 2);
    return Status;
}

int main(void)
{
    assert(Flush(STATUS_SUCCESS, STATUS_SUCCESS) == STATUS_SUCCESS);
    assert(Flush(STATUS_INVALID_DEVICE_REQUEST, STATUS_MEDIA_WRITE_PROTECTED) == STATUS_SUCCESS);
    assert(Flush(STATUS_NOT_IMPLEMENTED, STATUS_NOT_SUPPORTED) == STATUS_SUCCESS);
    /* An error that risks data counts wherever it comes in the list. */
    assert(Flush(STATUS_IO_DEVICE_ERROR, STATUS_NOT_SUPPORTED) == STATUS_IO_DEVICE_ERROR);
    assert(Flush(STATUS_NOT_SUPPORTED, STATUS_IO_DEVICE_ERROR) == STATUS_IO_DEVICE_ERROR);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "shutdown-volume-flush.c"
    binary = path.with_suffix("")
    path.write_text(volume_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-multichar",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

quiesce_timed = re.search(
    r"^#define DXGKP_PS4_WARM_QUIESCE_TIMEOUT_MS.*?"
    r"^DxgkpQuiescePs4WarmDmaTimed\(.*?^\}", adapter, re.M | re.S
)
if not quiesce_timed:
    raise RuntimeError("Could not extract the timed GPU drain")

quiesce_fixture = r"""
#include <assert.h>
#include <stdlib.h>

typedef int LONG, NTSTATUS;
typedef void VOID, *PVOID, *HANDLE;
typedef struct { long long QuadPart; } LARGE_INTEGER;
typedef struct { int Signaled; } KEVENT;
typedef struct { int Unused; } OBJECT_ATTRIBUTES;
typedef long long LONGLONG;
typedef struct { int RemoveRundownRef; LONG WarmRestartStopping; } DXGKRNL_ADAPTER, *PDXGKRNL_ADAPTER;

#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_TIMEOUT 0x102
#define STATUS_UNSUCCESSFUL (-1)
#define STATUS_INSUFFICIENT_RESOURCES (-2)
#define STATUS_DEVICE_NOT_READY (-3)
#define STATUS_IO_TIMEOUT (-6)
#define NT_SUCCESS(status) ((status) >= 0)
#define NTAPI
#define _In_
#define PAGED_CODE() ((void)0)
#define TAG_DXGK_ADAPTER 0
#define NonPagedPool 0
#define NotificationEvent 0
#define IO_NO_INCREMENT 0
#define Executive 0
#define KernelMode 0
#define THREAD_ALL_ACCESS 0
#define OBJ_KERNEL_HANDLE 0
#define DXGKRNL_ERR(...) ((void)0)
#define InitializeObjectAttributes(a, n, f, r, s) ((a)->Unused = 0)

enum { InTime, Late, NeverBegun } Mode;
static int Allocations, FailAllocation, FailThread;
static NTSTATUS DrainStatus;
static VOID (*ThreadStart)(PVOID);
static PVOID ThreadContext;

static PVOID ExAllocatePoolWithTag(int type, size_t size, int tag)
{
    (void)type, (void)tag;
    if (FailAllocation)
        return NULL;
    Allocations++;
    return malloc(size);
}
static VOID ExFreePoolWithTag(PVOID block, int tag) { (void)tag; Allocations--; free(block); }
static LONG InterlockedDecrement(LONG *value) { return --*value; }
static LONG InterlockedExchange(LONG *value, LONG next) { LONG old = *value; *value = next; return old; }
static VOID ExReleaseRundownProtection(int *ref) { assert(*ref == 1); --*ref; }
static VOID KeSetSystemAffinityThreadEx(int affinity) { assert(affinity == 1); }
static VOID KeInitializeEvent(KEVENT *event, int type, int state) { (void)type; event->Signaled = state; }
static VOID KeSetEvent(KEVENT *event, int increment, int wait) { (void)increment, (void)wait; event->Signaled = 1; }
static VOID PsTerminateSystemThread(NTSTATUS status) { (void)status; }
static VOID ZwClose(HANDLE handle) { (void)handle; }
static NTSTATUS PsCreateSystemThread(HANDLE *thread, int access, OBJECT_ATTRIBUTES *attributes,
                                     HANDLE process, PVOID client, VOID (*start)(PVOID), PVOID context)
{
    (void)access, (void)attributes, (void)process, (void)client;
    *thread = NULL;
    if (FailThread)
        return STATUS_INSUFFICIENT_RESOURCES;
    ThreadStart = start;
    ThreadContext = context;
    return STATUS_SUCCESS;
}
static NTSTATUS KeWaitForSingleObject(KEVENT *event, int reason, int mode, int alertable, LARGE_INTEGER *timeout)
{
    (void)reason, (void)mode, (void)alertable;
    assert(timeout && timeout->QuadPart < 0);
    if (Mode != InTime)
        return STATUS_TIMEOUT;
    ThreadStart(ThreadContext);
    assert(event->Signaled);
    return STATUS_SUCCESS;
}
static NTSTATUS DxgkpQuiescePs4WarmDma(PDXGKRNL_ADAPTER adapter)
{
    if (adapter->WarmRestartStopping && Mode == NeverBegun)
        return STATUS_DEVICE_NOT_READY;
    adapter->WarmRestartStopping = 1;
    return DrainStatus;
}

""" + quiesce_timed.group() + r"""

int main(void)
{
    DXGKRNL_ADAPTER Adapter = {1, 0};

    assert(DxgkpQuiescePs4WarmDmaTimed(&Adapter) == STATUS_SUCCESS);
    assert(!Adapter.RemoveRundownRef && !Allocations);

    DrainStatus = -9;
    Adapter = (DXGKRNL_ADAPTER){1, 0};
    assert(DxgkpQuiescePs4WarmDmaTimed(&Adapter) == -9);
    assert(!Adapter.RemoveRundownRef && !Allocations);

    /* The late thread keeps its context and the adapter until it is done with them. */
    for (Mode = Late; Mode <= NeverBegun; Mode++)
    {
        Adapter = (DXGKRNL_ADAPTER){1, 0};
        assert(DxgkpQuiescePs4WarmDmaTimed(&Adapter) == STATUS_IO_TIMEOUT);
        assert(Adapter.WarmRestartStopping && Adapter.RemoveRundownRef && Allocations == 1);
        ThreadStart(ThreadContext);
        assert(!Adapter.RemoveRundownRef && !Allocations);
    }

    FailThread = 1;
    Adapter = (DXGKRNL_ADAPTER){1, 0};
    assert(DxgkpQuiescePs4WarmDmaTimed(&Adapter) == STATUS_INSUFFICIENT_RESOURCES);
    assert(!Adapter.RemoveRundownRef && !Allocations);
    FailAllocation = 1;
    Adapter = (DXGKRNL_ADAPTER){1, 0};
    assert(DxgkpQuiescePs4WarmDmaTimed(&Adapter) == STATUS_INSUFFICIENT_RESOURCES);
    assert(!Adapter.RemoveRundownRef && !Allocations);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "warm-gpu-drain.c"
    binary = path.with_suffix("")
    path.write_text(quiesce_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)

prepare_fixture = r"""
#include <assert.h>
#include <string.h>

typedef int BOOLEAN, NTSTATUS, *PBOOLEAN;
typedef unsigned int ULONG;
typedef struct { int Unused; } GUID;
typedef struct { ULONG Version, ProcessId, ThreadId; } PS4_WARMBOOT_REQUEST_V1;
#define FALSE 0
#define TRUE 1
#define NTAPI
#define _Out_
#define PAGED_CODE() ((void)0)
#define DbgPrint(...) ((void)0)
#define NT_SUCCESS(status) ((status) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_VARIABLE_NOT_FOUND (-1)
#define STATUS_BUFFER_TOO_SMALL (-2)
#define STATUS_INVALID_PARAMETER (-3)
#define STATUS_DEVICE_NOT_READY (-4)
#define PS4_WARMBOOT_REQUEST 0
#define PS4_WARMBOOT_VERSION 1
#define VARIABLE_ATTRIBUTE_NON_VOLATILE 1
#define IOCTL_PS4_WARM_DMA_QUERY 0
#define HandleToULong(handle) (handle)
#define PsGetCurrentProcessId() 42U
#define PsGetCurrentThreadId() 43U
#define STATUS_OBJECT_NAME_NOT_FOUND (-5)
#define VOID void
#define OBJ_CASE_INSENSITIVE 1
#define OBJ_KERNEL_HANDLE 2
#define RTL_CONSTANT_STRING(text) (text)
#define PS4_COLD_RESET_CALLBACK "claim"
typedef const char *UNICODE_STRING;
typedef struct { UNICODE_STRING *Name; int Attributes; } OBJECT_ATTRIBUTES;
typedef struct { int References; } CALLBACK_OBJECT, *PCALLBACK_OBJECT;
#define InitializeObjectAttributes(a, n, f, r, s) ((a)->Name = (n), (a)->Attributes = (f))
#define ObDereferenceObject(object) ((object)->References--)

static const GUID Ps4WarmGuid;
static PS4_WARMBOOT_REQUEST_V1 Variable;
static BOOLEAN Present;
static ULONG VariableSize;

static NTSTATUS HalGetEnvironmentVariableEx(int name, const GUID *guid, void *value, ULONG *size, ULONG *attributes)
{
    (void)name, (void)guid, (void)attributes;
    if (!Present)
        return STATUS_VARIABLE_NOT_FOUND;
    if (VariableSize > *size)
        return STATUS_BUFFER_TOO_SMALL;
    memcpy(value, &Variable, VariableSize);
    *size = VariableSize;
    return STATUS_SUCCESS;
}
static NTSTATUS HalSetEnvironmentVariableEx(int name, const GUID *guid, void *value, ULONG size, ULONG attributes)
{
    (void)name, (void)guid, (void)attributes;
    assert(Present && !value && !size);
    Present = FALSE;
    return STATUS_SUCCESS;
}
static BOOLEAN KiPs4PinWarmRestartToBsp(void) { return TRUE; }

static struct { void (*ColdReset)(void); } Ps4ColdResetClaim;
static CALLBACK_OBJECT CallbackObject;
static BOOLEAN DmaRefuses, NoCallback, NoAnswer;
static int Claims;

static NTSTATUS KiPs4RequestWarmDma(ULONG ioctl)
{
    (void)ioctl;
    return DmaRefuses ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS;
}
static void ColdReset(void) {}
static NTSTATUS ExCreateCallback(PCALLBACK_OBJECT *object, OBJECT_ATTRIBUTES *attributes,
                                 BOOLEAN create, BOOLEAN multiple)
{
    assert(!strcmp(*attributes->Name, "claim") && !create && !multiple);
    if (NoCallback)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    CallbackObject.References++;
    *object = &CallbackObject;
    return STATUS_SUCCESS;
}
static void ExNotifyCallback(PCALLBACK_OBJECT object, void *claim, void *unused)
{
    assert(object == &CallbackObject && claim == &Ps4ColdResetClaim && !unused);
    Claims++;
    if (!NoAnswer)
        Ps4ColdResetClaim.ColdReset = ColdReset;
}

""" + claim_reset.group() + "\n" + prepare + r"""

static NTSTATUS Run(ULONG version, ULONG thread, ULONG size, BOOLEAN requested)
{
    BOOLEAN Requested = TRUE;
    NTSTATUS Status;

    Variable = (PS4_WARMBOOT_REQUEST_V1){version, 42, thread};
    VariableSize = size;
    Present = size != 0;
    Status = KiPs4PrepareWarmRestart(&Requested);
    /* Whatever it held, no request outlives the shutdown that read it. */
    assert(!Present && Requested == requested && !CallbackObject.References);
    return Status;
}

int main(void)
{
    const ULONG Size = sizeof(Variable);

    assert(Run(1, 43, 0, FALSE) == STATUS_SUCCESS);
    /* The claim is final: only a restart that nothing else refuses makes it. */
    DmaRefuses = TRUE;
    assert(Run(1, 43, Size, TRUE) == STATUS_DEVICE_NOT_READY);
    DmaRefuses = FALSE;
    NoCallback = TRUE;
    assert(Run(1, 43, Size, TRUE) == STATUS_OBJECT_NAME_NOT_FOUND);
    NoCallback = FALSE;
    assert(!Claims);
    NoAnswer = TRUE;
    assert(Run(1, 43, Size, TRUE) == STATUS_DEVICE_NOT_READY);
    NoAnswer = FALSE;
    assert(Run(1, 43, Size, TRUE) == STATUS_SUCCESS);
    assert(Claims == 2 && Ps4ColdResetClaim.ColdReset == ColdReset);
    assert(Run(1, 44, Size, FALSE) == STATUS_SUCCESS);
    assert(Run(2, 43, Size, FALSE) == STATUS_INVALID_PARAMETER);
    assert(Run(1, 43, Size - 1, FALSE) == STATUS_INVALID_PARAMETER);
    assert(Run(1, 43, Size + 1, FALSE) == STATUS_BUFFER_TOO_SMALL);
    assert(Claims == 2);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "warm-request.c"
    binary = path.with_suffix("")
    path.write_text(prepare_fixture)
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    str(path), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
