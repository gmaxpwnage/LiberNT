/*
 * PROJECT:     LiberNT Qualcomm Cellular Network Adapter Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry, the life of an adapter and its connection to the modem driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "qcomcell.h"
#include <wdmguid.h>

PDRIVER_OBJECT QcnDriverObject;
static NDIS_HANDLE QcnDriverHandle;

static
VOID
QcnReportLink(
    _In_ PQCN_ADAPTER Adapter,
    _In_ BOOLEAN Connected)
{
    NDIS_STATUS_INDICATION Indication = { { 0 } };
    NDIS_LINK_STATE Link = { { 0 } };

    Link.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Link.Header.Revision = NDIS_LINK_STATE_REVISION_1;
    Link.Header.Size = NDIS_SIZEOF_LINK_STATE_REVISION_1;
    Link.MediaConnectState = Connected ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    Link.MediaDuplexState = MediaDuplexStateFull;
    Link.XmitLinkSpeed = Link.RcvLinkSpeed = Connected ? QCN_LINK_SPEED : NDIS_LINK_SPEED_UNKNOWN;
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    Indication.SourceHandle = Adapter->Handle;
    Indication.StatusCode = NDIS_STATUS_LINK_STATE;
    Indication.StatusBuffer = &Link;
    Indication.StatusBufferSize = sizeof(Link);
    NdisMIndicateStatusEx(Adapter->Handle, &Indication);
}

/* The modem driver calls this on its thread */
static
VOID
NTAPI
QcnStateChanged(
    _In_ PVOID Context,
    _In_ const QCCELL_ADDRESSES *Addresses)
{
    BOOLEAN Connected = Addresses->Connected && Addresses->PrefixLength && Addresses->PrefixLength <= 32, Was;
    PQCN_ADAPTER Adapter = Context;
    PQCN_LEASE Lease = &Adapter->Lease;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Was = Adapter->Connected;
    Adapter->Connected = FALSE;
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    /* The system asks for its address again when the link comes back */
    if (Was)
        QcnReportLink(Adapter, FALSE);
    DPRINT1("qcomcell: %s\n", Connected ? "connected" : "disconnected");
    if (!Connected)
        return;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    RtlCopyMemory(Lease->Address, Addresses->Address, sizeof(Lease->Address));
    RtlCopyMemory(Lease->Gateway, Addresses->Gateway, sizeof(Lease->Gateway));
    RtlCopyMemory(Lease->NameServers[0], Addresses->NameServers[0], sizeof(Lease->NameServers[0]));
    RtlCopyMemory(Lease->NameServers[1], Addresses->NameServers[1], sizeof(Lease->NameServers[1]));
    Lease->PrefixLength = Addresses->PrefixLength;
    Lease->PacketMaximum = (USHORT)min(Addresses->PacketMaximum, QCN_PACKET_LENGTH);
    Adapter->Connected = TRUE;
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    QcnReportLink(Adapter, TRUE);
}

static
NTSTATUS
QcnQueryModem(
    _Inout_ PQCN_ADAPTER Adapter,
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PIO_STACK_LOCATION Stack;
    IO_STATUS_BLOCK Result;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP, DeviceObject, NULL, 0, NULL, &Event, &Result);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    Stack->Parameters.QueryInterface.InterfaceType = &GUID_QCCELL_NETWORK;
    Stack->Parameters.QueryInterface.Size = sizeof(Adapter->Modem);
    Stack->Parameters.QueryInterface.Version = QCCELL_NETWORK_VERSION;
    Stack->Parameters.QueryInterface.Interface = (PINTERFACE)&Adapter->Modem;
    Status = IoCallDriver(DeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Result.Status;
    }
    return Status;
}

static
VOID
NTAPI
QcnOpenModem(
    _In_ PVOID Context)
{
    PQCN_ADAPTER Adapter = Context;
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status;

    PAGED_CODE();
    ASSERT(!Adapter->Attached);
    Status = IoGetDeviceObjectPointer(&Adapter->ModemName, FILE_READ_ATTRIBUTES, &Adapter->ModemFile, &DeviceObject);
    if (NT_SUCCESS(Status))
    {
        Status = QcnQueryModem(Adapter, DeviceObject);
        if (NT_SUCCESS(Status))
        {
            /* The first report can come before this returns */
            Adapter->Attached = TRUE;
            Status = Adapter->Modem.Attach(Adapter->Modem.Context, QcnStateChanged, QcnReceivePacket, Adapter);
            if (!NT_SUCCESS(Status))
            {
                Adapter->Attached = FALSE;
                Adapter->Modem.InterfaceDereference(Adapter->Modem.Context);
            }
        }
        if (!NT_SUCCESS(Status))
        {
            ObDereferenceObject(Adapter->ModemFile);
            Adapter->ModemFile = NULL;
        }
    }
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomcell: cannot use the modem driver: %lx\n", Status);
    KeSetEvent(&Adapter->OpenDone, IO_NO_INCREMENT, FALSE);
}

