/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The display goes off when the telephone comes to the ear during a call, and comes back when it leaves
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#ifndef INFINITE
#define INFINITE 0xffffffff
#endif
#include <libernt/drivers/cellradio.h>
#include "base/services/phonesvc/ear.h"
#include <hostrt.h>

/* Close to where the ticks start again */
#define START 0xffffff80

static EAR Ear;

static VOID Begin(VOID)
{
    EarReset(&Ear);
    HOST_CHECK(!EarNeedsSensor(&Ear));
    EarSetTalking(&Ear, TRUE);
    HOST_CHECK(EarNeedsSensor(&Ear) && !EarCovers(&Ear));
}

/* To the ear, and the system says that the display is off */
static VOID ToEar(VOID)
{
    HOST_CHECK(EarSample(&Ear, TRUE, START) == EarDisplayOff);
    HOST_CHECK(EarCovers(&Ear));
    EarNoteDisplay(&Ear, FALSE);
}

static EAR_ACTION Leave(ULONG Ticks)
{
    HOST_CHECK(EarSample(&Ear, FALSE, Ticks) == EarNothing);
    HOST_CHECK(EarWait(&Ear, Ticks) == EAR_LEAVE_TIME);
    HOST_CHECK(EarPassTime(&Ear, Ticks + EAR_LEAVE_TIME - 1) == EarNothing && EarWait(&Ear, Ticks + EAR_LEAVE_TIME - 1) == 1);
    HOST_CHECK(EarWait(&Ear, Ticks + EAR_LEAVE_TIME) == 0);
    return EarPassTime(&Ear, Ticks + EAR_LEAVE_TIME);
}

static VOID TestCalls(VOID)
{
    static const BOOLEAN Talking[] = { FALSE, TRUE, FALSE, TRUE, TRUE, TRUE, TRUE, FALSE, TRUE, FALSE, TRUE };
    CELLRADIO_CALL Calls[CELLRADIO_CALL_COUNT] = { 0 };
    ULONG State;

    for (State = 0; State < RTL_NUMBER_OF(Talking); ++State)
    {
        Calls[CELLRADIO_CALL_COUNT - 1].State = (UCHAR)State;
        HOST_CHECK_MSG(EarIsTalking(Calls) == Talking[State], "state %u", State);
    }
    /* A second call rings during the first */
    Calls[0].State = CELLRADIO_CALL_WAITING;
    Calls[1].State = CELLRADIO_CALL_ACTIVE;
    HOST_CHECK(EarIsTalking(Calls));
}

int main(void)
{
    ULONG Round;

    TestCalls();

    /* Without a call the sensor does nothing */
    EarReset(&Ear);
    HOST_CHECK(EarSample(&Ear, TRUE, START) == EarNothing && !EarCovers(&Ear) && !EarNeedsSensor(&Ear));

    /* To the ear and back, more than once */
    Begin();
    HOST_CHECK(EarSample(&Ear, FALSE, START) == EarNothing && EarWait(&Ear, START) == INFINITE);
    for (Round = 0; Round < 3; ++Round)
    {
        ToEar();
        HOST_CHECK(EarSample(&Ear, TRUE, START) == EarNothing && EarWait(&Ear, START) == INFINITE);
        HOST_CHECK(Leave(START) == EarDisplayOn && !EarCovers(&Ear) && EarNeedsSensor(&Ear));
        EarNoteDisplay(&Ear, TRUE);
        HOST_CHECK(EarPassTime(&Ear, START + 1000) == EarNothing && EarWait(&Ear, START) == INFINITE);
    }

    /* A short gap */
    ToEar();
    HOST_CHECK(EarSample(&Ear, FALSE, START) == EarNothing && EarCovers(&Ear));
    HOST_CHECK(EarSample(&Ear, FALSE, START + 200) == EarNothing && EarWait(&Ear, START + 200) == EAR_LEAVE_TIME - 200);
    HOST_CHECK(EarSample(&Ear, TRUE, START + 240) == EarNothing && EarWait(&Ear, START + 240) == INFINITE);
    HOST_CHECK(EarPassTime(&Ear, START + 1000) == EarNothing && EarCovers(&Ear));

    /* The other side hangs up: the display comes back when the telephone leaves the ear, and then the sensor can rest */
    EarSetTalking(&Ear, FALSE);
    HOST_CHECK(EarNeedsSensor(&Ear) && !EarCovers(&Ear));
    HOST_CHECK(Leave(START + 5000) == EarDisplayOn && !EarNeedsSensor(&Ear));

    /* The power button at the ear: on until the telephone has left the ear and come back */
    Begin();
    ToEar();
    EarNoteDisplay(&Ear, TRUE);
    HOST_CHECK(EarSample(&Ear, TRUE, START) == EarNothing);
    HOST_CHECK(Leave(START) == EarNothing);
    ToEar();
    /* The same after the end of the call */
    EarSetTalking(&Ear, FALSE);
    EarNoteDisplay(&Ear, TRUE);
    HOST_CHECK(!EarNeedsSensor(&Ear));

    /* News that the display is on can be older than the wish to turn it off */
    Begin();
    HOST_CHECK(EarSample(&Ear, TRUE, START) == EarDisplayOff);
    EarNoteDisplay(&Ear, TRUE);
    EarNoteDisplay(&Ear, FALSE);
    HOST_CHECK(Leave(START) == EarDisplayOn);

    /* Back at the ear before the news that the display is on again */
    Begin();
    ToEar();
    HOST_CHECK(Leave(START) == EarDisplayOn);
    HOST_CHECK(EarSample(&Ear, TRUE, START + 300) == EarDisplayOff);
    EarNoteDisplay(&Ear, TRUE);
    EarNoteDisplay(&Ear, FALSE);
    HOST_CHECK(Leave(START + 1000) == EarDisplayOn);

    /* The display was off before the telephone came to the ear */
    Begin();
    EarNoteDisplay(&Ear, FALSE);
    HOST_CHECK(EarSample(&Ear, TRUE, START) == EarDisplayOff);
    HOST_CHECK(Leave(START) == EarDisplayOn);

    /* A sensor that measures the distance, in meters, centimeters and tenths of a millimeter */
    HOST_CHECK(EarIsNear(0, 0) && !EarIsNear(1, 0));
    HOST_CHECK(EarIsNear(5, -2) && !EarIsNear(6, -2));
    HOST_CHECK(EarIsNear(500, -4) && !EarIsNear(501, -4) && !EarIsNear(-1, -4));
    HOST_CHECK(EarIsNear(5000000, -8) && !EarIsNear(5000001, -8));

    /* The sensor is gone, or the service stops */
    Begin();
    HOST_CHECK(EarLoseSensor(&Ear) == EarNothing);
    ToEar();
    HOST_CHECK(EarLoseSensor(&Ear) == EarDisplayOn && !EarCovers(&Ear) && EarWait(&Ear, START) == INFINITE);
    return HOST_CHECK_DONE();
}
