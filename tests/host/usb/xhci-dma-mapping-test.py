#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Exercise xHCI staging decisions and SW-enum transfer ownership
import argparse
import pathlib
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
source = (pathlib.Path(args.root) / 'drivers/usb/usbxhci/usbxhci.c').read_text()
header = (pathlib.Path(args.root) / 'drivers/usb/usbxhci/usbxhci.h').read_text()
poll_mask = re.search(
    r'#define XHCI_QUIRK_POLL_XFERS_MASK\s+(.+?)(?=\n#define XHCI_BOUNCE_POOL_SLOTS)',
    header,
    re.S,
)
assert poll_mask and 'XHCI_QUIRK_BAIKAL' in poll_mask.group(1)
submit_control = re.search(
    r'(?ms)^static MPSTATUS\nXHCI_SubmitControlTransfer\(.*?^\}',
    source)
assert submit_control
assert submit_control.group(0).count(
    'Extension->Quirks & XHCI_QUIRK_BAIKAL') >= 3
assert submit_control.group(0).count(
    'Endpoint->EndpointProperties.DeviceSpeed < UsbSuperSpeed') >= 3
assert submit_control.group(0).count(
    'Control |= XHCI_TRB_CHAIN_BIT;') >= 5
assert '((Extension->Quirks & XHCI_QUIRK_NO_INTERRUPT) ||' in source
# A ring segment may not cross a 64 KiB boundary (xHCI table 6-1).
allocate_ring = re.search(r'(?ms)^XHCI_AllocateTransferRing\(\n[^;]*?\)\n\{.*?^\}\n', source).group(0)
assert 'BoundaryAddress.QuadPart = XHCI_RING_SEGMENT_BOUNDARY;' in allocate_ring
assert re.search(r'HighAddress,\s*BoundaryAddress,\s*CacheType\);', allocate_ring)
assert 'Offset = XHCI_ALIGN_UP(Offset, XHCI_STATIC_EP_RING_BYTES);\n    Layout.Ep0RingsOffset = Offset;' in source
assert source.count('XHCI_ALIGN_UP(Offset, XHCI_STATIC_EP_RING_BYTES)') == 2
poll_work = re.search(r'(?ms)^static\nVOID\nXHCI_PollForWork\(.*?^\}\n', source)
assert poll_work
assert 'PollForWork enter' not in poll_work.group(0)
assert 'PollForWork return' not in source
assert re.search(
    r'XHCI_QUIRK_NO_INTERRUPT.*?Extension->RhIrqEnabled.*?UsbPortInvalidateRootHub',
    poll_work.group(0),
    re.S)
disable_irq = re.search(r'(?ms)^static\nVOID\nNTAPI\nXHCI_RH_DisableIrq\(.*?^\}\n', source)
assert disable_irq
assert 'if (!(Extension->Quirks & XHCI_QUIRK_NO_INTERRUPT))' in disable_irq.group(0)
scan_ports = re.search(r'(?ms)^static\nBOOLEAN\nXHCI_ScanPortStatusChanges\(.*?^\}\n', source)
assert scan_ports
assert 'ScanPortStatusChanges enter' not in scan_ports.group(0)
assert 'ScanPortStatusChanges return' not in scan_ports.group(0)
assert 'ScanPortStatusChanges port=' not in scan_ports.group(0)
assert 'ScanPortStatusChanges changed port=' in scan_ports.group(0)
sw_enum = {
    name: re.search(r'(?ms)^static ' + return_type + r'\n' + name + r'\(.*?^\}\n', source)[0]
    for return_type, name in (
        ('VOID', 'XHCI_AttachSwEnumWork'),
        ('PXHCI_TRANSFER', 'XHCI_DetachSwEnumWorkLocked'),
        ('BOOLEAN', 'XHCI_DisownSwEnumTransfer'),
        ('BOOLEAN', 'XHCI_IsSwEnumWorkCanceled'),
        ('VOID', 'XHCI_CompleteSwEnumTransfer'),
        ('VOID NTAPI', 'XHCI_SwEnumWorker'),
    )
}
# The worker keeps its result in the work item: an aborted transfer is already freed.
assert 'Transfer->' not in sw_enum['XHCI_SwEnumWorker']
assert 'XHCI_TRANSFER_FLAG_SWENUM_DONE' not in source + header
# The endpoint must outlive the completion, so the worker reference goes last.
assert sw_enum['XHCI_CompleteSwEnumTransfer'].index('XhciRegPacket.UsbPortCompleteTransfer(') < \
       sw_enum['XHCI_CompleteSwEnumTransfer'].index('KeReleaseSpinLock') < \
       sw_enum['XHCI_CompleteSwEnumTransfer'].index('XHCI_DereferenceEndpointForSwEnum')
