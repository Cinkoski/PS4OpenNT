/*
 * PROJECT:     LiberNT MediaTek MT7668 SDIO Native 802.11 Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Driver entry and miniport lifecycle
 * COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
 */

#include "mt7668.h"

static NDIS_HANDLE MtMiniportDriverHandle;

static
NDIS_STATUS
MtSetAttributes(
    _In_ PMT_ADAPTER Adapter)
{
    NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES Registration;
    NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES General;
    NDIS_STATUS Status;

    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    Registration.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.Header.Size = sizeof(Registration);
    Registration.MiniportAdapterContext = Adapter;
    Registration.AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_NO_HALT_ON_SUSPEND |
                                  NDIS_MINIPORT_ATTRIBUTES_SURPRISE_REMOVE_OK;
    Registration.InterfaceType = NdisInterfaceInternal;

    Status = NdisMSetMiniportAttributes(Adapter->MiniportAdapterHandle,
                                        (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Registration);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    RtlZeroMemory(&General, sizeof(General));
    General.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES;
    General.Header.Revision = NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_1;
    General.Header.Size = sizeof(General);
    General.MediaType = NdisMediumNative802_11;
    General.PhysicalMediumType = NdisPhysicalMediumNative802_11;
    General.MtuSize = MT_MTU_SIZE;
    General.MaxXmitLinkSpeed = MT_LINK_SPEED_BPS;
    General.MaxRcvLinkSpeed = MT_LINK_SPEED_BPS;
    General.XmitLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    General.RcvLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    General.MediaConnectState = MediaConnectStateDisconnected;
    General.MediaDuplexState = MediaDuplexStateFull;
    General.LookaheadSize = MT_MAX_80211_FRAME;
    General.MacOptions = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA |
                         NDIS_MAC_OPTION_TRANSFERS_NOT_PEND |
                         NDIS_MAC_OPTION_NO_LOOPBACK;
    General.SupportedPacketFilters = NDIS_PACKET_TYPE_DIRECTED |
                                     NDIS_PACKET_TYPE_MULTICAST |
                                     NDIS_PACKET_TYPE_ALL_MULTICAST |
                                     NDIS_PACKET_TYPE_BROADCAST;
    General.MaxMulticastListSize = 32;
    General.MacAddressLength = MT_ADDRESS_LENGTH;
    RtlCopyMemory(General.PermanentMacAddress, Adapter->PermanentAddress, MT_ADDRESS_LENGTH);
    RtlCopyMemory(General.CurrentMacAddress, Adapter->CurrentAddress, MT_ADDRESS_LENGTH);
    General.AccessType = NET_IF_ACCESS_BROADCAST;
    General.DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    General.ConnectionType = NET_IF_CONNECTION_DEDICATED;
    General.IfType = IF_TYPE_IEEE80211;
    General.IfConnectorPresent = TRUE;
    General.SupportedOidList = MtSupportedOids;
    General.SupportedOidListLength = MtSupportedOidCount * sizeof(NDIS_OID);

    return NdisMSetMiniportAttributes(Adapter->MiniportAdapterHandle,
                                      (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&General);
}

static
VOID
MtReadConfiguration(
    _In_ PMT_ADAPTER Adapter)
{
    NDIS_CONFIGURATION_OBJECT Object;
    PNDIS_CONFIGURATION_PARAMETER Parameter;
    NDIS_STRING Name = RTL_CONSTANT_STRING(L"ByteModeOnly");
    NDIS_HANDLE Configuration = NULL;
    NDIS_STATUS Status;

    RtlZeroMemory(&Object, sizeof(Object));
    Object.Header.Type = NDIS_OBJECT_TYPE_CONFIGURATION_OBJECT;
    Object.Header.Revision = NDIS_CONFIGURATION_OBJECT_REVISION_1;
    Object.Header.Size = NDIS_SIZEOF_CONFIGURATION_OBJECT_REVISION_1;
    Object.NdisHandle = Adapter->MiniportAdapterHandle;

    if (NdisOpenConfigurationEx(&Object, &Configuration) != NDIS_STATUS_SUCCESS)
        return;

    NdisReadConfiguration(&Status, &Parameter, Configuration, &Name, NdisParameterInteger);
    if (Status == NDIS_STATUS_SUCCESS && Parameter->ParameterData.IntegerData != 0)
        Adapter->ByteModeOnly = TRUE;
    NdisCloseConfiguration(Configuration);
}

static
VOID
MtReleaseAdapter(
    _In_ PMT_ADAPTER Adapter)
{
    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->Halting = TRUE;
    Adapter->DataPathRunning = FALSE;
    NdisReleaseSpinLock(&Adapter->Lock);

    MtWorkerStop(Adapter);
    MtDatapathShutdown(Adapter);
    MtHardwareStop(Adapter);
    MtSdioClose(Adapter);
    NdisFreeSpinLock(&Adapter->Lock);
    MtFree(Adapter);
}

static
NDIS_STATUS
NTAPI
MtMiniportInitializeEx(
    _In_ NDIS_HANDLE MiniportAdapterHandle,
    _In_ NDIS_HANDLE MiniportDriverContext,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS InitParameters)
{
    PDEVICE_OBJECT FunctionalDeviceObject;
    PMT_ADAPTER Adapter;
    NDIS_STATUS Status;
    NTSTATUS NtStatus;

    UNREFERENCED_PARAMETER(MiniportDriverContext);
    UNREFERENCED_PARAMETER(InitParameters);

    MtLog("LiberNT MT7668 SDIO driver, built " __DATE__ " " __TIME__);

    Adapter = MtAllocate(sizeof(*Adapter));
    if (!Adapter)
        return NDIS_STATUS_RESOURCES;

    Adapter->MiniportAdapterHandle = MiniportAdapterHandle;
    NdisAllocateSpinLock(&Adapter->Lock);
    InitializeListHead(&Adapter->WorkQueue);
    InitializeListHead(&Adapter->TxQueue);
    KeInitializeEvent(&Adapter->WorkerEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Adapter->StopEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Adapter->WorkerStartEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Adapter->WorkerExitEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Adapter->RxDrainEvent, NotificationEvent, TRUE);

    Adapter->OperationMode = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;
    Adapter->CurrentPhyType = dot11_phy_type_erp;
    Adapter->RadioOn = TRUE;
    Adapter->AutoConfigEnabled = TRUE;
    Adapter->RtsThreshold = 2347;
    Adapter->FragmentationThreshold = 2346;
    Adapter->DesiredBssType = dot11_BSS_type_infrastructure;
    Adapter->AuthAlgorithm = DOT11_AUTH_ALGO_80211_OPEN;
    Adapter->UnicastCipher = DOT11_CIPHER_ALGO_NONE;
    Adapter->MulticastCipher = DOT11_CIPHER_ALGO_NONE;
    Adapter->ActiveChannel = 1;
    Adapter->ActiveBand = MT_BAND_2G4;

    MtReadConfiguration(Adapter);

    NdisMGetDeviceProperty(MiniportAdapterHandle,
                           &Adapter->PhysicalDeviceObject,
                           &FunctionalDeviceObject,
                           &Adapter->LowerDeviceObject,
                           NULL,
                           NULL);
    if (!Adapter->PhysicalDeviceObject)
    {
        MtLog("no physical device object");
        Status = NDIS_STATUS_ADAPTER_NOT_FOUND;
        goto Fail;
    }

    NtStatus = MtSdioOpen(Adapter);
    if (NT_SUCCESS(NtStatus))
        NtStatus = MtHardwareStart(Adapter);
    if (!NT_SUCCESS(NtStatus))
    {
        MtLog("initialization FAILED 0x%08lx, adapter disabled (Code 10)", NtStatus);
        Status = NDIS_STATUS_HARD_ERRORS;
        goto Fail;
    }

    Status = MtSetAttributes(Adapter);
    if (Status != NDIS_STATUS_SUCCESS)
    {
        MtLog("NdisMSetMiniportAttributes failed 0x%08lx", Status);
        goto Fail;
    }

    NtStatus = MtDatapathInit(Adapter);
    if (NT_SUCCESS(NtStatus))
        NtStatus = MtWorkerStart(Adapter);
    if (!NT_SUCCESS(NtStatus))
    {
        MtLog("datapath/worker init failed 0x%08lx", NtStatus);
        Status = NDIS_STATUS_RESOURCES;
        goto Fail;
    }

    MtLog("adapter ready (M6/M7 scan/connect/datapath enabled, 5G=%s)",
          Adapter->Disable5G ? "off" : "on");
    return NDIS_STATUS_SUCCESS;

Fail:
    MtReleaseAdapter(Adapter);
    return Status;
}

static
VOID
NTAPI
MtMiniportHaltEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_HALT_ACTION HaltAction)
{
    UNREFERENCED_PARAMETER(HaltAction);

    MtReleaseAdapter(MiniportAdapterContext);
}

static
NDIS_STATUS
NTAPI
MtMiniportPauseEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS PauseParameters)
{
    PMT_ADAPTER Adapter = MiniportAdapterContext;
    LIST_ENTRY DrainList;
    BOOLEAN CompleteNow = FALSE;
    BOOLEAN WakeWorker = FALSE;

    UNREFERENCED_PARAMETER(PauseParameters);

    InitializeListHead(&DrainList);

    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->DataPathRunning = FALSE;
    Adapter->Pausing = TRUE;
    Adapter->WorkerPaused = FALSE;
    Adapter->PauseBarrierPending = FALSE;

    while (!IsListEmpty(&Adapter->TxQueue))
    {
        PLIST_ENTRY Entry = RemoveHeadList(&Adapter->TxQueue);
        InsertTailList(&DrainList, Entry);
    }
    NdisReleaseSpinLock(&Adapter->Lock);

    /*
     * Return every queued send before arming the barrier: once it is armed the
     * worker may complete the pause, and NDIS may then halt the adapter.
     */
    MtCompleteTxList(Adapter, &DrainList, NDIS_STATUS_PAUSED);

    NdisAcquireSpinLock(&Adapter->Lock);
    /* A halting worker may still own a send; it passes the barrier when it exits */
    if (Adapter->WorkerAccepting)
    {
        Adapter->PauseBarrierPending = TRUE;
        WakeWorker = TRUE;
    }
    else
    {
        Adapter->WorkerPaused = TRUE;
        if (Adapter->PendingRxNbls == 0)
        {
            Adapter->Pausing = FALSE;
            CompleteNow = TRUE;
        }
    }
    if (WakeWorker)
        KeSetEvent(&Adapter->WorkerEvent, IO_NO_INCREMENT, FALSE);
    NdisReleaseSpinLock(&Adapter->Lock);

    return CompleteNow ? NDIS_STATUS_SUCCESS : NDIS_STATUS_PENDING;
}

