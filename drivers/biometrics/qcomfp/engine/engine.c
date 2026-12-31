/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Engine adapter for the sensor, which matches and keeps the fingers itself
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#define WIN32_NO_STATUS
#include <windows.h>
#include <winioctl.h>
#include <initguid.h>
#include <winbio_ioctl.h>
#include <winbio_adapter.h>
#include "../fingerprint.h"

#define PAYLOAD_LIMIT               256

typedef enum _ENROLL_STATE
{
    EnrollNone,
    EnrollCheck,        /* the next touch shows whether the sensor knows the finger already */
    EnrollRunning,
    EnrollReady
} ENROLL_STATE;

struct _WINIBIO_ENGINE_CONTEXT
{
    HANDLE Event;
    BOOLEAN Refreshed;
    BOOLEAN HasSample;
    FINGER_SAMPLE Sample;
    ENROLL_STATE State;
    BOOLEAN Started;    /* the sensor collects a finger */
    UCHAR SubFactor;
    ULONG Known;
    ULONG Total;
    ULONG Percent;
    ULONG PayloadSize;
    UCHAR Payload[PAYLOAD_LIMIT];
};

static
HRESULT
CheckPipeline(
    _In_opt_ PWINBIO_PIPELINE Pipeline)
{
    if (!Pipeline)
        return E_POINTER;
    return Pipeline->EngineContext ? S_OK : WINBIO_E_INVALID_DEVICE_STATE;
}

static
HRESULT
Control(
    _In_ PWINBIO_PIPELINE Pipeline,
    _In_ DWORD Code,
    _In_reads_bytes_opt_(InputSize) PVOID Input,
    _In_ DWORD InputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ DWORD OutputSize)
{
    OVERLAPPED Overlapped = { 0 };
    DWORD Bytes = 0, Error = ERROR_SUCCESS;

    Overlapped.hEvent = Pipeline->EngineContext->Event;
    if (!DeviceIoControl(Pipeline->SensorHandle, Code, Input, InputSize, Output, OutputSize, NULL, &Overlapped))
        Error = GetLastError();
    if (Error == ERROR_IO_PENDING)
        Error = ERROR_SUCCESS;
    if (!Error && !GetOverlappedResult(Pipeline->SensorHandle, &Overlapped, &Bytes, TRUE))
        Error = GetLastError();
    if (Error == ERROR_BUSY || Error == ERROR_NOT_READY)
        return WINBIO_E_DEVICE_BUSY;
    return Error || Bytes != OutputSize ? WINBIO_E_DEVICE_FAILURE : S_OK;
}

static
HRESULT
DeleteTemplate(
    _In_ PWINBIO_PIPELINE Pipeline,
    _In_ ULONG Template)
{
    FINGER_TEMPLATE Old = { Template };

    return Control(Pipeline, IOCTL_FINGER_DELETE, &Old, sizeof(Old), NULL, 0);
}

static
ULONG
GetTemplate(
    _In_ const WINBIO_STORAGE_RECORD *Record)
{
    ULONG Template = 0;

    if (Record->TemplateBlob && Record->TemplateBlobSize == sizeof(Template))
        CopyMemory(&Template, Record->TemplateBlob, sizeof(Template));
    return Template;
}

/* WINBIO_E_UNKNOWN_ID if no account has the finger, or if no template at all is wanted and there are no more */
static
HRESULT
FindRecord(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ ULONG Template,
    _Out_ PWINBIO_STORAGE_RECORD Record)
{
    PWINBIO_STORAGE_INTERFACE Storage = Pipeline->StorageInterface;
    WINBIO_IDENTITY Everyone = { WINBIO_ID_TYPE_WILDCARD };
    HRESULT Status;

    Everyone.Value.Wildcard = WINBIO_IDENTITY_WILDCARD;
    for (Status = Storage->QueryBySubject(Pipeline, &Everyone, WINBIO_SUBTYPE_ANY); SUCCEEDED(Status); Status = Storage->NextRecord(Pipeline))
    {
        ZeroMemory(Record, sizeof(*Record));
        Status = Storage->GetCurrentRecord(Pipeline, Record);
        if (FAILED(Status))
            break;
        if (Template && GetTemplate(Record) == Template)
            return S_OK;
    }
    ZeroMemory(Record, sizeof(*Record));
    return Status == WINBIO_E_DATABASE_NO_RESULTS || Status == WINBIO_E_DATABASE_NO_MORE_RECORDS ? WINBIO_E_UNKNOWN_ID : Status;
}

