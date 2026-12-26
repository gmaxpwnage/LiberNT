/*
 * PROJECT:     LiberNT Qualcomm Cellular Network Adapter Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Stands in for the Ethernet that the cellular network does not have: ARP (RFC 826) and DHCP (RFC 2131)
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcell.h"

#define QCN_ARP_LENGTH              28
#define QCN_ARP_REQUEST             1
#define QCN_ARP_REPLY               2
#define QCN_IP_HEADER               20
#define QCN_UDP_HEADER              8
#define QCN_PROTOCOL_UDP            17
#define QCN_PORT_SERVER             67
#define QCN_PORT_CLIENT             68

/* Places in a DHCP message */
#define QCN_DHCP_TRANSACTION        4
#define QCN_DHCP_FLAGS              10
#define QCN_DHCP_CLIENT             12
#define QCN_DHCP_YOURS              16
#define QCN_DHCP_HARDWARE           28
#define QCN_DHCP_COOKIE             236
#define QCN_DHCP_OPTIONS            240
#define QCN_DHCP_MINIMUM            300

#define QCN_OPTION_MASK             1
#define QCN_OPTION_ROUTER           3
#define QCN_OPTION_NAME_SERVERS     6
#define QCN_OPTION_MTU              26
#define QCN_OPTION_WANTED           50
#define QCN_OPTION_LEASE            51
#define QCN_OPTION_KIND             53
#define QCN_OPTION_SERVER           54
#define QCN_OPTION_RENEWAL          58
#define QCN_OPTION_REBINDING        59
#define QCN_OPTION_END              255

#define QCN_DISCOVER                1
#define QCN_OFFER                   2
#define QCN_REQUEST                 3
#define QCN_ACK                     5
#define QCN_NAK                     6
#define QCN_INFORM                  8

/* A new address of the network also takes the link down for a moment, so this only has to end some time */
#define QCN_LEASE_SECONDS           3600

static const UCHAR QcnCookie[4] = { 99, 130, 83, 99 };
static const UCHAR QcnNoAddress[4] = { 0 };

static
USHORT
QcnRead(
    _In_reads_bytes_(2) const UCHAR *Data)
{
    return (USHORT)((Data[0] << 8) | Data[1]);
}

static
VOID
QcnWrite(
    _Out_writes_bytes_(2) PUCHAR Data,
    _In_ ULONG Value)
{
    Data[0] = (UCHAR)(Value >> 8);
    Data[1] = (UCHAR)Value;
}

VOID
QcnWriteHeader(
    _In_ const QCN_LEASE *Lease,
    _Out_writes_bytes_(QCN_HEADER_LENGTH) PUCHAR Frame)
{
    RtlCopyMemory(Frame, Lease->Station, QCN_ADDRESS_LENGTH);
    RtlCopyMemory(Frame + QCN_ADDRESS_LENGTH, Lease->Router, QCN_ADDRESS_LENGTH);
    QcnWrite(Frame + 2 * QCN_ADDRESS_LENGTH, QCN_KIND_IPV4);
}

/* Every address but the own one is behind the router */
static
ULONG
QcnAnswerArp(
    _In_ const QCN_LEASE *Lease,
    _In_reads_bytes_(QCN_ARP_LENGTH) const UCHAR *Arp,
    _Out_writes_bytes_(QCN_REPLY_MAXIMUM) PUCHAR Reply)
{
    static const UCHAR Kinds[6] = { 0, 1, QCN_KIND_IPV4 >> 8, QCN_KIND_IPV4 & 0xff, QCN_ADDRESS_LENGTH, 4 };
    const UCHAR *Sender = Arp + 14, *Target = Arp + 24;
    PUCHAR Answer = Reply + QCN_HEADER_LENGTH;

    if (!RtlEqualMemory(Arp, Kinds, sizeof(Kinds)) || QcnRead(Arp + 6) != QCN_ARP_REQUEST ||
        RtlEqualMemory(Target, Lease->Address, 4) || RtlEqualMemory(Target, Sender, 4))
    {
        return 0;
    }
    QcnWriteHeader(Lease, Reply);
    QcnWrite(Reply + 2 * QCN_ADDRESS_LENGTH, QCN_KIND_ARP);
    RtlCopyMemory(Answer, Kinds, sizeof(Kinds));
    QcnWrite(Answer + 6, QCN_ARP_REPLY);
    RtlCopyMemory(Answer + 8, Lease->Router, QCN_ADDRESS_LENGTH);
    RtlCopyMemory(Answer + 14, Target, 4);
    RtlCopyMemory(Answer + 18, Arp + 8, QCN_ADDRESS_LENGTH + 4);
    return QCN_HEADER_LENGTH + QCN_ARP_LENGTH;
}

