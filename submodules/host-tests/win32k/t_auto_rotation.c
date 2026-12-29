/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which way the screen turns, what programs are told about it, and where a touch lands on it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <stdio.h>
#include <stdlib.h>

#define _In_
#define _Inout_
#define VOID void
#define ASSERT(x) do { if (!(x)) { printf("ASSERT %s failed\n", #x); exit(1); } } while (0)
typedef unsigned int ULONG, *PULONG;
typedef unsigned char UCHAR, BOOLEAN;

enum { DMDO_DEFAULT, DMDO_90, DMDO_180, DMDO_270 };
enum
{
    AR_ENABLED = 0, AR_DISABLED = 1, AR_SUPPRESSED = 2, AR_REMOTESESSION = 4, AR_MULTIMON = 8, AR_NOSENSOR = 0x10
};
enum
{
    ORIENTATION_PREFERENCE_NONE = 0, ORIENTATION_PREFERENCE_LANDSCAPE = 1, ORIENTATION_PREFERENCE_PORTRAIT = 2,
    ORIENTATION_PREFERENCE_LANDSCAPE_FLIPPED = 4, ORIENTATION_PREFERENCE_PORTRAIT_FLIPPED = 8
};

#include "../../../subsystems/win/win32k/user/ntuser/autorotate.h"

static int Failures;

#define CHECK(x) do { if (!(x)) { printf("%d: %s\n", __LINE__, #x); ++Failures; } } while (0)

static void TestNames(void)
{
    CHECK(UserAutoRotationName(DMDO_90, 0) == ORIENTATION_PREFERENCE_PORTRAIT);
    CHECK(UserAutoRotationName(DMDO_270, 0) == ORIENTATION_PREFERENCE_PORTRAIT_FLIPPED);
    CHECK(UserAutoRotationName(DMDO_DEFAULT, 1) == ORIENTATION_PREFERENCE_PORTRAIT);
    CHECK(UserAutoRotationName(DMDO_90, 1) == ORIENTATION_PREFERENCE_LANDSCAPE_FLIPPED);
    CHECK(UserAutoRotationName(DMDO_270, 1) == ORIENTATION_PREFERENCE_LANDSCAPE);
}

static void TestChoice(void)
{
    ULONG Device, Current, Preferences, Portrait, Chosen;

    for (Portrait = 0; Portrait < 2; ++Portrait)
    {
        for (Device = 0; Device < 4; ++Device)
        {
            for (Current = 0; Current < 4; ++Current)
            {
                CHECK(UserAutoRotationChoose(Device, Current, Portrait, ORIENTATION_PREFERENCE_NONE) == Device);
                for (Preferences = 1; Preferences < 16; ++Preferences)
                {
                    Chosen = UserAutoRotationChoose(Device, Current, Portrait, Preferences);
                    CHECK(Chosen < 4 && (UserAutoRotationName(Chosen, Portrait) & Preferences));
                    if (Preferences & UserAutoRotationName(Device, Portrait))
                        CHECK(Chosen == Device);
                    else if (Preferences & UserAutoRotationName(Current, Portrait))
                        CHECK(Chosen == Current);
                }
            }
        }
    }
    CHECK(UserAutoRotationChoose(DMDO_DEFAULT, DMDO_DEFAULT, 1, ORIENTATION_PREFERENCE_LANDSCAPE) == DMDO_270);
}

static void TestState(void)
{
    CHECK(UserAutoRotationState(1, 1, 0, 1, ORIENTATION_PREFERENCE_NONE) == AR_ENABLED);
    CHECK(UserAutoRotationState(0, 1, 0, 1, ORIENTATION_PREFERENCE_NONE) == AR_NOSENSOR);
    CHECK(UserAutoRotationState(1, 0, 0, 2, ORIENTATION_PREFERENCE_NONE) == (AR_DISABLED | AR_MULTIMON));
    CHECK(UserAutoRotationState(1, 1, 1, 1, ORIENTATION_PREFERENCE_NONE) == AR_REMOTESESSION);
    CHECK(UserAutoRotationState(1, 1, 0, 1, ORIENTATION_PREFERENCE_PORTRAIT) == AR_SUPPRESSED);
    CHECK(UserAutoRotationState(1, 1, 0, 1, ORIENTATION_PREFERENCE_PORTRAIT | ORIENTATION_PREFERENCE_LANDSCAPE) == AR_ENABLED);
}

/* The corner of the panel that is at the top left of the screen once the device was turned clockwise */
static void TestTouch(void)
{
    static const ULONG TopLeft[4][2] = { { 0, 0 }, { 0, 100 }, { 100, 100 }, { 100, 0 } };
    ULONG Direction, X, Y;

    for (Direction = 0; Direction < 4; ++Direction)
    {
        X = TopLeft[Direction][0];
        Y = TopLeft[Direction][1];
        UserTurnPanelPosition(Direction, 100, &X, &Y);
        CHECK(X == 0 && Y == 0);
        X = TopLeft[(Direction + 1) % 4][0];
        Y = TopLeft[(Direction + 1) % 4][1];
        UserTurnPanelPosition(Direction, 100, &X, &Y);
        CHECK(X == 0 && Y == 100);
    }
    X = 10;
    Y = 30;
    UserTurnPanelPosition(DMDO_90, 100, &X, &Y);
    CHECK(X == 70 && Y == 10);
}

int main(void)
{
    TestNames();
    TestChoice();
    TestState();
    TestTouch();
    printf("auto rotation: %d failures\n", Failures);
    return Failures != 0;
}
