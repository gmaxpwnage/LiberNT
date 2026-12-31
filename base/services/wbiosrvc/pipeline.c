/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Order in which the adapters of a sensor are called
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include "pipeline.h"

/* The table of an adapter ends with the functions of its own version */
#define HAS(Interface, Major, Function) ((Interface)->Version.MajorVersion >= (Major) && (Interface)->Function)
#define CALL_OPTIONAL(Interface, Major, Function, ...) \
    (HAS(Interface, Major, Function) ? (Interface)->Function(__VA_ARGS__) : S_OK)

static
VOID
MakeIdentity(
    _In_ const WBIO_OWNER *Owner,
    _Out_ PWINBIO_IDENTITY Identity)
{
    C_ASSERT(sizeof(Owner->Sid) == sizeof(Identity->Value.AccountSid.Data));
    ZeroMemory(Identity, sizeof(*Identity));
    Identity->Type = WINBIO_ID_TYPE_SID;
    Identity->Value.AccountSid.Size = Owner->Size;
    CopyMemory(Identity->Value.AccountSid.Data, Owner->Sid, Owner->Size);
}

static
BOOLEAN
ReadIdentity(
    _In_ const WINBIO_IDENTITY *Identity,
    _Out_ PWBIO_OWNER Owner)
{
    ZeroMemory(Owner, sizeof(*Owner));
    if (Identity->Type != WINBIO_ID_TYPE_SID || !Identity->Value.AccountSid.Size || Identity->Value.AccountSid.Size > sizeof(Owner->Sid))
        return FALSE;
    Owner->Size = Identity->Value.AccountSid.Size;
    CopyMemory(Owner->Sid, Identity->Value.AccountSid.Data, Owner->Size);
    return TRUE;
}

static
BOOLEAN
IsComplete(
    _In_ PWINBIO_PIPELINE Pipeline)
{
    PWINBIO_SENSOR_INTERFACE Sensor = Pipeline->SensorInterface;
    PWINBIO_ENGINE_INTERFACE Engine = Pipeline->EngineInterface;
    PWINBIO_STORAGE_INTERFACE Storage = Pipeline->StorageInterface;

    return Sensor->Attach && Sensor->Detach && Sensor->ClearContext && Sensor->StartCapture && Sensor->FinishCapture &&
           Sensor->Cancel && Sensor->PushDataToEngine &&
           Engine->Attach && Engine->Detach && Engine->ClearContext && Engine->VerifyFeatureSet && Engine->IdentifyFeatureSet &&
           Engine->CreateEnrollment && Engine->UpdateEnrollment && Engine->CommitEnrollment && Engine->DiscardEnrollment &&
           Storage->Attach && Storage->Detach && Storage->ClearContext && Storage->OpenDatabase && Storage->CloseDatabase &&
           Storage->DeleteRecord && Storage->QueryBySubject && Storage->FirstRecord && Storage->NextRecord && Storage->GetCurrentRecord;
}

static
VOID
ClearContexts(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    (VOID)Pipeline->SensorInterface->ClearContext(Pipeline);
    (VOID)Pipeline->EngineInterface->ClearContext(Pipeline);
    (VOID)Pipeline->StorageInterface->ClearContext(Pipeline);
}

static
VOID
TellChange(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ BOOLEAN Added)
{
    (VOID)CALL_OPTIONAL(Pipeline->EngineInterface, 3, RefreshCache, Pipeline);
    (VOID)CALL_OPTIONAL(Pipeline->StorageInterface, 4, NotifyDatabaseChange, Pipeline, Added);
}

