/*
 * PROJECT:     LiberNT Sensor Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads an accelerometer that is a HID sensor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "sensorservice.h"

#define ACCELEROMETER_INTERVAL      100

static
VOID
AccelerometerSelect(
    _In_ PACCELEROMETER Accelerometer,
    _In_ USAGE First,
    _In_ USAGE Last,
    _In_ USAGE Wanted)
{
    USAGE Usage;
    ULONG Count;

    for (Usage = First; Usage <= Last; ++Usage)
    {
        Count = 1;
        HidP_UnsetUsages(HidP_Feature, HID_USAGE_PAGE_SENSOR, 0, &Usage, &Count, Accelerometer->Preparsed, Accelerometer->Feature,
                         Accelerometer->Caps.FeatureReportByteLength);
    }
    Count = 1;
    if (HidP_SetUsages(HidP_Feature, HID_USAGE_PAGE_SENSOR, 0, &Wanted, &Count, Accelerometer->Preparsed, Accelerometer->Feature,
                       Accelerometer->Caps.FeatureReportByteLength) != HIDP_STATUS_SUCCESS)
    {
        DbgPrint("sensorservice: the accelerometer has no setting %x\n", Wanted);
    }
}

/* Sensors without these settings always report */
static
VOID
AccelerometerSwitch(
    _In_ PACCELEROMETER Accelerometer,
    _In_ BOOL On)
{
    HIDP_VALUE_CAPS Interval;
    USHORT Count = 1;
    ULONG Length = Accelerometer->Caps.FeatureReportByteLength;

    if (!Length || HidP_GetSpecificValueCaps(HidP_Feature, HID_USAGE_PAGE_SENSOR, 0, HID_USAGE_SENSORS_PROPERTY_REPORT_INTERVAL, &Interval,
                                             &Count, Accelerometer->Preparsed) != HIDP_STATUS_SUCCESS || !Count)
    {
        return;
    }
    ZeroMemory(Accelerometer->Feature, Length);
    Accelerometer->Feature[0] = Interval.ReportID;
    if (!HidD_GetFeature(Accelerometer->File, Accelerometer->Feature, Length))
    {
        DbgPrint("sensorservice: the settings of the accelerometer cannot be read: %lu\n", GetLastError());
        return;
    }
    if (On)
    {
        HidP_SetUsageValue(HidP_Feature, HID_USAGE_PAGE_SENSOR, 0, HID_USAGE_SENSORS_PROPERTY_REPORT_INTERVAL, ACCELEROMETER_INTERVAL,
                           Accelerometer->Preparsed, Accelerometer->Feature, Length);
        AccelerometerSelect(Accelerometer, HID_USAGE_SENSORS_POWER_STATE_UNDEFINED, HID_USAGE_SENSORS_POWER_STATE_D4_POWER_OFF,
                            HID_USAGE_SENSORS_POWER_STATE_D0_FULL_POWER);
    }
    AccelerometerSelect(Accelerometer, HID_USAGE_SENSORS_REPORTING_STATE_REPORT_NO_EVENTS, HID_USAGE_SENSORS_REPORTING_STATE_WAKE_ON_THRESHOLD_EVENTS,
                        On ? HID_USAGE_SENSORS_REPORTING_STATE_REPORT_ALL_EVENTS : HID_USAGE_SENSORS_REPORTING_STATE_REPORT_NO_EVENTS);
    if (!HidD_SetFeature(Accelerometer->File, Accelerometer->Feature, Length))
        DbgPrint("sensorservice: the accelerometer cannot be switched: %lu\n", GetLastError());
}

static
BOOL
AccelerometerTry(
    _Inout_ PACCELEROMETER Accelerometer,
    _In_ PCWSTR Path)
{
    Accelerometer->File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                                      FILE_FLAG_OVERLAPPED, NULL);
    if (Accelerometer->File == INVALID_HANDLE_VALUE)
        return FALSE;
    if (HidD_GetPreparsedData(Accelerometer->File, &Accelerometer->Preparsed))
    {
        if (HidP_GetCaps(Accelerometer->Preparsed, &Accelerometer->Caps) == HIDP_STATUS_SUCCESS &&
            Accelerometer->Caps.UsagePage == HID_USAGE_PAGE_SENSOR &&
            Accelerometer->Caps.Usage == HID_USAGE_SENSORS_MOTION_ACCELEROMETER_3D && Accelerometer->Caps.InputReportByteLength)
        {
            return TRUE;
        }
        HidD_FreePreparsedData(Accelerometer->Preparsed);
        Accelerometer->Preparsed = NULL;
    }
    CloseHandle(Accelerometer->File);
    Accelerometer->File = INVALID_HANDLE_VALUE;
    return FALSE;
}

