#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Exercise PS4 HDMI hot-plug polling without bridge hardware
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def extract(source, name):
    return re.search(rf"(?m)^{name}\([^{{;]+\{{.*?^\}}", source, re.S).group()


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
parser.add_argument("--cc", default="cc")
args = parser.parse_args()
hdmi = (args.root / "drivers/directx/ps4gpu/ps4_hdmi.c").read_text()
softgpu = (args.root / "drivers/directx/ps4softgpu/softgpu.c").read_text()
code = r"""
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#define _In_
#define _Out_
#define _Inout_
#define _Out_writes_bytes_(n)
#define _In_reads_bytes_(n)
#define TRUE 1
#define FALSE 0
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER -1
#define STATUS_INVALID_LEVEL -2
#define STATUS_INSUFFICIENT_RESOURCES -3
#define STATUS_BUFFER_OVERFLOW -4
#define STATUS_DEVICE_PROTOCOL_ERROR -5
#define STATUS_IO_DEVICE_ERROR -6
#define NT_SUCCESS(s) ((s) >= 0)
#define PASSIVE_LEVEL 0
#define NonPagedPoolNx 0
#define _In_opt_
#define Ps4GpuLogTrace 0
#define Ps4GpuLogError 1
#define STATUS_DEVICE_NOT_READY -8
#define RtlCopyMemory memcpy
#define RtlZeroMemory(ptr, size) memset(ptr, 0, size)
#define DPRINT(...) ((void)0)
#define Ps4GpuLog(...) ((void)0)
#define KeGetCurrentIrql() (Irql)
#define ExAllocatePoolZero(pool, size, tag) calloc(1, size)
#define ExFreePoolWithTag(ptr, tag) free(ptr)
#define SOFTGPU_DEVICE_MAGIC 0x53474455
#define SOFTGPU_CHILD_UID 0
typedef unsigned char UCHAR, BOOLEAN, *PUCHAR, *PBOOLEAN;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef void VOID, *PVOID;
typedef int NTSTATUS;
enum { StatusConnection, StatusRotation };
enum { TypeVideoOutput, HpdAwarenessAlwaysConnected, HpdAwarenessPolled };
typedef struct {
    ULONG ChildUid;
    int Type;
    struct { BOOLEAN Connected; } HotPlug;
} DXGK_CHILD_STATUS, *PDXGK_CHILD_STATUS;
typedef struct {
    int ChildDeviceType;
    ULONG AcpiUid, ChildUid;
    struct {
        int HpdAwareness;
        struct { struct { int InterfaceTechnology; } VideoOutput; } Type;
    } ChildCapabilities;
} DXGK_CHILD_DESCRIPTOR, *PDXGK_CHILD_DESCRIPTOR;
typedef struct {
    ULONG Magic, ChildAcpiUid;
    int ChildOutputTechnology;
    NTSTATUS (*PlatformQueryConnection)(PBOOLEAN);
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
#define STATUS_BUFFER_TOO_SMALL -7
static int Irql, Calls;
static UCHAR MonitorValue, QueueError;
static ULONG ReplySize = 9;
#define PS4ICC_TRANSACT_MAX_DATA 0x780
typedef struct { UCHAR Data[PS4ICC_TRANSACT_MAX_DATA]; } PS4ICC_TRANSACT_IN, PS4ICC_TRANSACT_OUT;
"""
functions = {
    "Ps4HdmiQueueReset": "static VOID", "Ps4HdmiQueueAllocate": "static PS4_HDMI_QUEUE *",
    "Ps4HdmiQueueFree": "static VOID", "Ps4HdmiQueueItem": "static VOID", "Ps4HdmiQueueOp": "static VOID",
    "Ps4HdmiQueueSend": "static NTSTATUS", "Ps4HdmiQueueExecute": "static NTSTATUS",
    "Ps4HdmiRead": "static NTSTATUS", "Ps4HdmiCheckCall": "static NTSTATUS",
    "Ps4HdmiQueryConnection": "NTSTATUS",
}
# Stands in for the ICC transport: checks the connection poll and fakes its reply.
transport = r"""
static BOOLEAN Ps4HdmiServiceReady;
static NTSTATUS
Ps4HdmiTransact(PS4_HDMI_QUEUE *Queue, UCHAR Service, const UCHAR *Data, ULONG Length,
                ULONG Capacity, ULONG *Received)
{
    const UCHAR Expected[] = {4, 12, 0, 1, 1, 8, 1, 1, 1, 0x70, 0x08, 0};
    assert(Service == 0x10 && Capacity >= ReplySize);
    assert(Length == sizeof(Expected) && memcmp(Data, Expected, Length) == 0);
    ++Calls;
    memset(Queue->Out.Data, 0, ReplySize);
    Queue->Out.Data[0] = QueueError;
    if (ReplySize >= 9)
        Queue->Out.Data[8] = MonitorValue;
    *Received = ReplySize;
    return STATUS_SUCCESS;
}
"""
if "Ps4HdmiQueryConnection(" in hdmi:
    defines = re.findall(r"(?m)^#define (?:ICC|QUEUE|COMMAND|ITEM|REPLY|REG|HOTPLUG)_.*$", hdmi)
    enum = re.search(r"typedef enum _PS4_HDMI_OPCODE \{.*?\} PS4_HDMI_OPCODE;", hdmi, re.S)
    queue = re.search(r"typedef struct _PS4_HDMI_QUEUE \{.*?\} PS4_HDMI_QUEUE;", hdmi, re.S)
    code += "\n".join(defines) + "\n" + enum.group() + "\n" + queue.group() + "\n" + transport
    for name, kind in functions.items():
        code += kind + "\n" + extract(hdmi, name) + "\n"
