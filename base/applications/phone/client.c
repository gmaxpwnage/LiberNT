/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests to the driver of the cellular radio
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <winioctl.h>
#include <libernt/drivers/qccell.h>
#include "pdu.h"
#include "client.h"

HANDLE
PhoneOpen(VOID)
{
    return CreateFileW(L"\\\\.\\" QCCELL_DEVICE_NAME, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

BOOL
PhoneGetStatus(
    _In_ HANDLE Radio,
    _Out_ PQCCELL_STATUS Status)
{
    DWORD Bytes;

    ZeroMemory(Status, sizeof(*Status));
    return DeviceIoControl(Radio, IOCTL_QCCELL_GET_STATUS, NULL, 0, Status, sizeof(*Status), &Bytes, NULL) && Bytes == sizeof(*Status);
}

static
ULONG
PhoneRequest(
    _In_ HANDLE Radio,
    _In_ PQCCELL_REQUEST Request)
{
    ULONG Number = 0;
    DWORD Bytes;

    if (!DeviceIoControl(Radio, IOCTL_QCCELL_REQUEST, Request, sizeof(*Request), &Number, sizeof(Number), &Bytes, NULL))
        return 0;
    return Number;
}

ULONG
PhoneDial(
    _In_ HANDLE Radio,
    _In_z_ PCWSTR Number)
{
    QCCELL_REQUEST Request = { QccellDial };
    ULONG Length = 0;

    /* People write numbers with spaces, dashes and brackets */
    for (; *Number; ++Number)
    {
        if ((*Number >= L'0' && *Number <= L'9') || *Number == L'*' || *Number == L'#' || (*Number == L'+' && !Length))
        {
            if (Length == QCCELL_NUMBER_LENGTH)
                break;
            Request.Number[Length++] = (CHAR)*Number;
        }
        else if (!wcschr(L" -().", *Number))
        {
            break;
        }
    }
    if (*Number || !Length)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    return PhoneRequest(Radio, &Request);
}

ULONG
PhoneAnswer(
    _In_ HANDLE Radio,
    _In_ ULONG Call)
{
    QCCELL_REQUEST Request = { QccellAnswer, Call };

    return PhoneRequest(Radio, &Request);
}

ULONG
PhoneEnd(
    _In_ HANDLE Radio,
    _In_ ULONG Call)
{
    QCCELL_REQUEST Request = { QccellEnd, Call };

    return PhoneRequest(Radio, &Request);
}

ULONG
PhoneSendPart(
    _In_ HANDLE Radio,
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Text,
    _In_ UCHAR Reference,
    _In_ ULONG Part)
{
    QCCELL_REQUEST Request = { QccellSendMessage };

    Request.Length = (UCHAR)PduEncode(Number, Text, Reference, Part, Request.Pdu);
    if (!Request.Length)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    return PhoneRequest(Radio, &Request);
}

BOOL
PhoneReadMessage(
    _In_ HANDLE Radio,
    _Out_ PPDU_MESSAGE Message)
{
    QCCELL_MESSAGE Received;
    DWORD Bytes;

    ZeroMemory(Message, sizeof(*Message));
    if (!DeviceIoControl(Radio, IOCTL_QCCELL_READ_MESSAGE, NULL, 0, &Received, sizeof(Received), &Bytes, NULL) || Bytes != sizeof(Received))
        return FALSE;
    if (!PduDecode(Received.Pdu, Received.Length, Message))
        ZeroMemory(Message, sizeof(*Message));
    return TRUE;
}
