#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Check the lifetime of USBPORT static stream handles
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
urb_source = (usbport / "urb.c").read_text()
endpoint_source = (usbport / "endpoint.c").read_text()
device_source = (usbport / "device.c").read_text()


def extract(source, name):
    match = re.search(r"(?ms)^(?:static\n)?(?:VOID|BOOLEAN|NTSTATUS|ULONG)\n(?:NTAPI\n)?" + name +
                      r"\([^;{]*?\)\n\{.*?^\}\n", source)
    if not match:
        raise RuntimeError(f"{name} not found")
    return match.group(0)


# Closing a base pipe must drop its stream handles while the endpoint is valid.
close_pipe = extract(endpoint_source, "USBPORT_ClosePipe")
assert close_pipe.index("USBPORT_CloseStaticStreamsInternal(FdoDevice, DeviceHandle, PipeHandle, FALSE)") < \
       close_pipe.index("Endpoint->DeviceHandle = NULL")
# After a port reset only the base pipe may reopen the shared endpoint.
restore = extract(device_source, "USBPORT_RestoreDevice")
assert re.search(r"USBPORT_AddPipeHandle\(NewDeviceHandle, PipeHandle\);.*?if \(!PipeHandle->BasePipe &&.*?"
                 r"Packet->ReopenEndpoint", restore, re.S)

fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define IN
#define _In_
#define NTAPI
#define VOID void
#define TRUE 1
#define FALSE 0
#define ASSERT assert
#define DPRINT(...) ((void)0)
#define DPRINT1(...) ((void)0)
#define USB_PORT_TAG 0
#define NonPagedPool 0
#define MP_STATUS_SUCCESS 0
#define UsbSuperSpeed 3
#define USBPORT_TRANSFER_TYPE_BULK 2
#define PIPE_HANDLE_FLAG_CLOSED 1
#define URB_OPEN_STATIC_STREAMS_VERSION_100 0x100
#define CONTAINING_RECORD(p, t, f) ((t *)((char *)(p) - offsetof(t, f)))
#define RtlZeroMemory(p, n) memset(p, 0, n)
enum { USBD_STATUS_SUCCESS, USBD_STATUS_INVALID_PARAMETER, USBD_STATUS_INVALID_PIPE_HANDLE,
       USBD_STATUS_ERROR_BUSY, USBD_STATUS_NOT_SUPPORTED, USBD_STATUS_INSUFFICIENT_RESOURCES };
#define InterlockedIncrement(p) (++*(p))
#define InterlockedDecrement(p) (--*(p))
typedef unsigned char BOOLEAN, UCHAR, *PUCHAR;
typedef unsigned short USHORT;
typedef int NTSTATUS, MPSTATUS;
typedef uint32_t ULONG;
typedef ULONG *PULONG;
typedef void *PVOID;
typedef struct _LIST_ENTRY { struct _LIST_ENTRY *Flink, *Blink; } LIST_ENTRY, *PLIST_ENTRY;
static void InitializeListHead(PLIST_ENTRY h) { h->Flink = h->Blink = h; }
static void RemoveEntryList(PLIST_ENTRY e) { e->Blink->Flink = e->Flink; e->Flink->Blink = e->Blink; }
static void InsertTailList(PLIST_ENTRY h, PLIST_ENTRY e)
{ e->Flink = h; e->Blink = h->Blink; h->Blink->Flink = e; h->Blink = e; }
typedef struct { ULONG TransferType, DeviceSpeed, Reserved6, MaxTransferSize; } USBPORT_ENDPOINT_PROPERTIES;
typedef struct { USBPORT_ENDPOINT_PROPERTIES EndpointProperties; } USBPORT_ENDPOINT, *PUSBPORT_ENDPOINT;
typedef struct _USBPORT_PIPE_HANDLE { ULONG Flags, PipeFlags; int EndpointDescriptor;
    BOOLEAN SsCompanionValid; UCHAR SsCompanionMaxBurst, SsCompanionAttributes; USHORT SsCompanionBytesPerInterval;
    PUSBPORT_ENDPOINT Endpoint; ULONG StreamId, StreamCount; struct _USBPORT_PIPE_HANDLE *BasePipe;
    LIST_ENTRY StreamList, StreamLink, PipeLink; } USBPORT_PIPE_HANDLE, *PUSBPORT_PIPE_HANDLE;
