/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Window with the keypad and the text messages
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <windowsx.h>
#include <shlobj.h>
#include <stdlib.h>
#include <wchar.h>
#include <libernt/drivers/qccell.h>
#include "pdu.h"
#include "client.h"
#include "resource.h"

#define TIMER_POLL                  1
#define POLL_MILLISECONDS           250
#define RING_MILLISECONDS           3000
#define PART_MILLISECONDS           300000
#define MESSAGE_LENGTH              1000
#define PENDING_COUNT               64
#define WINDOW_WIDTH                400
#define WINDOW_HEIGHT               680

enum
{
    ID_STATUS = 200,
    ID_SHOW_KEYPAD,
    ID_SHOW_MESSAGES,
    ID_NUMBER,
    ID_CALL_STATE,
    ID_KEY_FIRST,
    ID_CALL = ID_KEY_FIRST + 12,
    ID_END,
    ID_HISTORY,
    ID_TO,
    ID_TEXT,
    ID_SEND,
    ID_SEND_STATE,
    ID_LAST
};

static HINSTANCE Instance;
static HWND Window;
static HWND Controls[ID_LAST - ID_STATUS];
static HFONT Font, LargeFont;
static UINT Dpi = 96;
/* Pixels per 96th of an inch, more if the window has room for it */
static UINT Scale;
static BOOL ShowMessages;

static HANDLE Radio = INVALID_HANDLE_VALUE;
static QCCELL_STATUS Status;
static QCCELL_CALL Call;
static DWORD CallStarted;
static DWORD LastRing;

/* The requests that the modem works on, 0 = none, and the message that is being sent */
static ULONG Requests[QCCELL_REQUEST_CLASSES];
static WCHAR SendTo[QCCELL_NUMBER_LENGTH + 1];
static WCHAR SendText[MESSAGE_LENGTH + 1];
static ULONG SendPart, SendCount;
static UCHAR SendReference;

/* Parts of long messages that are not complete */
static PDU_MESSAGE Pending[PENDING_COUNT];
static DWORD PendingSince[PENDING_COUNT];

#define CONTROL(Id) Controls[(Id) - ID_STATUS]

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

/* Does not flicker when nothing changes */
static
VOID
SetText(
    _In_ UINT Id,
    _In_z_ PCWSTR New)
{
    WCHAR Old[256];

    GetWindowTextW(CONTROL(Id), Old, ARRAYSIZE(Old));
    if (wcscmp(Old, New))
        SetWindowTextW(CONTROL(Id), New);
}

static
BOOL
OpenHistory(
    _In_ DWORD Access,
    _In_ DWORD Creation,
    _Out_ PHANDLE File)
{
    WCHAR Path[MAX_PATH];

    *File = INVALID_HANDLE_VALUE;
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, SHGFP_TYPE_CURRENT, Path)) || wcslen(Path) > MAX_PATH - 32)
        return FALSE;
    wcscat(Path, L"\\Phone");
    CreateDirectoryW(Path, NULL);
    wcscat(Path, L"\\messages.txt");
    *File = CreateFileW(Path, Access, FILE_SHARE_READ, NULL, Creation, FILE_ATTRIBUTE_NORMAL, NULL);
    return *File != INVALID_HANDLE_VALUE;
}

static
VOID
ShowHistory(
    _In_z_ PCWSTR New)
{
    HWND History = CONTROL(ID_HISTORY);

    SendMessageW(History, EM_SETSEL, GetWindowTextLengthW(History), GetWindowTextLengthW(History));
    SendMessageW(History, EM_REPLACESEL, FALSE, (LPARAM)New);
    SendMessageW(History, EM_SCROLLCARET, 0, 0);
}

