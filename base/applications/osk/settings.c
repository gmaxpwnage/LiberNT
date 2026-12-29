/*
 * PROJECT:     LiberNT On-Screen Keyboard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the keyboard remembers
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include "settings.h"

#define SETTINGS_KEY                L"Software\\Microsoft\\Osk"

static
BOOL
Load(
    _In_z_ PCWSTR Name,
    _Inout_ PLONG Value)
{
    LONG Found;
    DWORD Size = sizeof(Found);

    if (RegGetValueW(HKEY_CURRENT_USER, SETTINGS_KEY, Name, RRF_RT_REG_DWORD, NULL, &Found, &Size) != ERROR_SUCCESS)
        return FALSE;
    *Value = Found;
    return TRUE;
}

static
VOID
Save(
    _In_z_ PCWSTR Name,
    _In_ LONG Value)
{
    RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS_KEY, Name, REG_DWORD, &Value, sizeof(Value));
}

VOID
LoadSettings(
    _Out_ POSK_SETTINGS Settings)
{
    LONG Width = 0, Height = 0, Full = TRUE, Sound = FALSE, OnTop = TRUE;

    ZeroMemory(Settings, sizeof(*Settings));
    Load(L"IsEnhancedKeyboard", &Full);
    Load(L"ClickSound", &Sound);
    Load(L"AlwaysOnTop", &OnTop);
    Settings->Full = Full != 0;
    Settings->Sound = Sound != 0;
    Settings->OnTop = OnTop != 0;
    /* Earlier versions kept a place without a size */
    Settings->HasPlace = Load(L"WindowLeft", &Settings->Place.left) && Load(L"WindowTop", &Settings->Place.top) &&
                         Load(L"WindowWidth", &Width) && Load(L"WindowHeight", &Height) && Width > 0 && Height > 0;
    Settings->Place.right = Settings->Place.left + Width;
    Settings->Place.bottom = Settings->Place.top + Height;
}

VOID
SaveSettings(
    _In_ const OSK_SETTINGS *Settings)
{
    Save(L"IsEnhancedKeyboard", Settings->Full);
    Save(L"ClickSound", Settings->Sound);
    Save(L"AlwaysOnTop", Settings->OnTop);
    if (!Settings->HasPlace)
        return;
    Save(L"WindowLeft", Settings->Place.left);
    Save(L"WindowTop", Settings->Place.top);
    Save(L"WindowWidth", Settings->Place.right - Settings->Place.left);
    Save(L"WindowHeight", Settings->Place.bottom - Settings->Place.top);
}
