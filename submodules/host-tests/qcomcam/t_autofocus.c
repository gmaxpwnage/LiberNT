/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Autofocus of the Qualcomm camera driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/multimedia/qcomcam/autofocus.c"
#undef NDEBUG
#include "drivers/multimedia/qcomcam/convert.c"
#include <hostrt.h>

#define RANGE 1150
#define WIDTH 2016
#define HEIGHT 1512
#define LINE 2528

typedef struct _SCENE
{
    ULONG Peak;
    /* Position where the sharpness is half of the best */
    ULONG Half;
    ULONG64 Noise;
    ULONG64 Detail;
} SCENE;

static ULONG64 Sharpness(const SCENE *Scene, ULONG Position)
{
    ULONG64 Off = Position > Scene->Peak ? Position - Scene->Peak : Scene->Peak - Position, Half = Scene->Half;

    return Scene->Noise + Scene->Detail * Half * Half / (Half * Half + Off * Off);
}

/* A frame shows the lens where it was two frames earlier. Returns the frames until the lens rests. */
static ULONG Run(CAM_FOCUS *Focus, const SCENE *Scene, BOOLEAN Settled, ULONG Frames, ULONG *Moves)
{
    ULONG Seen[3] = { Focus->Position, Focus->Position, Focus->Position }, Index, Last = 0;

    *Moves = 0;
    for (Index = 1; Index <= Frames; ++Index)
    {
        ULONG64 Value = Sharpness(Scene, Seen[0]) + Index % 3 * Scene->Noise / 50;

        Seen[0] = Seen[1];
        Seen[1] = Seen[2];
        if (CamFocusStep(Focus, Value, Settled))
        {
            HOST_CHECK(Focus->Position <= RANGE);
            ++*Moves;
            Last = Index;
        }
        Seen[2] = Focus->Position;
    }
    return Last;
}

static ULONG Distance(ULONG First, ULONG Second)
{
    return First > Second ? First - Second : Second - First;
}

static void CheckSearch(void)
{
    ULONG Peak, Frames, Moves;
    CAM_FOCUS Focus;

    for (Peak = 0; Peak <= RANGE; Peak += 7)
    {
        SCENE Scene = { Peak, 120, 1000, 20000 }, Next = { RANGE - Peak, 120, 1000, 20000 };

        RtlZeroMemory(&Focus, sizeof(Focus));
        CamFocusStart(&Focus, RANGE, FALSE);
        Frames = Run(&Focus, &Scene, TRUE, 100, &Moves);
        HOST_CHECK(Moves > 0 && Frames <= 75);
        HOST_CHECK(Distance(Focus.Position, Peak) <= 32);
        HOST_CHECK(Focus.State == CamFocusHold);
        /* It rests as long as nothing changes, and follows when something does */
        Run(&Focus, &Scene, TRUE, 300, &Moves);
        HOST_CHECK(Moves == 0);
        Run(&Focus, &Next, TRUE, 150, &Moves);
        /* A smaller step leaves more than 60% of the sharpness */
        HOST_CHECK(Distance(Focus.Position, Next.Peak) <= 32 || Distance(Peak, Next.Peak) < 140);
    }
}

static void CheckLimits(void)
{
    SCENE Flat = { 500, 120, 1000, 20 }, Detail = { 500, 120, 1000, 20000 };
    CAM_FOCUS Focus = { 0 };
    ULONG Moves, Index;

    CamFocusStart(&Focus, RANGE, FALSE);
    Run(&Focus, &Flat, TRUE, 200, &Moves);
    HOST_CHECK(Focus.Position == 0 && Focus.State == CamFocusHold);
    HOST_CHECK(Focus.Outcome == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_FAILED);
    Run(&Focus, &Flat, TRUE, 300, &Moves);
    HOST_CHECK(Moves == 0);

    /* Waits for the exposure, but not for ever */
    CamFocusStart(&Focus, RANGE, FALSE);
    for (Index = 0; Index < FOCUS_START_FRAMES; ++Index)
        HOST_CHECK(!CamFocusStep(&Focus, 1000, FALSE));
    HOST_CHECK(CamFocusStep(&Focus, 1000, FALSE));
    Run(&Focus, &Detail, TRUE, 200, &Moves);
    HOST_CHECK(Distance(Focus.Position, 500) <= 32);
    /* While the exposure changes, sharpness means nothing */
    Run(&Focus, &Flat, FALSE, 300, &Moves);
    HOST_CHECK(Moves == 0);
}

static UCHAR Data[LINE * HEIGHT];

