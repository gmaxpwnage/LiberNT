/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Text messages and calls of the past, as lists and as lines of a file
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define HISTORY_NUMBER_LENGTH       40
#define HISTORY_TEXT_LENGTH         1000
/* A line with every character of the text escaped */
#define HISTORY_LINE_LENGTH         (HISTORY_TEXT_LENGTH * 2 + HISTORY_NUMBER_LENGTH + 40)

typedef enum _HISTORY_KIND
{
    HistoryReceived,
    HistorySent,
    HistoryIncoming,
    HistoryOutgoing,
    HistoryMissed,
    HistoryKindCount
} HISTORY_KIND;

typedef struct _HISTORY_ENTRY
{
    HISTORY_KIND Kind;
    BOOLEAN Unread;
    SYSTEMTIME Time;                    /* Local, year 0 = not known */
    ULONG Seconds;                      /* Length of a call, 0 = nobody answered */
    WCHAR Number[HISTORY_NUMBER_LENGTH + 1];
    PWSTR Text;
} HISTORY_ENTRY, *PHISTORY_ENTRY;

typedef struct _HISTORY
{
    PHISTORY_ENTRY Entries;
    ULONG Count;
    ULONG Capacity;
} HISTORY, *PHISTORY;

#define HISTORY_IS_CALL(Kind)       ((Kind) >= HistoryIncoming)

/* A call that has not ended yet */
typedef struct _HISTORY_CALL
{
    BOOLEAN Used;
    BOOLEAN Incoming;
    BOOLEAN Answered;
    BOOLEAN Declined;
    UCHAR Id;
    ULONG AnsweredTicks;
    SYSTEMTIME Time;
    WCHAR Number[HISTORY_NUMBER_LENGTH + 1];
} HISTORY_CALL, *PHISTORY_CALL;

/* Without spaces, dashes, dots and brackets. Returns FALSE if something is left that cannot be dialed. */
BOOLEAN
HistoryCleanNumber(
    _In_z_ PCWSTR Number,
    _Out_writes_z_(HISTORY_NUMBER_LENGTH + 1) PWSTR Clean);

/* Also with and without the country code */
BOOLEAN
HistorySameNumber(
    _In_z_ PCWSTR First,
    _In_z_ PCWSTR Second);

/* The same for all ways to write a number, to name things after it */
VOID
HistoryNumberKey(
    _In_z_ PCWSTR Number,
    _Out_writes_z_(HISTORY_NUMBER_LENGTH + 1) PWSTR Key);

/* Copies the entry and its text */
BOOLEAN
HistoryAdd(
    _Inout_ PHISTORY History,
    _In_ const HISTORY_ENTRY *Entry);

VOID
HistoryRemoveFirst(
    _Inout_ PHISTORY History,
    _In_ ULONG Count);

VOID
HistoryRemoveLast(
    _Inout_ PHISTORY History);

BOOLEAN
HistoryHas(
    _In_ const HISTORY *History,
    _In_ const HISTORY_ENTRY *Entry);

VOID
HistoryFree(
    _Inout_ PHISTORY History);

/* Returns the length, with the end of the line */
ULONG
HistoryFormatLine(
    _In_ const HISTORY_ENTRY *Entry,
    _Out_writes_z_(HISTORY_LINE_LENGTH) PWSTR Line);

/* Lines that are damaged are left out */
VOID
HistoryReadLines(
    _Inout_ PHISTORY History,
    _In_z_ PCWSTR Content);

/* The text that the first version of the program kept */
VOID
HistoryReadOldText(
    _Inout_ PHISTORY History,
    _In_z_ PCWSTR Content);

/*
 * The newest first: every call, or the last message of each conversation. Search, if not empty, has to be in the number or in a text.
 * Returns how many there are.
 */
ULONG
HistoryList(
    _In_ const HISTORY *History,
    _In_ BOOLEAN Calls,
    _In_z_ PCWSTR Search,
    _Out_writes_to_(Capacity, return) PULONG List,
    _In_ ULONG Capacity);

/* Messages from this number, or from anyone if it is empty. NULL asks for calls. */
BOOLEAN
HistoryIsUnread(
    _In_ const HISTORY *History,
    _In_opt_z_ PCWSTR Number);

/* The messages of a conversation, or the calls if the number is empty. Returns TRUE if one was unread. */
BOOLEAN
HistoryMarkRead(
    _Inout_ PHISTORY History,
    _In_z_ PCWSTR Number);

/* A line that does the same when the file is read. Returns its length. */
ULONG
HistoryFormatRead(
    _In_z_ PCWSTR Number,
    _Out_writes_z_(HISTORY_LINE_LENGTH) PWSTR Line);

/* The call to show: one that rings before the others. Returns its place, CELLRADIO_CALL_COUNT if there is none. */
ULONG
HistoryPickCall(
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls);

/* Follows the calls of the modem and adds those that have ended. Returns how many. */
ULONG
HistoryFollowCalls(
    _Inout_ PHISTORY History,
    _Inout_updates_(CELLRADIO_CALL_COUNT) PHISTORY_CALL Followed,
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls,
    _In_ ULONG Ticks,
    _In_ const SYSTEMTIME *Now);
