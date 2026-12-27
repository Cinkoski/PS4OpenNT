/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Bluetooth transport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     WDM PnP FDO, child BTHX PDO, and BTHX DDI transport dispatch
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 */

#include "btmtksdio.h"

/* Unique sentinel pointer for CsqPeekNextIrp (cannot alias any PFILE_OBJECT) */
static const UCHAR BtMtkPeekIfPacketSentinel = 0;
static KSPIN_LOCK BtMtkPdoLock;

static DRIVER_ADD_DEVICE BtMtkAddDevice;
static DRIVER_UNLOAD BtMtkUnload;
static DRIVER_DISPATCH BtMtkDispatchPnp;
static DRIVER_DISPATCH BtMtkDispatchPower;
static DRIVER_DISPATCH BtMtkDispatchCreateClose;
static DRIVER_DISPATCH BtMtkDispatchCleanup;
static DRIVER_DISPATCH BtMtkDispatchDeviceControl;
static DRIVER_DISPATCH BtMtkDispatchSystemControl;

static
PBTMTK_FDO_EXT
BtMtkAcquireParentFdo(
    _In_ PBTMTK_PDO_EXT PdoExt,
    _In_ PVOID Tag)
{
    PBTMTK_FDO_EXT FdoExt;
    KIRQL OldIrql;

    KeAcquireSpinLock(&BtMtkPdoLock, &OldIrql);
    FdoExt = PdoExt->FdoExt;
    if (FdoExt && !NT_SUCCESS(IoAcquireRemoveLock(&FdoExt->RemoveLock, Tag)))
        FdoExt = NULL;
    KeReleaseSpinLock(&BtMtkPdoLock, OldIrql);

    return FdoExt;
}

static
NTSTATUS
NTAPI
BtMtkCsqInsertIrpEx(
    _In_ PIO_CSQ Csq,
    _In_ PIRP Irp,
    _In_ PVOID InsertContext)
{
    PBTMTK_RX_CHANNEL Channel = CONTAINING_RECORD(Csq, BTMTK_RX_CHANNEL, ReadCsq);

    UNREFERENCED_PARAMETER(InsertContext);

    /*
     * Checked under the channel lock so that no read can slip in behind
     * BtMtkCancelAllReads. BTHMINI resubmits a read from its completion routine
     * unless it ends with STATUS_CANCELLED or STATUS_DEVICE_REMOVED, so any
     * other status here would recurse without bound.
     */
    if (!Channel->Open)
        return STATUS_DEVICE_REMOVED;

    InsertTailList(&Channel->ReadIrpList, &Irp->Tail.Overlay.ListEntry);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
BtMtkCsqRemoveIrp(
    _In_ PIO_CSQ Csq,
    _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Csq);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
}

static
PIRP
NTAPI
BtMtkCsqPeekNextIrp(
    _In_ PIO_CSQ Csq,
    _In_opt_ PIRP Irp,
    _In_opt_ PVOID PeekContext)
{
    PBTMTK_RX_CHANNEL Channel = CONTAINING_RECORD(Csq, BTMTK_RX_CHANNEL, ReadCsq);
    PLIST_ENTRY Entry;

    if (PeekContext == (PVOID)&BtMtkPeekIfPacketSentinel && IsListEmpty(&Channel->PacketList))
        return NULL;

    Entry = Irp ? Irp->Tail.Overlay.ListEntry.Flink : Channel->ReadIrpList.Flink;
    while (Entry != &Channel->ReadIrpList)
    {
        PIRP NextIrp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);

        if (PeekContext == NULL || PeekContext == (PVOID)&BtMtkPeekIfPacketSentinel)
            return NextIrp;

        if (IoGetCurrentIrpStackLocation(NextIrp)->FileObject == (PFILE_OBJECT)PeekContext)
            return NextIrp;

        Entry = Entry->Flink;
    }

    return NULL;
}

static
VOID
NTAPI
BtMtkCsqAcquireLock(
    _In_ PIO_CSQ Csq,
    _Out_ _At_(*Irql, _Post_ _IRQL_saves_) PKIRQL Irql)
{
    PBTMTK_RX_CHANNEL Channel = CONTAINING_RECORD(Csq, BTMTK_RX_CHANNEL, ReadCsq);

    KeAcquireSpinLock(&Channel->Lock, Irql);
}

static
VOID
NTAPI
BtMtkCsqReleaseLock(
    _In_ PIO_CSQ Csq,
    _In_ _IRQL_restores_ KIRQL Irql)
{
    PBTMTK_RX_CHANNEL Channel = CONTAINING_RECORD(Csq, BTMTK_RX_CHANNEL, ReadCsq);

    KeReleaseSpinLock(&Channel->Lock, Irql);
}

/* A queued read owns a parent remove lock reference, tagged with the IRP, until it completes */
static
VOID
BtMtkCompleteReadIrp(
    _In_ PBTMTK_RX_CHANNEL Channel,
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information)
{
    PBTMTK_FDO_EXT FdoExt = Channel->FdoExt;

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
}

static
VOID
NTAPI
BtMtkCsqCompleteCanceledIrp(
    _In_ PIO_CSQ Csq,
    _In_ PIRP Irp)
{
    PBTMTK_RX_CHANNEL Channel = CONTAINING_RECORD(Csq, BTMTK_RX_CHANNEL, ReadCsq);

    BtMtkCompleteReadIrp(Channel, Irp, STATUS_CANCELLED, 0);
}

