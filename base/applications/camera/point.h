/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Where the picture is in the window, and which part of it a tap means
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <windef.h>

void FitPicture(LONG AreaWidth, LONG AreaHeight, UINT32 Width, UINT32 Height, RECT *Picture);
/* Region is in units of 1/2^31 of the picture. FALSE if the point is outside of it. */
BOOL PointToRegion(const RECT *Picture, POINT Point, RECT *Region);
void RegionToWindow(const RECT *Picture, const RECT *Region, RECT *Place);
