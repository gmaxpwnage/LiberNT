/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Command-line tool for calls and text messages
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <stdio.h>
#include <wchar.h>
#include <libernt/drivers/cellradio.h>
#include "pdu.h"
#include "history.h"
#include "client.h"

static
VOID
PrintAddress(
    _In_z_ PCWSTR Name,
    _In_reads_(4) const UCHAR *Address)
{
    wprintf(L"%ls %u.%u.%u.%u\n", Name, Address[0], Address[1], Address[2], Address[3]);
}

static
VOID
PrintStatus(
    _In_ const CELLRADIO_STATUS *Status)
{
    static const PCWSTR Registrations[] = { L"not registered", L"registered", L"searching", L"refused by the network", L"unknown" };
    static const PCWSTR States[] = { L"none", L"starting", L"incoming", L"active", L"in progress", L"ringing", L"held", L"waiting", L"ending", L"ended", L"being set up" };
    const CELLRADIO_CALL *Call;
    ULONG Index;

    wprintf(L"radio: %ls, %ls%ls%ls\n", Status->Online ? L"on" : L"off",
            Status->Registration < ARRAYSIZE(Registrations) ? Registrations[Status->Registration] : L"unknown",
            Status->Radio == CELLRADIO_RADIO_LTE ? L", LTE" : L"", Status->Roaming ? L", roaming" : L"");
    wprintf(L"network: %hs (%lu %02lu), signal %ld dBm\n", Status->Operator, Status->CountryCode, Status->NetworkCode, Status->SignalPower);
    wprintf(L"calls: %ls, messages: %ls, own number: %ls\n", Status->VoiceReady ? L"ready" : L"not ready",
            Status->MessagesReady ? L"ready" : L"not ready", Status->OwnNumber[0] ? L"known" : L"not known");
    wprintf(L"data: %ls\n", Status->Data.Connected ? L"connected" : L"not connected");
    if (Status->Data.Connected)
    {
        PrintAddress(L"  address", Status->Data.Address);
        PrintAddress(L"  name server", Status->Data.NameServers[0]);
        wprintf(L"  largest packet %lu\n", Status->Data.PacketMaximum);
    }
    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
    {
        Call = &Status->Calls[Index];
        if (Call->State != CELLRADIO_CALL_NONE)
        {
            wprintf(L"call %u: %ls, %ls\n", Call->Id, Call->Incoming ? L"to this phone" : L"from this phone",
                    Call->State < ARRAYSIZE(States) ? States[Call->State] : L"unknown");
        }
    }
    wprintf(L"items waiting: %lu\n", Status->MessageCount);
}

/* They stay for the Phone app */
static
VOID
PrintItems(
    _In_ HANDLE Radio)
{
    WCHAR Line[HISTORY_LINE_LENGTH];
    DWORD Number = 0;

    while (PhoneGetItem(Radio, Number, &Number, Line))
        wprintf(L"%lu\t%ls", Number, Line);
}

/* Waits for the modem's answer. Returns the error, 0 = success. */
static
ULONG
WaitForRequest(
    _In_ HANDLE Radio,
    _In_ ULONG Class,
    _In_ ULONG Request)
{
    CELLRADIO_STATUS Status;
    ULONG Started = GetTickCount();

    if (!Request)
    {
        wprintf(L"the request was not taken: %lu\n", GetLastError());
        return MAXDWORD;
    }
    while (PhoneGetStatus(Radio, &Status))
    {
        if (Status.RequestDone[Class] == Request)
        {
            wprintf(L"answered after %lu ms with %lu\n", GetTickCount() - Started, Status.RequestError[Class]);
            return Status.RequestError[Class];
        }
        Sleep(20);
    }
    return MAXDWORD;
}

/* The number as typed, or the SIM's own number for "self" */
static
BOOL
FindNumber(
    _In_ HANDLE Radio,
    _In_z_ PCWSTR Typed,
    _Out_writes_z_(Size) PWSTR Number,
    _In_ ULONG Size)
{
    CELLRADIO_STATUS Status;

    if (wcscmp(Typed, L"self"))
    {
        _snwprintf(Number, Size, L"%ls", Typed);
    }
    else
    {
        if (!PhoneGetStatus(Radio, &Status) || !Status.OwnNumber[0])
        {
            wprintf(L"the own number is not known\n");
            return FALSE;
        }
        _snwprintf(Number, Size, L"%ls%hs", Status.OwnNumber[0] == '+' ? L"" : L"+", Status.OwnNumber);
    }
    Number[Size - 1] = UNICODE_NULL;
    return TRUE;
}

