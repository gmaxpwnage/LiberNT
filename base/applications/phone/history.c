/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Text messages and calls of the past, as lists and as lines of a file
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <stdlib.h>
#include <wchar.h>
#include <libernt/debug.h>
#include <libernt/drivers/cellradio.h>
#include "history.h"

/* Shorter numbers have to be the same in full */
#define NUMBER_WITHOUT_COUNTRY      10

static const WCHAR KindLetters[] = L"RSIOM";
C_ASSERT(ARRAYSIZE(KindLetters) == HistoryKindCount + 1);
/* The same letters stand for entries that came unread. A line with this one has the number whose entries were read since, or none for all calls. */
static const WCHAR UnreadLetters[] = L"rsiom";
#define READ_LETTER                 L'K'

static
BOOLEAN
IsDigit(
    _In_ WCHAR Character)
{
    return Character >= L'0' && Character <= L'9';
}

BOOLEAN
HistoryCleanNumber(
    _In_z_ PCWSTR Number,
    _Out_writes_z_(HISTORY_NUMBER_LENGTH + 1) PWSTR Clean)
{
    ULONG Length = 0;

    for (; *Number; ++Number)
    {
        if (*Number == L' ' || *Number == L'-' || *Number == L'.' || *Number == L'(' || *Number == L')')
            continue;
        if (!IsDigit(*Number) && *Number != L'*' && *Number != L'#' && (*Number != L'+' || Length))
            break;
        if (Length == HISTORY_NUMBER_LENGTH)
            break;
        Clean[Length++] = *Number;
    }
    Clean[Length] = UNICODE_NULL;
    return !*Number && Length;
}

BOOLEAN
HistorySameNumber(
    _In_z_ PCWSTR First,
    _In_z_ PCWSTR Second)
{
    WCHAR Cleans[2][HISTORY_NUMBER_LENGTH + 1];
    PCWSTR Short = Cleans[0], Long = Cleans[1], Swap;
    ULONG ShortLength, LongLength;

    /* Some senders have a name */
    if (!HistoryCleanNumber(First, Cleans[0]) || !HistoryCleanNumber(Second, Cleans[1]))
        return !_wcsicmp(First, Second);
    if (!wcscmp(Short, Long))
        return TRUE;
    Short += (*Short == L'+');
    Long += (*Long == L'+');
    if (wcslen(Short) > wcslen(Long))
    {
        Swap = Short;
        Short = Long;
        Long = Swap;
    }
    ShortLength = (ULONG)wcslen(Short);
    LongLength = (ULONG)wcslen(Long);
    return ShortLength >= NUMBER_WITHOUT_COUNTRY && !wcscmp(Long + LongLength - ShortLength, Short);
}

VOID
HistoryNumberKey(
    _In_z_ PCWSTR Number,
    _Out_writes_z_(HISTORY_NUMBER_LENGTH + 1) PWSTR Key)
{
    ULONG Length;
    PWSTR From = Key;

    if (!HistoryCleanNumber(Number, Key))
    {
        wcsncpy(Key, Number, HISTORY_NUMBER_LENGTH);
        Key[HISTORY_NUMBER_LENGTH] = UNICODE_NULL;
        _wcslwr(Key);
        return;
    }
    From += (*From == L'+');
    Length = (ULONG)wcslen(From);
    if (Length > NUMBER_WITHOUT_COUNTRY)
        From += Length - NUMBER_WITHOUT_COUNTRY;
    MoveMemory(Key, From, (wcslen(From) + 1) * sizeof(WCHAR));
}

