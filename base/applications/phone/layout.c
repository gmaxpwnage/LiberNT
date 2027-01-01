/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Where everything is in the window
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <libernt/debug.h>
#include "layout.h"

/* In 96ths of an inch */
#define TWO_SIDES_WIDTH             640
#define LIST_WIDTH                  300
/* The buttons of a call without keys */
#define CALL_WIDTH                  300
#define TOP_HEIGHT                  44
/* The same on every side of a part, and between any two controls in it */
#define EDGE                        16
#define GAP                         8
#define KEY_LEAST                   30
/* Less than this is not worth making room for the keyboard */
#define ROOM_LEAST                  200

#define SCALE(Value) MulDiv(Value, View->Dpi, 96)
/* Left edge of one of the three columns of keys, and upper edge of the four rows. They fill the space to the pixel. */
#define COLUMN(Left, Right, Index) ((Left) + (Index) * ((Right) - (Left) + SCALE(GAP)) / 3)
#define ROW(Top, Bottom, Index) ((Top) + (Index) * ((Bottom) - (Top) + SCALE(GAP)) / 4)

/* Returns the lower edge of the keys, or Top if there is no room for them */
static
int
ArrangeKeys(
    _In_ const PHONE_VIEW *View,
    _Inout_ PPHONE_PLACES Places,
    _In_ int Left,
    _In_ int Right,
    _In_ int Top,
    _In_ int Bottom)
{
    int Gap = SCALE(GAP), Height = (Bottom - Top - 3 * Gap) / 4, Index;

    if (Height < SCALE(KEY_LEAST))
        return Top;
    for (Index = 0; Index < PHONE_KEY_COUNT; ++Index)
    {
        SetRect(&Places->Keys[Index], COLUMN(Left, Right, Index % 3), ROW(Top, Bottom, Index / 3),
                COLUMN(Left, Right, Index % 3 + 1) - Gap, ROW(Top, Bottom, Index / 3 + 1) - Gap);
    }
    return Bottom;
}

static
VOID
ArrangeMessages(
    _In_ const PHONE_VIEW *View,
    _Inout_ PPHONE_PLACES Places,
    _In_ int Left,
    _In_ int Right,
    _In_ int Top,
    _In_ int Bottom)
{
    int Gap = SCALE(GAP), Line = SCALE(36), State = SCALE(20), Send = SCALE(72);

    /* Next to the keyboard there is only room for a line of text */
    int Text = Bottom - Top > SCALE(360) ? SCALE(64) : Line;

    SetRect(&Places->Text, Left, Bottom - Text, Right - Send - Gap, Bottom);
    SetRect(&Places->Send, Right - Send, Bottom - Text, Right, Bottom);
    /* The keys of a new message have the space of a state that is empty */
    if (View->State || !View->NewMessage)
        SetRect(&Places->SendState, Left, Places->Text.top - State - Gap / 2, Right, Places->Text.top - Gap / 2);
    if (!View->NewMessage)
    {
        SetRect(&Places->Thread, Left, Top, Right + Gap, Places->SendState.top);
        return;
    }
    SetRect(&Places->To, Left, Top, COLUMN(Left, Right, 2) - Gap, Top + Line);
    SetRect(&Places->Delete, COLUMN(Left, Right, 2), Top, Right, Top + Line);
    /* With a keyboard on the screen the number can be typed */
    if (View->Keyboard == PHONE_NO_KEYBOARD)
        ArrangeKeys(View, Places, Left, Right, Top + Line + Gap, (View->State ? Places->SendState.top : Places->Text.top) - Gap);
}

/* The button that ends a call is next to the one that starts it, in the columns of the keys */
static
VOID
ArrangeCallButtons(
    _In_ const PHONE_VIEW *View,
    _Inout_ PPHONE_PLACES Places,
    _In_ int Left,
    _In_ int Right,
    _In_ int Top,
    _In_ int Bottom)
{
    int Gap = SCALE(GAP), Half = (Right - Left - Gap) / 2;

    if (View->Ringing)
    {
        SetRect(&Places->Answer, Left, Top, Left + Half, Bottom);
        SetRect(&Places->End, Right - Half, Top, Right, Bottom);
        return;
    }
    SetRect(&Places->Mute, Left, Top, COLUMN(Left, Right, 1) - Gap, Bottom);
    SetRect(&Places->Call, COLUMN(Left, Right, 1), Top, COLUMN(Left, Right, 2) - Gap, Bottom);
    SetRect(&Places->End, COLUMN(Left, Right, 2), Top, Right, Bottom);
}

