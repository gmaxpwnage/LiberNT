/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The call on the lock screen fits on every screen, and a second touch of "Answer" does not hang up
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#undef NDEBUG
#include <assert.h>

typedef struct { int left, top, right, bottom; } RECT;
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))

static void SetRect(RECT *Rect, int Left, int Top, int Right, int Bottom)
{
    *Rect = (RECT){ Left, Top, Right, Bottom };
}

#include "place_call.h"

static int Inside(const RECT *Inner, const RECT *Outer)
{
    return Inner->left < Inner->right && Inner->top < Inner->bottom && Inner->left >= Outer->left && Inner->right <= Outer->right &&
           Inner->top >= Outer->top && Inner->bottom <= Outer->bottom;
}

int main(void)
{
    static const int Sizes[][2] = { { 640, 480 }, { 1024, 768 }, { 1080, 2220 }, { 2220, 1080 }, { 720, 1280 }, { 1920, 1080 }, { 3840, 2160 } };
    RECT Screen, Card, Number, State, Answer, End;
    unsigned Index, Page;
    int Width, Height, Top;
    float Scale;

    for (Index = 0; Index < sizeof(Sizes) / sizeof(Sizes[0]); ++Index)
    {
        Width = Sizes[Index][0];
        Height = Sizes[Index][1];
        /* As LogonScreen::Initialize, LockDate and Layout have it */
        Scale = max(0.6f, min(2.0f, Height / 1080.0f));
        for (Page = 0; Page < 2; ++Page)
        {
            Top = Page ? (int)(24 * Scale) : (int)(Height * 0.17f) + (int)(240 * Scale);
            PlaceCall(Width, Top, Scale, &Card, &Number, &State, &Answer, &End);
            SetRect(&Screen, 0, Top, Width, Page ? (int)(Height * 0.36f) - (int)(84 * Scale) : Height - (int)(126 * Scale));
            assert(Inside(&Card, &Screen));
            assert(Inside(&Number, &Card) && Inside(&State, &Card) && Inside(&Answer, &Card) && Inside(&End, &Card));
            assert(Number.bottom <= State.top && State.bottom <= Answer.top && Answer.top == End.top);
            assert(Answer.right < End.left);
            /* A finger needs 9 mm, which is 34 at 96 dots per inch */
            assert(Answer.bottom - Answer.top >= (int)(44 * Scale) && End.right - End.left >= (int)(150 * Scale));
        }
    }
    return 0;
}
