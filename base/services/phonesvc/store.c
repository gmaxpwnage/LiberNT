/*
 * PROJECT:     LiberNT Phone Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages and ended calls that no program has taken yet
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <stdlib.h>
#include <wchar.h>
#include <libernt/debug.h>
#include <libernt/drivers/cellradio.h>
#include "pdu.h"
#include "history.h"
#include "store.h"

/* The letter of a part in the file, those of the items are in history.c */
#define PART_LETTER                 L'P'
#define PART_LINE_LENGTH            (2 + 2 * PDU_MAXIMUM + 2)

C_ASSERT(CELLRADIO_PDU_MAXIMUM == PDU_MAXIMUM);
C_ASSERT(PDU_NUMBER_LENGTH + 1 <= HISTORY_NUMBER_LENGTH);

VOID
StoreInitialize(
    _Out_ PSTORE Store,
    _In_z_ PCWSTR MissingPart)
{
    ZeroMemory(Store, sizeof(*Store));
    Store->FirstNumber = 1;
    Store->MissingPart = MissingPart;
}

VOID
StoreFree(
    _Inout_ PSTORE Store)
{
    HistoryFree(&Store->Items);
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
BOOLEAN
FinishMessage(
    _Inout_ PSTORE Store,
    _In_ ULONG First,
    _In_ BOOLEAN GiveUp)
{
    WCHAR Whole[HISTORY_TEXT_LENGTH + 1] = { 0 };
    PDU_MESSAGE Message = Store->Parts[First].Message;
    HISTORY_ENTRY Entry = { HistoryReceived };
    ULONG Part, Index, Found = 0, Length = 0, Count;
    ULONG Places[PDU_PART_COUNT];
    PCWSTR More;

    for (Part = 1; Part <= Message.PartCount; ++Part)
    {
        Places[Part - 1] = STORE_PART_COUNT;
        for (Index = 0; Index < STORE_PART_COUNT; ++Index)
        {
            const PDU_MESSAGE *Other = &Store->Parts[Index].Message;

            if (Store->Parts[Index].Length && Other->Part == Part && Other->PartCount == Message.PartCount &&
                Other->Reference == Message.Reference && !wcscmp(Other->Sender, Message.Sender))
            {
                Places[Part - 1] = Index;
                ++Found;
                break;
            }
        }
    }
    if (Found < Message.PartCount && !GiveUp)
        return FALSE;

    for (Part = 0; Part < Message.PartCount; ++Part)
    {
        More = Places[Part] < STORE_PART_COUNT ? Store->Parts[Places[Part]].Message.Text : Store->MissingPart;
        Count = min((ULONG)wcslen(More), HISTORY_TEXT_LENGTH - Length);
        CopyMemory(Whole + Length, More, Count * sizeof(WCHAR));
        Length += Count;
    }
    MessageTime(&Message, &Entry.Time);
    wcscpy(Entry.Number, Message.Sender);
    Entry.Text = Whole;
    if (!HistoryAdd(&Store->Items, &Entry))
        return FALSE;
    for (Part = 0; Part < Message.PartCount; ++Part)
    {
        if (Places[Part] < STORE_PART_COUNT)
            Store->Parts[Places[Part]].Length = 0;
    }
    /* The same part can have come twice */
    Store->Parts[First].Length = 0;
    return TRUE;
}

BOOLEAN
StoreAddMessage(
    _Inout_ PSTORE Store,
    _In_reads_bytes_(Length) const UCHAR *Pdu,
    _In_ ULONG Length,
    _In_ ULONG Ticks)
{
    ULONG Index, Oldest = 0;
    PDU_MESSAGE Message;
    PSTORE_PART Part;

    if (!Length || Length > PDU_MAXIMUM || !PduDecode(Pdu, Length, &Message) || !Message.Part || Message.Part > Message.PartCount)
        return FALSE;
    for (Index = 0; Index < STORE_PART_COUNT && Store->Parts[Index].Length; ++Index)
    {
        if (Ticks - Store->Parts[Index].Since > Ticks - Store->Parts[Oldest].Since)
            Oldest = Index;
    }
    if (Index == STORE_PART_COUNT)
    {
        if (!FinishMessage(Store, Oldest, TRUE))
            return FALSE;
        Index = Oldest;
    }
    Part = &Store->Parts[Index];
    ASSERT(!Part->Length);
    Part->Length = (UCHAR)Length;
    CopyMemory(Part->Pdu, Pdu, Length);
    Part->Since = Ticks;
    Part->Message = Message;
    FinishMessage(Store, Index, FALSE);
    return TRUE;
}

BOOLEAN
StoreExpire(
    _Inout_ PSTORE Store,
    _In_ ULONG Ticks)
{
    BOOLEAN Any = FALSE;
    ULONG Index;

    for (Index = 0; Index < STORE_PART_COUNT; ++Index)
    {
        if (Store->Parts[Index].Length && Ticks - Store->Parts[Index].Since >= STORE_PART_MILLISECONDS)
            Any |= FinishMessage(Store, Index, TRUE);
    }
    return Any;
}

const HISTORY_ENTRY *
StoreFind(
    _In_ const STORE *Store,
    _In_ ULONG After,
    _Out_ PULONG Number)
{
    ULONG Index = After < Store->FirstNumber ? 0 : After - Store->FirstNumber + 1;

    *Number = 0;
    if (Index >= Store->Items.Count)
        return NULL;
    *Number = Store->FirstNumber + Index;
    return &Store->Items.Entries[Index];
}

BOOLEAN
StoreRemove(
    _Inout_ PSTORE Store,
    _In_ ULONG Number)
{
    ULONG Count;

    if (Number < Store->FirstNumber)
        return FALSE;
    Count = min(Number - Store->FirstNumber + 1, Store->Items.Count);
    HistoryRemoveFirst(&Store->Items, Count);
    Store->FirstNumber += Count;
    return Count != 0;
}

PWSTR
StoreFormat(
    _In_ const STORE *Store)
{
    static const WCHAR Digits[] = L"0123456789abcdef";
    ULONG Index, Byte;
    PWSTR Text, At;

    Text = malloc(((SIZE_T)Store->Items.Count * HISTORY_LINE_LENGTH + STORE_PART_COUNT * PART_LINE_LENGTH + 1) * sizeof(WCHAR));
    if (!Text)
        return NULL;
    At = Text;
    *At = UNICODE_NULL;
    for (Index = 0; Index < Store->Items.Count; ++Index)
        At += HistoryFormatLine(&Store->Items.Entries[Index], At);
    for (Index = 0; Index < STORE_PART_COUNT; ++Index)
    {
        if (!Store->Parts[Index].Length)
            continue;
        *At++ = PART_LETTER;
        *At++ = L'\t';
        for (Byte = 0; Byte < Store->Parts[Index].Length; ++Byte)
        {
            *At++ = Digits[Store->Parts[Index].Pdu[Byte] >> 4];
            *At++ = Digits[Store->Parts[Index].Pdu[Byte] & 15];
        }
        *At++ = L'\r';
        *At++ = L'\n';
        *At = UNICODE_NULL;
    }
    return Text;
}

static
BOOLEAN
ReadDigit(
    _In_ WCHAR Character,
    _Inout_ PUCHAR Value)
{
    if (Character >= L'0' && Character <= L'9')
        *Value = (UCHAR)(*Value << 4 | (Character - L'0'));
    else if (Character >= L'a' && Character <= L'f')
        *Value = (UCHAR)(*Value << 4 | (Character - L'a' + 10));
    else
        return FALSE;
    return TRUE;
}

VOID
StoreRead(
    _Inout_ PSTORE Store,
    _In_z_ PCWSTR Content,
    _In_ ULONG Ticks)
{
    UCHAR Pdu[PDU_MAXIMUM] = { 0 };
    ULONG Length;

    HistoryReadLines(&Store->Items, Content);
    for (; *Content; ++Content)
    {
        if (Content[0] == PART_LETTER && Content[1] == L'\t')
        {
            Content += 2;
            for (Length = 0; Length < PDU_MAXIMUM && ReadDigit(Content[0], &Pdu[Length]) && ReadDigit(Content[1], &Pdu[Length]); ++Length)
                Content += 2;
            StoreAddMessage(Store, Pdu, Length, Ticks);
        }
        while (*Content && *Content != L'\n')
            ++Content;
        if (!*Content)
            break;
    }
}
