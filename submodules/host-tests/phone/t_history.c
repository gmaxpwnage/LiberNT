/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages and calls that the Phone app keeps, finds and lists
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <winioctl.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <hostcheck.h>
#include <libernt/drivers/cellradio.h>
#include "base/applications/phone/history.c"

static HISTORY History;

static void Add(HISTORY_KIND Kind, PCWSTR Number, PWSTR Text)
{
    HISTORY_ENTRY Entry = { Kind };

    Entry.Time.wYear = 2026, Entry.Time.wMonth = 12, Entry.Time.wDay = 28, Entry.Time.wHour = 9, Entry.Time.wMinute = 5;
    wcscpy(Entry.Number, Number);
    Entry.Text = Text;
    HOST_CHECK(HistoryAdd(&History, &Entry));
}

static void Numbers(void)
{
    WCHAR Clean[HISTORY_NUMBER_LENGTH + 1];

    HOST_CHECK(HistoryCleanNumber(L"+1 (555) 010-1234", Clean) && !wcscmp(Clean, L"+15550101234"));
    HOST_CHECK(HistoryCleanNumber(L"*100#", Clean) && !wcscmp(Clean, L"*100#"));
    HOST_CHECK(!HistoryCleanNumber(L"", Clean) && !HistoryCleanNumber(L" -", Clean));
    HOST_CHECK(!HistoryCleanNumber(L"55+5", Clean) && !HistoryCleanNumber(L"BANK", Clean));
    HOST_CHECK(HistorySameNumber(L"+15550101234", L"(555) 010-1234"));
    HOST_CHECK(HistorySameNumber(L"15550101234", L"+1 555 010 1234"));
    HOST_CHECK(!HistorySameNumber(L"+15550101234", L"5550101235"));
    HOST_CHECK(!HistorySameNumber(L"12345", L"345"));
    HOST_CHECK(HistorySameNumber(L"Bank", L"BANK") && !HistorySameNumber(L"BANK", L"5550101234"));
}

static void Lines(void)
{
    static WCHAR Content[4 * HISTORY_LINE_LENGTH], Long[HISTORY_TEXT_LENGTH + 1];
    HISTORY Read = { 0 };
    ULONG Index, Length = 0;

    for (Index = 0; Index < HISTORY_TEXT_LENGTH; ++Index)
        Long[Index] = Index % 2 ? L'\\' : L'\n';
    Add(HistoryReceived, L"+15550101234", L"one\ntwo\\n\tthree");
    Add(HistorySent, L"Bank", Long);
    Add(HistoryIncoming, L"5550101234", NULL);
    History.Entries[2].Seconds = 754;
    for (Index = 0; Index < History.Count; ++Index)
        Length += HistoryFormatLine(&History.Entries[Index], Content + Length);
    wcscpy(Content + Length, L"R\t2026\r\nX\tnothing\r\n\r\nM\t2026122809");
    HistoryReadLines(&Read, Content);
    HOST_CHECK(Read.Count == 3);
    for (Index = 0; Index < Read.Count && Index < 3; ++Index)
    {
        HOST_CHECK(Read.Entries[Index].Kind == History.Entries[Index].Kind && Read.Entries[Index].Seconds == History.Entries[Index].Seconds);
        HOST_CHECK(!wcscmp(Read.Entries[Index].Number, History.Entries[Index].Number));
        HOST_CHECK(!wcscmp(Read.Entries[Index].Text, History.Entries[Index].Text));
        HOST_CHECK(!memcmp(&Read.Entries[Index].Time, &History.Entries[Index].Time, sizeof(SYSTEMTIME)));
    }
    HistoryFree(&Read);
    HistoryFree(&History);
}

static void OldText(void)
{
    HistoryReadOldText(&History, L"From +15550101234, 12/27/2026 3:45 PM\r\nHello\r\n\r\nFrom here, too\r\n\r\n"
                                 L"To 5550101234, 12/28/2026 12:05 AM\r\nBye\r\n\r\n");
    HOST_CHECK(History.Count == 2);
    if (History.Count == 2)
    {
        HOST_CHECK(History.Entries[0].Kind == HistoryReceived && !wcscmp(History.Entries[0].Text, L"Hello\n\nFrom here, too"));
        HOST_CHECK(!wcscmp(History.Entries[0].Number, L"+15550101234"));
        HOST_CHECK(History.Entries[0].Time.wYear == 2026 && History.Entries[0].Time.wMonth == 12 && History.Entries[0].Time.wDay == 27);
        HOST_CHECK(History.Entries[0].Time.wHour == 15 && History.Entries[0].Time.wMinute == 45);
        HOST_CHECK(History.Entries[1].Kind == HistorySent && !wcscmp(History.Entries[1].Text, L"Bye") && History.Entries[1].Time.wHour == 0);
    }
    HistoryFree(&History);
    HistoryReadOldText(&History, L"");
    HistoryReadOldText(&History, L"nothing of ours\r\n");
    HOST_CHECK(!History.Count);
    HistoryFree(&History);
}

