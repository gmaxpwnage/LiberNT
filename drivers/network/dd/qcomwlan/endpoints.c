/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Connects to the firmware's services and shares the pipes between them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"

#define QCW_ENDPOINT_CONTROL        0

#define QCW_MESSAGE_READY           1
#define QCW_MESSAGE_CONNECT         2
#define QCW_MESSAGE_CONNECTED       3
#define QCW_MESSAGE_SETUP_DONE      5

#define QCW_SEND_ASK_CREDITS        0x01
#define QCW_RECEIVE_HAS_TRAILER     0x02
#define QCW_CONNECT_NO_CREDITS      0x0008
#define QCW_CONNECT_CREDITS_SHIFT   8
#define QCW_RECORD_CREDITS          1

/* The firmware has more, but it was only made to work with one command at a time */
#define QCW_CREDIT_COUNT            1

#pragma pack(push, 1)
typedef struct _QCW_HEADER
{
    UCHAR Endpoint;
    UCHAR Flags;
    USHORT Length;
    UCHAR TrailerLength;
    UCHAR Sequence;
    USHORT Reserved;
} QCW_HEADER, *PQCW_HEADER;

typedef struct _QCW_MESSAGE_HELLO
{
    USHORT Id;
    USHORT Credits;
    USHORT CreditSize;
    UCHAR Endpoints;
    UCHAR Reserved;
} QCW_MESSAGE_HELLO;

typedef struct _QCW_MESSAGE_ASK_SERVICE
{
    USHORT Id;
    USHORT Service;
    USHORT Flags;
    USHORT Reserved;
} QCW_MESSAGE_ASK_SERVICE;

typedef struct _QCW_MESSAGE_SERVICE
{
    USHORT Id;
    USHORT Service;
    UCHAR Status;
    UCHAR Endpoint;
    USHORT MaximumLength;
} QCW_MESSAGE_SERVICE;

typedef struct _QCW_MESSAGE_SETUP
{
    USHORT Id;
    USHORT Reserved;
    ULONG Flags;
    ULONG Reserved2;
} QCW_MESSAGE_SETUP;
#pragma pack(pop)

NTSTATUS
QcwServiceSend(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Endpoint,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    PQCW_ENDPOINT Target = &Device->Endpoints[Endpoint];
    QCW_HEADER Header = { 0 };
    NTSTATUS Status;

    ASSERT(Endpoint < QCW_ENDPOINT_COUNT && Target->Service);
    if (Length > Target->MaximumLength)
        return STATUS_INVALID_BUFFER_SIZE;
    Header.Endpoint = (UCHAR)Endpoint;
    Header.Flags = (Target->Service == QCW_SERVICE_COMMAND) ? QCW_SEND_ASK_CREDITS : 0;
    Header.Length = (USHORT)Length;
    Header.Sequence = Target->Sequence;
    Status = QcwPipeSend(Device, Target->Pipe, Endpoint, &Header, sizeof(Header), Data, Length);
    if (NT_SUCCESS(Status))
        ++Target->Sequence;
    return Status;
}

VOID
QcwFail(
    _Inout_ PQCW_DEVICE Device,
    _In_z_ PCSTR Reason)
{
    DPRINT1("qcomwlan: %s, state %u\n", Reason, Device->State);
    if (Device->State == QcwStopped || Device->State == QcwFailed)
        return;
    Device->State = QcwFailed;
    QcwStateChanged(Device);
}

static
VOID
QcwConnect(
    _Inout_ PQCW_DEVICE Device,
    _In_ USHORT Service)
{
    QCW_MESSAGE_ASK_SERVICE Message = { QCW_MESSAGE_CONNECT, Service, QCW_CONNECT_NO_CREDITS, 0 };

    if (Service == QCW_SERVICE_COMMAND)
        Message.Flags = QCW_CREDIT_COUNT << QCW_CONNECT_CREDITS_SHIFT;
    if (!NT_SUCCESS(QcwServiceSend(Device, QCW_ENDPOINT_CONTROL, &Message, sizeof(Message))))
        QcwFail(Device, "cannot ask for a service");
}

static
VOID
QcwConnected(
    _Inout_ PQCW_DEVICE Device,
    _In_ const QCW_MESSAGE_SERVICE *Message)
{
    USHORT Expected = (Device->State == QcwConnectingData) ? QCW_SERVICE_DATA : QCW_SERVICE_COMMAND;
    QCW_MESSAGE_SETUP Setup = { QCW_MESSAGE_SETUP_DONE, 0, 0, 0 };
    PQCW_ENDPOINT Endpoint;

    if (Message->Service != Expected || Message->Status || Message->Endpoint == QCW_ENDPOINT_CONTROL ||
        Message->Endpoint >= QCW_ENDPOINT_COUNT || !Message->MaximumLength || Device->Endpoints[Message->Endpoint].Service)
    {
        DPRINT1("qcomwlan: service %x, status %u, endpoint %u\n", Message->Service, Message->Status, Message->Endpoint);
        QcwFail(Device, "the firmware refused a service");
        return;
    }
    Endpoint = &Device->Endpoints[Message->Endpoint];
    Endpoint->Service = Message->Service;
    Endpoint->MaximumLength = Message->MaximumLength;

    if (Device->State == QcwConnectingData)
    {
        Endpoint->Pipe = 4;
        Device->DataEndpoint = Message->Endpoint;
        Device->State = QcwConnectingCommands;
        QcwConnect(Device, QCW_SERVICE_COMMAND);
        return;
    }
    Endpoint->Pipe = 3;
    Device->CommandEndpoint = Message->Endpoint;
    Device->Credits = QCW_CREDIT_COUNT;
    Device->State = QcwWaitingForServices;
    if (!NT_SUCCESS(QcwServiceSend(Device, QCW_ENDPOINT_CONTROL, &Setup, sizeof(Setup))))
        QcwFail(Device, "cannot finish the setup");
}

