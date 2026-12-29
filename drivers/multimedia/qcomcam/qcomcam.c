/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver entry, start and stop of the device
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"
#include <acpitabl.h>
#include <devpropdef.h>
#include <devpkey.h>

/* Upright pictures. The first uses every sample, the second is cut for video, the others make one pixel from four samples. */
static const CAM_MODE CamModes[CAM_COUNT][CAM_MODE_COUNT] =
{
    { { 1512, 2016, 1 }, { 1080, 1920, 1 }, { 720, 960, 2 }, { 480, 640, 2 } },
    { { 1232, 1640, 1 }, { 1080, 1440, 1 }, { 600, 800, 2 }, { 480, 640, 2 } },
};

/* The name of the interface, the one that people see, and the side of the phone */
static const struct
{
    PWSTR Reference;
    PCWSTR Friendly;
    ACPI_PLD_PANEL Panel;
} CamNames[CAM_COUNT] =
{
    { L"rear", L"Rear Camera", AcpiPldPanelBack },
    { L"front", L"Front Camera", AcpiPldPanelFront },
};

static
BOOLEAN
CamLinkHasReference(
    _In_z_ PCWSTR Link,
    _In_z_ PCWSTR Reference)
{
    PCWSTR Last = wcsrchr(Link, L'\\');

    return Last && _wcsicmp(Last + 1, Reference) == 0;
}

static
VOID
CamDescribeInterfaces(
    _In_ PCAM_CAMERA Camera)
{
    UNICODE_STRING Value = RTL_CONSTANT_STRING(L"FriendlyName"), Name;
    ULONG Category, Index = Camera->Unit->Index;
    ACPI_PLD_V2_BUFFER Location = { 0 };
    PWSTR Links, Link;
    NTSTATUS Status;
    HANDLE Key;

    PAGED_CODE();
    /* No rotation: the driver turns the pictures itself */
    Location.Revision = 2;
    Location.IgnoreColor = 1;
    Location.UserVisible = 1;
    Location.Panel = CamNames[Index].Panel;
    for (Category = 0; Category < Camera->Filter->CategoriesCount; ++Category)
    {
        if (!NT_SUCCESS(IoGetDeviceInterfaces(&Camera->Filter->Categories[Category], Camera->Device->KsDevice->PhysicalDeviceObject,
                                              DEVICE_INTERFACE_INCLUDE_NONACTIVE, &Links)))
        {
            continue;
        }
        for (Link = Links; *Link; Link += wcslen(Link) + 1)
        {
            if (!CamLinkHasReference(Link, CamNames[Index].Reference))
                continue;
            RtlInitUnicodeString(&Name, Link);
            Status = IoSetDeviceInterfacePropertyData(&Name, &DEVPKEY_Device_PhysicalDeviceLocation, LOCALE_NEUTRAL, 0,
                                                      DEVPROP_TYPE_BINARY, sizeof(Location), &Location);
            if (!NT_SUCCESS(Status))
                DPRINT1("qcomcam: the location of the %S camera is not stored, 0x%08lx\n", CamNames[Index].Reference, Status);
            if (!NT_SUCCESS(IoOpenDeviceInterfaceRegistryKey(&Name, KEY_SET_VALUE, &Key)))
                continue;
            ZwSetValueKey(Key, &Value, 0, REG_SZ, (PVOID)CamNames[Index].Friendly, (ULONG)(wcslen(CamNames[Index].Friendly) + 1) * sizeof(WCHAR));
            ZwClose(Key);
        }
        ExFreePool(Links);
    }
}

static
VOID
CamDetect(
    _Inout_ PCAM_DEVICE Device,
    _Inout_ PCAM_CAMERA Camera)
{
    NTSTATUS Status;

    if (Camera->Line.Type != CmResourceTypeInterrupt)
    {
        DPRINT1("qcomcam: the %s has no interrupt\n", Camera->Unit->Sensor->Name);
        return;
    }
    ExAcquireFastMutex(&Device->Lock);
    Status = CamUnitPowerUp(&Device->Hardware, Camera->Unit);
    if (NT_SUCCESS(Status))
    {
        Status = CamSensorIdentify(&Device->Hardware, Camera->Unit);
        /* Pictures do not depend on the motor */
        if (NT_SUCCESS(Status) && Camera->Unit->Index == CAM_REAR)
            Camera->HasLens = NT_SUCCESS(CamLensIdentify(&Device->Hardware));
        CamUnitPowerDown(&Device->Hardware, Camera->Unit);
    }
    ExReleaseFastMutex(&Device->Lock);
    Camera->Found = NT_SUCCESS(Status);
}

