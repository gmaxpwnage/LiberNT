/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Filter of a camera and its capture pin
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"
#include "camguid.h"

#define CAM_FOURCC_NV12             0x3231564e
#define CAM_NV12_BITS               12

static const GUID CamCategories[] =
{
    { 0x6994ad05, 0x93ef, 0x11d0, { 0xa3, 0xcc, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96 } },
    { 0x65e8773d, 0x8f56, 0x11d0, { 0xa3, 0xb9, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96 } },
    { 0xe5323777, 0xf976, 0x4f5b, { 0x9b, 0x55, 0xb9, 0x46, 0x99, 0xc4, 0x6e, 0x44 } },
};

static const KSPIN_INTERFACE CamInterface = DEFINE_KSPIN_INTERFACE_ITEM(KSINTERFACESETID_Standard, KSINTERFACE_STANDARD_STREAMING);
static const KSPIN_MEDIUM CamMedium = DEFINE_KSPIN_MEDIUM_ITEM(KSMEDIUMSETID_Standard, KSMEDIUM_TYPE_ANYINSTANCE);

static
PCAM_CAMERA
CamFromPin(
    _In_ PKSPIN Pin)
{
    return KsFilterGetParentFilterFactory(KsPinGetParentFilter(Pin))->Context;
}

PVOID
CamAllocateInBag(
    _In_ KSOBJECT_BAG Bag,
    _In_ SIZE_T Size)
{
    PVOID Memory = ExAllocatePoolZero(NonPagedPool, Size, CAM_TAG);

    if (Memory && !NT_SUCCESS(KsAddItemToObjectBag(Bag, Memory, ExFreePool)))
    {
        ExFreePoolWithTag(Memory, CAM_TAG);
        Memory = NULL;
    }
    return Memory;
}

static
VOID
CamDescribeCaps(
    _In_ const CAM_MODE *Mode,
    _In_ const GUID *Specifier,
    _Out_ KS_VIDEO_STREAM_CONFIG_CAPS *Caps)
{
    const SIZE Size = { Mode->Width, Mode->Height };

    RtlZeroMemory(Caps, sizeof(*Caps));
    Caps->guid = *Specifier;
    Caps->InputSize = Caps->MinCroppingSize = Caps->MaxCroppingSize = Size;
    Caps->MinOutputSize = Caps->MaxOutputSize = Size;
    Caps->CropGranularityX = Caps->CropGranularityY = 1;
    Caps->CropAlignX = Caps->CropAlignY = 1;
    Caps->OutputGranularityX = Caps->OutputGranularityY = 1;
    Caps->MinFrameInterval = Caps->MaxFrameInterval = CAM_FRAME_INTERVAL;
    Caps->MinBitsPerSecond = Caps->MaxBitsPerSecond = CAM_MODE_SIZE(Mode) * 8 * CAM_FRAME_RATE;
}

static
VOID
CamDescribeBitmap(
    _In_ const CAM_MODE *Mode,
    _Out_ KS_BITMAPINFOHEADER *Bitmap)
{
    RtlZeroMemory(Bitmap, sizeof(*Bitmap));
    Bitmap->biSize = sizeof(*Bitmap);
    Bitmap->biWidth = Mode->Width;
    Bitmap->biHeight = Mode->Height;
    Bitmap->biPlanes = 1;
    Bitmap->biBitCount = CAM_NV12_BITS;
    Bitmap->biCompression = CAM_FOURCC_NV12;
    Bitmap->biSizeImage = CAM_MODE_SIZE(Mode);
}

static
VOID
CamDescribeRange(
    _In_ const CAM_MODE *Mode,
    _In_ const GUID *Specifier,
    _In_ ULONG Size,
    _Out_ PKSDATARANGE Range)
{
    Range->FormatSize = Size;
    Range->SampleSize = CAM_MODE_SIZE(Mode);
    Range->MajorFormat = CAM_TYPE_VIDEO;
    Range->SubFormat = CAM_SUBTYPE_NV12;
    Range->Specifier = *Specifier;
}

