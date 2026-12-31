/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Two unrelated fingerprint sensors behind the same service code
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <stdlib.h>
#include <string.h>
#include <hostcheck.h>
#include "../../../base/services/wbiosrvc/core.c"
#include "../../../base/services/wbiosrvc/store.c"
#include "../../../base/services/wbiosrvc/pipeline.c"
#include <winioctl.h>
#include <winbio_ioctl.h>
#include "../../../drivers/biometrics/qcomfp/fingerprint.h"

#define THUMB       WINBIO_ANSI_381_POS_RH_THUMB
#define INDEX       WINBIO_ANSI_381_POS_RH_INDEX_FINGER
#define LITTLE      WINBIO_ANSI_381_POS_RH_LITTLE_FINGER
#define IMAGE_SIZE  600
#define IMAGE_TOUCHES 3
#define CHIP_TOUCHES 4

HRESULT WINAPI WbioQuerySensorInterface(PWINBIO_SENSOR_INTERFACE *Interface);
HRESULT WINAPI WbioQueryStorageInterface(PWINBIO_STORAGE_INTERFACE *Interface);
HRESULT WINAPI WbioQueryEngineInterface(PWINBIO_ENGINE_INTERFACE *Interface);

static ULONG Blocks;

HANDLE WINAPI GetProcessHeap(void)
{
    return (HANDLE)1;
}

LPVOID WINAPI HeapAlloc(HANDLE Heap, DWORD Flags, SIZE_T Size)
{
    (void)Heap;
    ++Blocks;
    return Flags & HEAP_ZERO_MEMORY ? calloc(1, Size) : malloc(Size);
}

BOOL WINAPI HeapFree(HANDLE Heap, DWORD Flags, LPVOID Block)
{
    (void)Heap, (void)Flags;
    HOST_CHECK(Block && Blocks);
    --Blocks;
    free(Block);
    return TRUE;
}

LPWSTR WINAPI lstrcpyW(LPWSTR Target, LPCWSTR Source)
{
    LPWSTR Place = Target;

    while ((*Place++ = *Source++) != 0)
        ;
    return Target;
}

/* Files */
static UCHAR *Disk;
static ULONG DiskSize;
static DWORD ReadError, WriteError;

DWORD FileRead(PCWSTR Path, PUCHAR *Data, PULONG Size)
{
    (void)Path;
    *Data = NULL;
    *Size = 0;
    if (ReadError || !Disk)
        return ReadError ? ReadError : ERROR_FILE_NOT_FOUND;
    *Data = HeapAlloc(GetProcessHeap(), 0, DiskSize);
    memcpy(*Data, Disk, DiskSize);
    *Size = DiskSize;
    return ERROR_SUCCESS;
}

DWORD FileWrite(PCWSTR Path, const UCHAR *Data, ULONG Size)
{
    (void)Path;
    if (WriteError)
        return WriteError;
    free(Disk);
    Disk = malloc(Size);
    memcpy(Disk, Data, Size);
    DiskSize = Size;
    return ERROR_SUCCESS;
}

DWORD FileDelete(PCWSTR Path)
{
    (void)Path;
    free(Disk);
    Disk = NULL;
    return ERROR_SUCCESS;
}

/* Devices. A finger is a number, and 0 is a touch that cannot be read. */
typedef struct _FAKE
{
    DWORD (*Control)(DWORD Code, const void *Input, DWORD InputSize, void *Output, DWORD OutputSize, PDWORD Bytes);
    DWORD (*Touch)(UCHAR Finger, PWINBIO_CAPTURE_DATA Data, DWORD Size);
    LPOVERLAPPED Waiting;
    PWINBIO_CAPTURE_DATA Data;
    DWORD Size;
} FAKE;

static DWORD LastError;
static ULONG Events;

DWORD WINAPI GetLastError(void)
{
    return LastError;
}

void WINAPI SetLastError(DWORD Error)
{
    LastError = Error;
}

HANDLE WINAPI CreateEventW(LPSECURITY_ATTRIBUTES Attributes, BOOL Manual, BOOL Set, LPCWSTR Name)
{
    (void)Attributes, (void)Manual, (void)Set, (void)Name;
    return (HANDLE)(ULONG_PTR)(0x1000 + ++Events);
}

BOOL WINAPI CloseHandle(HANDLE Handle)
{
    HOST_CHECK((ULONG_PTR)Handle > 0x1000);
    --Events;
    return TRUE;
}

BOOL WINAPI DeviceIoControl(HANDLE Handle, DWORD Code, LPVOID Input, DWORD InputSize, LPVOID Output, DWORD OutputSize, LPDWORD Returned,
                            LPOVERLAPPED Overlapped)
{
    FAKE *Fake = Handle;
    DWORD Bytes = 0, Error;

    HOST_CHECK(!Returned && Overlapped && Overlapped->hEvent);
    HOST_CHECK(!Fake->Waiting);
    Error = Fake->Control(Code, Input, InputSize, Output, OutputSize, &Bytes);
    if (Error == ERROR_IO_PENDING)
    {
        Fake->Waiting = Overlapped;
        Fake->Data = Output;
        Fake->Size = OutputSize;
    }
    else if (Error)
    {
        SetLastError(Error);
        return FALSE;
    }
    Overlapped->Internal = Error;
    Overlapped->InternalHigh = Bytes;
    SetLastError(ERROR_IO_PENDING);
    return FALSE;
}

BOOL WINAPI GetOverlappedResult(HANDLE Handle, LPOVERLAPPED Overlapped, LPDWORD Bytes, BOOL Wait)
{
    (void)Handle, (void)Wait;
    HOST_CHECK(Overlapped->Internal != ERROR_IO_PENDING);
    *Bytes = (DWORD)Overlapped->InternalHigh;
    SetLastError((DWORD)Overlapped->Internal);
    return !Overlapped->Internal;
}

