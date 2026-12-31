/*
 * PROJECT:     LiberNT Qualcomm Sensor HID Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shows the sensors behind the audio processor as HID sensors
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <hidport.h>
#include <hidusage.h>
#include <initguid.h>
#include <wdmguid.h>
#include <libernt/drivers/qcsensor.h>
#include "report.h"

#define SENSOR_TAG                  'nScQ'
#define SENSOR_VENDOR_ID            0x05c6

typedef struct _SENSOR_STATE
{
    SENSOR_FEATURE_REPORT Feature;
    BOOLEAN HaveValue;
    BOOLEAN Undelivered;
    LONG Values[SENSOR_AXES];
} SENSOR_STATE, *PSENSOR_STATE;

typedef struct _SENSOR_DEVICE
{
    PDEVICE_OBJECT LowerDevice;
    PDRIVER_OBJECT DriverObject;

    /* The modem driver, which can come later than this device */
    PVOID Notification;
    UNICODE_STRING SourceName;
    WORK_QUEUE_ITEM OpenItem;
    KEVENT OpenDone;
    PFILE_OBJECT SourceFile;
    QCSENSOR_SOURCE_INTERFACE Source;
    BOOLEAN Attached;

    /* The lock protects what follows */
    KSPIN_LOCK Lock;
    LIST_ENTRY PendingReads;
    BOOLEAN Started;
    ULONG NextSensor;
    SENSOR_STATE Sensors[QcSensorCount];
} SENSOR_DEVICE, *PSENSOR_DEVICE;

DRIVER_INITIALIZE DriverEntry;

static
PSENSOR_DEVICE
SensorGetDevice(
    _In_ PDEVICE_OBJECT DeviceObject)
{
    return ((PHID_DEVICE_EXTENSION)DeviceObject->DeviceExtension)->MiniDeviceExtension;
}

static
VOID
SensorBuildInput(
    _In_ PSENSOR_DEVICE Device,
    _In_ ULONG Sensor,
    _In_ UCHAR Event,
    _Out_ PSENSOR_INPUT_REPORT Report)
{
    PSENSOR_STATE State = &Device->Sensors[Sensor];

    RtlZeroMemory(Report, sizeof(*Report));
    Report->ReportId = SENSOR_REPORT_ID(Sensor);
    Report->SensorState = State->HaveValue ? SENSOR_STATE_READY : SENSOR_STATE_NO_DATA;
    Report->SensorEvent = Event;
    if (Sensor == QcSensorProximity)
        Report->OutOfRange = (UCHAR)State->Values[0];
    else
        RtlCopyMemory(Report->Values, State->Values, SensorInputLength(Sensor) - FIELD_OFFSET(SENSOR_INPUT_REPORT, Values));
}