static
VOID
CamDescribeMode(
    _In_ const CAM_MODE *Mode,
    _Out_ KS_DATARANGE_VIDEO *Range,
    _Out_ KS_DATARANGE_VIDEO2 *Range2)
{
    ULONG X = Mode->Width, Y = Mode->Height, Rest;

    CamDescribeRange(Mode, &CAM_FORMAT_VIDEOINFO, sizeof(*Range), &Range->DataRange);
    Range->bFixedSizeSamples = TRUE;
    CamDescribeCaps(Mode, &CAM_FORMAT_VIDEOINFO, &Range->ConfigCaps);
    Range->VideoInfoHeader.dwBitRate = Range->ConfigCaps.MaxBitsPerSecond;
    Range->VideoInfoHeader.AvgTimePerFrame = CAM_FRAME_INTERVAL;
    CamDescribeBitmap(Mode, &Range->VideoInfoHeader.bmiHeader);

    while (Y)
    {
        Rest = X % Y;
        X = Y;
        Y = Rest;
    }
    CamDescribeRange(Mode, &CAM_FORMAT_VIDEOINFO2, sizeof(*Range2), &Range2->DataRange);
    Range2->bFixedSizeSamples = TRUE;
    CamDescribeCaps(Mode, &CAM_FORMAT_VIDEOINFO2, &Range2->ConfigCaps);
    Range2->VideoInfoHeader.dwBitRate = Range2->ConfigCaps.MaxBitsPerSecond;
    Range2->VideoInfoHeader.AvgTimePerFrame = CAM_FRAME_INTERVAL;
    Range2->VideoInfoHeader.dwPictAspectRatioX = Mode->Width / X;
    Range2->VideoInfoHeader.dwPictAspectRatioY = Mode->Height / X;
    CamDescribeBitmap(Mode, &Range2->VideoInfoHeader.bmiHeader);
}

static
const CAM_MODE *
CamFindMode(
    _In_ PCAM_CAMERA Camera,
    _In_ PKSDATAFORMAT Format)
{
    const KS_BITMAPINFOHEADER *Bitmap;
    LONGLONG Interval;
    ULONG Index;

    if (!IsEqualGUIDAligned(&Format->MajorFormat, &CAM_TYPE_VIDEO) || !IsEqualGUIDAligned(&Format->SubFormat, &CAM_SUBTYPE_NV12))
        return NULL;
    if (IsEqualGUIDAligned(&Format->Specifier, &CAM_FORMAT_VIDEOINFO) && Format->FormatSize >= sizeof(KS_DATAFORMAT_VIDEOINFOHEADER))
    {
        Interval = ((PKS_DATAFORMAT_VIDEOINFOHEADER)Format)->VideoInfoHeader.AvgTimePerFrame;
        Bitmap = &((PKS_DATAFORMAT_VIDEOINFOHEADER)Format)->VideoInfoHeader.bmiHeader;
    }
    else if (IsEqualGUIDAligned(&Format->Specifier, &CAM_FORMAT_VIDEOINFO2) && Format->FormatSize >= sizeof(KS_DATAFORMAT_VIDEOINFOHEADER2))
    {
        Interval = ((PKS_DATAFORMAT_VIDEOINFOHEADER2)Format)->VideoInfoHeader2.AvgTimePerFrame;
        Bitmap = &((PKS_DATAFORMAT_VIDEOINFOHEADER2)Format)->VideoInfoHeader2.bmiHeader;
    }
    else
    {
        return NULL;
    }
    /* Callers round the interval both ways */
    if (Bitmap->biCompression != CAM_FOURCC_NV12 || Bitmap->biBitCount != CAM_NV12_BITS ||
        (Interval && (Interval < CAM_FRAME_INTERVAL - 1 || Interval > CAM_FRAME_INTERVAL + 1)))
    {
        return NULL;
    }
    for (Index = 0; Index < CAM_MODE_COUNT; ++Index)
    {
        const CAM_MODE *Mode = &Camera->Modes[Index];

        /* A negative height also means from top to bottom, which these formats always are */
        if (Bitmap->biWidth == Mode->Width && (Bitmap->biHeight == Mode->Height || Bitmap->biHeight == -(LONG)Mode->Height) &&
            Bitmap->biSizeImage == CAM_MODE_SIZE(Mode))
        {
            return Mode;
        }
    }
    return NULL;
}