static
NDIS_STATUS
NTAPI
MtMiniportRestartEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNDIS_MINIPORT_RESTART_PARAMETERS RestartParameters)
{
    PMT_ADAPTER Adapter = MiniportAdapterContext;

    UNREFERENCED_PARAMETER(RestartParameters);

    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->Pausing = FALSE;
    Adapter->WorkerPaused = FALSE;
    Adapter->PauseBarrierPending = FALSE;
    if (!Adapter->Halting && !Adapter->SurpriseRemoved)
        Adapter->DataPathRunning = TRUE;
    NdisReleaseSpinLock(&Adapter->Lock);

    return NDIS_STATUS_SUCCESS;
}

static
VOID
NTAPI
MtMiniportShutdownEx(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ NDIS_SHUTDOWN_ACTION ShutdownAction)
{
    PMT_ADAPTER Adapter = MiniportAdapterContext;

    /* A bugcheck calls in at HIGH_LEVEL with the other processors frozen: take no lock */
    if (ShutdownAction == NdisShutdownBugCheck)
    {
        Adapter->Halting = TRUE;
        Adapter->DataPathRunning = FALSE;
        return;
    }

    NdisAcquireSpinLock(&Adapter->Lock);
    Adapter->Halting = TRUE;
    Adapter->DataPathRunning = FALSE;
    NdisReleaseSpinLock(&Adapter->Lock);
}

