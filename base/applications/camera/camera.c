/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Live preview and photos of a camera through Media Foundation
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <commctrl.h>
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
#include "point.h"
#include "shot.h"

#define IDS_TITLE       100
#define IDS_SEARCHING   101
#define IDS_NO_CAMERA   102
#define IDS_STOPPED     103
#define IDS_FORMAT      104
#define IDS_CAMERA      105
#define IDS_FLASH_FIRST 106
#define IDS_PHOTO       109
#define IDS_NOT_SAVED   110
#define IDS_POWER       111
#define IDS_FOCUS_AUTO  112

#define ID_FORMAT_FIRST 1000
#define ID_FORMAT_LAST  1999
#define ID_CAMERA_FIRST 2000
#define MAX_CAMERAS     16
#define ID_FLASH        3000
#define ID_PHOTO        3001
#define ID_POWER        3002
#define ID_POWER_TEXT   3003
#define ID_FOCUS        3004
#define ID_FOCUS_MODE   3005
#define WM_APP_FORMATS  (WM_APP + 1)
#define WM_APP_STATUS   (WM_APP + 2)
#define WM_APP_PHOTO    (WM_APP + 3)
#define WM_APP_LIGHT    (WM_APP + 4)
#define WM_APP_FOCUS    (WM_APP + 5)
#define CAMERA_RETRY_MS 1000
#define LIGHT_CLASS     L"LiberNTCameraLight"
#define BAR_HEIGHT      56
#define BAR_MARGIN      6
#define POWER_WIDTH     130
#define MAX_POWER       100
#define POWER_STEP      10
#define MARKER_WIDTH    2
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

/* The order of the strings from IDS_FOCUS_AUTO on */
typedef enum _FOCUS_MODE
{
    FocusAuto,
    FocusManual,
    FocusPoint
} FOCUS_MODE;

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
static HINSTANCE Instance;
static CRITICAL_SECTION FrameLock;
static BYTE *FramePixels;
static UINT32 FrameWidth;
static UINT32 FrameHeight;
static UINT StatusId = IDS_SEARCHING;
static volatile LONG StopRequested;
static volatile LONG RequestedFormat = -1;
static HANDLE CaptureThreadHandle;
static CAMERA_FORMAT Formats[256];
static LONG FormatCount;
static LONG CurrentFormat = -1;
static volatile LONG RequestedCamera = -1;
static WCHAR CameraNames[MAX_CAMERAS][128];
static LONG CameraCount;
static LONG CurrentCamera;
static HWND FlashButton;
static HWND PhotoButton;
static HWND PowerSlider;
static HWND PowerText;
static HWND ScreenLight;
static HWND FocusButton;
static HWND FocusSlider;
static HFONT ButtonFont;
static volatile LONG FlashMode = FlashAuto;
static volatile LONG HasPower;
static volatile LONG FlashPower = MAX_POWER;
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

    Data.Power.Value.ull = FlashPower;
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
    InterlockedExchange(&HasPower, (TorchModes & KSCAMERA_EXTENDEDPROP_VIDEOTORCH_ON_ADJUSTABLEPOWER) != 0);
}

