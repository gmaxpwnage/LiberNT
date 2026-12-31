/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Window with the calls and the text messages
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <shellframe.h>
#include <shlobj.h>
#include <cfgmgr32.h>
#include <wtsapi32.h>
#include <initguid.h>
#include <stdlib.h>
#include <wchar.h>
#include <libernt/debug.h>
#include <libernt/dwmframe.h>
#include <libernt/drivers/cellradio.h>

extern "C"
{
#include "pdu.h"
#include "history.h"
#include "client.h"
#include "layout.h"
#include "toastxml.h"
#include "notify.h"
#include "settings.h"
}
#include "resource.h"

using namespace ShellFrame;

#define TIMER_LOOK                  1
#define TIMER_PLUS                  2
#define LOOK_MILLISECONDS           250
#define RING_MILLISECONDS           3000
#define RETRY_MILLISECONDS          2000
#define PLUS_MILLISECONDS           500
#define MESSAGE_LENGTH              HISTORY_TEXT_LENGTH
#define WINDOW_WIDTH                900
#define WINDOW_HEIGHT               640
/* What a phone's screen shows of the window, in 96ths of an inch */
#define PHONE_WIDTH                 400
#define PHONE_HEIGHT                680
#define ROW_HEIGHT                  60
#define KEY_ZERO                    10
#define TONE_COUNT                  24
/* Something is new in the service */
#define WM_NEWS                     (WM_APP + 1)
/* Another start of the program wants the window. WParam is TRUE for the messages. */
#define WM_COME                     (WM_APP + 2)
/* Drafts of a new message, and the number it goes to. No number or name is written like this. */
#define DRAFT_NEW                   L"*new"
#define DRAFT_TO                    L"*to"
#define GROUP_CALL                  L"call"
#define GROUP_MISSED                L"missed"

enum
{
    ID_FIRST = 200,
    ID_SHOW_MESSAGES = ID_FIRST,
    ID_SHOW_CALLS,
    ID_RETURN,
    ID_LIST_ACTION,
    ID_SEARCH,
    ID_LIST,
    ID_BACK,
    ID_TITLE_ACTION,
    ID_NUMBER,
    ID_TO,
    ID_DELETE,
    ID_KEY_FIRST,
    ID_CALL = ID_KEY_FIRST + PHONE_KEY_COUNT,
    ID_ANSWER,
    ID_END,
    ID_THREAD,
    ID_TEXT,
    ID_SEND,
    ID_LAST,
    ID_COPY
};

/* The list on the left side, or the messages of a conversation */
struct SCROLL_VIEW
{
    HWND Window;
    int Position;
    int Height;
    int Hot;
    int PressedAt;
    int PressedPosition;
    BOOL Pressed;
    BOOL Moved;
};

/* A message that waits until the one before it was sent */
struct OUTGOING
{
    OUTGOING *Next;
    WCHAR To[PDU_NUMBER_LENGTH + 2];
    WCHAR Text[MESSAGE_LENGTH + 1];
};

struct THREAD_ITEM
{
    ULONG Entry;
    int Top;
    SIZE Text;
};

class PhoneWindow : public FrameWindow
{
protected:
    int CaptionHeight() const override { return ClientCaption() ? m_Theme.Scale(32) : 0; }
    int GlassWidth() const override;
    int GlassTop() const override;
    void OnCreate() override;
    void OnLayout(const RECT &Client) override;
    void OnPaint(Canvas &Surface, const RECT &Client) override;
    void OnThemeChanged() override;
    LRESULT HandleMessage(UINT Message, WPARAM WParam, LPARAM LParam) override;

public:
    int TitleHeight() const { return CaptionHeight(); }
    void SetScale(UINT Dpi) { m_Theme.SetDpi(Dpi); }
    void ExtendGlass() { UpdateGlassExtent(); }
    BOOL OnGlass() const { return ClientCaption() && GetPropW(m_hwnd, DWM_PROP_FRAME_ALPHA); }
    BOOL FieldOnGlass() const;
    int PaneRadius() const;
    COLORREF GlassBack() const { return OnGlass() ? SHELLFRAME_TRANSPARENT : m_Theme.Colors().Window; }
    COLORREF PaneBack() const { return m_Theme.HasThemePalette() ? m_Theme.Colors().Content : m_Theme.Colors().Window; }
    COLORREF GlassInk(BOOL Secondary) const;
    void GlassWrite(Canvas &Surface, PCWSTR Words, const RECT &Area, TextStyle Style, COLORREF Ink, UINT Format) const;
    void GlassLight(Canvas &Surface, const RECT &Area, BOOL Strong) const;
};

static HINSTANCE Instance;
static PhoneWindow Frame;
static HWND Main;
static HWND Controls[ID_LAST - ID_FIRST];
static HWND LastEdit;
static HWND HotButton;
static HBRUSH EditBrushes[2];
static BOOL Created;
static BOOL PlusTyped;
static BOOL Maximize;
/* The notification of the call that rings has this number */
static WCHAR RingNumber[HISTORY_NUMBER_LENGTH + 1];
static BOOL Rings;
/* A call was answered while another program, or the lock screen, was in front */
static BOOL ComeAtUnlock;
/* What the field of the text belongs to, empty = nothing */
static WCHAR DraftKey[HISTORY_NUMBER_LENGTH + 1];

static BOOL ShowCalls = TRUE;
static BOOL ShowDetail;
static BOOL WriteNew;
/* The conversation that is open, empty = none */
static WCHAR Selected[HISTORY_NUMBER_LENGTH + 1];
static LONG KeyboardTop = PHONE_NO_KEYBOARD;
static PHONE_PLACES Places;
static SCROLL_VIEW ListView, ThreadView;
static PULONG List;
static ULONG ListCount;
static THREAD_ITEM *Thread;
static ULONG ThreadCount;
static WCHAR SendState[160];
static WCHAR StatusLine[256];

static HISTORY History;
static HISTORY_CALL Followed[CELLRADIO_CALL_COUNT];

static HANDLE Radio = INVALID_HANDLE_VALUE;
static CELLRADIO_STATUS Status;
static CELLRADIO_CALL Call;
static DWORD LastRing;

/* The requests that the modem works on, 0 = none */
static ULONG Requests[CELLRADIO_REQUEST_CLASSES];
/* The message that is being sent is the first */
static OUTGOING *Outgoing;
static ULONG SendPart, SendCount;
static UCHAR SendReference;
/* Keys pressed during the call, and those of them that were not sent yet */
static WCHAR TonesShown[TONE_COUNT + 1];
static WCHAR TonesWaiting[TONE_COUNT + 1];

#define CONTROL(Id) Controls[(Id) - ID_FIRST]

/* The list is on the glass and the rest on a panel, like in Settings */
int
PhoneWindow::GlassWidth() const
{
    RECT Client;

    if (!IsRectEmpty(&Places.Pane))
        return Places.Pane.left ? Places.Pane.left + PaneRadius() : 0;
    GetClientRect(m_hwnd, &Client);
    return Client.right;
}

int
PhoneWindow::GlassTop() const
{
    return IsRectEmpty(&Places.Pane) ? CaptionHeight() : Places.Pane.top + PaneRadius();
}

int
PhoneWindow::PaneRadius() const
{
    return Places.Wide ? m_Theme.PaneRadius() : 0;
}

BOOL
PhoneWindow::FieldOnGlass() const
{
    return m_Theme.Colors().InputGlassFillOpacity && m_Theme.Colors().InputGlassStrokeOpacity && OnGlass();
}

COLORREF
PhoneWindow::GlassInk(
    BOOL Secondary) const
{
    if (OnGlass())
        return Glass(Secondary ? GlassTone::TextSecondary : GlassTone::Text);
    return Secondary ? m_Theme.Colors().TextSecondary : m_Theme.Colors().Text;
}

void
PhoneWindow::GlassWrite(
    Canvas &Surface,
    PCWSTR Words,
    const RECT &Area,
    TextStyle Style,
    COLORREF Ink,
    UINT Format) const
{
    if (OnGlass())
        Surface.GlassText(Words, Area, GlassFont(Style), Ink, Format);
    else
        Surface.Text(Words, Area, m_Theme.Font(Style), Ink, Format);
}

/* Behind what the mouse is on or what is chosen */
void
PhoneWindow::GlassLight(
    Canvas &Surface,
    const RECT &Area,
    BOOL Strong) const
{
    BOOL Dark = m_Theme.IsDark();

    if (OnGlass())
        Surface.GlassFill(Area, m_Theme.ScaleF(4.0f), Dark ? RGB(255, 255, 255) : RGB(0, 0, 0), Strong ? (Dark ? 0x17 : 0x0F) : (Dark ? 0x11 : 0x0B));
    else
        Surface.FillRound(Area, m_Theme.ScaleF(4.0f), Strong ? m_Theme.Colors().Selected : m_Theme.Colors().SubtleHover);
}

static
VOID
Refresh(VOID);

static
PCWSTR
Text(
    _In_ UINT Id)
{
    static WCHAR Buffers[4][160];
    static UINT Next;
    PWSTR Buffer = Buffers[Next++ % ARRAYSIZE(Buffers)];

    LoadStringW(Instance, Id, Buffer, ARRAYSIZE(Buffers[0]));
    return Buffer;
}

static
VOID
Format(
    _Out_writes_z_(Capacity) PWSTR Buffer,
    _In_ DWORD Capacity,
    _In_ UINT Id,
    ...)
{
    va_list Arguments;

    va_start(Arguments, Id);
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_STRING, Text(Id), 0, 0, Buffer, Capacity, &Arguments))
        Buffer[0] = UNICODE_NULL;
    va_end(Arguments);
}

static
const Palette &
Colors(VOID)
{
    return Frame.CurrentTheme().Colors();
}

static
int
S(
    _In_ int Value)
{
    return Frame.CurrentTheme().Scale(Value);
}

/* White on green or red */
static
COLORREF
CallColor(
    _In_ BOOL Answer)
{
    if (Frame.CurrentTheme().IsHighContrast())
        return Colors().Accent;
    return Answer ? RGB(0x0F, 0x7B, 0x0F) : RGB(0xC4, 0x2B, 0x1C);
}

static
COLORREF
MissedColor(VOID)
{
    if (Frame.CurrentTheme().IsHighContrast())
        return Colors().Text;
    return Frame.CurrentTheme().IsDark() ? RGB(0xFF, 0x99, 0xA4) : RGB(0xC4, 0x2B, 0x1C);
}

static
VOID
SetState(
    _In_z_ PCWSTR New)
{
    wcsncpy(SendState, New, ARRAYSIZE(SendState) - 1);
    InvalidateRect(Main, &Places.SendState, FALSE);
}

static
BOOL
OpenHistory(
    _In_z_ PCWSTR Name,
    _In_ DWORD Access,
    _In_ DWORD Creation,
    _Out_ PHANDLE File)
{
    WCHAR Path[MAX_PATH];

    *File = INVALID_HANDLE_VALUE;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, Path)) || wcslen(Path) > MAX_PATH - 32)
        return FALSE;
    wcscat(Path, L"\\Phone\\");
    CreateDirectoryW(Path, NULL);
    wcscat(Path, Name);
    *File = CreateFileW(Path, Access, FILE_SHARE_READ, NULL, Creation, FILE_ATTRIBUTE_NORMAL, NULL);
    return *File != INVALID_HANDLE_VALUE;
}

static
BOOL
SaveLine(
    _In_z_ PCWSTR Line)
{
    static const WCHAR Mark = 0xfeff;
    DWORD Bytes, Length = (DWORD)(wcslen(Line) * sizeof(WCHAR));
    LARGE_INTEGER Size;
    BOOL Saved;
    HANDLE File;

    if (!OpenHistory(L"history.txt", FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, OPEN_ALWAYS, &File))
        return FALSE;
    Saved = GetFileSizeEx(File, &Size) && (Size.QuadPart || WriteFile(File, &Mark, sizeof(Mark), &Bytes, NULL)) &&
            WriteFile(File, Line, Length, &Bytes, NULL) && Bytes == Length && FlushFileBuffers(File);
    CloseHandle(File);
    return Saved;
}

