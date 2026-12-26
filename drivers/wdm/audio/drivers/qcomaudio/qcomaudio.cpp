/*
 * PROJECT:     LiberNT Qualcomm Loudspeaker Audio Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry and Plug and Play
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomaudio.h"

C_ASSERT(FIELD_OFFSET(QCA_EXTENSION, Device) >= PORT_CLASS_DEVICE_EXTENSION_SIZE);

extern "C" DRIVER_INITIALIZE DriverEntry;

static
NTSTATUS
QcaAddPart(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PRESOURCELIST Resources,
    _In_ PCWSTR Name,
    _In_ REFCLSID PortClass,
    _In_ PUNKNOWN Miniport,
    _Out_ PUNKNOWN *Unknown)
{
    PPORT Port;
    NTSTATUS Status;

    *Unknown = NULL;
    Status = PcNewPort(&Port, PortClass);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = Port->Init(DeviceObject, Irp, Miniport, NULL, Resources);
    if (NT_SUCCESS(Status))
        Status = PcRegisterSubdevice(DeviceObject, const_cast<PWSTR>(Name), Port);
    if (NT_SUCCESS(Status))
        Status = Port->QueryInterface(IID_IUnknown, reinterpret_cast<PVOID *>(Unknown));
    Port->Release();
    return Status;
}

static
NTSTATUS
NTAPI
QcaStartDevice(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PRESOURCELIST Resources)
{
    PQCA_EXTENSION Extension = static_cast<PQCA_EXTENSION>(DeviceObject->DeviceExtension);
    PUNKNOWN Topology = NULL, Wave = NULL, TopologyPort = NULL, WavePort = NULL;
    PQCA_DEVICE Device;
    NTSTATUS Status;

    PAGED_CODE();
    ASSERT(!Extension->Device);
    Device = static_cast<PQCA_DEVICE>(ExAllocatePoolWithTag(NonPagedPool, sizeof(*Device), QCA_TAG));
    if (!Device)
        return STATUS_INSUFFICIENT_RESOURCES;
    QcaInitialize(Device);

    Status = QcaCreateTopology(Device, &Topology);
    if (NT_SUCCESS(Status))
        Status = QcaAddPart(DeviceObject, Irp, Resources, L"Topology", CLSID_PortTopology, Topology, &TopologyPort);
    if (NT_SUCCESS(Status))
        Status = QcaCreateWave(Device, &Wave);
    if (NT_SUCCESS(Status))
        Status = QcaAddPart(DeviceObject, Irp, Resources, L"Wave", CLSID_PortWaveRT, Wave, &WavePort);
    if (NT_SUCCESS(Status))
        Status = PcRegisterPhysicalConnection(DeviceObject, WavePort, 1, TopologyPort, 0);
    if (NT_SUCCESS(Status))
        Status = QcaFindModem(Device, DeviceObject->DriverObject);
    if (WavePort)
        WavePort->Release();
    if (TopologyPort)
        TopologyPort->Release();
    if (Wave)
        Wave->Release();
    if (Topology)
        Topology->Release();
    DPRINT1("qcomaudio: start: %lx\n", Status);
    if (NT_SUCCESS(Status))
        Extension->Device = Device;
    else
        QcaDereference(Device);
    return Status;
}

static
NTSTATUS
NTAPI
QcaPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCA_EXTENSION Extension = static_cast<PQCA_EXTENSION>(DeviceObject->DeviceExtension);
    PQCA_DEVICE Device = Extension->Device;

    switch (IoGetCurrentIrpStackLocation(Irp)->MinorFunction)
    {
        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
        case IRP_MN_REMOVE_DEVICE:
            if (!Device)
                break;
            Extension->Device = NULL;
            QcaCloseModem(Device);
            QcaDereference(Device);
            break;
    }
    return PcDispatchIrp(DeviceObject, Irp);
}

static
NTSTATUS
NTAPI
QcaAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT Pdo)
{
    return PcAddAdapterDevice(DriverObject, Pdo, QcaStartDevice, 2, sizeof(QCA_EXTENSION));
}

extern "C"
NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    NTSTATUS Status = PcInitializeAdapterDriver(DriverObject, RegistryPath, QcaAddDevice);

    if (NT_SUCCESS(Status))
        DriverObject->MajorFunction[IRP_MJ_PNP] = QcaPnp;
    return Status;
}
