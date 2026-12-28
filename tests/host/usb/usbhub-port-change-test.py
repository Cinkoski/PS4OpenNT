#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# PURPOSE: Drive the hub change worker and port enumeration with a simulated hub.
import argparse
import pathlib
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
base = pathlib.Path(args.root) / 'drivers/usb/usbhub'
sources = {name: (base / name).read_text() for name in ('usbhub.c', 'usbhub.h', 'pnp.c')}


def function(name, source, optional=False):
    match = re.search(r'(?m)^(?:(?:static|FORCEINLINE)\n)?\w+\n(?:NTAPI\n)?' + name +
                      r'\([^;{]*?\)\n\{.*?^\}\n', sources[source], re.S)
    assert match or optional, name
    return match[0] if match else ''


flags = '\n'.join(re.findall(r'(?m)^#define USBHUB_(?:FDO_FLAG|PDO_FLAG|ENUM_FLAG|FEATURE|MAX|FAIL)_\w+ .*$',
                             sources['usbhub.h']))

stubs = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define IN
#define _In_
#define _Inout_
#define NTAPI
#define VOID void
#define FORCEINLINE static inline
#define TRUE 1
#define FALSE 0
#define ASSERT assert
#define DPRINT(...) ((void)0)
#define DPRINT1(...) ((void)0)
#define DPRINT_SCE(...) ((void)0)
#define DPRINT_ENUM(...) ((void)0)
#define USB_HUB_TAG 0
#define UNREFERENCED_PARAMETER(p) ((void)(p))
#define FIELD_OFFSET offsetof
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define RtlFillMemory(p, n, v) memset(p, v, n)
#define RtlCopyMemory memcpy
#define NT_SUCCESS(s) ((s) >= 0)
#define NT_ERROR(s) ((s) < 0)
#define STATUS_SUCCESS 0
#define STATUS_PENDING 0x103
#define STATUS_UNSUCCESSFUL (-1)
#define STATUS_DEVICE_DATA_ERROR (-2)
#define STATUS_INVALID_DEVICE_STATE (-3)
#define STATUS_DELETE_PENDING (-4)
#define STATUS_CANCELLED (-5)
#define DO_POWER_PAGABLE 1
#define DO_DEVICE_INITIALIZING 2
#define USB20_PORT_STATUS_RESERVED1_OWNED_BY_COMPANION 4
#define IsBitSet(p, n) ((((unsigned char *)(p))[(n) >> 3] >> ((n) & 7)) & 1)
typedef int NTSTATUS, BOOLEAN, KIRQL, KEVENT, KSEMAPHORE, KSPIN_LOCK;
typedef int32_t LONG, *PLONG;
typedef uint32_t ULONG;
typedef uint16_t USHORT;
typedef unsigned char UCHAR, *PUCHAR;
typedef void *PVOID;
typedef struct LIST_ENTRY { struct LIST_ENTRY *next; } LIST_ENTRY;
typedef enum { NoDeviceConnected, DeviceConnected, DeviceFailedEnumeration,
               DeviceGeneralFailure } USB_CONNECTION_STATUS;
enum { NonPagedPool, Executive, Suspended, KernelMode, EVENT_INCREMENT, LOW_REALTIME_PRIORITY,
       IO_NO_INCREMENT, BusRelations, PowerDeviceD0 = 1, PowerDeviceD3 = 4 };
typedef struct { USHORT CurrentConnectStatus:1, PortEnabledDisabled:1, Suspend:1, OverCurrent:1,
                 Reset:1, Reserved1:3, PortPower:1, Low:1, High:1, Reserved2:5; } USB_20_PORT_STATUS;
typedef struct { USHORT CurrentConnectStatus:1, PortEnabledDisabled:1, Reserved1:1, OverCurrent:1,
                 Reset:1, PortLinkState:4, PortPower:1, Speed:3, Reserved2:3; } USB_30_PORT_STATUS;
typedef struct { USHORT ConnectStatusChange:1, PortEnableDisableChange:1, SuspendChange:1,
                 OverCurrentIndicatorChange:1, ResetChange:1, Reserved:11; } USB_20_PORT_CHANGE;
