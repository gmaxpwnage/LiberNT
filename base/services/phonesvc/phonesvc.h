/*
 * PROJECT:     LiberNT Phone Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     State that the radio thread and the calls of programs share
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <windows.h>
#include <libernt/debug.h>
#include <libernt/drivers/cellradio.h>
#include "pdu.h"
#include "history.h"
#include "store.h"
#include "radio.h"

/* server.c */

RPC_STATUS
ServerStart(VOID);

VOID
ServerStop(VOID);

/* proximity.c */

VOID
ProximityStart(VOID);

VOID
ProximityStop(VOID);

/* Returns TRUE if the telephone is at the ear, where the display should stay off */
BOOL
ProximityFollowCalls(
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls);

VOID
ProximityNoteDisplay(
    _In_ BOOL On);

/* line.c */

VOID
LineInitialize(
    _In_z_ PCWSTR MissingPart);

/* Once no program can call any more */
VOID
LineFree(VOID);

/* Follows the radio until the event is set */
VOID
LineRun(
    _In_ HANDLE Stop);

/* These return a Windows error */

DWORD
LineWait(
    _In_ DWORD Seen,
    _In_ DWORD Milliseconds,
    _Out_ PDWORD Number);

DWORD
LineGetStatus(
    _Out_ PCELLRADIO_STATUS Status);

DWORD
LineRequest(
    _In_ const CELLRADIO_REQUEST *Request,
    _Out_ PDWORD Number);

DWORD
LineGetItem(
    _In_ DWORD After,
    _Out_ PDWORD Number,
    _Out_writes_z_(HISTORY_LINE_LENGTH) PWSTR Line);

DWORD
LineRemoveItems(
    _In_ DWORD Number);

DWORD
LineGetCall(
    _Out_ PDWORD Call,
    _Out_ PDWORD State,
    _Out_ PDWORD Seconds,
    _Out_ PDWORD Muted,
    _In_ DWORD Length,
    _Out_writes_z_(Length) PWSTR Number);