static void
CloseTorch(void)
{
    InterlockedExchange(&HasPower, FALSE);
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
SavePhoto(IWICImagingFactory *Factory, const CAMERA_FORMAT *Format, BYTE *Pixels)
{
    WCHAR Path[MAX_PATH], Name[ARRAYSIZE(PhotoName)];
    PWSTR Pictures = NULL;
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

    Saved = WritePhoto(Factory, Path, Format->Width, Format->Height, Pixels);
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
    if (FramePixels && FrameWidth == Format->Width && FrameHeight == Format->Height)
        memcpy(FramePixels, Work, Format->Width * Format->Height * 4);
    LeaveCriticalSection(&FrameLock);
    InvalidateRect(MainWindow, NULL, FALSE);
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
            PostMessageW(MainWindow, WM_APP_PHOTO, SavePhoto(Factory, Format, Work), 0);
            break;

        default:
            break;
    }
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

static void
LoadCameras(IMFActivate **Devices, UINT32 Count)
{
    LONG Index;

    EnterCriticalSection(&FrameLock);
    CameraCount = min(Count, MAX_CAMERAS);
    for (Index = 0; Index < CameraCount; Index++)
    {
        if (FAILED(IMFActivate_GetString(Devices[Index], &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, CameraNames[Index], ARRAYSIZE(CameraNames[Index]), NULL)))
            LoadStringW(Instance, IDS_TITLE, CameraNames[Index], ARRAYSIZE(CameraNames[Index]));
    }
    if (CurrentCamera >= CameraCount)
        CurrentCamera = 0;
    LeaveCriticalSection(&FrameLock);
}

static DWORD WINAPI
CaptureThread(PVOID Parameter)
{
    IWICImagingFactory *Factory = NULL;
    IMFAttributes *Attributes = NULL;
    BYTE *Work = NULL;

    UNREFERENCED_PARAMETER(Parameter);

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&Factory);

    if (FAILED(MFCreateAttributes(&Attributes, 1)) ||
        FAILED(IMFAttributes_SetGUID(Attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)))
    {
        SetStatus(IDS_NO_CAMERA);
        goto done;
    }

    while (!StopRequested)
    {
        IMFActivate **Devices = NULL;
        IMFMediaSource *Source = NULL;
        UINT32 Count = 0, Index;
        LONG Wanted = InterlockedExchange(&RequestedCamera, -1);

        if (Wanted >= 0)
            CurrentCamera = Wanted;
        if (SUCCEEDED(MFEnumDeviceSources(Attributes, &Devices, &Count)))
            LoadCameras(Devices, Count);
        else
            Count = 0;
        if (Count != 0 &&
            SUCCEEDED(IMFActivate_ActivateObject(Devices[CurrentCamera], &IID_IMFMediaSource, (void **)&Source)))
        {
            RunCamera(Source, Factory, &Work);
            IMFMediaSource_Shutdown(Source);
            IMFMediaSource_Release(Source);
        }
        else
        {
            SetStatus(IDS_NO_CAMERA);
        }

        for (Index = 0; Index < Count; Index++)
            IMFActivate_Release(Devices[Index]);
        CoTaskMemFree(Devices);

        if (!StopRequested && RequestedCamera < 0)
            Sleep(CAMERA_RETRY_MS);
    }

done:
    if (Attributes)
        IMFAttributes_Release(Attributes);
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

static void
BuildMenu(HWND Window)
{
    HMENU Bar = CreateMenu(), Old = GetMenu(Window);
    HMENU Cameras;
    HMENU Popup = CreatePopupMenu();
    WCHAR Title[64];
    LONG Index;

    for (Index = 0; Index < FormatCount && Index <= ID_FORMAT_LAST - ID_FORMAT_FIRST; Index++)
    {
        const CAMERA_FORMAT *Format = &Formats[Index];
        WCHAR Text[96];

        _snwprintf(Text, ARRAYSIZE(Text), L"%ls %ux%u, %u fps", SubtypeName(&Format->Subtype), Format->Width, Format->Height,
                   Format->RateDenominator ? Format->RateNumerator / Format->RateDenominator : 0);
        Text[ARRAYSIZE(Text) - 1] = 0;
        AppendMenuW(Popup, MF_STRING, ID_FORMAT_FIRST + Index, Text);
    }

    LoadStringW(Instance, IDS_FORMAT, Title, ARRAYSIZE(Title));
    AppendMenuW(Bar, MF_POPUP, (UINT_PTR)Popup, Title);

    EnterCriticalSection(&FrameLock);
    if (CameraCount > 1)
    {
        Cameras = CreatePopupMenu();
        for (Index = 0; Index < CameraCount; Index++)
            AppendMenuW(Cameras, MF_STRING | (Index == CurrentCamera ? MF_CHECKED : 0), ID_CAMERA_FIRST + Index, CameraNames[Index]);
        LoadStringW(Instance, IDS_CAMERA, Title, ARRAYSIZE(Title));
        AppendMenuW(Bar, MF_POPUP, (UINT_PTR)Cameras, Title);
    }
    LeaveCriticalSection(&FrameLock);

    SetMenu(Window, Bar);
    if (Old)
        DestroyMenu(Old);
}

static int
Scale(int Value)
{
    HDC Dc = GetDC(NULL);
    int Result = MulDiv(Value, GetDeviceCaps(Dc, LOGPIXELSY), 96);

    ReleaseDC(NULL, Dc);
    return Result;
}

static void
ShowFlashMode(void)
{
    WCHAR Text[64] = L"";

    LoadStringW(Instance, IDS_FLASH_FIRST + FlashMode, Text, ARRAYSIZE(Text));
    SetWindowTextW(FlashButton, Text);
    EnableWindow(PowerSlider, FlashMode != FlashOff);
}

static void
ShowScreenLight(HWND Window, BOOL On)
{
    MONITORINFO Monitor = { sizeof(Monitor) };

    if (!On)
    {
        ShowWindow(ScreenLight, SW_HIDE);
        return;
    }
    GetMonitorInfoW(MonitorFromWindow(Window, MONITOR_DEFAULTTONEAREST), &Monitor);
    SetWindowPos(ScreenLight, HWND_TOPMOST, Monitor.rcMonitor.left, Monitor.rcMonitor.top, Monitor.rcMonitor.right - Monitor.rcMonitor.left,
                 Monitor.rcMonitor.bottom - Monitor.rcMonitor.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateWindow(ScreenLight);
}

static void
ShowPower(void)
{
    WCHAR Format[64] = L"", Text[80];

    LoadStringW(Instance, IDS_POWER, Format, ARRAYSIZE(Format));
    _snwprintf(Text, ARRAYSIZE(Text), Format, FlashPower);
    Text[ARRAYSIZE(Text) - 1] = 0;
    SetWindowTextW(PowerText, Text);
}

static void
ShowFocus(void)
{
    LONG Value, Minimum, Maximum;
    WCHAR Text[64] = L"";
    FOCUS_MODE Mode;

    EnterCriticalSection(&FrameLock);
    Value = FocusValue;
    Minimum = FocusMinimum;
    Maximum = FocusMaximum;
    Mode = FocusMode;
    LeaveCriticalSection(&FrameLock);
    LoadStringW(Instance, IDS_FOCUS_AUTO + Mode, Text, ARRAYSIZE(Text));
    SetWindowTextW(FocusButton, Text);
    SendMessageW(FocusSlider, TBM_SETRANGEMIN, FALSE, Minimum);
    SendMessageW(FocusSlider, TBM_SETRANGEMAX, FALSE, Maximum);
    SendMessageW(FocusSlider, TBM_SETPAGESIZE, 0, max((Maximum - Minimum) / 20, 1));
    SendMessageW(FocusSlider, TBM_SETPOS, TRUE, Value);
}

/* Manual focus starts from where the lens is */
static void
ChooseFocus(FOCUS_MODE Mode, const LONG *Value)
{
    EnterCriticalSection(&FrameLock);
    FocusMode = Mode;
    if (Value)
        FocusValue = *Value;
    NewFocus = TRUE;
    LeaveCriticalSection(&FrameLock);
}

/* Each slider has a row of its own above the buttons */
static int
BarHeight(void)
{
    return Scale(BAR_HEIGHT) * (1 + (HasPower != 0) + (HasFocus != 0));
}

static void
ChoosePoint(HWND Window, POINT Point)
{
    RECT Client, Picture, Region;
    BOOL Chosen = FALSE;

    GetClientRect(Window, &Client);
    EnterCriticalSection(&FrameLock);
    if (HasPoints && FramePixels && StatusId == 0)
    {
        FitPicture(Client.right, max(0, Client.bottom - BarHeight()), FrameWidth, FrameHeight, &Picture);
        Chosen = PointToRegion(&Picture, Point, &Region);
    }
    if (Chosen)
    {
        FocusMode = FocusPoint;
        FocusRegion = Region;
        PointState = PointSearches;
        NewFocus = TRUE;
    }
    LeaveCriticalSection(&FrameLock);
    if (Chosen)
        ShowFocus();
}

/* The caller holds the frame lock. White while the camera searches, then green or red. The picture that follows leaves it out, so it does not flicker. */
static void
PaintPoint(HDC Dc, const RECT *Picture)
{
    static const COLORREF Colors[] = { RGB(255, 255, 255), RGB(0, 200, 80), RGB(230, 40, 40) };
    HBRUSH Brush;
    RECT Place, Side;
    int Line, Index;

    if (!HasFocus || FocusMode != FocusPoint || (PointState != PointSearches && GetTickCount() - PointTime > MARKER_MS))
        return;
    RegionToWindow(Picture, &FocusRegion, &Place);
    Line = max(Scale(MARKER_WIDTH), (Place.right - Place.left) / MARKER_SHARE);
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

static void
CreateButtons(HWND Window)
{
    NONCLIENTMETRICSW Metrics = { sizeof(Metrics) };
    WCHAR Text[64] = L"";

    LoadStringW(Instance, IDS_PHOTO, Text, ARRAYSIZE(Text));
    FlashButton = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, Window, (HMENU)ID_FLASH, Instance, NULL);
    PhotoButton = CreateWindowExW(0, L"BUTTON", Text, WS_CHILD | WS_VISIBLE | WS_DISABLED, 0, 0, 0, 0, Window, (HMENU)ID_PHOTO, Instance, NULL);
    PowerText = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | SS_CENTERIMAGE, 0, 0, 0, 0, Window, (HMENU)ID_POWER_TEXT, Instance, NULL);
    PowerSlider = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | TBS_HORZ | TBS_NOTICKS | TBS_BOTH | TBS_FIXEDLENGTH, 0, 0, 0, 0, Window, (HMENU)ID_POWER, Instance, NULL);
    SendMessageW(PowerSlider, TBM_SETRANGE, FALSE, MAKELPARAM(0, MAX_POWER));
    SendMessageW(PowerSlider, TBM_SETPAGESIZE, 0, POWER_STEP);
    SendMessageW(PowerSlider, TBM_SETPOS, TRUE, FlashPower);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0))
        ButtonFont = CreateFontIndirectW(&Metrics.lfMessageFont);
    SendMessageW(FlashButton, WM_SETFONT, (WPARAM)ButtonFont, FALSE);
    SendMessageW(PhotoButton, WM_SETFONT, (WPARAM)ButtonFont, FALSE);
    SendMessageW(PowerText, WM_SETFONT, (WPARAM)ButtonFont, FALSE);
    FocusButton = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD, 0, 0, 0, 0, Window, (HMENU)ID_FOCUS_MODE, Instance, NULL);
    FocusSlider = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | TBS_HORZ | TBS_NOTICKS | TBS_BOTH | TBS_FIXEDLENGTH, 0, 0, 0, 0, Window, (HMENU)ID_FOCUS, Instance, NULL);
    SendMessageW(FocusButton, WM_SETFONT, (WPARAM)ButtonFont, FALSE);
    ScreenLight = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, LIGHT_CLASS, L"", WS_POPUP, 0, 0, 0, 0, Window, NULL, Instance, NULL);
    ShowFlashMode();
    ShowPower();
    ShowFocus();
}

