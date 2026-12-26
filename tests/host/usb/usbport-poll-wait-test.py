#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
source = (args.root / "drivers/usb/usbport/usbport.c").read_text()

def extract(name):
    match = re.search(r"(?ms)^NTSTATUS\s+NTAPI\n" + name + r"\(.*?^\}", source)
    if not match:
        raise RuntimeError(f"{name} not found")
    return match.group(0)

fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
typedef uint64_t ULONGLONG;
typedef int64_t LONGLONG;
typedef uint32_t ULONG;
typedef unsigned char KIRQL;
typedef int NTSTATUS;
typedef void *PVOID;
typedef struct { LONGLONG QuadPart; } LARGE_INTEGER;
typedef struct { int Flags; void *MiniPortExt; } USBPORT_DEVICE_EXTENSION, *PUSBPORT_DEVICE_EXTENSION;
typedef struct { PUSBPORT_DEVICE_EXTENSION DeviceExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;
typedef struct { int signalled; } KEVENT, *PKEVENT;
#define IN
#define NTAPI
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_TIMEOUT 0x102
#define KernelMode 0
#define Executive 0
#define PASSIVE_LEVEL 0
#define DISPATCH_LEVEL 2
#define USBPORT_FLAG_HC_POLLING 1
static ULONGLONG now, event_at;
static KIRQL irql;
static int polls, waits;
static ULONG KeQueryTimeIncrement(void) { return 156250; }
static ULONGLONG KeQueryInterruptTimePrecise(ULONGLONG *qpc) { if (qpc) *qpc = now; return now; }
static KIRQL KeGetCurrentIrql(void) { return irql; }
static void KeStallExecutionProcessor(ULONG us) { now += us * 10; }
static NTSTATUS KeDelayExecutionThread(int mode, int alertable, LARGE_INTEGER *interval)
{
    ULONGLONG requested = interval->QuadPart < 0 ? -interval->QuadPart : 0;
    (void)mode; (void)alertable;
    now += ((requested + 156249) / 156250) * 156250;
    waits++;
    return STATUS_SUCCESS;
}
static NTSTATUS KeWaitForSingleObject(PKEVENT event, int reason, int mode, int alertable, LARGE_INTEGER *interval)
{ (void)reason; (void)mode; (void)alertable; now += -interval->QuadPart; return event->signalled ? STATUS_SUCCESS : STATUS_TIMEOUT; }
static int KeReadStateEvent(PKEVENT event) { return event->signalled || (event_at && now >= event_at); }
static void USBPORT_PollMiniport(PDEVICE_OBJECT device) { (void)device; polls++; }
static NTSTATUS USBPORT_Wait(PVOID extension, ULONG ms)
{ (void)extension; now += ms * 10000; return STATUS_SUCCESS; }
""" + extract("USBPORT_WaitForController") + "\n" + extract("USBPORT_WaitForEvent") + r"""
int main(void)
{
    USBPORT_DEVICE_EXTENSION ext = { .Flags = USBPORT_FLAG_HC_POLLING };
    DEVICE_OBJECT dev = { .DeviceExtension = &ext };
    KEVENT event = {0};
    now = polls = waits = 0;
    assert(USBPORT_WaitForController(&dev, 100) == STATUS_SUCCESS);
    if (now < 1000000 || now > 1312500) fprintf(stderr, "controller waited %llu 100ns units\n", (unsigned long long)now);
    assert(now >= 1000000 && now <= 1312500 && polls > 0);
    now = polls = waits = 0;
    assert(USBPORT_WaitForController(&dev, 1) == STATUS_SUCCESS);
    assert(now >= 10000 && now <= 12500 && polls > 0);
    now = polls = waits = 0;
    assert(USBPORT_WaitForEvent(&dev, &event, 100) == STATUS_TIMEOUT);
    if (now < 1000000 || now > 1312500) fprintf(stderr, "event waited %llu 100ns units\n", (unsigned long long)now);
    assert(now >= 1000000 && now <= 1312500 && polls > 0);
    now = polls = waits = 0;
    event_at = 50000;
    assert(USBPORT_WaitForEvent(&dev, &event, 100) == STATUS_SUCCESS);
    assert(polls > 0 && now < 1000000);
    event_at = 0;
    now = polls = waits = 0;
    irql = DISPATCH_LEVEL;
    assert(USBPORT_WaitForEvent(&dev, &event, 5) == STATUS_TIMEOUT);
    assert(now >= 50000 && now <= 52500 && waits == 0);
    irql = PASSIVE_LEVEL;
    now = polls = 0;
    assert(USBPORT_WaitForEvent(&dev, &event, 0) == STATUS_TIMEOUT);
    assert(now == 0 && polls == 1);
    ext.Flags = 0;
    now = polls = 0;
    assert(USBPORT_WaitForController(&dev, 10) == STATUS_SUCCESS && now == 100000 && polls == 0);
    now = 0;
    assert(USBPORT_WaitForEvent(&dev, &event, 10) == STATUS_TIMEOUT && now == 100000);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as work:
    exe = str(Path(work) / "usbport-poll-wait")
    subprocess.run([args.cc, "-std=c99", "-Werror", "-x", "c", "-", "-o", exe],
                   input=fixture, text=True, check=True)
    subprocess.run([exe], check=True, cwd=work)
