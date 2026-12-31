/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The cameras of the computer, which come and go
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <assert.h>
#include <wchar.h>
#include "list.h"

BOOL
ListChoose(CAMERA_LIST *List, LONG Index)
{
    if (Index < 0 || Index >= List->Count)
        return FALSE;
    wcscpy(List->Chosen, List->Links[Index]);
    return TRUE;
}

BOOL
ListUpdate(CAMERA_LIST *List)
{
    LONG Index;

    assert(List->Count >= 0 && List->Count <= MAX_CAMERAS);
    for (Index = 0; Index < List->Count; Index++)
    {
        if (!_wcsicmp(List->Links[Index], List->Chosen))
        {
            List->Current = Index;
            return TRUE;
        }
    }
    List->Current = 0;
    return FALSE;
}
