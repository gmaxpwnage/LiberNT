/*
 * PROJECT:     LiberNT Windows Biometric Framework client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sessions and the calls that run in them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "winbiop.h"
#include <ndk/rtlfuncs.h>

#define WINDOW_SLICE                250
#define MANUAL_SLICE                5000
#define LOCK_SLICE                  100

typedef struct _SESSION
{
    LIST_ENTRY Link;
    ULONG Handle;
    ULONG References;
    OPEN_PARAMETERS Parameters;
    WBIO_SESSION Service;
    HANDLE Idle;
    LIST_ENTRY Queue;
    DWORD Worker;
    ULONG CancelCount;
    ULONGLONG Sequence;
    WINBIO_EXTENDED_ENROLLMENT_STATUS Enrollment;
} SESSION, *PSESSION;

static SRWLOCK Lock = SRWLOCK_INIT;
static LIST_ENTRY Sessions = { &Sessions, &Sessions };
static ULONG LastHandle;
static BOOLEAN ManualFocus;

PVOID
Allocate(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
SetManualFocus(
    _In_ BOOLEAN Focus)
{
    ManualFocus = Focus;
}

/* The program with the active window gets the touches */
static
WBIO_FOCUS
GetFocusKind(VOID)
{
    HWND Window = GetForegroundWindow();
    DWORD Process = 0;

    if (ManualFocus)
        return WbioManualFocus;
    if (!Window)
        return WbioNoFocus;
    GetWindowThreadProcessId(Window, &Process);
    return Process == GetCurrentProcessId() || Window == GetConsoleWindow() ? WbioWindowFocus : WbioNoFocus;
}

static
PSESSION
Reference(
    _In_ ULONG Handle,
    _In_ BOOLEAN Framework)
{
    PSESSION Session = NULL, Candidate;
    PLIST_ENTRY Entry;

    AcquireSRWLockExclusive(&Lock);
    for (Entry = Sessions.Flink; Entry != &Sessions; Entry = Entry->Flink)
    {
        Candidate = CONTAINING_RECORD(Entry, SESSION, Link);
        if (Candidate->Handle == Handle && Candidate->Parameters.Framework == Framework)
        {
            Session = Candidate;
            ++Session->References;
            break;
        }
    }
    ReleaseSRWLockExclusive(&Lock);
    return Session;
}

static
VOID
Dereference(
    _In_ PSESSION Session)
{
    BOOLEAN Last;
    HRESULT Status;

    AcquireSRWLockExclusive(&Lock);
    Last = !--Session->References;
    ReleaseSRWLockExclusive(&Lock);
    if (!Last)
        return;
    if (Session->Service)
    {
        WBIO_CALL(Status, WbioCloseSession(&Session->Service));
        if (FAILED(Status))
            RpcSsDestroyClientContext(&Session->Service);
    }
    CloseHandle(Session->Idle);
    HeapFree(GetProcessHeap(), 0, Session);
}

static
BOOLEAN
IsAsynchronous(
    _In_ const SESSION *Session)
{
    return Session->Parameters.Method != WINBIO_ASYNC_NOTIFY_NONE;
}

static
BOOLEAN
IsCancelled(
    _In_ const SESSION *Session,
    _In_ const REQUEST *Request)
{
    return ReadULongAcquire(&Session->CancelCount) != Request->CancelCount;
}

static
HRESULT
WaitForTouch(
    _In_ PSESSION Session,
    _In_ const REQUEST *Request,
    _In_ WBIO_OPERATION Operation,
    _In_ WBIO_SID *Claim,
    _Out_ WBIO_TOUCH *Touch)
{
    HRESULT Status, Ignored;

    ZeroMemory(Touch, sizeof(*Touch));
    if (IsCancelled(Session, Request))
        return WINBIO_E_CANCELED;
    WBIO_CALL(Status, WbioStart(Session->Service, Operation, GetFocusKind(), Claim, Request->SubFactor));
    if (FAILED(Status))
        return Status;
    do
    {
        if (IsCancelled(Session, Request))
        {
            WBIO_CALL(Ignored, WbioCancel(Session->Service));
            UNREFERENCED_PARAMETER(Ignored);
        }
        WBIO_CALL(Status, WbioWait(Session->Service, GetFocusKind(), ManualFocus ? MANUAL_SLICE : WINDOW_SLICE, Touch));
    } while (Status == S_FALSE);
    return FAILED(Status) ? Status : Touch->Status;
}