/* Opening the device has to wait until this has returned */
static
NTSTATUS
NTAPI
QcnInterfaceChanged(
    _In_ PVOID Notification,
    _In_ PVOID Context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION Change = Notification;
    PQCN_ADAPTER Adapter = Context;

    PAGED_CODE();
    if (!IsEqualGUID(&Change->Event, &GUID_DEVICE_INTERFACE_ARRIVAL) || Adapter->ModemName.Buffer)
        return STATUS_SUCCESS;
    Adapter->ModemName.Buffer = ExAllocatePoolWithTag(NonPagedPool, Change->SymbolicLinkName->Length, QCN_TAG);
    if (!Adapter->ModemName.Buffer)
        return STATUS_SUCCESS;
    Adapter->ModemName.MaximumLength = Change->SymbolicLinkName->Length;
    RtlCopyUnicodeString(&Adapter->ModemName, Change->SymbolicLinkName);
    KeClearEvent(&Adapter->OpenDone);
    ExInitializeWorkItem(&Adapter->OpenItem, QcnOpenModem, Adapter);
    ExQueueWorkItem(&Adapter->OpenItem, DelayedWorkQueue);
    return STATUS_SUCCESS;
}

static
VOID
QcnCloseModem(
    _Inout_ PQCN_ADAPTER Adapter)
{
    PAGED_CODE();
    if (Adapter->Notification)
        IoUnregisterPlugPlayNotification(Adapter->Notification);
    KeWaitForSingleObject(&Adapter->OpenDone, Executive, KernelMode, FALSE, NULL);
    if (Adapter->Attached)
    {
        Adapter->Modem.Detach(Adapter->Modem.Context);
        Adapter->Modem.InterfaceDereference(Adapter->Modem.Context);
        ObDereferenceObject(Adapter->ModemFile);
        Adapter->Attached = FALSE;
    }
    if (Adapter->ModemName.Buffer)
        ExFreePoolWithTag(Adapter->ModemName.Buffer, QCN_TAG);
}

static
NDIS_STATUS
QcnSetAttributes(
    _In_ PQCN_ADAPTER Adapter)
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
    General.MediaType = NdisMedium802_3;
    General.PhysicalMediumType = NdisPhysicalMedium802_3;
    General.MtuSize = QCN_PACKET_LENGTH;
    General.MaxXmitLinkSpeed = General.MaxRcvLinkSpeed = QCN_LINK_SPEED;
    General.XmitLinkSpeed = General.RcvLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    General.MediaConnectState = MediaConnectStateDisconnected;
    General.MediaDuplexState = MediaDuplexStateFull;
    General.LookaheadSize = QCN_LOOKAHEAD;
    General.MacOptions = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK;
    General.SupportedPacketFilters = NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST | NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_BROADCAST;
    General.MaxMulticastListSize = 32;
    General.MacAddressLength = QCN_ADDRESS_LENGTH;
    RtlCopyMemory(General.PermanentMacAddress, Adapter->Lease.Station, QCN_ADDRESS_LENGTH);
    RtlCopyMemory(General.CurrentMacAddress, Adapter->Lease.Station, QCN_ADDRESS_LENGTH);
    General.AccessType = NET_IF_ACCESS_BROADCAST;
    General.DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    General.ConnectionType = NET_IF_CONNECTION_DEDICATED;
    General.IfType = IF_TYPE_ETHERNET_CSMACD;
    General.IfConnectorPresent = TRUE;
    General.SupportedOidList = (PVOID)QcnSupportedRequests;
    General.SupportedOidListLength = QcnSupportedRequestsSize;
    return NdisMSetMiniportAttributes(Adapter->Handle, (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&General);
}

