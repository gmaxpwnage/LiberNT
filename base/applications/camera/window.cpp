/*
 * PROJECT:     LiberNT Camera
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Window with the picture and the controls
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <shellframe.h>
#include <wchar.h>

extern "C"
{
#include "capture.h"
#include "layout.h"
}

using namespace ShellFrame;

#define ID_FLASH        3000
#define ID_PHOTO        3001
#define ID_FOCUS        3004
#define ID_FOCUS_MODE   3005
#define ID_MESSAGE      3006
#define ID_SETTINGS     3007
#define ID_CAMERA       3008
#define ID_FOCUS_TEXT   3009
#define TIMER_MESSAGE   1
#define MESSAGE_MS      2500
#define LIGHT_CLASS     L"LiberNTCameraLight"
/* All of these are in 96ths of an inch */
#define WINDOW_WIDTH    900
#define WINDOW_HEIGHT   620
#define CAPTION         32
#define MARKER_WIDTH    2
#define THUMB           20

/* The surroundings of a picture are black in every theme, as in the Camera app of Windows */
struct COLORS
{
    COLORREF Back;
    COLORREF Ink;
    COLORREF Weak;
    COLORREF Track;
    COLORREF Accent;
    COLORREF Card;
};

class CameraWindow : public FrameWindow
{
public:
    void Show();

protected:
    LRESULT HandleMessage(UINT Message, WPARAM WParam, LPARAM LParam) override;
    void OnCreate() override;
    void OnLayout(const RECT &Client) override;
    void OnPaint(Canvas &Surface, const RECT &Client) override;
    void OnThemeChanged() override;
    int CaptionHeight() const override { return ClientCaption() ? m_Theme.Scale(CAPTION) : 0; }

private:
    HWND Control(int Id) const { return GetDlgItem(m_hwnd, Id); }
    int S(int Value) const { return m_Theme.Scale(Value); }
    COLORS Colors() const;
    void AddControl(LPCWSTR Class, int Id, UINT Text, DWORD Style);
    void ShowPart(int Id, const RECT &Place, BOOL Visible);
    void Arrange();
    void ReadOrientation();
    void ShowTip(int Id, LPCWSTR Text);
    void ShowFlash();
    void ShowFocus();
    void Say(LPCWSTR Text);
    void SayPhoto(BOOL Saved);
    void SayControl(int Id);
    void ShowLight(BOOL On);
    void ChooseFormat();
    void ChangeCamera();
    LONG AskMenu(HMENU Menu, int Id);
    void OnButton(int Id);
    void PaintButton(const DRAWITEMSTRUCT *Item);
    void PaintSlider(HWND Slider, HDC Dc);
    void PaintMessage(const DRAWITEMSTRUCT *Item);

    BOOL m_Created = FALSE;
    BOOL m_AsksCamera = FALSE;
    HWND m_Tips = NULL;
    HWND m_Light = NULL;
    CAMERA_PLACES m_Places = {};
};

static CameraWindow Frame;
static HWND HotButton;

static
LRESULT
CALLBACK
ButtonProcedure(
    _In_ HWND Handle,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam,
    _In_ UINT_PTR Id,
    _In_ DWORD_PTR Context)
{
    TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, Handle, 0 };

    UNREFERENCED_PARAMETER(Context);
    switch (Message)
    {
        case WM_MOUSEMOVE:
            if (HotButton != Handle)
            {
                HotButton = Handle;
                InvalidateRect(Handle, NULL, FALSE);
                TrackMouseEvent(&Track);
            }
            break;

        case WM_MOUSELEAVE:
            if (HotButton == Handle)
                HotButton = NULL;
            InvalidateRect(Handle, NULL, FALSE);
            break;

        case WM_NCDESTROY:
            RemoveWindowSubclass(Handle, ButtonProcedure, Id);
            break;
    }
    return DefSubclassProc(Handle, Message, WParam, LParam);
}