typedef struct { LIST_ENTRY PipeHandleList; volatile int StreamPipeCount; }
    USBPORT_DEVICE_HANDLE, *PUSBPORT_DEVICE_HANDLE;
typedef struct { MPSTATUS (*ReopenEndpoint)(PVOID, USBPORT_ENDPOINT_PROPERTIES *, PVOID); }
    USBPORT_REGISTRATION_PACKET, *PUSBPORT_REGISTRATION_PACKET;
typedef struct { USBPORT_REGISTRATION_PACKET Packet; } USBPORT_MINIPORT_INTERFACE;
typedef struct { USBPORT_MINIPORT_INTERFACE *MiniPortInterface; PVOID MiniPortExt; }
    USBPORT_DEVICE_EXTENSION, *PUSBPORT_DEVICE_EXTENSION;
typedef struct { PUSBPORT_DEVICE_EXTENSION DeviceExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct { PVOID PipeHandle; ULONG StreamID, MaximumTransferSize, PipeFlags; }
    USBD_STREAM_INFORMATION, *PUSBD_STREAM_INFORMATION;
typedef struct { struct { PVOID UsbdDeviceHandle; } UrbHeader;
    struct { PVOID PipeHandle; ULONG NumberOfStreams; USHORT StreamInfoVersion, StreamInfoSize;
             PUSBD_STREAM_INFORMATION Streams; } UrbOpenStaticStreams; } URB, *PURB;
static int allocations, allocation_limit, opened;
static BOOLEAN refuse, queued, no_sampler;
static PVOID ExAllocatePoolWithTag(int type, size_t size, int tag)
{ (void)type; (void)tag; if (allocations == allocation_limit) return NULL; allocations++; return malloc(size); }
static void ExFreePoolWithTag(PVOID p, int tag) { (void)tag; allocations--; free(p); }
static NTSTATUS USBPORT_USBDStatusToNtStatus(PURB urb, int status) { (void)urb; return status; }
static BOOLEAN USBPORT_EndpointHasQueuedTransfers(PDEVICE_OBJECT f, PUSBPORT_ENDPOINT e, PULONG c)
{ (void)f; (void)e; (void)c; return queued; }
static NTSTATUS USBPORT_StartStreamSampler(PDEVICE_OBJECT f) { (void)f; return no_sampler ? -1 : 0; }
#define NT_SUCCESS(s) ((s) >= 0)
static MPSTATUS reopen(PVOID ext, USBPORT_ENDPOINT_PROPERTIES *properties, PVOID endpoint)
{ (void)ext; (void)endpoint; if (properties->Reserved6 && refuse) return 1;
  opened = properties->Reserved6; return MP_STATUS_SUCCESS; }
"""

tests = r"""
static USBPORT_MINIPORT_INTERFACE miniport = { { reopen } };
static USBPORT_DEVICE_EXTENSION extension = { &miniport, NULL };
static DEVICE_OBJECT fdo = { &extension };
static USBPORT_DEVICE_HANDLE device;
static USBPORT_ENDPOINT endpoint = { { USBPORT_TRANSFER_TYPE_BULK, UsbSuperSpeed, 0, 0x100000 } };
static USBPORT_PIPE_HANDLE pipe = { .Endpoint = &endpoint, .SsCompanionValid = TRUE, .SsCompanionAttributes = 4 };
static USBD_STREAM_INFORMATION streams[32];

static NTSTATUS open_streams(PVOID handle, ULONG count)
{
    URB urb = { { &device }, { handle, count, URB_OPEN_STATIC_STREAMS_VERSION_100, sizeof(streams[0]), streams } };
    return USBPORT_HandleOpenStaticStreams(&fdo, &urb);
}

static ULONG handles(void)
{
    ULONG count = 0;
    for (PLIST_ENTRY e = device.PipeHandleList.Flink; e != &device.PipeHandleList; e = e->Flink) count++;
    return count;
}

int main(void)
{
    URB urb = { { &device }, { &pipe, 0, 0, 0, NULL } };

    allocation_limit = 1000;
    InitializeListHead(&device.PipeHandleList);
    InitializeListHead(&pipe.StreamList);
    USBPORT_AddPipeHandle(&device, &pipe);

    /* The endpoint companion limits the count, and none means no streams. */
    assert(open_streams(&pipe, 32) == USBD_STATUS_NOT_SUPPORTED);
    assert(open_streams(&pipe, 12) == USBD_STATUS_INVALID_PARAMETER);
    pipe.SsCompanionAttributes = 0;
    assert(open_streams(&pipe, 2) == USBD_STATUS_NOT_SUPPORTED);
    pipe.SsCompanionAttributes = 4;
    pipe.SsCompanionValid = FALSE;
    assert(open_streams(&pipe, 16) == USBD_STATUS_NOT_SUPPORTED);
    pipe.SsCompanionValid = TRUE;

    /* A failure at any step leaves the plain pipe behind. */
    queued = TRUE;
    assert(open_streams(&pipe, 16) == USBD_STATUS_ERROR_BUSY);
    queued = FALSE;
    refuse = TRUE;
    assert(open_streams(&pipe, 16) == USBD_STATUS_NOT_SUPPORTED);
    refuse = FALSE;
    assert(endpoint.EndpointProperties.Reserved6 == 0 && handles() == 1);
    allocation_limit = 7;
    assert(open_streams(&pipe, 16) == USBD_STATUS_INSUFFICIENT_RESOURCES);
    assert(!allocations && !opened && !pipe.StreamCount && handles() == 1);
    allocation_limit = 1000;
    no_sampler = TRUE;
    assert(open_streams(&pipe, 16) == USBD_STATUS_INSUFFICIENT_RESOURCES && !opened);
    no_sampler = FALSE;
    assert(!device.StreamPipeCount);

    assert(open_streams(&pipe, 16) == USBD_STATUS_SUCCESS);
    assert(opened == 16 && handles() == 17 && device.StreamPipeCount == 1);
    for (ULONG i = 0; i < 16; i++)
    {
        PUSBPORT_PIPE_HANDLE handle = streams[i].PipeHandle;
        assert(streams[i].StreamID == i + 1 && handle->StreamId == i + 1);
        assert(handle->BasePipe == &pipe && USBPORT_ValidatePipeHandle(&device, handle));
    }
    assert(open_streams(&pipe, 16) == USBD_STATUS_ERROR_BUSY);
    assert(open_streams(streams[0].PipeHandle, 16) == USBD_STATUS_INVALID_PIPE_HANDLE);

    /* Streams with transfers stay open, idle ones all go away. */
    queued = TRUE;
    assert(USBPORT_HandleCloseStaticStreams(&fdo, &urb) == USBD_STATUS_ERROR_BUSY && handles() == 17);
    queued = FALSE;
    assert(USBPORT_HandleCloseStaticStreams(&fdo, &urb) == USBD_STATUS_SUCCESS);
    assert(!allocations && !opened && handles() == 1 && !device.StreamPipeCount);

    /* A closing base pipe takes its handles along without a reopen. */
    assert(open_streams(&pipe, 16) == USBD_STATUS_SUCCESS);
    USBPORT_CloseStaticStreamsInternal(&fdo, &device, &pipe, FALSE);
    assert(!allocations && opened == 16 && handles() == 1 && !device.StreamPipeCount);
    return 0;
}
"""
program = fixture + "".join(extract(source, name) for source, name in (
    (endpoint_source, "USBPORT_AddPipeHandle"), (endpoint_source, "USBPORT_RemovePipeHandle"),
    (endpoint_source, "USBPORT_CloseStaticStreamsInternal"), (endpoint_source, "USBPORT_ValidatePipeHandle"),
    (urb_source, "USBPORT_IsPowerOfTwo"), (urb_source, "USBPORT_GetCompanionStreams"),
    (urb_source, "USBPORT_HandleOpenStaticStreams"), (urb_source, "USBPORT_HandleCloseStaticStreams"))) + tests

with tempfile.TemporaryDirectory(prefix="usbport-streams-") as directory:
    path = Path(directory)
    (path / "test.c").write_text(program)
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-O1", "-g",
                    "-fsanitize=undefined", "-fsanitize-undefined-trap-on-error",
                    str(path / "test.c"), "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True)
print("USBPORT stream handle tests passed")
