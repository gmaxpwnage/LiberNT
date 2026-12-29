/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The focus controls of the Qualcomm camera driver, and when they report their end
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "drivers/multimedia/qcomcam/autofocus.c"
#undef NDEBUG
#include "drivers/multimedia/qcomcam/focus.c"
#undef NDEBUG
#include "drivers/multimedia/qcomcam/torch.c"
#include <hostrt.h>

#define WIDTH 2016
#define HEIGHT 1512
#define LINE 2528
#define MODE_ID KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSMODE
#define STATE_ID KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSSTATE
#define LIMITS_ID KSPROPERTY_CAMERACONTROL_EXTENDED_ROI_CONFIGCAPS
#define REGION_ID KSPROPERTY_CAMERACONTROL_EXTENDED_ROI_ISPCONTROL
#define CANCEL KSCAMERA_EXTENDEDPROP_FLAG_CANCELOPERATION

static const CAM_MODE Mode = { 1512, 2016, 1 };
static UCHAR Data[LINE * HEIGHT];
static CAM_CAMERA Camera;
static KSFILTERFACTORY Factory;
static KSFILTER First, Second;
/* For each filter, of the mode and of the region */
static ULONG Events[2][2];
/* Where the detail is sharp: in the left upper quarter of the raw frame, and in the rest */
static ULONG Peaks[2];

PKSFILTER KsGetFilterFromIrp(PIRP Irp)
{
    return (PKSFILTER)Irp->Tail.Overlay.DriverContext[0];
}

PVOID KsGetParent(PVOID Filter)
{
    (void)Filter;
    return &Factory;
}

VOID KsGenerateEvents(PVOID Object, const GUID *Set, ULONG Id, ULONG Size, PVOID Value, PFNKSGENERATEEVENTCALLBACK CallBack, PVOID Context)
{
    (void)Value; (void)Context;
    HOST_CHECK(KeGetCurrentIrql() <= DISPATCH_LEVEL);
    HOST_CHECK(Object == &First || Object == &Second);
    HOST_CHECK(IsEqualGUID(Set, CamRearControls.EventSets[0].Set) && !Size && !CallBack);
    HOST_CHECK(Id == MODE_ID || Id == REGION_ID);
    ++Events[Object == &Second][Id == REGION_ID];
}

static ULONG TakeEvents(ULONG Filter, ULONG Region)
{
    ULONG Count = Events[Filter][Region];

    Events[Filter][Region] = 0;
    return Count;
}

static const KSPROPERTY_ITEM *Find(const GUID *Set, ULONG Id)
{
    ULONG Index, Item;

    for (Index = 0; Index < CamRearControls.PropertySetsCount; ++Index)
    {
        const KSPROPERTY_SET *Found = &CamRearControls.PropertySets[Index];

        for (Item = 0; IsEqualGUID(Found->Set, Set) && Item < Found->PropertiesCount; ++Item)
            if (Found->PropertyItem[Item].PropertyId == Id)
                return &Found->PropertyItem[Item];
    }
    HostFail("no property %u", Id);
    return NULL;
}

static NTSTATUS Call(PKSFILTER Filter, const GUID *Set, ULONG Id, BOOLEAN Write, PVOID Buffer, ULONG Length, PULONG_PTR Information)
{
    const KSPROPERTY_ITEM *Item = Find(Set, Id);
    PIRP Irp = HostAllocateIrp(2);
    KSPROPERTY Request = { 0 };
    NTSTATUS Status;

    Request.Set = *Set;
    Request.Id = Id;
    Irp->Tail.Overlay.DriverContext[0] = Filter;
    IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength = Length;
    HOST_CHECK((Write ? Item->SetPropertyHandler : Item->GetPropertyHandler) != NULL);
    Status = (Write ? Item->SetPropertyHandler : Item->GetPropertyHandler)(Irp, (PKSIDENTIFIER)&Request, Length ? Buffer : NULL);
    if (Information)
        *Information = Irp->IoStatus.Information;
    HOST_CHECK(KeGetCurrentIrql() == PASSIVE_LEVEL);
    free(Irp);
    return Status;
}

