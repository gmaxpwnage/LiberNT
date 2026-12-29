/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The keys fill the keyboard without lying on each other, and nothing stays pressed
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <string.h>
#include <hostcheck.h>

static int Ratio(int Value, int Numerator, int Denominator)
{
    return (int)(((LONGLONG)Value * Numerator + Denominator / 2) / Denominator);
}

#define MulDiv Ratio
#include "base/applications/osk/keys.c"

static OSK_KEY Keys[OSK_KEY_CAPACITY];
static ULONG Count, Width, Rows;

static const OSK_KEY *Find(OSK_KIND Kind, USHORT Code)
{
    ULONG Index;

    for (Index = 0; Index < Count; ++Index)
    {
        if (Keys[Index].Kind == Kind && Keys[Index].Code == Code)
            return &Keys[Index];
    }
    return NULL;
}

static void CheckPage(OSK_PAGE Page, ULONG Letters)
{
    static const RECT Areas[] = { { 0, 0, 1080, 700 }, { 4, 36, 1096, 316 }, { 4, 36, 404, 256 }, { 10, 90, 2210, 640 } };
    ULONG First, Second, Area, Row, Sum;
    RECT One, Other;

    memset(Keys, 0, sizeof(Keys));
    Count = OskBuildKeys(Page, Letters, Keys, &Width, &Rows);
    HOST_CHECK(Count && Count <= OSK_KEY_CAPACITY);
    for (Area = 0; Area < ARRAYSIZE(Areas); ++Area)
    {
        for (First = 0; First < Count; ++First)
        {
            OskPlaceKey(&Keys[First], Width, Rows, &Areas[Area], 4, &One);
            HOST_CHECK(One.left >= Areas[Area].left && One.right <= Areas[Area].right && One.left < One.right);
            HOST_CHECK(One.top >= Areas[Area].top && One.bottom <= Areas[Area].bottom && One.top < One.bottom);
            for (Second = First + 1; Second < Count; ++Second)
            {
                OskPlaceKey(&Keys[Second], Width, Rows, &Areas[Area], 4, &Other);
                HOST_CHECK(One.right <= Other.left || Other.right <= One.left || One.bottom <= Other.top || Other.bottom <= One.top);
                HOST_CHECK(Keys[First].Kind != Keys[Second].Kind || Keys[First].Code != Keys[Second].Code);
            }
        }
    }
    /* The rows of the pages for fingers have no holes */
    for (Row = 0; Page != OskPageFull && Row < Rows; ++Row)
    {
        for (Sum = First = 0; First < Count; ++First)
            Sum += Keys[First].Row == Row ? Keys[First].Width : 0;
        HOST_CHECK(Sum == Width);
    }
    HOST_CHECK(Find(OskKindName, OSK_SCAN_ENTER) && Find(OskKindName, OSK_SCAN_BACKSPACE) && Find(OskKindName, OSK_SCAN_SPACE));
}

static void CheckPages(void)
{
    static const USHORT Extra[] = { 0x1A, 0x1B, 0x27, 0x2B, 0x56 };
    ULONG Letters, Index;
    USHORT Scan;

    for (Letters = 0; Letters < 32; ++Letters)
    {
        CheckPage(OskPageLetters, Letters);
        for (Index = 0; Index < ARRAYSIZE(Extra); ++Index)
            HOST_CHECK(!Find(OskKindLetter, Extra[Index]) == !(Letters & (1u << Index)));
        HOST_CHECK(Find(OskKindPage, OskPageSymbols) != NULL);
    }
    CheckPage(OskPageSymbols, 0);
    HOST_CHECK(Find(OskKindPage, OskPageLetters) && Find(OskKindPage, OskPageMoreSymbols));
    CheckPage(OskPageMoreSymbols, 0);
    HOST_CHECK(Find(OskKindPage, OskPageLetters) && Find(OskKindPage, OskPageSymbols));
    CheckPage(OskPageFull, 0);
    HOST_CHECK(!Find(OskKindLetter, 0x56));
    CheckPage(OskPageFull, OSK_LETTER_56);
    HOST_CHECK(Find(OskKindLetter, 0x56) != NULL);
    for (Scan = 0x02; Scan <= 0x0D; ++Scan)
        HOST_CHECK(Find(OskKindLetter, Scan) != NULL);
}

static BOOL Is(const OSK_EVENT *Event, USHORT Code, BOOLEAN Up)
{
    return !Event->Text && Event->Code == Code && Event->Up == Up;
}

