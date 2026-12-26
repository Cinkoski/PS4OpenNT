#!/usr/bin/env python3
# PROJECT:     LiberNT USB tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Exercise shutdown and resumable power transitions with simulated USB hardware
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

parser = argparse.ArgumentParser(description='Exercise USB hub and host controller power transitions')
parser.add_argument('--revision', help='Git revision of the power sources to test')
parser.add_argument('--controller-first', action='store_true', help='Run the controller regression first')
args = parser.parse_args()
root = Path(__file__).resolve().parents[4]


def read_source(name):
    if args.revision:
        return subprocess.check_output(['git', 'show', f'{args.revision}:{name}'], cwd=root, text=True)
    return (root / name).read_text()


source = read_source('drivers/usb/usbhub/power.c')
start = source.index('static\nNTSTATUS\nUSBH_PdoSetDevicePowerState(')
end = source.index('\nNTSTATUS\nNTAPI\nUSBH_PdoPower(', start)
transition = source[start:end]
invoke = ('USBH_PdoSetDevicePowerState(Port, State, Action)'
          if 'IN POWER_ACTION' in transition else 'USBH_PdoSetDevicePowerState(Port, State)')
start = source.find('static\nVOID\nUSBH_CopyDevicePowerIrp(')
if start != -1:
    end = source.index('\nNTSTATUS\nNTAPI\nUSBH_FdoPower(', start)
    copy_power = source[start:end]
else:
    copy_power = '#define USBH_CopyDevicePowerIrp(hub, irp) IoCopyCurrentIrpStackLocationToNext(irp)\n'

source = read_source('drivers/usb/usbport/power.c')
start = source.index('USBPORT_SuspendController(IN')
end = source.index('\n}\n', start) + len('\n}\n')
suspend_controller = 'static VOID\n' + source[start:end]
suspend_args = 'device, final_shutdown' if 'IN BOOLEAN FinalShutdown' in suspend_controller else 'device'
start = source.find('static\nNTSTATUS\nUSBPORT_ResumeController(IN PDEVICE_OBJECT FdoDevice)\n{')
if start != -1:
    end = source.index('\n}\n', start) + len('\n}\n')
    resume_controller = source[start:end]
else:
    resume_controller = '#define USBPORT_ResumeController USBPORT_ResumeControllerHardware\n'

stubs = r'''
#include <assert.h>
#include <stdbool.h>

#define IN
#define VOID void
#define DPRINT_PWR(...) ((void)0)
#define DPRINT1(...) ((void)0)
#define TRUE true
#define FALSE false
#define NT_SUCCESS(s) ((s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER -1
#define STATUS_POWER_STATE_INVALID -2

typedef bool BOOLEAN;
typedef int NTSTATUS;
typedef enum { PowerDeviceD0 = 1, PowerDeviceD1, PowerDeviceD2, PowerDeviceD3 } DEVICE_POWER_STATE;
typedef enum { PowerActionNone, PowerActionReserved, PowerActionSleep,
               PowerActionHibernate, PowerActionShutdown, PowerActionShutdownReset,
               PowerActionShutdownOff } POWER_ACTION;
typedef struct { DEVICE_POWER_STATE DeviceState; } POWER_STATE;
typedef struct {
    POWER_STATE CurrentPowerState;
    unsigned HubFlags;
    POWER_ACTION ShutdownAction;
} USBHUB_FDO_EXTENSION, *PUSBHUB_FDO_EXTENSION;
typedef struct {
    PUSBHUB_FDO_EXTENSION HubExtension;
    POWER_STATE CurrentPowerState;
    void *DeviceHandle;
    void *PdoWaitWakeIrp;
    struct { void *SelfDevice; } Common;
    unsigned PortPdoFlags;
    unsigned PortNumber;
} USBHUB_PORT_PDO_EXTENSION, *PUSBHUB_PORT_PDO_EXTENSION;

enum {
    USBHUB_FDO_FLAG_DEVICE_STARTED = 1,
    USBHUB_PDO_FLAG_PORT_SUSPENDED = 1,
    USBHUB_PDO_FLAG_NOT_CONNECTED = 2,
    USBHUB_PDO_FLAG_DELETE_PENDING = 4,
    USBHUB_PDO_FLAG_WAKEUP_ENABLED = 8,
    USBHUB_PDO_FLAG_REMOTE_WAKEUP = 16,
    USBHUB_PDO_FLAG_POWER_D1_OR_D2 = 32,
    DevicePowerState = 1
};

typedef struct {
    struct {
        struct {
            POWER_STATE State;
            POWER_ACTION ShutdownType;
        } Power;
    } Parameters;
} IO_STACK_LOCATION, *PIO_STACK_LOCATION;

typedef struct { IO_STACK_LOCATION Current, Next; } IRP, *PIRP;

#define IoCopyCurrentIrpStackLocationToNext(irp) ((irp)->Next = (irp)->Current)
#define IoGetNextIrpStackLocation(irp) (&(irp)->Next)

static unsigned suspend_calls, resume_calls, completed_requests;
static NTSTATUS completed_status;
static BOOLEAN completed_wake;
static DEVICE_POWER_STATE reported_state;

#define USBH_HubSetD0(hub) ((hub)->CurrentPowerState.DeviceState = PowerDeviceD0)
static NTSTATUS USBH_PdoSetRemoteWakeup(PUSBHUB_PORT_PDO_EXTENSION port, BOOLEAN enable)
{
    (void)port;
    (void)enable;
    return STATUS_SUCCESS;
}

#define USBH_SyncResumePort(hub, number) (++resume_calls, STATUS_SUCCESS)
#define USBH_SyncSuspendPort(hub, number) (++suspend_calls, STATUS_SUCCESS)
#define PoSetPowerState(device, type, state) (reported_state = (state).DeviceState)
#define USBH_PdoCompletePowerRequests(port, status, wake) do { \
    ++completed_requests; completed_status = (status); completed_wake = (wake); \
} while (0)
'''