static NTSTATUS SetMode(PKSFILTER Filter, ULONGLONG Flags, ULONG Value)
{
    CAM_FOCUS_DATA Buffer = { { 1, KSCAMERA_EXTENDEDPROP_FILTERSCOPE, sizeof(Buffer), 0, Flags, 0 } };

    Buffer.Setting.VideoProc.Value.ul = Value;
    return Call(Filter, &CAM_CONTROL_EXTENDED, MODE_ID, TRUE, &Buffer, sizeof(Buffer), NULL);
}

static CAM_FOCUS_DATA GetMode(VOID)
{
    CAM_FOCUS_DATA Buffer;
    ULONG_PTR Information;

    memset(&Buffer, 0xCC, sizeof(Buffer));
    HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, MODE_ID, FALSE, &Buffer, sizeof(Buffer), &Information) == STATUS_SUCCESS);
    HOST_CHECK(Information == sizeof(Buffer) && Buffer.Header.Size == sizeof(Buffer) && Buffer.Header.Version == 1);
    HOST_CHECK(Buffer.Header.PinId == 0xFFFFFFFF && Buffer.Header.Capability == 0xC000000000040107ULL);
    HOST_CHECK(!Buffer.Setting.Mode && !Buffer.Setting.Min && Buffer.Setting.Max == CAM_LENS_RANGE && Buffer.Setting.Step == 1);
    return Buffer;
}

static ULONGLONG GetState(VOID)
{
    CAM_FOCUS_STATE_DATA Buffer;

    HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, STATE_ID, FALSE, &Buffer, sizeof(Buffer), NULL) == STATUS_SUCCESS);
    HOST_CHECK(Buffer.Header.Size == 40 && !Buffer.Header.Capability && !Buffer.Header.Result);
    return Buffer.Header.Flags;
}

static CAM_REGION_DATA Region(LONG Left, LONG Top, LONG Right, LONG Bottom, ULONGLONG Flags)
{
    CAM_REGION_DATA Buffer = { { 1, KSCAMERA_EXTENDEDPROP_FILTERSCOPE, sizeof(Buffer), 0, 0, 0 } };
    RECT Place = { Left, Top, Right, Bottom };

    Buffer.List.Size = sizeof(Buffer) - sizeof(Buffer.Header);
    Buffer.List.ControlCount = 1;
    Buffer.Control.ControlId = MODE_ID;
    Buffer.Control.ROICount = 1;
    Buffer.Focus.ROIInfo.Region = Place;
    Buffer.Focus.ROIInfo.Flags = Flags;
    Buffer.Focus.ROIInfo.Weight = 100;
    return Buffer;
}

static NTSTATUS SetRegion(PKSFILTER Filter, CAM_REGION_DATA Buffer)
{
    return Call(Filter, &CAM_CONTROL_EXTENDED, REGION_ID, TRUE, &Buffer, Buffer.Header.Size, NULL);
}

static NTSTATUS ClearRegion(PKSFILTER Filter, ULONGLONG Flags)
{
    CAM_REGION_DATA Buffer = Region(0, 0, 0, 0, 0);

    Buffer.Header.Size = CAM_NO_REGION_SIZE;
    Buffer.Header.Flags = Flags;
    Buffer.List.Size = sizeof(Buffer.List);
    Buffer.List.ControlCount = 0;
    return SetRegion(Filter, Buffer);
}

static NTSTATUS SetLegacy(PKSFILTER Filter, LONG Value, ULONG Flags)
{
    KSPROPERTY_CAMERACONTROL_S Buffer = { { { { 0 } } } };

    Buffer.Value = Value;
    Buffer.Flags = Flags;
    return Call(Filter, &CAM_CONTROL_CAMERA, KSPROPERTY_CAMERACONTROL_FOCUS, TRUE, &Buffer, sizeof(Buffer), NULL);
}

static ULONG GetLegacyFlags(VOID)
{
    KSPROPERTY_CAMERACONTROL_S Buffer;

    HOST_CHECK(Call(&First, &CAM_CONTROL_CAMERA, KSPROPERTY_CAMERACONTROL_FOCUS, FALSE, &Buffer, sizeof(Buffer), NULL) == STATUS_SUCCESS);
    return Buffer.Flags;
}