static
const UCHAR *
QcnFindOption(
    _In_reads_bytes_(Length) const UCHAR *Message,
    _In_ ULONG Length,
    _In_ UCHAR Option,
    _In_ ULONG Size)
{
    ULONG Offset = QCN_DHCP_OPTIONS;

    while (Offset < Length && Message[Offset] != QCN_OPTION_END)
    {
        /* A zero fills a gap and has no length */
        if (!Message[Offset])
        {
            ++Offset;
            continue;
        }
        if (Offset + 2 > Length || Message[Offset + 1] > Length - Offset - 2)
            break;
        if (Message[Offset] == Option)
            return Message[Offset + 1] >= Size ? Message + Offset + 2 : NULL;
        Offset += 2UL + Message[Offset + 1];
    }
    return NULL;
}

static
PUCHAR
QcnAddOption(
    _Out_ PUCHAR Place,
    _In_ UCHAR Option,
    _In_reads_bytes_(Size) const UCHAR *Data,
    _In_ UCHAR Size)
{
    Place[0] = Option;
    Place[1] = Size;
    RtlCopyMemory(Place + 2, Data, Size);
    return Place + 2 + Size;
}

static
PUCHAR
QcnAddNumber(
    _Out_ PUCHAR Place,
    _In_ UCHAR Option,
    _In_ ULONG Value)
{
    UCHAR Data[4] = { (UCHAR)(Value >> 24), (UCHAR)(Value >> 16), (UCHAR)(Value >> 8), (UCHAR)Value };

    return QcnAddOption(Place, Option, Data, sizeof(Data));
}

static
USHORT
QcnSum(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Sum = 0, Index;

    ASSERT(!(Length & 1));
    for (Index = 0; Index < Length; Index += 2)
        Sum += QcnRead(Data + Index);
    while (Sum >> 16)
        Sum = (Sum & 0xffff) + (Sum >> 16);
    return (USHORT)~Sum;
}

static
ULONG
QcnAnswerDhcp(
    _In_ const QCN_LEASE *Lease,
    _In_reads_bytes_(Length) const UCHAR *Message,
    _In_ ULONG Length,
    _Out_writes_bytes_(QCN_REPLY_MAXIMUM) PUCHAR Reply)
{
    PUCHAR Ip = Reply + QCN_HEADER_LENGTH, Udp = Ip + QCN_IP_HEADER, Answer = Udp + QCN_UDP_HEADER, Place = Answer + QCN_DHCP_OPTIONS;
    const UCHAR *Option, *Wanted;
    UCHAR Kind, Servers;
    ULONG Size;

    if (Length < QCN_DHCP_OPTIONS || Message[0] != 1 || Message[1] != 1 || Message[2] != QCN_ADDRESS_LENGTH ||
        !RtlEqualMemory(Message + QCN_DHCP_COOKIE, QcnCookie, sizeof(QcnCookie)) ||
        !RtlEqualMemory(Message + QCN_DHCP_HARDWARE, Lease->Station, QCN_ADDRESS_LENGTH))
    {
        return 0;
    }
    Option = QcnFindOption(Message, Length, QCN_OPTION_KIND, 1);
    if (!Option)
        return 0;
    switch (*Option)
    {
        case QCN_DISCOVER:
            Kind = QCN_OFFER;
            break;

        case QCN_REQUEST:
            Wanted = QcnFindOption(Message, Length, QCN_OPTION_WANTED, 4);
            if (!Wanted)
                Wanted = Message + QCN_DHCP_CLIENT;
            Kind = RtlEqualMemory(Wanted, Lease->Address, 4) ? QCN_ACK : QCN_NAK;
            break;

        case QCN_INFORM:
            Kind = QCN_ACK;
            break;

        default:
            return 0;
    }

    RtlZeroMemory(Reply, QCN_REPLY_MAXIMUM);
    Answer[0] = 2;
    Answer[1] = 1;
    Answer[2] = QCN_ADDRESS_LENGTH;
    RtlCopyMemory(Answer + QCN_DHCP_TRANSACTION, Message + QCN_DHCP_TRANSACTION, 4);
    RtlCopyMemory(Answer + QCN_DHCP_FLAGS, Message + QCN_DHCP_FLAGS, 2);
    if (Kind != QCN_NAK)
        RtlCopyMemory(Answer + QCN_DHCP_CLIENT, Message + QCN_DHCP_CLIENT, 4);
    if (Kind != QCN_NAK && *Option != QCN_INFORM)
        RtlCopyMemory(Answer + QCN_DHCP_YOURS, Lease->Address, 4);
    RtlCopyMemory(Answer + QCN_DHCP_HARDWARE, Lease->Station, QCN_ADDRESS_LENGTH);
    RtlCopyMemory(Answer + QCN_DHCP_COOKIE, QcnCookie, sizeof(QcnCookie));
    Place = QcnAddOption(Place, QCN_OPTION_KIND, &Kind, 1);
    Place = QcnAddOption(Place, QCN_OPTION_SERVER, Lease->Gateway, 4);
    if (Kind != QCN_NAK)
    {
        if (*Option != QCN_INFORM)
        {
            Place = QcnAddNumber(Place, QCN_OPTION_LEASE, QCN_LEASE_SECONDS);
            Place = QcnAddNumber(Place, QCN_OPTION_RENEWAL, QCN_LEASE_SECONDS / 2);
            Place = QcnAddNumber(Place, QCN_OPTION_REBINDING, QCN_LEASE_SECONDS / 8 * 7);
        }
        ASSERT(Lease->PrefixLength && Lease->PrefixLength <= 32);
        Place = QcnAddNumber(Place, QCN_OPTION_MASK, 0xffffffffUL << (32 - Lease->PrefixLength));
        Place = QcnAddOption(Place, QCN_OPTION_ROUTER, Lease->Gateway, 4);
        Servers = !RtlEqualMemory(Lease->NameServers[0], QcnNoAddress, 4);
        if (Servers && !RtlEqualMemory(Lease->NameServers[1], QcnNoAddress, 4))
            ++Servers;
        if (Servers)
            Place = QcnAddOption(Place, QCN_OPTION_NAME_SERVERS, Lease->NameServers[0], Servers * 4);
        if (Lease->PacketMaximum)
        {
            UCHAR Maximum[2];

            QcnWrite(Maximum, Lease->PacketMaximum);
            Place = QcnAddOption(Place, QCN_OPTION_MTU, Maximum, sizeof(Maximum));
        }
    }
    *Place++ = QCN_OPTION_END;
    Size = max((ULONG)(Place - Answer), QCN_DHCP_MINIMUM);
    ASSERT(QCN_HEADER_LENGTH + QCN_IP_HEADER + QCN_UDP_HEADER + Size <= QCN_REPLY_MAXIMUM);

    QcnWriteHeader(Lease, Reply);
    RtlFillMemory(Reply, QCN_ADDRESS_LENGTH, 0xff);
    Ip[0] = 0x45;
    QcnWrite(Ip + 2, QCN_IP_HEADER + QCN_UDP_HEADER + Size);
    Ip[8] = 64;
    Ip[9] = QCN_PROTOCOL_UDP;
    RtlCopyMemory(Ip + 12, Lease->Gateway, 4);
    RtlFillMemory(Ip + 16, 4, 0xff);
    QcnWrite(Ip + 10, QcnSum(Ip, QCN_IP_HEADER));
    /* Without a checksum, which IPv4 allows */
    QcnWrite(Udp, QCN_PORT_SERVER);
    QcnWrite(Udp + 2, QCN_PORT_CLIENT);
    QcnWrite(Udp + 4, QCN_UDP_HEADER + Size);
    return QCN_HEADER_LENGTH + QCN_IP_HEADER + QCN_UDP_HEADER + Size;
}

