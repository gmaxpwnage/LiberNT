/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Live preview and photos of a camera through Media Foundation
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wincodec.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <ks.h>
#include <ksmedia.h>
#include <strmif.h>
#include <wchar.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include "capture.h"
#include "list.h"
#include "point.h"
#include "turn.h"

#define CAMERA_RETRY_MS 1000
#define MAX_POWER       100
#define MARKER_SHARE    50
#define MARKER_MS       1500

#define FIRST_VIDEO_STREAM ((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM)

/* IKsControl: the declaration in ksproxy.h lacks the methods of IUnknown in C */
typedef struct _KS_CONTROL KS_CONTROL;
typedef struct _KS_CONTROL_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(KS_CONTROL *This, REFIID Id, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(KS_CONTROL *This);
    ULONG (STDMETHODCALLTYPE *Release)(KS_CONTROL *This);
    HRESULT (STDMETHODCALLTYPE *KsProperty)(KS_CONTROL *This, PKSPROPERTY Property, ULONG PropertyLength, void *Data, ULONG DataLength, ULONG *Returned);
    HRESULT (STDMETHODCALLTYPE *KsMethod)(KS_CONTROL *This, PKSMETHOD Method, ULONG MethodLength, void *Data, ULONG DataLength, ULONG *Returned);
    HRESULT (STDMETHODCALLTYPE *KsEvent)(KS_CONTROL *This, PKSEVENT Event, ULONG EventLength, void *Data, ULONG DataLength, ULONG *Returned);
} KS_CONTROL_VTBL;
struct _KS_CONTROL
{
    const KS_CONTROL_VTBL *lpVtbl;
};

typedef enum _POINT_STATE
{
    PointSearches,
    PointFocused,
    PointFailed
} POINT_STATE;

typedef struct _CAMERA_FORMAT
{
    GUID Subtype;
    UINT32 Width;
    UINT32 Height;
    UINT32 RateNumerator;
    UINT32 RateDenominator;
} CAMERA_FORMAT;

static HWND MainWindow;
static CRITICAL_SECTION FrameLock;
static BYTE *FramePixels;
static UINT32 FrameWidth;
static UINT32 FrameHeight;
static UINT FrameTurns;
static volatile LONG ScreenOrientation;
static RECT PictureArea;
static UINT StatusId = IDS_SEARCHING;
static volatile LONG StopRequested;
static volatile LONG RequestedFormat = -1;
static HANDLE CaptureThreadHandle;
static CAMERA_FORMAT Formats[256];
static LONG FormatCount;
static LONG CurrentFormat = -1;
static volatile LONG RequestedCamera = -1;
/* The frame lock protects it */
static CAMERA_LIST Cameras;
/* A camera came or went */
static HANDLE CamerasChanged;
static volatile LONG FlashMode = FlashAuto;
static volatile LONG PhotoRequested;
static WCHAR PhotoName[64];
/* The frame lock protects these */
static BOOL HasFocus;
static BOOL HasPoints;
static FOCUS_MODE FocusMode;
static RECT FocusRegion;
static POINT_STATE PointState;
static DWORD PointTime;
static BOOL NewFocus;
static LONG FocusValue;
static LONG FocusMinimum;
static LONG FocusMaximum;
/* Only the capture thread uses these */
static IAMCameraControl *CameraControl;
static KS_CONTROL *Controls;
static ULONGLONG TorchModes;
static BYTE CameraLocation[LOCATION_BYTES];
static ULONG LocationSize;
/* The camera sets it when it has focused on a point */
static HANDLE PointDone;
static BOOL PointSent;

static BYTE
ClampByte(int Value)
{
    return Value < 0 ? 0 : (Value > 255 ? 255 : (BYTE)Value);
}

static void
PutPixel(BYTE *Out, int Y, int U, int V)
{
    int C = (Y - 16) * 298;
    int D = U - 128;
    int E = V - 128;

    Out[0] = ClampByte((C + 516 * D + 128) >> 8);
    Out[1] = ClampByte((C - 100 * D - 208 * E + 128) >> 8);
    Out[2] = ClampByte((C + 409 * E + 128) >> 8);
    Out[3] = 255;
}

static void
ConvertYuy2(const BYTE *Source, UINT32 Width, UINT32 Height, BYTE *Out)
{
    UINT32 X, Y;

    for (Y = 0; Y < Height; Y++)
    {
        for (X = 0; X + 1 < Width; X += 2, Source += 4, Out += 8)
        {
            PutPixel(Out, Source[0], Source[1], Source[3]);
            PutPixel(Out + 4, Source[2], Source[1], Source[3]);
        }
    }
}

static void
ConvertNv12(const BYTE *Source, UINT32 Width, UINT32 Height, BYTE *Out)
{
    const BYTE *Chroma = Source + Width * Height;
    UINT32 X, Y;

    for (Y = 0; Y < Height; Y++)
    {
        const BYTE *Row = Chroma + (Y / 2) * Width;

        for (X = 0; X < Width; X++, Out += 4)
            PutPixel(Out, Source[Y * Width + X], Row[X & ~1u], Row[(X & ~1u) + 1]);
    }
}