/* Dials, shows what becomes of the call and ends it after some seconds */
static
int
Call(
    _In_ HANDLE Radio,
    _In_z_ PCWSTR Number,
    _In_ ULONG Seconds)
{
    ULONG Started = GetTickCount(), Elapsed, Index;
    CELLRADIO_STATUS Status, Last = { 0 };
    BOOL Seen = FALSE, Active;
    int Result;

    Result = WaitForRequest(Radio, CELLRADIO_CLASS_CALLS, PhoneDial(Radio, Number)) != 0;
    while (!Result && PhoneGetStatus(Radio, &Status))
    {
        Elapsed = GetTickCount() - Started;
        if (memcmp(Last.Calls, Status.Calls, sizeof(Status.Calls)))
        {
            wprintf(L"after %lu ms:\n", Elapsed);
            PrintStatus(&Status);
            Last = Status;
        }
        for (Active = FALSE, Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
            Active |= Status.Calls[Index].State != CELLRADIO_CALL_NONE && Status.Calls[Index].State != CELLRADIO_CALL_ENDED;
        if (Seen && !Active)
        {
            wprintf(L"the other side or the network ended the call\n");
            return 0;
        }
        Seen |= Active;
        if (Elapsed >= Seconds * 1000)
        {
            for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
            {
                if (Status.Calls[Index].State != CELLRADIO_CALL_NONE && Status.Calls[Index].State != CELLRADIO_CALL_ENDED)
                    Result |= WaitForRequest(Radio, CELLRADIO_CLASS_CALLS, PhoneEnd(Radio, Status.Calls[Index].Id)) != 0;
            }
            break;
        }
        Sleep(50);
    }
    return Result;
}

static
int
SendText(
    _In_ HANDLE Radio,
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Text)
{
    ULONG Count = PduCountParts(Text), Part;
    UCHAR Reference = (UCHAR)GetTickCount();

    if (!Count)
    {
        wprintf(L"the text is too long\n");
        return 1;
    }
    for (Part = 0; Part < Count; ++Part)
    {
        if (WaitForRequest(Radio, CELLRADIO_CLASS_MESSAGES, PhoneSendPart(Radio, Number, Text, Reference, Part)))
            return 1;
    }
    return 0;
}

static
int
WaitUntilReady(
    _In_ HANDLE Radio,
    _In_ ULONG Seconds)
{
    ULONG Started = GetTickCount();
    CELLRADIO_STATUS Status;
    BOOL Ready = FALSE;

    while (PhoneGetStatus(Radio, &Status))
    {
        Ready = Status.Data.Connected && Status.MessagesReady && Status.VoiceReady && Status.OwnNumber[0];
        if (Ready || GetTickCount() - Started >= Seconds * 1000)
            break;
        Sleep(200);
    }
    wprintf(L"%ls after %lu ms\n", Ready ? L"ready" : L"not ready", GetTickCount() - Started);
    PrintStatus(&Status);
    return !Ready;
}

int
wmain(
    int Count,
    WCHAR **Arguments)
{
    PCWSTR Command = Count > 1 ? Arguments[1] : L"";
    WCHAR Number[CELLRADIO_NUMBER_LENGTH + 2];
    CELLRADIO_STATUS Status;
    HANDLE Radio;
    int Result = 0;

    Radio = PhoneOpen();
    if (Radio == INVALID_HANDLE_VALUE)
    {
        wprintf(L"no cellular radio: %lu\n", GetLastError());
        return 1;
    }
    if (Count >= 3 && wcscmp(Command, L"tones") && !FindNumber(Radio, Arguments[2], Number, ARRAYSIZE(Number)))
        Result = 1;
    else if (!wcscmp(Command, L"status") && PhoneGetStatus(Radio, &Status))
        PrintStatus(&Status);
    else if (!wcscmp(Command, L"wait") && Count == 3)
        Result = WaitUntilReady(Radio, wcstoul(Arguments[2], NULL, 10));
    else if (!wcscmp(Command, L"send") && Count == 4)
        Result = SendText(Radio, Number, Arguments[3]);
    else if (!wcscmp(Command, L"read"))
        PrintItems(Radio);
    else if (!wcscmp(Command, L"dial") && Count == 3)
        Result = WaitForRequest(Radio, CELLRADIO_CLASS_CALLS, PhoneDial(Radio, Number)) != 0;
    else if (!wcscmp(Command, L"call") && Count == 4)
        Result = Call(Radio, Number, wcstoul(Arguments[3], NULL, 10));
    else if (!wcscmp(Command, L"answer") && Count == 3)
        Result = WaitForRequest(Radio, CELLRADIO_CLASS_CALLS, PhoneAnswer(Radio, wcstoul(Arguments[2], NULL, 10))) != 0;
    else if (!wcscmp(Command, L"tones") && Count == 4)
        Result = WaitForRequest(Radio, CELLRADIO_CLASS_TONES, PhoneSendTones(Radio, wcstoul(Arguments[2], NULL, 10), Arguments[3])) != 0;
    else if (!wcscmp(Command, L"end") && Count == 3)
        Result = WaitForRequest(Radio, CELLRADIO_CLASS_CALLS, PhoneEnd(Radio, wcstoul(Arguments[2], NULL, 10))) != 0;
    else
    {
        wprintf(L"phonectl status | wait SECONDS | send NUMBER|self TEXT | read | dial NUMBER|self | call NUMBER|self SECONDS | answer CALL | tones CALL KEYS | end CALL\n");
        Result = 1;
    }
    PhoneClose(Radio);
    return Result;
}
