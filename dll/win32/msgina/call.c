/*
 * PROJECT:     LiberNT Logon GINA DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Telephone calls on the lock screen
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "msgina.h"
#include <winioctl.h>
#include <rpc.h>
#include <phonesvc_c.h>
#include <libernt/drivers/cellradio.h>
#include "call.h"

/* The lowest byte of the parameter of a request is its kind */
#define KIND_BITS                   8
#define WAIT_MILLISECONDS           30000

#define PHONE_CALL(Error, Call) \
    RpcTryExcept \
    { \
        (Error) = (Call); \
    } \
    RpcExcept(EXCEPTION_EXECUTE_HANDLER) \
    { \
        (Error) = RpcExceptionCode(); \
    } \
    RpcEndExcept

static SRWLOCK Lock = SRWLOCK_INIT;
static HWND Watcher;
static UINT WatcherMessage;
static BOOL Watching;
static CALL_STATE Current;

static
DWORD
Connect(
    _Out_ RPC_BINDING_HANDLE *Binding)
{
    RPC_WSTR Text;
    DWORD Error;

    *Binding = NULL;
    Error = RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)L"phonesvc", NULL, &Text);
    if (Error)
        return Error;
    Error = RpcBindingFromStringBindingW(Text, Binding);
    RpcStringFreeW(&Text);
    return Error;
}

static
VOID
Publish(
    _In_ const CALL_STATE *State)
{
    AcquireSRWLockExclusive(&Lock);
    Current = *State;
    if (Watcher)
        PostMessageW(Watcher, WatcherMessage, FALSE, 0);
    ReleaseSRWLockExclusive(&Lock);
}

/* The thread ends without a window to tell, and without the service. The next call of CallWatch starts another one. */
static
BOOL
EndWatch(
    _In_ BOOL Failed)
{
    BOOL End;

    AcquireSRWLockExclusive(&Lock);
    End = Failed || !Watcher;
    if (End)
    {
        Watching = FALSE;
        ZeroMemory(&Current, sizeof(Current));
        if (Watcher)
            PostMessageW(Watcher, WatcherMessage, FALSE, 0);
    }
    ReleaseSRWLockExclusive(&Lock);
    return End;
}

static
DWORD
ReadCall(
    _In_ RPC_BINDING_HANDLE Binding,
    _Out_ PCALL_STATE Call)
{
    DWORD Error, State = CELLRADIO_CALL_NONE, Muted = 0;

    ZeroMemory(Call, sizeof(*Call));
    PHONE_CALL(Error, PhoneSvcGetCall(Binding, &Call->Id, &State, &Call->Seconds, &Muted, _countof(Call->Number), Call->Number));
    if (Error == ERROR_NOT_FOUND)
    {
        ZeroMemory(Call, sizeof(*Call));
        return ERROR_SUCCESS;
    }
    if (Error)
        return Error;
    Call->Number[CALL_NUMBER_LENGTH] = UNICODE_NULL;
    Call->Ticks = GetTickCount();
    Call->Present = TRUE;
    Call->Ringing = State == CELLRADIO_CALL_INCOMING || State == CELLRADIO_CALL_WAITING;
    Call->Answered = State == CELLRADIO_CALL_ACTIVE || State == CELLRADIO_CALL_HELD;
    Call->Muted = Muted != 0;
    return ERROR_SUCCESS;
}

static
DWORD
WINAPI
WatchThread(
    _In_ PVOID Parameter)
{
    RPC_BINDING_HANDLE Binding;
    DWORD Seen = 0, Number, Error;
    CALL_STATE Call;

    UNREFERENCED_PARAMETER(Parameter);
    Error = Connect(&Binding);
    do
    {
        Number = Seen;
        if (!Error)
            PHONE_CALL(Error, PhoneSvcWait(Binding, Seen, WAIT_MILLISECONDS, &Number));
        if (!Error && Number != Seen)
        {
            Seen = Number;
            Error = ReadCall(Binding, &Call);
            if (!Error)
                Publish(&Call);
        }
    } while (!EndWatch(Error != ERROR_SUCCESS));
    /* A computer without a telephone has no such service */
    TRACE("The watch for calls has ended: %lu\n", Error);
    if (Binding)
        RpcBindingFree(&Binding);
    return 0;
}

