/*
 * PROJECT:     LiberNT Sensor Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Works out from gravity which side of the device is up
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* TODO: Microsoft does not document the angles and times of Windows. These avoid turning by accident:
 * a side counts as up within 30 degrees, and only if the screen is at least 25 degrees from lying flat. */
#define ORIENTATION_TANGENT_SIDE    577
#define ORIENTATION_SINE_FLAT       423
#define ORIENTATION_SETTLE_TIME     300
#define ORIENTATION_NONE            0xffffffffUL

typedef struct _ORIENTATION
{
    ULONG Reported;
    ULONG Candidate;
    ULONG Since;
} ORIENTATION, *PORIENTATION;

/* Gravity along X (right), Y (up) and Z (out of the screen), in any unit. Returns the DMDO value that keeps the picture upright,
 * or ORIENTATION_NONE if no side is clearly up. */
static inline ULONG
OrientationFromGravity(
    _In_ LONG X,
    _In_ LONG Y,
    _In_ LONG Z)
{
    LONG64 Along, Across, Plane, Whole, Major, Minor;
    BOOLEAN Sideways;

    /* The squares have to fit */
    while (max(max(abs(X), abs(Y)), abs(Z)) >= 1 << 24)
    {
        X /= 2;
        Y /= 2;
        Z /= 2;
    }
    Along = Y;
    Across = X;
    Plane = Along * Along + Across * Across;
    Whole = Plane + (LONG64)Z * Z;
    if (!Plane || Plane * 1000 < Whole * ORIENTATION_SINE_FLAT / 1000 * ORIENTATION_SINE_FLAT)
        return ORIENTATION_NONE;
    Sideways = Along * Along < Across * Across;
    Major = Sideways ? Across : Along;
    Minor = Sideways ? Along : Across;
    Major = Major < 0 ? -Major : Major;
    Minor = Minor < 0 ? -Minor : Minor;
    if (Minor * 1000 > Major * ORIENTATION_TANGENT_SIDE)
        return ORIENTATION_NONE;
    if (Sideways)
        return X > 0 ? DMDO_90 : DMDO_270;
    return Y < 0 ? DMDO_DEFAULT : DMDO_180;
}

static inline VOID
OrientationReset(
    _Out_ PORIENTATION Orientation)
{
    Orientation->Reported = ORIENTATION_NONE;
    Orientation->Candidate = ORIENTATION_NONE;
    Orientation->Since = 0;
}

/* Returns TRUE if the screen has to turn to Orientation->Reported */
static inline BOOLEAN
OrientationUpdate(
    _Inout_ PORIENTATION Orientation,
    _In_ ULONG Direction,
    _In_ ULONG Milliseconds)
{
    if (Direction != Orientation->Candidate)
    {
        Orientation->Candidate = Direction;
        Orientation->Since = Milliseconds;
    }
    if (Direction == ORIENTATION_NONE || Direction == Orientation->Reported ||
        Milliseconds - Orientation->Since < ORIENTATION_SETTLE_TIME)
    {
        return FALSE;
    }
    Orientation->Reported = Direction;
    return TRUE;
}
