/*
 * PROJECT:     LiberNT On-Screen Keyboard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Window with the keys
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <shellframe.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <uxtheme.h>
#include <wchar.h>
#include <libernt/debug.h>

extern "C"
{
#include "keys.h"
#include "settings.h"
}
#include "osk_res.h"

using namespace ShellFrame;

#define OSK_CLASS                   L"OSKMainWindow"
#define WM_SHOW_SETTINGS            WM_APP
#define TIMER_LOOK                  1
#define TIMER_REPEAT                2
#define LOOK_MILLISECONDS           100
#define CONTACT_COUNT               10
/* All of these are in 96ths of an inch */
#define STRIP_HEIGHT                36
#define STRIP_BUTTON                44
#define EDGE                        4
#define KEY_GAP                     4
#define RESIZE_BORDER               6
#define FULL_WIDTH                  1100
#define LETTERS_WIDTH               780
#define FULL_ROW                    46
#define LETTERS_ROW                 54
#define LEAST_COLUMN                26
#define LEAST_ROW                   28
#define NO_KEY                      (-1)
#define MOUSE_CONTACT               MAXDWORD

/* Parts of the strip above the keys, counted down from here */
enum
{
    PART_SETTINGS = -2,
    PART_MINIMIZE = -3,
    PART_CLOSE = -4
};

/* A finger or the mouse on a key */
struct CONTACT
{
    BOOL Used;
    UINT32 Id;
    int Key;
};

static HINSTANCE Instance;
static HWND Main;
static Theme Style;
static OSK_SETTINGS Settings;
static OSK_KEY Keys[OSK_KEY_CAPACITY];
static ULONG KeyCount, KeysWidth, KeysRows;
static OSK_PAGE Page;
static OSK_STATE State;
static CONTACT Contacts[CONTACT_COUNT];
static int RepeatKey = NO_KEY;
static int HotKey = NO_KEY;
static HFONT LetterFont, NameFont, HintFont;
static BOOL MenuShown;
/* On the desktop of the sign-in screen, where nobody has proved yet who they are */
static BOOL Secure;
/* Everything but the letters and the keys in use, which are the only parts that change while the user types */
static HBITMAP Resting;

/* What the labels were made for */
static HKL Layout;
static BYTE KeyState[256];
/* The dead key that waits for the next letter, or 0 */
static WCHAR DeadKey;

static
int
S(
    _In_ int Value)
{
    return Style.Scale(Value);
}

static
BOOL
IsDown(
    _In_ int Key)
{
    return (KeyState[Key] & 0x80) != 0;
}

static
BOOL
IsLocked(
    _In_ int Key)
{
    return (KeyState[Key] & 0x01) != 0;
}

/* Returns the number of characters. A dead key has one. */
static
int
Translate(
    _In_ USHORT Code,
    _In_ const BYTE *With,
    _Out_writes_z_(4) PWSTR Text)
{
    UINT Key = MapVirtualKeyExW(Code, MAPVK_VSC_TO_VK, Layout);
    int Length;

    Text[0] = UNICODE_NULL;
    Length = Key ? ToUnicodeEx(Key, Code, With, Text, 3, 1 << 2, Layout) : 0;
    if (abs(Length) > 1 && DeadKey && Text[0] == DeadKey)
    {
        Length = abs(Length) - 1;
        MoveMemory(Text, Text + 1, Length * sizeof(WCHAR));
    }
    if (Length < 0)
        Length = 1;
    Text[Length] = UNICODE_NULL;
    if (Length && (Text[0] < L' ' || Text[0] == 0x7F))
        Text[Length = 0] = UNICODE_NULL;
    return Length;
}

/* A space gives the waiting dead key itself */
static
WCHAR
WaitingDeadKey(VOID)
{
    static const BYTE Nothing[256] = { 0 };
    WCHAR Text[4] = { 0 };

    if (!ToUnicodeEx(VK_SPACE, OSK_SCAN_SPACE, Nothing, Text, 3, 1 << 2, Layout) || Text[0] == L' ')
        return 0;
    return Text[0];
}

static
BOOL
HasLetter(
    _In_ USHORT Code)
{
    static const BYTE Nothing[256] = { 0 };
    WCHAR Text[4];

    return Translate(Code, Nothing, Text) && IsCharAlphaW(Text[0]);
}

static
VOID
BuildKeys(VOID)
{
    static const BYTE Nothing[256] = { 0 };
    static const USHORT Codes[] = { 0x1A, 0x1B, 0x27, 0x2B };
    WCHAR Extra[4], Other[4];
    ULONG Letters = 0, Index;

    for (Index = 0; Index < ARRAYSIZE(Codes); ++Index)
    {
        if (HasLetter(Codes[Index]))
            Letters |= OSK_LETTER_1A << Index;
    }
    if (Page == OskPageFull ? (Translate(0x56, Nothing, Extra) && Translate(0x2B, Nothing, Other) && wcscmp(Extra, Other)) : HasLetter(0x56))
        Letters |= OSK_LETTER_56;
    KeyCount = OskBuildKeys(Page, Letters, Keys, &KeysWidth, &KeysRows);
    HotKey = NO_KEY;
}

static
VOID
KeysArea(
    _Out_ PRECT Area)
{
    GetClientRect(Main, Area);
    InflateRect(Area, -S(EDGE), 0);
    Area->top += S(STRIP_HEIGHT);
    Area->bottom -= S(EDGE);
}

