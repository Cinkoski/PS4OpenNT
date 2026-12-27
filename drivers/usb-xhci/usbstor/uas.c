/*
 * PROJECT:     ReactOS Universal Serial Bus Bulk Storage Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     USB Attached SCSI transport with command queueing
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * Every command owns one tag, and the tag is also its stream ID on the status
 * and data pipes. Reads and writes run concurrently. Any other command runs
 * alone and in order, as with bulk-only transport: that keeps cache flushes
 * ordered and avoids the bridges that mishandle such commands in a full queue.
 *
 * All errors of the transport end in one recovery: take back every transfer,
 * reset the port, let the class driver retry. If that happens too often, the
 * device is switched back to bulk-only transport.
 */

#include "usbstor.h"
#include "uas.h"

#define NDEBUG
#include <debug.h>

#define USBSTOR_UAS_IRP_SEQUENCE(Irp) (*(PULONG)&(Irp)->Tail.Overlay.DriverContext[0])
#define USBSTOR_UAS_IRP_REQUEUES(Irp) (*(PULONG)&(Irp)->Tail.Overlay.DriverContext[1])
#define USBSTOR_UAS_IRP_LUN(Irp)      (*(PULONG)&(Irp)->Tail.Overlay.DriverContext[2])

static BOOLEAN USBSTOR_UasEnabled;

static IO_COMPLETION_ROUTINE USBSTOR_UasPhaseCompletion;
static IO_COMPLETION_ROUTINE USBSTOR_UasProbeCompletion;
static IO_WORKITEM_ROUTINE USBSTOR_UasRecoveryWorker;
static KDEFERRED_ROUTINE USBSTOR_UasTimerDpc;
static DRIVER_CANCEL USBSTOR_UasCancelQueued;

static
VOID
USBSTOR_UasPump(
    IN PUSBSTOR_UAS Uas);

//---------------------------------------------------------------------
//
// wire format
//

static
VOID
USBSTOR_UasBuildCommandIu(
    OUT PUCHAR Iu,
    IN USHORT Tag,
    IN UCHAR Lun,
    IN PUCHAR Cdb,
    IN UCHAR CdbLength)
{
    ASSERT(CdbLength <= 16);

    /* The zero fields select a simple task attribute and no additional CDB bytes */
    RtlZeroMemory(Iu, USBSTOR_UAS_COMMAND_IU_LENGTH);
    Iu[0] = USBSTOR_UAS_IU_COMMAND;
    Iu[2] = (UCHAR)(Tag >> 8);
    Iu[3] = (UCHAR)Tag;
    Iu[9] = Lun;
    RtlCopyMemory(&Iu[16], Cdb, CdbLength);
}

/* Returns FALSE if the IU does not carry the SCSI status of the command. */
static
BOOLEAN
USBSTOR_UasParseStatusIu(
    IN PUCHAR Iu,
    IN ULONG Length,
    IN USHORT Tag,
    OUT PUCHAR ScsiStatus,
    OUT PUSHORT SenseLength)
{
    ULONG Sense;

    *ScsiStatus = 0;
    *SenseLength = 0;

    if (Length < USBSTOR_UAS_SENSE_IU_MINIMUM ||
        Iu[0] != USBSTOR_UAS_IU_SENSE ||
        ((Iu[2] << 8) | Iu[3]) != Tag)
    {
        return FALSE;
    }

    *ScsiStatus = Iu[6];
    if (Length > USBSTOR_UAS_SENSE_IU_HEADER)
    {
        Sense = (Iu[14] << 8) | Iu[15];
        *SenseLength = (USHORT)min(Sense, Length - USBSTOR_UAS_SENSE_IU_HEADER);
    }
    return TRUE;
}

/* Finds the alternate setting of the interface that speaks UAS over streams. */
static
BOOLEAN
USBSTOR_UasFindSetting(
    IN PUSB_CONFIGURATION_DESCRIPTOR Configuration,
    IN UCHAR InterfaceNumber,
    OUT PUSBSTOR_UAS_SETTING Setting)
{
    PUCHAR At = (PUCHAR)Configuration;
    PUCHAR End = At + Configuration->wTotalLength;
    PUSB_INTERFACE_DESCRIPTOR Interface;
    ULONG Streams = 0, Exponent, Pipe;
    ULONG PipeStreams[USBSTOR_UAS_PIPES];
    BOOLEAN Inside = FALSE;
    UCHAR Endpoint = 0;
    ULONG Index;

    for (;;)
    {
        BOOLEAN Last = (End - At < 2 || At[0] < 2 || At[0] > End - At);

        if (Last || At[1] == USB_INTERFACE_DESCRIPTOR_TYPE)
        {
            /* The previous setting is complete */
            if (Inside &&
                Setting->Endpoint[USBSTOR_UAS_PIPE_COMMAND] != 0 &&
                !USB_ENDPOINT_DIRECTION_IN(Setting->Endpoint[USBSTOR_UAS_PIPE_COMMAND]) &&
                USB_ENDPOINT_DIRECTION_IN(Setting->Endpoint[USBSTOR_UAS_PIPE_STATUS]) &&
                USB_ENDPOINT_DIRECTION_IN(Setting->Endpoint[USBSTOR_UAS_PIPE_DATA_IN]) &&
                Setting->Endpoint[USBSTOR_UAS_PIPE_DATA_OUT] != 0 &&
                !USB_ENDPOINT_DIRECTION_IN(Setting->Endpoint[USBSTOR_UAS_PIPE_DATA_OUT]))
            {
                Setting->StreamCount = USBSTOR_UAS_MAX_STREAMS;
                for (Index = USBSTOR_UAS_PIPE_STATUS; Index < USBSTOR_UAS_PIPES; Index++)
                    Setting->StreamCount = min(Setting->StreamCount, PipeStreams[Index]);
                if (Setting->StreamCount >= 2)
                    return TRUE;
            }
            if (Last)
                return FALSE;

            Interface = (PUSB_INTERFACE_DESCRIPTOR)At;
            Inside = At[0] >= sizeof(USB_INTERFACE_DESCRIPTOR) &&
                     Interface->bInterfaceNumber == InterfaceNumber &&
                     Interface->bInterfaceClass == USB_DEVICE_CLASS_STORAGE &&
                     Interface->bInterfaceSubClass == USB_SUBCLASS_SCSI &&
                     Interface->bInterfaceProtocol == USB_PROTOCOL_UAS &&
                     Interface->bNumEndpoints == USBSTOR_UAS_PIPES;
            RtlZeroMemory(Setting, sizeof(*Setting));
            RtlZeroMemory(PipeStreams, sizeof(PipeStreams));
            Endpoint = 0;
            Streams = 0;
            if (Inside)
            {
                Setting->InterfaceNumber = Interface->bInterfaceNumber;
                Setting->AlternateSetting = Interface->bAlternateSetting;
            }
        }
        else if (At[1] == USB_ENDPOINT_DESCRIPTOR_TYPE && At[0] >= sizeof(USB_ENDPOINT_DESCRIPTOR))
        {
            /* The companion and the pipe usage descriptors of the endpoint follow */
            Endpoint = ((PUSB_ENDPOINT_DESCRIPTOR)At)->bEndpointAddress;
            Streams = 0;
            if ((((PUSB_ENDPOINT_DESCRIPTOR)At)->bmAttributes & USB_ENDPOINT_TYPE_MASK) != USB_ENDPOINT_TYPE_BULK)
                Endpoint = 0;
        }
        else if (At[1] == USBSTOR_UAS_COMPANION_DESCRIPTOR && At[0] >= 6)
        {
            Exponent = At[3] & USBSTOR_UAS_COMPANION_STREAMS;
            Streams = (Exponent == 0 || Exponent > 16) ? 0 : 1UL << Exponent;
        }
        else if (At[1] == USBSTOR_UAS_PIPE_USAGE_DESCRIPTOR && At[0] >= 4)
        {
            Pipe = At[2];
            if (Inside && Endpoint != 0 && Pipe >= 1 && Pipe <= USBSTOR_UAS_PIPES)
            {
                Setting->Endpoint[Pipe - 1] = Endpoint;
                PipeStreams[Pipe - 1] = Streams;
            }
        }
        At += At[0];
    }
}

