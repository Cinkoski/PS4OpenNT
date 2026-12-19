#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     A host controller suspended by its root hub stays suspended until a D0 request resumes it
# COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
import argparse
import pathlib
import re
import subprocess
import sys
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
root = pathlib.Path(args.root) / 'drivers/usb/usbport'
sources = {name: (root / name).read_text() for name in ('power.c', 'usbport.c', 'queue.c', 'endpoint.c', 'pnp.c',
                                                        'roothub.c', 'urb.c', 'iface.c', 'ioctl.c', 'device.c',
                                                        'usbport.h')}
root_hub_worker = re.search(
    r'(?ms)^VOID\s+NTAPI\nUSBPORT_RootHubEndpointWorker\(.*?^\}',
    sources['roothub.c'])
assert root_hub_worker, 'USBPORT_RootHubEndpointWorker not found'
assert 'USBPORT_RootHubEndpointWorker:' not in root_hub_worker.group(0)
timer = re.search(
    r'(?ms)^BOOLEAN\s+NTAPI\nUSBPORT_StartTimer\(.*?^\}',
    sources['usbport.c'])
assert timer, 'USBPORT_StartTimer not found'
assert 'USBPORT_FLAG_HC_POLLING' in timer.group(0)
assert re.search(r'if \(.*USBPORT_FLAG_HC_POLLING.*\)\s+Time = 1;', timer.group(0))
poll_wait = re.search(
    r'(?ms)^NTSTATUS\s+NTAPI\nUSBPORT_WaitForEvent\(.*?^\}',
    sources['usbport.c'])
assert poll_wait, 'USBPORT_WaitForEvent not found'
assert 'USBPORT_PollMiniport(FdoDevice);' in poll_wait.group(0)
assert 'KeStallExecutionProcessor(250);' in poll_wait.group(0)
poll_miniport = re.search(
    r'(?ms)^VOID\s+NTAPI\nUSBPORT_PollMiniport\(.*?^\}',
    sources['usbport.c'])
assert poll_miniport, 'USBPORT_PollMiniport not found'
assert poll_miniport.group(0).index('KeRaiseIrql(DISPATCH_LEVEL') < \
       poll_miniport.group(0).index('USBPORT_IsrDpcHandler')
assert re.search(
    r'USBPORT_IsrDpcHandler\(FdoDevice, FALSE\);\s*'
    r'USBPORT_FlushDoneTransfers\(FdoDevice\);\s*'
    r'KeLowerIrql\(EntryIrql\);',
    poll_miniport.group(0))
queue_done = re.search(
    r'(?ms)^BOOLEAN\s+NTAPI\nUSBPORT_QueueDoneTransfer\(.*?^\}',
    sources['usbport.c'])
assert queue_done, 'USBPORT_QueueDoneTransfer not found'
assert queue_done.group(0).count('USBPORT_FlushDoneTransfers(FdoDevice);') == 0
assert 'KeInsertQueueDpc(&FdoExtension->TransferFlushDpc' in queue_done.group(0)
poll_branch = poll_wait.group(0).split('if (!(FdoExtension->Flags & USBPORT_FLAG_HC_POLLING))', 1)[1]
wait_branch, poll_loop = poll_branch.split('StartTime =', 1)
assert 'KeWaitForSingleObject' in wait_branch
assert 'KeWaitForSingleObject' not in poll_loop
wait = re.search(
    r'(?ms)^NTSTATUS\s+NTAPI\nUSBPORT_Wait\(.*?^\}',
    sources['usbport.c'])
assert wait, 'USBPORT_Wait not found'
assert 'KeDelayExecutionThread' in wait.group(0)
assert 'DeviceExtension' not in wait.group(0)
controller_wait = re.search(
    r'(?ms)^NTSTATUS\s+NTAPI\nUSBPORT_WaitForController\(.*?^\}',
    sources['usbport.c'])
assert controller_wait, 'USBPORT_WaitForController not found'
assert 'USBPORT_PollMiniport(FdoDevice);' in controller_wait.group(0)
timer_dpc = re.search(
    r'(?ms)^VOID\s+NTAPI\nUSBPORT_TimerDpc\(.*?^\}',
    sources['usbport.c'])