static
HRESULT
OpenDatabase(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PPIPELINE_DATABASE Database)
{
    PWINBIO_STORAGE_INTERFACE Storage = Pipeline->StorageInterface;
    SIZE_T Index = 0;
    HRESULT Status;

    Status = Storage->OpenDatabase(Pipeline, &Database->Id, Database->Path, Database->Connection);
    if (SUCCEEDED(Status) || !Database->Create || !Storage->CreateDatabase)
        return Status;
    Status = CALL_OPTIONAL(Pipeline->EngineInterface, 1, QueryIndexVectorSize, Pipeline, &Index);
    if (FAILED(Status) && Status != E_NOTIMPL)
        return Status;
    return Storage->CreateDatabase(Pipeline, &Database->Id, WINBIO_TYPE_FINGERPRINT, &Database->Format, Database->Path,
                                   Database->Connection, Index, Database->InitialSize);
}

static
VOID
Detach(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ ULONG Attached)
{
    if (Attached > 3)
        (VOID)Pipeline->StorageInterface->CloseDatabase(Pipeline);
    if (Attached > 2)
        (VOID)Pipeline->StorageInterface->Detach(Pipeline);
    if (Attached > 1)
        (VOID)Pipeline->EngineInterface->Detach(Pipeline);
    if (Attached > 0)
        (VOID)Pipeline->SensorInterface->Detach(Pipeline);
}

static
VOID
Clean(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    (VOID)CALL_OPTIONAL(Pipeline->SensorInterface, 3, PipelineCleanup, Pipeline);
    (VOID)CALL_OPTIONAL(Pipeline->EngineInterface, 3, PipelineCleanup, Pipeline);
    (VOID)CALL_OPTIONAL(Pipeline->StorageInterface, 3, PipelineCleanup, Pipeline);
}

static
VOID
Deactivate(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    (VOID)CALL_OPTIONAL(Pipeline->SensorInterface, 3, Deactivate, Pipeline);
    (VOID)CALL_OPTIONAL(Pipeline->EngineInterface, 3, Deactivate, Pipeline);
    (VOID)CALL_OPTIONAL(Pipeline->StorageInterface, 3, Deactivate, Pipeline);
}

HRESULT
PipelineOpen(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PPIPELINE_DATABASE Database,
    _In_ WINBIO_SENSOR_MODE Mode)
{
    PWINBIO_SENSOR_INTERFACE Sensor = Pipeline->SensorInterface;
    PWINBIO_ENGINE_INTERFACE Engine = Pipeline->EngineInterface;
    PWINBIO_STORAGE_INTERFACE Storage = Pipeline->StorageInterface;
    ULONG Attached = 0;
    HRESULT Status;

    if (!IsComplete(Pipeline))
        return E_NOTIMPL;
    Pipeline->EngineHandle = Pipeline->StorageHandle = INVALID_HANDLE_VALUE;
    Pipeline->SensorContext = NULL;
    Pipeline->EngineContext = NULL;
    Pipeline->StorageContext = NULL;

    Status = Sensor->Attach(Pipeline);
    if (SUCCEEDED(Status))
    {
        ++Attached;
        Status = Engine->Attach(Pipeline);
    }
    if (SUCCEEDED(Status))
    {
        ++Attached;
        Status = Storage->Attach(Pipeline);
    }
    if (SUCCEEDED(Status))
    {
        ++Attached;
        Status = OpenDatabase(Pipeline, Database);
    }
    if (FAILED(Status))
    {
        Detach(Pipeline, Attached);
        return Status;
    }
    ++Attached;

    Status = CALL_OPTIONAL(Engine, 3, PipelineInit, Pipeline);
    if (SUCCEEDED(Status))
        Status = CALL_OPTIONAL(Storage, 3, PipelineInit, Pipeline);
    if (SUCCEEDED(Status))
        Status = CALL_OPTIONAL(Sensor, 3, PipelineInit, Pipeline);
    if (SUCCEEDED(Status))
    {
        (VOID)CALL_OPTIONAL(Engine, 3, RefreshCache, Pipeline);
        Status = CALL_OPTIONAL(Storage, 3, Activate, Pipeline);
        if (SUCCEEDED(Status))
            Status = CALL_OPTIONAL(Engine, 3, Activate, Pipeline);
        if (SUCCEEDED(Status))
            Status = CALL_OPTIONAL(Sensor, 3, Activate, Pipeline);
        if (SUCCEEDED(Status))
        {
            Status = CALL_OPTIONAL(Sensor, 1, SetMode, Pipeline, Mode);
            if (Status == E_NOTIMPL)
                Status = S_OK;
        }
        if (FAILED(Status))
            Deactivate(Pipeline);
    }
    if (FAILED(Status))
    {
        Clean(Pipeline);
        Detach(Pipeline, Attached);
    }
    return Status;
}