static void Complete(FAKE *Fake, DWORD Error, DWORD Bytes)
{
    Fake->Waiting->Internal = Error;
    Fake->Waiting->InternalHigh = Bytes;
    Fake->Waiting = NULL;
}

BOOL WINAPI CancelIoEx(HANDLE Handle, LPOVERLAPPED Overlapped)
{
    FAKE *Fake = Handle;

    if (Fake->Waiting != Overlapped)
        return FALSE;
    Complete(Fake, ERROR_OPERATION_ABORTED, 0);
    return TRUE;
}

static DWORD FillSample(PWINBIO_CAPTURE_DATA Data, DWORD Size, BOOL Vendor, const void *Sample, DWORD SampleSize)
{
    DWORD Total = FIELD_OFFSET(WINBIO_CAPTURE_DATA, CaptureData.Data) + sizeof(WINBIO_BIR) + SampleSize;
    PWINBIO_BIR Sections = (PWINBIO_BIR)Data->CaptureData.Data;
    PWINBIO_BIR_DATA Block = Vendor ? &Sections->VendorDataBlock : &Sections->StandardDataBlock;

    if (Size < Total)
    {
        Data->PayloadSize = Total;
        return sizeof(DWORD);
    }
    memset(Data, 0, Total);
    Data->PayloadSize = Total;
    Data->SensorStatus = WINBIO_SENSOR_ACCEPT;
    Data->CaptureData.Size = sizeof(WINBIO_BIR) + SampleSize;
    Block->Offset = sizeof(WINBIO_BIR);
    Block->Size = SampleSize;
    memcpy(Sections + 1, Sample, SampleSize);
    return Total;
}

static DWORD FillReject(PWINBIO_CAPTURE_DATA Data)
{
    memset(Data, 0, sizeof(*Data));
    Data->PayloadSize = sizeof(*Data);
    Data->SensorStatus = WINBIO_SENSOR_REJECT;
    Data->WinBioHresult = WINBIO_E_BAD_CAPTURE;
    Data->RejectDetail = WINBIO_FP_TOO_FAST;
    return FIELD_OFFSET(WINBIO_CAPTURE_DATA, CaptureData.Data);
}

static DWORD Diagnose(void *Output, DWORD OutputSize, WINBIO_SENSOR_STATUS Status, PDWORD Bytes)
{
    PWINBIO_DIAGNOSTICS Diagnostics = Output;

    *Bytes = sizeof(DWORD);
    Diagnostics->PayloadSize = sizeof(*Diagnostics);
    if (OutputSize < sizeof(*Diagnostics))
        return ERROR_SUCCESS;
    memset(Diagnostics, 0, sizeof(*Diagnostics));
    *Bytes = Diagnostics->PayloadSize = sizeof(*Diagnostics);
    Diagnostics->SensorStatus = Status;
    return ERROR_SUCCESS;
}

/* The sensor of the phone: keeps the fingers and gives out the lowest free number */
static UCHAR Chip[FINGER_LIMIT + 1];
static BOOL ChipEnrolling, ChipEnrollCapture;
static ULONG ChipRemaining;
static UCHAR ChipFinger;

static DWORD ChipControl(DWORD Code, const void *Input, DWORD InputSize, void *Output, DWORD OutputSize, PDWORD Bytes)
{
    PFINGER_TEMPLATES List = Output;
    ULONG Index;

    switch (Code)
    {
        case IOCTL_BIOMETRIC_GET_SENSOR_STATUS:
            return Diagnose(Output, OutputSize, WINBIO_SENSOR_READY, Bytes);

        case IOCTL_BIOMETRIC_CAPTURE_DATA:
            HOST_CHECK(InputSize == sizeof(WINBIO_CAPTURE_PARAMETERS));
            if (OutputSize < sizeof(WINBIO_CAPTURE_DATA))
            {
                *(PDWORD)Output = FIELD_OFFSET(WINBIO_CAPTURE_DATA, CaptureData.Data) + sizeof(WINBIO_BIR) + sizeof(FINGER_SAMPLE);
                *Bytes = sizeof(DWORD);
                return ERROR_SUCCESS;
            }
            ChipEnrollCapture = ((const WINBIO_CAPTURE_PARAMETERS *)Input)->Purpose == WINBIO_PURPOSE_ENROLL;
            return ERROR_IO_PENDING;

        case IOCTL_FINGER_BEGIN_ENROLL:
            ChipEnrolling = TRUE;
            ChipRemaining = CHIP_TOUCHES;
            return ERROR_SUCCESS;

        case IOCTL_FINGER_DISCARD_ENROLL:
            HOST_CHECK(ChipEnrolling);
            ChipEnrolling = FALSE;
            return ERROR_SUCCESS;

        case IOCTL_FINGER_COMMIT_ENROLL:
            HOST_CHECK(ChipEnrolling && !ChipRemaining);
            ChipEnrolling = FALSE;
            for (Index = 1; Index <= FINGER_LIMIT && Chip[Index]; ++Index)
                ;
            HOST_CHECK(Index <= FINGER_LIMIT);
            Chip[Index] = ChipFinger;
            ((PFINGER_TEMPLATE)Output)->Template = Index;
            *Bytes = sizeof(FINGER_TEMPLATE);
            return ERROR_SUCCESS;

        case IOCTL_FINGER_LIST:
            memset(List, 0, sizeof(*List));
            for (Index = 1; Index <= FINGER_LIMIT; ++Index)
            {
                if (Chip[Index])
                    List->Templates[List->Count++] = Index;
            }
            *Bytes = sizeof(*List);
            return ERROR_SUCCESS;

        case IOCTL_FINGER_DELETE:
            HOST_CHECK(!ChipEnrolling);
            Chip[((const FINGER_TEMPLATE *)Input)->Template] = 0;
            return ERROR_SUCCESS;

        default:
            return ERROR_INVALID_FUNCTION;
    }
}

