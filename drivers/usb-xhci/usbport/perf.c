/*
 * PROJECT:     PS4OpenNT USB Port Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Publishes the temporary timing counters in the registry
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#include "usbport.h"

#define NDEBUG
#include <debug.h>

#define USB_PERF_INTERVAL 10000000ULL /* 1 s in 100 ns units */

USB_PERF_CPU UsbPerfCpu[USB_PERF_CPUS];

/* Only the publisher uses these, and USBPORT_PerfBusy admits one at a time. */
static USB_PERF_CPU USBPORT_PerfBase[USB_PERF_CPUS];
static ULONGLONG USBPORT_PerfStartTsc, USBPORT_PerfStartTime, USBPORT_PerfResetTime;
static volatile LONG USBPORT_PerfBusy;
static ULONGLONG USBPORT_PerfLastTime;

static const PCWSTR USBPORT_PerfNames[] = {
    L"01 Submit", L"02 Submit.Allocate", L"03 Submit.Queue", L"04 Submit.Flush", L"05 Submit.Kick",
    L"06 Map", L"07 Worker", L"08 Worker.PollEpWait", L"09 Worker.PollEpHold", L"10 Worker.SubmitWait",
    L"11 Worker.SubmitHold", L"12 BounceAlloc", L"13 BounceCopy", L"14 DoorbellWrite", L"15 DoorbellRead",
    L"16 SamplerPass", L"17 Sampler.PollWait", L"18 Sampler.PollIdle", L"19 Sampler.PollBusy", L"20 OtherPoll",
    L"21 SamplerSleep", L"22 SamplerWake", L"23 StatusRead", L"24 InterruptAck", L"25 DrainDpc",
    L"26 Done", L"27 Done.Unmap", L"28 Done.Irp", L"29 Urb.Queued", L"30 Urb.HwOut", L"31 Urb.HwIn",
    L"32 Urb.Total", L"33 Urb.DoneWait", L"34 EventsPerService", L"35 BounceBytes", L"36 BounceSlots",
    L"37 BounceBusy",
};
C_ASSERT(RTL_NUMBER_OF(USBPORT_PerfNames) == USB_PERF_MAX);

static
VOID
USBPORT_PerfSetText(IN HANDLE Key,
                    IN PCWSTR Name,
                    IN PCWSTR Text)
{
    UNICODE_STRING ValueName;

    RtlInitUnicodeString(&ValueName, Name);
    ZwSetValueKey(Key, &ValueName, 0, REG_SZ, (PVOID)Text, (ULONG)(wcslen(Text) + 1) * sizeof(WCHAR));
}

static
VOID
USBPORT_PerfWrite(IN HANDLE Key,
                  IN PUSB_PERF_CPU Miniport,
                  IN BOOLEAN Reset,
                  IN ULONGLONG TscKHz)
{
    USB_PERF_COUNTER *Port, *Mini, *Base;
    ULONGLONG Count, Sum, Max, CpuSum;
    WCHAR Text[256], *End;
    SIZE_T Left;
    ULONG Id, Cpu;

    for (Id = 0; Id < USB_PERF_MAX; Id++)
    {
        BOOLEAN IsTime = Id < USB_PERF_FIRST_VALUE;
        WCHAR Cpus[160] = L"";

        End = Cpus;
        Left = sizeof(Cpus);
        Count = Sum = Max = 0;
        for (Cpu = 0; Cpu < USB_PERF_CPUS; Cpu++)
        {
            Port = &UsbPerfCpu[Cpu].Counter[Id];
            Mini = &Miniport[Cpu].Counter[Id];
            Base = &USBPORT_PerfBase[Cpu].Counter[Id];
            if (Reset)
            {
                Base->Count = Port->Count + Mini->Count;
                Base->Sum = Port->Sum + Mini->Sum;
                Port->Max = Mini->Max = 0;
                continue;
            }

            CpuSum = Port->Sum + Mini->Sum - Base->Sum;
            Count += Port->Count + Mini->Count - Base->Count;
            Sum += CpuSum;
            Max = max(Max, max(Port->Max, Mini->Max));
            if (CpuSum)
            {
                RtlStringCbPrintfExW(End, Left, &End, &Left, 0, L" %lu:%I64u", Cpu,
                                     IsTime ? CpuSum * 1000 / TscKHz : CpuSum);
            }
        }

        if (IsTime)
        {
            RtlStringCbPrintfW(Text, sizeof(Text), L"n=%I64u us=%I64u avg_ns=%I64u max_us=%I64u cpu_us=%s",
                               Count, Sum * 1000 / TscKHz, Count ? Sum / Count * 1000000 / TscKHz : 0,
                               Max * 1000 / TscKHz, Cpus);
        }
        else
        {
            RtlStringCbPrintfW(Text, sizeof(Text), L"n=%I64u sum=%I64u avg=%I64u max=%I64u cpu_sum=%s",
                               Count, Sum, Count ? Sum / Count : 0, Max, Cpus);
        }
        USBPORT_PerfSetText(Key, USBPORT_PerfNames[Id], Text);
    }
}

