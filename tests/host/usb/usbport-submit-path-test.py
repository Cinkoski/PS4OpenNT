#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Check how USBPORT hands queued transfers to the miniport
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
port = args.root / "drivers/usb/usbport"
header = (port / "usbport.h").read_text()


def extract(file, name):
    match = re.search(r"(?ms)^(?:VOID|BOOLEAN|ULONG)\nNTAPI\n" + name + r"\([^;{]*?\)\n\{.*?^\}\n",
                      (port / file).read_text(encoding="utf-8"))
    if not match:
        raise RuntimeError(f"{name} not found")
    return match.group(0)


stubs = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define IN
#define NTAPI
#define VOID void
#define TRUE 1
#define FALSE 0
#define ASSERT assert
#define DPRINT_CORE(...) ((void)0)
#define DPRINT(...) ((void)0)
#define DPRINT1(...) ((void)0)
#define DISPATCH_LEVEL 2
#define USBD_STATUS_CANCELED 0x10000
#define USB_MINIPORT_FLAGS_USB3 0x1000
#define INVALIDATE_ENDPOINT_WORKER_THREAD 1
#define CONTAINING_RECORD(p, t, f) ((t *)((char *)(p) - offsetof(t, f)))
#define InterlockedOr(p, v) __sync_fetch_and_or(p, v)
#define InterlockedIncrement(p) __sync_add_and_fetch(p, 1)
#define InterlockedDecrement(p) __sync_sub_and_fetch(p, 1)
#define InterlockedCompareExchange(p, v, c) __sync_val_compare_and_swap(p, c, v)
enum { USBPORT_TRANSFER_TYPE_ISOCHRONOUS, USBPORT_TRANSFER_TYPE_CONTROL, USBPORT_TRANSFER_TYPE_BULK,
       USBPORT_TRANSFER_TYPE_INTERRUPT };
enum { USBPORT_ENDPOINT_UNKNOWN, USBPORT_ENDPOINT_PAUSED = 2, USBPORT_ENDPOINT_ACTIVE, USBPORT_ENDPOINT_REMOVE,
       USBPORT_ENDPOINT_CLOSED };
#define USBPORT_ENDPOINT_RUN 0
#define USBPORT_ENDPOINT_TT_BUFFER_DIRTY 0x80000000
enum { MP_STATUS_SUCCESS, MP_STATUS_NO_RESOURCES = 2, MP_STATUS_BUSY = 9 };
typedef unsigned char BOOLEAN, KIRQL;
typedef int LONG, *PLONG, MPSTATUS, USBD_STATUS, NTSTATUS;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef void *PVOID;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
static void InitializeListHead(PLIST_ENTRY h) { h->Flink = h->Blink = h; }
static BOOLEAN IsListEmpty(PLIST_ENTRY h) { return h->Flink == h; }
static void RemoveEntryList(PLIST_ENTRY e)
{ assert(e->Flink && e->Blink); e->Blink->Flink = e->Flink; e->Flink->Blink = e->Blink; }
static void InsertTailList(PLIST_ENTRY h, PLIST_ENTRY e)
{ e->Flink = h; e->Blink = h->Blink; h->Blink->Flink = e; h->Blink = e; }

typedef int KSPIN_LOCK;
static KIRQL irql;
static KIRQL acquire(KSPIN_LOCK *lock)
{ KIRQL old = irql; assert(!*lock); *lock = 1; irql = DISPATCH_LEVEL; return old; }
static void release(KSPIN_LOCK *lock, KIRQL old) { assert(*lock); *lock = 0; irql = old; }
#define KeAcquireSpinLock(l, old) (*(old) = acquire(l))
#define KeReleaseSpinLock(l, old) release(l, old)
#define KeAcquireSpinLockAtDpcLevel(l) (assert(irql == DISPATCH_LEVEL), (void)acquire(l))
#define KeReleaseSpinLockFromDpcLevel(l) release(l, DISPATCH_LEVEL)
#define KeRaiseIrql(new, old) (*(old) = irql, irql = (new))
#define KeLowerIrql(old) (irql = (old))
#define KeGetCurrentIrql() irql
#define KeQueryInterruptTime() 1