/* Bars with soft edges, all samples alike. Their period has no factor in common with the rows and columns that are read. */
static ULONG64 Bars(ULONG Edge, ULONG Bright, BOOLEAN Upright)
{
    CAM_RAW Raw = { Data, LINE, WIDTH, HEIGHT, FALSE };
    ULONG X, Y, Place, Value;
    CAM_AREA Area;

    for (Y = 0; Y < HEIGHT; ++Y)
    {
        for (X = 0; X < WIDTH; X += 4)
        {
            Place = (Upright ? X / 4 : Y) % 126;
            Place = Place < 63 ? Place : 126 - Place;
            Place = Place < 32 - Edge / 2 ? 0 : min(Place - (32 - Edge / 2), Edge);
            Value = SHARPNESS_BLACK + Bright + Bright * Place / Edge;
            memset(&Data[Y * LINE + X / 4 * 5], Value >> 2, 4);
            Data[Y * LINE + X / 4 * 5 + 4] = (UCHAR)((Value & 3) * 0x55);
        }
    }
    CamMiddleArea(&Raw, &Area);
    return CamMeasureSharpness(&Raw, &Area);
}

static void CheckOrders(void)
{
    SCENE Near = { 900, 120, 1000, 20000 }, Far = { 100, 120, 1000, 20000 };
    CAM_FOCUS Focus = { 0 }, Last;
    ULONG Moves, Index;

    HOST_CHECK(!CamFocusIsBusy(&Focus) && Focus.Outcome == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_UNINITIALIZED);
    CamFocusStart(&Focus, RANGE, TRUE);
    HOST_CHECK(CamFocusIsBusy(&Focus));
    for (Index = 0; Index < 100 && CamFocusIsBusy(&Focus); ++Index)
        CamFocusStep(&Focus, Sharpness(&Near, Focus.Position), TRUE);
    HOST_CHECK(Index < 80 && Distance(Focus.Position, 900) <= 32);
    HOST_CHECK(Focus.State == CamFocusLocked && Focus.Outcome == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_FOCUSED);
    /* The lock holds whatever the picture does, until the next order */
    Run(&Focus, &Far, TRUE, 300, &Moves);
    HOST_CHECK(Moves == 0);
    Last = Focus;
    CamFocusStart(&Focus, RANGE, FALSE);
    Run(&Focus, &Far, TRUE, 200, &Moves);
    HOST_CHECK(Distance(Focus.Position, 100) <= 32 && Focus.State == CamFocusHold);

    /* Another area is no change of the picture */
    CamFocusCompareAnew(&Focus);
    for (Index = 0; Index < 50; ++Index)
        HOST_CHECK(!CamFocusStep(&Focus, 7, TRUE));

    CamFocusPlace(&Focus, 555);
    HOST_CHECK(CamFocusIsBusy(&Focus) && !CamFocusSearches(&Focus));
    for (Index = 0; CamFocusIsBusy(&Focus); ++Index)
        HOST_CHECK(!CamFocusStep(&Focus, 1, TRUE));
    HOST_CHECK(Index == FOCUS_WAIT && Focus.Position == 555 && Focus.State == CamFocusLocked);

    CamFocusStart(&Focus, RANGE, FALSE);
    Run(&Focus, &Near, TRUE, 10, &Moves);
    HOST_CHECK(CamFocusSearches(&Focus));
    CamFocusLock(&Focus);
    HOST_CHECK(Focus.State == CamFocusLocked && Focus.Outcome == KSCAMERA_EXTENDEDPROP_FOCUSSTATE_LOST);
    Focus = Last;
    CamFocusReturn(&Focus);
    HOST_CHECK(Focus.Position == Last.Position && Focus.State == CamFocusLocked && Focus.Wait == FOCUS_WAIT);
}

