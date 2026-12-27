#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Check how USB storage sizes its transfers when it starts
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
fdo_source = (usbstor / "fdo.c").read_text()


def extract(name):
    match = re.search(r"(?ms)^(?:static\n)?(?:ULONG|NTSTATUS)\n(?:NTAPI\n)?" + name +
                      r"\([^;{]*?\)\n\{.*?^\}\n", fdo_source)
    if not match:
        raise RuntimeError(f"{name} not found")
    return match.group(0)


stubs = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define IN
#define OUT
#define TRUE 1
#define FALSE 0
#define PAGE_SIZE 4096
#define DPRINT1(...) ((void)0)
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define max(a, b) ((a) > (b) ? (a) : (b))
typedef int NTSTATUS;
typedef uint8_t UCHAR, *PUCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG, *PULONG;
typedef void *USBD_HANDLE;
typedef struct { int id; } GUID;
static const GUID GUID_USB_CAPABILITY_STATIC_STREAMS = { 1 };
static const GUID GUID_PS4_USB_CAPABILITY_BULK_TRANSFER_LIMIT = { 2 };

static USHORT streams;
static ULONG bulk_limit;
static NTSTATUS USBD_QueryUsbCapability(USBD_HANDLE handle, const GUID *type, ULONG length, PUCHAR out, PULONG result)
{
    (void)handle;
    (void)result;
    if (type->id == 1)
    {
        assert(length == sizeof(streams));
        if (!streams)
            return STATUS_NOT_SUPPORTED;
        memcpy(out, &streams, sizeof(streams));
        return STATUS_SUCCESS;
    }
    assert(type->id == 2 && length == sizeof(bulk_limit));
    if (!bulk_limit)
        return STATUS_NOT_SUPPORTED;
    memcpy(out, &bulk_limit, sizeof(bulk_limit));
    return STATUS_SUCCESS;
}
"""

tests = r"""
static ULONG length(USHORT max_streams, ULONG limit)
{
    streams = max_streams;
    bulk_limit = limit;
    return USBSTOR_QueryMaxTransferLength(NULL);
}

static void test_transfer_length(void)
{
    assert(length(0, 0x400000) == 0x10000);     /* USB 2 */
    assert(length(16, 0x400000) == 0x80000);    /* USB 3 */
    assert(length(16, 0) == 0x80000);           /* USB port without the query */
    assert(length(16, 0x40000) == 0x40000);     /* no contiguous bounce pool */
    assert(length(16, 0x40100) == 0x40000);
}

int main(void)
{
    test_transfer_length();
    return 0;
}
"""

defines = "".join(re.findall(r"(?m)^#define (?:USBSTOR_USB\w+|USB_MAXCHILDREN) .*\n",
                             (usbstor / "usbstor.h").read_text()))
functions = "\n".join(extract(name) for name in ("USBSTOR_QueryMaxTransferLength",))

with tempfile.TemporaryDirectory() as work:
    exe = str(Path(work) / "usbstor-start")
    subprocess.run([args.cc, "-std=gnu99", "-g", "-Werror", "-x", "c", "-", "-o", exe],
                   input=stubs + defines + functions + tests, text=True, check=True)
    subprocess.run([exe], check=True, cwd=work)