static
BOOLEAN
IsListed(
    _In_ const FINGER_TEMPLATES *List,
    _In_ ULONG Template)
{
    ULONG Index;

    for (Index = 0; Index < List->Count; ++Index)
    {
        if (List->Templates[Index] == Template)
            return TRUE;
    }
    return FALSE;
}

/* The sensor may give the number of a finger that it lost to the next one, which then must not open the old account */
static
HRESULT
ForgetLost(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ const FINGER_TEMPLATES *List)
{
    PWINBIO_STORAGE_INTERFACE Storage = Pipeline->StorageInterface;
    WINBIO_IDENTITY Everyone = { WINBIO_ID_TYPE_WILDCARD }, Identity;
    WINBIO_STORAGE_RECORD Record;
    HRESULT Status;
    UCHAR SubFactor;

    Everyone.Value.Wildcard = WINBIO_IDENTITY_WILDCARD;
    Status = Storage->QueryBySubject(Pipeline, &Everyone, WINBIO_SUBTYPE_ANY);
    while (SUCCEEDED(Status))
    {
        ZeroMemory(&Record, sizeof(Record));
        Status = Storage->GetCurrentRecord(Pipeline, &Record);
        if (FAILED(Status))
            break;
        if (IsListed(List, GetTemplate(&Record)))
        {
            Status = Storage->NextRecord(Pipeline);
            continue;
        }
        Identity = *Record.Identity;
        SubFactor = Record.SubFactor;
        Status = Storage->DeleteRecord(Pipeline, &Identity, SubFactor);
        if (SUCCEEDED(Status))
            Status = Storage->QueryBySubject(Pipeline, &Everyone, WINBIO_SUBTYPE_ANY);
    }
    return Status == WINBIO_E_DATABASE_NO_RESULTS || Status == WINBIO_E_DATABASE_NO_MORE_RECORDS ? S_OK : Status;
}

/* Fingers that no account owns, left behind by a deleted record or a crash, take up room and open nothing */
static
HRESULT
Reconcile(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PULONG Used)
{
    WINBIO_STORAGE_RECORD Record;
    FINGER_TEMPLATES List = { 0 };
    HRESULT Status;
    ULONG Index;

    *Used = 0;
    Status = Control(Pipeline, IOCTL_FINGER_LIST, NULL, 0, &List, sizeof(List));
    if (FAILED(Status))
        return Status;
    List.Count = min(List.Count, FINGER_LIMIT);
    Status = ForgetLost(Pipeline, &List);
    for (Index = 0; Index < List.Count && SUCCEEDED(Status); ++Index)
    {
        Status = FindRecord(Pipeline, List.Templates[Index], &Record);
        if (Status == WINBIO_E_UNKNOWN_ID)
        {
            Status = S_OK;
            if (SUCCEEDED(DeleteTemplate(Pipeline, List.Templates[Index])))
                continue;
        }
        ++*Used;
    }
    return Status;
}

static
HRESULT
WINAPI
Attach(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    PWINIBIO_ENGINE_CONTEXT Context;

    if (!Pipeline)
        return E_POINTER;
    if (Pipeline->EngineContext || Pipeline->EngineHandle != INVALID_HANDLE_VALUE)
        return WINBIO_E_INVALID_DEVICE_STATE;
    Context = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Context));
    if (!Context)
        return E_OUTOFMEMORY;
    Context->Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Context->Event)
    {
        HeapFree(GetProcessHeap(), 0, Context);
        return E_OUTOFMEMORY;
    }
    Pipeline->EngineContext = Context;
    return S_OK;
}

static
HRESULT
WINAPI
DiscardEnrollment(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CheckPipeline(Pipeline);
    PWINIBIO_ENGINE_CONTEXT Context;

    if (FAILED(Status))
        return Status;
    Context = Pipeline->EngineContext;
    if (Context->State == EnrollNone)
        return WINBIO_E_INVALID_DEVICE_STATE;
    if (Context->Started)
        Status = Control(Pipeline, IOCTL_FINGER_DISCARD_ENROLL, NULL, 0, NULL, 0);
    Context->Started = FALSE;
    Context->State = EnrollNone;
    return Status;
}

