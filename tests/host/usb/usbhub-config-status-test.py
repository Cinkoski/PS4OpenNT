#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# PURPOSE: Exercise configuration reads and descriptor failure handling.
import argparse
import pathlib
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
source = (pathlib.Path(args.root) / 'drivers/usb/usbhub/usbhub.c').read_text()
function = re.search(r'(?ms)^NTSTATUS\nNTAPI\nUSBH_GetConfigurationDescriptor\(.*?^\}', source)
assert function

fixture = r'''
#include <stdint.h>
#include <stdlib.h>
#define IN
#define NTAPI
#define NonPagedPool 0
#define USB_HUB_TAG 0
#define MAXUCHAR 255
#define max(a, b) ((a) > (b) ? (a) : (b))
#define TRUE 1
#define DPRINT(...) ((void)0)
#define DPRINT1(...) ((void)0)
#define USBHUB_CFG_TRACE(...) ((void)0)
#define STATUS_SUCCESS ((NTSTATUS)0)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xc000009a)
#define STATUS_DEVICE_DATA_ERROR ((NTSTATUS)0xc000009c)
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xc00000b5)
#define NT_SUCCESS(s) ((s) >= 0)
typedef int32_t NTSTATUS;
typedef unsigned char UCHAR, *PUCHAR;
typedef uint32_t ULONG;
typedef size_t SIZE_T;
typedef void *PDEVICE_OBJECT;
#pragma pack(push, 1)
typedef struct {
    UCHAR bLength, bDescriptorType;
    uint16_t wTotalLength;
    UCHAR rest[5];
} USB_CONFIGURATION_DESCRIPTOR, *PUSB_CONFIGURATION_DESCRIPTOR;
#pragma pack(pop)
static int mode, reads;
static size_t last_allocation;
static ULONG requests[3];
static void *ExAllocatePoolWithTag(int pool, size_t size, int tag) {
    (void)pool; (void)tag;
    last_allocation = size;
    return mode == 4 ? NULL : calloc(1, size);
}
static void ExFreePool(void *p) { free(p); }
static NTSTATUS USBH_SyncGetDeviceConfigurationDescriptor(
    PDEVICE_OBJECT device, PUSB_CONFIGURATION_DESCRIPTOR config,
    ULONG requested, ULONG *returned) {
    (void)device;
    if (reads >= 3) return STATUS_IO_TIMEOUT;
    requests[reads++] = requested;
    if (mode == 0 || (mode == 5 && reads == 2)) {
        *returned = 0;
        return STATUS_IO_TIMEOUT;
    }
    if (mode == 1) { *returned = 8; return STATUS_SUCCESS; }
    config->wTotalLength = (mode == 2 || mode == 5 || mode == 6) ? 300 :
                           mode == 7 ? 0 :
                           mode == 8 ? (reads > 1 ? 320 : 300) : 18;
    *returned = mode == 2 && reads == 2 ? 9 : requested;
    return STATUS_SUCCESS;
}
''' + function.group(0) + r'''
int main(void) {
    const NTSTATUS expected[] = {
        STATUS_IO_TIMEOUT, STATUS_DEVICE_DATA_ERROR, STATUS_DEVICE_DATA_ERROR,
        STATUS_SUCCESS, STATUS_INSUFFICIENT_RESOURCES, STATUS_IO_TIMEOUT,
        STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS
    };
    for (mode = 0; mode < 9; mode++) {
        PUSB_CONFIGURATION_DESCRIPTOR result = NULL;
        reads = 0;
        NTSTATUS status = USBH_GetConfigurationDescriptor(NULL, &result);
        if (status != expected[mode] || (!!result != NT_SUCCESS(expected[mode])))
            return mode + 1;
        if (mode == 3 && (reads != 1 || requests[0] != 255))
            return 10;
        if (mode == 6 && (reads != 2 || requests[0] != 255 || requests[1] != 300))
            return 11;
        if (mode == 7 && (reads != 1 || requests[0] != 255))
            return 12;
        if (mode == 7 && last_allocation < 25)
            return 14;
        if (mode == 8 && (reads != 3 || requests[0] != 255 || requests[1] != 300 || requests[2] != 320))
            return 13;
        ExFreePool(result);
    }
    return 0;
}
'''
with tempfile.TemporaryDirectory() as work:
    exe = pathlib.Path(work) / 'test'
    subprocess.run([args.cc, '-std=c99', '-x', 'c', '-', '-o', str(exe)],
                   input=fixture, text=True, check=True)
    subprocess.run([str(exe)], check=True)
