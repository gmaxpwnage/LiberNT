/*
 * PROJECT:     LiberNT Windows Biometric Framework client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Functions that work in a session
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "winbiop.h"

/* Runs a call whose only result is its status */
static
HRESULT
Simple(
    _In_ WINBIO_SESSION_HANDLE Handle,
    _In_ const REQUEST *Request)
{
    PWINBIO_ASYNC_RESULT Result;
    HRESULT Status;

    Status = SessionCall(Handle, FALSE, Request, &Result);
    if (Result)
        WinBioFree(Result);
    return Status;
}

static
HRESULT
CheckOpen(
    _In_ WINBIO_BIOMETRIC_TYPE Factor,
    _In_ WINBIO_POOL_TYPE Pool,
    _In_ WINBIO_SESSION_FLAGS Flags,
    _In_opt_ WINBIO_UNIT_ID *Units,
    _In_ SIZE_T UnitCount,
    _In_opt_ GUID *Database,
    _Out_ OPEN_PARAMETERS *Parameters)
{
    const WINBIO_SESSION_FLAGS Access = WINBIO_FLAG_RAW | WINBIO_FLAG_MAINTENANCE;
    UCHAR Administrators[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(Administrators);
    BOOL Member = FALSE;
    BOOLEAN Enabled;

    ZeroMemory(Parameters, sizeof(*Parameters));
    if (Factor & ~KNOWN_FACTORS)
        return E_INVALIDARG;
    if (!(Factor & WINBIO_TYPE_FINGERPRINT))
        return WINBIO_E_UNSUPPORTED_FACTOR;
    /* A sensor that keeps its fingers to itself cannot be handed to a program */
    if (Pool == WINBIO_POOL_PRIVATE)
        return WINBIO_E_SENSOR_UNAVAILABLE;
    if (Pool != WINBIO_POOL_SYSTEM || Flags & ~Access || Units || UnitCount || (Database && Database != WINBIO_DB_DEFAULT))
        return E_INVALIDARG;
    WinBioGetEnabledSetting(&Enabled, NULL);
    if (!Enabled)
        return WINBIO_E_DISABLED;
    if (Flags & Access && (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Administrators, &Size) ||
                           !CheckTokenMembership(NULL, Administrators, &Member) || !Member))
        return E_ACCESSDENIED;
    Parameters->Raw = (Flags & WINBIO_FLAG_RAW) != 0;
    return S_OK;
}

static
HRESULT
CheckNotification(
    _In_ WINBIO_ASYNC_NOTIFICATION_METHOD Method,
    _In_opt_ HWND Window,
    _In_ UINT Message,
    _In_opt_ PWINBIO_ASYNC_COMPLETION_CALLBACK Callback,
    _In_opt_ PVOID UserData,
    _Inout_ OPEN_PARAMETERS *Parameters)
{
    if (Method == WINBIO_ASYNC_NOTIFY_CALLBACK)
    {
        if (!Callback)
            return E_POINTER;
    }
    else if (Method != WINBIO_ASYNC_NOTIFY_MESSAGE || !Window || Window == HWND_BROADCAST || Message < WM_APP || Message > 0xBFFF)
        return E_INVALIDARG;
    Parameters->Method = Method;
    Parameters->Window = Window;
    Parameters->Message = Message;
    Parameters->Callback = Callback;
    Parameters->UserData = UserData;
    return S_OK;
}

HRESULT
WINAPI
WinBioOpenSession(
    _In_ WINBIO_BIOMETRIC_TYPE Factor,
    _In_ WINBIO_POOL_TYPE PoolType,
    _In_ WINBIO_SESSION_FLAGS Flags,
    _In_reads_opt_(UnitCount) WINBIO_UNIT_ID *UnitArray,
    _In_opt_ SIZE_T UnitCount,
    _In_opt_ GUID *DatabaseId,
    _Out_ WINBIO_SESSION_HANDLE *SessionHandle)
{
    OPEN_PARAMETERS Parameters;
    HRESULT Status;

    if (!SessionHandle)
        return E_POINTER;
    *SessionHandle = 0;
    Status = CheckOpen(Factor, PoolType, Flags, UnitArray, UnitCount, DatabaseId, &Parameters);
    return FAILED(Status) ? Status : SessionOpen(&Parameters, FALSE, SessionHandle);
}