/* TODO: tell the accelerometer of the display from one of a keyboard or another device */
DWORD
AccelerometerOpen(
    _Out_ PACCELEROMETER Accelerometer)
{
    GUID Class;
    PWSTR List = NULL, Path;
    ULONG Length;
    CONFIGRET Result;

    ZeroMemory(Accelerometer, sizeof(*Accelerometer));
    Accelerometer->File = INVALID_HANDLE_VALUE;
    HidD_GetHidGuid(&Class);
    do
    {
        if (List)
            HeapFree(GetProcessHeap(), 0, List);
        List = NULL;
        if (CM_Get_Device_Interface_List_SizeW(&Length, &Class, NULL, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || Length <= 1)
            return ERROR_FILE_NOT_FOUND;
        List = HeapAlloc(GetProcessHeap(), 0, Length * sizeof(WCHAR));
        if (!List)
            return ERROR_NOT_ENOUGH_MEMORY;
        Result = CM_Get_Device_Interface_ListW(&Class, NULL, List, Length, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    } while (Result == CR_BUFFER_SMALL);
    if (Result == CR_SUCCESS)
    {
        for (Path = List; *Path && !AccelerometerTry(Accelerometer, Path); Path += wcslen(Path) + 1);
    }
    HeapFree(GetProcessHeap(), 0, List);
    if (Accelerometer->File == INVALID_HANDLE_VALUE)
        return ERROR_FILE_NOT_FOUND;

    Accelerometer->Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    Accelerometer->Input = HeapAlloc(GetProcessHeap(), 0, Accelerometer->Caps.InputReportByteLength);
    Accelerometer->Feature = HeapAlloc(GetProcessHeap(), 0, max(Accelerometer->Caps.FeatureReportByteLength, 1));
    if (!Accelerometer->Event || !Accelerometer->Input || !Accelerometer->Feature)
    {
        AccelerometerClose(Accelerometer);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    AccelerometerSwitch(Accelerometer, TRUE);
    return ERROR_SUCCESS;
}

static
BOOL
AccelerometerParse(
    _In_ PACCELEROMETER Accelerometer,
    _Out_writes_(3) PLONG Gravity)
{
    static const USAGE Axes[3] =
    {
        HID_USAGE_SENSORS_DATA_FIELD_ACCELERATION_AXIS_X, HID_USAGE_SENSORS_DATA_FIELD_ACCELERATION_AXIS_Y,
        HID_USAGE_SENSORS_DATA_FIELD_ACCELERATION_AXIS_Z
    };
    HIDP_VALUE_CAPS Caps;
    USHORT Count;
    ULONG Value, Axis;

    for (Axis = 0; Axis < ARRAYSIZE(Axes); ++Axis)
    {
        Count = 1;
        if (HidP_GetSpecificValueCaps(HidP_Input, HID_USAGE_PAGE_SENSOR, 0, Axes[Axis], &Caps, &Count, Accelerometer->Preparsed) !=
            HIDP_STATUS_SUCCESS || !Count || !Caps.BitSize || Caps.BitSize > 32 ||
            HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_SENSOR, 0, Axes[Axis], &Value, Accelerometer->Preparsed, Accelerometer->Input,
                               Accelerometer->Caps.InputReportByteLength) != HIDP_STATUS_SUCCESS)
        {
            return FALSE;
        }
        /* All axes have the same unit, and only their proportions matter */
        Gravity[Axis] = (LONG)(Value << (32 - Caps.BitSize)) >> (32 - Caps.BitSize);
    }
    return TRUE;
}

DWORD
AccelerometerRead(
    _In_ PACCELEROMETER Accelerometer,
    _In_ HANDLE Stop,
    _Out_writes_(3) PLONG Gravity)
{
    HANDLE Events[2] = { Stop, Accelerometer->Event };
    OVERLAPPED Overlapped;
    DWORD Error, Length;

    do
    {
        ZeroMemory(&Overlapped, sizeof(Overlapped));
        Overlapped.hEvent = Accelerometer->Event;
        if (!ReadFile(Accelerometer->File, Accelerometer->Input, Accelerometer->Caps.InputReportByteLength, NULL, &Overlapped))
        {
            Error = GetLastError();
            if (Error != ERROR_IO_PENDING)
                return Error;
        }
        if (WaitForMultipleObjects(ARRAYSIZE(Events), Events, FALSE, INFINITE) == WAIT_OBJECT_0)
        {
            CancelIo(Accelerometer->File);
            GetOverlappedResult(Accelerometer->File, &Overlapped, &Length, TRUE);
            return ERROR_CANCELLED;
        }
        if (!GetOverlappedResult(Accelerometer->File, &Overlapped, &Length, TRUE))
            return GetLastError();
    } while (!AccelerometerParse(Accelerometer, Gravity));
    return ERROR_SUCCESS;
}

VOID
AccelerometerClose(
    _Inout_ PACCELEROMETER Accelerometer)
{
    if (Accelerometer->File == INVALID_HANDLE_VALUE)
        return;
    if (Accelerometer->Feature)
        AccelerometerSwitch(Accelerometer, FALSE);
    HidD_FreePreparsedData(Accelerometer->Preparsed);
    CloseHandle(Accelerometer->File);
    Accelerometer->File = INVALID_HANDLE_VALUE;
    if (Accelerometer->Event)
        CloseHandle(Accelerometer->Event);
    if (Accelerometer->Input)
        HeapFree(GetProcessHeap(), 0, Accelerometer->Input);
    if (Accelerometer->Feature)
        HeapFree(GetProcessHeap(), 0, Accelerometer->Feature);
}
