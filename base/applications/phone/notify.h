/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Notifications of messages and calls
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* On the thread of the caller, while it handles window messages. Text is what was written into the notification. */
typedef
VOID
(*PNOTIFY_ROUTINE)(
    _In_ TOAST_ACTION Action,
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Text);

/* COM is initialized. The routine is also called for notifications of an earlier run. */
VOID
NotifyStart(
    _In_z_ PCWSTR Name,
    _In_ PNOTIFY_ROUTINE Routine);

VOID
NotifyStop(VOID);

/* A new one with the same tag and group takes the place of the old one. Returns FALSE if the user does not see it. */
BOOL
NotifyShow(
    _In_z_ PCWSTR Group,
    _In_z_ PCWSTR Tag,
    _In_z_ PCWSTR Xml);

/* All of the group, on the screen and in the notification center */
VOID
NotifyRemove(
    _In_z_ PCWSTR Group);