static ULONG Contrast(ULONG Peak, ULONG Position)
{
    ULONG Off = Peak > Position ? Peak - Position : Position - Peak;

    return 100 * 120 / (120 + Off);
}

/* One frame, drawn with the lens where it is */
static VOID Frame(VOID)
{
    ULONG X, Y, Near = Contrast(Peaks[0], Camera.Order.Focus.Position), Far = Contrast(Peaks[1], Camera.Order.Focus.Position);

    for (Y = 0; Y < HEIGHT; Y += 2)
        for (X = 0; X < WIDTH / 4; ++X)
            Data[Y * LINE + X * 5 + 1] = (UCHAR)(100 + (X & 1) * (Y < HEIGHT / 2 && X < WIDTH / 8 ? Near : Far));
    CamFollowFocus(&Camera);
    HOST_CHECK(KeGetCurrentIrql() == PASSIVE_LEVEL);
}

static ULONG FramesUntilEvent(ULONG Filter, ULONG ByRegion)
{
    ULONG Frames;

    for (Frames = 0; Frames < 120 && !Events[Filter][ByRegion]; ++Frames)
    {
        HOST_CHECK(GetState() == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_SEARCHING);
        Frame();
    }
    HOST_CHECK(TakeEvents(Filter, ByRegion) == 1);
    return Frames;
}

static BOOLEAN IsNear(ULONG Peak)
{
    return abs((LONG)Camera.Order.Focus.Position - (LONG)Peak) <= 32;
}

static VOID Reset(VOID)
{
    memset(&Camera, 0, sizeof(Camera));
    memset(Events, 0, sizeof(Events));
    Factory.Context = &Camera;
    Camera.HasLens = TRUE;
    Camera.Mode = &Mode;
    Camera.Control.Settled = TRUE;
    Camera.Raw.Data = Data;
    Camera.Raw.LineSize = LINE;
    Camera.Raw.Width = WIDTH;
    Camera.Raw.Height = HEIGHT;
    KeInitializeEvent(&Camera.Wake, SynchronizationEvent, FALSE);
    ExInitializeFastMutex(&Camera.FocusLock);
    CamResetFocus(&Camera.Order);
    Peaks[0] = 900;
    Peaks[1] = 200;
}

static VOID TestTable(VOID)
{
    static const GUID Properties = { STATIC_KSPROPERTYSETID_ExtendedCameraControl }, Completions = { STATIC_KSEVENTSETID_ExtendedCameraControl };

    C_ASSERT(sizeof(CAM_FOCUS_DATA) == 64);
    C_ASSERT(sizeof(CAM_FOCUS_STATE_DATA) == 40);
    C_ASSERT(sizeof(CAM_REGION_LIMITS) == 64);
    C_ASSERT(sizeof(CAM_REGION_DATA) == 104 && CAM_NO_REGION_SIZE == 48);
    HOST_CHECK(IsEqualGUID(CamRearControls.PropertySets[0].Set, &Properties));
    HOST_CHECK(CamRearControls.EventSetsCount == 1 && IsEqualGUID(CamRearControls.EventSets[0].Set, &Completions));
    HOST_CHECK(CamRearControls.EventItemSize == sizeof(KSEVENT_ITEM) && CamRearControls.EventSets[0].EventsCount == 2);
    HOST_CHECK(CamRearControls.EventSets[0].EventItem[0].EventId == MODE_ID && CamRearControls.EventSets[0].EventItem[1].EventId == REGION_ID);
    HOST_CHECK(!Find(&CAM_CONTROL_EXTENDED, STATE_ID)->SetPropertyHandler && !Find(&CAM_CONTROL_EXTENDED, LIMITS_ID)->SetPropertyHandler);
}

