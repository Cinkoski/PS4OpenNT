/*
 * PROJECT:     LiberNT SD/SDIO/eMMC Bus Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Card detect ISR, DPC, and worker (hotplug handling)
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "sdbus.h"

#define NDEBUG
#include <debug.h>

#define SDBUS_MAX_SDIO_CALLBACKS 7

/**
 * @brief SDHCI Interrupt Service Routine (ISR).
 *
 * Reads the SDHCI interrupt status register and handles card insertion,
 * card removal, and SDIO card interrupt events. Acknowledged events are
 * masked at the signal-enable level to prevent interrupt storms, and
 * the pending status is accumulated atomically for the DPC to consume.
 * Command/data completion interrupts are acknowledged, accumulated in
 * CommandInterruptStatus, and a DPC is queued to signal CommandEvent.
 *
 * @param[in] Interrupt      Pointer to the interrupt object (unused).
 * @param[in] ServiceContext  Pointer to the FDO_EXTENSION (ISR context).
 *
 * @return TRUE if the interrupt was claimed and handled, FALSE otherwise.
 */
BOOLEAN
NTAPI
SdBusInterruptService(
    _In_ PKINTERRUPT Interrupt,
    _In_ PVOID ServiceContext)
{
    PFDO_EXTENSION FdoExtension = (PFDO_EXTENSION)ServiceContext;
    ULONG IntStatus;
    ULONG CmdDataBits;
    ULONG DmaBit;
    ULONG CardBits;
    ULONG CardSignalEnable;

    UNREFERENCED_PARAMETER(Interrupt);

    if (FdoExtension->RegisterBase == NULL)
    {
        return FALSE;
    }

    if (FdoExtension->Common.DeviceState != SdBusDeviceStateStarted)
    {
        return FALSE;
    }

    IntStatus = SdBusReadReg32(FdoExtension, SDHCI_INT_STATUS);

    if (IntStatus == 0 || IntStatus == 0xFFFFFFFF)
    {
        return FALSE;
    }

    CmdDataBits = IntStatus & (SDHCI_INT_CMD_COMPLETE |
                               SDHCI_INT_XFER_COMPLETE |
                               SDHCI_INT_BUFFER_READ_READY |
                               SDHCI_INT_BUFFER_WRITE_READY |
                               SDHCI_INT_ERROR |
                               SDHCI_INT_ERROR_MASK);

    DmaBit = IntStatus & SDHCI_INT_DMA;

    CardSignalEnable = SdBusReadReg32(FdoExtension, SDHCI_INT_SIGNAL_ENABLE);
    CardBits = IntStatus & CardSignalEnable & (SDHCI_INT_CARD_INSERTION |
                                               SDHCI_INT_CARD_REMOVAL |
                                               SDHCI_INT_CARD_INTERRUPT);

    if ((CmdDataBits | DmaBit | CardBits) == 0)
    {
        return FALSE;
    }

    if (CmdDataBits)
    {
        SdBusWriteReg32(FdoExtension, SDHCI_INT_STATUS, CmdDataBits);
        InterlockedOr(&FdoExtension->CommandInterruptStatus, (LONG)CmdDataBits);
        KeInsertQueueDpc(&FdoExtension->CommandDpc, NULL, NULL);
    }

    if (DmaBit)
    {
        ULONG NextAddr = SdBusReadReg32(FdoExtension, SDHCI_SDMA_ADDRESS);
        SdBusWriteReg32(FdoExtension, SDHCI_INT_STATUS, SDHCI_INT_DMA);
        SdBusWriteReg32(FdoExtension, SDHCI_SDMA_ADDRESS, NextAddr);
    }

    if (CardBits)
    {
        SdBusWriteReg32(FdoExtension, SDHCI_INT_STATUS, CardBits);

        if (CardBits & (SDHCI_INT_CARD_INSERTION | SDHCI_INT_CARD_REMOVAL))
        {
            ULONG SignalEnable;
            SignalEnable = SdBusReadReg32(FdoExtension, SDHCI_INT_SIGNAL_ENABLE);
            SignalEnable &= ~(SDHCI_INT_CARD_INSERTION | SDHCI_INT_CARD_REMOVAL);
            SdBusWriteReg32(FdoExtension, SDHCI_INT_SIGNAL_ENABLE, SignalEnable);
        }

        if (CardBits & SDHCI_INT_CARD_INTERRUPT)
        {
            ULONG SignalEnable;
            ULONG StatusEnable;
            StatusEnable = SdBusReadReg32(FdoExtension, SDHCI_INT_STATUS_ENABLE);
            StatusEnable &= ~SDHCI_INT_CARD_INTERRUPT;
            SdBusWriteReg32(FdoExtension, SDHCI_INT_STATUS_ENABLE, StatusEnable);
            SignalEnable = SdBusReadReg32(FdoExtension, SDHCI_INT_SIGNAL_ENABLE);
            SignalEnable &= ~SDHCI_INT_CARD_INTERRUPT;
            SdBusWriteReg32(FdoExtension, SDHCI_INT_SIGNAL_ENABLE, SignalEnable);
        }

        InterlockedOr((volatile LONG *)&FdoExtension->PendingInterruptStatus,
                      (LONG)CardBits);
        KeInsertQueueDpc(&FdoExtension->CardDetectDpc, NULL, NULL);
    }

    return TRUE;
}