static
RECT
PartRect(
    _In_ int Part)
{
    RECT Client, Place;

    if (Part >= 0)
    {
        KeysArea(&Client);
        OskPlaceKey(&Keys[Part], KeysWidth, KeysRows, &Client, S(KEY_GAP), &Place);
        return Place;
    }
    GetClientRect(Main, &Client);
    Place.top = S(EDGE);
    Place.bottom = S(STRIP_HEIGHT) - S(EDGE) / 2;
    Place.left = Part == PART_SETTINGS ? S(EDGE) : Client.right - S(EDGE) - S(STRIP_BUTTON) * (Part == PART_CLOSE ? 1 : 2);
    Place.right = Place.left + S(STRIP_BUTTON);
    return Place;
}

static
int
FirstStripPart(VOID)
{
    return Secure ? PART_CLOSE : PART_SETTINGS;
}

/* The gaps belong to the keys next to them, so that no tap is lost */
static
int
FindPart(
    _In_ POINT Point)
{
    int Index;
    RECT Place;

    for (Index = FirstStripPart(); Index >= PART_CLOSE; --Index)
    {
        Place = PartRect(Index);
        if (PtInRect(&Place, Point))
            return Index;
    }
    for (Index = 0; Index < (int)KeyCount; ++Index)
    {
        Place = PartRect(Index);
        InflateRect(&Place, S(KEY_GAP) - S(KEY_GAP) / 2, S(KEY_GAP) - S(KEY_GAP) / 2);
        if (PtInRect(&Place, Point))
            return Index;
    }
    return NO_KEY;
}

static
VOID
InvalidatePart(
    _In_ int Part)
{
    RECT Place;

    if (Part == NO_KEY || Part >= (int)KeyCount)
        return;
    Place = PartRect(Part);
    InvalidateRect(Main, &Place, FALSE);
}

static
VOID
AddInput(
    _Inout_ INPUT *Input,
    _In_ USHORT Code,
    _In_ DWORD Flags)
{
    ZeroMemory(Input, sizeof(*Input));
    Input->type = INPUT_KEYBOARD;
    Input->ki.dwFlags = Flags;
    if (Code == OSK_SCAN_PAUSE)
    {
        Input->ki.wVk = VK_PAUSE;
        return;
    }
    Input->ki.wScan = Code;
    if (Flags & KEYEVENTF_UNICODE)
        return;
    Input->ki.wScan &= 0xFF;
    Input->ki.dwFlags |= KEYEVENTF_SCANCODE | ((Code & OSK_EXTENDED) ? KEYEVENTF_EXTENDEDKEY : 0);
}

/* A character of the keyboard layout is typed with its key, so that shortcuts such as Ctrl and + work */
static
UINT
AddCharacter(
    _Out_writes_to_(4, return) INPUT *Input,
    _In_ WCHAR Character)
{
    SHORT Key = VkKeyScanExW(Character, Layout);
    USHORT Scan = Key == -1 ? 0 : (USHORT)MapVirtualKeyExW(LOBYTE(Key), MAPVK_VK_TO_VSC, Layout);
    WCHAR Text[4];
    BYTE With[256] = { 0 };
    UINT Count = 0;

    With[VK_SHIFT] = (HIBYTE(Key) & 1) ? 0x80 : 0;
    /* Not one behind AltGr, changed by Caps Lock, or that waits for another character */
    if (!Scan || (HIBYTE(Key) & ~1) || IsLocked(VK_CAPITAL) || ToUnicodeEx(LOBYTE(Key), Scan, With, Text, ARRAYSIZE(Text), 1 << 2, Layout) != 1)
    {
        AddInput(&Input[Count++], Character, KEYEVENTF_UNICODE);
        AddInput(&Input[Count++], Character, KEYEVENTF_UNICODE | KEYEVENTF_KEYUP);
        return Count;
    }
    if (With[VK_SHIFT])
        AddInput(&Input[Count++], OSK_SCAN_SHIFT, 0);
    AddInput(&Input[Count++], Scan, 0);
    AddInput(&Input[Count++], Scan, KEYEVENTF_KEYUP);
    if (With[VK_SHIFT])
        AddInput(&Input[Count++], OSK_SCAN_SHIFT, KEYEVENTF_KEYUP);
    return Count;
}

static
VOID
Send(
    _In_reads_(Count) const OSK_EVENT *Events,
    _In_ ULONG Count)
{
    INPUT Inputs[OSK_EVENT_CAPACITY * 4];
    UINT Length = 0;
    ULONG Index;

    for (Index = 0; Index < Count; ++Index)
    {
        if (Events[Index].Text)
            Length += AddCharacter(&Inputs[Length], Events[Index].Code);
        else
            AddInput(&Inputs[Length++], Events[Index].Code, Events[Index].Up ? KEYEVENTF_KEYUP : 0);
    }
    ASSERT(Length <= ARRAYSIZE(Inputs));
    if (Length && SendInput(Length, Inputs, sizeof(Inputs[0])) != Length)
        DPRINT1("osk: the keys were not taken: %lu\n", GetLastError());
}

static
VOID
ReleaseHeld(VOID)
{
    OSK_EVENT Events[OSK_EVENT_CAPACITY];

    Send(Events, OskReleaseHeld(&State, Events));
}

static VOID EndContacts(VOID);

static
VOID
SetFonts(VOID)
{
    RECT Area;
    LOGFONTW Font = { 0 };
    int Row, Column;

    DeleteObject(Resting);
    Resting = NULL;
    KeysArea(&Area);
    Row = (Area.bottom - Area.top) / (int)max(KeysRows, 1u);
    Column = MulDiv(Area.right - Area.left, OSK_COLUMN, max(KeysWidth, 1u));
    DeleteObject(LetterFont);
    DeleteObject(NameFont);
    DeleteObject(HintFont);
    GetObjectW(Style.Font(TextStyle::Body), sizeof(Font), &Font);
    Font.lfQuality = ANTIALIASED_QUALITY;
    Font.lfHeight = -max(min(min(Row * 2 / 5, Column / 2), S(26)), S(11));
    LetterFont = CreateFontIndirectW(&Font);
    Font.lfHeight = -max(min(min(Row * 3 / 10, Column / 3), S(15)), S(9));
    NameFont = CreateFontIndirectW(&Font);
    Font.lfHeight = -max(min(min(Row / 4, Column / 4), S(12)), S(8));
    HintFont = CreateFontIndirectW(&Font);
}

