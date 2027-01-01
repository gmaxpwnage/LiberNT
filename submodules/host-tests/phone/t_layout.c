/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Everything in the window of the Phone app can be seen and reached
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

static BOOL Empty(const RECT *Part)
{
    return Part->left >= Part->right || Part->top >= Part->bottom;
}

#define MulDiv Ratio
#define SetRect Set
#define IsRectEmpty Empty
#include "base/applications/phone/layout.c"

static BOOL Inside(const RECT *Part, int Width, int Bottom)
{
    return Part->left >= 0 && Part->top >= 0 && Part->right <= Width && Part->bottom <= Bottom && Part->left < Part->right && Part->top < Part->bottom;
}

static BOOL Overlap(const RECT *First, const RECT *Second)
{
    return First->left < Second->right && Second->left < First->right && First->top < Second->bottom && Second->top < First->bottom;
}

/* The padding is the same on every side, and the parts of the keypad end on common lines */
static void CheckPadding(const PHONE_VIEW *View, const PHONE_PLACES *Places)
{
    int Edge = MulDiv(16, View->Dpi, 96), Gap = MulDiv(8, View->Dpi, 96);
    int Bottom = View->Keyboard < View->Height ? (int)View->Keyboard : View->Height, Index;

    if (!Empty(&Places->Search))
    {
        HOST_CHECK(Places->ListTitle.left == Edge && Places->Search.left == Edge && Places->List.left == Edge);
        HOST_CHECK(Places->Search.right == (Places->Wide ? Places->Pane.left : View->Width) - Edge);
        HOST_CHECK(Places->List.top == Places->Search.bottom + Gap && Places->Search.top == Places->ListTitle.bottom + Gap);
        HOST_CHECK(Empty(&Places->List) || Places->List.bottom == Bottom - Edge);
    }
    if (!Empty(&Places->Title))
    {
        HOST_CHECK((Places->Wide ? Places->Title.left : Places->Back.left) == Places->Pane.left + Edge);
        HOST_CHECK(Places->Title.top == Places->Pane.top + Edge);
        HOST_CHECK(!Places->Wide || Places->Title.top == Places->ListTitle.top);
    }
    if (!Empty(&Places->Send))
    {
        HOST_CHECK(Places->Text.left == Places->Pane.left + Edge && Places->Send.right == Places->Pane.right - Edge);
        HOST_CHECK(Places->Text.bottom == Bottom - Edge && Places->Send.bottom == Bottom - Edge && Places->Send.top == Places->Text.top);
    }
    if (Empty(&Places->Keys[0]))
    {
        HOST_CHECK(Empty(&Places->Number) || Places->Call.top == Places->Number.bottom + Gap || Places->Call.bottom == Bottom - Edge);
        return;
    }
    /* The keypad fills the pane: the same padding on the left, on the right and below */
    HOST_CHECK(Places->Keys[0].left == Places->Pane.left + Edge && Places->Keys[2].right == Places->Pane.right - Edge);
    for (Index = 0; Index < PHONE_KEY_COUNT; ++Index)
    {
        HOST_CHECK(Index % 3 == 2 || Places->Keys[Index + 1].left - Places->Keys[Index].right == Gap);
        HOST_CHECK(Index >= PHONE_KEY_COUNT - 3 || Places->Keys[Index + 3].top - Places->Keys[Index].bottom == Gap);
    }
    HOST_CHECK(Empty(&Places->To) || View->State || Places->Text.top - Places->Keys[PHONE_KEY_COUNT - 1].bottom == Gap);
    if (!Empty(&Places->To))
        HOST_CHECK(Places->To.right == Places->Keys[1].right && Places->Delete.left == Places->Keys[2].left);
    if (Empty(&Places->Number))
        return;
    HOST_CHECK(Places->Call.bottom == Bottom - Edge);
    HOST_CHECK(Places->Number.left == Places->Keys[0].left && Places->Number.right == Places->Keys[1].right);
    HOST_CHECK(Places->Delete.left == Places->Keys[2].left && Places->Delete.right == Places->Keys[2].right);
    HOST_CHECK(Places->Call.left == Places->Keys[0].left && Places->Call.right == Places->Keys[2].right);
    HOST_CHECK(Places->Keys[0].top - Places->Number.bottom == Gap && Places->Call.top - Places->Keys[PHONE_KEY_COUNT - 1].bottom == Gap);
}

/* No two parts lie on each other, and none is outside or below the keyboard */
static void Check(const PHONE_VIEW *View, PHONE_PLACES *Places)
{
    const RECT *Parts[42];
    ULONG Count = 0, First, Second;
    int Bottom = min((LONG)View->Height, View->Keyboard);

    PhoneArrange(View, Places);
    for (First = 0; First < 2; ++First)
        Parts[Count++] = &Places->Tabs[First];
    for (First = 0; First < PHONE_KEY_COUNT; ++First)
        Parts[Count++] = &Places->Keys[First];
#define PART(Name) Parts[Count++] = &Places->Name
    PART(Status), PART(CallBar), PART(ListTitle), PART(ListAction), PART(Search), PART(List), PART(Back), PART(Title), PART(TitleAction);
    PART(To), PART(Delete), PART(Thread), PART(SendState), PART(Text), PART(Send), PART(Number), PART(Call);
    PART(CallNumber), PART(CallState), PART(Tones), PART(Answer), PART(Mute), PART(End);
    for (First = 0; First < Count; ++First)
    {
        if (Empty(Parts[First]))
            continue;
        HOST_CHECK(Inside(Parts[First], View->Width, Bottom));
        for (Second = First + 1; Second < Count; ++Second)
            HOST_CHECK(Empty(Parts[Second]) || !Overlap(Parts[First], Parts[Second]));
    }
}