/**
 * @brief Periodic DPC that stands in for the ISR on hosts without an interrupt.
 */
VOID
NTAPI
SdBusPollDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PFDO_EXTENSION FdoExtension = (PFDO_EXTENSION)DeferredContext;
    ULONG IntStatus;
    ULONG CardBits;
    ULONG SignalEnable;
    ULONG StatusEnable;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    if (FdoExtension == NULL ||
        FdoExtension->RegisterBase == NULL ||
        !FdoExtension->PollActive ||
        FdoExtension->Common.DeviceState != SdBusDeviceStateStarted)
    {
        return;
    }

    KeAcquireSpinLockAtDpcLevel(&FdoExtension->PollLock);

    if (!FdoExtension->PollActive || FdoExtension->RegisterBase == NULL)
    {
        KeReleaseSpinLockFromDpcLevel(&FdoExtension->PollLock);
        return;
    }

    IntStatus = SdBusReadReg32(FdoExtension, SDHCI_INT_STATUS);
    if (IntStatus == 0 || IntStatus == 0xFFFFFFFF)
    {
        KeReleaseSpinLockFromDpcLevel(&FdoExtension->PollLock);
        return;
    }

    if (IntStatus & SDHCI_INT_DMA)
    {
        ULONG NextAddr = SdBusReadReg32(FdoExtension, SDHCI_SDMA_ADDRESS);
        SdBusWriteReg32(FdoExtension, SDHCI_INT_STATUS, SDHCI_INT_DMA);
        SdBusWriteReg32(FdoExtension, SDHCI_SDMA_ADDRESS, NextAddr);
    }

    SignalEnable = SdBusReadReg32(FdoExtension, SDHCI_INT_SIGNAL_ENABLE);
    CardBits = IntStatus & SignalEnable & (SDHCI_INT_CARD_INSERTION |
                                           SDHCI_INT_CARD_REMOVAL |
                                           SDHCI_INT_CARD_INTERRUPT);
    if (CardBits == 0)
    {
        KeReleaseSpinLockFromDpcLevel(&FdoExtension->PollLock);
        return;
    }

    SdBusWriteReg32(FdoExtension, SDHCI_INT_STATUS, CardBits);

    if (CardBits & (SDHCI_INT_CARD_INSERTION | SDHCI_INT_CARD_REMOVAL))
        SignalEnable &= ~(SDHCI_INT_CARD_INSERTION | SDHCI_INT_CARD_REMOVAL);

    if (CardBits & SDHCI_INT_CARD_INTERRUPT)
    {
        StatusEnable = SdBusReadReg32(FdoExtension, SDHCI_INT_STATUS_ENABLE);
        StatusEnable &= ~SDHCI_INT_CARD_INTERRUPT;
        SdBusWriteReg32(FdoExtension, SDHCI_INT_STATUS_ENABLE, StatusEnable);
        SignalEnable &= ~SDHCI_INT_CARD_INTERRUPT;
    }

    SdBusWriteReg32(FdoExtension, SDHCI_INT_SIGNAL_ENABLE, SignalEnable);
    KeReleaseSpinLockFromDpcLevel(&FdoExtension->PollLock);

    InterlockedOr((volatile LONG *)&FdoExtension->PendingInterruptStatus,
                  (LONG)CardBits);
    KeInsertQueueDpc(&FdoExtension->CardDetectDpc, NULL, NULL);
}