HRESULT
WINAPI
WinBioAsyncOpenSession(
    _In_ WINBIO_BIOMETRIC_TYPE Factor,
    _In_ WINBIO_POOL_TYPE PoolType,
    _In_ WINBIO_SESSION_FLAGS Flags,
    _In_reads_opt_(UnitCount) WINBIO_UNIT_ID *UnitArray,
    _In_opt_ SIZE_T UnitCount,
    _In_opt_ GUID *DatabaseId,
    _In_ WINBIO_ASYNC_NOTIFICATION_METHOD NotificationMethod,
    _In_opt_ HWND TargetWindow,
    _In_opt_ UINT MessageCode,
    _In_opt_ PWINBIO_ASYNC_COMPLETION_CALLBACK CallbackRoutine,
    _In_opt_ PVOID UserData,
    _In_ BOOL AsynchronousOpen,
    _Out_opt_ WINBIO_SESSION_HANDLE *SessionHandle)
{
    OPEN_PARAMETERS Parameters;
    HRESULT Status;

    if (SessionHandle)
        *SessionHandle = 0;
    else if (!AsynchronousOpen)
        return E_POINTER;
    Status = CheckOpen(Factor, PoolType, Flags, UnitArray, UnitCount, DatabaseId, &Parameters);
    if (SUCCEEDED(Status))
        Status = CheckNotification(NotificationMethod, TargetWindow, MessageCode, CallbackRoutine, UserData, &Parameters);
    return FAILED(Status) ? Status : SessionOpen(&Parameters, AsynchronousOpen != FALSE, SessionHandle);
}

HRESULT
WINAPI
WinBioAsyncOpenFramework(
    _In_ WINBIO_ASYNC_NOTIFICATION_METHOD NotificationMethod,
    _In_opt_ HWND TargetWindow,
    _In_opt_ UINT MessageCode,
    _In_opt_ PWINBIO_ASYNC_COMPLETION_CALLBACK CallbackRoutine,
    _In_opt_ PVOID UserData,
    _In_ BOOL AsynchronousOpen,
    _Out_opt_ WINBIO_FRAMEWORK_HANDLE *FrameworkHandle)
{
    OPEN_PARAMETERS Parameters = { TRUE };
    HRESULT Status;

    if (FrameworkHandle)
        *FrameworkHandle = 0;
    else if (!AsynchronousOpen)
        return E_POINTER;
    Status = CheckNotification(NotificationMethod, TargetWindow, MessageCode, CallbackRoutine, UserData, &Parameters);
    return FAILED(Status) ? Status : SessionOpen(&Parameters, AsynchronousOpen != FALSE, FrameworkHandle);
}

HRESULT
WINAPI
WinBioCloseSession(
    _In_ WINBIO_SESSION_HANDLE SessionHandle)
{
    return SessionClose(SessionHandle, FALSE);
}

HRESULT
WINAPI
WinBioCloseFramework(
    _In_ WINBIO_FRAMEWORK_HANDLE FrameworkHandle)
{
    return SessionClose(FrameworkHandle, TRUE);
}

HRESULT
WINAPI
WinBioWait(
    _In_ WINBIO_SESSION_HANDLE SessionHandle)
{
    return SessionWait(SessionHandle);
}

HRESULT
WINAPI
WinBioCancel(
    _In_ WINBIO_SESSION_HANDLE SessionHandle)
{
    return SessionCancel(SessionHandle);
}

HRESULT
WINAPI
WinBioFree(
    _In_ PVOID Address)
{
    if (!Address)
        return E_POINTER;
    HeapFree(GetProcessHeap(), 0, Address);
    return S_OK;
}