assert timer_dpc, 'USBPORT_TimerDpc not found'
assert 'Packet->CheckController(FdoExtension->MiniPortExt);' in timer_dpc.group(0)
assert 'USBPORT_PollMiniport(FdoDevice);' in timer_dpc.group(0)
assert re.search(
    r'if \(\(FdoExtension->Flags & USBPORT_FLAG_RH_STOPPED\) &&\s*'
    r'!\(FdoExtension->Flags & USBPORT_FLAG_HC_POLLING\)\)',
    timer_dpc.group(0),
    re.S)
setup_packet = sources['device.c']
assert 'USBPORT_WaitForEvent(' in setup_packet
assert 'USBPORT_AbortTransfers(FdoDevice, DeviceHandle);' in setup_packet
assert re.search(
    r'USBPORT_AbortTransfers\(FdoDevice, DeviceHandle\);.*?'
    r'do\s*\{.*?USBPORT_WaitForEvent\(FdoDevice, &Event, 1000\);.*?\}\s*while \(Status == STATUS_TIMEOUT\);',
    setup_packet,
    re.S)
initialize_device = re.search(
    r'(?ms)^NTSTATUS\s+NTAPI\nUSBPORT_InitializeDevice\(.*?^}',
    setup_packet)
assert initialize_device, 'USBPORT_InitializeDevice not found'
reopen_then_descriptor = re.search(
    r'Status = USBPORT_ReopenPipe\(FdoDevice, Endpoint\);.*?'
    r'CtrlSetup\.bRequest = USB_REQUEST_GET_DESCRIPTOR;',
    initialize_device.group(0),
    re.S)
assert reopen_then_descriptor, 'USBPORT_InitializeDevice descriptor sequence not found'
assert 'USBPORT_Wait(' not in reopen_then_descriptor.group(0)
submit_urb = re.search(
    r'(?ms)^NTSTATUS\s+NTAPI\nUSBPORT_HandleSubmitURB\(.*?^\}',
    sources['urb.c'])
assert submit_urb, 'USBPORT_HandleSubmitURB not found'
assert 'USBPORT_FLAG_HC_POLLING' in submit_urb.group(0)
assert re.search(
    r'USBPORT_FLAG_HC_POLLING.*?KeGetCurrentIrql\(\) <= DISPATCH_LEVEL',
    submit_urb.group(0),
    re.S)
assert re.search(
    r'USBPORT_FLAG_HC_POLLING.*?!FdoExtension->DoneTransferFlushActive.*?'
    r'KeGetCurrentIrql\(\) <= DISPATCH_LEVEL',
    submit_urb.group(0),
    re.S)
assert re.search(
    r'EndpointProperties\.TransferType !=\s*USBPORT_TRANSFER_TYPE_INTERRUPT',
    submit_urb.group(0))
assert 'USBPORT_PollMiniport(FdoDevice);' in submit_urb.group(0)
assert 'ULONG PollBudgetUs = 1000;' in submit_urb.group(0)
assert re.search(
    r'TransferBufferLength <= 64 \* 1024\s*\?\s*100\s*:\s*250',
    submit_urb.group(0))
assert 'ULONG IntervalUs = min(PollBudgetUs, PollIntervalUs);' in submit_urb.group(0)
assert 'KeStallExecutionProcessor(IntervalUs);' in submit_urb.group(0)
assert submit_urb.group(0).index('USBPORT_PollMiniport(FdoDevice);') < \
       submit_urb.group(0).index('if (PollBudgetUs == 0)')
assert submit_urb.group(0).count('InterlockedCompareExchangePointer(') == 2
assert 'PollBudgetUs -= IntervalUs;' in submit_urb.group(0)
queue_transfer = re.search(
    r'(?ms)^VOID\s+NTAPI\nUSBPORT_QueueTransferUrb\(.*?^\}',
    sources['queue.c'])
assert queue_transfer, 'USBPORT_QueueTransferUrb not found'
assert queue_transfer.group(0).count('USBPORT_FlushPendingTransfers(Endpoint);') == 1
assert 'DoneTransferFlushActive' not in queue_transfer.group(0)
assert 'DeferDispatch' not in queue_transfer.group(0)
flush_done = re.search(
    r'(?ms)^VOID\s+NTAPI\nUSBPORT_FlushDoneTransfers\(.*?^\}',
    sources['usbport.c'])