static void Lists(void)
{
    ULONG List[8];

    Add(HistoryReceived, L"+15550101234", L"Lunch?");
    Add(HistoryMissed, L"5550109999", NULL);
    Add(HistorySent, L"5550101234", L"Yes");
    Add(HistoryReceived, L"BANK", L"Code 42");
    Add(HistoryOutgoing, L"5550101234", NULL);
    HOST_CHECK(HistoryList(&History, FALSE, L"", List, 8) == 2 && List[0] == 3 && List[1] == 2);
    HOST_CHECK(HistoryList(&History, TRUE, L"", List, 8) == 2 && List[0] == 4 && List[1] == 1);
    HOST_CHECK(HistoryList(&History, TRUE, L"", List, 1) == 1 && List[0] == 4);
    /* An older message matches, the newest one stands for the conversation */
    HOST_CHECK(HistoryList(&History, FALSE, L"lunch", List, 8) == 1 && List[0] == 2);
    HOST_CHECK(HistoryList(&History, FALSE, L"(555) 010", List, 8) == 1 && List[0] == 2);
    HOST_CHECK(HistoryList(&History, FALSE, L"nobody", List, 8) == 0);
    HOST_CHECK(!HistoryIsUnread(&History, L"5550101234"));
    History.Entries[0].Unread = TRUE;
    HOST_CHECK(HistoryIsUnread(&History, L"5550101234") && !HistoryIsUnread(&History, L"BANK"));
    HistoryFree(&History);
}

static void Unread(void)
{
    static WCHAR Content[4 * HISTORY_LINE_LENGTH];
    WCHAR Key[HISTORY_NUMBER_LENGTH + 1], Other[HISTORY_NUMBER_LENGTH + 1];
    HISTORY Read = { 0 };
    ULONG Index, Length = 0;

    Add(HistoryReceived, L"+15550101234", L"Lunch?");
    Add(HistoryReceived, L"BANK", L"Code 42");
    Add(HistoryMissed, L"5550101234", NULL);
    HOST_CHECK(!HistoryIsUnread(&History, L"") && !HistoryIsUnread(&History, NULL));
    for (Index = 0; Index < History.Count; ++Index)
    {
        History.Entries[Index].Unread = TRUE;
        Length += HistoryFormatLine(&History.Entries[Index], Content + Length);
    }
    /* The marks are there again after a restart */
    HistoryReadLines(&Read, Content);
    HOST_CHECK(Read.Count == 3 && HistoryIsUnread(&Read, L"5550101234") && HistoryIsUnread(&Read, L"BANK") && HistoryIsUnread(&Read, NULL));
    HistoryFree(&Read);

    /* To read a conversation leaves the missed call from the same number */
    HOST_CHECK(HistoryMarkRead(&History, L"(555) 010-1234") && !HistoryMarkRead(&History, L"5550101234"));
    HOST_CHECK(!HistoryIsUnread(&History, L"5550101234") && HistoryIsUnread(&History, L"BANK") && HistoryIsUnread(&History, NULL));
    Length += HistoryFormatRead(L"(555) 010-1234", Content + Length);
    HistoryReadLines(&Read, Content);
    HOST_CHECK(Read.Count == 3 && !HistoryIsUnread(&Read, L"5550101234") && HistoryIsUnread(&Read, L"BANK") && HistoryIsUnread(&Read, NULL));
    HistoryFree(&Read);
    HOST_CHECK(HistoryMarkRead(&History, L"") && !HistoryIsUnread(&History, NULL) && HistoryIsUnread(&History, L""));
    Length += HistoryFormatRead(L"", Content + Length);
    /* One that comes later is unread again */
    History.Entries[0].Unread = TRUE;
    HistoryFormatLine(&History.Entries[0], Content + Length);
    HistoryReadLines(&Read, Content);
    HOST_CHECK(Read.Count == 4 && !HistoryIsUnread(&Read, NULL) && HistoryIsUnread(&Read, L"5550101234"));
    HOST_CHECK(HistoryHas(&Read, &History.Entries[2]));
    HistoryRemoveLast(&Read);
    HistoryRemoveFirst(&Read, 2);
    HOST_CHECK(Read.Count == 1 && Read.Entries[0].Kind == HistoryMissed && !HistoryHas(&Read, &History.Entries[0]));
    HistoryFree(&Read);
    HistoryFree(&History);

    HistoryNumberKey(L"+1 (555) 010-1234", Key);
    HistoryNumberKey(L"5550101234", Other);
    HOST_CHECK(!wcscmp(Key, L"5550101234") && !wcscmp(Key, Other));
    HistoryNumberKey(L"+12345", Key);
    HOST_CHECK(!wcscmp(Key, L"12345"));
    HistoryNumberKey(L"Bank", Key);
    HOST_CHECK(!wcscmp(Key, L"bank"));
}

