/*
 * PROJECT:     LiberNT Qualcomm Flash Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Device, its two interfaces and the requests to them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "qcomflash.h"
#include <wdf.h>
#include <acpitabl.h>
#include <devpropdef.h>
#include <devpkey.h>

#define NDEBUG
#include <debug.h>

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(FLASH_STATE, FlashGetState)

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD FlashDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE FlashPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE FlashReleaseHardware;
static EVT_WDF_DEVICE_D0_ENTRY FlashD0Entry;
static EVT_WDF_DEVICE_D0_EXIT FlashD0Exit;
static EVT_WDF_DEVICE_FILE_CREATE FlashFileCreate;
static EVT_WDF_FILE_CLEANUP FlashFileCleanup;
static EVT_WDF_FILE_CLOSE FlashFileClose;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL FlashDeviceControl;
static EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL FlashInternalControl;

/* Both interfaces lead to the same device, and the end of the name tells which one was opened */
static const UNICODE_STRING FlashLampName = RTL_CONSTANT_STRING(L"lamp");
static const UNICODE_STRING FlashCameraName = RTL_CONSTANT_STRING(L"camera");

VOID
FlashNotify(
    _In_ PFLASH_STATE State,
    _In_ const GUID *Event)
{
    WDFDEVICE Device = WdfObjectContextGetObject(State);
    TARGET_DEVICE_CUSTOM_NOTIFICATION Notification;
    NTSTATUS Status;

    RtlZeroMemory(&Notification, sizeof(Notification));
    Notification.Version = 1;
    Notification.Size = sizeof(Notification);
    Notification.Event = *Event;
    Notification.NameBufferOffset = -1;
    /* The other routine waits for the programs */
    Status = IoReportTargetDeviceChangeAsynchronous(WdfDeviceWdmGetPhysicalDevice(Device), &Notification, NULL, NULL);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomflash: flashlight programs were not told: %lx\n", Status);
}

static
NTSTATUS
FlashPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST Raw,
    _In_ WDFCMRESLIST Translated)
{
    PFLASH_STATE State = FlashGetState(Device);
    QCOM_SPMI_ARBITER Arbiter = { 0 };
    FDT_DRIVER_TREE Tree;
    ULONG Number, Bus;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Translated);
    PAGED_CODE();
    Status = FdtDriverOpen(WdfDeviceWdmGetPhysicalDevice(Device), &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = FlashLedDescribe(&Tree, &State->Led, &Number);
    if (NT_SUCCESS(Status))
    {
        Bus = FdtDriverFindParentNode(&Tree, FdtDriverFindParentNode(&Tree, Tree.Node));
        Status = Bus == FDT_NO_NODE ? STATUS_DEVICE_CONFIGURATION_ERROR : QcomSpmiOpen(&Tree, Bus, &Arbiter);
        if (NT_SUCCESS(Status))
            Status = QcomSpmiMapBlock(&Arbiter, Number, &State->Led.Block);
        QcomSpmiClose(&Arbiter);
    }
    FdtDriverClose(&Tree);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomflash: the hardware is not usable: %lx\n", Status);
    return Status;
}

static
NTSTATUS
FlashReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST Translated)
{
    PFLASH_STATE State = FlashGetState(Device);

    UNREFERENCED_PARAMETER(Translated);
    ASSERT(!State->Emitting);
    QcomSpmiUnmapBlock(&State->Led.Block);
    return STATUS_SUCCESS;
}

static
NTSTATUS
FlashD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE Previous)
{
    PFLASH_STATE State = FlashGetState(Device);
    NTSTATUS Status = FlashPowerUp(State);

    UNREFERENCED_PARAMETER(Previous);
    DPRINT1("qcomflash: start %lx, channels %x, highest code %u\n", Status, State->Led.Channels, State->Led.TopCode);
    return Status;
}

static
NTSTATUS
FlashD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE Target)
{
    UNREFERENCED_PARAMETER(Target);
    FlashPowerDown(FlashGetState(Device));
    return STATUS_SUCCESS;
}

static
BOOLEAN
FlashIsName(
    _In_ WDFFILEOBJECT File,
    _In_ PCUNICODE_STRING Name)
{
    PUNICODE_STRING Opened = WdfFileObjectGetFileName(File);
    UNICODE_STRING Rest;

    if (!Opened || Opened->Length < sizeof(WCHAR) || Opened->Buffer[0] != L'\\')
        return FALSE;
    Rest.Buffer = Opened->Buffer + 1;
    Rest.Length = Rest.MaximumLength = Opened->Length - sizeof(WCHAR);
    return RtlEqualUnicodeString(&Rest, Name, TRUE);
}

static
VOID
FlashFileCreate(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request,
    _In_ WDFFILEOBJECT File)
{
    PFLASH_STATE State = FlashGetState(Device);
    NTSTATUS Status = STATUS_OBJECT_NAME_NOT_FOUND;

    if (FlashIsName(File, &FlashLampName))
        Status = FlashOpenLamp(State, File);
    else if (FlashIsName(File, &FlashCameraName))
        Status = WdfRequestGetRequestorMode(Request) == KernelMode ? FlashOpenCamera(State, File) : STATUS_ACCESS_DENIED;
    WdfRequestComplete(Request, Status);
}