/* Only reads and writes may run next to other commands. */
static
BOOLEAN
USBSTOR_UasIsBarrier(
    IN PSCSI_REQUEST_BLOCK Srb)
{
    if ((Srb->SrbFlags & SRB_FLAGS_QUEUE_ACTION_ENABLE) &&
        (Srb->QueueAction == SRB_ORDERED_QUEUE_TAG_REQUEST ||
         Srb->QueueAction == SRB_HEAD_OF_QUEUE_TAG_REQUEST))
    {
        return TRUE;
    }

    switch (Srb->Cdb[0])
    {
        case SCSIOP_READ6:
        case SCSIOP_WRITE6:
        case SCSIOP_READ:
        case SCSIOP_WRITE:
        case SCSIOP_READ12:
        case SCSIOP_WRITE12:
        case SCSIOP_READ16:
        case SCSIOP_WRITE16:
            return FALSE;

        default:
            return TRUE;
    }
}

//---------------------------------------------------------------------
//
// requests
//

static
VOID
USBSTOR_UasDereference(
    IN PUSBSTOR_UAS Uas)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    ASSERT(Uas->References != 0);
    if (--Uas->References == 0)
        KeSetEvent(&Uas->Idle, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Uas->Lock, OldIrql);
}

/* The last step of every request. The transport may be gone after it. */
static
VOID
USBSTOR_UasReleaseRequest(
    IN PUSBSTOR_UAS Uas,
    IN ULONG Sequence)
{
    PUSBSTOR_UAS_FLUSH_WAITER Waiter;
    PLIST_ENTRY Entry, Next;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    ASSERT(Uas->RequestCount != 0);
    Uas->RequestCount--;
    for (Entry = Uas->FlushWaiters.Flink; Entry != &Uas->FlushWaiters; Entry = Next)
    {
        Next = Entry->Flink;
        Waiter = CONTAINING_RECORD(Entry, USBSTOR_UAS_FLUSH_WAITER, ListEntry);
        /* The numbers may wrap around */
        if ((LONG)(Sequence - Waiter->Sequence) <= 0 && --Waiter->Remaining == 0)
        {
            /* The waiter is on the stack of its thread and is gone after this */
            RemoveEntryList(Entry);
            KeSetEvent(&Waiter->Event, IO_NO_INCREMENT, FALSE);
        }
    }
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    USBSTOR_UasDereference(Uas);
}

static
VOID
USBSTOR_UasCompleteRequest(
    IN PUSBSTOR_UAS Uas,
    IN PIRP Irp,
    IN ULONG Sequence,
    IN UCHAR SrbStatus,
    IN NTSTATUS Status)
{
    PSCSI_REQUEST_BLOCK Srb = IoGetCurrentIrpStackLocation(Irp)->Parameters.Scsi.Srb;

    Srb->SrbStatus = SrbStatus;
    if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_OVERFLOW)
        Srb->DataTransferLength = 0;
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Srb->DataTransferLength;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);

    USBSTOR_UasPump(Uas);
    USBSTOR_UasReleaseRequest(Uas, Sequence);
}

/*
 * Puts a request into the queue at the place that its number gives. The caller
 * holds the lock and completes the request if this returns FALSE.
 */
static
BOOLEAN
USBSTOR_UasEnqueue(
    IN PUSBSTOR_UAS Uas,
    IN PIRP Irp)
{
    ULONG Sequence = USBSTOR_UAS_IRP_SEQUENCE(Irp);
    PLIST_ENTRY Previous;
    PIRP Other;

    for (Previous = Uas->Queue.Blink; Previous != &Uas->Queue; Previous = Previous->Blink)
    {
        Other = CONTAINING_RECORD(Previous, IRP, Tail.Overlay.ListEntry);
        if ((LONG)(USBSTOR_UAS_IRP_SEQUENCE(Other) - Sequence) < 0)
            break;
    }
    InsertHeadList(Previous, &Irp->Tail.Overlay.ListEntry);

    (VOID)IoSetCancelRoutine(Irp, USBSTOR_UasCancelQueued);
    if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL) != NULL)
    {
        RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
        return FALSE;
    }

    /* If the cancel routine already runs, it waits for the lock */
    return TRUE;
}

/* Takes the oldest request out of the queue. The caller holds the lock. */
static
PIRP
USBSTOR_UasDequeue(
    IN PUSBSTOR_UAS Uas)
{
    PLIST_ENTRY Entry;
    PIRP Irp;

    while (!IsListEmpty(&Uas->Queue))
    {
        Entry = RemoveHeadList(&Uas->Queue);
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        if (IoSetCancelRoutine(Irp, NULL) != NULL)
            return Irp;

        /* The cancel routine waits for the lock and completes the request */
        InitializeListHead(Entry);
    }
    return NULL;
}

static
VOID
NTAPI
USBSTOR_UasCancelQueued(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PUSBSTOR_COMMON_DEVICE_EXTENSION Common = DeviceObject->DeviceExtension;
    PFDO_DEVICE_EXTENSION Fdo;
    PUSBSTOR_UAS Uas;
    ULONG Sequence;
    KIRQL OldIrql;

    IoReleaseCancelSpinLock(Irp->CancelIrql);

    if (Common->IsFDO)
        Fdo = (PFDO_DEVICE_EXTENSION)Common;
    else
        Fdo = ((PPDO_DEVICE_EXTENSION)Common)->LowerDeviceObject->DeviceExtension;
    Uas = Fdo->Uas;

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
    Sequence = USBSTOR_UAS_IRP_SEQUENCE(Irp);
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    USBSTOR_UasCompleteRequest(Uas, Irp, Sequence, SRB_STATUS_ABORTED, STATUS_CANCELLED);
}

/* Lets the timer run after at most the given time. The caller holds the lock. */
static
VOID
USBSTOR_UasArmTimer(
    IN PUSBSTOR_UAS Uas,
    IN LONGLONG Interval)
{
    ULONGLONG Due = KeQueryInterruptTime() + Interval;
    LARGE_INTEGER DueTime;

    if (Uas->TimerArmed && Uas->TimerDue <= Due)
        return;

    Uas->TimerArmed = TRUE;
    Uas->TimerDue = Due;
    DueTime.QuadPart = -Interval;
    KeSetTimer(&Uas->Timer, DueTime, &Uas->TimerDpc);
}

static
VOID
USBSTOR_UasStartRecovery(
    IN PUSBSTOR_UAS Uas)
{
    BOOLEAN Start;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    Start = !Uas->Recovering && !Uas->Bot;
    if (Start)
    {
        Uas->Recovering = TRUE;
        Uas->References++;
        KeClearEvent(&Uas->Idle);
    }
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    if (Start)
        IoQueueWorkItem(Uas->RecoveryWorkItem, USBSTOR_UasRecoveryWorker, CriticalWorkQueue, Uas);
}

//---------------------------------------------------------------------
//
// commands
//