static
HRESULT
LockUnit(
    _In_ PSESSION Session,
    _In_ const REQUEST *Request)
{
    HRESULT Status;

    for (;;)
    {
        WBIO_CALL(Status, WbioLock(Session->Service));
        if (Status != S_FALSE)
            return Status;
        if (IsCancelled(Session, Request))
            return WINBIO_E_CANCELED;
        Sleep(LOCK_SLICE);
    }
}

static
HRESULT
ConnectSession(
    _In_ PSESSION Session)
{
    RPC_BINDING_HANDLE Binding;
    HRESULT Status;

    if (Session->Parameters.Framework)
        return S_OK;
    if (GetSystemMetrics(SM_REMOTESESSION))
        return WINBIO_E_NOT_ACTIVE_CONSOLE;
    Status = WbioConnect(&Binding);
    if (FAILED(Status))
        return Status;
    WBIO_CALL(Status, WbioOpenSession(Binding, &Session->Service));
    RpcBindingFree(&Binding);
    return Status;
}

/* What a program may ask about its enrollment between two touches */
static
VOID
NoteEnrollment(
    _Inout_ PSESSION Session,
    _In_ HRESULT Status,
    _In_opt_ const WBIO_TOUCH *Touch)
{
    PWINBIO_EXTENDED_ENROLLMENT_STATUS Enrollment = &Session->Enrollment;

    AcquireSRWLockExclusive(&Lock);
    if (!Touch)
    {
        ZeroMemory(Enrollment, sizeof(*Enrollment));
        Enrollment->TemplateStatus = Status;
    }
    else if (Enrollment->Factor)
    {
        Enrollment->TemplateStatus = Status;
        Enrollment->RejectDetail = Touch->Reject;
        if (Status == S_OK || Status == WINBIO_I_MORE_DATA)
        {
            Enrollment->PercentComplete = Touch->Percent;
            ++Enrollment->Specific.Fingerprint.GeneralSamples;
        }
    }
    ReleaseSRWLockExclusive(&Lock);
}

static
HRESULT
RunTouch(
    _In_ PSESSION Session,
    _In_ const REQUEST *Request,
    _Inout_ PWINBIO_ASYNC_RESULT Result)
{
    WBIO_OPERATION Operation;
    WBIO_SID Claim = { 0 };
    WBIO_TOUCH Touch;
    HRESULT Status;

    Result->UnitId = WBIO_UNIT;
    switch (Request->Operation)
    {
        case WINBIO_OPERATION_VERIFY:
            Operation = WbioVerify;
            if (!ReadIdentity(&Request->Identity, &Claim))
                return E_INVALIDARG;
            break;

        case WINBIO_OPERATION_IDENTIFY:
            Operation = WbioIdentify;
            break;

        case WINBIO_OPERATION_ENROLL_CAPTURE:
            Operation = WbioEnrollCapture;
            break;

        default:
            Operation = WbioLocate;
    }
    Status = WaitForTouch(Session, Request, Operation, &Claim, &Touch);
    switch (Request->Operation)
    {
        case WINBIO_OPERATION_VERIFY:
            Result->Parameters.Verify.Match = Touch.Match != 0;
            Result->Parameters.Verify.RejectDetail = Touch.Reject;
            break;

        case WINBIO_OPERATION_IDENTIFY:
            WriteIdentity(&Touch.Owner, &Result->Parameters.Identify.Identity);
            Result->Parameters.Identify.SubFactor = Touch.Finger;
            Result->Parameters.Identify.RejectDetail = Touch.Reject;
            break;

        case WINBIO_OPERATION_ENROLL_CAPTURE:
            Result->Parameters.EnrollCapture.RejectDetail = Touch.Reject;
            NoteEnrollment(Session, Status, &Touch);
            break;
    }
    return Status;
}

