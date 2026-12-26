/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Message router: nodes, ports, services and the messages between them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_ROUTER_VERSION          1

typedef struct _QCM_ROUTER_HEADER
{
    ULONG Version;
    ULONG Kind;
    ULONG SourceNode;
    ULONG SourcePort;
    ULONG Confirm;
    ULONG Length;
    ULONG TargetNode;
    ULONG TargetPort;
} QCM_ROUTER_HEADER, *PQCM_ROUTER_HEADER;

/* Kind, then service, instance, node and port, or node and port */
typedef struct _QCM_ROUTER_CONTROL
{
    ULONG Kind;
    ULONG Value[4];
} QCM_ROUTER_CONTROL, *PQCM_ROUTER_CONTROL;

#pragma pack(push, 1)
typedef struct _QCM_QMI_HEADER
{
    UCHAR Kind;
    USHORT Transaction;
    USHORT Id;
    USHORT Length;
} QCM_QMI_HEADER, *PQCM_QMI_HEADER;

typedef struct _QCM_QMI_TAG
{
    UCHAR Tag;
    USHORT Length;
} QCM_QMI_TAG, *PQCM_QMI_TAG;
#pragma pack(pop)

C_ASSERT(sizeof(QCM_ROUTER_HEADER) == 32);
C_ASSERT(sizeof(QCM_ROUTER_CONTROL) == 20);
C_ASSERT(sizeof(QCM_QMI_HEADER) == 7);
C_ASSERT(sizeof(QCM_QMI_TAG) == 3);

NTSTATUS
QcmRouterSend(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Kind,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    QCM_ROUTER_HEADER Header = { QCM_ROUTER_VERSION, Kind, QCM_NODE_LOCAL, LocalPort, 0, Length, Link->Peer->Node, RemotePort };
    NTSTATUS Status = QcmLinkQueue(Link, QCM_CHANNEL_ROUTER, &Header, sizeof(Header), Data, Length);

    if (!NT_SUCCESS(Status))
        DPRINT1("qcmodem: message of %lu bytes not sent, 0x%08lx\n", Length, Status);
    return Status;
}

ULONG
QcmRouterOpenPort(
    _Inout_ PQCM_LINK Link,
    _In_ PQCM_PORT_ROUTINE Routine,
    _In_opt_ PVOID Context)
{
    ULONG Index;

    for (Index = 0; Index < QCM_PORT_COUNT; ++Index)
    {
        if (!Link->Ports[Index].Routine)
        {
            Link->Ports[Index].Routine = Routine;
            Link->Ports[Index].Context = Context;
            return QCM_PORT_FIRST + Index;
        }
    }
    DPRINT1("qcmodem: no free port\n");
    return 0;
}

VOID
QcmRouterClosePort(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG LocalPort)
{
    if (LocalPort >= QCM_PORT_FIRST && LocalPort < QCM_PORT_FIRST + QCM_PORT_COUNT)
        Link->Ports[LocalPort - QCM_PORT_FIRST].Routine = NULL;
}

VOID
QcmRouterOffer(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Service,
    _In_ ULONG Instance,
    _In_ ULONG LocalPort)
{
    QCM_ROUTER_CONTROL Control = { QCM_PACKET_NEW_SERVICE, { Service, Instance, QCM_NODE_LOCAL, LocalPort } };

    if (LocalPort)
        QcmRouterSend(Link, QCM_PACKET_NEW_SERVICE, QCM_PORT_CONTROL, QCM_PORT_CONTROL, &Control, sizeof(Control));
}

