/*
 * PROJECT:     LiberNT Phone Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls of the programs that use the telephone
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "phonesvc.h"
#include <wchar.h>
#include <phonesvc_s.h>

#define WAIT_MOST                   60000

void __RPC_FAR * __RPC_USER
midl_user_allocate(
    SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

void __RPC_USER
midl_user_free(
    void __RPC_FAR *Memory)
{
    HeapFree(GetProcessHeap(), 0, Memory);
}

static
BOOL
IsSystem(
    _In_ HANDLE Token)
{
    DWORD_PTR User[(sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE) / sizeof(DWORD_PTR) + 1];
    DWORD Size;

    return GetTokenInformation(Token, TokenUser, User, sizeof(User), &Size) && IsWellKnownSid(((PTOKEN_USER)User)->User.Sid, WinLocalSystemSid);
}

/* The telephone belongs to whoever sits in front of the screen. The system shows the calls on the lock screen. */
static
DWORD
CheckCaller(
    _In_ handle_t Binding)
{
    DWORD Session = MAXDWORD, Size, Error;
    HANDLE Token;

    if (RpcImpersonateClient(Binding) != RPC_S_OK)
        return ERROR_ACCESS_DENIED;
    Error = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token) ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
    RpcRevertToSelfEx(Binding);
    if (Error)
        return Error;
    if (!IsSystem(Token) &&
        (!GetTokenInformation(Token, TokenSessionId, &Session, sizeof(Session), &Size) || Session != WTSGetActiveConsoleSessionId()))
        Error = ERROR_ACCESS_DENIED;
    CloseHandle(Token);
    return Error;
}

DWORD
__stdcall
PhoneSvcWait(
    handle_t Binding,
    DWORD Seen,
    DWORD Milliseconds,
    DWORD *Number)
{
    DWORD Error = CheckCaller(Binding);

    *Number = 0;
    return Error ? Error : LineWait(Seen, min(Milliseconds, WAIT_MOST), Number);
}

DWORD
__stdcall
PhoneSvcGetStatus(
    handle_t Binding,
    DWORD Size,
    BYTE *Status)
{
    DWORD Error = CheckCaller(Binding);

    ZeroMemory(Status, Size);
    if (!Error && Size != sizeof(CELLRADIO_STATUS))
        Error = ERROR_BAD_LENGTH;
    return Error ? Error : LineGetStatus((PCELLRADIO_STATUS)Status);
}

DWORD
__stdcall
PhoneSvcRequest(
    handle_t Binding,
    DWORD Size,
    BYTE *Request,
    DWORD *Number)
{
    DWORD Error = CheckCaller(Binding);

    *Number = 0;
    if (!Error && Size != sizeof(CELLRADIO_REQUEST))
        Error = ERROR_BAD_LENGTH;
    return Error ? Error : LineRequest((const CELLRADIO_REQUEST *)Request, Number);
}

DWORD
__stdcall
PhoneSvcGetItem(
    handle_t Binding,
    DWORD After,
    DWORD *Number,
    WCHAR **Line)
{
    DWORD Error = CheckCaller(Binding);

    *Number = 0;
    *Line = NULL;
    if (Error)
        return Error;
    *Line = midl_user_allocate(HISTORY_LINE_LENGTH * sizeof(WCHAR));
    if (!*Line)
        return ERROR_NOT_ENOUGH_MEMORY;
    Error = LineGetItem(After, Number, *Line);
    if (Error)
    {
        midl_user_free(*Line);
        *Line = NULL;
    }
    return Error;
}

DWORD
__stdcall
PhoneSvcRemoveItems(
    handle_t Binding,
    DWORD Number)
{
    DWORD Error = CheckCaller(Binding);

    return Error ? Error : LineRemoveItems(Number);
}

DWORD
__stdcall
PhoneSvcGetCall(
    handle_t Binding,
    DWORD *Call,
    DWORD *State,
    DWORD *Seconds,
    DWORD *Muted,
    DWORD Length,
    WCHAR *Number)
{
    DWORD Error = CheckCaller(Binding);

    *Call = *State = *Seconds = *Muted = 0;
    ZeroMemory(Number, Length * sizeof(WCHAR));
    return Error ? Error : LineGetCall(Call, State, Seconds, Muted, Length, Number);
}

RPC_STATUS
ServerStart(VOID)
{
    RPC_STATUS Error;

    Error = RpcServerUseProtseqEpW(L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, L"phonesvc", NULL);
    if (Error != RPC_S_OK && Error != RPC_S_DUPLICATE_ENDPOINT)
        return Error;
    Error = RpcServerRegisterIf(phonesvc_v1_0_s_ifspec, NULL, NULL);
    if (Error != RPC_S_OK)
        return Error;
    Error = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    return Error == RPC_S_ALREADY_LISTENING ? RPC_S_OK : Error;
}

VOID
ServerStop(VOID)
{
    /* Another service of the process may go on listening */
    RpcServerUnregisterIf(phonesvc_v1_0_s_ifspec, NULL, TRUE);
}