/* Ends a command after the USB stack returned all of its transfers. */
static
VOID
USBSTOR_UasFinishTag(
    IN PUSBSTOR_UAS_TAG Tag)
{
    PUSBSTOR_UAS Uas = Tag->Uas;
    PSCSI_REQUEST_BLOCK Srb = Tag->Srb;
    PIRP Irp = Tag->Irp;
    ULONG Sequence = Tag->Sequence;
    ULONG Expected = Srb->DataTransferLength;
    ULONG Transferred = 0;
    BOOLEAN Requeue = FALSE;
    BOOLEAN DataDone, DataLost;
    UCHAR SrbStatus;
    NTSTATUS Status;
    KIRQL OldIrql;

    /* The partial MDL may hold a mapping that the USB stack made */
    if (Tag->Phase[UasPhaseData].Urb.TransferBufferMDL == Tag->PartialMdl)
        MmPrepareMdlForReuse(Tag->PartialMdl);

    DataDone = Expected == 0 || Tag->Phase[UasPhaseData].Succeeded || Tag->DataCancelled;
    DataLost = Expected != 0 && !Tag->Phase[UasPhaseData].Succeeded;
    if (Expected != 0)
        Transferred = min(Tag->Phase[UasPhaseData].Urb.TransferBufferLength, Expected);
    /* The length of a cancelled transfer may be the requested one */
    if (DataLost && Transferred == Expected)
        Transferred = 0;

    if (Tag->StatusSeen && DataDone)
    {
        Srb->ScsiStatus = Tag->ScsiStatus;
        if (Tag->ScsiStatus == SCSISTAT_GOOD)
        {
            Srb->DataTransferLength = Transferred;
            if (Transferred == Expected)
            {
                SrbStatus = SRB_STATUS_SUCCESS;
                Status = STATUS_SUCCESS;
            }
            else if (Tag->DataIn && !(DataLost && !Tag->Barrier))
            {
                SrbStatus = SRB_STATUS_DATA_OVERRUN;
                Status = STATUS_BUFFER_OVERFLOW;
            }
            else
            {
                /* A read or write that reports success without its data */
                DPRINT1("USBSTOR: command %02x moved %lu of %lu bytes\n", Srb->Cdb[0], Transferred, Expected);
                SrbStatus = SRB_STATUS_ERROR;
                Status = STATUS_IO_DEVICE_ERROR;
            }
        }
        else
        {
            SrbStatus = SRB_STATUS_ERROR;
            Status = STATUS_IO_DEVICE_ERROR;
            Requeue = Tag->ScsiStatus == SCSISTAT_QUEUE_FULL &&
                      Tag->Requeues < USBSTOR_UAS_MAX_REQUEUES;
            if (!Requeue)
            {
                if (Tag->SenseLength != 0 &&
                    Srb->SenseInfoBuffer != NULL &&
                    Srb->SenseInfoBufferLength != 0 &&
                    !(Srb->SrbFlags & SRB_FLAGS_DISABLE_AUTOSENSE))
                {
                    Srb->SenseInfoBufferLength = (UCHAR)min(Tag->SenseLength, Srb->SenseInfoBufferLength);
                    RtlCopyMemory(Srb->SenseInfoBuffer,
                                  Tag->StatusIu + USBSTOR_UAS_SENSE_IU_HEADER,
                                  Srb->SenseInfoBufferLength);
                    SrbStatus |= SRB_STATUS_AUTOSENSE_VALID;
                }
                else
                {
                    Srb->SenseInfoBufferLength = 0;
                }
            }
        }
    }
    else if (Tag->TimedOut)
    {
        SrbStatus = SRB_STATUS_TIMEOUT;
        Status = STATUS_IO_TIMEOUT;
    }
    else
    {
        /* The device never saw a command that was not sent, so nobody else has
         * to know about it. */
        Requeue = !Tag->CommandSent;
        SrbStatus = SRB_STATUS_BUS_RESET;
        Status = STATUS_IO_DEVICE_ERROR;
    }

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    ASSERT(Tag->References == 0);
    Uas->ActiveTags--;
    if (Tag->Barrier)
        Uas->BarrierActive = FALSE;
    if (Requeue)
    {
        USBSTOR_UAS_IRP_SEQUENCE(Irp) = Sequence;
        USBSTOR_UAS_IRP_REQUEUES(Irp) = Tag->Requeues;
        USBSTOR_UAS_IRP_LUN(Irp) = Tag->Lun;
        if (Tag->StatusSeen)
        {
            /* Stay below the number of commands that the device refused */
            Uas->TagLimit = max(Uas->ActiveTags, 1);
            USBSTOR_UAS_IRP_REQUEUES(Irp)++;
        }
        if (Tag->StatusSeen || Tag->NoResources)
        {
            Uas->Backoff = TRUE;
            USBSTOR_UasArmTimer(Uas, USBSTOR_UAS_BACKOFF);
        }
        if (!USBSTOR_UasEnqueue(Uas, Irp))
        {
            Requeue = FALSE;
            SrbStatus = SRB_STATUS_ABORTED;
            Status = STATUS_CANCELLED;
        }
    }
    Tag->Irp = NULL;
    if (Uas->ActiveTags == 0)
        KeSetEvent(&Uas->Drained, IO_NO_INCREMENT, FALSE);

    /* The request, and with it the transport, may be gone once the lock is
     * free. Keep the transport until the queue was looked at. */
    if (Requeue)
        Uas->References++;
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    if (Requeue)
    {
        USBSTOR_UasPump(Uas);
        USBSTOR_UasDereference(Uas);
    }
    else
    {
        USBSTOR_UasCompleteRequest(Uas, Irp, Sequence, SrbStatus, Status);
    }
}

static
VOID
USBSTOR_UasDereferenceTag(
    IN PUSBSTOR_UAS_TAG Tag)
{
    BOOLEAN Last;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Tag->Uas->Lock, &OldIrql);
    ASSERT(Tag->References != 0);
    /* Without references nothing can touch the tag, but it stays in use until
     * USBSTOR_UasFinishTag clears its IRP. */
    Last = (--Tag->References == 0);
    KeReleaseSpinLock(&Tag->Uas->Lock, OldIrql);

    if (Last)
        USBSTOR_UasFinishTag(Tag);
}

/* Takes the transfers of a command back. The caller holds a reference to it. */
static
VOID
USBSTOR_UasCancelTag(
    IN PUSBSTOR_UAS_TAG Tag)
{
    ULONG Index;

    /* The IRPs belong to the tag, so cancelling one that came back is harmless */
    for (Index = 0; Index < UasPhaseCount; Index++)
    {
        if (Tag->Phase[Index].Pending)
            IoCancelIrp(Tag->Phase[Index].Irp);
    }
}

static
NTSTATUS
NTAPI
USBSTOR_UasPhaseCompletion(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context)
{
    PUSBSTOR_UAS_PHASE Phase = Context;
    PUSBSTOR_UAS_TAG Tag = Phase->Tag;
    PUSBSTOR_UAS Uas = Tag->Uas;
    BOOLEAN CancelData = FALSE;
    BOOLEAN CancelAll = FALSE;
    BOOLEAN Recover = FALSE;
    BOOLEAN Error;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(DeviceObject);

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    Phase->Pending = FALSE;
    Phase->Succeeded = NT_SUCCESS(Irp->IoStatus.Status);
    Error = !Phase->Succeeded;

    if (Phase->Succeeded && Phase->Kind == UasPhaseStatus)
    {
        if (USBSTOR_UasParseStatusIu(Tag->StatusIu,
                                     Phase->Urb.TransferBufferLength,
                                     Tag->Id,
                                     &Tag->ScsiStatus,
                                     &Tag->SenseLength))
        {
            Tag->StatusSeen = TRUE;
            if (Tag->Phase[UasPhaseData].Pending)
            {
                if (Tag->ScsiStatus != SCSISTAT_GOOD)
                {
                    /* The device does not use the data pipe any more */
                    Tag->DataCancelled = TRUE;
                    CancelData = TRUE;
                }
                else
                {
                    /* The data was sent before the status. Its completion is
                     * on the way, unless the device had nothing to send. */
                    Tag->DataDeadline = KeQueryInterruptTime() + USBSTOR_UAS_DATA_GRACE;
                    USBSTOR_UasArmTimer(Uas, USBSTOR_UAS_DATA_GRACE);
                }
            }
        }
        else
        {
            DPRINT1("USBSTOR: UAS tag %u got an unexpected status IU %02x of %lu bytes\n",
                    Tag->Id, Tag->StatusIu[0], Phase->Urb.TransferBufferLength);
            Error = TRUE;
        }
    }
    else if (Error && Phase->Kind == UasPhaseCommand &&
             Irp->IoStatus.Status == STATUS_INSUFFICIENT_RESOURCES)
    {
        /* The USB stack gave up before the controller saw the command */
        Tag->CommandSent = FALSE;
    }

    if (Error &&
        !Tag->Failed &&
        !(Phase->Kind == UasPhaseData && Tag->DataCancelled))
    {
        Tag->Failed = TRUE;
        if (!Tag->CommandSent && Irp->IoStatus.Status == STATUS_INSUFFICIENT_RESOURCES)
        {
            Tag->NoResources = TRUE;
            CancelAll = TRUE;
        }
        else
        {
            DPRINT1("USBSTOR: UAS tag %u command %02x phase %d failed with %lx\n",
                    Tag->Id, Tag->Srb->Cdb[0], Phase->Kind, Irp->IoStatus.Status);
            Recover = TRUE;
        }
    }
    /* The timer repeats a cancellation that found no cancel routine */
    if (CancelData || CancelAll)
        USBSTOR_UasArmTimer(Uas, USBSTOR_UAS_DATA_GRACE);
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    if (CancelData)
        IoCancelIrp(Tag->Phase[UasPhaseData].Irp);
    if (CancelAll)
        USBSTOR_UasCancelTag(Tag);
    if (Recover)
        USBSTOR_UasStartRecovery(Uas);
    USBSTOR_UasDereferenceTag(Tag);

    return STATUS_MORE_PROCESSING_REQUIRED;
}

