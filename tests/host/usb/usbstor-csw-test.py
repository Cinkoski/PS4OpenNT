#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Check bulk-only transport completion against the CSW residue
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
parser.add_argument("--revision")
args = parser.parse_args()
def read_source(path):
    return (subprocess.check_output(["git", "show", f"{args.revision}:{path}"],
                                    cwd=args.root, text=True)
            if args.revision else (args.root / path).read_text())


source = read_source("drivers/usb/usbstor/scsi.c")
pdo_source = read_source("drivers/usb/usbstor/pdo.c")

stubs = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#define NTAPI
#define IN
#define ASSERT assert
#define DPRINT(...)
#define DPRINT1(...) host_debug(__VA_ARGS__)
#define TRUE true
#define FALSE false
#define NT_SUCCESS(s) ((s) >= 0)
#define PtrToUlong(p) ((ULONG)(uintptr_t)(p))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define CSW_SIGNATURE 0x53425355u
#define USBD_STATUS(s) (s)
#define USBD_STATUS_STALL_PID 1
#define STATUS_MORE_PROCESSING_REQUIRED 1
#define STATUS_CONTINUE_COMPLETION 0
#define STATUS_IO_DEVICE_ERROR (-2)
#define STATUS_IO_TIMEOUT (-3)
#define IO_NO_INCREMENT 0
typedef bool BOOLEAN;
typedef int NTSTATUS;
typedef void VOID;
typedef uint8_t UCHAR;
typedef uint32_t ULONG;
typedef void *PDEVICE_OBJECT, *PVOID;
typedef int KEVENT, *PKEVENT;
static void host_debug(const char *format, ...)
{
    (void)format;
}
enum { CSW_STATUS_COMMAND_PASSED, CSW_STATUS_COMMAND_FAILED, CSW_STATUS_PHASE_ERROR };
enum { SRB_STATUS_SUCCESS = 1, SRB_STATUS_ERROR = 4, SRB_STATUS_DATA_OVERRUN = 0x12,
       SRB_STATUS_BUS_RESET = 0x0e, SRB_STATUS_TIMEOUT = 9, SRB_STATUS_AUTOSENSE_VALID = 0x80,
       SRB_FLAGS_DATA_OUT = 0x80, SRB_FLAGS_UNSPECIFIED_DIRECTION = 0xc0,
       SRB_FLAGS_DISABLE_AUTOSENSE = 0x20 };
typedef struct { ULONG DataTransferLength, SrbFlags;
    unsigned char SrbStatus, ScsiStatus, SenseInfoBufferLength, Cdb[16];
    void *SenseInfoBuffer;
} SRB, *PSCSI_REQUEST_BLOCK;
typedef struct { struct { struct { PSCSI_REQUEST_BLOCK Srb; } Scsi; } Parameters; }
    IO_STACK_LOCATION, *PIO_STACK_LOCATION;
typedef struct { void *MdlAddress; IO_STACK_LOCATION Stack; struct { NTSTATUS Status; ULONG Information; } IoStatus; }
    IRP, *PIRP;
typedef struct __attribute__((packed)) { ULONG Signature, Tag, DataResidue; unsigned char Status; } CSW;
typedef struct { ULONG DataTransferLength; } CBW;
typedef struct { CBW *Cbw; CSW *Csw; PIRP Irp; unsigned StallRetryCount; SRB SenseSrb;
    struct { struct { int Status; } UrbHeader; struct { int Status; } Hdr;
             struct { ULONG TransferBufferLength; void *TransferBufferMDL; } UrbBulkOrInterruptTransfer; } Urb;
} IRP_CONTEXT, *PIRP_CONTEXT;
typedef struct { IRP_CONTEXT CurrentIrpContext; PSCSI_REQUEST_BLOCK ActiveSrb; long BotResetPending; }
    FDO_DEVICE_EXTENSION, *PFDO_DEVICE_EXTENSION;