typedef struct { USHORT ConnectStatusChange:1, Reserved2:2, OverCurrentIndicatorChange:1, ResetChange:1,
                 BHResetChange:1, PortLinkStateChange:1, PortConfigErrorChange:1, Reserved3:8; }
    USB_30_PORT_CHANGE;
typedef union { USHORT AsUshort16; USB_20_PORT_STATUS Usb20PortStatus; USB_30_PORT_STATUS Usb30PortStatus; }
    USB_PORT_STATUS;
typedef union { USHORT AsUshort16; USB_20_PORT_CHANGE Usb20PortChange; USB_30_PORT_CHANGE Usb30PortChange; }
    USB_PORT_CHANGE;
typedef union { ULONG AsUlong32; struct { USB_PORT_STATUS PortStatus; USB_PORT_CHANGE PortChange; }; }
    USB_PORT_STATUS_AND_CHANGE, *PUSB_PORT_STATUS_AND_CHANGE;
typedef struct { USHORT LocalPowerChange:1, OverCurrentChange:1, Reserved:14; } USB_HUB_CHANGE;
typedef union { ULONG AsUlong32; struct { struct { USHORT LocalPowerLost:1, OverCurrent:1, Reserved:14; }
    HubStatus; USB_HUB_CHANGE HubChange; }; } USB_HUB_STATUS_AND_CHANGE, *PUSB_HUB_STATUS_AND_CHANGE;