static
HRESULT
RunOther(
    _In_ PSESSION Session,
    _In_ const REQUEST *Request,
    _Inout_ PWINBIO_ASYNC_RESULT Result)
{
    BYTE Fingers[WBIO_MAX_FINGERS] = { 0 }, New = FALSE;
    WBIO_SID Owner = { 0 };
    DWORD Count = 0;
    HRESULT Status;

    Result->UnitId = WBIO_UNIT;
    switch (Request->Operation)
    {
        case WINBIO_OPERATION_ENROLL_BEGIN:
            Result->Parameters.EnrollBegin.SubFactor = Request->SubFactor;
            WBIO_CALL(Status, WbioEnrollBegin(Session->Service, Request->SubFactor));
            if (FAILED(Status))
                return Status;
            NoteEnrollment(Session, WINBIO_I_MORE_DATA, NULL);
            AcquireSRWLockExclusive(&Lock);
            Session->Enrollment.Factor = WINBIO_TYPE_FINGERPRINT;
            Session->Enrollment.SubFactor = Request->SubFactor;
            ReleaseSRWLockExclusive(&Lock);
            return Status;

        case WINBIO_OPERATION_ENROLL_COMMIT:
            WBIO_CALL(Status, WbioEnrollCommit(Session->Service, &Owner, &New));
            WriteIdentity(&Owner, &Result->Parameters.EnrollCommit.Identity);
            Result->Parameters.EnrollCommit.IsNewTemplate = New != 0;
            NoteEnrollment(Session, WINBIO_E_INVALID_OPERATION, NULL);
            return Status;

        case WINBIO_OPERATION_ENROLL_DISCARD:
            WBIO_CALL(Status, WbioEnrollDiscard(Session->Service));
            NoteEnrollment(Session, WINBIO_E_INVALID_OPERATION, NULL);
            return Status;

        case WINBIO_OPERATION_GET_PROPERTY:
            Result->Parameters.GetProperty.PropertyType = Request->PropertyType;
            Result->Parameters.GetProperty.PropertyId = Request->PropertyId;
            Result->Parameters.GetProperty.PropertyBuffer = Result + 1;
            Result->Parameters.GetProperty.PropertyBufferSize = sizeof(Session->Enrollment);
            AcquireSRWLockShared(&Lock);
            CopyMemory(Result + 1, &Session->Enrollment, sizeof(Session->Enrollment));
            ReleaseSRWLockShared(&Lock);
            return S_OK;

        case WINBIO_OPERATION_ENUM_ENROLLMENTS:
            Result->Parameters.EnumEnrollments.Identity = Request->Identity;
            if (!ReadIdentity(&Request->Identity, &Owner))
                return E_INVALIDARG;
            WBIO_CALL(Status, WbioEnumerate(Session->Service, &Owner, Fingers, &Count));
            if (SUCCEEDED(Status))
            {
                Result->Parameters.EnumEnrollments.SubFactorCount = min(Count, WBIO_MAX_FINGERS);
                Result->Parameters.EnumEnrollments.SubFactorArray = (WINBIO_BIOMETRIC_SUBTYPE *)(Result + 1);
                CopyMemory(Result + 1, Fingers, min(Count, WBIO_MAX_FINGERS));
            }
            return Status;

        case WINBIO_OPERATION_DELETE_TEMPLATE:
            Result->Parameters.DeleteTemplate.Identity = Request->Identity;
            Result->Parameters.DeleteTemplate.SubFactor = Request->SubFactor;
            if (!ReadIdentity(&Request->Identity, &Owner) && Request->Identity.Type != WINBIO_ID_TYPE_WILDCARD)
                return E_INVALIDARG;
            WBIO_CALL(Status, WbioDelete(Session->Service, &Owner, Request->SubFactor));
            return Status;

        case WINBIO_OPERATION_LOCK_UNIT:
            return LockUnit(Session, Request);

        case WINBIO_OPERATION_UNLOCK_UNIT:
            WBIO_CALL(Status, WbioUnlock(Session->Service));
            return Status;

        /* The sensor never gives images away */
        case WINBIO_OPERATION_CAPTURE_SAMPLE:
            return Session->Parameters.Raw ? WINBIO_E_INVALID_OPERATION : E_ACCESSDENIED;

        case WINBIO_OPERATION_OPEN:
        case WINBIO_OPERATION_OPEN_FRAMEWORK:
            Result->UnitId = 0;
            return ConnectSession(Session);

        case WINBIO_OPERATION_CLOSE:
        case WINBIO_OPERATION_CLOSE_FRAMEWORK:
            Result->UnitId = 0;
            return S_OK;
    }
    return E_NOTIMPL;
}