#define SDBUS_POLL_INTERVAL_MS 10

VOID
SdBusStartInterruptPolling(
    _In_ PFDO_EXTENSION FdoExtension)
{
    LARGE_INTEGER DueTime;

    if (FdoExtension->PollActive)
        return;

    FdoExtension->PollActive = TRUE;
    DueTime.QuadPart = -10000LL * SDBUS_POLL_INTERVAL_MS;
    KeSetTimerEx(&FdoExtension->PollTimer,
                 DueTime,
                 SDBUS_POLL_INTERVAL_MS,
                 &FdoExtension->PollDpc);
    DPRINT1("SdBus: no interrupt, card events polled every %u ms\n",
            SDBUS_POLL_INTERVAL_MS);
}

VOID
SdBusStopInterruptPolling(
    _In_ PFDO_EXTENSION FdoExtension)
{
    if (!FdoExtension->PollActive)
        return;

    FdoExtension->PollActive = FALSE;
    KeCancelTimer(&FdoExtension->PollTimer);
    KeRemoveQueueDpc(&FdoExtension->PollDpc);
    KeFlushQueuedDpcs();
}

/**
 * @brief Create a child PDO for a newly detected SD card.
 *
 * Must be called at PASSIVE_LEVEL. Creates the device object, initializes
 * the PDO extension with default state, sets up the remove lock, and
 * configures the device for direct I/O.
 *
 * @param[in]  FdoExtension     Pointer to the parent FDO device extension.
 * @param[out] OutPdoExtension  Receives a pointer to the new PDO extension on success,
 *                               or NULL on failure.
 *
 * @return STATUS_SUCCESS on success, or an NTSTATUS error code.
 */
static NTSTATUS
SdBusCreateChildPdo(
    _In_ PFDO_EXTENSION FdoExtension,
    _Out_ PPDO_EXTENSION *OutPdoExtension)
{
    PDEVICE_OBJECT Pdo;
    PPDO_EXTENSION PdoExtension;
    NTSTATUS Status;

    Status = IoCreateDevice(FdoExtension->Common.Self->DriverObject,
                            sizeof(PDO_EXTENSION),
                            NULL,
                            FILE_DEVICE_MASS_STORAGE,
                            FILE_AUTOGENERATED_DEVICE_NAME,
                            FALSE,
                            &Pdo);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SdBusCreateChildPdo: IoCreateDevice failed (0x%08lx)\n", Status);
        *OutPdoExtension = NULL;
        return Status;
    }

    PdoExtension = (PPDO_EXTENSION)Pdo->DeviceExtension;
    RtlZeroMemory(PdoExtension, sizeof(PDO_EXTENSION));

    PdoExtension->Common.Self = Pdo;
    PdoExtension->Common.IsFdo = FALSE;
    PdoExtension->Common.DeviceState = SdBusDeviceStateStopped;
    PdoExtension->Common.DevicePowerState = PowerDeviceD0;

    PdoExtension->FdoExtension = FdoExtension;
    PdoExtension->Present = TRUE;
    PdoExtension->ReportedMissing = FALSE;
    PdoExtension->Started = FALSE;
    InitializeListHead(&PdoExtension->ListEntry);
    IoInitializeRemoveLock(&PdoExtension->RemoveLock, TAG_SDBUS, 0, 0);

    /* Inherit the parent's base power-pageability policy. */
    Pdo->Flags |= DO_DIRECT_IO;
    if (FdoExtension->Common.PowerPagable)
    {
        Pdo->Flags |= DO_POWER_PAGABLE;
    }
    SdBusInitializeDeviceUsage(&PdoExtension->Common,
                               FdoExtension->Common.PowerPagable);
    Pdo->Flags &= ~DO_DEVICE_INITIALIZING;

    *OutPdoExtension = PdoExtension;
    return STATUS_SUCCESS;
}

