/*
 * PROJECT:     LiberNT Phone Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Follows the cellular radio and keeps what comes until a program has taken it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "phonesvc.h"
#include <sddl.h>
#include <shlobj.h>
#include <stdlib.h>
#include <wchar.h>

#define RETRY_MILLISECONDS          2000
#define CHECK_MILLISECONDS          30000

static CRITICAL_SECTION Lock;
static CONDITION_VARIABLE Changed;
static DWORD StateNumber = 1;
static BOOL Stopped;
static BOOL Unsaved;
static HANDLE Radio = INVALID_HANDLE_VALUE;
static CELLRADIO_STATUS Status;
static HISTORY_CALL Followed[CELLRADIO_CALL_COUNT];
static STORE Store;

/* Only the system, the administrators and this service can read what is in the folder */
static
BOOL
FilePath(
    _Out_writes_z_(MAX_PATH) PWSTR Path,
    _In_z_ PCWSTR Name)
{
    SECURITY_ATTRIBUTES Security = { sizeof(Security) };

    if (FAILED(SHGetFolderPathW(NULL, CSIDL_COMMON_APPDATA, NULL, SHGFP_TYPE_CURRENT, Path)) || wcslen(Path) > MAX_PATH - 40)
        return FALSE;
    wcscat(Path, L"\\LiberNT");
    CreateDirectoryW(Path, NULL);
    wcscat(Path, L"\\Phone");
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;LS)", SDDL_REVISION_1,
                                                             &Security.lpSecurityDescriptor, NULL))
    {
        CreateDirectoryW(Path, &Security);
        LocalFree(Security.lpSecurityDescriptor);
    }
    wcscat(Path, Name);
    return TRUE;
}

static
VOID
Load(VOID)
{
    WCHAR Path[MAX_PATH];
    LARGE_INTEGER Size;
    PWSTR Content;
    HANDLE File;
    DWORD Bytes;

    if (!FilePath(Path, L"\\waiting.txt"))
        return;
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    if (GetFileSizeEx(File, &Size) && Size.QuadPart < 0x4000000)
    {
        Content = malloc(Size.LowPart + sizeof(WCHAR));
        if (Content && ReadFile(File, Content, Size.LowPart, &Bytes, NULL))
        {
            Content[Bytes / sizeof(WCHAR)] = UNICODE_NULL;
            /* Behind the byte order mark */
            StoreRead(&Store, Content + (Bytes >= sizeof(WCHAR)), GetTickCount());
        }
        free(Content);
    }
    CloseHandle(File);
}