static BOOL
DecodeJpeg(IWICImagingFactory *Factory, const BYTE *Source, DWORD Length, UINT32 Width, UINT32 Height, BYTE *Out)
{
    IWICStream *Stream = NULL;
    IWICBitmapDecoder *Decoder = NULL;
    IWICBitmapFrameDecode *Frame = NULL;
    IWICBitmapSource *Converted = NULL;
    BOOL Result = FALSE;

    if (!Factory ||
        FAILED(IWICImagingFactory_CreateStream(Factory, &Stream)) ||
        FAILED(IWICStream_InitializeFromMemory(Stream, (BYTE *)Source, Length)) ||
        FAILED(IWICImagingFactory_CreateDecoderFromStream(Factory, (IStream *)Stream, NULL, WICDecodeMetadataCacheOnDemand, &Decoder)) ||
        FAILED(IWICBitmapDecoder_GetFrame(Decoder, 0, &Frame)) ||
        FAILED(WICConvertBitmapSource(&GUID_WICPixelFormat32bppBGRA, (IWICBitmapSource *)Frame, &Converted)))
    {
        goto done;
    }

    Result = SUCCEEDED(IWICBitmapSource_CopyPixels(Converted, NULL, Width * 4, Width * Height * 4, Out));

done:
    if (Converted)
        IWICBitmapSource_Release(Converted);
    if (Frame)
        IWICBitmapFrameDecode_Release(Frame);
    if (Decoder)
        IWICBitmapDecoder_Release(Decoder);
    if (Stream)
        IWICStream_Release(Stream);
    return Result;
}

static void
SetStatus(UINT Id)
{
    StatusId = Id;
    PostMessageW(MainWindow, WM_APP_STATUS, 0, 0);
}

static LONG
ChooseDefaultFormat(void)
{
    LONG Best = -1, Index;
    UINT64 BestScore = 0;

    for (Index = 0; Index < FormatCount; Index++)
    {
        const CAMERA_FORMAT *Format = &Formats[Index];
        UINT64 Area = (UINT64)Format->Width * Format->Height;
        UINT32 Rate = Format->RateDenominator ? Format->RateNumerator / Format->RateDenominator : 0;
        UINT64 Score;

        if (Format->Width > 1920 || Format->Height > 1080 || Rate < 15)
            continue;

        Score = Area * 2 + (IsEqualGUID(&Format->Subtype, &MFVideoFormat_YUY2) ? 1 : 0);
        if (Score > BestScore)
        {
            BestScore = Score;
            Best = Index;
        }
    }

    return Best >= 0 ? Best : (FormatCount ? 0 : -1);
}

static HRESULT
CallControl(ULONG Type, ULONG Id, ULONGLONG Flags, KSCAMERA_EXTENDEDPROP_HEADER *Header, ULONG Size)
{
    static const GUID ExtendedControls = { STATIC_KSPROPERTYSETID_ExtendedCameraControl };
    KSPROPERTY Property;
    ULONG Returned = 0;

    Property.Set = ExtendedControls;
    Property.Id = Id;
    Property.Flags = Type;
    Header->Version = 1;
    Header->PinId = KSCAMERA_EXTENDEDPROP_FILTERSCOPE;
    Header->Size = Size;
    Header->Flags = Flags;
    return Controls->lpVtbl->KsProperty(Controls, &Property, sizeof(Property), Header, Size, &Returned);
}

static HRESULT
CallTorch(ULONG Type, KSCAMERA_EXTENDEDPROP_HEADER *Header, ULONGLONG Mode)
{
    struct
    {
        KSCAMERA_EXTENDEDPROP_HEADER Header;
        KSCAMERA_EXTENDEDPROP_VALUE Power;
    } Data = { { 0 } };
    HRESULT hr;

    Data.Power.Value.ull = MAX_POWER;
    hr = CallControl(Type, KSPROPERTY_CAMERACONTROL_EXTENDED_TORCHMODE, Mode, &Data.Header, sizeof(Data));
    if (Header)
        *Header = Data.Header;
    return hr;
}

static void
SwitchLight(BOOL On)
{
    ULONGLONG Mode = KSCAMERA_EXTENDEDPROP_VIDEOTORCH_OFF;

    /* A camera without a flash usually faces the user, as the screen does. The window is white when this returns. */
    if (!TorchModes)
    {
        SendMessageW(MainWindow, WM_APP_LIGHT, On, 0);
        return;
    }
    if (On)
    {
        Mode = (TorchModes & KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON_ADJUSTABLEPOWER) ? KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON_ADJUSTABLEPOWER
                                                                                : KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON;
    }
    CallTorch(KSPROPERTY_TYPE_SET, NULL, Mode);
}

static void
OpenTorch(IMFMediaSource *Source)
{
    static const GUID ControlId = { 0x28f54685, 0x06fd, 0x11d2, { 0xb2, 0x7a, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96 } };
    KSCAMERA_EXTENDEDPROP_HEADER Header = { 0 };

    if (FAILED(IMFMediaSource_QueryInterface(Source, &ControlId, (void **)&Controls)))
        Controls = NULL;
    if (Controls && SUCCEEDED(CallTorch(KSPROPERTY_TYPE_GET, &Header, 0)))
        TorchModes = Header.Capability;
    else
        TorchModes = 0;
}

static void
CloseTorch(void)
{
    if (Controls)
        Controls->lpVtbl->Release(Controls);
    Controls = NULL;
}

static BOOL
OpenPoints(void)
{
    struct
    {
        KSCAMERA_EXTENDEDPROP_HEADER Header;
        KSCAMERA_EXTENDEDPROP_ROI_CONFIGCAPSHEADER List;
        KSCAMERA_EXTENDEDPROP_ROI_CONFIGCAPS Items[3];
    } Limits = { { 0 } };
    static const GUID Completions = { STATIC_KSEVENTSETID_ExtendedCameraControl };
    KSEVENTDATA Notification = { 0 };
    ULONG Index, Returned = 0;
    KSEVENT Event;

    if (!Controls || FAILED(CallControl(KSPROPERTY_TYPE_GET, KSPROPERTY_CAMERACONTROL_EXTENDED_ROI_CONFIGCAPS, 0, &Limits.Header, sizeof(Limits))))
        return FALSE;
    for (Index = 0; Index < min(Limits.List.ConfigCapCount, ARRAYSIZE(Limits.Items)); Index++)
    {
        if (Limits.Items[Index].ControlId == KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSMODE && Limits.Items[Index].MaxNumberOfROIs)
            break;
    }
    if (Index == min(Limits.List.ConfigCapCount, ARRAYSIZE(Limits.Items)))
        return FALSE;

    PointDone = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!PointDone)
        return FALSE;
    Event.Set = Completions;
    Event.Id = KSPROPERTY_CAMERACONTROL_EXTENDED_ROI_ISPCONTROL;
    Event.Flags = KSEVENT_TYPE_ENABLE;
    Notification.NotificationType = KSEVENTF_EVENT_HANDLE;
    Notification.EventHandle.Event = PointDone;
    if (SUCCEEDED(Controls->lpVtbl->KsEvent(Controls, &Event, sizeof(Event), &Notification, sizeof(Notification), &Returned)))
        return TRUE;
    CloseHandle(PointDone);
    PointDone = NULL;
    return FALSE;
}

