#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Check the bounded sampling of an IRQ-less USB controller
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
usbport = args.root / "drivers/usb/usbport"
port_source = (usbport / "usbport.c").read_text()
queue_source = (usbport / "queue.c").read_text()


def extract(source, name):
    match = re.search(r"(?ms)^(?:static\n)?(?:VOID|BOOLEAN)\n(?:NTAPI\n)?" + name +
                      r"\([^;{]*?\)\n\{.*?^\}\n", source)
    if not match:
        raise RuntimeError(f"{name} not found")
    return match.group(0)


stubs = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#define IN
#define NTAPI
#define VOID void
#define TRUE 1
#define FALSE 0
#define DPRINT(...) ((void)0)
#define DPRINT_CORE(...) ((void)0)
#define DPRINT_URB(...) ((void)0)
#define DISPATCH_LEVEL 2
#define USBPORT_FLAG_HC_POLLING 4
#define USBPORT_TRANSFER_TYPE_ISOCHRONOUS 0
#define USBPORT_TRANSFER_TYPE_CONTROL 1
#define USBPORT_TRANSFER_TYPE_BULK 2
#define USBPORT_TRANSFER_TYPE_INTERRUPT 3
#define USBPORT_DMA_DIRECTION_FROM_DEVICE 1
#define USBPORT_DMA_DIRECTION_TO_DEVICE 2
#define USBD_DEFAULT_PIPE_TRANSFER 8
#define USBD_TRANSFER_DIRECTION_IN 1
#define URB_FUNCTION_CONTROL_TRANSFER 8
#define ENDPOINT_FLAG_QUEUENE_EMPTY 1
#define TRANSFER_FLAG_ISO 1
#define KeFlushIoBuffers(mdl, read, dma) ((void)(mdl))
#define RtlCopyMemory memcpy
#define min(a, b) ((a) < (b) ? (a) : (b))
#define InterlockedDecrement(p) (--*(p))
#define InterlockedExchange(p, v) __sync_lock_test_and_set(p, v)
#define InterlockedExchangePointer(p, v) __sync_lock_test_and_set(p, (void *)(v))
#define InterlockedCompareExchange(p, v, c) __sync_val_compare_and_swap(p, c, v)
#define InterlockedCompareExchangePointer(p, v, c) \
    __sync_val_compare_and_swap(p, (void *)(c), (void *)(v))
typedef unsigned char BOOLEAN, KIRQL;
typedef int LONG;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef void *PVOID;
typedef unsigned char USB_DEFAULT_PIPE_SETUP_PACKET[8];
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef int KSPIN_LOCK, KDPC, KEVENT, *PKEVENT;
typedef ULONGLONG *PULONGLONG;
typedef ULONG *PULONG;
#define OUT
#define TRANSFER_FLAG_SPLITED 2
#define EVENT_INCREMENT 1
#define INVALIDATE_ENDPOINT_WORKER_DPC 2
#define USBPORT_MAX_DONE_TRANSFERS_PER_DPC 16
#define CONTAINING_RECORD(p, t, f) ((t *)((char *)(p) - offsetof(t, f)))
#define IsListEmpty(h) ((h)->Flink == (h))
static void RemoveEntryList(PLIST_ENTRY e) { e->Blink->Flink = e->Flink; e->Flink->Blink = e->Blink; }
static void RemoveHeadList(PLIST_ENTRY h) { RemoveEntryList(h->Flink); }
static void InsertTailList(PLIST_ENTRY h, PLIST_ENTRY e)
{ e->Flink = h; e->Blink = h->Blink; h->Blink->Flink = e; h->Blink = e; }
#define KeRaiseIrql(level, old) (*(old) = (level))
#define KeLowerIrql(old) ((void)(old))
#define KeAcquireSpinLock(l, old) (assert(!*(l)), *(l) = 1, *(old) = 0)
#define KeReleaseSpinLock(l, old) (assert(*(l)), *(l) = 0, (void)(old))
#define KeAcquireSpinLockAtDpcLevel(l) (assert(!*(l)), *(l) = 1)
#define KeReleaseSpinLockFromDpcLevel(l) (assert(*(l)), *(l) = 0)
#define KeSetEvent(e, i, w) ((void)(e))
static int queued_dpcs;
#define KeInsertQueueDpc(d, a, b) (queued_dpcs++)
#define USBPORT_DoneSplitTransfer(t) assert(0)
#define USBPORT_EndpointHasQueuedTransfers(f, e, c) FALSE
#define USBPORT_InvalidateEndpointHandler(f, e, t) assert(0)
typedef struct { ULONG Flags; LIST_ENTRY DoneTransferList, WorkerList;
    KSPIN_LOCK DoneTransferSpinLock, EndpointListSpinLock; KDPC WorkerRequestDpc, TransferFlushDpc;
    BOOLEAN DoneTransferFlushActive; volatile LONG FastPollActive;
    volatile PVOID FastPollTransfer; ULONGLONG FastPollResumeTime; }
    USBPORT_DEVICE_EXTENSION, *PUSBPORT_DEVICE_EXTENSION;
