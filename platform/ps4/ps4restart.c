/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <ntoskrnl.h>
#include <ps4/ps4coldreset.h>
#include <ps4/ps4restart.h>
#include <ps4/ps4warmdma.h>

#define EFI_RESET_PLATFORM_SPECIFIC 3

typedef VOID (*PPS4_RESET_SYSTEM)(ULONG, ULONG_PTR, ULONG_PTR, PVOID);

static const GUID Ps4WarmGuid = PS4_WARMBOOT_GUID;
static PPS4_RESET_SYSTEM Ps4WarmResetSystem;
static PS4_COLD_RESET_CLAIM Ps4ColdResetClaim;

static
BOOLEAN
KiPs4PinWarmRestartToBsp(VOID)
{
    LARGE_INTEGER Interval;
    ULONG Attempt;

    KeSetSystemAffinityThreadEx(1);
    Interval.QuadPart = -10000LL;

    for (Attempt = 0;
         KeGetCurrentProcessorNumber() != 0 && Attempt < 100;
         Attempt++)
    {
        KeDelayExecutionThread(KernelMode, FALSE, &Interval);
    }

    return KeGetCurrentProcessorNumber() == 0;
}

static NTSTATUS
KiPs4RequestWarmDma(_In_ ULONG Ioctl)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(PS4_WARM_DMA_DEVICE);
    PFILE_OBJECT File;
    PDEVICE_OBJECT Device;
    IO_STATUS_BLOCK IoStatus;
    KEVENT Event;
    PIRP Irp;
    NTSTATUS Status;

    PAGED_CODE();
    Status = IoGetDeviceObjectPointer(&Name, FILE_READ_DATA, &File, &Device);
    if (!NT_SUCCESS(Status))
        return Status;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(Ioctl, Device, NULL, 0, NULL, 0, TRUE, &Event, &IoStatus);
    if (Irp == NULL)
        Status = STATUS_INSUFFICIENT_RESOURCES;
    else
    {
        Status = IoCallDriver(Device, Irp);
        if (Status == STATUS_PENDING)
        {
            KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
            Status = IoStatus.Status;
        }
    }
    ObDereferenceObject(File);
    if (Status != STATUS_SUCCESS)
    {
        DbgPrint("PS4 warm restart: GPU request 0x%lx failed (0x%08lx)\n", Ioctl, Status);
        return NT_SUCCESS(Status) ? STATUS_DEVICE_PROTOCOL_ERROR : Status;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI
KiPs4QuiesceWarmRestart(VOID)
{
    return KiPs4RequestWarmDma(IOCTL_PS4_WARM_DMA_QUIESCE);
}

/* Without this pci.sys would reset the console when its bus gets the S5 request.
 * It cannot be taken back, so it comes after everything that can refuse. */
static
NTSTATUS
KiPs4ClaimColdReset(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(PS4_COLD_RESET_CALLBACK);
    OBJECT_ATTRIBUTES ObjectAttributes;
    PCALLBACK_OBJECT Callback;
    NTSTATUS Status;

    PAGED_CODE();
    InitializeObjectAttributes(&ObjectAttributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ExCreateCallback(&Callback, &ObjectAttributes, FALSE, FALSE);
    if (NT_SUCCESS(Status))
    {
        ExNotifyCallback(Callback, &Ps4ColdResetClaim, NULL);
        ObDereferenceObject(Callback);
        if (Ps4ColdResetClaim.ColdReset == NULL)
            Status = STATUS_DEVICE_NOT_READY;
    }
    if (!NT_SUCCESS(Status))
        DbgPrint("PS4 warm restart: pci.sys offers no cold reset (0x%08lx)\n", Status);
    return Status;
}

static
NTSTATUS
NTAPI
KiPs4PrepareWarmRestart(
    _Out_ PBOOLEAN Requested)
{
    PS4_WARMBOOT_REQUEST_V1 Request;
    ULONG Size = sizeof(Request);
    NTSTATUS ReadStatus, Status;

    PAGED_CODE();
    *Requested = FALSE;
    ReadStatus = HalGetEnvironmentVariableEx(PS4_WARMBOOT_REQUEST, &Ps4WarmGuid, &Request, &Size, NULL);
    if (ReadStatus == STATUS_VARIABLE_NOT_FOUND)
        return STATUS_SUCCESS;

    /* A request that cannot be read would refuse every later restart as well. */
    Status = HalSetEnvironmentVariableEx(PS4_WARMBOOT_REQUEST, &Ps4WarmGuid, NULL, 0,
                                         VARIABLE_ATTRIBUTE_NON_VOLATILE);
    if (!NT_SUCCESS(ReadStatus))
    {
        DbgPrint("PS4 warm restart: unreadable request (0x%08lx)\n", ReadStatus);
        return ReadStatus;
    }
    if (!NT_SUCCESS(Status))
        return Status;
    if (Size != sizeof(Request) || Request.Version != PS4_WARMBOOT_VERSION)
        return STATUS_INVALID_PARAMETER;
    *Requested = Request.ProcessId == HandleToULong(PsGetCurrentProcessId()) &&
                 Request.ThreadId == HandleToULong(PsGetCurrentThreadId());
    if (!*Requested)
        return STATUS_SUCCESS;
    if (!KiPs4PinWarmRestartToBsp())
    {
        DbgPrint("PS4 warm restart: could not move the shutdown thread to BSP\n");
        return STATUS_DEVICE_NOT_READY;
    }

    DbgPrint("PS4 warm restart: shutdown thread pinned to BSP\n");
    Status = KiPs4RequestWarmDma(IOCTL_PS4_WARM_DMA_QUERY);
    if (!NT_SUCCESS(Status))
        return Status;
    return KiPs4ClaimColdReset();
}

/* The system is already shut down: reset the console rather than leave it halted.
 * pci.sys asks the EMC for a cold reset, without EFI ResetSystem(), so this
 * cannot enter the warm path again. The HAL is only a last try. */
static
DECLSPEC_NORETURN
VOID
KiPs4ColdReset(VOID)
{
    DbgPrint("PS4 warm restart: falling back to a cold reset\n");
    ASSERT(Ps4ColdResetClaim.ColdReset != NULL);
    Ps4ColdResetClaim.ColdReset();
    HalReturnToFirmware(HalRebootRoutine);
    for (;;)
        HalHaltSystem();
}

static
VOID
NTAPI
KiPs4EnterWarmRestart(
    _In_ NTSTATUS ShutdownStatus)
{
    UCHAR Data[sizeof(WCHAR) + sizeof(GUID)] = {0};
    KIRQL OldIrql;

    ASSERT(Ps4WarmResetSystem != NULL);
    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);

    /* Until the freeze this is an ordinary reboot, which does not freeze either:
     * a processor that no longer answers must not get in the way of it. */
    if (!NT_SUCCESS(ShutdownStatus))
    {
        DbgPrint("PS4 warm restart: shutdown failed (0x%08lx)\n", ShutdownStatus);
        KiPs4ColdReset();
    }
    if (KeGetCurrentProcessorNumber() != 0)
    {
        DbgPrint("PS4 warm restart: shutdown entered firmware handoff off BSP\n");
        KiPs4ColdReset();
    }

    RtlCopyMemory(Data + sizeof(WCHAR), &Ps4WarmGuid, sizeof(GUID));

    /* A reboot above DISPATCH_LEVEL takes the display back through dxgkrnl, whose
     * adapter is powered down by now. Above PASSIVE_LEVEL this only drops the callback. */
    KeRaiseIrql(APC_LEVEL, &OldIrql);
    InbvNotifyDisplayOwnershipLost(NULL);

    DbgPrint("PS4 warm restart: freezing processors from BSP\n");
    KeFreezeExecution(NULL, NULL);
    if (!KiHasFreezeFailure())
        Ps4WarmResetSystem(EFI_RESET_PLATFORM_SPECIFIC, 0, sizeof(Data), Data);

    DbgPrint("PS4 warm restart: CPU freeze or firmware handoff failed\n");
    KiPs4ColdReset();
}

CODE_SEG("INIT")
VOID
KiAmd64InitializeWarmRestart(VOID)
{
    PVIRTUAL_EFI_RUNTIME_SERVICES Services;
    UCHAR Version;
    ULONG Size = sizeof(Version);
    NTSTATUS Status;

    if (!KeLoaderBlock->FirmwareInformation.FirmwareTypeEfi)
        return;
    Services = KeLoaderBlock->FirmwareInformation.u.EfiInformation.VirtualEfiRuntimeServices;
    if (!Services || !Services->ResetSystem)
        return;

    Status = HalGetEnvironmentVariableEx(PS4_WARMBOOT_CAPABILITY, &Ps4WarmGuid, &Version, &Size, NULL);
    if (Status == STATUS_VARIABLE_NOT_FOUND || Status == STATUS_NOT_IMPLEMENTED)
        return;
    if (!NT_SUCCESS(Status) || Size != sizeof(Version) || Version != PS4_WARMBOOT_VERSION)
    {
        DbgPrint("PS4 warm restart: unsupported boot capability (0x%08lx)\n", Status);
        return;
    }

    Status = HalSetEnvironmentVariableEx(PS4_WARMBOOT_KERNEL, &Ps4WarmGuid, &Version, sizeof(Version),
                                         VARIABLE_ATTRIBUTE_NON_VOLATILE);
    if (!NT_SUCCESS(Status))
    {
        DbgPrint("PS4 warm restart: cannot publish kernel capability (0x%08lx)\n", Status);
        return;
    }

    Ps4WarmResetSystem = (PPS4_RESET_SYSTEM)Services->ResetSystem;
    PopEnterWarmRestart = KiPs4EnterWarmRestart;
    PopQuiesceWarmRestart = KiPs4QuiesceWarmRestart;
    PopPrepareWarmRestart = KiPs4PrepareWarmRestart;
}
