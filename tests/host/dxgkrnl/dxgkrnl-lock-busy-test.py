#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/directx/dxgkrnl/d3dkmt.c").read_text()
function = re.search(
    r"^static NTSTATUS\nDxgkpBeginSynchronizedLock\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
if not function:
    raise RuntimeError("Could not extract DxgkpBeginSynchronizedLock")

fixture = r"""
#include <assert.h>
#include <stdint.h>

#define _In_

typedef int NTSTATUS;
typedef int BOOLEAN;
typedef void *PVOID;
typedef uint32_t ULONG;
typedef struct { BOOLEAN Discard, DonotWait, ReadOnly, IgnoreReadSync, IgnoreSync; }
    D3DDDICB_LOCKFLAGS;
typedef struct { int unused; } DXGKRNL_ADAPTER, *PDXGKRNL_ADAPTER;
typedef struct { int unused; } DXGKRNL_DEVICE, *PDXGKRNL_DEVICE;
typedef struct { int unused; } DXGKVMM_ALLOCATION, *PDXGKVMM_ALLOCATION;

#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_DEVICE_BUSY (-1)
#define STATUS_GRAPHICS_ALLOCATION_BUSY (-2)
#define STATUS_DEVICE_REMOVED (-3)
#define STATUS_DELETE_PENDING (-4)
#define NT_SUCCESS(status) ((status) >= 0)

static NTSTATUS WaitResults[8];
static unsigned WaitCount, WaitResultCount;
static BOOLEAN DeviceActive = TRUE;
static BOOLEAN BeginTransaction = TRUE;
static unsigned EndTransactions;

static NTSTATUS
DxgkVidMmWaitForTrackedSubmissionsEx(
    PDXGKVMM_ALLOCATION Allocation, BOOLEAN DoNotWait, BOOLEAN WriteOnlySync)
{
    (void)Allocation;
    (void)DoNotWait;
    (void)WriteOnlySync;
    assert(WaitCount < WaitResultCount);
    return WaitResults[WaitCount++];
}

static BOOLEAN DxgkVidMmTryRenameForDiscard(PDXGKRNL_ADAPTER Adapter,
                                             PDXGKVMM_ALLOCATION Allocation)
{
    (void)Adapter;
    (void)Allocation;
    return FALSE;
}

static BOOLEAN DxgkBeginKmdTransactionPastMonitorPower(PDXGKRNL_ADAPTER Adapter)
{
    (void)Adapter;
    return BeginTransaction;
}

static BOOLEAN DxgkpDeviceExecutionActive(PDXGKRNL_DEVICE Device)
{
    (void)Device;
    return DeviceActive;
}

static void DxgkEndKmdTransaction(PDXGKRNL_ADAPTER Adapter)
{
    (void)Adapter;
    ++EndTransactions;
}

"""
fixture += function.group()
fixture += r"""

static void Reset(void)
{
    WaitCount = WaitResultCount = 0;
    DeviceActive = TRUE;
    BeginTransaction = TRUE;
    EndTransactions = 0;
}

static D3DDDICB_LOCKFLAGS WaitFlags(void)
{
    return (D3DDDICB_LOCKFLAGS){.DonotWait = TRUE};
}

int main(void)
{
    DXGKRNL_ADAPTER Adapter = {0};
    DXGKRNL_DEVICE Device = {0};
    DXGKVMM_ALLOCATION Allocation = {0};
    D3DDDICB_LOCKFLAGS Flags;

    Reset();
    Flags = WaitFlags();
    WaitResults[0] = STATUS_GRAPHICS_ALLOCATION_BUSY;
    WaitResultCount = 1;
    assert(DxgkpBeginSynchronizedLock(
               &Adapter, &Device, &Allocation, Flags) == STATUS_DEVICE_BUSY);
    assert(WaitCount == 1 && EndTransactions == 0);

    Reset();
    Flags = WaitFlags();
    WaitResults[0] = STATUS_DEVICE_REMOVED;
    WaitResultCount = 1;
    assert(DxgkpBeginSynchronizedLock(
               &Adapter, &Device, &Allocation, Flags) == STATUS_DEVICE_REMOVED);

    Reset();
    Flags = (D3DDDICB_LOCKFLAGS){0};
    WaitResults[0] = STATUS_SUCCESS;
    WaitResults[1] = STATUS_GRAPHICS_ALLOCATION_BUSY;
    WaitResults[2] = STATUS_SUCCESS;
    WaitResults[3] = STATUS_SUCCESS;
    WaitResultCount = 4;
    assert(DxgkpBeginSynchronizedLock(
               &Adapter, &Device, &Allocation, Flags) == STATUS_SUCCESS);
    assert(WaitCount == 4 && EndTransactions == 1);

    Reset();
    Flags = WaitFlags();
    WaitResults[0] = STATUS_SUCCESS;
    WaitResults[1] = STATUS_GRAPHICS_ALLOCATION_BUSY;
    WaitResultCount = 2;
    assert(DxgkpBeginSynchronizedLock(
               &Adapter, &Device, &Allocation, Flags) == STATUS_DEVICE_BUSY);
    assert(WaitCount == 2 && EndTransactions == 1);

    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "dxgkrnl-lock-busy.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(path), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
