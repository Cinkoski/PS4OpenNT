#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Check that cancelling a USB transfer cannot lose or corrupt it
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
queue_source = (args.root / "drivers/usb/usbport/queue.c").read_text()


def extract(name, optional=False):
    match = re.search(r"(?ms)^(?:static\n)?(?:VOID|BOOLEAN|PIRP)\n(?:NTAPI\n)?" + name +
                      r"\([^;{]*?\)\n\{.*?^\}\n", queue_source)
    if not match and not optional:
        raise RuntimeError(f"{name} not found")
    return match.group(0) if match else ""


stubs = r"""
#include <assert.h>
#include <pthread.h>
#include <sched.h>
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
#define STATUS_PENDING 0x103
#define USBD_STATUS_PENDING 0x40000000
#define USBD_STATUS_CANCELED 0x10000
#define BUGCODE_USB_DRIVER 0xFE
#define NonPagedPool 0
#define USB_PORT_TAG 0
#define KeBugCheckEx(...) assert(0)
#define ExAllocatePoolWithTag(p, s, t) NULL
#define RtlZeroMemory(p, s) memset(p, 0, s)
#define CONTAINING_RECORD(p, t, f) ((t *)((char *)(p) - offsetof(t, f)))
#define IsListEmpty(h) ((h)->Flink == (h))
#define InterlockedOr(p, v) __sync_fetch_and_or(p, v)
#define InterlockedAnd(p, v) __sync_fetch_and_and(p, v)
#define InterlockedIncrement(p) __sync_add_and_fetch(p, 1)
#define InterlockedDecrement(p) __sync_sub_and_fetch(p, 1)
#define ENDPOINT_FLAG_NUKE 1
#define ENDPOINT_FLAG_DMA_TYPE 2
#define USBPORT_TRANSFER_TYPE_BULK 2
#define INVALIDATE_ENDPOINT_WORKER_THREAD 1
#define DPRINT(...) ((void)0)
typedef unsigned char BOOLEAN, KIRQL;
typedef int LONG, *PLONG;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef void *PVOID;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
static void InitializeListHead(PLIST_ENTRY h) { h->Flink = h->Blink = h; }
static void check_unlink(PLIST_ENTRY e);
static void RemoveEntryList(PLIST_ENTRY e)
{ check_unlink(e); e->Blink->Flink = e->Flink; e->Flink->Blink = e->Blink; }
static void InsertTailList(PLIST_ENTRY h, PLIST_ENTRY e)
{ e->Flink = h; e->Blink = h->Blink; h->Blink->Flink = e; h->Blink = e; }

/* A lock that shows when another CPU waits for it. */
typedef struct { pthread_mutex_t mutex; int owned; } KSPIN_LOCK;
static volatile int waiters;
static void acquire(KSPIN_LOCK *lock)
{
    if (pthread_mutex_trylock(&lock->mutex))
    {
        __sync_fetch_and_add(&waiters, 1);
        pthread_mutex_lock(&lock->mutex);
        __sync_fetch_and_sub(&waiters, 1);
    }
    lock->owned = 1;
}
static void release(KSPIN_LOCK *lock)
{ assert(lock->owned); lock->owned = 0; pthread_mutex_unlock(&lock->mutex); }
#define KeAcquireSpinLock(l, old) (acquire(l), *(old) = 0)
#define KeReleaseSpinLock(l, old) (release(l), (void)(old))
#define KeAcquireSpinLockAtDpcLevel acquire
#define KeReleaseSpinLockFromDpcLevel release

typedef struct { PVOID irp[0x200]; PVOID LinkNextTable; } USBPORT_IRP_TABLE, *PUSBPORT_IRP_TABLE;
typedef struct _DEVICE_OBJECT { PVOID DeviceExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct { BOOLEAN IsPDO; } USBPORT_COMMON_DEVICE_EXTENSION, *PUSBPORT_COMMON_DEVICE_EXTENSION;
typedef struct { USBPORT_COMMON_DEVICE_EXTENSION Common; PDEVICE_OBJECT FdoDevice; }
    USBPORT_RHDEVICE_EXTENSION, *PUSBPORT_RHDEVICE_EXTENSION;
typedef struct { USBPORT_COMMON_DEVICE_EXTENSION Common; PUSBPORT_IRP_TABLE PendingIrpTable, ActiveIrpTable;
    KSPIN_LOCK FlushPendingTransferSpinLock, FlushTransferSpinLock, MapTransferSpinLock;
    LIST_ENTRY MapTransferList; } USBPORT_DEVICE_EXTENSION, *PUSBPORT_DEVICE_EXTENSION;
typedef struct { PDEVICE_OBJECT FdoDevice; ULONG Flags; KSPIN_LOCK EndpointSpinLock; KIRQL EndpointOldIrql;
    LIST_ENTRY PendingTransferList, TransferList, CancelList; struct { ULONG TransferType; } EndpointProperties; }
    USBPORT_ENDPOINT, *PUSBPORT_ENDPOINT;
typedef struct { LONG DeviceHandleLock; } USBPORT_DEVICE_HANDLE, *PUSBPORT_DEVICE_HANDLE;
typedef struct { struct { int Status; PVOID UsbdDeviceHandle; } UrbHeader;
    struct { struct { PVOID Reserved8[1]; } hca; } UrbControlTransfer; } URB, *PURB;
struct _IRP;
typedef void (*PDRIVER_CANCEL)(PDEVICE_OBJECT, struct _IRP *);
typedef struct _IRP { volatile int Cancel; KIRQL CancelIrql; volatile PDRIVER_CANCEL CancelRoutine;
    struct { int Status; } IoStatus; PURB Urb; } IRP, *PIRP;
typedef struct { PIRP Irp; PURB Urb; PUSBPORT_ENDPOINT Endpoint; LIST_ENTRY TransferLink;
    ULONG Flags, TimeOut; KSPIN_LOCK TransferSpinLock; LIST_ENTRY SplitTransfersList, SplitLink;
    struct { ULONG TransferBufferLength, TransferFlags; } TransferParameters; PVOID TransferBufferMDL; union { ULONGLONG QuadPart; } Time; } USBPORT_TRANSFER, *PUSBPORT_TRANSFER;
#define URB_FROM_IRP(irp) ((irp)->Urb)
#define IoMarkIrpPending(irp) ((void)(irp))
#define IoReleaseCancelSpinLock(irql) ((void)(irql))
#define USBPORT_ResetEndpointIdle(e) ((void)(e))
#define KeQueryInterruptTime() 1
#define ExInterlockedInsertTailList(h, e, l) (acquire(l), InsertTailList(h, e), release(l))

static KSPIN_LOCK unlocked = { PTHREAD_MUTEX_INITIALIZER, 0 };
static USBPORT_IRP_TABLE table, active_table;
static USBPORT_DEVICE_EXTENSION ext = { .PendingIrpTable = &table, .ActiveIrpTable = &active_table };
static DEVICE_OBJECT fdo = { &ext };
static USBPORT_RHDEVICE_EXTENSION rh = { { TRUE }, &fdo };
static DEVICE_OBJECT pdo = { &rh };
static USBPORT_ENDPOINT endpoint = { .FdoDevice = &fdo };
static IRP irp;
static URB urb;
static USBPORT_TRANSFER transfer;
static USBPORT_DEVICE_HANDLE handle;
static volatile int completed, signalled;
static void check_unlink(PLIST_ENTRY e)
{
    assert(e->Blink && e->Flink);
    for (PLIST_ENTRY entry = ext.MapTransferList.Flink; entry != &ext.MapTransferList; entry = entry->Flink)
        assert(entry != e || ext.MapTransferSpinLock.owned);
}

static void USBPORT_CompleteTransferSafe(PUSBPORT_TRANSFER item, int status)
{
    assert(item == &transfer && status == USBD_STATUS_CANCELED);
    assert(!item->TransferLink.Flink && !item->TransferLink.Blink);
    __sync_fetch_and_add(&completed, 1);
}
static void USBPORT_SignalWorkerThread(PDEVICE_OBJECT device) { assert(device == &fdo); signalled++; }
static void USBPORT_FlushCancelList(PUSBPORT_ENDPOINT item)
{
    assert(item->CancelList.Flink == &transfer.TransferLink && handle.DeviceHandleLock > 0);
    InitializeListHead(&item->CancelList);
    transfer.TransferLink.Flink = transfer.TransferLink.Blink = NULL;
    memset(&active_table, 0, sizeof(active_table));
    USBPORT_CompleteTransferSafe(&transfer, USBD_STATUS_CANCELED);
}
#define USBPORT_InvalidateEndpointHandler(f, e, t) assert(handle.DeviceHandleLock > 0)

/* IoCancelIrp on another CPU. */
static void *cancel(void *unused)
{
    PDRIVER_CANCEL routine;

    (void)unused;
    irp.Cancel = TRUE;
    routine = __sync_lock_test_and_set(&irp.CancelRoutine, NULL);
    if (routine)
        routine(&pdo, &irp);
    __sync_fetch_and_add(&signalled, 0x100);
    return NULL;
}
static pthread_t canceller;
static int cancel_before_arm, cancel_after_arm;
static void start_cancel(void)
{
    /* Go on only when the other CPU finished or waits for a lock of ours. */
    assert(!pthread_create(&canceller, NULL, cancel, NULL));
    while (signalled < 0x100 && !waiters)
        sched_yield();
}
static PDRIVER_CANCEL IoSetCancelRoutine(PIRP item, PDRIVER_CANCEL routine)
{
    PDRIVER_CANCEL old;

    if (routine && cancel_before_arm)
        start_cancel();
    old = __sync_lock_test_and_set(&item->CancelRoutine, routine);
    if (routine && cancel_after_arm)
        start_cancel();
    return old;
}
"""