static
VOID
BtMtkCompleteReadIrpWithPacket(
    _In_ PBTMTK_RX_CHANNEL Channel,
    _Inout_ PIRP Irp,
    _In_ PBTMTK_PACKET Packet)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    ULONG OutLen = IrpSp->Parameters.DeviceIoControl.OutputBufferLength;
    PBTHX_HCI_READ_WRITE_CONTEXT Context = (PBTHX_HCI_READ_WRITE_CONTEXT)Irp->UserBuffer;
    ULONG RequiredSize = FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data) + Packet->Length;

    if (!Context || OutLen < RequiredSize)
    {
        BtMtkCompleteReadIrp(Channel, Irp, STATUS_BUFFER_TOO_SMALL, 0);
        return;
    }

    Context->DataLen = Packet->Length;
    Context->Type = Packet->Type;
    if (Packet->Length > 0)
        RtlCopyMemory(Context->Data, Packet->Data, Packet->Length);
    BtMtkCompleteReadIrp(Channel, Irp, STATUS_SUCCESS, RequiredSize);
}

static
VOID
BtMtkPumpRxChannel(
    _Inout_ PBTMTK_RX_CHANNEL Channel)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Channel->Lock, &OldIrql);
    if (Channel->Pumping)
    {
        KeReleaseSpinLock(&Channel->Lock, OldIrql);
        return;
    }
    Channel->Pumping = TRUE;
    KeReleaseSpinLock(&Channel->Lock, OldIrql);

    for (;;)
    {
        PIRP ReadIrp;
        PBTMTK_PACKET Packet = NULL;

        ReadIrp = IoCsqRemoveNextIrp(&Channel->ReadCsq, (PVOID)&BtMtkPeekIfPacketSentinel);
        if (!ReadIrp)
        {
            KeAcquireSpinLock(&Channel->Lock, &OldIrql);
            if (IsListEmpty(&Channel->PacketList) || IsListEmpty(&Channel->ReadIrpList))
            {
                Channel->Pumping = FALSE;
                KeReleaseSpinLock(&Channel->Lock, OldIrql);
                break;
            }
            KeReleaseSpinLock(&Channel->Lock, OldIrql);
            continue;
        }

        KeAcquireSpinLock(&Channel->Lock, &OldIrql);
        if (!IsListEmpty(&Channel->PacketList))
        {
            Packet = CONTAINING_RECORD(RemoveHeadList(&Channel->PacketList), BTMTK_PACKET, Link);
            Channel->PacketCount--;
        }
        KeReleaseSpinLock(&Channel->Lock, OldIrql);

        if (Packet)
        {
            BtMtkCompleteReadIrpWithPacket(Channel, ReadIrp, Packet);
            ExFreePoolWithTag(Packet, BTMTK_TAG);
        }
        else
        {
            BtMtkCompleteReadIrp(Channel, ReadIrp, STATUS_CANCELLED, 0);
        }
    }
}

VOID
BtMtkDeliverRxPacket(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ UCHAR BtType,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PBTMTK_RX_CHANNEL Channel;
    PBTMTK_PACKET Packet;
    KIRQL OldIrql;

    if (BtType == BTMTK_PKT_EVENT)
        Channel = &FdoExt->RxChannels[BtMtkRxEvent];
    else if (BtType == BTMTK_PKT_ACL)
        Channel = &FdoExt->RxChannels[BtMtkRxAcl];
    else
        return;

    Packet = ExAllocatePoolWithTag(NonPagedPool,
                                   FIELD_OFFSET(BTMTK_PACKET, Data) + Length,
                                   BTMTK_TAG);
    if (!Packet)
        return;

    Packet->Type = (BtType == BTMTK_PKT_EVENT) ? HciPacketEvent : HciPacketAclData;
    Packet->Length = Length;
    if (Length > 0)
        RtlCopyMemory(Packet->Data, Data, Length);

    KeAcquireSpinLock(&Channel->Lock, &OldIrql);
    if (!Channel->Open)
    {
        KeReleaseSpinLock(&Channel->Lock, OldIrql);
        ExFreePoolWithTag(Packet, BTMTK_TAG);
        return;
    }
    if (Channel->PacketCount >= BTMTK_MAX_QUEUED_RX)
    {
        PBTMTK_PACKET Dropped = CONTAINING_RECORD(RemoveHeadList(&Channel->PacketList),
                                                  BTMTK_PACKET, Link);
        Channel->PacketCount--;
        ExFreePoolWithTag(Dropped, BTMTK_TAG);
    }
    InsertTailList(&Channel->PacketList, &Packet->Link);
    Channel->PacketCount++;
    KeReleaseSpinLock(&Channel->Lock, OldIrql);

    BtMtkPumpRxChannel(Channel);
}

VOID
BtMtkOpenRxChannels(
    _In_ PBTMTK_FDO_EXT FdoExt)
{
    ULONG Index;

    for (Index = 0; Index < BtMtkRxChannelCount; Index++)
    {
        PBTMTK_RX_CHANNEL Channel = &FdoExt->RxChannels[Index];
        KIRQL OldIrql;

        KeAcquireSpinLock(&Channel->Lock, &OldIrql);
        Channel->Open = TRUE;
        KeReleaseSpinLock(&Channel->Lock, OldIrql);
    }
}