static
HRESULT
WINAPI
ClearContext(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CheckPipeline(Pipeline);
    PWINIBIO_ENGINE_CONTEXT Context;

    if (FAILED(Status))
        return Status;
    Context = Pipeline->EngineContext;
    if (Context->State != EnrollNone)
        (VOID)DiscardEnrollment(Pipeline);
    Context->HasSample = FALSE;
    ZeroMemory(&Context->Sample, sizeof(Context->Sample));
    SecureZeroMemory(Context->Payload, sizeof(Context->Payload));
    Context->PayloadSize = 0;
    return S_OK;
}

static
HRESULT
WINAPI
Detach(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = ClearContext(Pipeline);

    if (FAILED(Status))
        return Status;
    CloseHandle(Pipeline->EngineContext->Event);
    HeapFree(GetProcessHeap(), 0, Pipeline->EngineContext);
    Pipeline->EngineContext = NULL;
    return S_OK;
}

static
HRESULT
WINAPI
QueryPreferredFormat(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_REGISTERED_FORMAT StandardFormat,
    _Out_ PWINBIO_UUID VendorFormat)
{
    if (!Pipeline || !StandardFormat || !VendorFormat)
        return E_POINTER;
    StandardFormat->Owner = WINBIO_ANSI_381_FORMAT_OWNER;
    StandardFormat->Type = WINBIO_ANSI_381_FORMAT_TYPE;
    ZeroMemory(VendorFormat, sizeof(*VendorFormat));
    return S_OK;
}

static
HRESULT
WINAPI
QueryIndexVectorSize(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PSIZE_T IndexElementCount)
{
    if (!Pipeline || !IndexElementCount)
        return E_POINTER;
    *IndexElementCount = 0;
    return S_OK;
}

static
HRESULT
WINAPI
AcceptSampleData(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_reads_bytes_(SampleSize) PWINBIO_BIR SampleBuffer,
    _In_ SIZE_T SampleSize,
    _In_ WINBIO_BIR_PURPOSE Purpose,
    _Out_ PWINBIO_REJECT_DETAIL RejectDetail)
{
    HRESULT Status = CheckPipeline(Pipeline);
    PWINIBIO_ENGINE_CONTEXT Context;
    WINBIO_BIR_DATA Block;

    UNREFERENCED_PARAMETER(Purpose);
    if (FAILED(Status))
        return Status;
    if (!SampleBuffer || !RejectDetail)
        return E_POINTER;
    *RejectDetail = 0;
    Context = Pipeline->EngineContext;
    Context->HasSample = FALSE;
    if (SampleSize < sizeof(*SampleBuffer))
        return E_INVALIDARG;
    Block = SampleBuffer->VendorDataBlock;
    if (Block.Size != sizeof(Context->Sample) || Block.Offset > SampleSize || Block.Size > SampleSize - Block.Offset)
        return E_INVALIDARG;
    CopyMemory(&Context->Sample, (PUCHAR)SampleBuffer + Block.Offset, sizeof(Context->Sample));
    if (Context->Sample.Size != sizeof(Context->Sample))
        return E_INVALIDARG;
    Context->HasSample = TRUE;
    return S_OK;
}

/* Finds the record of the finger that the sensor recognized */
static
HRESULT
MatchSample(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_STORAGE_RECORD Record)
{
    PWINIBIO_ENGINE_CONTEXT Context = Pipeline->EngineContext;
    HRESULT Status;

    if (!Context->HasSample || Context->State != EnrollNone)
        return WINBIO_E_INVALID_DEVICE_STATE;
    Status = Context->Sample.Template ? FindRecord(Pipeline, Context->Sample.Template, Record) : WINBIO_E_UNKNOWN_ID;
    if (FAILED(Status))
        return Status;
    Context->PayloadSize = Record->PayloadBlob && Record->PayloadBlobSize <= PAYLOAD_LIMIT ? (ULONG)Record->PayloadBlobSize : 0;
    if (Context->PayloadSize)
        CopyMemory(Context->Payload, Record->PayloadBlob, Context->PayloadSize);
    return S_OK;
}

