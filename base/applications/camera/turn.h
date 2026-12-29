/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pictures that stay upright while the screen is turned
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <windef.h>

#define LOCATION_BYTES  20

/* Quarter turns, clockwise. Location is the _PLD block of the camera; without one it does not turn with the screen. Orientation is a DMDO_ value. */
UINT PictureTurns(const BYTE *Location, ULONG Size, DWORD Orientation);
/* Width and Height are those of the source; an odd number of turns swaps them in the target */
void TurnPicture(const BYTE *Source, UINT32 Width, UINT32 Height, UINT Turns, BYTE *Target);
/* Region is in units of 1/2^31 of the picture */
void TurnRegion(RECT *Region, UINT Turns);