/* A program that registered for notifications keeps the file object, so its light goes out with the handle */
static
VOID
FlashFileCleanup(
    _In_ WDFFILEOBJECT File)
{
    FlashCloseLamp(FlashGetState(WdfFileObjectGetDevice(File)), File);
}

/* The camera driver has no handle after IoGetDeviceObjectPointer, only the file object */
static
VOID
FlashFileClose(
    _In_ WDFFILEOBJECT File)
{
    FlashCloseCamera(FlashGetState(WdfFileObjectGetDevice(File)), File);
}

static
VOID
FlashDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputLength,
    _In_ size_t InputLength,
    _In_ ULONG Code)
{
    PIRP Irp = WdfRequestWdmGetIrp(Request);
    ULONG_PTR Information;
    NTSTATUS Status;

    Status = FlashLampControl(FlashGetState(WdfIoQueueGetDevice(Queue)), WdfRequestGetFileObject(Request), Code,
                              Irp->AssociatedIrp.SystemBuffer, InputLength, OutputLength, &Information);
    WdfRequestCompleteWithInformation(Request, Status, Information);
}

static
VOID
FlashInternalControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputLength,
    _In_ size_t InputLength,
    _In_ ULONG Code)
{
    PQCOM_FLASH_TORCH Torch;
    NTSTATUS Status = STATUS_INVALID_DEVICE_REQUEST;

    UNREFERENCED_PARAMETER(OutputLength);
    UNREFERENCED_PARAMETER(InputLength);
    if (Code == IOCTL_QCOM_FLASH_SET_TORCH)
    {
        Status = WdfRequestRetrieveInputBuffer(Request, sizeof(*Torch), (PVOID *)&Torch, NULL);
        if (NT_SUCCESS(Status))
            Status = FlashSetTorch(FlashGetState(WdfIoQueueGetDevice(Queue)), WdfRequestGetFileObject(Request), Torch);
    }
    WdfRequestComplete(Request, Status);
}

/* Tells Windows.Devices.Enumeration that the lamp is on the back */
static
NTSTATUS
FlashPublishPanel(
    _In_ WDFDEVICE Device)
{
    ACPI_PLD_V2_BUFFER Location;
    UNICODE_STRING Link;
    WDFSTRING String;
    NTSTATUS Status;

    Status = WdfStringCreate(NULL, WDF_NO_OBJECT_ATTRIBUTES, &String);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = WdfDeviceRetrieveDeviceInterfaceString(Device, &GUID_DEVINTERFACE_LAMP, &FlashLampName, String);
    if (NT_SUCCESS(Status))
    {
        WdfStringGetUnicodeString(String, &Link);
        RtlZeroMemory(&Location, sizeof(Location));
        Location.Revision = 2;
        Location.IgnoreColor = 1;
        Location.UserVisible = 1;
        Location.Panel = AcpiPldPanelBack;
        Status = IoSetDeviceInterfacePropertyData(&Link, &DEVPKEY_Device_PhysicalDeviceLocation, LOCALE_NEUTRAL, 0,
                                                  DEVPROP_TYPE_BINARY, sizeof(Location), &Location);
    }
    WdfObjectDelete(String);
    return Status;
}

static
NTSTATUS
FlashDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS Power;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_FILEOBJECT_CONFIG Files;
    WDF_IO_QUEUE_CONFIG Queue;
    WDFDEVICE Device;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Driver);
    PAGED_CODE();
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&Power);
    Power.EvtDevicePrepareHardware = FlashPrepareHardware;
    Power.EvtDeviceReleaseHardware = FlashReleaseHardware;
    Power.EvtDeviceD0Entry = FlashD0Entry;
    Power.EvtDeviceD0Exit = FlashD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &Power);
    WDF_FILEOBJECT_CONFIG_INIT(&Files, FlashFileCreate, FlashFileClose, FlashFileCleanup);
    WdfDeviceInitSetFileObjectConfig(Init, &Files, WDF_NO_OBJECT_ATTRIBUTES);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, FLASH_STATE);
    Attributes.ExecutionLevel = WdfExecutionLevelPassive;
    Status = WdfDeviceCreate(&Init, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
        return Status;
    FlashInitialize(FlashGetState(Device));

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&Queue, WdfIoQueueDispatchSequential);
    Queue.EvtIoDeviceControl = FlashDeviceControl;
    Queue.EvtIoInternalDeviceControl = FlashInternalControl;
    Status = WdfIoQueueCreate(Device, &Queue, WDF_NO_OBJECT_ATTRIBUTES, NULL);
    if (NT_SUCCESS(Status))
        Status = WdfDeviceCreateDeviceInterface(Device, &GUID_DEVINTERFACE_LAMP, &FlashLampName);
    if (NT_SUCCESS(Status))
        Status = WdfDeviceCreateDeviceInterface(Device, &GUID_DEVINTERFACE_QCOM_CAMERA_FLASH, &FlashCameraName);
    if (NT_SUCCESS(Status))
        Status = FlashPublishPanel(Device);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomflash: the device was not set up: %lx\n", Status);
    return Status;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;

    WDF_DRIVER_CONFIG_INIT(&Config, FlashDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
}
