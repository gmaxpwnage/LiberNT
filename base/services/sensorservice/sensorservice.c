/*
 * PROJECT:     LiberNT Sensor Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Service that turns the screen with the device and fits its brightness to the light
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "sensorservice.h"
#include <stdlib.h>
#include "orientation.h"

#define SERVICE_NAME                L"SensorService"
#define ACCELEROMETER_INTERVAL      100

static const GUID AdaptiveBrightnessGuid =
    { 0xFBD9AA66, 0x9553, 0x4097, { 0xBA, 0x44, 0xED, 0x6E, 0x9D, 0x65, 0xEA, 0xB8 } };

BOOL WINAPI NtUserAutoRotateScreen(ULONG Direction);
BOOL WINAPI NtUserSetSensorPresence(BOOL Present);

static const GUID ConsoleDisplayStateGuid =
    { 0x6FE69556, 0x704A, 0x47A0, { 0x8F, 0x24, 0xC2, 0x8D, 0x93, 0x6F, 0xDA, 0x47 } };

HANDLE DisplayOnEvent;
HANDLE DisplayOffEvent;

static SERVICE_STATUS_HANDLE StatusHandle;
static HANDLE StopEvent;
static HANDLE ArrivalEvent;
static HANDLE LightEvent;
static volatile LONG LightEnabled = TRUE;

static
VOID
Report(
    _In_ DWORD State,
    _In_ DWORD Error)
{
    SERVICE_STATUS Status = { SERVICE_WIN32_SHARE_PROCESS, State };

    if (State == SERVICE_RUNNING)
        Status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_POWEREVENT;
    if (State == SERVICE_START_PENDING || State == SERVICE_STOP_PENDING)
        Status.dwWaitHint = 5000;
    Status.dwWin32ExitCode = Error;
    SetServiceStatus(StatusHandle, &Status);
}

static
VOID
NoteDisplay(
    _In_ BOOL On)
{
    ResetEvent(On ? DisplayOffEvent : DisplayOnEvent);
    SetEvent(On ? DisplayOnEvent : DisplayOffEvent);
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
    const POWERBROADCAST_SETTING *Setting = EventData;

    UNREFERENCED_PARAMETER(Context);
    switch (Control)
    {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            Report(SERVICE_STOP_PENDING, ERROR_SUCCESS);
            SetEvent(StopEvent);
            SetEvent(LightEvent);
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_DEVICEEVENT:
            if (EventType == DBT_DEVICEARRIVAL)
            {
                SetEvent(ArrivalEvent);
                SetEvent(LightEvent);
            }
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_POWEREVENT:
            if (EventType == PBT_POWERSETTINGCHANGE && Setting && IsEqualGUID(&Setting->PowerSetting, &AdaptiveBrightnessGuid) &&
                Setting->DataLength >= sizeof(DWORD))
            {
                InterlockedExchange(&LightEnabled, *(const UNALIGNED DWORD *)Setting->Data != 0);
                SetEvent(LightEvent);
            }
            else if (EventType == PBT_POWERSETTINGCHANGE && Setting &&
                     IsEqualGUID(&Setting->PowerSetting, &ConsoleDisplayStateGuid) && Setting->DataLength >= sizeof(DWORD))
            {
                NoteDisplay(*(const UNALIGNED DWORD *)Setting->Data != 0);
            }
            return ERROR_SUCCESS;

        case SERVICE_CONTROL_INTERROGATE:
            return ERROR_SUCCESS;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static
DWORD
FollowDevice(
    _In_ PSENSOR Accelerometer)
{
    static const USAGE Axes[3] =
    {
        HID_USAGE_SENSORS_DATA_FIELD_ACCELERATION_AXIS_X, HID_USAGE_SENSORS_DATA_FIELD_ACCELERATION_AXIS_Y,
        HID_USAGE_SENSORS_DATA_FIELD_ACCELERATION_AXIS_Z
    };
    ORIENTATION Orientation;
    LONG Gravity[3];
    BOOL Present = FALSE;
    DWORD Error;

    /* All axes have the same unit, and only their proportions matter */
    OrientationReset(&Orientation);
    while ((Error = SensorRead(Accelerometer, StopEvent, INFINITE, ARRAYSIZE(Axes), Axes, Gravity)) == ERROR_SUCCESS)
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