static
VOID
ShowPage(
    _In_ OSK_PAGE New)
{
    /* Another page has other keys, so what is pressed has to end before */
    EndContacts();
    Page = New;
    BuildKeys();
    SetFonts();
    InvalidateRect(Main, NULL, FALSE);
}

/* The labels follow the program in use, whose keyboard layout can be another one */
static
VOID
Look(VOID)
{
    static const int Followed[] = { VK_SHIFT, VK_CONTROL, VK_MENU, VK_LSHIFT, VK_RSHIFT, VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU };
    static const int Locks[] = { VK_CAPITAL, VK_NUMLOCK, VK_SCROLL };
    HWND Foreground = GetForegroundWindow();
    HKL NewLayout = GetKeyboardLayout(Foreground ? GetWindowThreadProcessId(Foreground, NULL) : 0);
    BYTE Now[256] = { 0 };
    WCHAR Dead = WaitingDeadKey();
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(Followed); ++Index)
        Now[Followed[Index]] = (GetAsyncKeyState(Followed[Index]) & 0x8000) ? 0x80 : 0;
    for (Index = 0; Index < ARRAYSIZE(Locks); ++Index)
        Now[Locks[Index]] = GetKeyState(Locks[Index]) & 1;
    if (NewLayout && NewLayout != Layout)
    {
        Layout = NewLayout;
        ShowPage(Page);
    }
    else if (Dead == DeadKey && !memcmp(Now, KeyState, sizeof(Now)))
    {
        return;
    }
    memcpy(KeyState, Now, sizeof(Now));
    DeadKey = Dead;
    InvalidateRect(Main, NULL, FALSE);
}

static
UINT
Dpi(VOID)
{
    return Style.Dpi();
}

static
int
LeastWidth(
    _In_ OSK_PAGE Of,
    _In_ UINT At)
{
    OSK_KEY Unused[OSK_KEY_CAPACITY];
    ULONG Width, Rows;

    OskBuildKeys(Of, 0, Unused, &Width, &Rows);
    return MulDiv(Width * LEAST_COLUMN / OSK_COLUMN + 2 * EDGE, At, 96);
}

static
VOID
WorkArea(
    _Out_ PRECT Area)
{
    MONITORINFO Monitor = { sizeof(Monitor) };

    GetMonitorInfoW(MonitorFromWindow(Main, MONITOR_DEFAULTTOPRIMARY), &Monitor);
    /* The sign-in screen has no taskbar */
    *Area = Secure ? Monitor.rcMonitor : Monitor.rcWork;
}

static
BOOL
FitsFull(VOID)
{
    RECT Work;

    WorkArea(&Work);
    return Work.right - Work.left >= LeastWidth(OskPageFull, Dpi());
}

/* At the lower edge of the screen, as wide as a narrow screen */
static
VOID
PlaceWindow(
    _In_ BOOL Saved)
{
    RECT Work, Shared, Wanted = Settings.Place;
    int Width, Height;

    WorkArea(&Work);
    if (!Saved || !Settings.HasPlace || !IntersectRect(&Shared, &Wanted, &Work) || !EqualRect(&Shared, &Wanted))
    {
        Width = min(S(Page == OskPageFull ? FULL_WIDTH : LETTERS_WIDTH), Work.right - Work.left);
        Height = min(S(STRIP_HEIGHT + EDGE) + (int)KeysRows * S(Page == OskPageFull ? FULL_ROW : LETTERS_ROW), (Work.bottom - Work.top) * 3 / 5);
        Wanted.left = Work.left + (Work.right - Work.left - Width) / 2;
        Wanted.right = Wanted.left + Width;
        Wanted.bottom = Work.bottom;
        Wanted.top = Wanted.bottom - Height;
    }
    SetWindowPos(Main, Settings.OnTop ? HWND_TOPMOST : HWND_NOTOPMOST, Wanted.left, Wanted.top, Wanted.right - Wanted.left,
                 Wanted.bottom - Wanted.top, SWP_NOACTIVATE);
}

static
VOID
ChoosePage(
    _In_ BOOL Saved)
{
    ShowPage(Settings.Full && FitsFull() ? OskPageFull : OskPageLetters);
    PlaceWindow(Saved);
}

static
VOID
KeepSettings(VOID)
{
    WINDOWPLACEMENT Placement = { sizeof(Placement) };
    MONITORINFO Monitor = { sizeof(Monitor) };

    if (Secure)
        return;
    if (GetWindowPlacement(Main, &Placement) && GetMonitorInfoW(MonitorFromWindow(Main, MONITOR_DEFAULTTOPRIMARY), &Monitor))
    {
        /* The placement counts from the work area */
        Settings.Place = Placement.rcNormalPosition;
        OffsetRect(&Settings.Place, Monitor.rcWork.left - Monitor.rcMonitor.left, Monitor.rcWork.top - Monitor.rcMonitor.top);
        Settings.HasPlace = TRUE;
    }
    SaveSettings(&Settings);
}

static
VOID
Click(VOID)
{
    if (Settings.Sound)
        PlaySoundW(MAKEINTRESOURCEW(IDI_SOUNDCLICK), Instance, SND_RESOURCE | SND_ASYNC);
}

