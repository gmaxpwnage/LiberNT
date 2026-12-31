/*
 * PROJECT:     LiberNT Phone Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests to the driver of the cellular radio
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* The first radio that can be opened, or INVALID_HANDLE_VALUE */
HANDLE
RadioOpen(VOID);

BOOL
RadioGetStatus(
    _In_ HANDLE Radio,
    _Out_ PCELLRADIO_STATUS Status);

/* Returns a Windows error */
DWORD
RadioRequest(
    _In_ HANDLE Radio,
    _In_ const CELLRADIO_REQUEST *Request,
    _Out_ PDWORD Number);

/* Takes the oldest message */
BOOL
RadioReadMessage(
    _In_ HANDLE Radio,
    _Out_ PCELLRADIO_MESSAGE Message);

/* Returns when the status is another than the one with the number Seen, when the time is over, or when Wake is set. FALSE if the radio is gone. */
BOOL
RadioWait(
    _In_ HANDLE Radio,
    _In_ HANDLE Wake,
    _In_ DWORD Milliseconds,
    _Inout_ PDWORD Seen);