/*
 * Drops queued packets and completes queued reads. CancelStatus must be
 * STATUS_CANCELLED or STATUS_DEVICE_REMOVED, see BtMtkCsqInsertIrpEx. With
 * CloseChannels the channels also reject new reads and packets until
 * BtMtkOpenRxChannels runs again.
 */
VOID
BtMtkCancelAllReads(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _In_ NTSTATUS CancelStatus,
    _In_ BOOLEAN CloseChannels)
{
    ULONG Index;

    for (Index = 0; Index < BtMtkRxChannelCount; Index++)
    {
        PBTMTK_RX_CHANNEL Channel = &FdoExt->RxChannels[Index];
        KIRQL OldIrql;
        PIRP Irp;

        KeAcquireSpinLock(&Channel->Lock, &OldIrql);
        if (CloseChannels)
            Channel->Open = FALSE;
        while (!IsListEmpty(&Channel->PacketList))
        {
            PBTMTK_PACKET Packet = CONTAINING_RECORD(RemoveHeadList(&Channel->PacketList),
                                                     BTMTK_PACKET, Link);
            Channel->PacketCount--;
            ExFreePoolWithTag(Packet, BTMTK_TAG);
        }
        KeReleaseSpinLock(&Channel->Lock, OldIrql);

        while ((Irp = IoCsqRemoveNextIrp(&Channel->ReadCsq, NULL)) != NULL)
        {
            BtMtkCompleteReadIrp(Channel, Irp, CancelStatus, 0);
        }
    }
}

static
NTSTATUS
BtMtkCreateChildPdo(
    _Inout_ PBTMTK_FDO_EXT FdoExt)
{
    PDEVICE_OBJECT Pdo;
    PBTMTK_PDO_EXT PdoExt;
    KIRQL OldIrql;
    NTSTATUS Status;

    if (FdoExt->ChildPdo)
        return STATUS_SUCCESS;

    Status = IoCreateDevice(FdoExt->Common.Self->DriverObject,
                            sizeof(BTMTK_PDO_EXT),
                            NULL,
                            FILE_DEVICE_BLUETOOTH,
                            FILE_AUTOGENERATED_DEVICE_NAME | FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &Pdo);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("btmtksdio: IoCreateDevice(PDO) failed 0x%08lx\n", Status);
        return Status;
    }

    PdoExt = (PBTMTK_PDO_EXT)Pdo->DeviceExtension;
    RtlZeroMemory(PdoExt, sizeof(*PdoExt));
    PdoExt->Common.IsFdo = FALSE;
    PdoExt->Common.Self = Pdo;
    PdoExt->FdoExt = FdoExt;
    PdoExt->Present = TRUE;

    Pdo->Flags |= DO_POWER_PAGABLE;
    Pdo->Flags &= ~DO_DEVICE_INITIALIZING;

    KeAcquireSpinLock(&BtMtkPdoLock, &OldIrql);
    FdoExt->ChildPdo = Pdo;
    FdoExt->ChildExt = PdoExt;
    KeReleaseSpinLock(&BtMtkPdoLock, OldIrql);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
BtMtkForwardSyncCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    if (Context)
        KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
NTSTATUS
BtMtkForwardIrpSync(
    _In_ PDEVICE_OBJECT LowerDevice,
    _Inout_ PIRP Irp)
{
    KEVENT Event;
    NTSTATUS Status;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, BtMtkForwardSyncCompletion, &Event, TRUE, TRUE, TRUE);

    Status = IoCallDriver(LowerDevice, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Irp->IoStatus.Status;
    }
    return Status;
}

