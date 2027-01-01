/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests to the Phone Service
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* Returns INVALID_HANDLE_VALUE if there is no radio, or its service does not run */
HANDLE
PhoneOpen(VOID);

VOID
PhoneClose(
    _In_ HANDLE Radio);

/* Returns when something is new, or after some time. Start with 0. FALSE if the service is gone. */
BOOL
PhoneWait(
    _In_ HANDLE Radio,
    _Inout_ PDWORD Seen);

BOOL
PhoneGetStatus(
    _In_ HANDLE Radio,
    _Out_ PCELLRADIO_STATUS Status);

/* The string for the state of the connection, IDS_STATUS if there is one */
UINT
PhoneStatusString(
    _In_ const CELLRADIO_STATUS *Status);

/* These return the number that CELLRADIO_STATUS.RequestDone will have, 0 on failure. One request of a class at a time: ERROR_BUSY. */
ULONG
PhoneDial(
    _In_ HANDLE Radio,
    _In_z_ PCWSTR Number);

ULONG
PhoneAnswer(
    _In_ HANDLE Radio,
    _In_ ULONG Call);

ULONG
PhoneEnd(
    _In_ HANDLE Radio,
    _In_ ULONG Call);

/* Part counts from 0, up to PduCountParts */
ULONG
PhoneSendPart(
    _In_ HANDLE Radio,
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Text,
    _In_ UCHAR Reference,
    _In_ ULONG Part);

/* The keys 0 to 9, * and #, to the other side of a call */
ULONG
PhoneSendTones(
    _In_ HANDLE Radio,
    _In_ ULONG Call,
    _In_z_ PCWSTR Keys);

/* Turns the microphone off or on, until the call ends */
ULONG
PhoneMute(
    _In_ HANDLE Radio,
    _In_ BOOL Muted);

/* The first message or ended call behind the one with the number After, as a line of the history. Returns FALSE if there is none. */
BOOL
PhoneGetItem(
    _In_ HANDLE Radio,
    _In_ DWORD After,
    _Out_ PDWORD Number,
    _Out_writes_z_(HISTORY_LINE_LENGTH) PWSTR Line);

/* The service forgets the items up to this one, so they have to be saved before */
BOOL
PhoneRemoveItems(
    _In_ HANDLE Radio,
    _In_ DWORD Number);