VOID
PipelineClose(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    ClearContexts(Pipeline);
    Deactivate(Pipeline);
    Clean(Pipeline);
    Detach(Pipeline, 4);
}

HRESULT
PipelineStartCapture(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ WINBIO_BIR_PURPOSE Purpose,
    _Out_ LPOVERLAPPED *Overlapped)
{
    HRESULT Status;

    *Overlapped = NULL;
    if (Purpose != WINBIO_PURPOSE_ENROLL)
        ClearContexts(Pipeline);
    Status = Pipeline->SensorInterface->StartCapture(Pipeline, Purpose, Overlapped);
    return SUCCEEDED(Status) && (!*Overlapped || !(*Overlapped)->hEvent) ? WINBIO_E_DEVICE_FAILURE : Status;
}

/* TRUE if the operation can go on */
static
BOOLEAN
Accept(
    _In_ HRESULT Status,
    _In_ WINBIO_REJECT_DETAIL Reject,
    _Inout_ PCORE_SAMPLE Sample)
{
    if (Status == WINBIO_E_BAD_CAPTURE)
        Sample->Reject = Reject ? Reject : WINBIO_FP_POOR_QUALITY;
    else if (FAILED(Status))
        Sample->Error = Status;
    return SUCCEEDED(Status);
}

static
VOID
TakeMatch(
    _In_ const WINBIO_IDENTITY *Identity,
    _In_ UCHAR Finger,
    _In_reads_bytes_opt_(Size) const UCHAR *Payload,
    _In_ SIZE_T Size,
    _Inout_ PCORE_SAMPLE Sample)
{
    if (!ReadIdentity(Identity, &Sample->Owner))
        return;
    Sample->Finger = Finger;
    Sample->Marked = Payload && Size == STORE_MARK_SIZE;
    if (Sample->Marked)
        CopyMemory(Sample->Mark, Payload, STORE_MARK_SIZE);
}

static
VOID
Match(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_opt_ const WBIO_OWNER *Claim,
    _In_ UCHAR Finger,
    _Inout_ PCORE_SAMPLE Sample)
{
    PWINBIO_ENGINE_INTERFACE Engine = Pipeline->EngineInterface;
    SIZE_T PayloadSize = 0, HashSize = 0;
    PUCHAR Payload = NULL, Hash = NULL;
    WINBIO_REJECT_DETAIL Reject = 0;
    WINBIO_IDENTITY Identity;
    BOOLEAN Same = FALSE;
    HRESULT Status;

    if (Claim)
    {
        MakeIdentity(Claim, &Identity);
        Status = Engine->VerifyFeatureSet(Pipeline, &Identity, Finger, &Same, &Payload, &PayloadSize, &Hash, &HashSize, &Reject);
    }
    else
    {
        ZeroMemory(&Identity, sizeof(Identity));
        Status = Engine->IdentifyFeatureSet(Pipeline, &Identity, &Finger, &Payload, &PayloadSize, &Hash, &HashSize, &Reject);
        Same = Status == S_OK;
    }
    if (Status == WINBIO_E_UNKNOWN_ID || Status == WINBIO_E_NO_MATCH || Status == WINBIO_E_DATABASE_NO_RESULTS)
        return;
    if (Accept(Status, Reject, Sample) && Same)
        TakeMatch(&Identity, Finger, Payload, PayloadSize, Sample);
}