static
HRESULT
EnumerateNow(
    _In_ WINBIO_OPERATION_TYPE Operation,
    _In_ WINBIO_BIOMETRIC_TYPE Factor,
    _Outptr_result_maybenull_ PVOID *Array,
    _Out_ SIZE_T *Count)
{
    if (Array)
        *Array = NULL;
    if (Count)
        *Count = 0;
    if (!Array || !Count)
        return E_POINTER;
    return Enumerate(Operation, Factor, 0, (PUCHAR *)Array, Count);
}

HRESULT
WINAPI
WinBioEnumServiceProviders(
    _In_ WINBIO_BIOMETRIC_TYPE Factor,
    _Outptr_result_buffer_(*BspCount) WINBIO_BSP_SCHEMA **BspSchemaArray,
    _Out_ SIZE_T *BspCount)
{
    return EnumerateNow(WINBIO_OPERATION_ENUM_SERVICE_PROVIDERS, Factor, (PVOID *)BspSchemaArray, BspCount);
}

HRESULT
WINAPI
WinBioEnumBiometricUnits(
    _In_ WINBIO_BIOMETRIC_TYPE Factor,
    _Outptr_result_buffer_(*UnitCount) WINBIO_UNIT_SCHEMA **UnitSchemaArray,
    _Out_ SIZE_T *UnitCount)
{
    return EnumerateNow(WINBIO_OPERATION_ENUM_BIOMETRIC_UNITS, Factor, (PVOID *)UnitSchemaArray, UnitCount);
}

HRESULT
WINAPI
WinBioEnumDatabases(
    _In_ WINBIO_BIOMETRIC_TYPE Factor,
    _Outptr_result_buffer_(*StorageCount) WINBIO_STORAGE_SCHEMA **StorageSchemaArray,
    _Out_ SIZE_T *StorageCount)
{
    return EnumerateNow(WINBIO_OPERATION_ENUM_DATABASES, Factor, (PVOID *)StorageSchemaArray, StorageCount);
}

static
HRESULT
EnumerateLater(
    _In_ WINBIO_FRAMEWORK_HANDLE Handle,
    _In_ WINBIO_OPERATION_TYPE Operation,
    _In_ WINBIO_BIOMETRIC_TYPE Factor)
{
    REQUEST Request = { .Operation = Operation, .Factor = Factor };
    PWINBIO_ASYNC_RESULT Result;

    if (!Factor || Factor & ~KNOWN_FACTORS)
        return E_INVALIDARG;
    return SessionCall(Handle, TRUE, &Request, &Result);
}

HRESULT
WINAPI
WinBioAsyncEnumServiceProviders(
    _In_ WINBIO_FRAMEWORK_HANDLE FrameworkHandle,
    _In_ WINBIO_BIOMETRIC_TYPE Factor)
{
    return EnumerateLater(FrameworkHandle, WINBIO_OPERATION_ENUM_SERVICE_PROVIDERS, Factor);
}

HRESULT
WINAPI
WinBioAsyncEnumBiometricUnits(
    _In_ WINBIO_FRAMEWORK_HANDLE FrameworkHandle,
    _In_ WINBIO_BIOMETRIC_TYPE Factor)
{
    return EnumerateLater(FrameworkHandle, WINBIO_OPERATION_ENUM_BIOMETRIC_UNITS, Factor);
}

HRESULT
WINAPI
WinBioAsyncEnumDatabases(
    _In_ WINBIO_FRAMEWORK_HANDLE FrameworkHandle,
    _In_ WINBIO_BIOMETRIC_TYPE Factor)
{
    return EnumerateLater(FrameworkHandle, WINBIO_OPERATION_ENUM_DATABASES, Factor);
}

HRESULT
WINAPI
WinBioAsyncMonitorFrameworkChanges(
    _In_ WINBIO_FRAMEWORK_HANDLE FrameworkHandle,
    _In_ WINBIO_FRAMEWORK_CHANGE_TYPE ChangeTypes)
{
    UNREFERENCED_PARAMETER(FrameworkHandle);
    UNREFERENCED_PARAMETER(ChangeTypes);
    return E_NOTIMPL;
}

