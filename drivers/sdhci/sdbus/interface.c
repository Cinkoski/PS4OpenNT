/*
 * PROJECT:     LiberNT SD/SDIO/eMMC Bus Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     SDBUS_INTERFACE_STANDARD implementation
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include "sdbus.h"

#define NDEBUG
#include <debug.h>

static BOOLEAN
SdBusHasInterruptCallbackLocked(
    _In_ PFDO_EXTENSION FdoExtension)
{
    PLIST_ENTRY Entry;
    PPDO_EXTENSION PdoExtension;

    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);

    for (Entry = FdoExtension->ChildPdoList.Flink;
         Entry != &FdoExtension->ChildPdoList;
         Entry = Entry->Flink)
    {
        PdoExtension = CONTAINING_RECORD(Entry, PDO_EXTENSION, ListEntry);
        if (PdoExtension->Present &&
            PdoExtension->CardInterruptForwardEnabled &&
            PdoExtension->CallbackRoutine != NULL)
        {
            return TRUE;
        }
    }

    return FALSE;
}

static VOID
SdBusUpdateCardInterruptLocked(
    _In_ PFDO_EXTENSION FdoExtension)
{
    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);

    if (SdBusHasInterruptCallbackLocked(FdoExtension) &&
        InterlockedCompareExchange(&FdoExtension->PendingSdioAcks, 0, 0) == 0)
    {
        SdBusUpdateInterruptSignalEnable(FdoExtension,
                                         SDHCI_INT_CARD_INTERRUPT,
                                         0);
    }
    else
    {
        SdBusUpdateInterruptSignalEnable(FdoExtension,
                                         0,
                                         SDHCI_INT_CARD_INTERRUPT);
    }
}

VOID
SdBusRefreshCardInterrupt(
    _In_ PFDO_EXTENSION FdoExtension)
{
    KIRQL OldIrql;

    if (FdoExtension == NULL)
    {
        return;
    }

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    SdBusUpdateCardInterruptLocked(FdoExtension);
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
}

/**
 * @brief Record a callback as running. The FDO Lock must be held, so that an
 *        unregistration either prevents the callback or sees and awaits it.
 */
VOID
SdBusBeginCallbackLocked(
    _In_ PSDBUS_INTERFACE_CONTEXT InterfaceContext,
    _Out_ PSDBUS_ACTIVE_CALLBACK Callback)
{
    Callback->InterfaceContext = InterfaceContext;
    Callback->Thread = PsGetCurrentThread();
    KeClearEvent(&InterfaceContext->CallbacksIdle);
    InsertTailList(&InterfaceContext->ActiveCallbacks, &Callback->ListEntry);
}

/**
 * @brief Free an interface context that has no references and no callbacks.
 */
static VOID
SdBusFreeInterfaceContext(
    _In_ PSDBUS_INTERFACE_CONTEXT InterfaceContext)
{
    PDEVICE_OBJECT TargetObject = InterfaceContext->TargetObject;
    PDEVICE_OBJECT PdoDeviceObject = InterfaceContext->PdoDeviceObject;
    PDEVICE_OBJECT FdoDeviceObject = InterfaceContext->FdoDeviceObject;

    ExFreePoolWithTag(InterfaceContext, TAG_SDBUS);
    if (TargetObject != NULL)
    {
        ObDereferenceObject(TargetObject);
    }
    ObDereferenceObject(PdoDeviceObject);
    ObDereferenceObject(FdoDeviceObject);
}