/* Submits one transfer, unless the command has already failed. */
static
VOID
USBSTOR_UasStartPhase(
    IN PUSBSTOR_UAS_TAG Tag,
    IN USBSTOR_UAS_PHASE_KIND Kind,
    IN USBD_PIPE_HANDLE PipeHandle,
    IN ULONG TransferFlags,
    IN PMDL Mdl,
    IN ULONG Length)
{
    PUSBSTOR_UAS_PHASE Phase = &Tag->Phase[Kind];
    PUSBSTOR_UAS Uas = Tag->Uas;
    PIO_STACK_LOCATION NextStack;
    BOOLEAN Start;
    KIRQL OldIrql;

    Phase->Urb.Hdr.Length = sizeof(Phase->Urb);
    Phase->Urb.Hdr.Function = URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER;
    Phase->Urb.PipeHandle = PipeHandle;
    Phase->Urb.TransferFlags = TransferFlags;
    Phase->Urb.TransferBufferLength = Length;
    Phase->Urb.TransferBufferMDL = Mdl;

    IoReuseIrp(Phase->Irp, STATUS_NOT_SUPPORTED);
    NextStack = IoGetNextIrpStackLocation(Phase->Irp);
    NextStack->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    NextStack->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_USB_SUBMIT_URB;
    NextStack->Parameters.Others.Argument1 = &Phase->Urb;
    IoSetCompletionRoutine(Phase->Irp, USBSTOR_UasPhaseCompletion, Phase, TRUE, TRUE, TRUE);

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    Start = !Tag->Failed;
    if (Start)
    {
        Tag->References++;
        Phase->Pending = TRUE;
        if (Kind == UasPhaseCommand)
            Tag->CommandSent = TRUE;
    }
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    /* The completion routine handles every result */
    if (Start)
        IoCallDriver(Uas->Fdo->LowerDeviceObject, Phase->Irp);
}

static
VOID
USBSTOR_UasStartTag(
    IN PUSBSTOR_UAS_TAG Tag)
{
    PUSBSTOR_UAS Uas = Tag->Uas;
    PSCSI_REQUEST_BLOCK Srb = Tag->Srb;
    ULONG Stream = Tag->Id - 1;
    PMDL Mdl;

    USBSTOR_UasBuildCommandIu(Tag->CommandIu, Tag->Id, Tag->Lun, Srb->Cdb, Srb->CdbLength);
    RtlZeroMemory(Tag->StatusIu, USBSTOR_UAS_SENSE_IU_HEADER);

    /* The device may answer at once, so the command goes last */
    USBSTOR_UasStartPhase(Tag,
                          UasPhaseStatus,
                          Uas->Streams[USBSTOR_UAS_PIPE_STATUS][Stream].PipeHandle,
                          USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK,
                          Tag->StatusMdl,
                          USBSTOR_UAS_STATUS_LENGTH);

    if (Srb->DataTransferLength != 0)
    {
        Mdl = Tag->Irp->MdlAddress;
        if (MmGetMdlVirtualAddress(Mdl) != Srb->DataBuffer)
        {
            IoBuildPartialMdl(Mdl, Tag->PartialMdl, Srb->DataBuffer, Srb->DataTransferLength);
            Mdl = Tag->PartialMdl;
        }
        USBSTOR_UasStartPhase(Tag,
                              UasPhaseData,
                              Uas->Streams[Tag->DataIn ? USBSTOR_UAS_PIPE_DATA_IN :
                                                         USBSTOR_UAS_PIPE_DATA_OUT][Stream].PipeHandle,
                              Tag->DataIn ? (USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK) :
                                            USBD_TRANSFER_DIRECTION_OUT,
                              Mdl,
                              Srb->DataTransferLength);
    }

    USBSTOR_UasStartPhase(Tag,
                          UasPhaseCommand,
                          Uas->CommandPipe,
                          USBD_TRANSFER_DIRECTION_OUT,
                          Tag->CommandMdl,
                          USBSTOR_UAS_COMMAND_IU_LENGTH);

    USBSTOR_UasDereferenceTag(Tag);
}

/* Gives the oldest request a tag. The caller holds the lock. */
static
PUSBSTOR_UAS_TAG
USBSTOR_UasAssignTag(
    IN PUSBSTOR_UAS Uas)
{
    PUSBSTOR_UAS_TAG Tag;
    PSCSI_REQUEST_BLOCK Srb;
    BOOLEAN Barrier;
    ULONG Index;
    PIRP Irp;

    if (IsListEmpty(&Uas->Queue) || Uas->BarrierActive || Uas->ActiveTags >= Uas->TagLimit)
        return NULL;

    Irp = CONTAINING_RECORD(Uas->Queue.Flink, IRP, Tail.Overlay.ListEntry);
    Barrier = USBSTOR_UasIsBarrier(IoGetCurrentIrpStackLocation(Irp)->Parameters.Scsi.Srb);
    if (Barrier && Uas->ActiveTags != 0)
        return NULL;

    /* Cancelled requests may leave the queue here, so look at the result again */
    Irp = USBSTOR_UasDequeue(Uas);
    if (Irp == NULL)
        return NULL;
    Srb = IoGetCurrentIrpStackLocation(Irp)->Parameters.Scsi.Srb;
    Barrier = USBSTOR_UasIsBarrier(Srb);
    if (Barrier && Uas->ActiveTags != 0)
    {
        /* If it is cancelled now, the tag that runs last looks at it again */
        InsertHeadList(&Uas->Queue, &Irp->Tail.Overlay.ListEntry);
        (VOID)IoSetCancelRoutine(Irp, USBSTOR_UasCancelQueued);
        return NULL;
    }

    for (Index = 0; Uas->Tag[Index].Irp != NULL; Index++)
        ASSERT(Index + 1 < Uas->TagCount);
    Tag = &Uas->Tag[Index];
    ASSERT(Tag->References == 0);

    Tag->References = 1;
    Tag->Irp = Irp;
    Tag->Srb = Srb;
    Tag->Sequence = USBSTOR_UAS_IRP_SEQUENCE(Irp);
    Tag->Requeues = USBSTOR_UAS_IRP_REQUEUES(Irp);
    Tag->Lun = (UCHAR)USBSTOR_UAS_IRP_LUN(Irp);
    Tag->DataIn = (Srb->SrbFlags & SRB_FLAGS_UNSPECIFIED_DIRECTION) == SRB_FLAGS_DATA_IN;
    Tag->Barrier = Barrier;
    Tag->CommandSent = FALSE;
    Tag->StatusSeen = FALSE;
    Tag->DataCancelled = FALSE;
    Tag->Failed = FALSE;
    Tag->NoResources = FALSE;
    Tag->TimedOut = FALSE;
    Tag->ScsiStatus = 0;
    Tag->SenseLength = 0;
    Tag->DataDeadline = 0;
    Tag->Deadline = 0;
    for (Index = 0; Index < UasPhaseCount; Index++)
    {
        Tag->Phase[Index].Pending = FALSE;
        Tag->Phase[Index].Succeeded = FALSE;
        RtlZeroMemory(&Tag->Phase[Index].Urb, sizeof(Tag->Phase[Index].Urb));
    }

    if (Srb->TimeOutValue != 0)
        Tag->Deadline = KeQueryInterruptTime() + Srb->TimeOutValue * USBSTOR_UAS_TICK;

    Uas->BarrierActive = Barrier;
    Uas->ActiveTags++;
    KeClearEvent(&Uas->Drained);
    USBSTOR_UasArmTimer(Uas, USBSTOR_UAS_TICK);
    return Tag;
}

/*
 * Starts as many requests as possible. Only one thread does so at a time: a
 * transfer that completes at once must not start the next one recursively.
 */