BOOL
CallMayShow(
    _In_opt_ HANDLE UserToken)
{
    DWORD Hidden = 0, Allowed = 1, Size = sizeof(DWORD);
    HKEY User;

    if (RegOpenLoggedOnHKCU(UserToken, KEY_QUERY_VALUE, &User) != ERROR_SUCCESS)
        return TRUE;
    /* "Turn off toast notifications on the lock screen", from WPN.admx */
    if (RegGetValueW(User, L"Software\\Policies\\Microsoft\\Windows\\CurrentVersion\\PushNotifications",
                     L"NoToastApplicationNotificationOnLockScreen", RRF_RT_REG_DWORD, NULL, &Hidden, &Size) != ERROR_SUCCESS)
        Hidden = 0;
    /* "Show reminders and incoming VoIP calls on the lock screen". Not documented by Microsoft, but in guides to Windows 11: 0 = off. */
    Size = sizeof(DWORD);
    if (RegGetValueW(User, L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings",
                     L"NOC_GLOBAL_SETTING_ALLOW_CRITICAL_TOASTS_ABOVE_LOCK", RRF_RT_REG_DWORD, NULL, &Allowed, &Size) != ERROR_SUCCESS)
        Allowed = 1;
    RegCloseKey(User);
    return !Hidden && Allowed;
}

VOID
CallWatch(
    _In_ HWND Window,
    _In_ UINT Message)
{
    HANDLE Thread;

    AcquireSRWLockExclusive(&Lock);
    Watcher = Window;
    WatcherMessage = Message;
    if (!Watching)
    {
        Thread = CreateThread(NULL, 0, WatchThread, NULL, 0, NULL);
        Watching = Thread != NULL;
        if (Thread)
            CloseHandle(Thread);
    }
    ReleaseSRWLockExclusive(&Lock);
}

VOID
CallUnwatch(
    _In_ HWND Window)
{
    AcquireSRWLockExclusive(&Lock);
    if (Watcher == Window)
        Watcher = NULL;
    ReleaseSRWLockExclusive(&Lock);
}

VOID
CallGet(
    _Out_ PCALL_STATE State)
{
    AcquireSRWLockShared(&Lock);
    *State = Current;
    ReleaseSRWLockShared(&Lock);
}

static
DWORD
WINAPI
RequestWork(
    _In_ PVOID Parameter)
{
    CELLRADIO_REQUEST Request = { 0 };
    RPC_BINDING_HANDLE Binding;
    DWORD Number, Error;

    Request.Kind = (ULONG_PTR)Parameter & ((1 << KIND_BITS) - 1);
    Request.Call = (ULONG)((ULONG_PTR)Parameter >> KIND_BITS);
    Error = Connect(&Binding);
    if (!Error)
        PHONE_CALL(Error, PhoneSvcRequest(Binding, sizeof(Request), (PBYTE)&Request, &Number));
    if (Binding)
        RpcBindingFree(&Binding);
    /* Busy with the request of an earlier touch */
    if (!Error || Error == ERROR_BUSY)
        return 0;
    ERR("Request %lu for call %lu failed: %lu\n", Request.Kind, Request.Call, Error);
    AcquireSRWLockShared(&Lock);
    if (Watcher)
        PostMessageW(Watcher, WatcherMessage, TRUE, 0);
    ReleaseSRWLockShared(&Lock);
    return 0;
}

/* The service may be waiting for the modem or the disk, and the lock screen has to go on */
static
VOID
Request(
    _In_ ULONG Kind,
    _In_ DWORD Id)
{
    C_ASSERT(CellRadioMute < 1 << KIND_BITS);
    /* The modem's numbers of calls are bytes */
    ASSERT(Id <= MAXUCHAR);
    if (!QueueUserWorkItem(RequestWork, (PVOID)(((ULONG_PTR)Id << KIND_BITS) | Kind), WT_EXECUTELONGFUNCTION))
        ERR("No thread for a request: %lu\n", GetLastError());
}

VOID
CallAnswer(
    _In_ DWORD Id)
{
    Request(CellRadioAnswer, Id);
}

VOID
CallEnd(
    _In_ DWORD Id)
{
    Request(CellRadioEnd, Id);
}

VOID
CallMute(
    _In_ BOOL Muted)
{
    Request(CellRadioMute, Muted != FALSE);
}