/* The old file stays until the new one is complete */
static
VOID
Save(VOID)
{
    static const WCHAR Mark = 0xfeff;
    WCHAR Path[MAX_PATH], NewPath[MAX_PATH];
    PWSTR Content = StoreFormat(&Store);
    DWORD Bytes, Length;
    HANDLE File;

    Unsaved = TRUE;
    if (Content && FilePath(Path, L"\\waiting.txt") && FilePath(NewPath, L"\\waiting.new"))
    {
        File = CreateFileW(NewPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            Length = (DWORD)(wcslen(Content) * sizeof(WCHAR));
            Unsaved = !WriteFile(File, &Mark, sizeof(Mark), &Bytes, NULL) || !WriteFile(File, Content, Length, &Bytes, NULL) ||
                      Bytes != Length || !FlushFileBuffers(File);
            CloseHandle(File);
            Unsaved = Unsaved || !MoveFileExW(NewPath, Path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }
    }
    if (Unsaved)
        DPRINT1("phonesvc: the messages are only in memory: %lu\n", GetLastError());
    free(Content);
}

/* The lock is held */
static
VOID
Announce(VOID)
{
    /* Zero is the state that no one has seen */
    if (!++StateNumber)
        ++StateNumber;
    WakeAllConditionVariable(&Changed);
}

static
BOOL
IsRinging(VOID)
{
    ULONG Index;

    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
    {
        if (Status.Calls[Index].State == CELLRADIO_CALL_INCOMING || Status.Calls[Index].State == CELLRADIO_CALL_WAITING)
            return TRUE;
    }
    return FALSE;
}

static
BOOL
Follow(VOID)
{
    BOOL New = Unsaved, There, Rang = IsRinging(), Show, Covered;
    CELLRADIO_MESSAGE Message;
    SYSTEMTIME Now;

    EnterCriticalSection(&Lock);
    There = RadioGetStatus(Radio, &Status);
    Show = !Rang && IsRinging();
    while (There && RadioReadMessage(Radio, &Message))
    {
        if (StoreAddMessage(&Store, Message.Pdu, Message.Length, GetTickCount()))
            New = Show = TRUE;
        else
            DPRINT1("phonesvc: a message cannot be read\n");
    }
    GetLocalTime(&Now);
    if (HistoryFollowCalls(&Store.Items, Followed, Status.Calls, GetTickCount(), &Now))
        New = TRUE;
    if (StoreExpire(&Store, GetTickCount()))
        New = TRUE;
    if (New)
        Save();
    Announce();
    LeaveCriticalSection(&Lock);
    /* Only this thread changes the calls */
    Covered = ProximityFollowCalls(Status.Calls);
    /* The system may sleep. The programs that tell the user about a call or a message only run while the display is on. */
    if (Show && !Covered)
        SetThreadExecutionState(ES_DISPLAY_REQUIRED);
    return There;
}

VOID
LineInitialize(
    _In_z_ PCWSTR MissingPart)
{
    InitializeCriticalSection(&Lock);
    InitializeConditionVariable(&Changed);
    StoreInitialize(&Store, MissingPart);
    ZeroMemory(Followed, sizeof(Followed));
    Stopped = FALSE;
    Load();
}

VOID
LineFree(VOID)
{
    StoreFree(&Store);
    DeleteCriticalSection(&Lock);
}

VOID
LineRun(
    _In_ HANDLE Stop)
{
    DWORD Seen;

    do
    {
        EnterCriticalSection(&Lock);
        Radio = RadioOpen();
        LeaveCriticalSection(&Lock);
        if (Radio == INVALID_HANDLE_VALUE)
            continue;
        for (Seen = 0; RadioWait(Radio, Stop, CHECK_MILLISECONDS, &Seen) && WaitForSingleObject(Stop, 0) && Follow();)
            ;
        EnterCriticalSection(&Lock);
        CloseHandle(Radio);
        Radio = INVALID_HANDLE_VALUE;
        ZeroMemory(&Status, sizeof(Status));
        Announce();
        LeaveCriticalSection(&Lock);
        ProximityFollowCalls(Status.Calls);
    }
    while (WaitForSingleObject(Stop, RETRY_MILLISECONDS));

    EnterCriticalSection(&Lock);
    Stopped = TRUE;
    WakeAllConditionVariable(&Changed);
    LeaveCriticalSection(&Lock);
}

DWORD
LineWait(
    _In_ DWORD Seen,
    _In_ DWORD Milliseconds,
    _Out_ PDWORD Number)
{
    DWORD Started = GetTickCount(), Passed = 0, Error;

    EnterCriticalSection(&Lock);
    while (!Stopped && StateNumber == Seen && Passed < Milliseconds)
    {
        SleepConditionVariableCS(&Changed, &Lock, Milliseconds - Passed);
        Passed = GetTickCount() - Started;
    }
    *Number = StateNumber;
    Error = Stopped ? ERROR_SHUTDOWN_IN_PROGRESS : ERROR_SUCCESS;
    LeaveCriticalSection(&Lock);
    return Error;
}

DWORD
LineGetStatus(
    _Out_ PCELLRADIO_STATUS Copy)
{
    DWORD Error;

    EnterCriticalSection(&Lock);
    *Copy = Status;
    Copy->MessageCount = Store.Items.Count;
    Error = Radio == INVALID_HANDLE_VALUE ? ERROR_DEV_NOT_EXIST : ERROR_SUCCESS;
    LeaveCriticalSection(&Lock);
    return Error;
}

/* A call that rings and is ended was declined, not missed */
static
VOID
NoteDeclined(
    _In_ ULONG Id)
{
    ULONG Index;

    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
    {
        if (Followed[Index].Used && Followed[Index].Id == Id && Followed[Index].Incoming)
            Followed[Index].Declined = TRUE;
    }
}

DWORD
LineRequest(
    _In_ const CELLRADIO_REQUEST *Request,
    _Out_ PDWORD Number)
{
    DWORD Error = ERROR_DEV_NOT_EXIST;

    *Number = 0;
    EnterCriticalSection(&Lock);
    if (Radio != INVALID_HANDLE_VALUE)
        Error = RadioRequest(Radio, Request, Number);
    if (!Error && Request->Kind == CellRadioEnd)
        NoteDeclined(Request->Call);
    LeaveCriticalSection(&Lock);
    return Error;
}

DWORD
LineGetItem(
    _In_ DWORD After,
    _Out_ PDWORD Number,
    _Out_writes_z_(HISTORY_LINE_LENGTH) PWSTR Line)
{
    const HISTORY_ENTRY *Entry;

    EnterCriticalSection(&Lock);
    Entry = StoreFind(&Store, After, Number);
    if (Entry)
        HistoryFormatLine(Entry, Line);
    LeaveCriticalSection(&Lock);
    return Entry ? ERROR_SUCCESS : ERROR_NO_MORE_ITEMS;
}

DWORD
LineRemoveItems(
    _In_ DWORD Number)
{
    EnterCriticalSection(&Lock);
    if (StoreRemove(&Store, Number))
        Save();
    LeaveCriticalSection(&Lock);
    return ERROR_SUCCESS;
}

DWORD
LineGetCall(
    _Out_ PDWORD Call,
    _Out_ PDWORD State,
    _Out_ PDWORD Seconds,
    _Out_ PDWORD Muted,
    _In_ DWORD Length,
    _Out_writes_z_(Length) PWSTR Number)
{
    ULONG Picked, Index;

    *Call = *Seconds = *Muted = 0;
    *State = CELLRADIO_CALL_NONE;
    *Number = UNICODE_NULL;
    EnterCriticalSection(&Lock);
    Picked = HistoryPickCall(Status.Calls);
    if (Picked < CELLRADIO_CALL_COUNT)
    {
        *Call = Status.Calls[Picked].Id;
        *State = Status.Calls[Picked].State;
        *Muted = Status.Muted != 0;
        for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
        {
            if (!Followed[Index].Used || Followed[Index].Id != *Call)
                continue;
            if (Followed[Index].Answered)
                *Seconds = (GetTickCount() - Followed[Index].AnsweredTicks) / 1000;
            wcsncpy(Number, Followed[Index].Number, Length - 1);
            Number[Length - 1] = UNICODE_NULL;
        }
    }
    LeaveCriticalSection(&Lock);
    return Picked < CELLRADIO_CALL_COUNT ? ERROR_SUCCESS : ERROR_NOT_FOUND;
}
