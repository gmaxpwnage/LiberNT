/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The sensor service turns the screen only when a side of the device is clearly up
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <stdlib.h>

enum { DMDO_DEFAULT, DMDO_90, DMDO_180, DMDO_270 };

#include "base/services/sensorservice/orientation.h"
#include <hostrt.h>
#include <math.h>

/* The device stands upright, was turned clockwise by Turn degrees and then laid back by Tilt degrees. One G is 10000. */
static ULONG Held(double Turn, double Tilt)
{
    double Radians = 3.14159265358979 / 180, Plane = cos(Tilt * Radians) * 10000;

    return OrientationFromGravity((LONG)(Plane * sin(Turn * Radians)), (LONG)(-Plane * cos(Turn * Radians)),
                                  (LONG)(-10000 * sin(Tilt * Radians)));
}

int main(void)
{
    ORIENTATION State;
    int Side, Error, Tilt;

    for (Side = 0; Side < 4; ++Side)
    {
        for (Tilt = -60; Tilt <= 60; Tilt += 10)
        {
            for (Error = -29; Error <= 29; ++Error)
                HOST_CHECK(Held(Side * 90 + Error, Tilt) == (ULONG)Side);
        }
        for (Error = 31; Error <= 59; ++Error)
            HOST_CHECK(Held(Side * 90 + Error, 0) == ORIENTATION_NONE);
        HOST_CHECK(Held(Side * 90, 70) == ORIENTATION_NONE);
        HOST_CHECK(Held(Side * 90, -70) == ORIENTATION_NONE);
    }
    /* Flat on the table, no sample yet, and the largest numbers a sensor can give */
    HOST_CHECK(OrientationFromGravity(500, -60, -9940) == ORIENTATION_NONE);
    HOST_CHECK(OrientationFromGravity(0, 0, 0) == ORIENTATION_NONE);
    HOST_CHECK(OrientationFromGravity(MINLONG, 0, 0) == DMDO_270);
    HOST_CHECK(OrientationFromGravity(MAXLONG, 0, MAXLONG) == DMDO_90);
    HOST_CHECK(OrientationFromGravity(0, 1, 0) == DMDO_180);

    /* The first direction is reported too, once it has settled */
    OrientationReset(&State);
    HOST_CHECK(!OrientationUpdate(&State, DMDO_90, 0xffffff80));
    HOST_CHECK(!OrientationUpdate(&State, DMDO_90, 0xffffffff));
    HOST_CHECK(OrientationUpdate(&State, DMDO_90, 0x000000b0) && State.Reported == DMDO_90);
    HOST_CHECK(!OrientationUpdate(&State, DMDO_90, 0x00000200));
    /* A short shake changes nothing, neither does lying flat */
    HOST_CHECK(!OrientationUpdate(&State, DMDO_180, 0x00000300));
    HOST_CHECK(!OrientationUpdate(&State, DMDO_90, 0x00000380));
    HOST_CHECK(!OrientationUpdate(&State, DMDO_180, 0x00000400));
    HOST_CHECK(!OrientationUpdate(&State, ORIENTATION_NONE, 0x00000500));
    HOST_CHECK(!OrientationUpdate(&State, ORIENTATION_NONE, 0x00005000));
    HOST_CHECK(!OrientationUpdate(&State, DMDO_180, 0x00005100));
    HOST_CHECK(OrientationUpdate(&State, DMDO_180, 0x00005100 + ORIENTATION_SETTLE_TIME) && State.Reported == DMDO_180);
    return HOST_CHECK_DONE();
}