static VOID TestSizes(VOID)
{
    static const struct { ULONG Id, Size; } Items[] = { { MODE_ID, 64 }, { STATE_ID, 40 }, { LIMITS_ID, 64 }, { REGION_ID, 48 } };
    CAM_REGION_LIMITS Limits;
    UCHAR Buffer[128];
    ULONG_PTR Information;
    ULONG Index;

    Reset();
    for (Index = 0; Index < RTL_NUMBER_OF(Items); ++Index)
    {
        HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, Items[Index].Id, FALSE, NULL, 0, &Information) == STATUS_BUFFER_OVERFLOW);
        HOST_CHECK(Information == Items[Index].Size);
        HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, Items[Index].Id, FALSE, Buffer, Items[Index].Size - 1, &Information) == STATUS_BUFFER_TOO_SMALL);
        HOST_CHECK(!Information);
        HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, Items[Index].Id, FALSE, Buffer, sizeof(Buffer), &Information) == STATUS_SUCCESS);
        HOST_CHECK(Information == Items[Index].Size && ((PULONG)Buffer)[2] == Items[Index].Size);
        Camera.HasLens = FALSE;
        HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, Items[Index].Id, FALSE, Buffer, sizeof(Buffer), NULL) == STATUS_NOT_FOUND);
        Camera.HasLens = TRUE;
    }
    HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, LIMITS_ID, FALSE, &Limits, sizeof(Limits), NULL) == STATUS_SUCCESS);
    HOST_CHECK(!Limits.Header.Capability && !Limits.Header.Flags && Limits.List.Size == 32 && Limits.List.ConfigCapCount == 1);
    HOST_CHECK(Limits.Focus.ControlId == MODE_ID && Limits.Focus.MaxNumberOfROIs == 1);
    HOST_CHECK(GetMode().Header.Flags == (FOCUS_AUTO | FOCUS_FULL_RANGE));
}

static VOID TestBadRequests(VOID)
{
    static const ULONGLONG Modes[] =
    {
        0, FOCUS_FULL_RANGE, FOCUS_AUTO | FOCUS_MANUAL, FOCUS_AUTO | FOCUS_CONTINUOUS, FOCUS_CONTINUOUS | FOCUS_LOCK, FOCUS_MANUAL | FOCUS_LOCK,
        FOCUS_MANUAL | FOCUS_FULL_RANGE, FOCUS_LOCK | FOCUS_FULL_RANGE, FOCUS_AUTO | KSCAMERA_EXTENDEDPROP_FOCUS_RANGE_MACRO,
        FOCUS_AUTO | KSCAMERA_EXTENDEDPROP_FOCUS_REGIONBASED
    };
    CAM_REGION_DATA Bad[12];
    CAM_FOCUS_DATA Buffer;
    ULONG Index;

    Reset();
    CamStartFocus(&Camera, TRUE);
    for (Index = 0; Index < RTL_NUMBER_OF(Modes); ++Index)
        HOST_CHECK(SetMode(&First, Modes[Index], 0) == STATUS_INVALID_PARAMETER);
    HOST_CHECK(SetMode(&First, FOCUS_MANUAL, CAM_LENS_RANGE + 1) == STATUS_INVALID_PARAMETER);
    HOST_CHECK(SetMode(&First, FOCUS_MANUAL, 0xFFFFFFFF) == STATUS_INVALID_PARAMETER);
    Buffer = GetMode();
    Buffer.Header.Size = sizeof(Buffer) + 1;
    HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, MODE_ID, TRUE, &Buffer, sizeof(Buffer), NULL) == STATUS_INVALID_PARAMETER);
    Buffer = GetMode();
    Buffer.Header.PinId = 0;
    HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, MODE_ID, TRUE, &Buffer, sizeof(Buffer), NULL) == STATUS_INVALID_PARAMETER);

    for (Index = 0; Index < RTL_NUMBER_OF(Bad); ++Index)
        Bad[Index] = Region(0, 0, 0x40000000, 0x40000000, FOCUS_AUTO);
    Bad[0].Focus.ROIInfo.Region.left = -1;
    Bad[1].Focus.ROIInfo.Region.bottom = -1;
    Bad[2].Focus.ROIInfo.Region.right = MINLONG;
    Bad[3].Focus.ROIInfo.Region.top = 0x40000001;
    Bad[4].Focus.ROIInfo.Weight = 101;
    Bad[5].Focus.ROIInfo.RegionOfInterestType = 2;
    Bad[6].Focus.ROIInfo.Flags = FOCUS_MANUAL;
    Bad[7].Control.ControlId = KSPROPERTY_CAMERACONTROL_EXTENDED_EXPOSUREMODE;
    Bad[8].Control.ROICount = 0xFFFFFFFF;
    Bad[9].List.ControlCount = 2;
    Bad[10].List.Size = sizeof(Bad[0].List);
    Bad[11].Header.Flags = 1;
    for (Index = 0; Index < RTL_NUMBER_OF(Bad); ++Index)
        HOST_CHECK(SetRegion(&First, Bad[Index]) == STATUS_INVALID_PARAMETER);
    Bad[0] = Region(0, 0, 1, 1, 0);
    Bad[0].Header.Size = sizeof(Bad[0]) - 1;
    HOST_CHECK(SetRegion(&First, Bad[0]) == STATUS_INVALID_PARAMETER);
    HOST_CHECK(!Camera.Order.HasRegion && !Camera.FocusUser && GetMode().Header.Flags == (FOCUS_AUTO | FOCUS_FULL_RANGE));
    HOST_CHECK(!TakeEvents(0, 0) && !TakeEvents(0, 1));
}