static DWORD ChipTouch(UCHAR Finger, PWINBIO_CAPTURE_DATA Data, DWORD Size)
{
    FINGER_SAMPLE Sample = { sizeof(Sample) };
    ULONG Index;

    if (!Finger)
        return FillReject(Data);
    if (ChipEnrolling)
    {
        HOST_CHECK(ChipEnrollCapture && ChipRemaining);
        ChipFinger = Finger;
        Sample.Enrolling = TRUE;
        Sample.Remaining = --ChipRemaining;
    }
    for (Index = 1; !ChipEnrolling && Index <= FINGER_LIMIT; ++Index)
    {
        if (Chip[Index] == Finger)
            Sample.Template = Index;
    }
    return FillSample(Data, Size, TRUE, &Sample, sizeof(Sample));
}

static ULONG ChipCount(void)
{
    ULONG Index, Count = 0;

    for (Index = 1; Index <= FINGER_LIMIT; ++Index)
        Count += Chip[Index] != 0;
    return Count;
}

/* A sensor that only takes pictures, has to be calibrated and tells the size of a picture after the first touch */
static BOOL Calibrated;
static ULONG Pictures;

static DWORD CameraControl(DWORD Code, const void *Input, DWORD InputSize, void *Output, DWORD OutputSize, PDWORD Bytes)
{
    PWINBIO_CALIBRATION_INFO Calibration = Output;

    (void)Input;
    switch (Code)
    {
        case IOCTL_BIOMETRIC_GET_SENSOR_STATUS:
            return Diagnose(Output, OutputSize, Calibrated ? WINBIO_SENSOR_READY : WINBIO_SENSOR_NOT_CALIBRATED, Bytes);

        case IOCTL_BIOMETRIC_CALIBRATE:
            *Bytes = sizeof(DWORD);
            Calibration->PayloadSize = sizeof(*Calibration);
            if (OutputSize < sizeof(*Calibration))
                return ERROR_SUCCESS;
            memset(Calibration, 0, sizeof(*Calibration));
            *Bytes = Calibration->PayloadSize = sizeof(*Calibration);
            Calibrated = TRUE;
            return ERROR_SUCCESS;

        case IOCTL_BIOMETRIC_CAPTURE_DATA:
            HOST_CHECK(InputSize == sizeof(WINBIO_CAPTURE_PARAMETERS) && Calibrated);
            if (OutputSize < sizeof(WINBIO_CAPTURE_DATA))
            {
                *(PDWORD)Output = sizeof(WINBIO_CAPTURE_DATA);
                *Bytes = sizeof(DWORD);
                return ERROR_SUCCESS;
            }
            return ERROR_IO_PENDING;

        default:
            return ERROR_INVALID_FUNCTION;
    }
}

static DWORD CameraTouch(UCHAR Finger, PWINBIO_CAPTURE_DATA Data, DWORD Size)
{
    UCHAR Image[IMAGE_SIZE];

    if (!Finger)
        return FillReject(Data);
    memset(Image, Finger, sizeof(Image));
    Image[IMAGE_SIZE - 1] = (UCHAR)++Pictures;
    return FillSample(Data, Size, FALSE, Image, sizeof(Image));
}

static FAKE ChipSensor = { ChipControl, ChipTouch }, Camera = { CameraControl, CameraTouch };

/* The engine of the camera, version 1: compares pictures itself and keeps them in the database */
struct _WINIBIO_ENGINE_CONTEXT
{
    BOOLEAN HasImage, Enrolling;
    ULONG Count;
    UCHAR Image[IMAGE_SIZE];
    UCHAR Template[IMAGE_SIZE * IMAGE_TOUCHES];
};

static BOOL NoPayload;

static HRESULT WINAPI CameraAttach(PWINBIO_PIPELINE Pipeline)
{
    HOST_CHECK(!Pipeline->EngineContext && Pipeline->SensorContext);
    Pipeline->EngineContext = calloc(1, sizeof(*Pipeline->EngineContext));
    return S_OK;
}

static HRESULT WINAPI CameraDetach(PWINBIO_PIPELINE Pipeline)
{
    free(Pipeline->EngineContext);
    Pipeline->EngineContext = NULL;
    return S_OK;
}

static HRESULT WINAPI CameraClear(PWINBIO_PIPELINE Pipeline)
{
    memset(Pipeline->EngineContext, 0, sizeof(*Pipeline->EngineContext));
    return S_OK;
}

static HRESULT WINAPI CameraIndexSize(PWINBIO_PIPELINE Pipeline, PSIZE_T Count)
{
    (void)Pipeline;
    *Count = 2;
    return S_OK;
}

static HRESULT WINAPI CameraAccept(PWINBIO_PIPELINE Pipeline, PWINBIO_BIR Sample, SIZE_T Size, WINBIO_BIR_PURPOSE Purpose,
                                   PWINBIO_REJECT_DETAIL Reject)
{
    (void)Purpose, (void)Reject;
    HOST_CHECK(Size == sizeof(*Sample) + IMAGE_SIZE && Sample->StandardDataBlock.Size == IMAGE_SIZE && !Sample->VendorDataBlock.Size);
    memcpy(Pipeline->EngineContext->Image, (PUCHAR)Sample + Sample->StandardDataBlock.Offset, IMAGE_SIZE);
    Pipeline->EngineContext->HasImage = TRUE;
    return S_OK;
}