static
VOID
LoadHistory(VOID)
{
    LARGE_INTEGER Size;
    PWSTR Content;
    HANDLE File;
    DWORD Bytes;

    if (!OpenHistory(GENERIC_READ, OPEN_EXISTING, &File))
        return;
    if (GetFileSizeEx(File, &Size) && Size.QuadPart < 0x1000000)
    {
        Content = malloc(Size.LowPart + sizeof(WCHAR));
        if (Content && ReadFile(File, Content, Size.LowPart, &Bytes, NULL))
        {
            Content[Bytes / sizeof(WCHAR)] = UNICODE_NULL;
            /* Behind the byte order mark */
            ShowHistory(Content + (Bytes >= sizeof(WCHAR)));
        }
        free(Content);
    }
    CloseHandle(File);
}

static
VOID
AddHistory(
    _In_ UINT Direction,
    _In_z_ PCWSTR Number,
    _In_ const SYSTEMTIME *Time,
    _In_z_ PCWSTR Body)
{
    static WCHAR Entry[MESSAGE_LENGTH * 2 + 256];
    static const WCHAR Mark = 0xfeff;
    WCHAR When[64], Clock[32];
    LARGE_INTEGER Size;
    DWORD Bytes = 0, Length, Written;
    BOOL Saved = FALSE;
    HANDLE File;

    GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, Time, NULL, When, ARRAYSIZE(When) - ARRAYSIZE(Clock) - 1);
    GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, Time, NULL, Clock, ARRAYSIZE(Clock));
    wcscat(When, L" ");
    wcscat(When, Clock);
    Format(Entry, 256, Direction, Number, When);
    wcscat(Entry, L"\r\n");
    Length = wcslen(Entry);
    /* An edit control needs both characters at the end of a line */
    for (; *Body && Length < ARRAYSIZE(Entry) - 8; ++Body)
    {
        if (*Body == L'\r')
            continue;
        if (*Body == L'\n')
            Entry[Length++] = L'\r';
        Entry[Length++] = *Body;
    }
    Entry[Length] = UNICODE_NULL;
    wcscat(Entry, L"\r\n\r\n");
    ShowHistory(Entry);

    if (OpenHistory(FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, OPEN_ALWAYS, &File))
    {
        Length = wcslen(Entry) * sizeof(WCHAR);
        Saved = GetFileSizeEx(File, &Size) && (Size.QuadPart || WriteFile(File, &Mark, sizeof(Mark), &Written, NULL)) &&
                WriteFile(File, Entry, Length, &Bytes, NULL) && Bytes == Length;
        CloseHandle(File);
    }
    if (!Saved)
        SetText(ID_SEND_STATE, Text(IDS_NOT_SAVED));
}

/* The time of the sender's service center becomes the time here */
static
VOID
MessageTime(
    _In_ const PDU_MESSAGE *Message,
    _Out_ PSYSTEMTIME Local)
{
    SYSTEMTIME Time = { Message->Year, Message->Month, 0, Message->Day, Message->Hour, Message->Minute, Message->Second };
    ULARGE_INTEGER Value;
    FILETIME File;

    if (SystemTimeToFileTime(&Time, &File))
    {
        Value.LowPart = File.dwLowDateTime;
        Value.HighPart = File.dwHighDateTime;
        Value.QuadPart -= Message->ZoneMinutes * 600000000LL;
        File.dwLowDateTime = Value.LowPart;
        File.dwHighDateTime = Value.HighPart;
        if (FileTimeToSystemTime(&File, &Time) && SystemTimeToTzSpecificLocalTime(NULL, &Time, Local))
            return;
    }
    GetLocalTime(Local);
}