tests = r"""
static void reset(void)
{
    memset(&table, 0, sizeof(table));
    memset(&active_table, 0, sizeof(active_table));
    memset(&irp, 0, sizeof(irp));
    memset(&transfer, 0, sizeof(transfer));
    ext.FlushPendingTransferSpinLock = endpoint.EndpointSpinLock = unlocked;
    ext.FlushTransferSpinLock = ext.MapTransferSpinLock = unlocked;
    InitializeListHead(&ext.MapTransferList);
    InitializeListHead(&endpoint.PendingTransferList);
    InitializeListHead(&endpoint.TransferList);
    InitializeListHead(&endpoint.CancelList);
    endpoint.Flags = ENDPOINT_FLAG_DMA_TYPE;
    handle.DeviceHandleLock = 1; /* the device itself, held until removal */
    urb.UrbHeader.UsbdDeviceHandle = &handle;
    transfer.TransferParameters.TransferBufferLength = 512;
    transfer.Irp = &irp;
    transfer.Urb = irp.Urb = &urb;
    transfer.Endpoint = &endpoint;
    urb.UrbControlTransfer.hca.Reserved8[0] = &transfer;
    completed = signalled = cancel_before_arm = cancel_after_arm = 0;
}
static int in_table(void)
{
    for (int ix = 0; ix < 0x200; ix++)
        if (table.irp[ix] == &irp)
            return TRUE;
    return FALSE;
}
static void check_cancelled(void)
{
    assert(completed == 1 && !in_table() && !irp.CancelRoutine);
    assert(IsListEmpty(&endpoint.PendingTransferList));
}

static void test_pending(void)
{
    /* A queued transfer is visible to the flush and to the cancel routine. */
    reset();
    USBPORT_QueuePendingTransferIrp(&irp);
    assert(!completed && in_table() && irp.CancelRoutine == USBPORT_CancelPendingTransferIrp);
    assert(endpoint.PendingTransferList.Flink == &transfer.TransferLink);
    cancel(NULL);
    check_cancelled();
    assert((signalled & 0xff) == 1);

    /* Another CPU cancels right after the routine is armed. */
    reset();
    cancel_after_arm = TRUE;
    USBPORT_QueuePendingTransferIrp(&irp);
    pthread_join(canceller, NULL);
    check_cancelled();

    /* It cancels just before, when there is no routine to call. */
    reset();
    cancel_before_arm = TRUE;
    USBPORT_QueuePendingTransferIrp(&irp);
    pthread_join(canceller, NULL);
    check_cancelled();
}

/* What USBPORT_FlushPendingTransfers does with a DMA transfer. */
static BOOLEAN activate(void)
{
    active_table.irp[3] = &irp;
    irp.CancelRoutine = USBPORT_CancelActiveTransferIrp;
    return USBPORT_QueueActiveUrbToEndpoint(&endpoint, &urb);
}
static void test_active(void)
{
    /* Waiting for its mapping: removal must not wait for a lost reference. */
    reset();
    assert(activate() && handle.DeviceHandleLock == 2);
    assert(ext.MapTransferList.Flink == &transfer.TransferLink);
    cancel(NULL);
    assert(completed == 1 && handle.DeviceHandleLock == 1);
    assert(IsListEmpty(&ext.MapTransferList) && IsListEmpty(&endpoint.TransferList));

    /* No mapping needed: on the endpoint list and without a reference. */
    reset();
    endpoint.Flags = 0;
    assert(!activate() && handle.DeviceHandleLock == 1);
    cancel(NULL);
    assert(completed == 1 && handle.DeviceHandleLock == 1 && IsListEmpty(&endpoint.TransferList));

    /* Being mapped right now: only marked, the endpoint worker retires it. */
    reset();
    active_table.irp[3] = &irp;
    irp.CancelRoutine = USBPORT_CancelActiveTransferIrp;
    cancel(NULL);
    assert(!completed && (transfer.Flags & TRANSFER_FLAG_CANCELED));

    /* Failed before submission: the done list completes it, once. */
    reset();
    endpoint.Flags = 0;
    activate();
    transfer.Flags |= TRANSFER_FLAG_COMPLETED;
    cancel(NULL);
    assert(!completed && endpoint.TransferList.Flink == &transfer.TransferLink);
}

int main(void)
{
    test_pending();
    test_active();
    return 0;
}
"""