static
BOOL
SaveEntry(
    _In_ const HISTORY_ENTRY *Entry)
{
    static WCHAR Line[HISTORY_LINE_LENGTH];

    HistoryFormatLine(Entry, Line);
    return SaveLine(Line);
}

static
BOOL
ReadHistory(
    _In_z_ PCWSTR Name,
    _In_ BOOL Old)
{
    LARGE_INTEGER Size;
    PWSTR Content;
    HANDLE File;
    DWORD Bytes;

    if (!OpenHistory(Name, GENERIC_READ, OPEN_EXISTING, &File))
        return FALSE;
    if (GetFileSizeEx(File, &Size) && Size.QuadPart < 0x4000000)
    {
        Content = (PWSTR)malloc(Size.LowPart + sizeof(WCHAR));
        if (Content && ReadFile(File, Content, Size.LowPart, &Bytes, NULL))
        {
            Content[Bytes / sizeof(WCHAR)] = UNICODE_NULL;
            /* Behind the byte order mark */
            if (Old)
                HistoryReadOldText(&History, Content + (Bytes >= sizeof(WCHAR)));
            else
                HistoryReadLines(&History, Content + (Bytes >= sizeof(WCHAR)));
        }
        free(Content);
    }
    CloseHandle(File);
    return TRUE;
}

static
VOID
LoadHistory(VOID)
{
    ULONG Index;

    /* The first version of the program kept a text, which stays as it is */
    if (ReadHistory(L"history.txt", FALSE) || !ReadHistory(L"messages.txt", TRUE))
        return;
    for (Index = 0; Index < History.Count; ++Index)
    {
        if (!SaveEntry(&History.Entries[Index]))
        {
            SetState(Text(IDS_NOT_SAVED));
            break;
        }
    }
}

/* The user looks at the window */
static
BOOL
IsSeen(VOID)
{
    return IsWindowVisible(Main) && !IsIconic(Main) && GetForegroundWindow() == Main;
}

/* Notifications of a conversation have their own group */
static
VOID
MessageGroup(
    _In_z_ PCWSTR Number,
    _Out_writes_z_(HISTORY_NUMBER_LENGTH + 2) PWSTR Group)
{
    Group[0] = L'm';
    HistoryNumberKey(Number, Group + 1);
}

/* The messages of a conversation, or the calls if the number is empty */
static
VOID
MarkRead(
    _In_z_ PCWSTR Number)
{
    static WCHAR Line[HISTORY_LINE_LENGTH];
    WCHAR Group[HISTORY_NUMBER_LENGTH + 2];

    if (!HistoryMarkRead(&History, Number))
        return;
    HistoryFormatRead(Number, Line);
    if (!SaveLine(Line))
        SetState(Text(IDS_NOT_SAVED));
    MessageGroup(Number, Group);
    NotifyRemove(*Number ? Group : GROUP_MISSED);
    InvalidateRect(ListView.Window, NULL, FALSE);
    InvalidateRect(CONTROL(ID_SHOW_MESSAGES), NULL, FALSE);
    InvalidateRect(CONTROL(ID_SHOW_CALLS), NULL, FALSE);
}

static
BOOL
IsOpen(
    _In_z_ PCWSTR Number)
{
    return !ShowCalls && !WriteNew && (Places.Wide || ShowDetail) && Selected[0] && HistorySameNumber(Selected, Number);
}

/* What the user sees now is read */
static
VOID
MarkSeen(VOID)
{
    if (!IsSeen())
        return;
    if (ShowCalls && (Places.Wide || !ShowDetail))
        MarkRead(L"");
    if (Selected[0] && IsOpen(Selected))
        MarkRead(Selected);
}

/* Shows a notification for something that came while the user was elsewhere */
static
VOID
Announce(
    _In_ const HISTORY_ENTRY *Entry)
{
    static WCHAR Xml[TOAST_XML_LENGTH];
    static ULONG Count;
    WCHAR Group[HISTORY_NUMBER_LENGTH + 2], Tag[24], Clean[HISTORY_NUMBER_LENGTH + 1];
    BOOL CanReply = HistoryCleanNumber(Entry->Number, Clean);

    swprintf(Tag, ARRAYSIZE(Tag), L"%lx.%lx", GetTickCount(), ++Count);
    if (Entry->Kind == HistoryMissed)
    {
        ToastPlainXml(Entry->Number, Text(IDS_MISSED_CALL), ToastCalls, L"", Xml);
        NotifyShow(GROUP_MISSED, Tag, Xml);
        return;
    }
    MessageGroup(Entry->Number, Group);
    ToastMessageXml(Entry->Number, Entry->Text, CanReply ? Text(IDS_REPLY) : NULL, CanReply ? Text(IDS_SEND) : NULL, Text(IDS_MARK_READ), Xml);
    NotifyShow(Group, Tag, Xml);
}

/* The service keeps the items until they are saved here */
static
VOID
TakeItems(VOID)
{
    static WCHAR Line[HISTORY_LINE_LENGTH];
    /* The program can have ended between saving an item and saying so */
    static BOOL MayRepeat = TRUE;
    BOOL Any = FALSE, Saved = TRUE, Seen;
    HISTORY New = { 0 };
    HISTORY_ENTRY *Entry;
    DWORD Number;

    while (Saved && PhoneGetItem(Radio, 0, &Number, Line))
    {
        HistoryReadLines(&New, Line);
        Entry = New.Count ? &New.Entries[0] : NULL;
        if (Entry && !Entry->Number[0])
            wcsncpy(Entry->Number, Text(IDS_UNKNOWN_NUMBER), HISTORY_NUMBER_LENGTH);
        if (Entry && !(MayRepeat && HistoryHas(&History, Entry)))
        {
            Seen = IsSeen() && (Entry->Kind == HistoryMissed ? ShowCalls && (Places.Wide || !ShowDetail) : IsOpen(Entry->Number));
            Entry->Unread = (Entry->Kind == HistoryReceived || Entry->Kind == HistoryMissed) && !Seen;
            Saved = HistoryAdd(&History, Entry);
            if (Saved && !SaveEntry(Entry))
            {
                HistoryRemoveLast(&History);
                Saved = FALSE;
            }
            if (Saved && Entry->Unread)
                Announce(Entry);
            if (Saved && IsOpen(Entry->Number))
                ThreadView.Position = MAXLONG;
        }
        HistoryFree(&New);
        if (!Saved)
            break;
        Any = TRUE;
        MayRepeat = !PhoneRemoveItems(Radio, Number);
        if (MayRepeat)
            break;
    }
    if (!Saved)
        SetState(Text(IDS_NOT_SAVED));
    if (Any)
        Refresh();
}

static
VOID
AddSent(
    _In_ const OUTGOING *Message)
{
    HISTORY_ENTRY Entry = { HistorySent };

    GetLocalTime(&Entry.Time);
    wcsncpy(Entry.Number, Message->To, HISTORY_NUMBER_LENGTH);
    Entry.Text = (PWSTR)Message->Text;
    if (!HistoryAdd(&History, &Entry) || !SaveEntry(&Entry))
        SetState(Text(IDS_NOT_SAVED));
    if (IsOpen(Entry.Number))
        ThreadView.Position = MAXLONG;
    Refresh();
}

static
VOID
SaveDraft(VOID)
{
    static WCHAR Written[MESSAGE_LENGTH + 1];

    if (!DraftKey[0])
        return;
    GetWindowTextW(CONTROL(ID_TEXT), Written, ARRAYSIZE(Written));
    SettingsSaveDraft(DraftKey, Written);
    if (wcscmp(DraftKey, DRAFT_NEW))
        return;
    GetWindowTextW(CONTROL(ID_TO), Written, ARRAYSIZE(Written));
    SettingsSaveDraft(DRAFT_TO, Written);
}

/* Every conversation has its own unfinished message */
static
VOID
ChangeDraft(VOID)
{
    static WCHAR Written[MESSAGE_LENGTH + 1];
    WCHAR Key[HISTORY_NUMBER_LENGTH + 1] = { 0 };

    if (WriteNew)
        wcscpy(Key, DRAFT_NEW);
    else if (Selected[0])
        HistoryNumberKey(Selected, Key);
    if (!wcscmp(Key, DraftKey))
        return;
    SaveDraft();
    wcscpy(DraftKey, Key);
    SettingsLoadDraft(Key, Written, ARRAYSIZE(Written));
    SetWindowTextW(CONTROL(ID_TEXT), Written);
    SendMessageW(CONTROL(ID_TEXT), EM_SETSEL, wcslen(Written), wcslen(Written));
    if (!WriteNew)
        return;
    SettingsLoadDraft(DRAFT_TO, Written, ARRAYSIZE(Written));
    SetWindowTextW(CONTROL(ID_TO), Written);
}

static
VOID
OpenConversation(
    _In_z_ PCWSTR Number)
{
    WCHAR Copy[HISTORY_NUMBER_LENGTH + 1] = { 0 };

    wcsncpy(Copy, Number, HISTORY_NUMBER_LENGTH);
    if (!HistorySameNumber(Copy, Selected))
        SetState(L"");
    wcscpy(Selected, Copy);
    WriteNew = FALSE;
    ShowDetail = TRUE;
    MarkRead(Selected);
    ThreadView.Position = MAXLONG;
    Refresh();
}

static
VOID
SendNext(VOID);

/* The text stays as a draft, and a notification tells about it if the window does not */
static
VOID
DropMessage(
    _In_z_ PCWSTR Reason)
{
    static WCHAR Xml[TOAST_XML_LENGTH], Written[MESSAGE_LENGTH + 1];
    WCHAR Key[HISTORY_NUMBER_LENGTH + 1], Group[HISTORY_NUMBER_LENGTH + 2];
    OUTGOING *Message = Outgoing;

    SetState(Reason);
    HistoryNumberKey(Message->To, Key);
    if (!wcscmp(Key, DraftKey))
    {
        if (!GetWindowTextLengthW(CONTROL(ID_TEXT)))
            SetWindowTextW(CONTROL(ID_TEXT), Message->Text);
    }
    else if (!WriteNew && Key[0])
    {
        SettingsLoadDraft(Key, Written, ARRAYSIZE(Written));
        if (!Written[0])
            SettingsSaveDraft(Key, Message->Text);
    }
    if (!IsSeen())
    {
        ToastPlainXml(Message->To, Reason, ToastOpen, Message->To, Xml);
        MessageGroup(Message->To, Group);
        NotifyShow(Group, L"failed", Xml);
    }
    Outgoing = Message->Next;
    free(Message);
    SendNext();
}

static
VOID
SendNextPart(VOID)
{
    ASSERT(Outgoing && !Requests[CELLRADIO_CLASS_MESSAGES]);
    Requests[CELLRADIO_CLASS_MESSAGES] = PhoneSendPart(Radio, Outgoing->To, Outgoing->Text, SendReference, SendPart);
    if (Requests[CELLRADIO_CLASS_MESSAGES])
        SetState(Text(IDS_SENDING));
    else
        DropMessage(Text(Radio == INVALID_HANDLE_VALUE ? IDS_NO_RADIO : IDS_BAD_MESSAGE));
}

static
VOID
SendNext(VOID)
{
    if (!Outgoing)
        return;
    SendCount = PduCountParts(Outgoing->Text);
    SendPart = 0;
    ++SendReference;
    if (SendCount)
        SendNextPart();
    else
        DropMessage(Text(IDS_BAD_MESSAGE));
}