/* Joins the parts that belong to this one. Missing ones are left out if the message is given up. */
static
VOID
FinishMessage(
    _In_ ULONG First,
    _In_ BOOL GiveUp)
{
    static WCHAR Whole[MESSAGE_LENGTH + 1];
    PDU_MESSAGE Message = Pending[First];
    WCHAR Notice[160];
    SYSTEMTIME Time;
    ULONG Part, Index, Found = 0;
    ULONG Places[PDU_PART_COUNT];

    for (Part = 1; Part <= Message.PartCount; ++Part)
    {
        Places[Part - 1] = PENDING_COUNT;
        for (Index = 0; Index < PENDING_COUNT; ++Index)
        {
            if (Pending[Index].Part == Part && Pending[Index].PartCount == Message.PartCount && Pending[Index].Reference == Message.Reference &&
                !wcscmp(Pending[Index].Sender, Message.Sender))
            {
                Places[Part - 1] = Index;
                ++Found;
                break;
            }
        }
    }
    if (Found < Message.PartCount && !GiveUp)
        return;

    Whole[0] = UNICODE_NULL;
    for (Part = 0; Part < Message.PartCount; ++Part)
    {
        PCWSTR More = Places[Part] < PENDING_COUNT ? Pending[Places[Part]].Text : Text(IDS_MISSING_PART);

        if (wcslen(Whole) + wcslen(More) <= MESSAGE_LENGTH)
            wcscat(Whole, More);
        if (Places[Part] < PENDING_COUNT)
            Pending[Places[Part]].Part = 0;
    }
    MessageTime(&Message, &Time);
    AddHistory(IDS_FROM, Message.Sender[0] ? Message.Sender : Text(IDS_UNKNOWN_NUMBER), &Time, Whole);
    Format(Notice, ARRAYSIZE(Notice), IDS_NEW_MESSAGE, Message.Sender);
    SetText(ID_SEND_STATE, Notice);
    MessageBeep(MB_ICONINFORMATION);
    FlashWindow(Window, TRUE);
}

static
VOID
ReadMessages(VOID)
{
    PDU_MESSAGE Message;
    ULONG Index, Oldest;

    for (;;)
    {
        for (Index = Oldest = 0; Index < PENDING_COUNT && Pending[Index].Part; ++Index)
        {
            if (GetTickCount() - PendingSince[Index] > GetTickCount() - PendingSince[Oldest])
                Oldest = Index;
        }
        if (Index == PENDING_COUNT)
        {
            FinishMessage(Oldest, TRUE);
            continue;
        }
        if (!PhoneReadMessage(Radio, &Message))
            break;
        /* A part that this phone cannot read */
        if (!Message.Part || !Message.PartCount)
            continue;
        Pending[Index] = Message;
        PendingSince[Index] = GetTickCount();
        FinishMessage(Index, FALSE);
    }
    for (Index = 0; Index < PENDING_COUNT; ++Index)
    {
        if (Pending[Index].Part && GetTickCount() - PendingSince[Index] > PART_MILLISECONDS)
            FinishMessage(Index, TRUE);
    }
}

static
VOID
SendNextPart(VOID)
{
    Requests[QCCELL_CLASS_MESSAGES] = PhoneSendPart(Radio, SendTo, SendText, SendReference, SendPart);
    if (Requests[QCCELL_CLASS_MESSAGES])
    {
        SetText(ID_SEND_STATE, Text(IDS_SENDING));
        return;
    }
    SetText(ID_SEND_STATE, Text(IDS_BAD_MESSAGE));
}

static
VOID
FinishSend(
    _In_ ULONG Error)
{
    WCHAR Buffer[160];
    SYSTEMTIME Now;

    if (Error == QCCELL_ERROR_NO_ANSWER)
    {
        SetText(ID_SEND_STATE, Text(IDS_NO_ANSWER));
        return;
    }
    if (Error)
    {
        Format(Buffer, ARRAYSIZE(Buffer), IDS_SEND_FAILED, Error);
        SetText(ID_SEND_STATE, Buffer);
        return;
    }
    if (++SendPart < SendCount)
    {
        SendNextPart();
        return;
    }
    GetLocalTime(&Now);
    AddHistory(IDS_TO, SendTo, &Now, SendText);
    SetWindowTextW(CONTROL(ID_TEXT), L"");
    SetText(ID_SEND_STATE, Text(IDS_SENT));
}