header = (args.root / "drivers/usb/usbport/usbport.h").read_text()
defines = "".join(re.findall(r"(?m)^#define TRANSFER_FLAG_\w+ .*\n", header))
functions = "\n".join(extract(name) for name in (
    "USBPORT_InsertIrpInTable", "USBPORT_RemoveIrpFromTable", "USBPORT_RemovePendingTransferIrp"))
functions += extract("USBPORT_UnlinkPendingTransfer", optional=True)
functions += extract("USBPORT_QueueMapTransfer", optional=True)
functions += "\n".join(extract(name) for name in (
    "USBPORT_FindIrpInTable", "USBPORT_FindActiveTransferIrp", "USBPORT_CancelActiveTransferIrp",
    "USBPORT_QueueActiveUrbToEndpoint", "USBPORT_CancelPendingTransferIrp", "USBPORT_QueuePendingUrbToEndpoint",
    "USBPORT_QueuePendingTransferIrp"))

with tempfile.TemporaryDirectory() as work:
    exe = str(Path(work) / "usbport-cancel")
    subprocess.run([args.cc, "-std=gnu99", "-g", "-Werror", "-pthread", "-x", "c", "-", "-o", exe],
                   input=defines + stubs + functions + tests, text=True, check=True)
    subprocess.run([exe], check=True, cwd=work, timeout=60)