NTSTATUS
SdBusEnumerateInsertedCard(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ BOOLEAN NotifyPnp,
    _In_ BOOLEAN Debounce)
{
    ULONG PresentState;
    PPDO_EXTENSION NewPdo = NULL;
    BOOLEAN CardAlreadyEnumerated = FALSE;
    PLIST_ENTRY Entry;
    PPDO_EXTENSION ExistingPdo;
    ULONG CurrentGeneration;
    KIRQL OldIrql;
    LARGE_INTEGER Delay;
    NTSTATUS Status;

    CurrentGeneration = (ULONG)InterlockedIncrement(
        &FdoExtension->InsertionGeneration);

    if (Debounce)
    {
        Delay.QuadPart = -(50LL * 10000LL);
        KeDelayExecutionThread(KernelMode, FALSE, &Delay);
    }

    /* The BCM2835 SDHost has no present-state register; its boot card is always inserted */
    if (FdoExtension->HostType == SdBusHostSdhci)
    {
        PresentState = SdBusReadReg32(FdoExtension, SDHCI_PRESENT_STATE);
        if (!(PresentState & SDHCI_PS_CARD_INSERTED))
        {
            DPRINT1("SdBusEnumerateInsertedCard: insert bounced, card gone "
                    "(gen=%lu)\n", CurrentGeneration);
            return STATUS_NO_MEDIA_IN_DEVICE;
        }

        {
            ULONG StableTimeout = 100;
            while (StableTimeout > 0)
            {
                PresentState = SdBusReadReg32(FdoExtension, SDHCI_PRESENT_STATE);
                if (PresentState & SDHCI_PS_CARD_STATE_STABLE)
                {
                    break;
                }

                Delay.QuadPart = -10000;
                KeDelayExecutionThread(KernelMode, FALSE, &Delay);
                StableTimeout--;
            }
        }
    }

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    for (Entry = FdoExtension->ChildPdoList.Flink;
         Entry != &FdoExtension->ChildPdoList;
         Entry = Entry->Flink)
    {
        ExistingPdo = CONTAINING_RECORD(Entry, PDO_EXTENSION, ListEntry);
        if (ExistingPdo->Present)
        {
            CardAlreadyEnumerated = TRUE;
            break;
        }
    }
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (CardAlreadyEnumerated)
    {
        return STATUS_SUCCESS;
    }

    Status = SdBusCreateChildPdo(FdoExtension, &NewPdo);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    NewPdo->InsertionGeneration = CurrentGeneration;

    Status = SdBusEnumerateCard(FdoExtension, NewPdo, FALSE);
    if (Status == STATUS_SD_RETRY_NO_UHS)
    {
        DPRINT1("SdBusEnumerateInsertedCard: voltage switch aborted; "
                "retrying enumeration at 3.3V without UHS\n");
        Status = SdBusEnumerateCard(FdoExtension, NewPdo, TRUE);
    }

    if (!NT_SUCCESS(Status))
    {
        /* A slot without card detect reports an empty slot as no card answering */
        if (Status != STATUS_SD_CARD_NOT_DETECTED)
        {
            DPRINT1("SdBusEnumerateInsertedCard: card enumeration failed "
                    "(0x%08lx)\n", Status);
        }
        IoDeleteDevice(NewPdo->Common.Self);
        return Status;
    }

    /* A pure-SDIO card exposes only its function PDOs to PnP. */
    NewPdo->IsInternalSdioHost = (NewPdo->CardType == SdCardTypeSdio);

    Status = SdBusSetTransferClock(FdoExtension, NewPdo);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("SdBusEnumerateInsertedCard: clock raise failed "
                "(0x%08lx), continuing at init speed\n", Status);
    }

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    InsertTailList(&FdoExtension->ChildPdoList, &NewPdo->ListEntry);
    FdoExtension->ChildPdoCount++;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
    InterlockedIncrement(&FdoExtension->MediaChangeCount);

    if (NotifyPnp)
    {
        IoInvalidateDeviceRelations(FdoExtension->PhysicalDevice, BusRelations);
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Work item callback for card detect events at PASSIVE_LEVEL.
 *
 * Atomically reads and clears the pending interrupt status accumulated by
 * the ISR. Processes card insertion (creates PDO, enumerates the card,
 * notifies PnP), card removal (marks PDOs absent, notifies PnP), and
 * SDIO card interrupts (invokes the function driver callback). Re-enables
 * card-detect interrupt signals and frees the work item before returning.
 *
 * @param[in] DeviceObject  Pointer to the FDO device object.
 * @param[in] Context       Pointer to the IO_WORKITEM (freed on return).
 */
static VOID
NTAPI
SdBusCardDetectWorker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    PFDO_EXTENSION FdoExtension;
    PIO_WORKITEM WorkItem = (PIO_WORKITEM)Context;
    ULONG PendingStatus;
    KIRQL OldIrql;

    if (DeviceObject == NULL || WorkItem == NULL)
    {
        return;
    }
    FdoExtension = (PFDO_EXTENSION)DeviceObject->DeviceExtension;
    if (FdoExtension == NULL)
    {
        IoFreeWorkItem(WorkItem);
        return;
    }

    /* Atomically read and clear pending interrupt status */
    PendingStatus = (ULONG)InterlockedExchange(
        (volatile LONG *)&FdoExtension->PendingInterruptStatus, 0);

    /*
     * Handle card removal before insertion when both edges were latched. A
     * quick remove/reinsert otherwise leaves the old generation present, so
     * the insertion path mistakes it for an already-enumerated card.
     */
    if (PendingStatus & SDHCI_INT_CARD_REMOVAL)
    {
        PLIST_ENTRY Entry;
        PPDO_EXTENSION PdoExtension;
        BOOLEAN MediaChanged = FALSE;

        /* Mark all child PDOs as absent */
        KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);

        for (Entry = FdoExtension->ChildPdoList.Flink;
             Entry != &FdoExtension->ChildPdoList;
             Entry = Entry->Flink)
        {
            PdoExtension = CONTAINING_RECORD(Entry, PDO_EXTENSION, ListEntry);
            if (PdoExtension->Present)
            {
                MediaChanged = TRUE;
            }
            PdoExtension->Present = FALSE;
            PdoExtension->ReportedMissing = TRUE;
        }

        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        SdBusDeleteMissingInternalSdioHosts(FdoExtension);

        if (MediaChanged)
        {
            InterlockedIncrement(&FdoExtension->MediaChangeCount);
        }

        /* Notify PnP manager */
        IoInvalidateDeviceRelations(FdoExtension->PhysicalDevice,
                                    BusRelations);
    }

    /*
     * Handle card insertion (at PASSIVE_LEVEL -- safe for IoCreateDevice,
     * card enumeration with KeDelayExecutionThread, etc.). Also re-enumerate
     * when removal was the only latched edge but the socket is present again;
     * some controllers coalesce a rapid remove/reinsert transition.
     */
    if ((PendingStatus & SDHCI_INT_CARD_INSERTION) ||
        ((PendingStatus & SDHCI_INT_CARD_REMOVAL) &&
         (SdBusReadReg32(FdoExtension, SDHCI_PRESENT_STATE) &
          SDHCI_PS_CARD_INSERTED)))
    {
        (VOID)SdBusEnumerateInsertedCard(FdoExtension, TRUE, TRUE);
    }

    /*
     * Handle SDIO card interrupt — read CCCR_INT (0x05) at PASSIVE_LEVEL so
     * multi-function SDIO cards dispatch ONLY to functions with INTx set,
     * keeping PendingSdioAcks equal to the exact number of dispatched
     * callbacks so no function can starve another.
     */
    if (PendingStatus & SDHCI_INT_CARD_INTERRUPT)
    {
        PLIST_ENTRY Entry;
        PPDO_EXTENSION PdoExtension;
        PSDBUS_INTERFACE_CONTEXT InterfaceContext;
        SDBUS_ACTIVE_CALLBACK Callbacks[SDBUS_MAX_SDIO_CALLBACKS];
        ULONG CallbackCount = 0;
        ULONG CallbackIndex;
        BOOLEAN HasRegisteredChild = FALSE;
        BOOLEAN IntPendingValid = FALSE;
        BOOLEAN Fallback;
        UCHAR IntPending = 0;

        KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
        for (Entry = FdoExtension->ChildPdoList.Flink;
             Entry != &FdoExtension->ChildPdoList;
             Entry = Entry->Flink)
        {
            PdoExtension = CONTAINING_RECORD(Entry, PDO_EXTENSION, ListEntry);
            if (PdoExtension->Present &&
                PdoExtension->CardInterruptForwardEnabled &&
                PdoExtension->CallbackRoutine != NULL &&
                PdoExtension->CallbackInterfaceContext != NULL &&
                PdoExtension->FunctionNumber >= 1 &&
                PdoExtension->FunctionNumber <= 7)
            {
                HasRegisteredChild = TRUE;
                break;
            }
        }
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

        if (HasRegisteredChild &&
            NT_SUCCESS(SdBusAcquireRequestAdmission(FdoExtension)))
        {
            ExAcquireFastMutex(&FdoExtension->CommandMutex);
            if (FdoExtension->Common.DeviceState == SdBusDeviceStateStarted &&
                FdoExtension->RegisterBase != NULL)
            {
                if (NT_SUCCESS(SdBusSdioCmd52(FdoExtension,
                                              0,
                                              FALSE,
                                              FALSE,
                                              SDIO_CCCR_INT_PENDING,
                                              0,
                                              &IntPending)))
                {
                    IntPending &= 0xFE; /* Bits 1..7 correspond to INT1..INT7 */
                    IntPendingValid = TRUE;
                }
            }
            ExReleaseFastMutex(&FdoExtension->CommandMutex);
            SdBusReleaseRequestAdmission(FdoExtension);
        }

        Fallback = !IntPendingValid;

        KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
        for (Entry = FdoExtension->ChildPdoList.Flink;
             Entry != &FdoExtension->ChildPdoList;
             Entry = Entry->Flink)
        {
            PdoExtension = CONTAINING_RECORD(Entry, PDO_EXTENSION, ListEntry);
            InterfaceContext = (PSDBUS_INTERFACE_CONTEXT)
                PdoExtension->CallbackInterfaceContext;
            if (!PdoExtension->Present ||
                !PdoExtension->CardInterruptForwardEnabled ||
                PdoExtension->CallbackRoutine == NULL ||
                InterfaceContext == NULL ||
                PdoExtension->FunctionNumber == 0 ||
                PdoExtension->FunctionNumber > 7)
            {
                continue;
            }

            if (!Fallback &&
                (IntPending & (1U << PdoExtension->FunctionNumber)) == 0)
            {
                continue;
            }

            if (CallbackCount >= SDBUS_MAX_SDIO_CALLBACKS)
            {
                break;
            }

            if (InterlockedCompareExchange(&InterfaceContext->InterruptOutstanding,
                                           0,
                                           0) != 0)
            {
                continue;
            }

            InterlockedExchange(&InterfaceContext->InterruptOutstanding, 1);
            InterlockedIncrement(&FdoExtension->PendingSdioAcks);

            Callbacks[CallbackCount].Routine = PdoExtension->CallbackRoutine;
            Callbacks[CallbackCount].Context = PdoExtension->CallbackContext;
            Callbacks[CallbackCount].CallbackAtDpcLevel =
                PdoExtension->CallbackAtDpcLevel;
            SdBusBeginCallbackLocked(InterfaceContext,
                                     &Callbacks[CallbackCount]);
            CallbackCount++;
        }
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

        if (CallbackCount == 0)
        {
            SdBusRefreshCardInterrupt(FdoExtension);
        }
        else
        {
            for (CallbackIndex = 0; CallbackIndex < CallbackCount; CallbackIndex++)
            {
                if (Callbacks[CallbackIndex].CallbackAtDpcLevel)
                {
                    KIRQL CallbackIrql;

                    KeRaiseIrql(DISPATCH_LEVEL, &CallbackIrql);
                    Callbacks[CallbackIndex].Routine(
                        Callbacks[CallbackIndex].Context,
                        SDBUS_INTTYPE_DEVICE);
                    KeLowerIrql(CallbackIrql);
                }
                else
                {
                    Callbacks[CallbackIndex].Routine(
                        Callbacks[CallbackIndex].Context,
                        SDBUS_INTTYPE_DEVICE);
                }
                SdBusEndCallback(FdoExtension, &Callbacks[CallbackIndex]);
            }
        }
    }

    /* Re-enable card detect interrupt signals */
    SdBusUpdateInterruptSignalEnable(FdoExtension,
                                     SDHCI_INT_CARD_INSERTION |
                                     SDHCI_INT_CARD_REMOVAL,
                                     0);

    IoReleaseRemoveLock(&FdoExtension->RemoveLock, WorkItem);
    IoFreeWorkItem(WorkItem);
}