static CELLRADIO_CALL Modem[CELLRADIO_CALL_COUNT];
static HISTORY_CALL Followed[CELLRADIO_CALL_COUNT];

static ULONG Follow(ULONG Ticks)
{
    SYSTEMTIME Now = { 2026, 12, 1, 28, 9, 5 };

    return HistoryFollowCalls(&History, Followed, Modem, Ticks, &Now);
}

static void SetCall(ULONG Place, UCHAR Id, UCHAR State, UCHAR Incoming, const char *Number)
{
    Modem[Place].Id = Id;
    Modem[Place].State = State;
    Modem[Place].Incoming = Incoming;
    strcpy(Modem[Place].Number, Number);
}

static void Calls(void)
{
    /* Answered, while the clock runs over */
    SetCall(0, 1, CELLRADIO_CALL_INCOMING, 1, "");
    HOST_CHECK(!Follow(0xfffff000));
    SetCall(0, 1, CELLRADIO_CALL_ACTIVE, 1, "5550101234");
    HOST_CHECK(!Follow(0xfffffc18));
    /* A second one waits in another place, and is missed */
    SetCall(3, 2, CELLRADIO_CALL_WAITING, 0, "5550109999");
    HOST_CHECK(!Follow(0));
    SetCall(3, 2, CELLRADIO_CALL_ENDED, 0, "5550109999");
    HOST_CHECK(Follow(1000) == 1 && History.Entries[0].Kind == HistoryMissed && !wcscmp(History.Entries[0].Number, L"5550109999"));
    SetCall(0, 0, CELLRADIO_CALL_NONE, 0, "");
    HOST_CHECK(Follow(4000) == 1 && History.Entries[1].Kind == HistoryIncoming && History.Entries[1].Seconds == 5);
    HOST_CHECK(!wcscmp(History.Entries[1].Number, L"5550101234") && History.Entries[1].Time.wYear == 2026);
    HOST_CHECK(!Follow(5000));
    /* Nobody answers */
    SetCall(0, 1, CELLRADIO_CALL_ALERTING, 0, "*100#");
    HOST_CHECK(!Follow(6000));
    SetCall(0, 0, CELLRADIO_CALL_NONE, 0, "");
    HOST_CHECK(Follow(9000) == 1 && History.Entries[2].Kind == HistoryOutgoing && !History.Entries[2].Seconds);
    /* Declined */
    SetCall(0, 1, CELLRADIO_CALL_INCOMING, 1, "5550101234");
    HOST_CHECK(!Follow(9500));
    Followed[0].Declined = TRUE;
    SetCall(0, 0, CELLRADIO_CALL_NONE, 0, "");
    HOST_CHECK(Follow(9900) == 1 && History.Entries[3].Kind == HistoryIncoming && !History.Entries[3].Seconds);
    HistoryFree(&History);
}

/* The one that the window and the lock screen show */
static void Pick(void)
{
    ULONG Place;

    ZeroMemory(Modem, sizeof(Modem));
    HOST_CHECK(HistoryPickCall(Modem) == CELLRADIO_CALL_COUNT);
    SetCall(1, 1, CELLRADIO_CALL_ENDED, 1, "");
    HOST_CHECK(HistoryPickCall(Modem) == CELLRADIO_CALL_COUNT);
    SetCall(2, 2, CELLRADIO_CALL_ACTIVE, 1, "");
    HOST_CHECK(HistoryPickCall(Modem) == 2);
    SetCall(4, 3, CELLRADIO_CALL_HELD, 1, "");
    HOST_CHECK(HistoryPickCall(Modem) == 2);
    for (Place = 0; Place < CELLRADIO_CALL_COUNT; ++Place)
    {
        CELLRADIO_CALL Old = Modem[Place];

        SetCall(Place, 4, CELLRADIO_CALL_INCOMING, 1, "");
        HOST_CHECK(HistoryPickCall(Modem) == Place);
        Modem[Place] = Old;
    }
    ZeroMemory(Modem, sizeof(Modem));
}

int main(void)
{
    Numbers();
    Lines();
    OldText();
    Lists();
    Unread();
    Calls();
    Pick();
    return HOST_CHECK_DONE();
}
