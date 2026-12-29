/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The sensor service finds the brightness that Windows 11 documents for an amount of light
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>

#include "base/services/sensorservice/brightness.h"
#include <hostrt.h>

static UCHAR
Lux(PADAPTIVE_BRIGHTNESS State, ULONG Light)
{
    BrightnessLight(State, Light * 100);
    return BrightnessTarget(State);
}

int
main(void)
{
    static const struct { ULONG Light; UCHAR Percent; } Walk[] =
    {
        { 100, 55 }, { 300, 55 }, { 301, 70 }, { 400, 70 }, { 200, 70 }, { 150, 70 }, { 149, 55 }, { 60, 55 }, { 59, 40 },
        { 100, 40 }, { 101, 55 }, { 0, 10 }, { 10, 10 }, { 11, 25 }, { 5, 25 }, { 4, 10 }, { 100000, 100 }, { 350, 100 },
        { 349, 85 }, { 651, 100 }
    };
    ADAPTIVE_BRIGHTNESS State;
    ULONG Index, Light;

    BrightnessReset(&State);
    HOST_CHECK(BrightnessTarget(&State) == 55);
    for (Index = 0; Index < ARRAYSIZE(Walk); ++Index)
        HOST_CHECK_MSG(Lux(&State, Walk[Index].Light) == Walk[Index].Percent, "step %u, %u lux: %u %%", Index, Walk[Index].Light,
                       BrightnessTarget(&State));

    for (Light = 0; Light <= 20000; ++Light)
    {
        const ULONG Before = State.Bucket;

        BrightnessLight(&State, Light * 100);
        HOST_CHECK(Light > 10000 || (Light >= BrightnessBuckets[State.Bucket].MinimumLux &&
                                     Light <= BrightnessBuckets[State.Bucket].MaximumLux));
        HOST_CHECK(Light == 0 || State.Bucket - Before <= 1);
    }

    BrightnessReset(&State);
    BrightnessChosen(&State, 40);
    HOST_CHECK_MSG(Lux(&State, 100) == 40, "what the user chose stays");
    HOST_CHECK(Lux(&State, 350) == 55);
    HOST_CHECK(Lux(&State, 0) == 0);
    HOST_CHECK(Lux(&State, 9000) == 85);
    BrightnessChosen(&State, 100);
    HOST_CHECK(Lux(&State, 9000) == 100);
    HOST_CHECK(Lux(&State, 200) == 70);

    HOST_CHECK(BrightnessCentilux(1234, -2) == 1234);
    HOST_CHECK(BrightnessCentilux(1234, 0) == 123400);
    HOST_CHECK(BrightnessCentilux(1234, -3) == 123);
    HOST_CHECK(BrightnessCentilux(7, 1) == 7000);
    HOST_CHECK(BrightnessCentilux(-5, 0) == 0);
    HOST_CHECK(BrightnessCentilux(0x7FFFFFFF, 7) == MAXULONG);
    HOST_CHECK(BrightnessCentilux(0x7FFFFFFF, -8) == 2147);
    return HOST_CHECK_DONE();
}
