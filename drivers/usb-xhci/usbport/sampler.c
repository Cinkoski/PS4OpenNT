/*
 * PROJECT:     LiberNT USB Port Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Samples an IRQ-less controller while stream devices have transfers
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include "usbport.h"

#define NDEBUG
#include <debug.h>

/*
 * A device with streams takes many transfers at once, so its submitter must not
 * wait for each of them as USBPORT_RunFastPoll does. A thread samples the
 * controller instead. It runs at PASSIVE_LEVEL between two samples, so neither
 * DPCs nor the scheduler wait for it. A device that stays silent sends it back
 * to sleep, and the 1 ms controller timer takes over until the next progress.
 */
#define USBPORT_SAMPLER_INTERVAL_US 10
#define USBPORT_SAMPLER_SILENCE_US  2000

typedef struct _USBPORT_STREAM_SAMPLER {
  PDEVICE_OBJECT FdoDevice;
  HANDLE ThreadHandle;
  KEVENT WakeEvent;
  volatile LONG Exit;
  volatile LONG Asleep;
  volatile LONG Outstanding;
  volatile LONG Progress; /* Counts submissions and completions. */
  volatile ULONGLONG PerfWakeTime;
} USBPORT_STREAM_SAMPLER;

static
VOID
USBPORT_WakeStreamSampler(IN PUSBPORT_STREAM_SAMPLER Sampler)
{
    if (InterlockedExchange(&Sampler->Asleep, 0))
    {
        Sampler->PerfWakeTime = UsbPerfNow();
        KeSetEvent(&Sampler->WakeEvent, EVENT_INCREMENT, FALSE);
    }
}

/* Samples until nothing is outstanding or the device stayed silent too long. */
static
LONG
USBPORT_RunStreamSampler(IN PUSBPORT_STREAM_SAMPLER Sampler)
{
    PUSBPORT_DEVICE_EXTENSION FdoExtension = Sampler->FdoDevice->DeviceExtension;
    ULONGLONG LastTime, Now, Counter, Time;
    LONG Seen, Progress;

    Seen = InterlockedCompareExchange(&Sampler->Progress, 0, 0);
    LastTime = KeQueryInterruptTimePrecise(&Counter);

    while (!Sampler->Exit &&
           InterlockedCompareExchange(&Sampler->Outstanding, 0, 0) > 0 &&
           !(FdoExtension->TimerFlags & USBPORT_TMFLAG_HC_SUSPENDED))
    {
        Time = UsbPerfNow();
        USBPORT_PollMiniport(Sampler->FdoDevice);
        UsbPerfEnd(USB_PERF_SAMPLER_PASS, Time);

        Now = KeQueryInterruptTimePrecise(&Counter);
        Progress = InterlockedCompareExchange(&Sampler->Progress, 0, 0);
        if (Progress != Seen)
        {
            Seen = Progress;
            LastTime = Now;
        }
        else if (Now - LastTime >= USBPORT_SAMPLER_SILENCE_US * 10)
        {
            break;
        }

        KeStallExecutionProcessor(USBPORT_SAMPLER_INTERVAL_US);
    }

    return Seen;
}

static
VOID
NTAPI
USBPORT_StreamSamplerThread(IN PVOID StartContext)
{
    PUSBPORT_STREAM_SAMPLER Sampler = StartContext;
    ULONGLONG Time;
    LONG Seen;

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);

    while (!Sampler->Exit)
    {
        Seen = USBPORT_RunStreamSampler(Sampler);

        /* Progress after the last sample would otherwise find nobody to wake. */
        InterlockedExchange(&Sampler->Asleep, 1);
        if (InterlockedCompareExchange(&Sampler->Progress, 0, 0) != Seen &&
            InterlockedCompareExchange(&Sampler->Outstanding, 0, 0) > 0 &&
            InterlockedExchange(&Sampler->Asleep, 0))
        {
            continue;
        }

        Time = UsbPerfNow();
        KeWaitForSingleObject(&Sampler->WakeEvent, Executive, KernelMode, FALSE, NULL);
        if (!Sampler->Exit)
        {
            UsbPerfEnd(USB_PERF_SAMPLER_SLEEP, Time);
            UsbPerfEnd(USB_PERF_SAMPLER_WAKE, Sampler->PerfWakeTime);
        }
    }

    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Prepares sampling before the first streams open. An interrupting controller
 * needs none. */