/* The conversion tells where the lit samples of an area appear in the picture */
static void CheckRegion(ULONG Width, ULONG Height, ULONG Step)
{
    static const RECT Regions[] =
    {
        { 0, 0, 0x7fffffff, 0x7fffffff }, { 0, 0, 0x30000000, 0x20000000 }, { 0x50000000, 0x60000000, 0x7fffffff, 0x7fffffff },
        { 0x10000000, 0x40000000, 0x28000000, 0x70000000 }, { 0x58000000, 0x08000000, 0x70000000, 0x18000000 }
    };
    CAM_RAW Raw = { Data, LINE, WIDTH, HEIGHT, FALSE };
    CAM_MODE Mode = { (USHORT)Width, (USHORT)Height, (USHORT)Step };
    PUCHAR Picture = malloc(CAM_MODE_SIZE(&Mode));
    PCAM_WORK Work = malloc(sizeof(*Work));
    PCAM_TONE Tone = malloc(sizeof(*Tone));
    CAM_CONTROL Control;
    ULONG Index, X, Y, Strip;
    CAM_AREA Area;

    CamControlStart(&Control, 2000, CAM_GAIN_ONE * 4);
    CamSetTone(Tone, &Control);
    for (Index = 0; Index < RTL_NUMBER_OF(Regions); ++Index)
    {
        const RECT *Region = &Regions[Index];
        LONG Left = MAXLONG, Top = MAXLONG, Right = 0, Bottom = 0;

        CamRegionArea(&Raw, &Mode, Region, &Area);
        HOST_CHECK(Area.Top < Area.Bottom && Area.Bottom <= HEIGHT && Area.Left < Area.Right && Area.Right <= WIDTH);
        for (Y = 0; Y < HEIGHT; ++Y)
        {
            for (X = 0; X < WIDTH; X += 4)
            {
                BOOLEAN Lit = Y >= Area.Top && Y < Area.Bottom && X + 4 > Area.Left && X < Area.Right;

                memset(&Data[Y * LINE + X / 4 * 5], Lit ? 200 : 16, 4);
                Data[Y * LINE + X / 4 * 5 + 4] = 0;
            }
        }
        for (Strip = 0; Strip < CamStripCount(&Mode); ++Strip)
            CamConvertStrip(Work, Tone, &Raw, &Mode, Strip, Picture);
        for (Y = 0; Y < Height; ++Y)
        {
            for (X = 0; X < Width; ++X)
            {
                if (Picture[Y * Width + X] < 100)
                    continue;
                Left = min(Left, (LONG)X);
                Right = max(Right, (LONG)X + 1);
                Top = min(Top, (LONG)Y);
                Bottom = max(Bottom, (LONG)Y + 1);
            }
        }
        HOST_CHECK(abs(Left - (LONG)(((ULONG64)Region->left * Width) >> 31)) <= 5);
        HOST_CHECK(abs(Right - (LONG)(((ULONG64)Region->right * Width) >> 31)) <= 5);
        HOST_CHECK(abs(Top - (LONG)(((ULONG64)Region->top * Height) >> 31)) <= 5);
        HOST_CHECK(abs(Bottom - (LONG)(((ULONG64)Region->bottom * Height) >> 31)) <= 5);
    }
    free(Tone);
    free(Work);
    free(Picture);
}

/* A point grows to a size that can be measured, also in a corner */
static void CheckPoints(void)
{
    static const LONG Places[] = { 0, 0x40000000, 0x7fffffff };
    CAM_RAW Raw = { Data, LINE, WIDTH, HEIGHT, FALSE };
    CAM_MODE Mode = { 1080, 1920, 1 };
    CAM_AREA Area;
    ULONG X, Y;

    for (Y = 0; Y < 3; ++Y)
    {
        for (X = 0; X < 3; ++X)
        {
            RECT Point = { Places[X], Places[Y], Places[X], Places[Y] };

            CamRegionArea(&Raw, &Mode, &Point, &Area);
            HOST_CHECK(Area.Bottom - Area.Top == FOCUS_MIN_SAMPLES && Area.Right - Area.Left == FOCUS_MIN_SAMPLES);
            HOST_CHECK(Area.Bottom <= HEIGHT && Area.Right <= WIDTH);
            HOST_CHECK(X != 1 || Area.Top == HEIGHT / 2 - FOCUS_MIN_SAMPLES / 2);
            HOST_CHECK(Y != 1 || Area.Left == WIDTH / 2 - FOCUS_MIN_SAMPLES / 2);
        }
    }
}

/* Detail counts only inside the area */
static void CheckArea(void)
{
    CAM_RAW Raw = { Data, LINE, WIDTH, HEIGHT, FALSE };
    CAM_AREA Inside = { 200, 600, 200, 600 }, Outside = { 800, 1200, 1000, 1400 }, Whole = { 0, HEIGHT, 0, WIDTH };
    ULONG X, Y;

    memset(Data, 100, sizeof(Data));
    for (Y = 200; Y < 600; ++Y)
        for (X = 200; X < 600; X += 4)
            memset(&Data[Y * LINE + X / 4 * 5], X / 4 % 3 * 60, 5);
    HOST_CHECK(CamMeasureSharpness(&Raw, &Inside) > 1000);
    HOST_CHECK(CamMeasureSharpness(&Raw, &Outside) == 0);
    HOST_CHECK(CamMeasureSharpness(&Raw, &Whole) > 0);
}

int main(void)
{
    ULONG Edge, Way;
    ULONG64 Last, Next;

    CheckSearch();
    CheckLimits();
    CheckOrders();
    CheckRegion(1512, 2016, 1);
    CheckRegion(1080, 1920, 1);
    CheckRegion(720, 960, 2);
    CheckPoints();
    CheckArea();
    for (Way = 0; Way < 2; ++Way)
    {
        Last = Bars(4, 200, (BOOLEAN)Way);
        /* The brightness does not count */
        Next = Bars(4, 100, (BOOLEAN)Way);
        HOST_CHECK(Next * 10 > Last * 9 && Next * 9 < Last * 10);
        for (Edge = 8; Edge <= 64; Edge *= 2)
        {
            Next = Bars(Edge, 200, (BOOLEAN)Way);
            HOST_CHECK(Next * 5 < Last * 4);
            Last = Next;
        }
    }
    return HOST_CHECK_DONE();
}