/**
 * @brief Command/data completion DPC.
 *
 * Runs at DISPATCH_LEVEL after the ISR queues it. Signals CommandEvent
 * to wake the thread waiting in SdBusWaitForInterrupt.
 */
VOID
NTAPI
SdBusCommandCompletionDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PFDO_EXTENSION FdoExtension = (PFDO_EXTENSION)DeferredContext;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);

    KeSetEvent(&FdoExtension->CommandEvent, IO_DISK_INCREMENT, FALSE);
}

/**
 * @brief Card detect DPC that queues a work item at PASSIVE_LEVEL.
 *
 * Allocates an IO_WORKITEM and queues SdBusCardDetectWorker on the
 * delayed work queue, or on the critical one for a lone SDIO interrupt.
 * Card enumeration requires PASSIVE_LEVEL for
 * IoCreateDevice, KeDelayExecutionThread, and IoInvalidateDeviceRelations.
 * If allocation fails, re-enables card-detect interrupt signals so future
 * events are not lost.
 *
 * @param[in] Dpc              Pointer to the DPC object (unused).
 * @param[in] DeferredContext   Pointer to the FDO_EXTENSION.
 * @param[in] SystemArgument1  System-supplied argument (unused).
 * @param[in] SystemArgument2  System-supplied argument (unused).
 */