abort_endpoint = re.search(
    r'(?ms)^static\nVOID\nXHCI_AbortTransferOnEndpoint\(.*?^\}\n', source)
assert abort_endpoint
# The abort takes the transfer back before anything else can wait or return.
assert abort_endpoint.group(0).index('XHCI_DisownSwEnumTransfer(Endpoint, Transfer)') < \
       abort_endpoint.group(0).index('XHCI_WaitForClaimedEvents')
assert 'SWENUM_PENDING' not in abort_endpoint.group(0)
assert 'SWENUM_CANCELED' not in abort_endpoint.group(0)
close_endpoint = re.search(
    r'(?ms)^static VOID NTAPI\nXHCI_CloseEndpoint\(.*?^\}\n', source)
assert close_endpoint
# The close sleeps so that the worker it waits for can run on the same CPU.
assert re.search(
    r'while \(InterlockedCompareExchange\(&XhciEndpoint->SwEnumRefCount, 0, 0\) != 0 \|\|\s*'
    r'InterlockedCompareExchange\(&XhciEndpoint->PendingWorkCount, 0, 0\) != 0\)\s*\{\s*'
    r'if \(CurrentIrql <= APC_LEVEL\)\s*\{[^}]*KeDelayExecutionThread\(KernelMode, FALSE, &Delay\);',
    close_endpoint.group(0))
assert 'XHCI_PollForWork' not in close_endpoint.group(0)
# Without interrupts the worker's commands must drain the event ring themselves.
# They poll first, and drain the ring after each short sleep of a long wait.
wait_command = re.search(
    r'(?ms)^XHCI_WaitForCommandCompletion\(\n[^;]*?\)\n\{.*?^\}\n', source)
assert wait_command
assert 'BOOLEAN UseEventWait = FALSE;' in wait_command.group(0)
assert re.search(r'if \(!UseEventWait && Remaining-- == 0\)\s*\{\s*if \(Irql != PASSIVE_LEVEL[^{}]*UseEventWait = TRUE;',
                 wait_command.group(0))
assert 'XHCI_ServiceEventRing(Extension, FALSE, FALSE)' in wait_command.group(0)
assert re.search(r'WaitStatus == STATUS_TIMEOUT &&[^{}]*\{\s*XHCI_ServiceEventRing\(Extension, TRUE, FALSE\);',
                 wait_command.group(0))
assert 'CurrentConnect != PreviousConnect' in scan_ports.group(0)
assert re.search(
    r'if \(PortSc & XHCI_PORTSC_CHANGE_MASK\)\s*'
    r'XHCI_HandlePortChange\(Extension, Port, FALSE\);\s*'
    r'else if \(Port <= XHCI_MAX_PORTS\)\s*'
    r'InterlockedOr\(\(volatile LONG \*\)&Extension->PortChangeMask\[Port\],\s*'
    r'XHCI_PORTSC_CSC\);',
    scan_ports.group(0),
    re.S)
