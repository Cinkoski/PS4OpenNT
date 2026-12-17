#!/usr/bin/env python3
"""Exercise VCE workspace cleanup after verified stop."""

import argparse
from pathlib import Path
import re
import subprocess
import tempfile
import uuid


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (args.root / "drivers/directx/ps4gpu/platform_ps4gpu.c").read_text()
hw_source = (args.root / "drivers/directx/ps4gpu/ps4_hw.c").read_text()
inf = (args.root / "drivers/directx/ps4gpu/ps4gpu.inf").read_text()
idl = (args.root / "dll/directx/ps4mft/ps4mft.idl").read_text()
mft = (args.root / "dll/directx/ps4mft/ps4mft.c").read_text()
idl_clsids = {
    name: uuid.UUID(value)
    for value, name in re.findall(
        r"uuid\(([0-9a-f-]+)\)\s*\]\s*coclass\s+"
        r"(Ps4H264(?:Decoder|Encoder)MFT)",
        idl,
        re.IGNORECASE | re.DOTALL,
    )
}
assert set(idl_clsids) == {"Ps4H264DecoderMFT", "Ps4H264EncoderMFT"}
decoder = str(idl_clsids["Ps4H264DecoderMFT"])
encoder = str(idl_clsids["Ps4H264EncoderMFT"])
for name, guid in idl_clsids.items():
    match = re.search(
        rf"CLSID_{name}\s*=\s*\{{\s*"
        r"0x([0-9a-f]+),\s*0x([0-9a-f]+),\s*0x([0-9a-f]+),\s*"
        r"\{([^}]+)\}\s*\};",
        mft,
        re.IGNORECASE | re.DOTALL,
    )
    assert match, f"{name} is missing from ps4mft.c"
    bytes_tail = [
        int(value, 16)
        for value in re.findall(r"0x([0-9a-f]+)", match.group(4), re.IGNORECASE)
    ]
    assert len(bytes_tail) == 8
    implementation = uuid.UUID(
        f"{int(match.group(1), 16):08x}-"
        f"{int(match.group(2), 16):04x}-"
        f"{int(match.group(3), 16):04x}-"
        f"{bytes_tail[0]:02x}{bytes_tail[1]:02x}-"
        + "".join(f"{value:02x}" for value in bytes_tail[2:])
    )
    assert implementation == guid, f"{name} differs between IDL and C"
for guid in (decoder, encoder):
    assert f"mediafoundation\\transforms\\{guid}" in inf.lower()
    assert f"wow6432node\\classes\\mediafoundation\\transforms\\{guid}" in inf.lower()