NTSTATUS
NTAPI
USBPORT_StartStreamSampler(IN PDEVICE_OBJECT FdoDevice)
{
    PUSBPORT_DEVICE_EXTENSION FdoExtension = FdoDevice->DeviceExtension;
    PUSBPORT_STREAM_SAMPLER Sampler;
    NTSTATUS Status = STATUS_SUCCESS;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (!(FdoExtension->Flags & USBPORT_FLAG_HC_POLLING))
        return STATUS_SUCCESS;

    KeWaitForSingleObject(&FdoExtension->DeviceSemaphore, Executive, KernelMode, FALSE, NULL);

    Sampler = FdoExtension->Aux.StreamSampler;
    if (!Sampler)
    {
        Sampler = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Sampler), USB_PORT_TAG);
        if (!Sampler)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Exit;
        }
        RtlZeroMemory(Sampler, sizeof(*Sampler));
        Sampler->FdoDevice = FdoDevice;
        KeInitializeEvent(&Sampler->WakeEvent, SynchronizationEvent, FALSE);
    }

    if (!Sampler->ThreadHandle)
    {
        Sampler->Exit = 0;
        Status = PsCreateSystemThread(&Sampler->ThreadHandle,
                                      THREAD_ALL_ACCESS,
                                      NULL,
                                      NULL,
                                      NULL,
                                      USBPORT_StreamSamplerThread,
                                      Sampler);
        if (!NT_SUCCESS(Status))
            Sampler->ThreadHandle = NULL;
    }

    (VOID)InterlockedExchangePointer((PVOID *)&FdoExtension->Aux.StreamSampler, Sampler);

Exit:
    KeReleaseSemaphore(&FdoExtension->DeviceSemaphore, LOW_REALTIME_PRIORITY, 1, FALSE);
    return Status;
}

/* Ends the thread. The object stays, because transfers may still refer to it. */
VOID
NTAPI
USBPORT_StopStreamSampler(IN PDEVICE_OBJECT FdoDevice)
{
    PUSBPORT_DEVICE_EXTENSION FdoExtension = FdoDevice->DeviceExtension;
    PUSBPORT_STREAM_SAMPLER Sampler = FdoExtension->Aux.StreamSampler;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    if (!Sampler || !Sampler->ThreadHandle)
        return;

    InterlockedExchange(&Sampler->Exit, 1);
    KeSetEvent(&Sampler->WakeEvent, EVENT_INCREMENT, FALSE);
    ZwWaitForSingleObject(Sampler->ThreadHandle, FALSE, NULL);
    ZwClose(Sampler->ThreadHandle);
    Sampler->ThreadHandle = NULL;
    KeClearEvent(&Sampler->WakeEvent);
}

VOID
NTAPI
USBPORT_FreeStreamSampler(IN PDEVICE_OBJECT FdoDevice)
{
    PUSBPORT_DEVICE_EXTENSION FdoExtension = FdoDevice->DeviceExtension;
    PUSBPORT_STREAM_SAMPLER Sampler;

    USBPORT_StopStreamSampler(FdoDevice);
    Sampler = InterlockedExchangePointer((PVOID *)&FdoExtension->Aux.StreamSampler, NULL);
    if (Sampler)
        ExFreePoolWithTag(Sampler, USB_PORT_TAG);
}

/* Claims a transfer that is about to be queued. Returns FALSE for the devices
 * whose submitter samples the controller itself. */
BOOLEAN
NTAPI
USBPORT_BeginSampledTransfer(IN PUSBPORT_DEVICE_EXTENSION FdoExtension,
                             IN PUSBPORT_DEVICE_HANDLE DeviceHandle,
                             IN PUSBPORT_TRANSFER Transfer)
{
    PUSBPORT_STREAM_SAMPLER Sampler = FdoExtension->Aux.StreamSampler;

    if (!Sampler ||
        !DeviceHandle->StreamPipeCount ||
        Transfer->Endpoint->EndpointProperties.TransferType != USBPORT_TRANSFER_TYPE_BULK)
    {
        return FALSE;
    }

    ASSERT(!(Transfer->Flags & TRANSFER_FLAG_SAMPLED));
    InterlockedOr((volatile LONG *)&Transfer->Flags, TRANSFER_FLAG_SAMPLED);
    InterlockedIncrement(&Sampler->Outstanding);
    return TRUE;
}

/* The transfer may already be gone when its submitter gets here. */
VOID
NTAPI
USBPORT_KickStreamSampler(IN PUSBPORT_DEVICE_EXTENSION FdoExtension)
{
    PUSBPORT_STREAM_SAMPLER Sampler = FdoExtension->Aux.StreamSampler;

    InterlockedIncrement(&Sampler->Progress);
    USBPORT_WakeStreamSampler(Sampler);
}

VOID
NTAPI
USBPORT_EndSampledTransfer(IN PUSBPORT_DEVICE_EXTENSION FdoExtension,
                           IN PUSBPORT_TRANSFER Transfer)
{
    PUSBPORT_STREAM_SAMPLER Sampler = FdoExtension->Aux.StreamSampler;
    LONG Flags;

    Flags = InterlockedAnd((volatile LONG *)&Transfer->Flags, ~TRANSFER_FLAG_SAMPLED);
    if (!(Flags & TRANSFER_FLAG_SAMPLED))
        return;

    ASSERT(Sampler && Sampler->Outstanding > 0);
    InterlockedIncrement(&Sampler->Progress);
    if (InterlockedDecrement(&Sampler->Outstanding) > 0)
        USBPORT_WakeStreamSampler(Sampler);
}