typedef struct _DEVICE_OBJECT { PVOID DeviceExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct { ULONG TransferBufferLength, TransferFlags; } USBPORT_TRANSFER_PARAMETERS;
typedef struct {
    ULONG MiniPortFlags;
    void (*PollEndpoint)(PVOID, PVOID);
    ULONG (*GetEndpointStatus)(PVOID, PVOID);
    void (*SetEndpointStatus)(PVOID, PVOID, ULONG);
    MPSTATUS (*SubmitTransfer)(PVOID, PVOID, USBPORT_TRANSFER_PARAMETERS *, PVOID, PVOID);
    MPSTATUS (*SubmitIsoTransfer)(PVOID, PVOID, USBPORT_TRANSFER_PARAMETERS *, PVOID, PVOID);
} USBPORT_REGISTRATION_PACKET, *PUSBPORT_REGISTRATION_PACKET;
typedef struct { USBPORT_REGISTRATION_PACKET Packet; } USBPORT_MINIPORT_INTERFACE;
typedef struct { ULONG Flags; PVOID MiniPortExt; USBPORT_MINIPORT_INTERFACE *MiniPortInterface; PVOID ActiveIrpTable;
    KSPIN_LOCK FlushPendingTransferSpinLock, FlushTransferSpinLock, MiniportSpinLock, EndpointListSpinLock,
               EndpointClosedSpinLock;
    LIST_ENTRY EndpointClosedList; } USBPORT_DEVICE_EXTENSION, *PUSBPORT_DEVICE_EXTENSION;
typedef struct { PDEVICE_OBJECT FdoDevice; ULONG Flags; KSPIN_LOCK EndpointSpinLock, StateChangeSpinLock;
    ULONG StateLast, StateNext; LONG LockCounter, FlushPendingLock; PVOID TtExtension; BOOLEAN EndpointWorker;
    LIST_ENTRY PendingTransferList, TransferList, CancelList, AbortList, CloseLink;
    struct { ULONG TransferType; } EndpointProperties; } USBPORT_ENDPOINT, *PUSBPORT_ENDPOINT;
typedef struct { int unused; } URB, *PURB;
typedef struct { int Cancel; PVOID CancelRoutine; } IRP, *PIRP;
typedef struct { ULONG Flags; PIRP Irp; PURB Urb; LIST_ENTRY TransferLink; ULONG TimeOut;
    union { ULONGLONG QuadPart; } Time; USBPORT_TRANSFER_PARAMETERS TransferParameters;
    PVOID MiniportTransfer, IsoBlockPtr; int SgList; } USBPORT_TRANSFER, *PUSBPORT_TRANSFER;

#define TRANSFERS 6
static int polls, submits, full_passes, invalidated, pauses, busy;
static USBPORT_TRANSFER transfer[TRANSFERS];
static URB urb[TRANSFERS];
static PUSBPORT_TRANSFER order[2 * TRANSFERS];
static BOOLEAN arrive_during_submit;
static USBPORT_ENDPOINT endpoint;

static void poll_endpoint(PVOID ext, PVOID ep) { (void)ext; (void)ep; polls++; }
static MPSTATUS submit(PVOID ext, PVOID ep, USBPORT_TRANSFER_PARAMETERS *parameters, PVOID handle, PVOID sg)
{
    (void)ext; (void)ep; (void)handle; (void)sg;
    if (busy)
        return MP_STATUS_BUSY;
    order[submits++] = CONTAINING_RECORD(parameters, USBPORT_TRANSFER, TransferParameters);
    if (arrive_during_submit)
    {
        arrive_during_submit = FALSE;
        InsertTailList(&endpoint.PendingTransferList, &transfer[TRANSFERS - 1].TransferLink);
    }
    return MP_STATUS_SUCCESS;
}
static USBPORT_MINIPORT_INTERFACE miniport = { { USB_MINIPORT_FLAGS_USB3, poll_endpoint, NULL, NULL, submit, NULL } };
static USBPORT_DEVICE_EXTENSION ext = { .MiniPortInterface = &miniport };
static DEVICE_OBJECT fdo = { &ext };

#define IoSetCancelRoutine(irp, routine) __sync_lock_test_and_set(&(irp)->CancelRoutine, (PVOID)(routine))
#define USBPORT_RemovePendingTransferIrp(f, irp) (irp)
#define USBPORT_FindUrbInIrpTable(t, u, i) ((void)0)
#define USBPORT_InsertIrpInTable(t, i) ((void)0)
#define USBPORT_CancelActiveTransferIrp ((PVOID)1)
#define USBPORT_CompleteTransferSafe(t, s) assert(0)
#define USBPORT_QueueDoneTransfer(t, s, l) assert(0)
#define USBPORT_FailIsoTransfer(t, s, l) assert(0)
#define USBPORT_MpStatusToUsbdStatus(s) (s)
#define USBPORT_QueueTtClear(e) FALSE
#define USBPORT_RootHubEndpointWorker(e) ((void)0)
#define USBPORT_EndpointHasAsyncState(e, p) TRUE
#define ExInterlockedInsertTailList(h, e, l) InsertTailList(h, e)
#define USBPORT_InvalidateEndpointHandler(f, e, t) (invalidated++)
static void USBPORT_FlushAbortList(PUSBPORT_ENDPOINT item) { assert(!item->EndpointSpinLock); }
static ULONG USBPORT_GetEndpointState(PUSBPORT_ENDPOINT item)
{ return item->StateLast == item->StateNext ? item->StateLast : USBPORT_ENDPOINT_UNKNOWN; }
BOOLEAN NTAPI USBPORT_EndpointWorker(IN PUSBPORT_ENDPOINT Endpoint, IN BOOLEAN LockNotChecked);
BOOLEAN NTAPI USBPORT_SubmitMappedTransfers(IN PUSBPORT_ENDPOINT Endpoint);
ULONG NTAPI USBPORT_DmaEndpointActive(IN PDEVICE_OBJECT FdoDevice, IN PUSBPORT_ENDPOINT Endpoint);
static void USBPORT_DmaEndpointWorker(PUSBPORT_ENDPOINT item)
{
    ULONG state;

    full_passes++;
    acquire(&item->EndpointSpinLock);
    if (USBPORT_GetEndpointState(item) == USBPORT_ENDPOINT_ACTIVE)
    {
        state = USBPORT_DmaEndpointActive(&fdo, item);
        if (state == USBPORT_ENDPOINT_PAUSED)
            pauses++;
    }
    release(&item->EndpointSpinLock, DISPATCH_LEVEL);
}
/* The mapping callback: publish the transfer, then submit. */
static PUSBPORT_TRANSFER mapped;
static BOOLEAN USBPORT_QueueActiveUrbToEndpoint(PUSBPORT_ENDPOINT item, PURB u)
{ (void)item; mapped = &transfer[u - urb]; return TRUE; }
static void USBPORT_FlushMapTransfers(PDEVICE_OBJECT device)
{
    KIRQL old = irql;

    assert(device == &fdo && mapped);
    InsertTailList(&endpoint.TransferList, &mapped->TransferLink);
    mapped = NULL;
    irql = DISPATCH_LEVEL;
    if (USBPORT_SubmitMappedTransfers(&endpoint))
        invalidated++;
    irql = old;
}
"""

tests = r"""
static void reset(ULONG flags, ULONG type)
{
    int ix;

    memset(&endpoint, 0, sizeof(endpoint));
    memset(transfer, 0, sizeof(transfer));
    endpoint.FdoDevice = &fdo;
    endpoint.LockCounter = -1;
    endpoint.EndpointWorker = TRUE;
    endpoint.Flags = ENDPOINT_FLAG_DMA_TYPE;
    endpoint.StateLast = endpoint.StateNext = USBPORT_ENDPOINT_ACTIVE;
    endpoint.EndpointProperties.TransferType = type;
    InitializeListHead(&endpoint.PendingTransferList);
    InitializeListHead(&endpoint.TransferList);
    InitializeListHead(&endpoint.CancelList);
    InitializeListHead(&endpoint.AbortList);
    for (ix = 0; ix < TRANSFERS; ix++)
        transfer[ix].Urb = &urb[ix];
    ext.Flags = flags;
    polls = submits = full_passes = invalidated = pauses = busy = 0;
    arrive_during_submit = FALSE;
    irql = 0;
}
static void check_idle(void)
{
    assert(endpoint.LockCounter == -1 && !endpoint.FlushPendingLock && irql == 0);
    assert(!endpoint.EndpointSpinLock && !ext.MiniportSpinLock);
}
static void pend(int ix) { InsertTailList(&endpoint.PendingTransferList, &transfer[ix].TransferLink); }

int main(void)
{
    const ULONG bulk = USBPORT_TRANSFER_TYPE_BULK, polled = USBPORT_FLAG_HC_POLLING;
    int ix;

    /* A sampled controller gets each transfer once, in order, and nothing else. */
    reset(polled, bulk);
    for (ix = 0; ix < 3; ix++)
        pend(ix);
    USBPORT_FlushPendingTransfers(&endpoint);
    check_idle();
    assert(submits == 3 && !polls && !full_passes && !invalidated);
    for (ix = 0; ix < 3; ix++)
        assert(order[ix] == &transfer[ix] && (transfer[ix].Flags & TRANSFER_FLAG_SUBMITED));

    /* One that arrives while the previous one is submitted is not stranded. */
    reset(polled, bulk);
    arrive_during_submit = TRUE;
    pend(0);
    USBPORT_FlushPendingTransfers(&endpoint);
    check_idle();
    assert(submits == 2 && order[1] == &transfer[TRANSFERS - 1]);

    /* An interrupting controller keeps both passes and their polls. */
    reset(0, bulk);
    pend(0);
    USBPORT_FlushPendingTransfers(&endpoint);
    check_idle();
    assert(submits == 1 && polls == 2 && full_passes == 2);

    /* Without a new transfer the flush still runs the worker, as an abort expects. */
    reset(polled, bulk);
    transfer[0].Flags = TRANSFER_FLAG_SUBMITED | TRANSFER_FLAG_ABORTED;
    InsertTailList(&endpoint.TransferList, &transfer[0].TransferLink);
    USBPORT_FlushPendingTransfers(&endpoint);
    check_idle();
    assert(full_passes == 1 && pauses == 1 && !submits);

    /* An aborted transfer in flight goes first: nothing is submitted behind it. */
    pend(1);
    USBPORT_FlushPendingTransfers(&endpoint);
    check_idle();
    assert(!submits && pauses >= 2);

    /* So does a pause under way. The worker then looks for completions again. */
    reset(polled, bulk);
    endpoint.StateLast = endpoint.StateNext = USBPORT_ENDPOINT_PAUSED;
    pend(0);
    USBPORT_FlushPendingTransfers(&endpoint);
    check_idle();
    assert(!submits && full_passes && polls == full_passes);

    /* A removed device gets no transfer. */
    reset(polled, bulk);
    endpoint.Flags |= ENDPOINT_FLAG_NUKE;
    pend(0);
    USBPORT_FlushPendingTransfers(&endpoint);
    check_idle();
    assert(!submits && full_passes);

    /* A busy miniport keeps the transfer queued behind the one before it. */
    reset(polled, bulk);
    busy = 1;
    pend(0);
    pend(1);
    USBPORT_FlushPendingTransfers(&endpoint);
    check_idle();
    assert(!submits && !(transfer[0].Flags & TRANSFER_FLAG_SUBMITED));
    assert(endpoint.PendingTransferList.Flink == &transfer[1].TransferLink);
    busy = 0;
    USBPORT_FlushPendingTransfers(&endpoint);
    USBPORT_FlushPendingTransfers(&endpoint);
    check_idle();
    assert(submits == 2 && order[0] == &transfer[0] && order[1] == &transfer[1]);

    /* If another CPU has the endpoint, the caller queues it for the worker. */
    reset(polled, bulk);
    endpoint.LockCounter = 0;
    pend(0);
    USBPORT_FlushPendingTransfers(&endpoint);
    assert(!submits && invalidated && endpoint.LockCounter == 0);

    /* Control transfers still go one at a time through the worker. */
    reset(polled, USBPORT_TRANSFER_TYPE_CONTROL);
    pend(0);
    pend(1);
    USBPORT_FlushPendingTransfers(&endpoint);
    check_idle();
    assert(submits == 1 && order[0] == &transfer[0] && full_passes && !polls);
    return 0;
}
"""

defines = "".join(re.findall(r"(?m)^#define (?:TRANSFER_FLAG|ENDPOINT_FLAG|USBPORT_FLAG)_\w+ .*\n", header))
functions = "\n".join((
    extract("endpoint.c", "USBPORT_IsSampledXhci"), extract("endpoint.c", "USBPORT_DmaEndpointActive"),
    extract("endpoint.c", "USBPORT_SubmitMappedTransfers"), extract("endpoint.c", "USBPORT_EndpointWorker"),
    extract("queue.c", "USBPORT_FlushPendingTransfers")))

with tempfile.TemporaryDirectory() as work:
    exe = str(Path(work) / "usbport-submit-path")
    subprocess.run([args.cc, "-std=gnu99", "-g", "-Werror", "-Wno-unused-function", "-x", "c", "-", "-o", exe],
                   input=defines + stubs + functions + tests, text=True, check=True)
    subprocess.run([exe], check=True, cwd=work, timeout=60)
print("USBPORT submit path tests passed")