static HRESULT FindImage(PWINBIO_PIPELINE Pipeline, const UCHAR *Image, PWINBIO_IDENTITY Identity, UCHAR *SubFactor, PUCHAR *Payload,
                         PSIZE_T PayloadSize)
{
    PWINBIO_STORAGE_INTERFACE Storage = Pipeline->StorageInterface;
    ULONG Vector[2] = { Image[0] % 2, Image[0] % 3 };
    WINBIO_STORAGE_RECORD Record;
    HRESULT Status;

    Status = Storage->QueryByContent(Pipeline, WINBIO_SUBTYPE_ANY, Vector, 2);
    for (; SUCCEEDED(Status); Status = Storage->NextRecord(Pipeline))
    {
        HOST_CHECK(Storage->GetCurrentRecord(Pipeline, &Record) == S_OK && Record.TemplateBlobSize == IMAGE_SIZE * IMAGE_TOUCHES);
        if (memcmp(Record.TemplateBlob, Image, IMAGE_SIZE - 1))
            continue;
        *Identity = *Record.Identity;
        *SubFactor = Record.SubFactor;
        *Payload = NoPayload ? NULL : Record.PayloadBlob;
        *PayloadSize = NoPayload ? 0 : Record.PayloadBlobSize;
        return S_OK;
    }
    HOST_CHECK(Status == WINBIO_E_DATABASE_NO_RESULTS || Status == WINBIO_E_DATABASE_NO_MORE_RECORDS);
    return WINBIO_E_UNKNOWN_ID;
}

static HRESULT WINAPI CameraIdentify(PWINBIO_PIPELINE Pipeline, PWINBIO_IDENTITY Identity, PWINBIO_BIOMETRIC_SUBTYPE SubFactor,
                                     PUCHAR *Payload, PSIZE_T PayloadSize, PUCHAR *Hash, PSIZE_T HashSize, PWINBIO_REJECT_DETAIL Reject)
{
    (void)Hash, (void)HashSize, (void)Reject;
    HOST_CHECK(Pipeline->EngineContext->HasImage);
    return FindImage(Pipeline, Pipeline->EngineContext->Image, Identity, SubFactor, Payload, PayloadSize);
}

static HRESULT WINAPI CameraVerify(PWINBIO_PIPELINE Pipeline, PWINBIO_IDENTITY Identity, WINBIO_BIOMETRIC_SUBTYPE SubFactor, PBOOLEAN Match,
                                   PUCHAR *Payload, PSIZE_T PayloadSize, PUCHAR *Hash, PSIZE_T HashSize, PWINBIO_REJECT_DETAIL Reject)
{
    WINBIO_IDENTITY Found;
    UCHAR Finger;
    HRESULT Status = CameraIdentify(Pipeline, &Found, &Finger, Payload, PayloadSize, Hash, HashSize, Reject);

    *Match = SUCCEEDED(Status) && Found.Value.AccountSid.Size == Identity->Value.AccountSid.Size &&
             !memcmp(Found.Value.AccountSid.Data, Identity->Value.AccountSid.Data, Found.Value.AccountSid.Size) &&
             (SubFactor == WINBIO_SUBTYPE_ANY || SubFactor == Finger);
    return *Match ? S_OK : WINBIO_E_NO_MATCH;
}

static HRESULT WINAPI CameraCreate(PWINBIO_PIPELINE Pipeline)
{
    HOST_CHECK(!Pipeline->EngineContext->Enrolling);
    Pipeline->EngineContext->Enrolling = TRUE;
    return S_OK;
}

static HRESULT WINAPI CameraUpdate(PWINBIO_PIPELINE Pipeline, PWINBIO_REJECT_DETAIL Reject)
{
    PWINIBIO_ENGINE_CONTEXT Context = Pipeline->EngineContext;

    HOST_CHECK(Context->Enrolling && Context->HasImage && Context->Count < IMAGE_TOUCHES);
    if (Context->Count && Context->Template[0] != Context->Image[0])
    {
        *Reject = WINBIO_FP_MERGE_FAILURE;
        return WINBIO_E_BAD_CAPTURE;
    }
    memcpy(Context->Template + Context->Count++ * IMAGE_SIZE, Context->Image, IMAGE_SIZE);
    return Context->Count < IMAGE_TOUCHES ? WINBIO_I_MORE_DATA : S_OK;
}

static HRESULT WINAPI CameraDuplicate(PWINBIO_PIPELINE Pipeline, PWINBIO_IDENTITY Identity, PWINBIO_BIOMETRIC_SUBTYPE SubFactor,
                                      PBOOLEAN Duplicate)
{
    SIZE_T Size;
    PUCHAR Payload;

    *Duplicate = SUCCEEDED(FindImage(Pipeline, Pipeline->EngineContext->Template, Identity, SubFactor, &Payload, &Size));
    return S_OK;
}

static HRESULT WINAPI CameraCommit(PWINBIO_PIPELINE Pipeline, PWINBIO_IDENTITY Identity, WINBIO_BIOMETRIC_SUBTYPE SubFactor, PUCHAR Payload,
                                   SIZE_T PayloadSize)
{
    PWINIBIO_ENGINE_CONTEXT Context = Pipeline->EngineContext;
    ULONG Vector[2] = { Context->Template[0] % 2, Context->Template[0] % 3 };
    WINBIO_STORAGE_RECORD Record = { Identity, SubFactor, Vector, 2, Context->Template, sizeof(Context->Template), Payload, PayloadSize };

    HOST_CHECK(Context->Enrolling && Context->Count == IMAGE_TOUCHES);
    return Pipeline->StorageInterface->AddRecord(Pipeline, &Record);
}

static HRESULT WINAPI CameraDiscard(PWINBIO_PIPELINE Pipeline)
{
    HOST_CHECK(Pipeline->EngineContext->Enrolling);
    return CameraClear(Pipeline);
}

