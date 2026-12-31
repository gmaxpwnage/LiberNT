/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Desktop icons stay visible and apart when the display turns, and return to their places afterwards
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#define _PRECOMP_H__
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
#define _tcslen wcslen
#define _memicmp(First, Second, Size) memcmp(First, Second, Size)
#define __MINGW_ATTRIB_UNUSED __attribute__((unused))
#define ASSERT(Condition) HOST_CHECK(Condition)
#include <hostcheck.h>
#define COBJMACROS
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wingdi.h>
#include <winuser.h>
#include <shlwapi.h>
#include <shlobj.h>
#include <commctrl.h>
#define ATLASSERT(Condition) HOST_CHECK(Condition)
#include <atlsimpcoll.h>
using namespace ATL;

#include "iconcells.h"
#define CoTaskMemAlloc malloc
#define CoTaskMemFree free
#include "desktop_layout_types.h"

#define CELL 75
#define MAX_ITEMS 80

static struct
{
    WCHAR Name[32];
    POINT Place;
} Items[MAX_ITEMS];
static INT ItemCount;

extern "C" BOOL WINAPI GetModuleHandleExW(DWORD, LPCWSTR, HMODULE *Module)
{
    *Module = NULL;
    return TRUE;
}

extern "C" LRESULT WINAPI SendMessageW(HWND, UINT Message, WPARAM wParam, LPARAM lParam)
{
    switch (Message)
    {
        case LVM_GETITEMCOUNT:
            return ItemCount;
        case LVM_GETITEMSPACING:
            return MAKELONG(CELL, CELL);
        case LVM_GETITEMPOSITION:
            *(POINT *)lParam = Items[wParam].Place;
            return TRUE;
        case LVM_SETITEMPOSITION32:
            Items[wParam].Place = *(POINT *)lParam;
            return TRUE;
        case LVM_GETITEMTEXTW:
        {
            LVITEMW *Item = (LVITEMW *)lParam;
            INT i = 0;

            do
                Item->pszText[i] = Items[wParam].Name[i];
            while (Items[wParam].Name[i++]);
            return i - 1;
        }
    }
    HOST_CHECK(FALSE);
    return 0;
}

extern "C" LONG_PTR WINAPI GetWindowLongPtrW(HWND, INT)
{
    return 0;
}

extern "C" BOOL WINAPI PtInRect(const RECT *Rect, POINT Point)
{
    return Point.x >= Rect->left && Point.x < Rect->right && Point.y >= Rect->top && Point.y < Rect->bottom;
}

static INT Compare(LPCWSTR First, LPCWSTR Second)
{
    while (*First && *First == *Second)
        First++, Second++;
    return *First - *Second;
}
#define lstrcmpW Compare
#define lstrcmpiW Compare

class CDesktopBrowser
{
public:
    DESKTOP_WORK_AREAS m_WorkAreas;
    CSimpleArray<DESKTOP_ICON_LAYOUT*> m_IconLayouts;

    BOOL m_bIconLayoutsLoaded;
    DESKTOP_ICON_LAYOUT *m_pUnmoved;

    DESKTOP_ICON_LAYOUT *_FindIconLayout(const DESKTOP_WORK_AREAS *pMonitors);
    DESKTOP_ICON_LAYOUT *_NewIconLayout(HWND hwndListView);
    void _SaveIconLayout(HWND hwndListView);
    void _ForgetMovedIcons(HWND hwndListView);
    void _NoteIconPlaces(HWND hwndListView);
    void _MoveIcons(HWND hwndListView, const DESKTOP_WORK_AREAS *pNew, BOOL bLate);
};

#include "desktop_layout_code.h"

static const SIZE Cell = { CELL, CELL };

static void AddItem(char Name, LONG x, LONG y)
{
    HOST_CHECK(ItemCount < MAX_ITEMS);
    Items[ItemCount].Name[0] = Name;
    Items[ItemCount].Name[1] = 0;
    Items[ItemCount].Place.x = x;
    Items[ItemCount++].Place.y = y;
}

/* What the view does with the icons that are not in the work area */
static void PlaceInArea(const RECT &Area)
{
    for (INT i = 0; i < ItemCount; i++)
    {
        if (IconCellFits(&Area, 1, Items[i].Place, Cell))
            continue;
        Items[i].Place = FindFreeIconCell(Area, Cell, TRUE, FALSE, ItemCount, [&](POINT Corner) -> BOOL
        {
            for (INT j = 0; j < ItemCount; j++)
            {
                if (j != i && IconCellsOverlap(Corner, Items[j].Place, Cell))
                    return FALSE;
            }
            return TRUE;
        });
    }
}