BOOLEAN
HistoryAdd(
    _Inout_ PHISTORY History,
    _In_ const HISTORY_ENTRY *Entry)
{
    PCWSTR Text = Entry->Text ? Entry->Text : L"";
    PHISTORY_ENTRY Entries;
    ULONG Capacity;
    PWSTR Copy;

    ASSERT(Entry->Kind < HistoryKindCount);
    ASSERT(History->Count <= History->Capacity);
    if (History->Count == History->Capacity)
    {
        Capacity = max(History->Capacity * 2, 64);
        Entries = realloc(History->Entries, Capacity * sizeof(*Entries));
        if (!Entries)
            return FALSE;
        History->Entries = Entries;
        History->Capacity = Capacity;
    }
    Copy = malloc((wcslen(Text) + 1) * sizeof(WCHAR));
    if (!Copy)
        return FALSE;
    wcscpy(Copy, Text);
    History->Entries[History->Count] = *Entry;
    History->Entries[History->Count++].Text = Copy;
    return TRUE;
}

VOID
HistoryRemoveFirst(
    _Inout_ PHISTORY History,
    _In_ ULONG Count)
{
    ULONG Index;

    ASSERT(Count <= History->Count);
    for (Index = 0; Index < Count; ++Index)
        free(History->Entries[Index].Text);
    History->Count -= Count;
    if (History->Count)
        MoveMemory(History->Entries, History->Entries + Count, History->Count * sizeof(*History->Entries));
}

VOID
HistoryRemoveLast(
    _Inout_ PHISTORY History)
{
    ASSERT(History->Count);
    free(History->Entries[--History->Count].Text);
}

BOOLEAN
HistoryHas(
    _In_ const HISTORY *History,
    _In_ const HISTORY_ENTRY *Entry)
{
    PCWSTR Text = Entry->Text ? Entry->Text : L"";
    const HISTORY_ENTRY *Other;
    ULONG Index;

    for (Index = History->Count; Index--;)
    {
        Other = &History->Entries[Index];
        if (Other->Kind == Entry->Kind && Other->Seconds == Entry->Seconds && !memcmp(&Other->Time, &Entry->Time, sizeof(Entry->Time)) &&
            !wcscmp(Other->Number, Entry->Number) && !wcscmp(Other->Text, Text))
        {
            return TRUE;
        }
    }
    return FALSE;
}

VOID
HistoryFree(
    _Inout_ PHISTORY History)
{
    ULONG Index;

    for (Index = 0; Index < History->Count; ++Index)
        free(History->Entries[Index].Text);
    free(History->Entries);
    ZeroMemory(History, sizeof(*History));
}

static
PWSTR
PutNumber(
    _Out_ PWSTR Line,
    _In_ ULONG Value,
    _In_ ULONG Digits)
{
    ULONG Index;

    for (Index = Digits; Index; --Index, Value /= 10)
        Line[Index - 1] = (WCHAR)(L'0' + Value % 10);
    return Line + Digits;
}

/* The letter, the time, the seconds, the number and the text */
static
ULONG
FormatLine(
    _In_ WCHAR Letter,
    _In_ const HISTORY_ENTRY *Entry,
    _Out_writes_z_(HISTORY_LINE_LENGTH) PWSTR Line)
{
    PCWSTR From = Entry->Text ? Entry->Text : L"";
    PWSTR At = Line;
    ULONG Count;

    *At++ = Letter;
    *At++ = L'\t';
    At = PutNumber(At, Entry->Time.wYear, 4);
    At = PutNumber(At, Entry->Time.wMonth, 2);
    At = PutNumber(At, Entry->Time.wDay, 2);
    At = PutNumber(At, Entry->Time.wHour, 2);
    At = PutNumber(At, Entry->Time.wMinute, 2);
    At = PutNumber(At, Entry->Time.wSecond, 2);
    *At++ = L'\t';
    At = PutNumber(At, Entry->Seconds, 6);
    *At++ = L'\t';
    for (Count = 0; Entry->Number[Count]; ++Count)
        *At++ = Entry->Number[Count] < L' ' ? L' ' : Entry->Number[Count];
    *At++ = L'\t';
    for (Count = 0; From[Count] && Count < HISTORY_TEXT_LENGTH; ++Count)
    {
        if (From[Count] == L'\r')
            continue;
        if (From[Count] == L'\n' || From[Count] == L'\\')
            *At++ = L'\\';
        *At++ = From[Count] == L'\n' ? L'n' : From[Count];
    }
    *At++ = L'\r';
    *At++ = L'\n';
    *At = UNICODE_NULL;
    ASSERT(At - Line < HISTORY_LINE_LENGTH);
    return (ULONG)(At - Line);
}

