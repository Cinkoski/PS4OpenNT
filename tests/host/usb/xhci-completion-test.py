#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# PURPOSE: Exercise xHCI transfer completion handling with simulated events.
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
    match = re.search(r'(?m)^static\s+\w+(?:\s+NTAPI)?\s+' + name + r'\([^;{]*?\)\n\{.*?^\}\n', source, re.S)
    assert match, name
    return match[0]


handler = function('XHCI_HandleTransferEvent')
# The EP0 recovery block must be guarded by the tested predicate.
assert re.search(r'XHCI_CompletionHaltsControlEndpoint\(CompletionCode\) &&\s+Endpoint->DefaultControl', handler)

# USBPORT callbacks run from the deferred list, not while an event is handled.
assert 'XhciRegPacket' not in handler and handler.count('XHCI_QueueDeferredTransferCompletion(') == 2

codes = '\n'.join(re.findall(r'(?m)^#define XHCI_COMPLETION_\w+ .*$', (base / 'hardware.h').read_text()))
stubs = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#define _In_
#define _In_opt_
#define _Inout_
#define NTAPI
#define VOID void
#define TRUE 1
#define FALSE 0
typedef int BOOLEAN;
typedef uint32_t ULONG;
typedef int32_t LONG;
typedef int KIRQL, KSPIN_LOCK, USBD_STATUS;
typedef struct LIST_ENTRY { struct LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef struct { LIST_ENTRY ListEntry; USBD_STATUS UsbdStatus; ULONG Flags; int Id; }
    XHCI_TRANSFER, *PXHCI_TRANSFER;
typedef unsigned long long ULONGLONG;
typedef struct { ULONG Parameter1, Parameter2, Status, Control; } XHCI_TRB, *PXHCI_TRB;
typedef struct { ULONG ErdpLow, ErdpHigh; } INTERRUPTER, *PXHCI_INTERRUPTER_REGISTER_SET;
typedef struct { INTERRUPTER Interrupter[1]; } RUNTIME;
typedef struct { KSPIN_LOCK Lock; int Ep0StallResetHeld, DefaultControl; PXHCI_TRANSFER StalledEp0Transfer; }
    *PXHCI_ENDPOINT;
typedef struct { ULONG Count; PXHCI_ENDPOINT Endpoints[8]; PXHCI_TRANSFER Transfers[8]; } XHCI_EP0_RESET_LIST;
typedef struct { BOOLEAN FatalError, StoppingOrRemoved; LONG TransferPollCounter, DeferredDrainActive;
    KSPIN_LOCK DeferredTransferLock, EventRingLock; LIST_ENTRY DeferredTransferList;
    RUNTIME *RuntimeRegisters; PXHCI_TRB EventRing; ULONG EventRingTrbCount, EventRingDequeueIndex;
    ULONG EventRingCycleState, EventRingOwner, Quirks, ErstEntryCount, EventTicketCpuCount;
    ULONGLONG EventRingDequeuePointer; struct { ULONGLONG QuadPart; } EventRingPhysical;
    LONG EventRingCallbacksMissed, EventClaimTicket, *EventTicketOnCpu; BOOLEAN RhIrqEnabled, RhPendingInvalidate;
    int DeferredDrainDpc; } XHCI_EXTENSION, *PXHCI_EXTENSION;
#define DPRINT1(...) ((void)0)
#define XHCI_DBG(...) ((void)0)
#define ASSERT assert
#define PASSIVE_LEVEL 0
#define DISPATCH_LEVEL 2
#define HIGH_LEVEL 15
#define XHCI_TRB_CYCLE 1
#define XHCI_ERDP_BUSY 8
#define XHCI_EVENT_RING_SEGMENT_TRBS 256
#define XHCI_EVENT_RING_UPDATE_TRBS 2
#define XHCI_QUIRK_NO_INTERRUPT 1
#define XHCI_EP0_STALL_HELD_SUBMIT_REFUSED 2
#define USBPORT_INVALIDATE_CONTROLLER_SOFT_INTERRUPT 0
#define UNREFERENCED_PARAMETER(p) ((void)(p))
/* The driver's timing counters are left out. */
#define UsbPerfNow() ((ULONGLONG)1)
#define UsbPerfEnd(id, start) usb_perf_end(start)
static ULONGLONG usb_perf_end(ULONGLONG start) { return start; }
#define UsbPerfAdd(id, value) ((void)0)
enum { XHCI_TRB_TYPE_TRANSFER_EVENT = 32, XHCI_TRB_TYPE_COMMAND_COMPLETION, XHCI_TRB_TYPE_PORT_STATUS_CHANGE };
typedef void *PVOID, *PKDPC;
#define XHCI_TRANSFER_FLAG_NEEDS_POLL_BIT 2
#define CONTAINING_RECORD(p, type, field) ((type *)((char *)(p) - __builtin_offsetof(type, field)))
#define InitializeListHead(h) ((h)->Flink = (h)->Blink = (h))
#define IsListEmpty(h) ((h)->Flink == (h))
static void InsertTailList(PLIST_ENTRY h, PLIST_ENTRY e)
{
    e->Flink = h; e->Blink = h->Blink; h->Blink->Flink = e; h->Blink = e;
}
static void RemoveEntryList(PLIST_ENTRY e) { e->Flink->Blink = e->Blink; e->Blink->Flink = e->Flink; }
static PLIST_ENTRY RemoveHeadList(PLIST_ENTRY h) { PLIST_ENTRY e = h->Flink; RemoveEntryList(e); return e; }

/* The harness has one thread. Another CPU is simulated by running its code from
 * a hook at the points where the driver's state is visible to other CPUs. */
static void (*other_cpu)(void);
static XHCI_EXTENSION extension;
static XHCI_TRANSFER transfers[8];
static int completed[32], completions;
static void run_other_cpu(void)
{
    void (*hook)(void) = other_cpu;
    other_cpu = 0;
    if (hook) hook();
}
static LONG InterlockedCompareExchange(volatile LONG *p, LONG value, LONG expected)
{
    LONG old = *p;
    if (old == expected) *p = value;
    if (p == &extension.TransferPollCounter) run_other_cpu();
    return old;
}
static LONG InterlockedExchange(volatile LONG *p, LONG value) { LONG old = *p; *p = value; return old; }
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static LONG InterlockedDecrement(volatile LONG *p)
{
    LONG value = --*p;
    run_other_cpu();
    return value;
}
static int InterlockedBitTestAndReset(volatile LONG *p, int bit)
{
    int old = *p >> bit & 1;
    *p &= ~(1 << bit);
    return old;
}
static int found_empty;
static int irql_now;
static void KeAcquireSpinLock(KSPIN_LOCK *lock, KIRQL *irql)
{
    *irql = irql_now;
    assert(!*lock);
    *lock = 1;
    if (lock == &extension.DeferredTransferLock)
        found_empty = IsListEmpty(&extension.DeferredTransferList);
}
static void KeReleaseSpinLock(KSPIN_LOCK *lock, KIRQL irql)
{
    assert(*lock);
    *lock = 0;
    if (lock == &extension.DeferredTransferLock && found_empty) run_other_cpu();
}

/* Event ring */
static int cpu, dpcs, acknowledged, root_hub_notified, ep0_resets;
static XHCI_TRB ring[8];
static RUNTIME runtime;
static LONG tickets[2];
static void (*while_handling)(int id);
static void notify_root_hub(void *e) { root_hub_notified++; }
static struct { void (*UsbPortInvalidateRootHub)(void *);
    void (*UsbPortInvalidateEndpoint)(void *, void *); void (*UsbPortInvalidateController)(void *, int); }
    XhciRegPacket = { notify_root_hub };
#define KeGetCurrentProcessorNumberEx(p) cpu
#define KeGetCurrentIrql() irql_now
#define KeMemoryBarrier() ((void)0)
#define KeReleaseSpinLockFromDpcLevel(l) (*(l) = 0)
#define KeAcquireSpinLockAtDpcLevel(l) (assert(!*(l)), *(l) = 1)
#define KeInsertQueueDpc(...) (dpcs++)
#define XHCI_GetTrbType(trb) ((trb)->Control >> 10)
#define XHCI_WRITE_REGISTER_ULONG(p, v) (*(p) = (v))
#define XHCI_AcknowledgeInterrupter(e) (acknowledged++)
#define XHCI_TraceCommandRingState(...) ((void)0)
#define XHCI_HandlePortStatusChangeEvent(...) ((void)0)
#define XHCI_HasActiveTransfersLocked(e) 0
#define XHCI_PerformEndpointResetSequence(...) (ep0_resets++)
#define XHCI_DereferenceEndpointWork(e) ((void)0)
#define XHCI_HandleCommandCompletion(e, trb) handle(trb)
#define XHCI_HandleTransferEvent(e, trb, ...) handle(trb)
static void handle(PXHCI_TRB trb);
static void XHCI_ScheduleTransferPoll(PXHCI_EXTENSION e) { }
static void XHCI_CompleteDeferredTransfer(PXHCI_EXTENSION e, PXHCI_TRANSFER transfer, USBD_STATUS status)
{
    completed[completions++] = transfer->Id;
}
'''
functions = [function(name) for name in (
    'XHCI_CompletionHaltsControlEndpoint', 'XHCI_DisarmTransferPoll',
    'XHCI_QueueDeferredTransferCompletion', 'XHCI_DrainDeferredTransferCompletions',
    'XHCI_WriteEventRingDequeue', 'XHCI_ServiceEventRing', 'XHCI_DeferredDrainDpc')]
tests = r'''
static void check_halting_errors(void)
{
    /* STALL, USB transaction, babble and split transaction errors. */
    for (ULONG code = 0; code < 64; code++)
        assert(XHCI_CompletionHaltsControlEndpoint(code) ==
               (code == 6 || code == 4 || code == 3 || code == 36));
}
static void setup(void)
{
    memset(&extension, 0, sizeof(extension));
    InitializeListHead(&extension.DeferredTransferList);
    for (int i = 0; i < 8; i++) transfers[i] = (XHCI_TRANSFER){ .Id = i };
    completions = 0;
    other_cpu = 0;
    memset(ring, 0, sizeof(ring));
    memset(tickets, 0, sizeof(tickets));
    cpu = dpcs = acknowledged = root_hub_notified = 0;
    irql_now = DISPATCH_LEVEL;
    while_handling = 0;
    extension.RuntimeRegisters = &runtime;
    extension.EventRing = ring;
    extension.EventRingTrbCount = 8;
    extension.EventRingCycleState = 1;
    extension.ErstEntryCount = 1;
    extension.EventTicketOnCpu = tickets;
    extension.EventTicketCpuCount = 2;
    extension.RhIrqEnabled = TRUE;
}
static void queue_and_drain(void)
{
    XHCI_QueueDeferredTransferCompletion(&extension, &transfers[2]);
    XHCI_DrainDeferredTransferCompletions(&extension);
}
static void check_drain_handoff(void)
{
    /* Another CPU queues a completion right after the drain saw an empty list. */
    setup();
    XHCI_QueueDeferredTransferCompletion(&extension, &transfers[1]);
    XHCI_QueueDeferredTransferCompletion(&extension, &transfers[3]);
    other_cpu = queue_and_drain;
    XHCI_DrainDeferredTransferCompletions(&extension);
    assert(completions == 3 && completed[0] == 1 && completed[1] == 3 && completed[2] == 2);
    assert(!extension.DeferredDrainActive && IsListEmpty(&extension.DeferredTransferList));
}
static void arm_another(void)
{
    InterlockedIncrement(&extension.TransferPollCounter);
}
static void check_poll_counter(void)
{
    /* Another CPU arms a transfer while the last one is disarmed. */
    setup();
    extension.TransferPollCounter = 1;
    transfers[0].Flags = 1 << XHCI_TRANSFER_FLAG_NEEDS_POLL_BIT;
    other_cpu = arm_another;
    XHCI_DisarmTransferPoll(&extension, &transfers[0]);
    assert(extension.TransferPollCounter == 1);

    /* A second disarm of the same transfer does nothing. */
    XHCI_DisarmTransferPoll(&extension, &transfers[0]);
    assert(extension.TransferPollCounter == 1);

    /* StopController may have cleared the counter already. */
    setup();
    transfers[0].Flags = 1 << XHCI_TRANSFER_FLAG_NEEDS_POLL_BIT;
    XHCI_DisarmTransferPoll(&extension, &transfers[0]);
    assert(extension.TransferPollCounter == 0);
}
static void post(int index, int type, int id)
{
    ring[index].Parameter1 = id;
    ring[index].Control = type << 10 | XHCI_TRB_CYCLE;
}
static void handle(PXHCI_TRB trb)
{
    int id = trb->Parameter1;
    void (*hook)(int) = while_handling;
    while_handling = 0;
    if (hook) hook(id);
    if (XHCI_GetTrbType(trb) == XHCI_TRB_TYPE_TRANSFER_EVENT)
        XHCI_QueueDeferredTransferCompletion(&extension, &transfers[id]);
}
/* Run the interrupt DPC on CPU 1 while CPU 0 is inside an event handler. */
static void interrupt_on_cpu1(int id)
{
    cpu = 1;
    XHCI_ServiceEventRing(&extension, TRUE, TRUE);
    cpu = 0;
}
static int command_done;
static void poll_command_on_same_cpu(int id)
{
    XHCI_ServiceEventRing(&extension, FALSE, FALSE);
    command_done = extension.EventRingDequeueIndex == 3;
}
static void check_order(void)
{
    assert(completions == 3);
    for (int i = 0; i < 3; i++) assert(completed[i] == i + 1);
}
static ULONG erdp_during_drain;
static void watch_third_event(int id)
{
    if (id < 3) while_handling = watch_third_event;
    erdp_during_drain = runtime.Interrupter[0].ErdpLow;
}
static void check_event_ring_owner(void)
{
    /* CPU 1 must not finish events 2 and 3 while CPU 0 still handles event 1. */
    setup();
    for (int i = 0; i < 3; i++) post(i, XHCI_TRB_TYPE_TRANSFER_EVENT, i + 1);
    while_handling = interrupt_on_cpu1;
    XHCI_ServiceEventRing(&extension, TRUE, TRUE);
    check_order();
    assert(acknowledged == 2 && dpcs == 0 && !extension.EventRingOwner);
    assert(runtime.Interrupter[0].ErdpLow == (3 * sizeof(XHCI_TRB) | XHCI_ERDP_BUSY));

    /* The owner publishes ERDP during a drain, and keeps EHB set until the end. */
    setup();
    for (int i = 0; i < 3; i++) post(i, XHCI_TRB_TYPE_TRANSFER_EVENT, i + 1);
    while_handling = watch_third_event;
    XHCI_ServiceEventRing(&extension, TRUE, TRUE);
    check_order();
    assert(erdp_during_drain == 2 * sizeof(XHCI_TRB));
    assert(runtime.Interrupter[0].ErdpLow == (3 * sizeof(XHCI_TRB) | XHCI_ERDP_BUSY));

    /* A CPU that polls with callbacks masked replays the DPC it turned away. */
    setup();
    for (int i = 0; i < 3; i++) post(i, XHCI_TRB_TYPE_TRANSFER_EVENT, i + 1);
    post(3, XHCI_TRB_TYPE_PORT_STATUS_CHANGE, 0);
    while_handling = interrupt_on_cpu1;
    XHCI_ServiceEventRing(&extension, FALSE, FALSE);
    assert(extension.EventRingDequeueIndex == 4 && dpcs == 1 && root_hub_notified == 0);
    XHCI_DeferredDrainDpc(0, &extension, 0, 0);
    check_order();
    assert(root_hub_notified == 1 && !extension.EventRingCallbacksMissed && dpcs == 1);

    /* An event handler may send a command and poll for it on the same CPU. */
    setup();
    post(0, XHCI_TRB_TYPE_TRANSFER_EVENT, 1);
    post(1, XHCI_TRB_TYPE_TRANSFER_EVENT, 2);
    post(2, XHCI_TRB_TYPE_COMMAND_COMPLETION, 0);
    while_handling = poll_command_on_same_cpu;
    XHCI_ServiceEventRing(&extension, TRUE, TRUE);
    assert(command_done && completions == 2 && !extension.EventRingOwner);

    /* The crash owner takes the ring over from a stopped CPU. */
    setup();
    extension.EventRingOwner = 2;
    post(0, XHCI_TRB_TYPE_TRANSFER_EVENT, 1);
    irql_now = HIGH_LEVEL;
    XHCI_ServiceEventRing(&extension, FALSE, FALSE);
    assert(extension.EventRingDequeueIndex == 1);
}
int main(void)
{
    alarm(10);
    check_halting_errors();
    check_drain_handoff();
    check_poll_counter();
    check_event_ring_owner();
    return 0;
}
'''

with tempfile.TemporaryDirectory() as work:
    exe = pathlib.Path(work) / 'test'
    subprocess.run([args.cc, '-std=gnu99', '-w', '-x', 'c', '-', '-o', str(exe)],
                   input=codes + stubs + ''.join(functions) + tests, text=True, check=True)
    subprocess.run([str(exe)], check=True)