VOID
NTAPI
SdBusCardDetectDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PFDO_EXTENSION FdoExtension = (PFDO_EXTENSION)DeferredContext;
    PIO_WORKITEM WorkItem;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);

    if (FdoExtension == NULL)
    {
        return;
    }

    if (FdoExtension->Common.DeviceState != SdBusDeviceStateStarted)
    {
        return;
    }


    if (!(FdoExtension->PendingInterruptStatus &
          (SDHCI_INT_CARD_INSERTION | SDHCI_INT_CARD_REMOVAL |
           SDHCI_INT_CARD_INTERRUPT)))
    {
        return;
    }

    WorkItem = IoAllocateWorkItem(FdoExtension->Common.Self);
    if (WorkItem == NULL)
    {
        PLIST_ENTRY Entry;
        PPDO_EXTENSION PdoExtension;
        PSDBUS_INTERFACE_CONTEXT InterfaceContext;
        KIRQL OldIrql;

        DPRINT1("SdBusCardDetectDpc: Failed to allocate work item\n");
        KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
        for (Entry = FdoExtension->ChildPdoList.Flink;
             Entry != &FdoExtension->ChildPdoList;
             Entry = Entry->Flink)
        {
            PdoExtension = CONTAINING_RECORD(Entry, PDO_EXTENSION, ListEntry);
            InterfaceContext = (PSDBUS_INTERFACE_CONTEXT)
                PdoExtension->CallbackInterfaceContext;
            if (InterfaceContext != NULL &&
                !PdoExtension->CallbackAtDpcLevel &&
                InterlockedExchange(&InterfaceContext->InterruptOutstanding, 0) != 0)
            {
                InterlockedDecrement(&FdoExtension->PendingSdioAcks);
            }
        }
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

        InterlockedAnd((volatile LONG *)&FdoExtension->PendingInterruptStatus,
                       ~(LONG)SDHCI_INT_CARD_INTERRUPT);
        SdBusUpdateInterruptSignalEnable(FdoExtension,
                                         SDHCI_INT_CARD_INSERTION |
                                         SDHCI_INT_CARD_REMOVAL,
                                         0);
        SdBusRefreshCardInterrupt(FdoExtension);
        return;
    }

    Status = IoAcquireRemoveLock(&FdoExtension->RemoveLock, WorkItem);
    if (!NT_SUCCESS(Status))
    {
        IoFreeWorkItem(WorkItem);
        return;
    }

    /* Enumerating a card takes long and can wait. An SDIO interrupt is short
     * and must not queue behind unrelated delayed work. */
    IoQueueWorkItem(WorkItem,
                    SdBusCardDetectWorker,
                    (FdoExtension->PendingInterruptStatus &
                     (SDHCI_INT_CARD_INSERTION | SDHCI_INT_CARD_REMOVAL)) ?
                        DelayedWorkQueue : CriticalWorkQueue,
                    WorkItem);
}
