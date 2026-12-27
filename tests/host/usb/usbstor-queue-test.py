#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Check the USB storage request queue against resets and removal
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
usbstor = args.root / "drivers/usb/usbstor"


def source(name):
    return re.sub(r"(?m)^#(?:include|define NDEBUG).*$", "", (usbstor / name).read_text())


stubs = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define NTAPI
#define IN
#define OUT
#define VOID void
#define TRUE true
#define FALSE false
#define ASSERT assert
#define ASSERT_IRQL_EQUAL(irql) ((void)0)
#define DPRINT(...) ((void)0)
#define DPRINT1(...) ((void)0)
#define UNREFERENCED_PARAMETER(p) ((void)(p))
#define NT_SUCCESS(s) ((s) >= 0)
#define CONTAINING_RECORD(p, type, field) ((type *)((char *)(p) - offsetof(type, field)))
#define BooleanFlagOn(f, sf) (((f) & (sf)) != 0)
enum { STATUS_SUCCESS = 0, STATUS_CANCELLED = -1, STATUS_DEVICE_NOT_CONNECTED = -2,
       STATUS_DEVICE_DOES_NOT_EXIST = -3, STATUS_INSUFFICIENT_RESOURCES = -4, STATUS_IO_DEVICE_ERROR = -5 };
enum { PASSIVE_LEVEL, DISPATCH_LEVEL = 2 };
enum { NotificationEvent, Executive, KernelMode, NonPagedPool, CriticalWorkQueue, IO_NO_INCREMENT = 0 };
enum { SRB_STATUS_ABORTED = 2, SRB_STATUS_INTERNAL_ERROR, SRB_STATUS_NO_DEVICE };
enum { IOCTL_INTERNAL_USB_RESET_PORT = 1, URB_FUNCTION_GET_STATUS_FROM_ENDPOINT, USB_STOR_TAG,
       URB_FUNCTION_SYNC_RESET_PIPE_AND_CLEAR_STALL };
