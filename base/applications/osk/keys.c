/*
 * PROJECT:     LiberNT On-Screen Keyboard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which keys there are, where they are and what they send
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <libernt/debug.h>
#include "keys.h"

#define LETTERS_WIDTH               46
#define SHIFT_WIDTH                 6

typedef struct _KEY_LIST
{
    POSK_KEY Keys;
    ULONG Count;
    USHORT Left;
    USHORT Row;
} KEY_LIST, *PKEY_LIST;

static const USHORT Modifiers[] =
{
    OSK_SCAN_SHIFT, OSK_SCAN_SHIFT_RIGHT, OSK_SCAN_CONTROL, OSK_SCAN_CONTROL_RIGHT,
    OSK_SCAN_ALT, OSK_SCAN_ALT_RIGHT, OSK_SCAN_WINDOWS, OSK_SCAN_WINDOWS_RIGHT
};
#define HELD_SHIFTS                 0x03
#define ALL_MODIFIERS               0xFF

static
POSK_KEY
AddKey(
    _Inout_ PKEY_LIST List,
    _In_ OSK_KIND Kind,
    _In_ USHORT Code,
    _In_ USHORT Width)
{
    POSK_KEY Key = &List->Keys[List->Count++];

    ASSERT(List->Count <= OSK_KEY_CAPACITY && Width);
    Key->Kind = Kind;
    Key->Code = Code;
    Key->Left = List->Left;
    Key->Width = Width;
    Key->Row = List->Row;
    Key->Rows = 1;
    List->Left += Width;
    return Key;
}

static
VOID
AddLetters(
    _Inout_ PKEY_LIST List,
    _In_ USHORT First,
    _In_ USHORT Last)
{
    for (; First <= Last; ++First)
        AddKey(List, OskKindLetter, First, OSK_COLUMN);
}

static
VOID
AddNames(
    _Inout_ PKEY_LIST List,
    _In_ USHORT Left,
    _In_reads_(Count) const USHORT *Codes,
    _In_ ULONG Count)
{
    ULONG Index;

    List->Left = Left;
    for (Index = 0; Index < Count; ++Index)
        AddKey(List, OskKindName, Codes[Index], OSK_COLUMN);
}

static
VOID
NextRow(
    _Inout_ PKEY_LIST List)
{
    ++List->Row;
    List->Left = 0;
}

/* The keyboard of a PC, with the number pad */
static
ULONG
BuildFull(
    _Inout_ PKEY_LIST List,
    _In_ ULONG Letters)
{
    static const USHORT Functions[][4] = { { 0x3B, 0x3C, 0x3D, 0x3E }, { 0x3F, 0x40, 0x41, 0x42 }, { 0x43, 0x44, 0x57, 0x58 } };
    static const USHORT System[] = { OSK_SCAN_PRINT, OSK_SCAN_SCROLL_LOCK, OSK_SCAN_PAUSE };
    static const USHORT Upper[] = { OSK_SCAN_INSERT, OSK_SCAN_HOME, OSK_SCAN_PAGE_UP };
    static const USHORT Lower[] = { OSK_SCAN_DELETE, OSK_SCAN_END, OSK_SCAN_PAGE_DOWN };
    static const USHORT Arrows[] = { OSK_SCAN_LEFT, OSK_SCAN_DOWN, OSK_SCAN_RIGHT };
    static const USHORT Pad[][4] = { { OSK_SCAN_NUM_LOCK, OSK_EXTENDED | 0x35, 0x37, 0x4A }, { 0x47, 0x48, 0x49, 0x4E }, { 0x4B, 0x4C, 0x4D },
                                     { 0x4F, 0x50, 0x51, OSK_EXTENDED | OSK_SCAN_ENTER } };
    static const USHORT Middle = 61, Right = 74;
    USHORT Up = OSK_SCAN_UP;
    ULONG Index;

    AddKey(List, OskKindName, OSK_SCAN_ESCAPE, OSK_COLUMN);
    for (Index = 0; Index < ARRAYSIZE(Functions); ++Index)
        AddNames(List, (USHORT)(6 + Index * 19), Functions[Index], ARRAYSIZE(Functions[Index]));
    AddNames(List, Middle, System, ARRAYSIZE(System));

    NextRow(List);
    AddKey(List, OskKindLetter, 0x29, OSK_COLUMN);
    AddLetters(List, 0x02, 0x0D);
    AddKey(List, OskKindName, OSK_SCAN_BACKSPACE, 8);
    AddNames(List, Middle, Upper, ARRAYSIZE(Upper));
    AddNames(List, Right, Pad[0], 4);

    NextRow(List);
    AddKey(List, OskKindName, OSK_SCAN_TAB, 6);
    AddLetters(List, 0x10, 0x1B);
    AddKey(List, OskKindLetter, 0x2B, 6);
    AddNames(List, Middle, Lower, ARRAYSIZE(Lower));
    AddNames(List, Right, Pad[1], 4);
    List->Keys[List->Count - 1].Rows = 2;

    NextRow(List);
    AddKey(List, OskKindName, OSK_SCAN_CAPS_LOCK, 7);
    AddLetters(List, 0x1E, 0x28);
    AddKey(List, OskKindName, OSK_SCAN_ENTER, 9);
    AddNames(List, Right, Pad[2], 3);

    NextRow(List);
    AddKey(List, OskKindName, OSK_SCAN_SHIFT, (Letters & OSK_LETTER_56) ? 5 : 9);
    if (Letters & OSK_LETTER_56)
        AddKey(List, OskKindLetter, 0x56, OSK_COLUMN);
    AddLetters(List, 0x2C, 0x35);
    AddKey(List, OskKindName, OSK_SCAN_SHIFT_RIGHT, 11);
    AddNames(List, Middle + OSK_COLUMN, &Up, 1);
    AddNames(List, Right, Pad[3], 4);
    List->Keys[List->Count - 1].Rows = 2;

    NextRow(List);
    AddKey(List, OskKindName, OSK_SCAN_CONTROL, 5);
    AddKey(List, OskKindName, OSK_SCAN_WINDOWS, 5);
    AddKey(List, OskKindName, OSK_SCAN_ALT, 5);
    AddKey(List, OskKindName, OSK_SCAN_SPACE, 25);
    AddKey(List, OskKindName, OSK_SCAN_ALT_RIGHT, 5);
    AddKey(List, OskKindName, OSK_SCAN_WINDOWS_RIGHT, 5);
    AddKey(List, OskKindName, OSK_SCAN_MENU, 5);
    AddKey(List, OskKindName, OSK_SCAN_CONTROL_RIGHT, 5);
    AddNames(List, Middle, Arrows, ARRAYSIZE(Arrows));
    List->Left = Right;
    AddKey(List, OskKindName, 0x52, 8);
    AddKey(List, OskKindName, 0x53, OSK_COLUMN);
    return Right + 4 * OSK_COLUMN;
}