assert flush_done, 'USBPORT_FlushDoneTransfers not found'
assert re.search(
    r'CompletionEvent = Transfer->Event;\s*'
    r'Transfer->Event = NULL;\s*'
    r'.*?USBPORT_DoneTransfer\(Transfer\);'
    r'.*?KeSetEvent\(CompletionEvent, EVENT_INCREMENT, FALSE\);',
    flush_done.group(0),
    re.S)
chained_poll = re.search(
    r'USBPORT_FlushPendingTransfers\(Endpoint\);.*?'
    r'USBPORT_FLAG_HC_POLLING.*?'
    r'USBPORT_PollMiniport\(FdoDevice\);.*?'
    r'Completed = !IsListEmpty\(DoneTransferList\);.*?'
    r'KeStallExecutionProcessor\(100\);',
    flush_done.group(0),
    re.S)
assert chained_poll, 'polled transfer-chain drain not found'
assert 'DeferredCompletionEvent' not in sources['usbport.c']
assert 'DeferredCompletionEvent' not in sources['usbport.h']
deferred_worker_exits = re.findall(
    r'DoneTransferFlushActive = FALSE;'
    r'.*?HasDeferredWorkers = !IsListEmpty\(&FdoExtension->WorkerList\);'
    r'.*?KeInsertQueueDpc\(&FdoExtension->WorkerRequestDpc, NULL, NULL\);',
    flush_done.group(0),
    re.S)
assert len(deferred_worker_exits) == 2
allocate_common = re.search(
    r'(?ms)^PUSBPORT_COMMON_BUFFER_HEADER\s*\nNTAPI\nUSBPORT_AllocateCommonBuffer\(.*?^\}',
    sources['usbport.c'])
assert allocate_common, 'USBPORT_AllocateCommonBuffer not found'
assert 'CommonBufferMaxPhysicalAddress' in allocate_common.group(0)
assert 'MmAllocateContiguousMemorySpecifyCache' in allocate_common.group(0)
assert 'ContiguousMemory = TRUE' in allocate_common.group(0)
free_common = re.search(
    r'(?ms)^VOID\s*\nNTAPI\nUSBPORT_FreeCommonBuffer\(.*?^\}',
    sources['usbport.c'])
assert free_common, 'USBPORT_FreeCommonBuffer not found'
assert 'MmFreeContiguousMemorySpecifyCache' in free_common.group(0)
assert 'DmaOperations->FreeCommonBuffer' in free_common.group(0)
isr_dpc_handler = re.search(
    r'(?ms)^VOID\s+NTAPI\nUSBPORT_IsrDpcHandler\(.*?^\}',
    sources['usbport.c'])
assert isr_dpc_handler, 'USBPORT_IsrDpcHandler not found'
assert re.search(
    r'if \(!\(FdoExtension->Flags & USBPORT_FLAG_HC_POLLING\)\)\s*'
    r'USBPORT_QueueIsrDpc\(FdoExtension, NULL, NULL\);',
    isr_dpc_handler.group(0))
start_device = re.search(
    r'(?ms)^NTSTATUS\s+NTAPI\nUSBPORT_StartDevice\(.*?^\}',
    sources['pnp.c'])
assert start_device, 'USBPORT_StartDevice not found'
assert re.search(
    r'USBPORT_MiniportInterrupts\(FdoDevice, TRUE\);.*?'
    r'if \(\(FdoExtension->Flags & USBPORT_FLAG_INT_CONNECTED\) &&',
    start_device.group(0),
    re.S)
assert start_device.group(0).count('USBPORT_MiniportInterrupts(FdoDevice, TRUE)') == 1
assert 'USBPORT_QueryPciPlatformInterruptInterface(FdoDevice)' in start_device.group(0)
assert re.search(
    r'DmaAddressWidth.*?CommonBufferMaxPhysicalAddress',
    start_device.group(0),
    re.S)
route_check = re.search(
    r'Status = USBPORT_QueryPciPlatformInterruptInterface\(FdoDevice\);.*?'
    r'if \(!NT_SUCCESS\(Status\)\)\s*Status = STATUS_SUCCESS;',
    start_device.group(0),
    re.S)
assert route_check, 'platform interrupt route check not found'
add_device = re.search(
    r'(?ms)^NTSTATUS\s+NTAPI\nUSBPORT_AddDevice\(.*?^\}',
    sources['usbport.c'])