static VOID TestModes(VOID)
{
    ULONG Index, Position;

    Reset();
    /* Nothing waits for a stream that may never come */
    HOST_CHECK(SetMode(&First, FOCUS_AUTO, 0) == STATUS_SUCCESS && TakeEvents(0, 0) == 1);
    HOST_CHECK(GetMode().Header.Result == (ULONG)STATUS_DEVICE_NOT_READY && GetState() == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_UNINITIALIZED);
    HOST_CHECK(SetMode(&First, FOCUS_MANUAL, 300) == STATUS_SUCCESS && TakeEvents(0, 0) == 1 && !GetMode().Header.Result);

    CamStartFocus(&Camera, TRUE);
    HOST_CHECK(Camera.NewFocus && Camera.Order.Focus.Position == 300);
    for (Index = 0; Index < 30; ++Index)
        Frame();
    HOST_CHECK(Camera.Order.Focus.Position == 300 && !TakeEvents(0, 0));

    /* The value does not count */
    HOST_CHECK(SetMode(&First, FOCUS_AUTO | FOCUS_LOCK, 0xFFFFFFFF) == STATUS_SUCCESS && !Events[0][0]);
    HOST_CHECK(FramesUntilEvent(0, 0) < 80 && IsNear(200) && GetState() == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_FOCUSED);
    HOST_CHECK(GetMode().Header.Flags == (FOCUS_AUTO | FOCUS_LOCK | FOCUS_FULL_RANGE) && GetMode().Setting.VideoProc.Value.ul == Camera.Order.Focus.Position);
    Position = Camera.Order.Focus.Position;
    Peaks[0] = Peaks[1] = 1000;
    for (Index = 0; Index < 60; ++Index)
        Frame();
    HOST_CHECK(Camera.Order.Focus.Position == Position);
    HOST_CHECK(SetMode(&First, FOCUS_LOCK, 0) == STATUS_SUCCESS && TakeEvents(0, 0) == 1 && Camera.Order.Focus.Position == Position);
    HOST_CHECK(SetMode(&First, FOCUS_AUTO, 0) == STATUS_SUCCESS && FramesUntilEvent(0, 0) < 80 && IsNear(1000));

    /* Without a lock it goes on by itself, and nobody hears of it */
    for (Index = 0; Index < 5; ++Index)
        Frame();
    Peaks[0] = Peaks[1] = 400;
    for (Index = 0; Index < 120; ++Index)
        Frame();
    HOST_CHECK(IsNear(400) && !Events[0][0]);
    HOST_CHECK(SetMode(&First, FOCUS_CONTINUOUS, 0) == STATUS_SUCCESS && TakeEvents(0, 0) == 1);
    HOST_CHECK(GetMode().Header.Flags == (FOCUS_CONTINUOUS | FOCUS_FULL_RANGE) && GetState() == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_SEARCHING);
    for (Index = 0; Index < 80; ++Index)
        Frame();
    HOST_CHECK(IsNear(400) && !Events[0][0]);
    HOST_CHECK(SetMode(&First, FOCUS_MANUAL, 77) == STATUS_SUCCESS && !Events[0][0]);
    HOST_CHECK(FramesUntilEvent(0, 0) == 2 && GetMode().Setting.VideoProc.Value.ul == 77 && GetLegacyFlags() == KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL);
    HOST_CHECK(SetMode(&First, FOCUS_LOCK, 0) == STATUS_SUCCESS && TakeEvents(0, 0) == 1 && GetMode().Header.Flags == FOCUS_MANUAL);

    /* A picture without detail ends the search as well */
    HOST_CHECK(SetMode(&First, FOCUS_AUTO, 0) == STATUS_SUCCESS);
    for (Index = 0; Index < 120 && !Events[0][0]; ++Index)
    {
        memset(Data, 100, sizeof(Data));
        CamFollowFocus(&Camera);
    }
    HOST_CHECK(TakeEvents(0, 0) == 1 && GetState() == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_FAILED && !GetMode().Header.Result);
}