/* Without a region the camera goes back to its own choice */
static HRESULT
SendPoint(const RECT *Region)
{
    struct
    {
        KSCAMERA_EXTENDEDPROP_HEADER Header;
        KSCAMERA_EXTENDEDPROP_ROI_ISPCONTROLHEADER List;
        KSCAMERA_EXTENDEDPROP_ROI_ISPCONTROL Control;
        KSCAMERA_EXTENDEDPROP_ROI_FOCUS Focus;
    } Data = { { 0 } };
    ULONG Size = Region ? sizeof(Data) : sizeof(Data.Header) + sizeof(Data.List);

    Data.List.Size = Size - sizeof(Data.Header);
    if (Region)
    {
        Data.List.ControlCount = 1;
        Data.Control.ControlId = KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSMODE;
        Data.Control.ROICount = 1;
        Data.Focus.ROIInfo.Region = *Region;
        Data.Focus.ROIInfo.Flags = KSCAMERA_EXTENDEDPROP_VIDEOPROCFLAG_AUTO | KSCAMERA_EXTENDEDPROP_FOCUS_RANGE_FULLRANGE;
        Data.Focus.ROIInfo.Weight = 100;
        Data.Focus.ROIInfo.RegionOfInterestType = KSCAMERA_EXTENDEDPROP_ROITYPE_UNKNOWN;
        ResetEvent(PointDone);
    }
    return CallControl(KSPROPERTY_TYPE_SET, KSPROPERTY_CAMERACONTROL_EXTENDED_ROI_ISPCONTROL, 0, &Data.Header, Size);
}

static POINT_STATE
GetPointResult(void)
{
    struct
    {
        KSCAMERA_EXTENDEDPROP_HEADER Header;
        KSCAMERA_EXTENDEDPROP_VALUE Value;
    } Data = { { 0 } };

    if (FAILED(CallControl(KSPROPERTY_TYPE_GET, KSPROPERTY_CAMERACONTROL_EXTENDED_FOCUSSTATE, 0, &Data.Header, sizeof(Data))))
        return PointFailed;
    return Data.Header.Flags == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_FOCUSED ? PointFocused : PointFailed;
}

static void
OpenFocus(IMFMediaSource *Source)
{
    static const GUID ControlId = { 0xc6e13370, 0x30ac, 0x11d0, { 0xa1, 0x8c, 0x00, 0xa0, 0xc9, 0x11, 0x89, 0x56 } };
    LONG Minimum = 0, Maximum = 0, Step = 0, Default = 0, Modes = 0;
    BOOL Found, Points;

    if (FAILED(IMFMediaSource_QueryInterface(Source, &ControlId, (void **)&CameraControl)))
        CameraControl = NULL;
    Found = CameraControl &&
            SUCCEEDED(IAMCameraControl_GetRange(CameraControl, CameraControl_Focus, &Minimum, &Maximum, &Step, &Default, &Modes)) &&
            (Modes & CameraControl_Flags_Auto) && (Modes & CameraControl_Flags_Manual) && Minimum < Maximum;
    Points = Found && OpenPoints();
    PointSent = FALSE;
    EnterCriticalSection(&FrameLock);
    HasFocus = Found;
    HasPoints = Points;
    FocusMode = FocusAuto;
    NewFocus = Found;
    FocusValue = Default;
    FocusMinimum = Minimum;
    FocusMaximum = Maximum;
    LeaveCriticalSection(&FrameLock);
}

static void
CloseFocus(void)
{
    EnterCriticalSection(&FrameLock);
    HasFocus = HasPoints = FALSE;
    LeaveCriticalSection(&FrameLock);
    /* The camera has a reference of its own until it closes */
    if (PointDone)
        CloseHandle(PointDone);
    PointDone = NULL;
    if (CameraControl)
        IAMCameraControl_Release(CameraControl);
    CameraControl = NULL;
}

/* The caller of this and the next function holds the frame lock */
static void
SendFocus(void)
{
    if (FocusMode == FocusPoint)
    {
        PointSent = TRUE;
        PointState = SUCCEEDED(SendPoint(&FocusRegion)) ? PointSearches : PointFailed;
        PointTime = GetTickCount();
        return;
    }
    if (PointSent)
        SendPoint(NULL);
    PointSent = FALSE;
    IAMCameraControl_Set(CameraControl, CameraControl_Focus, FocusValue,
                         FocusMode == FocusManual ? CameraControl_Flags_Manual : CameraControl_Flags_Auto);
}

static void
FollowPoint(void)
{
    if (FocusMode != FocusPoint || PointState != PointSearches || WaitForSingleObject(PointDone, 0) != WAIT_OBJECT_0)
        return;
    PointState = GetPointResult();
    PointTime = GetTickCount();
}

