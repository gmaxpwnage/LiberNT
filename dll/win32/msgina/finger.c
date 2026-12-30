/*
 * PROJECT:     LiberNT Logon GINA DLL
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Fingers on the lock and sign-in screens
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "msgina.h"
#include <sddl.h>
#include <libernt/libs/wbioclient/wbioclient.h>
#include "finger.h"

#define ACCOUNTS_KEY                L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WinBio\\AccountInfo"
#define RETRY_MILLISECONDS          1000
#define WAIT_MILLISECONDS           1000

typedef struct _FINGER_LISTENER
{
    LONG References;
    HANDLE StopEvent;
    HWND Window;
    UINT Message;
} FINGER_LISTENER;

static
VOID
Release(
    _In_ PFINGER_LISTENER Listener)
{
    if (InterlockedDecrement(&Listener->References))
        return;
    CloseHandle(Listener->StopEvent);
    HeapFree(GetProcessHeap(), 0, Listener);
}

static
BOOL
IsStopped(
    _In_ PFINGER_LISTENER Listener,
    _In_ DWORD Milliseconds)
{
    return WaitForSingleObject(Listener->StopEvent, Milliseconds) != WAIT_TIMEOUT;
}

static
BOOL
AnyEnrolled(VOID)
{
    DWORD Count = 0;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ACCOUNTS_KEY, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return FALSE;
    RegQueryInfoKeyW(Key, NULL, NULL, NULL, &Count, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    RegCloseKey(Key);
    return Count != 0;
}

BOOL
FingerIsEnrolled(
    _In_ PCWSTR User)
{
    UCHAR Sid[SECURITY_MAX_SID_SIZE];
    WCHAR Computer[MAX_COMPUTERNAME_LENGTH + 1], Domain[256], Account[MAX_COMPUTERNAME_LENGTH + UNLEN + 2];
    DWORD Length = _countof(Computer), SidSize = sizeof(Sid), DomainLength = _countof(Domain), Factors = 0, Size = sizeof(Factors);
    SID_NAME_USE Use;
    HKEY Key;
    PWSTR Name;

    if (!AnyEnrolled() || !GetComputerNameW(Computer, &Length) ||
        FAILED(StringCchPrintfW(Account, _countof(Account), L"%s\\%s", Computer, User)) ||
        !LookupAccountNameW(NULL, Account, Sid, &SidSize, Domain, &DomainLength, &Use) || !ConvertSidToStringSidW(Sid, &Name))
        return FALSE;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ACCOUNTS_KEY, 0, KEY_READ, &Key) == ERROR_SUCCESS)
    {
        if (RegGetValueW(Key, Name, L"EnrolledFactors", RRF_RT_REG_DWORD, NULL, &Factors, &Size) != ERROR_SUCCESS)
            Factors = 0;
        RegCloseKey(Key);
    }
    LocalFree(Name);
    return (Factors & WINBIO_TYPE_FINGERPRINT) != 0;
}

static
VOID
Tell(
    _In_ PFINGER_LISTENER Listener,
    _In_ HRESULT Status,
    _In_ WBIO_SID *Owner)
{
    PFINGER_RESULT Result = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Result));
    DWORD UserLength, DomainLength;
    SID_NAME_USE Use;

    if (!Result)
        return;
    UserLength = _countof(Result->User);
    DomainLength = _countof(Result->Domain);
    Result->Status = Status;
    if (SUCCEEDED(Status) &&
        !LookupAccountSidW(NULL, Owner->Data, Result->User, &UserLength, Result->Domain, &DomainLength, &Use))
        Result->Status = WINBIO_E_UNKNOWN_ID;
    if (IsStopped(Listener, 0) || !PostMessageW(Listener->Window, Listener->Message, 0, (LPARAM)Result))
        HeapFree(GetProcessHeap(), 0, Result);
}

/* Returns when the session is of no use any more */
static
VOID
Listen(
    _In_ PFINGER_LISTENER Listener,
    _In_ WBIO_SESSION Session)
{
    WBIO_SID Nobody = { 0 };
    WBIO_TOUCH Touch;
    HRESULT Status;

    for (;;)
    {
        WBIO_CALL(Status, WbioStart(Session, WbioIdentify, WbioManualFocus, &Nobody, WINBIO_SUBTYPE_ANY));
        if (Status == WINBIO_E_CRED_PROV_SECURITY_LOCKOUT)
        {
            Tell(Listener, Status, &Nobody);
            IsStopped(Listener, INFINITE);
        }
        if (FAILED(Status))
            return;
        do
        {
            if (IsStopped(Listener, 0))
                return;
            WBIO_CALL(Status, WbioWait(Session, WbioManualFocus, WAIT_MILLISECONDS, &Touch));
        } while (Status == S_FALSE);
        if (FAILED(Status) || Touch.Status == WINBIO_E_SENSOR_UNAVAILABLE || Touch.Status == WINBIO_E_DEVICE_FAILURE)
            return;
        Tell(Listener, Touch.Status, &Touch.Owner);
    }
}

static
DWORD
WINAPI
ListenThread(
    _In_ PVOID Parameter)
{
    PFINGER_LISTENER Listener = Parameter;
    RPC_BINDING_HANDLE Binding;
    WBIO_SESSION Session;
    HRESULT Status;

    if (AnyEnrolled() && SUCCEEDED(WbioConnect(&Binding)))
    {
        /* The service may still be starting */
        do
        {
            Session = NULL;
            WBIO_CALL(Status, WbioOpenSession(Binding, &Session));
            if (SUCCEEDED(Status))
            {
                Listen(Listener, Session);
                WBIO_CALL(Status, WbioCloseSession(&Session));
                if (FAILED(Status))
                    RpcSsDestroyClientContext(&Session);
            }
        } while (Status != WINBIO_E_DISABLED && !IsStopped(Listener, RETRY_MILLISECONDS));
        RpcBindingFree(&Binding);
    }
    Release(Listener);
    return 0;
}

PFINGER_LISTENER
FingerListen(
    _In_ HWND Window,
    _In_ UINT Message)
{
    PFINGER_LISTENER Listener;
    HANDLE Thread;

    Listener = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Listener));
    if (!Listener)
        return NULL;
    Listener->StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Listener->References = 2;
    Listener->Window = Window;
    Listener->Message = Message;
    Thread = Listener->StopEvent ? CreateThread(NULL, 0, ListenThread, Listener, 0, NULL) : NULL;
    if (!Thread)
    {
        if (Listener->StopEvent)
            CloseHandle(Listener->StopEvent);
        HeapFree(GetProcessHeap(), 0, Listener);
        return NULL;
    }
    CloseHandle(Thread);
    return Listener;
}

VOID
FingerStop(
    _In_opt_ PFINGER_LISTENER Listener)
{
    if (!Listener)
        return;
    SetEvent(Listener->StopEvent);
    Release(Listener);
}

VOID
FingerPasswordAccepted(VOID)
{
    RPC_BINDING_HANDLE Binding;
    HRESULT Status;

    if (!AnyEnrolled() || FAILED(WbioConnect(&Binding)))
        return;
    WBIO_CALL(Status, WbioPasswordAccepted(Binding));
    UNREFERENCED_PARAMETER(Status);
    RpcBindingFree(&Binding);
}