static
VOID
CheckRequests(VOID)
{
    ULONG CallError = Status.RequestError[QCCELL_CLASS_CALLS], SendError = Status.RequestError[QCCELL_CLASS_MESSAGES];
    BOOL CallDone = Requests[QCCELL_CLASS_CALLS] && Status.RequestDone[QCCELL_CLASS_CALLS] == Requests[QCCELL_CLASS_CALLS];
    BOOL SendDone = Requests[QCCELL_CLASS_MESSAGES] && Status.RequestDone[QCCELL_CLASS_MESSAGES] == Requests[QCCELL_CLASS_MESSAGES];
    WCHAR Buffer[160];

    if (CallDone)
        Requests[QCCELL_CLASS_CALLS] = 0;
    if (SendDone)
    {
        Requests[QCCELL_CLASS_MESSAGES] = 0;
        FinishSend(SendError);
    }
    if (CallDone && CallError)
    {
        Format(Buffer, ARRAYSIZE(Buffer), IDS_CALL_FAILED, CallError);
        MessageBoxW(Window, Buffer, Text(IDS_TITLE), MB_ICONWARNING);
    }
}

static
VOID
ShowPage(
    _In_ BOOL Messages)
{
    UINT Id;

    ShowMessages = Messages;
    for (Id = ID_NUMBER; Id < ID_LAST; ++Id)
        ShowWindow(CONTROL(Id), (Id >= ID_HISTORY) == Messages ? SW_SHOW : SW_HIDE);
    SendMessageW(CONTROL(ID_SHOW_KEYPAD), BM_SETCHECK, Messages ? BST_UNCHECKED : BST_CHECKED, 0);
    SendMessageW(CONTROL(ID_SHOW_MESSAGES), BM_SETCHECK, Messages ? BST_CHECKED : BST_UNCHECKED, 0);
}

