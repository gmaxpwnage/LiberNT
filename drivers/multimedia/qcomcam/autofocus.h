/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Search for the sharpest position of the lens
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include "convert.h"

typedef enum _CAM_FOCUS_STATE
{
    /* Rests until the picture changes */
    CamFocusHold = 0,
    CamFocusLocked,
    CamFocusBegin,
    CamFocusCoarse,
    CamFocusFine
} CAM_FOCUS_STATE;

/* Samples of the frame, the last ones not included */
typedef struct _CAM_AREA
{
    ULONG Top;
    ULONG Bottom;
    ULONG Left;
    ULONG Right;
} CAM_AREA, *PCAM_AREA;

typedef struct _CAM_FOCUS
{
    CAM_FOCUS_STATE State;
    /* The next search is the last one */
    BOOLEAN Once;
    /* What the last search left behind */
    KSCAMERA_EXTENDEDPROP_FOCUSSTATE Outcome;
    ULONG Range;
    /* Where the lens shall be */
    ULONG Position;
    /* Frames that do not count, as the lens still moved */
    ULONG Wait;
    ULONG Last;
    ULONG BestPosition;
    ULONG64 Best;
    ULONG64 Worst;
    ULONG Falling;
    /* Sharpness when the search ended, 0 until it is known */
    ULONG64 Reference;
    ULONG Changed;
} CAM_FOCUS, *PCAM_FOCUS;

VOID CamMiddleArea(const CAM_RAW *Raw, PCAM_AREA Area);
/* Region is a part of the upright picture in units of 1/2^31 */
VOID CamRegionArea(const CAM_RAW *Raw, const CAM_MODE *Mode, const RECT *Region, PCAM_AREA Area);
ULONG64 CamMeasureSharpness(const CAM_RAW *Raw, const CAM_AREA *Area);
VOID CamFocusStart(PCAM_FOCUS Focus, ULONG Range, BOOLEAN Once);
VOID CamFocusPlace(PCAM_FOCUS Focus, ULONG Position);
VOID CamFocusLock(PCAM_FOCUS Focus);
/* After Focus was replaced by an older copy of itself */
VOID CamFocusReturn(PCAM_FOCUS Focus);
/* The sharpness of another area says nothing about the last one */
VOID CamFocusCompareAnew(PCAM_FOCUS Focus);
BOOLEAN CamFocusSearches(const CAM_FOCUS *Focus);
/* TRUE until a frame shows the result */
BOOLEAN CamFocusIsBusy(const CAM_FOCUS *Focus);
/* TRUE if the lens shall move to Position */
BOOLEAN CamFocusStep(PCAM_FOCUS Focus, ULONG64 Sharpness, BOOLEAN ExposureSettled);
