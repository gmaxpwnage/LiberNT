/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     When a photo needs the flash, and which frame becomes the photo
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <windef.h>

typedef enum _FLASH_MODE
{
    FlashOff,
    FlashOn,
    FlashAuto,
    FlashModeCount
} FLASH_MODE;

typedef enum _SHOT_STEP
{
    ShotNothing,
    ShotLight,
    ShotSave
} SHOT_STEP;

typedef struct _SHOT
{
    FLASH_MODE Mode;
    BOOL Busy;
    BOOL Lit;
    UINT32 Frames;
    UINT32 Waited;
    UINT32 Steady;
    UINT32 Level;
    LONG Focus;
    UINT32 FocusSteady;
} SHOT;

UINT32 ShotMeasure(const BYTE *Pixels, UINT32 Width, UINT32 Height);
void ShotReset(SHOT *Shot);
void ShotBegin(SHOT *Shot, FLASH_MODE Mode);
SHOT_STEP ShotFrame(SHOT *Shot, UINT32 Level, LONG Focus);