ULONG
HistoryFormatLine(
    _In_ const HISTORY_ENTRY *Entry,
    _Out_writes_z_(HISTORY_LINE_LENGTH) PWSTR Line)
{
    ASSERT(Entry->Kind < HistoryKindCount);
    return FormatLine(Entry->Unread ? UnreadLetters[Entry->Kind] : KindLetters[Entry->Kind], Entry, Line);
}

ULONG
HistoryFormatRead(
    _In_z_ PCWSTR Number,
    _Out_writes_z_(HISTORY_LINE_LENGTH) PWSTR Line)
{
    HISTORY_ENTRY Entry = { HistoryReceived };

    wcsncpy(Entry.Number, Number, HISTORY_NUMBER_LENGTH);
    return FormatLine(READ_LETTER, &Entry, Line);
}

BOOLEAN
HistoryMarkRead(
    _Inout_ PHISTORY History,
    _In_z_ PCWSTR Number)
{
    BOOLEAN Any = FALSE;
    PHISTORY_ENTRY Entry;
    ULONG Index;

    for (Index = 0; Index < History->Count; ++Index)
    {
        Entry = &History->Entries[Index];
        if (!Entry->Unread || HISTORY_IS_CALL(Entry->Kind) != !*Number || (*Number && !HistorySameNumber(Entry->Number, Number)))
            continue;
        Entry->Unread = FALSE;
        Any = TRUE;
    }
    return Any;
}

static
BOOLEAN
TakeNumber(
    _Inout_ PCWSTR *From,
    _In_ ULONG Digits,
    _Out_ PULONG Value)
{
    for (*Value = 0; Digits; --Digits, ++*From)
    {
        if (!IsDigit(**From))
            return FALSE;
        *Value = *Value * 10 + (**From - L'0');
    }
    return TRUE;
}

static
BOOLEAN
SetTime(
    _Out_ PSYSTEMTIME Time,
    _In_reads_(6) const ULONG *Fields)
{
    ZeroMemory(Time, sizeof(*Time));
    if (Fields[1] < 1 || Fields[1] > 12 || Fields[2] < 1 || Fields[2] > 31 || Fields[3] > 23 || Fields[4] > 59 || Fields[5] > 59)
        return FALSE;
    Time->wYear = (WORD)Fields[0];
    Time->wMonth = (WORD)Fields[1];
    Time->wDay = (WORD)Fields[2];
    Time->wHour = (WORD)Fields[3];
    Time->wMinute = (WORD)Fields[4];
    Time->wSecond = (WORD)Fields[5];
    return TRUE;
}