typedef struct { PUSBPORT_DEVICE_EXTENSION DeviceExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct { PDEVICE_OBJECT FdoDevice; ULONG Flags; KSPIN_LOCK EndpointSpinLock;
    struct { ULONG TransferType, Direction; } EndpointProperties; } USBPORT_ENDPOINT, *PUSBPORT_ENDPOINT;
typedef struct { int unused; } IRP, *PIRP;
typedef struct { ULONG TransferBufferLength, TransferFlags; unsigned char SetupPacket[8]; }
    USBPORT_TRANSFER_PARAMETERS, *PUSBPORT_TRANSFER_PARAMETERS;
typedef struct { ULONG Flags; PIRP Irp; PUSBPORT_ENDPOINT Endpoint; PDEVICE_OBJECT FdoDevice;
    USBPORT_TRANSFER_PARAMETERS TransferParameters; ULONG Direction; PVOID TransferBufferMDL;
    PKEVENT Event; LIST_ENTRY DoneLink, TransferLink; }
    USBPORT_TRANSFER, *PUSBPORT_TRANSFER;
typedef struct { LONG DeviceHandleLock; } USBPORT_DEVICE_HANDLE, *PUSBPORT_DEVICE_HANDLE;
typedef struct { struct { int Function; PVOID UsbdDeviceHandle; } UrbHeader;
    struct { ULONG TransferFlags, TransferBufferLength; PVOID TransferBuffer, TransferBufferMDL;
             struct { PVOID Reserved8[1]; } hca; unsigned char SetupPacket[8]; } UrbControlTransfer;
} URB, *PURB;

static USBPORT_DEVICE_EXTENSION ext = { .Flags = USBPORT_FLAG_HC_POLLING,
    .DoneTransferList = { &ext.DoneTransferList, &ext.DoneTransferList },
    .WorkerList = { &ext.WorkerList, &ext.WorkerList } };
static DEVICE_OBJECT fdo = { .DeviceExtension = &ext };
static USBPORT_ENDPOINT bulk = { .FdoDevice = &fdo,
    .EndpointProperties = { .TransferType = USBPORT_TRANSFER_TYPE_BULK } };
static USBPORT_DEVICE_HANDLE handle;
static IRP irp;
static KIRQL irql = DISPATCH_LEVEL;
static ULONGLONG now = 1000000000ull;  /* 100 ns units */
static ULONG stalled, polls, completed, poll_cost_us;
static BOOLEAN clock_stopped;
static KIRQL KeGetCurrentIrql(void) { return irql; }
static void KeStallExecutionProcessor(ULONG us) { if (!clock_stopped) now += us * 10; stalled += us; }
static ULONGLONG KeQueryInterruptTimePrecise(ULONGLONG *qpc) { *qpc = now; return now; }
static void USBPORT_PollMiniport(PDEVICE_OBJECT device);
static void USBPORT_DoneTransfer(PUSBPORT_TRANSFER transfer);
static void USBPORT_QueuePendingTransferIrp(PIRP item);
static void USBPORT_QueuePendingUrbToEndpoint(PUSBPORT_ENDPOINT endpoint, PURB urb)
{ (void)endpoint; (void)urb; }
static void USBPORT_FlushPendingTransfers(PUSBPORT_ENDPOINT endpoint) { (void)endpoint; }
/* The stream sampler has its own test. */
static BOOLEAN stream_device;
static int sampler_kicks, sampled_transfers;
static BOOLEAN USBPORT_BeginSampledTransfer(PUSBPORT_DEVICE_EXTENSION e, PUSBPORT_DEVICE_HANDLE h,
                                            PUSBPORT_TRANSFER t)
{ assert(e == &ext && h == &handle && t); sampled_transfers += stream_device; return stream_device; }
static void USBPORT_KickStreamSampler(PUSBPORT_DEVICE_EXTENSION e) { assert(e == &ext); sampler_kicks++; }
static void USBPORT_EndSampledTransfer(PUSBPORT_DEVICE_EXTENSION e, PUSBPORT_TRANSFER t)
{ assert(e == &ext && t); sampled_transfers -= stream_device; }
"""

defines = "".join(re.findall(r"(?m)^#define USBPORT_FAST_POLL_\w+.*\n",
                             port_source + (usbport / "usbport.h").read_text()))

model = r"""
/* The device finishes a phase phase_us after its submission. */
static PURB active_urb;
static PUSBPORT_TRANSFER active;
static ULONGLONG done_at;
static ULONG phase_us, phases_left, next_phase_us;

/* Freed objects lose their page, so any later access faults. */
static void *allocate(void)
{
    void *page = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(page != MAP_FAILED);
    return page;
}
static void release(void *page) { assert(!mprotect(page, 4096, PROT_NONE)); }

static void submit(ULONG length)
{
    active_urb = allocate();
    active = allocate();
    active->Irp = &irp;
    active->Endpoint = &bulk;
    active->FdoDevice = &fdo;
    active_urb->UrbHeader.UsbdDeviceHandle = &handle;
    active_urb->UrbControlTransfer.TransferBufferLength = length;
    active_urb->UrbControlTransfer.hca.Reserved8[0] = active;
    done_at = now + phase_us * 10;
    phases_left--;
    USBPORT_QueueTransferUrb(active_urb);
}

/* Completes like USBPORT_CompleteTransfer. */
static void complete(void)
{
    PUSBPORT_TRANSFER transfer = active;
    PURB urb = active_urb;

    active = NULL;
    USBPORT_EndFastPollTransfer(transfer);
    release(urb);
    completed++;
    if (next_phase_us)
        phase_us = next_phase_us;
    if (phases_left)
        submit(13);
    release(transfer);
}
static void USBPORT_DoneTransfer(PUSBPORT_TRANSFER transfer)
{
    assert(transfer == active);
    complete();
}

static BOOLEAN cancel_on_queue;
static void USBPORT_QueuePendingTransferIrp(PIRP item)
{
    assert(item == &irp);
    if (cancel_on_queue)
        complete();
}

static void reset(ULONG phases, ULONG us)
{
    now += 100000000;
    stalled = polls = completed = 0;
    phases_left = phases;
    phase_us = us;
    next_phase_us = 0;
    ext.DoneTransferFlushActive = FALSE;
    poll_cost_us = 2;
    assert(!ext.FastPollActive);
}
"""

submit_tests = r"""
static void USBPORT_PollMiniport(PDEVICE_OBJECT device)
{
    assert(device == &fdo);
    polls++;
    now += poll_cost_us * 10;
    if (active && now >= done_at && !active->DoneLink.Flink)
        InsertTailList(&ext.DoneTransferList, &active->DoneLink);
    USBPORT_FlushDoneTransfers(device);
}

static void test_submission(void)
{
    /* The whole BOT request ends inside the window of the first phase. */
    reset(3, 50);
    submit(31);
    assert(completed == 3 && !ext.FastPollTransfer && !ext.FastPollActive);
    assert(stalled <= 225);

    /* A slow transfer ends the window at its limit and stays outstanding. */
    reset(1, 100000);
    submit(4096);
    assert(completed == 0 && stalled <= 1000 && !ext.FastPollActive);
    assert(ext.FastPollTransfer == active);

    /* An unrelated submission must not be mistaken for a finished one. */
    now = done_at;
    USBPORT_PollMiniport(&fdo);
    assert(completed == 1 && !ext.FastPollTransfer);

    /* While another CPU owns the window, a submission is only tracked. */
    reset(1, 50);
    ext.FastPollActive = 1;
    submit(31);
    assert(polls == 0 && ext.FastPollTransfer == active);
    ext.FastPollActive = 0;
    now = done_at;
    USBPORT_PollMiniport(&fdo);

    /* A request cancelled while it is queued is gone before the window. */
    reset(1, 50);
    cancel_on_queue = TRUE;
    submit(31);
    cancel_on_queue = FALSE;
    assert(completed == 1 && polls == 0 && !ext.FastPollActive);

    /* Interrupt transfers and interrupt driven controllers never sample. */
    reset(1, 50);
    bulk.EndpointProperties.TransferType = USBPORT_TRANSFER_TYPE_INTERRUPT;
    submit(8);
    bulk.EndpointProperties.TransferType = USBPORT_TRANSFER_TYPE_BULK;
    assert(polls == 0);
    now = done_at;
    USBPORT_PollMiniport(&fdo);
    reset(1, 50);
    ext.Flags = 0;
    submit(31);
    ext.Flags = USBPORT_FLAG_HC_POLLING;
    assert(polls == 0);
    now = done_at;
    USBPORT_PollMiniport(&fdo);

    /* A submission to a stream device returns at once and wakes the sampler. */
    reset(1, 50);
    assert(sampler_kicks == 0);
    stream_device = TRUE;
    submit(31);
    assert(polls == 0 && stalled == 0 && !ext.FastPollTransfer && !ext.FastPollActive);
    assert(sampler_kicks == 1 && sampled_transfers == 1);
    now = done_at;
    USBPORT_PollMiniport(&fdo);
    assert(completed == 1 && sampled_transfers == 0);
    stream_device = FALSE;
}

/* Finishes the outstanding transfer from the controller timer. */
static ULONGLONG tick(void)
{
    ULONGLONG start;

    if (now < done_at)
        now = done_at;
    start = now;
    stalled = polls = completed = 0;
    USBPORT_PollMiniport(&fdo);
    assert(!ext.FastPollActive && !ext.DoneTransferFlushActive);
    return (now - start) / 10;
}

static void test_follow_up(void)
{
    ULONGLONG elapsed;

    /* The CSW is collected together with data that needed the timer. */
    reset(2, 5000);
    next_phase_us = 40;
    submit(65536);
    assert(completed == 0);
    tick();
    assert(completed == 2 && stalled <= 50 && !ext.FastPollTransfer);

    /* A slow follow-up costs one bounded window, then a longer pause. */
    reset(3, 5000);
    submit(65536);
    elapsed = tick();
    assert(completed == 1 && stalled <= 500 && elapsed <= 510);
    done_at = now;
    tick();
    assert(completed == 1 && stalled == 0);
    tick();
    assert(completed == 1);

    /* Nothing samples right after the window of a submission. */
    reset(2, 5000);
    next_phase_us = 40;
    submit(65536);
    done_at = now;
    tick();
    assert(completed == 1 && stalled == 0);
    tick();
    assert(completed == 1);

    /* Endless quick work cannot chain windows: the requeued flush only drains. */
    reset(1000, 5000);
    next_phase_us = 5;
    submit(65536);
    elapsed = tick();
    assert(completed > 1 && elapsed <= 510);
    done_at = now;
    assert(tick() <= 10 && stalled == 0);
    phases_left = 0;
    tick();

    /* Slow polls count towards the limit. */
    reset(1, 100000);
    poll_cost_us = 300;
    submit(4096);
    assert(polls <= 5);
    tick();

    /* A stopped clock cannot keep the window open. */
    reset(1, 100000);
    poll_cost_us = 0;
    clock_stopped = TRUE;
    submit(4096);
    clock_stopped = FALSE;
    assert(completed == 0 && stalled == 1000);
    tick();
}

int main(void)
{
    test_submission();
    test_follow_up();
    return 0;
}
"""

functions = "\n".join(extract(port_source, name) for name in (
    "USBPORT_BeginFastPoll", "USBPORT_EndFastPollTransfer", "USBPORT_StallFastPoll",
    "USBPORT_CloseFastPoll", "USBPORT_RunFastPoll", "USBPORT_BeginFollowUpPoll",
    "USBPORT_FlushDoneTransfers"))
queue_urb = extract(queue_source, "USBPORT_QueueTransferUrb")
# Completion must drop the identity before its callback can free or resubmit.
complete = extract(port_source, "USBPORT_CompleteTransfer")
assert complete.index("USBPORT_EndFastPollTransfer(Transfer);") < complete.index("IoCompleteRequest(Irp")
# A completion that relies on the polling CPU instead of a DPC must be on the list
# before it reads the flag, and the poll must drop the flag before it flushes.
poll = extract(port_source, "USBPORT_PollMiniport")
steps = ("PollFlushesDone = TRUE", "Packet->PollController(", "PollFlushesDone = FALSE",
         "KeReleaseSpinLock(&FdoExtension->MiniportSpinLock", "USBPORT_FlushDoneTransfers(FdoDevice)")
assert sorted(steps, key=poll.index) == list(steps)
queue_done = extract(port_source, "USBPORT_QueueDoneTransfer")
steps = ("ExInterlockedInsertTailList(", "if (FdoExtension->PollFlushesDone)", "KeInsertQueueDpc(")
assert sorted(steps, key=queue_done.index) == list(steps)
cleanup = extract(port_source, "USBPORT_CleanupTransferOnBadUrb")
assert cleanup.index("USBPORT_EndFastPollTransfer(Transfer);") < cleanup.index("ExFreePoolWithTag(Transfer")

with tempfile.TemporaryDirectory() as work:
    exe = str(Path(work) / "usbport-fast-poll")
    subprocess.run([args.cc, "-std=gnu99", "-g", "-Werror", "-x", "c", "-", "-o", exe],
                   input=stubs + defines + functions + queue_urb + model + submit_tests,
                   text=True, check=True)
    subprocess.run([exe], check=True, cwd=work)