else:
    code += """
    NTSTATUS Ps4HdmiQueryConnection(PBOOLEAN Connected) { *Connected = FALSE; return STATUS_SUCCESS; }
    """
for name in ("SoftGpuDdiQueryChildStatus", "SoftGpuDdiQueryChildRelations"):
    code += "NTSTATUS\n" + extract(softgpu, name) + "\n"
code += r"""
int main(void)
{
    SOFTGPU_DEVICE Device = {.Magic = SOFTGPU_DEVICE_MAGIC};
    DXGK_CHILD_DESCRIPTOR Descriptor;
    DXGK_CHILD_STATUS Status = {.Type = StatusConnection, .ChildUid = SOFTGPU_CHILD_UID};

    assert(SoftGpuDdiQueryChildRelations(&Device, &Descriptor, sizeof(Descriptor)) == STATUS_SUCCESS);
    assert(Descriptor.ChildCapabilities.HpdAwareness == HpdAwarenessAlwaysConnected);
    assert(SoftGpuDdiQueryChildStatus(&Device, &Status, TRUE) == STATUS_SUCCESS);
    assert(Status.HotPlug.Connected && Calls == 0);

    Device.PlatformQueryConnection = Ps4HdmiQueryConnection;
    assert(SoftGpuDdiQueryChildRelations(&Device, &Descriptor, sizeof(Descriptor)) == STATUS_SUCCESS);
    assert(Descriptor.ChildCapabilities.HpdAwareness == HpdAwarenessPolled);
    MonitorValue = 0x80;
    assert(SoftGpuDdiQueryChildStatus(&Device, &Status, TRUE) == STATUS_SUCCESS);
    assert(!Status.HotPlug.Connected && Calls == 1);
    MonitorValue = 0x88;
    assert(SoftGpuDdiQueryChildStatus(&Device, &Status, FALSE) == STATUS_SUCCESS);
    assert(Status.HotPlug.Connected && Calls == 2);
    assert(!Ps4HdmiServiceReady);

    ReplySize = 8;
    assert(SoftGpuDdiQueryChildStatus(&Device, &Status, TRUE) == STATUS_DEVICE_PROTOCOL_ERROR);
    assert(Status.HotPlug.Connected && Calls == 3);
    ReplySize = 9;
    QueueError = 1;
    assert(SoftGpuDdiQueryChildStatus(&Device, &Status, TRUE) == STATUS_IO_DEVICE_ERROR);
    assert(Status.HotPlug.Connected && Calls == 4);
    Irql = 1;
    assert(SoftGpuDdiQueryChildStatus(&Device, &Status, TRUE) == STATUS_INVALID_LEVEL);
    assert(Calls == 4);
    return 0;
}
"""
with tempfile.TemporaryDirectory() as directory:
    source = Path(directory) / "ps4gpu-hpd-test.c"
    source.write_text(code)
    binary = source.with_suffix("")
    subprocess.run([args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", "-Wno-unused-function",
                    str(source), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], cwd=directory, check=True)