static
DWORD
WINAPI
LightThread(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    LightFollow(StopEvent, LightEvent, &LightEnabled);
    return ERROR_SUCCESS;
}

VOID
WINAPI
ServiceMain(
    _In_ DWORD Count,
    _In_reads_(Count) PWSTR *Arguments)
{
    DEV_BROADCAST_DEVICEINTERFACE_W Filter = { sizeof(Filter), DBT_DEVTYP_DEVICEINTERFACE };
    SENSOR Accelerometer;
    HDEVNOTIFY Notification = NULL;
    HPOWERNOTIFY PowerNotification = NULL, DisplayNotification = NULL;
    HANDLE Events[2], Light;
    DWORD Error;

    UNREFERENCED_PARAMETER(Count);
    UNREFERENCED_PARAMETER(Arguments);
    StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    ArrivalEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    LightEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    DisplayOnEvent = CreateEventW(NULL, TRUE, TRUE, NULL);
    DisplayOffEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    InterlockedExchange(&LightEnabled, TRUE);
    StatusHandle = RegisterServiceCtrlHandlerExW(SERVICE_NAME, Handler, NULL);
    if (StatusHandle && StopEvent && ArrivalEvent && LightEvent && DisplayOnEvent && DisplayOffEvent)
    {
        HidD_GetHidGuid(&Filter.dbcc_classguid);
        Notification = RegisterDeviceNotificationW(StatusHandle, &Filter, DEVICE_NOTIFY_SERVICE_HANDLE);
        if (!Notification)
            DbgPrint("sensorservice: sensors that come later are not seen: %lu\n", GetLastError());
        Report(SERVICE_RUNNING, ERROR_SUCCESS);
        PowerNotification = RegisterPowerSettingNotification(StatusHandle, &AdaptiveBrightnessGuid, DEVICE_NOTIFY_SERVICE_HANDLE);
        if (!PowerNotification)
            DbgPrint("sensorservice: adaptive brightness cannot be switched off: %lu\n", GetLastError());
        DisplayNotification = RegisterPowerSettingNotification(StatusHandle, &ConsoleDisplayStateGuid, DEVICE_NOTIFY_SERVICE_HANDLE);
        if (!DisplayNotification)
            DbgPrint("sensorservice: the sensors go on while the display is off: %lu\n", GetLastError());
        Light = CreateThread(NULL, 0, LightThread, NULL, 0, NULL);
        if (!Light)
            DbgPrint("sensorservice: the brightness does not follow the light: %lu\n", GetLastError());
        Events[0] = StopEvent;
        Events[1] = ArrivalEvent;
        do
        {
            Error = SensorOpen(&Accelerometer, HID_USAGE_SENSORS_MOTION_ACCELEROMETER_3D, ACCELEROMETER_INTERVAL,
                               DisplayOnEvent, DisplayOffEvent);
            if (Error == ERROR_SUCCESS)
            {
                Error = FollowDevice(&Accelerometer);
                SensorClose(&Accelerometer);
            }
        } while (Error != ERROR_CANCELLED && WaitForMultipleObjects(ARRAYSIZE(Events), Events, FALSE, INFINITE) != WAIT_OBJECT_0);
        if (Light)
        {
            WaitForSingleObject(Light, INFINITE);
            CloseHandle(Light);
        }
        if (DisplayNotification)
            UnregisterPowerSettingNotification(DisplayNotification);
        if (PowerNotification)
            UnregisterPowerSettingNotification(PowerNotification);
        if (Notification)
            UnregisterDeviceNotification(Notification);
    }
    if (StatusHandle)
        Report(SERVICE_STOPPED, ERROR_SUCCESS);
    if (StopEvent)
        CloseHandle(StopEvent);
    if (ArrivalEvent)
        CloseHandle(ArrivalEvent);
    if (LightEvent)
        CloseHandle(LightEvent);
    if (DisplayOnEvent)
        CloseHandle(DisplayOnEvent);
    if (DisplayOffEvent)
        CloseHandle(DisplayOffEvent);
}
