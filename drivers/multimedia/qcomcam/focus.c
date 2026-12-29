/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The focus controls of the rear camera
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"
#include "camguid.h"

#define CAM_FOCUS_MODES             (KSPROPERTY_CAMERACONTROL_FLAGS_AUTO | KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL)
/* VT_I4 */
#define CAM_TYPE_LONG               3

#define FOCUS_AUTO                  KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_AUTO
#define FOCUS_MANUAL                KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_MANUAL
#define FOCUS_LOCK                  KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_LOCK
#define FOCUS_CONTINUOUS            KSCAMERA_EXTENDEDPROP_FOCUS_CONTINUOUS
#define FOCUS_FULL_RANGE            KSCAMERA_EXTENDEDPROP_FOCUS_RANGE_FULLRANGE
#define FOCUS_ASYNC                 (KSCAMERA_EXTENDEDPROP_CAPS_ASYNCCONTROL | KSCAMERA_EXTENDEDPROP_CAPS_CANCELLABLE)

typedef struct _CAM_FOCUS_DATA
{
    KSCAMERA_EXTENDEDPROP_HEADER Header;
    KSCAMERA_EXTENDEDPROP_VIDEOPROCSETTING Setting;
} CAM_FOCUS_DATA, *PCAM_FOCUS_DATA;

typedef struct _CAM_FOCUS_STATE_DATA
{
    KSCAMERA_EXTENDEDPROP_HEADER Header;
    KSCAMERA_EXTENDEDPROP_VALUE Value;
} CAM_FOCUS_STATE_DATA, *PCAM_FOCUS_STATE_DATA;

typedef struct _CAM_REGION_LIMITS
{
    KSCAMERA_EXTENDEDPROP_HEADER Header;
    KSCAMERA_EXTENDEDPROP_ROI_CONFIGCAPSHEADER List;
    KSCAMERA_EXTENDEDPROP_ROI_CONFIGCAPS Focus;
} CAM_REGION_LIMITS, *PCAM_REGION_LIMITS;

/* Without a region it ends after List */
typedef struct _CAM_REGION_DATA
{
    KSCAMERA_EXTENDEDPROP_HEADER Header;
    KSCAMERA_EXTENDEDPROP_ROI_ISPCONTROLHEADER List;
    KSCAMERA_EXTENDEDPROP_ROI_ISPCONTROL Control;
    KSCAMERA_EXTENDEDPROP_ROI_FOCUS Focus;
} CAM_REGION_DATA, *PCAM_REGION_DATA;

#define CAM_NO_REGION_SIZE          FIELD_OFFSET(CAM_REGION_DATA, Control)

const KSEVENT_ITEM CamFocusEvents[CAM_FOCUS_EVENT_COUNT] =
{
    DEFINE_KSEVENT_ITEM(KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSMODE, sizeof(KSEVENTDATA), 0, NULL, NULL, NULL),
    DEFINE_KSEVENT_ITEM(KSPROPERTY_CAMERACONTROL_EXTENDED_ROI_ISPCONTROL, sizeof(KSEVENTDATA), 0, NULL, NULL, NULL)
};
C_ASSERT(CAM_FOCUS_EVENT_COUNT == CamFocusControlCount);

static
PCAM_CAMERA
CamFromRequest(
    _In_ PIRP Irp)
{
    return KsFilterGetParentFilterFactory(KsGetFilterFromIrp(Irp))->Context;
}

static
VOID
CamWakeLens(
    _Inout_ PCAM_CAMERA Camera)
{
    InterlockedExchange(&Camera->NewFocus, TRUE);
    KeSetEvent(&Camera->Wake, IO_NO_INCREMENT, FALSE);
}

/* The caller of this and the next functions holds the lock, which keeps the filter from closing */
static
VOID
CamEndOrder(
    _Inout_ PCAM_CAMERA Camera,
    _In_ NTSTATUS Result)
{
    PKSFILTER Filter = Camera->FocusUser;

    ASSERT(KeGetCurrentIrql() == APC_LEVEL);
    ASSERT(Camera->FocusControl < CamFocusControlCount);
    if (!Filter)
        return;
    Camera->FocusUser = NULL;
    Camera->FocusResults[Camera->FocusControl] = Result;
    KsGenerateEvents(Filter, &CAM_EVENT_EXTENDED, CamFocusEvents[Camera->FocusControl].EventId, 0, NULL, NULL, NULL);
}