/* Sends what the user chose, and shows where autofocus put the lens */
static LONG
FollowFocus(void)
{
    LONG Value, Flags = 0, Result;
    BOOL Moved = FALSE;

    EnterCriticalSection(&FrameLock);
    if (HasFocus)
    {
        if (NewFocus)
            SendFocus();
        NewFocus = FALSE;
        FollowPoint();
        if (FocusMode != FocusManual && SUCCEEDED(IAMCameraControl_Get(CameraControl, CameraControl_Focus, &Value, &Flags)))
        {
            Moved = Value != FocusValue;
            FocusValue = Value;
        }
    }
    Result = FocusValue;
    LeaveCriticalSection(&FrameLock);
    if (Moved)
        PostMessageW(MainWindow, WM_APP_FOCUS, 0, 0);
    return Result;
}

static BOOL
WritePhoto(IWICImagingFactory *Factory, const WCHAR *Path, UINT32 Width, UINT32 Height, BYTE *Pixels)
{
    IWICBitmapFrameEncode *Frame = NULL;
    IWICBitmapEncoder *Encoder = NULL;
    IWICBitmap *Bitmap = NULL;
    IWICStream *Stream = NULL;
    BOOL Result;

    Result = SUCCEEDED(IWICImagingFactory_CreateBitmapFromMemory(Factory, Width, Height, &GUID_WICPixelFormat32bppBGR, Width * 4,
                                                                 Width * Height * 4, Pixels, &Bitmap)) &&
             SUCCEEDED(IWICImagingFactory_CreateStream(Factory, &Stream)) &&
             SUCCEEDED(IWICStream_InitializeFromFilename(Stream, Path, GENERIC_WRITE)) &&
             SUCCEEDED(IWICImagingFactory_CreateEncoder(Factory, &GUID_ContainerFormatJpeg, NULL, &Encoder)) &&
             SUCCEEDED(IWICBitmapEncoder_Initialize(Encoder, (IStream *)Stream, WICBitmapEncoderNoCache)) &&
             SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(Encoder, &Frame, NULL)) &&
             SUCCEEDED(IWICBitmapFrameEncode_Initialize(Frame, NULL)) &&
             SUCCEEDED(IWICBitmapFrameEncode_WriteSource(Frame, (IWICBitmapSource *)Bitmap, NULL)) &&
             SUCCEEDED(IWICBitmapFrameEncode_Commit(Frame)) &&
             SUCCEEDED(IWICBitmapEncoder_Commit(Encoder));

    if (Frame)
        IWICBitmapFrameEncode_Release(Frame);
    if (Encoder)
        IWICBitmapEncoder_Release(Encoder);
    if (Stream)
        IWICStream_Release(Stream);
    if (Bitmap)
        IWICBitmap_Release(Bitmap);
    return Result;
}

/* The folder and the names of the Windows Camera app */
static BOOL
SavePhoto(IWICImagingFactory *Factory, const CAMERA_FORMAT *Format, BYTE *Pixels, UINT Turns)
{
    WCHAR Path[MAX_PATH], Name[ARRAYSIZE(PhotoName)];
    PWSTR Pictures = NULL;
    BYTE *Turned = NULL;
    SYSTEMTIME Time;
    BOOL Saved;
    int Length;
    UINT Copy;

    if (!Factory || FAILED(SHGetKnownFolderPath(&FOLDERID_Pictures, KF_FLAG_CREATE, NULL, &Pictures)))
        return FALSE;
    Length = _snwprintf(Path, ARRAYSIZE(Path), L"%ls\\Camera Roll", Pictures);
    CoTaskMemFree(Pictures);
    if (Length < 0 || Length + 1 + ARRAYSIZE(Name) > ARRAYSIZE(Path))
        return FALSE;
    CreateDirectoryW(Path, NULL);
    Path[Length++] = L'\\';

    GetLocalTime(&Time);
    Copy = 1;
    do
    {
        WCHAR Suffix[16] = L"";

        if (Copy > 1)
            _snwprintf(Suffix, ARRAYSIZE(Suffix), L" (%u)", Copy);
        _snwprintf(Name, ARRAYSIZE(Name), L"WIN_%04u%02u%02u_%02u_%02u_%02u_Pro%ls.jpg", Time.wYear, Time.wMonth, Time.wDay,
                   Time.wHour, Time.wMinute, Time.wSecond, Suffix);
        wcscpy(Path + Length, Name);
    } while (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES && ++Copy < 100);
    if (Copy == 100)
        return FALSE;

    if (Turns)
    {
        Turned = malloc((SIZE_T)Format->Width * Format->Height * 4);
        if (!Turned)
            return FALSE;
        TurnPicture(Pixels, Format->Width, Format->Height, Turns, Turned);
        Pixels = Turned;
    }
    Saved = WritePhoto(Factory, Path, Turns % 2 ? Format->Height : Format->Width, Turns % 2 ? Format->Width : Format->Height, Pixels);
    free(Turned);
    if (!Saved)
        DeleteFileW(Path);
    EnterCriticalSection(&FrameLock);
    wcscpy(PhotoName, Name);
    LeaveCriticalSection(&FrameLock);
    return Saved;
}

static BOOL
IsSupportedSubtype(const GUID *Subtype)
{
    return IsEqualGUID(Subtype, &MFVideoFormat_YUY2) ||
           IsEqualGUID(Subtype, &MFVideoFormat_NV12) ||
           IsEqualGUID(Subtype, &MFVideoFormat_MJPG);
}