static
BOOLEAN
IsSame(
    _In_ const WINBIO_IDENTITY *One,
    _In_ const WINBIO_IDENTITY *Other)
{
    return One->Type == WINBIO_ID_TYPE_SID && Other->Type == WINBIO_ID_TYPE_SID &&
           One->Value.AccountSid.Size == Other->Value.AccountSid.Size && One->Value.AccountSid.Size <= sizeof(One->Value.AccountSid.Data) &&
           !memcmp(One->Value.AccountSid.Data, Other->Value.AccountSid.Data, One->Value.AccountSid.Size);
}

static
HRESULT
WINAPI
VerifyFeatureSet(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PWINBIO_IDENTITY Identity,
    _In_ WINBIO_BIOMETRIC_SUBTYPE SubFactor,
    _Out_ PBOOLEAN Match,
    _Out_ PUCHAR *PayloadBlob,
    _Out_ PSIZE_T PayloadBlobSize,
    _Out_ PUCHAR *HashValue,
    _Out_ PSIZE_T HashSize,
    _Out_ PWINBIO_REJECT_DETAIL RejectDetail)
{
    HRESULT Status = CheckPipeline(Pipeline);
    WINBIO_STORAGE_RECORD Record;

    if (FAILED(Status))
        return Status;
    if (!Identity || !Match || !PayloadBlob || !PayloadBlobSize || !HashValue || !HashSize || !RejectDetail)
        return E_POINTER;
    *Match = FALSE;
    *PayloadBlob = *HashValue = NULL;
    *PayloadBlobSize = *HashSize = 0;
    *RejectDetail = 0;
    Status = MatchSample(Pipeline, &Record);
    if (Status == WINBIO_E_UNKNOWN_ID)
        return WINBIO_E_NO_MATCH;
    if (FAILED(Status))
        return Status;
    if (!IsSame(Identity, Record.Identity) || (SubFactor != WINBIO_SUBTYPE_ANY && SubFactor != Record.SubFactor))
        return WINBIO_E_NO_MATCH;
    *Match = TRUE;
    *PayloadBlob = Pipeline->EngineContext->PayloadSize ? Pipeline->EngineContext->Payload : NULL;
    *PayloadBlobSize = Pipeline->EngineContext->PayloadSize;
    return S_OK;
}

static
HRESULT
WINAPI
IdentifyFeatureSet(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_IDENTITY Identity,
    _Out_ PWINBIO_BIOMETRIC_SUBTYPE SubFactor,
    _Out_ PUCHAR *PayloadBlob,
    _Out_ PSIZE_T PayloadBlobSize,
    _Out_ PUCHAR *HashValue,
    _Out_ PSIZE_T HashSize,
    _Out_ PWINBIO_REJECT_DETAIL RejectDetail)
{
    HRESULT Status = CheckPipeline(Pipeline);
    WINBIO_STORAGE_RECORD Record;

    if (FAILED(Status))
        return Status;
    if (!Identity || !SubFactor || !PayloadBlob || !PayloadBlobSize || !HashValue || !HashSize || !RejectDetail)
        return E_POINTER;
    ZeroMemory(Identity, sizeof(*Identity));
    *SubFactor = WINBIO_SUBTYPE_NO_INFORMATION;
    *PayloadBlob = *HashValue = NULL;
    *PayloadBlobSize = *HashSize = 0;
    *RejectDetail = 0;
    Status = MatchSample(Pipeline, &Record);
    if (FAILED(Status))
        return Status;
    *Identity = *Record.Identity;
    *SubFactor = Record.SubFactor;
    *PayloadBlob = Pipeline->EngineContext->PayloadSize ? Pipeline->EngineContext->Payload : NULL;
    *PayloadBlobSize = Pipeline->EngineContext->PayloadSize;
    return S_OK;
}

static
HRESULT
StartCollecting(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = Control(Pipeline, IOCTL_FINGER_BEGIN_ENROLL, NULL, 0, NULL, 0);

    if (FAILED(Status))
        return Status;
    Pipeline->EngineContext->Started = TRUE;
    Pipeline->EngineContext->State = EnrollRunning;
    return S_OK;
}