HRESULT
WINAPI
WinBioVerify(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_IDENTITY *Identity,
    _In_ WINBIO_BIOMETRIC_SUBTYPE SubFactor,
    _Out_opt_ WINBIO_UNIT_ID *UnitId,
    _Out_opt_ BOOLEAN *Match,
    _Out_opt_ WINBIO_REJECT_DETAIL *RejectDetail)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_VERIFY, .SubFactor = SubFactor };
    PWINBIO_ASYNC_RESULT Result;
    HRESULT Status;

    if (UnitId)
        *UnitId = 0;
    if (Match)
        *Match = FALSE;
    if (RejectDetail)
        *RejectDetail = 0;
    if (!Identity)
        return E_POINTER;
    if (SubFactor == WINBIO_SUBTYPE_NO_INFORMATION)
        return E_INVALIDARG;
    Request.Identity = *Identity;
    Status = SessionCall(SessionHandle, FALSE, &Request, &Result);
    if (!Result)
        return Status;
    if (UnitId)
        *UnitId = Result->UnitId;
    if (Match)
        *Match = Result->Parameters.Verify.Match;
    if (RejectDetail)
        *RejectDetail = Result->Parameters.Verify.RejectDetail;
    WinBioFree(Result);
    return Status;
}

HRESULT
WINAPI
WinBioVerifyWithCallback(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_IDENTITY *Identity,
    _In_ WINBIO_BIOMETRIC_SUBTYPE SubFactor,
    _In_ PWINBIO_VERIFY_CALLBACK VerifyCallback,
    _In_opt_ PVOID VerifyCallbackContext)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_VERIFY, .SubFactor = SubFactor, .Context = VerifyCallbackContext };

    if (!Identity || !VerifyCallback)
        return E_POINTER;
    if (SubFactor == WINBIO_SUBTYPE_NO_INFORMATION)
        return E_INVALIDARG;
    Request.Identity = *Identity;
    Request.Callback.Verify = VerifyCallback;
    return SessionQueue(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioIdentify(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _Out_opt_ WINBIO_UNIT_ID *UnitId,
    _Out_opt_ WINBIO_IDENTITY *Identity,
    _Out_opt_ WINBIO_BIOMETRIC_SUBTYPE *SubFactor,
    _Out_opt_ WINBIO_REJECT_DETAIL *RejectDetail)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_IDENTIFY };
    PWINBIO_ASYNC_RESULT Result;
    HRESULT Status;

    if (UnitId)
        *UnitId = 0;
    if (Identity)
        ZeroMemory(Identity, sizeof(*Identity));
    if (SubFactor)
        *SubFactor = WINBIO_SUBTYPE_NO_INFORMATION;
    if (RejectDetail)
        *RejectDetail = 0;
    Status = SessionCall(SessionHandle, FALSE, &Request, &Result);
    if (!Result)
        return Status;
    if (UnitId)
        *UnitId = Result->UnitId;
    if (Identity)
        *Identity = Result->Parameters.Identify.Identity;
    if (SubFactor)
        *SubFactor = Result->Parameters.Identify.SubFactor;
    if (RejectDetail)
        *RejectDetail = Result->Parameters.Identify.RejectDetail;
    WinBioFree(Result);
    return Status;
}

HRESULT
WINAPI
WinBioIdentifyWithCallback(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ PWINBIO_IDENTIFY_CALLBACK IdentifyCallback,
    _In_opt_ PVOID IdentifyCallbackContext)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_IDENTIFY, .Context = IdentifyCallbackContext };

    if (!IdentifyCallback)
        return E_POINTER;
    Request.Callback.Identify = IdentifyCallback;
    return SessionQueue(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioLocateSensor(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _Out_opt_ WINBIO_UNIT_ID *UnitId)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_LOCATE_SENSOR };
    PWINBIO_ASYNC_RESULT Result;
    HRESULT Status;

    if (UnitId)
        *UnitId = 0;
    Status = SessionCall(SessionHandle, FALSE, &Request, &Result);
    if (!Result)
        return Status;
    if (UnitId && SUCCEEDED(Status))
        *UnitId = Result->UnitId;
    WinBioFree(Result);
    return Status;
}

