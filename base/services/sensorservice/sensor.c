/*
 * PROJECT:     LiberNT Sensor Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads a HID sensor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <cfgmgr32.h>
#include <ndk/rtlfuncs.h>
#include "sensor.h"

static
VOID
SensorSelect(
    _In_ PSENSOR Sensor,
    _In_ USAGE First,
    _In_ USAGE Last,
    _In_ USAGE Wanted)
{
    USAGE Usage;
    ULONG Count;

    for (Usage = First; Usage <= Last; ++Usage)
    {
        Count = 1;
        HidP_UnsetUsages(HidP_Feature, HID_USAGE_PAGE_SENSOR, 0, &Usage, &Count, Sensor->Preparsed, Sensor->Feature,
                         Sensor->Caps.FeatureReportByteLength);
    }
    Count = 1;
    if (HidP_SetUsages(HidP_Feature, HID_USAGE_PAGE_SENSOR, 0, &Wanted, &Count, Sensor->Preparsed, Sensor->Feature,
                       Sensor->Caps.FeatureReportByteLength) != HIDP_STATUS_SUCCESS)
    {
        DbgPrint("sensorservice: sensor %x has no setting %x\n", Sensor->Caps.Usage, Wanted);
    }
}

/* Sensors without these settings always report */
static
VOID
SensorSwitch(
    _In_ PSENSOR Sensor,
    _In_ BOOL On)
{
    HIDP_VALUE_CAPS Interval;
    USHORT Count = 1;
    ULONG Length = Sensor->Caps.FeatureReportByteLength;

    if (!Length || HidP_GetSpecificValueCaps(HidP_Feature, HID_USAGE_PAGE_SENSOR, 0, HID_USAGE_SENSORS_PROPERTY_REPORT_INTERVAL, &Interval,
                                             &Count, Sensor->Preparsed) != HIDP_STATUS_SUCCESS || !Count)
    {
        return;
    }
    ZeroMemory(Sensor->Feature, Length);
    Sensor->Feature[0] = Interval.ReportID;
    if (!HidD_GetFeature(Sensor->File, Sensor->Feature, Length))
    {
        DbgPrint("sensorservice: the settings of sensor %x cannot be read: %lu\n", Sensor->Caps.Usage, GetLastError());
        return;
    }
    if (On)
    {
        HidP_SetUsageValue(HidP_Feature, HID_USAGE_PAGE_SENSOR, 0, HID_USAGE_SENSORS_PROPERTY_REPORT_INTERVAL, Sensor->Interval,
                           Sensor->Preparsed, Sensor->Feature, Length);
        SensorSelect(Sensor, HID_USAGE_SENSORS_POWER_STATE_UNDEFINED, HID_USAGE_SENSORS_POWER_STATE_D4_POWER_OFF,
                            HID_USAGE_SENSORS_POWER_STATE_D0_FULL_POWER);
    }
    SensorSelect(Sensor, HID_USAGE_SENSORS_REPORTING_STATE_REPORT_NO_EVENTS, HID_USAGE_SENSORS_REPORTING_STATE_WAKE_ON_THRESHOLD_EVENTS,
                        On ? HID_USAGE_SENSORS_REPORTING_STATE_REPORT_ALL_EVENTS : HID_USAGE_SENSORS_REPORTING_STATE_REPORT_NO_EVENTS);
    if (!HidD_SetFeature(Sensor->File, Sensor->Feature, Length))
        DbgPrint("sensorservice: sensor %x cannot be switched: %lu\n", Sensor->Caps.Usage, GetLastError());
}