static
VOID
USBSTOR_UasPump(
    IN PUSBSTOR_UAS Uas)
{
    PUSBSTOR_UAS_TAG Tag;
    BOOLEAN Recover;
    PIRP Irp;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    if (Uas->Pumping)
    {
        /* The other thread takes the lock again and sees what changed */
        KeReleaseSpinLock(&Uas->Lock, OldIrql);
        return;
    }
    Uas->Pumping = TRUE;
    Uas->References++;

    for (;;)
    {
        Tag = NULL;
        Irp = NULL;
        Recover = FALSE;
        if (!Uas->Recovering && !Uas->Bot)
        {
            if (Uas->Gone)
                Irp = USBSTOR_UasDequeue(Uas);
            else if (Uas->ResetRequired)
                Recover = !IsListEmpty(&Uas->Queue);
            else if (!Uas->Backoff)
                Tag = USBSTOR_UasAssignTag(Uas);
        }
        if (Tag == NULL && Irp == NULL)
            break;
        KeReleaseSpinLock(&Uas->Lock, OldIrql);

        if (Tag != NULL)
        {
            USBSTOR_UasStartTag(Tag);
        }
        else
        {
            USBSTOR_UasCompleteRequest(Uas,
                                       Irp,
                                       USBSTOR_UAS_IRP_SEQUENCE(Irp),
                                       SRB_STATUS_NO_DEVICE,
                                       STATUS_DEVICE_DOES_NOT_EXIST);
        }
        KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    }
    Uas->Pumping = FALSE;
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    if (Recover)
        USBSTOR_UasStartRecovery(Uas);
    USBSTOR_UasDereference(Uas);
}

static
VOID
NTAPI
USBSTOR_UasTimerDpc(
    IN PKDPC Dpc,
    IN PVOID DeferredContext,
    IN PVOID SystemArgument1,
    IN PVOID SystemArgument2)
{
    PUSBSTOR_UAS Uas = DeferredContext;
    ULONGLONG Now = KeQueryInterruptTime();
    PUSBSTOR_UAS_TAG Tag;
    BOOLEAN CancelData;
    BOOLEAN CancelAll;
    BOOLEAN Recover = FALSE;
    ULONG Index;
    KIRQL OldIrql;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    Uas->TimerArmed = FALSE;
    Uas->Backoff = FALSE;
    Uas->References++;
    KeClearEvent(&Uas->Idle);
    for (Index = 0; Index < Uas->TagCount; Index++)
    {
        Tag = &Uas->Tag[Index];
        if (Tag->References == 0)
            continue;

        if (Tag->Deadline != 0 && Now >= Tag->Deadline && !Tag->Failed)
        {
            DPRINT1("USBSTOR: UAS tag %u command %02x timed out after %lu seconds\n",
                    Tag->Id, Tag->Srb->Cdb[0], Tag->Srb->TimeOutValue);
            Tag->TimedOut = TRUE;
            Tag->Failed = TRUE;
            Recover = TRUE;
        }

        if (!Tag->Failed && Tag->DataDeadline != 0 && Now >= Tag->DataDeadline)
            Tag->DataCancelled = TRUE;
        CancelAll = Tag->NoResources;
        CancelData = Tag->DataCancelled && Tag->Phase[UasPhaseData].Pending;
        if (CancelAll || CancelData || Tag->DataDeadline != 0)
            USBSTOR_UasArmTimer(Uas, USBSTOR_UAS_DATA_GRACE);
        if (CancelAll || CancelData)
        {
            Tag->References++;
            KeReleaseSpinLock(&Uas->Lock, OldIrql);
            if (CancelAll)
                USBSTOR_UasCancelTag(Tag);
            else
                IoCancelIrp(Tag->Phase[UasPhaseData].Irp);
            USBSTOR_UasDereferenceTag(Tag);
            KeAcquireSpinLock(&Uas->Lock, &OldIrql);
        }
    }
    if (Uas->ActiveTags != 0)
        USBSTOR_UasArmTimer(Uas, USBSTOR_UAS_TICK);
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    if (Recover)
        USBSTOR_UasStartRecovery(Uas);
    USBSTOR_UasPump(Uas);
    USBSTOR_UasDereference(Uas);
}

//---------------------------------------------------------------------
//
// setup, recovery and fallback
//

/* Selects an alternate setting and returns a copy of the interface information. */
static
NTSTATUS
USBSTOR_UasSelectSetting(
    IN PFDO_DEVICE_EXTENSION Fdo,
    IN UCHAR InterfaceNumber,
    IN UCHAR AlternateSetting,
    IN ULONG PipeCount,
    OUT PUSBD_INTERFACE_INFORMATION *Information)
{
    ULONG InterfaceLength = FIELD_OFFSET(USBD_INTERFACE_INFORMATION, Pipes) +
                            PipeCount * sizeof(USBD_PIPE_INFORMATION);
    ULONG Length = FIELD_OFFSET(struct _URB_SELECT_INTERFACE, Interface) + InterfaceLength;
    PUSBD_INTERFACE_INFORMATION Copy;
    NTSTATUS Status;
    ULONG Index;
    PURB Urb;

    *Information = NULL;
    Copy = AllocateItem(NonPagedPool, InterfaceLength);
    if (!Copy)
        return STATUS_INSUFFICIENT_RESOURCES;
    /* The USB stack takes a longer header than the pipes need */
    Urb = AllocateItem(NonPagedPool, max(Length + sizeof(USBD_PIPE_INFORMATION), sizeof(URB)));
    if (!Urb)
    {
        FreeItem(Copy);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Urb->UrbSelectInterface.Hdr.Length = (USHORT)Length;
    Urb->UrbSelectInterface.Hdr.Function = URB_FUNCTION_SELECT_INTERFACE;
    Urb->UrbSelectInterface.ConfigurationHandle = Fdo->ConfigurationHandle;
    Urb->UrbSelectInterface.Interface.Length = (USHORT)InterfaceLength;
    Urb->UrbSelectInterface.Interface.InterfaceNumber = InterfaceNumber;
    Urb->UrbSelectInterface.Interface.AlternateSetting = AlternateSetting;
    Urb->UrbSelectInterface.Interface.NumberOfPipes = PipeCount;
    for (Index = 0; Index < PipeCount; Index++)
        Urb->UrbSelectInterface.Interface.Pipes[Index].MaximumTransferSize = Fdo->MaxTransferLength;

    Status = USBSTOR_SyncUrbRequest(Fdo->LowerDeviceObject, Urb);
    if (NT_SUCCESS(Status) && Urb->UrbSelectInterface.Interface.NumberOfPipes != PipeCount)
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    if (NT_SUCCESS(Status))
    {
        RtlCopyMemory(Copy, &Urb->UrbSelectInterface.Interface, InterfaceLength);
        *Information = Copy;
    }
    else
    {
        FreeItem(Copy);
    }
    FreeItem(Urb);
    return Status;
}

/* Returns to the setting that USBSTOR_SelectConfigurationAndInterface chose. */
static
NTSTATUS
USBSTOR_UasRestoreBot(
    IN PFDO_DEVICE_EXTENSION Fdo)
{
    PUSBD_INTERFACE_INFORMATION Information;
    NTSTATUS Status;

    Status = USBSTOR_UasSelectSetting(Fdo,
                                      Fdo->InterfaceInformation->InterfaceNumber,
                                      Fdo->InterfaceInformation->AlternateSetting,
                                      Fdo->InterfaceInformation->NumberOfPipes,
                                      &Information);
    if (!NT_SUCCESS(Status))
        return Status;

    FreeItem(Fdo->InterfaceInformation);
    Fdo->InterfaceInformation = Information;
    return USBSTOR_GetPipeHandles(Fdo);
}

/*
 * Hands the device back to bulk-only transport for good. No command is active
 * and the caller is the only recovery.
 */
static
NTSTATUS
USBSTOR_UasSwitchToBot(
    IN PUSBSTOR_UAS Uas)
{
    PDEVICE_OBJECT FdoDevice = Uas->Fdo->FunctionalDeviceObject;
    PSCSI_REQUEST_BLOCK Srb;
    LIST_ENTRY Moved;
    PLIST_ENTRY Entry;
    ULONG Sequence;
    NTSTATUS Status;
    KIRQL OldIrql;
    PIRP Irp;

    Status = USBSTOR_UasRestoreBot(Uas->Fdo);
    if (!NT_SUCCESS(Status))
        return Status;

    DPRINT1("USBSTOR: UAS failed too often, using bulk-only transport\n");
    InitializeListHead(&Moved);
    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    Uas->Bot = TRUE;
    while ((Irp = USBSTOR_UasDequeue(Uas)) != NULL)
        InsertTailList(&Moved, &Irp->Tail.Overlay.ListEntry);
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    while (!IsListEmpty(&Moved))
    {
        Entry = RemoveHeadList(&Moved);
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        Sequence = USBSTOR_UAS_IRP_SEQUENCE(Irp);
        Srb = IoGetCurrentIrpStackLocation(Irp)->Parameters.Scsi.Srb;
        if (!USBSTOR_QueueAddIrp(FdoDevice, Irp))
            IoStartPacket(FdoDevice, Irp, &Srb->QueueSortKey, NULL);
        USBSTOR_UasReleaseRequest(Uas, Sequence);
    }
    return STATUS_SUCCESS;
}

/* Takes back every transfer and waits until no command is active. */
static
VOID
USBSTOR_UasDrain(
    IN PUSBSTOR_UAS Uas)
{
    PUSBSTOR_UAS_TAG Tag;
    LARGE_INTEGER Interval;
    BOOLEAN Active;
    ULONG Index;
    KIRQL OldIrql;

    Interval.QuadPart = -50 * USBSTOR_UAS_MILLISECOND;
    for (;;)
    {
        KeAcquireSpinLock(&Uas->Lock, &OldIrql);
        for (Index = 0; Index < Uas->TagCount; Index++)
        {
            Tag = &Uas->Tag[Index];
            if (Tag->References == 0)
                continue;
            Tag->Failed = TRUE;
            Tag->References++;
            KeReleaseSpinLock(&Uas->Lock, OldIrql);
            USBSTOR_UasCancelTag(Tag);
            USBSTOR_UasDereferenceTag(Tag);
            KeAcquireSpinLock(&Uas->Lock, &OldIrql);
        }
        Active = Uas->ActiveTags != 0;
        KeReleaseSpinLock(&Uas->Lock, OldIrql);
        if (!Active)
            return;

        /* A transfer without a cancel routine at the moment needs another try */
        KeWaitForSingleObject(&Uas->Drained, Executive, KernelMode, FALSE, &Interval);
    }
}

static
VOID
NTAPI
USBSTOR_UasRecoveryWorker(
    IN PDEVICE_OBJECT DeviceObject,
    IN PVOID Context)
{
    PUSBSTOR_UAS Uas = Context;
    ULONGLONG Now;
    BOOLEAN GiveUp;
    NTSTATUS Status = STATUS_DEVICE_NOT_CONNECTED;
    KIRQL OldIrql;
    PIRP Irp;

    UNREFERENCED_PARAMETER(DeviceObject);
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);

    USBSTOR_UasDrain(Uas);

    if (!Uas->Gone)
    {
        /* The hub restores the configuration, the setting and the streams, and
         * keeps the pipe handles. */
        Status = USBSTOR_SyncInternalRequest(Uas->Fdo->LowerDeviceObject, IOCTL_INTERNAL_USB_RESET_PORT, NULL);
        DPRINT1("USBSTOR: UAS recovery reset the port, status %lx\n", Status);
    }

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    Now = KeQueryInterruptTime();
    if (Now - Uas->LastStrike > USBSTOR_UAS_STRIKE_WINDOW)
        Uas->Strikes = 0;
    Uas->LastStrike = Now;
    Uas->Strikes++;
    GiveUp = NT_SUCCESS(Status) && !Uas->Gone && !Uas->Probing && Uas->Strikes >= USBSTOR_UAS_MAX_STRIKES;
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    if (GiveUp)
        Status = USBSTOR_UasSwitchToBot(Uas);

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    if (Status == STATUS_DEVICE_NOT_CONNECTED)
        Uas->Gone = TRUE;
    Uas->ResetRequired = !NT_SUCCESS(Status);
    if (!NT_SUCCESS(Status) && !Uas->Gone)
    {
        /* Fail what is waiting, so that a dead device cannot hold it forever.
         * The next request repeats the recovery. */
        while ((Irp = USBSTOR_UasDequeue(Uas)) != NULL)
        {
            KeReleaseSpinLock(&Uas->Lock, OldIrql);
            USBSTOR_UasCompleteRequest(Uas,
                                       Irp,
                                       USBSTOR_UAS_IRP_SEQUENCE(Irp),
                                       SRB_STATUS_BUS_RESET,
                                       STATUS_IO_DEVICE_ERROR);
            KeAcquireSpinLock(&Uas->Lock, &OldIrql);
        }
    }
    Uas->Recovering = FALSE;
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    USBSTOR_UasPump(Uas);
    USBSTOR_UasDereference(Uas);
}

