/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the lock screen learns about calls and asks of the Phone Service
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <string.h>
#include <hostcheck.h>
#include <libernt/drivers/cellradio.h>

/* In place of msgina.h */
#define _MSGINA_H
#define ASSERT HOST_CHECK
#define MAXUCHAR 0xff
#define TRACE(...) ((void)0)
#define ERR(...) ((void)0)

static struct { DWORD Error, Number, Call, State, Seconds, Muted; PCWSTR Text; } Service;
static struct { ULONG Kind, Call, Count; DWORD Error; } Asked;
static struct { HWND Window; UINT Message; WPARAM Failed; ULONG Count; } Posted;
static LPTHREAD_START_ROUTINE Started;
static ULONG Threads, Waits, Leave;
static struct { DWORD Policy, Setting; BOOL HasPolicy, HasSetting, NoUser; } Registry;

VOID CallUnwatch(HWND Window);

static DWORD PhoneSvcWait(HANDLE Binding, DWORD Seen, DWORD Milliseconds, DWORD *Number)
{
    (void)Binding, (void)Seen;
    HOST_CHECK(Milliseconds == 30000);
    ++Waits;
    /* The user unlocks while the thread waits */
    if (Leave && Waits == Leave)
        CallUnwatch((HWND)1);
    if (Waits > 5)
        return ERROR_SHUTDOWN_IN_PROGRESS;
    *Number = Service.Number;
    return Service.Error;
}

static DWORD PhoneSvcGetCall(HANDLE Binding, DWORD *Call, DWORD *State, DWORD *Seconds, DWORD *Muted, DWORD Length, WCHAR *Number)
{
    (void)Binding;
    HOST_CHECK(Length == 41);
    if (!Service.State)
        return ERROR_NOT_FOUND;
    *Call = Service.Call;
    *State = Service.State;
    *Seconds = Service.Seconds;
    *Muted = Service.Muted;
    wcscpy(Number, Service.Text);
    return 0;
}

static DWORD PhoneSvcRequest(HANDLE Binding, DWORD Size, BYTE *Request, DWORD *Number)
{
    const CELLRADIO_REQUEST *What = (const CELLRADIO_REQUEST *)Request;

    (void)Binding;
    HOST_CHECK(Size == sizeof(CELLRADIO_REQUEST) && !What->Number[0] && !What->Length);
    Asked.Kind = What->Kind;
    Asked.Call = What->Call;
    ++Asked.Count;
    *Number = 1;
    return Asked.Error;
}

static BOOL Post(HWND Window, UINT Message, WPARAM Failed)
{
    Posted.Window = Window;
    Posted.Message = Message;
    Posted.Failed = Failed;
    ++Posted.Count;
    return TRUE;
}

static LONG ReadSetting(PCWSTR Key, PCWSTR Name, DWORD *Value)
{
    if (!wcscmp(Name, L"NoToastApplicationNotificationOnLockScreen"))
    {
        HOST_CHECK(!!wcsstr(Key, L"\\Policies\\"));
        *Value = Registry.HasPolicy ? Registry.Policy : 99;
        return Registry.HasPolicy ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND;
    }
    HOST_CHECK(!wcscmp(Name, L"NOC_GLOBAL_SETTING_ALLOW_CRITICAL_TOASTS_ABOVE_LOCK"));
    *Value = Registry.HasSetting ? Registry.Setting : 0;
    return Registry.HasSetting ? ERROR_SUCCESS : ERROR_FILE_NOT_FOUND;
}

#define RegOpenLoggedOnHKCU(Token, Access, Key) (*(Key) = NULL, Registry.NoUser ? ERROR_ACCESS_DENIED : ERROR_SUCCESS)
#define RegGetValueW(Key, Path, Name, Flags, Type, Data, Size) ReadSetting(Path, Name, Data)
#define RegCloseKey(...) ((void)0)
#define PostMessageW(Window, Message, Failed, Rest) Post(Window, Message, Failed)
#define CreateThread(Security, Stack, Routine, ...) (++Threads, Started = (Routine), (HANDLE)2)
#define CloseHandle(...) ((void)0)
#define QueueUserWorkItem(Routine, Parameter, Flags) (Routine(Parameter), TRUE)
#define GetTickCount() 5000
#define GetLastError() 0
#define AcquireSRWLockExclusive(...) ((void)0)
#define ReleaseSRWLockExclusive(...) ((void)0)
#define AcquireSRWLockShared(...) ((void)0)
#define ReleaseSRWLockShared(...) ((void)0)
#include <phonesvc_c.h>
#undef RpcStringBindingComposeW
#undef RpcBindingFromStringBindingW
#define RpcStringBindingComposeW(Id, Protocol, Address, Endpoint, Options, Text) (*(Text) = NULL, 0)
#define RpcBindingFromStringBindingW(Text, Binding) (*(Binding) = (HANDLE)3, 0)
#include "dll/win32/msgina/call.c"