controller_stubs = r'''
#define ASSERT assert
#define DPRINT(...) ((void)0)
#define KeGetCurrentIrql() 0
#define APC_LEVEL 1
#define USBPORT_Wait(device, delay) ((void)0)

enum {
    USBPORT_TMFLAG_RH_SUSPENDED = 1,
    USBPORT_TMFLAG_HC_SUSPENDED = 2,
    USBPORT_FLAG_HC_SUSPEND = 1,
    USBPORT_MPFLAG_INTERRUPTS_ENABLED = 1,
    USBPORT_MPFLAG_SUSPENDED = 2
};

typedef struct { BOOLEAN Closed; unsigned Users; } EX_RUNDOWN_REF;
typedef struct { void (*SuspendController)(void *); }
    USBPORT_REGISTRATION_PACKET, *PUSBPORT_REGISTRATION_PACKET;
typedef struct { USBPORT_REGISTRATION_PACKET Packet; } MINI_PORT_INTERFACE;
typedef struct {
    unsigned TimerFlags, Flags, MiniPortFlags;
    struct { EX_RUNDOWN_REF ResumeRundown; } Aux;
    MINI_PORT_INTERFACE *MiniPortInterface;
    void *MiniPortExt;
} USBPORT_DEVICE_EXTENSION, *PUSBPORT_DEVICE_EXTENSION;
typedef struct { PUSBPORT_DEVICE_EXTENSION DeviceExtension; } DEVICE_OBJECT, *PDEVICE_OBJECT;

static unsigned drain_count, suspend_count, hardware_resume_count;

static void USBPORT_FlushController(PDEVICE_OBJECT device)
{
    assert(device->DeviceExtension->TimerFlags & USBPORT_TMFLAG_RH_SUSPENDED);
    ++drain_count;
}

static void suspend_hardware(void *context)
{
    assert(context);
    assert(drain_count > suspend_count);
    ++suspend_count;
}

static NTSTATUS USBPORT_ResumeControllerHardware(PDEVICE_OBJECT device)
{
    device->DeviceExtension->Flags &= ~USBPORT_FLAG_HC_SUSPEND;
    device->DeviceExtension->TimerFlags = 0;
    ++hardware_resume_count;
    return STATUS_SUCCESS;
}

static inline BOOLEAN ExAcquireRundownProtection(EX_RUNDOWN_REF *ref)
{
    if (ref->Closed)
        return FALSE;
    ++ref->Users;
    return TRUE;
}

static inline void ExReleaseRundownProtection(EX_RUNDOWN_REF *ref)
{
    assert(ref->Users);
    --ref->Users;
}

static inline void ExWaitForRundownProtectionRelease(EX_RUNDOWN_REF *ref)
{
    ref->Closed = TRUE;
    assert(!ref->Users);
}

#define ExRundownCompleted(ref) assert((ref)->Closed)
'''

