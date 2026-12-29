/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Where the parts of the window are
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <windef.h>

/* The smallest window, in 96ths of an inch, without its caption */
#define CAMERA_LEAST_WIDTH  320
#define CAMERA_LEAST_HEIGHT 360

typedef struct _CAMERA_VIEW
{
    int Width;
    int Height;
    int Caption;
    UINT Dpi;
    BOOL Focus;                         /* The user moves the lens */
} CAMERA_VIEW;

typedef struct _CAMERA_PLACES
{
    BOOL Wide;                          /* The buttons are at the right, not below the picture */
    RECT Picture;
    RECT Photo;
    RECT Flash;
    RECT FocusMode;
    RECT Settings;
    RECT Camera;
    RECT FocusText;
    RECT Focus;
} CAMERA_PLACES;

void CameraArrange(const CAMERA_VIEW *View, CAMERA_PLACES *Places);