static
NTSTATUS
NTAPI
CamPinIntersect(
    _In_ PVOID Context,
    _In_ PIRP Irp,
    _In_ PKSP_PIN Instance,
    _In_ PKSDATARANGE Caller,
    _In_ PKSDATARANGE Own,
    _In_ ULONG BufferSize,
    _Out_opt_ PVOID Data,
    _Out_ PULONG DataSize)
{
    const KS_DATARANGE_VIDEO2 *Range2 = (const KS_DATARANGE_VIDEO2 *)Own;
    const KS_DATARANGE_VIDEO *Range = (const KS_DATARANGE_VIDEO *)Own;
    const KS_BITMAPINFOHEADER *Theirs = NULL, *Ours;
    PKSDATAFORMAT Format = Data;
    BOOLEAN Second;
    ULONG Size;

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Irp);
    UNREFERENCED_PARAMETER(Instance);
    if (!IsEqualGUIDAligned(&Caller->MajorFormat, &Own->MajorFormat) || !IsEqualGUIDAligned(&Caller->SubFormat, &Own->SubFormat) ||
        !IsEqualGUIDAligned(&Caller->Specifier, &Own->Specifier))
    {
        return STATUS_NO_MATCH;
    }
    Second = IsEqualGUIDAligned(&Own->Specifier, &CAM_FORMAT_VIDEOINFO2);
    Ours = Second ? &Range2->VideoInfoHeader.bmiHeader : &Range->VideoInfoHeader.bmiHeader;
    Size = Second ? sizeof(KS_DATAFORMAT_VIDEOINFOHEADER2) : sizeof(KS_DATAFORMAT_VIDEOINFOHEADER);
    if (Second && Caller->FormatSize >= sizeof(*Range2))
        Theirs = &((const KS_DATARANGE_VIDEO2 *)Caller)->VideoInfoHeader.bmiHeader;
    if (!Second && Caller->FormatSize >= sizeof(*Range))
        Theirs = &((const KS_DATARANGE_VIDEO *)Caller)->VideoInfoHeader.bmiHeader;
    if (Theirs && (Theirs->biWidth != Ours->biWidth || Theirs->biHeight != Ours->biHeight))
        return STATUS_NO_MATCH;

    *DataSize = Size;
    if (!BufferSize)
        return STATUS_BUFFER_OVERFLOW;
    if (BufferSize < Size || !Format)
        return STATUS_BUFFER_TOO_SMALL;
    *Format = *Own;
    Format->FormatSize = Size;
    if (Second)
        ((PKS_DATAFORMAT_VIDEOINFOHEADER2)Format)->VideoInfoHeader2 = Range2->VideoInfoHeader;
    else
        ((PKS_DATAFORMAT_VIDEOINFOHEADER)Format)->VideoInfoHeader = Range->VideoInfoHeader;
    return STATUS_SUCCESS;
}

