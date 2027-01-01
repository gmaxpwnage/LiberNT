/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which calls the program has to end
 * COPYRIGHT:   Copyright 2027 LiberNT
 */

#pragma once

#define HANG_UP_NONE                MAXDWORD
#define HANG_UP_TRIES               3
/* The radio can report a call some time after it was dialed */
#define HANG_UP_DIAL_MILLISECONDS   10000

typedef struct _HANG_UP
{
    /* Requests left to end the call with this number, 0 = it may go on */
    UCHAR Tries[MAXBYTE + 1];
    BOOLEAN Dialed;
    DWORD DialedAt;
    BOOLEAN EndsDialed;
} HANG_UP, *PHANG_UP;

/* A call was dialed that the radio has not reported yet */
VOID
HangUpNoteDial(
    _Inout_ PHANG_UP HangUp,
    _In_ DWORD Ticks);

VOID
HangUpCall(
    _Inout_ PHANG_UP HangUp,
    _In_ UCHAR Id);

/* The program closes: all calls but one that only rings, unless it is being answered */
VOID
HangUpAll(
    _Inout_ PHANG_UP HangUp,
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls,
    _In_ BOOLEAN Answering,
    _In_ DWORD Ticks);

/* To be called after each change of the calls. Returns the number of the call to end now, or HANG_UP_NONE. */
ULONG
HangUpNext(
    _Inout_ PHANG_UP HangUp,
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls,
    _In_ DWORD Ticks);

/* The radio has taken the request. While it is busy with another one it does not, which is no failed try. */
VOID
HangUpSent(
    _Inout_ PHANG_UP HangUp,
    _In_ ULONG Id);
