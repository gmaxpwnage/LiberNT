/*
 * PROJECT:     LiberNT Sensor Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Fits the brightness of the built-in display to the ambient light
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "sensorservice.h"
#include <winioctl.h>
#include <ntddvdeo.h>
#include <sddl.h>
#include <libernt/rddm/rxgkmonitor.h>
#include "brightness.h"

#define LIGHT_INTERVAL              250
#define LIGHT_STEP_TIME             15
#define LIGHT_SETTLE_TIME           100

static
BOOL
LightGetBrightness(
    _In_ HANDLE Display,
    _Out_ PUCHAR Percent)
{
    DISPLAY_BRIGHTNESS Brightness;
    DWORD Length;

    *Percent = 0;
    if (!DeviceIoControl(Display, IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS, NULL, 0, &Brightness, sizeof(Brightness), &Length, NULL) ||
        Length < sizeof(Brightness))
    {
        return FALSE;
    }
    *Percent = (Brightness.ucDisplayPolicy & DISPLAYPOLICY_DC) ? Brightness.ucDCBrightness : Brightness.ucACBrightness;
    return TRUE;
}

static
BOOL
LightSetBrightness(
    _In_ HANDLE Display,
    _In_ UCHAR Percent)
{
    DISPLAY_BRIGHTNESS Brightness = { DISPLAYPOLICY_BOTH, Percent, Percent };
    DWORD Length;

    return DeviceIoControl(Display, IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS, &Brightness, sizeof(Brightness), NULL, 0, &Length, NULL);
}

/* Returns the last brightness that was set. It stops early when somebody else changes the brightness. */
static
UCHAR
LightMove(
    _In_ HANDLE Display,
    _In_ HANDLE Stop,
    _In_ const volatile LONG *Enabled,
    _In_ UCHAR From,
    _In_ UCHAR To)
{
    UCHAR Now = From, Next;

    while (Now != To && *Enabled)
    {
        Next = Now < To ? Now + 1 : Now - 1;
        if (!LightSetBrightness(Display, Next))
        {
            DbgPrint("sensorservice: the brightness does not change: %lu\n", GetLastError());
            break;
        }
        Now = Next;
        if (WaitForSingleObject(Stop, LIGHT_STEP_TIME) == WAIT_OBJECT_0 || !LightGetBrightness(Display, &Next) || Next != Now)
            break;
    }
    return Now;
}

static
DWORD
LightFollowSensor(
    _In_ PSENSOR Sensor,
    _In_ HANDLE Moving,
    _In_ HANDLE Stop,
    _In_ HANDLE Wake,
    _In_ const volatile LONG *Enabled)
{
    static const USAGE Field = HID_USAGE_SENSORS_DATA_FIELD_ILLUMINANCE;
    const LONG Exponent = SensorExponent(Sensor, Field);
    ADAPTIVE_BRIGHTNESS State;
    BOOL Started = FALSE;
    UCHAR Current, Known = 0, Target;
    HANDLE Display;
    LONG Value;
    DWORD Error;

    BrightnessReset(&State);
    for (;;)
    {
        Error = SensorRead(Sensor, Wake, INFINITE, 1, &Field, &Value);
        if (Error == ERROR_CANCELLED && *Enabled && WaitForSingleObject(Stop, 0) != WAIT_OBJECT_0)
            continue;
        if (Error != ERROR_SUCCESS)
            return Error;
        Display = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, 0, NULL);
        if (Display == INVALID_HANDLE_VALUE)
            continue;
        if (!LightGetBrightness(Display, &Current))
        {
            CloseHandle(Display);
            continue;
        }
        if (Started && Current != Known)
            BrightnessChosen(&State, Current);
        BrightnessLight(&State, BrightnessCentilux(Value, Exponent));
        Target = BrightnessTarget(&State);
        Known = Current;
        Started = TRUE;
        if (Target != Current)
        {
            SetEvent(Moving);
            Known = LightMove(Display, Stop, Enabled, Current, Target);
            WaitForSingleObject(Stop, LIGHT_SETTLE_TIME);
            ResetEvent(Moving);
        }
        CloseHandle(Display);
    }
}

/* The shell shows no indicator while this event is set, and Settings has a switch once it exists */
static
HANDLE
LightCreateEvent(VOID)
{
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes) };
    HANDLE Event;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;0x00100000;;;WD)", SDDL_REVISION_1,
                                                              &Attributes.lpSecurityDescriptor, NULL))
    {
        return NULL;
    }
    Event = CreateEventW(&Attributes, TRUE, FALSE, L"Global\\" RXGK_ADAPTIVE_BRIGHTNESS_EVENT);
    LocalFree(Attributes.lpSecurityDescriptor);
    return Event;
}

VOID
LightFollow(
    _In_ HANDLE Stop,
    _In_ HANDLE Wake,
    _In_ const volatile LONG *Enabled)
{
    HANDLE Moving = NULL;
    SENSOR Sensor;

    do
    {
        if (SensorOpen(&Sensor, HID_USAGE_SENSORS_LIGHT_AMBIENT_LIGHT, LIGHT_INTERVAL, DisplayOnEvent, DisplayOffEvent) !=
            ERROR_SUCCESS)
            continue;
        if (!Moving)
            Moving = LightCreateEvent();
        if (Moving && *Enabled)
            LightFollowSensor(&Sensor, Moving, Stop, Wake, Enabled);
        SensorClose(&Sensor);
        if (WaitForSingleObject(Stop, 0) == WAIT_OBJECT_0)
            break;
    } while (WaitForSingleObject(Wake, INFINITE) == WAIT_OBJECT_0 && WaitForSingleObject(Stop, 0) != WAIT_OBJECT_0);
    if (Moving)
        CloseHandle(Moving);
}