static
VOID
CamLabelFrame(
    _In_ PCAM_CAMERA Camera,
    _In_ LONGLONG Time,
    _Inout_ PKSSTREAM_HEADER Header)
{
    Header->OptionsFlags = KSSTREAM_HEADER_OPTIONSF_SPLICEPOINT | KSSTREAM_HEADER_OPTIONSF_TIMEVALID | KSSTREAM_HEADER_OPTIONSF_DURATIONVALID;
    if (Camera->Gap)
        Header->OptionsFlags |= KSSTREAM_HEADER_OPTIONSF_DATADISCONTINUITY;
    Header->DataUsed = CAM_MODE_SIZE(Camera->Mode);
    Header->Duration = CAM_FRAME_INTERVAL;
    Header->PresentationTime.Time = Time;
    Header->PresentationTime.Numerator = 1;
    Header->PresentationTime.Denominator = 1;
    if (Header->Size >= sizeof(KSSTREAM_HEADER) + sizeof(KS_FRAME_INFO))
    {
        PKS_FRAME_INFO Info = (PKS_FRAME_INFO)(Header + 1);

        RtlZeroMemory(Info, sizeof(*Info));
        Info->ExtendedHeaderSize = sizeof(*Info);
        Info->PictureNumber = Camera->Frames;
        Info->DropCount = Camera->Dropped;
    }
}

static
NTSTATUS
NTAPI
CamPinProcess(
    _In_ PKSPIN Pin)
{
    PCAM_CAMERA Camera = Pin->Context;
    PKSSTREAM_POINTER Pointer;
    LONGLONG Time;
    ULONG Buffer;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (!Camera || !Camera->Running)
        return STATUS_PENDING;
    Pointer = KsPinGetLeadingEdgeStreamPointer(Pin, KSSTREAM_POINTER_STATE_LOCKED);
    if (!Pointer)
        return STATUS_PENDING;
    if (Pointer->OffsetOut.Remaining < CAM_MODE_SIZE(Camera->Mode))
    {
        DPRINT1("qcomcam: a buffer of %lu bytes is too small\n", Pointer->OffsetOut.Remaining);
        KsStreamPointerSetStatusCode(Pointer, STATUS_BUFFER_TOO_SMALL);
        KsStreamPointerAdvanceOffsetsAndUnlock(Pointer, 0, 0, TRUE);
        return STATUS_SUCCESS;
    }
    Buffer = CamTakeFrame(Camera, &Time);
    if (Buffer == CAM_NO_BUFFER)
    {
        KsStreamPointerUnlock(Pointer, FALSE);
        return STATUS_PENDING;
    }
    CamDrawFrame(Camera, Buffer, Pointer->OffsetOut.Data);
    CamReturnFrame(Camera);
    CamLabelFrame(Camera, Time, Pointer->StreamHeader);
    Camera->Gap = FALSE;
    KsStreamPointerAdvanceOffsetsAndUnlock(Pointer, 0, CAM_MODE_SIZE(Camera->Mode), TRUE);
    return STATUS_SUCCESS;
}

/* Frames are drawn under the processing mutex, so none is in work after this */
static
VOID
CamSetRunning(
    _In_ PKSPIN Pin,
    _Inout_ PCAM_CAMERA Camera,
    _In_ BOOLEAN Running)
{
    KsPinAcquireProcessingMutex(Pin);
    Camera->Running = Running;
    KsPinReleaseProcessingMutex(Pin);
}

static
VOID
CamHalt(
    _In_ PKSPIN Pin,
    _Inout_ PCAM_CAMERA Camera)
{
    if (!Camera->Running)
        return;
    CamSetRunning(Pin, Camera, FALSE);
    CamCloseFlash(Camera);
    CamStop(Camera);
}

static
NTSTATUS
NTAPI
CamPinSetState(
    _In_ PKSPIN Pin,
    _In_ KSSTATE To,
    _In_ KSSTATE From)
{
    PCAM_CAMERA Camera = Pin->Context;
    NTSTATUS Status = STATUS_SUCCESS;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(Camera && Camera->Pin == Pin);
    if (To != KSSTATE_RUN)
        CamHalt(Pin, Camera);
    if (To == KSSTATE_STOP)
        CamUnprepare(Camera);
    else if (From == KSSTATE_STOP)
        Status = CamPrepare(Camera);
    if (NT_SUCCESS(Status) && To == KSSTATE_RUN && !Camera->Running)
    {
        Status = CamStart(Camera);
        if (NT_SUCCESS(Status))
        {
            CamOpenFlash(Camera, KsPinGetParentFilter(Pin));
            CamSetRunning(Pin, Camera, TRUE);
        }
    }
    return Status;
}

