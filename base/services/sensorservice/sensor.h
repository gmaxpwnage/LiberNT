/*
 * PROJECT:     LiberNT Sensor Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reads a HID sensor, also for other services
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <windef.h>
#include <winbase.h>
#include <hidsdi.h>
#include <hidusage.h>

typedef struct _SENSOR
{
    HANDLE File;
    HANDLE Event;
    HANDLE DisplayOn;
    HANDLE DisplayOff;
    PHIDP_PREPARSED_DATA Preparsed;
    HIDP_CAPS Caps;
    PCHAR Input;
    PCHAR Feature;
    ULONG Interval;
} SENSOR, *PSENSOR;

/* Finds the first sensor of a kind and switches it on. It reports every Interval milliseconds. With the two events, of which exactly
 * one is set, it is switched off for as long as the display is off. */
DWORD
SensorOpen(
    _Out_ PSENSOR Sensor,
    _In_ USAGE Usage,
    _In_ ULONG Interval,
    _In_opt_ HANDLE DisplayOn,
    _In_opt_ HANDLE DisplayOff);

/* Waits for a sample. ERROR_CANCELLED if Cancel was set, WAIT_TIMEOUT if the time is over, any other error if the sensor is gone.
 * A sample that comes at the same time as Cancel is returned, and Cancel is set again. */
DWORD
SensorRead(
    _In_ PSENSOR Sensor,
    _In_ HANDLE Cancel,
    _In_ DWORD Milliseconds,
    _In_ ULONG Count,
    _In_reads_(Count) const USAGE *Fields,
    _Out_writes_(Count) PLONG Values);

/* Whether the samples have the field. SensorRead needs all fields that it is asked for. */
BOOL
SensorHas(
    _In_ PSENSOR Sensor,
    _In_ USAGE Field);

/* The power of ten that the values of a field are multiplied with. */
LONG
SensorExponent(
    _In_ PSENSOR Sensor,
    _In_ USAGE Field);

VOID
SensorClose(
    _Inout_ PSENSOR Sensor);