static
NTSTATUS
BtMtkFdoQueryBusRelations(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _Inout_ PIRP Irp)
{
    PDEVICE_RELATIONS Existing = (PDEVICE_RELATIONS)Irp->IoStatus.Information;
    PDEVICE_RELATIONS Relations;
    PDEVICE_OBJECT ChildPdo = NULL;
    ULONG ExistingCount = Existing ? Existing->Count : 0;
    BOOLEAN IncludeChild;
    ULONG TotalCount;
    SIZE_T Size;
    KIRQL OldIrql;

    KeAcquireSpinLock(&BtMtkPdoLock, &OldIrql);
    ChildPdo = FdoExt->ChildPdo;
    IncludeChild = (ChildPdo != NULL && !FdoExt->Removing && !FdoExt->SurpriseRemoved);
    if (IncludeChild)
    {
        FdoExt->ChildExt->Enumerated = TRUE;
        ObReferenceObject(ChildPdo);
    }
    else if (FdoExt->ChildExt)
    {
        FdoExt->ChildExt->ReportedMissing = TRUE;
        FdoExt->ChildExt->Present = FALSE;
    }
    KeReleaseSpinLock(&BtMtkPdoLock, OldIrql);

    TotalCount = ExistingCount + (IncludeChild ? 1 : 0);
    Size = FIELD_OFFSET(DEVICE_RELATIONS, Objects) +
           max(TotalCount, 1UL) * sizeof(PDEVICE_OBJECT);

    Relations = ExAllocatePoolWithTag(PagedPool, Size, BTMTK_TAG);
    if (!Relations)
    {
        if (IncludeChild)
            ObDereferenceObject(ChildPdo);
        Irp->IoStatus.Status = STATUS_INSUFFICIENT_RESOURCES;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Relations->Count = TotalCount;
    if (ExistingCount > 0)
        RtlCopyMemory(Relations->Objects, Existing->Objects, ExistingCount * sizeof(PDEVICE_OBJECT));
    if (IncludeChild)
        Relations->Objects[ExistingCount] = ChildPdo;
    if (Existing)
        ExFreePool(Existing);

    Irp->IoStatus.Information = (ULONG_PTR)Relations;
    Irp->IoStatus.Status = STATUS_SUCCESS;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(FdoExt->LowerDevice, Irp);
}

static
NTSTATUS
BtMtkFdoPnp(
    _In_ PBTMTK_FDO_EXT FdoExt,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    Status = IoAcquireRemoveLock(&FdoExt->RemoveLock, Irp);
    if (!NT_SUCCESS(Status))
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return Status;
    }

    switch (IrpSp->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            BtmtkLog("StartDevice FDO=%p PDO=%p",
                     FdoExt->Common.Self, FdoExt->PhysicalDeviceObject);
            Status = BtMtkForwardIrpSync(FdoExt->LowerDevice, Irp);
            if (NT_SUCCESS(Status))
            {
                Status = BtMtkHwStart(FdoExt);
                if (NT_SUCCESS(Status))
                {
                    Status = BtMtkCreateChildPdo(FdoExt);
                    if (!NT_SUCCESS(Status))
                    {
                        BtMtkCancelAllReads(FdoExt, STATUS_DEVICE_REMOVED, TRUE);
                        BtMtkHwStop(FdoExt, TRUE);
                    }
                }
            }
            BtmtkLog("StartDevice status=0x%08lx", Status);
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
            return Status;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(FdoExt->LowerDevice, Irp);
            IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
            return Status;

        case IRP_MN_STOP_DEVICE:
            BtMtkCancelAllReads(FdoExt, STATUS_CANCELLED, TRUE);
            BtMtkHwStop(FdoExt, TRUE);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(FdoExt->LowerDevice, Irp);
            IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
            return Status;

        case IRP_MN_SURPRISE_REMOVAL:
        {
            KIRQL OldIrql;

            FdoExt->SurpriseRemoved = TRUE;
            KeAcquireSpinLock(&BtMtkPdoLock, &OldIrql);
            if (FdoExt->ChildExt)
                FdoExt->ChildExt->Present = FALSE;
            KeReleaseSpinLock(&BtMtkPdoLock, OldIrql);

            BtMtkCancelAllReads(FdoExt, STATUS_DEVICE_REMOVED, TRUE);
            BtMtkHwStop(FdoExt, FALSE);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(FdoExt->LowerDevice, Irp);
            IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
            return Status;
        }

        case IRP_MN_REMOVE_DEVICE:
        {
            PDEVICE_OBJECT LowerDevice = FdoExt->LowerDevice;
            PDEVICE_OBJECT Fdo = FdoExt->Common.Self;
            PDEVICE_OBJECT ChildPdo;
            PBTMTK_PDO_EXT ChildExt;
            BOOLEAN DeleteChildNow = FALSE;
            KIRQL OldIrql;

            FdoExt->Removing = TRUE;

            /* Queued reads hold the remove lock, so complete them before waiting for it */
            BtMtkCancelAllReads(FdoExt, STATUS_DEVICE_REMOVED, TRUE);
            IoReleaseRemoveLockAndWait(&FdoExt->RemoveLock, Irp);

            BtMtkHwStop(FdoExt, !FdoExt->SurpriseRemoved);

            KeAcquireSpinLock(&BtMtkPdoLock, &OldIrql);
            ChildPdo = FdoExt->ChildPdo;
            ChildExt = FdoExt->ChildExt;
            FdoExt->ChildPdo = NULL;
            FdoExt->ChildExt = NULL;
            if (ChildExt)
            {
                ChildExt->Present = FALSE;
                ChildExt->ParentRemoved = TRUE;
                ChildExt->FdoExt = NULL;
                /*
                 * Delete immediately only if PnP never enumerated the child PDO or
                 * already delivered IRP_MN_REMOVE_DEVICE to it; otherwise the child
                 * deletes itself when its own IRP_MN_REMOVE_DEVICE arrives.
                 */
                DeleteChildNow = !ChildExt->Enumerated || ChildExt->RemovedByPnp;
            }
            KeReleaseSpinLock(&BtMtkPdoLock, OldIrql);

            if (DeleteChildNow && ChildPdo)
                IoDeleteDevice(ChildPdo);

            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(LowerDevice, Irp);

            IoDetachDevice(LowerDevice);
            IoDeleteDevice(Fdo);
            return Status;
        }

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (IrpSp->Parameters.QueryDeviceRelations.Type == BusRelations)
            {
                Status = BtMtkFdoQueryBusRelations(FdoExt, Irp);
                IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
                return Status;
            }
            break;

        default:
            break;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    Status = IoCallDriver(FdoExt->LowerDevice, Irp);
    IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
    return Status;
}

static
PWCHAR
BtMtkAllocPagedString(
    _In_reads_bytes_(ByteSize) PCWSTR Source,
    _In_ SIZE_T ByteSize)
{
    PWCHAR Buffer = ExAllocatePoolWithTag(PagedPool, ByteSize, BTMTK_TAG);

    if (Buffer)
        RtlCopyMemory(Buffer, Source, ByteSize);
    return Buffer;
}

static
NTSTATUS
BtMtkPdoQueryId(
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PWCHAR Result = NULL;

    switch (IrpSp->Parameters.QueryId.IdType)
    {
        case BusQueryDeviceID:
            Result = BtMtkAllocPagedString(BTMTK_PDO_DEVICE_ID, sizeof(BTMTK_PDO_DEVICE_ID));
            break;

        case BusQueryInstanceID:
            Result = BtMtkAllocPagedString(BTMTK_PDO_INSTANCE_ID, sizeof(BTMTK_PDO_INSTANCE_ID));
            break;

        case BusQueryHardwareIDs:
            Result = BtMtkAllocPagedString(BTMTK_PDO_HARDWARE_IDS, sizeof(BTMTK_PDO_HARDWARE_IDS));
            break;

        case BusQueryCompatibleIDs:
            Result = BtMtkAllocPagedString(BTMTK_PDO_COMPATIBLE_IDS, sizeof(BTMTK_PDO_COMPATIBLE_IDS));
            break;

        default:
            return Irp->IoStatus.Status;
    }

    if (!Result)
        return STATUS_INSUFFICIENT_RESOURCES;

    Irp->IoStatus.Information = (ULONG_PTR)Result;
    return STATUS_SUCCESS;
}

static
NTSTATUS
BtMtkPdoPnp(
    _In_ PBTMTK_PDO_EXT PdoExt,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status = Irp->IoStatus.Status;

    switch (IrpSp->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
        {
            PBTMTK_FDO_EXT ParentFdoExt;
            KIRQL OldIrql;

            /* Events queued while no client was attached would confuse the new one */
            ParentFdoExt = BtMtkAcquireParentFdo(PdoExt, Irp);
            if (ParentFdoExt)
            {
                BtMtkCancelAllReads(ParentFdoExt, STATUS_CANCELLED, FALSE);
                IoReleaseRemoveLock(&ParentFdoExt->RemoveLock, Irp);
            }

            KeAcquireSpinLock(&BtMtkPdoLock, &OldIrql);
            PdoExt->Started = TRUE;
            PdoExt->RemovedByPnp = FALSE;
            KeReleaseSpinLock(&BtMtkPdoLock, OldIrql);
            Status = STATUS_SUCCESS;
            break;
        }

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_STOP_DEVICE:
        {
            PBTMTK_FDO_EXT ParentFdoExt;

            PdoExt->Started = FALSE;
            ParentFdoExt = BtMtkAcquireParentFdo(PdoExt, Irp);
            if (ParentFdoExt)
            {
                BtMtkCancelAllReads(ParentFdoExt, STATUS_CANCELLED, FALSE);
                IoReleaseRemoveLock(&ParentFdoExt->RemoveLock, Irp);
            }
            Status = STATUS_SUCCESS;
            break;
        }

        case IRP_MN_SURPRISE_REMOVAL:
        {
            PBTMTK_FDO_EXT ParentFdoExt;

            PdoExt->Started = FALSE;
            ParentFdoExt = BtMtkAcquireParentFdo(PdoExt, Irp);
            if (ParentFdoExt)
            {
                BtMtkCancelAllReads(ParentFdoExt, STATUS_DEVICE_REMOVED, FALSE);
                IoReleaseRemoveLock(&ParentFdoExt->RemoveLock, Irp);
            }
            Status = STATUS_SUCCESS;
            break;
        }

        case IRP_MN_REMOVE_DEVICE:
        {
            PDEVICE_OBJECT Pdo = PdoExt->Common.Self;
            PBTMTK_FDO_EXT ParentFdoExt;
            BOOLEAN DeleteNow;
            KIRQL OldIrql;

            KeAcquireSpinLock(&BtMtkPdoLock, &OldIrql);
            PdoExt->Started = FALSE;
            PdoExt->RemovedByPnp = TRUE;
            ParentFdoExt = PdoExt->FdoExt;
            DeleteNow = PdoExt->ParentRemoved || PdoExt->ReportedMissing || !PdoExt->Present;
            if (DeleteNow && ParentFdoExt && ParentFdoExt->ChildPdo == Pdo)
            {
                ParentFdoExt->ChildPdo = NULL;
                ParentFdoExt->ChildExt = NULL;
                PdoExt->FdoExt = NULL;
            }
            if (ParentFdoExt && !NT_SUCCESS(IoAcquireRemoveLock(&ParentFdoExt->RemoveLock, Irp)))
                ParentFdoExt = NULL;
            KeReleaseSpinLock(&BtMtkPdoLock, OldIrql);

            if (ParentFdoExt)
            {
                BtMtkCancelAllReads(ParentFdoExt, STATUS_DEVICE_REMOVED, FALSE);
                IoReleaseRemoveLock(&ParentFdoExt->RemoveLock, Irp);
            }

            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            if (DeleteNow)
                IoDeleteDevice(Pdo);
            return STATUS_SUCCESS;
        }

        case IRP_MN_QUERY_CAPABILITIES:
        {
            PDEVICE_CAPABILITIES Caps = IrpSp->Parameters.DeviceCapabilities.Capabilities;

            if (Caps && Caps->Version >= 1 && Caps->Size >= sizeof(DEVICE_CAPABILITIES))
            {
                Caps->UniqueID = TRUE;
                Caps->SilentInstall = TRUE;
                Caps->RawDeviceOK = FALSE;
                Caps->Removable = FALSE;
                Caps->SurpriseRemovalOK = TRUE;
                Caps->Address = 0;
                Caps->UINumber = 0;
                Status = STATUS_SUCCESS;
            }
            else
            {
                Status = STATUS_INVALID_PARAMETER;
            }
            break;
        }

        case IRP_MN_QUERY_ID:
            Status = BtMtkPdoQueryId(Irp);
            break;

        case IRP_MN_QUERY_DEVICE_TEXT:
            if (IrpSp->Parameters.QueryDeviceText.DeviceTextType == DeviceTextDescription)
            {
                PWCHAR Text = BtMtkAllocPagedString(BTMTK_PDO_DESCRIPTION, sizeof(BTMTK_PDO_DESCRIPTION));

                if (!Text)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                }
                else
                {
                    Irp->IoStatus.Information = (ULONG_PTR)Text;
                    Status = STATUS_SUCCESS;
                }
            }
            else if (IrpSp->Parameters.QueryDeviceText.DeviceTextType == DeviceTextLocationInformation)
            {
                PWCHAR Text = BtMtkAllocPagedString(BTMTK_PDO_LOCATION, sizeof(BTMTK_PDO_LOCATION));

                if (!Text)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                }
                else
                {
                    Irp->IoStatus.Information = (ULONG_PTR)Text;
                    Status = STATUS_SUCCESS;
                }
            }
            break;

        case IRP_MN_QUERY_BUS_INFORMATION:
        {
            PPNP_BUS_INFORMATION BusInfo = ExAllocatePoolWithTag(PagedPool,
                                                                 sizeof(PNP_BUS_INFORMATION),
                                                                 BTMTK_TAG);
            if (!BusInfo)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
            }
            else
            {
                BusInfo->BusTypeGuid = GUID_BUS_TYPE_SD;
                BusInfo->LegacyBusType = PNPBus;
                BusInfo->BusNumber = 0;
                Irp->IoStatus.Information = (ULONG_PTR)BusInfo;
                Status = STATUS_SUCCESS;
            }
            break;
        }

        case IRP_MN_QUERY_DEVICE_RELATIONS:
            if (IrpSp->Parameters.QueryDeviceRelations.Type == TargetDeviceRelation)
            {
                PDEVICE_RELATIONS Relations = ExAllocatePoolWithTag(PagedPool,
                                                                    sizeof(DEVICE_RELATIONS),
                                                                    BTMTK_TAG);
                if (!Relations)
                {
                    Status = STATUS_INSUFFICIENT_RESOURCES;
                }
                else
                {
                    ObReferenceObject(PdoExt->Common.Self);
                    Relations->Count = 1;
                    Relations->Objects[0] = PdoExt->Common.Self;
                    Irp->IoStatus.Information = (ULONG_PTR)Relations;
                    Status = STATUS_SUCCESS;
                }
            }
            break;

        case IRP_MN_QUERY_PNP_DEVICE_STATE:
            Irp->IoStatus.Information = 0;
            Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_RESOURCES:
        case IRP_MN_QUERY_RESOURCE_REQUIREMENTS:
            Irp->IoStatus.Information = 0;
            Status = STATUS_SUCCESS;
            break;

        default:
            break;
    }

    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