HRESULT
WINAPI
WinBioLocateSensorWithCallback(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ PWINBIO_LOCATE_SENSOR_CALLBACK LocateCallback,
    _In_opt_ PVOID LocateCallbackContext)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_LOCATE_SENSOR, .Context = LocateCallbackContext };

    if (!LocateCallback)
        return E_POINTER;
    Request.Callback.Locate = LocateCallback;
    return SessionQueue(SessionHandle, &Request);
}

static
HRESULT
CheckUnit(
    _In_ WINBIO_UNIT_ID UnitId)
{
    if (!UnitId)
        return E_INVALIDARG;
    return UnitId == WBIO_UNIT ? S_OK : WINBIO_E_INVALID_UNIT;
}

HRESULT
WINAPI
WinBioEnrollBegin(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_BIOMETRIC_SUBTYPE SubFactor,
    _In_ WINBIO_UNIT_ID UnitId)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_ENROLL_BEGIN, .SubFactor = SubFactor };
    HRESULT Status = CheckUnit(UnitId);

    if (SubFactor == WINBIO_SUBTYPE_NO_INFORMATION || SubFactor == WINBIO_SUBTYPE_ANY)
        return E_INVALIDARG;
    return FAILED(Status) ? Status : Simple(SessionHandle, &Request);
}

/* Only for units that see several people at once */
HRESULT
WINAPI
WinBioEnrollSelect(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ ULONGLONG SelectorValue)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_ENROLL_SELECT, .Refusal = WINBIO_E_INVALID_OPERATION };

    if (!SelectorValue)
        return E_INVALIDARG;
    return Simple(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioEnrollCapture(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _Out_opt_ WINBIO_REJECT_DETAIL *RejectDetail)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_ENROLL_CAPTURE };
    PWINBIO_ASYNC_RESULT Result;
    HRESULT Status;

    if (RejectDetail)
        *RejectDetail = 0;
    Status = SessionCall(SessionHandle, FALSE, &Request, &Result);
    if (!Result)
        return Status;
    if (RejectDetail)
        *RejectDetail = Result->Parameters.EnrollCapture.RejectDetail;
    WinBioFree(Result);
    return Status;
}

HRESULT
WINAPI
WinBioEnrollCaptureWithCallback(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ PWINBIO_ENROLL_CAPTURE_CALLBACK EnrollCallback,
    _In_opt_ PVOID EnrollCallbackContext)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_ENROLL_CAPTURE, .Context = EnrollCallbackContext };

    if (!EnrollCallback)
        return E_POINTER;
    Request.Callback.EnrollCapture = EnrollCallback;
    return SessionQueue(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioEnrollCommit(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _Out_opt_ WINBIO_IDENTITY *Identity,
    _Out_opt_ BOOLEAN *IsNewTemplate)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_ENROLL_COMMIT };
    PWINBIO_ASYNC_RESULT Result;
    HRESULT Status;

    if (Identity)
        ZeroMemory(Identity, sizeof(*Identity));
    if (IsNewTemplate)
        *IsNewTemplate = FALSE;
    Status = SessionCall(SessionHandle, FALSE, &Request, &Result);
    if (!Result)
        return Status;
    if (Identity)
        *Identity = Result->Parameters.EnrollCommit.Identity;
    if (IsNewTemplate)
        *IsNewTemplate = Result->Parameters.EnrollCommit.IsNewTemplate;
    WinBioFree(Result);
    return Status;
}