static
PWINBIO_ASYNC_RESULT
RunEnumeration(
    _In_ const REQUEST *Request)
{
    PWINBIO_ASYNC_RESULT Result;
    PUCHAR Memory;
    HRESULT Status;
    SIZE_T Count;

    Status = Enumerate(Request->Operation, Request->Factor, sizeof(*Result), &Memory, &Count);
    if (!Memory)
        Memory = Allocate(sizeof(*Result));
    Result = (PWINBIO_ASYNC_RESULT)Memory;
    if (!Result)
        return NULL;
    Result->ApiStatus = Status;
    if (!Count)
        return Result;
    if (Request->Operation == WINBIO_OPERATION_ENUM_SERVICE_PROVIDERS)
    {
        Result->Parameters.EnumServiceProviders.BspCount = Count;
        Result->Parameters.EnumServiceProviders.BspSchemaArray = (WINBIO_BSP_SCHEMA *)(Result + 1);
    }
    else if (Request->Operation == WINBIO_OPERATION_ENUM_BIOMETRIC_UNITS)
    {
        Result->Parameters.EnumBiometricUnits.UnitCount = Count;
        Result->Parameters.EnumBiometricUnits.UnitSchemaArray = (WINBIO_UNIT_SCHEMA *)(Result + 1);
    }
    else
    {
        Result->Parameters.EnumDatabases.StorageCount = Count;
        Result->Parameters.EnumDatabases.StorageSchemaArray = (WINBIO_STORAGE_SCHEMA *)(Result + 1);
    }
    return Result;
}

static
PWINBIO_ASYNC_RESULT
Run(
    _In_ PSESSION Session,
    _In_ const REQUEST *Request)
{
    PWINBIO_ASYNC_RESULT Result;

    switch (Request->Operation)
    {
        case WINBIO_OPERATION_ENUM_SERVICE_PROVIDERS:
        case WINBIO_OPERATION_ENUM_BIOMETRIC_UNITS:
        case WINBIO_OPERATION_ENUM_DATABASES:
            Result = RunEnumeration(Request);
            break;

        default:
            Result = Allocate(sizeof(*Result) + max(WBIO_MAX_FINGERS, sizeof(WINBIO_EXTENDED_ENROLLMENT_STATUS)));
            if (!Result)
                break;
            if (FAILED(Request->Refusal))
            {
                Result->ApiStatus = Request->Refusal;
                Result->UnitId = WBIO_UNIT;
            }
            else if (Request->Operation == WINBIO_OPERATION_VERIFY || Request->Operation == WINBIO_OPERATION_IDENTIFY ||
                     Request->Operation == WINBIO_OPERATION_LOCATE_SENSOR || Request->Operation == WINBIO_OPERATION_ENROLL_CAPTURE)
                Result->ApiStatus = RunTouch(Session, Request, Result);
            else
                Result->ApiStatus = RunOther(Session, Request, Result);
    }
    if (!Result)
        return NULL;
    Result->Operation = Request->Operation;
    Result->SequenceNumber = Request->Sequence;
    Result->TimeStamp = Request->Time;
    Result->UserData = Session->Parameters.UserData;
    Result->SessionHandle = Session->Handle;
    if (Request->Operation == WINBIO_OPERATION_CLOSE || Request->Operation == WINBIO_OPERATION_CLOSE_FRAMEWORK ||
        (FAILED(Result->ApiStatus) && (Request->Operation == WINBIO_OPERATION_OPEN || Request->Operation == WINBIO_OPERATION_OPEN_FRAMEWORK)))
        Result->SessionHandle = 0;
    return Result;
}