static CALL_STATE Run(void)
{
    CALL_STATE State;

    ZeroMemory(&Posted, sizeof(Posted));
    Waits = 0;
    CallWatch((HWND)1, 0x8042);
    Started(NULL);
    CallGet(&State);
    return State;
}

static CALL_STATE Read(DWORD Kind)
{
    CALL_STATE State;

    Service.State = Kind;
    HOST_CHECK(!ReadCall((HANDLE)3, &State));
    return State;
}

int main(void)
{
    CALL_STATE State;

    /* A computer without a telephone: one try, and another one the next time */
    Service.Error = 1722;
    State = Run();
    HOST_CHECK(!State.Present && Waits == 1 && Threads == 1);
    Run();
    HOST_CHECK(Waits == 1 && Threads == 2);

    /* One thread for all windows that come after each other */
    CallWatch((HWND)1, 0x8042);
    CallWatch((HWND)4, 0x8042);
    HOST_CHECK(Threads == 3);
    CallUnwatch((HWND)1);
    HOST_CHECK(Watcher == (HWND)4);
    Started(NULL);
    HOST_CHECK(Posted.Window == (HWND)4);

    /* What the service says is kept until the window has gone, then the thread ends */
    Service.Error = 0;
    Service.Number = 7;
    Service.State = CELLRADIO_CALL_INCOMING;
    Service.Call = 3;
    Service.Text = L"+15550101234";
    Leave = 2;
    State = Run();
    HOST_CHECK(Posted.Count == 1 && Posted.Window == (HWND)1 && Posted.Message == 0x8042 && !Posted.Failed);
    HOST_CHECK(Waits == 2 && !State.Present && !Watching && !Watcher);
    /* The service ends in the middle of a call */
    Leave = 0;
    State = Run();
    HOST_CHECK(Waits == 6 && Posted.Count == 2 && !State.Present && !Watching);

    State = Read(CELLRADIO_CALL_INCOMING);
    HOST_CHECK(State.Present && State.Ringing && !State.Answered && State.Id == 3 && !wcscmp(State.Number, L"+15550101234"));
    State = Read(CELLRADIO_CALL_WAITING);
    HOST_CHECK(State.Present && State.Ringing);
    Service.Seconds = 65;
    State = Read(CELLRADIO_CALL_ACTIVE);
    HOST_CHECK(State.Present && !State.Ringing && State.Answered && State.Seconds == 65 && State.Ticks == 5000);
    HOST_CHECK(Read(CELLRADIO_CALL_HELD).Answered);
    HOST_CHECK(!State.Muted);
    Service.Muted = 1;
    HOST_CHECK(Read(CELLRADIO_CALL_ACTIVE).Muted);
    HOST_CHECK(!Read(CELLRADIO_CALL_NONE).Muted);
    Service.Muted = 0;
    State = Read(CELLRADIO_CALL_ALERTING);
    HOST_CHECK(State.Present && !State.Ringing && !State.Answered);
    HOST_CHECK(!Read(CELLRADIO_CALL_NONE).Present);

    /* Requests */
    CallWatch((HWND)1, 0x8042);
    Posted.Count = 0;
    CallAnswer(3);
    HOST_CHECK(Asked.Count == 1 && Asked.Kind == CellRadioAnswer && Asked.Call == 3 && !Posted.Count);
    CallEnd(255);
    HOST_CHECK(Asked.Count == 2 && Asked.Kind == CellRadioEnd && Asked.Call == 255 && !Posted.Count);
    CallMute(TRUE);
    HOST_CHECK(Asked.Count == 3 && Asked.Kind == CellRadioMute && Asked.Call == 1 && !Posted.Count);
    CallMute(FALSE);
    HOST_CHECK(Asked.Count == 4 && Asked.Kind == CellRadioMute && !Asked.Call && !Posted.Count);
    Asked.Error = ERROR_BUSY;
    CallAnswer(3);
    HOST_CHECK(!Posted.Count);
    Asked.Error = ERROR_DEV_NOT_EXIST;
    CallAnswer(3);
    HOST_CHECK(Posted.Count == 1 && Posted.Failed);

    /* What the user and the administrator allow on the lock screen */
    HOST_CHECK(CallMayShow(NULL));
    Registry.HasSetting = TRUE;
    HOST_CHECK(!CallMayShow(NULL));
    Registry.Setting = 1;
    HOST_CHECK(CallMayShow(NULL));
    Registry.HasPolicy = TRUE;
    HOST_CHECK(CallMayShow(NULL));
    Registry.Policy = 1;
    HOST_CHECK(!CallMayShow(NULL));
    Registry.NoUser = TRUE;
    HOST_CHECK(CallMayShow(NULL));
    return HOST_CHECK_DONE();
}