static
VOID
CamBeginOrder(
    _Inout_ PCAM_CAMERA Camera,
    _In_ PKSFILTER Filter,
    _In_ CAM_FOCUS_CONTROL Control)
{
    ASSERT(KeGetCurrentIrql() == APC_LEVEL);
    /* The same program hears only of the end of its new order */
    if (Camera->FocusUser != Filter || Camera->FocusControl != Control)
        CamEndOrder(Camera, STATUS_CANCELLED);
    Camera->LastOrder = Camera->Order;
    Camera->FocusUser = Camera->FocusOwner = Filter;
    Camera->FocusControl = Control;
}

/* Without a stream the lens waits for one */
static
VOID
CamObeyOrder(
    _Inout_ PCAM_CAMERA Camera,
    _In_ ULONGLONG Mode,
    _In_ ULONG Position)
{
    PCAM_FOCUS_ORDER Order = &Camera->Order;

    ASSERT(KeGetCurrentIrql() == APC_LEVEL);
    if (Mode & FOCUS_MANUAL)
    {
        ASSERT(Position <= CAM_LENS_RANGE);
        Order->Mode = FOCUS_MANUAL;
        CamFocusPlace(&Order->Focus, Position);
        CamWakeLens(Camera);
    }
    else if (Mode == FOCUS_LOCK)
    {
        if (!(Order->Mode & FOCUS_MANUAL))
            Order->Mode = FOCUS_LOCK;
        CamFocusLock(&Order->Focus);
    }
    else
    {
        ASSERT(Mode & (FOCUS_AUTO | FOCUS_CONTINUOUS));
        Order->Mode = Mode | FOCUS_FULL_RANGE;
        CamFocusStart(&Order->Focus, CAM_LENS_RANGE, (Mode & FOCUS_LOCK) != 0);
    }
    if (Mode & FOCUS_CONTINUOUS)
        CamEndOrder(Camera, STATUS_SUCCESS);
    else if (!Camera->LensRuns)
        CamEndOrder(Camera, (Mode & FOCUS_AUTO) ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS);
    else if (!CamFocusIsBusy(&Order->Focus))
        CamEndOrder(Camera, STATUS_SUCCESS);
}

/* The lens goes back to where it was */
static
NTSTATUS
CamCancelOrder(
    _Inout_ PCAM_CAMERA Camera,
    _In_ PKSFILTER Filter,
    _In_ CAM_FOCUS_CONTROL Control)
{
    NTSTATUS Status = STATUS_UNSUCCESSFUL;

    ExAcquireFastMutex(&Camera->FocusLock);
    if (Camera->FocusUser == Filter && Camera->FocusControl == Control)
    {
        Camera->Order = Camera->LastOrder;
        CamFocusReturn(&Camera->Order.Focus);
        CamWakeLens(Camera);
        CamEndOrder(Camera, STATUS_CANCELLED);
        Status = STATUS_SUCCESS;
    }
    ExReleaseFastMutex(&Camera->FocusLock);
    return Status;
}

VOID
CamResetFocus(
    _Out_ PCAM_FOCUS_ORDER Order)
{
    RtlZeroMemory(Order, sizeof(*Order));
    Order->Mode = FOCUS_AUTO | FOCUS_FULL_RANGE;
}

/* The lens keeps its place while the sensor starts again */
VOID
CamStartFocus(
    _Inout_ PCAM_CAMERA Camera,
    _In_ BOOLEAN LensRuns)
{
    PCAM_FOCUS Focus = &Camera->Order.Focus;

    ExAcquireFastMutex(&Camera->FocusLock);
    Camera->LensRuns = LensRuns;
    if (LensRuns && Focus->State != CamFocusLocked)
        CamFocusStart(Focus, CAM_LENS_RANGE, Focus->Once);
    ExReleaseFastMutex(&Camera->FocusLock);
    Camera->NewFocus = LensRuns;
}

VOID
CamStopFocus(
    _Inout_ PCAM_CAMERA Camera)
{
    ExAcquireFastMutex(&Camera->FocusLock);
    Camera->LensRuns = FALSE;
    CamEndOrder(Camera, STATUS_DEVICE_NOT_READY);
    ExReleaseFastMutex(&Camera->FocusLock);
}

