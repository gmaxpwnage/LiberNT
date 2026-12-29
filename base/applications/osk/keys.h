/*
 * PROJECT:     LiberNT On-Screen Keyboard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which keys there are, where they are and what they send
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define OSK_KEY_CAPACITY            112
#define OSK_EVENT_CAPACITY          16
/* Positions and widths of keys are in quarters of a column */
#define OSK_COLUMN                  4
/* A scan code with this bit has the prefix E0 */
#define OSK_EXTENDED                0x100

#define OSK_SCAN_ESCAPE             0x01
#define OSK_SCAN_BACKSPACE          0x0E
#define OSK_SCAN_TAB                0x0F
#define OSK_SCAN_ENTER              0x1C
#define OSK_SCAN_CONTROL            0x1D
#define OSK_SCAN_SHIFT              0x2A
#define OSK_SCAN_SHIFT_RIGHT        0x36
#define OSK_SCAN_ALT                0x38
#define OSK_SCAN_SPACE              0x39
#define OSK_SCAN_CAPS_LOCK          0x3A
#define OSK_SCAN_NUM_LOCK           0x45
#define OSK_SCAN_SCROLL_LOCK        0x46
#define OSK_SCAN_PRINT              (OSK_EXTENDED | 0x37)
#define OSK_SCAN_CONTROL_RIGHT      (OSK_EXTENDED | 0x1D)
#define OSK_SCAN_ALT_RIGHT          (OSK_EXTENDED | 0x38)
#define OSK_SCAN_HOME               (OSK_EXTENDED | 0x47)
#define OSK_SCAN_UP                 (OSK_EXTENDED | 0x48)
#define OSK_SCAN_PAGE_UP            (OSK_EXTENDED | 0x49)
#define OSK_SCAN_LEFT               (OSK_EXTENDED | 0x4B)
#define OSK_SCAN_RIGHT              (OSK_EXTENDED | 0x4D)
#define OSK_SCAN_END                (OSK_EXTENDED | 0x4F)
#define OSK_SCAN_DOWN               (OSK_EXTENDED | 0x50)
#define OSK_SCAN_PAGE_DOWN          (OSK_EXTENDED | 0x51)
#define OSK_SCAN_INSERT             (OSK_EXTENDED | 0x52)
#define OSK_SCAN_DELETE             (OSK_EXTENDED | 0x53)
#define OSK_SCAN_WINDOWS            (OSK_EXTENDED | 0x5B)
#define OSK_SCAN_WINDOWS_RIGHT      (OSK_EXTENDED | 0x5C)
#define OSK_SCAN_MENU               (OSK_EXTENDED | 0x5D)
/* Its scan code has the prefix E1 and a second part, so it goes out as a virtual key */
#define OSK_SCAN_PAUSE              0x200

typedef enum _OSK_PAGE
{
    OskPageFull,
    OskPageLetters,
    OskPageSymbols,
    OskPageMoreSymbols
} OSK_PAGE;

typedef enum _OSK_KIND
{
    OskKindLetter,                      /* The keyboard layout of Windows says what is on the key */
    OskKindName,                        /* A key such as Enter, or one of the number pad */
    OskKindText,                        /* Code is a character */
    OskKindPage                         /* Code is the page to show */
} OSK_KIND;

typedef struct _OSK_KEY
{
    OSK_KIND Kind;
    USHORT Code;
    USHORT Left;
    USHORT Width;
    USHORT Row;
    USHORT Rows;
} OSK_KEY, *POSK_KEY;

/* Keys that only some keyboard layouts need, set if they have a letter */
#define OSK_LETTER_1A               0x01
#define OSK_LETTER_1B               0x02
#define OSK_LETTER_27               0x04
#define OSK_LETTER_2B               0x08
/* On the full page set if the key left of Z has a character of its own */
#define OSK_LETTER_56               0x10

typedef struct _OSK_EVENT
{
    USHORT Code;
    BOOLEAN Text;                       /* Code is a character, to be pressed and released */
    BOOLEAN Up;
} OSK_EVENT, *POSK_EVENT;

typedef struct _OSK_STATE
{
    ULONG Held;                         /* Shift, Ctrl, Alt and Windows keys that wait for the key they belong to */
    BOOLEAN Used;                       /* A key went out with them */
    ULONG ShiftTime;
} OSK_STATE, *POSK_STATE;

ULONG
OskBuildKeys(
    _In_ OSK_PAGE Page,
    _In_ ULONG Letters,
    _Out_writes_to_(OSK_KEY_CAPACITY, return) POSK_KEY Keys,
    _Out_ PULONG Width,
    _Out_ PULONG Rows);

/* The place of a key, with half of the gap on each side */
VOID
OskPlaceKey(
    _In_ const OSK_KEY *Key,
    _In_ ULONG Width,
    _In_ ULONG Rows,
    _In_ const RECT *Area,
    _In_ int Gap,
    _Out_ PRECT Place);

BOOLEAN
OskIsHeld(
    _In_ const OSK_STATE *State,
    _In_ const OSK_KEY *Key);

/* A key that types again while it is held */
BOOLEAN
OskCanRepeat(
    _In_ const OSK_KEY *Key);

/* What pressing and releasing a key sends. Caps: Caps Lock is on. */
ULONG
OskPress(
    _Inout_ POSK_STATE State,
    _In_ OSK_PAGE Page,
    _In_ const OSK_KEY *Key,
    _In_ BOOLEAN Caps,
    _In_ ULONG Time,
    _In_ ULONG DoubleTime,
    _Out_writes_to_(OSK_EVENT_CAPACITY, return) POSK_EVENT Events);

ULONG
OskRelease(
    _Inout_ POSK_STATE State,
    _In_ const OSK_KEY *Key,
    _Out_writes_to_(OSK_EVENT_CAPACITY, return) POSK_EVENT Events);

/* Lets go of everything that is held */
ULONG
OskReleaseHeld(
    _Inout_ POSK_STATE State,
    _Out_writes_to_(OSK_EVENT_CAPACITY, return) POSK_EVENT Events);
