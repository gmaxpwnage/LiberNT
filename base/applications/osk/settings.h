/*
 * PROJECT:     LiberNT On-Screen Keyboard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the keyboard remembers
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

typedef struct _OSK_SETTINGS
{
    BOOL Full;                          /* The keyboard of a PC, where there is room for it */
    BOOL Sound;
    BOOL OnTop;
    BOOL HasPlace;
    RECT Place;
} OSK_SETTINGS, *POSK_SETTINGS;

VOID
LoadSettings(
    _Out_ POSK_SETTINGS Settings);

VOID
SaveSettings(
    _In_ const OSK_SETTINGS *Settings);
