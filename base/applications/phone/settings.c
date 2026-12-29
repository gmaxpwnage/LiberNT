/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the program remembers about its window and about unfinished messages
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include "settings.h"

#define SETTINGS_KEY                L"Software\\LiberNT\\Phone"
#define DRAFTS_KEY                  SETTINGS_KEY L"\\Drafts"

VOID
SettingsSaveDraft(
    _In_z_ PCWSTR Key,
    _In_z_ PCWSTR Text)
{
    if (*Text)
        RegSetKeyValueW(HKEY_CURRENT_USER, DRAFTS_KEY, Key, REG_SZ, Text, (lstrlenW(Text) + 1) * sizeof(WCHAR));
    else
        RegDeleteKeyValueW(HKEY_CURRENT_USER, DRAFTS_KEY, Key);
}

VOID
SettingsLoadDraft(
    _In_z_ PCWSTR Key,
    _Out_writes_z_(Capacity) PWSTR Text,
    _In_ ULONG Capacity)
{
    DWORD Size = Capacity * sizeof(WCHAR);

    if (RegGetValueW(HKEY_CURRENT_USER, DRAFTS_KEY, Key, RRF_RT_REG_SZ, NULL, Text, &Size))
        *Text = UNICODE_NULL;
}

VOID
SettingsSaveWindow(
    _In_ HWND Window,
    _In_ BOOL Calls)
{
    WINDOWPLACEMENT Placement = { sizeof(Placement) };
    DWORD Value = Calls != FALSE;

    if (GetWindowPlacement(Window, &Placement))
        RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS_KEY, L"Placement", REG_BINARY, &Placement, sizeof(Placement));
    RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS_KEY, L"Calls", REG_DWORD, &Value, sizeof(Value));
}

BOOL
SettingsLoadWindow(
    _In_ HWND Window,
    _Out_ PBOOL Calls,
    _Out_ PBOOL Maximized)
{
    WINDOWPLACEMENT Placement;
    DWORD Size = sizeof(Placement), Value = TRUE, ValueSize = sizeof(Value);

    RegGetValueW(HKEY_CURRENT_USER, SETTINGS_KEY, L"Calls", RRF_RT_REG_DWORD, NULL, &Value, &ValueSize);
    *Calls = Value != 0;
    *Maximized = FALSE;
    if (RegGetValueW(HKEY_CURRENT_USER, SETTINGS_KEY, L"Placement", RRF_RT_REG_BINARY, NULL, &Placement, &Size) ||
        Size != sizeof(Placement) || Placement.length != sizeof(Placement))
    {
        return FALSE;
    }
    *Maximized = Placement.showCmd == SW_SHOWMAXIMIZED || (Placement.showCmd == SW_SHOWMINIMIZED && (Placement.flags & WPF_RESTORETOMAXIMIZED));
    /* The window appears when the program shows it. The system moves it onto a screen if that one is gone. */
    Placement.showCmd = SW_HIDE;
    return SetWindowPlacement(Window, &Placement);
}