int main(void)
{
    static const struct { int Width, Height; UINT Dpi; } Sizes[] =
    {
        { 1080, 2130, 259 }, { 1080, 2130, 192 }, { 320, 480, 96 }, { 400, 680, 96 }, { 900, 640, 96 }, { 1920, 1040, 96 }, { 2220, 990, 192 }
    };
    PHONE_VIEW View;
    PHONE_PLACES Places;
    ULONG Size, Flags;

    for (Size = 0; Size < ARRAYSIZE(Sizes); ++Size)
    {
        for (Flags = 0; Flags < 512; ++Flags)
        {
            memset(&View, 0, sizeof(View));
            View.Width = Sizes[Size].Width, View.Height = Sizes[Size].Height, View.Dpi = Sizes[Size].Dpi;
            View.Caption = MulDiv(32, View.Dpi, 96);
            View.Calls = Flags & 1, View.Detail = !!(Flags & 2), View.NewMessage = !!(Flags & 4) && !View.Calls;
            View.Conversation = !!(Flags & 8), View.InCall = !!(Flags & 16), View.Tones = !!(Flags & 64), View.State = !!(Flags & 128);
            /* The other side only hears the keys of a call that was answered */
            View.Ringing = !!(Flags & 256) && View.InCall && !View.Tones;
            View.Keyboard = Flags & 32 ? View.Height * 6 / 10 : PHONE_NO_KEYBOARD;
            /* The smallest window has no room next to a keyboard */
            if ((Flags & 32) && View.Keyboard - View.Caption < MulDiv(ROOM_LEAST, View.Dpi, 96) + MulDiv(80, View.Dpi, 96))
                continue;
            Check(&View, &Places);
            CheckPadding(&View, &Places);
            HOST_CHECK(Places.Wide == (View.Width * 96 >= TWO_SIDES_WIDTH * (int)View.Dpi));
            if (View.NewMessage && (View.Detail || Places.Wide))
            {
                /* The number can be entered in every window, with a keyboard or with the keys */
                HOST_CHECK(!Empty(&Places.To) && !Empty(&Places.Text) && !Empty(&Places.Send));
                HOST_CHECK(Places.To.bottom <= Places.Text.top);
                if (!(Flags & 32) && MulDiv(View.Height, 96, View.Dpi) >= 640)
                    HOST_CHECK(!Empty(&Places.Keys[0]) && !Empty(&Places.Keys[PHONE_KEY_COUNT - 1]));
            }
            if (View.InCall && View.Calls && (View.Detail || Places.Wide))
            {
                const RECT *Left = View.Ringing ? &Places.Answer : &Places.Call;
                int Gap = MulDiv(8, View.Dpi, 96), Difference = (Places.End.right - Places.End.left) - (Left->right - Left->left);

                HOST_CHECK(!Empty(&Places.End) && !Empty(Left) && Empty(&Places.CallBar));
                HOST_CHECK(Empty(&Places.Answer) == !View.Ringing && Empty(&Places.Call) == View.Ringing && Empty(&Places.Mute) == View.Ringing);
                /* Next to each other, of the same size */
                HOST_CHECK(Places.End.top == Left->top && Places.End.bottom == Left->bottom);
                HOST_CHECK(Places.End.left - Left->right == Gap || Places.End.left - Left->right == Gap + 1);
                HOST_CHECK(Difference >= -1 && Difference <= 1);
                if (!View.Ringing)
                {
                    HOST_CHECK(Places.Mute.top == Left->top && Places.Mute.bottom == Left->bottom && Left->left - Places.Mute.right == Gap);
                    /* Room for the name */
                    HOST_CHECK(Places.Mute.right - Places.Mute.left >= MulDiv(80, View.Dpi, 96));
                }
                if (!Empty(&Places.Keys[0]))
                    HOST_CHECK(Places.Mute.right == Places.Keys[0].right && Left->left == Places.Keys[1].left && Places.End.left == Places.Keys[2].left);
            }
            else if (View.InCall)
                HOST_CHECK(!Empty(&Places.CallBar));
            /* The keys can be pressed while the other side hears them */
            if (View.InCall && View.Calls && (View.Detail || Places.Wide) && !(Flags & 32))
                HOST_CHECK(Empty(&Places.Keys[PHONE_KEY_COUNT - 1]) == !View.Tones && Empty(&Places.Tones) == !View.Tones);
        }
    }
    memset(&View, 0, sizeof(View));
    View.Dpi = 96;
    PhoneArrange(&View, &Places);
    HOST_CHECK(Empty(&Places.Tabs[0]));
    return HOST_CHECK_DONE();
}