static
VOID
QueueMessage(
    _In_z_ PCWSTR To,
    _In_z_ PCWSTR Body)
{
    OUTGOING *Message = (OUTGOING *)calloc(1, sizeof(*Message)), **Last = &Outgoing;

    if (!Message)
    {
        SetState(Text(IDS_BAD_MESSAGE));
        return;
    }
    wcsncpy(Message->To, To, ARRAYSIZE(Message->To) - 1);
    wcsncpy(Message->Text, Body, ARRAYSIZE(Message->Text) - 1);
    while (*Last)
        Last = &(*Last)->Next;
    *Last = Message;
    if (Outgoing == Message)
        SendNext();
}

static
VOID
FinishSend(
    _In_ ULONG Error)
{
    static WCHAR Written[MESSAGE_LENGTH + 1];
    WCHAR Buffer[160], Key[HISTORY_NUMBER_LENGTH + 1];
    OUTGOING *Message = Outgoing;

    if (Error == CELLRADIO_ERROR_NO_ANSWER)
    {
        DropMessage(Text(IDS_NO_ANSWER));
        return;
    }
    if (Error)
    {
        Format(Buffer, ARRAYSIZE(Buffer), IDS_SEND_FAILED, Error);
        DropMessage(Buffer);
        return;
    }
    if (++SendPart < SendCount)
    {
        SendNextPart();
        return;
    }
    Outgoing = Message->Next;
    SetState(Text(IDS_SENT));
    AddSent(Message);
    /* Something else may have been written since */
    GetWindowTextW(CONTROL(ID_TEXT), Written, ARRAYSIZE(Written));
    GetWindowTextW(CONTROL(ID_TO), Buffer, ARRAYSIZE(Buffer));
    HistoryNumberKey(Message->To, Key);
    if (!wcscmp(Written, Message->Text) && (WriteNew ? !wcscmp(Buffer, Message->To) : !wcscmp(Key, DraftKey)))
    {
        SetWindowTextW(CONTROL(ID_TEXT), L"");
        if (WriteNew)
        {
            SetWindowTextW(CONTROL(ID_TO), L"");
            OpenConversation(Message->To);
            SetState(Text(IDS_SENT));
        }
        SaveDraft();
    }
    else if (wcscmp(Key, DraftKey))
    {
        SettingsLoadDraft(Key, Written, ARRAYSIZE(Written));
        if (!wcscmp(Written, Message->Text))
            SettingsSaveDraft(Key, L"");
    }
    free(Message);
    SendNext();
}

/* One request at a time: keys that come meanwhile go together into the next */
static
VOID
SendTones(VOID)
{
    if (!TonesWaiting[0] || Requests[CELLRADIO_CLASS_TONES])
        return;
    Requests[CELLRADIO_CLASS_TONES] = PhoneSendTones(Radio, Call.Id, TonesWaiting);
    TonesWaiting[0] = UNICODE_NULL;
    if (!Requests[CELLRADIO_CLASS_TONES])
        MessageBeep(MB_ICONWARNING);
}

static
VOID
PressTone(
    _In_ WCHAR Key)
{
    SIZE_T Length = wcslen(TonesWaiting);

    if (Call.State != CELLRADIO_CALL_ACTIVE || Length == TONE_COUNT)
        return;
    TonesWaiting[Length] = Key;
    TonesWaiting[Length + 1] = UNICODE_NULL;
    Length = wcslen(TonesShown);
    if (Length == TONE_COUNT)
        MoveMemory(TonesShown, TonesShown + 1, Length-- * sizeof(WCHAR));
    TonesShown[Length] = Key;
    TonesShown[Length + 1] = UNICODE_NULL;
    InvalidateRect(Main, &Places.Tones, FALSE);
    SendTones();
}

static
VOID
CheckRequests(VOID)
{
    ULONG CallError = Status.RequestError[CELLRADIO_CLASS_CALLS], SendError = Status.RequestError[CELLRADIO_CLASS_MESSAGES];
    BOOL CallDone = Requests[CELLRADIO_CLASS_CALLS] && Status.RequestDone[CELLRADIO_CLASS_CALLS] == Requests[CELLRADIO_CLASS_CALLS];
    BOOL SendDone = Requests[CELLRADIO_CLASS_MESSAGES] && Status.RequestDone[CELLRADIO_CLASS_MESSAGES] == Requests[CELLRADIO_CLASS_MESSAGES];
    WCHAR Buffer[160];

    if (Requests[CELLRADIO_CLASS_TONES] && Status.RequestDone[CELLRADIO_CLASS_TONES] == Requests[CELLRADIO_CLASS_TONES])
    {
        Requests[CELLRADIO_CLASS_TONES] = 0;
        if (Status.RequestError[CELLRADIO_CLASS_TONES])
            MessageBeep(MB_ICONWARNING);
        SendTones();
    }
    if (CallDone)
        Requests[CELLRADIO_CLASS_CALLS] = 0;
    if (SendDone)
    {
        Requests[CELLRADIO_CLASS_MESSAGES] = 0;
        FinishSend(SendError);
    }
    if (CallDone && CallError)
    {
        Format(Buffer, ARRAYSIZE(Buffer), IDS_CALL_FAILED, CallError);
        MessageBoxW(Main, Buffer, Text(IDS_TITLE), MB_ICONWARNING);
    }
}

static
BOOL
IsRinging(VOID)
{
    return Call.State == CELLRADIO_CALL_INCOMING || Call.State == CELLRADIO_CALL_WAITING;
}

static
PHISTORY_CALL
FollowedCall(VOID)
{
    ULONG Index;

    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
    {
        if (Call.State && Followed[Index].Used && Followed[Index].Id == Call.Id)
            return &Followed[Index];
    }
    return NULL;
}

static
PCWSTR
CallNumber(VOID)
{
    PHISTORY_CALL Record = FollowedCall();

    return Record && Record->Number[0] ? Record->Number : Text(IDS_UNKNOWN_NUMBER);
}

static
VOID
CallStateText(
    _Out_writes_z_(Capacity) PWSTR Buffer,
    _In_ DWORD Capacity)
{
    static const UINT Names[] = { 0, IDS_DIALING, IDS_INCOMING, IDS_ACTIVE, IDS_DIALING, IDS_RINGING, IDS_HELD, IDS_INCOMING, IDS_ENDING, 0, IDS_DIALING };
    PHISTORY_CALL Record = FollowedCall();
    DWORD Seconds = Record && Record->Answered ? (GetTickCount() - Record->AnsweredTicks) / 1000 : 0;

    Buffer[0] = UNICODE_NULL;
    if (Call.State < ARRAYSIZE(Names) && Names[Call.State])
        Format(Buffer, Capacity, Names[Call.State], Seconds / 60, Seconds % 60);
}

static
VOID
ComeForward(VOID)
{
    ShowWindow(Main, IsIconic(Main) ? SW_RESTORE : Maximize && !IsWindowVisible(Main) ? SW_SHOWMAXIMIZED : SW_SHOW);
    SetForegroundWindow(Main);
    SetTimer(Main, TIMER_LOOK, LOOK_MILLISECONDS, NULL);
}

/* The notification rings. Without one the window has to do it. */
static
VOID
Ring(VOID)
{
    static WCHAR Xml[TOAST_XML_LENGTH];
    static BOOL Notified;

    if (!IsRinging())
    {
        if (Rings)
            NotifyRemove(GROUP_CALL);
        Rings = FALSE;
        return;
    }
    /* The number can come after the call */
    if (!Rings || wcscmp(RingNumber, CallNumber()))
    {
        wcsncpy(RingNumber, CallNumber(), ARRAYSIZE(RingNumber) - 1);
        ToastCallXml(RingNumber, Text(IDS_INCOMING), Text(IDS_ANSWER), Text(IDS_DECLINE), Xml);
        Notified = NotifyShow(GROUP_CALL, GROUP_CALL, Xml);
        if (!Notified && !Rings)
            ComeForward();
        Rings = TRUE;
    }
    if (!Notified && GetTickCount() - LastRing > RING_MILLISECONDS)
    {
        LastRing = GetTickCount();
        FlashWindow(Main, TRUE);
        MessageBeep(MB_ICONASTERISK);
    }
}

static
VOID
UpdateCall(VOID)
{
    CELLRADIO_CALL Before = Call;
    BOOL Rang = IsRinging();
    HISTORY Ended = { 0 };
    SYSTEMTIME Now;
    ULONG Index;

    GetLocalTime(&Now);
    /* The service adds the ended calls to the history */
    HistoryFollowCalls(&Ended, Followed, Status.Calls, GetTickCount(), &Now);
    HistoryFree(&Ended);
    ZeroMemory(&Call, sizeof(Call));
    Index = HistoryPickCall(Status.Calls);
    if (Index < CELLRADIO_CALL_COUNT)
        Call = Status.Calls[Index];
    if (!Call.State || Before.Id != Call.Id)
        TonesShown[0] = TonesWaiting[0] = UNICODE_NULL;
    if (Call.State && (!Before.State || (IsRinging() && Before.State != Call.State)))
    {
        ShowCalls = TRUE;
        ShowDetail = TRUE;
    }
    if (Before.State != Call.State)
        Refresh();
    Ring();
    /* Answered on the lock screen, where no window can come to the front */
    if (Rang && Before.Id == Call.Id && Call.State == CELLRADIO_CALL_ACTIVE && !IsSeen())
    {
        ComeForward();
        ComeAtUnlock = !IsSeen();
    }
    if (!Call.State)
        ComeAtUnlock = FALSE;
}

/* The upper edge of the on-screen keyboard, if it covers a part of the window */
static
LONG
FindKeyboard(VOID)
{
    HWND Keyboard = FindWindowW(L"OSKMainWindow", NULL);
    RECT Area, Client, Shared;

    if (!Keyboard || !IsWindowVisible(Keyboard) || IsIconic(Keyboard) || !GetWindowRect(Keyboard, &Area))
        return PHONE_NO_KEYBOARD;
    GetClientRect(Main, &Client);
    MapWindowPoints(Main, NULL, (POINT *)&Client, 2);
    return IntersectRect(&Shared, &Area, &Client) ? Area.top - Client.top : PHONE_NO_KEYBOARD;
}

static
VOID
EnableControls(VOID)
{
    BOOL Free = Radio != INVALID_HANDLE_VALUE && !Requests[CELLRADIO_CLASS_CALLS];
    const struct
    {
        UINT Id;
        BOOL Enabled;
    } Wanted[] =
    {
        { ID_CALL, Free && !Call.State },
        { ID_TITLE_ACTION, Free && !Call.State },
        { ID_ANSWER, Free && IsRinging() },
        { ID_END, Call.State && Call.State != CELLRADIO_CALL_DISCONNECTING },
        { ID_SEND, Status.MessagesReady && !Outgoing },
    };
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(Wanted); ++Index)
    {
        if (!IsWindowEnabled(CONTROL(Wanted[Index].Id)) != !Wanted[Index].Enabled)
            EnableWindow(CONTROL(Wanted[Index].Id), Wanted[Index].Enabled);
    }
}

