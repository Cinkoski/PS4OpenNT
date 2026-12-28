#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Run the USBPORT stream sampler against a threaded device model
# COPYRIGHT:   Copyright 2026 LiberNT contributors
import argparse
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
source = (args.root / "drivers/usb/usbport/sampler.c").read_text()
source = "\n".join(line for line in source.splitlines() if not line.startswith("#include")) + "\n"

fixture = r"""
#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define IN
#define NTAPI
#define VOID void
#define ASSERT assert
#define PASSIVE_LEVEL 0
#define KeGetCurrentIrql() PASSIVE_LEVEL
#define USBPORT_FLAG_HC_POLLING 4
#define USBPORT_TMFLAG_HC_SUSPENDED 2
#define USBPORT_TRANSFER_TYPE_BULK 2
#define TRANSFER_FLAG_SAMPLED 0x20000
#define USB_PORT_TAG 0
#define NonPagedPool 0
#define EVENT_INCREMENT 1
#define LOW_REALTIME_PRIORITY 16
#define THREAD_ALL_ACCESS 0
#define STATUS_SUCCESS 0
#define STATUS_INSUFFICIENT_RESOURCES (-1)
#define NT_SUCCESS(s) ((s) >= 0)
#define TRUE 1
#define FALSE 0
#define Executive 0
#define KernelMode 0
#define SynchronizationEvent 1
typedef unsigned char BOOLEAN;
typedef int LONG, NTSTATUS;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef void *PVOID;
typedef pthread_t *HANDLE;
typedef struct { pthread_mutex_t lock; pthread_cond_t cond; int set; } KEVENT;
typedef struct { int unused; } KSEMAPHORE;
typedef struct _USBPORT_STREAM_SAMPLER *PUSBPORT_STREAM_SAMPLER;
typedef struct { ULONG Flags, TimerFlags; KSEMAPHORE DeviceSemaphore;
    struct { PUSBPORT_STREAM_SAMPLER StreamSampler; } Aux; } USBPORT_DEVICE_EXTENSION, *PUSBPORT_DEVICE_EXTENSION;
typedef struct { PUSBPORT_DEVICE_EXTENSION DeviceExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct { volatile LONG StreamPipeCount; } USBPORT_DEVICE_HANDLE, *PUSBPORT_DEVICE_HANDLE;
typedef struct { struct { ULONG TransferType; } EndpointProperties; } USBPORT_ENDPOINT, *PUSBPORT_ENDPOINT;
typedef struct { ULONG Flags; PUSBPORT_ENDPOINT Endpoint; } USBPORT_TRANSFER, *PUSBPORT_TRANSFER;
#define InterlockedExchange(p, v) __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST)
#define InterlockedExchangePointer(p, v) __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST)
#define InterlockedCompareExchange(p, v, c) __sync_val_compare_and_swap(p, c, v)
#define InterlockedIncrement(p) __sync_add_and_fetch(p, 1)
#define InterlockedDecrement(p) __sync_sub_and_fetch(p, 1)
#define InterlockedOr(p, v) __sync_fetch_and_or(p, v)
#define InterlockedAnd(p, v) __sync_fetch_and_and(p, v)
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define ExAllocatePoolWithTag(t, n, g) malloc(n)
#define ExFreePoolWithTag(p, g) free(p)
#define KeGetCurrentThread() 0
#define KeSetPriorityThread(t, p) ((void)0)
#define KeReleaseSemaphore(s, a, b, c) ((void)0)
#define PsTerminateSystemThread(s) return
static void KeInitializeEvent(KEVENT *e, int type, int state)
{ (void)type; pthread_mutex_init(&e->lock, NULL); pthread_cond_init(&e->cond, NULL); e->set = state; }
static void KeSetEvent(KEVENT *e, int i, int w)
{ (void)i; (void)w; pthread_mutex_lock(&e->lock); e->set = 1; pthread_cond_signal(&e->cond); pthread_mutex_unlock(&e->lock); }
static void KeClearEvent(KEVENT *e) { pthread_mutex_lock(&e->lock); e->set = 0; pthread_mutex_unlock(&e->lock); }
static volatile int sleeps, polls;
static void wait_event(KEVENT *e)
{ sleeps++; pthread_mutex_lock(&e->lock); while (!e->set) pthread_cond_wait(&e->cond, &e->lock);
  e->set = 0; pthread_mutex_unlock(&e->lock); }
#define WAIT(o) _Generic((o), KEVENT *: wait_event, KSEMAPHORE *: wait_semaphore)(o)
static void wait_semaphore(KSEMAPHORE *s) { (void)s; }
#define KeWaitForSingleObject(o, r, m, a, t) WAIT(o)
static ULONGLONG KeQueryInterruptTimePrecise(ULONGLONG *counter)
{ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
  return *counter = t.tv_sec * 10000000ull + t.tv_nsec / 100; }
static void KeStallExecutionProcessor(ULONG us) { usleep(us); }
static void (*thread_routine)(PVOID);
static void *thread_main(void *context) { thread_routine(context); return NULL; }
static int no_thread;
static NTSTATUS PsCreateSystemThread(HANDLE *handle, int access, void *a, void *b, void *c,
                                     void (*routine)(PVOID), PVOID context)
{ (void)access; (void)a; (void)b; (void)c; if (no_thread) return -1; thread_routine = routine;
  *handle = malloc(sizeof(pthread_t)); return pthread_create(*handle, NULL, thread_main, context) ? -1 : 0; }
static void ZwWaitForSingleObject(HANDLE h, int a, void *t) { (void)a; (void)t; pthread_join(*h, NULL); }
static void ZwClose(HANDLE h) { free(h); }
/* The driver's timing counters are left out. */
#define UsbPerfNow() ((ULONGLONG)1)
#define UsbPerfEnd(id, start) usb_perf_end(start)
static ULONGLONG usb_perf_end(ULONGLONG start) { return start; }
static void USBPORT_PollMiniport(PDEVICE_OBJECT device);
"""

