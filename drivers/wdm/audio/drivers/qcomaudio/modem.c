/*
 * PROJECT:     LiberNT Qualcomm Loudspeaker Audio Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds the modem driver, which has the way to the loudspeaker
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "qcomaudio.h"
#include <wdmguid.h>

static
NTSTATUS
QcaQueryModem(
    _Inout_ PQCA_DEVICE Device,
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
    Stack->Parameters.QueryInterface.InterfaceType = &GUID_QCAUDIO_PLAYBACK;
    Stack->Parameters.QueryInterface.Size = sizeof(Device->Modem);
    Stack->Parameters.QueryInterface.Version = QCAUDIO_PLAYBACK_VERSION;
    Stack->Parameters.QueryInterface.Interface = (PINTERFACE)&Device->Modem;
    Status = IoCallDriver(DeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Result.Status;
    }
    return Status;
}

VOID
QcaSwitchModem(
    _Inout_ PQCA_DEVICE Device)
{
    /* The state has changed before this looks for the modem, or the modem was there before it looks at the state */
    KeMemoryBarrier();
    if (Device->Attached)
        Device->Modem.Switch(Device->Modem.Context, Device->Running);
}

static
VOID
NTAPI
QcaOpenModem(
    _In_ PVOID Context)
{
    PQCA_DEVICE Device = Context;
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status;

    PAGED_CODE();
    ASSERT(!Device->Attached);
    Status = IoGetDeviceObjectPointer(&Device->ModemName, FILE_READ_ATTRIBUTES, &Device->ModemFile, &DeviceObject);
    if (NT_SUCCESS(Status))
    {
        Status = QcaQueryModem(Device, DeviceObject);
        if (NT_SUCCESS(Status))
        {
            Status = Device->Modem.Attach(Device->Modem.Context, QcaRender, Device);
            if (!NT_SUCCESS(Status))
                Device->Modem.InterfaceDereference(Device->Modem.Context);
        }
        if (!NT_SUCCESS(Status))
        {
            ObDereferenceObject(Device->ModemFile);
            Device->ModemFile = NULL;
        }
    }
    DPRINT1("qcomaudio: the way to the loudspeaker: %lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        Device->Attached = TRUE;
        /* A stream can already run */
        QcaSwitchModem(Device);
    }
    KeSetEvent(&Device->OpenDone, IO_NO_INCREMENT, FALSE);
}

/* Opening the device has to wait until this has returned */
static
NTSTATUS
NTAPI
QcaInterfaceChanged(
    _In_ PVOID Notification,
    _In_ PVOID Context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION Change = Notification;
    PQCA_DEVICE Device = Context;

    PAGED_CODE();
    if (!IsEqualGUID(&Change->Event, &GUID_DEVICE_INTERFACE_ARRIVAL) || Device->ModemName.Buffer)
        return STATUS_SUCCESS;
    Device->ModemName.Buffer = ExAllocatePoolWithTag(NonPagedPool, Change->SymbolicLinkName->Length, QCA_TAG);
    if (!Device->ModemName.Buffer)
        return STATUS_SUCCESS;
    Device->ModemName.MaximumLength = Change->SymbolicLinkName->Length;
    RtlCopyUnicodeString(&Device->ModemName, Change->SymbolicLinkName);
    KeClearEvent(&Device->OpenDone);
    ExInitializeWorkItem(&Device->OpenItem, QcaOpenModem, Device);
    ExQueueWorkItem(&Device->OpenItem, DelayedWorkQueue);
    return STATUS_SUCCESS;
}

NTSTATUS
QcaFindModem(
    _Inout_ PQCA_DEVICE Device,
    _In_ PDRIVER_OBJECT DriverObject)
{
    PAGED_CODE();
    return IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange, PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
                                          (PVOID)&GUID_QCAUDIO_PLAYBACK, DriverObject, QcaInterfaceChanged, Device, &Device->Notification);
}

VOID
QcaCloseModem(
    _Inout_ PQCA_DEVICE Device)
{
    PAGED_CODE();
    if (Device->Notification)
        IoUnregisterPlugPlayNotification(Device->Notification);
    Device->Notification = NULL;
    KeWaitForSingleObject(&Device->OpenDone, Executive, KernelMode, FALSE, NULL);
    if (Device->Attached)
    {
        Device->Attached = FALSE;
        Device->Modem.Detach(Device->Modem.Context);
        Device->Modem.InterfaceDereference(Device->Modem.Context);
        ObDereferenceObject(Device->ModemFile);
    }
    if (Device->ModemName.Buffer)
        ExFreePoolWithTag(Device->ModemName.Buffer, QCA_TAG);
    Device->ModemName.Buffer = NULL;
}