NTAPI
BtMtkDispatchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PBTMTK_COMMON_EXT Common = (PBTMTK_COMMON_EXT)DeviceObject->DeviceExtension;

    if (Common->IsFdo)
        return BtMtkFdoPnp((PBTMTK_FDO_EXT)Common, Irp);
    return BtMtkPdoPnp((PBTMTK_PDO_EXT)Common, Irp);
}

static
NTSTATUS
NTAPI
BtMtkDispatchPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PBTMTK_COMMON_EXT Common = (PBTMTK_COMMON_EXT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    if (Common->IsFdo)
    {
        PBTMTK_FDO_EXT FdoExt = (PBTMTK_FDO_EXT)Common;

        Status = IoAcquireRemoveLock(&FdoExt->RemoveLock, Irp);
        if (!NT_SUCCESS(Status))
        {
            PoStartNextPowerIrp(Irp);
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
        }

        PoStartNextPowerIrp(Irp);
        IoSkipCurrentIrpStackLocation(Irp);
        Status = PoCallDriver(FdoExt->LowerDevice, Irp);
        IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
        return Status;
    }

    if (IrpSp->MinorFunction == IRP_MN_SET_POWER)
    {
        PoSetPowerState(DeviceObject,
                        IrpSp->Parameters.Power.Type,
                        IrpSp->Parameters.Power.State);
        Irp->IoStatus.Status = STATUS_SUCCESS;
    }
    else if (IrpSp->MinorFunction == IRP_MN_QUERY_POWER)
    {
        Irp->IoStatus.Status = STATUS_SUCCESS;
    }

    Status = Irp->IoStatus.Status;
    PoStartNextPowerIrp(Irp);
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
NTAPI
BtMtkDispatchCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
BtMtkDispatchCleanup(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PBTMTK_COMMON_EXT Common = (PBTMTK_COMMON_EXT)DeviceObject->DeviceExtension;

    if (!Common->IsFdo)
    {
        PBTMTK_PDO_EXT PdoExt = (PBTMTK_PDO_EXT)Common;
        PBTMTK_FDO_EXT FdoExt = BtMtkAcquireParentFdo(PdoExt, Irp);
        PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;

        if (FdoExt)
        {
            ULONG Index;

            for (Index = 0; Index < BtMtkRxChannelCount; Index++)
            {
                PIRP PendingIrp;

                while ((PendingIrp = IoCsqRemoveNextIrp(&FdoExt->RxChannels[Index].ReadCsq,
                                                        FileObject)) != NULL)
                {
                    BtMtkCompleteReadIrp(&FdoExt->RxChannels[Index], PendingIrp,
                                         STATUS_CANCELLED, 0);
                }
            }
            IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
        }
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
BtMtkDispatchSystemControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PBTMTK_COMMON_EXT Common = (PBTMTK_COMMON_EXT)DeviceObject->DeviceExtension;
    NTSTATUS Status;

    if (Common->IsFdo)
    {
        PBTMTK_FDO_EXT FdoExt = (PBTMTK_FDO_EXT)Common;

        Status = IoAcquireRemoveLock(&FdoExt->RemoveLock, Irp);
        if (!NT_SUCCESS(Status))
        {
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
        }
        IoSkipCurrentIrpStackLocation(Irp);
        Status = IoCallDriver(FdoExt->LowerDevice, Irp);
        IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
        return Status;
    }

    Status = Irp->IoStatus.Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
NTAPI
BtMtkDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PBTMTK_COMMON_EXT Common = (PBTMTK_COMMON_EXT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PBTMTK_PDO_EXT PdoExt;
    PBTMTK_FDO_EXT FdoExt;
    ULONG IoControlCode = IrpSp->Parameters.DeviceIoControl.IoControlCode;
    PVOID InBuffer = IrpSp->Parameters.DeviceIoControl.Type3InputBuffer;
    ULONG InLen = IrpSp->Parameters.DeviceIoControl.InputBufferLength;
    PVOID OutBuffer = Irp->UserBuffer;
    ULONG OutLen = IrpSp->Parameters.DeviceIoControl.OutputBufferLength;
    ULONG_PTR Information = 0;
    NTSTATUS Status;

    if (Common->IsFdo)
    {
        FdoExt = (PBTMTK_FDO_EXT)Common;
        Status = IoAcquireRemoveLock(&FdoExt->RemoveLock, Irp);
        if (!NT_SUCCESS(Status))
        {
            Irp->IoStatus.Status = Status;
            Irp->IoStatus.Information = 0;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;
        }
        IoSkipCurrentIrpStackLocation(Irp);
        Status = IoCallDriver(FdoExt->LowerDevice, Irp);
        IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
        return Status;
    }

    /* BTHX DDI uses METHOD_NEITHER strictly between kernel-mode BTHMINI and the bus PDO */
    if (Irp->RequestorMode != KernelMode)
    {
        Irp->IoStatus.Status = STATUS_ACCESS_DENIED;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_ACCESS_DENIED;
    }

    PdoExt = (PBTMTK_PDO_EXT)Common;
    FdoExt = BtMtkAcquireParentFdo(PdoExt, Irp);
    if (!FdoExt)
    {
        Irp->IoStatus.Status = STATUS_DEVICE_REMOVED;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_DEVICE_REMOVED;
    }

    if (FdoExt->Removing || FdoExt->SurpriseRemoved)
    {
        Status = STATUS_DEVICE_REMOVED;
        goto Complete;
    }

    switch (IoControlCode)
    {
        case IOCTL_BTHX_GET_VERSION:
            if (!OutBuffer || OutLen < sizeof(BTHX_VERSION))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            ((PBTHX_VERSION)OutBuffer)->Version = BTHX_DDI_VERSION_1;
            Information = sizeof(BTHX_VERSION);
            Status = STATUS_SUCCESS;
            break;

        case IOCTL_BTHX_SET_VERSION:
            if (!InBuffer || InLen < sizeof(BTHX_VERSION))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            Status = (((PBTHX_VERSION)InBuffer)->Version == BTHX_DDI_VERSION_1)
                     ? STATUS_SUCCESS
                     : STATUS_NOT_SUPPORTED;
            break;

        case IOCTL_BTHX_QUERY_CAPABILITIES:
        {
            PBTHX_CAPABILITIES Caps;

            if (!OutBuffer || OutLen < sizeof(BTHX_CAPABILITIES))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Caps = (PBTHX_CAPABILITIES)OutBuffer;
            RtlZeroMemory(Caps, sizeof(*Caps));
            Caps->MaxAclTransferInSize = BTMTK_MAX_ACL_IN;
            Caps->ScoSupport = ScoSupportNone;
            Information = sizeof(BTHX_CAPABILITIES);
            Status = STATUS_SUCCESS;
            break;
        }

        case IOCTL_BTHX_WRITE_HCI:
        {
            PBTHX_HCI_READ_WRITE_CONTEXT Context = (PBTHX_HCI_READ_WRITE_CONTEXT)InBuffer;
            UCHAR BtType;

            if (!Context ||
                InLen < FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data) ||
                Context->DataLen == 0 ||
                Context->DataLen > BTMTK_MAX_TX_PAYLOAD ||
                Context->DataLen > InLen - FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            if (Context->Type == HciPacketCommand)
                BtType = BTMTK_PKT_COMMAND;
            else if (Context->Type == HciPacketAclData)
                BtType = BTMTK_PKT_ACL;
            else
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Status = BtMtkEnqueueTxPacket(FdoExt, BtType, Context->Data, Context->DataLen, FALSE);
            if (NT_SUCCESS(Status) && OutBuffer && OutLen >= sizeof(ULONG))
            {
                *(PULONG)OutBuffer = Context->DataLen;
                Information = sizeof(ULONG);
            }
            break;
        }

        case IOCTL_BTHX_READ_HCI:
        {
            PBTMTK_RX_CHANNEL Channel;
            UCHAR PacketType;

            if (!InBuffer || InLen < sizeof(UCHAR) ||
                !OutBuffer || OutLen < FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data))
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            PacketType = *(PUCHAR)InBuffer;
            if (PacketType == HciPacketEvent)
                Channel = &FdoExt->RxChannels[BtMtkRxEvent];
            else if (PacketType == HciPacketAclData)
                Channel = &FdoExt->RxChannels[BtMtkRxAcl];
            else
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            /*
             * The IRP takes over the reference acquired above and may complete
             * at any time once queued, so pump under a reference of our own.
             */
            Status = IoAcquireRemoveLock(&FdoExt->RemoveLock, Channel);
            if (!NT_SUCCESS(Status))
            {
                Status = STATUS_DEVICE_REMOVED;
                break;
            }

            Status = IoCsqInsertIrpEx(&Channel->ReadCsq, Irp, NULL, NULL);
            if (NT_SUCCESS(Status))
                BtMtkPumpRxChannel(Channel);
            else
                BtMtkCompleteReadIrp(Channel, Irp, Status, 0);
            IoReleaseRemoveLock(&FdoExt->RemoveLock, Channel);

            /* IoCsqInsertIrpEx marks the IRP pending even when it rejects it */
            return STATUS_PENDING;
        }

        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

Complete:
    IoReleaseRemoveLock(&FdoExt->RemoveLock, Irp);
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
NTAPI
BtMtkAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PDEVICE_OBJECT Fdo;
    PBTMTK_FDO_EXT FdoExt;
    ULONG Index;
    NTSTATUS Status;

    Status = IoCreateDevice(DriverObject,
                            sizeof(BTMTK_FDO_EXT),
                            NULL,
                            FILE_DEVICE_BUS_EXTENDER,
                            FILE_DEVICE_SECURE_OPEN,
                            FALSE,
                            &Fdo);
    if (!NT_SUCCESS(Status))
    {
        BtmtkLog("AddDevice IoCreateDevice failed 0x%08lx", Status);
        return Status;
    }

    FdoExt = (PBTMTK_FDO_EXT)Fdo->DeviceExtension;
    RtlZeroMemory(FdoExt, sizeof(*FdoExt));
    FdoExt->Common.IsFdo = TRUE;
    FdoExt->Common.Self = Fdo;
    FdoExt->PhysicalDeviceObject = PhysicalDeviceObject;
    FdoExt->FunctionNumber = BTMTK_DEFAULT_FUNCTION;

    IoInitializeRemoveLock(&FdoExt->RemoveLock, BTMTK_TAG, 0, 0);
    KeInitializeEvent(&FdoExt->WorkerEvent, SynchronizationEvent, FALSE);
    KeInitializeSpinLock(&FdoExt->TxLock);
    InitializeListHead(&FdoExt->TxQueue);
    KeInitializeSpinLock(&FdoExt->WaitLock);
    KeInitializeEvent(&FdoExt->WaitEvent, NotificationEvent, FALSE);

    for (Index = 0; Index < BtMtkRxChannelCount; Index++)
    {
        PBTMTK_RX_CHANNEL Channel = &FdoExt->RxChannels[Index];

        Channel->FdoExt = FdoExt;
        KeInitializeSpinLock(&Channel->Lock);
        InitializeListHead(&Channel->ReadIrpList);
        InitializeListHead(&Channel->PacketList);
        Status = IoCsqInitializeEx(&Channel->ReadCsq,
                                   BtMtkCsqInsertIrpEx,
                                   BtMtkCsqRemoveIrp,
                                   BtMtkCsqPeekNextIrp,
                                   BtMtkCsqAcquireLock,
                                   BtMtkCsqReleaseLock,
                                   BtMtkCsqCompleteCanceledIrp);
        if (!NT_SUCCESS(Status))
        {
            IoDeleteDevice(Fdo);
            return Status;
        }
    }

    FdoExt->LowerDevice = IoAttachDeviceToDeviceStack(Fdo, PhysicalDeviceObject);
    if (!FdoExt->LowerDevice)
    {
        IoDeleteDevice(Fdo);
        return STATUS_NO_SUCH_DEVICE;
    }

    Fdo->Flags |= (FdoExt->LowerDevice->Flags & (DO_POWER_PAGABLE | DO_POWER_INRUSH));
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;

    BtmtkLog("AddDevice FDO=%p PDO=%p", Fdo, PhysicalDeviceObject);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
BtMtkUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    BtmtkLogCleanup();
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    KeInitializeSpinLock(&BtMtkPdoLock);

    DriverObject->DriverExtension->AddDevice = BtMtkAddDevice;
    DriverObject->DriverUnload = BtMtkUnload;

    DriverObject->MajorFunction[IRP_MJ_PNP] = BtMtkDispatchPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = BtMtkDispatchPower;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = BtMtkDispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = BtMtkDispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = BtMtkDispatchCleanup;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = BtMtkDispatchDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = BtMtkDispatchDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = BtMtkDispatchSystemControl;

    return STATUS_SUCCESS;
}
