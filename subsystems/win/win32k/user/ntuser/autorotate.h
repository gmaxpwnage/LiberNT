/*
 * PROJECT:     LiberNT Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Rules for turning the screen with the device
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define AUTO_ROTATION_DIRECTIONS 4
#define AUTO_ROTATION_PREFERENCES (ORIENTATION_PREFERENCE_LANDSCAPE | ORIENTATION_PREFERENCE_PORTRAIT | \
                                   ORIENTATION_PREFERENCE_LANDSCAPE_FLIPPED | ORIENTATION_PREFERENCE_PORTRAIT_FLIPPED)

/* What a display is called that was turned clockwise by so many quarters, from the DisplayOrientations table */
static inline ULONG
UserAutoRotationName(
    _In_ ULONG Direction,
    _In_ BOOLEAN PortraitFirst)
{
    static const UCHAR Names[2][AUTO_ROTATION_DIRECTIONS] =
    {
        { ORIENTATION_PREFERENCE_LANDSCAPE, ORIENTATION_PREFERENCE_PORTRAIT,
          ORIENTATION_PREFERENCE_LANDSCAPE_FLIPPED, ORIENTATION_PREFERENCE_PORTRAIT_FLIPPED },
        { ORIENTATION_PREFERENCE_PORTRAIT, ORIENTATION_PREFERENCE_LANDSCAPE_FLIPPED,
          ORIENTATION_PREFERENCE_PORTRAIT_FLIPPED, ORIENTATION_PREFERENCE_LANDSCAPE },
    };

    ASSERT(Direction < AUTO_ROTATION_DIRECTIONS);
    return Names[PortraitFirst ? 1 : 0][Direction];
}

/* The screen follows the device as far as the program in front allows */
static inline ULONG
UserAutoRotationChoose(
    _In_ ULONG Device,
    _In_ ULONG Current,
    _In_ BOOLEAN PortraitFirst,
    _In_ ULONG Preferences)
{
    ULONG Direction;

    ASSERT((Preferences & ~AUTO_ROTATION_PREFERENCES) == 0);
    if (Preferences == ORIENTATION_PREFERENCE_NONE || (Preferences & UserAutoRotationName(Device, PortraitFirst)))
        return Device;
    if (Preferences & UserAutoRotationName(Current, PortraitFirst))
        return Current;
    for (Direction = 0; !(Preferences & UserAutoRotationName(Direction, PortraitFirst)); ++Direction);
    return Direction;
}

static inline ULONG
UserAutoRotationState(
    _In_ BOOLEAN Sensor,
    _In_ BOOLEAN Enabled,
    _In_ BOOLEAN Remote,
    _In_ ULONG Monitors,
    _In_ ULONG Preferences)
{
    ULONG State = AR_ENABLED;

    if (!Sensor)
        State |= AR_NOSENSOR;
    if (!Enabled)
        State |= AR_DISABLED;
    if (Remote)
        State |= AR_REMOTESESSION;
    if (Monitors > 1)
        State |= AR_MULTIMON;
    /* A program that accepts one direction only stops the screen from turning */
    if (Preferences != ORIENTATION_PREFERENCE_NONE && (Preferences & (Preferences - 1)) == 0)
        State |= AR_SUPPRESSED;
    return State;
}

/* Turns a position on the touch panel, 0 to Maximum on both axes, into one on the turned screen */
static inline VOID
UserTurnPanelPosition(
    _In_ ULONG Direction,
    _In_ ULONG Maximum,
    _Inout_ PULONG X,
    _Inout_ PULONG Y)
{
    ULONG PanelX = *X, PanelY = *Y;

    ASSERT(PanelX <= Maximum && PanelY <= Maximum);
    switch (Direction)
    {
        case DMDO_90:
            *X = Maximum - PanelY;
            *Y = PanelX;
            break;
        case DMDO_180:
            *X = Maximum - PanelX;
            *Y = Maximum - PanelY;
            break;
        case DMDO_270:
            *X = PanelY;
            *Y = Maximum - PanelX;
            break;
        default:
            ASSERT(Direction == DMDO_DEFAULT);
            break;
    }
}
