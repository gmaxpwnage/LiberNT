/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Closing the Phone app ends every call, also one that was just dialed
 * COPYRIGHT:   Copyright 2027 LiberNT
 */

#include <windows.h>
#include <string.h>
#include <hostcheck.h>
#include "base/applications/phone/hangup.c"

static HANG_UP HangUp;
static CELLRADIO_CALL Calls[CELLRADIO_CALL_COUNT];

static void Set(ULONG Index, UCHAR Id, UCHAR State, UCHAR Incoming)
{
    Calls[Index].Id = Id, Calls[Index].State = State, Calls[Index].Incoming = Incoming;
}

static void Reset(void)
{
    memset(&HangUp, 0, sizeof(HangUp));
    memset(Calls, 0, sizeof(Calls));
}

int main(void)
{
    ULONG Try;

    /* Nobody asked for it */
    Set(0, 1, CELLRADIO_CALL_ACTIVE, FALSE);
    HOST_CHECK(HangUpNext(&HangUp, Calls, 0) == HANG_UP_NONE);

    /* An active and a held call, one after the other. A busy radio does not use up a try. */
    Set(1, 2, CELLRADIO_CALL_HELD, TRUE);
    HangUpAll(&HangUp, Calls, FALSE, 0);
    for (Try = 0; Try < 10; ++Try)
        HOST_CHECK(HangUpNext(&HangUp, Calls, 0) == 1);
    HangUpSent(&HangUp, 1);
    Set(0, 1, CELLRADIO_CALL_DISCONNECTING, FALSE);
    HOST_CHECK(HangUpNext(&HangUp, Calls, 0) == 2);
    HangUpSent(&HangUp, 2);
    memset(Calls, 0, sizeof(Calls));
    HOST_CHECK(HangUpNext(&HangUp, Calls, 0) == HANG_UP_NONE);
    /* A later call with the same number goes on */
    Set(0, 1, CELLRADIO_CALL_ACTIVE, FALSE);
    HOST_CHECK(HangUpNext(&HangUp, Calls, 0) == HANG_UP_NONE);

    /* A modem that refuses is not asked forever */
    Reset();
    Set(0, 255, CELLRADIO_CALL_ACTIVE, FALSE);
    HangUpCall(&HangUp, 255);
    for (Try = 0; Try < HANG_UP_TRIES; ++Try)
    {
        HOST_CHECK(HangUpNext(&HangUp, Calls, 0) == 255);
        HangUpSent(&HangUp, 255);
    }
    HOST_CHECK(HangUpNext(&HangUp, Calls, 0) == HANG_UP_NONE);

    /* A call that rings goes on ringing, unless it is being answered */
    Reset();
    Set(0, 3, CELLRADIO_CALL_INCOMING, TRUE);
    HangUpAll(&HangUp, Calls, FALSE, 0);
    HOST_CHECK(HangUpNext(&HangUp, Calls, 0) == HANG_UP_NONE);
    HangUpAll(&HangUp, Calls, TRUE, 0);
    HOST_CHECK(HangUpNext(&HangUp, Calls, 0) == 3);

    /* Closed before the radio reports the call. The clock may start again at zero. */
    Reset();
    HangUpNoteDial(&HangUp, 0xfffffff0);
    HangUpAll(&HangUp, Calls, TRUE, 0xfffffff8);
    HOST_CHECK(HangUpNext(&HangUp, Calls, 0xfffffff8) == HANG_UP_NONE);
    Set(0, 4, CELLRADIO_CALL_INCOMING, TRUE);
    HOST_CHECK(HangUpNext(&HangUp, Calls, 5) == HANG_UP_NONE);
    Set(1, 5, CELLRADIO_CALL_ORIGINATING, FALSE);
    HOST_CHECK(HangUpNext(&HangUp, Calls, 10) == 5);

    /* Opened again, and another call dialed */
    Reset();
    HangUpNoteDial(&HangUp, 0);
    HangUpAll(&HangUp, Calls, TRUE, 10);
    HangUpNoteDial(&HangUp, 20);
    Set(0, 6, CELLRADIO_CALL_ORIGINATING, FALSE);
    HOST_CHECK(HangUpNext(&HangUp, Calls, 30) == HANG_UP_NONE);

    /* The dialed call never came */
    Reset();
    HangUpNoteDial(&HangUp, 0);
    HangUpAll(&HangUp, Calls, TRUE, 10);
    HOST_CHECK(HangUpNext(&HangUp, Calls, HANG_UP_DIAL_MILLISECONDS) == HANG_UP_NONE);
    Set(0, 7, CELLRADIO_CALL_ORIGINATING, FALSE);
    HOST_CHECK(HangUpNext(&HangUp, Calls, HANG_UP_DIAL_MILLISECONDS + 1) == HANG_UP_NONE);
    return HOST_CHECK_DONE();
}
