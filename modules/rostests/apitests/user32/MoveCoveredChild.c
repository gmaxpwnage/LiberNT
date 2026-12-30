/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test the pixels of a child window that moves while another window covers it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "precomp.h"

#define PARENT_CLASS L"MoveCoveredChildParent"
#define CHILD_CLASS L"MoveCoveredChildChild"
#define CHILD_CLASS_PARENTDC L"MoveCoveredChildParentDc"
#define COVER_CLASS L"MoveCoveredChildCover"
#define PARENT_SIZE 400
#define CHILD_WIDTH 200
#define CHILD_HEIGHT 40
#define COLOR_PARENT RGB(0, 0, 160)
#define COLOR_COVER RGB(200, 0, 0)
#define COLOR_EDIT RGB(255, 240, 0)

#define WM_COVER_PLACE (WM_APP + 1)
#define WM_COVER_CREATE (WM_APP + 2)
#define WM_COVER_DESTROY (WM_APP + 3)

typedef struct _COVER
{
    HDESK Desktop;
    POINT Origin;
    HANDLE Ready;
    HWND Control;
    HWND Window;
} COVER, *PCOVER;

static ULONG s_Seed;
static HBRUSH s_EditBrush;
static BOOL s_Edit;

static ULONG
Random(ULONG Limit)
{
    s_Seed = s_Seed * 1103515245 + 12345;
    return ((s_Seed >> 16) & 0x7FFF) % Limit;
}

static COLORREF
ChildColor(int x, int y)
{
    return s_Edit ? COLOR_EDIT : RGB(255 - y * 4, 255 - x, 64 + y * 4);
}

static LRESULT CALLBACK
ParentProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT Paint;
    HBRUSH Brush;
    RECT Client;

    switch (Message)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
            BeginPaint(Window, &Paint);
            GetClientRect(Window, &Client);
            Brush = CreateSolidBrush(COLOR_PARENT);
            FillRect(Paint.hdc, &Client, Brush);
            DeleteObject(Brush);
            EndPaint(Window, &Paint);
            return 0;

        case WM_CTLCOLOREDIT:
            SetBkColor((HDC)wParam, COLOR_EDIT);
            return (LRESULT)s_EditBrush;
    }
    return DefWindowProcW(Window, Message, wParam, lParam);
}

static LRESULT CALLBACK
ChildProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
    PAINTSTRUCT Paint;
    HBRUSH Brush;
    RECT Cell;
    int x, y;

    switch (Message)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
            BeginPaint(Window, &Paint);
            for (y = 0; y < CHILD_HEIGHT; y += 8)
            {
                for (x = 0; x < CHILD_WIDTH; x += 40)
                {
                    SetRect(&Cell, x, y, x + 40, y + 8);
                    Brush = CreateSolidBrush(ChildColor(x, y));
                    FillRect(Paint.hdc, &Cell, Brush);
                    DeleteObject(Brush);
                }
            }
            EndPaint(Window, &Paint);
            return 0;
    }
    return DefWindowProcW(Window, Message, wParam, lParam);
}

static HWND
CreateCover(VOID)
{
    return CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, COVER_CLASS, L"cover", WS_POPUP,
                           0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
}