#define USB_MAXCHILDREN 16
typedef int NTSTATUS, INT32;
typedef bool BOOLEAN;
typedef uint8_t UCHAR;
typedef uint16_t USHORT, *PUSHORT;
typedef uint32_t ULONG, UINT32, *PULONG;
typedef int32_t LONG;
typedef int64_t LONGLONG;
typedef void *PVOID, *USBD_PIPE_HANDLE, *PKDPC;
typedef int KIRQL, KSPIN_LOCK, KTIMER, KDPC, KEVENT;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef struct _DEVICE_OBJECT { void *DeviceExtension; struct { LIST_ENTRY DeviceListHead; } DeviceQueue;
    int ReferenceCount; void *AttachedDevice; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct { UCHAR SrbStatus; ULONG InternalStatus, DataTransferLength, QueueSortKey; }
    SCSI_REQUEST_BLOCK, *PSCSI_REQUEST_BLOCK;
typedef struct { PDEVICE_OBJECT DeviceObject;
    union { struct { PSCSI_REQUEST_BLOCK Srb; } Scsi; struct { void *Argument1; } Others; } Parameters; }
    IO_STACK_LOCATION, *PIO_STACK_LOCATION;
typedef struct _IRP { struct { NTSTATUS Status; uintptr_t Information; } IoStatus; BOOLEAN Cancel; KIRQL CancelIrql;
    void (*CancelRoutine)(PDEVICE_OBJECT, struct _IRP *); IO_STACK_LOCATION Stack; int Completed;
    struct { struct { LIST_ENTRY ListEntry; void *DriverContext[4]; } Overlay; } Tail; } IRP, *PIRP;
struct _URB_PIPE_REQUEST { struct { USHORT Length, Function; } Hdr; USBD_PIPE_HANDLE PipeHandle; };
struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST { int unused; };
typedef struct { struct _URB_PIPE_REQUEST UrbPipeRequest;
    struct { USBD_PIPE_HANDLE PipeHandle; } UrbBulkOrInterruptTransfer; } URB, *PURB;
typedef struct { PIRP Irp; URB Urb; void *CbwAllocation, *CswAllocation; } IRP_CONTEXT, *PIRP_CONTEXT;
typedef struct { bool Removing; int Count; } IO_REMOVE_LOCK;
typedef void WORKER(PDEVICE_OBJECT, PVOID);
typedef struct { WORKER *Routine; PVOID Context; } IO_WORKITEM, *PIO_WORKITEM;
typedef struct { struct { USBD_PIPE_HANDLE PipeHandle; } Pipes[2]; } USBD_INTERFACE_INFORMATION;
typedef struct { UCHAR bNumInterfaces; } USB_CONFIGURATION_DESCRIPTOR;
typedef struct { struct { BOOLEAN IsFDO; } Common; PDEVICE_OBJECT LowerDeviceObject; PDEVICE_OBJECT *PDODeviceObject; }
    PDO_DEVICE_EXTENSION, *PPDO_DEVICE_EXTENSION;
typedef struct { struct { BOOLEAN IsFDO; } Common;
    PDEVICE_OBJECT FunctionalDeviceObject, LowerDeviceObject, ChildPDO[USB_MAXCHILDREN];
    void *DeviceDescriptor, *SerialNumber, *UsbdHandle;
    USB_CONFIGURATION_DESCRIPTOR *ConfigurationDescriptor; USBD_INTERFACE_INFORMATION *InterfaceInformation;
    UCHAR BulkInPipeIndex, BulkOutPipeIndex; KSPIN_LOCK IrpListLock; LIST_ENTRY IrpListHead; ULONG IrpPendingCount;
    ULONG LastSequence, ActiveSequence; LIST_ENTRY FlushWaiters;
    PSCSI_REQUEST_BLOCK ActiveSrb; KEVENT NoPendingRequests; PIO_WORKITEM ResetDeviceWorkItem;
    IO_REMOVE_LOCK ResetLock; ULONG Flags; volatile LONG BotResetPending; IRP_CONTEXT CurrentIrpContext;
    KSPIN_LOCK RequestTimerLock; KTIMER RequestTimer; KDPC RequestTimerDpc; PIRP RequestTimerIrp, DeferredCompletionIrp;
    ULONG RequestTimeoutValue; BOOLEAN RequestTimerDpcRunning, RequestTimedOut, DeferredCompletionReset;
} FDO_DEVICE_EXTENSION, *PFDO_DEVICE_EXTENSION;

static KIRQL irql;
static KSPIN_LOCK cancel_lock;
static void acquire(KSPIN_LOCK *lock) { assert(!*lock); *lock = 1; }
static void release(KSPIN_LOCK *lock) { assert(*lock); *lock = 0; }
#define KeGetCurrentIrql() irql
#define KeInitializeSpinLock(l) (*(l) = 0)
#define KeAcquireSpinLock(l, old) (*(old) = irql, irql = DISPATCH_LEVEL, acquire(l))
#define KeReleaseSpinLock(l, old) (release(l), irql = (old))
#define KeAcquireSpinLockAtDpcLevel(l) (assert(irql == DISPATCH_LEVEL), acquire(l))
#define KeReleaseSpinLockFromDpcLevel(l) release(l)
#define IoAcquireCancelSpinLock(old) KeAcquireSpinLock(&cancel_lock, old)
#define IoReleaseCancelSpinLock(old) KeReleaseSpinLock(&cancel_lock, old)
#define InitializeListHead(h) ((h)->Flink = (h)->Blink = (h))
#define IsListEmpty(h) ((h)->Flink == (h))
static void InsertTailList(PLIST_ENTRY head, PLIST_ENTRY entry)
{
    entry->Flink = head;
    entry->Blink = head->Blink;
    head->Blink->Flink = entry;
    head->Blink = entry;
}
static void RemoveEntryList(PLIST_ENTRY entry)
{
    entry->Blink->Flink = entry->Flink;
    entry->Flink->Blink = entry->Blink;
}
static PLIST_ENTRY RemoveHeadList(PLIST_ENTRY head)
{
    PLIST_ENTRY entry = head->Flink;
    RemoveEntryList(entry);
    return entry;
}
#define IoGetCurrentIrpStackLocation(irp) (&(irp)->Stack)
#define IoMarkIrpPending(irp) ((void)(irp))
#define IoSetCancelRoutine(irp, routine) ((irp)->CancelRoutine = (routine))
#define InterlockedExchange(p, v) __sync_lock_test_and_set(p, v)
static BOOLEAN IoCancelIrp(PIRP irp)
{
    KIRQL old;
    irp->Cancel = TRUE;
    IoAcquireCancelSpinLock(&old);
    if (!irp->CancelRoutine)
    {
        IoReleaseCancelSpinLock(old);
        return FALSE;
    }
    irp->CancelIrql = old;
    void (*routine)(PDEVICE_OBJECT, PIRP) = irp->CancelRoutine;
    irp->CancelRoutine = NULL;
    routine(irp->Stack.DeviceObject, irp);
    return TRUE;
}
static void IoCompleteRequest(PIRP irp, int boost) { (void)boost; assert(!irp->Completed); irp->Completed = 1; }
#define KeInitializeTimer(t) ((void)(t))
#define KeInitializeDpc(d, routine, context) ((void)(routine))
#define KeCancelTimer(t) ((void)(t))
#define KeRemoveQueueDpc(d) ((void)(d))
#define KeSetTimer(t, due, d) ((void)(due))
#define KeSetCoalescableTimer(t, due, period, delay, d) ((void)(due))
#define KeFlushQueuedDpcs() ((void)0)
#define AllocateItem(type, size) ((void *)&urb_buffer)
#define FreeItem(p) ((void)(p))
static URB urb_buffer;

static FDO_DEVICE_EXTENSION fdo;
static PDO_DEVICE_EXTENSION pdo;
static DEVICE_OBJECT fdo_object = { .DeviceExtension = &fdo }, pdo_object = { .DeviceExtension = &pdo };
static IO_WORKITEM work;
static bool torn_down;
static void (*while_waiting)(void);
#define KeInitializeEvent(e, type, state) (*(e) = (state))
#define KeClearEvent(e) (*(e) = 0)
#define KeSetEvent(e, boost, wait) (*(e) = 1)
static void KeWaitForSingleObject(KEVENT *event, int reason, int mode, bool alertable, void *timeout)
{
    (void)reason; (void)mode; (void)alertable; (void)timeout;
    assert(irql == PASSIVE_LEVEL);
    while (!*event)
    {
        assert(while_waiting);
        while_waiting();
    }
}

static NTSTATUS IoAcquireRemoveLock(IO_REMOVE_LOCK *lock, void *tag)
{
    (void)tag;
    if (lock->Removing)
        return -1;
    lock->Count++;
    return STATUS_SUCCESS;
}
static void IoReleaseRemoveLock(IO_REMOVE_LOCK *lock, void *tag)
{
    (void)tag;
    assert(!torn_down && lock->Count > 0);
    lock->Count--;
}
static void run_work(void)
{
    IO_WORKITEM item = work;
    assert(item.Routine && irql == PASSIVE_LEVEL);
    work.Routine = NULL;
    item.Routine(&fdo_object, item.Context);
}
static void IoReleaseRemoveLockAndWait(IO_REMOVE_LOCK *lock, void *tag)
{
    lock->Removing = true;
    IoReleaseRemoveLock(lock, tag);
    while (lock->Count)
        run_work();
}
static void IoQueueWorkItem(PIO_WORKITEM item, WORKER *routine, int queue, PVOID context)
{
    (void)queue;
    assert(!torn_down && item == &work && !item->Routine);
    item->Routine = routine;
    item->Context = context;
}

/* The lower stack. Each request also checks that removal would still wait. */
static NTSTATUS lower_status;
static int lower_requests;
static NTSTATUS lower_request(void)
{
    assert(!torn_down && irql == PASSIVE_LEVEL);
    lower_requests++;
    return lower_status;
}
#define UsbBuildGetStatusRequest(...) ((void)0)
#define USBSTOR_SyncUrbRequest(device, urb) lower_request()
#define USBSTOR_ResetDevice(device, ext) lower_request()
#define USBSTOR_SyncInternalRequest(device, code, argument) lower_request()
#define USBSTOR_SetResetRecoveryStatus(ext, irp) ((irp)->IoStatus.Status = STATUS_IO_DEVICE_ERROR)

static void USBSTOR_StartIo(PDEVICE_OBJECT DeviceObject, PIRP Irp);
static PIRP active;
#define IoStartPacket(device, irp, key, cancel) USBSTOR_StartIo(device, irp)
#define IoStartNextPacket(device, cancelable) ((void)(device))
#define USBSTOR_HandleExecuteSCSI(device, irp) (active = (irp))

VOID USBSTOR_QueueTerminateRequest(PDEVICE_OBJECT, PIRP, BOOLEAN);
VOID USBSTOR_QueueNextRequest(PDEVICE_OBJECT);
VOID USBSTOR_QueueEndReset(PDEVICE_OBJECT, NTSTATUS);
VOID USBSTOR_AcquireResetLock(PFDO_DEVICE_EXTENSION);
VOID USBSTOR_WaitForResets(PFDO_DEVICE_EXTENSION);
VOID USBSTOR_QueueResetDevice(PFDO_DEVICE_EXTENSION);
VOID USBSTOR_QueueResetPipe(PFDO_DEVICE_EXTENSION);
BOOLEAN USBSTOR_FinishRequest(PFDO_DEVICE_EXTENSION, PIRP, BOOLEAN);

static void finish(bool reset)
{
    PIRP irp = active;
    active = NULL;
    assert(irp);
    if (USBSTOR_FinishRequest(&fdo, irp, reset))
        IoCompleteRequest(irp, IO_NO_INCREMENT);
}
/* Ends the request at once, so the reset work item outlives it. */
static void USBSTOR_SendCSWRequest(PFDO_DEVICE_EXTENSION ext, PIRP irp)
{
    assert(ext == &fdo && irp == active);
    finish(false);
}

/* fdo.c teardown */
#define IoDeleteDevice(device) ((void)(device))
#define IoDetachDevice(device) ((void)(device))
#define IoSkipCurrentIrpStackLocation(irp) ((void)(irp))
#define IoCallDriver(device, irp) STATUS_SUCCESS
#define ExFreePoolWithTag(p, tag) ((void)(p))
#define USBD_CloseHandle(h) ((void)(h))
#define USBSTOR_PdoStopRequests(ext, irp) ((void)(irp))
/* UAS may still hand requests to this queue, so it has to stop before removal waits for them. */
static bool uas_stopped;
static void USBSTOR_UasStop(PFDO_DEVICE_EXTENSION ext)
{
    assert(ext == &fdo && !torn_down);
    uas_stopped = true;
}
static void IoFreeWorkItem(PIO_WORKITEM item)
{
    assert(!item->Routine);
    torn_down = true;
}
"""

tests = r"""
static IRP irps[8];
static SCSI_REQUEST_BLOCK srbs[8];
static USBD_INTERFACE_INFORMATION interface_information;
static USB_CONFIGURATION_DESCRIPTOR configuration = { 1 };

static void setup(void)
{
    memset(&fdo, 0, sizeof(fdo));
    memset(irps, 0, sizeof(irps));
    memset(&work, 0, sizeof(work));
    torn_down = uas_stopped = false;
    active = NULL;
    while_waiting = NULL;
    lower_status = STATUS_SUCCESS;
    lower_requests = 0;
    fdo.Common.IsFDO = TRUE;
    fdo.FunctionalDeviceObject = &fdo_object;
    fdo.ResetDeviceWorkItem = &work;
    fdo.InterfaceInformation = &interface_information;
    fdo.ConfigurationDescriptor = &configuration;
    fdo.ChildPDO[0] = &pdo_object;
    pdo.LowerDeviceObject = &fdo_object;
    InitializeListHead(&fdo_object.DeviceQueue.DeviceListHead);
    USBSTOR_QueueInitialize(&fdo);
}

static void submit(int i)
{
    irps[i].Stack.DeviceObject = &pdo_object;
    irps[i].Stack.Parameters.Scsi.Srb = &srbs[i];
    if (!USBSTOR_QueueAddIrp(&fdo_object, &irps[i]))
        IoStartPacket(&fdo_object, &irps[i], NULL, NULL);
}

/* No request is left, but PnP removal may only free the FDO after the reset. */
static void remove_device(bool reset_pending)
{
    static IRP irp;
    assert(fdo.IrpPendingCount == 0 && fdo.NoPendingRequests);
    assert((work.Routine != NULL) == reset_pending);
    USBSTOR_FdoHandleRemoveDevice(&fdo_object, &fdo, &irp);
    assert(uas_stopped && torn_down && fdo.ResetLock.Count == 0);
    assert((lower_requests != 0) == reset_pending);
}

static void test_remove_idle(void)
{
    setup();
    submit(0);
    finish(false);
    assert(irps[0].Completed);
    remove_device(false);
}

static void test_remove_during_reset(void)
{
    setup();
    submit(0);
    finish(true);
    remove_device(true);
}

/* A new request retries a failed reset; cancelling it leaves the reset alone. */
static void test_remove_during_retried_reset(void)
{
    setup();
    submit(0);
    finish(true);
    lower_status = STATUS_IO_DEVICE_ERROR;
    run_work();
    assert(fdo.Flags == USBSTOR_FDO_FLAGS_RESET_REQUIRED && fdo.ResetLock.Count == 0);
    lower_status = STATUS_SUCCESS;
    lower_requests = 0;
    submit(1);
    assert(IoCancelIrp(&irps[1]) && irps[1].Completed);
    remove_device(true);
}

static void test_reset_restarts_queue(void)
{
    setup();
    submit(0);
    submit(1);
    finish(true);
    assert(!active);
    run_work();
    assert(active == &irps[1] && fdo.ResetLock.Count == 0);
    finish(false);
    lower_requests = 0;
    remove_device(false);
}

static void test_reset_pipe(void)
{
    setup();
    submit(0);
    fdo.CurrentIrpContext.Irp = active;
    USBSTOR_QueueResetPipe(&fdo);
    assert(fdo.ResetLock.Count == 1);
    run_work();
    assert(irps[0].Completed && fdo.ResetLock.Count == 0);

    /* A failed clear stall goes on to a device reset in the same work item. */
    submit(1);
    fdo.CurrentIrpContext.Irp = active;
    USBSTOR_QueueResetPipe(&fdo);
    lower_status = STATUS_IO_DEVICE_ERROR;
    run_work();
    assert(irps[1].Completed && fdo.ResetLock.Count == 1);
    remove_device(true);
}

static void finish_one(void) { finish(false); }

/* One request ends and a new one arrives, so the queue never drains. */
static int next;
static void busy_queue(void)
{
    assert(!fdo.NoPendingRequests);
    submit(next++);
    finish(false);
}

static void test_flush(ULONG sequence)
{
    setup();
    fdo.LastSequence = sequence;
    USBSTOR_QueueWaitForAcceptedRequests(&fdo_object);

    for (next = 0; next < 3; )
        submit(next++);
    while_waiting = busy_queue;
    USBSTOR_QueueWaitForAcceptedRequests(&fdo_object);
    assert(next == 6 && irps[2].Completed && !irps[3].Completed);
    assert(IsListEmpty(&fdo.FlushWaiters));

    /* Shutdown still drains the later requests as well. */
    while_waiting = finish_one;
    USBSTOR_QueueWaitForPendingRequests(&fdo_object);
    assert(irps[5].Completed && fdo.IrpPendingCount == 0);
}

/* A cancelled request no longer holds the flush, one before it still does. */
static void cancel_then_finish(void)
{
    if (!irps[1].Completed)
    {
        submit(2);
        assert(IoCancelIrp(&irps[1]) && irps[1].Completed);
        assert(!IsListEmpty(&fdo.FlushWaiters));
        return;
    }
    finish(false);
}

static void test_flush_cancel(void)
{
    setup();
    submit(0);
    submit(1);
    while_waiting = cancel_then_finish;
    USBSTOR_QueueWaitForAcceptedRequests(&fdo_object);
    assert(irps[0].Completed && active == &irps[2]);
}

/* The flush waits through a reset for the requests that the reset held up. */
static void reset_queue(void)
{
    if (active)
        finish(true);
    else
        run_work();
}

static void test_flush_reset(NTSTATUS status, ULONG flags)
{
    setup();
    submit(0);
    submit(1);
    while_waiting = reset_queue;
    lower_status = status;
    USBSTOR_QueueWaitForAcceptedRequests(&fdo_object);
    assert(irps[0].Completed && irps[1].Completed);
    assert(fdo.Flags == flags);
}

int main(void)
{
    test_flush(0);
    test_flush((ULONG)-2);
    test_flush_cancel();
    test_flush_reset(STATUS_IO_DEVICE_ERROR, USBSTOR_FDO_FLAGS_RESET_REQUIRED);
    test_flush_reset(STATUS_DEVICE_NOT_CONNECTED, USBSTOR_FDO_FLAGS_DEVICE_GONE);
    test_remove_idle();
    test_remove_during_reset();
    test_remove_during_retried_reset();
    test_reset_restarts_queue();
    test_reset_pipe();
    return 0;
}
"""

flags = "".join(re.findall(r"(?m)^#define USBSTOR_FDO_FLAGS_\w+ .*\n", (usbstor / "usbstor.h").read_text()))
remove = re.search(r"(?ms)^NTSTATUS\nUSBSTOR_FdoHandleRemoveDevice\(.*?^\}\n", (usbstor / "fdo.c").read_text())
if not remove:
    raise RuntimeError("USBSTOR_FdoHandleRemoveDevice not found")

with tempfile.TemporaryDirectory() as work:
    exe = str(Path(work) / "usbstor-queue")
    subprocess.run([args.cc, "-std=gnu99", "-g", "-Werror", "-x", "c", "-", "-o", exe],
                   input=stubs + flags + source("queue.c") + source("error.c") + remove.group(0) + tests,
                   text=True, check=True)
    subprocess.run([exe], check=True, cwd=work)
