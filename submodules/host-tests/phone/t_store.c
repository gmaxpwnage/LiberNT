/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages and calls that the Phone Service keeps until a program takes them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <hostcheck.h>
#include <libernt/drivers/cellradio.h>

static BOOL ToFile(const SYSTEMTIME *Time, FILETIME *File)
{
    File->dwLowDateTime = Time->wHour * 60 + Time->wMinute;
    File->dwHighDateTime = 0;
    return TRUE;
}

static BOOL FromFile(const FILETIME *File, SYSTEMTIME *Time)
{
    ZeroMemory(Time, sizeof(*Time));
    Time->wYear = 2026, Time->wMonth = 12, Time->wDay = 28;
    Time->wHour = 9;
    (void)File;
    return TRUE;
}

static BOOL ToLocal(const void *Zone, const SYSTEMTIME *Time, SYSTEMTIME *Local)
{
    (void)Zone;
    *Local = *Time;
    return TRUE;
}

#define SystemTimeToFileTime ToFile
#define FileTimeToSystemTime FromFile
#define SystemTimeToTzSpecificLocalTime ToLocal
#define GetLocalTime(Time) FromFile(NULL, Time)
#include "base/applications/phone/pdu.c"
#include "base/applications/phone/history.c"
#include "base/services/phonesvc/store.c"

static STORE Store;

/* A part from 5551234 in the 7-bit alphabet, with one letter */
static ULONG MakePart(PUCHAR Pdu, UCHAR Reference, UCHAR Count, UCHAR Part, CHAR Letter)
{
    static const UCHAR Start[] = { 0x44, 0x07, 0x81, 0x55, 0x15, 0x32, 0xf4, 0x00, 0x00, 0x62, 0x21, 0x82, 0x90, 0x50, 0x00, 0x00 };
    ULONG Length = sizeof(Start);

    memcpy(Pdu, Start, Length);
    Pdu[Length++] = 8;
    Pdu[Length++] = 5, Pdu[Length++] = 0, Pdu[Length++] = 3, Pdu[Length++] = Reference, Pdu[Length++] = Count, Pdu[Length++] = Part;
    Pdu[Length++] = (UCHAR)(Letter << 1);
    return Length;
}

static BOOLEAN Arrive(UCHAR Reference, UCHAR Count, UCHAR Part, CHAR Letter, ULONG Ticks)
{
    UCHAR Pdu[PDU_MAXIMUM];

    return StoreAddMessage(&Store, Pdu, MakePart(Pdu, Reference, Count, Part, Letter), Ticks);
}

static void Restart(ULONG Ticks)
{
    PWSTR Content = StoreFormat(&Store);

    HOST_CHECK(Content != NULL);
    StoreFree(&Store);
    StoreInitialize(&Store, L"?");
    StoreRead(&Store, Content, Ticks);
    free(Content);
}

static BOOL HasParts(void)
{
    ULONG Index;

    for (Index = 0; Index < STORE_PART_COUNT && !Store.Parts[Index].Length; ++Index)
        ;
    return Index < STORE_PART_COUNT;
}

static BOOL Is(ULONG After, PCWSTR Text, PULONG Number)
{
    const HISTORY_ENTRY *Entry = StoreFind(&Store, After, Number);

    return Entry && Entry->Kind == HistoryReceived && !wcscmp(Entry->Number, L"5551234") && !wcscmp(Entry->Text, Text);
}

int main(void)
{
    HISTORY_ENTRY Missed = { HistoryMissed, FALSE, { 2026, 12, 0, 28, 9 }, 0, L"5550109999" };
    ULONG Number, Index;

    StoreInitialize(&Store, L"?");
    HOST_CHECK(!StoreFind(&Store, 0, &Number) && !HasParts());
    HOST_CHECK(!StoreAddMessage(&Store, (const UCHAR *)"\1", 1, 0) && !StoreAddMessage(&Store, NULL, 0, 0));

    /* The parts come in any order, and the service is started again between them */
    HOST_CHECK(Arrive(1, 3, 3, 'c', 1000) && Arrive(1, 3, 1, 'a', 2000) && !Store.Items.Count && HasParts());
    Restart(5000);
    HOST_CHECK(HasParts() && Arrive(1, 3, 2, 'b', 6000));
    HOST_CHECK(!HasParts() && Is(0, L"abc", &Number) && Number == 1);

    /* Nobody has taken it yet, so it is there after a restart too */
    HOST_CHECK(HistoryAdd(&Store.Items, &Missed));
    Restart(0);
    HOST_CHECK(Store.Items.Count == 2 && Is(0, L"abc", &Number));
    HOST_CHECK(StoreFind(&Store, Number, &Number) && StoreFind(&Store, 1, &Index)->Kind == HistoryMissed && Number == 2);
    HOST_CHECK(StoreRemove(&Store, 1) && !StoreRemove(&Store, 1) && StoreFind(&Store, 0, &Number) && Number == 2);
    HOST_CHECK(StoreRemove(&Store, 100) && !StoreFind(&Store, 0, &Number));
    HOST_CHECK(HistoryAdd(&Store.Items, &Missed) && StoreFind(&Store, 2, &Number) && Number == 3 && StoreRemove(&Store, 3));

    /* A part is missing. The clock runs over meanwhile. */
    HOST_CHECK(Arrive(2, 2, 2, 'z', 0xffffff00) && !StoreExpire(&Store, 0xffffff00 + STORE_PART_MILLISECONDS - 1));
    HOST_CHECK(StoreExpire(&Store, 0xffffff00 + STORE_PART_MILLISECONDS) && Is(0, L"?z", &Number) && !HasParts());
    StoreRemove(&Store, Number);

    /* When all places are used the oldest message is given up */
    for (Index = 0; Index <= STORE_PART_COUNT; ++Index)
        HOST_CHECK(Arrive((UCHAR)(10 + Index), 2, 1, 'a', 100 + Index));
    HOST_CHECK(Store.Items.Count == 1 && Is(0, L"a?", &Number));
    StoreFree(&Store);
    return HOST_CHECK_DONE();
}
