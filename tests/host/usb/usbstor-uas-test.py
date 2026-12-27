#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Run the UAS transport of USBSTOR against a simulated device
# COPYRIGHT:   Copyright 2026 PS4OpenNT contributors

import argparse
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

driver = args.root / "drivers/usb/usbstor"
header = (driver / "uas.h").read_text()
source = "\n".join(line for line in (driver / "uas.c").read_text().splitlines()
                   if not line.startswith("#include"))

fixture = r"""
#define _GNU_SOURCE
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <uchar.h>

/* A small kernel. All waits run the simulated device or, with threads, poll. */
#define NTAPI
#define IN
#define OUT
#define VOID void
#define TRUE 1
#define FALSE 0
#define ASSERT assert
#define DPRINT(...) ((void)0)
#define DPRINT1(...) debug_print(__VA_ARGS__)
#define UNREFERENCED_PARAMETER(p) ((void)(p))
#define C_ASSERT(e) _Static_assert(e, #e)
#define CONTAINING_RECORD(a, t, f) ((t *)((char *)(a) - offsetof(t, f)))
#define FIELD_OFFSET(t, f) offsetof(t, f)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define NT_SUCCESS(s) ((s) >= 0)
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define RtlCopyMemory(d, s, n) memcpy(d, s, n)
typedef uint8_t UCHAR, *PUCHAR, BOOLEAN;
typedef uint16_t USHORT, *PUSHORT;
typedef uint32_t ULONG, *PULONG;
typedef int32_t LONG, NTSTATUS;
typedef uint64_t ULONGLONG;
typedef int64_t LONGLONG;
typedef uintptr_t ULONG_PTR;
typedef void *PVOID, *HANDLE, *USBD_PIPE_HANDLE, *USBD_HANDLE, *USBD_CONFIGURATION_HANDLE;
typedef int KIRQL;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER, PHYSICAL_ADDRESS;
typedef struct LE { struct LE *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
typedef pthread_mutex_t KSPIN_LOCK;
typedef struct { int Signaled; } KEVENT, *PKEVENT;
enum { STATUS_SUCCESS = 0, STATUS_PENDING = 0x103, STATUS_MORE_PROCESSING_REQUIRED = 0x116,
       STATUS_BUFFER_OVERFLOW = -100, STATUS_CANCELLED, STATUS_IO_TIMEOUT, STATUS_IO_DEVICE_ERROR,
       STATUS_INSUFFICIENT_RESOURCES, STATUS_DEVICE_NOT_CONNECTED, STATUS_DEVICE_DOES_NOT_EXIST,
       STATUS_DEVICE_CONFIGURATION_ERROR, STATUS_NOT_SUPPORTED, STATUS_DEVICE_GONE_URB };
enum { NonPagedPool, Executive = 0, KernelMode = 0, NotificationEvent = 0, IO_NO_INCREMENT = 0,
       CriticalWorkQueue = 0, PASSIVE_LEVEL = 0, PAGE_SIZE = 4096 };
#define KeGetCurrentIrql() PASSIVE_LEVEL

static int verbose;
static void debug_print(const char *format, ...)
{
    __builtin_va_list list;
    __builtin_va_start(list, format);
    if (verbose)
        vprintf(format, list);
    __builtin_va_end(list);
}

#define LOAD(x) __atomic_load_n(&(x), __ATOMIC_SEQ_CST)
#define STORE(x, v) __atomic_store_n(&(x), v, __ATOMIC_SEQ_CST)
#define ADD(x, v) __atomic_add_fetch(&(x), v, __ATOMIC_SEQ_CST)

static int threaded;
static __thread int locks_held;
static void KeInitializeSpinLock(KSPIN_LOCK *l) { pthread_mutex_init(l, NULL); }
static void KeAcquireSpinLock(KSPIN_LOCK *l, KIRQL *o)
{
    assert(!locks_held++);              /* also finds recursion */
    pthread_mutex_lock(l);
    *o = 0;
}
static void KeReleaseSpinLock(KSPIN_LOCK *l, KIRQL o)
{
    (void)o;
    pthread_mutex_unlock(l);
    assert(!--locks_held);
}

static void InitializeListHead(PLIST_ENTRY h) { h->Flink = h->Blink = h; }
static bool IsListEmpty(PLIST_ENTRY h) { return h->Flink == h; }
static void RemoveEntryList(PLIST_ENTRY e) { e->Blink->Flink = e->Flink; e->Flink->Blink = e->Blink; }
static void InsertHeadList(PLIST_ENTRY h, PLIST_ENTRY e)
{
    e->Flink = h->Flink; e->Blink = h; h->Flink->Blink = e; h->Flink = e;
}
static void InsertTailList(PLIST_ENTRY h, PLIST_ENTRY e) { InsertHeadList(h->Blink, e); }
static PLIST_ENTRY RemoveHeadList(PLIST_ENTRY h) { PLIST_ENTRY e = h->Flink; RemoveEntryList(e); return e; }

/* memory */
static int allocations, fail_allocation = -1;
static void *allocate(size_t size)
{
    if (fail_allocation >= 0 && fail_allocation-- == 0)
        return NULL;
    ADD(allocations, 1);
    return calloc(1, size);
}
static void release(void *p) { assert(p); ADD(allocations, -1); free(p); }
#define AllocateItem(t, n) allocate(n)
#define FreeItem release
#define MmAllocateContiguousMemory(n, h) ((void)(h), allocate(n))
#define MmFreeContiguousMemory release

typedef struct { char *Va; ULONG Length, Capacity; } MDL, *PMDL;
#define MmGetMdlVirtualAddress(m) ((PVOID)(m)->Va)
#define MmBuildMdlForNonPagedPool(m) ((void)(m))
#define MmPrepareMdlForReuse(m) ((void)(m))
static PMDL IoAllocateMdl(PVOID va, ULONG length, int a, int b, void *c)
{
    PMDL m = allocate(sizeof(*m));
    (void)a; (void)b; (void)c;
    if (m) *m = (MDL){ va, length, length };
    return m;
}
#define IoFreeMdl release
static void IoBuildPartialMdl(PMDL s, PMDL t, PVOID va, ULONG length)
{
    assert((char *)va >= s->Va && (char *)va + length <= s->Va + s->Length && length <= t->Capacity);
    t->Va = va; t->Length = length;
}

/* IRPs */
typedef struct DO { void *DeviceExtension; UCHAR StackSize; } DEVICE_OBJECT, *PDEVICE_OBJECT;
struct IRP;
typedef void DRIVER_CANCEL(PDEVICE_OBJECT, struct IRP *);
typedef NTSTATUS IO_COMPLETION_ROUTINE(PDEVICE_OBJECT, struct IRP *, PVOID);
typedef struct {
    UCHAR Length_, Function, SrbStatus, ScsiStatus, QueueAction, CdbLength, SenseInfoBufferLength;
    USHORT Length;
    ULONG SrbFlags, DataTransferLength, TimeOutValue, QueueSortKey;
    PVOID DataBuffer, SenseInfoBuffer;
    UCHAR Cdb[16];
} SCSI_REQUEST_BLOCK, *PSCSI_REQUEST_BLOCK;
typedef struct {
    UCHAR MajorFunction;
    PDEVICE_OBJECT DeviceObject;
    struct { struct { PSCSI_REQUEST_BLOCK Srb; } Scsi; struct { ULONG IoControlCode; } DeviceIoControl;
             struct { PVOID Argument1; } Others; } Parameters;
    IO_COMPLETION_ROUTINE *Routine;
    PVOID Context;
} IO_STACK_LOCATION, *PIO_STACK_LOCATION;
typedef struct IRP {
    struct { NTSTATUS Status; ULONG Information; } IoStatus;
    PMDL MdlAddress;
    int Cancel, CancelIrql, Current, Count;
    DRIVER_CANCEL *CancelRoutine;
    struct { struct { LIST_ENTRY ListEntry; PVOID DriverContext[4]; } Overlay; } Tail;
    IO_STACK_LOCATION Stack[3];
    int completed;
} IRP, *PIRP;
enum { IRP_MJ_SCSI = 15, IRP_MJ_INTERNAL_DEVICE_CONTROL = 15, IOCTL_INTERNAL_USB_SUBMIT_URB = 1,
       IOCTL_INTERNAL_USB_RESET_PORT = 2 };
static pthread_mutex_t cancel_lock = PTHREAD_MUTEX_INITIALIZER;
static PIRP IoAllocateIrp(int n, int q)
{
    PIRP i = allocate(sizeof(*i));
    (void)q;
    if (i) { i->Current = i->Count = n; }
    return i;
}
#define IoFreeIrp release
static void IoReuseIrp(PIRP i, NTSTATUS s)
{
    int n = i->Count;
    assert(!i->CancelRoutine);
    memset(i, 0, sizeof(*i));
    i->Current = i->Count = n;
    i->IoStatus.Status = s;
}
#define IoGetCurrentIrpStackLocation(i) (&(i)->Stack[(i)->Current])
#define IoGetNextIrpStackLocation(i) (&(i)->Stack[(i)->Current - 1])
#define IoSetNextIrpStackLocation(i) ((void)(i)->Current--)
#define IoSetCompletionRoutine(i, r, c, s, e, x) \
    (IoGetNextIrpStackLocation(i)->Routine = (r), IoGetNextIrpStackLocation(i)->Context = (c))
#define IoMarkIrpPending(i) ((void)(i))
#define IoSetCancelRoutine(i, r) __atomic_exchange_n(&(i)->CancelRoutine, r, __ATOMIC_SEQ_CST)
#define IoReleaseCancelSpinLock(q) ((void)(q), pthread_mutex_unlock(&cancel_lock))
static bool IoCancelIrp(PIRP i)
{
    DRIVER_CANCEL *r;
    assert(!locks_held);
    pthread_mutex_lock(&cancel_lock);
    STORE(i->Cancel, 1);
    r = IoSetCancelRoutine(i, NULL);
    if (!r) { pthread_mutex_unlock(&cancel_lock); return false; }
    r(IoGetCurrentIrpStackLocation(i)->DeviceObject, i);
    return true;
}
static void IoCompleteRequest(PIRP i, int b)
{
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(i);
    (void)b;
    assert(!locks_held && !i->CancelRoutine);
    i->Current++;
    if (s->Routine) s->Routine(NULL, i, s->Context);
}

/* events, timers and work items */
static ULONGLONG now = 100000000000ULL;
static void world_step(void);
static void KeInitializeEvent(PKEVENT e, int t, int s) { (void)t; STORE(e->Signaled, s); }
static void KeSetEvent(PKEVENT e, int i, int w) { (void)i; (void)w; STORE(e->Signaled, 1); }
#define KeClearEvent(e) STORE((e)->Signaled, 0)
#define KeQueryInterruptTime() LOAD(now)
static void KeWaitForSingleObject(void *o, int a, int b, int c, LARGE_INTEGER *t)
{
    PKEVENT e = o;
    ULONGLONG end = LOAD(now) + (t ? -t->QuadPart : 0);
    unsigned spins = 0;
    (void)a; (void)b; (void)c;
    assert(!locks_held);
    while (!LOAD(e->Signaled) && !(t && LOAD(now) >= end))
    {
        if (threaded) usleep(20); else world_step();
        assert(++spins < 20000000);         /* a hang */
    }
}
typedef struct KDPC { void (*Routine)(struct KDPC *, PVOID, PVOID, PVOID); PVOID Context; } KDPC, *PKDPC;
typedef struct { int Armed; ULONGLONG Due; PKDPC Dpc; } KTIMER;
typedef void KDEFERRED_ROUTINE(PKDPC, PVOID, PVOID, PVOID);
static pthread_mutex_t timer_lock = PTHREAD_MUTEX_INITIALIZER;
static KTIMER *timer;                       /* the driver has only one */
static int dpc_running;
#define KeInitializeTimer(t) ((t)->Armed = 0)
#define KeInitializeDpc(d, r, c) ((d)->Routine = (r), (d)->Context = (c))
static void KeSetTimer(KTIMER *t, LARGE_INTEGER due, PKDPC d)
{
    assert(due.QuadPart < 0);
    pthread_mutex_lock(&timer_lock);
    t->Armed = 1; t->Due = LOAD(now) - due.QuadPart; t->Dpc = d; timer = t;
    pthread_mutex_unlock(&timer_lock);
}
static void KeCancelTimer(KTIMER *t)
{
    pthread_mutex_lock(&timer_lock);
    t->Armed = 0;
    if (timer == t) timer = NULL;
    pthread_mutex_unlock(&timer_lock);
}
#define KeRemoveQueueDpc(d) ((void)(d))
static void KeFlushQueuedDpcs(void) { while (LOAD(dpc_running)) usleep(10); }
static void run_timer(void)
{
    PKDPC d = NULL;
    pthread_mutex_lock(&timer_lock);
    if (timer && timer->Armed && timer->Due <= LOAD(now))
    {
        d = timer->Dpc; timer->Armed = 0; STORE(dpc_running, 1);
    }
    pthread_mutex_unlock(&timer_lock);
    if (d) { d->Routine(d, d->Context, NULL, NULL); STORE(dpc_running, 0); }
}
typedef void IO_WORKITEM_ROUTINE(PDEVICE_OBJECT, PVOID);
typedef struct { IO_WORKITEM_ROUTINE *Routine; PVOID Context; int Queued; } *PIO_WORKITEM;
static PIO_WORKITEM work;
static int recoveries;
#define IoAllocateWorkItem(d) ((PIO_WORKITEM)allocate(sizeof(*(PIO_WORKITEM)0)))
#define IoFreeWorkItem(w) release(w)
static void IoQueueWorkItem(PIO_WORKITEM w, IO_WORKITEM_ROUTINE *r, int q, PVOID c)
{
    (void)q;
    assert(!LOAD(work));
    w->Routine = r; w->Context = c;
    ADD(recoveries, 1);
    STORE(work, w);
}
static void run_work(void)
{
    PIO_WORKITEM w = __atomic_exchange_n(&work, NULL, __ATOMIC_SEQ_CST);
    if (w) w->Routine(NULL, w->Context);
}

/* USB and SCSI definitions */
struct _URB_HEADER { USHORT Length, Function; };
struct _URB_BULK_OR_INTERRUPT_TRANSFER { struct _URB_HEADER Hdr; USBD_PIPE_HANDLE PipeHandle;
    ULONG TransferFlags, TransferBufferLength; PMDL TransferBufferMDL; };
typedef struct { USHORT MaximumPacketSize; UCHAR EndpointAddress; int PipeType; USBD_PIPE_HANDLE PipeHandle;
    ULONG MaximumTransferSize; } USBD_PIPE_INFORMATION;
typedef struct { USHORT Length; UCHAR InterfaceNumber, AlternateSetting; ULONG NumberOfPipes;
    USBD_PIPE_INFORMATION Pipes[1]; } USBD_INTERFACE_INFORMATION, *PUSBD_INTERFACE_INFORMATION;
struct _URB_SELECT_INTERFACE { struct _URB_HEADER Hdr; USBD_CONFIGURATION_HANDLE ConfigurationHandle;
    USBD_INTERFACE_INFORMATION Interface; };
typedef struct { USBD_PIPE_HANDLE PipeHandle; ULONG StreamID; } USBD_STREAM_INFORMATION, *PUSBD_STREAM_INFORMATION;
struct _URB_OPEN_STATIC_STREAMS { struct _URB_HEADER Hdr; USBD_PIPE_HANDLE PipeHandle; ULONG NumberOfStreams;
    USHORT StreamInfoVersion, StreamInfoSize; PUSBD_STREAM_INFORMATION Streams; };
typedef union { struct _URB_HEADER UrbHeader; struct _URB_SELECT_INTERFACE UrbSelectInterface;
    struct _URB_OPEN_STATIC_STREAMS UrbOpenStaticStreams; } URB, *PURB;
enum { URB_FUNCTION_SELECT_INTERFACE = 1, URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER = 9,
       URB_FUNCTION_OPEN_STATIC_STREAMS = 0x35, URB_OPEN_STATIC_STREAMS_VERSION_100 = 0x100,
       USBD_TRANSFER_DIRECTION_OUT = 0, USBD_TRANSFER_DIRECTION_IN = 1, USBD_SHORT_TRANSFER_OK = 2,
       UsbdPipeTypeBulk = 2, USB_INTERFACE_DESCRIPTOR_TYPE = 4, USB_ENDPOINT_DESCRIPTOR_TYPE = 5,
       USB_ENDPOINT_TYPE_MASK = 3, USB_ENDPOINT_TYPE_BULK = 2, USB_DEVICE_CLASS_STORAGE = 8,
       USB_SUBCLASS_SCSI = 6, USB_PROTOCOL_UAS = 0x62 };
#define USB_ENDPOINT_DIRECTION_IN(a) ((a) & 0x80)
typedef struct __attribute__((packed)) { UCHAR bLength, bDescriptorType; USHORT wTotalLength; UCHAR bNumInterfaces,
    bConfigurationValue, iConfiguration, bmAttributes, MaxPower; } *PUSB_CONFIGURATION_DESCRIPTOR;
typedef struct __attribute__((packed)) { UCHAR bLength, bDescriptorType, bInterfaceNumber, bAlternateSetting,
    bNumEndpoints, bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol, iInterface; }
    USB_INTERFACE_DESCRIPTOR, *PUSB_INTERFACE_DESCRIPTOR;
typedef struct __attribute__((packed)) { UCHAR bLength, bDescriptorType, bEndpointAddress, bmAttributes;
    USHORT wMaxPacketSize; UCHAR bInterval; } USB_ENDPOINT_DESCRIPTOR, *PUSB_ENDPOINT_DESCRIPTOR;
enum { SRB_FUNCTION_EXECUTE_SCSI = 0, SRB_STATUS_PENDING = 0, SRB_STATUS_SUCCESS = 1, SRB_STATUS_ABORTED = 2,
       SRB_STATUS_ERROR = 4, SRB_STATUS_NO_DEVICE = 8, SRB_STATUS_TIMEOUT = 9, SRB_STATUS_BUS_RESET = 0xE,
       SRB_STATUS_DATA_OVERRUN = 0x12, SRB_STATUS_AUTOSENSE_VALID = 0x80,
       SRB_FLAGS_QUEUE_ACTION_ENABLE = 2, SRB_FLAGS_DISABLE_AUTOSENSE = 0x20, SRB_FLAGS_DATA_IN = 0x40,
       SRB_FLAGS_DATA_OUT = 0x80, SRB_FLAGS_UNSPECIFIED_DIRECTION = 0xC0,
       SRB_SIMPLE_TAG_REQUEST = 0x20, SRB_HEAD_OF_QUEUE_TAG_REQUEST, SRB_ORDERED_QUEUE_TAG_REQUEST,
       SCSISTAT_GOOD = 0, SCSISTAT_CHECK_CONDITION = 2, SCSISTAT_BUSY = 8, SCSISTAT_QUEUE_FULL = 0x28,
       SCSIOP_TEST_UNIT_READY = 0, SCSIOP_READ6 = 8, SCSIOP_WRITE6 = 0xA, SCSIOP_INQUIRY = 0x12, SCSIOP_READ = 0x28,
       SCSIOP_WRITE = 0x2A, SCSIOP_SYNC = 0x35, SCSIOP_READ12 = 0xA8, SCSIOP_WRITE12 = 0xAA, SCSIOP_READ16 = 0x88,
       SCSIOP_WRITE16 = 0x8A, INQUIRYDATABUFFERSIZE = 36 };
#define SRB_STATUS(s) ((s) & 0x3F)

/* registry */
typedef struct { USHORT Length, MaximumLength; const char16_t *Buffer; } UNICODE_STRING, *PUNICODE_STRING;
#define RTL_CONSTANT_STRING(s) { 0, 0, (const char16_t *)s }
typedef struct { PUNICODE_STRING Name; } OBJECT_ATTRIBUTES;
typedef struct { ULONG TitleIndex, Type, DataLength; UCHAR Data[1]; } KEY_VALUE_PARTIAL_INFORMATION,
    *PKEY_VALUE_PARTIAL_INFORMATION;
enum { OBJ_CASE_INSENSITIVE, OBJ_KERNEL_HANDLE, KEY_READ, KeyValuePartialInformation, REG_DWORD = 4 };
#define InitializeObjectAttributes(o, n, f, r, s) ((void)(r), (o)->Name = (n))
static int reg_keys, open_keys;
static ULONG reg_type, reg_length, reg_data;
static NTSTATUS ZwOpenKey(HANDLE *h, int a, OBJECT_ATTRIBUTES *o)
{
    (void)a; (void)o;
    if (open_keys >= reg_keys) return -1;
    *h = &open_keys; open_keys++;
    return 0;
}
static void ZwClose(HANDLE h) { assert(h == &open_keys); open_keys--; }
static NTSTATUS ZwQueryValueKey(HANDLE h, PUNICODE_STRING n, int c, PKEY_VALUE_PARTIAL_INFORMATION v, ULONG l, ULONG *r)
{
    (void)h; (void)n; (void)c; (void)r;
    if (!reg_length || offsetof(KEY_VALUE_PARTIAL_INFORMATION, Data) + reg_length > l) return -1;
    v->Type = reg_type; v->DataLength = reg_length;
    memcpy(v->Data, &reg_data, reg_length);
    return 0;
}
static struct { BOOLEAN SafeBootMode; } shared_user_data, *SharedUserData = &shared_user_data;

/* the driver around the transport */
typedef struct { BOOLEAN IsFDO; } USBSTOR_COMMON_DEVICE_EXTENSION, *PUSBSTOR_COMMON_DEVICE_EXTENSION;
typedef struct { USBSTOR_COMMON_DEVICE_EXTENSION Common; PDEVICE_OBJECT FunctionalDeviceObject, LowerDeviceObject;
    PUSB_CONFIGURATION_DESCRIPTOR ConfigurationDescriptor; PUSBD_INTERFACE_INFORMATION InterfaceInformation;
    USBD_CONFIGURATION_HANDLE ConfigurationHandle; ULONG MaxTransferLength; USBD_HANDLE UsbdHandle;
    struct _USBSTOR_UAS *Uas; } FDO_DEVICE_EXTENSION, *PFDO_DEVICE_EXTENSION;
typedef struct { USBSTOR_COMMON_DEVICE_EXTENSION Common; PDEVICE_OBJECT LowerDeviceObject; } PDO_DEVICE_EXTENSION,
    *PPDO_DEVICE_EXTENSION;
static BOOLEAN USBSTOR_UasSubmit(PFDO_DEVICE_EXTENSION, PIRP, UCHAR);
static void USBSTOR_UasStop(PFDO_DEVICE_EXTENSION);
static NTSTATUS USBSTOR_SyncUrbRequest(PDEVICE_OBJECT, PURB);
static NTSTATUS USBSTOR_SyncInternalRequest(PDEVICE_OBJECT, ULONG, PVOID);
static NTSTATUS USBSTOR_GetPipeHandles(PFDO_DEVICE_EXTENSION);
static BOOLEAN USBSTOR_QueueAddIrp(PDEVICE_OBJECT, PIRP);
static void IoStartPacket(PDEVICE_OBJECT, PIRP, ULONG *, PVOID);
static NTSTATUS IoCallDriver(PDEVICE_OBJECT, PIRP);
static int GUID_USB_CAPABILITY_STATIC_STREAMS;
static USHORT controller_streams;
static NTSTATUS USBD_QueryUsbCapability(USBD_HANDLE h, int *g, ULONG n, PUCHAR p, void *r)
{
    (void)h; (void)g; (void)r; assert(n == 2);
    if (!controller_streams) return STATUS_NOT_SUPPORTED;
    memcpy(p, &controller_streams, 2);
    return 0;
}
"""

