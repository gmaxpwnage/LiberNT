/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The torch control of the rear camera, and the flash driver behind it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"
#include "camguid.h"
#include <libernt/drivers/qcomflash.h>

#define CAM_TORCH_MODES             (KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON | KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON_ADJUSTABLEPOWER)

typedef struct _CAM_TORCH_DATA
{
    KSCAMERA_EXTENDEDPROP_HEADER Header;
    KSCAMERA_EXTENDEDPROP_VALUE Power;
} CAM_TORCH_DATA, *PCAM_TORCH_DATA;

static
VOID
CamLockTorch(
    _Inout_ PCAM_CAMERA Camera)
{
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    KeWaitForSingleObject(&Camera->TorchLock, Executive, KernelMode, FALSE, NULL);
}

static
VOID
CamUnlockTorch(
    _Inout_ PCAM_CAMERA Camera)
{
    KeReleaseMutex(&Camera->TorchLock, FALSE);
}

/* The caller frees the list */
static
NTSTATUS
CamFindFlash(
    _Out_ PWSTR *Links)
{
    NTSTATUS Status = IoGetDeviceInterfaces(&GUID_DEVINTERFACE_QCOM_CAMERA_FLASH, NULL, 0, Links);

    if (!NT_SUCCESS(Status))
        return Status;
    if (**Links)
        return STATUS_SUCCESS;
    ExFreePool(*Links);
    return STATUS_NOT_FOUND;
}

/* The caller holds the lock */
static
NTSTATUS
CamSendTorch(
    _In_ PCAM_CAMERA Camera,
    _In_ const CAM_TORCH *Torch)
{
    QCOM_FLASH_TORCH Request;
    IO_STATUS_BLOCK Block;
    NTSTATUS Status;
    KEVENT Done;
    PIRP Irp;

    ASSERT(Camera->FlashFile);
    Request.On = Torch->Mode != KSCAMERA_EXTENDEDPROP_VIDEOTORCH_OFF;
    Request.Percent = Torch->Mode == KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON_ADJUSTABLEPOWER ? Torch->Percent : QCOM_FLASH_DEFAULT_PERCENT;
    KeInitializeEvent(&Done, NotificationEvent, FALSE);
    Irp = IoBuildDeviceIoControlRequest(IOCTL_QCOM_FLASH_SET_TORCH, Camera->FlashDevice, &Request, sizeof(Request), NULL, 0, TRUE,
                                        &Done, &Block);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    IoGetNextIrpStackLocation(Irp)->FileObject = Camera->FlashFile;
    Status = IoCallDriver(Camera->FlashDevice, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Done, Executive, KernelMode, FALSE, NULL);
        Status = Block.Status;
    }
    return Status;
}

/* From here until CamCloseFlash no flashlight program can use the LED. Pictures do not depend on it. */
VOID
CamOpenFlash(
    _Inout_ PCAM_CAMERA Camera,
    _In_ PKSFILTER Filter)
{
    PCAM_TORCH Torch = Filter->Context;
    UNICODE_STRING Name;
    NTSTATUS Status;
    PWSTR Links;

    /* The context of a front filter is still that of its factory */
    if (Camera->Unit->Index != CAM_REAR)
        return;
    CamLockTorch(Camera);
    ASSERT(!Camera->FlashFile);
    Status = CamFindFlash(&Links);
    if (NT_SUCCESS(Status))
    {
        RtlInitUnicodeString(&Name, Links);
        Status = IoGetDeviceObjectPointer(&Name, FILE_READ_DATA | FILE_WRITE_DATA, &Camera->FlashFile, &Camera->FlashDevice);
        if (!NT_SUCCESS(Status))
            Camera->FlashFile = NULL;
        ExFreePool(Links);
    }
    if (NT_SUCCESS(Status))
    {
        Camera->FlashUser = Filter;
        if (Torch->Mode != KSCAMERA_EXTENDEDPROP_VIDEOTORCH_OFF)
            Status = CamSendTorch(Camera, Torch);
    }
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomcam: no flash: %lx\n", Status);
    CamUnlockTorch(Camera);
}

VOID
CamCloseFlash(
    _Inout_ PCAM_CAMERA Camera)
{
    CamLockTorch(Camera);
    if (Camera->FlashFile)
        ObDereferenceObject(Camera->FlashFile);
    Camera->FlashFile = NULL;
    Camera->FlashDevice = NULL;
    Camera->FlashUser = NULL;
    CamUnlockTorch(Camera);
}

