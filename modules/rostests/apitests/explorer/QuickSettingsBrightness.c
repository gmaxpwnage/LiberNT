/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the automatic brightness tile of the quick settings
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <apitest.h>
#include <windows.h>
#include <powrprof.h>
#include <libernt/autorotation.h>
#include <libernt/rddm/rxgkmonitor.h>

/* Only a failure reaches this limit */
#define WAIT_LIMIT 5000

static const GUID VideoSubgroup =
    { 0x7516b95f, 0xf776, 0x4464, { 0x8c, 0x53, 0x06, 0x16, 0x7f, 0x40, 0xcc, 0x99 } };
static const GUID AdaptiveBrightness =
    { 0xfbd9aa66, 0x9553, 0x4097, { 0xba, 0x44, 0xed, 0x6e, 0x9d, 0x65, 0xea, 0xb8 } };

static HWND
WaitForPanel(BOOL Open)
{
    ULONGLONG Limit = GetTickCount64() + WAIT_LIMIT;
    HWND Panel;

    for (;;)
    {
        Panel = FindWindowW(L"TrayQuickSettingsFlyout", NULL);
        if ((Panel != NULL && IsWindowVisible(Panel)) == Open || GetTickCount64() >= Limit)
            return Panel;
        Sleep(20);
    }
}

static BOOL
PressWinA(void)
{
    INPUT Input[4] = { { 0 } };
    ULONG i;

    for (i = 0; i < ARRAYSIZE(Input); i++)
    {
        Input[i].type = INPUT_KEYBOARD;
        Input[i].ki.wVk = (i == 0 || i == 3) ? VK_LWIN : 'A';
        Input[i].ki.dwFlags = i >= 2 ? KEYEVENTF_KEYUP : 0;
    }
    return SendInput(ARRAYSIZE(Input), Input, sizeof(Input[0])) == ARRAYSIZE(Input);
}

static void
ClickTile(HWND Panel, LONG Tile)
{
    LONG Unit = (LONG)GetDpiForWindow(Panel);
    LONG X = MulDiv(Tile % 2 ? 265 : 96, Unit, 96), Y = MulDiv(46 + Tile / 2 * 70, Unit, 96);

    SendMessageW(Panel, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(X, Y));
    SendMessageW(Panel, WM_LBUTTONUP, 0, MAKELPARAM(X, Y));
}

static void
CheckSetting(const GUID *Scheme, DWORD Expected)
{
    DWORD Ac = MAXDWORD, Dc = MAXDWORD;

    ok_long(PowerReadACValueIndex(NULL, Scheme, &VideoSubgroup, &AdaptiveBrightness, &Ac), ERROR_SUCCESS);
    ok_long(PowerReadDCValueIndex(NULL, Scheme, &VideoSubgroup, &AdaptiveBrightness, &Dc), ERROR_SUCCESS);
    ok_long(Ac, Expected);
    ok_long(Dc, Expected);
}

START_TEST(QuickSettingsBrightness)
{
    AR_STATE Rotation = AR_NOT_SUPPORTED;
    GUID *Scheme = NULL;
    DWORD Ac, Dc;
    LONG Tile = 4;
    HANDLE Sensor, Lcd;
    HWND Panel;

    Lcd = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                      OPEN_EXISTING, 0, NULL);
    if (Lcd == INVALID_HANDLE_VALUE || !FindWindowW(L"Shell_TrayWnd", NULL))
    {
        skip("a taskbar and a display with adjustable brightness are required\n");
        if (Lcd != INVALID_HANDLE_VALUE)
            CloseHandle(Lcd);
        return;
    }
    CloseHandle(Lcd);
    if (PowerGetActiveScheme(NULL, &Scheme) != ERROR_SUCCESS || !Scheme ||
        PowerReadACValueIndex(NULL, Scheme, &VideoSubgroup, &AdaptiveBrightness, &Ac) != ERROR_SUCCESS ||
        PowerReadDCValueIndex(NULL, Scheme, &VideoSubgroup, &AdaptiveBrightness, &Dc) != ERROR_SUCCESS)
    {
        ok(FALSE, "the adaptive brightness setting is missing\n");
        LocalFree(Scheme);
        return;
    }
    if (GetAutoRotationState(&Rotation) && !(Rotation & (AR_NOSENSOR | AR_NOT_SUPPORTED)))
        Tile++;

    Sensor = CreateEventW(NULL, TRUE, FALSE, L"Global\\" RXGK_ADAPTIVE_BRIGHTNESS_EVENT);
    ok(Sensor != NULL, "CreateEventW failed: %lu\n", GetLastError());
    PowerWriteACValueIndex(NULL, Scheme, &VideoSubgroup, &AdaptiveBrightness, 1);
    PowerWriteDCValueIndex(NULL, Scheme, &VideoSubgroup, &AdaptiveBrightness, 1);
    PowerSetActiveScheme(NULL, Scheme);

    ok(PressWinA(), "SendInput failed: %lu\n", GetLastError());
    Panel = WaitForPanel(TRUE);
    if (Panel && IsWindowVisible(Panel))
    {
        ClickTile(Panel, Tile);
        CheckSetting(Scheme, 0);
        ClickTile(Panel, Tile);
        CheckSetting(Scheme, 1);
        SendMessageW(Panel, WM_KEYDOWN, VK_ESCAPE, 0);
        Panel = WaitForPanel(FALSE);
        ok(!Panel || !IsWindowVisible(Panel), "the quick settings stayed open\n");
    }
    else
    {
        /* TODO: the dock, classic and Plasma panels have no tile for this */
        skip("the quick settings with tiles did not open\n");
    }

    PowerWriteACValueIndex(NULL, Scheme, &VideoSubgroup, &AdaptiveBrightness, Ac);
    PowerWriteDCValueIndex(NULL, Scheme, &VideoSubgroup, &AdaptiveBrightness, Dc);
    PowerSetActiveScheme(NULL, Scheme);
    LocalFree(Scheme);
    if (Sensor)
        CloseHandle(Sensor);
}