/* Nothing may look at the functions of a newer version */
#define TRAP ((void *)(ULONG_PTR)1)

static WINBIO_ENGINE_INTERFACE CameraEngine =
{
    WINBIO_ENGINE_INTERFACE_VERSION_1, WINBIO_ADAPTER_TYPE_ENGINE, sizeof(CameraEngine),
    .Attach = CameraAttach, .Detach = CameraDetach, .ClearContext = CameraClear, .QueryIndexVectorSize = CameraIndexSize,
    .AcceptSampleData = CameraAccept, .VerifyFeatureSet = CameraVerify, .IdentifyFeatureSet = CameraIdentify,
    .CreateEnrollment = CameraCreate, .UpdateEnrollment = CameraUpdate, .CheckForDuplicate = CameraDuplicate,
    .CommitEnrollment = CameraCommit, .DiscardEnrollment = CameraDiscard,
    .PipelineInit = TRAP, .PipelineCleanup = TRAP, .Activate = TRAP, .Deactivate = TRAP, .SetEnrollmentParameters = TRAP,
    .QueryExtendedEnrollmentStatus = TRAP, .RefreshCache = TRAP
};

/* The service around them */
static WINBIO_PIPELINE Pipe;
static FAKE *Fake;
static WBIO_CORE Core;
static WBIO_STORE Saved;
static UCHAR NextMark;
static CORE_SESSION Alice, Bob;

static PIPELINE_DATABASE Database = { { 0x8A94E7B3 }, { 0x11 }, TRUE, 32, L"C:\\fingers.dat", L"" };

static HRESULT Begin(PVOID Context, const WBIO_OWNER *Owner, UCHAR Finger)
{
    return PipelineBeginEnroll(Context, Owner, Finger);
}

static HRESULT Commit(PVOID Context, const WBIO_OWNER *Owner, UCHAR Finger, PBOOLEAN New)
{
    UCHAR Mark[STORE_MARK_SIZE];

    memset(Mark, ++NextMark, sizeof(Mark));
    return PipelineCommitEnroll(Context, Owner, Finger, Mark, New);
}

static HRESULT Discard(PVOID Context)
{
    return PipelineDiscardEnroll(Context);
}

static HRESULT List(PVOID Context, PWBIO_STORE Store)
{
    return PipelineList(Context, Store);
}

static HRESULT Delete(PVOID Context, const WBIO_OWNER *Owner, UCHAR Finger)
{
    return PipelineDelete(Context, Owner, Finger);
}

static HRESULT Save(PVOID Context, const WBIO_STORE *Store)
{
    (void)Context;
    Saved = *Store;
    return S_OK;
}

static const CORE_DEVICE Device = { Begin, Commit, Discard, List, Delete, Save };

static HRESULT Open(void)
{
    HRESULT Status = PipelineOpen(&Pipe, &Database, WINBIO_SENSOR_ADVANCED_MODE);

    return SUCCEEDED(Status) ? CoreLoad(&Core, &Saved) : Status;
}

static void MakeSession(PCORE_SESSION Session, UCHAR User)
{
    memset(Session, 0, sizeof(*Session));
    Session->Owner.Size = 28;
    memset(Session->Owner.Sid, User, 28);
    Session->Focus = CoreWindowFocus;
    CoreAddSession(&Core, Session);
}

static void Plug(FAKE *Sensor, PWINBIO_ENGINE_INTERFACE Engine)
{
    FileDelete(NULL);
    memset(Chip, 0, sizeof(Chip));
    memset(&Core, 0, sizeof(Core));
    memset(&Saved, 0, sizeof(Saved));
    memset(&Pipe, 0, sizeof(Pipe));
    ChipEnrolling = Calibrated = NoPayload = FALSE;
    Fake = Sensor;
    Pipe.SensorHandle = Sensor;
    HOST_CHECK(WbioQuerySensorInterface(&Pipe.SensorInterface) == S_OK && WbioQueryStorageInterface(&Pipe.StorageInterface) == S_OK);
    Pipe.EngineInterface = Engine;
    Core.Device = &Device;
    Core.Context = &Pipe;
    HOST_CHECK(Open() == S_OK && !Core.Store.Count);
    MakeSession(&Alice, 1);
    MakeSession(&Bob, 2);
}

static void Unplug(void)
{
    PipelineClose(&Pipe);
    HOST_CHECK(!Pipe.SensorContext && !Pipe.EngineContext && !Pipe.StorageContext && !Events && !Blocks && !Fake->Waiting);
}

static HRESULT Capture(PCORE_SESSION Session, CORE_OPERATION Operation, const WBIO_OWNER *Claim, UCHAR SubFactor, UCHAR Finger)
{
    HRESULT Status = CoreStart(&Core, Session, Operation, Claim, SubFactor);
    LPOVERLAPPED Overlapped;
    CORE_SAMPLE Sample;
    UCHAR Purpose;
    BOOLEAN Lost;

    if (FAILED(Status))
        return Status;
    HOST_CHECK(CoreNext(&Core) == Session);
    Purpose = CorePrepare(&Core, Session);
    HOST_CHECK(PipelineStartCapture(&Pipe, Purpose, &Overlapped) == S_OK && Overlapped == Fake->Waiting && Fake->Data);
    Complete(Fake, ERROR_SUCCESS, Fake->Touch(Finger, Fake->Data, Fake->Size));
    HOST_CHECK(PipelineFinishCapture(&Pipe, Session->Operation, Purpose, &Session->Claim, Session->Finger, &Sample, &Lost) && !Lost);
    CoreTouch(&Core, Session, &Sample, 0);
    HOST_CHECK(Session->Done);
    Session->Operation = CoreNothing;
    return Session->Result.Status;
}