tests = r'''
static NTSTATUS set_power(PUSBHUB_PORT_PDO_EXTENSION Port, POWER_STATE State, POWER_ACTION Action)
{
    (void)Action;
    return CALL;
}

static void test_hub(void)
{
    for (POWER_ACTION action = PowerActionShutdown; action <= PowerActionShutdownOff; ++action)
    {
        USBHUB_FDO_EXTENSION hub = {{PowerDeviceD0}, USBHUB_FDO_FLAG_DEVICE_STARTED, action};
        USBHUB_PORT_PDO_EXTENSION port = {
            .HubExtension = &hub,
            .CurrentPowerState = {PowerDeviceD0},
            .DeviceHandle = &hub,
            .PortNumber = 1,
            .PortPdoFlags = USBHUB_PDO_FLAG_POWER_D1_OR_D2
        };
        IRP irp = { .Current.Parameters.Power = {{PowerDeviceD3}, PowerActionNone} };

        USBH_CopyDevicePowerIrp(&hub, &irp);
        suspend_calls = completed_requests = 0;
        assert(set_power(&port, irp.Next.Parameters.Power.State,
                         irp.Next.Parameters.Power.ShutdownType) == STATUS_SUCCESS);
        assert(suspend_calls == 0);
        assert(irp.Next.Parameters.Power.ShutdownType == action);
        assert(irp.Current.Parameters.Power.ShutdownType == PowerActionNone);
        assert(port.PortPdoFlags == 0);
        assert(port.CurrentPowerState.DeviceState == PowerDeviceD3 && reported_state == PowerDeviceD3);
        assert(completed_requests == 1 && completed_status == STATUS_POWER_STATE_INVALID && completed_wake);
    }

    for (POWER_ACTION action = PowerActionNone; action <= PowerActionHibernate; ++action)
    {
        USBHUB_FDO_EXTENSION hub = {{PowerDeviceD0}, USBHUB_FDO_FLAG_DEVICE_STARTED, PowerActionNone};
        USBHUB_PORT_PDO_EXTENSION port = {
            .HubExtension = &hub,
            .CurrentPowerState = {PowerDeviceD0},
            .DeviceHandle = &hub,
            .PortNumber = 1
        };
        IRP irp = { .Current.Parameters.Power = {{PowerDeviceD3}, action} };

        USBH_CopyDevicePowerIrp(&hub, &irp);
        suspend_calls = resume_calls = 0;
        assert(set_power(&port, irp.Next.Parameters.Power.State,
                         irp.Next.Parameters.Power.ShutdownType) == STATUS_SUCCESS);
        assert(suspend_calls == 1 && (port.PortPdoFlags & USBHUB_PDO_FLAG_PORT_SUSPENDED));
        assert(irp.Next.Parameters.Power.ShutdownType == action);
        assert(set_power(&port, (POWER_STATE){PowerDeviceD0}, PowerActionNone) == STATUS_SUCCESS);
        assert(resume_calls == 1 && !(port.PortPdoFlags & USBHUB_PDO_FLAG_PORT_SUSPENDED));
        assert(port.CurrentPowerState.DeviceState == PowerDeviceD0 && reported_state == PowerDeviceD0);
    }
}
'''

controller_tests = r'''
static void suspend_controller(PDEVICE_OBJECT device, BOOLEAN final_shutdown)
{
    (void)final_shutdown;
    USBPORT_SuspendController(SUSPEND_ARGS);
}

static void test_controller(void)
{
    USBPORT_DEVICE_EXTENSION controller = { .MiniPortFlags = USBPORT_MPFLAG_INTERRUPTS_ENABLED };
    MINI_PORT_INTERFACE miniport = {{suspend_hardware}};
    DEVICE_OBJECT device = {&controller};
    controller.MiniPortInterface = &miniport;
    controller.MiniPortExt = &controller;

    suspend_controller(&device, FALSE);
    assert(drain_count == 1 && suspend_count == 1);
    assert(USBPORT_ResumeController(&device) == STATUS_SUCCESS);
    assert(hardware_resume_count == 1);

    suspend_controller(&device, TRUE);
    assert(drain_count == 2 && suspend_count == 2);
    assert(USBPORT_ResumeController(&device) == STATUS_POWER_STATE_INVALID);
    assert(hardware_resume_count == 1);
    assert(controller.Flags & USBPORT_FLAG_HC_SUSPEND);

    suspend_controller(&device, TRUE);
    assert(drain_count == 2 && suspend_count == 2);
}
'''

calls = ['test_controller();', 'test_hub();'] if args.controller_first else ['test_hub();', 'test_controller();']
main = 'int main(void) { ' + ' '.join(calls) + ' }\n'

with tempfile.TemporaryDirectory(prefix='usb-hub-power-') as directory:
    work = Path(directory)
    (work / 'test.c').write_text(stubs + copy_power + transition + tests.replace('CALL', invoke)
                                 + controller_stubs + suspend_controller + resume_controller
                                 + controller_tests.replace('SUSPEND_ARGS', suspend_args) + main)
    subprocess.run(shlex.split(os.environ.get('CC', 'cc')) + [
        '-std=gnu11', '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
        str(work / 'test.c'), '-o', str(work / 'test')], check=True)
    subprocess.run([str(work / 'test')], check=True)