functions = ''.join(
    re.search(r'(?ms)^static\n' + return_type + r'\n' + name + r'\(.*?^\}\n', source)[0]
    for return_type, name in (
        ('BOOLEAN', 'XHCI_Requires32BitDma'),
        ('ULONGLONG', 'XHCI_GetMaxDmaAddress'),
        ('BOOLEAN', 'XHCI_SgListHasHighAddress'),
        ('BOOLEAN', 'XHCI_UsesNonCoherentBounce'),
    )
)
mapping = re.search(r'(?ms)^static\nBOOLEAN\nXHCI_SgList(?:BouncedByHal|IsRemapped)\(.*?^\}\n', source)[0]
fixture = r'''
#include <stdint.h>
#include <stdio.h>
#define _In_
#define _In_opt_
#define _Out_opt_
#define FALSE 0
#define TRUE 1
#define XHCI_QUIRK_NON_COHERENT_DMA 1
#define XHCI_QUIRK_FORCE_32BIT_DMA 2
#define XHCI_QUIRK_BAIKAL 4
#define USBPORT_RES_DMA_WIDTH_SHIFT 8
#define USBPORT_RES_DMA_WIDTH_MASK (0xffu << USBPORT_RES_DMA_WIDTH_SHIFT)
typedef unsigned char BOOLEAN, *PUCHAR;
typedef unsigned int ULONG;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef struct { uint64_t QuadPart; } PHYSICAL_ADDRESS;
typedef struct { ULONG Reserved; } USBPORT_RESOURCES, *PUSBPORT_RESOURCES;
typedef struct { int Supports64Bit, Quirks; PUSBPORT_RESOURCES Resources; }
    XHCI_EXTENSION, *PXHCI_EXTENSION;
typedef struct {
    PUCHAR MappedSystemVa;
    ULONG SgElementCount;
    struct { PHYSICAL_ADDRESS SgPhysicalAddress; ULONG SgOffset, SgTransferLength; } SgElement[2];
} LIST, *PUSBPORT_SCATTER_GATHER_LIST;
static unsigned char Buffer[2];
static PHYSICAL_ADDRESS Cpu[2];
static PHYSICAL_ADDRESS MmGetPhysicalAddress(PUCHAR p) { return Cpu[p - Buffer]; }
''' + mapping + functions + r'''
int main(void)
{
    XHCI_EXTENSION ext = {1, XHCI_QUIRK_NON_COHERENT_DMA};
    LIST sg = { .MappedSystemVa = Buffer, .SgElementCount = 2,
                .SgElement = {{{0x127d000}, 0, 1}, {{0x1294000}, 1, 1}} };
    Cpu[0] = sg.SgElement[0].SgPhysicalAddress;
    Cpu[1] = sg.SgElement[1].SgPhysicalAddress;
    if (!XHCI_UsesNonCoherentBounce(&ext, &sg)) return 1;
    Cpu[1].QuadPart = 0x1a07f44c0ULL;
    if (XHCI_UsesNonCoherentBounce(&ext, &sg)) {
        puts("xHCI bypassed a HAL-mapped segment on a 64-bit-capable controller");
        return 2;
    }
    ext.Supports64Bit = 0;
    Cpu[1].QuadPart = 0xc07f44c0ULL;
    if (XHCI_UsesNonCoherentBounce(&ext, &sg)) return 3;
    sg.SgElement[1].SgTransferLength = 0;
    if (!XHCI_UsesNonCoherentBounce(&ext, &sg)) return 4;
    USBPORT_RESOURCES resources = {.Reserved = 31u << USBPORT_RES_DMA_WIDTH_SHIFT};
    ext.Quirks = 0;
    ext.Supports64Bit = 1;
    ext.Resources = &resources;
    if (XHCI_GetMaxDmaAddress(&ext) != 0x7fffffffULL) return 5;
    resources.Reserved = 40u << USBPORT_RES_DMA_WIDTH_SHIFT;
    if (XHCI_GetMaxDmaAddress(&ext) != 0xffffffffffULL) return 6;
    ext.Quirks |= XHCI_QUIRK_BAIKAL;
    if (!XHCI_Requires32BitDma(&ext)) return 7;
    if (XHCI_GetMaxDmaAddress(&ext) != 0x7fffffffULL) return 8;
    return 0;
}
'''
sw_enum_flags = ''.join(
    re.search(r'(?m)^#define ' + name + r'\s.*\n', header)[0]
    for name in ('XHCI_TRANSFER_FLAG_SWENUM_PENDING', 'XHCI_TRANSFER_FLAG_SWENUM_CANCELED',
                 'XHCI_TRANSFER_FLAG_COMPLETED', 'XHCI_TRANSFER_FLAG_COMPLETED_BIT'))