static void
LoadFormats(IMFSourceReader *Reader)
{
    DWORD Index;

    FormatCount = 0;
    for (Index = 0; FormatCount < (LONG)ARRAYSIZE(Formats); Index++)
    {
        IMFMediaType *Type;
        CAMERA_FORMAT Format = { 0 };
        UINT64 Value = 0;

        if (FAILED(IMFSourceReader_GetNativeMediaType(Reader, FIRST_VIDEO_STREAM, Index, &Type)))
            break;

        IMFMediaType_GetGUID(Type, &MF_MT_SUBTYPE, &Format.Subtype);
        if (SUCCEEDED(IMFMediaType_GetUINT64(Type, &MF_MT_FRAME_SIZE, &Value)))
        {
            Format.Width = (UINT32)(Value >> 32);
            Format.Height = (UINT32)Value;
        }
        Value = 0;
        if (SUCCEEDED(IMFMediaType_GetUINT64(Type, &MF_MT_FRAME_RATE, &Value)))
        {
            Format.RateNumerator = (UINT32)(Value >> 32);
            Format.RateDenominator = (UINT32)Value;
        }
        IMFMediaType_Release(Type);

        if (IsSupportedSubtype(&Format.Subtype) && Format.Width && Format.Height)
            Formats[FormatCount++] = Format;
    }
}

static HRESULT
SelectFormat(IMFSourceReader *Reader, LONG Wanted)
{
    const CAMERA_FORMAT *Target = &Formats[Wanted];
    DWORD Index;

    for (Index = 0; ; Index++)
    {
        IMFMediaType *Type;
        GUID Subtype = { 0 };
        UINT64 Size = 0, Rate = 0;
        HRESULT hr;

        if (FAILED(IMFSourceReader_GetNativeMediaType(Reader, FIRST_VIDEO_STREAM, Index, &Type)))
            return E_FAIL;

        IMFMediaType_GetGUID(Type, &MF_MT_SUBTYPE, &Subtype);
        IMFMediaType_GetUINT64(Type, &MF_MT_FRAME_SIZE, &Size);
        IMFMediaType_GetUINT64(Type, &MF_MT_FRAME_RATE, &Rate);
        if (IsEqualGUID(&Subtype, &Target->Subtype) &&
            (UINT32)(Size >> 32) == Target->Width && (UINT32)Size == Target->Height &&
            (UINT32)(Rate >> 32) == Target->RateNumerator && (UINT32)Rate == Target->RateDenominator)
        {
            hr = IMFSourceReader_SetCurrentMediaType(Reader, FIRST_VIDEO_STREAM, NULL, Type);
            IMFMediaType_Release(Type);
            return hr;
        }
        IMFMediaType_Release(Type);
    }
}

static BOOL
PublishFrame(const CAMERA_FORMAT *Format, const BYTE *Data, DWORD Length, IWICImagingFactory *Factory, BYTE *Work)
{
    BOOL Converted = FALSE;
    RECT Area;

    if (IsEqualGUID(&Format->Subtype, &MFVideoFormat_YUY2))
    {
        if (Length >= Format->Width * Format->Height * 2)
        {
            ConvertYuy2(Data, Format->Width, Format->Height, Work);
            Converted = TRUE;
        }
    }
    else if (IsEqualGUID(&Format->Subtype, &MFVideoFormat_NV12))
    {
        if (Length >= Format->Width * Format->Height * 3 / 2)
        {
            ConvertNv12(Data, Format->Width, Format->Height, Work);
            Converted = TRUE;
        }
    }
    else
    {
        Converted = DecodeJpeg(Factory, Data, Length, Format->Width, Format->Height, Work);
    }

    if (!Converted)
        return FALSE;

    EnterCriticalSection(&FrameLock);
    if (FramePixels)
    {
        FrameTurns = PictureTurns(CameraLocation, LocationSize, ScreenOrientation);
        FrameWidth = FrameTurns % 2 ? Format->Height : Format->Width;
        FrameHeight = FrameTurns % 2 ? Format->Width : Format->Height;
        TurnPicture(Work, Format->Width, Format->Height, FrameTurns, FramePixels);
    }
    Area = PictureArea;
    LeaveCriticalSection(&FrameLock);
    InvalidateRect(MainWindow, &Area, FALSE);
    return TRUE;
}

static BOOL
PrepareFrameBuffers(const CAMERA_FORMAT *Format, BYTE **Work)
{
    SIZE_T Size = (SIZE_T)Format->Width * Format->Height * 4;
    BYTE *Pixels = malloc(Size);

    free(*Work);
    *Work = malloc(Size);
    if (!Pixels || !*Work)
    {
        free(Pixels);
        return FALSE;
    }
    memset(Pixels, 0, Size);

    EnterCriticalSection(&FrameLock);
    free(FramePixels);
    FramePixels = Pixels;
    FrameWidth = Format->Width;
    FrameHeight = Format->Height;
    FrameTurns = 0;
    LeaveCriticalSection(&FrameLock);
    return TRUE;
}

static void
HandlePhoto(SHOT *Shot, const CAMERA_FORMAT *Format, IWICImagingFactory *Factory, BYTE *Work)
{
    if (!Shot->Busy && InterlockedExchange(&PhotoRequested, FALSE))
        ShotBegin(Shot, (FLASH_MODE)FlashMode);

    switch (ShotFrame(Shot, ShotMeasure(Work, Format->Width, Format->Height), FollowFocus()))
    {
        case ShotLight:
            SwitchLight(TRUE);
            break;

        case ShotSave:
            SwitchLight(FALSE);
            PostMessageW(MainWindow, WM_APP_PHOTO, SavePhoto(Factory, Format, Work, FrameTurns), 0);
            break;

        default:
            break;
    }
}

static BOOL
LoadCameras(IMFActivate **Devices, UINT32 Count)
{
    LONG Index;
    BOOL Found;

    EnterCriticalSection(&FrameLock);
    Cameras.Count = min(Count, MAX_CAMERAS);
    for (Index = 0; Index < Cameras.Count; Index++)
    {
        if (FAILED(IMFActivate_GetString(Devices[Index], &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, Cameras.Names[Index], CAMERA_NAME, NULL)))
            LoadStringW(GetModuleHandleW(NULL), IDS_TITLE, Cameras.Names[Index], CAMERA_NAME);
        if (FAILED(IMFActivate_GetString(Devices[Index], &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, Cameras.Links[Index], CAMERA_LINK, NULL)))
            Cameras.Links[Index][0] = 0;
    }
    Found = ListUpdate(&Cameras);
    LeaveCriticalSection(&FrameLock);
    return Found;
}

