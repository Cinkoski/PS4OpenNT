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
#define InterlockedExchangePointer(p, v) __sync_lock_test_and_set(p, v)
typedef unsigned char BOOLEAN, KIRQL;
typedef int LONG, *PLONG;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef void *PVOID;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
static void InitializeListHead(PLIST_ENTRY h) { h->Flink = h->Blink = h; }
static void RemoveEntryList(PLIST_ENTRY e)
{ assert(e->Blink && e->Flink); e->Blink->Flink = e->Flink; e->Flink->Blink = e->Blink; }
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
typedef struct { USBPORT_COMMON_DEVICE_EXTENSION Common; PUSBPORT_IRP_TABLE PendingIrpTable;
    KSPIN_LOCK FlushPendingTransferSpinLock; } USBPORT_DEVICE_EXTENSION, *PUSBPORT_DEVICE_EXTENSION;
typedef struct { PDEVICE_OBJECT FdoDevice; KSPIN_LOCK EndpointSpinLock; LIST_ENTRY PendingTransferList; }
    USBPORT_ENDPOINT, *PUSBPORT_ENDPOINT;
typedef struct { struct { int Status; } UrbHeader;
    struct { struct { PVOID Reserved8[1]; } hca; } UrbControlTransfer; } URB, *PURB;
struct _IRP;
typedef void (*PDRIVER_CANCEL)(PDEVICE_OBJECT, struct _IRP *);
typedef struct _IRP { volatile int Cancel; KIRQL CancelIrql; volatile PDRIVER_CANCEL CancelRoutine;
    struct { int Status; } IoStatus; PURB Urb; } IRP, *PIRP;
typedef struct { PIRP Irp; PURB Urb; PUSBPORT_ENDPOINT Endpoint; LIST_ENTRY TransferLink;
    ULONG TimeOut; union { ULONGLONG QuadPart; } Time; } USBPORT_TRANSFER, *PUSBPORT_TRANSFER;
#define URB_FROM_IRP(irp) ((irp)->Urb)
#define IoMarkIrpPending(irp) ((void)(irp))
#define IoReleaseCancelSpinLock(irql) ((void)(irql))
#define USBPORT_ResetEndpointIdle(e) ((void)(e))
#define KeQueryInterruptTime() 1
#define ExInterlockedInsertTailList(h, e, l) (acquire(l), InsertTailList(h, e), release(l))

static KSPIN_LOCK unlocked = { PTHREAD_MUTEX_INITIALIZER, 0 };
static USBPORT_IRP_TABLE table;
static USBPORT_DEVICE_EXTENSION ext = { .PendingIrpTable = &table };
static DEVICE_OBJECT fdo = { &ext };
static USBPORT_RHDEVICE_EXTENSION rh = { { TRUE }, &fdo };
static DEVICE_OBJECT pdo = { &rh };
static USBPORT_ENDPOINT endpoint = { .FdoDevice = &fdo };
static IRP irp;
static URB urb;
static USBPORT_TRANSFER transfer;
static volatile int completed, signalled;

static void USBPORT_CompleteTransferSafe(PUSBPORT_TRANSFER item, int status)
{
    assert(item == &transfer && status == USBD_STATUS_CANCELED);
    assert(!item->TransferLink.Flink && !item->TransferLink.Blink);
    __sync_fetch_and_add(&completed, 1);
}
static void USBPORT_SignalWorkerThread(PDEVICE_OBJECT device) { assert(device == &fdo); signalled++; }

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
    memset(&irp, 0, sizeof(irp));
    memset(&transfer, 0, sizeof(transfer));
    ext.FlushPendingTransferSpinLock = endpoint.EndpointSpinLock = unlocked;
    InitializeListHead(&endpoint.PendingTransferList);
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

int main(void)
{
    test_pending();
    return 0;
}
"""

functions = "\n".join(extract(name) for name in (
    "USBPORT_InsertIrpInTable", "USBPORT_RemoveIrpFromTable", "USBPORT_RemovePendingTransferIrp"))
functions += extract("USBPORT_UnlinkPendingTransfer", optional=True)
functions += "\n".join(extract(name) for name in (
    "USBPORT_CancelPendingTransferIrp", "USBPORT_QueuePendingUrbToEndpoint",
    "USBPORT_QueuePendingTransferIrp"))

with tempfile.TemporaryDirectory() as work:
    exe = str(Path(work) / "usbport-cancel")
    subprocess.run([args.cc, "-std=gnu99", "-g", "-Werror", "-pthread", "-x", "c", "-", "-o", exe],
                   input=stubs + functions + tests, text=True, check=True)
    subprocess.run([exe], check=True, cwd=work, timeout=60)