sw_enum_fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <string.h>
#define ASSERT assert
#define VOID void
#define _In_
#define _Inout_
#define FALSE 0
#define TRUE 1
#define USBD_STATUS_SUCCESS 0
#define USBD_STATUS_CANCELED ((USBD_STATUS)0xC0010000)
#define USBD_STATUS_DEV_NOT_RESPONDING ((USBD_STATUS)0xC0000005)
#define USBD_SUCCESS(Status) ((Status) >= 0)
#define InterlockedOr(Target, Value) __sync_fetch_and_or(Target, Value)
#define InterlockedAnd(Target, Value) __sync_fetch_and_and(Target, Value)
#define InterlockedBitTestAndSet(Target, Bit) \
    ((__sync_fetch_and_or(Target, 1 << (Bit)) >> (Bit)) & 1)
typedef int LONG, USBD_STATUS;
typedef unsigned int ULONG;
typedef unsigned char BOOLEAN, KIRQL;
typedef int KSPIN_LOCK;
struct _XHCI_SWENUM_WORK;
typedef struct { int StoppingOrRemoved, FatalError; } XHCI_EXTENSION, *PXHCI_EXTENSION;
typedef struct _XHCI_TRANSFER {
    void *TransferParameters;
    USBD_STATUS UsbdStatus;
    ULONG BytesTransferred, Flags;
    struct _XHCI_SWENUM_WORK *SwEnumWork;
} XHCI_TRANSFER, *PXHCI_TRANSFER;
typedef struct { KSPIN_LOCK Lock; PXHCI_TRANSFER ActiveTransfer; int References; }
    XHCI_ENDPOINT, *PXHCI_ENDPOINT;
typedef struct _XHCI_SWENUM_WORK {
    PXHCI_EXTENSION Extension;
    PXHCI_TRANSFER Transfer;
    PXHCI_ENDPOINT Endpoint;
    USBD_STATUS UsbdStatus;
} XHCI_SWENUM_WORK, *PXHCI_SWENUM_WORK;
static XHCI_EXTENSION Extension;
static XHCI_ENDPOINT Endpoint;
static XHCI_TRANSFER Transfer;
static XHCI_SWENUM_WORK Work;
static int Parameters, Completions;
static USBD_STATUS CompletedStatus;
static ULONG CompletedLength;
static void KeAcquireSpinLock(KSPIN_LOCK *Lock, KIRQL *Irql) { assert(!*Lock); *Lock = 1; *Irql = 0; }
static void KeReleaseSpinLock(KSPIN_LOCK *Lock, KIRQL Irql) { (void)Irql; assert(*Lock); *Lock = 0; }
static BOOLEAN XHCI_IsLockIrql(void) { return Endpoint.Lock != 0; }
static void XHCI_RemoveActiveTransferLocked(PXHCI_ENDPOINT Ep, PXHCI_TRANSFER Item)
{
    assert(Ep->Lock);
    if (Ep->ActiveTransfer == Item)
        Ep->ActiveTransfer = NULL;
}
static void XHCI_DereferenceEndpointForSwEnum(PXHCI_ENDPOINT Ep)
{
    assert(!Ep->Lock);
    Ep->References--;
}
static void Complete(PXHCI_EXTENSION Ext, PXHCI_ENDPOINT Ep, void *Params, USBD_STATUS Status, ULONG Length)
{
    assert(Ext == &Extension && Ep == &Endpoint && Params == &Parameters);
    assert(Ep->Lock && Ep->References == 1 && !Ep->ActiveTransfer);
    Completions++;
    CompletedStatus = Status;
    CompletedLength = Length;
}
static struct {
    void (*UsbPortCompleteTransfer)(PXHCI_EXTENSION, PXHCI_ENDPOINT, void *, USBD_STATUS, ULONG);
} XhciRegPacket = { Complete };
''' + sw_enum_flags + ''.join(
    body for name, body in sw_enum.items() if name != 'XHCI_SwEnumWorker') + r'''