static
VOID
SensorCompleteRead(
    _Inout_ PIRP Irp,
    _In_ const SENSOR_INPUT_REPORT *Report)
{
    ULONG Length = SensorInputLength(Report->ReportId - 1);

    RtlCopyMemory(Irp->UserBuffer, Report, Length);
    Irp->IoStatus.Information = Length;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

/* Called with the lock held */
static
PIRP
SensorTakeRead(
    _Inout_ PSENSOR_DEVICE Device)
{
    PIRP Irp;

    while (!IsListEmpty(&Device->PendingReads))
    {
        Irp = CONTAINING_RECORD(RemoveHeadList(&Device->PendingReads), IRP, Tail.Overlay.ListEntry);
        if (IoSetCancelRoutine(Irp, NULL))
            return Irp;
        InitializeListHead(&Irp->Tail.Overlay.ListEntry);
    }
    return NULL;
}

/* Called with the lock held. Takes turns, so that a quick sensor does not keep the others waiting. */
static
BOOLEAN
SensorTakeReport(
    _Inout_ PSENSOR_DEVICE Device,
    _Out_ PSENSOR_INPUT_REPORT Report)
{
    ULONG Count, Sensor;

    for (Count = 0; Count < QcSensorCount; ++Count)
    {
        Sensor = (Device->NextSensor + Count) % QcSensorCount;
        if (!Device->Sensors[Sensor].Undelivered)
            continue;
        Device->Sensors[Sensor].Undelivered = FALSE;
        Device->NextSensor = Sensor + 1;
        SensorBuildInput(Device, Sensor, SENSOR_EVENT_DATA_UPDATED, Report);
        return TRUE;
    }
    return FALSE;
}

static
VOID
NTAPI
SensorSample(
    _In_ PVOID Context,
    _In_ ULONG Sensor,
    _In_reads_(Count) const LONG *Values,
    _In_ ULONG Count)
{
    PSENSOR_DEVICE Device = Context;
    PSENSOR_STATE State;
    SENSOR_INPUT_REPORT Report;
    PIRP Irp = NULL;
    KIRQL OldIrql;
    ULONG Index;

    if (Sensor >= QcSensorCount || Count < (Sensor <= QcSensorCompass ? SENSOR_AXES : 1))
        return;
    State = &Device->Sensors[Sensor];
    KeAcquireSpinLock(&Device->Lock, &OldIrql);
    for (Index = 0; Index < SENSOR_AXES && Index < Count; ++Index)
        State->Values[Index] = SensorConvert(Sensor, Values[Index]);
    State->HaveValue = TRUE;
    if (Device->Started && SensorRate(&State->Feature))
    {
        State->Undelivered = TRUE;
        Irp = SensorTakeRead(Device);
        if (Irp && !SensorTakeReport(Device, &Report))
            ASSERT(FALSE);
    }
    KeReleaseSpinLock(&Device->Lock, OldIrql);
    if (Irp)
        SensorCompleteRead(Irp, &Report);
}

static
VOID
SensorApplyRate(
    _In_ PSENSOR_DEVICE Device,
    _In_ ULONG Sensor)
{
    /* The settings have changed before this looks for the source, or the source was there before it looks at the settings */
    KeMemoryBarrier();
    if (Device->Attached)
        Device->Source.Switch(Device->Source.Context, Sensor, SensorRate(&Device->Sensors[Sensor].Feature));
}

static
VOID
NTAPI
SensorCancelRead(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PSENSOR_DEVICE Device = SensorGetDevice(DeviceObject);
    KIRQL OldIrql;

    IoReleaseCancelSpinLock(Irp->CancelIrql);
    KeAcquireSpinLock(&Device->Lock, &OldIrql);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
    KeReleaseSpinLock(&Device->Lock, OldIrql);
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

static
NTSTATUS
SensorComplete(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status)
{
    Irp->IoStatus.Status = Status;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
SensorReadReport(
    _Inout_ PSENSOR_DEVICE Device,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    SENSOR_INPUT_REPORT Report;
    KIRQL OldIrql;

    Irp->IoStatus.Information = 0;
    if (!Irp->UserBuffer || Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(Report))
        return SensorComplete(Irp, STATUS_INVALID_USER_BUFFER);
    KeAcquireSpinLock(&Device->Lock, &OldIrql);
    if (!Device->Started)
    {
        KeReleaseSpinLock(&Device->Lock, OldIrql);
        return SensorComplete(Irp, STATUS_DEVICE_NOT_READY);
    }
    if (SensorTakeReport(Device, &Report))
    {
        KeReleaseSpinLock(&Device->Lock, OldIrql);
        SensorCompleteRead(Irp, &Report);
        return STATUS_SUCCESS;
    }
    IoMarkIrpPending(Irp);
    InsertTailList(&Device->PendingReads, &Irp->Tail.Overlay.ListEntry);
    IoSetCancelRoutine(Irp, SensorCancelRead);
    if (Irp->Cancel && IoSetCancelRoutine(Irp, NULL))
    {
        RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
        KeReleaseSpinLock(&Device->Lock, OldIrql);
        SensorComplete(Irp, STATUS_CANCELLED);
        return STATUS_PENDING;
    }
    KeReleaseSpinLock(&Device->Lock, OldIrql);
    return STATUS_PENDING;
}

static
NTSTATUS
SensorCopyOut(
    _Inout_ PIRP Irp,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    if (!Irp->UserBuffer || IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength < Length)
        return STATUS_BUFFER_TOO_SMALL;
    RtlCopyMemory(Irp->UserBuffer, Data, Length);
    Irp->IoStatus.Information = Length;
    return STATUS_SUCCESS;
}

static
NTSTATUS
SensorTransfer(
    _Inout_ PSENSOR_DEVICE Device,
    _Inout_ PIRP Irp,
    _In_ ULONG Code)
{
    PHID_XFER_PACKET Packet = Irp->UserBuffer;
    SENSOR_FEATURE_REPORT Feature;
    SENSOR_INPUT_REPORT Input;
    PSENSOR_STATE State;
    KIRQL OldIrql;
    ULONG Sensor, Length;

    if (!Packet || !Packet->reportBuffer || !Packet->reportId || Packet->reportId > QcSensorCount)
        return STATUS_INVALID_PARAMETER;
    Sensor = Packet->reportId - 1;
    State = &Device->Sensors[Sensor];
    Length = Code == IOCTL_HID_GET_INPUT_REPORT ? SensorInputLength(Sensor) : sizeof(Feature);
    if (Packet->reportBufferLen < Length)
        return STATUS_INVALID_BUFFER_SIZE;

    if (Code == IOCTL_HID_SET_FEATURE)
    {
        RtlCopyMemory(&Feature, Packet->reportBuffer, sizeof(Feature));
        if (!Feature.ReportingState || Feature.ReportingState > SENSOR_REPORTING_STATES ||
            !Feature.PowerState || Feature.PowerState > SENSOR_POWER_STATES)
        {
            return STATUS_INVALID_PARAMETER;
        }
    }
    KeAcquireSpinLock(&Device->Lock, &OldIrql);
    if (Code == IOCTL_HID_SET_FEATURE)
    {
        State->Feature.ReportingState = Feature.ReportingState;
        State->Feature.PowerState = Feature.PowerState;
        State->Feature.Interval = Feature.Interval;
        if (!SensorRate(&State->Feature))
        {
            State->Undelivered = FALSE;
            State->HaveValue = FALSE;
        }
    }
    Feature = State->Feature;
    Feature.ReportId = Packet->reportId;
    Feature.SensorState = State->HaveValue ? SENSOR_STATE_READY : SENSOR_STATE_NO_DATA;
    SensorBuildInput(Device, Sensor, SENSOR_EVENT_POLL_RESPONSE, &Input);
    KeReleaseSpinLock(&Device->Lock, OldIrql);

    if (Code == IOCTL_HID_SET_FEATURE)
        SensorApplyRate(Device, Sensor);
    else if (Code == IOCTL_HID_GET_FEATURE)
        RtlCopyMemory(Packet->reportBuffer, &Feature, Length);
    else
        RtlCopyMemory(Packet->reportBuffer, &Input, Length);
    Irp->IoStatus.Information = Length;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SensorInternalDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PSENSOR_DEVICE Device = SensorGetDevice(DeviceObject);
    ULONG Code = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.IoControlCode;
    HID_DEVICE_ATTRIBUTES Attributes;
    HID_DESCRIPTOR Descriptor;

    if (Code == IOCTL_HID_READ_REPORT)
        return SensorReadReport(Device, Irp);
    Irp->IoStatus.Information = 0;
    if (!Device->Started)
        return SensorComplete(Irp, STATUS_DEVICE_NOT_READY);
    switch (Code)
    {
        case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
            RtlZeroMemory(&Descriptor, sizeof(Descriptor));
            Descriptor.bLength = sizeof(Descriptor);
            Descriptor.bDescriptorType = HID_HID_DESCRIPTOR_TYPE;
            Descriptor.bcdHID = 0x0111;
            Descriptor.bNumDescriptors = 1;
            Descriptor.DescriptorList[0].bReportType = HID_REPORT_DESCRIPTOR_TYPE;
            Descriptor.DescriptorList[0].wReportLength = sizeof(SensorDescriptor);
            return SensorComplete(Irp, SensorCopyOut(Irp, &Descriptor, sizeof(Descriptor)));

        case IOCTL_HID_GET_REPORT_DESCRIPTOR:
            return SensorComplete(Irp, SensorCopyOut(Irp, SensorDescriptor, sizeof(SensorDescriptor)));

        case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
            RtlZeroMemory(&Attributes, sizeof(Attributes));
            Attributes.Size = sizeof(Attributes);
            Attributes.VendorID = SENSOR_VENDOR_ID;
            return SensorComplete(Irp, SensorCopyOut(Irp, &Attributes, sizeof(Attributes)));

        case IOCTL_HID_GET_FEATURE:
        case IOCTL_HID_SET_FEATURE:
        case IOCTL_HID_GET_INPUT_REPORT:
            return SensorComplete(Irp, SensorTransfer(Device, Irp, Code));

        case IOCTL_HID_ACTIVATE_DEVICE:
        case IOCTL_HID_DEACTIVATE_DEVICE:
            return SensorComplete(Irp, STATUS_SUCCESS);
    }
    return SensorComplete(Irp, STATUS_NOT_SUPPORTED);
}

static
NTSTATUS
SensorQuerySource(
    _Inout_ PSENSOR_DEVICE Device,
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
    Stack->Parameters.QueryInterface.InterfaceType = &GUID_QCSENSOR_SOURCE;
    Stack->Parameters.QueryInterface.Size = sizeof(Device->Source);
    Stack->Parameters.QueryInterface.Version = QCSENSOR_SOURCE_VERSION;
    Stack->Parameters.QueryInterface.Interface = (PINTERFACE)&Device->Source;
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
SensorOpenSource(
    _In_ PVOID Context)
{
    PSENSOR_DEVICE Device = Context;
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status;
    ULONG Sensor;

    PAGED_CODE();
    ASSERT(!Device->Attached);
    Status = IoGetDeviceObjectPointer(&Device->SourceName, FILE_READ_ATTRIBUTES, &Device->SourceFile, &DeviceObject);
    if (NT_SUCCESS(Status))
    {
        Status = SensorQuerySource(Device, DeviceObject);
        if (NT_SUCCESS(Status))
        {
            Status = Device->Source.Attach(Device->Source.Context, SensorSample, Device);
            if (!NT_SUCCESS(Status))
                Device->Source.InterfaceDereference(Device->Source.Context);
        }
        if (!NT_SUCCESS(Status))
        {
            ObDereferenceObject(Device->SourceFile);
            Device->SourceFile = NULL;
        }
    }
    DbgPrint("qcomsensor: the way to the sensors: %lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        Device->Attached = TRUE;
        /* Somebody can already want samples */
        for (Sensor = 0; Sensor < QcSensorCount; ++Sensor)
            SensorApplyRate(Device, Sensor);
    }
    KeSetEvent(&Device->OpenDone, IO_NO_INCREMENT, FALSE);
}

/* Opening the device has to wait until this has returned */
static
NTSTATUS
NTAPI
SensorSourceChanged(
    _In_ PVOID Notification,
    _In_ PVOID Context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION Change = Notification;
    PSENSOR_DEVICE Device = Context;

    PAGED_CODE();
    if (!IsEqualGUID(&Change->Event, &GUID_DEVICE_INTERFACE_ARRIVAL) || Device->SourceName.Buffer)
        return STATUS_SUCCESS;
    Device->SourceName.Buffer = ExAllocatePoolWithTag(NonPagedPool, Change->SymbolicLinkName->Length, SENSOR_TAG);
    if (!Device->SourceName.Buffer)
        return STATUS_SUCCESS;
    Device->SourceName.MaximumLength = Change->SymbolicLinkName->Length;
    RtlCopyUnicodeString(&Device->SourceName, Change->SymbolicLinkName);
    KeClearEvent(&Device->OpenDone);
    ExInitializeWorkItem(&Device->OpenItem, SensorOpenSource, Device);
    ExQueueWorkItem(&Device->OpenItem, DelayedWorkQueue);
    return STATUS_SUCCESS;
}

static
VOID
SensorStop(
    _Inout_ PSENSOR_DEVICE Device)
{
    PIRP Irp;
    KIRQL OldIrql;

    PAGED_CODE();
    if (Device->Notification)
        IoUnregisterPlugPlayNotification(Device->Notification);
    Device->Notification = NULL;
    KeWaitForSingleObject(&Device->OpenDone, Executive, KernelMode, FALSE, NULL);
    if (Device->Attached)
    {
        Device->Attached = FALSE;
        Device->Source.Detach(Device->Source.Context);
        Device->Source.InterfaceDereference(Device->Source.Context);
        ObDereferenceObject(Device->SourceFile);
    }
    if (Device->SourceName.Buffer)
        ExFreePoolWithTag(Device->SourceName.Buffer, SENSOR_TAG);
    Device->SourceName.Buffer = NULL;

    do
    {
        KeAcquireSpinLock(&Device->Lock, &OldIrql);
        Device->Started = FALSE;
        Irp = SensorTakeRead(Device);
        KeReleaseSpinLock(&Device->Lock, OldIrql);
        if (Irp)
            SensorComplete(Irp, STATUS_DEVICE_NOT_CONNECTED);
    } while (Irp);
}

static
NTSTATUS
SensorStart(
    _Inout_ PSENSOR_DEVICE Device)
{
    NTSTATUS Status;
    ULONG Sensor;

    PAGED_CODE();
    RtlZeroMemory(Device->Sensors, sizeof(Device->Sensors));
    for (Sensor = 0; Sensor < QcSensorCount; ++Sensor)
    {
        Device->Sensors[Sensor].Feature.ReportingState = SENSOR_REPORTING_NO_EVENTS;
        Device->Sensors[Sensor].Feature.PowerState = SENSOR_POWER_D0;
        Device->Sensors[Sensor].Feature.Interval = 1000 / SENSOR_DEFAULT_RATE;
    }
    Device->Started = TRUE;
    Status = IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange, PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
                                            (PVOID)&GUID_QCSENSOR_SOURCE, Device->DriverObject, SensorSourceChanged, Device, &Device->Notification);
    if (!NT_SUCCESS(Status))
        SensorStop(Device);
    return Status;
}

static
NTSTATUS
NTAPI
SensorPnpCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static
NTSTATUS
NTAPI
SensorPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PSENSOR_DEVICE Device = SensorGetDevice(DeviceObject);
    KEVENT Event;
    NTSTATUS Status;

    switch (IoGetCurrentIrpStackLocation(Irp)->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            KeInitializeEvent(&Event, NotificationEvent, FALSE);
            IoCopyCurrentIrpStackLocationToNext(Irp);
            IoSetCompletionRoutine(Irp, SensorPnpCompletion, &Event, TRUE, TRUE, TRUE);
            Status = IoCallDriver(Device->LowerDevice, Irp);
            if (Status == STATUS_PENDING)
            {
                KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
                Status = Irp->IoStatus.Status;
            }
            if (NT_SUCCESS(Status))
                Status = SensorStart(Device);
            return SensorComplete(Irp, Status);

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
        case IRP_MN_REMOVE_DEVICE:
            SensorStop(Device);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Device->LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
SensorPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(SensorGetDevice(DeviceObject)->LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
SensorPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(SensorGetDevice(DeviceObject)->LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
SensorCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    Irp->IoStatus.Information = 0;
    return SensorComplete(Irp, STATUS_SUCCESS);
}

static
NTSTATUS
NTAPI
SensorAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PHID_DEVICE_EXTENSION HidExtension = DeviceObject->DeviceExtension;
    PSENSOR_DEVICE Device = HidExtension->MiniDeviceExtension;

    RtlZeroMemory(Device, sizeof(*Device));
    Device->DriverObject = DriverObject;
    Device->LowerDevice = HidExtension->NextDeviceObject;
    KeInitializeSpinLock(&Device->Lock);
    KeInitializeEvent(&Device->OpenDone, NotificationEvent, TRUE);
    InitializeListHead(&Device->PendingReads);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
SensorUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    HID_MINIDRIVER_REGISTRATION Registration;

    DriverObject->MajorFunction[IRP_MJ_CREATE] = SensorCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = SensorCreateClose;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = SensorInternalDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = SensorPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = SensorPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = SensorPassThrough;
    DriverObject->DriverExtension->AddDevice = SensorAddDevice;
    DriverObject->DriverUnload = SensorUnload;

    RtlZeroMemory(&Registration, sizeof(Registration));
    Registration.Revision = HID_REVISION;
    Registration.DriverObject = DriverObject;
    Registration.RegistryPath = RegistryPath;
    Registration.DeviceExtensionSize = sizeof(SENSOR_DEVICE);
    Registration.DevicesArePolled = FALSE;
    return HidRegisterMinidriver(&Registration);
}
