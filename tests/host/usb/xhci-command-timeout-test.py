#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# PURPOSE: Exercise xHCI command timeouts against a simulated controller and clock.
import argparse
import pathlib
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
base = pathlib.Path(args.root) / 'drivers/usb/usbxhci'
source = (base / 'usbxhci.c').read_text()


def function(name):
    match = re.search(r'(?m)^static\s+(?:__inline\s+)?\w+\s+' + name + r'\([^;{]*?\)\n\{.*?^\}\n', source, re.S)
    assert match, name
    return match[0]


constants = ''.join(re.findall(r'(?m)^#define XHCI_(?:GET_COMPLETION|COMPLETION|TRB|CRCR|USBSTS|COMMAND)_\w+(?:\(\w+\))? .*\n',
                               (base / 'hardware.h').read_text()))
constants += ''.join(re.findall(r'(?m)^#define XHCI_(?:COMMAND_\w+|EVENT_RING_SETTLE_US) \d+\n', source))
abort_result = re.search(r'(?s)typedef enum _XHCI_ABORT_RESULT \{.*?\} XHCI_ABORT_RESULT;\n', source)[0]
stubs = r'''
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define _In_
#define _In_opt_
#define _Inout_
#define _Out_
#define _Out_opt_
#define __inline inline
#define VOID void
#define TRUE 1
#define FALSE 0
#define PASSIVE_LEVEL 0
#define DISPATCH_LEVEL 2
#define HIGH_LEVEL 15
#define NonPagedPool 0
#define XHCI_TAG 0
#define XHCI_TRACE_COMMANDS 0
#define STATUS_SUCCESS 0
#define STATUS_TIMEOUT 0x102
#define NotificationEvent 0
#define SynchronizationEvent 1
#define IO_NO_INCREMENT 0
#define XHCI_MAX_ENDPOINTS 31
#define ASSERT assert
#define DPRINT(...) ((void)0)
#define DPRINT1(...) ((void)0)
#define XHCI_DBG(...) ((void)0)
#define UNREFERENCED_PARAMETER(p) ((void)(p))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define CONTAINING_RECORD(p, type, field) ((type *)((char *)(p) - __builtin_offsetof(type, field)))
typedef unsigned char BOOLEAN, UCHAR, *PUCHAR, KIRQL;
typedef uint32_t ULONG, *PULONG, MPSTATUS;
typedef int32_t LONG, NTSTATUS;
typedef int KSPIN_LOCK;
typedef uint64_t ULONGLONG;
typedef int64_t LONGLONG;
typedef size_t SIZE_T;
typedef void *PVOID;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER;
enum { MP_STATUS_SUCCESS, MP_STATUS_ERROR, MP_STATUS_NO_RESOURCES, MP_STATUS_HW_ERROR };
typedef struct { int Type, Signalled; } KEVENT, *PKEVENT;
typedef struct LIST_ENTRY { struct LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
#define InitializeListHead(h) ((h)->Flink = (h)->Blink = (h))
#define IsListEmpty(h) ((h)->Flink == (h))
#define InsertTailList(h, e) ((e)->Flink = (h), (e)->Blink = (h)->Blink, (h)->Blink->Flink = (e), (h)->Blink = (e))
#define RemoveEntryList(e) ((e)->Flink->Blink = (e)->Blink, (e)->Blink->Flink = (e)->Flink)
typedef struct { ULONG Parameter1, Parameter2, Status, Control; } XHCI_TRB, *PXHCI_TRB;
typedef struct { PVOID VirtualAddress; SIZE_T Length; LARGE_INTEGER PhysicalAddress; } BUFFER;
typedef struct { struct { ULONG CycleState, EnqueueIndex, DequeueIndex; } TransferRing; KSPIN_LOCK Lock; }
    XHCI_ENDPOINT, *PXHCI_ENDPOINT;
typedef struct { UCHAR SlotId; BOOLEAN Addressed, Configured, DisablePending, PortResetSinceAddress;
    ULONG HighestEndpointId, Ep0RingCycleState, Ep0RingEnqueueIndex, Ep0RingDequeueIndex;
    BUFFER Ep0TransferRing; PXHCI_ENDPOINT EndpointTable[32]; } XHCI_DEVICE_SLOT, *PXHCI_DEVICE_SLOT;
typedef struct { LIST_ENTRY ListEntry; volatile LONG References; KEVENT CompletionEvent; ULONGLONG CommandPointer;
    ULONG CommandType, CompletionCode; UCHAR SlotId; volatile LONG Completed; BOOLEAN InList, Embedded; }
    XHCI_COMMAND_CONTEXT, *PXHCI_COMMAND_CONTEXT;
typedef struct { volatile ULONG UsbSts, CrCrLow, CrCrHigh; } OPERATIONAL;
typedef struct { BOOLEAN FatalError; volatile LONG StoppingOrRemoved; OPERATIONAL *OperationalRegisters;
    PXHCI_TRB CommandRing; LARGE_INTEGER CommandRingPhysical; ULONG CommandRingTrbCount, CommandRingCycleState;
    ULONG CommandRingEnqueueIndex; LIST_ENTRY CommandContextList; KSPIN_LOCK CommandLock;
    KEVENT CommandAbortEvent; volatile LONG CommandAbortCount, CommandRingStopped; BOOLEAN CommandRingHeld;
    XHCI_COMMAND_CONTEXT FrozenCommand; } XHCI_EXTENSION, *PXHCI_EXTENSION;

static XHCI_EXTENSION extension;
static OPERATIONAL ops;
static XHCI_TRB ring[XHCI_COMMAND_RING_TRBS];
static XHCI_DEVICE_SLOT slot;
static ULONGLONG now_us, stalled_us, slept_us;
static KIRQL irql;
static int references, resets, allocations;
static void controller_run(void);
static void (*while_waiting)(void);

#define KeGetCurrentIrql() irql
#define KeMemoryBarrier() ((void)0)
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define KeInitializeEvent(e, type, state) (*(e) = (KEVENT){ type, state })
#define KeSetEvent(e, i, w) ((e)->Signalled = 1)
static void KeAcquireSpinLock(KSPIN_LOCK *lock, KIRQL *old) { assert(!*lock); *lock = 1; *old = irql; }
static void KeReleaseSpinLock(KSPIN_LOCK *lock, KIRQL old) { assert(*lock); *lock = 0; }
#define InterlockedIncrement(p) (++*(p))
#define InterlockedDecrement(p) (--*(p))
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG old = *p; *p = v; return old; }
static void *ExAllocatePoolWithTag(int pool, size_t size, int tag) { allocations++; return calloc(1, size); }
static void ExFreePoolWithTag(void *p, int tag) { allocations--; free(p); }
static LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER *frequency)
{
    if (frequency) frequency->QuadPart = 1000000;
    return (LARGE_INTEGER){ now_us };
}
static void pass_time(ULONGLONG us)
{
    now_us += us;
    controller_run();
}
static void KeStallExecutionProcessor(ULONG us) { stalled_us += us; pass_time(us); }
static void sleep_us(LONGLONG us)
{
    void (*hook)(void) = while_waiting;
    assert(irql == PASSIVE_LEVEL && !extension.CommandLock);
    /* A kernel wait ends on a clock tick. */
    us = (us + 15624) / 15625 * 15625;
    slept_us += us;
    pass_time(us);
    while_waiting = NULL;
    if (hook) hook();
}
static void KeDelayExecutionThread(int mode, int alertable, LARGE_INTEGER *interval)
{
    sleep_us(-interval->QuadPart / 10);
}
static NTSTATUS KeWaitForSingleObject(KEVENT *event, int r, int m, int a, LARGE_INTEGER *timeout)
{
    assert(irql == PASSIVE_LEVEL);
    if (!event->Signalled)
    {
        assert(timeout);
        sleep_us(-timeout->QuadPart / 10);
    }
    if (!event->Signalled) return STATUS_TIMEOUT;
    if (event->Type == SynchronizationEvent) event->Signalled = 0;
    return STATUS_SUCCESS;
}
#define Executive 0
#define KernelMode 0

/* The controller runs one command at a time from its own dequeue pointer. Parameter1 selects the time that a
 * command takes in milliseconds. Aborting takes effect on the write of CRCR's high dword. */
enum { STUCK = 0x7fffffff };
static struct { ULONG index, cycle; int executing, rang, ignores_abort, hides_events, abort; ULONGLONG until; } hw;
static struct { ULONGLONG pointer; ULONG code, slot; } events[64];
static ULONG event_count, event_next, executed[64], executed_count;
static ULONGLONG ring_base = 0x1234500000040ULL & ~0x3fULL;
static void post_event(ULONG code, ULONG control)
{
    assert(event_count < 64);
    events[event_count].pointer = ring_base + hw.index * 16;
    events[event_count].code = code;
    events[event_count++].slot = control >> 24;
}
static void hw_advance(void)
{
    if (++hw.index == XHCI_COMMAND_RING_TRBS - 1)
    {
        hw.index = 0;
        hw.cycle ^= 1;
    }
}
static void controller_run(void)
{
    while (ops.CrCrLow & XHCI_CRCR_CRR)
    {
        PXHCI_TRB trb = &ring[hw.index];
        if (hw.abort && !hw.ignores_abort)
        {
            ULONG control = trb->Control;
            if (hw.executing)
            {
                if (!hw.hides_events) post_event(XHCI_COMPLETION_COMMAND_ABORTED, control);
                hw_advance();
            }
            if (!hw.hides_events) post_event(XHCI_COMPLETION_COMMAND_RING_STOPPED, 0);
            hw.executing = hw.abort = hw.rang = 0;
            ops.CrCrLow = 0;
            return;
        }
        if (!hw.executing)
        {
            if (!hw.rang || (trb->Control & 1) != hw.cycle) { hw.rang = 0; return; }
            hw.executing = 1;
            hw.until = trb->Parameter1 == STUCK ? ~0ULL : now_us + trb->Parameter1 * 1000ULL;
            if ((trb->Control >> 10 & 63) != XHCI_TRB_TYPE_CMD_NOOP)
                executed[executed_count++] = trb->Parameter2;
        }
        if (now_us < hw.until) return;
        post_event(XHCI_COMPLETION_SUCCESS, trb->Control);
        hw.executing = 0;
        hw_advance();
    }
}
static void XHCI_RingCommandDoorbell(PXHCI_EXTENSION e)
{
    ops.CrCrLow |= XHCI_CRCR_CRR;
    hw.rang = 1;
    controller_run();
}
static ULONG crcr_low;
static ULONG XHCI_READ_REGISTER_ULONG(volatile ULONG *reg) { return *reg; }
static void XHCI_WRITE_REGISTER_ULONG(volatile ULONG *reg, ULONG value)
{
    if (reg == &ops.CrCrLow) { crcr_low = value; return; }
    assert(reg == &ops.CrCrHigh);
    ULONGLONG pointer = (ULONGLONG)value << 32 | (crcr_low & ~0x3fu);
    assert(pointer >= ring_base && pointer < ring_base + sizeof(ring));
    if (ops.CrCrLow & XHCI_CRCR_CRR)
    {
        hw.abort = (crcr_low & XHCI_CRCR_CA) != 0;
        return;
    }
    hw.index = (pointer - ring_base) / 16;
    hw.cycle = crcr_low & 1;
}
#define XHCI_TraceCommandRingState(...) ((void)0)
#define XHCI_WaitForClaimedEvents(e) assert(irql == PASSIVE_LEVEL)
#define XHCI_DrainDeferredTransferCompletions(e) ((void)0)
#define XHCI_SlotIsGone(e, id) FALSE
#define XHCI_GetSlot(e, id) ((id) == 1 ? &slot : NULL)
#define XHCI_AssignSlot(e, id) ((void)0)
#define XHCI_FinalizeDisableSlot(e, s, id) ((void)0)
#define XHCI_UpdateDeviceAddressMap(e, s, a) ((void)0)
#define XHCI_ClearActiveTransfersLocked(e) ((void)0)
#define XHCI_EventRingHasPendingTrb(e) (event_next != event_count)
static void XHCI_ServiceEventRing(PXHCI_EXTENSION e, BOOLEAN ack, BOOLEAN callbacks);
static BOOLEAN XHCI_ReferenceControllerWorker(PXHCI_EXTENSION e) { references++; return TRUE; }
static void XHCI_DereferenceControllerWorker(PXHCI_EXTENSION e) { references--; }
static void XHCI_HandleCommandTimeout(PXHCI_EXTENSION e, PXHCI_COMMAND_CONTEXT c) { resets++; e->FatalError = TRUE; }
static MPSTATUS XHCI_RecoverControllerAfterCommandTimeout(PXHCI_EXTENSION e) { return MP_STATUS_ERROR; }
static MPSTATUS XHCI_WaitForCommandCompletion(PXHCI_EXTENSION, ULONG, PXHCI_COMMAND_CONTEXT, PUCHAR, PULONG);
'''
names = ['XHCI_CommandContextInit', 'XHCI_DereferenceCommandContext', 'XHCI_CommandContextLink',
         'XHCI_CommandContextUnlink', 'XHCI_CommandContextUnlinkByPointer', 'XHCI_GetCommandRingTrb',
         'XHCI_PublishTrbControl', 'XHCI_AdvanceCommandRing', 'XHCI_GetCommandTrbType',
         'XHCI_HandleCommandCompletion', 'XHCI_QueueCommand', 'XHCI_ElapsedMs', 'XHCI_GetCommandRestartIndex',
         'XHCI_WriteCommandRingControl', 'XHCI_WaitForCommandRingStop', 'XHCI_RestartCommandRingLocked',
         'XHCI_AbortCommand', 'XHCI_ServicePendingEvents', 'XHCI_WaitForCommandCompletion',
         'XHCI_SendCommand']
