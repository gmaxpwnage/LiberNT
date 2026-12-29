/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The camera app's choice of the flash and of the frame that becomes the photo
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <windef.h>
#include "base/applications/camera/shot.c"
#include <hostrt.h>

/* Frames until the photo, with the brightness of a real rear camera when a light comes on */
static ULONG Take(SHOT *Shot, FLASH_MODE Mode, ULONG Dark, const UCHAR *Lit, ULONG LitCount, BOOLEAN *Light)
{
    ULONG Index, After = 0;

    *Light = FALSE;
    ShotBegin(Shot, Mode);
    for (Index = 1; Index < 200; ++Index)
    {
        ULONG Level = !*Light ? Dark : Lit[min(After, LitCount - 1)];

        if (*Light)
            ++After;
        switch (ShotFrame(Shot, Level, 0))
        {
            case ShotLight:
                HOST_CHECK(!*Light && Mode != FlashOff);
                *Light = TRUE;
                break;
            case ShotSave:
                HOST_CHECK(!Shot->Busy && !Shot->Lit);
                return Index;
            default:
                HOST_CHECK(Shot->Busy);
        }
    }
    HostFail("no photo");
}

static VOID Warm(SHOT *Shot, ULONG Level)
{
    ULONG Index;

    ShotReset(Shot);
    for (Index = 0; Index < 100; ++Index)
        HOST_CHECK(ShotFrame(Shot, Level, 0) == ShotNothing);
}

int main(void)
{
    static const UCHAR Room[] = { 133, 143, 148, 148, 132 };
    static const UCHAR Night[] = { 10, 10, 10, 62, 62, 62, 62, 62, 107, 107, 106, 106, 133 };
    static const UCHAR Still[] = { 10 };
    static UCHAR Pixels[16 * 16 * 4];
    UCHAR Shaking[256];
    BOOLEAN Light;
    ULONG Index, Frames;
    SHOT Shot;

    Warm(&Shot, 133);
    HOST_CHECK(Take(&Shot, FlashOff, 133, Room, sizeof(Room), &Light) == 1 && !Light);
    HOST_CHECK(Take(&Shot, FlashAuto, 133, Room, sizeof(Room), &Light) == 1 && !Light);
    Frames = Take(&Shot, FlashOn, 133, Room, sizeof(Room), &Light);
    HOST_CHECK(Light && Frames > sizeof(Room) + 1 && Frames <= 20);
    HOST_CHECK(ShotFrame(&Shot, 133, 0) == ShotNothing);

    Warm(&Shot, 10);
    HOST_CHECK(Take(&Shot, FlashOff, 10, Night, sizeof(Night), &Light) == 1 && !Light);
    /* The photo waits for the last step of the exposure */
    Frames = Take(&Shot, FlashAuto, 10, Night, sizeof(Night), &Light);
    HOST_CHECK(Light && Shot.Level == 133 && Frames <= 1 + 90);
    /* A light that changes nothing still ends in a photo */
    Frames = Take(&Shot, FlashAuto, 10, Still, sizeof(Still), &Light);
    HOST_CHECK(Light && Frames <= 1 + 90);
    for (Index = 0; Index < sizeof(Shaking); ++Index)
        Shaking[Index] = Index & 1 ? 90 : 120;
    HOST_CHECK(Take(&Shot, FlashOn, 10, Shaking, sizeof(Shaking), &Light) == 1 + 90 && Light);

    /* Auto does not take the dark start of a stream for a dark room */
    ShotReset(&Shot);
    ShotBegin(&Shot, FlashAuto);
    for (Index = 0; Index < 9; ++Index)
        HOST_CHECK(ShotFrame(&Shot, 25, 0) == ShotNothing);
    for (Index = 0; Index < 5; ++Index)
        HOST_CHECK(ShotFrame(&Shot, 133, 0) == ShotNothing);
    HOST_CHECK(ShotFrame(&Shot, 133, 0) == ShotSave);
    /* The others do not wait for it */
    ShotReset(&Shot);
    HOST_CHECK(Take(&Shot, FlashOff, 25, Room, sizeof(Room), &Light) <= 7 && !Light);

    /* The photo waits for a lens that moves with every third frame, but not for ever */
    Warm(&Shot, 133);
    ShotBegin(&Shot, FlashOff);
    for (Index = 0; Index < 60; ++Index)
        HOST_CHECK(ShotFrame(&Shot, 133, 1 + Index / 3) == ShotNothing);
    for (Index = 0; Index < 6 && ShotFrame(&Shot, 133, 20) == ShotNothing; ++Index)
        ;
    HOST_CHECK(Index >= 3 && Index < 6 && !Shot.Busy);
    ShotBegin(&Shot, FlashOff);
    for (Index = 1; Index < 90; ++Index)
        HOST_CHECK(ShotFrame(&Shot, 133, 100 + Index) == ShotNothing);
    HOST_CHECK(ShotFrame(&Shot, 133, 500) == ShotSave);

    HOST_CHECK(ShotMeasure(Pixels, 16, 16) == 0);
    for (Index = 0; Index < sizeof(Pixels); Index += 4)
        Pixels[Index] = Pixels[Index + 1] = Pixels[Index + 2] = 200;
    HOST_CHECK(ShotMeasure(Pixels, 16, 16) == 200);
    HOST_CHECK(ShotMeasure(Pixels, 0, 0) == 0);
    return HOST_CHECK_DONE();
}
