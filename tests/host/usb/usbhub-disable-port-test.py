#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# PURPOSE: Check how the hub driver disables a port and handles a refused request.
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

# What enumeration does with a port that it could not enumerate.
cleanup = re.search(r'\n {8}if \(NT_ERROR\(USBH_SyncDisablePort\(HubExtension, Port\)\)\)\n {8}\{.*?\n {8}\}\n',
                    (base / 'pnp.c').read_text(), re.S)
assert cleanup

source = (base / 'usbhub.c').read_text()
functions = ''.join(re.search(r'(?ms)^(?:NTSTATUS|BOOLEAN)\nNTAPI\n' + name + r'\(IN.*?^\}\n', source)[0]
                    for name in ('USBH_IsSuperSpeedHub', 'USBH_SyncDisablePort'))
fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#define IN
#define NTAPI
#define DPRINT1(...) ((void)0)
#define NT_ERROR(s) ((s) < 0)
#define USBHUB_FDO_FLAG_DEVICE_FAILED 8
typedef int NTSTATUS;
typedef uint16_t USHORT;
#define TRUE 1
#define STATUS_SUCCESS 0
#define NT_SUCCESS(s) ((s) >= 0)
#define USB_30_HUB_DESCRIPTOR_TYPE 0x2A
#define USBHUB_FEATURE_PORT_ENABLE 1
enum { BMREQUEST_TO_DEVICE, BMREQUEST_CLASS, BMREQUEST_HOST_TO_DEVICE = 0, URB_FUNCTION_CLASS_OTHER = 0x1F,
       USB_REQUEST_CLEAR_FEATURE = 1 };
typedef int BOOLEAN;
typedef struct { int B, Recipient, Type, Dir; } BM_REQUEST_TYPE;
typedef struct { unsigned char bDescriptorType; } HUB_DESCRIPTOR;
typedef struct { struct { struct { struct { USHORT PortEnabledDisabled; } Usb20PortStatus; } PortStatus; } PortStatus; }
    USBHUB_PORT_DATA, *PUSBHUB_PORT_DATA;
typedef struct { int HubFlags; void *LowerPDO, *RootHubPdo; HUB_DESCRIPTOR *HubDescriptor; PUSBHUB_PORT_DATA PortData; }
    USBHUB_FDO_EXTENSION, *PUSBHUB_FDO_EXTENSION;
static int requests, refuse;
static NTSTATUS USBH_Transact(PUSBHUB_FDO_EXTENSION hub, void *buffer, int length, int direction, int function,
                              BM_REQUEST_TYPE type, int request, USHORT value, USHORT index)
{
    assert(request == USB_REQUEST_CLEAR_FEATURE && value == USBHUB_FEATURE_PORT_ENABLE && index == 1);
    requests++;
    return refuse ? -1 : 0;
}
''' + functions + r'''
static void clean_up(PUSBHUB_FDO_EXTENSION HubExtension, USHORT Port)
{
''' + cleanup[0] + r'''
}
int main(void)
{
    /* One port that refuses to be disabled must not fail the hub and its other ports. */
    USBHUB_PORT_DATA port = { 0 };
    HUB_DESCRIPTOR usb2 = { 0x29 }, usb3 = { USB_30_HUB_DESCRIPTOR_TYPE };
    USBHUB_FDO_EXTENSION hub = { 0, &port, &usb2, &usb2, &port };
    refuse = 1;
    clean_up(&hub, 1);
    assert(requests == 1 && hub.HubFlags == 0);

    /* A USB 2 hub, and a root hub of either speed, gets the request. */
    refuse = requests = 0;
    port.PortStatus.PortStatus.Usb20PortStatus.PortEnabledDisabled = 1;
    assert(USBH_SyncDisablePort(&hub, 1) == 0 && requests == 1);
    assert(!port.PortStatus.PortStatus.Usb20PortStatus.PortEnabledDisabled);
    hub.HubDescriptor = &usb3;
    hub.RootHubPdo = hub.LowerPDO;
    assert(USBH_SyncDisablePort(&hub, 1) == 0 && requests == 2);

    /* A SuperSpeed hub has no such feature and would stall. */
    hub.RootHubPdo = 0;
    refuse = 1;
    assert(USBH_SyncDisablePort(&hub, 1) == 0 && requests == 2);

    /* The descriptor is gone after a failed start. */
    refuse = 0;
    hub.HubDescriptor = 0;
    assert(USBH_SyncDisablePort(&hub, 1) == 0 && requests == 3);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as work:
    exe = pathlib.Path(work) / 'test'
    subprocess.run([args.cc, '-std=gnu99', '-w', '-x', 'c', '-', '-o', str(exe)],
                   input=fixture, text=True, check=True)
    subprocess.run([str(exe)], check=True)