static
VOID
CallLegacy(
    _In_ const REQUEST *Request,
    _In_ PWINBIO_ASYNC_RESULT Result)
{
    HRESULT Status = Result->ApiStatus;
    PVOID Context = Request->Context;

    switch (Request->Operation)
    {
        case WINBIO_OPERATION_VERIFY:
            Request->Callback.Verify(Context, Status, Result->UnitId, Result->Parameters.Verify.Match, Result->Parameters.Verify.RejectDetail);
            break;

        case WINBIO_OPERATION_IDENTIFY:
            Request->Callback.Identify(Context, Status, Result->UnitId, &Result->Parameters.Identify.Identity,
                                       Result->Parameters.Identify.SubFactor, Result->Parameters.Identify.RejectDetail);
            break;

        case WINBIO_OPERATION_LOCATE_SENSOR:
            Request->Callback.Locate(Context, Status, Result->UnitId);
            break;

        case WINBIO_OPERATION_ENROLL_CAPTURE:
            Request->Callback.EnrollCapture(Context, Status, Result->Parameters.EnrollCapture.RejectDetail);
            break;

        case WINBIO_OPERATION_CAPTURE_SAMPLE:
            Request->Callback.Capture(Context, Status, Result->UnitId, NULL, 0, 0);
            break;
    }
}

static
VOID
Remove(
    _In_ PSESSION Session)
{
    BOOLEAN Listed;

    AcquireSRWLockExclusive(&Lock);
    Listed = Session->Link.Flink != NULL;
    if (Listed)
    {
        RemoveEntryList(&Session->Link);
        Session->Link.Flink = NULL;
    }
    ReleaseSRWLockExclusive(&Lock);
    if (Listed)
        Dereference(Session);
}

static
VOID
Deliver(
    _In_ PSESSION Session,
    _In_ const REQUEST *Request,
    _In_ PWINBIO_ASYNC_RESULT Result)
{
    const OPEN_PARAMETERS *Parameters = &Session->Parameters;

    if (Parameters->Method == WINBIO_ASYNC_NOTIFY_CALLBACK)
        Parameters->Callback(Result);
    else if (Parameters->Method == WINBIO_ASYNC_NOTIFY_NONE)
    {
        CallLegacy(Request, Result);
        HeapFree(GetProcessHeap(), 0, Result);
    }
    else if (!PostMessageW(Parameters->Window, Parameters->Message, 0, (LPARAM)Result))
        HeapFree(GetProcessHeap(), 0, Result);
}