COLORS
CameraWindow::Colors() const
{
    const Palette &c = m_Theme.Colors();

    if (m_Theme.IsHighContrast())
        return { c.Window, c.Text, c.TextDisabled, c.Text, c.Accent, c.Window };
    return { RGB(0, 0, 0), RGB(255, 255, 255), RGB(0x78, 0x78, 0x78), RGB(0x8B, 0x8B, 0x8B), AccentFromPalette(TRUE), RGB(0x2C, 0x2C, 0x2C) };
}

void
CameraWindow::AddControl(LPCWSTR Class, int Id, UINT Text, DWORD Style)
{
    HINSTANCE Instance = GetModuleHandleW(NULL);
    WCHAR Name[64] = L"";
    HWND Handle;

    if (Text)
        LoadStringW(Instance, Text, Name, ARRAYSIZE(Name));
    Handle = CreateWindowExW(0, Class, Name, WS_CHILD | Style, 0, 0, 0, 0, m_hwnd, (HMENU)(INT_PTR)Id, Instance, NULL);
    if (Handle && (Style & (BS_OWNERDRAW | WS_TABSTOP)) == (BS_OWNERDRAW | WS_TABSTOP))
        SetWindowSubclass(Handle, ButtonProcedure, Id, 0);
}

void
CameraWindow::OnCreate()
{
    static const int Buttons[] = { ID_SETTINGS, ID_FLASH, ID_PHOTO, ID_FOCUS_MODE, ID_CAMERA };
    static const UINT Names[] = { IDS_FORMAT, IDS_FLASH_FIRST, IDS_PHOTO, IDS_FOCUS_AUTO, IDS_CAMERA };
    const DWORD Slider = WS_TABSTOP | TBS_HORZ | TBS_NOTICKS | TBS_BOTH | TBS_FIXEDLENGTH;
    HINSTANCE Instance = GetModuleHandleW(NULL);
    WCHAR Text[64];
    TOOLINFOW Tip = { sizeof(Tip) };
    int Index;

    m_Tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, m_hwnd, NULL, Instance, NULL);
    for (Index = 0; Index < (int)ARRAYSIZE(Buttons); Index++)
    {
        AddControl(L"BUTTON", Buttons[Index], Names[Index], WS_TABSTOP | BS_OWNERDRAW);
        GetWindowTextW(Control(Buttons[Index]), Text, ARRAYSIZE(Text));
        Tip.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        Tip.hwnd = m_hwnd;
        Tip.uId = (UINT_PTR)Control(Buttons[Index]);
        Tip.lpszText = Text;
        SendMessageW(m_Tips, TTM_ADDTOOLW, 0, (LPARAM)&Tip);
    }
    EnableWindow(Control(ID_PHOTO), FALSE);
    EnableWindow(Control(ID_SETTINGS), FALSE);
    AddControl(L"STATIC", ID_FOCUS_TEXT, 0, SS_CENTERIMAGE);
    AddControl(TRACKBAR_CLASSW, ID_FOCUS, 0, Slider);
    AddControl(L"STATIC", ID_MESSAGE, 0, SS_OWNERDRAW);
    m_Light = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, LIGHT_CLASS, L"", WS_POPUP, 0, 0, 0, 0, m_hwnd, NULL, Instance, NULL);
    m_Created = TRUE;
    SendMessageW(m_hwnd, WM_CHANGEUISTATE, UIS_INITIALIZE, 0);
    ShowFlash();
    OnThemeChanged();
}