static void Resize(CDesktopBrowser &Browser, LONG Width, LONG Height, LONG Taskbar)
{
    DESKTOP_WORK_AREAS New = {};

    New.Count = 1;
    New.Devices[0][0] = 'D';
    New.Sizes[0].cx = Width;
    New.Sizes[0].cy = Height;
    New.Areas[0].right = Width;
    New.Areas[0].bottom = Height - Taskbar;
    if (Browser.m_WorkAreas.Count)
    {
        Browser._ForgetMovedIcons(NULL);
        Browser._MoveIcons(NULL, &New, FALSE);
    }
    Browser.m_WorkAreas = New;
    PlaceInArea(New.Areas[0]);
    Browser._NoteIconPlaces(NULL);
}

/* The mode changes first and the taskbar takes its part of the screen afterwards */
static void Turn(CDesktopBrowser &Browser, LONG Width, LONG Height)
{
    Resize(Browser, Width, Height, 0);
    Resize(Browser, Width, Height, 48);
}

static void CheckVisibleAndApart(const CDesktopBrowser &Browser)
{
    for (INT i = 0; i < ItemCount; i++)
    {
        HOST_CHECK(IconCellFits(Browser.m_WorkAreas.Areas, 1, Items[i].Place, Cell));
        for (INT j = 0; j < i; j++)
            HOST_CHECK(!IconCellsOverlap(Items[i].Place, Items[j].Place, Cell));
    }
}

static void TestCells(void)
{
    const RECT Area = { 0, 0, 160, 160 };
    const POINT Inside = { 85, 85 }, Cut = { 0, 86 }, First = { 0, 0 }, Next = { CELL, 0 }, Between = { 74, 0 };
    POINT Corner;

    HOST_CHECK(IconCellFits(&Area, 1, Inside, Cell));
    HOST_CHECK(!IconCellFits(&Area, 1, Cut, Cell));
    HOST_CHECK(!IconCellFits(&Area, 0, Inside, Cell));
    HOST_CHECK(!IconCellsOverlap(First, Next, Cell));
    HOST_CHECK(IconCellsOverlap(First, Between, Cell));

    Corner = FindFreeIconCell(Area, Cell, TRUE, FALSE, 9, [](POINT) -> BOOL { return FALSE; });
    HOST_CHECK(Corner.x == CELL && Corner.y == CELL);
    Corner = FindFreeIconCell(Area, Cell, FALSE, TRUE, 9, [](POINT Try) -> BOOL { return Try.y == 4 * CELL; });
    HOST_CHECK(Corner.x == 0 && Corner.y == 4 * CELL);
}

int main(void)
{
    CDesktopBrowser Browser = {};
    POINT Before[MAX_ITEMS];
    INT i;

    TestCells();

    Turn(Browser, 600, 800);
    for (i = 0; i < 36; i++)
        AddItem((char)('A' + i), i / 10 * CELL, i % 10 * CELL);
    /* Two files that show the same name */
    AddItem('=', 6 * CELL, 0);
    AddItem('=', 6 * CELL, 9 * CELL);
    for (i = 0; i < ItemCount; i++)
        Before[i] = Items[i].Place;

    Turn(Browser, 800, 600);
    CheckVisibleAndApart(Browser);
    Turn(Browser, 600, 800);
    CheckVisibleAndApart(Browser);
    for (i = 0; i < ItemCount; i++)
        HOST_CHECK(Items[i].Place.x == Before[i].x && Items[i].Place.y == Before[i].y);

    /* A new icon does not cover one that returns, and an icon that the user moved stays there */
    Turn(Browser, 800, 600);
    AddItem('+', Before[9].x, Before[9].y);
    PlaceInArea(Browser.m_WorkAreas.Areas[0]);
    Items[0].Place.x = 6 * CELL;
    Items[0].Place.y = 3 * CELL;
    Turn(Browser, 600, 800);
    CheckVisibleAndApart(Browser);
    HOST_CHECK(Items[0].Place.x == 6 * CELL && Items[0].Place.y == 3 * CELL);
    for (i = 1; i < ItemCount - 1; i++)
        HOST_CHECK(Items[i].Place.x == Before[i].x && Items[i].Place.y == Before[i].y);

    /* Without enough room every icon can still be reached */
    Turn(Browser, 200, 200);
    for (i = 0; i < ItemCount; i++)
        HOST_CHECK(IconCellFits(Browser.m_WorkAreas.Areas, 1, Items[i].Place, Cell));
    return 0;
}