static UINT32
FindCameras(IMFActivate ***Devices)
{
    IMFAttributes *Attributes = NULL;
    UINT32 Count = 0;

    *Devices = NULL;
    if (FAILED(MFCreateAttributes(&Attributes, 1)))
        return 0;
    if (FAILED(IMFAttributes_SetGUID(Attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) ||
        FAILED(MFEnumDeviceSources(Attributes, Devices, &Count)))
    {
        Count = 0;
    }
    IMFAttributes_Release(Attributes);
    return Count;
}

static void
FreeCameras(IMFActivate **Devices, UINT32 Count)
{
    UINT32 Index;

    for (Index = 0; Index < Count; Index++)
        IMFActivate_Release(Devices[Index]);
    CoTaskMemFree(Devices);
}

/* FALSE if the camera that streams is gone */
static BOOL
RefreshCameras(void)
{
    IMFActivate **Devices;
    UINT32 Count = FindCameras(&Devices);
    BOOL Found = LoadCameras(Devices, Count);

    FreeCameras(Devices, Count);
    PostMessageW(MainWindow, WM_APP_CAMERAS, 0, 0);
    return Found;
}

static DWORD CALLBACK
CameraNotify(HCMNOTIFICATION Notification, PVOID Context, CM_NOTIFY_ACTION Action, PCM_NOTIFY_EVENT_DATA Data, DWORD Size)
{
    UNREFERENCED_PARAMETER(Notification);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(Size);
    if (Action == CM_NOTIFY_ACTION_DEVICEINTERFACEARRIVAL || Action == CM_NOTIFY_ACTION_DEVICEINTERFACEREMOVAL)
        SetEvent(CamerasChanged);
    return ERROR_SUCCESS;
}

static BOOL
StreamFrames(IMFSourceReader *Reader, const CAMERA_FORMAT *Format, IWICImagingFactory *Factory, BYTE *Work, SHOT *Shot)
{
    while (!StopRequested && RequestedFormat < 0 && RequestedCamera < 0)
    {
        IMFSample *Sample = NULL;
        IMFMediaBuffer *Buffer = NULL;
        DWORD Stream = 0, Flags = 0, Length = 0;
        LONGLONG Time = 0;
        BYTE *Data = NULL;

        if (WaitForSingleObject(CamerasChanged, 0) == WAIT_OBJECT_0 && !RefreshCameras())
            return FALSE;
        if (FAILED(IMFSourceReader_ReadSample(Reader, FIRST_VIDEO_STREAM, 0, &Stream, &Flags, &Time, &Sample)))
            return FALSE;
        if (Flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))
            return FALSE;
        if (!Sample)
            continue;

        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(Sample, &Buffer)))
        {
            if (SUCCEEDED(IMFMediaBuffer_Lock(Buffer, &Data, NULL, &Length)))
            {
                if (PublishFrame(Format, Data, Length, Factory, Work))
                    HandlePhoto(Shot, Format, Factory, Work);
                IMFMediaBuffer_Unlock(Buffer);
            }
            IMFMediaBuffer_Release(Buffer);
        }
        IMFSample_Release(Sample);
    }

    return TRUE;
}

static void
RunCamera(IMFMediaSource *Source, IWICImagingFactory *Factory, BYTE **Work)
{
    FormatCount = 0;
    CurrentFormat = -1;
    OpenTorch(Source);
    OpenFocus(Source);

    while (!StopRequested && RequestedCamera < 0)
    {
        IMFSourceReader *Reader = NULL;
        BOOL Running;
        LONG Wanted;
        SHOT Shot;

        if (FAILED(MFCreateSourceReaderFromMediaSource(Source, NULL, &Reader)))
        {
            SetStatus(IDS_STOPPED);
            break;
        }

        if (!FormatCount)
        {
            LoadFormats(Reader);
            PostMessageW(MainWindow, WM_APP_FORMATS, 0, 0);
        }

        Wanted = InterlockedExchange(&RequestedFormat, -1);
        if (Wanted < 0 || Wanted >= FormatCount)
            Wanted = CurrentFormat >= 0 ? CurrentFormat : ChooseDefaultFormat();

        if (Wanted < 0 || FAILED(SelectFormat(Reader, Wanted)) || !PrepareFrameBuffers(&Formats[Wanted], Work))
        {
            IMFSourceReader_Release(Reader);
            SetStatus(IDS_STOPPED);
            break;
        }

        CurrentFormat = Wanted;
        ShotReset(&Shot);
        Running = StreamFrames(Reader, &Formats[Wanted], Factory, *Work, &Shot);
        /* A photo that waited for its light goes to the next stream */
        if (Shot.Lit)
            SwitchLight(FALSE);
        if (Shot.Busy)
            InterlockedExchange(&PhotoRequested, TRUE);
        IMFSourceReader_Release(Reader);

        if (!Running)
        {
            SetStatus(IDS_STOPPED);
            break;
        }
    }
    CloseFocus();
    CloseTorch();
}

