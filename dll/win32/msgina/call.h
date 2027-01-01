/*
 * PROJECT:     LiberNT Logon GINA DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Telephone calls on the lock screen
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define CALL_NUMBER_LENGTH          40

typedef struct _CALL_STATE
{
    BOOL Present;
    BOOL Ringing;
    BOOL Answered;
    BOOL Muted;
    DWORD Id;
    DWORD Seconds;                      /* Since it was answered, at the time Ticks */
    DWORD Ticks;
    WCHAR Number[CALL_NUMBER_LENGTH + 1];
} CALL_STATE, *PCALL_STATE;

/* The user lets notifications like this appear above the lock */
BOOL
CallMayShow(
    _In_opt_ HANDLE UserToken);

/* The window gets the message whenever the call is another one. WParam is TRUE if a request has failed. */
VOID
CallWatch(
    _In_ HWND Window,
    _In_ UINT Message);

/* Does nothing if another window watches by now */
VOID
CallUnwatch(
    _In_ HWND Window);

VOID
CallGet(
    _Out_ PCALL_STATE State);

VOID
CallAnswer(
    _In_ DWORD Id);

/* Also declines */
VOID
CallEnd(
    _In_ DWORD Id);

/* The microphone, until the call ends */
VOID
CallMute(
    _In_ BOOL Muted);

#ifdef __cplusplus
}
#endif
