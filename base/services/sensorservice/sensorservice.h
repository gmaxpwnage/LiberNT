/*
 * PROJECT:     LiberNT Sensor Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Parts of the service
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <wingdi.h>
#include <winuser.h>
#include <dbt.h>
#include <cfgmgr32.h>
#include <ndk/rtlfuncs.h>
#include <hidsdi.h>
#include <hidusage.h>

typedef struct _SENSOR
{
    HANDLE File;
    HANDLE Event;
    PHIDP_PREPARSED_DATA Preparsed;
    HIDP_CAPS Caps;
    PCHAR Input;
    PCHAR Feature;
    ULONG Interval;
} SENSOR, *PSENSOR;

/* Exactly one of the two is set, for as long as the display is on or off */
extern HANDLE DisplayOnEvent;
extern HANDLE DisplayOffEvent;

/* Finds the first sensor of a kind and switches it on. It reports every Interval milliseconds. */
DWORD
SensorOpen(
    _Out_ PSENSOR Sensor,
    _In_ USAGE Usage,
    _In_ ULONG Interval);

/* Waits for a sample, with the sensor switched off while the display is off. ERROR_CANCELLED if Cancel was set, any other error if the sensor is gone. */
DWORD
SensorRead(
    _In_ PSENSOR Sensor,
    _In_ HANDLE Cancel,
    _In_ ULONG Count,
    _In_reads_(Count) const USAGE *Fields,
    _Out_writes_(Count) PLONG Values);

/* The power of ten that the values of a field are multiplied with. */
LONG
SensorExponent(
    _In_ PSENSOR Sensor,
    _In_ USAGE Field);

VOID
SensorClose(
    _Inout_ PSENSOR Sensor);

/* Fits the brightness of the built-in display to the ambient light until Stop is set. Wake makes it look at Enabled and for
 * new sensors. */
VOID
LightFollow(
    _In_ HANDLE Stop,
    _In_ HANDLE Wake,
    _In_ const volatile LONG *Enabled);