static
VOID
Poll(VOID)
{
    WCHAR Buffer[256], Name[CELLRADIO_NAME_LENGTH + 8];

    if (Radio == INVALID_HANDLE_VALUE)
        Radio = PhoneOpen();
    if (Radio != INVALID_HANDLE_VALUE && !PhoneGetStatus(Radio, &Status))
    {
        PhoneClose(Radio);
        Radio = INVALID_HANDLE_VALUE;
        ZeroMemory(&Status, sizeof(Status));
        ZeroMemory(Requests, sizeof(Requests));
        if (Outgoing)
            DropMessage(Text(IDS_NO_ANSWER));
    }
    if (Radio == INVALID_HANDLE_VALUE)
    {
        wcscpy(Buffer, Text(IDS_NO_RADIO));
    }
    else if (PhoneStatusString(&Status) != IDS_STATUS)
    {
        wcscpy(Buffer, Text(PhoneStatusString(&Status)));
    }
    else
    {
        MultiByteToWideChar(CP_ACP, 0, Status.Operator, -1, Name, CELLRADIO_NAME_LENGTH);
        wcscat(Name, Status.Radio == CELLRADIO_RADIO_LTE ? L"  LTE" : L"");
        Format(Buffer, ARRAYSIZE(Buffer), IDS_STATUS, Name, Status.SignalPower,
               !Status.VoiceReady ? Text(IDS_NO_CALLS) : Status.Roaming ? Text(IDS_ROAMING) : L"");
    }
    if (wcscmp(Buffer, StatusLine))
    {
        wcscpy(StatusLine, Buffer);
        InvalidateRect(Main, &Places.Status, FALSE);
    }
    if (Radio != INVALID_HANDLE_VALUE)
        TakeItems();
    UpdateCall();
    EnableControls();
    /* Its message box handles other messages meanwhile */
    CheckRequests();
    EnableControls();
}

/* What changes without news from the service, while there is something to see or to hear */
static
VOID
Look(VOID)
{
    LONG Keyboard = FindKeyboard();

    if (Keyboard != KeyboardTop)
    {
        KeyboardTop = Keyboard;
        Refresh();
    }
    if (Call.State)
    {
        InvalidateRect(Main, &Places.CallNumber, FALSE);
        InvalidateRect(Main, &Places.CallState, FALSE);
    }
    Ring();
    MarkSeen();
}

/* Tells the window about news from the service */
static
DWORD
WINAPI
Listen(
    _In_opt_ PVOID Context)
{
    HANDLE Service;
    DWORD Seen;

    UNREFERENCED_PARAMETER(Context);
    for (;; Sleep(RETRY_MILLISECONDS))
    {
        Service = PhoneOpen();
        if (Service == INVALID_HANDLE_VALUE)
            continue;
        for (Seen = 0; PhoneWait(Service, &Seen);)
            PostMessageW(Main, WM_NEWS, 0, 0);
        PhoneClose(Service);
        PostMessageW(Main, WM_NEWS, 0, 0);
    }
}

static
VOID
StartCall(
    _In_z_ PCWSTR Number)
{
    Requests[CELLRADIO_CLASS_CALLS] = PhoneDial(Radio, Number);
    if (!Requests[CELLRADIO_CLASS_CALLS])
        MessageBoxW(Main, Text(IDS_BAD_NUMBER), Text(IDS_TITLE), MB_ICONINFORMATION);
    Poll();
}

static
VOID
StartSend(VOID)
{
    static WCHAR Body[MESSAGE_LENGTH + 1];
    WCHAR To[PDU_NUMBER_LENGTH + 2] = { 0 };

    if (WriteNew)
        GetWindowTextW(CONTROL(ID_TO), To, ARRAYSIZE(To));
    else
        wcsncpy(To, Selected, ARRAYSIZE(To) - 1);
    GetWindowTextW(CONTROL(ID_TEXT), Body, ARRAYSIZE(Body));
    if (To[0] && Body[0])
        QueueMessage(To, Body);
    else
        SetState(Text(IDS_BAD_MESSAGE));
    EnableControls();
}

/* Like the lists of Windows 11: the time of today, else the date */
static
VOID
FormatTime(
    _In_ const SYSTEMTIME *Time,
    _In_ BOOL Full,
    _Out_writes_z_(64) PWSTR Buffer)
{
    WCHAR Clock[32];
    SYSTEMTIME Now;
    BOOL Today;

    Buffer[0] = UNICODE_NULL;
    if (!Time->wYear)
        return;
    GetLocalTime(&Now);
    Today = Now.wYear == Time->wYear && Now.wMonth == Time->wMonth && Now.wDay == Time->wDay;
    if (!Today)
        GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, Time, NULL, Buffer, 30);
    if ((Today || Full) && GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, Time, NULL, Clock, ARRAYSIZE(Clock)))
    {
        wcscat(Buffer, Today ? L"" : L" ");
        wcscat(Buffer, Clock);
    }
}

static
VOID
ScrollTo(
    _Inout_ SCROLL_VIEW *View,
    _In_ int Position)
{
    RECT Client;

    GetClientRect(View->Window, &Client);
    Position = max(min(Position, View->Height - Client.bottom), 0);
    if (Position == View->Position)
        return;
    View->Position = Position;
    InvalidateRect(View->Window, NULL, FALSE);
}

static
VOID
FillList(VOID)
{
    WCHAR Search[80];
    PULONG Entries;

    GetWindowTextW(CONTROL(ID_SEARCH), Search, ARRAYSIZE(Search));
    Entries = (PULONG)realloc(List, max(History.Count, 1) * sizeof(*List));
    ListCount = 0;
    if (Entries)
    {
        List = Entries;
        ListCount = HistoryList(&History, ShowCalls != FALSE, Search, List, History.Count);
    }
    ListView.Height = ListCount * S(ROW_HEIGHT);
    ListView.Hot = -1;
    ScrollTo(&ListView, ListView.Position);
    InvalidateRect(ListView.Window, NULL, FALSE);
}

