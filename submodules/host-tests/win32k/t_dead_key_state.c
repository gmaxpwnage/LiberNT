/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Verify that asking for a character with bit 2 of the flags leaves a waiting dead key alone
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "subsystems/win/win32k/user/ntuser/keyboard.c"
#include <hostrt.h>

PVOID
NTAPI
PsGetCurrentProcessWin32Process(VOID)
{
    return NULL;
}

static VK_TO_BIT Bits[] = { { VK_SHIFT, KBDSHIFT }, { 0, 0 } };
static MODIFIERS Shift = { Bits, 1, { 0, 1 } };
static VK_TO_WCHARS2 Characters[] =
{
    { 'A', 0, { L'a', L'A' } },
    { 'B', 0, { L'b', L'B' } },
    { VK_OEM_1, 0, { WCH_DEAD, L'!' } },
    { 0xFF, 0, { 0x00B4, WCH_NONE } },
    { 0 }
};
static VK_TO_WCHAR_TABLE Tables[] = { { (PVK_TO_WCHARS1)Characters, 2, sizeof(Characters[0]) }, { NULL, 0, 0 } };
static DEADKEY Dead[] = { { MAKELONG(L'a', 0x00B4), 0x00E1, 0 }, { 0 } };

static int Type(PKBDTABLES Layout, UINT Key, UINT Flags, PWSTR Text)
{
    BYTE State[256 * 2 / 8] = { 0 };

    RtlZeroMemory(Text, 4 * sizeof(WCHAR));
    return IntToUnicodeEx(Key, 0, State, Text, 4, Flags, Layout);
}

int main(void)
{
    KBDTABLES Layout = { 0 };
    WCHAR Text[4];

    Layout.pCharModifiers = &Shift;
    Layout.pVkToWcharTable = Tables;
    Layout.pDeadKey = Dead;

    HOST_CHECK(Type(&Layout, 'A', 0, Text) == 1 && Text[0] == L'a');
    HOST_CHECK(Type(&Layout, VK_OEM_1, 4, Text) == -1 && Text[0] == 0x00B4);
    HOST_CHECK_MSG(Type(&Layout, 'A', 0, Text) == 1 && Text[0] == L'a', "asking for a dead key left it waiting");

    HOST_CHECK(Type(&Layout, VK_OEM_1, 0, Text) == -1 && Text[0] == 0x00B4);
    HOST_CHECK(Type(&Layout, 'B', 4, Text) == 2 && Text[0] == 0x00B4 && Text[1] == L'b');
    HOST_CHECK_MSG(Type(&Layout, 'A', 0, Text) == 1 && Text[0] == 0x00E1, "asking for a character took the waiting dead key");
    HOST_CHECK(Type(&Layout, 'A', 0, Text) == 1 && Text[0] == L'a');
    return HOST_CHECK_DONE();
}
