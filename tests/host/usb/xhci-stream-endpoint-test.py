#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Check how an xHCI endpoint enters, leaves and resets its streams
# COPYRIGHT:   Copyright 2026 LiberNT contributors
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
source = (args.root / "drivers/usb/usbxhci/usbxhci.c").read_text()


def extract(name):
    match = re.search(r"(?ms)^static\s+(?:VOID|MPSTATUS|USHORT|ULONG)(?:\s+NTAPI)?\n" + name +
                      r"\([^;{]*?\)\n\{.*?^\}\n", source)
    if not match:
        raise RuntimeError(f"{name} not found")
    return match.group(0)


fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define VOID void
#define NTAPI
#define _In_
#define _Inout_
#define _In_opt_
#define TRUE 1
#define FALSE 0
#define ASSERT assert
#define DPRINT1(...) ((void)0)
#define PASSIVE_LEVEL 0
#define XHCI_EPCTX_STATE_MASK 7
#define XHCI_EPCTX_STATE_DISABLED 0
#define XHCI_EPCTX_STATE_RUNNING 1
#define XHCI_EPCTX_STATE_HALTED 2
#define XHCI_EPCTX_STATE_STOPPED 3
#define XHCI_EPCTX_STATE_ERROR 4
#define MP_STATUS_SUCCESS 0
#define MP_STATUS_FAILURE 1
#define MP_STATUS_NO_RESOURCES 2
#define MP_STATUS_ERROR 5
#define MP_STATUS_NOT_SUPPORTED 6
#define USBPORT_TRANSFER_TYPE_BULK 2
#define UsbHighSpeed 2
#define UsbSuperSpeed 3
#define USBD_STATUS_CANCELED (-1)
#define InterlockedExchange(p, v) __sync_lock_test_and_set(p, v)
#define KeAcquireSpinLock(l, o) ((void)(l), *(o) = 0)
#define KeReleaseSpinLock(l, o) ((void)(l), (void)(o))
#define CONTAINING_RECORD(p, t, f) ((t *)((char *)(p) - offsetof(t, f)))
typedef unsigned char BOOLEAN, UCHAR, KIRQL;
typedef unsigned short USHORT;
typedef int LONG, MPSTATUS;
typedef uint32_t ULONG;
typedef void *PVOID;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
static void InitializeListHead(PLIST_ENTRY h) { h->Flink = h->Blink = h; }
static BOOLEAN IsListEmpty(PLIST_ENTRY h) { return h->Flink == h; }
static PLIST_ENTRY RemoveHeadList(PLIST_ENTRY h)
{ PLIST_ENTRY e = h->Flink; h->Flink = e->Flink; e->Flink->Blink = h; return e; }
static void InsertTailList(PLIST_ENTRY h, PLIST_ENTRY e)
{ e->Flink = h; e->Blink = h->Blink; h->Blink->Flink = e; h->Blink = e; }
typedef struct { ULONG EpInfo; } XHCI_ENDPOINT_CONTEXT, *PXHCI_ENDPOINT_CONTEXT;
typedef struct { BOOLEAN FatalError, StoppingOrRemoved; } XHCI_EXTENSION, *PXHCI_EXTENSION;
typedef struct { int InUse, DisablePending, SlotId; struct { PVOID VirtualAddress; } DeviceContext;
    ULONG Ep0RingEnqueueIndex, Ep0RingDequeueIndex, Ep0RingCycleState; } XHCI_DEVICE_SLOT, *PXHCI_DEVICE_SLOT;
typedef struct { ULONG EnqueueIndex, DequeueIndex, CycleState; } XHCI_RING, *PXHCI_RING;
typedef struct { ULONG TransferType, DeviceSpeed, Reserved6; }
    USBPORT_ENDPOINT_PROPERTIES, *PUSBPORT_ENDPOINT_PROPERTIES;
struct _XHCI_TRANSFER;
typedef struct { PXHCI_DEVICE_SLOT Slot; UCHAR EndpointId, SlotId; USBPORT_ENDPOINT_PROPERTIES EndpointProperties;
    BOOLEAN StreamsEnabled, UsesStaticRing; USHORT MaxStreamId, ReservedStreamId; ULONG StreamRingCount;
    volatile LONG ResetDataToggle; XHCI_RING TransferRing; int Lock; LIST_ENTRY ActiveTransferList;
    struct _XHCI_TRANSFER *ActiveTransfer; } XHCI_ENDPOINT, *PXHCI_ENDPOINT;
typedef struct _XHCI_TRANSFER { PXHCI_ENDPOINT Endpoint; LIST_ENTRY EndpointListEntry;
    ULONG BytesTransferred; int UsbdStatus; } XHCI_TRANSFER, *PXHCI_TRANSFER;