static
VOID
FillThread(VOID)
{
    int Width = Places.Thread.right - Places.Thread.left, Top = S(8);
    HDC Context = GetDC(ThreadView.Window);
    HGDIOBJ Before = SelectObject(Context, Frame.CurrentTheme().Font(TextStyle::Body));
    THREAD_ITEM *Items;
    ULONG Index;
    RECT Box;

    ThreadCount = 0;
    Items = (THREAD_ITEM *)realloc(Thread, max(History.Count, 1) * sizeof(*Thread));
    if (Items)
        Thread = Items;
    for (Index = 0; Items && Selected[0] && Index < History.Count; ++Index)
    {
        if (HISTORY_IS_CALL(History.Entries[Index].Kind) || !HistorySameNumber(History.Entries[Index].Number, Selected))
            continue;
        SetRect(&Box, 0, 0, max(Width * 3 / 4 - S(24), 1), 0);
        DrawTextW(Context, History.Entries[Index].Text, -1, &Box, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
        Thread[ThreadCount].Entry = Index;
        Thread[ThreadCount].Top = Top;
        Thread[ThreadCount].Text.cx = Box.right;
        Thread[ThreadCount++].Text.cy = max(Box.bottom, (LONG)S(18));
        Top += max(Box.bottom, (LONG)S(18)) + S(16) + S(18) + S(8);
    }
    SelectObject(Context, Before);
    ReleaseDC(ThreadView.Window, Context);
    ThreadView.Height = Top;
    ScrollTo(&ThreadView, ThreadView.Position);
    InvalidateRect(ThreadView.Window, NULL, FALSE);
}

static
VOID
PaintRow(
    _Inout_ Canvas &Surface,
    _In_ ULONG Row,
    _In_ const RECT &Area)
{
    const HISTORY_ENTRY &Entry = History.Entries[List[Row]];
    const Theme &Style = Frame.CurrentTheme();
    const Palette &c = Style.Colors();
    BOOL Unread = !ShowCalls && HistoryIsUnread(&History, Entry.Number), Open = !ShowCalls && IsOpen(Entry.Number);
    WCHAR Line[200], When[64];
    RECT Box = Area, Mark;
    SIZE Size;
    PWSTR End;

    InflateRect(&Box, 0, -S(2));
    if (Open || (int)Row == ListView.Hot)
        Frame.GlassLight(Surface, Box, Open);
    if (Open)
    {
        SetRect(&Mark, Box.left, Box.top + S(18), Box.left + S(3), Box.bottom - S(18));
        Surface.FillRound(Mark, S(3) / 2.0f, c.Accent);
    }
    if (GetFocus() == ListView.Window && (int)Row == ListView.Hot)
        Surface.FrameRound(Box, (float)S(4), c.ControlStrongStroke, (float)S(1));

    FormatTime(&Entry.Time, FALSE, When);
    Size = Surface.MeasureText(When, Style.Font(TextStyle::Caption));
    SetRect(&Mark, Box.right - S(PHONE_TEXT_INSET) - Size.cx, Box.top + S(6), Box.right - S(PHONE_TEXT_INSET), Box.top + S(28));
    Frame.GlassWrite(Surface, When, Mark, TextStyle::Caption, Frame.GlassInk(TRUE), DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
    SetRect(&Mark, Box.left + S(PHONE_TEXT_INSET), Box.top + S(6), Mark.left - S(8), Box.top + S(28));
    Frame.GlassWrite(Surface, Entry.Number[0] ? Entry.Number : Text(IDS_UNKNOWN_NUMBER), Mark, Unread ? TextStyle::BodyStrong : TextStyle::Body,
                     Entry.Kind == HistoryMissed ? MissedColor() : Frame.GlassInk(FALSE), DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);

    if (Entry.Kind == HistoryMissed)
        wcscpy(Line, Text(IDS_KIND_MISSED));
    else if (HISTORY_IS_CALL(Entry.Kind) && Entry.Seconds)
        Format(Line, ARRAYSIZE(Line), IDS_KIND_LENGTH, Text(Entry.Kind == HistoryIncoming ? IDS_KIND_INCOMING : IDS_KIND_OUTGOING),
               Entry.Seconds / 60, Entry.Seconds % 60);
    else if (HISTORY_IS_CALL(Entry.Kind))
        wcscpy(Line, Text(Entry.Kind == HistoryIncoming ? IDS_KIND_DECLINED : IDS_KIND_NO_ANSWER));
    else
    {
        WCHAR Start[120] = { 0 };

        wcsncpy(Start, Entry.Text, ARRAYSIZE(Start) - 1);
        for (End = Start; *End; ++End)
        {
            if (*End == L'\n')
                *End = L' ';
        }
        if (Entry.Kind == HistorySent)
            Format(Line, ARRAYSIZE(Line), IDS_YOU, Start);
        else
            wcscpy(Line, Start);
    }
    SetRect(&Mark, Box.left + S(PHONE_TEXT_INSET), Box.top + S(28), Box.right - S(PHONE_TEXT_INSET + (Unread ? 16 : 0)), Box.bottom - S(6));
    Frame.GlassWrite(Surface, Line, Mark, TextStyle::Caption, Frame.GlassInk(!Unread), DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    if (Unread)
    {
        SetRect(&Mark, Box.right - S(PHONE_TEXT_INSET + 8), Box.top + S(35), Box.right - S(PHONE_TEXT_INSET), Box.top + S(43));
        Surface.FillEllipse(Mark, c.Accent);
    }
}

static
VOID
BubblePlace(
    _In_ const THREAD_ITEM &Item,
    _Out_ PRECT Box)
{
    int Width = Places.Thread.right - Places.Thread.left - S(8), Size = Item.Text.cx + S(24), Top = Item.Top - ThreadView.Position;
    BOOL Sent = History.Entries[Item.Entry].Kind == HistorySent;

    SetRect(Box, Sent ? Width - Size : 0, Top, Sent ? Width : Size, Top + Item.Text.cy + S(16));
}

static
VOID
PaintBubble(
    _Inout_ Canvas &Surface,
    _In_ const THREAD_ITEM &Item)
{
    const HISTORY_ENTRY &Entry = History.Entries[Item.Entry];
    const Theme &Style = Frame.CurrentTheme();
    const Palette &c = Style.Colors();
    BOOL Sent = Entry.Kind == HistorySent;
    WCHAR When[64];
    RECT Box, Area;

    BubblePlace(Item, &Box);
    Surface.FillRound(Box, (float)S(8), Sent ? c.Accent : c.Card);
    if (!Sent)
        Surface.FrameRound(Box, (float)S(8), c.CardBorder, (float)max(S(1), 1));
    SetRect(&Area, Box.left + S(12), Box.top + S(8), Box.left + S(12) + Item.Text.cx + 1, Box.bottom);
    Surface.Text(Entry.Text, Area, Style.Font(TextStyle::Body), Sent ? c.AccentText : c.Text, DT_WORDBREAK | DT_EDITCONTROL | DT_LEFT);
    FormatTime(&Entry.Time, TRUE, When);
    SetRect(&Area, 0, Box.bottom, Places.Thread.right - Places.Thread.left - S(8), Box.bottom + S(18));
    Surface.Text(When, Area, Style.Font(TextStyle::Caption), c.TextSecondary, DT_SINGLELINE | DT_VCENTER | (Sent ? DT_RIGHT : DT_LEFT));
}

static
VOID
PaintView(
    _In_ const SCROLL_VIEW *View)
{
    COLORREF Back = View == &ListView ? Frame.GlassBack() : Frame.PaneBack();
    WCHAR Search[4];
    PAINTSTRUCT Paint;
    RECT Client, Area, Rest;
    HDC Context;
    ULONG Index;
    int Length;

    Context = BeginPaint(View->Window, &Paint);
    GetClientRect(View->Window, &Client);
    SetRect(&Rest, 0, 0, Client.right - S(8), Client.bottom);
    /* Every row has its own surface, as one takes only a few texts on glass. A surface starts at 0, 0 wherever it is. */
    for (Index = 0; View == &ListView && Index < ListCount; ++Index)
    {
        SetRect(&Area, 0, (int)Index * S(ROW_HEIGHT) - View->Position, Rest.right, ((int)Index + 1) * S(ROW_HEIGHT) - View->Position);
        if (Area.bottom <= 0 || Area.top >= Client.bottom)
            continue;
        Canvas Surface(Context, Area);

        Rest.top = Area.bottom;
        OffsetRect(&Area, 0, -Area.top);
        Surface.Fill(Area, Back);
        PaintRow(Surface, Index, Area);
    }
    if (Rest.top < Rest.bottom)
    {
        Canvas Surface(Context, Rest);

        SetRect(&Area, 0, 0, Rest.right, Rest.bottom - Rest.top);
        Surface.Fill(Area, Back);
        for (Index = 0; View == &ThreadView && Index < ThreadCount; ++Index)
        {
            if (Thread[Index].Top - View->Position < Client.bottom && Thread[Index].Top + Thread[Index].Text.cy + S(34) > View->Position)
                PaintBubble(Surface, Thread[Index]);
        }
        if (View == &ListView && !ListCount)
        {
            SetRect(&Area, 0, S(16), Rest.right, S(60));
            GetWindowTextW(CONTROL(ID_SEARCH), Search, ARRAYSIZE(Search));
            Frame.GlassWrite(Surface, Text(Search[0] ? IDS_LIST_NOT_FOUND : ShowCalls ? IDS_LIST_NO_CALLS : IDS_LIST_NO_MESSAGES), Area,
                             TextStyle::Body, Frame.GlassInk(TRUE), DT_CENTER | DT_WORDBREAK);
        }
    }
    SetRect(&Area, Rest.right, 0, Client.right, Client.bottom);
    {
        Canvas Surface(Context, Area);

        SetRect(&Area, 0, 0, S(8), Client.bottom);
        Surface.Fill(Area, Back);
        if (View->Height > Client.bottom && Client.bottom > 0)
        {
            Length = max(MulDiv(Client.bottom, Client.bottom, View->Height), S(24));
            Area.top = MulDiv(View->Position, Client.bottom - Length, View->Height - Client.bottom);
            SetRect(&Area, S(8) - S(4), Area.top, S(8) - S(1), Area.top + Length);
            Surface.FillRound(Area, S(3) / 2.0f, Colors().TextTertiary);
        }
    }
    EndPaint(View->Window, &Paint);
}

static
VOID
OpenRow(
    _In_ int Row)
{
    const HISTORY_ENTRY *Entry;

    if (Row < 0 || (ULONG)Row >= ListCount)
        return;
    Entry = &History.Entries[List[Row]];
    if (!ShowCalls)
    {
        OpenConversation(Entry->Number);
        return;
    }
    SetWindowTextW(CONTROL(ID_NUMBER), Entry->Number);
    ShowDetail = TRUE;
    Refresh();
}

static
VOID
CopyMessage(
    _In_ POINT Screen)
{
    POINT Client = Screen;
    HGLOBAL Memory;
    PWSTR Target;
    PCWSTR Source;
    HMENU Menu;
    ULONG Index;
    RECT Box;
    UINT Chosen;

    ScreenToClient(ThreadView.Window, &Client);
    for (Index = 0; Index < ThreadCount; ++Index)
    {
        BubblePlace(Thread[Index], &Box);
        if (PtInRect(&Box, Client))
            break;
    }
    if (Index == ThreadCount)
        return;
    Source = History.Entries[Thread[Index].Entry].Text;
    Menu = CreatePopupMenu();
    AppendMenuW(Menu, MF_STRING, ID_COPY, Text(IDS_COPY));
    /* The history can grow while the menu is open */
    Memory = GlobalAlloc(GMEM_MOVEABLE, (wcslen(Source) * 2 + 1) * sizeof(WCHAR));
    Target = Memory ? (PWSTR)GlobalLock(Memory) : NULL;
    if (Target)
    {
        for (; *Source; ++Source)
        {
            if (*Source == L'\n')
                *Target++ = L'\r';
            *Target++ = *Source;
        }
        *Target = UNICODE_NULL;
        GlobalUnlock(Memory);
        Chosen = TrackPopupMenu(Menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, Screen.x, Screen.y, 0, Main, NULL);
        if (Chosen == ID_COPY && OpenClipboard(Main))
        {
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, Memory))
                Memory = NULL;
            CloseClipboard();
        }
    }
    if (Memory)
        GlobalFree(Memory);
    DestroyMenu(Menu);
}

static
VOID
MoveInList(
    _In_ int Row)
{
    RECT Client;

    Row = max(min(Row, (int)ListCount - 1), 0);
    GetClientRect(ListView.Window, &Client);
    ListView.Hot = Row;
    if (Row * S(ROW_HEIGHT) < ListView.Position)
        ScrollTo(&ListView, Row * S(ROW_HEIGHT));
    else if ((Row + 1) * S(ROW_HEIGHT) > ListView.Position + Client.bottom)
        ScrollTo(&ListView, (Row + 1) * S(ROW_HEIGHT) - Client.bottom);
    InvalidateRect(ListView.Window, NULL, FALSE);
}

static
VOID
ViewKey(
    _Inout_ SCROLL_VIEW *View,
    _In_ WPARAM Key)
{
    int Step = Key == VK_UP ? -1 : Key == VK_DOWN ? 1 : 0;
    RECT Client;

    GetClientRect(View->Window, &Client);
    if (Key == VK_PRIOR || Key == VK_NEXT)
        ScrollTo(View, View->Position + (Key == VK_NEXT ? Client.bottom : -Client.bottom));
    else if (Step && View == &ListView)
        MoveInList(ListView.Hot + Step);
    else if (Step)
        ScrollTo(View, View->Position + Step * S(40));
}

/* A finger moves the content, as nothing else would on a phone */
static
LRESULT
CALLBACK
ViewProcedure(
    _In_ HWND Handle,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    SCROLL_VIEW *View = Handle == ListView.Window ? &ListView : &ThreadView;
    TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, Handle, 0 };
    int Row, X = GET_X_LPARAM(LParam), Y = GET_Y_LPARAM(LParam);
    BOOL Open;

    switch (Message)
    {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
            PaintView(View);
            return 0;

        case WM_LBUTTONDOWN:
            View->Pressed = TRUE;
            View->Moved = FALSE;
            View->PressedAt = Y;
            View->PressedPosition = View->Position;
            SetCapture(Handle);
            return 0;

        case WM_MOUSEMOVE:
            if (View->Pressed)
            {
                View->Moved = View->Moved || abs(Y - View->PressedAt) > S(8);
                if (View->Moved)
                    ScrollTo(View, View->PressedPosition + View->PressedAt - Y);
            }
            Row = (Y + View->Position) / S(ROW_HEIGHT);
            if (View != &ListView || View->Moved || Row >= (int)ListCount)
                Row = -1;
            if (Row != View->Hot)
            {
                View->Hot = Row;
                InvalidateRect(Handle, NULL, FALSE);
            }
            TrackMouseEvent(&Track);
            return 0;

        case WM_MOUSELEAVE:
            View->Hot = -1;
            InvalidateRect(Handle, NULL, FALSE);
            return 0;

        case WM_LBUTTONUP:
            Open = View->Pressed && !View->Moved && View == &ListView && Y >= 0;
            Row = (Y + View->Position) / S(ROW_HEIGHT);
            if (Handle == GetCapture())
                ReleaseCapture();
            if (Open)
                OpenRow(Row);
            return 0;

        case WM_CAPTURECHANGED:
            View->Pressed = View->Moved = FALSE;
            return 0;

        case WM_MOUSEWHEEL:
            ScrollTo(View, View->Position - MulDiv(GET_WHEEL_DELTA_WPARAM(WParam), S(ROW_HEIGHT), WHEEL_DELTA));
            return 0;

        case WM_CONTEXTMENU:
            if (View == &ThreadView && LParam != -1)
                CopyMessage({ X, Y });
            return 0;

        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;

        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            InvalidateRect(Handle, NULL, FALSE);
            return 0;

        case WM_KEYDOWN:
            ViewKey(View, WParam);
            return 0;
    }
    return DefWindowProcW(Handle, Message, WParam, LParam);
}

static
BOOL
IsEdit(
    _In_ UINT Id)
{
    return Id == ID_SEARCH || Id == ID_NUMBER || Id == ID_TO || Id == ID_TEXT;
}

/* Puts a control where it belongs, or away if it has no place */
static
VOID
Place(
    _In_ UINT Id,
    _In_ const RECT &Area)
{
    HWND Control = CONTROL(Id);
    RECT Box = Area, Before;
    int Line;

    if (IsRectEmpty(&Box))
    {
        ShowWindow(Control, SW_HIDE);
        return;
    }
    if (IsEdit(Id))
    {
        InflateRect(&Box, -S(PHONE_TEXT_INSET), -S(8));
        Line = S(Id == ID_NUMBER ? 28 : 20);
        if (Id != ID_TEXT)
        {
            Box.top = (Area.top + Area.bottom - Line) / 2;
            Box.bottom = Box.top + Line;
        }
    }
    GetWindowRect(Control, &Before);
    MapWindowPoints(NULL, Main, (POINT *)&Before, 2);
    if (!EqualRect(&Before, &Box))
        MoveWindow(Control, Box.left, Box.top, Box.right - Box.left, Box.bottom - Box.top, TRUE);
    ShowWindow(Control, SW_SHOWNA);
}