HRESULT
WINAPI
WinBioEnrollDiscard(
    _In_ WINBIO_SESSION_HANDLE SessionHandle)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_ENROLL_DISCARD };

    return Simple(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioEnumEnrollments(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_UNIT_ID UnitId,
    _In_ WINBIO_IDENTITY *Identity,
    _Outptr_result_buffer_maybenull_(*SubFactorCount) WINBIO_BIOMETRIC_SUBTYPE **SubFactorArray,
    _Out_opt_ SIZE_T *SubFactorCount)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_ENUM_ENROLLMENTS };
    PWINBIO_ASYNC_RESULT Result;
    HRESULT Status = CheckUnit(UnitId);
    SIZE_T Count;

    if (SubFactorArray)
        *SubFactorArray = NULL;
    if (SubFactorCount)
        *SubFactorCount = 0;
    if (!Identity)
        return E_POINTER;
    if (FAILED(Status))
        return Status;
    Request.Identity = *Identity;
    Status = SessionCall(SessionHandle, FALSE, &Request, &Result);
    if (!Result)
        return Status;
    Count = Result->Parameters.EnumEnrollments.SubFactorCount;
    if (SUCCEEDED(Status) && SubFactorArray)
    {
        *SubFactorArray = Allocate(Count);
        if (*SubFactorArray)
            CopyMemory(*SubFactorArray, Result->Parameters.EnumEnrollments.SubFactorArray, Count);
        else
            Status = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(Status) && SubFactorCount)
        *SubFactorCount = Count;
    WinBioFree(Result);
    return Status;
}

HRESULT
WINAPI
WinBioDeleteTemplate(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_UNIT_ID UnitId,
    _In_ WINBIO_IDENTITY *Identity,
    _In_ WINBIO_BIOMETRIC_SUBTYPE SubFactor)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_DELETE_TEMPLATE, .SubFactor = SubFactor };
    HRESULT Status = CheckUnit(UnitId);

    if (!Identity)
        return E_POINTER;
    if (SubFactor == WINBIO_SUBTYPE_NO_INFORMATION)
        return E_INVALIDARG;
    Request.Identity = *Identity;
    return FAILED(Status) ? Status : Simple(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioLockUnit(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_UNIT_ID UnitId)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_LOCK_UNIT };
    HRESULT Status = CheckUnit(UnitId);

    return FAILED(Status) ? Status : Simple(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioUnlockUnit(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_UNIT_ID UnitId)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_UNLOCK_UNIT };
    HRESULT Status = CheckUnit(UnitId);

    return FAILED(Status) ? Status : Simple(SessionHandle, &Request);
}

/* No fingers are reported that no program waits for */
HRESULT
WINAPI
WinBioRegisterEventMonitor(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_EVENT_TYPE EventMask,
    _In_ PWINBIO_EVENT_CALLBACK EventCallback,
    _In_opt_ PVOID EventCallbackContext)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_GET_EVENT, .Refusal = WINBIO_E_INVALID_OPERATION };

    UNREFERENCED_PARAMETER(EventCallbackContext);
    if (!EventCallback)
        return E_POINTER;
    if (!EventMask)
        return E_INVALIDARG;
    return Simple(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioUnregisterEventMonitor(
    _In_ WINBIO_SESSION_HANDLE SessionHandle)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_GET_EVENT, .Refusal = WINBIO_E_INVALID_OPERATION };

    return Simple(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioMonitorPresence(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_UNIT_ID UnitId)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_MONITOR_PRESENCE, .Refusal = WINBIO_E_INVALID_OPERATION };
    HRESULT Status = CheckUnit(UnitId);

    return FAILED(Status) ? Status : Simple(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioCaptureSample(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_BIR_PURPOSE Purpose,
    _In_ WINBIO_BIR_DATA_FLAGS Flags,
    _Out_opt_ WINBIO_UNIT_ID *UnitId,
    _Outptr_result_bytebuffer_maybenull_(*SampleSize) PWINBIO_BIR *Sample,
    _Out_opt_ SIZE_T *SampleSize,
    _Out_opt_ WINBIO_REJECT_DETAIL *RejectDetail)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_CAPTURE_SAMPLE };

    UNREFERENCED_PARAMETER(Purpose);
    UNREFERENCED_PARAMETER(Flags);
    if (UnitId)
        *UnitId = 0;
    if (Sample)
        *Sample = NULL;
    if (SampleSize)
        *SampleSize = 0;
    if (RejectDetail)
        *RejectDetail = 0;
    if (!Sample)
        return E_POINTER;
    return Simple(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioCaptureSampleWithCallback(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_BIR_PURPOSE Purpose,
    _In_ WINBIO_BIR_DATA_FLAGS Flags,
    _In_ PWINBIO_CAPTURE_CALLBACK CaptureCallback,
    _In_opt_ PVOID CaptureCallbackContext)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_CAPTURE_SAMPLE, .Context = CaptureCallbackContext };

    UNREFERENCED_PARAMETER(Purpose);
    UNREFERENCED_PARAMETER(Flags);
    if (!CaptureCallback)
        return E_POINTER;
    Request.Callback.Capture = CaptureCallback;
    return SessionQueue(SessionHandle, &Request);
}