static
VOID
ArrangeCalls(
    _In_ const PHONE_VIEW *View,
    _Inout_ PPHONE_PLACES Places,
    _In_ int Left,
    _In_ int Right,
    _In_ int Top,
    _In_ int Bottom)
{
    int Gap = SCALE(GAP), Line = SCALE(44), Width, Middle;

    if (View->InCall && View->Tones)
    {
        Middle = Top + Line + 2 * SCALE(24) + Gap;
        Middle = ArrangeKeys(View, Places, Left, Right, Middle, Bottom - Line - Gap) + Gap;
        if (!IsRectEmpty(&Places->Keys[0]))
        {
            SetRect(&Places->CallNumber, Left, Top, Right, Top + Line);
            SetRect(&Places->CallState, Left, Top + Line, Right, Top + Line + SCALE(24));
            SetRect(&Places->Tones, Left, Top + Line + SCALE(24), Right, Top + Line + 2 * SCALE(24));
            ArrangeCallButtons(View, Places, Left, Right, Middle, Middle + Line);
            return;
        }
    }
    if (View->InCall)
    {
        Width = min(SCALE(CALL_WIDTH), Right - Left);
        Left = (Left + Right - Width) / 2;
        Right = Left + Width;
        Middle = Top + (Bottom - Top) / 3;
        SetRect(&Places->CallNumber, Left, Middle - Line, Right, Middle);
        SetRect(&Places->CallState, Left, Middle, Right, Middle + SCALE(24));
        Middle = min(Middle + SCALE(24) + 3 * Gap, Bottom - Line);
        ArrangeCallButtons(View, Places, Left, Right, Middle, Middle + Line);
        return;
    }
    SetRect(&Places->Number, Left, Top, COLUMN(Left, Right, 2) - Gap, Top + Line);
    SetRect(&Places->Delete, COLUMN(Left, Right, 2), Top, Right, Top + Line);
    Top += Line + Gap;
    ArrangeKeys(View, Places, Left, Right, Top, Bottom - Line - Gap);
    if (!IsRectEmpty(&Places->Keys[0]))
        Top = Places->Keys[PHONE_KEY_COUNT - 1].bottom + Gap;
    SetRect(&Places->Call, Left, min(Top, Bottom - Line), Right, min(Top, Bottom - Line) + Line);
}

VOID
PhoneArrange(
    _In_ const PHONE_VIEW *View,
    _Out_ PPHONE_PLACES Places)
{
    int Gap = SCALE(GAP), Edge = SCALE(EDGE), Top = View->Caption, Bottom = View->Height, Tab = SCALE(92), Line = SCALE(36);
    int Left, Right, Action = SCALE(116);
    BOOLEAN ShowsCall = View->Calls && View->InCall;

    ZeroMemory(Places, sizeof(*Places));
    if (View->Width <= 0 || View->Height <= Top)
        return;
    ASSERT(View->Dpi);
    Places->Wide = View->Width >= SCALE(TWO_SIDES_WIDTH);
    if (View->Keyboard < Bottom && View->Keyboard - Top >= SCALE(ROOM_LEAST))
        Bottom = View->Keyboard;

    /* The names of the tabs start at the edge, not their buttons */
    Left = Edge - SCALE(PHONE_TEXT_INSET);
    SetRect(&Places->Tabs[0], Left, Top, Left + Tab, Top + SCALE(TOP_HEIGHT));
    SetRect(&Places->Tabs[1], Left + Tab, Top, Left + 2 * Tab, Top + SCALE(TOP_HEIGHT));
    SetRect(&Places->Status, Left + 2 * Tab + Gap, Top, View->Width - Edge, Top + SCALE(TOP_HEIGHT));
    Top += SCALE(TOP_HEIGHT);
    if (View->InCall && !(ShowsCall && (Places->Wide || View->Detail)))
    {
        SetRect(&Places->CallBar, Edge, Top, View->Width - Edge, Top + Line);
        Top += Line + Gap;
    }
    if (Places->Wide || View->Detail)
        SetRect(&Places->Pane, Places->Wide ? SCALE(LIST_WIDTH) : 0, Top, View->Width, View->Height);
    Top += Edge;
    Bottom -= Edge;

    if (Places->Wide || !View->Detail)
    {
        Left = Edge;
        Right = (Places->Wide ? SCALE(LIST_WIDTH) : View->Width) - Edge;
        SetRect(&Places->ListTitle, Left, Top, Right - Action - Gap, Top + Line);
        /* A wide window has the keys next to the list all the time */
        if (!View->Calls || !Places->Wide)
            SetRect(&Places->ListAction, Right - Action, Top, Right, Top + Line);
        SetRect(&Places->Search, Left, Top + Line + Gap, Right, Top + 2 * Line + Gap);
        SetRect(&Places->List, Left, Places->Search.bottom + Gap, Right + Gap, max(Bottom, Places->Search.bottom + Gap));
    }
    if (!Places->Wide && !View->Detail)
        return;

    Left = Places->Pane.left + Edge;
    Right = Places->Pane.right - Edge;
    if (!View->Calls && !View->NewMessage && !View->Conversation)
        return;
    SetRect(&Places->Title, Left, Top, Right, Top + Line);
    if (!Places->Wide)
    {
        SetRect(&Places->Back, Left, Top, Left + SCALE(64), Top + Line);
        Places->Title.left = Places->Back.right + Gap;
    }
    if (!View->Calls && !View->NewMessage)
    {
        SetRect(&Places->TitleAction, Right - SCALE(72), Top, Right, Top + Line);
        Places->Title.right = Places->TitleAction.left - Gap;
    }
    Top += Line + Gap;
    if (View->Calls)
        ArrangeCalls(View, Places, Left, Right, Top, Bottom);
    else
        ArrangeMessages(View, Places, Left, Right, Top, Bottom);
}
