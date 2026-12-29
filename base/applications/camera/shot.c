/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     When a photo needs the flash, and which frame becomes the photo
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "shot.h"
#include <string.h>

#define SAMPLE_STEP         8
/* Cameras hold a mean near the middle of 0 to 255 as long as they have enough light */
#define DARK_LEVEL          60
/* The first frames of a stream are dark until the exposure has adapted */
#define WARM_UP_FRAMES      15
/* The exposure changes in steps with some equal frames between them */
#define STEADY_FRAMES       8
#define STEADY_DIFFERENCE   2
/* A lens that looks for the best place moves more often than this */
#define FOCUS_FRAMES        6
#define MAX_WAIT_FRAMES     90

/* The mean of BGRA pixels, 0 to 255 */
UINT32
ShotMeasure(const BYTE *Pixels, UINT32 Width, UINT32 Height)
{
    UINT64 Sum = 0;
    UINT32 X, Y, Count = 0;

    for (Y = 0; Y < Height; Y += SAMPLE_STEP)
    {
        const BYTE *Row = Pixels + (SIZE_T)Y * Width * 4;

        for (X = 0; X < Width; X += SAMPLE_STEP, Count++)
            Sum += (Row[X * 4] + 2 * Row[X * 4 + 1] + Row[X * 4 + 2]) / 4;
    }
    return Count ? (UINT32)(Sum / Count) : 0;
}

void
ShotReset(SHOT *Shot)
{
    memset(Shot, 0, sizeof(*Shot));
}

void
ShotBegin(SHOT *Shot, FLASH_MODE Mode)
{
    Shot->Mode = Mode;
    Shot->Busy = TRUE;
    Shot->Lit = FALSE;
    Shot->Waited = 0;
}

/* After ShotLight the caller switches the light on; after ShotSave it switches it off and keeps the frame */
SHOT_STEP
ShotFrame(SHOT *Shot, UINT32 Level, LONG Focus)
{
    UINT32 Difference = Level > Shot->Level ? Level - Shot->Level : Shot->Level - Level;

    Shot->Level = Level;
    Shot->FocusSteady = Focus == Shot->Focus ? min(Shot->FocusSteady + 1, FOCUS_FRAMES) : 0;
    Shot->Focus = Focus;
    if (Shot->Frames < WARM_UP_FRAMES)
        Shot->Frames++;
    if (!Shot->Busy)
        return ShotNothing;

    if (!Shot->Lit)
    {
        if (Shot->Mode == FlashAuto && Shot->Frames < WARM_UP_FRAMES)
            return ShotNothing;
        if (Shot->Mode == FlashOn || (Shot->Mode == FlashAuto && Level < DARK_LEVEL))
        {
            Shot->Lit = TRUE;
            Shot->Waited = Shot->Steady = 0;
            return ShotLight;
        }
    }
    else
    {
        Shot->Steady = Difference <= STEADY_DIFFERENCE ? Shot->Steady + 1 : 0;
    }
    if (((Shot->Lit && Shot->Steady < STEADY_FRAMES) || Shot->FocusSteady < FOCUS_FRAMES) && ++Shot->Waited < MAX_WAIT_FRAMES)
        return ShotNothing;

    Shot->Busy = Shot->Lit = FALSE;
    return ShotSave;
}