/* An interface of its own for each camera of a device that has several, otherwise the device has the location */
static void
LoadLocation(IMFActivate *Activate)
{
    WCHAR Instance[MAX_DEVICE_ID_LEN];
    DEVPROPTYPE Type;
    DEVINST Device;
    WCHAR *Link;
    UINT32 Length;
    ULONG Size;

    LocationSize = 0;
    if (FAILED(IMFActivate_GetAllocatedString(Activate, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &Link, &Length)))
        return;
    Size = sizeof(CameraLocation);
    if (CM_Get_Device_Interface_PropertyW(Link, &DEVPKEY_Device_PhysicalDeviceLocation, &Type, CameraLocation, &Size, 0) == CR_SUCCESS &&
        Type == DEVPROP_TYPE_BINARY)
    {
        LocationSize = Size;
    }
    else
    {
        Size = sizeof(Instance);
        if (CM_Get_Device_Interface_PropertyW(Link, &DEVPKEY_Device_InstanceId, &Type, (BYTE *)Instance, &Size, 0) == CR_SUCCESS &&
            CM_Locate_DevNodeW(&Device, Instance, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS)
        {
            Size = sizeof(CameraLocation);
            if (CM_Get_DevNode_PropertyW(Device, &DEVPKEY_Device_PhysicalDeviceLocation, &Type, CameraLocation, &Size, 0) == CR_SUCCESS &&
                Type == DEVPROP_TYPE_BINARY)
            {
                LocationSize = Size;
            }
        }
    }
    CoTaskMemFree(Link);
}

static DWORD WINAPI
CaptureThread(PVOID Parameter)
{
    static const GUID Category = { STATIC_KSCATEGORY_VIDEO_CAMERA };
    CM_NOTIFY_FILTER Filter = { sizeof(Filter) };
    IWICImagingFactory *Factory = NULL;
    HCMNOTIFICATION Notification = NULL;
    BYTE *Work = NULL;

    UNREFERENCED_PARAMETER(Parameter);

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&Factory);
    Filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEINTERFACE;
    Filter.u.DeviceInterface.ClassGuid = Category;
    if (CM_Register_Notification(&Filter, NULL, CameraNotify, &Notification) != CR_SUCCESS)
        Notification = NULL;

    while (!StopRequested)
    {
        IMFActivate **Devices;
        IMFMediaSource *Source = NULL;
        LONG Wanted = InterlockedExchange(&RequestedCamera, -1);
        UINT32 Count = FindCameras(&Devices);

        if (!LoadCameras(Devices, Count))
        {
            /* The number on the command line, or another camera in place of one that is gone */
            EnterCriticalSection(&FrameLock);
            if (ListChoose(&Cameras, Cameras.Chosen[0] ? 0 : Wanted) || ListChoose(&Cameras, 0))
                ListUpdate(&Cameras);
            LeaveCriticalSection(&FrameLock);
        }
        if (Count != 0 &&
            SUCCEEDED(IMFActivate_ActivateObject(Devices[Cameras.Current], &IID_IMFMediaSource, (void **)&Source)))
        {
            LoadLocation(Devices[Cameras.Current]);
            RunCamera(Source, Factory, &Work);
            IMFMediaSource_Shutdown(Source);
            IMFMediaSource_Release(Source);
        }
        else
        {
            SetStatus(IDS_NO_CAMERA);
        }
        FreeCameras(Devices, Count);

        if (!StopRequested && RequestedCamera < 0)
            WaitForSingleObject(CamerasChanged, CAMERA_RETRY_MS);
    }

    if (Notification)
        CM_Unregister_Notification(Notification);
    if (Factory)
        IWICImagingFactory_Release(Factory);
    free(Work);
    CoUninitialize();
    return 0;
}

static const WCHAR *
SubtypeName(const GUID *Subtype)
{
    if (IsEqualGUID(Subtype, &MFVideoFormat_YUY2))
        return L"YUY2";
    if (IsEqualGUID(Subtype, &MFVideoFormat_NV12))
        return L"NV12";
    return L"MJPEG";
}

void
CaptureInitialize(void)
{
    InitializeCriticalSection(&FrameLock);
}

BOOL
CaptureStart(HWND Window, LONG Camera, LONG Format)
{
    MainWindow = Window;
    RequestedCamera = Camera;
    RequestedFormat = Format;
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL)))
        return FALSE;
    CamerasChanged = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!CamerasChanged)
        return FALSE;
    CaptureThreadHandle = CreateThread(NULL, 0, CaptureThread, NULL, 0, NULL);
    return CaptureThreadHandle != NULL;
}

void
CaptureStop(void)
{
    InterlockedExchange(&StopRequested, 1);
    if (CaptureThreadHandle)
    {
        WaitForSingleObject(CaptureThreadHandle, 5000);
        CloseHandle(CaptureThreadHandle);
    }
    MFShutdown();
}

UINT
CaptureStatus(void)
{
    return StatusId;
}

void
CaptureRunning(void)
{
    StatusId = 0;
}

BOOL
CaptureFormatName(LONG Index, WCHAR *Name, UINT Size)
{
    const CAMERA_FORMAT *Format = &Formats[Index];

    if (Index >= FormatCount)
        return FALSE;
    _snwprintf(Name, Size, L"%ls %ux%u, %u fps", SubtypeName(&Format->Subtype), Format->Width, Format->Height,
               Format->RateDenominator ? Format->RateNumerator / Format->RateDenominator : 0);
    Name[Size - 1] = 0;
    return TRUE;
}

LONG
CaptureCurrentFormat(void)
{
    return CurrentFormat;
}

void
CaptureChooseFormat(LONG Index)
{
    InterlockedExchange(&RequestedFormat, Index);
}

BOOL
CaptureCameraName(LONG Index, WCHAR *Name, UINT Size)
{
    BOOL Found;

    EnterCriticalSection(&FrameLock);
    Found = Index < Cameras.Count;
    if (Found)
        lstrcpynW(Name, Cameras.Names[Index], Size);
    LeaveCriticalSection(&FrameLock);
    return Found;
}

LONG
CaptureCurrentCamera(void)
{
    return Cameras.Current;
}