VOID
SdBusEndCallback(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ PSDBUS_ACTIVE_CALLBACK Callback)
{
    PSDBUS_INTERFACE_CONTEXT InterfaceContext = Callback->InterfaceContext;
    BOOLEAN FreeContext = FALSE;
    KIRQL OldIrql;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    RemoveEntryList(&Callback->ListEntry);
    if (IsListEmpty(&InterfaceContext->ActiveCallbacks))
    {
        FreeContext = InterfaceContext->FreeWhenIdle;
        KeSetEvent(&InterfaceContext->CallbacksIdle, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (FreeContext)
    {
        SdBusFreeInterfaceContext(InterfaceContext);
    }
}

/**
 * @brief Wait until no callback of this interface is running.
 *
 * The caller must already have unregistered the callback. A callback cannot
 * wait for itself and DISPATCH_LEVEL callers cannot wait at all; both get FALSE.
 *
 * @return TRUE if no callback is running any more.
 */
static BOOLEAN
SdBusWaitForCallbacks(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ PSDBUS_INTERFACE_CONTEXT InterfaceContext)
{
    PLIST_ENTRY Entry;
    BOOLEAN Idle;
    BOOLEAN CanWait = KeGetCurrentIrql() <= APC_LEVEL;
    KIRQL OldIrql;

    for (;;)
    {
        KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
        Idle = IsListEmpty(&InterfaceContext->ActiveCallbacks);
        for (Entry = InterfaceContext->ActiveCallbacks.Flink;
             Entry != &InterfaceContext->ActiveCallbacks;
             Entry = Entry->Flink)
        {
            if (CONTAINING_RECORD(Entry, SDBUS_ACTIVE_CALLBACK,
                                  ListEntry)->Thread == PsGetCurrentThread())
            {
                CanWait = FALSE;
            }
        }
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

        /* Taking the lock again after the wait also ensures that
         * SdBusEndCallback no longer touches the context. */
        if (Idle || !CanWait)
        {
            return Idle;
        }

        KeWaitForSingleObject(&InterfaceContext->CallbacksIdle,
                              Executive,
                              KernelMode,
                              FALSE,
                              NULL);
    }
}

static BOOLEAN
SdBusReferenceInterfaceContext(
    _In_ PSDBUS_INTERFACE_CONTEXT InterfaceContext)
{
    LONG ReferenceCount;

    if (InterfaceContext == NULL || InterfaceContext->PdoExtension == NULL)
    {
        return FALSE;
    }

    ReferenceCount = InterlockedCompareExchange(&InterfaceContext->ReferenceCount,
                                                0,
                                                0);
    while (ReferenceCount > 0)
    {
        LONG PreviousCount;

        if (ReferenceCount == MAXLONG)
        {
            return FALSE;
        }

        PreviousCount = InterlockedCompareExchange(
            &InterfaceContext->ReferenceCount,
            ReferenceCount + 1,
            ReferenceCount);
        if (PreviousCount == ReferenceCount)
        {
            return TRUE;
        }
        ReferenceCount = PreviousCount;
    }

    return FALSE;
}

/**
 * @brief Increment the SD bus interface reference count.
 *
 * @param[in] Context  Pointer to the SDBUS_INTERFACE_CONTEXT for this interface instance.
 */
VOID
NTAPI
SdBusInterfaceReference(
    _In_ PVOID Context)
{
    PSDBUS_INTERFACE_CONTEXT InterfaceContext;

    InterfaceContext = (PSDBUS_INTERFACE_CONTEXT)Context;
    (VOID)SdBusReferenceInterfaceContext(InterfaceContext);
}

/**
 * @brief Decrement the SD bus interface reference count.
 *
 * Frees the interface context allocation when the last reference is released,
 * after waiting for card interrupt callbacks that are still running.
 *
 * @param[in] Context  Pointer to the SDBUS_INTERFACE_CONTEXT for this interface instance.
 */
VOID
NTAPI
SdBusInterfaceDereference(
    _In_ PVOID Context)
{
    PSDBUS_INTERFACE_CONTEXT InterfaceContext;
    PPDO_EXTENSION PdoExtension;
    PFDO_EXTENSION FdoExtension;
    LONG NewCount;
    KIRQL OldIrql;

    InterfaceContext = (PSDBUS_INTERFACE_CONTEXT)Context;
    if (InterfaceContext == NULL || InterfaceContext->PdoExtension == NULL)
    {
        return;
    }

    PdoExtension = InterfaceContext->PdoExtension;
    NewCount = InterlockedDecrement(&InterfaceContext->ReferenceCount);

    if (NewCount == 0)
    {
        FdoExtension = PdoExtension->FdoExtension;
        if (FdoExtension != NULL)
        {
            if (InterfaceContext->DeviceGeneratesInterrupts &&
                PdoExtension->Present && PdoExtension->Started &&
                KeGetCurrentIrql() <= APC_LEVEL)
            {
                (VOID)SdBusSetSdioInterruptEnableAdmitted(PdoExtension, FALSE);
            }

            KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
            if (PdoExtension->InitializedInterfaceContext == InterfaceContext)
            {
                PdoExtension->InitializedInterfaceContext = NULL;
                InterlockedExchange(&PdoExtension->ManageIoEnable, 0);
                InterlockedExchange(&PdoExtension->SdioEnablePending, 0);
            }
            if (PdoExtension->CallbackInterfaceContext == InterfaceContext)
            {
                PdoExtension->CallbackRoutine = NULL;
                PdoExtension->CallbackContext = NULL;
                PdoExtension->CallbackInterfaceContext = NULL;
                PdoExtension->CallbackAtDpcLevel = FALSE;
                PdoExtension->CardInterruptForwardEnabled = FALSE;
            }
            InterfaceContext->Initialized = FALSE;
            if (InterlockedExchange(&InterfaceContext->InterruptOutstanding, 0) != 0)
            {
                InterlockedDecrement(&FdoExtension->PendingSdioAcks);
            }
            SdBusUpdateCardInterruptLocked(FdoExtension);
            KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

            /*
             * The caller may free its callback context or unload once this
             * returns, so running callbacks must finish first. If waiting is
             * impossible, the last callback frees the interface context.
             */
            if (!SdBusWaitForCallbacks(FdoExtension, InterfaceContext))
            {
                BOOLEAN Deferred = FALSE;

                KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
                if (!IsListEmpty(&InterfaceContext->ActiveCallbacks))
                {
                    InterfaceContext->FreeWhenIdle = TRUE;
                    Deferred = TRUE;
                }
                KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
                if (Deferred)
                {
                    return;
                }
            }
        }

        SdBusFreeInterfaceContext(InterfaceContext);
    }
}

/**
 * @brief Initialize the SD bus interface with function driver callback parameters.
 *
 * Stores the callback routine, context, target block size, and interrupt
 * generation flag from the function driver. Also stores the callback in the
 * PDO extension for ISR dispatch. Enables SDIO card interrupt signal
 * delivery if the device generates interrupts.
 *
 * @param[in] Context              Pointer to the SDBUS_INTERFACE_CONTEXT for this instance.
 * @param[in] InterfaceParameters  Pointer to SDBUS_INTERFACE_PARAMETERS from the function driver.
 *
 * @return STATUS_SUCCESS on success, or STATUS_INVALID_PARAMETER.
 */
NTSTATUS
NTAPI
SdBusInitializeInterfaceImpl(
    _In_ PVOID Context,
    _In_ PSDBUS_INTERFACE_PARAMETERS InterfaceParameters)
{
    PSDBUS_INTERFACE_CONTEXT InterfaceContext;
    PSDBUS_INTERFACE_PARAMETERS Params;
    PPDO_EXTENSION PdoExtension;
    PFDO_EXTENSION FdoExtension;
    PSDBUS_INTERFACE_CONTEXT PreviousOwner;
    KIRQL OldIrql;
    NTSTATUS Status;
    BOOLEAN ManageIoEnable;
    BOOLEAN ClaimedInitialization = FALSE;
    BOOLEAN PreviousGeneratesInterrupts = FALSE;
    LONG PreviousManageIoEnable;
    PDEVICE_OBJECT PreviousTarget;

    InterfaceContext = (PSDBUS_INTERFACE_CONTEXT)Context;
    if (InterfaceContext == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Params = InterfaceParameters;
    if (Params == NULL || Params->Size < sizeof(SDBUS_INTERFACE_PARAMETERS) ||
        Params->TargetObject == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    PdoExtension = InterfaceContext->PdoExtension;
    if (PdoExtension == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if ((Params->SdioFlags & ~(SDIO_FLAG_DO_NOT_MANAGE_IO_ENABLE |
                               SDIO_FLAG_SDIO_ENABLE_POLLING)) != 0 ||
        (Params->DeviceGeneratesInterrupts && Params->CallbackRoutine == NULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Params->DeviceGeneratesInterrupts &&
        (PdoExtension->FunctionNumber == 0 ||
         (PdoExtension->CardType != SdCardTypeSdio &&
          PdoExtension->CardType != SdCardTypeCombo)))
    {
        return STATUS_NOT_SUPPORTED;
    }

    FdoExtension = PdoExtension->FdoExtension;
    if (FdoExtension == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    PreviousOwner = (PSDBUS_INTERFACE_CONTEXT)
        PdoExtension->InitializedInterfaceContext;
    if (PreviousOwner != NULL && PreviousOwner != InterfaceContext)
    {
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        return STATUS_DEVICE_BUSY;
    }
    if (PreviousOwner == NULL)
    {
        PdoExtension->InitializedInterfaceContext = InterfaceContext;
        ClaimedInitialization = TRUE;
    }
    PreviousGeneratesInterrupts = InterfaceContext->DeviceGeneratesInterrupts;
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    ManageIoEnable = PdoExtension->FunctionNumber != 0 &&
        !(Params->SdioFlags & SDIO_FLAG_DO_NOT_MANAGE_IO_ENABLE);
    PreviousManageIoEnable = InterlockedExchange(
        &PdoExtension->ManageIoEnable, ManageIoEnable ? 1 : 0);
    if (ManageIoEnable && PdoExtension->Started)
    {
        if (KeGetCurrentIrql() <= APC_LEVEL)
        {
            Status = SdBusSetSdioFunctionEnabledAdmitted(PdoExtension, TRUE);
            if (!NT_SUCCESS(Status))
            {
                KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
                if (ClaimedInitialization &&
                    PdoExtension->InitializedInterfaceContext == InterfaceContext)
                {
                    PdoExtension->InitializedInterfaceContext = NULL;
                }
                KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
                InterlockedExchange(&PdoExtension->ManageIoEnable,
                                    PreviousManageIoEnable);
                InterlockedExchange(&PdoExtension->SdioEnablePending, 0);
                return Status;
            }
        }
        else
        {
            InterlockedExchange(&PdoExtension->SdioEnableStatus,
                                STATUS_PENDING);
            InterlockedExchange(&PdoExtension->SdioEnablePending, 1);
            if (FdoExtension->WorkerStarted)
            {
                KeSetEvent(&FdoExtension->RequestArrived,
                           IO_NO_INCREMENT,
                           FALSE);
            }
        }
    }

    if (!Params->DeviceGeneratesInterrupts && PreviousGeneratesInterrupts &&
        PdoExtension->Started && PdoExtension->Present &&
        KeGetCurrentIrql() <= APC_LEVEL)
    {
        (VOID)SdBusSetSdioInterruptEnableAdmitted(PdoExtension, FALSE);
    }

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    InterfaceContext->CallbackRoutine = Params->CallbackRoutine;
    InterfaceContext->CallbackContext = Params->CallbackRoutineContext;
    InterfaceContext->DeviceGeneratesInterrupts = Params->DeviceGeneratesInterrupts;
    InterfaceContext->CallbackAtDpcLevel = Params->CallbackAtDpcLevel;
    InterfaceContext->SdioFlags = Params->SdioFlags;
    InterfaceContext->Initialized = TRUE;

    if (Params->DeviceGeneratesInterrupts)
    {
        PdoExtension->CallbackRoutine = Params->CallbackRoutine;
        PdoExtension->CallbackContext = Params->CallbackRoutineContext;
        PdoExtension->CallbackInterfaceContext = InterfaceContext;
        PdoExtension->CallbackAtDpcLevel = Params->CallbackAtDpcLevel;
        PdoExtension->CardInterruptForwardEnabled = TRUE;
    }
    else
    {
        PdoExtension->CallbackRoutine = NULL;
        PdoExtension->CallbackContext = NULL;
        PdoExtension->CallbackInterfaceContext = NULL;
        PdoExtension->CallbackAtDpcLevel = FALSE;
        PdoExtension->CardInterruptForwardEnabled = FALSE;
        if (InterlockedExchange(&InterfaceContext->InterruptOutstanding, 0) != 0)
        {
            InterlockedDecrement(&FdoExtension->PendingSdioAcks);
        }
        SdBusUpdateCardInterruptLocked(FdoExtension);
    }
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    if (!Params->DeviceGeneratesInterrupts)
    {
        (VOID)SdBusWaitForCallbacks(FdoExtension, InterfaceContext);
    }

    ObReferenceObject(Params->TargetObject);
    KeAcquireSpinLock(&InterfaceContext->TargetLock, &OldIrql);
    PreviousTarget = InterfaceContext->TargetObject;
    InterfaceContext->TargetObject = Params->TargetObject;
    KeReleaseSpinLock(&InterfaceContext->TargetLock, OldIrql);
    if (PreviousTarget != NULL)
    {
        ObDereferenceObject(PreviousTarget);
    }

    if (Params->DeviceGeneratesInterrupts)
    {
        if (PdoExtension->Started && PdoExtension->Present &&
            KeGetCurrentIrql() <= APC_LEVEL)
        {
            Status = SdBusSetSdioInterruptEnableAdmitted(PdoExtension, TRUE);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("SdBusInitializeInterfaceImpl: CCCR_IEN enable for func %lu failed (0x%08lx)\n",
                        PdoExtension->FunctionNumber, Status);
            }
        }
        SdBusRefreshCardInterrupt(FdoExtension);
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Re-enable the SDIO card interrupt after the function driver finishes processing.
 *
 * Called by the function driver to acknowledge an SDIO card interrupt. Sets
 * the card interrupt bit in the SDHCI interrupt signal enable register so
 * the ISR can deliver subsequent SDIO interrupts.
 *
 * @param[in] Context  Pointer to the SDBUS_INTERFACE_CONTEXT for this instance.
 */
NTSTATUS
NTAPI
SdBusAcknowledgeInterruptImpl(
    _In_ PVOID Context)
{
    PSDBUS_INTERFACE_CONTEXT InterfaceContext;
    PPDO_EXTENSION PdoExtension;
    PFDO_EXTENSION FdoExtension;
    KIRQL OldIrql;

    InterfaceContext = (PSDBUS_INTERFACE_CONTEXT)Context;
    if (InterfaceContext == NULL || InterfaceContext->PdoExtension == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    PdoExtension = InterfaceContext->PdoExtension;
    FdoExtension = PdoExtension->FdoExtension;

    if (FdoExtension == NULL || FdoExtension->RegisterBase == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    if (PdoExtension->CallbackInterfaceContext != InterfaceContext ||
        !InterfaceContext->DeviceGeneratesInterrupts)
    {
        KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
        return STATUS_INVALID_DEVICE_STATE;
    }

    if (InterlockedExchange(&InterfaceContext->InterruptOutstanding, 0) != 0)
    {
        InterlockedDecrement(&FdoExtension->PendingSdioAcks);
    }
    SdBusUpdateCardInterruptLocked(FdoExtension);
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);

    return STATUS_SUCCESS;
}

/**
 * @brief Open the SD bus interface and populate the SDBUS_INTERFACE_STANDARD structure.
 *
 * Allocates a per-open interface context, fills in the interface function
 * pointers (reference, dereference, initialize, acknowledge interrupt),
 * and takes an initial reference on the PDO.
 *
 * @param[in]  PdoExtension  Pointer to the child PDO extension.
 * @param[out] Interface     Pointer to the SDBUS_INTERFACE_STANDARD structure to fill in.
 * @param[in]  Size          Size of the caller's interface buffer in bytes.
 * @param[in]  Version       Interface version requested by the caller.
 *
 * @return STATUS_SUCCESS, STATUS_BUFFER_TOO_SMALL, STATUS_NOT_SUPPORTED,
 *         or STATUS_INSUFFICIENT_RESOURCES.
 */
NTSTATUS
SdBusOpenInterfaceImpl(
    _In_ PPDO_EXTENSION PdoExtension,
    _Out_ PSDBUS_INTERFACE_STANDARD Interface,
    _In_ USHORT Size,
    _In_ USHORT Version)
{
    PSDBUS_INTERFACE_CONTEXT InterfaceContext;
    PFDO_EXTENSION FdoExtension;

    if (PdoExtension == NULL || Interface == NULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Size < sizeof(SDBUS_INTERFACE_STANDARD))
    {
        return STATUS_BUFFER_TOO_SMALL;
    }

    if (Version > SDBUS_INTERFACE_VERSION)
    {
        return STATUS_NOT_SUPPORTED;
    }

    FdoExtension = PdoExtension->FdoExtension;
    if (FdoExtension == NULL || PdoExtension->Common.Self == NULL ||
        FdoExtension->Common.Self == NULL || !PdoExtension->Present ||
        PdoExtension->Common.DeviceState == SdBusDeviceStateRemoved ||
        FdoExtension->Common.DeviceState == SdBusDeviceStateRemoved)
    {
        return STATUS_DEVICE_REMOVED;
    }

    /* Allocate a per-open interface context */
    InterfaceContext = (PSDBUS_INTERFACE_CONTEXT)ExAllocatePoolWithTag(
        NonPagedPool,
        sizeof(SDBUS_INTERFACE_CONTEXT),
        TAG_SDBUS);

    if (InterfaceContext == NULL)
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlZeroMemory(InterfaceContext, sizeof(SDBUS_INTERFACE_CONTEXT));
    KeInitializeSpinLock(&InterfaceContext->TargetLock);
    InitializeListHead(&InterfaceContext->ActiveCallbacks);
    KeInitializeEvent(&InterfaceContext->CallbacksIdle, NotificationEvent, TRUE);
    InterfaceContext->TargetObject = PdoExtension->Common.Self;
    InterfaceContext->PdoExtension = PdoExtension;
    InterfaceContext->PdoDeviceObject = PdoExtension->Common.Self;
    InterfaceContext->FdoDeviceObject = FdoExtension->Common.Self;
    InterfaceContext->ReferenceCount = 1;

    ObReferenceObject(InterfaceContext->TargetObject);
    ObReferenceObject(InterfaceContext->PdoDeviceObject);
    ObReferenceObject(InterfaceContext->FdoDeviceObject);

    /* Fill in the interface structure */
    Interface->Size = sizeof(SDBUS_INTERFACE_STANDARD);
    Interface->Version = SDBUS_INTERFACE_VERSION;
    Interface->Context = InterfaceContext;
    Interface->InterfaceReference = SdBusInterfaceReference;
    Interface->InterfaceDereference = SdBusInterfaceDereference;
    Interface->InitializeInterface = SdBusInitializeInterfaceImpl;
    Interface->AcknowledgeInterrupt = SdBusAcknowledgeInterruptImpl;

    return STATUS_SUCCESS;
}
