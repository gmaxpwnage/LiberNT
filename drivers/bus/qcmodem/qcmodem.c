/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry and Plug and Play
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "qcmodem.h"

DRIVER_INITIALIZE DriverEntry;

static
NTSTATUS
QcmStartDevice(
    _Inout_ PQCM_DEVICE Device)
{
    NTSTATUS Status;

    if (Device->Thread)
        return STATUS_DEVICE_BUSY;
    Status = QcmFindHardware(Device);
    if (NT_SUCCESS(Status))
        Status = QcmStartThread(Device);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcmodem: the modem could not be described: %lx\n", Status);
        QcmUnmapHardware(Device);
        return Status;
    }
    Status = IoSetDeviceInterfaceState(&Device->InterfaceName, TRUE);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcmodem: the Wi-Fi driver cannot find this device: %lx\n", Status);
    return STATUS_SUCCESS;
}

/* FIXME: the modem processor keeps running, so it cannot be started again */
static
VOID
QcmStopDevice(
    _Inout_ PQCM_DEVICE Device)
{
    if (!Device->Thread)
        return;
    if (!NT_SUCCESS(IoSetDeviceInterfaceState(&Device->InterfaceName, FALSE)))
        DPRINT1("qcmodem: the device interface stays enabled\n");
    QcmStopThread(Device);
    QcmFreeFiles(Device);
    QcmUnmapHardware(Device);
    Device->Thread = NULL;
}

static
NTSTATUS
QcmQueryInterface(
    _In_ PQCM_DEVICE Device,
    _In_ PIO_STACK_LOCATION Stack)
{
    PINTERFACE Interface = Stack->Parameters.QueryInterface.Interface;

    if (Stack->Parameters.QueryInterface.Version != QCWLAN_FIRMWARE_VERSION ||
        Stack->Parameters.QueryInterface.Size < sizeof(QCWLAN_FIRMWARE_INTERFACE))
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (!Device->Thread)
        return STATUS_DEVICE_NOT_READY;
    QcmFillInterface(Device, (PQCWLAN_FIRMWARE_INTERFACE)Interface);
    return STATUS_SUCCESS;
}

static
NTSTATUS
QcmCompleteRequest(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
NTAPI
QcmPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCM_DEVICE Device = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS Status;

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = IoForwardIrpSynchronously(Device->Lower, Irp) ? Irp->IoStatus.Status : STATUS_UNSUCCESSFUL;
            if (NT_SUCCESS(Status))
                Status = QcmStartDevice(Device);
            return QcmCompleteRequest(Irp, Status);

        case IRP_MN_QUERY_INTERFACE:
            if (IsEqualGUID(Stack->Parameters.QueryInterface.InterfaceType, &GUID_QCWLAN_FIRMWARE))
                return QcmCompleteRequest(Irp, QcmQueryInterface(Device, Stack));
            break;

        /* The modem cannot be started a second time */
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
            if (Device->Thread)
                return QcmCompleteRequest(Irp, STATUS_UNSUCCESSFUL);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            QcmStopDevice(Device);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            QcmStopDevice(Device);
            RtlFreeUnicodeString(&Device->InterfaceName);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Device->Lower, Irp);
            IoDetachDevice(Device->Lower);
            IoDeleteDevice(DeviceObject);
            return Status;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Device->Lower, Irp);
}

static
NTSTATUS
NTAPI
QcmPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCM_DEVICE Device = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Device->Lower, Irp);
}

static
NTSTATUS
NTAPI
QcmPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCM_DEVICE Device = DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Device->Lower, Irp);
}

/* The Wi-Fi driver opens this device to ask for the interface */
static
NTSTATUS
NTAPI
QcmCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Information = 0;
    return QcmCompleteRequest(Irp, STATUS_SUCCESS);
}

static
NTSTATUS
NTAPI
QcmAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT Pdo)
{
    PDEVICE_OBJECT Fdo;
    PQCM_DEVICE Device;
    NTSTATUS Status;

    Status = IoCreateDevice(DriverObject, sizeof(QCM_DEVICE), NULL, FILE_DEVICE_CONTROLLER, FILE_DEVICE_SECURE_OPEN, FALSE, &Fdo);
    if (!NT_SUCCESS(Status))
        return Status;
    Device = Fdo->DeviceExtension;
    RtlZeroMemory(Device, sizeof(*Device));
    Device->Self = Fdo;
    Device->Pdo = Pdo;
    KeInitializeEvent(&Device->WorkEvent, SynchronizationEvent, FALSE);
    KeInitializeMutex(&Device->ClientLock, 0);
    InitializeListHead(&Device->Files);
    Status = IoRegisterDeviceInterface(Pdo, &GUID_QCWLAN_FIRMWARE, NULL, &Device->InterfaceName);
    if (!NT_SUCCESS(Status))
    {
        IoDeleteDevice(Fdo);
        return Status;
    }
    Device->Lower = IoAttachDeviceToDeviceStack(Fdo, Pdo);
    if (!Device->Lower)
    {
        RtlFreeUnicodeString(&Device->InterfaceName);
        IoDeleteDevice(Fdo);
        return STATUS_NO_SUCH_DEVICE;
    }
    Fdo->Flags |= DO_POWER_PAGABLE;
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    ULONG Index;

    UNREFERENCED_PARAMETER(RegistryPath);
    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; ++Index)
        DriverObject->MajorFunction[Index] = QcmPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = QcmCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = QcmCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = QcmCreateClose;
    DriverObject->MajorFunction[IRP_MJ_PNP] = QcmPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = QcmPower;
    DriverObject->DriverExtension->AddDevice = QcmAddDevice;
    return STATUS_SUCCESS;
}