static
VOID
USBSTOR_UasFree(
    IN PUSBSTOR_UAS Uas)
{
    PUSBSTOR_UAS_TAG Tag;
    ULONG Index, Phase;

    for (Index = 0; Index < USBSTOR_UAS_MAX_STREAMS; Index++)
    {
        Tag = &Uas->Tag[Index];
        for (Phase = 0; Phase < UasPhaseCount; Phase++)
        {
            if (Tag->Phase[Phase].Irp)
                IoFreeIrp(Tag->Phase[Phase].Irp);
        }
        if (Tag->CommandMdl)
            IoFreeMdl(Tag->CommandMdl);
        if (Tag->StatusMdl)
            IoFreeMdl(Tag->StatusMdl);
        if (Tag->PartialMdl)
            IoFreeMdl(Tag->PartialMdl);
    }
    if (Uas->Buffers)
        MmFreeContiguousMemory(Uas->Buffers);
    if (Uas->RecoveryWorkItem)
        IoFreeWorkItem(Uas->RecoveryWorkItem);
    FreeItem(Uas);
}

static
PUSBSTOR_UAS
USBSTOR_UasAllocate(
    IN PFDO_DEVICE_EXTENSION Fdo,
    IN ULONG TagCount)
{
    PHYSICAL_ADDRESS Highest;
    PUSBSTOR_UAS_TAG Tag;
    PUSBSTOR_UAS Uas;
    ULONG Index, Phase;

    ASSERT(TagCount >= 1 && TagCount <= USBSTOR_UAS_MAX_STREAMS);

    Uas = AllocateItem(NonPagedPool, sizeof(*Uas));
    if (!Uas)
        return NULL;

    Uas->Fdo = Fdo;
    Uas->TagCount = TagCount;
    Uas->TagLimit = TagCount;
    KeInitializeSpinLock(&Uas->Lock);
    InitializeListHead(&Uas->Queue);
    InitializeListHead(&Uas->FlushWaiters);
    KeInitializeEvent(&Uas->Idle, NotificationEvent, TRUE);
    KeInitializeEvent(&Uas->Drained, NotificationEvent, TRUE);
    KeInitializeTimer(&Uas->Timer);
    KeInitializeDpc(&Uas->TimerDpc, USBSTOR_UasTimerDpc, Uas);

    /* The PS4 controller only reaches the low 2 GiB. Buffers from there do not
     * take the bounce buffers that the data needs. */
    Highest.QuadPart = 0x7FFFFFFF;
    Uas->Buffers = MmAllocateContiguousMemory(TagCount * USBSTOR_UAS_BUFFER_SIZE, Highest);
    Uas->RecoveryWorkItem = IoAllocateWorkItem(Fdo->FunctionalDeviceObject);
    if (!Uas->Buffers || !Uas->RecoveryWorkItem)
        goto Failure;

    for (Index = 0; Index < TagCount; Index++)
    {
        Tag = &Uas->Tag[Index];
        Tag->Uas = Uas;
        Tag->Id = (USHORT)(Index + 1);
        Tag->CommandIu = Uas->Buffers + Index * USBSTOR_UAS_BUFFER_SIZE;
        Tag->StatusIu = Tag->CommandIu + USBSTOR_UAS_STATUS_OFFSET;
        Tag->CommandMdl = IoAllocateMdl(Tag->CommandIu, USBSTOR_UAS_COMMAND_IU_LENGTH, FALSE, FALSE, NULL);
        Tag->StatusMdl = IoAllocateMdl(Tag->StatusIu, USBSTOR_UAS_STATUS_LENGTH, FALSE, FALSE, NULL);
        /* The address only makes room for a buffer that starts inside a page */
        Tag->PartialMdl = IoAllocateMdl((PVOID)(ULONG_PTR)(PAGE_SIZE - 1), Fdo->MaxTransferLength, FALSE, FALSE, NULL);
        if (!Tag->CommandMdl || !Tag->StatusMdl || !Tag->PartialMdl)
            goto Failure;
        MmBuildMdlForNonPagedPool(Tag->CommandMdl);
        MmBuildMdlForNonPagedPool(Tag->StatusMdl);

        for (Phase = 0; Phase < UasPhaseCount; Phase++)
        {
            Tag->Phase[Phase].Tag = Tag;
            Tag->Phase[Phase].Kind = Phase;
            Tag->Phase[Phase].Irp = IoAllocateIrp(Fdo->LowerDeviceObject->StackSize, FALSE);
            if (!Tag->Phase[Phase].Irp)
                goto Failure;
        }
    }
    return Uas;

Failure:
    USBSTOR_UasFree(Uas);
    return NULL;
}

