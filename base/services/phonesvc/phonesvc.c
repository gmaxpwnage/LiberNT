/*
 * PROJECT:     LiberNT Phone Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service that receives calls and text messages at any time
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "phonesvc.h"
#include "resource.h"

#define SERVICE_NAME                L"PhoneSvc"

static HINSTANCE Instance;
static SERVICE_STATUS_HANDLE StatusHandle;
static HANDLE StopEvent;

static
VOID
Report(
    _In_ DWORD State,
    _In_ DWORD Error)
{
    SERVICE_STATUS Status = { SERVICE_WIN32_SHARE_PROCESS, State };

    if (State == SERVICE_RUNNING)
        Status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    if (State == SERVICE_START_PENDING || State == SERVICE_STOP_PENDING)
        Status.dwWaitHint = 5000;
    Status.dwWin32ExitCode = Error;
    SetServiceStatus(StatusHandle, &Status);
}

static
DWORD
WINAPI
Handler(
    _In_ DWORD Control,
    _In_ DWORD EventType,
    _In_opt_ PVOID EventData,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(EventType);
    UNREFERENCED_PARAMETER(EventData);
    UNREFERENCED_PARAMETER(Context);
    switch (Control)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            Report(SERVICE_STOP_PENDING, ERROR_SUCCESS);
            SetEvent(StopEvent);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_INTERROGATE:
            return ERROR_SUCCESS;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

VOID
WINAPI
ServiceMain(
    _In_ DWORD Count,
    _In_reads_(Count) PWSTR *Arguments)
{
    static WCHAR MissingPart[64];
    DWORD Error;

    UNREFERENCED_PARAMETER(Count);
    UNREFERENCED_PARAMETER(Arguments);
    StatusHandle = RegisterServiceCtrlHandlerExW(SERVICE_NAME, Handler, NULL);
    if (!StatusHandle)
    {
        DPRINT1("phonesvc: no control handler: %lu\n", GetLastError());
        return;
    }
    StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!StopEvent)
    {
        Report(SERVICE_STOPPED, GetLastError());
        return;
    }
    Report(SERVICE_START_PENDING, ERROR_SUCCESS);
    LoadStringW(Instance, IDS_MISSING_PART, MissingPart, ARRAYSIZE(MissingPart));
    LineInitialize(MissingPart);
    Error = ServerStart();
    if (Error)
    {
        DPRINT1("phonesvc: programs cannot reach the service: %lu\n", Error);
    }
    else
    {
        Report(SERVICE_RUNNING, ERROR_SUCCESS);
        LineRun(StopEvent);
        ServerStop();
    }
    LineFree();
    CloseHandle(StopEvent);
    Report(SERVICE_STOPPED, Error);
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE This,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);
    if (Reason == DLL_PROCESS_ATTACH)
    {
        Instance = This;
        DisableThreadLibraryCalls(This);
    }
    return TRUE;
}
