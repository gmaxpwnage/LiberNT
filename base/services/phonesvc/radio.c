/*
 * PROJECT:     LiberNT Phone Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests to the driver of the cellular radio
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <winioctl.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <libernt/drivers/cellradio.h>
#include "radio.h"

/* The device is opened for overlapped requests, so that one that waits does not hold up the others */
static
DWORD
Control(
    _In_ HANDLE Radio,
    _In_ DWORD Code,
    _In_reads_bytes_opt_(InputSize) PVOID Input,
    _In_ DWORD InputSize,
    _Out_writes_bytes_(OutputSize) PVOID Output,
    _In_ DWORD OutputSize,
    _In_opt_ HANDLE Wake,
    _In_ DWORD Milliseconds)
{
    OVERLAPPED Overlapped = { 0 };
    HANDLE Events[2];
    DWORD Bytes = 0, Error = ERROR_SUCCESS;

    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent)
        return GetLastError();
    Events[0] = Overlapped.hEvent;
    Events[1] = Wake;
    if (!DeviceIoControl(Radio, Code, Input, InputSize, Output, OutputSize, NULL, &Overlapped))
        Error = GetLastError();
    if (Error == ERROR_IO_PENDING)
    {
        if (WaitForMultipleObjects(Wake ? 2 : 1, Events, FALSE, Milliseconds) != WAIT_OBJECT_0)
            CancelIoEx(Radio, &Overlapped);
        Error = ERROR_SUCCESS;
    }
    if (!Error && !GetOverlappedResult(Radio, &Overlapped, &Bytes, TRUE))
        Error = GetLastError();
    if (!Error && Bytes != OutputSize)
        Error = ERROR_INVALID_DATA;
    CloseHandle(Overlapped.hEvent);
    return Error;
}

HANDLE
RadioOpen(VOID)
{
    HANDLE Radio = INVALID_HANDLE_VALUE;
    PWSTR List = NULL, Path;
    CONFIGRET Result;
    ULONG Length;

    do
    {
        if (List)
            HeapFree(GetProcessHeap(), 0, List);
        List = NULL;
        if (CM_Get_Device_Interface_List_SizeW(&Length, (LPGUID)&GUID_DEVINTERFACE_CELLRADIO, NULL, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
            Length <= 1)
            return INVALID_HANDLE_VALUE;
        List = HeapAlloc(GetProcessHeap(), 0, Length * sizeof(WCHAR));
        if (!List)
            return INVALID_HANDLE_VALUE;
        Result = CM_Get_Device_Interface_ListW((LPGUID)&GUID_DEVINTERFACE_CELLRADIO, NULL, List, Length, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    } while (Result == CR_BUFFER_SMALL);
    for (Path = List; Result == CR_SUCCESS && *Path && Radio == INVALID_HANDLE_VALUE; Path += wcslen(Path) + 1)
        Radio = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    HeapFree(GetProcessHeap(), 0, List);
    return Radio;
}

BOOL
RadioGetStatus(
    _In_ HANDLE Radio,
    _Out_ PCELLRADIO_STATUS Status)
{
    ZeroMemory(Status, sizeof(*Status));
    return !Control(Radio, IOCTL_CELLRADIO_GET_STATUS, NULL, 0, Status, sizeof(*Status), NULL, INFINITE);
}

DWORD
RadioRequest(
    _In_ HANDLE Radio,
    _In_ const CELLRADIO_REQUEST *Request,
    _Out_ PDWORD Number)
{
    *Number = 0;
    return Control(Radio, IOCTL_CELLRADIO_REQUEST, (PVOID)Request, sizeof(*Request), Number, sizeof(*Number), NULL, INFINITE);
}

BOOL
RadioReadMessage(
    _In_ HANDLE Radio,
    _Out_ PCELLRADIO_MESSAGE Message)
{
    return !Control(Radio, IOCTL_CELLRADIO_READ_MESSAGE, NULL, 0, Message, sizeof(*Message), NULL, INFINITE);
}

BOOL
RadioWait(
    _In_ HANDLE Radio,
    _In_ HANDLE Wake,
    _In_ DWORD Milliseconds,
    _Inout_ PDWORD Seen)
{
    DWORD Number = 0, Error;

    Error = Control(Radio, IOCTL_CELLRADIO_WAIT, Seen, sizeof(*Seen), &Number, sizeof(Number), Wake, Milliseconds);
    if (!Error)
        *Seen = Number;
    return !Error || Error == ERROR_OPERATION_ABORTED;
}