/* Fewer and larger keys, for fingers and narrow screens */
static
ULONG
BuildLetters(
    _Inout_ PKEY_LIST List,
    _In_ ULONG Letters)
{
    USHORT First = 10 + !!(Letters & OSK_LETTER_1A) + !!(Letters & OSK_LETTER_1B);
    USHORT Second = 10 + !!(Letters & OSK_LETTER_27) + !!(Letters & OSK_LETTER_2B);
    USHORT Third = 10 + !!(Letters & OSK_LETTER_56);
    USHORT Width = max(max(First, Second), Third) * OSK_COLUMN + SHIFT_WIDTH, Rest;

    AddLetters(List, 0x10, 0x19);
    if (Letters & OSK_LETTER_1A)
        AddLetters(List, 0x1A, 0x1A);
    if (Letters & OSK_LETTER_1B)
        AddLetters(List, 0x1B, 0x1B);
    AddKey(List, OskKindName, OSK_SCAN_BACKSPACE, Width - List->Left);

    NextRow(List);
    AddLetters(List, 0x1E, 0x26);
    if (Letters & OSK_LETTER_27)
        AddLetters(List, 0x27, 0x27);
    AddLetters(List, 0x28, 0x28);
    if (Letters & OSK_LETTER_2B)
        AddLetters(List, 0x2B, 0x2B);
    AddKey(List, OskKindName, OSK_SCAN_ENTER, Width - List->Left);

    NextRow(List);
    Rest = Width - Third * OSK_COLUMN - SHIFT_WIDTH;
    AddKey(List, OskKindName, OSK_SCAN_SHIFT, Rest < OSK_COLUMN ? SHIFT_WIDTH + Rest : SHIFT_WIDTH);
    if (Letters & OSK_LETTER_56)
        AddLetters(List, 0x56, 0x56);
    AddLetters(List, 0x2C, 0x35);
    if (Rest >= OSK_COLUMN)
        AddKey(List, OskKindName, OSK_SCAN_SHIFT_RIGHT, Rest);

    NextRow(List);
    AddKey(List, OskKindPage, OskPageSymbols, SHIFT_WIDTH);
    AddKey(List, OskKindName, OSK_SCAN_CONTROL, OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_ALT, OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_SPACE, Width - List->Left - 2 * OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_LEFT, OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_RIGHT, OSK_COLUMN);
    return Width;
}

