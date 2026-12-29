/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Notifications of the Phone app are valid, whatever a message contains
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <string.h>
#include <wchar.h>
#include <hostcheck.h>
#include "base/applications/phone/toastxml.c"

/* Elements are closed in order, and nothing outside of the markup needs an escape */
static BOOL Valid(PCWSTR Xml)
{
    WCHAR Names[16][32];
    ULONG Depth = 0, Length;
    BOOL Close, Quoted;

    for (; *Xml; ++Xml)
    {
        if (*Xml == L'&' && wcsncmp(Xml, L"&amp;", 5) && wcsncmp(Xml, L"&lt;", 4) && wcsncmp(Xml, L"&gt;", 4) && wcsncmp(Xml, L"&quot;", 6))
            return FALSE;
        if (*Xml < L' ' && *Xml != L'\n')
            return FALSE;
        if (*Xml == L'>' || *Xml == L'"')
            return FALSE;
        if (*Xml != L'<')
            continue;
        Close = *++Xml == L'/';
        Xml += Close;
        for (Length = 0; *Xml >= L'a' && *Xml <= L'z' && Length < 31; ++Xml)
            Names[Depth][Length++] = *Xml;
        Names[Depth][Length] = 0;
        for (Quoted = FALSE; *Xml && (Quoted || *Xml != L'>'); ++Xml)
        {
            if (*Xml == L'<')
                return FALSE;
            Quoted ^= *Xml == L'"';
        }
        if (!*Xml || !Length)
            return FALSE;
        if (Close)
        {
            if (!Depth || wcscmp(Names[Depth - 1], Names[Depth]))
                return FALSE;
            --Depth;
        }
        else if (Xml[-1] != L'/' && ++Depth == 16)
        {
            return FALSE;
        }
    }
    return !Depth;
}

int main(void)
{
    static WCHAR Xml[TOAST_XML_LENGTH + 1], Long[1001];
    TOAST_ACTION Action;
    PCWSTR Number;
    ULONG Index;

    Xml[TOAST_XML_LENGTH] = 0x5a5a;
    ToastMessageXml(L"+15550101234", L"<b>\"Tom & Jerry\"</b>\r\n\x01", L"Reply", L"Send", L"Mark as read", Xml);
    HOST_CHECK(Valid(Xml) && wcsstr(Xml, L"&lt;b&gt;&quot;Tom &amp; Jerry&quot;") && wcsstr(Xml, L"arguments=\"reply:+15550101234\""));
    HOST_CHECK(wcsstr(Xml, L"launch=\"open:+15550101234\"") && wcsstr(Xml, L"<input id=\"text\""));
    /* Nobody can write to a name */
    ToastMessageXml(L"A&B", L"Hello", NULL, NULL, L"Mark as read", Xml);
    HOST_CHECK(Valid(Xml) && !wcsstr(Xml, L"<input") && wcsstr(Xml, L"read:A&amp;B"));
    for (Index = 0; Index < 1000; ++Index)
        Long[Index] = L'"';
    ToastMessageXml(L"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"\"", Long, L"Reply", L"Send", L"Mark as read", Xml);
    HOST_CHECK(Valid(Xml) && Xml[TOAST_XML_LENGTH] == 0x5a5a);
    /* The end of the text falls into a pair of surrogates */
    for (Index = 0; Index < 1000; ++Index)
        Long[Index] = Index % 2 ? 0xd83d : 0xde00;
    ToastPlainXml(L"1", Long, ToastOpen, L"1", Xml);
    for (Index = 0; Xml[Index]; ++Index)
    {
        HOST_CHECK(!IS_HIGH_SURROGATE(Xml[Index]) || IS_LOW_SURROGATE(Xml[Index + 1]));
        HOST_CHECK(!IS_LOW_SURROGATE(Xml[Index]) || IS_HIGH_SURROGATE(Xml[Index - 1]));
    }
    ToastCallXml(L"5550101234", L"Incoming call", L"Answer", L"Decline", Xml);
    HOST_CHECK(Valid(Xml) && wcsstr(Xml, L"scenario=\"incomingCall\"") && wcsstr(Xml, L"loop=\"true\"") && wcsstr(Xml, L"\"answer:\""));

    HOST_CHECK(ToastReadArguments(L"reply:+15550101234", &Action, &Number) && Action == ToastReply && !wcscmp(Number, L"+15550101234"));
    HOST_CHECK(ToastReadArguments(L"decline:", &Action, &Number) && Action == ToastDecline && !*Number);
    HOST_CHECK(!ToastReadArguments(L"replying:1", &Action, &Number) && !ToastReadArguments(L"", &Action, &Number) && !*Number);
    return HOST_CHECK_DONE();
}
