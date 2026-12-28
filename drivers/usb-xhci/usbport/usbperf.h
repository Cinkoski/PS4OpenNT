/*
 * PROJECT:     PS4OpenNT USB drivers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Temporary timing counters of the transfer path, shared with usbxhci
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#pragma once

/*
 * Every CPU writes its own cache lines without a lock, so recording never waits.
 * A thread preempted in the middle of an update can lose a sample, which does
 * not matter for averages. Each driver has its own table, and usbport adds them
 * up. The names in perf.c follow this order.
 */
typedef enum _USB_PERF_ID {
  USB_PERF_SUBMIT,        /* Bulk, interrupt or control URB, entry to return */
  USB_PERF_ALLOCATE,      /* .. validation and transfer allocation */
  USB_PERF_QUEUE,         /* .. cache flush, IRP table, pending list */
  USB_PERF_FLUSH,         /* .. USBPORT_FlushPendingTransfers */
  USB_PERF_KICK,          /* .. wake the sampler */
  USB_PERF_MAP,           /* DMA channel, mapping and scatter list */
  USB_PERF_WORKER,        /* USBPORT_EndpointWorker, all callers */
  USB_PERF_POLL_EP_WAIT,  /* .. MiniportSpinLock before PollEndpoint */
  USB_PERF_POLL_EP_HOLD,  /* .. PollEndpoint, lock held */
  USB_PERF_SUBMIT_WAIT,   /* .. MiniportSpinLock before SubmitTransfer */
  USB_PERF_SUBMIT_HOLD,   /* .. SubmitTransfer, lock held */
  USB_PERF_BOUNCE_ALLOC,  /* .... bounce slot, zeroed for IN */
  USB_PERF_BOUNCE_COPY,   /* Bounce copy, both directions */
  USB_PERF_DOORBELL_WRITE,
  USB_PERF_DOORBELL_READ, /* Read back that flushes the write */
  USB_PERF_SAMPLER_PASS,  /* One sampler poll with its completions, no stall */
  USB_PERF_POLL_WAIT,     /* .. MiniportSpinLock, PASSIVE_LEVEL callers */
  USB_PERF_POLL_IDLE,     /* .. PollController, lock held, nothing done */
  USB_PERF_POLL_BUSY,     /* .. PollController, lock held, transfers done */
  USB_PERF_POLL_OTHER,    /* PollController for the timer and other DPCs */
  USB_PERF_SAMPLER_SLEEP,
  USB_PERF_SAMPLER_WAKE,  /* KeSetEvent to the thread running */
  USB_PERF_STATUS_READ,   /* USBSTS read, once or more in every poll */
  USB_PERF_INTERRUPT_ACK, /* USBSTS and IMAN accesses after an event */
  USB_PERF_DRAIN_DPC,     /* DPC that every PollEndpoint queues */
  USB_PERF_DONE,          /* USBPORT_DoneTransfer */
  USB_PERF_UNMAP,         /* .. FlushAdapterBuffers, FreeMapRegisters */
  USB_PERF_IRP,           /* .. IoCompleteRequest with the driver above */
  USB_PERF_URB_QUEUED,    /* Queued to SubmitTransfer */
  USB_PERF_URB_OUT,       /* SubmitTransfer to completion seen, OUT */
  USB_PERF_URB_IN,        /* SubmitTransfer to completion seen, IN */
  USB_PERF_URB_TOTAL,     /* Queued to completion seen */
  USB_PERF_URB_DONE_WAIT, /* Completion seen to USBPORT_DoneTransfer */
  USB_PERF_FIRST_VALUE,   /* The rest are plain values, not times */
  USB_PERF_EVENTS = USB_PERF_FIRST_VALUE, /* Events in one ring service */
  USB_PERF_BOUNCE_BYTES,
  USB_PERF_BOUNCE_SLOTS,  /* Slots in use after an allocation */
  USB_PERF_BOUNCE_BUSY,
  USB_PERF_MAX
} USB_PERF_ID;

#define USB_PERF_CPUS 8

typedef struct _USB_PERF_COUNTER {
  ULONGLONG Count;
  ULONGLONG Sum;
  ULONGLONG Max;
} USB_PERF_COUNTER;

typedef struct DECLSPEC_ALIGN(64) _USB_PERF_CPU {
  USB_PERF_COUNTER Counter[USB_PERF_MAX];
} USB_PERF_CPU, *PUSB_PERF_CPU;

extern USB_PERF_CPU UsbPerfCpu[USB_PERF_CPUS];

/* The miniport returns its table for this PassThru request. */
static const GUID GUID_PS4_USB_PERF_TABLE =
    {0x6f1f0a52, 0x3b0e, 0x4c5b, {0x9a, 0x51, 0x70, 0x73, 0x34, 0x75, 0x73, 0x62}};

static inline VOID UsbPerfAdd(USB_PERF_ID Id, ULONGLONG Value)
{
    USB_PERF_COUNTER *Counter = &UsbPerfCpu[KeGetCurrentProcessorNumber() % USB_PERF_CPUS].Counter[Id];

    /* A time across CPUs whose counters differ slightly. */
    if ((LONGLONG)Value < 0)
        Value = 0;

    Counter->Count++;
    Counter->Sum += Value;
    if (Value > Counter->Max)
        Counter->Max = Value;
}

static inline ULONGLONG UsbPerfNow(VOID)
{
    return ReadTimeStampCounter();
}

/* Records the time since Start, unless that is 0, and returns the time now. */
static inline ULONGLONG UsbPerfEnd(USB_PERF_ID Id, ULONGLONG Start)
{
    ULONGLONG Now = UsbPerfNow();

    if (Start)
        UsbPerfAdd(Id, Now - Start);
    return Now;
}
