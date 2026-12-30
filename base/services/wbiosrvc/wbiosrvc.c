/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service that shares the fingerprint sensor between sign-in and programs
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "wbiosrvc.h"

static SERVICE_STATUS_HANDLE StatusHandle;
static HANDLE EndEvent;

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
        Status.dwWaitHint = 15000;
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
            SetEvent(EndEvent);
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
    DWORD Error;

    UNREFERENCED_PARAMETER(Count);
    UNREFERENCED_PARAMETER(Arguments);
    StatusHandle = RegisterServiceCtrlHandlerExW(WBIO_SERVICE_NAME, Handler, NULL);
    if (!StatusHandle)
    {
        DPRINT1("wbiosrvc: no control handler: %lu\n", GetLastError());
        return;
    }
    Report(SERVICE_START_PENDING, ERROR_SUCCESS);
    EndEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Error = EndEvent ? EngineStart() : GetLastError();
    if (!Error)
    {
        Error = ServerStart();
        if (!Error)
        {
            Report(SERVICE_RUNNING, ERROR_SUCCESS);
            WaitForSingleObject(EndEvent, INFINITE);
            ServerStop();
        }
        EngineStop();
    }
    if (Error)
    {
        DPRINT1("wbiosrvc: the service does not start: %lu\n", Error);
    }
    if (EndEvent)
        CloseHandle(EndEvent);
    EndEvent = NULL;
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
        DisableThreadLibraryCalls(This);
    return TRUE;
}
