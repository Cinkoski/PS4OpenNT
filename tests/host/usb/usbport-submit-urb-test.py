#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Check that USB port rejects URBs it cannot carry out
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
urb_source = (args.root / "drivers/usb/usbport/urb.c").read_text()


def extract(name):
    match = re.search(r"(?ms)^(?:static\n)?(?:BOOLEAN|NTSTATUS)\n(?:NTAPI\n)?" + name +
                      r"\([^;{]*?\)\n\{.*?^\}\n", urb_source)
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
#define TRUE 1
#define FALSE 0
#define ASSERT assert
#define DPRINT1(...) ((void)0)
#define PAGE_SIZE 4096
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define USBD_STATUS_SUCCESS 0
#define USBD_STATUS_INVALID_PARAMETER 1
#define USBD_STATUS_INVALID_PIPE_HANDLE 2
#define USBD_DEFAULT_PIPE_TRANSFER 8
#define PIPE_HANDLE_FLAG_NULL_PACKET_SIZE 2
#define USBPORT_TRANSFER_TYPE_ISOCHRONOUS 0
#define USBPORT_TRANSFER_TYPE_CONTROL 1
#define USBPORT_TRANSFER_TYPE_BULK 2
#define USBPORT_TRANSFER_TYPE_INTERRUPT 3
#define URB_FUNCTION_CONTROL_TRANSFER 0x08
#define URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER 0x09
typedef unsigned char BOOLEAN;
typedef int NTSTATUS, USBD_STATUS;
typedef int LONG;
typedef uint16_t USHORT;
typedef uint32_t ULONG;
typedef void *PVOID;
typedef struct { ULONG TransferType, MaxTransferSize; }
    USBPORT_ENDPOINT_PROPERTIES, *PUSBPORT_ENDPOINT_PROPERTIES;
typedef struct { USBPORT_ENDPOINT_PROPERTIES EndpointProperties; } USBPORT_ENDPOINT, *PUSBPORT_ENDPOINT;
typedef struct { ULONG Flags; PUSBPORT_ENDPOINT Endpoint; } USBPORT_PIPE_HANDLE, *PUSBPORT_PIPE_HANDLE;
typedef struct { LONG DeviceHandleLock; USBPORT_PIPE_HANDLE PipeHandle; }
    USBPORT_DEVICE_HANDLE, *PUSBPORT_DEVICE_HANDLE;
struct _URB_HEADER { USHORT Function; USBD_STATUS Status; PVOID UsbdDeviceHandle; ULONG UsbdFlags; };
struct _URB_CONTROL_TRANSFER { struct _URB_HEADER Hdr; PVOID PipeHandle; ULONG TransferFlags, TransferBufferLength;
    PVOID TransferBuffer, TransferBufferMDL, UrbLink; struct { PVOID Reserved8[1]; } hca; };
typedef union { struct _URB_HEADER UrbHeader; struct _URB_CONTROL_TRANSFER UrbControlTransfer; } URB, *PURB;
typedef struct { PVOID DeviceExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct { struct { NTSTATUS Status; } IoStatus; } IRP, *PIRP;

static USBPORT_ENDPOINT endpoint;
static USBPORT_PIPE_HANDLE pipe = { 0, &endpoint };
static USBPORT_DEVICE_HANDLE device = { .DeviceHandleLock = 1, .PipeHandle = { 0, &endpoint } };
static int allocated;
#define USBPORT_DumpingURB(urb) ((void)(urb))
static BOOLEAN USBPORT_ValidatePipeHandle(PUSBPORT_DEVICE_HANDLE handle, PUSBPORT_PIPE_HANDLE item)
{ return item == &pipe || item == &handle->PipeHandle; }
static NTSTATUS USBPORT_ValidateTransferParametersURB(PURB urb) { (void)urb; return STATUS_SUCCESS; }
static USBD_STATUS USBPORT_AllocateTransfer(PDEVICE_OBJECT fdo, PURB urb, PUSBPORT_DEVICE_HANDLE handle,
                                            PIRP irp, PVOID event)
{ (void)fdo; (void)urb; (void)handle; (void)irp; (void)event; allocated++; return USBD_STATUS_SUCCESS; }
static NTSTATUS USBPORT_USBDStatusToNtStatus(PURB urb, USBD_STATUS status)
{
    urb->UrbHeader.Status = status;
    return status == USBD_STATUS_SUCCESS ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}
"""

tests = r"""
static BOOLEAN validate(ULONG type, ULONG limit, ULONG length)
{
    URB urb = { .UrbControlTransfer = { .PipeHandle = &pipe, .TransferBufferLength = length } };
    IRP irp = { { 0 } };
    NTSTATUS status;

    urb.UrbHeader.Function = URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER;
    urb.UrbHeader.UsbdDeviceHandle = &device;
    endpoint.EndpointProperties.TransferType = type;
    endpoint.EndpointProperties.MaxTransferSize = limit;
    allocated = 0;
    status = USBPORT_ValidateURB(NULL, &irp, &urb, FALSE, FALSE);
    assert(allocated == NT_SUCCESS(status));
    assert(NT_SUCCESS(status) == (urb.UrbHeader.Status == USBD_STATUS_SUCCESS));
    return NT_SUCCESS(status);
}

static void test_length(void)
{
    /* The limit itself is fine, one byte more would stop the system. */
    assert(validate(USBPORT_TRANSFER_TYPE_BULK, 0x40000, 0x40000));
    assert(!validate(USBPORT_TRANSFER_TYPE_BULK, 0x40000, 0x40001));
    assert(!validate(USBPORT_TRANSFER_TYPE_BULK, 0x400000, 0x400001));
    assert(!validate(USBPORT_TRANSFER_TYPE_INTERRUPT, 0x10000, 0x10001));
    assert(!validate(USBPORT_TRANSFER_TYPE_CONTROL, 0x10000, 0x10001));
    assert(!validate(USBPORT_TRANSFER_TYPE_ISOCHRONOUS, 0x1000000, 0x1000001));

    /* Small endpoints still have their transfers divided. */
    assert(validate(USBPORT_TRANSFER_TYPE_BULK, 0x1000, 0x10000));
    assert(validate(USBPORT_TRANSFER_TYPE_INTERRUPT, 0x400, 0x401));
    assert(!validate(USBPORT_TRANSFER_TYPE_CONTROL, 0x1000, 0x1001));

    /* A pipe without bandwidth has no endpoint behind it. */
    pipe.Flags = PIPE_HANDLE_FLAG_NULL_PACKET_SIZE;
    pipe.Endpoint = (PUSBPORT_ENDPOINT)-1;
    assert(!validate(USBPORT_TRANSFER_TYPE_BULK, 0x1000, 0));
    pipe = (USBPORT_PIPE_HANDLE){ 0, &endpoint };
}

int main(void)
{
    test_length();
    return 0;
}
"""

functions = "\n".join(extract(name) for name in (
    "USBPORT_IsTransferLengthSupported", "USBPORT_ValidateURB"))

with tempfile.TemporaryDirectory() as work:
    exe = str(Path(work) / "usbport-submit-urb")
    subprocess.run([args.cc, "-std=gnu99", "-g", "-Werror", "-x", "c", "-", "-o", exe],
                   input=stubs + functions + tests, text=True, check=True)
    subprocess.run([exe], check=True, cwd=work)
