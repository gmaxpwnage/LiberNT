/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which calls the program has to end
 * COPYRIGHT:   Copyright 2027 LiberNT
 */

#include <windows.h>
#include <libernt/debug.h>
#include <libernt/drivers/cellradio.h>
#include "hangup.h"

static
BOOLEAN
IsThere(
    _In_ const CELLRADIO_CALL *Call)
{
    return Call->State != CELLRADIO_CALL_NONE && Call->State != CELLRADIO_CALL_ENDED;
}

VOID
HangUpNoteDial(
    _Inout_ PHANG_UP HangUp,
    _In_ DWORD Ticks)
{
    HangUp->Dialed = TRUE;
    HangUp->DialedAt = Ticks;
    HangUp->EndsDialed = FALSE;
}

VOID
HangUpCall(
    _Inout_ PHANG_UP HangUp,
    _In_ UCHAR Id)
{
    HangUp->Tries[Id] = HANG_UP_TRIES;
}

VOID
HangUpAll(
    _Inout_ PHANG_UP HangUp,
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls,
    _In_ BOOLEAN Answering,
    _In_ DWORD Ticks)
{
    BOOLEAN Rings;
    ULONG Index;

    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
    {
        Rings = Calls[Index].State == CELLRADIO_CALL_INCOMING || Calls[Index].State == CELLRADIO_CALL_WAITING;
        if (IsThere(&Calls[Index]) && (!Rings || Answering))
            HangUpCall(HangUp, Calls[Index].Id);
    }
    HangUp->EndsDialed = HangUp->Dialed && Ticks - HangUp->DialedAt < HANG_UP_DIAL_MILLISECONDS;
}

ULONG
HangUpNext(
    _Inout_ PHANG_UP HangUp,
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls,
    _In_ DWORD Ticks)
{
    BOOLEAN There[MAXBYTE + 1] = { 0 };
    ULONG Index, Next = HANG_UP_NONE;

    if (HangUp->Dialed && Ticks - HangUp->DialedAt >= HANG_UP_DIAL_MILLISECONDS)
        HangUp->Dialed = HangUp->EndsDialed = FALSE;
    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
    {
        if (!IsThere(&Calls[Index]))
            continue;
        There[Calls[Index].Id] = TRUE;
        /* This is the call that was dialed */
        if (HangUp->Dialed && !Calls[Index].Incoming)
        {
            if (HangUp->EndsDialed)
                HangUpCall(HangUp, Calls[Index].Id);
            HangUp->Dialed = HangUp->EndsDialed = FALSE;
        }
        if (Next == HANG_UP_NONE && HangUp->Tries[Calls[Index].Id] && Calls[Index].State != CELLRADIO_CALL_DISCONNECTING)
            Next = Calls[Index].Id;
    }
    /* The next call can have the number of one that is over */
    for (Index = 0; Index < RTL_NUMBER_OF(There); ++Index)
    {
        if (!There[Index])
            HangUp->Tries[Index] = 0;
    }
    return Next;
}

VOID
HangUpSent(
    _Inout_ PHANG_UP HangUp,
    _In_ ULONG Id)
{
    ASSERT(Id <= MAXBYTE);
    ASSERT(HangUp->Tries[Id]);
    --HangUp->Tries[Id];
}