static
NTSTATUS
CamCheckTorchData(
    _Inout_ PIRP Irp,
    _In_ ULONG Length)
{
    if (!Length)
    {
        Irp->IoStatus.Information = sizeof(CAM_TORCH_DATA);
        return STATUS_BUFFER_OVERFLOW;
    }
    return Length < sizeof(CAM_TORCH_DATA) ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
CamGetTorch(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    ULONG Length = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;
    PKSFILTER Filter = KsGetFilterFromIrp(Irp);
    PCAM_CAMERA Camera = KsFilterGetParentFilterFactory(Filter)->Context;
    PCAM_TORCH Torch = Filter->Context;
    PCAM_TORCH_DATA Data = Buffer;
    NTSTATUS Status;
    PWSTR Links;

    UNREFERENCED_PARAMETER(Request);
    Irp->IoStatus.Information = 0;
    Status = CamFindFlash(&Links);
    if (!NT_SUCCESS(Status))
        return Status;
    ExFreePool(Links);
    Status = CamCheckTorchData(Irp, Length);
    if (!NT_SUCCESS(Status))
        return Status;
    RtlZeroMemory(Data, sizeof(*Data));
    Data->Header.Version = 1;
    Data->Header.PinId = KSCAMERA_EXTENDEDPROP_FILTERSCOPE;
    Data->Header.Size = sizeof(*Data);
    Data->Header.Capability = CAM_TORCH_MODES;
    CamLockTorch(Camera);
    Data->Header.Flags = Torch->Mode;
    Data->Power.Value.ull = Torch->Percent;
    CamUnlockTorch(Camera);
    Irp->IoStatus.Information = sizeof(*Data);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
CamSetTorch(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    ULONG Length = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;
    PKSFILTER Filter = KsGetFilterFromIrp(Irp);
    PCAM_CAMERA Camera = KsFilterGetParentFilterFactory(Filter)->Context;
    PCAM_TORCH Torch = Filter->Context;
    const CAM_TORCH_DATA *Data = Buffer;
    CAM_TORCH New;
    NTSTATUS Status;
    PWSTR Links;

    UNREFERENCED_PARAMETER(Request);
    Irp->IoStatus.Information = 0;
    Status = CamFindFlash(&Links);
    if (!NT_SUCCESS(Status))
        return Status;
    ExFreePool(Links);
    Status = CamCheckTorchData(Irp, Length);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Data->Header.Flags != KSCAMERA_EXTENDEDPROP_VIDEOTORCH_OFF && Data->Header.Flags != KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON &&
        Data->Header.Flags != KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON_ADJUSTABLEPOWER)
    {
        return STATUS_INVALID_PARAMETER;
    }
    if (Data->Header.Flags == KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON_ADJUSTABLEPOWER && Data->Power.Value.ull > 100)
        return STATUS_INVALID_PARAMETER;

    CamLockTorch(Camera);
    New = *Torch;
    New.Mode = Data->Header.Flags;
    if (New.Mode == KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON_ADJUSTABLEPOWER)
        New.Percent = (UCHAR)Data->Power.Value.ull;
    /* Without a stream the LED waits for one */
    if (Camera->FlashUser == Filter)
        Status = CamSendTorch(Camera, &New);
    if (NT_SUCCESS(Status))
        *Torch = New;
    CamUnlockTorch(Camera);
    return Status;
}

static
NTSTATUS
NTAPI
CamFilterCreate(
    _In_ PKSFILTER Filter,
    _In_ PIRP Irp)
{
    PCAM_TORCH Torch = CamAllocateInBag(Filter->Bag, sizeof(*Torch));

    UNREFERENCED_PARAMETER(Irp);
    if (!Torch)
        return STATUS_INSUFFICIENT_RESOURCES;
    Torch->Mode = KSCAMERA_EXTENDEDPROP_VIDEOTORCH_OFF;
    Torch->Percent = QCOM_FLASH_DEFAULT_PERCENT;
    Filter->Context = Torch;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
CamFilterClose(
    _In_ PKSFILTER Filter,
    _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Irp);
    CamForgetFocusUser(KsFilterGetParentFilterFactory(Filter)->Context, Filter);
    return STATUS_SUCCESS;
}

const KSFILTER_DISPATCH CamTorchDispatch = { CamFilterCreate, CamFilterClose, NULL, NULL };

/* TODO: KSPROPERTY_CAMERACONTROL_EXTENDED_FLASHMODE and _FOCUSPRIORITY, which need a pin for still pictures */
static const KSPROPERTY_ITEM CamExtendedItems[] =
{
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_CAMERACONTROL_EXTENDED_TORCHMODE, CamGetTorch, sizeof(KSPROPERTY), 0, CamSetTorch, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSMODE, CamGetFocusMode, sizeof(KSPROPERTY), 0, CamSetFocusMode, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSSTATE, CamGetFocusState, sizeof(KSPROPERTY), 0, NULL, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_CAMERACONTROL_EXTENDED_ROI_CONFIGCAPS, CamGetRegionLimits, sizeof(KSPROPERTY), 0, NULL, NULL, 0, NULL, NULL, 0),
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_CAMERACONTROL_EXTENDED_ROI_ISPCONTROL, CamGetRegion, sizeof(KSPROPERTY), 0, CamSetRegion, NULL, 0, NULL, NULL, 0)
};

static const KSPROPERTY_SET CamControlSets[] =
{
    DEFINE_KSPROPERTY_SET(&CAM_CONTROL_EXTENDED, RTL_NUMBER_OF(CamExtendedItems), CamExtendedItems, 0, NULL),
    DEFINE_KSPROPERTY_SET(&CAM_CONTROL_CAMERA, CAM_FOCUS_ITEM_COUNT, CamFocusItems, 0, NULL)
};

static const KSEVENT_SET CamEventSets[] =
{
    DEFINE_KSEVENT_SET(&CAM_EVENT_EXTENDED, CAM_FOCUS_EVENT_COUNT, CamFocusEvents)
};

const KSAUTOMATION_TABLE CamRearControls =
{
    .PropertySetsCount = RTL_NUMBER_OF(CamControlSets),
    .PropertyItemSize = sizeof(KSPROPERTY_ITEM),
    .PropertySets = CamControlSets,
    .EventSetsCount = RTL_NUMBER_OF(CamEventSets),
    .EventItemSize = sizeof(KSEVENT_ITEM),
    .EventSets = CamEventSets,
};