#define IoGetCurrentIrpStackLocation(irp) (&(irp)->Stack)
#define InterlockedExchange(p, v) (*(p) = (v))
static int pipe_resets;
#define USBSTOR_QueueResetPipe(fdo) (pipe_resets++)
#define USBSTOR_IssueRequestSense(fdo, irp) assert(false)
static bool event_set;
static void KeSetEvent(PKEVENT event, int increment, BOOLEAN wait)
{
    *event = 1;
    event_set = true;
}
static bool USBSTOR_IsSenseDataValid(PSCSI_REQUEST_BLOCK request)
{
    return request->DataTransferLength >= 8;
}
static bool reset_seen;
static bool USBSTOR_FinishRequest(PFDO_DEVICE_EXTENSION fdo, PIRP irp, bool reset)
{
    reset_seen = reset;
    return true;
}
static bool timed_out;
#define USBSTOR_IsRequestTimedOut(fdo, irp) timed_out
#define IoFreeMdl(mdl) ((void)(mdl))
static int csw_sent;
#define USBSTOR_SendCSWRequest(fdo, irp) (csw_sent++)
static int USBSTOR_SrbStatusToNtStatus(PSCSI_REQUEST_BLOCK srb)
{
    if (srb->SrbStatus == SRB_STATUS_SUCCESS) return 0;
    if (srb->SrbStatus == SRB_STATUS_DATA_OVERRUN) return -1;
    return STATUS_IO_DEVICE_ERROR;
}
"""

tests = r"""
static void check(ULONG flags, ULONG wire, ULONG residue, unsigned char srb_status,
                  ULONG completed, int status, bool reset)
{
    SRB srb = {.DataTransferLength = wire, .SrbStatus = wire < 512 ?
               SRB_STATUS_DATA_OVERRUN : SRB_STATUS_SUCCESS, .SrbFlags = flags};
    IRP irp = {0};
    CBW cbw = {.DataTransferLength = 512};
    CSW csw = {.Signature = CSW_SIGNATURE, .Tag = PtrToUlong(&irp), .DataResidue = residue};
    FDO_DEVICE_EXTENSION fdo = {.ActiveSrb = &srb};
    fdo.CurrentIrpContext.Cbw = &cbw;
    fdo.CurrentIrpContext.Csw = &csw;
    fdo.CurrentIrpContext.Irp = &irp;
    fdo.CurrentIrpContext.Urb.UrbBulkOrInterruptTransfer.TransferBufferLength = sizeof(csw);
    irp.Stack.Parameters.Scsi.Srb = &srb;
    reset_seen = false;
    USBSTOR_CSWCompletionRoutine(NULL, &irp, &fdo);
    assert(srb.SrbStatus == srb_status);
    assert(irp.IoStatus.Information == completed);
    assert(irp.IoStatus.Status == status);
    assert(reset_seen == reset);
}
static void check_autosense(void)
{
    SRB original = {.SrbStatus = SRB_STATUS_ERROR, .SenseInfoBufferLength = 18};
    IRP irp = {0};
    CBW cbw = {.DataTransferLength = 18};
    CSW csw = {.Signature = CSW_SIGNATURE, .Tag = PtrToUlong(&irp), .DataResidue = 11};
    FDO_DEVICE_EXTENSION fdo = {.ActiveSrb = &original};
    PIRP_CONTEXT context = &fdo.CurrentIrpContext;
    context->Cbw = &cbw;
    context->Csw = &csw;
    context->Irp = &irp;
    context->SenseSrb = (SRB){.DataTransferLength = 18, .SrbStatus = SRB_STATUS_SUCCESS,
                               .SrbFlags = 0x40};
    context->Urb.UrbBulkOrInterruptTransfer.TransferBufferLength = sizeof(csw);
    irp.Stack.Parameters.Scsi.Srb = &context->SenseSrb;
    USBSTOR_CSWCompletionRoutine(NULL, &irp, &fdo);
    assert(irp.Stack.Parameters.Scsi.Srb == &original);
    assert(original.SrbStatus == SRB_STATUS_ERROR && original.SenseInfoBufferLength == 0);
}
/* A failed automatic REQUEST SENSE must hand the original SRB back, or the
 * queue never releases ActiveSrb and the disk stops for good. */