static
VOID
QcwControlMessage(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    QCW_MESSAGE_HELLO Hello;
    QCW_MESSAGE_SERVICE Service;
    USHORT Id;

    if (Length < sizeof(Id))
        return;
    RtlCopyMemory(&Id, Data, sizeof(Id));
    if (Id == QCW_MESSAGE_READY && Length >= sizeof(Hello) && Device->State == QcwWaitingForFirmware)
    {
        RtlCopyMemory(&Hello, Data, sizeof(Hello));
        DPRINT1("qcomwlan: firmware takes %u messages of %u bytes\n", Hello.Credits, Hello.CreditSize);
        if (!Hello.Credits || !Hello.CreditSize)
        {
            QcwFail(Device, "the firmware takes no messages");
            return;
        }
        Device->CreditSize = Hello.CreditSize;
        Device->State = QcwConnectingData;
        QcwConnect(Device, QCW_SERVICE_DATA);
    }
    else if (Id == QCW_MESSAGE_CONNECTED && Length >= sizeof(Service) &&
             (Device->State == QcwConnectingData || Device->State == QcwConnectingCommands))
    {
        RtlCopyMemory(&Service, Data, sizeof(Service));
        QcwConnected(Device, &Service);
    }
    else
    {
        DPRINT1("qcomwlan: unexpected message %u, %lu bytes\n", Id, Length);
    }
}

/* Records of an identifier, a length, two free bytes and the contents */
static
VOID
QcwTrailer(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Offset;

    while (Length >= 4 && Data[1] <= Length - 4)
    {
        if (Data[0] == QCW_RECORD_CREDITS)
        {
            /* Endpoint, credits, two free bytes */
            for (Offset = 0; Offset + 4 <= Data[1]; Offset += 4)
                if (Device->CommandEndpoint && Data[4 + Offset] == Device->CommandEndpoint)
                    Device->Credits += Data[5 + Offset];
        }
        Length -= 4 + Data[1];
        Data += 4 + Data[1];
    }
}

VOID
QcwServiceReceive(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const QCW_HEADER *Header = (const QCW_HEADER *)Data;
    ULONG Bytes;

    if (Length < sizeof(*Header) || Header->Length > Length - sizeof(*Header) ||
        Header->Endpoint >= QCW_ENDPOINT_COUNT || !Device->Endpoints[Header->Endpoint].Service)
    {
        DPRINT1("qcomwlan: bad message, %lu bytes\n", Length);
        return;
    }
    Bytes = Header->Length;
    Data += sizeof(*Header);
    if (Header->Flags & QCW_RECEIVE_HAS_TRAILER)
    {
        if (Header->TrailerLength > Bytes)
            return;
        Bytes -= Header->TrailerLength;
        QcwTrailer(Device, Data + Bytes, Header->TrailerLength);
    }
    if (Bytes)
    {
        if (Header->Endpoint == QCW_ENDPOINT_CONTROL)
            QcwControlMessage(Device, Data, Bytes);
        else if (Header->Endpoint == Device->CommandEndpoint)
            QcwCommandEvent(Device, Data, Bytes);
        else if (Header->Endpoint == Device->DataEndpoint)
            QcwDataMessage(Device, Data, Bytes);
    }
    QcwCommandsFlush(Device);
}

NTSTATUS
QcwStart(
    _Inout_ PQCW_DEVICE Device)
{
    ASSERT(Device->State == QcwStopped);
    if (Device->Memory.Size < QcwMemorySize())
        return STATUS_BUFFER_TOO_SMALL;
    RtlZeroMemory(Device->Endpoints, sizeof(Device->Endpoints));
    RtlZeroMemory(&Device->Capabilities, sizeof(Device->Capabilities));
    Device->Endpoints[QCW_ENDPOINT_CONTROL].Service = QCW_SERVICE_CONTROL;
    Device->Endpoints[QCW_ENDPOINT_CONTROL].MaximumLength = 256;
    Device->DataEndpoint = Device->CommandEndpoint = 0;
    Device->Credits = 0;
    Device->Scanning = FALSE;
    RtlZeroMemory(&Device->Link, sizeof(Device->Link));
    Device->State = QcwWaitingForFirmware;
    QcwPipesStart(Device);
    return STATUS_SUCCESS;
}

/* The firmware must have been switched off: it uses the memory until then */
VOID
QcwStop(
    _Inout_ PQCW_DEVICE Device)
{
    Device->State = QcwStopped;
    Device->Scanning = FALSE;
    Device->Link.State = QcwLinkIdle;
    QcwCommandsDiscard(Device);
    QcwDataStop(Device);
    while (Device->FirmwareMemoryCount)
        QcwFreeMemory(Device, &Device->FirmwareMemory[--Device->FirmwareMemoryCount]);
}
