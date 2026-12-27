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

source = (args.root / "drivers/directx/ps4gpu/platform_ps4gpu.c").read_text()
stop = re.search(
    r"^static NTSTATUS\nPs4GpuStopAndReleaseUvdProbe\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
assert stop and stop.group().count("KeBugCheckEx") == 1
warm_stop = re.search(
    r"^static NTSTATUS\nPs4GpuStopUvdForWarmRestart\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
assert warm_stop

fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define _In_
#define _Inout_
#define BOOLEAN int
#define TRUE 1
#define FALSE 0
#define NTSTATUS int
#define VOID void
#define PVOID void *
typedef void *HANDLE;
#define ULONG uint32_t
#define ULONG_PTR uintptr_t
#define USHORT uint16_t
#define UCHAR unsigned char
#define STATUS_SUCCESS 0
#define STATUS_DEVICE_NOT_READY (-1)
#define STATUS_INVALID_DEVICE_STATE (-2)
#define PS4_HW_MAX_UVD_RESERVATIONS 2
#define NT_SUCCESS(x) ((x) >= 0)
#define Ps4GpuLog(...) ((void)0)
#define KeWaitForSingleObject(lock, reason, mode, alertable, timeout) (assert(!*(lock)), *(lock) = 1)
#define KeReleaseMutex(lock, wait) (assert(*(lock)), *(lock) = 0)
#define __cpuid(values, leaf) do { memset((values), 0, sizeof(int) * 4); (void)(leaf); } while (0)
typedef enum {
    Ps4UvdDmaUnarmed,
    Ps4UvdDmaArmed,
    Ps4UvdDmaDrainRequired,
    Ps4UvdDmaStopUnproven,
    Ps4UvdDmaStopped
} PS4_UVD_DMA_STATE;
typedef struct {
    PVOID Owner;
    struct {
        struct {
            ULONG Handle;
        } Description;
    } Session;
} PS4_UVD_H264_WORKSPACE;
typedef struct {
    PS4_UVD_H264_WORKSPACE Workspace;
} PS4GPU_UVD_EXTRA_SESSION;
typedef struct {
    PVOID Gmc;
    PS4_UVD_DMA_STATE DmaState;
    PS4_UVD_H264_WORKSPACE *Workspace;
} PS4_UVD_BOOT_BUFFERS;
typedef struct {
    int Reserved;
} PS4_HW_STATE;
typedef struct {
    PS4_HW_STATE Hw;
    PS4_UVD_BOOT_BUFFERS UvdBoot;
    PS4_UVD_H264_WORKSPACE UvdWorkspace;
    PS4GPU_UVD_EXTRA_SESSION UvdExtra[1];
    PVOID UvdDevice[2];
    HANDLE UvdProcess[2];
    USHORT PciVendorId, PciDeviceId;
    ULONG Bar4IoBase, Bar4IoSize, Bar5Size;
    PVOID Mmio;
    int UvdLock;
} PPS4GPU_CONTEXT_STORAGE, *PPS4GPU_CONTEXT;
static int Bugchecks, WorkspaceReleaseCalls, BootReleaseCalls, QuiesceCalls;
static int ReservationForgetCalls, QuiesceStops;
static NTSTATUS QuiesceStatus, WorkspaceReleaseStatus, BootReleaseStatus;
static PS4_UVD_H264_WORKSPACE *Ps4GpuUvdWorkspace(PPS4GPU_CONTEXT c, ULONG index)
{ return index == 0 ? &c->UvdWorkspace : &c->UvdExtra[index - 1].Workspace; }
static PVOID *Ps4GpuUvdOwnerDevice(PPS4GPU_CONTEXT c, ULONG index)
{ return &c->UvdDevice[index]; }
static HANDLE *Ps4GpuUvdOwnerProcess(PPS4GPU_CONTEXT c, ULONG index)
{ return &c->UvdProcess[index]; }
static ULONG Ps4GpuUvdActiveSessions(const PPS4GPU_CONTEXT c)
{ return (c->UvdDevice[0] != NULL) + (c->UvdDevice[1] != NULL); }
static NTSTATUS Ps4UvdQuiesceLiverpoolViaIo(USHORT vendor, USHORT device, ULONG cpu,
    ULONG io, ULONG io_size, volatile unsigned char *mmio, ULONG mmio_size,
    PS4_UVD_DMA_STATE *state)
{
    (void)vendor; (void)device; (void)cpu; (void)io; (void)io_size;
    (void)mmio; (void)mmio_size;
    ++QuiesceCalls;
    if (QuiesceStops)
        *state = Ps4UvdDmaStopped;
    return QuiesceStatus;
}
static NTSTATUS Ps4UvdReleaseLiverpoolH264Workspace(
    PS4_UVD_BOOT_BUFFERS *owner, PS4_UVD_H264_WORKSPACE *workspace)
{
    ++WorkspaceReleaseCalls;
    if (WorkspaceReleaseStatus == STATUS_SUCCESS)
    {
        workspace->Owner = NULL;
        owner->Workspace = NULL;
    }
    return WorkspaceReleaseStatus;
}
static NTSTATUS Ps4UvdReleaseLiverpoolBootBuffers(PS4_UVD_BOOT_BUFFERS *buffers)
{
    ++BootReleaseCalls;
    if (BootReleaseStatus == STATUS_SUCCESS)
        buffers->Gmc = NULL;
    return BootReleaseStatus;
}
static void Ps4HwForgetUvdReservation(PVOID Hw, PVOID OwnerDevice,
                                      HANDLE OwnerProcess, ULONG Session)
{
    (void)Hw;
    assert(OwnerDevice == (PVOID)2);
    assert(OwnerProcess == (PVOID)3);
    assert(Session == 11);
    ++ReservationForgetCalls;
}
static void KeBugCheckEx(ULONG code, ULONG_PTR a, ULONG_PTR b, ULONG_PTR c, ULONG_PTR d)
{ (void)code; (void)a; (void)b; (void)c; (void)d; ++Bugchecks; }
""" + stop.group() + "\n" + warm_stop.group() + r"""
static void Reset(PPS4GPU_CONTEXT c)
{
    memset(c, 0, sizeof(*c));
    c->UvdBoot.Gmc = (PVOID)1;
    c->UvdBoot.DmaState = Ps4UvdDmaStopped;
    c->UvdWorkspace.Owner = &c->UvdBoot;
    c->UvdWorkspace.Session.Description.Handle = 11;
    c->UvdDevice[0] = (PVOID)2;
    c->UvdProcess[0] = (PVOID)3;
    QuiesceStatus = WorkspaceReleaseStatus = BootReleaseStatus = STATUS_SUCCESS;
    Bugchecks = WorkspaceReleaseCalls = BootReleaseCalls = QuiesceCalls = 0;
    ReservationForgetCalls = 0;
}
int main(void)
{
    PPS4GPU_CONTEXT_STORAGE storage = {0};
    PPS4GPU_CONTEXT c = &storage;

    Reset(c);
    WorkspaceReleaseStatus = STATUS_DEVICE_NOT_READY;
    assert(Ps4GpuStopAndReleaseUvdProbe(c, FALSE) == STATUS_DEVICE_NOT_READY);
    assert(Bugchecks == 0 && WorkspaceReleaseCalls == 1 && BootReleaseCalls == 0);
    assert(c->UvdWorkspace.Owner == &c->UvdBoot && c->UvdDevice[0] == (PVOID)2);
    assert(ReservationForgetCalls == 0);

    Reset(c);
    assert(Ps4GpuStopAndReleaseUvdProbe(c, FALSE) == STATUS_SUCCESS);
    assert(Bugchecks == 0 && c->UvdWorkspace.Owner == NULL &&
           c->UvdDevice[0] == NULL && BootReleaseCalls == 1);
    assert(ReservationForgetCalls == 1);

    Reset(c);
    c->UvdBoot.DmaState = Ps4UvdDmaStopUnproven;
    QuiesceStatus = STATUS_INVALID_DEVICE_STATE;
    Ps4GpuStopAndReleaseUvdProbe(c, FALSE);
    assert(Bugchecks == 1 && QuiesceCalls == 1);

    /* A warm restart stops a running decoder, keeps its buffers and never bugchecks. */
    Reset(c);
    assert(Ps4GpuStopUvdForWarmRestart(c) == STATUS_SUCCESS && QuiesceCalls == 0);
    c->UvdBoot.DmaState = Ps4UvdDmaUnarmed;
    assert(Ps4GpuStopUvdForWarmRestart(c) == STATUS_SUCCESS && QuiesceCalls == 0);
    c->UvdBoot.DmaState = Ps4UvdDmaArmed;
    QuiesceStops = 1;
    assert(Ps4GpuStopUvdForWarmRestart(c) == STATUS_SUCCESS && QuiesceCalls == 1);
    c->UvdBoot.DmaState = Ps4UvdDmaDrainRequired;
    QuiesceStops = 0;
    assert(Ps4GpuStopUvdForWarmRestart(c) == STATUS_INVALID_DEVICE_STATE);
    QuiesceStatus = STATUS_DEVICE_NOT_READY;
    assert(Ps4GpuStopUvdForWarmRestart(c) == STATUS_DEVICE_NOT_READY);
    assert(Bugchecks == 0 && BootReleaseCalls == 0 && WorkspaceReleaseCalls == 0 && !c->UvdLock);
    assert(c->UvdBoot.Gmc != NULL);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "uvd-stop.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-multichar",
         str(path), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