static
HRESULT
ControlUnit(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_UNIT_ID UnitId,
    _In_ WINBIO_OPERATION_TYPE Operation,
    _Out_ SIZE_T *ReceiveDataSize,
    _Out_opt_ ULONG *OperationStatus)
{
    REQUEST Request = { .Operation = Operation, .Refusal = WINBIO_E_INVALID_CONTROL_CODE };
    HRESULT Status = CheckUnit(UnitId);

    if (OperationStatus)
        *OperationStatus = 0;
    if (!ReceiveDataSize)
        return E_POINTER;
    *ReceiveDataSize = 0;
    return FAILED(Status) ? Status : Simple(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioControlUnit(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_UNIT_ID UnitId,
    _In_ WINBIO_COMPONENT Component,
    _In_ ULONG ControlCode,
    _In_reads_bytes_(SendBufferSize) PUCHAR SendBuffer,
    _In_ SIZE_T SendBufferSize,
    _Out_writes_bytes_to_(ReceiveBufferSize, *ReceiveDataSize) PUCHAR ReceiveBuffer,
    _In_ SIZE_T ReceiveBufferSize,
    _Out_ SIZE_T *ReceiveDataSize,
    _Out_opt_ ULONG *OperationStatus)
{
    UNREFERENCED_PARAMETER(Component);
    UNREFERENCED_PARAMETER(ControlCode);
    UNREFERENCED_PARAMETER(SendBuffer);
    UNREFERENCED_PARAMETER(SendBufferSize);
    UNREFERENCED_PARAMETER(ReceiveBuffer);
    UNREFERENCED_PARAMETER(ReceiveBufferSize);
    return ControlUnit(SessionHandle, UnitId, WINBIO_OPERATION_CONTROL_UNIT, ReceiveDataSize, OperationStatus);
}

HRESULT
WINAPI
WinBioControlUnitPrivileged(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_UNIT_ID UnitId,
    _In_ WINBIO_COMPONENT Component,
    _In_ ULONG ControlCode,
    _In_reads_bytes_(SendBufferSize) PUCHAR SendBuffer,
    _In_ SIZE_T SendBufferSize,
    _Out_writes_bytes_to_(ReceiveBufferSize, *ReceiveDataSize) PUCHAR ReceiveBuffer,
    _In_ SIZE_T ReceiveBufferSize,
    _Out_ SIZE_T *ReceiveDataSize,
    _Out_opt_ ULONG *OperationStatus)
{
    UNREFERENCED_PARAMETER(Component);
    UNREFERENCED_PARAMETER(ControlCode);
    UNREFERENCED_PARAMETER(SendBuffer);
    UNREFERENCED_PARAMETER(SendBufferSize);
    UNREFERENCED_PARAMETER(ReceiveBuffer);
    UNREFERENCED_PARAMETER(ReceiveBufferSize);
    return ControlUnit(SessionHandle, UnitId, WINBIO_OPERATION_CONTROL_UNIT_PRIVILEGED, ReceiveDataSize, OperationStatus);
}

HRESULT
WINAPI
WinBioGetProperty(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_PROPERTY_TYPE PropertyType,
    _In_ WINBIO_PROPERTY_ID PropertyId,
    _In_opt_ WINBIO_UNIT_ID UnitId,
    _In_opt_ WINBIO_IDENTITY *Identity,
    _In_opt_ WINBIO_BIOMETRIC_SUBTYPE SubFactor,
    _Outptr_result_bytebuffer_maybenull_(*PropertyBufferSize) PVOID *PropertyBuffer,
    _Out_opt_ SIZE_T *PropertyBufferSize)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_GET_PROPERTY, .PropertyType = PropertyType, .PropertyId = PropertyId };
    PWINBIO_ASYNC_RESULT Result;
    HRESULT Status;
    SIZE_T Size;

    if (PropertyBuffer)
        *PropertyBuffer = NULL;
    if (PropertyBufferSize)
        *PropertyBufferSize = 0;
    if (!PropertyBuffer)
        return E_POINTER;
    if (PropertyType < WINBIO_PROPERTY_TYPE_SESSION || PropertyType > WINBIO_PROPERTY_TYPE_ACCOUNT)
        return WINBIO_E_INVALID_PROPERTY_TYPE;
    if (PropertyType != WINBIO_PROPERTY_TYPE_UNIT || PropertyId != WINBIO_PROPERTY_EXTENDED_ENROLLMENT_STATUS)
        Request.Refusal = WINBIO_E_UNSUPPORTED_PROPERTY;
    else if (Identity || SubFactor != WINBIO_SUBTYPE_NO_INFORMATION)
        return E_INVALIDARG;
    else if (FAILED(Status = CheckUnit(UnitId)))
        return Status;
    Status = SessionCall(SessionHandle, FALSE, &Request, &Result);
    if (!Result)
        return Status;
    Size = Result->Parameters.GetProperty.PropertyBufferSize;
    if (SUCCEEDED(Status))
    {
        *PropertyBuffer = Allocate(Size);
        if (*PropertyBuffer)
            CopyMemory(*PropertyBuffer, Result->Parameters.GetProperty.PropertyBuffer, Size);
        else
            Status = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(Status) && PropertyBufferSize)
        *PropertyBufferSize = Size;
    WinBioFree(Result);
    return Status;
}