static
VOID
ShowSettings(VOID)
{
    HMENU Bar = LoadMenuW(Instance, MAKEINTRESOURCEW(IDR_OSK_MENU)), Menu = GetSubMenu(Bar, 0);
    RECT Button = PartRect(PART_SETTINGS);
    WCHAR Title[64], Authors[128];
    UINT Command;

    CheckMenuRadioItem(Menu, IDM_STANDARD_KB, IDM_ENHANCED_KB, Page == OskPageFull ? IDM_ENHANCED_KB : IDM_STANDARD_KB, MF_BYCOMMAND);
    if (!FitsFull())
        EnableMenuItem(Menu, IDM_ENHANCED_KB, MF_BYCOMMAND | MF_GRAYED);
    CheckMenuItem(Menu, IDM_ON_TOP, MF_BYCOMMAND | (Settings.OnTop ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(Menu, IDM_CLICK_SOUND, MF_BYCOMMAND | (Settings.Sound ? MF_CHECKED : MF_UNCHECKED));
    MapWindowPoints(Main, NULL, (POINT *)&Button, 2);
    MenuShown = TRUE;
    Command = TrackPopupMenuEx(Menu, TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_RETURNCMD | TPM_NONOTIFY, Button.left, Button.top, Main, NULL);
    MenuShown = FALSE;
    DestroyMenu(Bar);
    switch (Command)
    {
        case IDM_ENHANCED_KB:
        case IDM_STANDARD_KB:
            Settings.Full = Command == IDM_ENHANCED_KB;
            ReleaseHeld();
            ChoosePage(FALSE);
            break;

        case IDM_ON_TOP:
            Settings.OnTop = !Settings.OnTop;
            SetWindowPos(Main, Settings.OnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
            break;

        case IDM_CLICK_SOUND:
            Settings.Sound = !Settings.Sound;
            break;

        case IDM_ABOUT:
            LoadStringW(Instance, IDS_OSK, Title, ARRAYSIZE(Title));
            LoadStringW(Instance, IDS_AUTHORS, Authors, ARRAYSIZE(Authors));
            ShellAboutW(Main, Title, Authors, LoadIconW(Instance, MAKEINTRESOURCEW(IDI_OSK)));
            break;

        case IDM_EXIT:
            PostMessageW(Main, WM_CLOSE, 0, 0);
            break;
    }
}

/* This window is never in the foreground, so a menu does not hear of a press somewhere else */
static
VOID
CloseLostMenu(VOID)
{
    WCHAR Class[16];
    POINT Point;
    HWND Under;

    if (!MenuShown || !(GetAsyncKeyState(VK_LBUTTON) & 0x8000) || !GetCursorPos(&Point))
        return;
    Under = WindowFromPoint(Point);
    if (Under && Under != Main && (!GetClassNameW(Under, Class, ARRAYSIZE(Class)) || wcscmp(Class, L"#32768")))
        EndMenu();
}

static
VOID
PressKey(
    _In_ int Key)
{
    OSK_EVENT Events[OSK_EVENT_CAPACITY];

    Send(Events, OskPress(&State, Page, &Keys[Key], IsLocked(VK_CAPITAL) != FALSE, GetTickCount(), GetDoubleClickTime(), Events));
}

static
CONTACT *
FindContact(
    _In_ UINT32 Id)
{
    ULONG Index;

    for (Index = 0; Index < CONTACT_COUNT; ++Index)
    {
        if (Contacts[Index].Used && Contacts[Index].Id == Id)
            return &Contacts[Index];
    }
    return NULL;
}

static
VOID
Down(
    _In_ UINT32 Id,
    _In_ int Key)
{
    int Delay = 1;
    ULONG Index;

    for (Index = 0; Index < CONTACT_COUNT && Contacts[Index].Used; ++Index) ;
    if (Index == CONTACT_COUNT)
        return;
    Contacts[Index].Used = TRUE;
    Contacts[Index].Id = Id;
    Contacts[Index].Key = Key;
    InvalidatePart(Key);
    if (Key < 0)
        return;
    PressKey(Key);
    Click();
    RepeatKey = OskCanRepeat(&Keys[Key]) ? Key : NO_KEY;
    SystemParametersInfoW(SPI_GETKEYBOARDDELAY, 0, &Delay, 0);
    if (RepeatKey != NO_KEY)
        SetTimer(Main, TIMER_REPEAT, (Delay + 1) * 250, NULL);
    Look();
}

static
VOID
Up(
    _In_ UINT32 Id,
    _In_opt_ const POINT *Point)
{
    OSK_EVENT Events[OSK_EVENT_CAPACITY];
    CONTACT *Contact = FindContact(Id);
    int Key;

    if (!Contact)
        return;
    Contact->Used = FALSE;
    Key = Contact->Key;
    InvalidatePart(Key);
    if (Key >= 0)
    {
        if (RepeatKey == Key)
        {
            KillTimer(Main, TIMER_REPEAT);
            RepeatKey = NO_KEY;
        }
        Send(Events, OskRelease(&State, &Keys[Key], Events));
        if (Keys[Key].Kind == OskKindPage)
            ShowPage((OSK_PAGE)Keys[Key].Code);
        Look();
        return;
    }
    if (!Point || FindPart(*Point) != Key)
        return;
    if (Key == PART_SETTINGS)
        PostMessageW(Main, WM_SHOW_SETTINGS, 0, 0);
    else
        PostMessageW(Main, Key == PART_CLOSE ? WM_CLOSE : WM_SYSCOMMAND, Key == PART_CLOSE ? 0 : SC_MINIMIZE, 0);
}

static
VOID
EndContacts(VOID)
{
    ULONG Index;

    for (Index = 0; Index < CONTACT_COUNT; ++Index)
    {
        if (Contacts[Index].Used)
            Up(Contacts[Index].Id, NULL);
    }
}

static
VOID
Repeat(VOID)
{
    DWORD Speed = 31;

    if (RepeatKey == NO_KEY)
    {
        KillTimer(Main, TIMER_REPEAT);
        return;
    }
    if (Keys[RepeatKey].Kind == OskKindText || !State.Used)
    {
        PressKey(RepeatKey);
    }
    else
    {
        /* Pressing it anew would let go of Shift */
        OSK_EVENT Again = { Keys[RepeatKey].Code, FALSE, FALSE };

        Send(&Again, 1);
    }
    SystemParametersInfoW(SPI_GETKEYBOARDSPEED, 0, &Speed, 0);
    /* From 2.5 to 30 times a second */
    SetTimer(Main, TIMER_REPEAT, 1000 * 10 / (25 + min(Speed, 31u) * 275 / 31), NULL);
}

static
PCWSTR
KeyIcon(
    _In_ USHORT Code)
{
    static const struct
    {
        USHORT Code;
        PCWSTR Icon;
    } Icons[] =
    {
        { OSK_SCAN_BACKSPACE, L"backspace_20_regular" },
        { OSK_SCAN_TAB, L"keyboard_tab_20_regular" },
        { OSK_SCAN_ENTER, L"arrow_enter_left_20_regular" },
        { OSK_EXTENDED | OSK_SCAN_ENTER, L"arrow_enter_left_20_regular" },
        { OSK_SCAN_SHIFT, L"keyboard_shift_20_regular" },
        { OSK_SCAN_SHIFT_RIGHT, L"keyboard_shift_20_regular" },
        { OSK_SCAN_LEFT, L"arrow_left_16_regular" },
        { OSK_SCAN_RIGHT, L"arrow_right_16_regular" },
        { OSK_SCAN_UP, L"arrow_up_16_regular" },
        { OSK_SCAN_DOWN, L"arrow_down_16_regular" },
        { OSK_SCAN_MENU, L"navigation_20_regular" },
        { OSK_SCAN_WINDOWS, L"grid_20_regular" },
        { OSK_SCAN_WINDOWS_RIGHT, L"grid_20_regular" },
    };
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(Icons); ++Index)
    {
        if (Icons[Index].Code == Code)
            return Icons[Index].Icon;
    }
    return NULL;
}

static
VOID
KeyName(
    _In_ USHORT Code,
    _Out_writes_z_(Capacity) PWSTR Name,
    _In_ int Capacity)
{
    static const struct
    {
        USHORT Code;
        UINT Id;
    } Names[] =
    {
        { OSK_SCAN_ESCAPE, IDS_ESCAPE }, { OSK_SCAN_PRINT, IDS_PRN }, { OSK_SCAN_SCROLL_LOCK, IDS_STOP }, { OSK_SCAN_PAUSE, IDS_ATTN },
        { OSK_SCAN_INSERT, IDS_INSERT }, { OSK_SCAN_NUM_LOCK, IDS_NUMLOCK }, { OSK_SCAN_DELETE, IDS_DELETE }, { OSK_SCAN_END, IDS_END },
        { OSK_SCAN_CONTROL, IDS_CTRL }, { OSK_SCAN_CONTROL_RIGHT, IDS_CTRL }, { OSK_SCAN_ALT, IDS_LEFTALT }, { OSK_SCAN_ALT_RIGHT, IDS_RIGHTALT },
        { OSK_SCAN_CAPS_LOCK, IDS_CAPSLOCK }, { OSK_SCAN_HOME, IDS_HOME }, { OSK_SCAN_PAGE_UP, IDS_PAGE_UP }, { OSK_SCAN_PAGE_DOWN, IDS_PAGE_DOWN },
    };
    static const WCHAR Pad[] = L"789-456+1230.";
    ULONG Index;

    Name[0] = UNICODE_NULL;
    if ((Code >= 0x3B && Code <= 0x44) || Code == 0x57 || Code == 0x58)
    {
        wsprintfW(Name, L"F%u", Code <= 0x44 ? Code - 0x3A : Code - 0x4C);
        return;
    }
    if ((Code >= 0x47 && Code <= 0x53) || Code == 0x37 || Code == (OSK_EXTENDED | 0x35))
    {
        Name[0] = Code == 0x37 ? L'*' : Code > OSK_EXTENDED ? L'/' : Pad[Code - 0x47];
        Name[1] = UNICODE_NULL;
        return;
    }
    for (Index = 0; Index < ARRAYSIZE(Names); ++Index)
    {
        if (Names[Index].Code == Code)
            LoadStringW(Instance, Names[Index].Id, Name, Capacity);
    }
    /* Some languages have these in small letters */
    CharUpperBuffW(Name, 1);
}

static
BOOL
IsLit(
    _In_ const OSK_KEY *Key)
{
    if (Key->Kind != OskKindName)
        return FALSE;
    switch (Key->Code)
    {
        case OSK_SCAN_CAPS_LOCK:
            return IsLocked(VK_CAPITAL);

        case OSK_SCAN_NUM_LOCK:
            return IsLocked(VK_NUMLOCK);

        case OSK_SCAN_SCROLL_LOCK:
            return IsLocked(VK_SCROLL);

        case OSK_SCAN_SHIFT:
        case OSK_SCAN_SHIFT_RIGHT:
            if (Page == OskPageLetters && IsLocked(VK_CAPITAL))
                return TRUE;
            break;
    }
    return OskIsHeld(&State, Key);
}

static
VOID
CenterIcon(
    _Inout_ Canvas &Surface,
    _In_ PCWSTR Icon,
    _In_ const RECT &Place,
    _In_ int Size,
    _In_ COLORREF Color)
{
    RECT Box;

    Box.left = (Place.left + Place.right - Size) / 2;
    Box.top = (Place.top + Place.bottom - Size) / 2;
    Box.right = Box.left + Size;
    Box.bottom = Box.top + Size;
    Surface.Icon(Icon, Box, Color);
}

/* There is nothing to see through the keys, so plain text does, which is much faster than that of the canvas */
static
VOID
DrawLetter(
    _In_ HDC Context,
    _In_z_ PCWSTR Text,
    _In_ RECT Place,
    _In_ HFONT Font,
    _In_ COLORREF Ink,
    _In_ UINT Format)
{
    SelectObject(Context, Font);
    SetTextColor(Context, Ink);
    DrawTextW(Context, Text, -1, &Place, Format | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
}

static
VOID
PaintLetter(
    _In_ HDC Context,
    _In_ const OSK_KEY *Key,
    _In_ const RECT &Place,
    _In_ COLORREF Ink)
{
    static const BYTE Nothing[256] = { 0 };
    WCHAR Text[4], Plain[4], Shifted[4];
    BYTE Shift[256] = { 0 };
    RECT Corner = Place, Middle = Place;

    /* Ctrl or Alt alone would leave the keys empty */
    if (!Translate(Key->Code, KeyState, Text))
        Translate(Key->Code, Nothing, Text);
    if (Page == OskPageFull && !IsDown(VK_SHIFT) && !IsDown(VK_MENU))
    {
        Shift[VK_SHIFT] = 0x80;
        Translate(Key->Code, Nothing, Plain);
        Translate(Key->Code, Shift, Shifted);
        if (Shifted[0] && !IsCharAlphaW(Shifted[0]) && wcscmp(Plain, Shifted))
        {
            InflateRect(&Corner, -S(5), -S(2));
            DrawLetter(Context, Shifted, Corner, HintFont, Style.Colors().TextSecondary, DT_TOP | DT_LEFT);
            Middle.top += (Place.bottom - Place.top) / 5;
        }
    }
    DrawLetter(Context, Text, Middle, LetterFont, Ink, DT_VCENTER | DT_CENTER);
}

static
BOOL
IsPressed(
    _In_ int Part)
{
    ULONG Index;

    for (Index = 0; Index < CONTACT_COUNT; ++Index)
    {
        if (Contacts[Index].Used && Contacts[Index].Key == Part)
            return TRUE;
    }
    return FALSE;
}

/* AtRest: neither pressed nor lit, and without a letter */
static
VOID
PaintPart(
    _Inout_ Canvas &Surface,
    _In_ int Part,
    _In_ BOOL AtRest)
{
    const Palette &c = Style.Colors();
    const OSK_KEY *Key = Part >= 0 ? &Keys[Part] : NULL;
    RECT Place = PartRect(Part);
    BOOL Pressed = !AtRest && IsPressed(Part), Hot = !AtRest && Part == HotKey, Lit = !AtRest && Key && IsLit(Key), Letter = Key && (Key->Kind == OskKindLetter || Key->Kind == OskKindText);
    COLORREF Fill, Ink = Lit ? c.AccentText : c.Text;
    int Size = min(min(Place.bottom - Place.top, Place.right - Place.left) * 3 / 5, S(22));
    WCHAR Name[32];
    PCWSTR Icon;

    if (!Key)
    {
        if (Pressed || Hot)
        {
            Fill = Part == PART_CLOSE ? c.CloseHover : Pressed ? c.SubtlePressed : c.SubtleHover;
            Ink = Part == PART_CLOSE ? c.CloseText : Ink;
            Surface.FillRound(Place, (float)S(4), Fill);
        }
        CenterIcon(Surface, Part == PART_CLOSE ? L"dismiss_16_regular" : Part == PART_MINIMIZE ? L"subtract_16_regular" : L"settings_16_regular",
                   Place, S(16), Ink);
        return;
    }
    if (Lit)
        Fill = c.Accent;
    else if (Letter || Key->Code == OSK_SCAN_SPACE)
        Fill = Style.IsDark() ? c.CardHover : c.Card;
    else
        Fill = Style.IsDark() ? c.Card : c.SubtleHover;
    Surface.FillRound(Place, (float)S(5), Fill);
    if (Pressed || Hot)
        Surface.GlassFill(Place, (float)S(5), Ink, Pressed ? 0x30 : 0x10);
    if (!Lit)
        Surface.FrameRound(Place, (float)S(5), c.ControlStroke, (float)max(S(1), 1));

    if (Key->Kind == OskKindLetter)
    {
        if (AtRest)
            return;
        Surface.Graphics().Flush(Gdiplus::FlushIntentionSync);
        PaintLetter(Surface.Dc(), Key, Place, Ink);
    }
    else if (Key->Kind == OskKindText)
    {
        Name[0] = Key->Code;
        Name[1] = UNICODE_NULL;
        Surface.Text(Name, Place, LetterFont, Ink, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_NOCLIP);
    }
    else if (Key->Kind == OskKindPage)
    {
        Surface.Text(Key->Code == OskPageLetters ? L"abc" : Key->Code == OskPageMoreSymbols ? L"1/2" : Page == OskPageLetters ? L"&123" : L"2/2",
                     Place, NameFont, Ink, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_NOCLIP);
    }
    else if ((Icon = KeyIcon(Key->Code)) != NULL)
    {
        if (Page == OskPageLetters && Icon == KeyIcon(OSK_SCAN_SHIFT) && IsLocked(VK_CAPITAL))
            Icon = L"keyboard_shift_uppercase_20_regular";
        CenterIcon(Surface, Icon, Place, Size, Ink);
    }
    else
    {
        KeyName(Key->Code, Name, ARRAYSIZE(Name));
        Surface.Text(Name, Place, Name[1] ? NameFont : LetterFont, Ink, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_NOCLIP);
    }
}

static
VOID
PaintResting(
    _In_ HDC Memory,
    _In_ const RECT &Client)
{
    Canvas Surface(Memory, Client);
    RECT Grip;
    int Index;

    Surface.Fill(Client, Style.Colors().Window);
    SetRect(&Grip, Client.right / 2 - S(20), S(STRIP_HEIGHT) / 2 - S(2), Client.right / 2 + S(20), S(STRIP_HEIGHT) / 2 + S(2));
    Surface.FillRound(Grip, (float)S(2), Style.Colors().TextDisabled);
    for (Index = FirstStripPart(); Index >= PART_CLOSE; --Index)
        PaintPart(Surface, Index, TRUE);
    for (Index = 0; Index < (int)KeyCount; ++Index)
        PaintPart(Surface, Index, TRUE);
    if (Style.IsHighContrast())
        Surface.FrameRound(Client, 0, Style.Colors().Text, (float)max(S(1), 1));
}

static
VOID
PaintChanging(
    _In_ HDC Context,
    _In_ HDC Memory,
    _In_ const RECT &Client,
    _In_ const RECT &Changed)
{
    Canvas Surface(Context, Client);
    RECT Place, Shared;
    HGDIOBJ Font = GetCurrentObject(Surface.Dc(), OBJ_FONT);
    int Index;

    BitBlt(Surface.Dc(), Changed.left, Changed.top, Changed.right - Changed.left, Changed.bottom - Changed.top, Memory, Changed.left, Changed.top, SRCCOPY);
    for (Index = PART_CLOSE; Index < (int)KeyCount; ++Index)
    {
        if (Index == NO_KEY)
            continue;
        Place = PartRect(Index);
        if (!IntersectRect(&Shared, &Place, &Changed))
            continue;
        if (Index == HotKey || IsPressed(Index) || (Index >= 0 && IsLit(&Keys[Index])))
        {
            Surface.Fill(Place, Style.Colors().Window);
            PaintPart(Surface, Index, FALSE);
        }
        else if (Index >= 0 && Keys[Index].Kind == OskKindLetter)
        {
            PaintLetter(Surface.Dc(), &Keys[Index], Place, Style.Colors().Text);
        }
    }
    SelectObject(Surface.Dc(), Font);
}

static
VOID
Paint(VOID)
{
    PAINTSTRUCT Info;
    RECT Client;
    HDC Context = BeginPaint(Main, &Info), Memory = CreateCompatibleDC(Context);
    BOOL Missing = !Resting;
    HGDIOBJ Old;

    GetClientRect(Main, &Client);
    if (Missing)
        Resting = CreateCompatibleBitmap(Context, Client.right, Client.bottom);
    Old = SelectObject(Memory, Resting);
    if (Missing)
        PaintResting(Memory, Client);
    PaintChanging(Context, Memory, Client, Info.rcPaint);
    SelectObject(Memory, Old);
    DeleteDC(Memory);
    EndPaint(Main, &Info);
}

static
LRESULT
HitTest(
    _In_ LPARAM Position)
{
    POINT Point = { GET_X_LPARAM(Position), GET_Y_LPARAM(Position) };
    int Border = S(RESIZE_BORDER), Part;
    BOOL Top, Bottom;
    RECT Client;

    ScreenToClient(Main, &Point);
    GetClientRect(Main, &Client);
    Part = FindPart(Point);
    Top = Point.y < Border;
    Bottom = Point.y >= Client.bottom - S(EDGE);
    if (Point.x < S(EDGE))
        return Top ? HTTOPLEFT : Bottom ? HTBOTTOMLEFT : HTLEFT;
    if (Point.x >= Client.right - S(EDGE))
        return Top ? HTTOPRIGHT : Bottom ? HTBOTTOMRIGHT : HTRIGHT;
    if (Part != NO_KEY)
        return HTCLIENT;
    if (Top || Bottom)
        return Top ? HTTOP : HTBOTTOM;
    return Point.y < S(STRIP_HEIGHT) ? HTCAPTION : HTCLIENT;
}

static
VOID
SetHot(
    _In_ int Part)
{
    TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, Main, 0 };

    if (Part == HotKey)
        return;
    InvalidatePart(HotKey);
    HotKey = Part;
    InvalidatePart(HotKey);
    if (Part != NO_KEY)
        TrackMouseEvent(&Track);
}

static
VOID
UpdateStyle(VOID)
{
    DWORD Corner;
    BOOL Dark;

    Style.Update(Main);
    Corner = !Style.IsHighContrast() && IsAppThemed() ? DWMWCP_ROUND : DWMWCP_DONOTROUND;
    Dark = Style.IsDark();
    DwmSetWindowAttribute(Main, DWMWA_WINDOW_CORNER_PREFERENCE, &Corner, sizeof(Corner));
    DwmSetWindowAttribute(Main, DWMWA_USE_IMMERSIVE_DARK_MODE, &Dark, sizeof(Dark));
    SetFonts();
    InvalidateRect(Main, NULL, FALSE);
}

static
LRESULT
CALLBACK
WindowProcedure(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    POINT Point = { GET_X_LPARAM(LParam), GET_Y_LPARAM(LParam) };
    int Part;

    switch (Message)
    {
        case WM_CREATE:
            Main = Window;
            Style.SetDpi(GetDpiForWindow(Window));
            Style.Update(Window);
            Look();
            ChoosePage(TRUE);
            UpdateStyle();
            SetTimer(Window, TIMER_LOOK, LOOK_MILLISECONDS, NULL);
            return 0;

        case WM_NCCALCSIZE:
            return 0;

        case WM_NCACTIVATE:
            return TRUE;

        case WM_NCPAINT:
            return 0;

        case WM_NCHITTEST:
            return HitTest(LParam);

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_POINTERACTIVATE:
            return PA_NOACTIVATE;

        case WM_GETMINMAXINFO:
        {
            MINMAXINFO *Limits = (MINMAXINFO *)LParam;

            if (!Main)
                break;
            Limits->ptMinTrackSize.x = LeastWidth(Page == OskPageFull ? OskPageFull : OskPageLetters, Dpi());
            Limits->ptMinTrackSize.y = S(STRIP_HEIGHT + EDGE) + (int)KeysRows * S(LEAST_ROW);
            return 0;
        }

        case WM_POINTERDOWN:
            ScreenToClient(Window, &Point);
            Part = FindPart(Point);
            if (Part == NO_KEY)
                break;
            Down(GET_POINTERID_WPARAM(WParam), Part);
            return 0;

        /* What began beside the keys belongs to the system */
        case WM_POINTERUPDATE:
            if (!FindContact(GET_POINTERID_WPARAM(WParam)))
                break;
            return 0;

        case WM_POINTERUP:
            if (!FindContact(GET_POINTERID_WPARAM(WParam)))
                break;
            ScreenToClient(Window, &Point);
            Up(GET_POINTERID_WPARAM(WParam), &Point);
            return 0;

        case WM_POINTERCAPTURECHANGED:
            Up(GET_POINTERID_WPARAM(WParam), NULL);
            return 0;

        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            Part = FindPart(Point);
            if (Part == NO_KEY)
                return 0;
            SetCapture(Window);
            Down(MOUSE_CONTACT, Part);
            return 0;

        case WM_LBUTTONUP:
            Up(MOUSE_CONTACT, &Point);
            if (GetCapture() == Window)
                ReleaseCapture();
            return 0;

        case WM_CAPTURECHANGED:
            Up(MOUSE_CONTACT, NULL);
            return 0;

        case WM_MOUSEMOVE:
            SetHot(FindPart(Point));
            return 0;

        case WM_MOUSELEAVE:
            SetHot(NO_KEY);
            return 0;

        case WM_TIMER:
            if (WParam == TIMER_REPEAT)
                Repeat();
            else if (MenuShown)
                CloseLostMenu();
            else
                Look();
            return 0;

        case WM_SIZE:
            if (WParam != SIZE_MINIMIZED)
                SetFonts();
            InvalidateRect(Window, NULL, FALSE);
            return 0;

        case WM_SHOW_SETTINGS:
            if (!Secure)
                ShowSettings();
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            Paint();
            return 0;

        case WM_DPICHANGED:
            Style.SetDpi(HIWORD(WParam));
            ChoosePage(FALSE);
            return 0;

        /* The screen was turned */
        case WM_DISPLAYCHANGE:
            ChoosePage(FALSE);
            return 0;

        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
            UpdateStyle();
            break;

        case WM_CLOSE:
            EndContacts();
            ReleaseHeld();
            KeepSettings();
            DestroyWindow(Window);
            return 0;

        case WM_ENDSESSION:
            if (WParam)
                KeepSettings();
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(Window, Message, WParam, LParam);
}

static
BOOL
IsSecureDesktop(VOID)
{
    WCHAR Name[32];

    return GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, Name, sizeof(Name), NULL) && !_wcsicmp(Name, L"Winlogon");
}

extern "C"
int
WINAPI
wWinMain(
    _In_ HINSTANCE This,
    _In_opt_ HINSTANCE Previous,
    _In_ PWSTR CommandLine,
    _In_ int Show)
{
    WNDCLASSEXW Class = { sizeof(Class) };
    WCHAR Title[64];
    MSG Message;

    UNREFERENCED_PARAMETER(Previous);
    UNREFERENCED_PARAMETER(CommandLine);
    UNREFERENCED_PARAMETER(Show);
    Instance = This;
    Secure = IsSecureDesktop();
    /* A program of the user must not keep the keyboard away from the sign-in screen by holding the name */
    if (!Secure)
    {
        CreateMutexW(NULL, FALSE, L"OSKRunning");
        if (GetLastError() == ERROR_ALREADY_EXISTS)
            return 0;
    }
    LoadSettings(&Settings);
    if (Secure)
    {
        Settings.OnTop = TRUE;
        Settings.HasPlace = FALSE;
    }
    if (!Startup())
        return 1;
    Class.style = CS_HREDRAW | CS_VREDRAW;
    Class.lpfnWndProc = WindowProcedure;
    Class.hInstance = This;
    Class.hIcon = LoadIconW(This, MAKEINTRESOURCEW(IDI_OSK));
    Class.hCursor = LoadCursorW(NULL, IDC_ARROW);
    Class.lpszClassName = OSK_CLASS;
    LoadStringW(This, IDS_OSK, Title, ARRAYSIZE(Title));
    if (RegisterClassExW(&Class) &&
        CreateWindowExW(WS_EX_TOPMOST | WS_EX_APPWINDOW | WS_EX_NOACTIVATE, OSK_CLASS, Title, WS_POPUP | WS_THICKFRAME | (Secure ? 0 : WS_SYSMENU | WS_MINIMIZEBOX),
                        0, 0, 0, 0, NULL, NULL, This, NULL))
    {
        ShowWindow(Main, SW_SHOWNOACTIVATE);
        while (GetMessageW(&Message, NULL, 0, 0) > 0)
        {
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }
    }
    Shutdown();
    return 0;
}