static void
LayoutRow(HWND Label, HWND Slider, int Top, int Width, BOOL Visible)
{
    int Margin = Scale(BAR_MARGIN), Height = Scale(BAR_HEIGHT), LabelWidth = Scale(POWER_WIDTH);

    if (Visible)
    {
        MoveWindow(Label, Margin, Top + Margin, LabelWidth, Height - 2 * Margin, TRUE);
        SendMessageW(Slider, TBM_SETTHUMBLENGTH, Height - 4 * Margin, 0);
        MoveWindow(Slider, LabelWidth + 2 * Margin, Top + Margin, max(0, Width - LabelWidth - 3 * Margin), Height - 2 * Margin, TRUE);
    }
    ShowWindow(Label, Visible ? SW_SHOWNA : SW_HIDE);
    ShowWindow(Slider, Visible ? SW_SHOWNA : SW_HIDE);
}

static void
LayoutButtons(HWND Window)
{
    int Margin = Scale(BAR_MARGIN), Height = Scale(BAR_HEIGHT), Width;
    RECT Client;

    GetClientRect(Window, &Client);
    Width = Client.right;
    LayoutRow(PowerText, PowerSlider, Client.bottom - 2 * Height, Width, HasPower);
    LayoutRow(FocusButton, FocusSlider, Client.bottom - BarHeight(), Width, HasFocus);
    Width /= 2;
    MoveWindow(FlashButton, Margin, Client.bottom - Height + Margin, Width - 2 * Margin, Height - 2 * Margin, TRUE);
    MoveWindow(PhotoButton, Width + Margin, Client.bottom - Height + Margin, Width - 2 * Margin, Height - 2 * Margin, TRUE);
}