assert inf.lower().count('"mftflags",%reg_dword%,5') == 4
assert "%SystemRoot%\\System32\\ps4mft.dll" in inf
assert "%SystemRoot%\\SysWOW64\\ps4mft.dll" in inf
assert f"categories\\d6c02d4b-6833-45b4-971a-05a4b04bab91\\{decoder}" in inf.lower()
assert f"categories\\f79eac7d-e545-4387-bdee-d647d7bde42a\\{encoder}" in inf.lower()
stop = re.search(
    r"^static NTSTATUS\nPs4GpuStopAndReleaseVce\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
assert stop, "VCE stop-and-release function is missing"
uvd_stop = re.search(
    r"^static NTSTATUS\nPs4GpuStopAndReleaseUvdProbe\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
assert uvd_stop, "UVD stop-and-release function is missing"
assert "Ps4HwForgetUvdReservation" in uvd_stop.group()
assert "Ps4HwForgetVceReservation" in stop.group()
reservation_helpers = []
for name in ("Ps4HwForgetUvdReservation", "Ps4HwForgetVceReservation"):
    helper = re.search(
        rf"^VOID\n{name}\(.*?^\}}",
        hw_source,
        re.MULTILINE | re.DOTALL,
    )
    assert helper, f"{name} is missing"
    reservation_helpers.append(helper.group())

fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define _Inout_
#define _In_
#define ULONG uint32_t
#define BOOLEAN int
#define TRUE 1
#define FALSE 0
#define NTSTATUS int
#define VOID void
#define PVOID void *
#define HANDLE void *
#define STATUS_SUCCESS 0
#define STATUS_INVALID_DEVICE_STATE (-1)
#define STATUS_DEVICE_NOT_READY (-2)
#define NT_SUCCESS(status) ((status) >= 0)
#define PS4_HW_MAX_UVD_RESERVATIONS 2
#define PS4_HW_MAX_VCE_RESERVATIONS 2
#define RTL_NUMBER_OF(array) (sizeof(array) / sizeof((array)[0]))
#define RtlZeroMemory(object, size) memset((object), 0, (size))
#define Executive 0
#define KernelMode 0
#define Ps4GpuLog(...) ((void)0)
#define __cpuid(values, leaf) do { memset((values), 0, 16); (void)(leaf); } while (0)
typedef int KMUTEX;
typedef struct {
    ULONG Session;
    HANDLE OwnerPid;
    PVOID OwnerDevice;
} PS4_HW_UVD_RESERVATION;
typedef struct {
    ULONG Session;
    HANDLE OwnerPid;
    PVOID OwnerDevice;
} PS4_HW_VCE_RESERVATION;
typedef struct {
    BOOLEAN Initialized;
    KMUTEX BoLock;
    PS4_HW_UVD_RESERVATION UvdReservations[PS4_HW_MAX_UVD_RESERVATIONS];
    PS4_HW_VCE_RESERVATION VceReservations[PS4_HW_MAX_VCE_RESERVATIONS];
} PS4_HW_STATE, *PPS4_HW_STATE;

static int KeWaitForSingleObject(KMUTEX *Lock, int Reason, int Mode,
                                 BOOLEAN Alertable, const void *Timeout)
{
    (void)Lock; (void)Reason; (void)Mode; (void)Alertable; (void)Timeout;
    return 0;
}
static void KeReleaseMutex(KMUTEX *Lock, BOOLEAN Wait)
{
    (void)Lock; (void)Wait;
}

typedef enum {
    Ps4VceDmaUnarmed,
    Ps4VceDmaArmed,
    Ps4VceDmaDrainRequired,
    Ps4VceDmaStopUnproven,
    Ps4VceDmaStopped
} PS4_VCE_DMA_STATE;
typedef struct {
    int Count;
} PS4_VIDEO_FENCE_QUEUE;
typedef struct _WORKSPACE {
    PVOID Owner;
    ULONG Handle;
    ULONG State;
} PS4_VCE_H264_WORKSPACE;
typedef struct _EXTRA {
    PS4_VCE_H264_WORKSPACE Workspace;
    PVOID Device;
    HANDLE Process;
} PS4GPU_VCE_EXTRA_SESSION;
typedef struct {
    PVOID Gmc;
    PS4_VCE_DMA_STATE DmaState;
    PS4_VCE_H264_WORKSPACE *Workspace;
    PS4_VIDEO_FENCE_QUEUE Queue;
} PS4_VCE_BOOT_BUFFERS;
typedef struct {
    PS4_HW_STATE Hw;
    int PciVendorId, PciDeviceId;
    ULONG Bar4IoBase, Bar4IoSize;
    PS4_VCE_BOOT_BUFFERS VceBoot;
    PS4_VCE_H264_WORKSPACE VceWorkspace;
    PS4GPU_VCE_EXTRA_SESSION VceExtra[1];
    PVOID VceDevice;
    HANDLE VceProcess;
    BOOLEAN VceEnabled;
} CONTEXT, *PPS4GPU_CONTEXT;

static int StopCalls, StopResult, ReleaseCalls, BootReleaseCalls, QueueResets;
static int ReleaseFailureAt;

static PS4_VCE_H264_WORKSPACE *Ps4GpuVceWorkspace(PPS4GPU_CONTEXT Context, ULONG Index)
{
    return Index == 0 ? &Context->VceWorkspace : &Context->VceExtra[0].Workspace;
}
static PVOID *Ps4GpuVceOwnerDevice(PPS4GPU_CONTEXT Context, ULONG Index)
{
    return Index == 0 ? &Context->VceDevice : &Context->VceExtra[0].Device;
}
static HANDLE *Ps4GpuVceOwnerProcess(PPS4GPU_CONTEXT Context, ULONG Index)
{
    return Index == 0 ? &Context->VceProcess : &Context->VceExtra[0].Process;
}
static NTSTATUS Ps4VceStop(int vendor, int device, ULONG cpu, ULONG io, ULONG size,
                           PS4_VCE_BOOT_BUFFERS *Boot)
{
    (void)vendor; (void)device; (void)cpu; (void)io; (void)size;
    ++StopCalls;
    if (StopResult == STATUS_SUCCESS)
        Boot->DmaState = Ps4VceDmaStopped;
    else
        Boot->DmaState = Ps4VceDmaStopUnproven;
    return StopResult;
}
static NTSTATUS Ps4VceReleaseH264Workspace(PS4_VCE_BOOT_BUFFERS *Boot,
                                           PS4_VCE_H264_WORKSPACE *Workspace)
{
    assert(Boot->DmaState == Ps4VceDmaStopped);
    if (++ReleaseCalls == ReleaseFailureAt)
        return STATUS_DEVICE_NOT_READY;
    Workspace->Owner = NULL;
    Boot->Workspace = NULL;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4VceReleaseBootBuffers(PS4_VCE_BOOT_BUFFERS *Boot)
{
    assert(Boot->DmaState == Ps4VceDmaStopped);
    assert(Boot->Gmc && !Boot->Workspace);
    ++BootReleaseCalls;
    Boot->Gmc = NULL;
    return STATUS_SUCCESS;
}
static void Ps4VideoQueueReset(PS4_VIDEO_FENCE_QUEUE *Queue)
{
    ++QueueResets;
    Queue->Count = 0;
}
""" + "\n\n".join(reservation_helpers) + "\n\n" + stop.group() + r"""

static void Reset(PPS4GPU_CONTEXT Context)
{
    memset(Context, 0, sizeof(*Context));
    Context->VceBoot.Gmc = (PVOID)1;
    Context->VceBoot.DmaState = Ps4VceDmaDrainRequired;
    Context->VceBoot.Queue.Count = 2;
    Context->VceBoot.Workspace = NULL;
    Context->VceWorkspace.Owner = &Context->VceBoot;
    Context->VceExtra[0].Workspace.Owner = &Context->VceBoot;
    Context->VceWorkspace.Handle = 101;
    Context->VceExtra[0].Workspace.Handle = 102;
    Context->VceDevice = (PVOID)2;
    Context->VceProcess = (PVOID)3;
    Context->VceExtra[0].Device = (PVOID)4;
    Context->VceExtra[0].Process = (PVOID)5;
    Context->VceEnabled = TRUE;
    Context->Hw.Initialized = TRUE;
    Context->Hw.VceReservations[0] =
        (PS4_HW_VCE_RESERVATION){101, Context->VceProcess, Context->VceDevice};
    Context->Hw.VceReservations[1] =
        (PS4_HW_VCE_RESERVATION){102, Context->VceExtra[0].Process,
                                 Context->VceExtra[0].Device};
    StopCalls = ReleaseCalls = BootReleaseCalls = QueueResets = 0;
    StopResult = STATUS_SUCCESS;
    ReleaseFailureAt = 0;
}

int main(void)
{
    CONTEXT Context;

    Reset(&Context);
    assert(Ps4GpuStopAndReleaseVce(&Context) == STATUS_SUCCESS);
    assert(StopCalls == 1 && QueueResets == 1 && ReleaseCalls == 2);
    assert(BootReleaseCalls == 1 && Context.VceBoot.Gmc == NULL);
    assert(Context.VceDevice == NULL && Context.VceExtra[0].Device == NULL);
    assert(Context.VceProcess == NULL && Context.VceExtra[0].Process == NULL);
    assert(Context.Hw.VceReservations[0].Session == 0 &&
           Context.Hw.VceReservations[1].Session == 0);

    Reset(&Context);
    StopResult = STATUS_DEVICE_NOT_READY;
    assert(Ps4GpuStopAndReleaseVce(&Context) == STATUS_DEVICE_NOT_READY);
    assert(StopCalls == 1 && ReleaseCalls == 0 && BootReleaseCalls == 0);
    assert(Context.VceWorkspace.Owner != NULL &&
           Context.VceExtra[0].Workspace.Owner != NULL);
    assert(Context.Hw.VceReservations[0].Session == 101 &&
           Context.Hw.VceReservations[1].Session == 102);
    assert(!Context.VceEnabled);

    Reset(&Context);
    ReleaseFailureAt = 2;
    assert(Ps4GpuStopAndReleaseVce(&Context) == STATUS_DEVICE_NOT_READY);
    assert(ReleaseCalls == 2 && BootReleaseCalls == 0);
    assert(Context.VceWorkspace.Owner == NULL);
    assert(Context.VceExtra[0].Workspace.Owner != NULL);
    assert(Context.Hw.VceReservations[0].Session == 0 &&
           Context.Hw.VceReservations[1].Session == 102);
    assert(!Context.VceEnabled);

    Context.Hw.UvdReservations[0] =
        (PS4_HW_UVD_RESERVATION){201, (HANDLE)3, (PVOID)2};
    Context.Hw.UvdReservations[1] =
        (PS4_HW_UVD_RESERVATION){202, (HANDLE)5, (PVOID)4};
    Ps4HwForgetUvdReservation(&Context.Hw, (PVOID)2, (HANDLE)3, 201);
    assert(Context.Hw.UvdReservations[0].Session == 0 &&
           Context.Hw.UvdReservations[1].Session == 202);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    source_file = Path(directory) / "vce-lifecycle.c"
    binary = source_file.with_suffix("")
    source_file.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(source_file), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