static HRESULT Identify(PCORE_SESSION Session, UCHAR Finger)
{
    return Capture(Session, CoreIdentify, NULL, 0, Finger);
}

static HRESULT Verify(PCORE_SESSION Session, PCORE_SESSION Claim, UCHAR SubFactor, UCHAR Finger)
{
    return Capture(Session, CoreVerify, &Claim->Owner, SubFactor, Finger);
}

static HRESULT Enroll(PCORE_SESSION Session, UCHAR SubFactor, UCHAR Finger, PBOOLEAN New)
{
    HRESULT Status = CoreEnrollBegin(&Core, Session, SubFactor);
    ULONG Touches = 0;

    *New = FALSE;
    if (FAILED(Status))
        return Status;
    do
        Status = Capture(Session, CoreEnroll, NULL, 0, Finger);
    while ((Status == WINBIO_I_MORE_DATA || Status == WINBIO_E_BAD_CAPTURE) && ++Touches < 10);
    return FAILED(Status) ? Status : CoreEnrollCommit(&Core, Session, New);
}

static void TestSensor(FAKE *Sensor, PWINBIO_ENGINE_INTERFACE Engine)
{
    UCHAR Old[STORE_MARK_SIZE];
    LPOVERLAPPED Overlapped;
    CORE_SAMPLE Sample;
    BOOLEAN New, Lost;

    /* The camera needs one touch to tell the size of a picture */
    Plug(Sensor, Engine);
    Identify(&Alice, 10);
    HOST_CHECK(Identify(&Alice, 10) == WINBIO_E_UNKNOWN_ID);
    HOST_CHECK(Identify(&Alice, 0) == WINBIO_E_BAD_CAPTURE && Alice.Result.Reject == WINBIO_FP_TOO_FAST);

    HOST_CHECK(Enroll(&Alice, THUMB, 10, &New) == S_OK && New);
    HOST_CHECK(Enroll(&Alice, INDEX, 11, &New) == S_OK && New);
    HOST_CHECK(Enroll(&Bob, THUMB, 20, &New) == S_OK && New);
    HOST_CHECK(Core.Store.Count == 3);
    HOST_CHECK(Identify(&Alice, 11) == S_OK && Alice.Result.Finger == INDEX && StoreSameOwner(&Alice.Result.Owner, &Alice.Owner));
    HOST_CHECK(Identify(&Alice, 30) == WINBIO_E_UNKNOWN_ID);
    HOST_CHECK(Verify(&Alice, &Alice, THUMB, 10) == S_OK && Alice.Result.Match);
    HOST_CHECK(Verify(&Alice, &Alice, INDEX, 10) == WINBIO_E_NO_MATCH);
    HOST_CHECK(Verify(&Alice, &Bob, WINBIO_SUBTYPE_ANY, 10) == WINBIO_E_NO_MATCH);
    HOST_CHECK(Verify(&Alice, &Bob, WINBIO_SUBTYPE_ANY, 20) == S_OK);

    /* A finger belongs to one account and one name only */
    HOST_CHECK(Enroll(&Bob, INDEX, 10, &New) == WINBIO_E_DUPLICATE_TEMPLATE && Core.Store.Count == 3 && !Core.Enroller);
    HOST_CHECK(Enroll(&Bob, THUMB, 10, &New) == WINBIO_E_DUPLICATE_TEMPLATE && Core.Store.Count == 3 && !Core.Enroller);
    HOST_CHECK(Identify(&Bob, 10) == S_OK && StoreSameOwner(&Bob.Result.Owner, &Alice.Owner));

    /* The right to sign in ends when the finger is replaced */
    HOST_CHECK(CoreSetTrust(&Core, &Alice.Owner, TRUE) == S_OK && CoreIsTrusted(&Core, &Alice.Owner) && !CoreIsTrusted(&Core, &Bob.Owner));
    memcpy(Old, StoreFindFinger(&Core.Store, &Alice.Owner, THUMB)->Mark, sizeof(Old));
    HOST_CHECK(Enroll(&Alice, THUMB, 12, &New) == S_OK && !New && Core.Store.Count == 3);
    HOST_CHECK(memcmp(Old, StoreFindFinger(&Core.Store, &Alice.Owner, THUMB)->Mark, sizeof(Old)));
    HOST_CHECK(!StoreFindFinger(&Core.Store, &Alice.Owner, THUMB)->Trusted && StoreFindFinger(&Core.Store, &Alice.Owner, INDEX)->Trusted);
    HOST_CHECK(Identify(&Alice, 10) == WINBIO_E_UNKNOWN_ID && Identify(&Alice, 12) == S_OK);
    HOST_CHECK(Enroll(&Alice, THUMB, 12, &New) == S_OK && !New && Core.Store.Count == 3);

    /* An enrollment that is given up leaves nothing */
    HOST_CHECK(CoreEnrollBegin(&Core, &Bob, LITTLE) == S_OK && Capture(&Bob, CoreEnroll, NULL, 0, 21) == WINBIO_I_MORE_DATA);
    HOST_CHECK(CoreEnrollDiscard(&Core, &Bob) == S_OK && Identify(&Bob, 21) == WINBIO_E_UNKNOWN_ID && Core.Store.Count == 3);

    /* A cancelled wait */
    HOST_CHECK(CoreStart(&Core, &Alice, CoreIdentify, NULL, 0) == S_OK);
    HOST_CHECK(PipelineStartCapture(&Pipe, CorePrepare(&Core, &Alice), &Overlapped) == S_OK);
    HOST_CHECK(Pipe.SensorInterface->Cancel(&Pipe) == S_OK);
    HOST_CHECK(!PipelineFinishCapture(&Pipe, CoreIdentify, WINBIO_PURPOSE_IDENTIFY, &Alice.Claim, 0, &Sample, &Lost) && !Lost);
    CoreCancel(&Alice);
    Alice.Operation = CoreNothing;

    /* The same fingers after a restart */
    Unplug();
    memset(&Core.Store, 0, sizeof(Core.Store));
    HOST_CHECK(Open() == S_OK && Core.Store.Count == 3);
    HOST_CHECK(StoreFindFinger(&Core.Store, &Alice.Owner, INDEX)->Trusted && !StoreFindFinger(&Core.Store, &Alice.Owner, THUMB)->Trusted);
    Identify(&Alice, 11);
    HOST_CHECK(Verify(&Alice, &Alice, INDEX, 11) == S_OK);

    HOST_CHECK(CoreDelete(&Core, &Alice, &Alice.Owner, INDEX) == S_OK && Core.Store.Count == 2);
    HOST_CHECK(Identify(&Alice, 11) == WINBIO_E_UNKNOWN_ID && Identify(&Alice, 20) == S_OK);

    /* A sensor that is gone */
    HOST_CHECK(CoreStart(&Core, &Alice, CoreIdentify, NULL, 0) == S_OK);
    HOST_CHECK(PipelineStartCapture(&Pipe, CorePrepare(&Core, &Alice), &Overlapped) == S_OK);
    Complete(Fake, ERROR_GEN_FAILURE, 0);
    HOST_CHECK(PipelineFinishCapture(&Pipe, CoreIdentify, WINBIO_PURPOSE_IDENTIFY, &Alice.Claim, 0, &Sample, &Lost) && Lost);
    HOST_CHECK(Sample.Error == WINBIO_E_DEVICE_FAILURE);
    Unplug();
}