static
NTSTATUS
USBSTOR_UasOpenStreams(
    IN PUSBSTOR_UAS Uas,
    IN PUSBD_INTERFACE_INFORMATION Information,
    IN PUSBSTOR_UAS_SETTING Setting)
{
    USBD_PIPE_HANDLE Pipe[USBSTOR_UAS_PIPES] = { NULL };
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index, Role, Stream;
    PURB Urb;

    for (Index = 0; Index < Information->NumberOfPipes; Index++)
    {
        for (Role = 0; Role < USBSTOR_UAS_PIPES; Role++)
        {
            if (Information->Pipes[Index].EndpointAddress == Setting->Endpoint[Role] &&
                Information->Pipes[Index].PipeType == UsbdPipeTypeBulk)
            {
                Pipe[Role] = Information->Pipes[Index].PipeHandle;
            }
        }
    }
    for (Role = 0; Role < USBSTOR_UAS_PIPES; Role++)
    {
        if (!Pipe[Role])
            return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    Uas->CommandPipe = Pipe[USBSTOR_UAS_PIPE_COMMAND];

    Urb = AllocateItem(NonPagedPool, sizeof(URB));
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (Role = USBSTOR_UAS_PIPE_STATUS; Role < USBSTOR_UAS_PIPES && NT_SUCCESS(Status); Role++)
    {
        RtlZeroMemory(Urb, sizeof(URB));
        Urb->UrbOpenStaticStreams.Hdr.Length = sizeof(struct _URB_OPEN_STATIC_STREAMS);
        Urb->UrbOpenStaticStreams.Hdr.Function = URB_FUNCTION_OPEN_STATIC_STREAMS;
        Urb->UrbOpenStaticStreams.PipeHandle = Pipe[Role];
        Urb->UrbOpenStaticStreams.NumberOfStreams = Setting->StreamCount;
        Urb->UrbOpenStaticStreams.StreamInfoVersion = URB_OPEN_STATIC_STREAMS_VERSION_100;
        Urb->UrbOpenStaticStreams.StreamInfoSize = sizeof(USBD_STREAM_INFORMATION);
        Urb->UrbOpenStaticStreams.Streams = Uas->Streams[Role];
        Status = USBSTOR_SyncUrbRequest(Uas->Fdo->LowerDeviceObject, Urb);
        for (Stream = 0; Stream < Uas->TagCount && NT_SUCCESS(Status); Stream++)
        {
            if (Uas->Streams[Role][Stream].StreamID != Stream + 1 ||
                !Uas->Streams[Role][Stream].PipeHandle)
            {
                Status = STATUS_DEVICE_CONFIGURATION_ERROR;
            }
        }
    }
    FreeItem(Urb);
    return Status;
}

static
NTSTATUS
NTAPI
USBSTOR_UasProbeCompletion(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent(Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

/*
 * Runs one command through the queue. Any status that the device returns shows
 * that the transport works.
 */
static
NTSTATUS
USBSTOR_UasProbeCommand(
    IN PUSBSTOR_UAS Uas,
    IN UCHAR Opcode,
    IN UCHAR DataLength)
{
    typedef struct
    {
        SCSI_REQUEST_BLOCK Srb;
        UCHAR Data[INQUIRYDATABUFFERSIZE];
    } PROBE;
    PIO_STACK_LOCATION IoStack;
    NTSTATUS Status = STATUS_INSUFFICIENT_RESOURCES;
    KEVENT Event;
    PROBE *Probe;
    PMDL Mdl = NULL;
    PIRP Irp = NULL;

    ASSERT(DataLength <= INQUIRYDATABUFFERSIZE);

    Probe = AllocateItem(NonPagedPool, sizeof(*Probe));
    if (!Probe)
        return Status;

    /* One location carries the SRB, the other one the completion routine */
    Irp = IoAllocateIrp(2, FALSE);
    if (!Irp)
        goto Cleanup;
    if (DataLength != 0)
    {
        Mdl = IoAllocateMdl(Probe->Data, DataLength, FALSE, FALSE, NULL);
        if (!Mdl)
            goto Cleanup;
        MmBuildMdlForNonPagedPool(Mdl);
        Probe->Srb.DataBuffer = Probe->Data;
        Probe->Srb.DataTransferLength = DataLength;
        Probe->Srb.SrbFlags = SRB_FLAGS_DATA_IN;
    }
    Probe->Srb.Length = sizeof(Probe->Srb);
    Probe->Srb.Function = SRB_FUNCTION_EXECUTE_SCSI;
    Probe->Srb.TimeOutValue = USBSTOR_UAS_PROBE_TIMEOUT;
    Probe->Srb.CdbLength = 6;
    Probe->Srb.Cdb[0] = Opcode;
    Probe->Srb.Cdb[4] = DataLength;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoSetNextIrpStackLocation(Irp);
    IoSetCompletionRoutine(Irp, USBSTOR_UasProbeCompletion, &Event, TRUE, TRUE, TRUE);
    IoSetNextIrpStackLocation(Irp);
    IoStack = IoGetCurrentIrpStackLocation(Irp);
    IoStack->MajorFunction = IRP_MJ_SCSI;
    IoStack->DeviceObject = Uas->Fdo->FunctionalDeviceObject;
    IoStack->Parameters.Scsi.Srb = &Probe->Srb;
    Irp->MdlAddress = Mdl;

    if (USBSTOR_UasSubmit(Uas->Fdo, Irp, 0))
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        switch (SRB_STATUS(Probe->Srb.SrbStatus))
        {
            case SRB_STATUS_SUCCESS:
            case SRB_STATUS_DATA_OVERRUN:
                Status = STATUS_SUCCESS;
                break;

            case SRB_STATUS_ERROR:
                Status = Probe->Srb.ScsiStatus == SCSISTAT_CHECK_CONDITION ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
                break;

            default:
                Status = STATUS_IO_DEVICE_ERROR;
                break;
        }
    }

Cleanup:
    if (Irp)
        IoFreeIrp(Irp);
    if (Mdl)
        IoFreeMdl(Mdl);
    FreeItem(Probe);
    return Status;
}

//---------------------------------------------------------------------
//
// interface to the rest of the driver
//

/* Reads Parameters\EnableUas. UAS stays off unless the value is set. */
VOID
USBSTOR_UasReadConfiguration(
    IN PUNICODE_STRING RegistryPath)
{
    UNICODE_STRING ParametersName = RTL_CONSTANT_STRING(L"Parameters");
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"EnableUas");
    UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Value = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE ServiceKey, ParametersKey;
    ULONG Length;
    ULONG Data = 0;

    USBSTOR_UasEnabled = FALSE;

    InitializeObjectAttributes(&ObjectAttributes, RegistryPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&ServiceKey, KEY_READ, &ObjectAttributes)))
        return;

    InitializeObjectAttributes(&ObjectAttributes, &ParametersName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, ServiceKey, NULL);
    if (NT_SUCCESS(ZwOpenKey(&ParametersKey, KEY_READ, &ObjectAttributes)))
    {
        if (NT_SUCCESS(ZwQueryValueKey(ParametersKey, &ValueName, KeyValuePartialInformation, Value, sizeof(Buffer), &Length)) &&
            Value->Type == REG_DWORD &&
            Value->DataLength == sizeof(ULONG))
        {
            RtlCopyMemory(&Data, Value->Data, sizeof(Data));
        }
        ZwClose(ParametersKey);
    }
    ZwClose(ServiceKey);

    USBSTOR_UasEnabled = Data == 1;
}

/*
 * Moves a started bulk-only device to UAS if that is enabled and works. Success
 * means that the device can be used, with either transport.
 */