assert add_device, 'USBPORT_AddDevice not found'
for initialization in (
    'KeInitializeSpinLock(&FdoExtension->TimerFlagsSpinLock)',
    'KeInitializeSpinLock(&FdoExtension->MapTransferSpinLock)',
    'KeInitializeSpinLock(&FdoExtension->WorkerThreadEventSpinLock)',
    'KeInitializeSpinLock(&FdoExtension->Aux.TransportListSpinLock)',
    'KeInitializeSpinLock(&FdoExtension->Aux.TimeSyncSpinLock)',
    'KeInitializeEvent(&FdoExtension->TimerDpcEvent, NotificationEvent, TRUE)',
    'KeInitializeEvent(&FdoExtension->IsrDpcRundownEvent, NotificationEvent, TRUE)',
    'KeInitializeDpc(&FdoExtension->IsrDpc, USBPORT_IsrDpc, DeviceObject)',
    'FdoExtension->IsrDpcRundownState = USBPORT_ISR_DPC_RUNDOWN_STOPPING',
):
    assert initialization in add_device.group(0), initialization

route_fixture = r'''
#include <assert.h>
typedef int NTSTATUS;
typedef struct { int ResourcesTypes; } RESOURCES;
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define STATUS_NOT_IMPLEMENTED (-2)
#define STATUS_UNSUCCESSFUL (-3)
#define USBPORT_RESOURCES_INTERRUPT 1
#define NT_SUCCESS(Status) ((Status) >= 0)
#define DPRINT1(...) ((void)0)
static int Result;
static int USBPORT_QueryPciPlatformInterruptInterface(void *Device)
{
    (void)Device;
    return Result;
}
static int check_route(int IsBaikalXhci, int HasInterrupt, int QueryStatus)
{
    RESOURCES Resources = { HasInterrupt };
    RESOURCES *UsbPortResources = &Resources;
    void *FdoDevice = 0;
    NTSTATUS Status;
    Result = QueryStatus;
''' + route_check.group(0) + r'''
    return Status;
ExitWithError:
    return Status;
}
int main(void)
{
    assert(check_route(1, 0, STATUS_NOT_SUPPORTED) == STATUS_SUCCESS);
    assert(check_route(1, 0, STATUS_NOT_IMPLEMENTED) == STATUS_SUCCESS);
    assert(check_route(1, 1, STATUS_NOT_SUPPORTED) == STATUS_NOT_SUPPORTED);
    assert(check_route(1, 0, STATUS_UNSUCCESSFUL) == STATUS_UNSUCCESSFUL);
    assert(check_route(1, 1, STATUS_SUCCESS) == STATUS_SUCCESS);
    return 0;
}
'''
with tempfile.TemporaryDirectory() as temp:
    route_source = pathlib.Path(temp) / 'route.c'
    route_binary = pathlib.Path(temp) / 'route'
    route_source.write_text(route_fixture)
    subprocess.run([args.cc, '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-o', str(route_binary), str(route_source)], check=True)
    subprocess.run([str(route_binary)], check=True)
assert re.search(
    r'if \(!\(UsbPortResources->ResourcesTypes & USBPORT_RESOURCES_INTERRUPT\)\).*?'
    r'USBPORT_FLAG_HC_POLLING.*?Status = STATUS_SUCCESS;',
    start_device.group(0),
    re.S)
platform_query = re.search(
    r'(?ms)^static\s*\nNTSTATUS\s*\nUSBPORT_QueryPciPlatformInterruptInterface\(.*?^\}',
    sources['pnp.c'])
assert platform_query, 'USBPORT_QueryPciPlatformInterruptInterface not found'
assert 'GUID_PCI_PLATFORM_INTERRUPT_INTERFACE' in platform_query.group(0)
assert 'PCI_PLATFORM_INTERRUPT_INTERFACE_VERSION' in platform_query.group(0)
stop_device = re.search(
    r'(?ms)^NTSTATUS\s+NTAPI\nUSBPORT_StopDevice\(.*?^\}',
    sources['pnp.c'])
assert stop_device, 'USBPORT_StopDevice not found'
assert re.search(
    r'UnregisterInterruptHandler.*?'
    r'PlatformInterruptInterface\.InterfaceDereference.*?'
    r'RtlZeroMemory\(&FdoExtension->PlatformInterruptInterface',
    stop_device.group(0),
    re.S)