static void Submit(USBD_STATUS Status, ULONG Length)
{
    memset(&Transfer, 0, sizeof(Transfer));
    memset(&Work, 0, sizeof(Work));
    Transfer.TransferParameters = &Parameters;
    Transfer.BytesTransferred = Length;
    Endpoint.ActiveTransfer = &Transfer;
    Endpoint.References = 1;
    Work.Extension = &Extension;
    Work.Endpoint = &Endpoint;
    Work.UsbdStatus = Status;
    Completions = 0;
    XHCI_AttachSwEnumWork(&Work, &Transfer);
    assert(Transfer.SwEnumWork == &Work && (Transfer.Flags & XHCI_TRANSFER_FLAG_SWENUM_PENDING));
    assert(!XHCI_IsSwEnumWorkCanceled(&Work));
}
int main(void)
{
    XHCI_TRANSFER Freed;

    /* The abort wins: USBPORT owns the transfer again and the worker never touches it. */
    Submit(USBD_STATUS_SUCCESS, 0);
    assert(XHCI_DisownSwEnumTransfer(&Endpoint, &Transfer));
    assert(!Work.Transfer && !Transfer.SwEnumWork && !Endpoint.ActiveTransfer);
    assert(!(Transfer.Flags & XHCI_TRANSFER_FLAG_SWENUM_PENDING));
    assert(Transfer.UsbdStatus == USBD_STATUS_CANCELED);
    assert(Endpoint.References == 1);
    assert(!XHCI_DisownSwEnumTransfer(&Endpoint, &Transfer));
    memset(&Transfer, 0xA5, sizeof(Transfer));
    Freed = Transfer;
    assert(XHCI_IsSwEnumWorkCanceled(&Work));
    Work.UsbdStatus = USBD_STATUS_DEV_NOT_RESPONDING;
    XHCI_CompleteSwEnumTransfer(&Work);
    assert(!memcmp(&Transfer, &Freed, sizeof(Transfer)));
    assert(Completions == 0 && Endpoint.References == 0 && !Endpoint.Lock);

    /* The worker wins: one completion, and a late abort finds nothing to take. */
    Submit(USBD_STATUS_SUCCESS, 7);
    XHCI_CompleteSwEnumTransfer(&Work);
    assert(Completions == 1 && CompletedStatus == USBD_STATUS_SUCCESS && CompletedLength == 7);
    assert(!Work.Transfer && !Transfer.SwEnumWork && Endpoint.References == 0);
    assert(!XHCI_DisownSwEnumTransfer(&Endpoint, &Transfer));
    assert(Transfer.UsbdStatus == USBD_STATUS_SUCCESS && Completions == 1);

    /* A failed request reports its status and no data. */
    Submit(USBD_STATUS_SUCCESS, 7);
    Work.UsbdStatus = USBD_STATUS_DEV_NOT_RESPONDING;
    XHCI_CompleteSwEnumTransfer(&Work);
    assert(Completions == 1 && CompletedStatus == USBD_STATUS_DEV_NOT_RESPONDING && CompletedLength == 0);

    /* A stop cancels the work but leaves the transfer for the worker to complete. */
    Submit(USBD_STATUS_SUCCESS, 0);
    InterlockedOr((volatile LONG *)&Transfer.Flags, XHCI_TRANSFER_FLAG_SWENUM_CANCELED);
    assert(XHCI_IsSwEnumWorkCanceled(&Work) && Work.Transfer == &Transfer);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as work:
    for name, code in (('mapping', fixture), ('sw-enum', sw_enum_fixture)):
        exe = pathlib.Path(work) / name
        subprocess.run([args.cc, '-std=gnu99', '-x', 'c', '-', '-o', str(exe)],
                       input=code, text=True, check=True)
        subprocess.run([str(exe)], check=True)
