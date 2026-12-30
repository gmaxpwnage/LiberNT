/*
 * PROJECT:     LiberNT Logon GINA DLL
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Fingers on the lock and sign-in screens
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <winbio_types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _FINGER_RESULT
{
    HRESULT Status;
    WCHAR User[UNLEN + 1];
    WCHAR Domain[MAX_COMPUTERNAME_LENGTH + 1];
} FINGER_RESULT, *PFINGER_RESULT;

typedef struct _FINGER_LISTENER *PFINGER_LISTENER;

/* The window gets the message for each touch, with a FINGER_RESULT to free */
PFINGER_LISTENER
FingerListen(
    _In_ HWND Window,
    _In_ UINT Message);

VOID
FingerStop(
    _In_opt_ PFINGER_LISTENER Listener);

BOOL
FingerIsEnrolled(
    _In_ PCWSTR User);

VOID
FingerPasswordAccepted(VOID);

#ifdef __cplusplus
}
#endif