VOID
CamFollowFocus(
    _Inout_ PCAM_CAMERA Camera)
{
    PCAM_FOCUS Focus = &Camera->Order.Focus;
    BOOLEAN Move, HasRegion;
    ULONG64 Sharpness;
    CAM_AREA Area;
    RECT Region;

    if (!Camera->HasLens)
        return;
    ExAcquireFastMutex(&Camera->FocusLock);
    HasRegion = Camera->Order.HasRegion;
    Region = Camera->Order.Region.Region;
    ExReleaseFastMutex(&Camera->FocusLock);
    if (HasRegion)
        CamRegionArea(&Camera->Raw, Camera->Mode, &Region, &Area);
    else
        CamMiddleArea(&Camera->Raw, &Area);
    Sharpness = CamMeasureSharpness(&Camera->Raw, &Area);

    ExAcquireFastMutex(&Camera->FocusLock);
    Move = Camera->LensRuns && CamFocusStep(Focus, Sharpness, Camera->Control.Settled);
    if (Move)
        CamWakeLens(Camera);
    if (Camera->LensRuns && !CamFocusIsBusy(Focus))
        CamEndOrder(Camera, STATUS_SUCCESS);
    ExReleaseFastMutex(&Camera->FocusLock);
}

/* What a program set through its filter ends with it */
VOID
CamForgetFocusUser(
    _Inout_ PCAM_CAMERA Camera,
    _In_ PKSFILTER Filter)
{
    ExAcquireFastMutex(&Camera->FocusLock);
    if (Camera->FocusUser == Filter)
        Camera->FocusUser = NULL;
    if (Camera->FocusOwner == Filter)
    {
        Camera->FocusOwner = NULL;
        Camera->Order.HasRegion = FALSE;
        CamObeyOrder(Camera, FOCUS_AUTO, 0);
    }
    ExReleaseFastMutex(&Camera->FocusLock);
}

static
NTSTATUS
NTAPI
CamGetFocus(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    PCAM_CAMERA Camera = CamFromRequest(Irp);
    PKSPROPERTY_CAMERACONTROL_S Data = Buffer;

    Irp->IoStatus.Information = 0;
    if (!Camera->HasLens)
        return STATUS_NOT_FOUND;
    Data->Property = *Request;
    Data->Capabilities = CAM_FOCUS_MODES;
    ExAcquireFastMutex(&Camera->FocusLock);
    Data->Value = Camera->Order.Focus.Position;
    Data->Flags = (Camera->Order.Mode & FOCUS_MANUAL) ? KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL : KSPROPERTY_CAMERACONTROL_FLAGS_AUTO;
    ExReleaseFastMutex(&Camera->FocusLock);
    Irp->IoStatus.Information = sizeof(*Data);
    return STATUS_SUCCESS;
}

/* The value counts only for manual focus */
static
NTSTATUS
NTAPI
CamSetFocus(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    PCAM_CAMERA Camera = CamFromRequest(Irp);
    const KSPROPERTY_CAMERACONTROL_S *Data = Buffer;
    BOOLEAN Manual = Data->Flags == KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL;

    UNREFERENCED_PARAMETER(Request);
    Irp->IoStatus.Information = 0;
    if (!Camera->HasLens)
        return STATUS_NOT_FOUND;
    if (!Manual && Data->Flags != KSPROPERTY_CAMERACONTROL_FLAGS_AUTO)
        return STATUS_INVALID_PARAMETER;
    if (Manual && (Data->Value < 0 || Data->Value > CAM_LENS_RANGE))
        return STATUS_INVALID_PARAMETER;

    ExAcquireFastMutex(&Camera->FocusLock);
    CamEndOrder(Camera, STATUS_CANCELLED);
    /* This control outlives its program, unlike the newer ones */
    Camera->FocusOwner = NULL;
    Camera->Order.HasRegion = FALSE;
    CamObeyOrder(Camera, Manual ? FOCUS_MANUAL : FOCUS_AUTO, Manual ? Data->Value : 0);
    ExReleaseFastMutex(&Camera->FocusLock);
    return STATUS_SUCCESS;
}