tests = r"""
#define DEPTH 32
static USBPORT_DEVICE_EXTENSION ext = { .Flags = USBPORT_FLAG_HC_POLLING };
static DEVICE_OBJECT fdo = { &ext };
static USBPORT_DEVICE_HANDLE streams = { 3 }, plain;
static USBPORT_ENDPOINT bulk = { { USBPORT_TRANSFER_TYPE_BULK } }, control = { { 1 } };
static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static PUSBPORT_TRANSFER queue[DEPTH];
static volatile int queued, done, hold;

static void USBPORT_PollMiniport(PDEVICE_OBJECT device)
{
    PUSBPORT_TRANSFER batch[DEPTH];
    int count = 0;

    assert(device == &fdo);
    InterlockedIncrement(&polls);
    pthread_mutex_lock(&queue_lock);
    while (!hold && queued)
        batch[count++] = queue[--queued];
    pthread_mutex_unlock(&queue_lock);
    while (count--)
    {
        USBPORT_EndSampledTransfer(&ext, batch[count]);
        assert(!(batch[count]->Flags & TRANSFER_FLAG_SAMPLED));
        /* A second end of the same transfer must not count again. */
        USBPORT_EndSampledTransfer(&ext, batch[count]);
        free(batch[count]);
        InterlockedIncrement(&done);
    }
}

static int submit(PUSBPORT_DEVICE_HANDLE device, PUSBPORT_ENDPOINT endpoint)
{
    PUSBPORT_TRANSFER transfer = calloc(1, sizeof(*transfer));

    transfer->Endpoint = endpoint;
    if (!USBPORT_BeginSampledTransfer(&ext, device, transfer))
    {
        free(transfer);
        return 0;
    }
    pthread_mutex_lock(&queue_lock);
    queue[queued++] = transfer;
    pthread_mutex_unlock(&queue_lock);
    USBPORT_KickStreamSampler(&ext);
    return 1;
}

static void wait_done(int target)
{
    for (int i = 0; done != target; i++) { assert(i < 200000); usleep(50); }
}

int main(void)
{
    int target = 0, before;

    /* An interrupting controller and a missing thread. */
    ext.Flags = 0;
    assert(!USBPORT_StartStreamSampler(&fdo) && !ext.Aux.StreamSampler);
    ext.Flags = USBPORT_FLAG_HC_POLLING;
    assert(!submit(&streams, &bulk));
    no_thread = 1;
    assert(USBPORT_StartStreamSampler(&fdo) < 0);
    USBPORT_StopStreamSampler(&fdo);
    no_thread = 0;

    assert(!USBPORT_StartStreamSampler(&fdo) && !USBPORT_StartStreamSampler(&fdo));
    assert(!submit(&plain, &bulk) && !submit(&streams, &control));

    /* Every batch completes although nothing but the sampler polls. */
    for (int round = 0; round < 3000; round++)
    {
        for (int i = 0; i <= round % DEPTH; i++, target++)
            assert(submit(&streams, &bulk));
        if (round % 7 == 0)
            usleep(round % 300);
        wait_done(target);
    }
    assert(!ext.Aux.StreamSampler->Outstanding);

    /* A silent device sends the sampler to sleep, the timer finds the
     * completion, and the sampler returns for the transfers that remain. */
    hold = 1;
    target += submit(&streams, &bulk);
    usleep(100000);
    before = polls;
    usleep(50000);
    assert(polls == before);
    hold = 0;
    USBPORT_PollMiniport(&fdo);
    assert(done == target);

    /* The sampler keeps off a suspended controller. */
    ext.TimerFlags = USBPORT_TMFLAG_HC_SUSPENDED;
    usleep(10000);
    before = polls;
    assert(submit(&streams, &bulk));
    usleep(20000);
    assert(polls == before);
    ext.TimerFlags = 0;
    target += 1 + submit(&streams, &bulk);
    wait_done(target);

    /* The thread ends with work outstanding and can start again. */
    hold = 1;
    target += submit(&streams, &bulk);
    USBPORT_StopStreamSampler(&fdo);
    USBPORT_StopStreamSampler(&fdo);
    hold = 0;
    assert(!USBPORT_StartStreamSampler(&fdo));
    wait_done(target);
    assert(sleeps > 0);
    USBPORT_FreeStreamSampler(&fdo);
    assert(!ext.Aux.StreamSampler);
    return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="usbport-sampler-") as directory:
    path = Path(directory)
    (path / "test.c").write_text(fixture + source + tests)
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O2", "-g", "-pthread", "-fno-strict-aliasing",
                    "-fsanitize=undefined", "-fsanitize-undefined-trap-on-error",
                    str(path / "test.c"), "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True, timeout=120)
print("USBPORT stream sampler tests passed")