VOID
HistoryReadLines(
    _Inout_ PHISTORY History,
    _In_z_ PCWSTR Content)
{
    static const UCHAR Digits[6] = { 4, 2, 2, 2, 2, 2 };
    WCHAR Text[HISTORY_TEXT_LENGTH + 1];
    HISTORY_ENTRY Entry;
    ULONG Fields[6], Index, Length;
    PCWSTR Next, Letter;
    BOOLEAN Read;

    for (; *Content; Content = Next)
    {
        for (Next = Content; *Next && *Next != L'\n'; ++Next)
            ;
        Next += (*Next == L'\n');
        ZeroMemory(&Entry, sizeof(Entry));
        if (Content[0] < L'A' || Content[1] != L'\t')
            continue;
        Read = *Content == READ_LETTER;
        Letter = wcschr(UnreadLetters, *Content);
        if (Letter)
        {
            Entry.Unread = TRUE;
            Entry.Kind = (HISTORY_KIND)(Letter - UnreadLetters);
        }
        else if (!Read)
        {
            Letter = wcschr(KindLetters, *Content);
            if (!Letter)
                continue;
            Entry.Kind = (HISTORY_KIND)(Letter - KindLetters);
        }
        Content += 2;
        for (Index = 0; Index < ARRAYSIZE(Fields) && TakeNumber(&Content, Digits[Index], &Fields[Index]); ++Index)
            ;
        if (Index < ARRAYSIZE(Fields) || *Content++ != L'\t' || !TakeNumber(&Content, 6, &Entry.Seconds) || *Content++ != L'\t')
            continue;
        SetTime(&Entry.Time, Fields);
        for (Length = 0; *Content >= L' ' && Length < HISTORY_NUMBER_LENGTH; ++Content)
            Entry.Number[Length++] = *Content;
        if (*Content++ != L'\t')
            continue;
        if (Read)
        {
            HistoryMarkRead(History, Entry.Number);
            continue;
        }
        for (Length = 0; Content < Next && *Content != L'\r' && *Content != L'\n' && Length < HISTORY_TEXT_LENGTH; ++Content)
        {
            if (*Content == L'\\' && (Content[1] == L'n' || Content[1] == L'\\'))
                Text[Length++] = *++Content == L'n' ? L'\n' : L'\\';
            else
                Text[Length++] = *Content;
        }
        Text[Length] = UNICODE_NULL;
        Entry.Text = Text;
        if (!HistoryAdd(History, &Entry))
            return;
    }
}

/* Month, day and year, hour and minute, and AM or PM, as the short formats of the United States have them. Others are told by their size. */
static
BOOLEAN
ReadOldTime(
    _In_reads_(Length) PCWSTR From,
    _In_ ULONG Length,
    _Out_ PSYSTEMTIME Time)
{
    ULONG Values[6] = { 0 }, Fields[6] = { 0 }, Count = 0, Index;
    BOOLEAN Before = FALSE, After = FALSE;

    for (Index = 0; Index < Length; ++Index)
    {
        if (IsDigit(From[Index]))
        {
            if (Count == ARRAYSIZE(Values) || Values[Count] > 9999)
                return FALSE;
            Values[Count] = Values[Count] * 10 + (From[Index] - L'0');
            if (Index + 1 == Length || !IsDigit(From[Index + 1]))
                ++Count;
        }
        Before |= (From[Index] == L'A' || From[Index] == L'a');
        After |= (From[Index] == L'P' || From[Index] == L'p');
    }
    if (Count < 5)
        return FALSE;
    if (Values[0] > 31)
        Fields[0] = Values[0], Fields[1] = Values[1], Fields[2] = Values[2];
    else if (Values[0] > 12)
        Fields[0] = Values[2], Fields[1] = Values[1], Fields[2] = Values[0];
    else
        Fields[0] = Values[2], Fields[1] = Values[0], Fields[2] = Values[1];
    Fields[0] += (Fields[0] < 100) ? 2000 : 0;
    Fields[3] = Values[3];
    if ((Before || After) && Fields[3] == 12)
        Fields[3] = 0;
    Fields[3] += After ? 12 : 0;
    Fields[4] = Values[4];
    return SetTime(Time, Fields);
}

/* "From 5551234, 12/27/2026 3:45 PM" */
static
BOOLEAN
ReadOldHeading(
    _In_reads_(Length) PCWSTR Line,
    _In_ ULONG Length,
    _Out_ PHISTORY_ENTRY Entry)
{
    ULONG Start, End;

    ZeroMemory(Entry, sizeof(*Entry));
    if (Length > 5 && !wcsncmp(Line, L"From ", 5))
        Entry->Kind = HistoryReceived, Start = 5;
    else if (Length > 3 && !wcsncmp(Line, L"To ", 3))
        Entry->Kind = HistorySent, Start = 3;
    else
        return FALSE;
    for (End = Start; End < Length && Line[End] != L','; ++End)
        ;
    if (End == Length || End == Start || End - Start > HISTORY_NUMBER_LENGTH)
        return FALSE;
    CopyMemory(Entry->Number, Line + Start, (End - Start) * sizeof(WCHAR));
    return ReadOldTime(Line + End, Length - End, &Entry->Time);
}