static VOID TestRegion(VOID)
{
    /* The left upper quarter of the raw frame is the left lower one of the upright picture */
    CAM_REGION_DATA Near = Region(0x10000000, 0x50000000, 0x20000000, 0x60000000, FOCUS_AUTO), Read;
    ULONG Index, Position;

    Reset();
    CamStartFocus(&Camera, TRUE);
    HOST_CHECK(SetRegion(&First, Near) == STATUS_SUCCESS && !Events[0][1]);
    HOST_CHECK(FramesUntilEvent(0, 1) < 80 && IsNear(900) && !Events[0][0]);
    HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, REGION_ID, FALSE, &Read, sizeof(Read), NULL) == STATUS_SUCCESS);
    HOST_CHECK(Read.Header.Size == 104 && Read.Header.Capability == 0xC000000000000000ULL && !Read.Header.Flags && !Read.Header.Result);
    HOST_CHECK(Read.List.Size == 72 && Read.List.ControlCount == 1 && Read.Control.ROICount == 1 && !memcmp(&Read.Focus, &Near.Focus, sizeof(Read.Focus)));
    HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, REGION_ID, FALSE, &Read, 103, NULL) == STATUS_BUFFER_TOO_SMALL);

    /* The rest of the picture does not count */
    Position = Camera.Order.Focus.Position;
    Peaks[1] = 600;
    for (Index = 0; Index < 60; ++Index)
        Frame();
    HOST_CHECK(Camera.Order.Focus.Position == Position);

    /* Without flags a region starts nothing, but the next search uses it */
    HOST_CHECK(ClearRegion(&First, 0) == STATUS_SUCCESS && TakeEvents(0, 1) == 1);
    HOST_CHECK(Call(&First, &CAM_CONTROL_EXTENDED, REGION_ID, FALSE, &Read, 48, NULL) == STATUS_SUCCESS && !Read.List.ControlCount && Read.List.Size == 16);
    HOST_CHECK(SetMode(&First, FOCUS_AUTO, 0) == STATUS_SUCCESS && FramesUntilEvent(0, 0) < 80 && IsNear(600));
    Near.Focus.ROIInfo.Flags = 0;
    Position = Camera.Order.Focus.Position;
    HOST_CHECK(SetRegion(&First, Near) == STATUS_SUCCESS && TakeEvents(0, 1) == 1);
    for (Index = 0; Index < 60; ++Index)
        Frame();
    HOST_CHECK(Camera.Order.Focus.Position == Position);
    HOST_CHECK(SetMode(&First, FOCUS_AUTO | FOCUS_LOCK, 0) == STATUS_SUCCESS && FramesUntilEvent(0, 0) < 80 && IsNear(900));
}