static
NTSTATUS
CamPublish(
    _Inout_ PCAM_CAMERA Camera)
{
    PDEVICE_OBJECT Self = Camera->Device->KsDevice->FunctionalDeviceObject;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Camera->Filter)
        Status = CamBuildFilter(Camera);
    if (NT_SUCCESS(Status))
    {
        Status = KsCreateFilterFactory(Self, Camera->Filter, CamNames[Camera->Unit->Index].Reference, NULL,
                                       KSCREATE_ITEM_FREEONSTOP, NULL, NULL, &Camera->Factory);
    }
    if (!NT_SUCCESS(Status))
        return Status;
    Camera->Factory->Context = Camera;
    CamDescribeInterfaces(Camera);
    DPRINT1("qcomcam: %s ready (%s)\n", Camera->Unit->Index == CAM_REAR ? "rear camera" : "front camera", Camera->Unit->Sensor->Name);
    return STATUS_SUCCESS;
}

static
PCAM_DEVICE
CamCreateDevice(
    _In_ PKSDEVICE KsDevice)
{
    PCAM_DEVICE Device = ExAllocatePoolZero(NonPagedPool, sizeof(*Device), CAM_TAG);
    ULONG Index;

    if (!Device)
        return NULL;
    if (!NT_SUCCESS(KsAddItemToObjectBag(KsDevice->Bag, Device, ExFreePool)))
    {
        ExFreePoolWithTag(Device, CAM_TAG);
        return NULL;
    }
    Device->KsDevice = KsDevice;
    ExInitializeFastMutex(&Device->Lock);
    for (Index = 0; Index < CAM_COUNT; ++Index)
    {
        PCAM_CAMERA Camera = &Device->Cameras[Index];

        Camera->Device = Device;
        Camera->Unit = &Device->Hardware.Units[Index];
        Camera->Modes = CamModes[Index];
        KeInitializeEvent(&Camera->Wake, SynchronizationEvent, FALSE);
        KeInitializeEvent(&Camera->JobDone, SynchronizationEvent, FALSE);
        KeInitializeSemaphore(&Camera->Job, 0, MAXLONG);
        KeInitializeMutex(&Camera->TorchLock, 0);
        ExInitializeFastMutex(&Camera->FocusLock);
        CamResetFocus(&Camera->Order);
        KeInitializeDpc(&Camera->Dpc, CamFrameDpc, Camera);
    }
    KsDevice->Context = Device;
    return Device;
}

static
NTSTATUS
NTAPI
CamPnpStart(
    _In_ PKSDEVICE KsDevice,
    _In_ PIRP Irp,
    _In_opt_ PCM_RESOURCE_LIST Translated,
    _In_opt_ PCM_RESOURCE_LIST Untranslated)
{
    PCAM_DEVICE Device = KsDevice->Context;
    ULONG Index, Published = 0;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(Untranslated);
    PAGED_CODE();
    if (!Device)
        Device = CamCreateDevice(KsDevice);
    if (!Device)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = CamMapHardware(Device, Translated);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomcam: the hardware is not usable: %lx\n", Status);
        return Status;
    }
    Status = STATUS_NO_SUCH_DEVICE;
    for (Index = 0; Index < CAM_COUNT; ++Index)
    {
        CamDetect(Device, &Device->Cameras[Index]);
        if (!Device->Cameras[Index].Found)
            continue;
        Status = CamPublish(&Device->Cameras[Index]);
        if (NT_SUCCESS(Status))
            ++Published;
    }
    /* One camera is enough */
    if (Published)
        return STATUS_SUCCESS;
    CamUnmapHardware(Device);
    return Status;
}

static
VOID
NTAPI
CamPnpStop(
    _In_ PKSDEVICE KsDevice,
    _In_ PIRP Irp)
{
    PCAM_DEVICE Device = KsDevice->Context;

    UNREFERENCED_PARAMETER(Irp);
    if (Device)
        CamUnmapHardware(Device);
}

/* TODO: the cameras do not stop for a suspend yet */
static const KSDEVICE_DISPATCH CamDeviceDispatch =
{
    .Start = CamPnpStart,
    .Stop = CamPnpStop,
    .Remove = CamPnpStop,
};

static const KSDEVICE_DESCRIPTOR CamDeviceDescriptor =
{
    &CamDeviceDispatch, 0, NULL
};

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    return KsInitializeDriver(DriverObject, RegistryPath, &CamDeviceDescriptor);
}
