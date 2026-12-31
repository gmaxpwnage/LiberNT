/*
 * PROJECT:     LiberNT Phone Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Decides when the display goes off because the telephone is at the ear
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* TODO: Microsoft documents that the display follows the proximity sensor, but no times. A short gap at the ear does not light the display. */
#define EAR_LEAVE_TIME              250
/* INFO_NEEDED: the distance at which Windows turns the display off */
#define EAR_CENTIMETERS             5

typedef enum _EAR_ACTION
{
    EarNothing,
    EarDisplayOff,
    EarDisplayOn
} EAR_ACTION;

typedef struct _EAR
{
    BOOLEAN Talking;                    /* There is a call to listen to */
    BOOLEAN Near;
    BOOLEAN Leaving;                    /* Far since LeftAt, but not for long enough */
    BOOLEAN Dark;                       /* The display has to come back once the telephone leaves the ear */
    BOOLEAN DisplayOn;                  /* Or soon, because it was asked for */
    BOOLEAN WentDark;                   /* The display has been off since Dark is set */
    ULONG LeftAt;
} EAR, *PEAR;

/* A call that rings is not at the ear yet. All others are heard in the earpiece. */
/* TODO: not while the loudspeaker or a headset plays the call, once calls can use them */
static inline BOOLEAN
EarIsTalking(
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls)
{
    ULONG Index;

    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
    {
        if (Calls[Index].State != CELLRADIO_CALL_NONE && Calls[Index].State != CELLRADIO_CALL_ENDED &&
            Calls[Index].State != CELLRADIO_CALL_INCOMING && Calls[Index].State != CELLRADIO_CALL_WAITING)
        {
            return TRUE;
        }
    }
    return FALSE;
}

/* The distance is Range * 10 ^ Exponent meters. One without a sign that is very long arrives as a negative number. */
static inline BOOLEAN
EarIsNear(
    _In_ LONG Range,
    _In_ LONG Exponent)
{
    LONG Limit = EAR_CENTIMETERS;

    if (Exponent > -2)
        Limit = 0;
    for (; Exponent < -2; ++Exponent)
        Limit *= 10;
    return Range >= 0 && Range <= Limit;
}

static inline VOID
EarReset(
    _Out_ PEAR Ear)
{
    RtlZeroMemory(Ear, sizeof(*Ear));
    Ear->DisplayOn = TRUE;
}

/* The sensor is of use during a call, and after one that ended at the ear until the telephone has left it */
static inline BOOLEAN
EarNeedsSensor(
    _In_ const EAR *Ear)
{
    return Ear->Talking || Ear->Dark;
}

/* Nothing but the user should turn the display on now */
static inline BOOLEAN
EarCovers(
    _In_ const EAR *Ear)
{
    return Ear->Talking && Ear->Near;
}

static inline VOID
EarSetTalking(
    _Inout_ PEAR Ear,
    _In_ BOOLEAN Talking)
{
    Ear->Talking = Talking;
}

static inline EAR_ACTION
EarSample(
    _Inout_ PEAR Ear,
    _In_ BOOLEAN Near,
    _In_ ULONG Ticks)
{
    if (!Near)
    {
        if (Ear->Near && !Ear->Leaving)
        {
            Ear->Leaving = TRUE;
            Ear->LeftAt = Ticks;
        }
        return EarNothing;
    }
    Ear->Leaving = FALSE;
    if (Ear->Near)
        return EarNothing;
    Ear->Near = TRUE;
    if (!Ear->Talking)
        return EarNothing;
    Ear->Dark = TRUE;
    Ear->WentDark = !Ear->DisplayOn;
    return EarDisplayOff;
}

/* Call it when the time of EarWait is over */
static inline EAR_ACTION
EarPassTime(
    _Inout_ PEAR Ear,
    _In_ ULONG Ticks)
{
    if (!Ear->Leaving || Ticks - Ear->LeftAt < EAR_LEAVE_TIME)
        return EarNothing;
    ASSERT(Ear->Near);
    Ear->Near = Ear->Leaving = FALSE;
    if (!Ear->Dark)
        return EarNothing;
    Ear->Dark = FALSE;
    Ear->DisplayOn = TRUE;
    return EarDisplayOn;
}

static inline ULONG
EarWait(
    _In_ const EAR *Ear,
    _In_ ULONG Ticks)
{
    ULONG Passed = Ticks - Ear->LeftAt;

    if (!Ear->Leaving)
        return INFINITE;
    return Passed < EAR_LEAVE_TIME ? EAR_LEAVE_TIME - Passed : 0;
}

/* The display is on or off now. The power button turns it on at the ear as well, and then it stays on until the next time. */
static inline VOID
EarNoteDisplay(
    _Inout_ PEAR Ear,
    _In_ BOOLEAN On)
{
    Ear->DisplayOn = On;
    if (!On)
        Ear->WentDark = TRUE;
    else if (Ear->WentDark)
        Ear->Dark = FALSE;
}

/* The sensor rests or is gone, and with it what is known */
static inline EAR_ACTION
EarLoseSensor(
    _Inout_ PEAR Ear)
{
    BOOLEAN Dark = Ear->Dark;

    Ear->Near = Ear->Leaving = Ear->Dark = FALSE;
    if (!Dark)
        return EarNothing;
    Ear->DisplayOn = TRUE;
    return EarDisplayOn;
}