static
BOOL
SensorTry(
    _Inout_ PSENSOR Sensor,
    _In_ USAGE Usage,
    _In_ PCWSTR Path)
{
    Sensor->File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                                      FILE_FLAG_OVERLAPPED, NULL);
    if (Sensor->File == INVALID_HANDLE_VALUE)
        return FALSE;
    if (HidD_GetPreparsedData(Sensor->File, &Sensor->Preparsed))
    {
        if (HidP_GetCaps(Sensor->Preparsed, &Sensor->Caps) == HIDP_STATUS_SUCCESS &&
            Sensor->Caps.UsagePage == HID_USAGE_PAGE_SENSOR &&
            Sensor->Caps.Usage == Usage && Sensor->Caps.InputReportByteLength)
        {
            return TRUE;
        }
        HidD_FreePreparsedData(Sensor->Preparsed);
        Sensor->Preparsed = NULL;
    }
    CloseHandle(Sensor->File);
    Sensor->File = INVALID_HANDLE_VALUE;
    return FALSE;
}

/* TODO: tell the sensors of the display from those of a keyboard or another device */
DWORD
SensorOpen(
    _Out_ PSENSOR Sensor,
    _In_ USAGE Usage,
    _In_ ULONG Interval,
    _In_opt_ HANDLE DisplayOn,
    _In_opt_ HANDLE DisplayOff)
{
    GUID Class;
    PWSTR List = NULL, Path;
    ULONG Length;
    CONFIGRET Result;

    ZeroMemory(Sensor, sizeof(*Sensor));
    Sensor->Interval = Interval;
    Sensor->DisplayOn = DisplayOn;
    Sensor->DisplayOff = DisplayOff;
    Sensor->File = INVALID_HANDLE_VALUE;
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
        for (Path = List; *Path && !SensorTry(Sensor, Usage, Path); Path += wcslen(Path) + 1);
    }
    HeapFree(GetProcessHeap(), 0, List);
    if (Sensor->File == INVALID_HANDLE_VALUE)
        return ERROR_FILE_NOT_FOUND;

    Sensor->Event = CreateEventW(NULL, TRUE, FALSE, NULL);
    Sensor->Input = HeapAlloc(GetProcessHeap(), 0, Sensor->Caps.InputReportByteLength);
    Sensor->Feature = HeapAlloc(GetProcessHeap(), 0, max(Sensor->Caps.FeatureReportByteLength, 1));
    if (!Sensor->Event || !Sensor->Input || !Sensor->Feature)
    {
        SensorClose(Sensor);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    SensorSwitch(Sensor, TRUE);
    return ERROR_SUCCESS;
}

static
BOOL
SensorParse(
    _In_ PSENSOR Sensor,
    _In_ ULONG Count,
    _In_reads_(Count) const USAGE *Fields,
    _Out_writes_(Count) PLONG Values)
{
    HIDP_VALUE_CAPS Caps;
    USHORT Found;
    ULONG Value, Index;

    for (Index = 0; Index < Count; ++Index)
    {
        Found = 1;
        if (HidP_GetSpecificValueCaps(HidP_Input, HID_USAGE_PAGE_SENSOR, 0, Fields[Index], &Caps, &Found, Sensor->Preparsed) !=
            HIDP_STATUS_SUCCESS || !Found || !Caps.BitSize || Caps.BitSize > 32 ||
            HidP_GetUsageValue(HidP_Input, HID_USAGE_PAGE_SENSOR, 0, Fields[Index], &Value, Sensor->Preparsed, Sensor->Input,
                               Sensor->Caps.InputReportByteLength) != HIDP_STATUS_SUCCESS)
        {
            return FALSE;
        }
        Values[Index] = (LONG)(Value << (32 - Caps.BitSize)) >> (32 - Caps.BitSize);
    }
    return TRUE;
}

BOOL
SensorHas(
    _In_ PSENSOR Sensor,
    _In_ USAGE Field)
{
    HIDP_VALUE_CAPS Caps;
    USHORT Found = 1;

    return HidP_GetSpecificValueCaps(HidP_Input, HID_USAGE_PAGE_SENSOR, 0, Field, &Caps, &Found, Sensor->Preparsed) ==
           HIDP_STATUS_SUCCESS && Found;
}