VOID
HistoryReadOldText(
    _Inout_ PHISTORY History,
    _In_z_ PCWSTR Content)
{
    WCHAR Text[HISTORY_TEXT_LENGTH + 1];
    HISTORY_ENTRY Entry = { 0 }, Next;
    BOOLEAN Open = FALSE, Blank = TRUE;
    ULONG Length = 0, Size, Index;

    for (;; Content += Size + (Content[Size] == L'\n'))
    {
        for (Size = 0; Content[Size] && Content[Size] != L'\n'; ++Size)
            ;
        Index = Size && Content[Size - 1] == L'\r' ? Size - 1 : Size;
        /* A message can have empty lines too, so only an empty line with a heading behind it ends one */
        if (!*Content || (Blank && ReadOldHeading(Content, Index, &Next)))
        {
            if (Open)
            {
                while (Length && Text[Length - 1] == L'\n')
                    --Length;
                Text[Length] = UNICODE_NULL;
                Entry.Text = Text;
                HistoryAdd(History, &Entry);
            }
            if (!*Content)
                return;
            Entry = Next;
            Open = TRUE;
            Blank = FALSE;
            Length = 0;
            continue;
        }
        Blank = !Index;
        if (Length + Index < HISTORY_TEXT_LENGTH)
        {
            CopyMemory(Text + Length, Content, Index * sizeof(WCHAR));
            Length += Index;
            Text[Length++] = L'\n';
        }
    }
}

static
BOOLEAN
Contains(
    _In_z_ PCWSTR Text,
    _In_z_ PCWSTR Search)
{
    SIZE_T Length = wcslen(Search);

    for (; *Text; ++Text)
    {
        if (!_wcsnicmp(Text, Search, Length))
            return TRUE;
    }
    return !Length;
}

static
BOOLEAN
Matches(
    _In_ const HISTORY_ENTRY *Entry,
    _In_z_ PCWSTR Search)
{
    WCHAR Clean[HISTORY_NUMBER_LENGTH + 1];

    return !*Search || Contains(Entry->Number, Search) || (HistoryCleanNumber(Search, Clean) && Contains(Entry->Number, Clean)) ||
           Contains(Entry->Text, Search);
}

ULONG
HistoryList(
    _In_ const HISTORY *History,
    _In_ BOOLEAN Calls,
    _In_z_ PCWSTR Search,
    _Out_writes_to_(Capacity, return) PULONG List,
    _In_ ULONG Capacity)
{
    ULONG Index, Other, Count = 0;
    BOOLEAN Found;

    /* The entries are in the order in which they came */
    for (Index = History->Count; Index-- && Count < Capacity;)
    {
        if (HISTORY_IS_CALL(History->Entries[Index].Kind) != Calls)
            continue;
        if (Calls)
        {
            if (Matches(&History->Entries[Index], Search))
                List[Count++] = Index;
            continue;
        }
        for (Other = Index + 1, Found = FALSE; Other < History->Count && !Found; ++Other)
        {
            Found = !HISTORY_IS_CALL(History->Entries[Other].Kind) &&
                    HistorySameNumber(History->Entries[Other].Number, History->Entries[Index].Number);
        }
        if (Found)
            continue;
        for (Other = Index + 1; Other-- && !Found;)
        {
            Found = !HISTORY_IS_CALL(History->Entries[Other].Kind) &&
                    HistorySameNumber(History->Entries[Other].Number, History->Entries[Index].Number) && Matches(&History->Entries[Other], Search);
        }
        if (Found)
            List[Count++] = Index;
    }
    return Count;
}

BOOLEAN
HistoryIsUnread(
    _In_ const HISTORY *History,
    _In_opt_z_ PCWSTR Number)
{
    ULONG Index;

    for (Index = 0; Index < History->Count; ++Index)
    {
        if (!History->Entries[Index].Unread || HISTORY_IS_CALL(History->Entries[Index].Kind) != !Number)
            continue;
        if (!Number || !*Number || HistorySameNumber(History->Entries[Index].Number, Number))
            return TRUE;
    }
    return FALSE;
}