static
HRESULT
WINAPI
CreateEnrollment(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CheckPipeline(Pipeline);
    PWINIBIO_ENGINE_CONTEXT Context;
    ULONG Used;

    if (FAILED(Status))
        return Status;
    Context = Pipeline->EngineContext;
    if (Context->State != EnrollNone)
        return WINBIO_E_INVALID_DEVICE_STATE;
    Status = Reconcile(Pipeline, &Used);
    if (FAILED(Status))
        return Status;
    if (Used >= FINGER_LIMIT)
        return WINBIO_E_DATABASE_FULL;
    Context->HasSample = Context->Started = FALSE;
    Context->SubFactor = WINBIO_SUBTYPE_NO_INFORMATION;
    Context->Known = Context->Total = Context->Percent = 0;
    if (!Used)
        return StartCollecting(Pipeline);
    Context->State = EnrollCheck;
    return S_OK;
}

static
HRESULT
WINAPI
SetEnrollmentParameters(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PWINBIO_EXTENDED_ENROLLMENT_PARAMETERS Parameters)
{
    HRESULT Status = CheckPipeline(Pipeline);

    if (FAILED(Status))
        return Status;
    if (!Parameters)
        return E_POINTER;
    if (Parameters->Size < sizeof(*Parameters))
        return E_INVALIDARG;
    if (Pipeline->EngineContext->State == EnrollNone)
        return WINBIO_E_INVALID_DEVICE_STATE;
    Pipeline->EngineContext->SubFactor = Parameters->SubFactor;
    return S_OK;
}

static
HRESULT
WINAPI
UpdateEnrollment(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_REJECT_DETAIL RejectDetail)
{
    HRESULT Status = CheckPipeline(Pipeline);
    PWINIBIO_ENGINE_CONTEXT Context;
    WINBIO_STORAGE_RECORD Record;
    ULONG Remaining;

    if (FAILED(Status))
        return Status;
    if (!RejectDetail)
        return E_POINTER;
    *RejectDetail = 0;
    Context = Pipeline->EngineContext;
    if ((Context->State != EnrollCheck && Context->State != EnrollRunning) || !Context->HasSample ||
        !Context->Sample.Enrolling != !Context->Started)
        return WINBIO_E_INVALID_DEVICE_STATE;
    Context->HasSample = FALSE;
    if (Context->State == EnrollCheck)
    {
        if (Context->Sample.Template)
        {
            Status = FindRecord(Pipeline, Context->Sample.Template, &Record);
            if (FAILED(Status) && Status != WINBIO_E_UNKNOWN_ID)
                return Status;
            /* Only the commit tells the account, but a different finger is wrong for every account */
            if (SUCCEEDED(Status) && Context->SubFactor != WINBIO_SUBTYPE_NO_INFORMATION && Record.SubFactor != Context->SubFactor)
                return WINBIO_E_DUPLICATE_TEMPLATE;
            if (SUCCEEDED(Status))
                Context->Known = Context->Sample.Template;
        }
        Status = StartCollecting(Pipeline);
        return FAILED(Status) ? Status : WINBIO_I_MORE_DATA;
    }
    Remaining = Context->Sample.Remaining;
    if (Remaining >= Context->Total)
        Context->Total = Remaining + 1;
    Context->Percent = (Context->Total - Remaining) * 100 / Context->Total;
    if (Remaining)
        return WINBIO_I_MORE_DATA;
    Context->State = EnrollReady;
    return S_OK;
}

static
HRESULT
WINAPI
GetEnrollmentStatus(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_REJECT_DETAIL RejectDetail)
{
    HRESULT Status = CheckPipeline(Pipeline);

    if (FAILED(Status))
        return Status;
    if (!RejectDetail)
        return E_POINTER;
    *RejectDetail = 0;
    if (Pipeline->EngineContext->State == EnrollNone)
        return WINBIO_E_INVALID_DEVICE_STATE;
    return Pipeline->EngineContext->State == EnrollReady ? S_OK : WINBIO_I_MORE_DATA;
}