/* The range or the default */
static
NTSTATUS
NTAPI
CamDescribeFocus(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    ULONG Length = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;
    BOOLEAN Default = (Request->Flags & KSPROPERTY_TYPE_DEFAULTVALUES) != 0;
    PKSPROPERTY_DESCRIPTION Description = Buffer;
    PKSPROPERTY_MEMBERSHEADER Header = (PKSPROPERTY_MEMBERSHEADER)(Description + 1);
    PKSPROPERTY_STEPPING_LONG Range = (PKSPROPERTY_STEPPING_LONG)(Header + 1);
    ULONG Size = sizeof(*Description) + sizeof(*Header) + (Default ? sizeof(LONG) : sizeof(*Range));

    Irp->IoStatus.Information = 0;
    if (!CamFromRequest(Irp)->HasLens)
        return STATUS_NOT_FOUND;
    if (!Default && !(Request->Flags & KSPROPERTY_TYPE_BASICSUPPORT))
        return STATUS_SOME_NOT_MAPPED;
    if (Length == sizeof(ULONG))
    {
        *(PULONG)Buffer = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
        Irp->IoStatus.Information = sizeof(ULONG);
        return STATUS_SUCCESS;
    }
    if (Length < Size && Length != sizeof(*Description))
        return STATUS_BUFFER_TOO_SMALL;

    RtlZeroMemory(Buffer, min(Length, Size));
    Description->AccessFlags = KSPROPERTY_TYPE_GET | KSPROPERTY_TYPE_SET;
    Description->DescriptionSize = Size;
    Description->PropTypeSet.Set = CAM_PROPERTY_TYPES;
    Description->PropTypeSet.Id = CAM_TYPE_LONG;
    Description->MembersListCount = 1;
    Irp->IoStatus.Information = sizeof(*Description);
    if (Length < Size)
        return STATUS_SUCCESS;

    Header->MembersCount = 1;
    if (Default)
    {
        /* Far away, which is the zero that is there already */
        Header->MembersFlags = KSPROPERTY_MEMBER_VALUES;
        Header->MembersSize = sizeof(LONG);
        Header->Flags = KSPROPERTY_MEMBER_FLAG_DEFAULT;
    }
    else
    {
        Header->MembersFlags = KSPROPERTY_MEMBER_STEPPEDRANGES;
        Header->MembersSize = sizeof(*Range);
        Range->SteppingDelta = 1;
        Range->Bounds.SignedMaximum = CAM_LENS_RANGE;
    }
    Irp->IoStatus.Information = Size;
    return STATUS_SUCCESS;
}

const KSPROPERTY_ITEM CamFocusItems[CAM_FOCUS_ITEM_COUNT] =
{
    DEFINE_KSPROPERTY_ITEM(KSPROPERTY_CAMERACONTROL_FOCUS, CamGetFocus, sizeof(KSPROPERTY), sizeof(KSPROPERTY_CAMERACONTROL_S), CamSetFocus,
                           NULL, 0, NULL, CamDescribeFocus, 0)
};

/* Size is the smallest that holds an answer */
static
NTSTATUS
CamCheckExtended(
    _Inout_ PIRP Irp,
    _In_ ULONG Size)
{
    ULONG Length = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;

    Irp->IoStatus.Information = 0;
    if (!CamFromRequest(Irp)->HasLens)
        return STATUS_NOT_FOUND;
    if (!Length)
    {
        Irp->IoStatus.Information = Size;
        return STATUS_BUFFER_OVERFLOW;
    }
    return Length < Size ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;
}

static
BOOLEAN
CamIsHeaderGood(
    _In_ PIRP Irp,
    _In_ const KSCAMERA_EXTENDEDPROP_HEADER *Header,
    _In_ ULONG Size)
{
    return Header->Version == 1 && Header->PinId == KSCAMERA_EXTENDEDPROP_FILTERSCOPE && Header->Size >= Size &&
           Header->Size <= IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength;
}

static
VOID
CamFillHeader(
    _Inout_ PIRP Irp,
    _Out_ PKSCAMERA_EXTENDEDPROP_HEADER Header,
    _In_ ULONG Size)
{
    RtlZeroMemory(Header, Size);
    Header->Version = 1;
    Header->PinId = KSCAMERA_EXTENDEDPROP_FILTERSCOPE;
    Header->Size = Size;
    Irp->IoStatus.Information = Size;
}

/* The modes that look for the focus by themselves, which a region can have as well */
static
BOOLEAN
CamIsAutoMode(
    _In_ ULONGLONG Mode)
{
    Mode &= ~FOCUS_FULL_RANGE;
    return Mode == FOCUS_AUTO || Mode == (FOCUS_AUTO | FOCUS_LOCK) || Mode == FOCUS_CONTINUOUS;
}