static void
ShowPhotoResult(HWND Window, BOOL Saved)
{
    WCHAR Title[64] = L"", Name[128] = L"", Text[200];

    LoadStringW(Instance, IDS_TITLE, Title, ARRAYSIZE(Title));
    if (Saved)
    {
        EnterCriticalSection(&FrameLock);
        wcscpy(Name, PhotoName);
        LeaveCriticalSection(&FrameLock);
    }
    else
    {
        LoadStringW(Instance, IDS_NOT_SAVED, Name, ARRAYSIZE(Name));
    }
    _snwprintf(Text, ARRAYSIZE(Text), L"%ls - %ls", Title, Name);
    Text[ARRAYSIZE(Text) - 1] = 0;
    SetWindowTextW(Window, Text);
}

static void
PaintWindow(HWND Window)
{
    PAINTSTRUCT Paint;
    RECT Client;
    HDC Dc = BeginPaint(Window, &Paint);
    RECT Bar;

    GetClientRect(Window, &Client);
    Bar = Client;
    Client.bottom = max(0, Client.bottom - BarHeight());
    Bar.top = Client.bottom;
    FillRect(Dc, &Bar, GetStockObject(BLACK_BRUSH));

    EnterCriticalSection(&FrameLock);
    if (FramePixels && StatusId == 0)
    {
        BITMAPINFO Info = { 0 };
        LONG AreaWidth = Client.right, AreaHeight = Client.bottom;
        RECT Band, Picture;

        FitPicture(AreaWidth, AreaHeight, FrameWidth, FrameHeight, &Picture);
        Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
        Info.bmiHeader.biWidth = FrameWidth;
        Info.bmiHeader.biHeight = -(LONG)FrameHeight;
        Info.bmiHeader.biPlanes = 1;
        Info.bmiHeader.biBitCount = 32;
        Info.bmiHeader.biCompression = BI_RGB;

        PaintPoint(Dc, &Picture);
        SetStretchBltMode(Dc, COLORONCOLOR);
        StretchDIBits(Dc, Picture.left, Picture.top, Picture.right - Picture.left, Picture.bottom - Picture.top, 0, 0, FrameWidth, FrameHeight,
                      FramePixels, &Info, DIB_RGB_COLORS, SRCCOPY);

        SetRect(&Band, 0, 0, AreaWidth, Picture.top);
        FillRect(Dc, &Band, GetStockObject(BLACK_BRUSH));
        SetRect(&Band, 0, Picture.bottom, AreaWidth, AreaHeight);
        FillRect(Dc, &Band, GetStockObject(BLACK_BRUSH));
        SetRect(&Band, 0, Picture.top, Picture.left, Picture.bottom);
        FillRect(Dc, &Band, GetStockObject(BLACK_BRUSH));
        SetRect(&Band, Picture.right, Picture.top, AreaWidth, Picture.bottom);
        FillRect(Dc, &Band, GetStockObject(BLACK_BRUSH));
    }
    else
    {
        WCHAR Text[160] = L"";

        FillRect(Dc, &Client, GetStockObject(BLACK_BRUSH));
        LoadStringW(Instance, StatusId ? StatusId : IDS_SEARCHING, Text, ARRAYSIZE(Text));
        SetBkMode(Dc, TRANSPARENT);
        SetTextColor(Dc, RGB(255, 255, 255));
        DrawTextW(Dc, Text, -1, &Client, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    LeaveCriticalSection(&FrameLock);

    EndPaint(Window, &Paint);
}

static LRESULT CALLBACK
WindowProc(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam)
{
    switch (Message)
    {
        case WM_CREATE:
            CreateButtons(Window);
            return 0;

        case WM_APP_FORMATS:
            BuildMenu(Window);
            StatusId = 0;
            ShowFocus();
            LayoutButtons(Window);
            EnableWindow(PhotoButton, TRUE);
            InvalidateRect(Window, NULL, FALSE);
            return 0;

        case WM_APP_PHOTO:
            ShowPhotoResult(Window, (BOOL)WParam);
            EnableWindow(PhotoButton, StatusId == 0);
            return 0;

        case WM_APP_FOCUS:
            ShowFocus();
            return 0;

        case WM_APP_LIGHT:
            ShowScreenLight(Window, (BOOL)WParam);
            return 0;

        case WM_APP_STATUS:
            /* No photo of a camera that comes back later */
            InterlockedExchange(&PhotoRequested, FALSE);
            EnableWindow(PhotoButton, FALSE);
            LayoutButtons(Window);
            InvalidateRect(Window, NULL, TRUE);
            return 0;

        case WM_COMMAND:
            if (LOWORD(WParam) >= ID_FORMAT_FIRST && LOWORD(WParam) <= ID_FORMAT_LAST)
            {
                InterlockedExchange(&RequestedFormat, LOWORD(WParam) - ID_FORMAT_FIRST);
                return 0;
            }
            if (LOWORD(WParam) >= ID_CAMERA_FIRST && LOWORD(WParam) < ID_CAMERA_FIRST + MAX_CAMERAS)
            {
                InterlockedExchange(&RequestedCamera, LOWORD(WParam) - ID_CAMERA_FIRST);
                return 0;
            }
            if (LOWORD(WParam) == ID_FLASH)
            {
                InterlockedExchange(&FlashMode, (FlashMode + 1) % FlashModeCount);
                ShowFlashMode();
                return 0;
            }
            if (LOWORD(WParam) == ID_FOCUS_MODE)
            {
                ChooseFocus(FocusMode == FocusAuto ? FocusManual : FocusAuto, NULL);
                ShowFocus();
                return 0;
            }
            if (LOWORD(WParam) == ID_PHOTO)
            {
                EnableWindow(PhotoButton, FALSE);
                InterlockedExchange(&PhotoRequested, TRUE);
                return 0;
            }
            break;

        case WM_LBUTTONDOWN:
        {
            POINT Point = { (short)LOWORD(LParam), (short)HIWORD(LParam) };

            ChoosePoint(Window, Point);
            return 0;
        }

        case WM_HSCROLL:
            if ((HWND)LParam == FocusSlider)
            {
                LONG Value = (LONG)SendMessageW(FocusSlider, TBM_GETPOS, 0, 0);

                ChooseFocus(FocusManual, &Value);
                ShowFocus();
                return 0;
            }
            if ((HWND)LParam != PowerSlider)
                break;
            InterlockedExchange(&FlashPower, (LONG)SendMessageW(PowerSlider, TBM_GETPOS, 0, 0));
            ShowPower();
            return 0;

        case WM_CTLCOLORSTATIC:
            SetTextColor((HDC)WParam, RGB(255, 255, 255));
            SetBkColor((HDC)WParam, RGB(0, 0, 0));
            return (LRESULT)GetStockObject(BLACK_BRUSH);

        case WM_ERASEBKGND:
            return 1;

        case WM_SIZE:
            LayoutButtons(Window);
            InvalidateRect(Window, NULL, FALSE);
            return 0;

        case WM_PAINT:
            PaintWindow(Window);
            return 0;

        case WM_DESTROY:
            InterlockedExchange(&StopRequested, 1);
            DeleteObject(ButtonFont);
            PostQuitMessage(0);
            return 0;
    }

    return DefWindowProcW(Window, Message, WParam, LParam);
}

int WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR CommandLine, int ShowCommand)
{
    INITCOMMONCONTROLSEX Controls = { sizeof(Controls), ICC_BAR_CLASSES };
    WNDCLASSEXW Class = { sizeof(Class) };
    WCHAR Title[64];
    MSG Message;

    UNREFERENCED_PARAMETER(hPrevInstance);

    if (!_wcsnicmp(CommandLine, L"/format:", 8))
        RequestedFormat = _wtol(CommandLine + 8);
    if (!_wcsnicmp(CommandLine, L"/camera:", 8))
        RequestedCamera = _wtol(CommandLine + 8);

    Instance = hInstance;
    InitializeCriticalSection(&FrameLock);

    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) || FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL)))
        return 1;

    InitCommonControlsEx(&Controls);
    Class.lpfnWndProc = WindowProc;
    Class.hInstance = hInstance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.lpszClassName = L"LiberNTCamera";
    RegisterClassExW(&Class);
    Class.lpfnWndProc = DefWindowProcW;
    Class.lpszClassName = LIGHT_CLASS;
    Class.hbrBackground = GetStockObject(WHITE_BRUSH);
    RegisterClassExW(&Class);

    LoadStringW(hInstance, IDS_TITLE, Title, ARRAYSIZE(Title));
    MainWindow = CreateWindowExW(0, L"LiberNTCamera", Title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 800, 640, NULL, NULL, hInstance, NULL);
    if (!MainWindow)
        return 1;

    ShowWindow(MainWindow, ShowCommand);
    UpdateWindow(MainWindow);

    CaptureThreadHandle = CreateThread(NULL, 0, CaptureThread, NULL, 0, NULL);

    while (GetMessageW(&Message, NULL, 0, 0) > 0)
    {
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }

    if (CaptureThreadHandle)
    {
        WaitForSingleObject(CaptureThreadHandle, 5000);
        CloseHandle(CaptureThreadHandle);
    }

    MFShutdown();
    CoUninitialize();
    return 0;
}
