/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Adreno driver's clock follows the load and comes to rest
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#include "drivers/directx/qcomadreno/hfi.c"
#include "drivers/directx/qcomadreno/clock.c"
#include <hostrt.h>

#define TOP     (ADR_GRAPHICS_LEVELS - 1)
#define TICK    20000

static ADR_ADAPTER Adapter;
static LONGLONG Clock, Worked, Rest;
static ULONG Changes;
static NTSTATUS Answer;

ULONG __cdecl DbgPrint(PCSTR Format, ...)
{
    return 0;
}

LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER Frequency)
{
    LARGE_INTEGER Now;

    if (Frequency)
        Frequency->QuadPart = 1000000;
    Now.QuadPart = Clock;
    return Now;
}

VOID AdrMeasure(PADR_ADAPTER Owner)
{
    Owner->WorkTime = Worked;
    Owner->MeasureTime = Clock;
}

NTSTATUS AdrSetLevel(PADR_ADAPTER Owner, ULONG Level)
{
    HOST_CHECK(Level >= 1 && Level <= TOP);
    ++Changes;
    if (NT_SUCCESS(Answer))
        Owner->Level = Level;
    return Answer;
}

/* Frames of Work microseconds at the highest clock, one each Period microseconds. Returns the last frame's time */
static LONGLONG Run(ULONG Milliseconds, LONGLONG Work, LONGLONG Period)
{
    const LONGLONG End = Clock + Milliseconds * 1000LL;
    LONGLONG Time = 0;

    for (; Clock < End; ++Clock)
    {
        if (Period && !(Clock % Period))
        {
            Rest += Work * AdrGraphicsLevels[TOP].KiloHertz;
            Time = 0;
        }
        if (Rest > 0)
        {
            Rest -= AdrGraphicsLevels[Adapter.Level].KiloHertz;
            ++Worked;
            ++Time;
        }
        if (!(Clock % TICK))
            AdrFollowLoad(&Adapter);
    }
    return Time;
}

int main(void)
{
    static const ULONG Frames[] = { 500, 2000, 4000, 5000, 6500, 8000, 9500, 11000, 13000, 16000 };
    ULONG Index, Level;
    LONGLONG Time;

    Adapter.Level = TOP;
    Run(500, 0, 0);
    HOST_CHECK(Adapter.Level == 1 && Changes == 1);

    /* Work without a pause */
    Run(60, 100000, 10000);
    HOST_CHECK(Adapter.Level == TOP);
    Rest = 0;
    Run(500, 0, 0);
    HOST_CHECK(Adapter.Level == 1);

    /* Frames of a display: the clock comes to rest and every frame is done in time */
    for (Index = 0; Index < RTL_NUMBER_OF(Frames); ++Index)
    {
        Run(1500, Frames[Index], 16667);
        Changes = 0;
        Level = Adapter.Level;
        Time = Run(10000, Frames[Index], 16667);
        HOST_CHECK_MSG(!Changes && Adapter.Level == Level, "the clock does not come to rest");
        HOST_CHECK_MSG(Time <= 16667, "a frame takes too long");
        HOST_CHECK_MSG(Level == 1 || Time * AdrGraphicsLevels[Level].KiloHertz >
                       16667LL * 60 / 100 * AdrGraphicsLevels[Level - 1].KiloHertz * 9 / 10,
                       "a lower clock was enough");
        Rest = 0;
        Run(600, 0, 0);
        HOST_CHECK(Adapter.Level == 1);
    }

    /* A clock that cannot be changed is left alone */
    Answer = STATUS_IO_TIMEOUT;
    Changes = 0;
    Run(1000, 100000, 10000);
    HOST_CHECK(Changes == 1);
    return HOST_CHECK_DONE();
}