interrupt_service = re.search(
    r'(?ms)^static\s*\nBOOLEAN\s*\nUSBPORT_ServiceInterrupt\(.*?^\}',
    sources['usbport.c'])
assert interrupt_service, 'USBPORT_InterruptService not found'
miniport_isr = interrupt_service.group(0).index(
    'Packet->InterruptService(FdoExtension->MiniPortExt)')
platform_ack = interrupt_service.group(0).index(
    'PlatformInterruptInterface.AcknowledgeInterrupt')
queue_dpc = interrupt_service.group(0).index(
    'USBPORT_QueueIsrDpc(FdoExtension, NULL, NULL)')
assert miniport_isr < platform_ack < queue_dpc
message_isr = re.search(
    r'(?ms)^BOOLEAN\s+NTAPI\nUSBPORT_MessageInterruptService\(.*?^\}',
    sources['usbport.c'])
assert message_isr and 'DispatchInterrupt' in message_isr.group(0)
assert '<ps4/pciinterrupt.h>' in sources['usbport.h']
assert 'PCI_PLATFORM_INTERRUPT_INTERFACE PlatformInterruptInterface;' in sources['usbport.h']
resume = re.search(
    r'(?ms)^NTSTATUS\s*\nUSBPORT_ResumeControllerHardware\(.*?^\}',
    sources['power.c'])
assert resume, 'USBPORT_ResumeControllerHardware not found'
assert 'USBPORT_MiniportInterrupts(FdoDevice, FALSE);' in resume.group(0)
assert 'USBPORT_MiniportInterrupts(FdoDevice, TRUE);' in resume.group(0)
worker = re.search(
    r'(?ms)^VOID\s+NTAPI\nUSBPORT_WorkerThread\(.*?^}',
    sources['usbport.c'])
assert worker, 'USBPORT_WorkerThread not found'
assert 'USBPORT_MPFLAG_INTERRUPTS_ENABLED' in worker.group(0)
assert 'USBPORT_FLAG_HC_POLLING' in worker.group(0)
relations = re.search(
    r'(?ms)case IRP_MN_QUERY_DEVICE_RELATIONS:.*?case IRP_MN_QUERY_INTERFACE:',
    sources['pnp.c'])
assert relations, 'USBPORT FDO relation query not found'
assert relations.group(0).count('return STATUS_SUCCESS;') >= 1
assert relations.group(0).index('IoCompleteRequest(Irp, IO_NO_INCREMENT)') < relations.group(0).index(
    'case IRP_MN_QUERY_INTERFACE:')
failures = 0


def check(condition, what):
    global failures
    if not condition:
        print('FAIL ' + what)
        failures += 1


def functions(source):
    return re.finditer(r'(?ms)^(?:static\s+)?(?:VOID|NTSTATUS|BOOLEAN|ULONG|MPSTATUS)\s*\n?(?:NTAPI\s*\n?)?(\w+)\(.*?^\}\n',
                       source)


callers = {}
for name, source in sources.items():
    for match in functions(source):
        body = match.group(0)
        if match.group(1) != 'USBPORT_ResumeController' and 'USBPORT_ResumeController(FdoDevice)' in body:
            callers[match.group(1)] = body

check(set(callers) <= {'USBPORT_DoSetPowerD0',
                       'USBPORT_PdoDevicePowerState',
                       'USBPORT_DevicePowerState'},
      'only a D0 request resumes the controller (resumed from: %s)' % ', '.join(sorted(callers)))

for name, body in callers.items():
    if name not in ('USBPORT_PdoDevicePowerState', 'USBPORT_DevicePowerState'):
        continue
    for call in re.finditer(r'USBPORT_ResumeController\(FdoDevice\)', body):
        branch = body.rfind('PowerDeviceD0', 0, call.start())
        other = max(body.rfind('PowerDeviceD1', 0, call.start()), body.rfind('PowerDeviceD3', 0, call.start()))
        check(branch > other, name + ' resumes the controller only for PowerDeviceD0')

worker = re.search(r'(?ms)^USBPORT_WorkerThread\(.*?^\}\n', sources['usbport.c'])
check(worker is not None, 'USBPORT_WorkerThread found')

flush = re.search(
    r'(?ms)^USBPORT_FlushController\(.*?^\}\n',
    sources['queue.c'])