static
VOID
SetFonts(VOID)
{
    const Theme &Style = Frame.CurrentTheme();
    UINT Id;

    for (Id = ID_FIRST; Id < ID_LAST; ++Id)
    {
        if (!IsEdit(Id))
            continue;
        SendMessageW(CONTROL(Id), WM_SETFONT, (WPARAM)Style.Font(Id == ID_NUMBER ? TextStyle::Subtitle : TextStyle::Body), TRUE);
        SendMessageW(CONTROL(Id), EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    }
    DeleteObject(EditBrushes[0]);
    DeleteObject(EditBrushes[1]);
    EditBrushes[0] = CreateSolidBrush(Colors().ControlFill);
    EditBrushes[1] = CreateSolidBrush(Colors().ControlFillFocus);
}

static
VOID
Refresh(VOID)
{
    PHONE_VIEW View = { 0 };
    WCHAR Search[80];
    RECT Client;
    UINT Index;

    if (!Created)
        return;
    ChangeDraft();
    GetClientRect(Main, &Client);
    if (IsRectEmpty(&Client))
        return;
    View.Width = Client.right;
    View.Height = Client.bottom;
    View.Caption = Frame.TitleHeight();
    View.Dpi = Frame.CurrentTheme().Dpi();
    View.Keyboard = KeyboardTop;
    View.Calls = ShowCalls != FALSE;
    View.Detail = ShowDetail != FALSE;
    View.NewMessage = WriteNew != FALSE;
    View.Conversation = Selected[0] != UNICODE_NULL;
    View.InCall = Call.State != CELLRADIO_CALL_NONE;
    View.Tones = Call.State == CELLRADIO_CALL_ACTIVE;
    PhoneArrange(&View, &Places);
    Frame.ExtendGlass();

    SetWindowTextW(CONTROL(ID_LIST_ACTION), Text(ShowCalls ? IDS_KEYPAD : IDS_NEW_MESSAGE));
    SetWindowTextW(CONTROL(ID_END), Text(IsRinging() ? IDS_DECLINE : IDS_END));
    Format(Search, ARRAYSIZE(Search), IDS_RETURN, CallNumber());
    SetWindowTextW(CONTROL(ID_RETURN), Search);
    Place(ID_SHOW_MESSAGES, Places.Tabs[0]);
    Place(ID_SHOW_CALLS, Places.Tabs[1]);
    Place(ID_RETURN, Places.CallBar);
    Place(ID_LIST_ACTION, Places.ListAction);
    Place(ID_SEARCH, Places.Search);
    Place(ID_LIST, Places.List);
    Place(ID_BACK, Places.Back);
    Place(ID_TITLE_ACTION, Places.TitleAction);
    Place(ID_NUMBER, Places.Number);
    Place(ID_TO, Places.To);
    Place(ID_DELETE, Places.Delete);
    for (Index = 0; Index < PHONE_KEY_COUNT; ++Index)
        Place(ID_KEY_FIRST + Index, Places.Keys[Index]);
    Place(ID_CALL, Places.Call);
    /* A call that does not ring has only the one button */
    if (IsRinging())
        Place(ID_ANSWER, Places.Answer);
    else
        ShowWindow(CONTROL(ID_ANSWER), SW_HIDE);
    if (!IsRinging() && !IsRectEmpty(&Places.End))
        OffsetRect(&Places.End, (Places.Answer.left - Places.End.left) / 2, 0);
    Place(ID_END, Places.End);
    Place(ID_THREAD, Places.Thread);
    Place(ID_TEXT, Places.Text);
    Place(ID_SEND, Places.Send);
    FillList();
    FillThread();
    EnableControls();
    if (!IsWindowVisible(GetFocus()) && GetForegroundWindow() == Main)
        SetFocus(Main);
    RedrawWindow(Main, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

static
VOID
PaintButton(
    _In_ const DRAWITEMSTRUCT *Item)
{
    static const WCHAR Keys[] = L"123456789*0#";
    static const PCWSTR Letters[PHONE_KEY_COUNT] = { L"", L"ABC", L"DEF", L"GHI", L"JKL", L"MNO", L"PQRS", L"TUV", L"WXYZ", L"", L"+", L"" };
    const Theme &Style = Frame.CurrentTheme();
    const Palette &c = Style.Colors();
    BOOL Key = Item->CtlID >= ID_KEY_FIRST && Item->CtlID < ID_KEY_FIRST + PHONE_KEY_COUNT, Tab = Item->CtlID <= ID_SHOW_CALLS;
    BOOL Glass = Item->CtlID <= ID_LIST_ACTION, Colored = FALSE;
    BOOL Pressed = (Item->itemState & ODS_SELECTED) != 0, Disabled = (Item->itemState & ODS_DISABLED) != 0, Hot = Item->hwndItem == HotButton;
    BOOL Current = Tab && (Item->CtlID == ID_SHOW_CALLS) == (ShowCalls != FALSE), Unread = FALSE;
    COLORREF Fill = c.ControlFill, Ink = c.Text;
    RECT Box = Item->rcItem, Part;
    WCHAR Name[160];
    SIZE Size;

    GetWindowTextW(Item->hwndItem, Name, ARRAYSIZE(Name));
    Canvas Surface(Item->hDC, Item->rcItem);

    Surface.Fill(Box, Glass ? Frame.GlassBack() : Frame.PaneBack());
    if (Tab)
    {
        Size = Surface.MeasureText(Name, Style.Font(TextStyle::BodyStrong));
        InflateRect(&Box, 0, -S(4));
        Box.right = min(Box.right, Box.left + Size.cx + 2 * S(PHONE_TEXT_INSET));
        if (Hot || Pressed)
            Frame.GlassLight(Surface, Box, Pressed);
        Part = Box;
        Part.left += S(PHONE_TEXT_INSET);
        Frame.GlassWrite(Surface, Name, Part, Current ? TextStyle::BodyStrong : TextStyle::Body, Frame.GlassInk(!Current),
                         DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        Unread = HistoryIsUnread(&History, Item->CtlID == ID_SHOW_MESSAGES ? L"" : NULL);
        if (Unread)
        {
            Part.left = min(Box.left + S(PHONE_TEXT_INSET) + Size.cx + S(3), Box.right - S(7));
            SetRect(&Part, Part.left, Box.top + S(8), Part.left + S(6), Box.top + S(14));
            Surface.FillEllipse(Part, c.Accent);
        }
        if (Current)
        {
            SetRect(&Part, (Box.left + Box.right) / 2 - S(10), Box.bottom - S(3), (Box.left + Box.right) / 2 + S(10), Box.bottom);
            Surface.FillRound(Part, S(3) / 2.0f, c.Accent);
        }
    }
    else
    {
        if (Item->CtlID == ID_ANSWER || Item->CtlID == ID_END)
        {
            Fill = CallColor(Item->CtlID == ID_ANSWER);
            Ink = Style.IsHighContrast() ? c.AccentText : RGB(255, 255, 255);
            Colored = TRUE;
        }
        else if (Item->CtlID == ID_CALL || Item->CtlID == ID_SEND || Item->CtlID == ID_RETURN || (Item->CtlID == ID_LIST_ACTION && !ShowCalls))
        {
            Fill = c.Accent;
            Ink = c.AccentText;
            Colored = TRUE;
        }
        if (Disabled)
        {
            Fill = c.ControlFill;
            Ink = c.TextDisabled;
            Colored = FALSE;
        }
        if (Glass && !Colored && Frame.OnGlass())
        {
            Ink = Frame.GlassInk(FALSE);
            Frame.GlassLight(Surface, Box, TRUE);
        }
        else
        {
            Surface.FillRound(Box, (float)S(4), Fill);
        }
        /* The light of the hover and of the press lies on the color of the button */
        if ((Hot || Pressed) && !Disabled)
            Surface.GlassFill(Box, (float)S(4), Ink, Pressed ? 0x30 : 0x18);
        /* Around a color it would make the button look smaller than its neighbors */
        if (!Colored && !(Glass && Frame.OnGlass()))
            Surface.FrameRound(Box, (float)S(4), c.ControlStroke, (float)max(S(1), 1));
        if (Key)
        {
            WCHAR Digit[2] = { Keys[Item->CtlID - ID_KEY_FIRST] };
            PCWSTR Below = Letters[Item->CtlID - ID_KEY_FIRST];
            BOOL Room = Box.bottom - Box.top >= S(44);

            Part = Box;
            if (*Below && Room)
                Part.bottom = Part.top + (Box.bottom - Box.top) * 5 / 8;
            Surface.Text(Digit, Part, Style.Font(TextStyle::Subtitle), Ink, DT_SINGLELINE | DT_CENTER | (*Below && Room ? DT_BOTTOM : DT_VCENTER));
            SetRect(&Part, Box.left, Part.bottom, Box.right, Box.bottom - S(4));
            if (Room)
                Surface.Text(Below, Part, Style.Font(TextStyle::Caption), c.TextSecondary, DT_SINGLELINE | DT_CENTER | DT_TOP);
        }
        else if (Glass && !Colored)
        {
            Frame.GlassWrite(Surface, Name, Box, TextStyle::Body, Ink, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS);
        }
        else
        {
            Surface.Text(Name, Box, Style.Font(TextStyle::Body), Ink, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS);
        }
    }
    if ((Item->itemState & ODS_FOCUS) && !(Item->itemState & ODS_NOFOCUSRECT))
        Surface.FrameRound(Box, (float)S(4), c.Text, (float)S(2));
}

static
VOID
TypeKey(
    _In_z_ PCWSTR Key)
{
    HWND Edit = CONTROL(ShowCalls ? ID_NUMBER : ID_TO);

    SendMessageW(Edit, EM_REPLACESEL, TRUE, (LPARAM)Key);
}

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

        case WM_LBUTTONDOWN:
            if (Id == ID_KEY_FIRST + KEY_ZERO && !(ShowCalls && Call.State))
            {
                PlusTyped = FALSE;
                SetTimer(Handle, TIMER_PLUS, PLUS_MILLISECONDS, NULL);
            }
            break;

        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED:
            KillTimer(Handle, TIMER_PLUS);
            break;

        case WM_TIMER:
            if (WParam == TIMER_PLUS)
            {
                KillTimer(Handle, TIMER_PLUS);
                PlusTyped = TRUE;
                TypeKey(L"+");
                return 0;
            }
            break;

        case WM_CHAR:
            if (ShowCalls && Call.State && wcschr(L"0123456789*#", (WCHAR)WParam) && WParam)
            {
                PressTone((WCHAR)WParam);
                return 0;
            }
            break;

        case WM_NCDESTROY:
            RemoveWindowSubclass(Handle, ButtonProcedure, Id);
            break;
    }
    return DefSubclassProc(Handle, Message, WParam, LParam);
}

/* An edit control with more than one line has no cue of its own */
static
LRESULT
CALLBACK
TextProcedure(
    _In_ HWND Handle,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam,
    _In_ UINT_PTR Id,
    _In_ DWORD_PTR Context)
{
    LRESULT Result = DefSubclassProc(Handle, Message, WParam, LParam);
    HGDIOBJ Before;
    HDC Device;
    RECT Area;

    UNREFERENCED_PARAMETER(Context);
    if (Message == WM_NCDESTROY)
        RemoveWindowSubclass(Handle, TextProcedure, Id);
    /* It takes the window for a dialog box, and would close it */
    if (Message == WM_GETDLGCODE && (WParam == VK_TAB || WParam == VK_ESCAPE))
        return Result & ~(DLGC_WANTALLKEYS | DLGC_WANTTAB);
    if (Message != WM_PAINT || GetWindowTextLengthW(Handle))
        return Result;
    Device = GetDC(Handle);
    SendMessageW(Handle, EM_GETRECT, 0, (LPARAM)&Area);
    Before = SelectObject(Device, Frame.CurrentTheme().Font(TextStyle::Body));
    SetBkMode(Device, TRANSPARENT);
    SetTextColor(Device, Colors().TextSecondary);
    DrawTextW(Device, Text(IDS_TEXT), -1, &Area, DT_SINGLELINE | DT_LEFT | DT_TOP | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(Device, Before);
    ReleaseDC(Handle, Device);
    return Result;
}

/* An edit control paints itself opaque, so without the focus its text is drawn here */
static
VOID
PaintSearch(VOID)
{
    const Palette &c = Colors();
    HWND Edit = CONTROL(ID_SEARCH);
    WCHAR Words[80];
    PAINTSTRUCT Paint;
    RECT Client, Area;
    HDC Context;
    BOOL Empty = !GetWindowTextW(Edit, Words, ARRAYSIZE(Words));

    Context = BeginPaint(Edit, &Paint);
    GetClientRect(Edit, &Client);
    SendMessageW(Edit, EM_GETRECT, 0, (LPARAM)&Area);
    {
        Canvas Surface(Context, Client);

        Surface.Fill(Client, SHELLFRAME_TRANSPARENT);
        Surface.GlassFill(Client, 0.0f, c.InputGlassFill, c.InputGlassFillOpacity);
        Frame.GlassWrite(Surface, Empty ? Text(IDS_SEARCH) : Words, Area, TextStyle::Body, Empty ? c.TextTertiary : c.Text,
                         DT_SINGLELINE | DT_LEFT | DT_TOP | DT_END_ELLIPSIS);
    }
    EndPaint(Edit, &Paint);
}

static
LRESULT
CALLBACK
SearchProcedure(
    _In_ HWND Handle,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam,
    _In_ UINT_PTR Id,
    _In_ DWORD_PTR Context)
{
    UNREFERENCED_PARAMETER(Context);
    if (Message == WM_NCDESTROY)
        RemoveWindowSubclass(Handle, SearchProcedure, Id);
    if ((Message == WM_PAINT || Message == WM_ERASEBKGND) && GetFocus() != Handle && Frame.FieldOnGlass())
    {
        if (Message == WM_PAINT)
            PaintSearch();
        return Message == WM_ERASEBKGND;
    }
    return DefSubclassProc(Handle, Message, WParam, LParam);
}

static
BOOL
CreateControls(VOID)
{
    static const WCHAR Keys[] = L"123456789*0#";
    static const struct
    {
        UINT Id;
        UINT Name;
        DWORD Style;
    } Kinds[] =
    {
        { ID_SHOW_MESSAGES, IDS_MESSAGES, 0 },
        { ID_SHOW_CALLS, IDS_CALLS, 0 },
        { ID_RETURN, 0, 0 },
        { ID_LIST_ACTION, 0, 0 },
        { ID_SEARCH, IDS_SEARCH, ES_AUTOHSCROLL },
        { ID_LIST, 0, 0 },
        { ID_BACK, IDS_BACK, 0 },
        { ID_TITLE_ACTION, IDS_CALL, 0 },
        { ID_NUMBER, IDS_NUMBER, ES_AUTOHSCROLL },
        { ID_TO, IDS_TO, ES_AUTOHSCROLL },
        { ID_DELETE, IDS_DELETE, 0 },
        { ID_CALL, IDS_CALL, 0 },
        { ID_ANSWER, IDS_ANSWER, 0 },
        { ID_END, IDS_END, 0 },
        { ID_THREAD, 0, 0 },
        { ID_TEXT, 0, ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN },
        { ID_SEND, IDS_SEND, 0 },
    };
    WCHAR Key[2] = { 0 };
    PCWSTR Class, Name;
    DWORD Style;
    ULONG Index;
    BOOL Button;
    UINT Id;

    for (Id = ID_FIRST; Id < ID_LAST; ++Id)
    {
        for (Index = 0; Index < ARRAYSIZE(Kinds) && Kinds[Index].Id != Id; ++Index)
            ;
        Button = !IsEdit(Id) && Id != ID_LIST && Id != ID_THREAD;
        Class = Button ? WC_BUTTONW : IsEdit(Id) ? WC_EDITW : L"LiberNT.Phone.View";
        Style = Button ? BS_OWNERDRAW : Kinds[Index].Style;
        Name = L"";
        if (Id >= ID_KEY_FIRST && Id < ID_KEY_FIRST + PHONE_KEY_COUNT)
        {
            Key[0] = Keys[Id - ID_KEY_FIRST];
            Name = Key;
        }
        else
        {
            ASSERT(Index < ARRAYSIZE(Kinds));
            if (Kinds[Index].Name)
                Name = Text(Kinds[Index].Name);
        }
        CONTROL(Id) = CreateWindowExW(0, Class, Button ? Name : L"", WS_CHILD | WS_TABSTOP | Style, 0, 0, 0, 0, Main, (HMENU)(ULONG_PTR)Id,
                                      Instance, NULL);
        if (!CONTROL(Id))
            return FALSE;
        if (Button)
            SetWindowSubclass(CONTROL(Id), ButtonProcedure, Id, 0);
        else if (Id == ID_TEXT)
            SetWindowSubclass(CONTROL(Id), TextProcedure, Id, 0);
        else if (IsEdit(Id))
            SendMessageW(CONTROL(Id), EM_SETCUEBANNER, TRUE, (LPARAM)Name);
        if (Id == ID_SEARCH)
            SetWindowSubclass(CONTROL(Id), SearchProcedure, Id, 0);
    }
    ListView.Window = CONTROL(ID_LIST);
    ThreadView.Window = CONTROL(ID_THREAD);
    ListView.Hot = ThreadView.Hot = -1;
    /* The frame of the focus shows once the keyboard is used */
    SendMessageW(Main, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
    SendMessageW(CONTROL(ID_SEARCH), EM_LIMITTEXT, 79, 0);
    SendMessageW(CONTROL(ID_NUMBER), EM_LIMITTEXT, CELLRADIO_NUMBER_LENGTH, 0);
    SendMessageW(CONTROL(ID_TO), EM_LIMITTEXT, PDU_NUMBER_LENGTH + 1, 0);
    SendMessageW(CONTROL(ID_TEXT), EM_LIMITTEXT, MESSAGE_LENGTH, 0);
    return TRUE;
}

static
VOID
ShowPage(
    _In_ BOOL Calls,
    _In_ BOOL Detail)
{
    if (Calls != ShowCalls)
    {
        SetWindowTextW(CONTROL(ID_SEARCH), L"");
        ListView.Position = 0;
    }
    ShowCalls = Calls;
    ShowDetail = Detail;
    Refresh();
    MarkSeen();
}

static
VOID
GoBack(VOID)
{
    WriteNew = FALSE;
    ShowPage(ShowCalls, FALSE);
}

static
VOID
Accept(VOID)
{
    HWND Focus = GetFocus();
    int Id = GetDlgCtrlID(Focus);

    if (Focus == CONTROL(ID_LIST))
        OpenRow(ListView.Hot);
    else if (Focus == CONTROL(ID_NUMBER) && IsWindowEnabled(CONTROL(ID_CALL)))
        SendMessageW(CONTROL(ID_CALL), BM_CLICK, 0, 0);
    else if (Focus == CONTROL(ID_TO))
        SetFocus(CONTROL(ID_TEXT));
    else if (Id >= ID_FIRST && Id < ID_LAST && !IsEdit(Id) && Id != ID_THREAD)
        SendMessageW(Focus, BM_CLICK, 0, 0);
}

static
VOID
Command(
    _In_ UINT Id)
{
    WCHAR Buffer[CELLRADIO_NUMBER_LENGTH + 1] = { 0 };
    HWND Edit;

    if (Id >= ID_KEY_FIRST && Id < ID_KEY_FIRST + PHONE_KEY_COUNT)
    {
        GetWindowTextW(CONTROL(Id), Buffer, 2);
        if (ShowCalls && Call.State)
            PressTone(Buffer[0]);
        else if (Id != ID_KEY_FIRST + KEY_ZERO || !PlusTyped)
            TypeKey(Buffer);
        PlusTyped = FALSE;
        return;
    }
    switch (Id)
    {
        case ID_SHOW_MESSAGES:
        case ID_SHOW_CALLS:
            ShowPage(Id == ID_SHOW_CALLS, FALSE);
            break;

        case ID_RETURN:
            ShowPage(TRUE, TRUE);
            break;

        case ID_LIST_ACTION:
            WriteNew = !ShowCalls;
            if (WriteNew)
                SetState(L"");
            ShowPage(ShowCalls, TRUE);
            SetFocus(CONTROL(ShowCalls ? ID_NUMBER : ID_TO));
            break;

        case IDCANCEL:
        case ID_BACK:
            if (ShowDetail || WriteNew)
                GoBack();
            break;

        case IDOK:
            Accept();
            break;

        case ID_TITLE_ACTION:
            StartCall(Selected);
            break;

        case ID_DELETE:
            Edit = CONTROL(ShowCalls ? ID_NUMBER : ID_TO);
            SendMessageW(Edit, WM_CHAR, VK_BACK, 1);
            break;

        case ID_CALL:
            GetWindowTextW(CONTROL(ID_NUMBER), Buffer, ARRAYSIZE(Buffer));
            StartCall(Buffer);
            break;

        case ID_ANSWER:
            if (IsRinging())
                Requests[CELLRADIO_CLASS_CALLS] = PhoneAnswer(Radio, Call.Id);
            Poll();
            break;

        case ID_END:
            if (Call.State)
                PhoneEnd(Radio, Call.Id);
            break;

        case ID_SEND:
            StartSend();
            break;
    }
}

/* A button of a notification, or the notification itself */
static
VOID
Notified(
    _In_ TOAST_ACTION Action,
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Body)
{
    Poll();
    switch (Action)
    {
        case ToastOpen:
            ComeForward();
            ShowPage(FALSE, TRUE);
            if (*Number)
                OpenConversation(Number);
            break;

        case ToastReply:
            MarkRead(Number);
            if (*Body)
                QueueMessage(Number, Body);
            EnableControls();
            break;

        case ToastRead:
            MarkRead(Number);
            break;

        case ToastCalls:
            ComeForward();
            ShowPage(TRUE, Call.State != CELLRADIO_CALL_NONE);
            break;

        case ToastAnswer:
            ComeForward();
            ShowPage(TRUE, Call.State != CELLRADIO_CALL_NONE);
            Command(ID_ANSWER);
            break;

        case ToastDecline:
            if (IsRinging())
                Command(ID_END);
            break;

        default:
            break;
    }
}

void
PhoneWindow::OnCreate()
{
    Main = m_hwnd;
    if (!CreateControls())
        return;
    LoadHistory();
    Created = TRUE;
    OnThemeChanged();
    NotifyStart(Text(IDS_TITLE), Notified);
    /* From a run that did not end well */
    NotifyRemove(GROUP_CALL);
    if (!WTSRegisterSessionNotification(m_hwnd, NOTIFY_FOR_THIS_SESSION))
        DPRINT1("phone: the window will not come when the user unlocks: %lu\n", GetLastError());
    Poll();
}

void
PhoneWindow::OnThemeChanged()
{
    RECT Client;

    if (!Created)
        return;
    SetFonts();
    GetClientRect(m_hwnd, &Client);
    OnLayout(Client);
}

void
PhoneWindow::OnLayout(
    const RECT &Client)
{
    UINT Dpi = GetDpiForWindow(m_hwnd);

    if (!Created || IsRectEmpty(&Client))
        return;
    /* A phone is held close to the eyes, but its pixels are small: what fits a phone fills the screen */
    if (IsZoomed(m_hwnd) && GetSystemMetrics(SM_CXSCREEN) < GetSystemMetrics(SM_CYSCREEN))
        Dpi = max(Dpi, (UINT)min(MulDiv(Client.right, 96, PHONE_WIDTH), MulDiv(Client.bottom, 96, PHONE_HEIGHT)));
    if (Dpi != m_Theme.Dpi())
    {
        SetScale(Dpi);
        SetFonts();
    }
    KeyboardTop = FindKeyboard();
    Refresh();
}

static
VOID
PaintField(
    _Inout_ Canvas &Surface,
    _In_ UINT Id,
    _In_ const RECT &Area)
{
    const Palette &c = Colors();
    BOOL Focused = GetFocus() == CONTROL(Id);
    RECT Line;

    if (IsRectEmpty(&Area))
        return;
    if (Id == ID_SEARCH && !Focused && Frame.FieldOnGlass())
    {
        Surface.GlassFill(Area, (float)S(4), c.InputGlassFill, c.InputGlassFillOpacity);
        Surface.GlassFill(Area, (float)S(4), c.InputGlassStroke, c.InputGlassStrokeOpacity, (float)max(S(1), 1));
        return;
    }
    Surface.FillRound(Area, (float)S(4), Focused ? c.ControlFillFocus : c.ControlFill);
    Surface.FrameRound(Area, (float)S(4), c.ControlStroke, (float)max(S(1), 1));
    SetRect(&Line, Area.left + S(3), Area.bottom - (Focused ? S(2) : max(S(1), 1)), Area.right - S(3), Area.bottom);
    Surface.Fill(Line, Focused ? c.Accent : c.ControlStrongStroke);
    if (Id == ID_SEARCH && Frame.OnGlass())
    {
        Line = Area;
        InflateRect(&Line, -S(4), -S(2));
        Surface.Graphics().Flush(Gdiplus::FlushIntentionSync);
        MarkGlassContent(Surface.Dc(), Line);
    }
}

void
PhoneWindow::OnPaint(
    Canvas &Surface,
    const RECT &Client)
{
    const Palette &c = Colors();
    RECT Name = { S(16), 0, Client.right, CaptionHeight() }, Pane = Places.Pane;
    WCHAR Buffer[160];

    Surface.Fill(Client, GlassBack());
    if (!IsRectEmpty(&Pane))
    {
        /* Only the upper left corner is round, the others are outside */
        Pane.right += PaneRadius();
        Pane.bottom += PaneRadius();
        Surface.FillRound(Pane, (float)PaneRadius(), PaneBack());
    }
    if (Name.bottom)
        GlassWrite(Surface, Text(IDS_TITLE), Name, TextStyle::Caption, GlassInk(!IsActive()), DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    GlassWrite(Surface, StatusLine, Places.Status, TextStyle::Caption, GlassInk(TRUE), DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS);
    if (!IsRectEmpty(&Places.ListTitle))
        GlassWrite(Surface, Text(ShowCalls ? IDS_RECENT_CALLS : IDS_MESSAGES), Places.ListTitle, TextStyle::Subtitle, GlassInk(FALSE),
                   DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    if (Places.Wide && !OnGlass())
        Surface.Line(Places.Pane.left, Places.Pane.top, Places.Pane.left, Places.Pane.bottom, c.Divider);
    if (!IsRectEmpty(&Places.Title))
    {
        Surface.Text(ShowCalls ? Text(Call.State ? IDS_CALL : IDS_KEYPAD) : WriteNew ? Text(IDS_NEW_MESSAGE) : Selected, Places.Title,
                     m_Theme.Font(TextStyle::Subtitle), c.Text, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    }
    else if (Places.Wide)
    {
        Surface.Text(Text(IDS_CHOOSE), Places.Pane, m_Theme.Font(TextStyle::Body), c.TextSecondary, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }
    PaintField(Surface, ID_SEARCH, Places.Search);
    PaintField(Surface, ID_NUMBER, Places.Number);
    PaintField(Surface, ID_TO, Places.To);
    PaintField(Surface, ID_TEXT, Places.Text);
    if (!IsRectEmpty(&Places.SendState))
        Surface.Text(SendState, Places.SendState, m_Theme.Font(TextStyle::Caption), c.TextSecondary, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    if (!IsRectEmpty(&Places.CallNumber))
    {
        CallStateText(Buffer, ARRAYSIZE(Buffer));
        Surface.Text(CallNumber(), Places.CallNumber, m_Theme.Font(TextStyle::Title), c.Text, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS);
        Surface.Text(Buffer, Places.CallState, m_Theme.Font(TextStyle::Body), c.TextSecondary, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }
    if (!IsRectEmpty(&Places.Tones))
        Surface.Text(TonesShown, Places.Tones, m_Theme.Font(TextStyle::Subtitle), c.Text, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
}

/* Also one that is not ready yet */
static
BOOL
HasRadio(VOID)
{
    ULONG Length = 0;

    if (Radio != INVALID_HANDLE_VALUE)
        return TRUE;
    return CM_Get_Device_Interface_List_SizeW(&Length, (LPGUID)&GUID_DEVINTERFACE_CELLRADIO, NULL, CM_GET_DEVICE_INTERFACE_LIST_ALL_DEVICES) == CR_SUCCESS &&
           Length > 1;
}

LRESULT
PhoneWindow::HandleMessage(
    UINT Message,
    WPARAM WParam,
    LPARAM LParam)
{
    MINMAXINFO *Sizes;
    UINT Id;

    switch (Message)
    {
        case WM_GETMINMAXINFO:
            Sizes = (MINMAXINFO *)LParam;
            Sizes->ptMinTrackSize.x = MulDiv(320, GetDpiForWindow(m_hwnd), 96);
            Sizes->ptMinTrackSize.y = MulDiv(480, GetDpiForWindow(m_hwnd), 96);
            return 0;

        case WM_NEWS:
            Poll();
            /* A call that rings without a notification needs the timer */
            if (Rings)
                SetTimer(m_hwnd, TIMER_LOOK, LOOK_MILLISECONDS, NULL);
            return 0;

        case WM_COME:
            ComeForward();
            if (WParam)
                ShowPage(FALSE, FALSE);
            return 0;

        case WM_WTSSESSION_CHANGE:
            if (WParam == WTS_SESSION_UNLOCK && ComeAtUnlock)
            {
                ComeAtUnlock = FALSE;
                ComeForward();
            }
            return 0;

        case WM_TIMER:
            if (WParam == TIMER_LOOK)
            {
                Look();
                if (!IsWindowVisible(m_hwnd) && !Rings)
                    KillTimer(m_hwnd, TIMER_LOOK);
            }
            return 0;

        case WM_CHAR:
            if (ShowCalls && Call.State && WParam && wcschr(L"0123456789*#", (WCHAR)WParam))
                PressTone((WCHAR)WParam);
            return 0;

        /* The program stays, to tell about calls and messages */
        case WM_CLOSE:
            SaveDraft();
            SettingsSaveWindow(m_hwnd, ShowCalls);
            if (!HasRadio())
                break;
            ShowWindow(m_hwnd, SW_HIDE);
            return 0;

        case WM_ENDSESSION:
            if (WParam)
            {
                SaveDraft();
                if (IsWindowVisible(m_hwnd))
                    SettingsSaveWindow(m_hwnd, ShowCalls);
            }
            return 0;

        case WM_DRAWITEM:
            PaintButton((const DRAWITEMSTRUCT *)LParam);
            return TRUE;

        case WM_CTLCOLOREDIT:
            Id = GetFocus() == (HWND)LParam;
            SetTextColor((HDC)WParam, Colors().Text);
            SetBkColor((HDC)WParam, Id ? Colors().ControlFillFocus : Colors().ControlFill);
            return (LRESULT)EditBrushes[Id];

        case WM_COMMAND:
            Id = LOWORD(WParam);
            if (!LParam || (!IsEdit(Id) && (HIWORD(WParam) == BN_CLICKED || HIWORD(WParam) == BN_DOUBLECLICKED)))
            {
                Command(Id);
                /* The digits of a keyboard should keep going into the field */
                if (LParam && LastEdit && IsWindowVisible(LastEdit))
                    SetFocus(LastEdit);
                return 0;
            }
            if (HIWORD(WParam) == EN_SETFOCUS || HIWORD(WParam) == EN_KILLFOCUS)
            {
                LastEdit = (HWND)LParam;
                InvalidateRect(m_hwnd, NULL, FALSE);
                InvalidateRect((HWND)LParam, NULL, TRUE);
            }
            if (Id == ID_SEARCH && HIWORD(WParam) == EN_CHANGE && Created)
                FillList();
            return 0;

        case WM_SETFOCUS:
            if (LastEdit && IsWindowVisible(LastEdit))
                SetFocus(LastEdit);
            return 0;

        case WM_DESTROY:
            KillTimer(m_hwnd, TIMER_LOOK);
            WTSUnRegisterSessionNotification(m_hwnd);
            NotifyStop();
            PostQuitMessage(0);
            break;
    }
    return FrameWindow::HandleMessage(Message, WParam, LParam);
}

/* The program that is running already shows its window */
static
VOID
CallOther(
    _In_ BOOL Messages)
{
    HWND Other = NULL;
    DWORD Process;
    ULONG Try;

    /* It may still be starting */
    for (Try = 0; Try < 50 && !Other; ++Try)
    {
        if (Try)
            Sleep(100);
        Other = FindWindowW(L"LiberNT.Phone", NULL);
    }
    if (!Other)
        return;
    GetWindowThreadProcessId(Other, &Process);
    AllowSetForegroundWindow(Process);
    PostMessageW(Other, WM_COME, Messages, 0);
}

static
BOOL
CreateMainWindow(VOID)
{
    int Width, Height;
    RECT Work, Area;
    BOOL Calls;

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
    Width = min(WINDOW_WIDTH, MulDiv(Work.right - Work.left, 96, GetDpiForSystem()));
    Height = min(WINDOW_HEIGHT, MulDiv(Work.bottom - Work.top, 96, GetDpiForSystem()));
    if (!Frame.Create(L"LiberNT.Phone", Text(IDS_TITLE), LoadIconW(NULL, IDI_APPLICATION), Width, Height, SW_HIDE) || !Created)
        return FALSE;
    if (!SettingsLoadWindow(Main, &Calls, &Maximize))
    {
        GetWindowRect(Main, &Area);
        SetWindowPos(Main, NULL, max(Work.left, min(Area.left, Work.right - (Area.right - Area.left))),
                     max(Work.top, min(Area.top, Work.bottom - (Area.bottom - Area.top))), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    /* Fills the screen of a phone, a larger one shows a window */
    if (GetSystemMetrics(SM_CXSCREEN) < GetSystemMetrics(SM_CYSCREEN))
        Maximize = TRUE;
    if (!Call.State)
        ShowPage(Calls, FALSE);
    return TRUE;
}

/*
 * /background: started when the user signs in, to receive calls and messages
 * -ToastActivated: started by a notification, which then says what it wants
 * /messages: starts with the messages
 */
int
WINAPI
wWinMain(
    _In_ HINSTANCE This,
    _In_opt_ HINSTANCE Previous,
    _In_ PWSTR CommandLine,
    _In_ int Show)
{
    BOOL AtSignIn = wcsstr(CommandLine, L"/background") != NULL, Hidden = AtSignIn || wcsstr(CommandLine, L"-ToastActivated");
    BOOL Messages = wcsstr(CommandLine, L"/messages") != NULL;
    WNDCLASSEXW Class = { sizeof(Class) };
    HANDLE Listener;
    MSG Message;

    UNREFERENCED_PARAMETER(Previous);
    Instance = This;
    CreateMutexW(NULL, FALSE, L"LiberNT.Phone");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (!Hidden)
            CallOther(Messages);
        return 0;
    }
    Radio = PhoneOpen();
    /* A computer without a cellular radio has nothing to wait for */
    if (AtSignIn && !HasRadio())
        return 0;
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)))
        return 1;
    Class.lpfnWndProc = ViewProcedure;
    Class.hInstance = This;
    Class.hCursor = LoadCursorW(NULL, IDC_ARROW);
    Class.lpszClassName = L"LiberNT.Phone.View";
    if (!RegisterClassExW(&Class) || !Startup())
        return 1;
    if (!CreateMainWindow())
    {
        Shutdown();
        return 1;
    }
    Listener = CreateThread(NULL, 0, Listen, NULL, 0, NULL);
    if (Listener)
        CloseHandle(Listener);
    if (Show == SW_SHOWMAXIMIZED)
        Maximize = TRUE;
    if (!Hidden)
        SendMessageW(Main, WM_COME, Messages, 0);
    while (GetMessageW(&Message, NULL, 0, 0) > 0)
    {
        if (IsDialogMessageW(Main, &Message))
            continue;
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }
    if (Radio != INVALID_HANDLE_VALUE)
        PhoneClose(Radio);
    Shutdown();
    CoUninitialize();
    return 0;
}
