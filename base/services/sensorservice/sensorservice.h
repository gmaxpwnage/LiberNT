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
#include "sensor.h"

/* Exactly one of the two is set, for as long as the display is on or off */
extern HANDLE DisplayOnEvent;
extern HANDLE DisplayOffEvent;

/* Fits the brightness of the built-in display to the ambient light until Stop is set. Wake makes it look at Enabled and for
 * new sensors. */
VOID
LightFollow(
    _In_ HANDLE Stop,
    _In_ HANDLE Wake,
    _In_ const volatile LONG *Enabled);
