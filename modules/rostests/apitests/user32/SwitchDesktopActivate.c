/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Test window activation after switching between desktops
 * COPYRIGHT:   Copyright 2026 mikuta0407 <mikuta0407@mikuta0407.net>
 */

#include "precomp.h"

typedef struct _ACTIVATE_THREAD
{
    HDESK Desktop;
    HANDLE Request;
    HANDLE Done;
    HWND Window;
    HWND Foreground;
    HWND Active;
    BOOL Stop;
} ACTIVATE_THREAD, *PACTIVATE_THREAD;

static VOID
Pump(DWORD Milliseconds)
{
    DWORD Start = GetTickCount();
    MSG Message;

    do
    {
        while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&Message);
        Sleep(10);
    } while (GetTickCount() - Start < Milliseconds);
}

static DWORD WINAPI
ActivateThread(PVOID Parameter)
{
    PACTIVATE_THREAD Context = Parameter;
    DWORD Wait;

    if (!SetThreadDesktop(Context->Desktop))
    {
        SetEvent(Context->Done);
        return 1;
    }
    Context->Window = CreateWindowW(L"STATIC", L"SwitchDesktopActivate B", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                    10, 10, 200, 100, NULL, NULL, NULL, NULL);
    SetEvent(Context->Done);
    for (;;)
    {
        Wait = MsgWaitForMultipleObjects(1, &Context->Request, FALSE, INFINITE, QS_ALLINPUT);
        if (Wait != WAIT_OBJECT_0 && Wait != WAIT_OBJECT_0 + 1)
            break;
        if (Wait == WAIT_OBJECT_0)
        {
            if (Context->Stop)
                break;
            SetForegroundWindow(Context->Window);
            SetActiveWindow(Context->Window);
            Pump(200);
            Context->Foreground = GetForegroundWindow();
            Context->Active = GetActiveWindow();
            SetEvent(Context->Done);
        }
        Pump(0);
    }
    if (Context->Window)
        DestroyWindow(Context->Window);
    return 0;
}

typedef struct _SECURE_THREAD
{
    HDESK Desktop;
    HDESK Previous;
    HANDLE Request;
    HANDLE Done;
    BOOL ReleaseKeys;
    BOOL Hide;
    BOOL Stop;
    HWND Foreground;
    HWND Window;
} SECURE_THREAD, *PSECURE_THREAD;

/* As Winlogon shows its dialog for Ctrl+Alt+Del and goes back */
static DWORD WINAPI
SecureThread(PVOID Parameter)
{
    PSECURE_THREAD Context = Parameter;

    if (!SetThreadDesktop(Context->Desktop))
        return 1;
    while (WaitForSingleObject(Context->Request, 30000) == WAIT_OBJECT_0 && !Context->Stop)
    {
        SwitchDesktop(Context->Desktop);
        Context->Window = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", L"SwitchDesktopActivate secure", WS_POPUP | WS_VISIBLE,
                                          0, 0, 300, 200, NULL, NULL, NULL, NULL);
        SetForegroundWindow(Context->Window);
        SetFocus(Context->Window);
        Pump(200);
        Context->Foreground = GetForegroundWindow();
        if (Context->ReleaseKeys)
        {
            keybd_event(VK_MENU, 0x38, KEYEVENTF_KEYUP, 0);
            keybd_event(VK_CONTROL, 0x1D, KEYEVENTF_KEYUP, 0);
            Pump(50);
        }
        if (Context->Hide)
            ShowWindow(Context->Window, SW_HIDE);
        DestroyWindow(Context->Window);
        SwitchDesktop(Context->Previous);
        SetEvent(Context->Done);
    }
    return 0;
}

static UINT s_KeyMessage;
static WPARAM s_Char;

