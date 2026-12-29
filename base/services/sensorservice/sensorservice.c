/*
 * PROJECT:     LiberNT Sensor Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service that turns the screen with the device
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "sensorservice.h"
#include <stdlib.h>
#include "orientation.h"

#define SERVICE_NAME                L"SensorService"

BOOL WINAPI NtUserAutoRotateScreen(ULONG Direction);
BOOL WINAPI NtUserSetSensorPresence(BOOL Present);

static SERVICE_STATUS_HANDLE StatusHandle;
static HANDLE StopEvent;
static HANDLE ArrivalEvent;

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
    UNREFERENCED_PARAMETER(EventData);
    UNREFERENCED_PARAMETER(Context);
    switch (Control)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            Report(SERVICE_STOP_PENDING, ERROR_SUCCESS);
            SetEvent(StopEvent);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_DEVICEEVENT:
            if (EventType == DBT_DEVICEARRIVAL)
                SetEvent(ArrivalEvent);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_INTERROGATE:
            return ERROR_SUCCESS;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static
DWORD
FollowDevice(
    _In_ PACCELEROMETER Accelerometer)
{
    ORIENTATION Orientation;
    LONG Gravity[3];
    BOOL Present = FALSE;
    DWORD Error;

    OrientationReset(&Orientation);
    while ((Error = AccelerometerRead(Accelerometer, StopEvent, Gravity)) == ERROR_SUCCESS)
    {
        /* A sensor that never says anything cannot turn the screen */
        if (!Present)
        {
            Present = NtUserSetSensorPresence(TRUE);
            if (!Present)
                DbgPrint("sensorservice: the window system does not take the sensor: %lu\n", GetLastError());
        }
        if (OrientationUpdate(&Orientation, OrientationFromGravity(Gravity[0], Gravity[1], Gravity[2]), GetTickCount()) &&
            !NtUserAutoRotateScreen(Orientation.Reported))
        {
            DbgPrint("sensorservice: the screen does not turn: %lu\n", GetLastError());
        }
    }
    if (Present)
        NtUserSetSensorPresence(FALSE);
    return Error;
}

VOID
WINAPI
ServiceMain(
    _In_ DWORD Count,
    _In_reads_(Count) PWSTR *Arguments)
{
    DEV_BROADCAST_DEVICEINTERFACE_W Filter = { sizeof(Filter), DBT_DEVTYP_DEVICEINTERFACE };
    ACCELEROMETER Accelerometer;
    HDEVNOTIFY Notification = NULL;
    HANDLE Events[2];
    DWORD Error;

    UNREFERENCED_PARAMETER(Count);
    UNREFERENCED_PARAMETER(Arguments);
    StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    ArrivalEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    StatusHandle = RegisterServiceCtrlHandlerExW(SERVICE_NAME, Handler, NULL);
    if (StatusHandle && StopEvent && ArrivalEvent)
    {
        HidD_GetHidGuid(&Filter.dbcc_classguid);
        Notification = RegisterDeviceNotificationW(StatusHandle, &Filter, DEVICE_NOTIFY_SERVICE_HANDLE);
        if (!Notification)
            DbgPrint("sensorservice: sensors that come later are not seen: %lu\n", GetLastError());
        Report(SERVICE_RUNNING, ERROR_SUCCESS);
        Events[0] = StopEvent;
        Events[1] = ArrivalEvent;
        do
        {
            Error = AccelerometerOpen(&Accelerometer);
            if (Error == ERROR_SUCCESS)
            {
                Error = FollowDevice(&Accelerometer);
                AccelerometerClose(&Accelerometer);
            }
        } while (Error != ERROR_CANCELLED && WaitForMultipleObjects(ARRAYSIZE(Events), Events, FALSE, INFINITE) != WAIT_OBJECT_0);
        if (Notification)
            UnregisterDeviceNotification(Notification);
    }
    if (StatusHandle)
        Report(SERVICE_STOPPED, ERROR_SUCCESS);
    if (StopEvent)
        CloseHandle(StopEvent);
    if (ArrivalEvent)
        CloseHandle(ArrivalEvent);
}