/* The controller owns a set of rings until a Configure Endpoint replaces it. */
static XHCI_ENDPOINT_CONTEXT context;
static BOOLEAN hw_streams, allocated, fail_streams, fail_plain, fail_stop;
static int configures, doorbells, resets, completions, dequeues;
static KIRQL irql;
static KIRQL KeGetCurrentIrql(void) { return irql; }
static PXHCI_ENDPOINT_CONTEXT XHCI_GetDeviceEndpointContextVa(PXHCI_EXTENSION e, PVOID base, ULONG index)
{ (void)e; (void)index; return base; }
static MPSTATUS XHCI_StopEndpoint(PXHCI_EXTENSION e, PXHCI_DEVICE_SLOT s, UCHAR id)
{ (void)e; (void)s; (void)id; assert(context.EpInfo == XHCI_EPCTX_STATE_RUNNING);
  if (fail_stop) return MP_STATUS_ERROR;
  context.EpInfo = XHCI_EPCTX_STATE_STOPPED; return MP_STATUS_SUCCESS; }
static MPSTATUS XHCI_ResetEndpoint(PXHCI_EXTENSION e, PXHCI_DEVICE_SLOT s, UCHAR id)
{ (void)e; (void)s; (void)id; assert(context.EpInfo == XHCI_EPCTX_STATE_HALTED);
  context.EpInfo = XHCI_EPCTX_STATE_STOPPED; return MP_STATUS_SUCCESS; }
static MPSTATUS XHCI_StartEndpoint(PXHCI_EXTENSION e, PXHCI_DEVICE_SLOT s, UCHAR id)
{ (void)e; (void)s; (void)id; return MP_STATUS_SUCCESS; }
static void XHCI_ResetEndpointRing(PXHCI_ENDPOINT e)
{ (void)e; assert(context.EpInfo != XHCI_EPCTX_STATE_RUNNING); resets++; }
static void XHCI_ResetDisabledEndpointRings(PXHCI_EXTENSION e, PXHCI_ENDPOINT ep) { (void)e; (void)ep; }
static MPSTATUS XHCI_SetEndpointDequeue(PXHCI_EXTENSION e, PXHCI_DEVICE_SLOT s, UCHAR id, PXHCI_RING r)
{ (void)e; (void)s; (void)id; (void)r; assert(!hw_streams); dequeues++; return MP_STATUS_SUCCESS; }
static MPSTATUS XHCI_ConfigureSlotEndpoint(PXHCI_EXTENSION e, PXHCI_DEVICE_SLOT s, PXHCI_ENDPOINT ep,
                                           UCHAR id, BOOLEAN drop)
{
    (void)e; (void)s; (void)id;
    configures++;
    assert(!hw_streams || allocated);
    assert(!ep->StreamsEnabled || allocated);
    if (ep->StreamsEnabled ? fail_streams : fail_plain)
        return MP_STATUS_ERROR;
    /* An enabled endpoint is only replaced by Drop and Add together. */
    assert(drop == (context.EpInfo != XHCI_EPCTX_STATE_DISABLED));
    hw_streams = ep->StreamsEnabled;
    context.EpInfo = XHCI_EPCTX_STATE_RUNNING;
    return MP_STATUS_SUCCESS;
}
static ULONG XHCI_GetMaxStreamId(PXHCI_EXTENSION e) { (void)e; return 32; }
static MPSTATUS XHCI_AllocateStreamResources(PXHCI_EXTENSION e, PXHCI_ENDPOINT ep, USHORT count)
{ (void)e; assert(!allocated); allocated = TRUE; ep->StreamsEnabled = TRUE;
  ep->MaxStreamId = ep->ReservedStreamId = count; return MP_STATUS_SUCCESS; }
static void XHCI_FreeStreamResources(PXHCI_ENDPOINT ep)
{ assert(allocated && !hw_streams); allocated = FALSE; ep->StreamsEnabled = FALSE; ep->MaxStreamId = 0; }
static BOOLEAN XHCI_EndpointActiveListReady(PXHCI_ENDPOINT e) { return e->ActiveTransferList.Flink != NULL; }
#define XHCI_HasActiveTransfersLocked(e) (!IsListEmpty(&(e)->ActiveTransferList))
static void XHCI_DisarmTransferPoll(PXHCI_EXTENSION e, PXHCI_TRANSFER t) { (void)e; (void)t; }
static void XHCI_FreeIsoTransferContext(PXHCI_TRANSFER t) { (void)t; }
static void XHCI_ReleaseBounceBuffer(PXHCI_TRANSFER t) { (void)t; }
static void XHCI_QueueDeferredTransferCompletion(PXHCI_EXTENSION e, PXHCI_TRANSFER t)
{ (void)e; assert(t->UsbdStatus == USBD_STATUS_CANCELED); completions++; }
static void XHCI_RingEndpointDoorbell(PXHCI_EXTENSION e, ULONG slot, ULONG ep, ULONG stream)
{ (void)e; (void)slot; (void)ep; (void)stream; assert(!hw_streams); doorbells++; }
"""

tests = r"""
static XHCI_EXTENSION extension;
static XHCI_DEVICE_SLOT slot = { .InUse = 1, .SlotId = 1, .DeviceContext = { &context } };
static XHCI_ENDPOINT endpoint = { .Slot = &slot, .EndpointId = 4, .SlotId = 1 };