static LRESULT CALLBACK
KeyProc(HWND Window, UINT Message, WPARAM wParam, LPARAM lParam)
{
    if ((Message == WM_KEYDOWN || Message == WM_SYSKEYDOWN) && wParam == 'A')
        s_KeyMessage = Message;
    if (Message == WM_CHAR)
        s_Char = wParam;
    return DefWindowProcW(Window, Message, wParam, lParam);
}

static VOID
PumpTranslated(DWORD Milliseconds)
{
    DWORD Start = GetTickCount();
    MSG Message;

    do
    {
        while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }
        Sleep(10);
    } while (GetTickCount() - Start < Milliseconds);
}

static VOID
TestSecureDesktop(HDESK InputDesktop, HDESK Desktop)
{
    SECURE_THREAD Context = { Desktop, InputDesktop };
    WNDCLASSW Class = { 0 };
    HWND Window, Child;
    BYTE Keys[256];
    HANDLE Thread;
    int Index;

    Class.lpfnWndProc = KeyProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"SwitchDesktopActivateKeys";
    ok(RegisterClassW(&Class) != 0, "RegisterClassW failed with %lu\n", GetLastError());
    Window = CreateWindowW(Class.lpszClassName, L"SwitchDesktopActivate C", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           10, 10, 300, 200, NULL, NULL, Class.hInstance, NULL);
    Child = CreateWindowW(Class.lpszClassName, L"", WS_CHILD | WS_VISIBLE, 0, 0, 100, 50, Window, NULL, Class.hInstance, NULL);
    ok(Window && Child, "CreateWindowW failed with %lu\n", GetLastError());
    Context.Request = CreateEventW(NULL, FALSE, FALSE, NULL);
    Context.Done = CreateEventW(NULL, FALSE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, SecureThread, &Context, 0, NULL);

    for (Index = 0; Index < 6; ++Index)
    {
        SetForegroundWindow(Window);
        SetFocus(Child);
        Pump(200);
        ok(GetForegroundWindow() == Window, "%d: before: foreground %p, expected %p\n", Index, GetForegroundWindow(), Window);
        ok(GetFocus() == Child, "%d: before: focus %p, expected %p\n", Index, GetFocus(), Child);

        Context.ReleaseKeys = (Index & 1) != 0;
        Context.Hide = (Index & 2) != 0;
        if (Context.ReleaseKeys)
        {
            keybd_event(VK_CONTROL, 0x1D, 0, 0);
            keybd_event(VK_MENU, 0x38, 0, 0);
            if (Index < 4)
                Pump(50);
        }
        SetEvent(Context.Request);
        /* The program is busy meanwhile and gets the keys only when its desktop is back */
        if (Index >= 4)
            Sleep(1000);
        while (MsgWaitForMultipleObjects(1, &Context.Done, FALSE, 10000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
            Pump(0);
        ok(Context.Foreground == Context.Window, "%d: other desktop: foreground %p, expected %p\n", Index,
           Context.Foreground, Context.Window);
        PumpTranslated(300);

        ok(GetForegroundWindow() == Window, "%d: after: foreground %p, expected %p\n", Index, GetForegroundWindow(), Window);
        ok(GetActiveWindow() == Window, "%d: after: active %p, expected %p\n", Index, GetActiveWindow(), Window);
        ok(GetFocus() == Child, "%d: after: focus %p, expected %p\n", Index, GetFocus(), Child);
        /* GetKeyState refreshes the state of the keys, therefore it comes last */
        ok(GetKeyboardState(Keys), "%d: GetKeyboardState failed with %lu\n", Index, GetLastError());
        ok(!(Keys[VK_CONTROL] & 0x80), "%d: Ctrl is still down\n", Index);
        ok(!(Keys[VK_MENU] & 0x80), "%d: Alt is still down\n", Index);

        s_KeyMessage = 0;
        s_Char = 0;
        keybd_event('A', 0x1E, 0, 0);
        keybd_event('A', 0x1E, KEYEVENTF_KEYUP, 0);
        PumpTranslated(200);
        ok(s_KeyMessage == WM_KEYDOWN, "%d: the key came as message %#x\n", Index, s_KeyMessage);
        ok(s_Char == 'a' || s_Char == 'A', "%d: the key came as character %#x\n", Index, (UINT)s_Char);
        ok(GetKeyState(VK_CONTROL) >= 0, "%d: Ctrl is down for GetKeyState\n", Index);
        ok(GetKeyState(VK_MENU) >= 0, "%d: Alt is down for GetKeyState\n", Index);
    }

    Context.Stop = TRUE;
    SetEvent(Context.Request);
    WaitForSingleObject(Thread, 5000);
    CloseHandle(Thread);
    CloseHandle(Context.Request);
    CloseHandle(Context.Done);
    DestroyWindow(Window);
    UnregisterClassW(Class.lpszClassName, Class.hInstance);
}

START_TEST(SwitchDesktopActivate)
{
    ACTIVATE_THREAD Context = { 0 };
    HDESK InputDesktop;
    HANDLE Thread;
    HWND Window;

    InputDesktop = OpenInputDesktop(0, FALSE, DESKTOP_SWITCHDESKTOP);
    ok(InputDesktop != NULL, "OpenInputDesktop failed with %lu\n", GetLastError());
    Context.Desktop = CreateDesktopW(L"SwitchDesktopActivate", NULL, NULL, 0, GENERIC_ALL, NULL);
    ok(Context.Desktop != NULL, "CreateDesktopW failed with %lu\n", GetLastError());
    if (!InputDesktop || !Context.Desktop)
        return;

    Window = CreateWindowW(L"STATIC", L"SwitchDesktopActivate A", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                           10, 10, 200, 100, NULL, NULL, NULL, NULL);
    ok(Window != NULL, "CreateWindowW failed with %lu\n", GetLastError());
    SetForegroundWindow(Window);
    Pump(300);
    ok(GetForegroundWindow() == Window, "Foreground %p, expected %p\n", GetForegroundWindow(), Window);

    Context.Request = CreateEventW(NULL, FALSE, FALSE, NULL);
    Context.Done = CreateEventW(NULL, FALSE, FALSE, NULL);
    Thread = CreateThread(NULL, 0, ActivateThread, &Context, 0, NULL);
    WaitForSingleObject(Context.Done, 5000);
    ok(Context.Window != NULL, "No window on the second desktop\n");

    ok(SwitchDesktop(Context.Desktop), "SwitchDesktop failed with %lu\n", GetLastError());
    SetEvent(Context.Request);
    WaitForSingleObject(Context.Done, 5000);
    ok(Context.Foreground == Context.Window, "Second desktop: foreground %p, expected %p\n",
       Context.Foreground, Context.Window);
    ok(Context.Active == Context.Window, "Second desktop: active %p, expected %p\n", Context.Active, Context.Window);

    ok(SwitchDesktop(InputDesktop), "SwitchDesktop back failed with %lu\n", GetLastError());
    Pump(300);
    ok(GetForegroundWindow() == Window, "After switching back: foreground %p, expected %p\n",
       GetForegroundWindow(), Window);
    ok(SetActiveWindow(Window) == Window, "SetActiveWindow did not return %p\n", Window);
    ok(GetActiveWindow() == Window, "Active %p, expected %p\n", GetActiveWindow(), Window);
    ok(GetForegroundWindow() == Window, "After SetActiveWindow: foreground %p, expected %p\n",
       GetForegroundWindow(), Window);

    Context.Stop = TRUE;
    SetEvent(Context.Request);
    WaitForSingleObject(Thread, 5000);
    CloseHandle(Thread);
    CloseHandle(Context.Request);
    CloseHandle(Context.Done);
    DestroyWindow(Window);
    TestSecureDesktop(InputDesktop, Context.Desktop);
    SwitchDesktop(InputDesktop);
    CloseDesktop(Context.Desktop);
    CloseDesktop(InputDesktop);
}