static
DWORD
WINAPI
WorkerThread(
    _In_ PVOID Parameter)
{
    PSESSION Session = Parameter;
    PWINBIO_ASYNC_RESULT Result;
    HMODULE Module = NULL;
    PREQUEST Request;
    BOOLEAN Failed;

    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (PCWSTR)WorkerThread, &Module);
    for (;;)
    {
        AcquireSRWLockExclusive(&Lock);
        if (IsListEmpty(&Session->Queue))
            break;
        Session->Worker = GetCurrentThreadId();
        Request = CONTAINING_RECORD(RemoveHeadList(&Session->Queue), REQUEST, Link);
        ReleaseSRWLockExclusive(&Lock);
        Result = Run(Session, Request);
        Failed = (Request->Operation == WINBIO_OPERATION_OPEN || Request->Operation == WINBIO_OPERATION_OPEN_FRAMEWORK) &&
                 (!Result || FAILED(Result->ApiStatus));
        if (Result)
            Deliver(Session, Request, Result);
        if (Failed)
            Remove(Session);
        HeapFree(GetProcessHeap(), 0, Request);
    }
    Session->Worker = 0;
    SetEvent(Session->Idle);
    ReleaseSRWLockExclusive(&Lock);
    Dereference(Session);
    if (Module)
        FreeLibraryAndExitThread(Module, 0);
    return 0;
}

static
VOID
Stamp(
    _Inout_ PSESSION Session,
    _Inout_ PREQUEST Request)
{
    FILETIME Time;

    GetSystemTimeAsFileTime(&Time);
    Request->Time = (LONGLONG)Time.dwHighDateTime << 32 | Time.dwLowDateTime;
    Request->Sequence = ++Session->Sequence;
    Request->CancelCount = Session->CancelCount;
}

/* Closing takes the session out of the list first, so that its request is the last one */
static
HRESULT
Queue(
    _In_ PSESSION Session,
    _In_ const REQUEST *Original,
    _In_ BOOLEAN Close)
{
    HANDLE Thread = NULL;
    PREQUEST Request;
    BOOLEAN Start, Open;

    Request = Allocate(sizeof(*Request));
    if (!Request)
        return E_OUTOFMEMORY;
    *Request = *Original;
    AcquireSRWLockExclusive(&Lock);
    Open = Session->Link.Flink != NULL;
    if (Open)
    {
        Start = WaitForSingleObject(Session->Idle, 0) == WAIT_OBJECT_0;
        if (Start)
            Thread = CreateThread(NULL, 0, WorkerThread, Session, CREATE_SUSPENDED, NULL);
        if (Start && !Thread)
        {
            ReleaseSRWLockExclusive(&Lock);
            HeapFree(GetProcessHeap(), 0, Request);
            return E_OUTOFMEMORY;
        }
        if (Close)
        {
            RemoveEntryList(&Session->Link);
            Session->Link.Flink = NULL;
            --Session->References;
        }
        Stamp(Session, Request);
        InsertTailList(&Session->Queue, &Request->Link);
        if (Start)
        {
            ++Session->References;
            ResetEvent(Session->Idle);
        }
    }
    ReleaseSRWLockExclusive(&Lock);
    if (!Open)
    {
        HeapFree(GetProcessHeap(), 0, Request);
        return E_HANDLE;
    }
    if (Thread)
    {
        ResumeThread(Thread);
        CloseHandle(Thread);
    }
    return S_OK;
}

HRESULT
SessionQueue(
    _In_ ULONG Handle,
    _In_ const REQUEST *Request)
{
    PSESSION Session = Reference(Handle, FALSE);
    HRESULT Status;

    if (!Session)
        return E_HANDLE;
    Status = IsAsynchronous(Session) ? WINBIO_E_INCORRECT_SESSION_TYPE : Queue(Session, Request, FALSE);
    Dereference(Session);
    return Status;
}

HRESULT
SessionCall(
    _In_ ULONG Handle,
    _In_ BOOLEAN Framework,
    _In_ const REQUEST *Request,
    _Outptr_result_maybenull_ PWINBIO_ASYNC_RESULT *Result)
{
    PSESSION Session = Reference(Handle, Framework);
    REQUEST Stamped = *Request;
    HRESULT Status;

    *Result = NULL;
    if (!Session)
        return E_HANDLE;
    if (IsAsynchronous(Session))
        Status = Queue(Session, Request, FALSE);
    else
    {
        AcquireSRWLockExclusive(&Lock);
        Stamp(Session, &Stamped);
        ReleaseSRWLockExclusive(&Lock);
        *Result = Run(Session, &Stamped);
        Status = *Result ? (*Result)->ApiStatus : E_OUTOFMEMORY;
    }
    Dereference(Session);
    return Status;
}

