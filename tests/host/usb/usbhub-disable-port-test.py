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
fixture = r'''
#include <assert.h>
#include <stdint.h>
#define IN
#define NTAPI
#define DPRINT1(...) ((void)0)
#define NT_ERROR(s) ((s) < 0)
#define USBHUB_FDO_FLAG_DEVICE_FAILED 8
typedef int NTSTATUS;
typedef uint16_t USHORT;
typedef struct { int HubFlags; } USBHUB_FDO_EXTENSION, *PUSBHUB_FDO_EXTENSION;
static int requests, refuse;
static NTSTATUS USBH_SyncDisablePort(PUSBHUB_FDO_EXTENSION hub, USHORT port)
{
    requests++;
    return refuse ? -1 : 0;
}
static void clean_up(PUSBHUB_FDO_EXTENSION HubExtension, USHORT Port)
{
''' + cleanup[0] + r'''
}
int main(void)
{
    /* One port that refuses to be disabled must not fail the hub and its other ports. */
    USBHUB_FDO_EXTENSION hub = { 0 };
    refuse = 1;
    clean_up(&hub, 1);
    assert(requests == 1 && hub.HubFlags == 0);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as work:
    exe = pathlib.Path(work) / 'test'
    subprocess.run([args.cc, '-std=gnu99', '-w', '-x', 'c', '-', '-o', str(exe)],
                   input=fixture, text=True, check=True)
    subprocess.run([str(exe)], check=True)