static
NDIS_STATUS
NTAPI
QcnInitializeAdapter(
    _In_ NDIS_HANDLE Handle,
    _In_ NDIS_HANDLE DriverContext,
    _In_ PNDIS_MINIPORT_INIT_PARAMETERS Parameters)
{
    /* Made up, and only seen inside this system: 02 marks such addresses */
    static const UCHAR Station[QCN_ADDRESS_LENGTH] = { 0x02, 'L', 'N', 'T', 'C', 1 }, Router[QCN_ADDRESS_LENGTH] = { 0x02, 'L', 'N', 'T', 'C', 2 };
    PQCN_ADAPTER Adapter;
    NDIS_STATUS Status;

    UNREFERENCED_PARAMETER(DriverContext);
    UNREFERENCED_PARAMETER(Parameters);
    Adapter = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Adapter), QCN_TAG);
    if (!Adapter)
        return NDIS_STATUS_RESOURCES;
    RtlZeroMemory(Adapter, sizeof(*Adapter));
    Adapter->Handle = Handle;
    Adapter->Lookahead = QCN_LOOKAHEAD;
    RtlCopyMemory(Adapter->Lease.Station, Station, sizeof(Station));
    RtlCopyMemory(Adapter->Lease.Router, Router, sizeof(Router));
    KeInitializeSpinLock(&Adapter->Lock);
    KeInitializeEvent(&Adapter->OpenDone, NotificationEvent, TRUE);

    Status = QcnCreateTraffic(Adapter);
    if (Status == NDIS_STATUS_SUCCESS)
        Status = QcnSetAttributes(Adapter);
    if (Status == NDIS_STATUS_SUCCESS &&
        !NT_SUCCESS(IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange, PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
                                                   (PVOID)&GUID_QCCELL_NETWORK, QcnDriverObject, QcnInterfaceChanged, Adapter, &Adapter->Notification)))
    {
        Status = NDIS_STATUS_FAILURE;
    }
    if (Status != NDIS_STATUS_SUCCESS)
    {
        DPRINT1("qcomcell: the adapter did not start: %lx\n", Status);
        QcnDeleteTraffic(Adapter);
        ExFreePoolWithTag(Adapter, QCN_TAG);
    }
    return Status;
}

static
VOID
NTAPI
QcnHalt(
    _In_ NDIS_HANDLE Context,
    _In_ NDIS_HALT_ACTION Action)
{
    PQCN_ADAPTER Adapter = Context;

    UNREFERENCED_PARAMETER(Action);
    ASSERT(!Adapter->Running);
    QcnCloseModem(Adapter);
    KeFlushQueuedDpcs();
    QcnDeleteTraffic(Adapter);
    ExFreePoolWithTag(Adapter, QCN_TAG);
}

static
VOID
NTAPI
QcnCancelRequest(
    _In_ NDIS_HANDLE Context,
    _In_ PVOID Id)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Id);
}

static
VOID
NTAPI
QcnDeviceEvent(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_DEVICE_PNP_EVENT Event)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Event);
}

static
VOID
NTAPI
QcnShutdown(
    _In_ NDIS_HANDLE Context,
    _In_ NDIS_SHUTDOWN_ACTION Action)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Action);
}

static
VOID
NTAPI
QcnUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    NdisMDeregisterMiniportDriver(QcnDriverHandle);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS Driver = { { 0 } };

    QcnDriverObject = DriverObject;
    Driver.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    Driver.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_2;
    Driver.Header.Size = sizeof(Driver);
    Driver.MajorNdisVersion = 6;
    Driver.MinorNdisVersion = 30;
    Driver.MajorDriverVersion = 1;
    Driver.InitializeHandlerEx = QcnInitializeAdapter;
    Driver.HaltHandlerEx = QcnHalt;
    Driver.UnloadHandler = QcnUnload;
    Driver.PauseHandler = QcnPause;
    Driver.RestartHandler = QcnContinue;
    Driver.OidRequestHandler = QcnRequest;
    Driver.SendNetBufferListsHandler = QcnSend;
    Driver.ReturnNetBufferListsHandler = QcnReturn;
    Driver.CancelSendHandler = QcnCancelSend;
    Driver.CancelOidRequestHandler = QcnCancelRequest;
    Driver.DevicePnPEventNotifyHandler = QcnDeviceEvent;
    Driver.ShutdownHandlerEx = QcnShutdown;
    return (NTSTATUS)NdisMRegisterMiniportDriver(DriverObject, RegistryPath, NULL, &Driver, &QcnDriverHandle);
}