static
ULONG
BuildSymbols(
    _Inout_ PKEY_LIST List,
    _In_ BOOLEAN More)
{
    static const WCHAR Characters[2][3][11] =
    {
        { L"1234567890", L"!?@#$%&*()", L"-+=/:;\"',." },
        { L"[]{}<>^~`_", L"\\|\x20AC\x00A3\x00A5\x00A7\x00B0\x00A9\x00AB\x00BB", L"\x2013\x2014\x2026\x00BF\x00A1\x00D7\x00F7\x00B1\x00B5\x2022" }
    };
    ULONG Row, Index;

    for (Row = 0; Row < 3; ++Row)
    {
        if (Row == 2)
            AddKey(List, OskKindPage, More ? OskPageSymbols : OskPageMoreSymbols, SHIFT_WIDTH);
        for (Index = 0; Index < 10; ++Index)
            AddKey(List, OskKindText, Characters[More][Row][Index], OSK_COLUMN);
        if (Row < 2)
            AddKey(List, OskKindName, Row ? OSK_SCAN_ENTER : OSK_SCAN_BACKSPACE, SHIFT_WIDTH);
        NextRow(List);
    }
    AddKey(List, OskKindPage, OskPageLetters, SHIFT_WIDTH);
    AddKey(List, OskKindName, OSK_SCAN_ESCAPE, OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_TAB, OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_WINDOWS, OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_SPACE, 3 * OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_LEFT, OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_DOWN, OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_UP, OSK_COLUMN);
    AddKey(List, OskKindName, OSK_SCAN_RIGHT, OSK_COLUMN);
    return LETTERS_WIDTH;
}

ULONG
OskBuildKeys(
    _In_ OSK_PAGE Page,
    _In_ ULONG Letters,
    _Out_writes_to_(OSK_KEY_CAPACITY, return) POSK_KEY Keys,
    _Out_ PULONG Width,
    _Out_ PULONG Rows)
{
    KEY_LIST List = { Keys };

    if (Page == OskPageFull)
        *Width = BuildFull(&List, Letters);
    else if (Page == OskPageLetters)
        *Width = BuildLetters(&List, Letters);
    else
        *Width = BuildSymbols(&List, Page == OskPageMoreSymbols);
    *Rows = List.Row + 1;
    return List.Count;
}

VOID
OskPlaceKey(
    _In_ const OSK_KEY *Key,
    _In_ ULONG Width,
    _In_ ULONG Rows,
    _In_ const RECT *Area,
    _In_ int Gap,
    _Out_ PRECT Place)
{
    int Across = Area->right - Area->left, Down = Area->bottom - Area->top;

    ASSERT(Width && Rows);
    Place->left = Area->left + MulDiv(Key->Left, Across, Width) + Gap / 2;
    Place->right = Area->left + MulDiv(Key->Left + Key->Width, Across, Width) - (Gap - Gap / 2);
    Place->top = Area->top + MulDiv(Key->Row, Down, Rows) + Gap / 2;
    Place->bottom = Area->top + MulDiv(Key->Row + Key->Rows, Down, Rows) - (Gap - Gap / 2);
}

static
ULONG
HeldBit(
    _In_ const OSK_KEY *Key)
{
    ULONG Index;

    for (Index = 0; Key->Kind == OskKindName && Index < ARRAYSIZE(Modifiers); ++Index)
    {
        if (Modifiers[Index] == Key->Code)
            return 1u << Index;
    }
    return 0;
}

BOOLEAN
OskIsHeld(
    _In_ const OSK_STATE *State,
    _In_ const OSK_KEY *Key)
{
    return (State->Held & HeldBit(Key)) != 0;
}