static VOID TestEnds(VOID)
{
    CAM_REGION_DATA Near = Region(0x10000000, 0x50000000, 0x20000000, 0x60000000, FOCUS_AUTO | FOCUS_LOCK);
    ULONG Index;

    Reset();
    CamStartFocus(&Camera, TRUE);
    HOST_CHECK(SetMode(&First, CANCEL, 0) == STATUS_UNSUCCESSFUL && ClearRegion(&First, CANCEL) == STATUS_UNSUCCESSFUL);
    HOST_CHECK(SetMode(&First, FOCUS_MANUAL, 700) == STATUS_SUCCESS && FramesUntilEvent(0, 0) == 2);

    /* Only the program that waits can cancel, and everything is as before */
    HOST_CHECK(SetRegion(&First, Near) == STATUS_SUCCESS);
    for (Index = 0; Index < 9; ++Index)
        Frame();
    HOST_CHECK(Camera.Order.Focus.Position != 700);
    HOST_CHECK(ClearRegion(&Second, CANCEL) == STATUS_UNSUCCESSFUL && SetMode(&First, CANCEL, 0) == STATUS_UNSUCCESSFUL);
    Camera.NewFocus = FALSE;
    HOST_CHECK(ClearRegion(&First, CANCEL) == STATUS_SUCCESS && TakeEvents(0, 1) == 1);
    HOST_CHECK(Camera.Order.Focus.Position == 700 && Camera.NewFocus && !Camera.Order.HasRegion && GetMode().Header.Flags == FOCUS_MANUAL);
    HOST_CHECK(Camera.FocusResults[CamFocusByRegion] == STATUS_CANCELLED);
    for (Index = 0; Index < 5; ++Index)
        Frame();
    HOST_CHECK(GetState() == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_LOST && Camera.Order.Focus.Position == 700);

    /* A new order takes the place of the old one: its program hears once, another one at once */
    HOST_CHECK(SetMode(&First, FOCUS_AUTO, 0) == STATUS_SUCCESS && SetMode(&First, FOCUS_AUTO, 0) == STATUS_SUCCESS && !Events[0][0]);
    HOST_CHECK(SetRegion(&Second, Near) == STATUS_SUCCESS && TakeEvents(0, 0) == 1 && !Events[1][1]);
    HOST_CHECK(GetMode().Header.Result == (ULONG)STATUS_CANCELLED);
    HOST_CHECK(SetLegacy(&First, 250, KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL) == STATUS_SUCCESS && TakeEvents(1, 1) == 1);
    HOST_CHECK(Camera.Order.Focus.Position == 250 && !Camera.Order.HasRegion && !Camera.FocusUser);
    CamForgetFocusUser(&Camera, &First);
    CamForgetFocusUser(&Camera, &Second);
    HOST_CHECK(GetLegacyFlags() == KSPROPERTY_CAMERACONTROL_FLAGS_MANUAL && Camera.Order.Focus.Position == 250);

    /* The end of the stream ends the order, but the next stream still obeys it */
    HOST_CHECK(SetRegion(&First, Near) == STATUS_SUCCESS && !Events[0][1]);
    Frame();
    CamStopFocus(&Camera);
    HOST_CHECK(TakeEvents(0, 1) == 1 && Camera.FocusResults[CamFocusByRegion] == STATUS_DEVICE_NOT_READY);
    CamStartFocus(&Camera, TRUE);
    for (Index = 0; Index < 90; ++Index)
        Frame();
    HOST_CHECK(IsNear(900) && Camera.Order.Focus.State == CamFocusLocked && !Events[0][1]);

    /* The next program finds nothing of the last one, and no event goes to a filter that is gone */
    HOST_CHECK(SetMode(&First, FOCUS_AUTO, 0) == STATUS_SUCCESS);
    CamTorchDispatch.Close(&First, NULL);
    HOST_CHECK(!Camera.FocusUser && !Camera.Order.HasRegion && GetMode().Header.Flags == (FOCUS_AUTO | FOCUS_FULL_RANGE));
    for (Index = 0; Index < 90; ++Index)
        Frame();
    HOST_CHECK(IsNear(200) && !Events[0][0] && !Events[0][1]);

    /* A lens that does not answer */
    CamStopFocus(&Camera);
    CamStartFocus(&Camera, FALSE);
    HOST_CHECK(SetMode(&First, FOCUS_AUTO, 0) == STATUS_SUCCESS && TakeEvents(0, 0) == 1);
    Frame();
}

int main(void)
{
    TestTable();
    TestSizes();
    TestBadRequests();
    TestModes();
    TestRegion();
    TestEnds();
    return HOST_CHECK_DONE();
}
