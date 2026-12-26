/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Text messages as the cellular network carries them (3GPP TS 23.040 and 23.038)
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define PDU_MAXIMUM                 255
#define PDU_NUMBER_LENGTH           20
#define PDU_TEXT_LENGTH             160
#define PDU_PART_COUNT              255

typedef struct _PDU_MESSAGE
{
    WCHAR Sender[PDU_NUMBER_LENGTH + 2];
    WCHAR Text[PDU_TEXT_LENGTH + 1];
    USHORT Year;
    UCHAR Month;
    UCHAR Day;
    UCHAR Hour;
    UCHAR Minute;
    UCHAR Second;
    SHORT ZoneMinutes;                  /* Local time minus universal time */
    /* A long message comes in parts with the same reference. Part counts from 1. */
    USHORT Reference;
    UCHAR Part;
    UCHAR PartCount;
} PDU_MESSAGE, *PPDU_MESSAGE;

/* How many messages the text needs, 0 if it is too long */
ULONG
PduCountParts(
    _In_z_ const WCHAR *Text);

/* Starts with the service center, which is left to the modem. Part counts from 0. Returns the length, 0 if the number or the part is not valid. */
ULONG
PduEncode(
    _In_z_ const WCHAR *Number,
    _In_z_ const WCHAR *Text,
    _In_ UCHAR Reference,
    _In_ ULONG Part,
    _Out_writes_bytes_(PDU_MAXIMUM) PUCHAR Pdu);

/* A received message, without a service center in front */
BOOLEAN
PduDecode(
    _In_reads_bytes_(Length) const UCHAR *Pdu,
    _In_ ULONG Length,
    _Out_ PPDU_MESSAGE Message);