static LRESULT CALLBACK
ControlProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
    PCOVER Cover = (PCOVER)GetWindowLongPtrW(Window, GWLP_USERDATA);
    const RECT *Place = (const RECT *)lParam;

    switch (Message)
    {
        case WM_COVER_CREATE:
            Cover->Window = CreateCover();
            return Cover->Window != NULL;

        case WM_COVER_PLACE:
            if (!Place)
                return ShowWindow(Cover->Window, SW_HIDE);
            SetWindowPos(Cover->Window, HWND_TOPMOST, Cover->Origin.x + Place->left, Cover->Origin.y + Place->top, Place->right - Place->left,
                         Place->bottom - Place->top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            if (wParam)
                UpdateWindow(Cover->Window);
            return TRUE;

        case WM_COVER_DESTROY:
            DestroyWindow(Cover->Window);
            Cover->Window = NULL;
            return TRUE;

        case WM_CLOSE:
            DestroyWindow(Window);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(Window, Message, wParam, lParam);
}

static DWORD WINAPI
CoverThread(PVOID Parameter)
{
    PCOVER Cover = Parameter;
    MSG Message;

    if (SetThreadDesktop(Cover->Desktop))
    {
        Cover->Control = CreateWindowExW(0, L"STATIC", NULL, WS_POPUP, 0, 0, 0, 0, NULL, NULL, NULL, NULL);
        SetWindowLongPtrW(Cover->Control, GWLP_USERDATA, (LONG_PTR)Cover);
        SetWindowLongPtrW(Cover->Control, GWLP_WNDPROC, (LONG_PTR)ControlProc);
        Cover->Window = CreateCover();
    }
    SetEvent(Cover->Ready);
    if (!Cover->Control)
        return 1;
    while (GetMessageW(&Message, NULL, 0, 0) > 0)
        DispatchMessageW(&Message);
    if (Cover->Window)
        DestroyWindow(Cover->Window);
    return 0;
}

static VOID
Pump(DWORD Milliseconds)
{
    DWORD Start = GetTickCount();
    MSG Message;

    do
    {
        while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Message);
        Sleep(5);
    } while (GetTickCount() - Start < Milliseconds);
}

/* Compares the whole parent with what it and its child paint. An edit control's caret is left out */
static VOID
CheckChild(PCSTR Desktop, PCSTR Step, int Index, HWND Parent, HWND Child, const RECT *Hidden)
{
    int x, y, WrongChild = 0, WrongParent = 0;
    BITMAPINFO Info = { { sizeof(BITMAPINFOHEADER), PARENT_SIZE, -PARENT_SIZE, 1, 32, BI_RGB } };
    COLORREF Color, Expected, Found = CLR_INVALID;
    POINT Point, First = { 0, 0 };
    HBITMAP Bitmap, Old;
    HDC Source, Memory;
    DWORD *Bits;
    BOOL Inside;
    RECT Place;

    GetWindowRect(Child, &Place);
    MapWindowPoints(NULL, Parent, (POINT *)&Place, 2);
    Source = GetDC(Parent);
    Memory = CreateCompatibleDC(Source);
    Bitmap = CreateDIBSection(Source, &Info, DIB_RGB_COLORS, (PVOID *)&Bits, NULL, 0);
    ok(Memory && Bitmap, "No bitmap\n");
    if (Memory && Bitmap)
    {
        Old = SelectObject(Memory, Bitmap);
        BitBlt(Memory, 0, 0, PARENT_SIZE, PARENT_SIZE, Source, 0, 0, SRCCOPY);
        GdiFlush();
        for (y = 0; y < PARENT_SIZE; ++y)
        {
            for (x = 0; x < PARENT_SIZE; ++x)
            {
                Point.x = x;
                Point.y = y;
                if (Hidden && PtInRect(Hidden, Point))
                    continue;
                Inside = PtInRect(&Place, Point);
                if (Inside && s_Edit && x < Place.left + 4)
                    continue;
                Expected = Inside ? ChildColor((x - Place.left) / 40 * 40, (y - Place.top) / 8 * 8) : COLOR_PARENT;
                Color = Bits[y * PARENT_SIZE + x];
                Color = RGB(GetBValue(Color), GetGValue(Color), GetRValue(Color));
                if (Color == Expected)
                    continue;
                if (WrongChild + WrongParent == 0)
                {
                    First = Point;
                    Found = Color;
                }
                if (Inside)
                    ++WrongChild;
                else
                    ++WrongParent;
            }
        }
        SelectObject(Memory, Old);
    }
    if (Bitmap)
        DeleteObject(Bitmap);
    if (Memory)
        DeleteDC(Memory);
    ReleaseDC(Parent, Source);
    ok(WrongChild + WrongParent == 0,
       "%s, %s %d: wrong pixels: %d in the child, %d in the parent, first at %ld,%ld is %#lx (child at %ld,%ld)\n",
       Desktop, Step, Index, WrongChild, WrongParent, First.x, First.y, Found, Place.left, Place.top);
}

