/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The cameras of the computer, which come and go
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <windef.h>

#define MAX_CAMERAS     16
#define CAMERA_NAME     128
#define CAMERA_LINK     512

typedef struct _CAMERA_LIST
{
    WCHAR Names[MAX_CAMERAS][CAMERA_NAME];
    /* Symbolic links: the place in the list changes when another camera comes or goes */
    WCHAR Links[MAX_CAMERAS][CAMERA_LINK];
    LONG Count;
    LONG Current;
    WCHAR Chosen[CAMERA_LINK];
} CAMERA_LIST;

/* FALSE if there is no such camera */
BOOL ListChoose(CAMERA_LIST *List, LONG Index);
/* Finds the chosen camera in new Links. FALSE if it is gone. */
BOOL ListUpdate(CAMERA_LIST *List);