HRESULT
SessionOpen(
    _In_ const OPEN_PARAMETERS *Parameters,
    _In_ BOOLEAN Asynchronous,
    _Out_opt_ PULONG Handle)
{
    REQUEST Request = { .Operation = Parameters->Framework ? WINBIO_OPERATION_OPEN_FRAMEWORK : WINBIO_OPERATION_OPEN };
    PSESSION Session;
    HRESULT Status;

    if (Handle)
        *Handle = 0;
    Session = Allocate(sizeof(*Session));
    if (!Session)
        return E_OUTOFMEMORY;
    Session->Idle = CreateEventW(NULL, TRUE, TRUE, NULL);
    if (!Session->Idle)
    {
        HeapFree(GetProcessHeap(), 0, Session);
        return E_OUTOFMEMORY;
    }
    Session->Parameters = *Parameters;
    Session->Enrollment.TemplateStatus = WINBIO_E_INVALID_OPERATION;
    Session->References = 2;
    InitializeListHead(&Session->Queue);
    if (!Asynchronous)
    {
        Session->Sequence = 1;
        Status = ConnectSession(Session);
        if (FAILED(Status))
        {
            Session->References = 1;
            Dereference(Session);
            return Status;
        }
    }
    AcquireSRWLockExclusive(&Lock);
    if (!++LastHandle)
        ++LastHandle;
    Session->Handle = LastHandle;
    InsertTailList(&Sessions, &Session->Link);
    ReleaseSRWLockExclusive(&Lock);
    Status = Asynchronous ? Queue(Session, &Request, FALSE) : S_OK;
    if (FAILED(Status))
        Remove(Session);
    else if (!Asynchronous && Handle)
        *Handle = Session->Handle;
    Dereference(Session);
    return Status;
}

static
VOID
Cancel(
    _In_ PSESSION Session)
{
    HRESULT Status;

    AcquireSRWLockExclusive(&Lock);
    WriteULongRelease(&Session->CancelCount, Session->CancelCount + 1);
    ReleaseSRWLockExclusive(&Lock);
    if (!Session->Service)
        return;
    WBIO_CALL(Status, WbioCancel(Session->Service));
    UNREFERENCED_PARAMETER(Status);
}

HRESULT
SessionClose(
    _In_ ULONG Handle,
    _In_ BOOLEAN Framework)
{
    REQUEST Request = { .Operation = Framework ? WINBIO_OPERATION_CLOSE_FRAMEWORK : WINBIO_OPERATION_CLOSE };
    PSESSION Session = Reference(Handle, Framework);
    HRESULT Status = S_OK;

    if (!Session)
        return E_HANDLE;
    Cancel(Session);
    if (IsAsynchronous(Session))
        Status = Queue(Session, &Request, TRUE);
    else
    {
        Remove(Session);
        if (Session->Worker != GetCurrentThreadId())
            WaitForSingleObject(Session->Idle, INFINITE);
    }
    Dereference(Session);
    return Status;
}

HRESULT
SessionWait(
    _In_ ULONG Handle)
{
    PSESSION Session = Reference(Handle, FALSE);
    HRESULT Status = S_OK;

    if (!Session)
        return E_HANDLE;
    if (Session->Worker == GetCurrentThreadId())
        Status = WINBIO_E_DEADLOCK_DETECTED;
    else
        WaitForSingleObject(Session->Idle, INFINITE);
    Dereference(Session);
    return Status;
}

HRESULT
SessionCancel(
    _In_ ULONG Handle)
{
    PSESSION Session = Reference(Handle, FALSE);

    if (!Session)
        return E_HANDLE;
    Cancel(Session);
    Dereference(Session);
    return S_OK;
}
