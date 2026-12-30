/*
 * PROJECT:     LiberNT Windows Biometric Framework client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Common definitions
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define WIN32_NO_STATUS
#include <windows.h>
#include <winbio.h>
#include <libernt/libs/wbioclient/wbioclient.h>

#define KNOWN_FACTORS               (WINBIO_STANDARD_TYPE_MASK | WINBIO_TYPE_OTHER | WINBIO_TYPE_PASSWORD)

typedef union _LEGACY_CALLBACK
{
    PWINBIO_VERIFY_CALLBACK Verify;
    PWINBIO_IDENTIFY_CALLBACK Identify;
    PWINBIO_LOCATE_SENSOR_CALLBACK Locate;
    PWINBIO_ENROLL_CAPTURE_CALLBACK EnrollCapture;
    PWINBIO_CAPTURE_CALLBACK Capture;
} LEGACY_CALLBACK;

/* One call of a program, whatever way its result takes */
typedef struct _REQUEST
{
    LIST_ENTRY Link;
    WINBIO_OPERATION_TYPE Operation;
    ULONG CancelCount;
    ULONGLONG Sequence;
    LONGLONG Time;
    WINBIO_IDENTITY Identity;
    WINBIO_BIOMETRIC_SUBTYPE SubFactor;
    WINBIO_BIOMETRIC_TYPE Factor;
    WINBIO_PROPERTY_TYPE PropertyType;
    WINBIO_PROPERTY_ID PropertyId;
    HRESULT Refusal;
    LEGACY_CALLBACK Callback;
    PVOID Context;
} REQUEST, *PREQUEST;

typedef struct _OPEN_PARAMETERS
{
    BOOLEAN Framework;
    BOOLEAN Raw;
    WINBIO_ASYNC_NOTIFICATION_METHOD Method;
    HWND Window;
    UINT Message;
    PWINBIO_ASYNC_COMPLETION_CALLBACK Callback;
    PVOID UserData;
} OPEN_PARAMETERS;

/* session.c */
HRESULT
SessionOpen(
    _In_ const OPEN_PARAMETERS *Parameters,
    _In_ BOOLEAN Asynchronous,
    _Out_opt_ PULONG Handle);

HRESULT
SessionClose(
    _In_ ULONG Handle,
    _In_ BOOLEAN Framework);

HRESULT
SessionWait(
    _In_ ULONG Handle);

HRESULT
SessionCancel(
    _In_ ULONG Handle);

/* Asynchronous sessions return without a result, which their program gets later */
HRESULT
SessionCall(
    _In_ ULONG Handle,
    _In_ BOOLEAN Framework,
    _In_ const REQUEST *Request,
    _Outptr_result_maybenull_ PWINBIO_ASYNC_RESULT *Result);

HRESULT
SessionQueue(
    _In_ ULONG Handle,
    _In_ const REQUEST *Request);

HRESULT
Enumerate(
    _In_ WINBIO_OPERATION_TYPE Operation,
    _In_ WINBIO_BIOMETRIC_TYPE Factor,
    _In_ SIZE_T Before,
    _Outptr_result_maybenull_ PUCHAR *Memory,
    _Out_ PSIZE_T Count);

VOID
SetManualFocus(
    _In_ BOOLEAN Focus);

PVOID
Allocate(
    _In_ SIZE_T Size);

/* account.c */
BOOLEAN
ReadIdentity(
    _In_ const WINBIO_IDENTITY *Identity,
    _Out_ WBIO_SID *Sid);

VOID
WriteIdentity(
    _In_ const WBIO_SID *Sid,
    _Out_ PWINBIO_IDENTITY Identity);