NTSTATUS
USBSTOR_UasStart(
    IN PFDO_DEVICE_EXTENSION Fdo)
{
    PUSBD_INTERFACE_INFORMATION Information = NULL;
    USBSTOR_UAS_SETTING Setting;
    USHORT ControllerStreams = 0;
    PUSBSTOR_UAS Uas;
    NTSTATUS Status;

    /* A restarted device comes back in its bulk-only setting */
    USBSTOR_UasStop(Fdo);

    /* Safe mode is the way out if UAS keeps the system from starting */
    if (!USBSTOR_UasEnabled || SharedUserData->SafeBootMode)
        return STATUS_SUCCESS;

    /* Recovery needs to reset the port, which other functions would not expect */
    if (Fdo->ConfigurationDescriptor->bNumInterfaces != 1 ||
        !USBSTOR_UasFindSetting(Fdo->ConfigurationDescriptor,
                                Fdo->InterfaceInformation->InterfaceNumber,
                                &Setting))
    {
        DPRINT1("USBSTOR: the device has no usable UAS setting\n");
        return STATUS_SUCCESS;
    }

    Status = USBD_QueryUsbCapability(Fdo->UsbdHandle,
                                     &GUID_USB_CAPABILITY_STATIC_STREAMS,
                                     sizeof(ControllerStreams),
                                     (PUCHAR)&ControllerStreams,
                                     NULL);
    while (NT_SUCCESS(Status) && Setting.StreamCount > ControllerStreams)
        Setting.StreamCount /= 2;
    if (!NT_SUCCESS(Status) || Setting.StreamCount < 2)
    {
        DPRINT1("USBSTOR: the controller has no streams for UAS, status %lx\n", Status);
        return STATUS_SUCCESS;
    }

    /* One stream stays unused: devices differ in whether the last ID is valid */
    Uas = USBSTOR_UasAllocate(Fdo, Setting.StreamCount - 1);
    if (!Uas)
        return STATUS_SUCCESS;

    Status = USBSTOR_UasSelectSetting(Fdo,
                                      Setting.InterfaceNumber,
                                      Setting.AlternateSetting,
                                      USBSTOR_UAS_PIPES,
                                      &Information);
    if (NT_SUCCESS(Status))
    {
        Status = USBSTOR_UasOpenStreams(Uas, Information, &Setting);
        FreeItem(Information);
    }
    if (NT_SUCCESS(Status))
    {
        Uas->Probing = TRUE;
        Fdo->Uas = Uas;
        Status = USBSTOR_UasProbeCommand(Uas, SCSIOP_INQUIRY, INQUIRYDATABUFFERSIZE);
        if (NT_SUCCESS(Status))
            Status = USBSTOR_UasProbeCommand(Uas, SCSIOP_TEST_UNIT_READY, 0);
        if (NT_SUCCESS(Status))
        {
            Uas->Probing = FALSE;
            DPRINT1("USBSTOR: using UAS with %lu commands\n", Uas->TagCount);
            return STATUS_SUCCESS;
        }
        USBSTOR_UasStop(Fdo);
    }
    else
    {
        USBSTOR_UasFree(Uas);
    }

    DPRINT1("USBSTOR: UAS does not work, status %lx, using bulk-only transport\n", Status);
    Status = USBSTOR_UasRestoreBot(Fdo);
    if (!NT_SUCCESS(Status))
    {
        USBSTOR_SyncInternalRequest(Fdo->LowerDeviceObject, IOCTL_INTERNAL_USB_RESET_PORT, NULL);
        Status = USBSTOR_UasRestoreBot(Fdo);
    }
    return Status;
}

/* Waits for the requests and frees the transport. No new requests can arrive. */
VOID
USBSTOR_UasStop(
    IN PFDO_DEVICE_EXTENSION Fdo)
{
    PUSBSTOR_UAS Uas = Fdo->Uas;
    KIRQL OldIrql;

    if (!Uas)
        return;

    KeWaitForSingleObject(&Uas->Idle, Executive, KernelMode, FALSE, NULL);
    KeCancelTimer(&Uas->Timer);
    KeRemoveQueueDpc(&Uas->TimerDpc);
    /* A timer that already expired takes a reference and gives it back */
    KeFlushQueuedDpcs();
    KeWaitForSingleObject(&Uas->Idle, Executive, KernelMode, FALSE, NULL);
    /* Whoever set the event holds the lock until it is done with the transport */
    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    ASSERT(Uas->References == 0 && Uas->RequestCount == 0 && Uas->ActiveTags == 0);
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    Fdo->Uas = NULL;
    USBSTOR_UasFree(Uas);
}

/* The device is unplugged. Take the transfers back and fail all requests. */
VOID
USBSTOR_UasSurpriseRemoval(
    IN PFDO_DEVICE_EXTENSION Fdo)
{
    PUSBSTOR_UAS Uas = Fdo->Uas;
    KIRQL OldIrql;

    if (!Uas)
        return;

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    Uas->Gone = TRUE;
    KeReleaseSpinLock(&Uas->Lock, OldIrql);
    USBSTOR_UasStartRecovery(Uas);
}

BOOLEAN
USBSTOR_UasIsActive(
    IN PFDO_DEVICE_EXTENSION Fdo)
{
    return Fdo->Uas != NULL && !Fdo->Uas->Bot;
}

BOOLEAN
USBSTOR_UasIsBusy(
    IN PFDO_DEVICE_EXTENSION Fdo)
{
    return Fdo->Uas != NULL && (Fdo->Uas->RequestCount != 0 || Fdo->Uas->Recovering);
}

/* Takes a request, or returns FALSE if it has to use bulk-only transport. */
BOOLEAN
USBSTOR_UasSubmit(
    IN PFDO_DEVICE_EXTENSION Fdo,
    IN PIRP Irp,
    IN UCHAR Lun)
{
    PUSBSTOR_UAS Uas = Fdo->Uas;
    PSCSI_REQUEST_BLOCK Srb = IoGetCurrentIrpStackLocation(Irp)->Parameters.Scsi.Srb;
    ULONG Sequence;
    BOOLEAN Queued;
    KIRQL OldIrql;

    if (!Uas)
        return FALSE;

    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    if (Uas->Bot)
    {
        KeReleaseSpinLock(&Uas->Lock, OldIrql);
        return FALSE;
    }

    IoMarkIrpPending(Irp);
    Srb->SrbStatus = SRB_STATUS_PENDING;
    Sequence = ++Uas->LastSequence;
    USBSTOR_UAS_IRP_SEQUENCE(Irp) = Sequence;
    USBSTOR_UAS_IRP_REQUEUES(Irp) = 0;
    USBSTOR_UAS_IRP_LUN(Irp) = Lun;
    Uas->RequestCount++;
    /* One reference for the request and one for the rest of this function */
    Uas->References += 2;
    KeClearEvent(&Uas->Idle);
    Queued = USBSTOR_UasEnqueue(Uas, Irp);
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    if (Queued)
        USBSTOR_UasPump(Uas);
    else
        USBSTOR_UasCompleteRequest(Uas, Irp, Sequence, SRB_STATUS_ABORTED, STATUS_CANCELLED);
    USBSTOR_UasDereference(Uas);
    return TRUE;
}

/*
 * Waits for the requests accepted before this call. Later ones do not extend
 * the wait, so a flush ends even when the queue never drains.
 */
VOID
USBSTOR_UasFlush(
    IN PFDO_DEVICE_EXTENSION Fdo)
{
    PUSBSTOR_UAS Uas = Fdo->Uas;
    USBSTOR_UAS_FLUSH_WAITER Waiter;
    BOOLEAN Wait;
    KIRQL OldIrql;

    if (!Uas)
        return;

    KeInitializeEvent(&Waiter.Event, NotificationEvent, FALSE);
    KeAcquireSpinLock(&Uas->Lock, &OldIrql);
    Waiter.Sequence = Uas->LastSequence;
    Waiter.Remaining = Uas->RequestCount;
    Wait = Waiter.Remaining != 0;
    if (Wait)
        InsertTailList(&Uas->FlushWaiters, &Waiter.ListEntry);
    KeReleaseSpinLock(&Uas->Lock, OldIrql);

    if (Wait)
        KeWaitForSingleObject(&Waiter.Event, Executive, KernelMode, FALSE, NULL);
}