static
VOID
AddToEnrollment(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Inout_ PCORE_SAMPLE Sample)
{
    WINBIO_EXTENDED_ENROLLMENT_STATUS Progress = { 0 };
    WINBIO_REJECT_DETAIL Reject = 0;
    HRESULT Status;

    Status = Pipeline->EngineInterface->UpdateEnrollment(Pipeline, &Reject);
    if (!Accept(Status, Reject, Sample))
        return;
    Sample->Complete = Status != WINBIO_I_MORE_DATA;
    if (Sample->Complete)
        Sample->Percent = 100;
    else if (HAS(Pipeline->EngineInterface, 3, QueryExtendedEnrollmentStatus) &&
             SUCCEEDED(Pipeline->EngineInterface->QueryExtendedEnrollmentStatus(Pipeline, &Progress, sizeof(Progress))))
        Sample->Percent = min(Progress.PercentComplete, 100);
}

BOOLEAN
PipelineFinishCapture(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ CORE_OPERATION Operation,
    _In_ WINBIO_BIR_PURPOSE Purpose,
    _In_ const WBIO_OWNER *Claim,
    _In_ UCHAR Finger,
    _Out_ PCORE_SAMPLE Sample,
    _Out_ PBOOLEAN Lost)
{
    PWINBIO_SENSOR_INTERFACE Sensor = Pipeline->SensorInterface;
    WINBIO_REJECT_DETAIL Reject = 0;
    HRESULT Status;

    ZeroMemory(Sample, sizeof(*Sample));
    *Lost = FALSE;
    Status = Sensor->FinishCapture(Pipeline, &Reject);
    if (Status == WINBIO_E_CANCELED || Status == WINBIO_E_CAPTURE_ABORTED)
        return FALSE;
    if (!Accept(Status, Reject, Sample))
    {
        *Lost = FAILED(Sample->Error) && Status != WINBIO_E_DEVICE_BUSY;
        return TRUE;
    }
    if (Operation == CoreLocate)
        return TRUE;
    Reject = 0;
    Status = Sensor->PushDataToEngine(Pipeline, Purpose, WINBIO_DATA_FLAG_RAW, &Reject);
    if (!Accept(Status, Reject, Sample))
        return TRUE;
    if (Operation == CoreEnroll)
        AddToEnrollment(Pipeline, Sample);
    else
    {
        Match(Pipeline, Operation == CoreVerify ? Claim : NULL, Finger, Sample);
        ClearContexts(Pipeline);
    }
    return TRUE;
}

HRESULT
PipelineBeginEnroll(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger)
{
    WINBIO_EXTENDED_ENROLLMENT_PARAMETERS Parameters = { sizeof(Parameters), Finger };
    PWINBIO_ENGINE_INTERFACE Engine = Pipeline->EngineInterface;
    WINBIO_IDENTITY Identity;
    HRESULT Status;

    MakeIdentity(Owner, &Identity);
    (VOID)Pipeline->StorageInterface->QueryBySubject(Pipeline, &Identity, Finger);
    ClearContexts(Pipeline);
    Status = Engine->CreateEnrollment(Pipeline);
    if (FAILED(Status))
        return Status;
    Status = CALL_OPTIONAL(Engine, 3, SetEnrollmentParameters, Pipeline, &Parameters);
    if (SUCCEEDED(Status) || Status == E_NOTIMPL)
        return S_OK;
    (VOID)PipelineDiscardEnroll(Pipeline);
    return Status;
}

/* The same finger of the same account may take the place of the old one */
static
HRESULT
CheckOther(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger)
{
    PWINBIO_ENGINE_INTERFACE Engine = Pipeline->EngineInterface;
    WINBIO_BIOMETRIC_SUBTYPE Other = WINBIO_SUBTYPE_NO_INFORMATION;
    WINBIO_IDENTITY Identity = { 0 };
    BOOLEAN Duplicate = FALSE;
    WBIO_OWNER Known;
    HRESULT Status;

    Status = CALL_OPTIONAL(Engine, 1, CheckForDuplicate, Pipeline, &Identity, &Other, &Duplicate);
    if (Status == E_NOTIMPL)
        return S_OK;
    if (FAILED(Status) || !Duplicate)
        return Status;
    return ReadIdentity(&Identity, &Known) && StoreSameOwner(&Known, Owner) && Other == Finger ? S_OK : WINBIO_E_DUPLICATE_TEMPLATE;
}

