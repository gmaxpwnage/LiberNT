/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry and the life of an adapter
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"

PDRIVER_OBJECT QcwDriverObject;
static NDIS_HANDLE QcwDriverHandle;

static
NDIS_STATUS
QcwSetAttributes(
    _In_ PQCW_ADAPTER Adapter)
{
    NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES Registration = { { 0 } };
    NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES General = { { 0 } };
    NDIS_STATUS Status;

    Registration.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    Registration.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    Registration.Header.Size = sizeof(Registration);
    Registration.MiniportAdapterContext = Adapter;
    Registration.AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_HARDWARE_DEVICE | NDIS_MINIPORT_ATTRIBUTES_NO_HALT_ON_SUSPEND;
    Registration.InterfaceType = NdisInterfaceInternal;
    Status = NdisMSetMiniportAttributes(Adapter->Handle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&Registration);
    if (Status != NDIS_STATUS_SUCCESS)
        return Status;

    General.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES;
    General.Header.Revision = NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_1;
    General.Header.Size = sizeof(General);
    General.MediaType = NdisMediumNative802_11;
    General.PhysicalMediumType = NdisPhysicalMediumNative802_11;
    General.MtuSize = QCW_FRAME_LENGTH;
    General.MaxXmitLinkSpeed = General.MaxRcvLinkSpeed = QCW_LINK_SPEED;
    General.XmitLinkSpeed = General.RcvLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    General.MediaConnectState = MediaConnectStateDisconnected;
    General.MediaDuplexState = MediaDuplexStateFull;
    General.LookaheadSize = DOT11_MAX_PDU_SIZE;
    General.MacOptions = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK;
    General.SupportedPacketFilters = NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST | NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_BROADCAST;
    General.MaxMulticastListSize = 32;
    General.MacAddressLength = QCW_ADDRESS_LENGTH;
    RtlCopyMemory(General.PermanentMacAddress, Adapter->Address, QCW_ADDRESS_LENGTH);
    RtlCopyMemory(General.CurrentMacAddress, Adapter->Address, QCW_ADDRESS_LENGTH);
    General.AccessType = NET_IF_ACCESS_BROADCAST;
    General.DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    General.ConnectionType = NET_IF_CONNECTION_DEDICATED;
    General.IfType = IF_TYPE_IEEE80211;
    General.IfConnectorPresent = TRUE;
    General.SupportedOidList = (PVOID)QcwSupportedRequests;
    General.SupportedOidListLength = QcwSupportedRequestsSize;
    return NdisMSetMiniportAttributes(Adapter->Handle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&General);
}

static
VOID
QcwFreeAdapter(
    _In_ PQCW_ADAPTER Adapter)
{
    QcwDeleteTraffic(Adapter);
    QcwReleaseHardware(Adapter);
    ExFreePoolWithTag(Adapter, QCW_TAG);
}

static
NDIS_STATUS
NTAPI
QcwInitializeAdapter(
    _In_ NDIS_HANDLE Handle,
    _In_ NDIS_HANDLE DriverContext,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS Parameters)
{
    PQCW_ADAPTER Adapter;
    NDIS_STATUS Status;

    UNREFERENCED_PARAMETER(DriverContext);
    Adapter = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Adapter), QCW_TAG);
    if (!Adapter)
        return NDIS_STATUS_RESOURCES;
    RtlZeroMemory(Adapter, sizeof(*Adapter));
    Adapter->Handle = Handle;
    Adapter->Device.Owner = Adapter;
    Adapter->RadioOn = TRUE;
    KeInitializeSpinLock(&Adapter->Lock);
    KeInitializeMutex(&Adapter->ConnectionMutex, 0);
    QcwResetSettings(&Adapter->Settings);
    NdisMGetDeviceProperty(Handle, &Adapter->Pdo, NULL, NULL, NULL, NULL);

    Status = Adapter->Pdo ? QcwFindHardware(Adapter, Parameters->AllocatedResources) : NDIS_STATUS_FAILURE;
    if (Status == NDIS_STATUS_SUCCESS)
        Status = QcwCreateTraffic(Adapter);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = QcwSetAttributes(Adapter);
    if (Status == NDIS_STATUS_SUCCESS && !NT_SUCCESS(QcwStartFirmware(Adapter)))
    {
        QcwStopFirmware(Adapter);
        Status = NDIS_STATUS_FAILURE;
    }
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("qcomwlan: the adapter did not start: %lx\n", Status);
        QcwFreeAdapter(Adapter);
    }
    return Status;
}

static
VOID
NTAPI
QcwHalt(
    _In_ NDIS_HANDLE Context,
    _In_ NDIS_HALT_ACTION Action)
{
    PQCW_ADAPTER Adapter = Context;

    UNREFERENCED_PARAMETER(Action);
    QcwStopFirmware(Adapter);
    QcwFreeAdapter(Adapter);
}

static
VOID
NTAPI
QcwCancelRequest(
    _In_ NDIS_HANDLE Context,
    _In_ PVOID Id)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Id);
}

static
VOID
NTAPI
QcwDeviceEvent(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_DEVICE_PNP_EVENT Event)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Event);
}

static
VOID
NTAPI
QcwShutdown(
    _In_ NDIS_HANDLE Context,
    _In_ NDIS_SHUTDOWN_ACTION Action)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Action);
}

static
VOID
NTAPI
QcwUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    NdisMDeregisterMiniportDriver(QcwDriverHandle);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS Driver = { { 0 } };

    QcwDriverObject = DriverObject;
    Driver.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    Driver.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Driver.Header.Size = sizeof(Driver);
    Driver.MajorNdisVersion = 6;
    Driver.MinorNdisVersion = 30;
    Driver.MajorDriverVersion = 1;
    Driver.InitializeHandlerEx = QcwInitializeAdapter;
    Driver.HaltHandlerEx = QcwHalt;
    Driver.UnloadHandler = QcwUnload;
    Driver.PauseHandler = QcwPause;
    Driver.RestartHandler = QcwContinue;
    Driver.OidRequestHandler = QcwRequest;
    Driver.SendNetBufferListsHandler = QcwSend;
    Driver.ReturnNetBufferListsHandler = QcwReturn;
    Driver.CancelSendHandler = QcwCancelSend;
    Driver.CancelOidRequestHandler = QcwCancelRequest;
    Driver.DevicePnPEventNotifyHandler = QcwDeviceEvent;
    Driver.ShutdownHandlerEx = QcwShutdown;
    return (NTSTATUS)NdisMRegisterMiniportDriver(DriverObject, RegistryPath, NULL, &Driver, &QcwDriverHandle);
}