static
VOID
UpdateCall(VOID)
{
    static const UINT Names[] = { 0, IDS_DIALING, IDS_INCOMING, IDS_ACTIVE, IDS_DIALING, IDS_RINGING, IDS_HELD, IDS_INCOMING, IDS_ENDING, 0, IDS_DIALING };
    WCHAR Number[QCCELL_NUMBER_LENGTH + 1], Buffer[256] = L"";
    UCHAR Before = Call.State;
    DWORD Seconds;
    BOOL Incoming;
    ULONG Index;

    ZeroMemory(&Call, sizeof(Call));
    for (Index = 0; Index < QCCELL_CALL_COUNT; ++Index)
    {
        /* One that rings comes first */
        if (Status.Calls[Index].State < ARRAYSIZE(Names) && Names[Status.Calls[Index].State] &&
            (!Call.State || Status.Calls[Index].State == QCCELL_CALL_INCOMING))
        {
            Call = Status.Calls[Index];
        }
    }
    Incoming = Call.State == QCCELL_CALL_INCOMING || Call.State == QCCELL_CALL_WAITING;
    if (Call.State == QCCELL_CALL_ACTIVE && Before != QCCELL_CALL_ACTIVE && Before != QCCELL_CALL_HELD)
        CallStarted = GetTickCount();
    if (Call.State)
    {
        MultiByteToWideChar(CP_ACP, 0, Call.Number, -1, Number, ARRAYSIZE(Number));
        Seconds = (GetTickCount() - CallStarted) / 1000;
        Format(Buffer, ARRAYSIZE(Buffer), Names[Call.State], Number[0] ? Number : Text(IDS_UNKNOWN_NUMBER), Seconds / 60, Seconds % 60);
    }
    SetText(ID_CALL_STATE, Buffer);
    SetText(ID_CALL, Text(Incoming ? IDS_ANSWER : IDS_CALL));
    SetText(ID_END, Text(Incoming ? IDS_DECLINE : IDS_END));
    EnableWindow(CONTROL(ID_CALL), Radio != INVALID_HANDLE_VALUE && !Requests[QCCELL_CLASS_CALLS] && (Incoming || !Call.State));
    EnableWindow(CONTROL(ID_END), Call.State && Call.State != QCCELL_CALL_DISCONNECTING);
    if (!Incoming)
        return;
    if (Before != Call.State)
    {
        ShowPage(FALSE);
        ShowWindow(Window, IsIconic(Window) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(Window);
    }
    if (Before != Call.State || GetTickCount() - LastRing > RING_MILLISECONDS)
    {
        LastRing = GetTickCount();
        FlashWindow(Window, TRUE);
        MessageBeep(MB_ICONASTERISK);
    }
}

static
VOID
Poll(VOID)
{
    WCHAR Buffer[256], Name[QCCELL_NAME_LENGTH];

    if (Radio == INVALID_HANDLE_VALUE)
        Radio = PhoneOpen();
    if (Radio != INVALID_HANDLE_VALUE && !PhoneGetStatus(Radio, &Status))
    {
        CloseHandle(Radio);
        Radio = INVALID_HANDLE_VALUE;
        ZeroMemory(&Status, sizeof(Status));
        ZeroMemory(Requests, sizeof(Requests));
    }
    if (Radio == INVALID_HANDLE_VALUE)
    {
        SetText(ID_STATUS, Text(IDS_NO_RADIO));
    }
    else if (Status.Registration != QCCELL_REGISTERED)
    {
        SetText(ID_STATUS, Text(IDS_SEARCHING));
    }
    else
    {
        MultiByteToWideChar(CP_ACP, 0, Status.Operator, -1, Name, ARRAYSIZE(Name));
        wcsncat(Name, Status.Radio == QCCELL_RADIO_LTE ? L"  LTE" : L"", ARRAYSIZE(Name) - 1 - wcslen(Name));
        Format(Buffer, ARRAYSIZE(Buffer), IDS_STATUS, Name, Status.SignalPower,
               !Status.VoiceReady ? Text(IDS_NO_CALLS) : Status.Roaming ? Text(IDS_ROAMING) : L"");
        SetText(ID_STATUS, Buffer);
    }
    if (Radio != INVALID_HANDLE_VALUE)
        ReadMessages();
    /* Its message box lets the timer run on */
    CheckRequests();
    UpdateCall();
    EnableWindow(CONTROL(ID_SEND), Status.MessagesReady && !Requests[QCCELL_CLASS_MESSAGES]);
}

static
VOID
StartCall(VOID)
{
    WCHAR Number[QCCELL_NUMBER_LENGTH + 1];

    if (Call.State == QCCELL_CALL_INCOMING || Call.State == QCCELL_CALL_WAITING)
    {
        Requests[QCCELL_CLASS_CALLS] = PhoneAnswer(Radio, Call.Id);
    }
    else
    {
        GetWindowTextW(CONTROL(ID_NUMBER), Number, ARRAYSIZE(Number));
        Requests[QCCELL_CLASS_CALLS] = PhoneDial(Radio, Number);
        if (!Requests[QCCELL_CLASS_CALLS])
            MessageBoxW(Window, Text(IDS_BAD_NUMBER), Text(IDS_TITLE), MB_ICONINFORMATION);
    }
    Poll();
}

static
VOID
StartSend(VOID)
{
    GetWindowTextW(CONTROL(ID_TO), SendTo, ARRAYSIZE(SendTo));
    GetWindowTextW(CONTROL(ID_TEXT), SendText, ARRAYSIZE(SendText));
    SendCount = SendText[0] ? PduCountParts(SendText) : 0;
    SendPart = 0;
    ++SendReference;
    if (SendCount)
        SendNextPart();
    else
        SetText(ID_SEND_STATE, Text(IDS_BAD_MESSAGE));
}

static
VOID
Place(
    _In_ UINT Id,
    _In_ int X,
    _In_ int Y,
    _In_ int Width,
    _In_ int Height)
{
    MoveWindow(CONTROL(Id), X, Y, max(Width, 0), max(Height, 0), TRUE);
}

static
VOID
SetFonts(VOID)
{
    HFONT OldFont = Font, OldLargeFont = LargeFont;
    UINT Id;

    Font = CreateFontW(-MulDiv(11, Scale, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    LargeFont = CreateFontW(-MulDiv(18, Scale, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    for (Id = ID_STATUS; Id < ID_LAST; ++Id)
        SendMessageW(CONTROL(Id), WM_SETFONT, (WPARAM)(Id == ID_NUMBER || (Id >= ID_KEY_FIRST && Id <= ID_END) ? LargeFont : Font), TRUE);
    DeleteObject(OldFont);
    DeleteObject(OldLargeFont);
}

static
VOID
Arrange(VOID)
{
    int Gap, Line, Label, Width, Height, Top, Key, Index;
    UINT NewScale;
    RECT Client;

    GetClientRect(Window, &Client);
    if (IsRectEmpty(&Client))
        return;
    NewScale = max(Dpi, (UINT)min(MulDiv(Client.right, 96, WINDOW_WIDTH), MulDiv(Client.bottom, 96, WINDOW_HEIGHT)));
    if (NewScale != Scale)
    {
        Scale = NewScale;
        SetFonts();
    }
    Gap = MulDiv(8, Scale, 96);
    Line = MulDiv(40, Scale, 96);
    Label = MulDiv(24, Scale, 96);
    Width = Client.right - 2 * Gap;
    Height = Client.bottom;
    Place(ID_STATUS, Gap, Gap, Width, Label);
    Top = 2 * Gap + Label;
    Place(ID_SHOW_KEYPAD, Gap, Top, (Width - Gap) / 2, Line);
    Place(ID_SHOW_MESSAGES, Gap + (Width + Gap) / 2, Top, (Width - Gap) / 2, Line);
    Top += Line + Gap;

    Place(ID_NUMBER, Gap, Top, Width, Line);
    Place(ID_CALL_STATE, Gap, Top + Line + Gap, Width, Label);
    Key = (Height - Top - Line - Label - 7 * Gap) / 5;
    for (Index = 0; Index < 12; ++Index)
    {
        Place(ID_KEY_FIRST + Index, Gap + Index % 3 * (Width + Gap) / 3, Top + Line + Label + 2 * Gap + Index / 3 * (Key + Gap),
              (Width - 2 * Gap) / 3, Key);
    }
    Place(ID_CALL, Gap, Height - Gap - Key, (Width - Gap) / 2, Key);
    Place(ID_END, Gap + (Width + Gap) / 2, Height - Gap - Key, (Width - Gap) / 2, Key);

    Place(ID_SEND_STATE, Gap, Height - Gap - Label, Width, Label);
    Place(ID_TEXT, Gap, Height - 2 * Gap - Label - 2 * Line, Width * 3 / 4 - Gap, 2 * Line);
    Place(ID_SEND, Gap + Width * 3 / 4, Height - 2 * Gap - Label - 2 * Line, Width - Width * 3 / 4, 2 * Line);
    Place(ID_TO, Gap, Height - 3 * Gap - Label - 3 * Line, Width, Line);
    Place(ID_HISTORY, Gap, Top, Width, Height - 4 * Gap - Label - 3 * Line - Top);
}

static
BOOL
CreateControls(VOID)
{
    static const WCHAR Keys[] = L"123456789*0#";
    static const struct
    {
        UINT Id;
        PCWSTR Class;
        UINT Name;
        DWORD Style;
    } List[] =
    {
        { ID_STATUS, L"STATIC", 0, SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS },
        { ID_SHOW_KEYPAD, L"BUTTON", IDS_KEYPAD, BS_RADIOBUTTON | BS_PUSHLIKE | WS_GROUP | WS_TABSTOP },
        { ID_SHOW_MESSAGES, L"BUTTON", IDS_MESSAGES, BS_RADIOBUTTON | BS_PUSHLIKE },
        { ID_NUMBER, L"EDIT", 0, WS_BORDER | WS_GROUP | WS_TABSTOP | ES_CENTER | ES_AUTOHSCROLL },
        { ID_CALL_STATE, L"STATIC", 0, SS_CENTER | SS_NOPREFIX | SS_ENDELLIPSIS },
        { ID_CALL, L"BUTTON", IDS_CALL, WS_TABSTOP | BS_DEFPUSHBUTTON },
        { ID_END, L"BUTTON", IDS_END, WS_TABSTOP },
        { ID_HISTORY, L"EDIT", 0, WS_BORDER | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL },
        { ID_TO, L"EDIT", 0, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL },
        { ID_TEXT, L"EDIT", 0, WS_BORDER | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN },
        { ID_SEND, L"BUTTON", IDS_SEND, WS_TABSTOP },
        { ID_SEND_STATE, L"STATIC", 0, SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS },
    };
    ULONG Index, Key;

    for (Index = 0; Index < ARRAYSIZE(List); ++Index)
    {
        CONTROL(List[Index].Id) = CreateWindowExW(0, List[Index].Class, List[Index].Name ? Text(List[Index].Name) : L"", WS_CHILD | List[Index].Style,
                                                  0, 0, 0, 0, Window, (HMENU)(ULONG_PTR)List[Index].Id, Instance, NULL);
        if (!CONTROL(List[Index].Id))
            return FALSE;
        /* The keys come behind the number in the tab order */
        if (List[Index].Id != ID_CALL_STATE)
            continue;
        for (Key = 0; Key < 12; ++Key)
        {
            WCHAR Name[2] = { Keys[Key] };

            CONTROL(ID_KEY_FIRST + Key) = CreateWindowExW(0, L"BUTTON", Name, WS_CHILD | WS_TABSTOP, 0, 0, 0, 0, Window,
                                                          (HMENU)(ULONG_PTR)(ID_KEY_FIRST + Key), Instance, NULL);
            if (!CONTROL(ID_KEY_FIRST + Key))
                return FALSE;
        }
    }
    SendMessageW(CONTROL(ID_NUMBER), EM_LIMITTEXT, QCCELL_NUMBER_LENGTH, 0);
    SendMessageW(CONTROL(ID_TO), EM_LIMITTEXT, PDU_NUMBER_LENGTH + 1, 0);
    SendMessageW(CONTROL(ID_TEXT), EM_LIMITTEXT, MESSAGE_LENGTH, 0);
    SendMessageW(CONTROL(ID_HISTORY), EM_LIMITTEXT, 0, 0);
    SendMessageW(CONTROL(ID_NUMBER), EM_SETCUEBANNER, TRUE, (LPARAM)Text(IDS_NUMBER));
    SendMessageW(CONTROL(ID_TO), EM_SETCUEBANNER, TRUE, (LPARAM)Text(IDS_NUMBER));
    ShowWindow(CONTROL(ID_STATUS), SW_SHOW);
    ShowWindow(CONTROL(ID_SHOW_KEYPAD), SW_SHOW);
    ShowWindow(CONTROL(ID_SHOW_MESSAGES), SW_SHOW);
    ShowPage(FALSE);
    return TRUE;
}

static
VOID
Command(
    _In_ UINT Id)
{
    WCHAR Key[2] = { 0 };

    if (Id >= ID_KEY_FIRST && Id < ID_KEY_FIRST + 12)
    {
        /* FIXME: during a call the keys should send tones */
        GetWindowTextW(CONTROL(Id), Key, ARRAYSIZE(Key));
        SendMessageW(CONTROL(ID_NUMBER), EM_REPLACESEL, TRUE, (LPARAM)Key);
        return;
    }
    switch (Id)
    {
        case ID_SHOW_KEYPAD:
        case ID_SHOW_MESSAGES:
            ShowPage(Id == ID_SHOW_MESSAGES);
            break;

        case IDOK:
            if (!ShowMessages && IsWindowEnabled(CONTROL(ID_CALL)))
                StartCall();
            break;

        case ID_CALL:
            StartCall();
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

static
LRESULT
CALLBACK
WindowProcedure(
    _In_ HWND Handle,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    MINMAXINFO *Sizes;

    switch (Message)
    {
        case WM_CREATE:
            Window = Handle;
            Dpi = GetDpiForWindow(Handle);
            if (!CreateControls())
                return -1;
            LoadHistory();
            Poll();
            SetTimer(Handle, TIMER_POLL, POLL_MILLISECONDS, NULL);
            return 0;

        case WM_SIZE:
            Arrange();
            return 0;

        case WM_DPICHANGED:
            Dpi = LOWORD(WParam);
            SetWindowPos(Handle, NULL, ((const RECT *)LParam)->left, ((const RECT *)LParam)->top, ((const RECT *)LParam)->right - ((const RECT *)LParam)->left,
                         ((const RECT *)LParam)->bottom - ((const RECT *)LParam)->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;

        case WM_GETMINMAXINFO:
            Sizes = (MINMAXINFO *)LParam;
            Sizes->ptMinTrackSize.x = MulDiv(260, Dpi, 96);
            Sizes->ptMinTrackSize.y = MulDiv(420, Dpi, 96);
            return 0;

        case WM_TIMER:
            Poll();
            return 0;

        case WM_COMMAND:
            if (HIWORD(WParam) == BN_CLICKED)
                Command(LOWORD(WParam));
            return 0;

        case WM_DESTROY:
            KillTimer(Handle, TIMER_POLL);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(Handle, Message, WParam, LParam);
}

int
WINAPI
wWinMain(
    _In_ HINSTANCE This,
    _In_opt_ HINSTANCE Previous,
    _In_ PWSTR CommandLine,
    _In_ int Show)
{
    WNDCLASSEXW Class = { sizeof(Class) };
    int Width, Height;
    MSG Message;
    HWND Other;

    UNREFERENCED_PARAMETER(Previous);
    Instance = This;
    /* Two of them would share the messages between them */
    CreateMutexW(NULL, FALSE, L"LiberNT.Phone");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        Other = FindWindowW(L"LiberNT.Phone", NULL);
        if (Other)
        {
            ShowWindow(Other, IsIconic(Other) ? SW_RESTORE : SW_SHOW);
            SetForegroundWindow(Other);
        }
        return 0;
    }
    Class.lpfnWndProc = WindowProcedure;
    Class.hInstance = This;
    Class.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    Class.hCursor = LoadCursorW(NULL, IDC_ARROW);
    Class.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    Class.lpszClassName = L"LiberNT.Phone";
    if (!RegisterClassExW(&Class))
        return 1;

    /* Fills the screen of a phone, a larger one shows a window */
    Width = MulDiv(WINDOW_WIDTH, GetDpiForSystem(), 96);
    Height = MulDiv(WINDOW_HEIGHT, GetDpiForSystem(), 96);
    if (GetSystemMetrics(SM_CXSCREEN) < GetSystemMetrics(SM_CYSCREEN))
        Show = SW_SHOWMAXIMIZED;
    if (!CreateWindowExW(0, Class.lpszClassName, Text(IDS_TITLE), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, Width,
                         Height, NULL, NULL, This, NULL))
    {
        return 1;
    }
    ShowWindow(Window, Show);
    /* For the test script */
    if (!wcscmp(CommandLine, L"/messages"))
        ShowPage(TRUE);
    while (GetMessageW(&Message, NULL, 0, 0) > 0)
    {
        if (IsDialogMessageW(Window, &Message))
            continue;
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }
    if (Radio != INVALID_HANDLE_VALUE)
        CloseHandle(Radio);
    return 0;
}