static void check_failed_autosense(bool data_phase, int irp_status, int urb_status,
                                   unsigned char csw_status, bool timeout, bool reset)
{
    SRB original = {.SrbStatus = SRB_STATUS_ERROR | SRB_STATUS_AUTOSENSE_VALID,
                    .ScsiStatus = 2, .SenseInfoBufferLength = 18};
    IRP irp = {.IoStatus = {.Status = irp_status}};
    CBW cbw = {.DataTransferLength = 18};
    CSW csw = {.Signature = CSW_SIGNATURE, .Tag = PtrToUlong(&irp), .Status = csw_status};
    FDO_DEVICE_EXTENSION fdo = {.ActiveSrb = &original};
    PIRP_CONTEXT context = &fdo.CurrentIrpContext;
    context->Cbw = &cbw;
    context->Csw = &csw;
    context->Irp = &irp;
    context->StallRetryCount = 2;
    context->SenseSrb = (SRB){.DataTransferLength = 18, .SrbStatus = SRB_STATUS_SUCCESS,
                               .SrbFlags = 0x40 | SRB_FLAGS_DISABLE_AUTOSENSE};
    context->Urb.UrbHeader.Status = urb_status;
    context->Urb.UrbBulkOrInterruptTransfer.TransferBufferLength = sizeof(csw);
    irp.Stack.Parameters.Scsi.Srb = &context->SenseSrb;
    timed_out = timeout;
    reset_seen = !reset;
    assert((data_phase ? USBSTOR_DataCompletionRoutine : USBSTOR_CSWCompletionRoutine)
           (NULL, &irp, &fdo) == STATUS_CONTINUE_COMPLETION);
    timed_out = false;
    assert(irp.Stack.Parameters.Scsi.Srb == &original);
    assert(original.SrbStatus == SRB_STATUS_ERROR && original.ScsiStatus == 2);
    assert(original.SenseInfoBufferLength == 0);
    assert(irp.IoStatus.Status == STATUS_IO_DEVICE_ERROR && irp.IoStatus.Information == 0);
    assert(reset_seen == reset);
}
static void check_failed_data(bool timeout)
{
    SRB srb = {.DataTransferLength = 512, .SrbStatus = SRB_STATUS_SUCCESS};
    IRP irp = {.IoStatus = {.Status = -1}};
    FDO_DEVICE_EXTENSION fdo = {.ActiveSrb = &srb};
    irp.Stack.Parameters.Scsi.Srb = &srb;
    timed_out = timeout;
    reset_seen = false;
    USBSTOR_DataCompletionRoutine(NULL, &irp, &fdo);
    timed_out = false;
    assert(reset_seen && irp.IoStatus.Information == 0);
    assert(srb.SrbStatus == (timeout ? SRB_STATUS_TIMEOUT : SRB_STATUS_BUS_RESET));
    assert(irp.IoStatus.Status == (timeout ? STATUS_IO_TIMEOUT : STATUS_IO_DEVICE_ERROR));
}
static void check_sync_completion(void)
{
    IRP irp = {0};
    KEVENT event = 0;
    irp.Stack.Parameters.Scsi.Srb = (void *)3;
    event_set = false;
    assert(USBSTOR_SyncCompletionRoutine(NULL, &irp, &event) ==
           STATUS_MORE_PROCESSING_REQUIRED);
    assert(event_set && event == 1);
}
int main(void)
{
    check(SRB_FLAGS_DATA_OUT, 512, 0, SRB_STATUS_SUCCESS, 512, 0, false);
    check(SRB_FLAGS_DATA_OUT, 512, 128, SRB_STATUS_ERROR, 384, STATUS_IO_DEVICE_ERROR, false);
    check(0x40, 512, 128, SRB_STATUS_DATA_OVERRUN, 384, -1, false);
    check(0x40, 256, 128, SRB_STATUS_DATA_OVERRUN, 256, -1, false);
    check(0x40, 512, 513, SRB_STATUS_BUS_RESET, 0, STATUS_IO_DEVICE_ERROR, true);
    check_autosense();
    check_failed_autosense(true, -1, 0, 0, false, true);
    check_failed_autosense(true, -1, 0, 0, true, true);
    check_failed_autosense(false, -1, 0, 0, false, true);
    check_failed_autosense(false, -1, USBD_STATUS_STALL_PID, 0, false, true);
    check_failed_autosense(false, 0, 0, CSW_STATUS_PHASE_ERROR, false, true);
    check_failed_autosense(false, 0, 0, CSW_STATUS_COMMAND_FAILED, false, false);
    check_failed_data(false);
    check_failed_data(true);
    check_sync_completion();
    return 0;
}
"""

names = ("USBSTOR_IsCSWValid", "USBSTOR_RestoreFailedRequest", "USBSTOR_SetResetRecoveryStatus",
         "USBSTOR_CSWCompletionRoutine", "USBSTOR_DataCompletionRoutine")
functions = [re.search(r"(?m)^" + name + r"\(\n.*?^\}", source, re.S)[0] for name in names]
sync_completion = re.search(
    r"(?m)^USBSTOR_SyncCompletionRoutine\(\n.*?^\}", pdo_source, re.S)[0]
with tempfile.TemporaryDirectory() as work:
    exe = str(Path(work) / "usbstor-csw")
    program = (stubs + "static BOOLEAN\n" + functions[0] + "\nstatic VOID\n" +
               functions[1] + "\nstatic VOID\n" + functions[2] +
               "\nNTSTATUS NTAPI\n" + functions[3] + "\nNTSTATUS NTAPI\n" +
               functions[4] + "\nNTSTATUS NTAPI\n" + sync_completion + tests)
    subprocess.run([args.cc, "-std=c99", "-Werror", "-x", "c", "-", "-o", exe],
                   input=program, text=True, check=True)
    subprocess.run([exe], check=True, cwd=work)
