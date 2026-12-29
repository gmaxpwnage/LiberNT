/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Search for the sharpest position of the lens
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"

#define SHARPNESS_ROWS              8
#define SHARPNESS_BLACK             64

/* The frame that follows an order to the lens began before it, and the next one while the lens moved */
#define FOCUS_WAIT                  2
#define FOCUS_COARSE                96
#define FOCUS_FINE                  32
/* Positions in a row that are clearly worse than the best one end the search */
#define FOCUS_FALLING               2
/* Without a difference of this much there is nothing to focus on */
#define FOCUS_MIN_PERCENT           112
#define FOCUS_CHANGED_FRAMES        10
#define FOCUS_START_FRAMES          30
/* A smaller area has too much noise in it */
#define FOCUS_MIN_SAMPLES           192

static inline
ULONG
CamGreen(
    _In_ const UCHAR *Group)
{
    return Group[1] << 2 | ((Group[4] >> 2) & 3);
}

VOID
CamMiddleArea(
    _In_ const CAM_RAW *Raw,
    _Out_ PCAM_AREA Area)
{
    Area->Top = Raw->Height / 4;
    Area->Bottom = Raw->Height * 3 / 4;
    Area->Left = Raw->Width / 4;
    Area->Right = Raw->Width * 3 / 4;
}

/* From a part of Size pixels, the first of them at Start, to samples; small parts grow around their middle */
static
VOID
CamRegionSide(
    _In_ ULONG From,
    _In_ ULONG To,
    _In_ ULONG Start,
    _In_ ULONG Size,
    _In_ ULONG Limit,
    _Out_ PULONG First,
    _Out_ PULONG Last)
{
    ULONG Low = Start + (ULONG)(((ULONG64)From * Size) >> 31), High = Start + (ULONG)(((ULONG64)To * Size) >> 31), Middle;

    ASSERT(From <= To && To <= 0x80000000 && Start + Size <= Limit && Limit >= FOCUS_MIN_SAMPLES);
    if (High - Low < FOCUS_MIN_SAMPLES)
    {
        Middle = Low + (High - Low) / 2;
        Low = Middle > FOCUS_MIN_SAMPLES / 2 ? Middle - FOCUS_MIN_SAMPLES / 2 : 0;
        Low = min(Low, Limit - FOCUS_MIN_SAMPLES);
        High = Low + FOCUS_MIN_SAMPLES;
    }
    *First = Low;
    *Last = High;
}

/* The rear picture is turned by 270 degrees: its columns are the rows of the sensor, and it begins with the last column */
VOID
CamRegionArea(
    _In_ const CAM_RAW *Raw,
    _In_ const CAM_MODE *Mode,
    _In_ const RECT *Region,
    _Out_ PCAM_AREA Area)
{
    ULONG Rows = (ULONG)Mode->Width * Mode->Step, Columns = (ULONG)Mode->Height * Mode->Step;

    ASSERT(!Raw->TurnRight);
    ASSERT(Region->left >= 0 && Region->top >= 0);
    CamRegionSide(Region->left, Region->right, ((Raw->Height - Rows) / 2) & ~1UL, Rows, Raw->Height, &Area->Top, &Area->Bottom);
    CamRegionSide(0x80000000 - (ULONG)Region->bottom, 0x80000000 - (ULONG)Region->top, ((Raw->Width - Columns) / 2) & ~3UL, Columns, Raw->Width,
                  &Area->Left, &Area->Right);
}

/* Differences of the green samples in the area, relative to its brightness */
ULONG64
CamMeasureSharpness(
    _In_ const CAM_RAW *Raw,
    _In_ const CAM_AREA *Area)
{
    ULONG Row, Group, First = Area->Left / 4, Last = min(Area->Right / 4, Raw->Width / 4 - 1), Count = 0;
    ULONG64 Squares = 0, Sum = 0, Mean;
    LONG Here, Right, Below;

    ASSERT(Area->Bottom <= Raw->Height && Area->Right <= Raw->Width);
    for (Row = Area->Top & ~1UL; Row + 4 < Area->Bottom; Row += SHARPNESS_ROWS)
    {
        const UCHAR *Line = Raw->Data + Row * Raw->LineSize;

        for (Group = First; Group < Last; ++Group, ++Count)
        {
            Here = CamGreen(Line + Group * 5);
            Right = CamGreen(Line + Group * 5 + 5) - Here;
            Below = CamGreen(Line + Group * 5 + 4 * Raw->LineSize) - Here;
            Squares += Right * Right + Below * Below;
            Sum += Here;
        }
    }
    if (!Count)
        return 0;
    Mean = Sum / Count;
    Mean = Mean > SHARPNESS_BLACK ? Mean - SHARPNESS_BLACK : 1;
    return (Squares << 16) / Count / (Mean * Mean);
}

static
VOID
CamFocusSearch(
    _Inout_ PCAM_FOCUS Focus,
    _In_ CAM_FOCUS_STATE State,
    _In_ ULONG From,
    _In_ ULONG To)
{
    ASSERT(From <= To && To <= Focus->Range);
    Focus->State = State;
    Focus->Position = From;
    Focus->Last = To;
    Focus->Best = 0;
    Focus->Worst = ~0ULL;
    Focus->BestPosition = From;
    Focus->Falling = 0;
    Focus->Wait = FOCUS_WAIT;
}

