/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Contents of the notifications, and what the buttons in them ask for
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <wchar.h>
#include <libernt/debug.h>
#include "toastxml.h"

static const PCWSTR ActionNames[ToastActionCount] = { L"open", L"reply", L"read", L"calls", L"answer", L"decline" };

typedef struct _TOAST_WRITER
{
    PWSTR Xml;
    ULONG Length;
} TOAST_WRITER, *PTOAST_WRITER;

/* Markup goes in as it is */
static
VOID
Put(
    _Inout_ PTOAST_WRITER Writer,
    _In_z_ PCWSTR Markup)
{
    ULONG Length = (ULONG)wcslen(Markup);

    ASSERT(Writer->Length + Length < TOAST_XML_LENGTH);
    CopyMemory(Writer->Xml + Writer->Length, Markup, (Length + 1) * sizeof(WCHAR));
    Writer->Length += Length;
}

static
VOID
PutText(
    _Inout_ PTOAST_WRITER Writer,
    _In_z_ PCWSTR Text)
{
    WCHAR Single[2] = { 0 };
    ULONG Count;

    for (Count = 0; Text[Count] && Count < TOAST_TEXT_LENGTH; ++Count)
    {
        Single[0] = Text[Count];
        /* Half of a character would make all of it invalid */
        if (IS_HIGH_SURROGATE(Single[0]) && (Count + 1 == TOAST_TEXT_LENGTH || !IS_LOW_SURROGATE(Text[Count + 1])))
            Single[0] = 0xfffd;
        if (IS_LOW_SURROGATE(Single[0]) && (!Count || !IS_HIGH_SURROGATE(Text[Count - 1])))
            Single[0] = 0xfffd;
        if ((Single[0] < L' ' && Single[0] != L'\n') || Single[0] >= 0xfffe)
            Single[0] = L' ';
        Put(Writer, Single[0] == L'&' ? L"&amp;" : Single[0] == L'<' ? L"&lt;" : Single[0] == L'>' ? L"&gt;" : Single[0] == L'"' ? L"&quot;" : Single);
    }
    if (Text[Count])
        Put(Writer, L"\x2026");
}

static
VOID
PutArguments(
    _Inout_ PTOAST_WRITER Writer,
    _In_ TOAST_ACTION Action,
    _In_z_ PCWSTR Number)
{
    ASSERT(Action < ToastActionCount);
    Put(Writer, ActionNames[Action]);
    Put(Writer, L":");
    PutText(Writer, Number);
}

static
VOID
PutTexts(
    _Inout_ PTOAST_WRITER Writer,
    _In_z_ PCWSTR Title,
    _In_z_ PCWSTR Text)
{
    Put(Writer, L"\"><visual><binding template=\"ToastGeneric\"><text>");
    PutText(Writer, Title);
    Put(Writer, L"</text><text>");
    PutText(Writer, Text);
    Put(Writer, L"</text></binding></visual>");
}

static
VOID
PutButton(
    _Inout_ PTOAST_WRITER Writer,
    _In_z_ PCWSTR Name,
    _In_ TOAST_ACTION Action,
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Rest)
{
    Put(Writer, L"<action content=\"");
    PutText(Writer, Name);
    Put(Writer, L"\" arguments=\"");
    PutArguments(Writer, Action, Number);
    Put(Writer, L"\" activationType=\"");
    Put(Writer, Rest);
    Put(Writer, L"/>");
}

VOID
ToastMessageXml(
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Text,
    _In_opt_z_ PCWSTR Reply,
    _In_opt_z_ PCWSTR Send,
    _In_z_ PCWSTR MarkRead,
    _Out_writes_z_(TOAST_XML_LENGTH) PWSTR Xml)
{
    TOAST_WRITER Writer = { Xml };

    Put(&Writer, L"<toast launch=\"");
    PutArguments(&Writer, ToastOpen, Number);
    PutTexts(&Writer, Number, Text);
    Put(&Writer, L"<actions>");
    if (Reply && Send)
    {
        Put(&Writer, L"<input id=\"text\" type=\"text\" placeHolderContent=\"");
        PutText(&Writer, Reply);
        Put(&Writer, L"\"/>");
        PutButton(&Writer, Send, ToastReply, Number, L"background\" hint-inputId=\"text\"");
    }
    PutButton(&Writer, MarkRead, ToastRead, Number, L"background\"");
    Put(&Writer, L"</actions><audio src=\"ms-winsoundevent:Notification.SMS\"/></toast>");
}

VOID
ToastCallXml(
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Text,
    _In_z_ PCWSTR Answer,
    _In_z_ PCWSTR Decline,
    _Out_writes_z_(TOAST_XML_LENGTH) PWSTR Xml)
{
    TOAST_WRITER Writer = { Xml };

    Put(&Writer, L"<toast scenario=\"incomingCall\" useButtonStyle=\"true\" launch=\"");
    PutArguments(&Writer, ToastCalls, L"");
    PutTexts(&Writer, Number, Text);
    Put(&Writer, L"<actions>");
    PutButton(&Writer, Answer, ToastAnswer, L"", L"foreground\" hint-buttonStyle=\"Success\"");
    PutButton(&Writer, Decline, ToastDecline, L"", L"background\" hint-buttonStyle=\"Critical\"");
    Put(&Writer, L"</actions><audio src=\"ms-winsoundevent:Notification.Looping.Call\" loop=\"true\"/></toast>");
}

VOID
ToastPlainXml(
    _In_z_ PCWSTR Title,
    _In_z_ PCWSTR Text,
    _In_ TOAST_ACTION Action,
    _In_z_ PCWSTR Argument,
    _Out_writes_z_(TOAST_XML_LENGTH) PWSTR Xml)
{
    TOAST_WRITER Writer = { Xml };

    Put(&Writer, L"<toast launch=\"");
    PutArguments(&Writer, Action, Argument);
    PutTexts(&Writer, Title, Text);
    Put(&Writer, L"</toast>");
}

BOOLEAN
ToastReadArguments(
    _In_z_ PCWSTR Arguments,
    _Out_ TOAST_ACTION *Action,
    _Outptr_ PCWSTR *Number)
{
    ULONG Index;
    SIZE_T Length;

    for (Index = 0; Index < ToastActionCount; ++Index)
    {
        Length = wcslen(ActionNames[Index]);
        if (wcsncmp(Arguments, ActionNames[Index], Length) || Arguments[Length] != L':')
            continue;
        *Action = (TOAST_ACTION)Index;
        *Number = Arguments + Length + 1;
        return TRUE;
    }
    *Action = ToastOpen;
    *Number = L"";
    return FALSE;
}