BOOLEAN
OskCanRepeat(
    _In_ const OSK_KEY *Key)
{
    if (Key->Kind == OskKindPage || HeldBit(Key))
        return FALSE;
    return Key->Kind != OskKindName ||
           (Key->Code != OSK_SCAN_CAPS_LOCK && Key->Code != OSK_SCAN_NUM_LOCK && Key->Code != OSK_SCAN_SCROLL_LOCK);
}

static
ULONG
AddEvent(
    _Inout_updates_(OSK_EVENT_CAPACITY) POSK_EVENT Events,
    _In_ ULONG Count,
    _In_ USHORT Code,
    _In_ BOOLEAN Up)
{
    ASSERT(Count < OSK_EVENT_CAPACITY);
    Events[Count].Code = Code;
    Events[Count].Text = FALSE;
    Events[Count].Up = Up;
    return Count + 1;
}

static
ULONG
LetGo(
    _Inout_ POSK_STATE State,
    _In_ ULONG Which,
    _Inout_updates_(OSK_EVENT_CAPACITY) POSK_EVENT Events,
    _In_ ULONG Count)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(Modifiers); ++Index)
    {
        if (State->Held & Which & (1u << Index))
            Count = AddEvent(Events, Count, Modifiers[Index], TRUE);
    }
    State->Held &= ~Which;
    State->Used = FALSE;
    return Count;
}

static
ULONG
PressModifier(
    _Inout_ POSK_STATE State,
    _In_ OSK_PAGE Page,
    _In_ USHORT Code,
    _In_ ULONG Bit,
    _In_ BOOLEAN Caps,
    _In_ ULONG Time,
    _In_ ULONG DoubleTime,
    _Inout_updates_(OSK_EVENT_CAPACITY) POSK_EVENT Events)
{
    /* The page with the letters has no Caps Lock key: a second quick tap on Shift is one */
    BOOLEAN Lock = Page == OskPageLetters && (Bit & HELD_SHIFTS) && !(State->Held & ~HELD_SHIFTS);
    ULONG Count = 0;

    if (State->Held & Bit)
    {
        Lock = Lock && Time - State->ShiftTime <= DoubleTime;
        Count = LetGo(State, Bit, Events, Count);
    }
    else if (!Lock || !Caps)
    {
        State->Held |= Bit;
        State->Used = FALSE;
        State->ShiftTime = Time;
        return AddEvent(Events, Count, Code, FALSE);
    }
    if (Lock)
    {
        Count = AddEvent(Events, Count, OSK_SCAN_CAPS_LOCK, FALSE);
        Count = AddEvent(Events, Count, OSK_SCAN_CAPS_LOCK, TRUE);
    }
    return Count;
}

ULONG
OskPress(
    _Inout_ POSK_STATE State,
    _In_ OSK_PAGE Page,
    _In_ const OSK_KEY *Key,
    _In_ BOOLEAN Caps,
    _In_ ULONG Time,
    _In_ ULONG DoubleTime,
    _Out_writes_to_(OSK_EVENT_CAPACITY, return) POSK_EVENT Events)
{
    ULONG Bit = HeldBit(Key), Count = 0;

    if (Bit)
        return PressModifier(State, Page, Key->Code, Bit, Caps, Time, DoubleTime, Events);
    /* The characters of the other pages say what they are without Shift */
    if (Key->Kind == OskKindPage)
        return LetGo(State, HELD_SHIFTS, Events, Count);
    /* Two thumbs overlap: Shift was for the key before this one */
    if (State->Used)
        Count = LetGo(State, ALL_MODIFIERS, Events, Count);
    Count = AddEvent(Events, Count, Key->Code, FALSE);
    Events[Count - 1].Text = Key->Kind == OskKindText;
    State->Used = State->Held != 0;
    return Count;
}

ULONG
OskRelease(
    _Inout_ POSK_STATE State,
    _In_ const OSK_KEY *Key,
    _Out_writes_to_(OSK_EVENT_CAPACITY, return) POSK_EVENT Events)
{
    ULONG Count = 0;

    if (Key->Kind == OskKindPage || HeldBit(Key))
        return 0;
    if (Key->Kind != OskKindText)
        Count = AddEvent(Events, Count, Key->Code, TRUE);
    return State->Used ? LetGo(State, ALL_MODIFIERS, Events, Count) : Count;
}

ULONG
OskReleaseHeld(
    _Inout_ POSK_STATE State,
    _Out_writes_to_(OSK_EVENT_CAPACITY, return) POSK_EVENT Events)
{
    return LetGo(State, ALL_MODIFIERS, Events, 0);
}