HRESULT
PipelineCommitEnroll(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger,
    _In_reads_bytes_(STORE_MARK_SIZE) const UCHAR *Mark,
    _Out_ PBOOLEAN New)
{
    PWINBIO_ENGINE_INTERFACE Engine = Pipeline->EngineInterface;
    UCHAR Payload[STORE_MARK_SIZE];
    WINBIO_IDENTITY Identity;
    HRESULT Status;

    *New = FALSE;
    CopyMemory(Payload, Mark, sizeof(Payload));
    MakeIdentity(Owner, &Identity);
    Status = CheckOther(Pipeline, Owner, Finger);
    if (SUCCEEDED(Status))
    {
        Status = Engine->CommitEnrollment(Pipeline, &Identity, Finger, Payload, sizeof(Payload));
        *New = SUCCEEDED(Status);
    }
    if (Status == WINBIO_E_DUPLICATE_ENROLLMENT)
    {
        Status = Pipeline->StorageInterface->DeleteRecord(Pipeline, &Identity, Finger);
        if (SUCCEEDED(Status))
        {
            TellChange(Pipeline, FALSE);
            Status = Engine->CommitEnrollment(Pipeline, &Identity, Finger, Payload, sizeof(Payload));
        }
    }
    if (FAILED(Status))
        (VOID)Engine->DiscardEnrollment(Pipeline);
    else
        TellChange(Pipeline, TRUE);
    ClearContexts(Pipeline);
    return Status;
}

HRESULT
PipelineDiscardEnroll(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = Pipeline->EngineInterface->DiscardEnrollment(Pipeline);

    ClearContexts(Pipeline);
    return Status;
}

HRESULT
PipelineList(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWBIO_STORE Store)
{
    PWINBIO_STORAGE_INTERFACE Storage = Pipeline->StorageInterface;
    WINBIO_IDENTITY Everyone = { WINBIO_ID_TYPE_WILDCARD };
    WINBIO_STORAGE_RECORD Found;
    PWBIO_RECORD Record;
    HRESULT Status;

    ZeroMemory(Store, sizeof(*Store));
    Everyone.Value.Wildcard = WINBIO_IDENTITY_WILDCARD;
    Status = Storage->QueryBySubject(Pipeline, &Everyone, WINBIO_SUBTYPE_ANY);
    if (SUCCEEDED(Status))
        Status = Storage->FirstRecord(Pipeline);
    while (SUCCEEDED(Status) && Store->Count < STORE_LIMIT)
    {
        ZeroMemory(&Found, sizeof(Found));
        Status = Storage->GetCurrentRecord(Pipeline, &Found);
        if (FAILED(Status))
            break;
        Record = &Store->Records[Store->Count];
        if (Found.Identity && ReadIdentity(Found.Identity, &Record->Owner))
        {
            Record->Finger = Found.SubFactor;
            Record->Marked = Found.PayloadBlob && Found.PayloadBlobSize == STORE_MARK_SIZE;
            if (Record->Marked)
                CopyMemory(Record->Mark, Found.PayloadBlob, STORE_MARK_SIZE);
            ++Store->Count;
        }
        Status = Storage->NextRecord(Pipeline);
    }
    (VOID)Storage->ClearContext(Pipeline);
    return Status == WINBIO_E_DATABASE_NO_RESULTS || Status == WINBIO_E_DATABASE_NO_MORE_RECORDS ? S_OK : Status;
}

HRESULT
PipelineDelete(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger)
{
    WINBIO_IDENTITY Identity;
    HRESULT Status;

    MakeIdentity(Owner, &Identity);
    Status = Pipeline->StorageInterface->DeleteRecord(Pipeline, &Identity, Finger);
    if (SUCCEEDED(Status))
        TellChange(Pipeline, FALSE);
    ClearContexts(Pipeline);
    return Status;
}