static
HRESULT
WINAPI
QueryExtendedEnrollmentStatus(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_writes_bytes_(EnrollmentStatusSize) PWINBIO_EXTENDED_ENROLLMENT_STATUS EnrollmentStatus,
    _In_ SIZE_T EnrollmentStatusSize)
{
    HRESULT Status = CheckPipeline(Pipeline);
    WINBIO_REJECT_DETAIL Reject;

    if (FAILED(Status))
        return Status;
    if (!EnrollmentStatus)
        return E_POINTER;
    if (EnrollmentStatusSize < sizeof(*EnrollmentStatus))
        return E_INVALIDARG;
    ZeroMemory(EnrollmentStatus, sizeof(*EnrollmentStatus));
    EnrollmentStatus->TemplateStatus = GetEnrollmentStatus(Pipeline, &Reject);
    EnrollmentStatus->PercentComplete = Pipeline->EngineContext->Percent;
    EnrollmentStatus->Factor = WINBIO_TYPE_FINGERPRINT;
    EnrollmentStatus->SubFactor = Pipeline->EngineContext->SubFactor;
    return S_OK;
}

static
HRESULT
WINAPI
CheckForDuplicate(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_IDENTITY Identity,
    _Out_ PWINBIO_BIOMETRIC_SUBTYPE SubFactor,
    _Out_ PBOOLEAN Duplicate)
{
    HRESULT Status = CheckPipeline(Pipeline);
    WINBIO_STORAGE_RECORD Record;

    if (FAILED(Status))
        return Status;
    if (!Identity || !SubFactor || !Duplicate)
        return E_POINTER;
    ZeroMemory(Identity, sizeof(*Identity));
    *SubFactor = WINBIO_SUBTYPE_NO_INFORMATION;
    *Duplicate = FALSE;
    if (Pipeline->EngineContext->State != EnrollReady)
        return WINBIO_E_INVALID_DEVICE_STATE;
    if (!Pipeline->EngineContext->Known)
        return S_OK;
    Status = FindRecord(Pipeline, Pipeline->EngineContext->Known, &Record);
    if (Status == WINBIO_E_UNKNOWN_ID)
        return S_OK;
    if (FAILED(Status))
        return Status;
    *Identity = *Record.Identity;
    *SubFactor = Record.SubFactor;
    *Duplicate = TRUE;
    return S_OK;
}

static
HRESULT
WINAPI
CommitEnrollment(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PWINBIO_IDENTITY Identity,
    _In_ WINBIO_BIOMETRIC_SUBTYPE SubFactor,
    _In_reads_bytes_(PayloadBlobSize) PUCHAR PayloadBlob,
    _In_ SIZE_T PayloadBlobSize)
{
    HRESULT Status = CheckPipeline(Pipeline);
    WINBIO_STORAGE_RECORD Record = { 0 }, Old;
    WINBIO_IDENTITY OldIdentity;
    FINGER_TEMPLATE New = { 0 };

    if (FAILED(Status))
        return Status;
    if (!Identity || (PayloadBlobSize && !PayloadBlob))
        return E_POINTER;
    if (PayloadBlobSize > PAYLOAD_LIMIT)
        return E_INVALIDARG;
    if (Pipeline->EngineContext->State != EnrollReady)
        return WINBIO_E_INVALID_DEVICE_STATE;
    Status = Pipeline->StorageInterface->QueryBySubject(Pipeline, Identity, SubFactor);
    if (Status != WINBIO_E_DATABASE_NO_RESULTS)
        return SUCCEEDED(Status) ? WINBIO_E_DUPLICATE_ENROLLMENT : Status;

    Status = Control(Pipeline, IOCTL_FINGER_COMMIT_ENROLL, NULL, 0, &New, sizeof(New));
    Pipeline->EngineContext->Started = FALSE;
    Pipeline->EngineContext->State = EnrollNone;
    if (SUCCEEDED(Status) && !New.Template)
        Status = WINBIO_E_DEVICE_FAILURE;
    if (FAILED(Status))
        return Status;
    while (SUCCEEDED(Status = FindRecord(Pipeline, New.Template, &Old)))
    {
        OldIdentity = *Old.Identity;
        Status = Pipeline->StorageInterface->DeleteRecord(Pipeline, &OldIdentity, Old.SubFactor);
        if (FAILED(Status))
            break;
    }
    if (Status == WINBIO_E_UNKNOWN_ID)
    {
        Record.Identity = Identity;
        Record.SubFactor = SubFactor;
        Record.TemplateBlob = (PUCHAR)&New.Template;
        Record.TemplateBlobSize = sizeof(New.Template);
        Record.PayloadBlob = PayloadBlob;
        Record.PayloadBlobSize = PayloadBlobSize;
        Status = Pipeline->StorageInterface->AddRecord(Pipeline, &Record);
    }
    if (FAILED(Status))
    {
        (VOID)DeleteTemplate(Pipeline, New.Template);
        return Status;
    }
    return ClearContext(Pipeline);
}

