/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests to the driver of the cellular radio
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* Returns INVALID_HANDLE_VALUE if there is no radio */
HANDLE
PhoneOpen(VOID);

BOOL
PhoneGetStatus(
    _In_ HANDLE Radio,
    _Out_ PQCCELL_STATUS Status);

/* These return the number that QCCELL_STATUS.RequestDone will have, 0 on failure. One request of a class at a time: ERROR_BUSY. */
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

/* Takes the oldest message. Returns FALSE if there is none. One that cannot be read has no sender and no text. */
BOOL
PhoneReadMessage(
    _In_ HANDLE Radio,
    _Out_ PPDU_MESSAGE Message);