static void TestChip(PWINBIO_ENGINE_INTERFACE Engine)
{
    BOOLEAN New;
    ULONG Index;

    Plug(&ChipSensor, Engine);
    HOST_CHECK(Enroll(&Alice, THUMB, 10, &New) == S_OK && Enroll(&Alice, INDEX, 11, &New) == S_OK && ChipCount() == 2);
    HOST_CHECK(CoreSetTrust(&Core, &Alice.Owner, TRUE) == S_OK);
    HOST_CHECK(Enroll(&Alice, THUMB, 12, &New) == S_OK && !New && ChipCount() == 2);
    HOST_CHECK(CoreDelete(&Core, &Alice, &Alice.Owner, THUMB) == S_OK && ChipCount() == 1);

    /* The chip lost a finger, and another one gets its number */
    memset(Chip, 0, sizeof(Chip));
    HOST_CHECK(Enroll(&Bob, THUMB, 20, &New) == S_OK && New && Core.Store.Count == 1 && !CoreIsTrusted(&Core, &Alice.Owner));
    HOST_CHECK(Identify(&Alice, 20) == S_OK && StoreSameOwner(&Alice.Result.Owner, &Bob.Owner));

    /* Fingers without an account do not fill the chip */
    for (Index = 1; Index <= FINGER_LIMIT; ++Index)
    {
        if (!Chip[Index])
            Chip[Index] = (UCHAR)(50 + Index);
    }
    HOST_CHECK(Identify(&Alice, 53) == WINBIO_E_UNKNOWN_ID);
    HOST_CHECK(Enroll(&Alice, THUMB, 53, &New) == S_OK && New && ChipCount() == 2);

    /* A database that cannot be written takes the finger off the chip again */
    WriteError = ERROR_DISK_FULL;
    HOST_CHECK(Enroll(&Alice, INDEX, 11, &New) == WINBIO_E_DATABASE_WRITE_ERROR && ChipCount() == 2 && Core.Store.Count == 2);
    WriteError = 0;

    for (Index = 0; Index < FINGER_LIMIT - 2; ++Index)
        HOST_CHECK(Enroll(&Alice, (UCHAR)(INDEX + Index), (UCHAR)(60 + Index), &New) == S_OK);
    HOST_CHECK(Enroll(&Bob, INDEX, 70, &New) == WINBIO_E_DATABASE_FULL && ChipCount() == FINGER_LIMIT);
    Unplug();
}

static void TestCamera(void)
{
    BOOLEAN New;
    ULONG Index;

    Plug(&Camera, &CameraEngine);
    HOST_CHECK(Calibrated);
    HOST_CHECK(Identify(&Alice, 10) == WINBIO_E_BAD_CAPTURE && Identify(&Alice, 10) == WINBIO_E_UNKNOWN_ID);
    HOST_CHECK(CoreEnrollBegin(&Core, &Alice, THUMB) == S_OK);
    HOST_CHECK(Capture(&Alice, CoreEnroll, NULL, 0, 10) == WINBIO_I_MORE_DATA);
    HOST_CHECK(Capture(&Alice, CoreEnroll, NULL, 0, 11) == WINBIO_E_BAD_CAPTURE && Alice.Result.Reject == WINBIO_FP_MERGE_FAILURE);
    HOST_CHECK(Capture(&Alice, CoreEnroll, NULL, 0, 10) == WINBIO_I_MORE_DATA && Capture(&Alice, CoreEnroll, NULL, 0, 10) == S_OK);
    HOST_CHECK(CoreEnrollCommit(&Core, &Alice, &New) == S_OK && New);

    NoPayload = TRUE;
    HOST_CHECK(Identify(&Bob, 10) == S_OK && StoreSameOwner(&Bob.Result.Owner, &Alice.Owner) && Bob.Result.Finger == THUMB);
    NoPayload = FALSE;

    /* More fingers than the sensor of the phone can hold */
    for (Index = 0; Index < 10; ++Index)
        HOST_CHECK(Enroll(&Bob, (UCHAR)(THUMB + Index), (UCHAR)(100 + Index), &New) == S_OK && New);
    for (Index = 0; Index < 10; ++Index)
        HOST_CHECK(Verify(&Bob, &Bob, (UCHAR)(THUMB + Index), (UCHAR)(100 + Index)) == S_OK);
    HOST_CHECK(CoreDelete(&Core, &Bob, &Bob.Owner, WINBIO_SUBTYPE_ANY) == S_OK && Core.Store.Count == 1);
    Unplug();
}