typedef struct { void *DeviceExtension; ULONG Flags; int references; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct { ULONG Count; PDEVICE_OBJECT Objects[1]; } DEVICE_RELATIONS, *PDEVICE_RELATIONS;
typedef struct { UCHAR bNumberOfPorts; } USB_HUB_DESCRIPTOR;
typedef struct IRP *PIRP;
typedef struct { USB_PORT_STATUS_AND_CHANGE PortStatus; PDEVICE_OBJECT DeviceObject;
    USB_CONNECTION_STATUS ConnectionStatus; ULONG PortAttributes, LogFlags; BOOLEAN SynthConnectPending; }
    USBHUB_PORT_DATA, *PUSBHUB_PORT_DATA;
typedef struct { ULONG HubFlags, RequestErrors; USHORT Port; PDEVICE_OBJECT LowerPDO, RootHubPdo;
    USB_HUB_DESCRIPTOR *HubDescriptor, *HubConfigDescriptor; PUSBHUB_PORT_DATA PortData;
    KSEMAPHORE HubSemaphore, ResetDeviceSemaphore;
    KEVENT StatusChangeEvent, PendingRequestEvent, ResetEvent, IdleEvent;
    LONG PendingRequestCount, ResetRequestCount; KSPIN_LOCK RelationsWorkerSpinLock; LIST_ENTRY PdoList;
    USB_PORT_STATUS_AND_CHANGE PortStatus; PIRP ResetPortIrp, SCEIrp, PendingWakeIrp, PendingIdleIrp;
    void *SCEBitmap; } USBHUB_FDO_EXTENSION, *PUSBHUB_FDO_EXTENSION;
typedef struct { USHORT idVendor, idProduct; } DEVICE_DESCRIPTOR;
typedef struct { ULONG PortPdoFlags, EnumFlags; PUSBHUB_FDO_EXTENSION HubExtension; PVOID DeviceHandle;
    USHORT PortNumber; struct { int DeviceState; } CurrentPowerState; DEVICE_DESCRIPTOR DeviceDescriptor;
    LIST_ENTRY PortLink; PIRP IdleNotificationIrp, PdoWaitWakeIrp; }
    USBHUB_PORT_PDO_EXTENSION, *PUSBHUB_PORT_PDO_EXTENSION;
typedef struct { BOOLEAN IsRequestErrors; PUSBHUB_FDO_EXTENSION HubExtension; }
    USBHUB_STATUS_CHANGE_CONTEXT, *PUSBHUB_STATUS_CHANGE_CONTEXT;
typedef struct { USHORT Port; NTSTATUS Status; } USBHUB_DEBOUNCE_ENTRY, *PUSBHUB_DEBOUNCE_ENTRY;

#define PORTS 4
enum { CONNECTED = 1, ENABLED = 2, POWERED = 0x100, C_CONNECTION = 1 };
static DEVICE_OBJECT lower, root, devices[8];
static USBHUB_PORT_PDO_EXTENSION pdos[8];
static USBHUB_PORT_DATA port_data[PORTS];
static USB_HUB_DESCRIPTOR descriptor;
static USBHUB_FDO_EXTENSION hub;
static USB_PORT_STATUS_AND_CHANGE wire[PORTS + 1];
static USB_HUB_STATUS_AND_CHANGE hub_wire;
static int created, removed, invalidated, submitted, failing_port, get_hub_status_calls;
static int devices_created, waits_on_unset;

static inline LONG add(LONG *p, LONG n) { return *p += n; }
#define InterlockedIncrement(p) add(p, 1)
#define InterlockedDecrement(p) add(p, -1)
#define InterlockedExchangePointer(p, v) exchange((void **)(p), v)
static void *exchange(void **p, void *v) { void *old = *p; *p = v; return old; }
static void KeSetEvent(KEVENT *event, int increment, int wait) { *event = 1; }
#define KeWaitForSingleObject(object, ...) wait_object(object, #object)
static void wait_object(int *object, const char *name)
{
    /* Nothing else runs in this harness, so waiting on an unset event never ends. */
    if (strstr(name, "Event") && !*object) { fprintf(stderr, "hang on %s\n", name); waits_on_unset++; }
}
#define KeReleaseSemaphore(...) ((void)0)
#define KeAcquireSpinLock(...) ((void)0)
#define KeReleaseSpinLock(...) ((void)0)
#define InsertTailList(...) ((void)0)
#define ObReferenceObject(object) ((object)->references++)
#define ObDereferenceObject(object) ((object)->references--)
static void *ExAllocatePoolWithTag(int pool, size_t size, int tag) { return malloc(size); }
static void ExFreePoolWithTag(void *p, int tag) { free(p); }
static void IoInvalidateDeviceRelations(PDEVICE_OBJECT device, int type) { invalidated++; }
static void IoInvalidateDeviceState(PDEVICE_OBJECT device) { }
static void IoDeleteDevice(PDEVICE_OBJECT device) { }
static void USBH_WriteFailReasonID(PDEVICE_OBJECT device, ULONG reason) { }
static void USBH_Wait(ULONG ms) { }
static void USBH_ReleaseSerialNumber(void *pdo) { }
static void USBH_FreeCachedStrings(void *pdo) { }
static void USBH_CheckHubIdle(void *h) { }
static NTSTATUS USBH_ResetHub(void *h) { return STATUS_SUCCESS; }
static BOOLEAN USBH_IsSuperSpeedHub(void *h) { return FALSE; }
static BOOLEAN USBH_DeviceIs2xDualMode(void *pdo) { return FALSE; }
static void USBH_SyncPowerOnPort(void *h, USHORT port, BOOLEAN wait) { }
static NTSTATUS USBH_SubmitStatusChangeTransfer(void *h) { submitted++; return STATUS_PENDING; }
static void USBD_RemoveDeviceEx(void *h, void *handle, ULONG f) { removed++; }
struct IRP { BOOLEAN Cancel; struct { NTSTATUS Status; } IoStatus; };
static struct IRP reset_irp;
#define IoAcquireCancelSpinLock(...) ((void)0)
#define IoReleaseCancelSpinLock(...) ((void)0)
#define IoSetCancelRoutine(irp, routine) (irp)
#define IoCompleteRequest(...) ((void)0)
#define IoFreeIrp(...) ((void)0)
#define USBD_UnRegisterRootHubCallBack(...) ((void)0)
#define USBH_HubCancelWakeIrp(...) ((void)0)
#define USBH_HubCancelIdleIrp(...) ((void)0)
#define USBH_HubCompletePortWakeIrps(...) ((void)0)
#define USBH_CompletePowerIrp(...) ((void)0)
#define USBH_AbortInterruptPipe(...) STATUS_SUCCESS
static BOOLEAN IoCancelIrp(PIRP irp)
{
    assert(irp == &reset_irp);
    hub.ResetRequestCount = 0;
    hub.ResetEvent = 1;
    return TRUE;
}
static NTSTATUS USBH_SyncDisablePort(void *h, USHORT port)
{
    wire[port].PortStatus.AsUshort16 &= ~ENABLED;
    return STATUS_SUCCESS;
}
static NTSTATUS USBH_SyncGetPortStatus(void *h, USHORT port, PUSB_PORT_STATUS_AND_CHANGE status, ULONG length)
{
    if (port == failing_port) return STATUS_UNSUCCESSFUL;
    *status = wire[port];
    return STATUS_SUCCESS;
}
static NTSTATUS USBH_SyncClearPortStatus(void *h, USHORT port, USHORT feature)
{
    if (feature == USBHUB_FEATURE_C_PORT_CONNECTION) wire[port].PortChange.AsUshort16 &= ~C_CONNECTION;
    return STATUS_SUCCESS;
}
static NTSTATUS USBH_SyncGetHubStatus(void *h, PUSB_HUB_STATUS_AND_CHANGE status, ULONG length)
{
    get_hub_status_calls++;
    *status = hub_wire;
    return STATUS_SUCCESS;
}
static NTSTATUS USBH_SyncClearHubStatus(void *h, USHORT feature)
{
    if (feature == USBHUB_FEATURE_C_HUB_LOCAL_POWER) hub_wire.HubChange.LocalPowerChange = 0;
    else hub_wire.HubChange.OverCurrentChange = 0;
    return STATUS_SUCCESS;
}
static NTSTATUS USBH_SyncResetPort(void *h, USHORT port)
{
    if (!(wire[port].PortStatus.AsUshort16 & CONNECTED)) return STATUS_UNSUCCESSFUL;
    wire[port].PortStatus.AsUshort16 |= ENABLED;
    return STATUS_SUCCESS;
}
static NTSTATUS debounce(USHORT port)
{
    wire[port].PortChange.AsUshort16 &= ~C_CONNECTION;
    return STATUS_SUCCESS;
}
#define USBH_PortDebounce(h, port, status) debounce(port)
static NTSTATUS USBH_PortDebounceMulti(void *h, PUSBHUB_DEBOUNCE_ENTRY entries, ULONG count)
{
    for (ULONG i = 0; i < count; i++) entries[i].Status = debounce(entries[i].Port);
    return STATUS_SUCCESS;
}
static PDEVICE_OBJECT make_device(USHORT port)
{
    int i = created++;
    assert(i < 8);
    devices[i] = (DEVICE_OBJECT){ .DeviceExtension = &pdos[i] };
    pdos[i] = (USBHUB_PORT_PDO_EXTENSION){ .HubExtension = &hub, .DeviceHandle = &pdos[i], .PortNumber = port,
        .CurrentPowerState = { PowerDeviceD0 }, .DeviceDescriptor = { 0x1234, 1 } };
    port_data[port - 1].DeviceObject = &devices[i];
    return &devices[i];
}
static NTSTATUS USBH_CreateDevice(void *h, USHORT port, USB_PORT_STATUS status, ULONG try)
{
    make_device(port);
    devices_created++;
    return STATUS_SUCCESS;
}
'''

tests = r'''
static void attach(USHORT port)
{
    make_device(port);
    port_data[port - 1].ConnectionStatus = DeviceConnected;
    wire[port].PortStatus.AsUshort16 = CONNECTED | ENABLED | POWERED;
}
static void setup(void)
{
    memset(wire, 0, sizeof(wire));
    memset(port_data, 0, sizeof(port_data));
    memset(&hub_wire, 0, sizeof(hub_wire));
    created = removed = invalidated = submitted = failing_port = get_hub_status_calls = 0;
    devices_created = waits_on_unset = 0;
    descriptor.bNumberOfPorts = PORTS;
    hub = (USBHUB_FDO_EXTENSION){ .LowerPDO = &lower, .RootHubPdo = &root, .HubDescriptor = &descriptor,
        .PortData = port_data, .PendingRequestCount = 1 };
    for (int port = 1; port <= PORTS; port++) wire[port].PortStatus.AsUshort16 = POWERED;
}
static void enumerate(void)
{
    USBH_EnumerateHubPorts(&hub);
    assert(hub.PendingRequestCount == 1);
    for (int i = 0; i < created; i++) assert(devices[i].references == 0);
}
static void check_enumeration(void)
{
    /* A latched connect on a failed hub used to restart the pass forever. */
    setup();
    port_data[1].ConnectionStatus = DeviceConnected;
    hub.HubFlags = USBHUB_FDO_FLAG_DEVICE_FAILED;
    enumerate();
    assert(!(hub.HubFlags & USBHUB_FDO_FLAG_DO_ENUMERATION));

    /* The hub fails halfway through a pass that still has a latched connect. */
    setup();
    attach(1);
    failing_port = 2;
    port_data[2].ConnectionStatus = DeviceConnected;
    enumerate();
    assert(hub.HubFlags & USBHUB_FDO_FLAG_DEVICE_FAILED);

    /* A healthy hub still turns a latched connect into a device. */
    setup();
    port_data[2].ConnectionStatus = DeviceConnected;
    wire[3].PortStatus.AsUshort16 |= CONNECTED;
    enumerate();
    assert(devices_created == 1 && port_data[2].DeviceObject);
}
static void change_worker(int bitmap, USHORT queried_port)
{
    struct { USBHUB_STATUS_CHANGE_CONTEXT context; UCHAR bitmap[8]; } item = { .bitmap = { bitmap } };
    hub.PendingRequestCount++;
    hub.ResetRequestCount++;
    hub.Port = queried_port;
    if (queried_port) hub.PortStatus = wire[queried_port];
    USBH_ChangeIndicationWorker(&hub, &item);
    assert(hub.PendingRequestCount == 1 && hub.ResetRequestCount == 0 && submitted == 1);
}
static void unplug(USHORT port)
{
    wire[port].PortStatus.AsUshort16 = POWERED;
    wire[port].PortChange.AsUshort16 = C_CONNECTION;
}
static void check_port_changes(void)
{
    /* Two devices leave at once; only port 1 was queried by the interrupt. */
    setup();
    attach(1);
    attach(2);
    attach(3);
    unplug(1);
    unplug(2);
    change_worker(1 << 1 | 1 << 2, 1);
    assert(removed == 2 && !port_data[0].DeviceObject && !port_data[1].DeviceObject);
    assert(port_data[1].ConnectionStatus == NoDeviceConnected && port_data[2].DeviceObject);
    enumerate();
    assert(devices_created == 0 && port_data[2].DeviceObject);

    /* Port 2 was swapped for another device before the worker ran. */
    setup();
    attach(1);
    attach(2);
    unplug(1);
    unplug(2);
    wire[2].PortStatus.AsUshort16 |= CONNECTED;
    change_worker(1 << 1 | 1 << 2, 1);
    assert(removed == 2 && !port_data[1].DeviceObject);
    enumerate();
    assert(devices_created == 1 && port_data[1].DeviceObject == &devices[2]);
    assert(wire[2].PortStatus.AsUshort16 & ENABLED);

    /* A stale connect change must not remove a device whose port still works. */
    setup();
    attach(1);
    attach(2);
    wire[2].PortChange.AsUshort16 = C_CONNECTION;
    change_worker(1 << 2, 2);
    enumerate();
    assert(removed == 0 && port_data[1].DeviceObject == &devices[1]);

    /* Nor may the worker take a device that a port reset is re-enumerating. */
    setup();
    attach(2);
    pdos[0].DeviceHandle = NULL;
    unplug(2);
    wire[2].PortStatus.AsUshort16 |= CONNECTED;
    change_worker(1 << 2, 2);
    assert(port_data[1].DeviceObject == &devices[0]);

    /* Enumeration may be the first to see that a device is gone. */
    setup();
    attach(1);
    unplug(1);
    enumerate();
    assert(removed == 1 && !port_data[0].DeviceObject);

    /* A connect without a device survives a status read that lags behind it. */
    setup();
    port_data[1].ConnectionStatus = DeviceConnected;
    wire[2].PortChange.AsUshort16 = 1 << 4;
    change_worker(1 << 2, 0);
    assert(port_data[1].ConnectionStatus == DeviceConnected);
}
static void check_cleanup(void)
{
    /* Cancelling the status query lets the change worker finish and signal ResetEvent. */
    setup();
    hub.ResetPortIrp = &reset_irp;
    hub.ResetRequestCount = 1;
    hub.HubDescriptor = NULL;
    USBH_FdoCleanup(&hub);
    assert(waits_on_unset == 0 && hub.ResetRequestCount == 0);

    /* Once port requests keep failing no transfer is left to signal cleanup. */
    setup();
    hub.RequestErrors = USBHUB_MAX_REQUEST_ERRORS;
    hub.RootHubPdo = &lower;
    hub.PendingRequestCount++;
    failing_port = 1;
    struct { USBHUB_STATUS_CHANGE_CONTEXT context; UCHAR bitmap[8]; } item = { .bitmap = { 1 << 1 } };
    USBH_ChangeIndicationWorker(&hub, &item);
    assert(submitted == 0 && (hub.HubFlags & USBHUB_FDO_FLAG_DEVICE_FAILED) && hub.StatusChangeEvent);
}
static void check_hub_changes(void)
{
    /* The hub repeats bit 0 until its change is acknowledged. */
    setup();
    attach(1);
    hub_wire.HubChange.LocalPowerChange = 1;
    change_worker(1, 0);
    assert(get_hub_status_calls == 1 && !hub_wire.HubChange.LocalPowerChange);
    assert(removed == 0 && invalidated == 0 && port_data[0].DeviceObject);

    /* Hub and port changes can arrive in one notification. */
    setup();
    attach(1);
    unplug(1);
    hub_wire.HubChange.OverCurrentChange = 1;
    change_worker(1 | 1 << 1, 0);
    assert(!hub_wire.HubChange.OverCurrentChange && removed == 1);
    assert(!(hub.HubFlags & USBHUB_FDO_FLAG_DEVICE_FAILED));

    /* An active over-current condition fails the hub. */
    setup();
    hub_wire.HubChange.OverCurrentChange = 1;
    hub_wire.HubStatus.OverCurrent = 1;
    change_worker(1, 0);
    assert(hub.HubFlags & USBHUB_FDO_FLAG_DEVICE_FAILED);

    /* Port-only notifications do not query the hub. */
    setup();
    attach(1);
    unplug(1);
    change_worker(1 << 1, 1);
    assert(get_hub_status_calls == 0);
}
int main(void)
{
    alarm(10);
    check_enumeration();
    check_port_changes();
    check_cleanup();
    check_hub_changes();
    return 0;
}
'''

functions = [function(name, 'usbhub.h') for name in
             ('USBH_PortStatusIsConnected', 'USBH_PortStatusIsResetComplete',
              'USBH_PortStatusForceConnected', 'USBH_PortChangeHasConnect', 'USBH_PortChangeMarkConnect')]
functions += [function(name, 'usbhub.c') for name in
              ('USBH_IsVirtualXhciPort', 'USBH_ProcessHubStateChange', 'USBH_ProcessPortStateChange')]
functions += [function('USBH_IsPortDeviceReplaced', 'usbhub.c', optional=True),
              function('USBH_ChangeIndicationWorker', 'usbhub.c')]
functions.append(function('USBH_FdoCleanup', 'pnp.c'))
functions.append(function('USBH_EnumerateHubPorts', 'pnp.c'))

with tempfile.TemporaryDirectory() as work:
    exe = pathlib.Path(work) / 'test'
    subprocess.run([args.cc, '-std=gnu99', '-w', '-x', 'c', '-', '-o', str(exe)],
                   input=flags + stubs + ''.join(functions) + tests, text=True, check=True)
    subprocess.run([str(exe)], check=True)
