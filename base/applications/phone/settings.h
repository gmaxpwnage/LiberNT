/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the program remembers about its window and about unfinished messages
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* Key is from HistoryNumberKey, or empty for a new message. An empty text removes the draft. */
VOID
SettingsSaveDraft(
    _In_z_ PCWSTR Key,
    _In_z_ PCWSTR Text);

VOID
SettingsLoadDraft(
    _In_z_ PCWSTR Key,
    _Out_writes_z_(Capacity) PWSTR Text,
    _In_ ULONG Capacity);

VOID
SettingsSaveWindow(
    _In_ HWND Window,
    _In_ BOOL Calls);

/* Returns FALSE if nothing was saved, and leaves the window as it is */
BOOL
SettingsLoadWindow(
    _In_ HWND Window,
    _Out_ PBOOL Calls,
    _Out_ PBOOL Maximized);