static void CheckPresses(void)
{
    static const OSK_KEY Shift = { OskKindName, OSK_SCAN_SHIFT }, Control = { OskKindName, OSK_SCAN_CONTROL }, A = { OskKindLetter, 0x1E };
    static const OSK_KEY B = { OskKindLetter, 0x30 }, Page = { OskKindPage, OskPageSymbols }, Text = { OskKindText, L'(' };
    static const OSK_KEY Caps = { OskKindName, OSK_SCAN_CAPS_LOCK };
    OSK_EVENT Events[OSK_EVENT_CAPACITY];
    OSK_STATE State = { 0 };

    HOST_CHECK(OskPress(&State, OskPageFull, &A, FALSE, 0, 500, Events) == 1 && Is(&Events[0], 0x1E, FALSE));
    HOST_CHECK(OskRelease(&State, &A, Events) == 1 && Is(&Events[0], 0x1E, TRUE));

    /* Shift is for one key */
    HOST_CHECK(OskPress(&State, OskPageLetters, &Shift, FALSE, 1000, 500, Events) == 1 && Is(&Events[0], OSK_SCAN_SHIFT, FALSE));
    HOST_CHECK(OskRelease(&State, &Shift, Events) == 0 && OskIsHeld(&State, &Shift));
    HOST_CHECK(OskPress(&State, OskPageLetters, &A, FALSE, 1100, 500, Events) == 1 && OskIsHeld(&State, &Shift));
    HOST_CHECK(OskRelease(&State, &A, Events) == 2 && Is(&Events[0], 0x1E, TRUE) && Is(&Events[1], OSK_SCAN_SHIFT, TRUE));
    HOST_CHECK(!State.Held && !State.Used);

    /* Two thumbs: the second key is without Shift */
    OskPress(&State, OskPageLetters, &Shift, FALSE, 2000, 500, Events);
    OskPress(&State, OskPageLetters, &A, FALSE, 2100, 500, Events);
    HOST_CHECK(OskPress(&State, OskPageLetters, &B, FALSE, 2150, 500, Events) == 2);
    HOST_CHECK(Is(&Events[0], OSK_SCAN_SHIFT, TRUE) && Is(&Events[1], 0x30, FALSE));
    HOST_CHECK(OskRelease(&State, &A, Events) == 1 && OskRelease(&State, &B, Events) == 1 && !State.Held);

    /* Two quick taps on Shift are Caps Lock where it has no key, and one tap ends it */
    OskPress(&State, OskPageLetters, &Shift, FALSE, 3000, 500, Events);
    HOST_CHECK(OskPress(&State, OskPageLetters, &Shift, FALSE, 3200, 500, Events) == 3 && Is(&Events[0], OSK_SCAN_SHIFT, TRUE));
    HOST_CHECK(Is(&Events[1], OSK_SCAN_CAPS_LOCK, FALSE) && Is(&Events[2], OSK_SCAN_CAPS_LOCK, TRUE) && !State.Held);
    HOST_CHECK(OskPress(&State, OskPageLetters, &Shift, TRUE, 9000, 500, Events) == 2 && Is(&Events[0], OSK_SCAN_CAPS_LOCK, FALSE) && !State.Held);
    OskPress(&State, OskPageLetters, &Shift, FALSE, 10000, 500, Events);
    HOST_CHECK(OskPress(&State, OskPageLetters, &Shift, FALSE, 11000, 500, Events) == 1 && !State.Held);
    OskPress(&State, OskPageFull, &Shift, FALSE, 12000, 500, Events);
    HOST_CHECK(OskPress(&State, OskPageFull, &Shift, FALSE, 12100, 500, Events) == 1 && !State.Held);

    /* Ctrl stays for a character of another page, Shift does not */
    OskPress(&State, OskPageLetters, &Control, FALSE, 13000, 500, Events);
    OskPress(&State, OskPageLetters, &Shift, FALSE, 13100, 500, Events);
    HOST_CHECK(OskPress(&State, OskPageLetters, &Page, FALSE, 13200, 500, Events) == 1 && Is(&Events[0], OSK_SCAN_SHIFT, TRUE));
    HOST_CHECK(OskRelease(&State, &Page, Events) == 0 && OskIsHeld(&State, &Control));
    HOST_CHECK(OskPress(&State, OskPageSymbols, &Text, FALSE, 13300, 500, Events) == 1 && Events[0].Text && Events[0].Code == L'(');
    HOST_CHECK(OskRelease(&State, &Text, Events) == 1 && Is(&Events[0], OSK_SCAN_CONTROL, TRUE) && !State.Held);

    OskPress(&State, OskPageFull, &Control, FALSE, 14000, 500, Events);
    OskPress(&State, OskPageFull, &Shift, FALSE, 14100, 500, Events);
    HOST_CHECK(OskReleaseHeld(&State, Events) == 2 && !State.Held && OskReleaseHeld(&State, Events) == 0);

    HOST_CHECK(OskCanRepeat(&A) && OskCanRepeat(&Text));
    HOST_CHECK(!OskCanRepeat(&Shift) && !OskCanRepeat(&Control) && !OskCanRepeat(&Page) && !OskCanRepeat(&Caps));
}

int main(void)
{
    CheckPages();
    CheckPresses();
    return HOST_CHECK_DONE();
}