static
VOID
NTAPI
MtMiniportDevicePnpEventNotify(
    _In_ NDIS_HANDLE MiniportAdapterContext,
    _In_ PNET_DEVICE_PNP_EVENT NetDevicePnPEvent)
{
    PMT_ADAPTER Adapter = MiniportAdapterContext;

    if (NetDevicePnPEvent->DevicePnPEvent == NdisDevicePnPEventSurpriseRemoved)
    {
        NdisAcquireSpinLock(&Adapter->Lock);
        Adapter->SurpriseRemoved = TRUE;
        Adapter->HardwareReady = FALSE;
        Adapter->DataPathRunning = FALSE;
        Adapter->Halting = TRUE;
        NdisReleaseSpinLock(&Adapter->Lock);

        KeSetEvent(&Adapter->StopEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&Adapter->WorkerEvent, IO_NO_INCREMENT, FALSE);
    }
}

static
VOID
NTAPI
MtMiniportUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);

    if (MtMiniportDriverHandle)
    {
        NdisMDeregisterMiniportDriver(MtMiniportDriverHandle);
        MtMiniportDriverHandle = NULL;
    }

    MtLogCleanup();
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS Characteristics;
    NDIS_STATUS Status;

    MtLogInit();

    RtlZeroMemory(&Characteristics, sizeof(Characteristics));
    Characteristics.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    Characteristics.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Characteristics.Header.Size = sizeof(Characteristics);
    Characteristics.MajorNdisVersion = 6;
    Characteristics.MinorNdisVersion = 20;
    Characteristics.MajorDriverVersion = 0;
    Characteristics.MinorDriverVersion = 2;
    Characteristics.InitializeHandlerEx = MtMiniportInitializeEx;
    Characteristics.HaltHandlerEx = MtMiniportHaltEx;
    Characteristics.UnloadHandler = MtMiniportUnload;
    Characteristics.PauseHandler = MtMiniportPauseEx;
    Characteristics.RestartHandler = MtMiniportRestartEx;
    Characteristics.OidRequestHandler = MtMiniportOidRequest;
    Characteristics.SendNetBufferListsHandler = MtMiniportSendNetBufferLists;
    Characteristics.ReturnNetBufferListsHandler = MtMiniportReturnNetBufferLists;
    Characteristics.CancelSendHandler = MtMiniportCancelSend;
    Characteristics.DevicePnPEventNotifyHandler = MtMiniportDevicePnpEventNotify;
    Characteristics.ShutdownHandlerEx = MtMiniportShutdownEx;
    Characteristics.CancelOidRequestHandler = MtMiniportCancelOidRequest;

    Status = NdisMRegisterMiniportDriver(DriverObject, RegistryPath, NULL, &Characteristics, &MtMiniportDriverHandle);
    if (Status != NDIS_STATUS_SUCCESS)
        MtLogCleanup();
    return Status;
}