static
BOOLEAN
CallIsThere(
    _In_ const CELLRADIO_CALL *Call)
{
    return Call->State != CELLRADIO_CALL_NONE && Call->State != CELLRADIO_CALL_ENDED;
}

static
BOOLEAN
AddEndedCall(
    _Inout_ PHISTORY History,
    _In_ const HISTORY_CALL *Call,
    _In_ ULONG Ticks)
{
    HISTORY_ENTRY Entry = { HistoryOutgoing };

    if (Call->Incoming)
        Entry.Kind = Call->Answered || Call->Declined ? HistoryIncoming : HistoryMissed;
    Entry.Time = Call->Time;
    if (Call->Answered)
        Entry.Seconds = min(max((Ticks - Call->AnsweredTicks) / 1000, 1), 999999);
    CopyMemory(Entry.Number, Call->Number, sizeof(Entry.Number));
    return HistoryAdd(History, &Entry);
}

ULONG
HistoryPickCall(
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls)
{
    ULONG Index, Picked = CELLRADIO_CALL_COUNT;

    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
    {
        if (CallIsThere(&Calls[Index]) && (Picked == CELLRADIO_CALL_COUNT || Calls[Index].State == CELLRADIO_CALL_INCOMING))
            Picked = Index;
    }
    return Picked;
}

ULONG
HistoryFollowCalls(
    _Inout_ PHISTORY History,
    _Inout_updates_(CELLRADIO_CALL_COUNT) PHISTORY_CALL Followed,
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls,
    _In_ ULONG Ticks,
    _In_ const SYSTEMTIME *Now)
{
    ULONG Index, Place, Character, Added = 0;
    PHISTORY_CALL Call;

    for (Place = 0; Place < CELLRADIO_CALL_COUNT; ++Place)
    {
        Call = &Followed[Place];
        for (Index = 0; Index < CELLRADIO_CALL_COUNT && (!CallIsThere(&Calls[Index]) || Calls[Index].Id != Call->Id); ++Index)
            ;
        if (!Call->Used || Index < CELLRADIO_CALL_COUNT)
            continue;
        Added += AddEndedCall(History, Call, Ticks);
        Call->Used = FALSE;
    }
    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
    {
        if (!CallIsThere(&Calls[Index]))
            continue;
        for (Place = 0; Place < CELLRADIO_CALL_COUNT && (!Followed[Place].Used || Followed[Place].Id != Calls[Index].Id); ++Place)
            ;
        if (Place == CELLRADIO_CALL_COUNT)
        {
            for (Place = 0; Place < CELLRADIO_CALL_COUNT && Followed[Place].Used; ++Place)
                ;
            ASSERT(Place < CELLRADIO_CALL_COUNT);
            ZeroMemory(&Followed[Place], sizeof(Followed[Place]));
            Followed[Place].Used = TRUE;
            Followed[Place].Id = Calls[Index].Id;
            Followed[Place].Time = *Now;
        }
        Call = &Followed[Place];
        Call->Incoming = Calls[Index].Incoming || Calls[Index].State == CELLRADIO_CALL_INCOMING || Calls[Index].State == CELLRADIO_CALL_WAITING ||
                         Call->Incoming;
        if (!Call->Answered && (Calls[Index].State == CELLRADIO_CALL_ACTIVE || Calls[Index].State == CELLRADIO_CALL_HELD))
        {
            Call->Answered = TRUE;
            Call->AnsweredTicks = Ticks;
        }
        /* The number can come after the call */
        for (Character = 0; Calls[Index].Number[0] && Character < HISTORY_NUMBER_LENGTH; ++Character)
        {
            Call->Number[Character] = (UCHAR)Calls[Index].Number[Character];
            if (!Calls[Index].Number[Character])
                break;
        }
    }
    return Added;
}