/* The first call only says that the database was opened. Later ones follow a change, and a deleted finger must leave the sensor. */
static
HRESULT
WINAPI
RefreshCache(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CheckPipeline(Pipeline);
    ULONG Used;

    if (FAILED(Status))
        return Status;
    if (Pipeline->EngineContext->Refreshed && Pipeline->EngineContext->State == EnrollNone)
        Status = Reconcile(Pipeline, &Used);
    Pipeline->EngineContext->Refreshed = TRUE;
    return Status;
}

static
HRESULT
WINAPI
Succeed(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    return CheckPipeline(Pipeline);
}

static
HRESULT
WINAPI
QueryExtendedInfo(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_writes_bytes_(EngineInfoSize) PWINBIO_EXTENDED_ENGINE_INFO EngineInfo,
    _In_ SIZE_T EngineInfoSize)
{
    HRESULT Status = CheckPipeline(Pipeline);

    if (FAILED(Status))
        return Status;
    if (!EngineInfo)
        return E_POINTER;
    if (EngineInfoSize < sizeof(*EngineInfo))
        return E_INVALIDARG;
    ZeroMemory(EngineInfo, sizeof(*EngineInfo));
    EngineInfo->GenericEngineCapabilities = WINBIO_CAPABILITY_MATCHING | WINBIO_CAPABILITY_PROCESSING | WINBIO_CAPABILITY_ENCRYPTION;
    EngineInfo->Factor = WINBIO_TYPE_FINGERPRINT;
    return S_OK;
}

static WINBIO_ENGINE_INTERFACE Interface =
{
    WINBIO_ENGINE_INTERFACE_VERSION_3,
    WINBIO_ADAPTER_TYPE_ENGINE,
    sizeof(Interface),
    { 0x5d0b7f13, 0xa6e2, 0x48c5, { 0x97, 0x3c, 0xe1, 0x84, 0x2b, 0x60, 0xdf, 0x09 } },
    .Attach = Attach,
    .Detach = Detach,
    .ClearContext = ClearContext,
    .QueryPreferredFormat = QueryPreferredFormat,
    .QueryIndexVectorSize = QueryIndexVectorSize,
    .AcceptSampleData = AcceptSampleData,
    .VerifyFeatureSet = VerifyFeatureSet,
    .IdentifyFeatureSet = IdentifyFeatureSet,
    .CreateEnrollment = CreateEnrollment,
    .UpdateEnrollment = UpdateEnrollment,
    .GetEnrollmentStatus = GetEnrollmentStatus,
    .CheckForDuplicate = CheckForDuplicate,
    .CommitEnrollment = CommitEnrollment,
    .DiscardEnrollment = DiscardEnrollment,
    .PipelineInit = Succeed,
    .PipelineCleanup = Succeed,
    .Activate = Succeed,
    .Deactivate = Succeed,
    .QueryExtendedInfo = QueryExtendedInfo,
    .SetEnrollmentParameters = SetEnrollmentParameters,
    .QueryExtendedEnrollmentStatus = QueryExtendedEnrollmentStatus,
    .RefreshCache = RefreshCache
};

HRESULT
WINAPI
WbioQueryEngineInterface(
    _Out_ PWINBIO_ENGINE_INTERFACE *EngineInterface)
{
    if (!EngineInterface)
        return E_POINTER;
    *EngineInterface = &Interface;
    return S_OK;
}

BOOL
WINAPI
DllMain(
    HINSTANCE Instance,
    DWORD Reason,
    PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);
    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);
    return TRUE;
}