VOID
QcmRouterReceive(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const ULONG *Packet,
    _In_ ULONG Length)
{
    const QCM_ROUTER_HEADER *Header = (const QCM_ROUTER_HEADER *)Packet;
    const QCM_ROUTER_CONTROL *Control = (const QCM_ROUTER_CONTROL *)(Header + 1);
    QCM_ROUTER_CONTROL Answer = { 0 };
    PQCM_PORT Port;

    if (Length < sizeof(*Header) || Header->Version != QCM_ROUTER_VERSION || Header->Length > Length - sizeof(*Header))
    {
        DPRINT1("qcmodem: broken router packet, %lu bytes, version %lx\n", Length, Length ? Packet[0] : 0);
        return;
    }

    if (Header->Confirm)
    {
        Answer.Kind = QCM_PACKET_RESUME;
        Answer.Value[0] = Header->TargetNode;
        Answer.Value[1] = Header->TargetPort;
        QcmRouterSend(Link, QCM_PACKET_RESUME, Header->TargetPort, Header->SourcePort, &Answer, sizeof(Answer));
    }

    if (Header->Kind == QCM_PACKET_DATA)
    {
        if (Header->TargetPort < QCM_PORT_FIRST || Header->TargetPort >= QCM_PORT_FIRST + QCM_PORT_COUNT)
            return;
        Port = &Link->Ports[Header->TargetPort - QCM_PORT_FIRST];
        if (Port->Routine)
            Port->Routine(Link, Port->Context, Header->TargetPort, Header->SourcePort, (const UCHAR *)(Header + 1), Header->Length);
        return;
    }

    if (Header->Length < sizeof(*Control))
        return;
    switch (Header->Kind)
    {
        case QCM_PACKET_HELLO:
            Answer.Kind = QCM_PACKET_HELLO;
            Answer.Value[0] = Answer.Value[1] = 0;
            QcmRouterSend(Link, QCM_PACKET_HELLO, QCM_PORT_CONTROL, QCM_PORT_CONTROL, &Answer, sizeof(Answer));
            Link->Peer->Offer(Link);
            break;

        case QCM_PACKET_NEW_SERVICE:
            DPRINT("qcmodem: processor %u: service %lu, instance %lx, port %lx\n",
                   Link->Peer->Host, Control->Value[0], Control->Value[1], Control->Value[3]);
            if (Control->Value[2] == Link->Peer->Node)
                Link->Peer->ServiceArrived(Link, Control->Value[0], Control->Value[1], Control->Value[3]);
            break;

        case QCM_PACKET_SERVICE_GONE:
            DPRINT1("qcmodem: service %lu, instance %lx is gone\n", Control->Value[0], Control->Value[1]);
            break;
    }
}

VOID
QcmQmiStart(
    _Out_ PQCM_QMI Message,
    _In_ UCHAR Kind,
    _In_ USHORT Transaction,
    _In_ USHORT Id)
{
    PQCM_QMI_HEADER Header = (PQCM_QMI_HEADER)Message->Data;

    Header->Kind = Kind;
    Header->Transaction = Transaction;
    Header->Id = Id;
    Header->Length = 0;
    Message->Length = sizeof(*Header);
}

VOID
QcmQmiAdd(
    _Inout_ PQCM_QMI Message,
    _In_ UCHAR Tag,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    PQCM_QMI_HEADER Header = (PQCM_QMI_HEADER)Message->Data;
    PQCM_QMI_TAG Entry = (PQCM_QMI_TAG)(Message->Data + Message->Length);

    ASSERT(Message->Length + sizeof(*Entry) + Length <= sizeof(Message->Data));
    if (Message->Length + sizeof(*Entry) + Length > sizeof(Message->Data))
        return;
    Entry->Tag = Tag;
    Entry->Length = (USHORT)Length;
    RtlCopyMemory(Entry + 1, Data, Length);
    Message->Length += sizeof(*Entry) + Length;
    Header->Length = (USHORT)(Message->Length - sizeof(*Header));
}

VOID
QcmQmiAddResult(
    _Inout_ PQCM_QMI Message,
    _In_ BOOLEAN Success)
{
    /* Result, then the error: 1 = internal */
    USHORT Result[2] = { !Success, !Success };

    QcmQmiAdd(Message, QCM_TAG_RESULT, Result, sizeof(Result));
}

NTSTATUS
QcmQmiSend(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_ const QCM_QMI *Message)
{
    return QcmRouterSend(Link, QCM_PACKET_DATA, LocalPort, RemotePort, Message->Data, Message->Length);
}

BOOLEAN
QcmQmiParse(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _Out_ PUCHAR Kind,
    _Out_ PUSHORT Transaction,
    _Out_ PUSHORT Id)
{
    const QCM_QMI_HEADER *Header = (const QCM_QMI_HEADER *)Data;

    if (Length < sizeof(*Header) || Header->Length > Length - sizeof(*Header))
        return FALSE;
    *Kind = Header->Kind;
    *Transaction = Header->Transaction;
    *Id = Header->Id;
    return TRUE;
}

const UCHAR *
QcmQmiFind(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ UCHAR Tag,
    _In_ ULONG Minimum,
    _Out_opt_ PULONG Size)
{
    const QCM_QMI_TAG *Entry;
    ULONG Offset = sizeof(QCM_QMI_HEADER);

    while (Offset + sizeof(*Entry) <= Length)
    {
        Entry = (const QCM_QMI_TAG *)(Data + Offset);
        Offset += sizeof(*Entry);
        if (Entry->Length > Length - Offset)
            return NULL;
        if (Entry->Tag == Tag)
        {
            if (Size)
                *Size = Entry->Length;
            return (Entry->Length >= Minimum) ? Data + Offset : NULL;
        }
        Offset += Entry->Length;
    }
    return NULL;
}