static void TestDatabase(void)
{
    WINBIO_IDENTITY Everyone = { WINBIO_ID_TYPE_WILDCARD }, Identity;
    PWINBIO_STORAGE_INTERFACE Storage;
    WINBIO_UUID Other = { 0x99 }, Format;
    WINBIO_STORAGE_RECORD Record;
    WINBIO_VERSION Version;
    SIZE_T Free, Total;
    ULONG Index, Size;
    BOOLEAN New;
    UCHAR *Good;

    Everyone.Value.Wildcard = WINBIO_IDENTITY_WILDCARD;
    Plug(&Camera, &CameraEngine);
    Storage = Pipe.StorageInterface;
    HOST_CHECK(Enroll(&Alice, THUMB, 10, &New) == S_OK && Enroll(&Alice, INDEX, 11, &New) == S_OK && Enroll(&Bob, THUMB, 20, &New) == S_OK);
    HOST_CHECK(Storage->GetDatabaseSize(&Pipe, &Free, &Total) == S_OK && Total == 3 && Free);
    HOST_CHECK(Storage->GetDataFormat(&Pipe, &Format, &Version) == S_OK && Format.Data1 == 0x11);

    HOST_CHECK(Storage->FirstRecord(&Pipe) == WINBIO_E_DATABASE_NO_RESULTS);
    MakeIdentity(&Alice.Owner, &Identity);
    HOST_CHECK(Storage->QueryBySubject(&Pipe, &Identity, WINBIO_SUBTYPE_ANY) == S_OK);
    HOST_CHECK(Storage->GetRecordCount(&Pipe, &Total) == S_OK && Total == 2);
    HOST_CHECK(Storage->NextRecord(&Pipe) == S_OK && Storage->NextRecord(&Pipe) == WINBIO_E_DATABASE_NO_MORE_RECORDS);
    HOST_CHECK(Storage->GetCurrentRecord(&Pipe, &Record) == S_OK && Record.SubFactor == INDEX && Record.IndexElementCount == 2);
    HOST_CHECK(Storage->AddRecord(&Pipe, &Record) == WINBIO_E_DUPLICATE_ENROLLMENT);
    Record.IndexElementCount = 1;
    HOST_CHECK(Storage->AddRecord(&Pipe, &Record) == WINBIO_E_DATABASE_BAD_INDEX_VECTOR);

    /* A record that is deleted with its own identity, and a failure that leaves the order as it was */
    WriteError = ERROR_DISK_FULL;
    HOST_CHECK(Storage->DeleteRecord(&Pipe, Record.Identity, THUMB) == WINBIO_E_DATABASE_WRITE_ERROR);
    WriteError = 0;
    HOST_CHECK(Storage->QueryBySubject(&Pipe, &Everyone, WINBIO_SUBTYPE_ANY) == S_OK && Storage->GetRecordCount(&Pipe, &Total) == S_OK && Total == 3);
    HOST_CHECK(Storage->GetCurrentRecord(&Pipe, &Record) == S_OK && Record.SubFactor == THUMB && Record.Identity->Value.AccountSid.Data[0] == 1);
    HOST_CHECK(Storage->DeleteRecord(&Pipe, Record.Identity, Record.SubFactor) == S_OK);
    HOST_CHECK(Storage->DeleteRecord(&Pipe, Record.Identity, THUMB) == WINBIO_E_DATABASE_NO_SUCH_RECORD);
    HOST_CHECK(Storage->ClearContext(&Pipe) == S_OK);
    Unplug();

    /* Every damaged byte is noticed */
    Good = malloc(DiskSize);
    memcpy(Good, Disk, DiskSize);
    Size = DiskSize;
    Database.Create = FALSE;
    for (Index = 0; Index < Size; Index += Index < 400 ? 1 : 97)
    {
        Disk[Index] ^= 1;
        HOST_CHECK(Open() == WINBIO_E_DATABASE_CORRUPTED && !Pipe.SensorContext && !Pipe.EngineContext && !Pipe.StorageContext && !Events);
        Disk[Index] ^= 1;
    }
    for (DiskSize = 0; DiskSize < Size; DiskSize += 61)
        HOST_CHECK(Open() == WINBIO_E_DATABASE_CORRUPTED);
    DiskSize = Size;
    HOST_CHECK(Open() == S_OK && Core.Store.Count == 2);
    Unplug();
    Database.Create = TRUE;

    /* Only a damaged or missing file makes place for a new one */
    ReadError = ERROR_SHARING_VIOLATION;
    HOST_CHECK(FAILED(Open()));
    ReadError = 0;
    HOST_CHECK(DiskSize == Size && !memcmp(Disk, Good, Size));
    Database.Id = Other;
    HOST_CHECK(Open() == S_OK && !Core.Store.Count);
    Unplug();
    free(Good);
}

int main(void)
{
    PWINBIO_ENGINE_INTERFACE Phone;

    HOST_CHECK(WbioQueryEngineInterface(&Phone) == S_OK);
    TestSensor(&ChipSensor, Phone);
    TestSensor(&Camera, &CameraEngine);
    TestChip(Phone);
    TestCamera();
    TestDatabase();
    FileDelete(NULL);
    return HOST_CHECK_DONE();
}