NTSTATUS
NTAPI
CamGetFocusMode(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    PCAM_CAMERA Camera = CamFromRequest(Irp);
    NTSTATUS Status = CamCheckExtended(Irp, sizeof(CAM_FOCUS_DATA));
    PCAM_FOCUS_DATA Data = Buffer;

    UNREFERENCED_PARAMETER(Request);
    if (!NT_SUCCESS(Status))
        return Status;
    CamFillHeader(Irp, &Data->Header, sizeof(*Data));
    Data->Header.Capability = FOCUS_ASYNC | FOCUS_AUTO | FOCUS_MANUAL | FOCUS_LOCK | FOCUS_CONTINUOUS | FOCUS_FULL_RANGE;
    Data->Setting.Max = CAM_LENS_RANGE;
    Data->Setting.Step = 1;
    ExAcquireFastMutex(&Camera->FocusLock);
    Data->Header.Result = Camera->FocusResults[CamFocusByMode];
    Data->Header.Flags = Camera->Order.Mode;
    Data->Setting.VideoProc.Value.ul = Camera->Order.Focus.Position;
    ExReleaseFastMutex(&Camera->FocusLock);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
CamSetFocusMode(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    PCAM_CAMERA Camera = CamFromRequest(Irp);
    PKSFILTER Filter = KsGetFilterFromIrp(Irp);
    NTSTATUS Status = CamCheckExtended(Irp, sizeof(CAM_FOCUS_DATA));
    const CAM_FOCUS_DATA *Data = Buffer;
    ULONGLONG Mode;

    UNREFERENCED_PARAMETER(Request);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!CamIsHeaderGood(Irp, &Data->Header, sizeof(*Data)))
        return STATUS_INVALID_PARAMETER;
    Mode = Data->Header.Flags;
    if (Mode & KSCAMERA_EXTENDEDPROP_FLAG_CANCELOPERATION)
        return CamCancelOrder(Camera, Filter, CamFocusByMode);
    if (!CamIsAutoMode(Mode) && Mode != FOCUS_LOCK && Mode != FOCUS_MANUAL)
        return STATUS_INVALID_PARAMETER;
    if (Mode == FOCUS_MANUAL && (Data->Setting.Mode || Data->Setting.VideoProc.Value.ul > CAM_LENS_RANGE))
        return STATUS_INVALID_PARAMETER;

    ExAcquireFastMutex(&Camera->FocusLock);
    CamBeginOrder(Camera, Filter, CamFocusByMode);
    CamObeyOrder(Camera, Mode, Mode == FOCUS_MANUAL ? Data->Setting.VideoProc.Value.ul : 0);
    ExReleaseFastMutex(&Camera->FocusLock);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
CamGetFocusState(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    PCAM_CAMERA Camera = CamFromRequest(Irp);
    NTSTATUS Status = CamCheckExtended(Irp, sizeof(CAM_FOCUS_STATE_DATA));
    PCAM_FOCUS_STATE_DATA Data = Buffer;

    UNREFERENCED_PARAMETER(Request);
    if (!NT_SUCCESS(Status))
        return Status;
    CamFillHeader(Irp, &Data->Header, sizeof(*Data));
    ExAcquireFastMutex(&Camera->FocusLock);
    Data->Header.Flags = Camera->LensRuns && CamFocusIsBusy(&Camera->Order.Focus) ? KSCAMERA_EXTENDEDPROP_FOCUSSTATE_SEARCHING
                                                                                 : Camera->Order.Focus.Outcome;
    ExReleaseFastMutex(&Camera->FocusLock);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
CamGetRegionLimits(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    NTSTATUS Status = CamCheckExtended(Irp, sizeof(CAM_REGION_LIMITS));
    PCAM_REGION_LIMITS Data = Buffer;

    UNREFERENCED_PARAMETER(Request);
    if (!NT_SUCCESS(Status))
        return Status;
    CamFillHeader(Irp, &Data->Header, sizeof(*Data));
    Data->List.Size = sizeof(Data->List) + sizeof(Data->Focus);
    Data->List.ConfigCapCount = 1;
    Data->Focus.ControlId = KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSMODE;
    Data->Focus.MaxNumberOfROIs = 1;
    Data->Focus.Capability = FOCUS_AUTO | FOCUS_LOCK | FOCUS_CONTINUOUS | FOCUS_FULL_RANGE;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
CamGetRegion(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    PCAM_CAMERA Camera = CamFromRequest(Irp);
    KSCAMERA_EXTENDEDPROP_ROI_INFO Region;
    PCAM_REGION_DATA Data = Buffer;
    NTSTATUS Status, Result;
    BOOLEAN HasRegion;
    ULONG Size;

    UNREFERENCED_PARAMETER(Request);
    ExAcquireFastMutex(&Camera->FocusLock);
    HasRegion = Camera->Order.HasRegion;
    Region = Camera->Order.Region;
    Result = Camera->FocusResults[CamFocusByRegion];
    ExReleaseFastMutex(&Camera->FocusLock);
    Size = HasRegion ? sizeof(*Data) : CAM_NO_REGION_SIZE;
    Status = CamCheckExtended(Irp, Size);
    if (!NT_SUCCESS(Status))
        return Status;
    CamFillHeader(Irp, &Data->Header, Size);
    Data->Header.Result = Result;
    Data->Header.Capability = FOCUS_ASYNC;
    Data->List.Size = Size - sizeof(Data->Header);
    if (!HasRegion)
        return STATUS_SUCCESS;
    Data->List.ControlCount = 1;
    Data->Control.ControlId = KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSMODE;
    Data->Control.ROICount = 1;
    Data->Control.Result = Result;
    Data->Focus.ROIInfo = Region;
    return STATUS_SUCCESS;
}

static
BOOLEAN
CamIsRegionGood(
    _In_ const CAM_REGION_DATA *Data)
{
    const KSCAMERA_EXTENDEDPROP_ROI_INFO *Info = &Data->Focus.ROIInfo;
    const RECT *Region = &Info->Region;

    return Data->Control.ControlId == KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSMODE && Data->Control.ROICount == 1 &&
           Region->left >= 0 && Region->top >= 0 && Region->left <= Region->right && Region->top <= Region->bottom &&
           Info->Weight >= 0 && Info->Weight <= 100 &&
           (Info->RegionOfInterestType == KSCAMERA_EXTENDEDPROP_ROITYPE_UNKNOWN || Info->RegionOfInterestType == KSCAMERA_EXTENDEDPROP_ROITYPE_FACE) &&
           (!Info->Flags || CamIsAutoMode(Info->Flags));
}

NTSTATUS
NTAPI
CamSetRegion(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Buffer)
{
    PCAM_CAMERA Camera = CamFromRequest(Irp);
    PKSFILTER Filter = KsGetFilterFromIrp(Irp);
    NTSTATUS Status = CamCheckExtended(Irp, CAM_NO_REGION_SIZE);
    const CAM_REGION_DATA *Data = Buffer;
    ULONGLONG Mode = 0;
    BOOLEAN HasRegion;

    UNREFERENCED_PARAMETER(Request);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!CamIsHeaderGood(Irp, &Data->Header, CAM_NO_REGION_SIZE))
        return STATUS_INVALID_PARAMETER;
    if (Data->Header.Flags == KSCAMERA_EXTENDEDPROP_FLAG_CANCELOPERATION)
        return CamCancelOrder(Camera, Filter, CamFocusByRegion);
    if (Data->Header.Flags || Data->List.ControlCount > 1)
        return STATUS_INVALID_PARAMETER;
    HasRegion = Data->List.ControlCount == 1;
    if (HasRegion)
    {
        if (Data->Header.Size < sizeof(*Data) || Data->List.Size < sizeof(*Data) - sizeof(Data->Header) || !CamIsRegionGood(Data))
            return STATUS_INVALID_PARAMETER;
        Mode = Data->Focus.ROIInfo.Flags;
    }

    ExAcquireFastMutex(&Camera->FocusLock);
    CamBeginOrder(Camera, Filter, CamFocusByRegion);
    Camera->Order.HasRegion = HasRegion;
    if (HasRegion)
        Camera->Order.Region = Data->Focus.ROIInfo;
    CamFocusCompareAnew(&Camera->Order.Focus);
    if (Mode)
        CamObeyOrder(Camera, Mode, 0);
    else
        CamEndOrder(Camera, STATUS_SUCCESS);
    ExReleaseFastMutex(&Camera->FocusLock);
    return STATUS_SUCCESS;
}