static MPSTATUS reopen(ULONG streams, ULONG speed)
{
    USBPORT_ENDPOINT_PROPERTIES properties = { USBPORT_TRANSFER_TYPE_BULK, speed, streams };
    return XHCI_ReopenEndpoint(&extension, &properties, &endpoint);
}

int main(void)
{
    XHCI_TRANSFER transfers[2] = { { .Endpoint = &endpoint }, { .Endpoint = &endpoint } };

    InitializeListHead(&endpoint.ActiveTransferList);
    context.EpInfo = XHCI_EPCTX_STATE_RUNNING;

    /* Unsupported requests leave the endpoint alone. */
    assert(reopen(32, UsbHighSpeed) == MP_STATUS_NOT_SUPPORTED);
    assert(reopen(64, UsbSuperSpeed) == MP_STATUS_NOT_SUPPORTED);
    assert(reopen(12, UsbSuperSpeed) == MP_STATUS_NOT_SUPPORTED);
    irql = 2;
    assert(reopen(16, UsbSuperSpeed) == MP_STATUS_FAILURE);
    irql = 0;
    assert(configures == 0 && !allocated);

    /* Streams open and close; the fixture checks when the memory is freed. */
    assert(reopen(32, UsbSuperSpeed) == MP_STATUS_SUCCESS);
    assert(hw_streams && endpoint.StreamsEnabled && endpoint.MaxStreamId == 32);
    assert(reopen(16, UsbSuperSpeed) == MP_STATUS_NOT_SUPPORTED && hw_streams);
    assert(reopen(0, UsbSuperSpeed) == MP_STATUS_SUCCESS);
    assert(!hw_streams && !allocated && !endpoint.StreamsEnabled && !endpoint.ReservedStreamId);

    /* A controller that refuses streams keeps a usable plain endpoint. */
    fail_streams = TRUE;
    assert(reopen(32, UsbSuperSpeed) == MP_STATUS_ERROR);
    assert(!hw_streams && !allocated && !endpoint.StreamsEnabled);
    assert(context.EpInfo == XHCI_EPCTX_STATE_RUNNING);
    fail_streams = FALSE;

    /* Memory that the controller still uses must survive a failed close. */
    assert(reopen(32, UsbSuperSpeed) == MP_STATUS_SUCCESS);
    fail_plain = TRUE;
    assert(reopen(0, UsbSuperSpeed) == MP_STATUS_ERROR);
    assert(allocated && endpoint.StreamsEnabled && endpoint.MaxStreamId == 32);
    context.EpInfo = XHCI_EPCTX_STATE_RUNNING;
    fail_stop = TRUE;
    assert(reopen(0, UsbSuperSpeed) == MP_STATUS_FAILURE && allocated && endpoint.StreamsEnabled);
    fail_plain = fail_stop = FALSE;

    /* A device reset disabled the endpoint: it comes back with its streams. */
    context.EpInfo = XHCI_EPCTX_STATE_DISABLED;
    irql = 2;
    assert(reopen(32, UsbSuperSpeed) == MP_STATUS_SUCCESS && hw_streams);

    /* The reset sequence restarts every stream without touching stream 0. */
    for (int toggle = 0; toggle < 2; toggle++)
    {
        for (ULONG state = XHCI_EPCTX_STATE_RUNNING; state <= XHCI_EPCTX_STATE_ERROR; state++)
        {
            InsertTailList(&endpoint.ActiveTransferList, &transfers[0].EndpointListEntry);
            InsertTailList(&endpoint.ActiveTransferList, &transfers[1].EndpointListEntry);
            context.EpInfo = state;
            endpoint.ResetDataToggle = toggle;
            configures = completions = doorbells = 0;
            XHCI_PerformEndpointResetSequence(&extension, &endpoint, TRUE);
            assert(configures == 1 && completions == 2 && doorbells == 0 && dequeues == 0);
            assert(!endpoint.ResetDataToggle && context.EpInfo == XHCI_EPCTX_STATE_RUNNING);
        }
    }

    /* A plain endpoint still gets its dequeue pointer and its doorbell. */
    irql = 0;
    assert(reopen(0, UsbSuperSpeed) == MP_STATUS_SUCCESS);
    configures = 0;
    XHCI_PerformEndpointResetSequence(&extension, &endpoint, TRUE);
    assert(configures == 0 && dequeues == 1 && doorbells == 1);
    return 0;
}
"""

program = fixture + "".join(map(extract, (
    "XHCI_PerformEndpointResetSequence", "XHCI_SwitchEndpointRings",
    "XHCI_DisableEndpointStreams", "XHCI_ReopenEndpoint"))) + tests

with tempfile.TemporaryDirectory(prefix="xhci-streams-") as directory:
    path = Path(directory)
    (path / "test.c").write_text(program)
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", "-g",
                    "-fsanitize=undefined", "-fsanitize-undefined-trap-on-error", str(path / "test.c"), "-o", str(path / "test")],
                   check=True)
    subprocess.run([str(path / "test")], check=True)
print("xHCI stream endpoint tests passed")