QCN_ACTION
QcnHandleFrame(
    _In_ const QCN_LEASE *Lease,
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length,
    _Out_writes_bytes_(QCN_REPLY_MAXIMUM) PUCHAR Reply,
    _Out_ PULONG ReplyLength)
{
    const UCHAR *Ip = Frame + QCN_HEADER_LENGTH, *Udp;
    ULONG Header, Total;

    *ReplyLength = 0;
    if (Length <= QCN_HEADER_LENGTH)
        return QcnDrop;
    Length -= QCN_HEADER_LENGTH;
    if (QcnRead(Frame + 2 * QCN_ADDRESS_LENGTH) == QCN_KIND_ARP)
    {
        if (Length >= QCN_ARP_LENGTH)
            *ReplyLength = QcnAnswerArp(Lease, Ip, Reply);
        return *ReplyLength ? QcnReply : QcnDrop;
    }
    if (QcnRead(Frame + 2 * QCN_ADDRESS_LENGTH) != QCN_KIND_IPV4 || Length < QCN_IP_HEADER || Ip[0] >> 4 != 4)
        return QcnDrop;
    Header = (Ip[0] & 15) * 4;
    Total = QcnRead(Ip + 2);
    if (Header < QCN_IP_HEADER || Total < Header || Total > Length)
        return QcnDrop;
    Udp = Ip + Header;
    if (Ip[9] == QCN_PROTOCOL_UDP && !(QcnRead(Ip + 6) & 0x1fff) && Total >= Header + QCN_UDP_HEADER && QcnRead(Udp + 2) == QCN_PORT_SERVER)
    {
        *ReplyLength = QcnAnswerDhcp(Lease, Udp + QCN_UDP_HEADER, Total - Header - QCN_UDP_HEADER, Reply);
        return *ReplyLength ? QcnReply : QcnDrop;
    }
    /* Only what has the address of this connection gets an answer. Groups and the local network end here. */
    if (!RtlEqualMemory(Ip + 12, Lease->Address, 4) || Ip[16] >= 224)
        return QcnDrop;
    return QcnForward;
}