/* The unit exponent of a HID report descriptor has four bits */
LONG
SensorExponent(
    _In_ PSENSOR Sensor,
    _In_ USAGE Field)
{
    HIDP_VALUE_CAPS Caps;
    USHORT Found = 1;

    if (HidP_GetSpecificValueCaps(HidP_Input, HID_USAGE_PAGE_SENSOR, 0, Field, &Caps, &Found, Sensor->Preparsed) !=
        HIDP_STATUS_SUCCESS || !Found)
    {
        return 0;
    }
    return (LONG)(Caps.UnitsExp << 28) >> 28;
}

/* Nobody looks at the screen: the sensor rests until the display is back on. FALSE if Cancel was set. */
static
BOOL
SensorRest(
    _In_ PSENSOR Sensor,
    _In_ HANDLE Cancel)
{
    HANDLE Events[2] = { Cancel, Sensor->DisplayOn };

    SensorSwitch(Sensor, FALSE);
    if (WaitForMultipleObjects(ARRAYSIZE(Events), Events, FALSE, INFINITE) == WAIT_OBJECT_0)
        return FALSE;
    SensorSwitch(Sensor, TRUE);
    return TRUE;
}

DWORD
SensorRead(
    _In_ PSENSOR Sensor,
    _In_ HANDLE Cancel,
    _In_ DWORD Milliseconds,
    _In_ ULONG Count,
    _In_reads_(Count) const USAGE *Fields,
    _Out_writes_(Count) PLONG Values)
{
    HANDLE Events[3] = { Sensor->Event, Cancel, Sensor->DisplayOff };
    OVERLAPPED Overlapped;
    DWORD Error, Length, Wait;

    for (;;)
    {
        if (Sensor->DisplayOff && WaitForSingleObject(Sensor->DisplayOff, 0) == WAIT_OBJECT_0 && !SensorRest(Sensor, Cancel))
            return ERROR_CANCELLED;
        ZeroMemory(&Overlapped, sizeof(Overlapped));
        Overlapped.hEvent = Sensor->Event;
        if (!ReadFile(Sensor->File, Sensor->Input, Sensor->Caps.InputReportByteLength, NULL, &Overlapped))
        {
            Error = GetLastError();
            if (Error != ERROR_IO_PENDING)
                return Error;
        }
        Wait = WaitForMultipleObjects(Sensor->DisplayOff ? 3 : 2, Events, FALSE, Milliseconds);
        if (Wait != WAIT_OBJECT_0)
            CancelIo(Sensor->File);
        if (GetOverlappedResult(Sensor->File, &Overlapped, &Length, TRUE))
        {
            /* A sensor that only tells changes does not repeat the sample */
            if (Wait == WAIT_OBJECT_0 + 1)
                SetEvent(Cancel);
            if (SensorParse(Sensor, Count, Fields, Values))
                return ERROR_SUCCESS;
            continue;
        }
        Error = GetLastError();
        if (Wait == WAIT_OBJECT_0 || Error != ERROR_OPERATION_ABORTED)
            return Error;
        if (Wait == WAIT_TIMEOUT)
            return WAIT_TIMEOUT;
        if (Wait != WAIT_OBJECT_0 + 2)
            return ERROR_CANCELLED;
    }
}

VOID
SensorClose(
    _Inout_ PSENSOR Sensor)
{
    if (Sensor->File == INVALID_HANDLE_VALUE)
        return;
    if (Sensor->Feature)
        SensorSwitch(Sensor, FALSE);
    HidD_FreePreparsedData(Sensor->Preparsed);
    CloseHandle(Sensor->File);
    Sensor->File = INVALID_HANDLE_VALUE;
    if (Sensor->Event)
        CloseHandle(Sensor->Event);
    if (Sensor->Input)
        HeapFree(GetProcessHeap(), 0, Sensor->Input);
    if (Sensor->Feature)
        HeapFree(GetProcessHeap(), 0, Sensor->Feature);
}