tests = r"""
/* ---------------------------------------------------------------- device */

#define BLOCK 512
#define BLOCKS 4096
enum { PIPE_BOT = 0x1000, PIPE_UAS = 0x2000, PIPE_STREAM = 0x3000 };
enum { F_NONE, F_CHECK, F_UNDERRUN, F_SHORT, F_QUEUE_FULL, F_BUSY, F_STALL, F_LOST, F_BAD_IU, F_RESPONSE_IU,
       F_LOST_DATA, F_COUNT };
static pthread_mutex_t dev = PTHREAD_MUTEX_INITIALIZER;
static UCHAR media[BLOCKS * BLOCK];
static struct { PIRP status, data; } stream[USBSTOR_UAS_MAX_STREAMS + 1];
static PIRP command_urb;                    /* the pipe takes one at a time here */
static PIRP command_queue[64];
static int command_count;
static struct { int busy, stage; UCHAR iu[32]; int fault; } task[USBSTOR_UAS_MAX_STREAMS + 1];
static int alternate, gone, max_active, resets, bot_requests, dead;
static int fail_select_uas, fail_select_bot, fail_streams, fail_reset, fail_submit_percent, slippery;
static int fault_percent, fault_kind, commands_seen, order_errors;
static unsigned seed = 1;
static int rnd(int n)
{
    /* the threads only need numbers, not a sequence */
    unsigned s = __atomic_add_fetch(&seed, 0x9E3779B9u, __ATOMIC_SEQ_CST);
    s ^= s >> 16; s *= 0x85EBCA6Bu; s ^= s >> 13; s *= 0xC2B2AE35u; s ^= s >> 16;
    return s % n;
}

static struct _URB_BULK_OR_INTERRUPT_TRANSFER *urb_of(PIRP irp)
{
    return IoGetCurrentIrpStackLocation(irp)->Parameters.Others.Argument1;
}
/* Finds and clears the place that holds an IRP. The caller holds the device lock. */
static bool take(PIRP irp)
{
    for (int i = 1; i <= USBSTOR_UAS_MAX_STREAMS; i++)
    {
        if (stream[i].status == irp) { stream[i].status = NULL; return true; }
        if (stream[i].data == irp) { stream[i].data = NULL; return true; }
    }
    for (int i = 0; i < command_count; i++)
    {
        if (command_queue[i] == irp)
        {
            memmove(&command_queue[i], &command_queue[i + 1], (--command_count - i) * sizeof(PIRP));
            return true;
        }
    }
    return false;
}
static void finish(PIRP irp, NTSTATUS status, ULONG length)
{
    if (status == STATUS_SUCCESS || status == STATUS_CANCELLED)
        urb_of(irp)->TransferBufferLength = length;
    irp->IoStatus.Status = status;
    IoCompleteRequest(irp, 0);
}
static void usb_cancel(PDEVICE_OBJECT d, PIRP irp)
{
    bool mine;
    (void)d;
    IoReleaseCancelSpinLock(0);
    pthread_mutex_lock(&dev);
    mine = take(irp);
    pthread_mutex_unlock(&dev);
    if (mine) finish(irp, STATUS_CANCELLED, 0);
}
/* Claims an IRP against its cancellation. The caller holds the device lock. */
static bool claim(PIRP irp)
{
    if (!irp || (!IoSetCancelRoutine(irp, NULL) && !slippery)) return false;
    return take(irp);
}

static NTSTATUS IoCallDriver(PDEVICE_OBJECT d, PIRP irp)
{
    struct _URB_BULK_OR_INTERRUPT_TRANSFER *urb;
    ULONG_PTR pipe;
    int role, id;

    (void)d;
    assert(!locks_held);
    irp->Current--;
    urb = urb_of(irp);
    pipe = (ULONG_PTR)urb->PipeHandle;
    assert(alternate == 1 && urb->Hdr.Function == URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER);
    if (rnd(100) < LOAD(fail_submit_percent)) { finish(irp, STATUS_INSUFFICIENT_RESOURCES, 0); return 0; }
    if (LOAD(gone)) { finish(irp, STATUS_DEVICE_GONE_URB, 0); return 0; }

    pthread_mutex_lock(&dev);
    if (pipe == PIPE_UAS + USBSTOR_UAS_PIPE_COMMAND)
    {
        id = urb->TransferBufferMDL->Va[3];
        assert(stream[id].status || threaded || LOAD(fail_submit_percent));
        assert(command_count < 64);
        command_queue[command_count++] = irp;
    }
    else
    {
        assert(pipe >= PIPE_STREAM);
        role = (pipe - PIPE_STREAM) / 100; id = (pipe - PIPE_STREAM) % 100;
        assert(id >= 1 && id < USBSTOR_UAS_MAX_STREAMS);
        assert(!task[id].busy || LOAD(dead) || threaded || resets);
        if (role == USBSTOR_UAS_PIPE_STATUS) { assert(!stream[id].status); stream[id].status = irp; }
        else { assert(!stream[id].data); stream[id].data = irp; }
    }
    pthread_mutex_unlock(&dev);
    if (!(slippery && rnd(3) == 0))         /* otherwise no cancel routine for now */
    {
        bool mine = false;
        pthread_mutex_lock(&dev);
        for (int i = 1; i <= USBSTOR_UAS_MAX_STREAMS; i++)
            mine |= stream[i].status == irp || stream[i].data == irp;
        for (int i = 0; i < command_count; i++) mine |= command_queue[i] == irp;
        if (mine) (void)IoSetCancelRoutine(irp, usb_cancel);
        if (mine && LOAD(irp->Cancel) && IoSetCancelRoutine(irp, NULL))
            take(irp);
        else
            mine = false;
        pthread_mutex_unlock(&dev);
        if (mine) finish(irp, STATUS_CANCELLED, 0);
    }
    return STATUS_PENDING;
}

static ULONG be32(const UCHAR *p) { return (ULONG)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* The device does one thing and completes at most one transfer. */
static void device_step(void)
{
    PIRP done = NULL;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG length = 0;
    int id, active = 0;

    pthread_mutex_lock(&dev);
    if (command_count && rnd(2) && !dead)
    {
        PIRP irp = command_queue[0];
        struct _URB_BULK_OR_INTERRUPT_TRANSFER *urb = urb_of(irp);
        UCHAR *iu = (UCHAR *)urb->TransferBufferMDL->Va;
        if (claim(irp))
        {
            id = iu[2] << 8 | iu[3];
            assert(iu[0] == 1 && urb->TransferBufferLength == 32 && id >= 1 && id < USBSTOR_UAS_MAX_STREAMS);
            assert(!task[id].busy);
            memcpy(task[id].iu, iu, 32);
            task[id].busy = 1; task[id].stage = 0;
            task[id].fault = rnd(100) < fault_percent ? (fault_kind ? fault_kind : 1 + rnd(F_COUNT - 1)) : F_NONE;
            commands_seen++;
            for (int i = 1; i <= USBSTOR_UAS_MAX_STREAMS; i++)
            {
                if (!task[i].busy || task[i].fault == F_LOST) continue;
                active++;
                /* only reads and writes may meet each other */
                for (int j = 1; j < i; j++)
                    if (task[j].busy && task[j].fault != F_LOST &&
                        ((task[i].iu[16] != SCSIOP_READ && task[i].iu[16] != SCSIOP_WRITE) ||
                         (task[j].iu[16] != SCSIOP_READ && task[j].iu[16] != SCSIOP_WRITE)))
                        order_errors++;
            }
            if (active > max_active) max_active = active;
            done = irp; length = 32;
        }
        goto out;
    }

    id = 1 + rnd(USBSTOR_UAS_MAX_STREAMS);
    if (!task[id].busy || dead || task[id].fault == F_LOST) goto out;
    UCHAR *cdb = task[id].iu + 16;
    int fault = task[id].fault;
    bool in = cdb[0] == SCSIOP_READ || cdb[0] == SCSIOP_INQUIRY, out = cdb[0] == SCSIOP_WRITE;
    if (fault == F_STALL)
    {
        PIRP irp = in || out ? stream[id].data : stream[id].status;
        if (claim(irp)) { task[id].busy = 0; done = irp; status = STATUS_IO_DEVICE_ERROR; }
        goto out;
    }
    if (task[id].stage == 0)
    {
        task[id].stage = 1;
        if ((in || out) && fault != F_CHECK && fault != F_UNDERRUN && fault != F_QUEUE_FULL && fault != F_BUSY)
        {
            PIRP irp = stream[id].data;
            struct _URB_BULK_OR_INTERRUPT_TRANSFER *urb;
            UCHAR *at;
            task[id].stage = 0;
            if (!claim(irp)) goto out;
            task[id].stage = 1;
            urb = urb_of(irp);
            assert(!!(urb->TransferFlags & USBD_TRANSFER_DIRECTION_IN) == in);
            length = urb->TransferBufferLength;
            if (fault == F_SHORT) length /= 2;
            if (cdb[0] == SCSIOP_INQUIRY)
                memset(urb->TransferBufferMDL->Va, 0x5A, length);
            else
            {
                at = media + be32(cdb + 2) * BLOCK;
                assert(at + length <= media + sizeof(media) && (cdb[7] << 8 | cdb[8]) * BLOCK >= (int)length);
                if (in) memcpy(urb->TransferBufferMDL->Va, at, length);
                else memcpy(at, urb->TransferBufferMDL->Va, length);
            }
            done = irp;
        }
        goto out;
    }
    if (fault == F_LOST_DATA) { task[id].fault = F_LOST; goto out; }
    {
        PIRP irp = stream[id].status;
        UCHAR iu[34] = { 3, 0, id >> 8, id };
        if (!claim(irp)) goto out;
        length = 16;
        switch (fault)
        {
            case F_CHECK: iu[6] = 2; iu[15] = 18; iu[16] = 0x70; iu[18] = 6; iu[28] = 0x29; length = 34; break;
            case F_QUEUE_FULL: iu[6] = 0x28; break;
            case F_BUSY: iu[6] = 8; break;
            case F_BAD_IU: iu[3] ^= 0x40; break;
            case F_RESPONSE_IU: iu[0] = 4; iu[7] = 2; length = 8; break;
        }
        assert(urb_of(irp)->TransferBufferLength == USBSTOR_UAS_STATUS_LENGTH);
        memcpy(urb_of(irp)->TransferBufferMDL->Va, iu, length);
        task[id].busy = 0;
        done = irp;
    }
out:
    pthread_mutex_unlock(&dev);
    if (done) finish(done, status, length);
}

/* The USB stack installs a missing cancel routine after a while. */
static void usb_step(void)
{
    PIRP done = NULL;
    pthread_mutex_lock(&dev);
    int id = 1 + rnd(USBSTOR_UAS_MAX_STREAMS), which = rnd(3);
    PIRP irp = which == 0 ? stream[id].status : which == 1 ? stream[id].data : command_count ? command_queue[0] : NULL;
    if (!threaded && irp && !LOAD(irp->CancelRoutine))
        (void)IoSetCancelRoutine(irp, usb_cancel);
    /* A device that is gone returns everything with an error */
    if (gone && irp && claim(irp)) done = irp;
    pthread_mutex_unlock(&dev);
    if (done) finish(done, STATUS_DEVICE_GONE_URB, 0);
}
static void world_step(void)
{
    static int inside;
    ADD(now, rnd(20) == 0 ? 20000 : 200);
    device_step();
    usb_step();
    run_timer();
    if (!inside) { inside = 1; run_work(); inside = 0; }
}

/* ------------------------------------------------------------- USB stack */

static UCHAR config_good[] = {
    9, 2, 0, 0, 1, 1, 0, 0x80, 0,
    9, 4, 0, 0, 2, 8, 6, 0x50, 0,
    7, 5, 0x81, 2, 0, 4, 0, 6, 0x30, 15, 0, 0, 0,
    7, 5, 0x02, 2, 0, 4, 0, 6, 0x30, 15, 0, 0, 0,
    9, 4, 0, 1, 4, 8, 6, 0x62, 0,
    7, 5, 0x81, 2, 0, 4, 0, 6, 0x30, 15, 5, 0, 0, 4, 0x24, 3, 0,
    7, 5, 0x02, 2, 0, 4, 0, 6, 0x30, 15, 5, 0, 0, 4, 0x24, 4, 0,
    7, 5, 0x83, 2, 0, 4, 0, 6, 0x30, 15, 5, 0, 0, 4, 0x24, 2, 0,
    7, 5, 0x04, 2, 0, 4, 0, 6, 0x30, 0, 0, 0, 0, 4, 0x24, 1, 0,
};
enum { UAS_AT = 9 + 9 + 26 };
static FDO_DEVICE_EXTENSION fdo;
static PDO_DEVICE_EXTENSION pdo;
static DEVICE_OBJECT fdo_device = { &fdo, 3 }, pdo_device = { &pdo, 4 }, lower = { NULL, 2 };

static void clear_device(void)
{
    pthread_mutex_lock(&dev);
    for (int i = 0; i <= USBSTOR_UAS_MAX_STREAMS; i++) assert(!stream[i].status && !stream[i].data);
    assert(!command_count);
    memset(task, 0, sizeof(task));
    pthread_mutex_unlock(&dev);
}
static NTSTATUS USBSTOR_SyncUrbRequest(PDEVICE_OBJECT d, PURB urb)
{
    assert(d == &lower);
    if (urb->UrbHeader.Function == URB_FUNCTION_SELECT_INTERFACE)
    {
        PUSBD_INTERFACE_INFORMATION i = &urb->UrbSelectInterface.Interface;
        static const UCHAR address[2][4] = { { 0x81, 0x02 }, { 0x81, 0x02, 0x83, 0x04 } };
        static const int uas_role[4] = { 2, 3, 1, 0 };
        clear_device();                     /* no transfer may be left */
        alternate = -1;
        if (i->AlternateSetting ? fail_select_uas : fail_select_bot && fail_select_bot--) return STATUS_IO_DEVICE_ERROR;
        alternate = i->AlternateSetting;
        assert(i->NumberOfPipes == (alternate ? 4 : 2));
        for (ULONG p = 0; p < i->NumberOfPipes; p++)
        {
            i->Pipes[p].EndpointAddress = address[alternate][p];
            i->Pipes[p].PipeType = UsbdPipeTypeBulk;
            i->Pipes[p].PipeHandle = (PVOID)(ULONG_PTR)(alternate ? PIPE_UAS + uas_role[p] : PIPE_BOT + 100 + p);
        }
        return 0;
    }
    assert(urb->UrbHeader.Function == URB_FUNCTION_OPEN_STATIC_STREAMS && alternate == 1);
    ULONG role = (ULONG_PTR)urb->UrbOpenStaticStreams.PipeHandle - PIPE_UAS;
    assert(role >= 1 && role <= 3 && urb->UrbOpenStaticStreams.NumberOfStreams <= controller_streams);
    if (fail_streams == (int)role) return STATUS_NOT_SUPPORTED;
    for (ULONG n = 0; n < urb->UrbOpenStaticStreams.NumberOfStreams; n++)
        urb->UrbOpenStaticStreams.Streams[n] =
            (USBD_STREAM_INFORMATION){ (PVOID)(ULONG_PTR)(PIPE_STREAM + role * 100 + n + 1), n + 1 };
    return 0;
}
static NTSTATUS USBSTOR_SyncInternalRequest(PDEVICE_OBJECT d, ULONG code, PVOID argument)
{
    (void)argument;
    assert(d == &lower && code == IOCTL_INTERNAL_USB_RESET_PORT);
    resets++;
    if (gone) return STATUS_DEVICE_NOT_CONNECTED;
    clear_device();
    if (fail_reset && fail_reset--) return STATUS_IO_DEVICE_ERROR;
    return 0;
}
static NTSTATUS USBSTOR_GetPipeHandles(PFDO_DEVICE_EXTENSION f)
{
    assert(f->InterfaceInformation->Pipes[0].PipeHandle == (PVOID)(PIPE_BOT + 100));
    return 0;
}

/* The bulk-only queue completes everything at once. */
static BOOLEAN USBSTOR_QueueAddIrp(PDEVICE_OBJECT d, PIRP irp) { assert(d == &fdo_device); (void)irp; return FALSE; }
static void bot_execute(PIRP irp)
{
    PSCSI_REQUEST_BLOCK srb = IoGetCurrentIrpStackLocation(irp)->Parameters.Scsi.Srb;
    assert(alternate == 0);
    UCHAR *at = media + be32(srb->Cdb + 2) * BLOCK;
    ADD(bot_requests, 1);
    if (srb->Cdb[0] == SCSIOP_READ) memcpy(srb->DataBuffer, at, srb->DataTransferLength);
    if (srb->Cdb[0] == SCSIOP_WRITE) memcpy(at, srb->DataBuffer, srb->DataTransferLength);
    srb->SrbStatus = SRB_STATUS_SUCCESS; srb->ScsiStatus = 0;
    irp->IoStatus.Status = 0;
    IoCompleteRequest(irp, 0);
}
static void IoStartPacket(PDEVICE_OBJECT d, PIRP irp, ULONG *key, PVOID c)
{
    assert(d == &fdo_device); (void)key; (void)c;
    bot_execute(irp);
}

/* ----------------------------------------------------------------- class */

typedef struct { IRP irp; SCSI_REQUEST_BLOCK srb; MDL mdl; UCHAR sense[18]; UCHAR *data; int offset, done, block; } REQUEST;
static NTSTATUS class_completion(PDEVICE_OBJECT d, PIRP irp, PVOID c)
{
    REQUEST *r = c;
    (void)d; (void)irp;
    assert(!LOAD(r->done));
    STORE(r->done, 1);
    return STATUS_MORE_PROCESSING_REQUIRED;
}
static void prepare(REQUEST *r, UCHAR op, int block, int blocks, int offset, int timeout)
{
    int length = op == SCSIOP_INQUIRY ? 36 : blocks * BLOCK;
    IO_STACK_LOCATION *s;
    memset(&r->irp, 0, sizeof(r->irp)); memset(&r->srb, 0, sizeof(r->srb));
    r->done = 0; r->block = block; r->offset = offset;
    r->srb.Cdb[0] = op; r->srb.CdbLength = 10; r->srb.TimeOutValue = timeout;
    r->srb.Cdb[2] = block >> 24; r->srb.Cdb[3] = block >> 16; r->srb.Cdb[4] = block >> 8; r->srb.Cdb[5] = block;
    r->srb.Cdb[7] = blocks >> 8; r->srb.Cdb[8] = blocks;
    r->srb.SenseInfoBuffer = r->sense; r->srb.SenseInfoBufferLength = sizeof(r->sense);
    r->srb.SrbStatus = 0x3F;
    r->srb.SrbFlags = SRB_FLAGS_QUEUE_ACTION_ENABLE; r->srb.QueueAction = SRB_SIMPLE_TAG_REQUEST;
    if (op == SCSIOP_READ || op == SCSIOP_INQUIRY) r->srb.SrbFlags |= SRB_FLAGS_DATA_IN;
    if (op == SCSIOP_WRITE) r->srb.SrbFlags |= SRB_FLAGS_DATA_OUT;
    if (length)
    {
        /* an offset asks for a partial MDL */
        r->mdl = (MDL){ (char *)r->data, length + offset, length + offset };
        r->irp.MdlAddress = &r->mdl;
        r->srb.DataBuffer = r->data + offset; r->srb.DataTransferLength = length;
    }
    r->irp.Count = 1; r->irp.Current = 0;
    s = &r->irp.Stack[0];
    s->DeviceObject = &pdo_device; s->Parameters.Scsi.Srb = &r->srb;
    s->Routine = class_completion; s->Context = r;
}
static void send(REQUEST *r)
{
    if (!USBSTOR_UasSubmit(&fdo, &r->irp, 0)) bot_execute(&r->irp);
}
static void await(REQUEST *r)
{
    unsigned spins = 0;
    while (!LOAD(r->done)) { if (threaded) usleep(20); else world_step(); assert(++spins < 20000000); }
}
static UCHAR run(UCHAR op, int block, int blocks, UCHAR *data, int timeout)
{
    static REQUEST r;
    r.data = data;
    prepare(&r, op, block, blocks, 0, timeout);
    send(&r); await(&r);
    return r.srb.SrbStatus;
}

static void start_device(void)
{
    USBD_INTERFACE_INFORMATION *info = allocate(sizeof(*info) + sizeof(info->Pipes[0]));
    config_good[2] = sizeof(config_good);
    alternate = 0; gone = dead = max_active = resets = bot_requests = commands_seen = order_errors = recoveries = 0;
    fail_select_uas = fail_select_bot = fail_streams = fail_reset = fail_submit_percent = slippery = fault_percent = 0;
    fault_kind = 0;
    info->NumberOfPipes = 2;
    info->Pipes[0].PipeHandle = (PVOID)PIPE_BOT;
    fdo = (FDO_DEVICE_EXTENSION){ .Common.IsFDO = TRUE, .FunctionalDeviceObject = &fdo_device,
        .LowerDeviceObject = &lower, .ConfigurationDescriptor = (PVOID)config_good, .InterfaceInformation = info,
        .MaxTransferLength = 512 * 1024 };
    pdo.LowerDeviceObject = &fdo_device;
}
static void stop_device(void)
{
    USBSTOR_UasStop(&fdo);
    assert(!fdo.Uas && !work && !order_errors);
    release(fdo.InterfaceInformation);
    assert(!allocations && !open_keys);
}
static void start_uas(void)
{
    start_device();
    assert(!USBSTOR_UasStart(&fdo) && USBSTOR_UasIsActive(&fdo) && !USBSTOR_UasIsBusy(&fdo) && alternate == 1);
}

/* ----------------------------------------------------------------- tests */

static void set_registry(int keys, ULONG type, ULONG length, ULONG data)
{
    UNICODE_STRING path = { 0, 0, NULL };
    reg_keys = keys; reg_type = type; reg_length = length; reg_data = data;
    USBSTOR_UasReadConfiguration(&path);
    assert(!open_keys);
}

static void test_wire(void)
{
    UCHAR iu[40], cdb[16], status; USHORT sense;
    memset(iu, 0xFF, sizeof(iu));
    for (int i = 0; i < 16; i++) cdb[i] = 0xA0 + i;
    USBSTOR_UasBuildCommandIu(iu, 0x1234, 7, cdb, 10);
    static const UCHAR expected[32] = { 1, 0, 0x12, 0x34, 0, 0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0,
        0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9 };
    assert(!memcmp(iu, expected, 32) && iu[32] == 0xFF);
    USBSTOR_UasBuildCommandIu(iu, 1, 0, cdb, 16);
    assert(!memcmp(iu + 16, cdb, 16));

    UCHAR in[40] = { 3, 0, 0x12, 0x34, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 18 };
    assert(USBSTOR_UasParseStatusIu(in, 34, 0x1234, &status, &sense) && status == 2 && sense == 18);
    assert(USBSTOR_UasParseStatusIu(in, 20, 0x1234, &status, &sense) && sense == 4);
    assert(USBSTOR_UasParseStatusIu(in, 16, 0x1234, &status, &sense) && sense == 0);
    assert(USBSTOR_UasParseStatusIu(in, 8, 0x1234, &status, &sense) && sense == 0);
    assert(!USBSTOR_UasParseStatusIu(in, 7, 0x1234, &status, &sense));
    assert(!USBSTOR_UasParseStatusIu(in, 34, 0x1235, &status, &sense));
    in[14] = 0xFF;
    assert(USBSTOR_UasParseStatusIu(in, 34, 0x1234, &status, &sense) && sense == 18);
    in[0] = 4;
    assert(!USBSTOR_UasParseStatusIu(in, 34, 0x1234, &status, &sense));
}

static void test_descriptors(void)
{
    USBSTOR_UAS_SETTING s;
    UCHAR c[sizeof(config_good)];
    int n = sizeof(c);
#define RESET() (memcpy(c, config_good, n), c[2] = n)
#define FIND() USBSTOR_UasFindSetting((PVOID)c, 0, &s)
    RESET();
    assert(FIND() && s.AlternateSetting == 1 && s.StreamCount == 32);
    assert(s.Endpoint[0] == 4 && s.Endpoint[1] == 0x83 && s.Endpoint[2] == 0x81 && s.Endpoint[3] == 2);
    assert(!USBSTOR_UasFindSetting((PVOID)c, 1, &s));
    RESET(); c[UAS_AT + 7] = 0x50; assert(!FIND());             /* no UAS setting */
    RESET(); c[UAS_AT + 9 + 13 + 1] = 0x25; assert(!FIND());    /* no pipe usage */
    RESET(); c[UAS_AT + 9 + 13 + 2] = 4; assert(!FIND());       /* two data-out pipes */
    RESET(); c[UAS_AT + 9 + 2] = 1; assert(!FIND());            /* data-in points out */
    RESET(); c[UAS_AT + 9 + 10] = 0; assert(!FIND());           /* high speed or no streams */
    RESET(); c[UAS_AT + 9 + 10] = 3; assert(FIND() && s.StreamCount == 8);
    RESET(); c[UAS_AT + 9 + 10] = 31; assert(!FIND());
    /* Every truncation and every zero length ends the scan inside the buffer */
    for (int i = 9; i < n; i++)
    {
        UCHAR *t = malloc(i);
        memcpy(t, config_good, i); t[2] = i;
        assert(!USBSTOR_UasFindSetting((PVOID)t, 0, &s) || i == n);
        free(t);
        RESET(); c[i] = 0; (void)FIND();
        RESET(); c[i] = 0xFF; (void)FIND();
    }
}

static void test_configuration_and_fallback(void)
{
    UCHAR saved[sizeof(config_good)];
    UCHAR data[BLOCK];

    /* Off unless the value is a DWORD of one: the device is not touched */
    static const ULONG off[][4] = { {0, 0, 0, 0}, {1, 4, 4, 1}, {2, 4, 0, 0}, {2, 4, 4, 0}, {2, 1, 4, 1}, {2, 4, 4, 2} };
    for (int i = 0; i < 6; i++)
    {
        set_registry(off[i][0], off[i][1], off[i][2], off[i][3]);
        start_device(); alternate = 77;
        assert(!USBSTOR_UasStart(&fdo) && !fdo.Uas && alternate == 77);
        assert(!USBSTOR_UasIsActive(&fdo) && !USBSTOR_UasIsBusy(&fdo));
        USBSTOR_UasFlush(&fdo); USBSTOR_UasSurpriseRemoval(&fdo);
        stop_device();
    }
    set_registry(2, REG_DWORD, 4, 1);
    shared_user_data.SafeBootMode = TRUE;
    start_device(); assert(!USBSTOR_UasStart(&fdo) && !fdo.Uas); stop_device();
    shared_user_data.SafeBootMode = FALSE;

    /* These find out before they touch the device */
    controller_streams = 0;
    start_device(); alternate = 77; assert(!USBSTOR_UasStart(&fdo) && !fdo.Uas && alternate == 77); stop_device();
    controller_streams = 1;
    start_device(); alternate = 77; assert(!USBSTOR_UasStart(&fdo) && !fdo.Uas && alternate == 77); stop_device();
    controller_streams = 32;
    memcpy(saved, config_good, sizeof(saved));
    config_good[UAS_AT + 7] = 0x50;
    start_device(); alternate = 77; assert(!USBSTOR_UasStart(&fdo) && !fdo.Uas && alternate == 77); stop_device();
    memcpy(config_good, saved, sizeof(saved)); config_good[4] = 2;
    start_device(); alternate = 77; assert(!USBSTOR_UasStart(&fdo) && !fdo.Uas && alternate == 77); stop_device();
    memcpy(config_good, saved, sizeof(saved));

    /* These have to return to setting 0 */
    for (int i = 0; i < 9; i++)
    {
        start_device();
        fail_select_uas = i == 0; fail_streams = i <= 3 ? i : 0;
        dead = i == 4;
        if (i == 5) { fault_percent = 100; fault_kind = F_BAD_IU; }
        if (i == 6) { fault_percent = 100; fault_kind = F_STALL; }
        if (i == 7) { fail_streams = 1; fail_select_bot = 1; }
        if (i == 8) { dead = 1; fail_reset = 1; }
        assert(!USBSTOR_UasStart(&fdo) && !fdo.Uas && alternate == 0);
        assert(resets == (i >= 4));
        assert(fdo.InterfaceInformation->Pipes[0].PipeHandle == (PVOID)(PIPE_BOT + 100));
        dead = 0;
        assert(run(SCSIOP_READ, 0, 1, data, 5) == SRB_STATUS_SUCCESS && bot_requests == 1);
        stop_device();
    }
    start_device(); fail_streams = 1; fail_select_bot = 2;
    assert(USBSTOR_UasStart(&fdo) < 0 && !fdo.Uas);
    stop_device();

    /* No allocation is fatal, wherever it fails */
    for (int i = 0; ; i++)
    {
        start_device();
        fail_allocation = i;
        assert(!USBSTOR_UasStart(&fdo));
        bool last = fail_allocation >= 0;
        fail_allocation = -1;
        assert(alternate == (fdo.Uas ? 1 : 0) && last == !!fdo.Uas);
        stop_device();
        if (last) break;
    }

    /* A check condition on the probe is an answer. A restart starts over. */
    start_device(); fault_percent = 100; fault_kind = F_CHECK;
    assert(!USBSTOR_UasStart(&fdo) && fdo.Uas);
    fault_percent = 0;
    assert(!USBSTOR_UasStart(&fdo) && fdo.Uas);
    stop_device();
    controller_streams = 9;
    start_uas(); assert(fdo.Uas->TagCount == 7); stop_device();
    controller_streams = 65533;
    start_uas(); assert(fdo.Uas->TagCount == 31); stop_device();
}

#define DEPTH 64
static REQUEST requests[DEPTH];
static void test_queue(void)
{
    UCHAR data[4 * BLOCK];

    start_uas();
    for (int i = 0; i < DEPTH; i++)
    {
        prepare(&requests[i], SCSIOP_READ, i * 8, 8, 0, 10);
        send(&requests[i]);
    }
    assert(fdo.Uas->ActiveTags == 31 && USBSTOR_UasIsBusy(&fdo));
    USBSTOR_UasFlush(&fdo);
    for (int i = 0; i < DEPTH; i++)
    {
        assert(requests[i].done && requests[i].srb.SrbStatus == SRB_STATUS_SUCCESS);
        assert(requests[i].srb.DataTransferLength == 4096 && requests[i].irp.IoStatus.Information == 4096);
    }
    assert(max_active > 16);

    /* Other commands run alone, and those behind them wait */
    for (int i = 0; i < DEPTH; i++)
    {
        prepare(&requests[i], i % 8 == 5 ? SCSIOP_SYNC : SCSIOP_WRITE, i * 8, i % 8 == 5 ? 0 : 8, 0, 10);
        if (i % 8 == 1) requests[i].srb.QueueAction = SRB_ORDERED_QUEUE_TAG_REQUEST;
        send(&requests[i]);
    }
    assert(fdo.Uas->ActiveTags == 1);
    for (int i = 0; i < DEPTH; i++)
    {
        await(&requests[i]);
        if (i % 8 == 5)
            for (int j = 0; j < DEPTH; j++) assert(j <= i ? requests[j].done : !requests[j].done);
    }
    USBSTOR_UasFlush(&fdo);

    /* Statuses */
    fault_percent = 100;
    fault_kind = F_CHECK;
    REQUEST *r = &requests[0];
    prepare(r, SCSIOP_READ, 0, 8, 0, 10); send(r); await(r);
    assert(r->srb.SrbStatus == (SRB_STATUS_ERROR | SRB_STATUS_AUTOSENSE_VALID) && r->srb.ScsiStatus == 2);
    assert(r->srb.SenseInfoBufferLength == 18 && r->sense[0] == 0x70 && r->sense[2] == 6 && r->sense[12] == 0x29);
    assert(!r->srb.DataTransferLength && !NT_SUCCESS(r->irp.IoStatus.Status));
    prepare(r, SCSIOP_WRITE, 0, 8, 0, 10); r->srb.SrbFlags |= SRB_FLAGS_DISABLE_AUTOSENSE; send(r); await(r);
    assert(r->srb.SrbStatus == SRB_STATUS_ERROR && r->srb.ScsiStatus == 2);
    fault_kind = F_BUSY;
    assert(run(SCSIOP_READ, 0, 1, data, 10) == SRB_STATUS_ERROR);
    fault_kind = F_UNDERRUN;
    assert(run(SCSIOP_READ, 0, 1, data, 10) == SRB_STATUS_ERROR);
    assert(run(SCSIOP_INQUIRY, 0, 0, data, 10) == SRB_STATUS_DATA_OVERRUN);
    fault_kind = F_SHORT;
    prepare(r, SCSIOP_INQUIRY, 0, 0, 0, 10); send(r); await(r);
    assert(r->srb.SrbStatus == SRB_STATUS_DATA_OVERRUN && r->srb.DataTransferLength == 18);
    assert(run(SCSIOP_WRITE, 0, 1, data, 10) == SRB_STATUS_ERROR);
    assert(!recoveries);

    /* A full task set lowers the queue depth and gives up in the end */
    fault_kind = F_QUEUE_FULL;
    assert(run(SCSIOP_READ, 0, 1, data, 10) == SRB_STATUS_ERROR && commands_seen > USBSTOR_UAS_MAX_REQUEUES);
    assert(fdo.Uas->TagLimit == 1 && !recoveries);
    fault_percent = 0;
    assert(run(SCSIOP_READ, 0, 1, data, 10) == SRB_STATUS_SUCCESS);
    stop_device();

    /* Memory pressure delays requests, but none of them fails */
    start_uas(); fail_submit_percent = 60; slippery = 1;
    for (int i = 0; i < DEPTH; i++) { prepare(&requests[i], SCSIOP_WRITE, i * 8, 8, 0, 600); send(&requests[i]); }
    for (int i = 0; i < DEPTH; i++) { await(&requests[i]); assert(requests[i].srb.SrbStatus == SRB_STATUS_SUCCESS); }
    assert(!recoveries);
    stop_device();

    /* Cancellation takes queued requests and leaves active ones alone */
    start_uas(); dead = 1;
    for (int i = 0; i < DEPTH; i++) { prepare(&requests[i], SCSIOP_READ, i * 8, 8, 0, 60); send(&requests[i]); }
    for (int i = 0; i < DEPTH; i++) IoCancelIrp(&requests[i].irp);
    for (int i = 0; i < DEPTH; i++) assert(requests[i].done == (i >= 31));
    assert(requests[40].srb.SrbStatus == SRB_STATUS_ABORTED);
    dead = 0;
    for (int i = 0; i < 31; i++) { await(&requests[i]); assert(requests[i].srb.SrbStatus == SRB_STATUS_SUCCESS); }
    prepare(&requests[0], SCSIOP_READ, 0, 8, 0, 60); requests[0].irp.Cancel = 1; send(&requests[0]);
    assert(requests[0].done && requests[0].irp.IoStatus.Status == STATUS_CANCELLED);
    stop_device();
}

static void test_recovery(void)
{
    static const int kinds[] = { F_STALL, F_LOST, F_BAD_IU, F_RESPONSE_IU, F_LOST_DATA };
    UCHAR data[BLOCK];

    /* One error returns everything that was sent for a retry */
    for (int k = 0; k < 5; k++)
    {
        start_uas(); slippery = k & 1;
        fault_percent = 100; fault_kind = kinds[k];
        ULONGLONG begin = now;
        UCHAR status = run(SCSIOP_READ, 0, 1, data, 3);
        bool timeout = kinds[k] == F_LOST || kinds[k] == F_LOST_DATA;
        assert(status == (timeout ? SRB_STATUS_TIMEOUT : SRB_STATUS_BUS_RESET));
        if (timeout) assert(now - begin >= 30000000 && now - begin < 60000000);
        fault_percent = 0;
        assert(run(SCSIOP_READ, 0, 1, data, 3) == SRB_STATUS_SUCCESS);
        assert(resets == 1 && recoveries == 1 && USBSTOR_UasIsActive(&fdo));
        stop_device();
    }

    /* Requests behind the lost ones survive the reset */
    start_uas(); dead = 1;
    for (int i = 0; i < DEPTH; i++) { prepare(&requests[i], SCSIOP_READ, i * 8, 8, 0, 2); send(&requests[i]); }
    while (!resets) world_step();
    dead = 0;
    for (int i = 0; i < DEPTH; i++)
    {
        await(&requests[i]);
        assert(requests[i].srb.SrbStatus == (i < 31 ? SRB_STATUS_TIMEOUT : SRB_STATUS_SUCCESS));
    }
    stop_device();

    /* A failed reset fails the queue, and the next request tries again */
    start_uas(); dead = 1; fail_reset = 1;
    for (int i = 0; i < DEPTH; i++) { prepare(&requests[i], SCSIOP_READ, i * 8, 8, 0, 2); send(&requests[i]); }
    for (int i = 0; i < DEPTH; i++) { await(&requests[i]); assert(requests[i].srb.SrbStatus != SRB_STATUS_SUCCESS); }
    dead = 0;
    assert(resets == 1 && run(SCSIOP_READ, 0, 1, data, 3) == SRB_STATUS_SUCCESS && resets == 2);
    stop_device();

    /* Repeated errors end in bulk-only transport and keep the queue */
    start_uas(); fault_percent = 100; fault_kind = F_STALL;
    for (int i = 0; i < 2; i++) assert(run(SCSIOP_READ, 0, 1, data, 3) == SRB_STATUS_BUS_RESET);
    fault_percent = 0; dead = 1;
    for (int i = 0; i < DEPTH; i++) { prepare(&requests[i], SCSIOP_WRITE, i * 8, 8, 0, 2); send(&requests[i]); }
    USBSTOR_UasFlush(&fdo);
    for (int i = 0; i < DEPTH; i++)
        assert(requests[i].srb.SrbStatus == (i < 31 ? SRB_STATUS_TIMEOUT : SRB_STATUS_SUCCESS));
    assert(resets == 3 && alternate == 0 && bot_requests == DEPTH - 31 && !USBSTOR_UasIsActive(&fdo));
    assert(run(SCSIOP_READ, 0, 1, data, 3) == SRB_STATUS_SUCCESS && !USBSTOR_UasIsBusy(&fdo));
    USBSTOR_UasSurpriseRemoval(&fdo); assert(!work);
    stop_device();

    /* The same errors spread over a long time do not */
    start_uas(); fault_kind = F_STALL;
    for (int i = 0; i < 6; i++)
    {
        fault_percent = 100;
        assert(run(SCSIOP_READ, 0, 1, data, 3) == SRB_STATUS_BUS_RESET);
        now += 700 * 10000000ULL;
    }
    fault_percent = 0;
    assert(run(SCSIOP_READ, 0, 1, data, 3) == SRB_STATUS_SUCCESS && USBSTOR_UasIsActive(&fdo));
    stop_device();

    /* A device that cannot select setting 0 stays on UAS and keeps trying */
    start_uas(); fault_percent = 100; fault_kind = F_STALL; fail_select_bot = 1;
    for (int i = 0; i < 3; i++) assert(run(SCSIOP_READ, 0, 1, data, 3) == SRB_STATUS_BUS_RESET);
    while (USBSTOR_UasIsBusy(&fdo)) world_step();
    assert(USBSTOR_UasIsActive(&fdo));
    fault_percent = 0;
    assert(run(SCSIOP_READ, 0, 1, data, 3) == SRB_STATUS_SUCCESS && !USBSTOR_UasIsActive(&fdo));
    stop_device();

    /* Unplugging, with the notification before or after the errors */
    for (int k = 0; k < 2; k++)
    {
        start_uas(); dead = 1;
        for (int i = 0; i < DEPTH; i++) { prepare(&requests[i], SCSIOP_WRITE, i * 8, 8, 0, 60); send(&requests[i]); }
        if (k) { gone = 1; for (int i = 0; i < 2000; i++) world_step(); }
        USBSTOR_UasSurpriseRemoval(&fdo);
        gone = 1;
        for (int i = 0; i < DEPTH; i++)
        {
            await(&requests[i]);
            assert(requests[i].srb.SrbStatus == (i < 31 ? SRB_STATUS_BUS_RESET : SRB_STATUS_NO_DEVICE));
        }
        assert(run(SCSIOP_READ, 0, 1, data, 3) == SRB_STATUS_NO_DEVICE);
        stop_device();
    }
}

/* Random reads and writes with retries, checked against a second copy. */
static UCHAR model[sizeof(media)];
static void worker_loop(int base, int slots, int rounds)
{
    REQUEST *r = &requests[base];
    for (int i = 0; i < rounds; i++)
    {
        REQUEST *q = &r[rnd(slots)];
        int at = (int)(q - requests) * 32 + rnd(16), op = rnd(20);
        await(q);
        if (q->srb.Cdb[0])
        {
            bool ok = q->srb.SrbStatus == SRB_STATUS_SUCCESS;
            UCHAR *copy = model + q->block * BLOCK;
            int length = (q->srb.Cdb[7] << 8 | q->srb.Cdb[8]) * BLOCK;
            if (ok && q->srb.Cdb[0] == SCSIOP_READ) assert(!memcmp(q->data + q->offset, copy, length));
            if (!ok)
            {
                /* as the class driver does */
                prepare(q, q->srb.Cdb[0], q->block, length / BLOCK, q->offset, 2);
                send(q);
                continue;
            }
        }
        op = op == 0 ? SCSIOP_SYNC : op < 10 ? SCSIOP_READ : SCSIOP_WRITE;
        int blocks = op == SCSIOP_SYNC ? 0 : 1 + rnd(8);
        prepare(q, op, at, blocks, rnd(2) * 512, 2);
        if (op == SCSIOP_WRITE)
        {
            memset(q->data + q->offset, rnd(256), blocks * BLOCK);
            memcpy(model + at * BLOCK, q->data + q->offset, blocks * BLOCK);
        }
        send(q);
        if (rnd(100) == 0) USBSTOR_UasFlush(&fdo);
    }
    for (int i = 0; i < slots; i++) await(&r[i]);
}
static void idle_requests(void)
{
    for (int i = 0; i < DEPTH; i++) { memset(&requests[i].srb, 0, sizeof(requests[i].srb)); requests[i].done = 1; }
    memcpy(model, media, sizeof(media));
}
static void test_random(void)
{
    for (int round = 0; round < 60; round++)
    {
        start_uas(); idle_requests();
        slippery = round % 2; fault_percent = round % 6 * 2; fail_submit_percent = round % 3 * 10;
        worker_loop(0, DEPTH, 3000);
        USBSTOR_UasFlush(&fdo);
        stop_device();
    }
}

static int stop_threads;
static void *device_thread(void *p) { while (!LOAD(stop_threads)) { device_step(); usb_step(); } return p; }
static void *time_thread(void *p)
{
    while (!LOAD(stop_threads)) { ADD(now, 20000); run_timer(); usleep(20); }
    return p;
}
static void *work_thread(void *p) { while (!LOAD(stop_threads)) { run_work(); usleep(20); } return p; }
static void *submit_thread(void *p) { worker_loop((int)(intptr_t)p * 16, 16, 4000); return p; }
static void test_threads(void)
{
    threaded = 1;
    for (int round = 0; round < 6; round++)
    {
        pthread_t service[4], submit[4];
        STORE(stop_threads, 0);
        pthread_create(&service[0], NULL, device_thread, NULL);
        pthread_create(&service[1], NULL, device_thread, NULL);
        pthread_create(&service[2], NULL, time_thread, NULL);
        pthread_create(&service[3], NULL, work_thread, NULL);
        start_uas(); idle_requests();
        pthread_mutex_lock(&dev);
        fault_percent = round % 3; STORE(fail_submit_percent, round & 1 ? 5 : 0);
        pthread_mutex_unlock(&dev);
        for (int i = 0; i < 4; i++) pthread_create(&submit[i], NULL, submit_thread, (void *)(intptr_t)i);
        for (int i = 0; i < 4; i++) pthread_join(submit[i], NULL);
        USBSTOR_UasFlush(&fdo);
        stop_device();
        STORE(stop_threads, 1);
        for (int i = 0; i < 4; i++) pthread_join(service[i], NULL);
    }
    threaded = 0;
}

int main(int argc, char **argv)
{
    (void)argv; (void)command_urb;
    verbose = argc > 1;
    setvbuf(stdout, NULL, _IONBF, 0);
    for (size_t i = 0; i < sizeof(media); i++) media[i] = rnd(256);
    for (int i = 0; i < DEPTH; i++) requests[i].data = malloc(9 * BLOCK);
    test_wire();
    test_descriptors();
    test_configuration_and_fallback();
    test_queue();
    test_recovery();
    test_random();
    test_threads();
    return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="usbstor-uas-") as directory:
    path = Path(directory)
    (path / "test.c").write_text(fixture + header + source + tests)
    command = [args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-pthread",
               "-fno-strict-aliasing", "-fshort-wchar", "-Wno-sign-compare", str(path / "test.c")]
    # Not every toolchain ships the address sanitizer runtime
    for sanitizer in (["-fsanitize=address"], ["-fsanitize=undefined", "-fsanitize-undefined-trap-on-error"]):
        built = subprocess.run(command + sanitizer + ["-o", str(path / "test")], capture_output=True, text=True)
        if built.returncode == 0:
            break
    if built.returncode:
        raise SystemExit(built.stderr)
    subprocess.run([str(path / "test")], check=True, timeout=600)
print("USBSTOR UAS transport tests passed")