static
NTSTATUS
CamSetFraming(
    _In_ PKSPIN Pin,
    _In_ const CAM_MODE *Mode)
{
    PKSALLOCATOR_FRAMING_EX Framing;
    PKS_FRAMING_ITEM Item;
    NTSTATUS Status;

    Status = KsEdit(Pin, &Pin->Descriptor, CAM_TAG);
    if (!NT_SUCCESS(Status))
        return Status;
    Framing = CamAllocateInBag(Pin->Bag, sizeof(*Framing));
    if (!Framing)
        return STATUS_INSUFFICIENT_RESOURCES;
    Framing->CountItems = 1;
    Framing->OutputCompression.RatioNumerator = Framing->OutputCompression.RatioDenominator = 1;
    Item = &Framing->FramingItem[0];
    Item->MemoryType = CAM_MEMORY_NONPAGED;
    Item->Flags = KSALLOCATOR_REQUIREMENTF_SYSTEM_MEMORY | KSALLOCATOR_REQUIREMENTF_PREFERENCES_ONLY;
    Item->Frames = CAM_BUFFER_COUNT;
    Item->PhysicalRange.MinFrameSize = Item->PhysicalRange.MaxFrameSize = CAM_MODE_SIZE(Mode);
    Item->FramingRange.Range.MinFrameSize = Item->FramingRange.Range.MaxFrameSize = CAM_MODE_SIZE(Mode);
    ((PKSPIN_DESCRIPTOR_EX)Pin->Descriptor)->AllocatorFraming = Framing;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
CamPinCreate(
    _In_ PKSPIN Pin,
    _In_ PIRP Irp)
{
    PCAM_CAMERA Camera = CamFromPin(Pin);
    const CAM_MODE *Mode = CamFindMode(Camera, Pin->ConnectionFormat);
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Irp);
    Pin->Context = NULL;
    if (!Mode)
        return STATUS_NO_MATCH;
    Status = CamSetFraming(Pin, Mode);
    if (!NT_SUCCESS(Status))
        return Status;
    /* Another client can have the camera through a filter of its own */
    if (InterlockedCompareExchangePointer((PVOID *)&Camera->Pin, Pin, NULL))
        return STATUS_DEVICE_BUSY;
    Camera->Mode = Mode;
    Pin->Context = Camera;
    /* Readers of video always have this after the header */
    Pin->StreamHeaderSize = sizeof(KSSTREAM_HEADER) + sizeof(KS_FRAME_INFO);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
CamPinClose(
    _In_ PKSPIN Pin,
    _In_ PIRP Irp)
{
    PCAM_CAMERA Camera = Pin->Context;

    UNREFERENCED_PARAMETER(Irp);
    if (!Camera)
        return STATUS_SUCCESS;
    ASSERT(Camera->Pin == Pin);
    CamHalt(Pin, Camera);
    CamUnprepare(Camera);
    Pin->Context = NULL;
    InterlockedExchangePointer((PVOID *)&Camera->Pin, NULL);
    return STATUS_SUCCESS;
}

/* Also comes before the pin is created */
static
NTSTATUS
NTAPI
CamPinSetFormat(
    _In_ PKSPIN Pin,
    _In_opt_ PKSDATAFORMAT OldFormat,
    _In_opt_ PKSMULTIPLE_ITEM OldAttributes,
    _In_ const KSDATARANGE *DataRange,
    _In_opt_ const KSATTRIBUTE_LIST *AttributeRange)
{
    PCAM_CAMERA Camera = CamFromPin(Pin);
    const CAM_MODE *Mode = CamFindMode(Camera, Pin->ConnectionFormat);

    UNREFERENCED_PARAMETER(OldFormat);
    UNREFERENCED_PARAMETER(OldAttributes);
    UNREFERENCED_PARAMETER(DataRange);
    UNREFERENCED_PARAMETER(AttributeRange);
    if (!Mode)
        return STATUS_NO_MATCH;
    if (Camera->Pin != Pin || Mode == Camera->Mode)
        return STATUS_SUCCESS;
    if (Pin->DeviceState != KSSTATE_STOP)
        return STATUS_INVALID_DEVICE_STATE;
    Camera->Mode = Mode;
    return CamSetFraming(Pin, Mode);
}

static const KSPIN_DISPATCH CamPinDispatch =
{
    CamPinCreate, CamPinClose, CamPinProcess, NULL, CamPinSetFormat, CamPinSetState, NULL, NULL, NULL, NULL
};

NTSTATUS
CamBuildFilter(
    _Inout_ PCAM_CAMERA Camera)
{
    KSOBJECT_BAG Bag = Camera->Device->KsDevice->Bag;
    PKSFILTER_DESCRIPTOR Filter = CamAllocateInBag(Bag, sizeof(*Filter));
    PKSPIN_DESCRIPTOR_EX Pin = CamAllocateInBag(Bag, sizeof(*Pin));
    PKSDATARANGE *Ranges = CamAllocateInBag(Bag, 2 * CAM_MODE_COUNT * sizeof(*Ranges));
    KS_DATARANGE_VIDEO2 *Second = CamAllocateInBag(Bag, CAM_MODE_COUNT * sizeof(*Second));
    KS_DATARANGE_VIDEO *First = CamAllocateInBag(Bag, CAM_MODE_COUNT * sizeof(*First));
    ULONG Index;

    PAGED_CODE();
    if (!Filter || !Pin || !Ranges || !Second || !First)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (Index = 0; Index < CAM_MODE_COUNT; ++Index)
    {
        CamDescribeMode(&Camera->Modes[Index], &First[Index], &Second[Index]);
        Ranges[Index * 2] = &First[Index].DataRange;
        Ranges[Index * 2 + 1] = &Second[Index].DataRange;
    }
    Pin->Dispatch = &CamPinDispatch;
    Pin->Flags = KSPIN_FLAG_PROCESS_IN_RUN_STATE_ONLY;
    Pin->InstancesPossible = 1;
    Pin->IntersectHandler = CamPinIntersect;
    Pin->PinDescriptor.InterfacesCount = 1;
    Pin->PinDescriptor.Interfaces = &CamInterface;
    Pin->PinDescriptor.MediumsCount = 1;
    Pin->PinDescriptor.Mediums = &CamMedium;
    Pin->PinDescriptor.DataRangesCount = 2 * CAM_MODE_COUNT;
    Pin->PinDescriptor.DataRanges = Ranges;
    Pin->PinDescriptor.DataFlow = KSPIN_DATAFLOW_OUT;
    Pin->PinDescriptor.Communication = KSPIN_COMMUNICATION_BOTH;
    Pin->PinDescriptor.Category = &CAM_PIN_CAPTURE;
    Pin->PinDescriptor.Name = &CAM_PIN_CAPTURE;

    /* TODO: camera controls (exposure), a pin for still pictures, and the side of the phone for applications */
    Filter->Version = KSFILTER_DESCRIPTOR_VERSION;
    if (Camera->Unit->Index == CAM_REAR)
    {
        Filter->Dispatch = &CamTorchDispatch;
        Filter->AutomationTable = &CamRearControls;
    }
    Filter->ReferenceGuid = &CAM_NAME_FILTER;
    Filter->PinDescriptorsCount = 1;
    Filter->PinDescriptorSize = sizeof(*Pin);
    Filter->PinDescriptors = Pin;
    Filter->CategoriesCount = RTL_NUMBER_OF(CamCategories);
    Filter->Categories = CamCategories;
    Camera->Filter = Filter;
    return STATUS_SUCCESS;
}