void
CaptureChooseCamera(LONG Index)
{
    BOOL Chosen;

    EnterCriticalSection(&FrameLock);
    Chosen = ListChoose(&Cameras, Index);
    LeaveCriticalSection(&FrameLock);
    if (Chosen)
        InterlockedExchange(&RequestedCamera, Index);
}

FLASH_MODE
CaptureFlashMode(void)
{
    return (FLASH_MODE)FlashMode;
}

void
CaptureChooseFlash(FLASH_MODE Mode)
{
    InterlockedExchange(&FlashMode, Mode);
}

void
CaptureRequestPhoto(BOOL Wanted)
{
    InterlockedExchange(&PhotoRequested, Wanted);
}

void
CapturePhotoName(WCHAR *Name, UINT Size)
{
    EnterCriticalSection(&FrameLock);
    lstrcpynW(Name, PhotoName, Size);
    LeaveCriticalSection(&FrameLock);
}

BOOL
CaptureFocus(CAPTURE_FOCUS *Focus)
{
    BOOL Found;

    EnterCriticalSection(&FrameLock);
    Found = HasFocus;
    Focus->Mode = FocusMode;
    Focus->Value = FocusValue;
    Focus->Minimum = FocusMinimum;
    Focus->Maximum = FocusMaximum;
    LeaveCriticalSection(&FrameLock);
    return Found;
}

/* Manual focus starts from where the lens is */
void
CaptureChooseFocus(FOCUS_MODE Mode, const LONG *Value)
{
    EnterCriticalSection(&FrameLock);
    FocusMode = Mode;
    if (Value)
        FocusValue = *Value;
    NewFocus = TRUE;
    LeaveCriticalSection(&FrameLock);
}

/* The caller holds the frame lock */
static void
PlacePicture(RECT *Picture)
{
    FitPicture(max(0, PictureArea.right - PictureArea.left), max(0, PictureArea.bottom - PictureArea.top), FrameWidth, FrameHeight, Picture);
    OffsetRect(Picture, PictureArea.left, PictureArea.top);
}

BOOL
CaptureFocusAt(POINT Point)
{
    RECT Picture, Region;
    BOOL Chosen = FALSE;

    EnterCriticalSection(&FrameLock);
    if (HasPoints && FramePixels && StatusId == 0)
    {
        PlacePicture(&Picture);
        Chosen = PointToRegion(&Picture, Point, &Region);
    }
    if (Chosen)
    {
        TurnRegion(&Region, (4 - FrameTurns) % 4);
        FocusMode = FocusPoint;
        FocusRegion = Region;
        PointState = PointSearches;
        NewFocus = TRUE;
    }
    LeaveCriticalSection(&FrameLock);
    return Chosen;
}

/* From the next picture on */
void
CaptureSetOrientation(DWORD Orientation)
{
    InterlockedExchange(&ScreenOrientation, Orientation);
}

void
CaptureSetArea(const RECT *Area)
{
    EnterCriticalSection(&FrameLock);
    PictureArea = *Area;
    LeaveCriticalSection(&FrameLock);
}

/* The caller holds the frame lock. White while the camera searches, then green or red. The picture that follows leaves it out, so it does not flicker. */
static void
PaintPoint(HDC Dc, const RECT *Picture, int Thin)
{
    static const COLORREF Colors[] = { RGB(255, 255, 255), RGB(0, 200, 80), RGB(230, 40, 40) };
    HBRUSH Brush;
    RECT Place, Side, Region = FocusRegion;
    int Line, Index;

    if (!HasFocus || FocusMode != FocusPoint || (PointState != PointSearches && GetTickCount() - PointTime > MARKER_MS))
        return;
    TurnRegion(&Region, FrameTurns);
    RegionToWindow(Picture, &Region, &Place);
    Line = max(Thin, (Place.right - Place.left) / MARKER_SHARE);
    Brush = CreateSolidBrush(Colors[PointState]);
    for (Index = 0; Index < 4; Index++)
    {
        Side = Place;
        if (Index == 0)
            Side.right = Side.left + Line;
        else if (Index == 1)
            Side.left = Side.right - Line;
        else if (Index == 2)
            Side.bottom = Side.top + Line;
        else
            Side.top = Side.bottom - Line;
        FillRect(Dc, &Side, Brush);
        ExcludeClipRect(Dc, Side.left, Side.top, Side.right, Side.bottom);
    }
    DeleteObject(Brush);
}

void
CapturePaint(HDC Dc, HBRUSH Around, int MarkerWidth)
{
    int Saved = SaveDC(Dc);

    EnterCriticalSection(&FrameLock);
    IntersectClipRect(Dc, PictureArea.left, PictureArea.top, PictureArea.right, PictureArea.bottom);
    if (FramePixels && StatusId == 0)
    {
        BITMAPINFO Info = { 0 };
        RECT Picture;

        PlacePicture(&Picture);
        Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
        Info.bmiHeader.biWidth = FrameWidth;
        Info.bmiHeader.biHeight = -(LONG)FrameHeight;
        Info.bmiHeader.biPlanes = 1;
        Info.bmiHeader.biBitCount = 32;
        Info.bmiHeader.biCompression = BI_RGB;

        PaintPoint(Dc, &Picture, MarkerWidth);
        SetStretchBltMode(Dc, COLORONCOLOR);
        StretchDIBits(Dc, Picture.left, Picture.top, Picture.right - Picture.left, Picture.bottom - Picture.top, 0, 0, FrameWidth, FrameHeight,
                      FramePixels, &Info, DIB_RGB_COLORS, SRCCOPY);
        ExcludeClipRect(Dc, Picture.left, Picture.top, Picture.right, Picture.bottom);
    }
    FillRect(Dc, &PictureArea, Around);
    LeaveCriticalSection(&FrameLock);
    RestoreDC(Dc, Saved);
}
