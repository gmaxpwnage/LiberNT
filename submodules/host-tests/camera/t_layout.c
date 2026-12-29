/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The controls of the Camera app are in the window, apart from each other and beside the picture
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <string.h>
#include <hostcheck.h>

static int Ratio(int Value, int Numerator, int Denominator)
{
    return (int)(((LONGLONG)Value * Numerator + Denominator / 2) / Denominator);
}

static BOOL Set(RECT *Part, int Left, int Top, int Right, int Bottom)
{
    Part->left = Left, Part->top = Top, Part->right = Right, Part->bottom = Bottom;
    return TRUE;
}

#define MulDiv Ratio
#define SetRect Set
#include "base/applications/camera/layout.c"

static BOOL Empty(const RECT *Part)
{
    return Part->left >= Part->right || Part->top >= Part->bottom;
}

int main(void)
{
    static const struct { int Width, Height; UINT Dpi; } Sizes[] =
    {
        { 1080, 2130, 259 }, { 2220, 990, 259 }, { 1080, 2130, 96 }, { 900, 620, 96 }, { 1920, 1040, 96 }, { 800, 552, 120 },
        { CAMERA_LEAST_WIDTH, CAMERA_LEAST_HEIGHT + 32, 96 }, { CAMERA_LEAST_WIDTH * 2, CAMERA_LEAST_HEIGHT * 2 + 64, 192 },
        { 1000, CAMERA_LEAST_HEIGHT + 32, 96 }
    };
    CAMERA_VIEW View;
    CAMERA_PLACES Places;
    const RECT *Parts[] = { &Places.Picture, &Places.Photo, &Places.Flash, &Places.FocusMode, &Places.Settings, &Places.Camera,
                            &Places.FocusText, &Places.Focus };
    ULONG Size, Focus, First, Second;

    for (Size = 0; Size < ARRAYSIZE(Sizes); ++Size)
    {
        for (Focus = 0; Focus < 2; ++Focus)
        {
            memset(&View, 0, sizeof(View));
            View.Width = Sizes[Size].Width, View.Height = Sizes[Size].Height, View.Dpi = Sizes[Size].Dpi;
            View.Caption = MulDiv(32, View.Dpi, 96), View.Focus = Focus;
            CameraArrange(&View, &Places);
            HOST_CHECK(Empty(&Places.Focus) == !View.Focus && Empty(&Places.FocusText) == !View.Focus);
            HOST_CHECK(Places.Wide == (Places.Photo.left >= Places.Picture.right));
            for (First = 0; First < ARRAYSIZE(Parts); ++First)
            {
                if (First < 6)
                    HOST_CHECK(!Empty(Parts[First]));
                if (Empty(Parts[First]))
                    continue;
                HOST_CHECK(Parts[First]->left >= 0 && Parts[First]->right <= View.Width);
                HOST_CHECK(Parts[First]->top >= View.Caption && Parts[First]->bottom <= View.Height);
                for (Second = First + 1; Second < ARRAYSIZE(Parts); ++Second)
                {
                    HOST_CHECK(Empty(Parts[Second]) || Parts[First]->right <= Parts[Second]->left || Parts[Second]->right <= Parts[First]->left ||
                               Parts[First]->bottom <= Parts[Second]->top || Parts[Second]->bottom <= Parts[First]->top);
                }
            }
        }
    }
    memset(&View, 0, sizeof(View));
    View.Dpi = 96;
    CameraArrange(&View, &Places);
    HOST_CHECK(Empty(&Places.Picture) && Places.Picture.right >= 0);
    return HOST_CHECK_DONE();
}