static VOID
TestMoves(PCSTR Desktop, PCOVER Cover, HWND Parent, HWND Child)
{
    static const RECT Lower = { 0, 200, PARENT_SIZE, PARENT_SIZE };
    static const RECT Whole = { 0, 0, PARENT_SIZE, PARENT_SIZE };
    const RECT *Hidden;
    int Index, Order;
    RECT Place;

    /* As a sign-in screen does it when an on-screen keyboard comes and goes */
    for (Index = 0; Index < 8; ++Index)
    {
        SetWindowPos(Child, NULL, 100, 300, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        Pump(100);
        CheckChild(Desktop, "start", Index, Parent, Child, NULL);
        if (Index & 2)
        {
            SendMessageW(Cover->Control, WM_COVER_PLACE, TRUE, (LPARAM)&Whole);
            if (Index & 4)
                Pump(50);
        }
        SendMessageW(Cover->Control, WM_COVER_PLACE, TRUE, (LPARAM)&Lower);
        if (Index & 1)
            Pump(50);
        SetWindowPos(Child, NULL, 100, 60, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(Parent, NULL, FALSE);
        Pump(100);
        CheckChild(Desktop, "covered, moved up", Index, Parent, Child, &Lower);

        if (Index & 4)
            SendMessageW(Cover->Control, WM_COVER_DESTROY, 0, 0);
        else
            SendMessageW(Cover->Control, WM_COVER_PLACE, 0, 0);
        if (Index & 1)
            Pump(50);
        SetWindowPos(Child, NULL, 100, 300, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(Parent, NULL, FALSE);
        Pump(100);
        CheckChild(Desktop, "uncovered, moved down", Index, Parent, Child, NULL);
        if (Index & 4)
            SendMessageW(Cover->Control, WM_COVER_CREATE, 0, 0);
    }

    /* Any order of moves, covers and paints */
    s_Seed = 1;
    Hidden = NULL;
    for (Index = 0; Index < 30; ++Index)
    {
        for (Order = Random(4) + 2; Order > 0; --Order)
        {
            switch (Random(5))
            {
                case 0:
                case 1:
                    SetWindowPos(Child, NULL, Random(PARENT_SIZE - CHILD_WIDTH), Random(PARENT_SIZE - CHILD_HEIGHT), 0, 0,
                                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
                    break;

                case 2:
                    SetRect(&Place, Random(200), Random(300), 0, 0);
                    Place.right = Place.left + 100 + Random(100);
                    Place.bottom = Place.top + 50 + Random(50);
                    SendMessageW(Cover->Control, WM_COVER_PLACE, Random(2), (LPARAM)&Place);
                    Hidden = &Place;
                    break;

                case 3:
                    SendMessageW(Cover->Control, WM_COVER_PLACE, 0, 0);
                    Hidden = NULL;
                    break;

                case 4:
                    InvalidateRect(Parent, NULL, FALSE);
                    if (Random(2))
                        Pump(0);
                    break;
            }
        }
        Pump(60);
        CheckChild(Desktop, "random", Index, Parent, Child, Hidden);
    }
    SendMessageW(Cover->Control, WM_COVER_PLACE, 0, 0);
}

/* The display scale of the windows changes when composition starts */
static VOID
WaitForComposition(VOID)
{
    BOOL (WINAPI *Composited)(VOID) = (PVOID)GetProcAddress(GetModuleHandleW(L"user32.dll"), "IsThreadDesktopComposited");
    int Index;

    for (Index = 0; Composited && !Composited() && Index < 600; ++Index)
        Sleep(100);
    trace("The desktop is %scomposited after %d ms\n", Composited && Composited() ? "" : "not ", Index * 100);
}

static VOID
TestDesktop(PCSTR Name, HDESK Desktop, PCWSTR ClassName, int Left, int Top)
{
    COVER Cover = { Desktop, { Left, Top } };
    HWND Parent, Child;
    HANDLE Thread;

    s_Edit = !lstrcmpiW(ClassName, L"EDIT");
    Parent = CreateWindowExW(WS_EX_TOPMOST, PARENT_CLASS, L"parent", WS_POPUP | WS_CLIPCHILDREN | WS_VISIBLE, Left, Top,
                             PARENT_SIZE, PARENT_SIZE, NULL, NULL, GetModuleHandleW(NULL), NULL);
    Child = CreateWindowExW(0, ClassName, L"", WS_CHILD | WS_VISIBLE, 100, 300, CHILD_WIDTH, CHILD_HEIGHT, Parent, NULL,
                            GetModuleHandleW(NULL), NULL);
    ok(Parent && Child, "%s: no windows, error %lu\n", Name, GetLastError());
    Cover.Ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, CoverThread, &Cover, 0, NULL);
    WaitForSingleObject(Cover.Ready, 10000);
    ok(Cover.Control && Cover.Window, "%s: no covering window\n", Name);
    Pump(300);
    if (Parent && Child && Cover.Control && Cover.Window)
        TestMoves(Name, &Cover, Parent, Child);
    if (Cover.Control)
        SendMessageW(Cover.Control, WM_CLOSE, 0, 0);
    WaitForSingleObject(Thread, 10000);
    CloseHandle(Thread);
    CloseHandle(Cover.Ready);
    DestroyWindow(Parent);
}

static DWORD WINAPI
SecondDesktopThread(PVOID Parameter)
{
    HDESK Desktop = Parameter;

    if (!SetThreadDesktop(Desktop))
        return 1;
    TestDesktop("second desktop, own class", Desktop, CHILD_CLASS, 0, 0);
    TestDesktop("second desktop, parent's DC", Desktop, CHILD_CLASS_PARENTDC, 13, 11);
    TestDesktop("second desktop, edit", Desktop, L"EDIT", 0, 0);
    return 0;
}

START_TEST(MoveCoveredChild)
{
    WNDCLASSW Class = { 0 };
    HDESK Input, Second;
    HANDLE Thread;

    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpfnWndProc = ParentProc;
    Class.lpszClassName = PARENT_CLASS;
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed with %lu\n", GetLastError());
    Class.lpfnWndProc = ChildProc;
    Class.lpszClassName = CHILD_CLASS;
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed with %lu\n", GetLastError());
    Class.style = CS_PARENTDC;
    Class.lpszClassName = CHILD_CLASS_PARENTDC;
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed with %lu\n", GetLastError());
    Class.style = 0;
    Class.lpfnWndProc = DefWindowProcW;
    Class.lpszClassName = COVER_CLASS;
    Class.hbrBackground = CreateSolidBrush(COLOR_COVER);
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed with %lu\n", GetLastError());

    s_EditBrush = CreateSolidBrush(COLOR_EDIT);
    WaitForComposition();

    TestDesktop("first desktop, own class", GetThreadDesktop(GetCurrentThreadId()), CHILD_CLASS, 0, 0);
    TestDesktop("first desktop, parent's DC", GetThreadDesktop(GetCurrentThreadId()), CHILD_CLASS_PARENTDC, 13, 11);
    TestDesktop("first desktop, edit", GetThreadDesktop(GetCurrentThreadId()), L"EDIT", 0, 0);

    Input = OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP);
    Second = CreateDesktopW(L"MoveCoveredChild", NULL, NULL, 0, GENERIC_ALL, NULL);
    ok(Input && Second, "No second desktop, error %lu\n", GetLastError());
    if (Input && Second && SwitchDesktop(Second))
    {
        Thread = CreateThread(NULL, 0, SecondDesktopThread, Second, 0, NULL);
        ok(WaitForSingleObject(Thread, 120000) == WAIT_OBJECT_0, "The second desktop's thread did not end\n");
        CloseHandle(Thread);
        ok(SwitchDesktop(Input), "SwitchDesktop failed with %lu\n", GetLastError());
    }
    if (Second)
        CloseDesktop(Second);
    if (Input)
        CloseDesktop(Input);
}