/* Deleting the key starts a new measurement at the next run. */
static
VOID
NTAPI
USBPORT_PerfPublish(IN PDEVICE_OBJECT FdoDevice,
                    IN PVOID Context)
{
    PUSBPORT_DEVICE_EXTENSION FdoExtension = FdoDevice->DeviceExtension;
    PUSBPORT_REGISTRATION_PACKET Packet = &FdoExtension->MiniPortInterface->Packet;
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\HARDWARE\\UsbPerf");
    OBJECT_ATTRIBUTES Attributes;
    PUSB_PERF_CPU Miniport = NULL;
    ULONGLONG Counter, Time, Tsc, TscKHz;
    ULONG Disposition;
    WCHAR Text[64];
    HANDLE Key;

    Time = KeQueryInterruptTimePrecise(&Counter);
    Tsc = UsbPerfNow();
    if (!USBPORT_PerfStartTsc)
    {
        USBPORT_PerfStartTsc = Tsc;
        USBPORT_PerfStartTime = Time;
        goto Exit;
    }

    TscKHz = (Tsc - USBPORT_PerfStartTsc) * 10 / ((Time - USBPORT_PerfStartTime) / 1000 + 1);
    if (!TscKHz || !Packet->PassThru ||
        Packet->PassThru(FdoExtension->MiniPortExt, (PVOID)&GUID_PS4_USB_PERF_TABLE,
                         sizeof(Miniport), &Miniport) != MP_STATUS_SUCCESS)
    {
        goto Exit;
    }

    InitializeObjectAttributes(&Attributes, &KeyName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&Key, KEY_SET_VALUE, &Attributes, 0, NULL, REG_OPTION_VOLATILE, &Disposition)))
        goto Exit;

    if (Disposition == REG_CREATED_NEW_KEY)
    {
        USBPORT_PerfResetTime = Time;
        USBPORT_PerfWrite(Key, Miniport, TRUE, TscKHz);
    }
    else
    {
        USBPORT_PerfWrite(Key, Miniport, FALSE, TscKHz);
    }
    RtlStringCbPrintfW(Text, sizeof(Text), L"elapsed_ms=%I64u tsc_khz=%I64u",
                       (Time - USBPORT_PerfResetTime) / 10000, TscKHz);
    USBPORT_PerfSetText(Key, L"00 Window", Text);
    ZwClose(Key);

Exit:
    IoFreeWorkItem(Context);
    InterlockedExchange(&USBPORT_PerfBusy, 0);
}

/* Called by the controller timer. The registry may wait for the disk behind
 * this controller, so no thread that USB I/O depends on may write to it. */
VOID
NTAPI
USBPORT_PerfTick(IN PDEVICE_OBJECT FdoDevice)
{
    PUSBPORT_DEVICE_EXTENSION FdoExtension = FdoDevice->DeviceExtension;
    ULONGLONG Now = KeQueryInterruptTime();
    PIO_WORKITEM WorkItem;

    if (!FdoExtension->Aux.StreamSampler ||
        Now - USBPORT_PerfLastTime < USB_PERF_INTERVAL ||
        InterlockedCompareExchange(&USBPORT_PerfBusy, 1, 0) != 0)
    {
        return;
    }

    USBPORT_PerfLastTime = Now;
    WorkItem = IoAllocateWorkItem(FdoDevice);
    if (WorkItem)
        IoQueueWorkItem(WorkItem, USBPORT_PerfPublish, DelayedWorkQueue, WorkItem);
    else
        InterlockedExchange(&USBPORT_PerfBusy, 0);
}