HRESULT
WINAPI
WinBioSetProperty(
    _In_ WINBIO_SESSION_HANDLE SessionHandle,
    _In_ WINBIO_PROPERTY_TYPE PropertyType,
    _In_ WINBIO_PROPERTY_ID PropertyId,
    _In_opt_ WINBIO_UNIT_ID UnitId,
    _In_opt_ WINBIO_IDENTITY *Identity,
    _In_opt_ WINBIO_BIOMETRIC_SUBTYPE SubFactor,
    _In_reads_bytes_(PropertyBufferSize) PVOID PropertyBuffer,
    _In_ SIZE_T PropertyBufferSize)
{
    REQUEST Request = { .Operation = WINBIO_OPERATION_SET_PROPERTY, .Refusal = WINBIO_E_UNSUPPORTED_PROPERTY };

    UNREFERENCED_PARAMETER(PropertyId);
    UNREFERENCED_PARAMETER(UnitId);
    UNREFERENCED_PARAMETER(Identity);
    UNREFERENCED_PARAMETER(SubFactor);
    if (!PropertyBuffer)
        return E_POINTER;
    if (PropertyType < WINBIO_PROPERTY_TYPE_SESSION || PropertyType > WINBIO_PROPERTY_TYPE_ACCOUNT)
        return WINBIO_E_INVALID_PROPERTY_TYPE;
    if (!PropertyBufferSize)
        return E_INVALIDARG;
    return Simple(SessionHandle, &Request);
}

HRESULT
WINAPI
WinBioLogonIdentifiedUser(
    _In_ WINBIO_SESSION_HANDLE SessionHandle)
{
    UNREFERENCED_PARAMETER(SessionHandle);
    return WINBIO_E_FAST_USER_SWITCH_DISABLED;
}
