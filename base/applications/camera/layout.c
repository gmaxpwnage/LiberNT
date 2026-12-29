/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Where the parts of the window are
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include "layout.h"

/* All of these are in 96ths of an inch */
#define SHUTTER             64
#define BUTTON              44
#define BAR                 96
#define SPACE               16
#define ROW                 44
#define LABEL               120
#define SLIDER_HEIGHT       32
#define ROW_WIDTH           520

#define SCALE(Value)        MulDiv(Value, (int)View->Dpi, 96)

static void
Center(RECT *Place, int X, int Y, int Size)
{
    SetRect(Place, X - Size / 2, Y - Size / 2, X - Size / 2 + Size, Y - Size / 2 + Size);
}

static void
PlaceRow(const CAMERA_VIEW *View, int Width, int Bottom, RECT *Label, RECT *Slider)
{
    int Inner = min(Width - 2 * SCALE(SPACE), SCALE(ROW_WIDTH)), Left = (Width - Inner) / 2, Top = Bottom - SCALE(ROW);

    SetRect(Label, Left, Top, Left + SCALE(LABEL), Bottom);
    Top += (SCALE(ROW) - SCALE(SLIDER_HEIGHT)) / 2;
    SetRect(Slider, Label->right, Top, Left + Inner, Top + SCALE(SLIDER_HEIGHT));
}

void
CameraArrange(const CAMERA_VIEW *View, CAMERA_PLACES *Places)
{
    RECT *Buttons[] = { &Places->Settings, &Places->Flash, &Places->FocusMode, &Places->Camera };
    int Near = SCALE(SHUTTER) / 2 + SCALE(SPACE) + SCALE(BUTTON) / 2, Far = Near + SCALE(BUTTON) + SCALE(SPACE) / 2;
    int Offsets[] = { -Far, -Near, Near, Far }, Index, X, Y, Bottom, Width;

    ZeroMemory(Places, sizeof(*Places));
    Places->Wide = View->Width > View->Height - View->Caption;
    Width = Places->Wide ? View->Width - SCALE(BAR) : View->Width;
    Bottom = Places->Wide ? View->Height : View->Height - SCALE(BAR);
    X = Places->Wide ? Width + SCALE(BAR) / 2 : View->Width / 2;
    Y = Places->Wide ? View->Caption + (View->Height - View->Caption) / 2 : Bottom + SCALE(BAR) / 2;
    Center(&Places->Photo, X, Y, SCALE(SHUTTER));
    for (Index = 0; Index < (int)ARRAYSIZE(Buttons); Index++)
        Center(Buttons[Index], Places->Wide ? X : X + Offsets[Index], Places->Wide ? Y + Offsets[Index] : Y, SCALE(BUTTON));

    if (View->Focus)
    {
        PlaceRow(View, Width, Bottom, &Places->FocusText, &Places->Focus);
        Bottom -= SCALE(ROW);
    }
    SetRect(&Places->Picture, 0, View->Caption, max(Width, 0), max(Bottom, View->Caption));
}