service = r'''
static void XHCI_ServiceEventRing(PXHCI_EXTENSION e, BOOLEAN ack, BOOLEAN callbacks)
{
    while (event_next != event_count)
    {
        ULONGLONG pointer = events[event_next].pointer;
        XHCI_TRB trb = { (ULONG)pointer, pointer >> 32, events[event_next].code << 24, events[event_next].slot << 24 };
        event_next++;
        XHCI_HandleCommandCompletion(e, &trb);
    }
}
'''
tests = r'''
static void setup(void)
{
    assert(allocations == 0 && references == 0);
    memset(&extension, 0, sizeof(extension));
    memset(&hw, 0, sizeof(hw));
    memset(&ops, 0, sizeof(ops));
    memset(&slot, 0, sizeof(slot));
    memset(ring, 0, sizeof(ring));
    ring[XHCI_COMMAND_RING_TRBS - 1].Control = XHCI_TRB_TYPE_LINK << XHCI_TRB_TYPE_SHIFT | XHCI_TRB_TOGGLE_CYCLE;
    now_us = stalled_us = slept_us = event_count = event_next = executed_count = 0;
    resets = 0;
    irql = PASSIVE_LEVEL;
    while_waiting = NULL;
    hw.cycle = 1;
    extension.OperationalRegisters = &ops;
    extension.CommandRing = ring;
    extension.CommandRingPhysical.QuadPart = ring_base;
    extension.CommandRingTrbCount = XHCI_COMMAND_RING_TRBS;
    extension.CommandRingCycleState = 1;
    KeInitializeEvent(&extension.CommandAbortEvent, SynchronizationEvent, TRUE);
    InitializeListHead(&extension.CommandContextList);
}
static ULONG code;
static MPSTATUS send(ULONG type, ULONG ms, ULONG id)
{
    code = 0;
    return XHCI_SendCommand(&extension, type, (ULONGLONG)id << 32 | ms, 0, 1 << 24, XHCI_COMMAND_TIMEOUT_MS, FALSE,
                            NULL, &code);
}
static void check_waits(void)
{
    /* A device may take seconds to accept its address. Nothing busy-waits that long. */
    setup();
    assert(send(XHCI_TRB_TYPE_ADDRESS_DEV, 3000, 1) == MP_STATUS_SUCCESS && slot.Addressed);
    assert(now_us < 3100000 && slept_us > 2800000 && stalled_us <= XHCI_COMMAND_SPIN_MS * 1000);

    /* A quick command never sleeps. */
    setup();
    assert(send(XHCI_TRB_TYPE_CONFIG_EP, 20, 1) == MP_STATUS_SUCCESS && slept_us == 0 && now_us < 21000);

    /* Above PASSIVE_LEVEL the wait keeps its short bounds, never sleeps, and never resets the controller. */
    static const struct { KIRQL irql; ULONG type, ms; } bounds[] = {
        { DISPATCH_LEVEL, XHCI_TRB_TYPE_STOP_EP, 5 }, { DISPATCH_LEVEL, XHCI_TRB_TYPE_CONFIG_EP, 50 },
        { DISPATCH_LEVEL, XHCI_TRB_TYPE_SET_DEQ, 50 }, { HIGH_LEVEL, XHCI_TRB_TYPE_STOP_EP, 100 } };
    for (int i = 0; i < 4; i++)
    {
        setup();
        irql = bounds[i].irql;
        assert(send(bounds[i].type, STUCK, 1) == MP_STATUS_HW_ERROR);
        assert(slept_us == 0 && stalled_us == bounds[i].ms * 1000 && !resets && !extension.FatalError);
    }
}
/* The stuck command is dropped, and neither it nor an older command runs again. */
static void check_ring_restart(void)
{
    for (int before = 0; before < 260; before++)
    {
        setup();
        for (int i = 0; i < before; i++)
        {
            event_count = event_next = executed_count = 0;
            assert(send(XHCI_TRB_TYPE_STOP_EP, 0, 7) == MP_STATUS_SUCCESS);
        }
        event_count = event_next = executed_count = 0;
        hw.hides_events = before & 1;
        send(XHCI_TRB_TYPE_ADDRESS_DEV, STUCK, 1);
        assert(!(ops.CrCrLow & XHCI_CRCR_CRR) && !extension.CommandRingHeld);
        assert(extension.CommandAbortEvent.Signalled && IsListEmpty(&extension.CommandContextList));
        extension.FatalError = FALSE;
        assert(send(XHCI_TRB_TYPE_STOP_EP, 0, 2) == MP_STATUS_SUCCESS);
        assert(executed_count == 2 && executed[0] == 1 && executed[1] == 2);
    }
}
static int sent_during_abort;
static void send_from_dispatch(void)
{
    if (!extension.CommandRingHeld)
    {
        while_waiting = send_from_dispatch;
        return;
    }
    /* A command queued during the abort must not touch the ring before the abort has restarted it. */
    irql = DISPATCH_LEVEL;
    hw.rang = 0;
    assert(send(XHCI_TRB_TYPE_STOP_EP, 0, 3) == MP_STATUS_HW_ERROR && !hw.rang);
    irql = PASSIVE_LEVEL;
    sent_during_abort = 1;
}
static void check_command_during_abort(void)
{
    setup();
    hw.ignores_abort = 1;
    while_waiting = send_from_dispatch;
    assert(send(XHCI_TRB_TYPE_ADDRESS_DEV, STUCK, 1) == MP_STATUS_HW_ERROR);
    assert(sent_during_abort && executed_count == 1 && !extension.CommandRingHeld);
}
static void check_failure_is_contained(void)
{
    static const ULONG types[] = { XHCI_TRB_TYPE_ADDRESS_DEV, XHCI_TRB_TYPE_CONFIG_EP, XHCI_TRB_TYPE_DISABLE_SLOT,
                                   XHCI_TRB_TYPE_EVAL_CTX };

    /* An abort fails the stuck command alone, even if the controller never reports the abort. */
    for (int i = 0; i < 8; i++)
    {
        setup();
        hw.hides_events = i & 1;
        assert(send(types[i / 2], STUCK, 1) == MP_STATUS_ERROR && code == XHCI_COMPLETION_COMMAND_ABORTED);
        assert(!extension.FatalError && !resets && now_us >= 5000000 && now_us < 5500000);
    }

    /* A ring that cannot be stopped still needs the reset. */
    setup();
    hw.ignores_abort = 1;
    assert(send(XHCI_TRB_TYPE_CONFIG_EP, STUCK, 1) == MP_STATUS_HW_ERROR && resets == 1);
    setup();
    ops.UsbSts = XHCI_USBSTS_HCH;
    assert(send(XHCI_TRB_TYPE_CONFIG_EP, STUCK, 1) == MP_STATUS_HW_ERROR && resets == 1);

    /* A command behind one that a DISPATCH_LEVEL caller gave up on runs after the abort. */
    setup();
    irql = DISPATCH_LEVEL;
    assert(send(XHCI_TRB_TYPE_STOP_EP, STUCK, 1) == MP_STATUS_HW_ERROR);
    irql = PASSIVE_LEVEL;
    assert(send(XHCI_TRB_TYPE_CONFIG_EP, 3000, 2) == MP_STATUS_SUCCESS);
    assert(executed_count == 2 && executed[1] == 2 && slot.Configured && !resets);

    /* A command that keeps timing out is given up. */
    setup();
    irql = DISPATCH_LEVEL;
    send(XHCI_TRB_TYPE_STOP_EP, STUCK, 1);
    irql = PASSIVE_LEVEL;
    assert(send(XHCI_TRB_TYPE_CONFIG_EP, STUCK, 2) == MP_STATUS_ERROR && !resets && now_us < 11000000);
}
int main(void)
{
    alarm(20);
    check_waits();
    check_ring_restart();
    check_command_during_abort();
    check_failure_is_contained();
    setup();
    return 0;
}
'''

functions = ''.join(function(name) for name in names)
with tempfile.TemporaryDirectory() as work:
    exe = pathlib.Path(work) / 'test'
    subprocess.run([args.cc, '-std=gnu99', '-w', '-Werror=implicit-function-declaration', '-x', 'c', '-', '-o', str(exe)],
                   input=constants + abort_result + stubs + functions + service + tests, text=True, check=True)
    subprocess.run([str(exe)], check=True)