void
CameraWindow::OnThemeChanged()
{
    static const int Texts[] = { ID_FOCUS_TEXT, ID_MESSAGE };

    if (!m_Created)
        return;
    for (int Id : Texts)
        SendMessageW(Control(Id), WM_SETFONT, (WPARAM)m_Theme.Font(TextStyle::Body), FALSE);
    ShowWindow(Control(ID_MESSAGE), SW_HIDE);
    Arrange();
    RedrawWindow(m_hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void
CameraWindow::OnLayout(const RECT &Client)
{
    UNREFERENCED_PARAMETER(Client);
    if (m_Created)
        Arrange();
}

void
CameraWindow::ShowPart(int Id, const RECT &Place, BOOL Visible)
{
    if (Visible)
        SetWindowPos(Control(Id), NULL, Place.left, Place.top, Place.right - Place.left, Place.bottom - Place.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    ShowWindow(Control(Id), Visible ? SW_SHOWNA : SW_HIDE);
}

void
CameraWindow::ReadOrientation()
{
    MONITORINFOEXW Monitor = {};
    DEVMODEW Mode = {};

    Monitor.cbSize = sizeof(Monitor);
    Mode.dmSize = sizeof(Mode);
    if (GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), (MONITORINFO *)&Monitor) &&
        EnumDisplaySettingsW(Monitor.szDevice, ENUM_CURRENT_SETTINGS, &Mode))
    {
        CaptureSetOrientation((Mode.dmFields & DM_DISPLAYORIENTATION) ? Mode.dmDisplayOrientation : DMDO_DEFAULT);
    }
}

void
CameraWindow::Arrange()
{
    CAMERA_VIEW View = {};
    CAPTURE_FOCUS Focus;
    BOOL CanFocus = CaptureFocus(&Focus);
    RECT Client, Message;
    WCHAR Name[8];

    GetClientRect(m_hwnd, &Client);
    View.Width = Client.right;
    View.Height = Client.bottom;
    View.Caption = CaptionHeight();
    View.Dpi = m_Theme.Dpi();
    View.Focus = CanFocus && Focus.Mode == FocusManual;
    CameraArrange(&View, &m_Places);
    CaptureSetArea(&m_Places.Picture);
    ReadOrientation();
    ShowPart(ID_SETTINGS, m_Places.Settings, TRUE);
    ShowPart(ID_FLASH, m_Places.Flash, TRUE);
    ShowPart(ID_PHOTO, m_Places.Photo, TRUE);
    ShowPart(ID_FOCUS_MODE, m_Places.FocusMode, CanFocus);
    ShowPart(ID_CAMERA, m_Places.Camera, CaptureCameraName(1, Name, ARRAYSIZE(Name)));
    SendMessageW(Control(ID_FOCUS), TBM_SETTHUMBLENGTH, S(THUMB), 0);
    ShowPart(ID_FOCUS_TEXT, m_Places.FocusText, View.Focus);
    ShowPart(ID_FOCUS, m_Places.Focus, View.Focus);
    if (IsWindowVisible(Control(ID_MESSAGE)))
    {
        GetClientRect(Control(ID_MESSAGE), &Message);
        SetWindowPos(Control(ID_MESSAGE), HWND_TOP, (m_Places.Picture.left + m_Places.Picture.right - Message.right) / 2,
                     m_Places.Picture.bottom - Message.bottom - S(16), 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    }
    Invalidate();
}

void
CameraWindow::ShowTip(int Id, LPCWSTR Text)
{
    TOOLINFOW Tip = { sizeof(Tip) };

    SetWindowTextW(Control(Id), Text);
    Tip.hwnd = m_hwnd;
    Tip.uId = (UINT_PTR)Control(Id);
    Tip.lpszText = (LPWSTR)Text;
    SendMessageW(m_Tips, TTM_UPDATETIPTEXTW, 0, (LPARAM)&Tip);
}

void
CameraWindow::ShowFlash()
{
    WCHAR Text[64] = L"";

    LoadStringW(GetModuleHandleW(NULL), IDS_FLASH_FIRST + CaptureFlashMode(), Text, ARRAYSIZE(Text));
    ShowTip(ID_FLASH, Text);
    InvalidateRect(Control(ID_FLASH), NULL, FALSE);
}

void
CameraWindow::ShowFocus()
{
    HWND Slider = Control(ID_FOCUS);
    WCHAR Text[64] = L"", Before[64];
    CAPTURE_FOCUS Focus;

    CaptureFocus(&Focus);
    LoadStringW(GetModuleHandleW(NULL), IDS_FOCUS_AUTO + Focus.Mode, Text, ARRAYSIZE(Text));
    GetWindowTextW(Control(ID_FOCUS_MODE), Before, ARRAYSIZE(Before));
    if (wcscmp(Text, Before))
    {
        ShowTip(ID_FOCUS_MODE, Text);
        InvalidateRect(Control(ID_FOCUS_MODE), NULL, FALSE);
    }
    SetWindowTextW(Control(ID_FOCUS_TEXT), Text);
    SendMessageW(Slider, TBM_SETRANGEMIN, FALSE, Focus.Minimum);
    SendMessageW(Slider, TBM_SETRANGEMAX, FALSE, Focus.Maximum);
    SendMessageW(Slider, TBM_SETPAGESIZE, 0, max((Focus.Maximum - Focus.Minimum) / 20, 1));
    SendMessageW(Slider, TBM_SETPOS, TRUE, Focus.Value);
}

/* A window of its own, so that the pictures below it do not make it flicker */
void
CameraWindow::Say(LPCWSTR Text)
{
    HWND Message = Control(ID_MESSAGE);
    HDC Dc = GetDC(m_hwnd);
    HGDIOBJ Old = SelectObject(Dc, m_Theme.Font(TextStyle::Body));
    RECT Place = {};
    int Width, Height;

    DrawTextW(Dc, Text, -1, &Place, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(Dc, Old);
    ReleaseDC(m_hwnd, Dc);
    Width = min(Place.right + S(32), max(m_Places.Picture.right - m_Places.Picture.left - S(16), 1L));
    Height = S(36);
    SetWindowTextW(Message, Text);
    SetWindowRgn(Message, CreateRoundRectRgn(0, 0, Width + 1, Height + 1, S(8), S(8)), FALSE);
    SetWindowPos(Message, HWND_TOP, (m_Places.Picture.left + m_Places.Picture.right - Width) / 2, m_Places.Picture.bottom - Height - S(16),
                 Width, Height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(Message, NULL, FALSE);
    SetTimer(m_hwnd, TIMER_MESSAGE, MESSAGE_MS, NULL);
}

void
CameraWindow::SayPhoto(BOOL Saved)
{
    WCHAR Format[64] = L"", Name[64], Text[128];

    LoadStringW(GetModuleHandleW(NULL), Saved ? IDS_SAVED : IDS_NOT_SAVED, Format, ARRAYSIZE(Format));
    CapturePhotoName(Name, ARRAYSIZE(Name));
    if (Saved)
        _snwprintf(Text, ARRAYSIZE(Text), Format, Name);
    else
        lstrcpynW(Text, Format, ARRAYSIZE(Text));
    Text[ARRAYSIZE(Text) - 1] = 0;
    Say(Text);
}

void
CameraWindow::SayControl(int Id)
{
    WCHAR Text[64];

    GetWindowTextW(Control(Id), Text, ARRAYSIZE(Text));
    Say(Text);
}

void
CameraWindow::ShowLight(BOOL On)
{
    MONITORINFO Monitor = { sizeof(Monitor) };

    if (!On)
    {
        ShowWindow(m_Light, SW_HIDE);
        return;
    }
    GetMonitorInfoW(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &Monitor);
    SetWindowPos(m_Light, HWND_TOPMOST, Monitor.rcMonitor.left, Monitor.rcMonitor.top, Monitor.rcMonitor.right - Monitor.rcMonitor.left,
                 Monitor.rcMonitor.bottom - Monitor.rcMonitor.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateWindow(m_Light);
}

/* Returns the number of the item, or -1. The identifiers of the items start with 1. */
LONG
CameraWindow::AskMenu(HMENU Menu, int Id)
{
    RECT Button;
    UINT Chosen;

    GetWindowRect(Control(Id), &Button);
    Chosen = TrackPopupMenuEx(Menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_BOTTOMALIGN | (m_Places.Wide ? TPM_RIGHTALIGN : TPM_LEFTALIGN),
                              m_Places.Wide ? Button.right : Button.left, Button.top, m_hwnd, NULL);
    DestroyMenu(Menu);
    return (LONG)Chosen - 1;
}

void
CameraWindow::ChooseFormat()
{
    HMENU Menu = CreatePopupMenu();
    WCHAR Name[96];
    LONG Index;

    for (Index = 0; CaptureFormatName(Index, Name, ARRAYSIZE(Name)); Index++)
        AppendMenuW(Menu, MF_STRING, Index + 1, Name);
    if (Index)
        CheckMenuRadioItem(Menu, 1, Index, CaptureCurrentFormat() + 1, MF_BYCOMMAND);
    Index = AskMenu(Menu, ID_SETTINGS);
    if (Index >= 0)
        CaptureChooseFormat(Index);
}

void
CameraWindow::ChangeCamera()
{
    WCHAR Name[128];
    HMENU Menu;
    LONG Index;

    if (!CaptureCameraName(2, Name, ARRAYSIZE(Name)))
    {
        CaptureChooseCamera(!CaptureCurrentCamera());
        return;
    }
    Menu = CreatePopupMenu();
    for (Index = 0; CaptureCameraName(Index, Name, ARRAYSIZE(Name)); Index++)
        AppendMenuW(Menu, MF_STRING, Index + 1, Name);
    CheckMenuRadioItem(Menu, 1, Index, CaptureCurrentCamera() + 1, MF_BYCOMMAND);
    m_AsksCamera = TRUE;
    Index = AskMenu(Menu, ID_CAMERA);
    m_AsksCamera = FALSE;
    if (Index >= 0)
        CaptureChooseCamera(Index);
}

void
CameraWindow::OnButton(int Id)
{
    CAPTURE_FOCUS Focus;

    switch (Id)
    {
        case ID_FLASH:
            CaptureChooseFlash((FLASH_MODE)((CaptureFlashMode() + 1) % FlashModeCount));
            ShowFlash();
            SayControl(Id);
            break;

        case ID_FOCUS_MODE:
            CaptureFocus(&Focus);
            CaptureChooseFocus(Focus.Mode == FocusAuto ? FocusManual : FocusAuto, NULL);
            ShowFocus();
            Arrange();
            SayControl(Id);
            break;

        case ID_PHOTO:
            EnableWindow(Control(Id), FALSE);
            CaptureRequestPhoto(TRUE);
            break;

        case ID_SETTINGS:
            ChooseFormat();
            break;

        case ID_CAMERA:
            ChangeCamera();
            break;
    }
}

void
CameraWindow::PaintButton(const DRAWITEMSTRUCT *Item)
{
    static const LPCWSTR Flashes[] = { L"flash_off_20_regular", L"flash_20_regular", L"flash_auto_20_regular" };
    COLORS c = Colors();
    BOOL Pressed = (Item->itemState & ODS_SELECTED) != 0, Disabled = (Item->itemState & ODS_DISABLED) != 0, Hot = Item->hwndItem == HotButton;
    COLORREF Ink = Disabled ? c.Weak : c.Ink;
    RECT Box = Item->rcItem, Part;
    CAPTURE_FOCUS Focus;
    LPCWSTR Icon;
    Canvas Surface(Item->hDC, Item->rcItem);

    Surface.Fill(Box, c.Back);
    if (Item->CtlID == ID_PHOTO)
    {
        Surface.FillEllipse(Box, Ink);
        Part = Box;
        InflateRect(&Part, -S(4), -S(4));
        Surface.FillEllipse(Part, c.Back);
        InflateRect(&Part, -S(Pressed ? 6 : 3), -S(Pressed ? 6 : 3));
        Surface.FillEllipse(Part, Ink);
        if (Hot && !Disabled && !Pressed)
            Surface.GlassFill(Part, (Part.right - Part.left) / 2.0f, c.Back, 0x20);
    }
    else
    {
        if ((Hot || Pressed) && !Disabled)
            Surface.GlassFill(Box, (float)S(4), c.Ink, Pressed ? 0x38 : 0x24);
        Icon = L"settings_20_regular";
        if (Item->CtlID == ID_FLASH)
            Icon = Flashes[CaptureFlashMode()];
        else if (Item->CtlID == ID_CAMERA)
            Icon = L"camera_switch_20_regular";
        else if (Item->CtlID == ID_FOCUS_MODE)
        {
            Icon = L"target_20_regular";
            if (CaptureFocus(&Focus) && Focus.Mode != FocusAuto)
                Ink = c.Accent;
        }
        SetRect(&Part, 0, 0, S(24), S(24));
        OffsetRect(&Part, (Box.left + Box.right - Part.right) / 2, (Box.top + Box.bottom - Part.bottom) / 2);
        Surface.Icon(Icon, Part, Ink);
    }
    if ((Item->itemState & ODS_FOCUS) && !(Item->itemState & ODS_NOFOCUSRECT))
        Surface.FrameRound(Box, Item->CtlID == ID_PHOTO ? 0.0f : (float)S(4), c.Accent, (float)S(2));
}

void
CameraWindow::PaintSlider(HWND Slider, HDC Dc)
{
    COLORS c = Colors();
    RECT Client, Channel, Thumb, Part;
    int Middle, Center;

    GetClientRect(Slider, &Client);
    SendMessageW(Slider, TBM_GETCHANNELRECT, 0, (LPARAM)&Channel);
    SendMessageW(Slider, TBM_GETTHUMBRECT, 0, (LPARAM)&Thumb);
    Canvas Surface(Dc, Client);

    Surface.Fill(Client, c.Back);
    Middle = Client.bottom / 2;
    Center = (Thumb.left + Thumb.right) / 2;
    SetRect(&Part, Channel.left, Middle - S(2), Channel.right, Middle - S(2) + S(4));
    Surface.FillRound(Part, (float)S(2), c.Track);
    Part.right = max(Center, (int)Part.left);
    Surface.FillRound(Part, (float)S(2), c.Accent);
    SetRect(&Part, Center - S(THUMB) / 2, Middle - S(THUMB) / 2, Center + S(THUMB) / 2, Middle + S(THUMB) / 2);
    OffsetRect(&Part, max(0L, -Part.left) - max(0L, Part.right - Client.right), 0);
    Surface.FillEllipse(Part, m_Theme.IsHighContrast() ? c.Ink : RGB(0x45, 0x45, 0x45));
    InflateRect(&Part, -S(5), -S(5));
    Surface.FillEllipse(Part, c.Accent);
    if (GetFocus() == Slider && !(SendMessageW(m_hwnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS))
        Surface.FrameRound(Client, (float)S(4), c.Ink, (float)max(S(1), 1));
}

void
CameraWindow::PaintMessage(const DRAWITEMSTRUCT *Item)
{
    COLORS c = Colors();
    WCHAR Text[128];
    Canvas Surface(Item->hDC, Item->rcItem);

    GetWindowTextW(Item->hwndItem, Text, ARRAYSIZE(Text));
    Surface.Fill(Item->rcItem, c.Card);
    if (m_Theme.IsHighContrast())
        Surface.FrameRound(Item->rcItem, (float)S(4), c.Ink, (float)max(S(1), 1));
    Surface.Text(Text, Item->rcItem, m_Theme.Font(TextStyle::Body), c.Ink, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
}

void
CameraWindow::OnPaint(Canvas &Surface, const RECT &Client)
{
    COLORS c = Colors();
    RECT Caption = { 0, 0, Client.right, CaptionHeight() }, Name = { S(16), 0, Client.right, CaptionHeight() }, Part = m_Places.Picture;
    HBRUSH Back = CreateSolidBrush(c.Back);
    WCHAR Text[160] = L"";
    UINT Status = CaptureStatus();

    Surface.Fill(Client, c.Back);
    if (Caption.bottom)
    {
        GetWindowTextW(m_hwnd, Text, ARRAYSIZE(Text));
        Surface.Fill(Caption, Glass(GlassTone::Clear));
        Surface.Text(Text, Name, GlassFont(TextStyle::Caption), IsActive() ? Glass(GlassTone::Text) : Glass(GlassTone::TextSecondary),
                     DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    }
    if (!Status)
    {
        GdiFlush();
        CapturePaint(Surface.Dc(), Back, max(S(MARKER_WIDTH), 1));
    }
    else
    {
        RECT Icon = { 0, 0, S(48), S(48) };

        LoadStringW(GetModuleHandleW(NULL), Status, Text, ARRAYSIZE(Text));
        OffsetRect(&Icon, (Part.left + Part.right) / 2 - S(24), (Part.top + Part.bottom) / 2 - S(52));
        Surface.Icon(L"camera_20_regular", Icon, c.Weak);
        Part.top = Icon.bottom + S(12);
        InflateRect(&Part, -S(16), 0);
        Surface.Text(Text, Part, m_Theme.Font(TextStyle::Body), c.Ink, DT_WORDBREAK | DT_CENTER | DT_TOP | DT_NOPREFIX);
    }
    DeleteObject(Back);
}

LRESULT
CameraWindow::HandleMessage(UINT Message, WPARAM WParam, LPARAM LParam)
{
    switch (Message)
    {
        case WM_APP_FORMATS:
            CaptureRunning();
            ShowFocus();
            Arrange();
            EnableWindow(Control(ID_PHOTO), TRUE);
            EnableWindow(Control(ID_SETTINGS), TRUE);
            return 0;

        case WM_APP_PHOTO:
            SayPhoto((BOOL)WParam);
            EnableWindow(Control(ID_PHOTO), CaptureStatus() == 0);
            return 0;

        case WM_APP_FOCUS:
            ShowFocus();
            return 0;

        case WM_APP_LIGHT:
            ShowLight((BOOL)WParam);
            return 0;

        case WM_APP_CAMERAS:
            /* Its items are places in the list as it was */
            if (m_AsksCamera)
                EndMenu();
            Arrange();
            return 0;

        case WM_APP_STATUS:
            /* No photo of a camera that comes back later */
            CaptureRequestPhoto(FALSE);
            EnableWindow(Control(ID_PHOTO), FALSE);
            EnableWindow(Control(ID_SETTINGS), FALSE);
            Arrange();
            return 0;

        case WM_COMMAND:
            if (HIWORD(WParam) == BN_CLICKED && LParam)
            {
                OnButton(LOWORD(WParam));
                return 0;
            }
            break;

        case WM_LBUTTONDOWN:
        {
            POINT Point = { GET_X_LPARAM(LParam), GET_Y_LPARAM(LParam) };

            if (CaptureFocusAt(Point))
            {
                ShowFocus();
                Arrange();
            }
            return 0;
        }

        case WM_HSCROLL:
            if ((HWND)LParam == Control(ID_FOCUS))
            {
                LONG Value = (LONG)SendMessageW((HWND)LParam, TBM_GETPOS, 0, 0);
                BOOL Shown = IsWindowVisible((HWND)LParam);

                CaptureChooseFocus(FocusManual, &Value);
                ShowFocus();
                if (!Shown)
                    Arrange();
                return 0;
            }
            break;

        case WM_NOTIFY:
        {
            const NMCUSTOMDRAW *Draw = (const NMCUSTOMDRAW *)LParam;

            if (Draw->hdr.code != NM_CUSTOMDRAW || Draw->hdr.idFrom != ID_FOCUS)
                break;
            if (Draw->dwDrawStage != CDDS_PREPAINT)
                return CDRF_DODEFAULT;
            PaintSlider(Draw->hdr.hwndFrom, Draw->hdc);
            return CDRF_SKIPDEFAULT;
        }

        case WM_DRAWITEM:
            if (WParam == ID_MESSAGE)
                PaintMessage((const DRAWITEMSTRUCT *)LParam);
            else
                PaintButton((const DRAWITEMSTRUCT *)LParam);
            return TRUE;

        case WM_CTLCOLORSTATIC:
            SetTextColor((HDC)WParam, Colors().Ink);
            SetBkColor((HDC)WParam, Colors().Back);
            SetDCBrushColor((HDC)WParam, Colors().Back);
            return (LRESULT)GetStockObject(DC_BRUSH);

        case WM_TIMER:
            if (WParam != TIMER_MESSAGE)
                break;
            KillTimer(m_hwnd, TIMER_MESSAGE);
            ShowWindow(Control(ID_MESSAGE), SW_HIDE);
            return 0;

        case WM_DISPLAYCHANGE:
        case WM_EXITSIZEMOVE:
            ReadOrientation();
            break;

        case WM_GETMINMAXINFO:
        {
            RECT Least = { 0, 0, S(CAMERA_LEAST_WIDTH), S(CAMERA_LEAST_HEIGHT) + S(CAPTION) };

            AdjustWindowRectExForDpi(&Least, WS_OVERLAPPEDWINDOW, FALSE, 0, m_Theme.Dpi());
            ((MINMAXINFO *)LParam)->ptMinTrackSize = { Least.right - Least.left, Least.bottom - Least.top };
            return 0;
        }

        case WM_PAINT:
        {
            RECT Update, Shared;

            /* The next picture alone does not need the rest of the window drawn */
            if (!CaptureStatus() && GetUpdateRect(m_hwnd, &Update, FALSE) && IntersectRect(&Shared, &Update, &m_Places.Picture) &&
                EqualRect(&Shared, &Update))
            {
                PAINTSTRUCT Info;
                HDC Dc = BeginPaint(m_hwnd, &Info);
                HBRUSH Back = CreateSolidBrush(Colors().Back);

                CapturePaint(Dc, Back, max(S(MARKER_WIDTH), 1));
                DeleteObject(Back);
                EndPaint(m_hwnd, &Info);
                return 0;
            }
            break;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return FrameWindow::HandleMessage(Message, WParam, LParam);
}

void
CameraWindow::Show()
{
    WCHAR Title[64];
    RECT Work, Area;

    LoadStringW(GetModuleHandleW(NULL), IDS_TITLE, Title, ARRAYSIZE(Title));
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    Create(L"LiberNTCamera", Title, CreateGlyphIcon(L"camera_20_regular", GetSystemMetrics(SM_CXICON), RGB(255, 255, 255)),
           min(WINDOW_WIDTH, MulDiv(Work.right - Work.left, 96, GetDpiForSystem())),
           min(WINDOW_HEIGHT, MulDiv(Work.bottom - Work.top, 96, GetDpiForSystem())), SW_HIDE);
    if (!m_hwnd)
        return;
    GetWindowRect(m_hwnd, &Area);
    SetWindowPos(m_hwnd, NULL, max(Work.left, min(Area.left, Work.right - (Area.right - Area.left))),
                 max(Work.top, min(Area.top, Work.bottom - (Area.bottom - Area.top))), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

extern "C"
int
WINAPI
wWinMain(
    _In_ HINSTANCE Instance,
    _In_opt_ HINSTANCE Previous,
    _In_ PWSTR CommandLine,
    _In_ int Show)
{
    WNDCLASSEXW Class = { sizeof(Class) };
    LONG Format = -1, Camera = -1;
    MSG Message;

    UNREFERENCED_PARAMETER(Previous);
    if (!_wcsnicmp(CommandLine, L"/format:", 8))
        Format = _wtol(CommandLine + 8);
    if (!_wcsnicmp(CommandLine, L"/camera:", 8))
        Camera = _wtol(CommandLine + 8);
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) || !Startup())
        return 1;
    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = Instance;
    Class.lpszClassName = LIGHT_CLASS;
    Class.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    RegisterClassExW(&Class);
    CaptureInitialize();
    Frame.Show();
    if (!Frame.Window() || !CaptureStart(Frame.Window(), Camera, Format))
        return 1;
    /* Fills the screen of a phone, a larger one shows a window */
    ShowWindow(Frame.Window(), Show == SW_SHOWNORMAL || Show == SW_SHOWDEFAULT
                               ? (GetSystemMetrics(SM_CXSCREEN) < GetSystemMetrics(SM_CYSCREEN) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL) : Show);
    SetFocus(GetDlgItem(Frame.Window(), ID_PHOTO));
    while (GetMessageW(&Message, NULL, 0, 0) > 0)
    {
        if (Frame.Window() && IsDialogMessageW(Frame.Window(), &Message))
            continue;
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }
    CaptureStop();
    Shutdown();
    CoUninitialize();
    return 0;
}
