/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests to the Phone Service
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <wchar.h>
#include <phonesvc_c.h>
#include <libernt/drivers/cellradio.h>
#include "pdu.h"
#include "history.h"
#include "client.h"
#include "resource.h"

/* After this a call to the service that hangs would be noticed */
#define WAIT_MILLISECONDS           30000

void __RPC_FAR * __RPC_USER
midl_user_allocate(
    SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), 0, Size);
}

void __RPC_USER
midl_user_free(
    void __RPC_FAR *Memory)
{
    HeapFree(GetProcessHeap(), 0, Memory);
}

HANDLE
PhoneOpen(VOID)
{
    RPC_BINDING_HANDLE Binding = NULL;
    CELLRADIO_STATUS Status;
    RPC_WSTR Text;

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)L"phonesvc", NULL, &Text) != RPC_S_OK)
        return INVALID_HANDLE_VALUE;
    if (RpcBindingFromStringBindingW(Text, &Binding) != RPC_S_OK)
        Binding = NULL;
    RpcStringFreeW(&Text);
    if (!Binding)
        return INVALID_HANDLE_VALUE;
    if (!PhoneGetStatus(Binding, &Status))
    {
        RpcBindingFree(&Binding);
        return INVALID_HANDLE_VALUE;
    }
    return Binding;
}

VOID
PhoneClose(
    _In_ HANDLE Radio)
{
    RPC_BINDING_HANDLE Binding = Radio;

    RpcBindingFree(&Binding);
}

BOOL
PhoneWait(
    _In_ HANDLE Radio,
    _Inout_ PDWORD Seen)
{
    DWORD Error, Number = 0;

    RpcTryExcept
    {
        Error = PhoneSvcWait(Radio, *Seen, WAIT_MILLISECONDS, &Number);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept;
    if (!Error)
        *Seen = Number;
    return !Error;
}

BOOL
PhoneGetStatus(
    _In_ HANDLE Radio,
    _Out_ PCELLRADIO_STATUS Status)
{
    DWORD Error;

    ZeroMemory(Status, sizeof(*Status));
    RpcTryExcept
    {
        Error = PhoneSvcGetStatus(Radio, sizeof(*Status), (PBYTE)Status);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept;
    if (Error)
        SetLastError(Error);
    return !Error;
}

UINT
PhoneStatusString(
    _In_ const CELLRADIO_STATUS *Status)
{
    if (Status->Sim == CELLRADIO_SIM_ABSENT)
        return IDS_NO_SIM;
    return Status->Registration == CELLRADIO_REGISTERED ? IDS_STATUS : IDS_SEARCHING;
}

static
ULONG
PhoneRequest(
    _In_ HANDLE Radio,
    _In_ PCELLRADIO_REQUEST Request)
{
    DWORD Number = 0, Error;

    RpcTryExcept
    {
        Error = PhoneSvcRequest(Radio, sizeof(*Request), (PBYTE)Request, &Number);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept;
    if (!Error)
        return Number;
    SetLastError(Error);
    return 0;
}

ULONG
PhoneDial(
    _In_ HANDLE Radio,
    _In_z_ PCWSTR Number)
{
    CELLRADIO_REQUEST Request = { CellRadioDial };
    ULONG Length = 0;

    /* People write numbers with spaces, dashes and brackets */
    for (; *Number; ++Number)
    {
        if ((*Number >= L'0' && *Number <= L'9') || *Number == L'*' || *Number == L'#' || (*Number == L'+' && !Length))
        {
            if (Length == CELLRADIO_NUMBER_LENGTH)
                break;
            Request.Number[Length++] = (CHAR)*Number;
        }
        else if (!wcschr(L" -().", *Number))
        {
            break;
        }
    }
    if (*Number || !Length)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    return PhoneRequest(Radio, &Request);
}

ULONG
PhoneAnswer(
    _In_ HANDLE Radio,
    _In_ ULONG Call)
{
    CELLRADIO_REQUEST Request = { CellRadioAnswer, Call };

    return PhoneRequest(Radio, &Request);
}

ULONG
PhoneEnd(
    _In_ HANDLE Radio,
    _In_ ULONG Call)
{
    CELLRADIO_REQUEST Request = { CellRadioEnd, Call };

    return PhoneRequest(Radio, &Request);
}

ULONG
PhoneSendPart(
    _In_ HANDLE Radio,
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Text,
    _In_ UCHAR Reference,
    _In_ ULONG Part)
{
    CELLRADIO_REQUEST Request = { CellRadioSendMessage };

    Request.Length = (UCHAR)PduEncode(Number, Text, Reference, Part, Request.Pdu);
    if (!Request.Length)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    return PhoneRequest(Radio, &Request);
}

ULONG
PhoneSendTones(
    _In_ HANDLE Radio,
    _In_ ULONG Call,
    _In_z_ PCWSTR Keys)
{
    CELLRADIO_REQUEST Request = { CellRadioSendTones, Call };
    ULONG Length;

    for (Length = 0; Keys[Length] && Length < CELLRADIO_NUMBER_LENGTH; ++Length)
        Request.Number[Length] = (CHAR)Keys[Length];
    return PhoneRequest(Radio, &Request);
}

ULONG
PhoneMute(
    _In_ HANDLE Radio,
    _In_ BOOL Muted)
{
    CELLRADIO_REQUEST Request = { CellRadioMute, Muted != FALSE };

    return PhoneRequest(Radio, &Request);
}

BOOL
PhoneGetItem(
    _In_ HANDLE Radio,
    _In_ DWORD After,
    _Out_ PDWORD Number,
    _Out_writes_z_(HISTORY_LINE_LENGTH) PWSTR Line)
{
    LPWSTR Received = NULL;
    DWORD Error;

    *Number = 0;
    *Line = UNICODE_NULL;
    RpcTryExcept
    {
        Error = PhoneSvcGetItem(Radio, After, Number, &Received);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept;
    if (Error || !Received)
        return FALSE;
    wcsncpy(Line, Received, HISTORY_LINE_LENGTH - 1);
    Line[HISTORY_LINE_LENGTH - 1] = UNICODE_NULL;
    midl_user_free(Received);
    return TRUE;
}

BOOL
PhoneRemoveItems(
    _In_ HANDLE Radio,
    _In_ DWORD Number)
{
    DWORD Error;

    RpcTryExcept
    {
        Error = PhoneSvcRemoveItems(Radio, Number);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Error = RpcExceptionCode();
    }
    RpcEndExcept;
    return !Error;
}
