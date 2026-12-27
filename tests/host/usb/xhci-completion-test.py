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
typedef struct { BOOLEAN FatalError, StoppingOrRemoved; LONG TransferPollCounter, DeferredDrainActive;
    KSPIN_LOCK DeferredTransferLock; LIST_ENTRY DeferredTransferList; } XHCI_EXTENSION, *PXHCI_EXTENSION;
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
static void KeAcquireSpinLock(KSPIN_LOCK *lock, KIRQL *irql)
{
    assert(!*lock);
    *lock = 1;
    found_empty = IsListEmpty(&extension.DeferredTransferList);
}
static void KeReleaseSpinLock(KSPIN_LOCK *lock, KIRQL irql)
{
    assert(*lock);
    *lock = 0;
    if (found_empty) run_other_cpu();
}
static void XHCI_ScheduleTransferPoll(PXHCI_EXTENSION e) { }
static void XHCI_CompleteDeferredTransfer(PXHCI_EXTENSION e, PXHCI_TRANSFER transfer, USBD_STATUS status)
{
    completed[completions++] = transfer->Id;
}
'''
functions = [function(name) for name in (
    'XHCI_CompletionHaltsControlEndpoint', 'XHCI_DisarmTransferPoll',
    'XHCI_QueueDeferredTransferCompletion', 'XHCI_DrainDeferredTransferCompletions')]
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
int main(void)
{
    alarm(10);
    check_halting_errors();
    check_drain_handoff();
    check_poll_counter();
    return 0;
}
'''

with tempfile.TemporaryDirectory() as work:
    exe = pathlib.Path(work) / 'test'
    subprocess.run([args.cc, '-std=gnu99', '-w', '-x', 'c', '-', '-o', str(exe)],
                   input=codes + stubs + ''.join(functions) + tests, text=True, check=True)
    subprocess.run([str(exe)], check=True)