check(flush is not None, 'USBPORT_FlushController found')
if flush is not None:
    check('IN BOOLEAN FinalShutdown' in flush.group(0),
          'controller flush distinguishes terminal shutdown')
    check(re.search(r'if \(!KilledTransfers \|\| FinalShutdown\)\s+break;',
                    flush.group(0)) is not None,
          'terminal shutdown does not retry an uncompleted queued transfer forever')

suspend = re.search(
    r'(?ms)^USBPORT_SuspendController\(.*?^\}\n',
    sources['power.c'])
check(suspend is not None, 'USBPORT_SuspendController found')
if suspend is not None:
    check('USBPORT_FlushController(FdoDevice, FinalShutdown);' in suspend.group(0),
          'controller suspend passes final-shutdown policy to flush')
check(re.search(
    r'USBPORT_FlushController\(\s*IN PDEVICE_OBJECT FdoDevice,\s*'
    r'IN BOOLEAN FinalShutdown\)',
    sources['usbport.h'], re.S) is not None,
    'USBPORT flush header matches final-shutdown signature')

setpower = re.search(r'(?ms)^USBPORT_DoSetPowerD0\(.*?^\}\n', sources['power.c'])
if worker is not None and setpower is not None and 'USBPORT_DoSetPowerD0(FdoDevice)' in worker.group(0):
    fixture = r'''
#include <stdio.h>
typedef int LONG;
typedef unsigned long ULONG;
typedef int NTSTATUS;
#define NTAPI
#define IN
#define DPRINT(...)
typedef enum { PowerDeviceUnspecified, PowerDeviceD0, PowerDeviceD1, PowerDeviceD2, PowerDeviceD3 } DEVICE_POWER_STATE;
#define USBPORT_FLAG_HC_SUSPEND 0x00000100
static LONG InterlockedCompareExchange(volatile LONG *Target, LONG Exchange, LONG Comparand)
{
    LONG Old = *Target;
    if (Old == Comparand)
        *Target = Exchange;
    return Old;
}
static LONG InterlockedExchange(volatile LONG *Target, LONG Value) { LONG Old = *Target; *Target = Value; return Old; }
typedef struct { DEVICE_POWER_STATE DevicePowerState; } COMMON;
typedef struct { COMMON CommonExtension; ULONG Flags; volatile LONG SetPowerLockCounter; } USBPORT_DEVICE_EXTENSION, *PUSBPORT_DEVICE_EXTENSION;
typedef struct { void *DeviceExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;
static int Resumed;
static NTSTATUS USBPORT_ResumeController(PDEVICE_OBJECT FdoDevice)
{
    PUSBPORT_DEVICE_EXTENSION FdoExtension = FdoDevice->DeviceExtension;
    Resumed++;
    FdoExtension->Flags &= ~USBPORT_FLAG_HC_SUSPEND;
    return 0;
}
static void
''' + setpower.group(0) + r'''
int main(void)
{
    /* The root hub went to D3 on the way to S5: the controller is suspended while its own D3 is still to come. */
    USBPORT_DEVICE_EXTENSION Fdo = { { PowerDeviceD0 }, USBPORT_FLAG_HC_SUSPEND, 0 };
    DEVICE_OBJECT Device = { &Fdo };

    USBPORT_DoSetPowerD0(&Device);
    if (Resumed != 0 || !(Fdo.Flags & USBPORT_FLAG_HC_SUSPEND))
    {
        printf("FAIL the worker thread resumes a controller its root hub suspended\n");
        return 1;
    }
    return 0;
}
'''
    with tempfile.TemporaryDirectory() as temp:
        source = pathlib.Path(temp) / 'shutdown_resume.c'
        binary = pathlib.Path(temp) / 'shutdown_resume'
        source.write_text(fixture)
        build = subprocess.run([args.cc, '-std=c99', '-Wall', '-Wno-unused-function', '-o', str(binary), str(source)],
                               capture_output=True, text=True)
        if build.returncode != 0:
            print(build.stdout + build.stderr)
            print('FAIL fixture does not build')
            sys.exit(1)
        run = subprocess.run([str(binary)], capture_output=True, text=True)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            failures += 1

print('usbport shutdown resume: %s' % ('FAIL' if failures else 'PASS'))
sys.exit(1 if failures else 0)