/* The search begins when the exposure has settled */
VOID
CamFocusStart(
    _Inout_ PCAM_FOCUS Focus,
    _In_ ULONG Range,
    _In_ BOOLEAN Once)
{
    ASSERT(Focus->Position <= Range);
    Focus->Range = Range;
    Focus->Once = Once;
    Focus->State = CamFocusBegin;
    Focus->Wait = 0;
    Focus->Falling = FOCUS_START_FRAMES;
}

VOID
CamFocusPlace(
    _Inout_ PCAM_FOCUS Focus,
    _In_ ULONG Position)
{
    Focus->State = CamFocusLocked;
    Focus->Position = Position;
    Focus->Wait = FOCUS_WAIT;
    Focus->Outcome = KSCAMERA_EXTENDEDPROP_FOCUSSTATE_FOCUSED;
}

VOID
CamFocusLock(
    _Inout_ PCAM_FOCUS Focus)
{
    if (CamFocusSearches(Focus))
        Focus->Outcome = KSCAMERA_EXTENDEDPROP_FOCUSSTATE_LOST;
    Focus->State = CamFocusLocked;
}

VOID
CamFocusReturn(
    _Inout_ PCAM_FOCUS Focus)
{
    if (CamFocusSearches(Focus))
        CamFocusStart(Focus, Focus->Range, Focus->Once);
    Focus->Wait = FOCUS_WAIT;
    Focus->Outcome = KSCAMERA_EXTENDEDPROP_FOCUSSTATE_LOST;
}

VOID
CamFocusCompareAnew(
    _Inout_ PCAM_FOCUS Focus)
{
    Focus->Reference = 0;
    Focus->Changed = 0;
}

BOOLEAN
CamFocusSearches(
    _In_ const CAM_FOCUS *Focus)
{
    return Focus->State >= CamFocusBegin;
}

BOOLEAN
CamFocusIsBusy(
    _In_ const CAM_FOCUS *Focus)
{
    return Focus->Wait || CamFocusSearches(Focus);
}

static
BOOLEAN
CamFocusHasChanged(
    _Inout_ PCAM_FOCUS Focus,
    _In_ ULONG64 Sharpness,
    _In_ BOOLEAN ExposureSettled)
{
    ULONG64 Difference;

    if (!ExposureSettled)
    {
        Focus->Changed = 0;
        return FALSE;
    }
    if (!Focus->Reference)
        Focus->Reference = max(Sharpness, 1);
    Difference = Sharpness > Focus->Reference ? Sharpness - Focus->Reference : Focus->Reference - Sharpness;
    Focus->Changed = Difference * 5 > Focus->Reference * 2 ? Focus->Changed + 1 : 0;
    return Focus->Changed >= FOCUS_CHANGED_FRAMES;
}

BOOLEAN
CamFocusStep(
    _Inout_ PCAM_FOCUS Focus,
    _In_ ULONG64 Sharpness,
    _In_ BOOLEAN ExposureSettled)
{
    ULONG Step = Focus->State == CamFocusCoarse ? FOCUS_COARSE : FOCUS_FINE, Best;
    BOOLEAN Found;

    if (Focus->Wait)
    {
        --Focus->Wait;
        return FALSE;
    }
    if (Focus->State == CamFocusLocked)
        return FALSE;
    if (Focus->State == CamFocusHold && !CamFocusHasChanged(Focus, Sharpness, ExposureSettled))
        return FALSE;
    /* In the dark the exposure may never settle */
    if (Focus->State == CamFocusBegin && !ExposureSettled && Focus->Falling)
    {
        --Focus->Falling;
        return FALSE;
    }
    if (Focus->State == CamFocusHold || Focus->State == CamFocusBegin)
    {
        CamFocusSearch(Focus, CamFocusCoarse, 0, Focus->Range);
        return TRUE;
    }

    Focus->Worst = min(Focus->Worst, Sharpness);
    if (Sharpness > Focus->Best)
    {
        Focus->Best = Sharpness;
        Focus->BestPosition = Focus->Position;
        Focus->Falling = 0;
    }
    else if (Sharpness * 4 < Focus->Best * 3)
    {
        ++Focus->Falling;
    }
    if (Focus->Position < Focus->Last && Focus->Falling < FOCUS_FALLING)
    {
        Focus->Position = min(Focus->Position + Step, Focus->Last);
        Focus->Wait = FOCUS_WAIT;
        return TRUE;
    }

    Best = Focus->BestPosition;
    if (Focus->State == CamFocusCoarse && Focus->Best * 100 > Focus->Worst * FOCUS_MIN_PERCENT)
    {
        CamFocusSearch(Focus, CamFocusFine, Best > 2 * FOCUS_FINE ? Best - 2 * FOCUS_FINE : 0, min(Best + 2 * FOCUS_FINE, Focus->Range));
        return TRUE;
    }
    Found = Focus->State == CamFocusFine;
    /* Without anything to focus on, far away is the best guess */
    CamFocusPlace(Focus, Found ? Best : 0);
    if (!Found)
        Focus->Outcome = KSCAMERA_EXTENDEDPROP_FOCUSSTATE_FAILED;
    if (!Focus->Once)
        Focus->State = CamFocusHold;
    CamFocusCompareAnew(Focus);
    return TRUE;
}
