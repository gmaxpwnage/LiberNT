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

typedef struct _ACCELEROMETER
{
    HANDLE File;
    HANDLE Event;
    PHIDP_PREPARSED_DATA Preparsed;
    HIDP_CAPS Caps;
    PCHAR Input;
    PCHAR Feature;
} ACCELEROMETER, *PACCELEROMETER;

/* Finds the first accelerometer and switches it on. */
DWORD
AccelerometerOpen(
    _Out_ PACCELEROMETER Accelerometer);

/* Waits for a sample. ERROR_CANCELLED if Stop was set, any other error if the sensor is gone. */
DWORD
AccelerometerRead(
    _In_ PACCELEROMETER Accelerometer,
    _In_ HANDLE Stop,
    _Out_writes_(3) PLONG Gravity);

VOID
AccelerometerClose(
    _Inout_ PACCELEROMETER Accelerometer);
