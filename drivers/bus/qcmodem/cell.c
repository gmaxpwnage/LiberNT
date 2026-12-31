/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Cellular network: registration, data connections, calls and text messages
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

/* Numbers of services and messages are those of libqmi, of the voice network service those of 81voltd */
#define QCM_SERVICE_VOICE_NETWORK   770
#define QCM_INSTANCE_VOICE_NETWORK  1

#define QCM_DATA_START              0x20
#define QCM_DATA_STOP               0x21
#define QCM_DATA_STATE              0x22
#define QCM_DATA_SETTINGS           0x2d
#define QCM_DATA_FAMILY             0x4d
#define QCM_DATA_BIND               0xa2
#define QCM_DEVICE_RADIOS           0x20
#define QCM_DEVICE_MANUFACTURER     0x21
#define QCM_DEVICE_MODEL            0x22
#define QCM_DEVICE_FIRMWARE         0x23
#define QCM_DEVICE_NUMBER           0x24
#define QCM_DEVICE_NUMBERS          0x25
#define QCM_DEVICE_MODE             0x2e
#define QCM_REGISTRATION_LISTEN     0x03
#define QCM_REGISTRATION_STATE      0x24
#define QCM_REGISTRATION_HOME       0x25
#define QCM_REGISTRATION_SIGNAL     0x4f
#define QCM_MESSAGES_LISTEN         0x01
#define QCM_MESSAGES_SEND           0x20
#define QCM_MESSAGES_ROUTES         0x32
#define QCM_MESSAGES_SEEN           0x37
#define QCM_SIM_READ                0x20
#define QCM_SIM_LISTEN              0x2e
#define QCM_SIM_STATUS              0x2f
#define QCM_SIM_CHANGED             0x32
#define QCM_SIM_CARD_EVENTS         1
#define QCM_VOICE_LISTEN            0x03
#define QCM_VOICE_DIAL              0x20
#define QCM_VOICE_END               0x21
#define QCM_VOICE_ANSWER            0x22
#define QCM_VOICE_TONE_START        0x29
#define QCM_VOICE_TONE_STOP         0x2a
#define QCM_VOICE_CALLS             0x2e
#define QCM_FORMAT_SET              0x20
#define QCM_PORTS_OPEN              0x20
#define QCM_VOICE_STATE_BIND        0x33
#define QCM_VOICE_STATE_LISTEN      0x22
#define QCM_VOICE_STATE_SERVICES    0x21
#define QCM_VOICE_STATE_CHANGED     0x24
#define QCM_NETWORK_START           0x20
#define QCM_NETWORK_STOP            0x21

#define QCM_MODE_ONLINE             0
#define QCM_MODE_LOW_POWER          1
#define QCM_ATTACHED                1
#define QCM_ERROR_NOT_READY         16
#define QCM_STATE_DISCONNECTED      1
#define QCM_ALL_SETTINGS            0xffffffffUL
#define QCM_ENDPOINT_ENGINE         4
#define QCM_ENDPOINT_NUMBER         1
#define QCM_FORMAT_RAW_IP           2
#define QCM_FORMAT_QMAP             5
#define QCM_GATHER_PACKETS          32
#define QCM_GATHER_BYTES            8192
#define QCM_MESSAGE_FORMAT_GSM      6
#define QCM_MESSAGE_PROTOCOL_GSM    1
#define QCM_ROUTE_TRANSFER          2
#define QCM_ROUTE_NO_STORAGE        0xff
#define QCM_SERVICE_FULL            2

#define QCM_RETRY_FIRST             2000
#define QCM_RETRY_LAST              60000
#define QCM_RETRY_REFUSED           600000
#define QCM_REASON_IPV4_REFUSED     0x00d00002UL
#define QCM_REASON_IPV6_REFUSED     0x00d20002UL
#define QCM_ANSWER_TIMEOUT          90000
#define QCM_SIGNAL_INTERVAL         10000
#define QCM_ONLINE_INTERVAL         1000
#define QCM_REQUEST_TIMEOUT         60000
/* The modem sends a message in the first seconds after it is on the network, but often never answers the request */
#define QCM_MESSAGES_DELAY          10000
#define QCM_TONE_MILLISECONDS       150
#define QCM_TONE_PAUSE              100

static const ULONG QcmCellServices[QcmCellServiceCount] = { 1, 2, 3, 5, 9, 11, 26, 33, 47 };

static
ULONG
QcmCellRead(
    _In_reads_bytes_(4) const UCHAR *Data)
{
    return Data[0] | (Data[1] << 8) | (Data[2] << 16) | ((ULONG)Data[3] << 24);
}

static
BOOLEAN
QcmCellIsDue(
    _In_ PQCM_LINK Link,
    _In_ ULONG Time)
{
    return (LONG)(Link->Cell.Now - Time) >= 0;
}

/* 0 = success, else the modem's error */
static
ULONG
QcmCellResult(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const UCHAR *Result = QcmQmiFind(Data, Length, QCM_TAG_RESULT, 4, NULL);

    if (!Result)
        return MAXULONG;
    return (Result[0] | Result[1]) ? (ULONG)(Result[2] | (Result[3] << 8)) : 0;
}

static
VOID
QcmCellCopyText(
    _Out_writes_bytes_(Capacity) PCHAR To,
    _In_ ULONG Capacity,
    _In_reads_bytes_(Length) const UCHAR *From,
    _In_ ULONG Length)
{
    ASSERT(Capacity);
    Length = min(Length, Capacity - 1);
    RtlCopyMemory(To, From, Length);
    To[Length] = 0;
}

/* Names come as plain text or as 7-bit characters without gaps (3GPP TS 23.038), and nothing tells which */
static
VOID
QcmCellCopyName(
    _Out_writes_bytes_(Capacity) PCHAR To,
    _In_ ULONG Capacity,
    _In_reads_bytes_(Length) const UCHAR *From,
    _In_ ULONG Length)
{
    ULONG Index, Bits = 0, Count = 0, Pending = 0;

    for (Index = 0; Index < Length && From[Index] >= ' ' && From[Index] < 0x7f; ++Index)
        ;
    if (Index == Length)
    {
        QcmCellCopyText(To, Capacity, From, Length);
        return;
    }
    for (Index = 0; Index < Length; ++Index)
    {
        Pending |= (ULONG)From[Index] << Bits;
        for (Bits += 8; Bits >= 7; Bits -= 7, Pending >>= 7)
        {
            if (Count + 1 < Capacity && (Pending & 0x7f) >= ' ')
                To[Count++] = (CHAR)(Pending & 0x7f);
        }
    }
    To[Count] = '\0';
}

static
NTSTATUS
QcmCellSend(
    _Inout_ PQCM_LINK Link,
    _In_ QCM_CELL_SERVICE Service,
    _In_ const QCM_QMI *Message)
{
    ASSERT(Service < QcmCellServiceCount);
    ASSERT(Service != QcmCellData);
    if (!Link->Cell.Ports[Service])
        return STATUS_DEVICE_NOT_READY;
    return QcmQmiSend(Link, Link->Cell.LocalPort, Link->Cell.Ports[Service], Message);
}

static
VOID
QcmCellAsk(
    _Inout_ PQCM_LINK Link,
    _In_ QCM_CELL_SERVICE Service,
    _In_ USHORT Id)
{
    QCM_QMI Message;

    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, Id);
    QcmCellSend(Link, Service, &Message);
}

/* Data connections */

static
VOID
QcmNetworkTellPeer(
    _Inout_ PQCM_LINK Link,
    _In_ PQCM_NETWORK Network)
{
    UCHAR Id = (UCHAR)(Network - Link->Cell.Networks), Address[5 + 40];
    const UCHAR *Bytes = Network->Addresses.Address;
    ULONG Family = (Network->Family == QCM_FAMILY_IPV6), Length;
    QCM_QMI Message;

    if (!Network->Peer)
        return;
    QcmQmiStart(&Message, QCM_INDICATION, ++Link->Transaction, QCM_NETWORK_START);
    QcmQmiAddResult(&Message, TRUE);
    QcmQmiAdd(&Message, 0x01, &Id, sizeof(Id));
    QcmQmiAdd(&Message, 0x10, &Network->PeerConnection, sizeof(ULONG));
    if (Network->Addresses.Connected)
    {
        if (Family)
        {
            Length = sprintf((PCHAR)Address + 5, "%x:%x:%x:%x:%x:%x:%x:%x", Bytes[0] << 8 | Bytes[1], Bytes[2] << 8 | Bytes[3],
                             Bytes[4] << 8 | Bytes[5], Bytes[6] << 8 | Bytes[7], Bytes[8] << 8 | Bytes[9], Bytes[10] << 8 | Bytes[11],
                             Bytes[12] << 8 | Bytes[13], Bytes[14] << 8 | Bytes[15]);
        }
        else
        {
            Length = sprintf((PCHAR)Address + 5, "%u.%u.%u.%u", Bytes[0], Bytes[1], Bytes[2], Bytes[3]);
        }
        RtlCopyMemory(Address, &Family, sizeof(Family));
        Address[4] = (UCHAR)Length;
        QcmQmiAdd(&Message, 0x11, Address, 5 + Length);
    }
    QcmQmiAdd(&Message, 0x12, &Network->PeerSubscription, sizeof(ULONG));
    QcmQmiSend(Link, Link->Cell.VoiceNetworkPort, Network->Peer, &Message);
}

static
VOID
QcmNetworkAnswerPeer(
    _Inout_ PQCM_LINK Link,
    _Inout_ PQCM_NETWORK Network,
    _In_ BOOLEAN Success)
{
    UCHAR Id = (UCHAR)(Network - Link->Cell.Networks);
    QCM_QMI Message;

    if (!Network->Peer || !Network->PeerTransaction)
        return;
    QcmQmiStart(&Message, QCM_RESPONSE, Network->PeerTransaction, QCM_NETWORK_START);
    QcmQmiAddResult(&Message, Success);
    QcmQmiAdd(&Message, 0x10, &Id, sizeof(Id));
    QcmQmiAdd(&Message, 0x11, &Network->PeerConnection, sizeof(ULONG));
    QcmQmiAdd(&Message, 0x12, &Network->PeerSubscription, sizeof(ULONG));
    QcmQmiSend(Link, Link->Cell.VoiceNetworkPort, Network->Peer, &Message);
    Network->PeerTransaction = 0;
}

static
VOID
QcmNetworkPublish(
    _Inout_ PQCM_LINK Link,
    _In_ PQCM_NETWORK Network)
{
    ASSERT(Network - Link->Cell.Networks < QCM_NETWORK_COUNT);
    if (Network == &Link->Cell.Networks[QCM_NETWORK_DATA])
    {
        Link->Cell.Status.Data = Network->Addresses;
        QcmCellChanged(Link);
    }
}

/* The connection has ended or never came to be */
static
VOID
QcmNetworkDown(
    _Inout_ PQCM_LINK Link,
    _Inout_ PQCM_NETWORK Network)
{
    BOOLEAN WasConnected = Network->Addresses.Connected;

    Network->State = QcmNetworkIdle;
    Network->Handle = 0;
    Network->Transaction = 0;
    RtlZeroMemory(&Network->Addresses, sizeof(Network->Addresses));
    if (Network == &Link->Cell.Networks[QCM_NETWORK_DATA] && Network->Wanted && !WasConnected)
    {
        ++Link->Cell.Status.DataFailures;
        QcmNetworkPublish(Link, Network);
    }
    if (WasConnected)
        QcmNetworkPublish(Link, Network);
    if (Network->Peer)
    {
        /* The modem decides whether it asks again */
        QcmNetworkAnswerPeer(Link, Network, FALSE);
        if (WasConnected)
            QcmNetworkTellPeer(Link, Network);
        Network->Peer = 0;
        Network->Wanted = FALSE;
        return;
    }
    Network->RetryAt = Link->Cell.Now + min(QCM_RETRY_FIRST << min(Network->Failures, 5), QCM_RETRY_LAST);
    ++Network->Failures;
}

/* Sends the request that belongs to the state */
static
VOID
QcmNetworkEnter(
    _Inout_ PQCM_LINK Link,
    _Inout_ PQCM_NETWORK Network,
    _In_ QCM_NETWORK_STATE State)
{
    static const USHORT Ids[] = { 0, QCM_DATA_BIND, QCM_DATA_FAMILY, QCM_DATA_START, QCM_DATA_SETTINGS, 0, QCM_DATA_STOP };
    ULONG Endpoint[2] = { QCM_ENDPOINT_ENGINE, QCM_ENDPOINT_NUMBER }, Client = 1, Settings = QCM_ALL_SETTINGS;
    QCM_QMI Message;

    C_ASSERT(RTL_NUMBER_OF(Ids) == QcmNetworkStopping + 1);
    ASSERT(Ids[State]);
    ASSERT(Network->LocalPort);
    Network->State = State;
    Network->Transaction = ++Link->Transaction;
    Network->RetryAt = Link->Cell.Now + QCM_ANSWER_TIMEOUT;
    QcmQmiStart(&Message, QCM_REQUEST, Network->Transaction, Ids[State]);
    switch (State)
    {
        case QcmNetworkBinding:
            QcmQmiAdd(&Message, 0x10, Endpoint, sizeof(Endpoint));
            QcmQmiAdd(&Message, 0x11, &Network->Number, sizeof(Network->Number));
            QcmQmiAdd(&Message, 0x13, &Client, sizeof(Client));
            break;

        case QcmNetworkFamily:
            QcmQmiAdd(&Message, 0x01, &Network->Family, sizeof(Network->Family));
            break;

        case QcmNetworkStarting:
            if (Network->AccessPoint[0])
                QcmQmiAdd(&Message, 0x14, Network->AccessPoint, (ULONG)strlen(Network->AccessPoint));
            QcmQmiAdd(&Message, 0x19, &Network->Family, sizeof(Network->Family));
            if (Network->Profile)
                QcmQmiAdd(&Message, 0x31, &Network->Profile, sizeof(Network->Profile));
            break;

        case QcmNetworkSettings:
            QcmQmiAdd(&Message, 0x10, &Settings, sizeof(Settings));
            break;

        case QcmNetworkStopping:
            QcmQmiAdd(&Message, 0x01, &Network->Handle, sizeof(Network->Handle));
            break;

        default:
            break;
    }
    QcmQmiSend(Link, Network->LocalPort, Link->Cell.Ports[QcmCellData], &Message);
}

static
VOID
QcmNetworkReadAddress(
    _Out_writes_bytes_(16) PUCHAR Address,
    _In_ ULONG Family,
    _In_ UCHAR Tag,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const UCHAR *Value = QcmQmiFind(Data, Length, Tag, Family == QCM_FAMILY_IPV6 ? 16 : 4, NULL);
    ULONG Index;

    RtlZeroMemory(Address, 16);
    if (!Value)
        return;
    if (Family == QCM_FAMILY_IPV6)
    {
        RtlCopyMemory(Address, Value, 16);
        return;
    }
    for (Index = 0; Index < 4; ++Index)
        Address[Index] = Value[3 - Index];
}

static
VOID
QcmNetworkConnect(
    _Inout_ PQCM_LINK Link,
    _Inout_ PQCM_NETWORK Network,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    BOOLEAN New = (Network->Family == QCM_FAMILY_IPV6);
    PCELLRADIO_ADDRESSES Addresses = &Network->Addresses;
    const UCHAR *Value;
    ULONG Mask;

    QcmNetworkReadAddress(Addresses->Address, Network->Family, New ? 0x25 : 0x1e, Data, Length);
    QcmNetworkReadAddress(Addresses->Gateway, Network->Family, New ? 0x26 : 0x20, Data, Length);
    QcmNetworkReadAddress(Addresses->NameServers[0], Network->Family, New ? 0x27 : 0x15, Data, Length);
    QcmNetworkReadAddress(Addresses->NameServers[1], Network->Family, New ? 0x28 : 0x16, Data, Length);
    Addresses->PrefixLength = New ? 64 : 0;
    Value = QcmQmiFind(Data, Length, New ? 0x25 : 0x21, New ? 17 : 4, NULL);
    if (Value && New)
    {
        Addresses->PrefixLength = min(Value[16], 128);
    }
    else if (Value)
    {
        for (Mask = QcmCellRead(Value); Mask & 0x80000000UL; Mask <<= 1)
            ++Addresses->PrefixLength;
    }
    Value = QcmQmiFind(Data, Length, 0x29, 4, NULL);
    Addresses->PacketMaximum = Value ? QcmCellRead(Value) : 0;
    Addresses->Connected = TRUE;
    Network->State = QcmNetworkConnected;
    Network->Transaction = 0;
    Network->Failures = 0;
    DPRINT1("qcmodem: network %u, IPv%u: connected\n", Network->Number, Network->Family);
    QcmNetworkPublish(Link, Network);
    QcmNetworkTellPeer(Link, Network);
}

static
VOID
QcmNetworkMessage(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PQCM_NETWORK Network = Context;
    USHORT Transaction, Id;
    const UCHAR *Value;
    ULONG Error, Reason;
    UCHAR Kind;

    UNREFERENCED_PARAMETER(LocalPort);
    ASSERT(Network->LocalPort == LocalPort);
    if (RemotePort != Link->Cell.Ports[QcmCellData] || !QcmQmiParse(Data, Length, &Kind, &Transaction, &Id))
        return;

    if (Kind == QCM_INDICATION)
    {
        Value = (Id == QCM_DATA_STATE) ? QcmQmiFind(Data, Length, 0x01, 1, NULL) : NULL;
        if (Value && *Value == QCM_STATE_DISCONNECTED && Network->Handle)
        {
            DPRINT1("qcmodem: network %u, IPv%u: disconnected\n", Network->Number, Network->Family);
            QcmNetworkDown(Link, Network);
        }
        return;
    }
    if (Kind != QCM_RESPONSE || !Network->Transaction || Transaction != Network->Transaction)
        return;

    Error = QcmCellResult(Data, Length);
    if (Error && Network->State != QcmNetworkStopping)
    {
        Value = QcmQmiFind(Data, Length, 0x11, 4, NULL);
        Reason = Value ? QcmCellRead(Value) : 0;
        DPRINT1("qcmodem: network %u, IPv%u: message %x failed, error %lu, reason %lx\n", Network->Number, Network->Family, Id, Error, Reason);
        if (Network->Handle)
        {
            QcmNetworkEnter(Link, Network, QcmNetworkStopping);
            return;
        }
        QcmNetworkDown(Link, Network);
        /* Many access points have only one version of IP */
        if (Reason == QCM_REASON_IPV4_REFUSED || Reason == QCM_REASON_IPV6_REFUSED)
            Network->RetryAt = Link->Cell.Now + QCM_RETRY_REFUSED;
        return;
    }
    switch (Network->State)
    {
        case QcmNetworkBinding:
            QcmNetworkEnter(Link, Network, QcmNetworkFamily);
            break;

        case QcmNetworkFamily:
            QcmNetworkEnter(Link, Network, QcmNetworkStarting);
            break;

        case QcmNetworkStarting:
            Value = QcmQmiFind(Data, Length, 0x01, 4, NULL);
            if (!Value)
            {
                QcmNetworkDown(Link, Network);
                break;
            }
            Network->Handle = QcmCellRead(Value);
            QcmNetworkAnswerPeer(Link, Network, TRUE);
            QcmNetworkEnter(Link, Network, QcmNetworkSettings);
            break;

        case QcmNetworkSettings:
            QcmNetworkConnect(Link, Network, Data, Length);
            break;

        case QcmNetworkStopping:
            QcmNetworkDown(Link, Network);
            break;

        default:
            break;
    }
}

static
VOID
QcmNetworkPoll(
    _Inout_ PQCM_LINK Link,
    _Inout_ PQCM_NETWORK Network)
{
    if (Network->State == QcmNetworkConnected)
    {
        if (!Network->Wanted)
            QcmNetworkEnter(Link, Network, QcmNetworkStopping);
        return;
    }
    if (Network->State != QcmNetworkIdle)
    {
        if (QcmCellIsDue(Link, Network->RetryAt))
        {
            DPRINT1("qcmodem: network %u, IPv%u: no answer in state %d\n", Network->Number, Network->Family, Network->State);
            QcmNetworkDown(Link, Network);
        }
        return;
    }
    if (!Network->Wanted || !Link->Cell.FormatSet || !Link->Cell.Ports[QcmCellData] ||
        Link->Cell.Status.Registration != CELLRADIO_REGISTERED || !QcmCellIsDue(Link, Network->RetryAt))
    {
        return;
    }
    if (!Network->LocalPort)
        Network->LocalPort = QcmRouterOpenPort(Link, QcmNetworkMessage, Network);
    if (Network->LocalPort)
        QcmNetworkEnter(Link, Network, QcmNetworkBinding);
}

static
VOID
QcmNetworkFollowSettings(
    _Inout_ PQCM_LINK Link)
{
    PQCM_NETWORK Network = &Link->Cell.Networks[QCM_NETWORK_DATA];
    const QCCELL_SETTINGS *Settings = &Link->Cell.Settings;
    BOOLEAN IsSame = !strcmp(Network->AccessPoint, Settings->AccessPoint);

    if (Link->Cell.Status.SettingsNumber == Settings->Number && !Network->Wanted == !Settings->DataOn && IsSame)
        return;
    if (!Network->Wanted || !Settings->DataOn || !IsSame)
    {
        /* The old connection has to end first */
        Network->Wanted = FALSE;
        if (Network->State != QcmNetworkIdle)
            return;
        RtlCopyMemory(Network->AccessPoint, Settings->AccessPoint, sizeof(Network->AccessPoint));
        Network->Wanted = Settings->DataOn;
    }
    if (Network->State == QcmNetworkIdle)
        Network->RetryAt = Link->Cell.Now;
    Network->Failures = 0;
    Link->Cell.Status.SettingsNumber = Settings->Number;
    Link->Cell.Status.DataFailures = 0;
    QcmCellChanged(Link);
}

/* The modem asks this side for the connection that its calls and messages use */

static
PQCM_NETWORK
QcmNetworkForPeer(
    _Inout_ PQCM_LINK Link,
    _In_z_ PCSTR AccessPoint)
{
    PQCM_NETWORK Free = NULL, Network;
    ULONG Index;

    for (Index = QCM_NETWORK_VOICE; Index < QCM_NETWORK_COUNT; ++Index)
    {
        Network = &Link->Cell.Networks[Index];
        if (!Free && Network->State == QcmNetworkIdle && !Network->Wanted)
            Free = Network;
    }
    if (!Free)
        return NULL;
    Free->Number = (UCHAR)(QCM_NUMBER_DATA + (Free - Link->Cell.Networks));
    for (Index = QCM_NETWORK_VOICE; Index < QCM_NETWORK_COUNT; ++Index)
    {
        Network = &Link->Cell.Networks[Index];
        if (Network != Free && Network->Wanted && !strcmp(Network->AccessPoint, AccessPoint))
            Free->Number = Network->Number;
    }
    return Free;
}

static
VOID
QcmVoiceNetworkRequest(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    CHAR AccessPoint[QCM_ACCESS_POINT_LENGTH + 1];
    const UCHAR *Value, *Subscription, *Fields;
    PQCM_NETWORK Network;
    USHORT Transaction, Id;
    ULONG Size = 0, Echo;
    UCHAR Kind, Stopped = 0xfa;
    QCM_QMI Answer;

    UNREFERENCED_PARAMETER(Context);
    if (!QcmQmiParse(Data, Length, &Kind, &Transaction, &Id) || Kind != QCM_REQUEST)
        return;
    DPRINT("qcmodem: voice network request %x, %lu bytes\n", Id, Length);
    QcmQmiStart(&Answer, QCM_RESPONSE, Transaction, Id);

    if (Id == QCM_NETWORK_START)
    {
        /* Length and name of the access point, two numbers, the IP version and the profile */
        Value = QcmQmiFind(Data, Length, 0x01, 1, &Size);
        Subscription = QcmQmiFind(Data, Length, 0x13, 4, NULL);
        if (Value && Value[0] <= QCM_ACCESS_POINT_LENGTH && Size >= 1UL + Value[0] + 14)
        {
            Fields = Value + 1 + Value[0];
            QcmCellCopyText(AccessPoint, sizeof(AccessPoint), Value + 1, Value[0]);
            Network = QcmNetworkForPeer(Link, AccessPoint);
            if (Network)
            {
                RtlCopyMemory(Network->AccessPoint, AccessPoint, sizeof(AccessPoint));
                Network->Family = QcmCellRead(Fields + 8) ? QCM_FAMILY_IPV6 : QCM_FAMILY_IPV4;
                Network->Profile = Fields[13] ? 0 : Fields[12];
                Network->Peer = RemotePort;
                Network->PeerTransaction = Transaction;
                Network->PeerSubscription = Subscription ? QcmCellRead(Subscription) : 0;
                Value = QcmQmiFind(Data, Length, 0x10, 4, NULL);
                Network->PeerConnection = Value ? QcmCellRead(Value) : 0;
                Network->RetryAt = Link->Cell.Now;
                Network->Wanted = TRUE;
                DPRINT1("qcmodem: the modem wants %s, IPv%u, profile %u\n", AccessPoint, Network->Family, Network->Profile);
                return;
            }
        }
        DPRINT1("qcmodem: voice network request not understood\n");
        QcmQmiAddResult(&Answer, FALSE);
    }
    else
    {
        QcmQmiAddResult(&Answer, TRUE);
        if (Id == QCM_NETWORK_STOP)
        {
            Value = QcmQmiFind(Data, Length, 0x01, 1, NULL);
            if (Value && *Value >= QCM_NETWORK_VOICE && *Value < QCM_NETWORK_COUNT)
                Link->Cell.Networks[*Value].Wanted = FALSE;
            Value = QcmQmiFind(Data, Length, 0x10, 4, NULL);
            Echo = Value ? QcmCellRead(Value) : 0;
            QcmQmiAdd(&Answer, 0x10, &Stopped, sizeof(Stopped));
            QcmQmiAdd(&Answer, 0x11, &Echo, sizeof(Echo));
        }
    }
    QcmQmiSend(Link, LocalPort, RemotePort, &Answer);
}

/* What the modem and its SIM card are */

/* Bits of QcmCellQuestions */
#define QCM_QUESTIONS_DEVICE        0x1f
#define QCM_QUESTIONS_CARD          0x60
#define QCM_QUESTIONS_SIM           0xe0
#define QCM_QUESTION_INTERVAL       2000

static const struct
{
    USHORT Id;
    UCHAR Service;
    UCHAR Type;
    /* Where a text goes, 0 = not a text */
    UCHAR Capacity;
    USHORT Offset;
} QcmCellQuestions[] =
{
#define QCM_TEXT(Field) RTL_FIELD_SIZE(QCCELL_IDENTITY, Field), FIELD_OFFSET(QCCELL_IDENTITY, Field)
    { QCM_DEVICE_RADIOS, QcmCellDevice, 0x01, 0, 0 },
    { QCM_DEVICE_MANUFACTURER, QcmCellDevice, 0x01, QCM_TEXT(Manufacturer) },
    { QCM_DEVICE_MODEL, QcmCellDevice, 0x01, QCM_TEXT(Model) },
    { QCM_DEVICE_FIRMWARE, QcmCellDevice, 0x01, QCM_TEXT(Firmware) },
    { QCM_DEVICE_NUMBERS, QcmCellDevice, 0x11, QCM_TEXT(Device) },
    { QCM_SIM_READ, QcmCellSim, 0x11, QCM_TEXT(Sim) },
    { QCM_SIM_READ, QcmCellSim, 0x11, QCM_TEXT(Subscriber) },
    { QCM_REGISTRATION_HOME, QcmCellRegistration, 0x01, 0, 0 },
#undef QCM_TEXT
};

C_ASSERT(RTL_NUMBER_OF(QcmCellQuestions) == RTL_FIELD_SIZE(QCM_CELL, QuestionTransactions) / sizeof(USHORT));

/* The files of 3GPP TS 31.102 with the number of the card and that of the subscriber */
static
VOID
QcmCellReadFile(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN IsSubscriber)
{
    /* The session, the file with the folders above it, and which part of it */
    static const UCHAR CardSession[] = { 6, 0 }, CardFile[] = { 0xe2, 0x2f, 2, 0x00, 0x3f }, CardPart[] = { 0, 0, 10, 0 };
    static const UCHAR SubscriberSession[] = { 0, 0 }, SubscriberFile[] = { 0x07, 0x6f, 4, 0x00, 0x3f, 0xff, 0x7f }, SubscriberPart[] = { 0, 0, 9, 0 };
    QCM_QMI Message;

    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_SIM_READ);
    if (IsSubscriber)
    {
        QcmQmiAdd(&Message, 0x01, SubscriberSession, sizeof(SubscriberSession));
        QcmQmiAdd(&Message, 0x02, SubscriberFile, sizeof(SubscriberFile));
        QcmQmiAdd(&Message, 0x03, SubscriberPart, sizeof(SubscriberPart));
    }
    else
    {
        QcmQmiAdd(&Message, 0x01, CardSession, sizeof(CardSession));
        QcmQmiAdd(&Message, 0x02, CardFile, sizeof(CardFile));
        QcmQmiAdd(&Message, 0x03, CardPart, sizeof(CardPart));
    }
    QcmCellSend(Link, QcmCellSim, &Message);
}

/* Two digits in each byte, the first in the low half */
static
VOID
QcmCellCopyDigits(
    _Out_writes_bytes_(Capacity) PCHAR To,
    _In_ ULONG Capacity,
    _In_reads_bytes_(Length) const UCHAR *From,
    _In_ ULONG Length,
    _In_ ULONG First)
{
    ULONG Index, Count = 0;
    UCHAR Digit;

    for (Index = First; Index < 2 * Length && Count + 1 < Capacity; ++Index)
    {
        Digit = (From[Index / 2] >> (Index % 2 * 4)) & 0xf;
        if (Digit > 9)
            break;
        To[Count++] = (CHAR)('0' + Digit);
    }
    To[Count] = 0;
}

static
VOID
QcmCellAskIdentity(
    _Inout_ PQCM_LINK Link)
{
    ULONG Index;

    Link->Cell.QuestionsAt = Link->Cell.Now + QCM_QUESTION_INTERVAL;
    for (Index = 0; Index < RTL_NUMBER_OF(QcmCellQuestions); ++Index)
    {
        if (!(Link->Cell.Questions & (1UL << Index)))
            continue;
        if (QcmCellQuestions[Index].Service == QcmCellSim)
            QcmCellReadFile(Link, QcmCellQuestions[Index].Offset == FIELD_OFFSET(QCCELL_IDENTITY, Subscriber));
        else
            QcmCellAsk(Link, QcmCellQuestions[Index].Service, QcmCellQuestions[Index].Id);
        Link->Cell.QuestionTransactions[Index] = Link->Transaction;
    }
}

/* Answers to QcmCellAskIdentity, also those that refuse */
static
VOID
QcmCellReadIdentity(
    _Inout_ PQCM_LINK Link,
    _In_ QCM_CELL_SERVICE Service,
    _In_ USHORT Id,
    _In_ USHORT Transaction,
    _In_ ULONG Error,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PQCCELL_IDENTITY Identity = &Link->Cell.Identity;
    ULONG Size = 0, Index, Radio;
    const UCHAR *Value;

    for (Index = 0; Index < RTL_NUMBER_OF(QcmCellQuestions); ++Index)
    {
        if (QcmCellQuestions[Index].Service == Service && QcmCellQuestions[Index].Id == Id && Link->Cell.QuestionTransactions[Index] == Transaction)
            break;
    }
    if (Index == RTL_NUMBER_OF(QcmCellQuestions) || !(Link->Cell.Questions & (1UL << Index)))
        return;
    /* The home network is not known before the modem has read the whole card */
    if (Service == QcmCellRegistration && Error == QCM_ERROR_NOT_READY)
        return;

    Value = Error ? NULL : QcmQmiFind(Data, Length, QcmCellQuestions[Index].Type, 1, &Size);
    if (Value && Service == QcmCellSim)
    {
        /* The subscriber's number has its length and half a byte of flags in front */
        if (Size >= 2 && QcmCellQuestions[Index].Offset == FIELD_OFFSET(QCCELL_IDENTITY, Subscriber))
            QcmCellCopyDigits(Identity->Subscriber, sizeof(Identity->Subscriber), Value + 2, Size - 2, 3);
        else if (Size >= 2)
            QcmCellCopyDigits(Identity->Sim, sizeof(Identity->Sim), Value + 2, Size - 2, 0);
    }
    else if (Value && QcmCellQuestions[Index].Capacity)
    {
        QcmCellCopyText((PCHAR)Identity + QcmCellQuestions[Index].Offset, QcmCellQuestions[Index].Capacity, Value, Size);
    }
    else if (Value && Service == QcmCellDevice && Size >= 11)
    {
        for (Radio = 0; Radio < Value[10] && 11 + Radio < Size; ++Radio)
        {
            if (Value[11 + Radio] < 32)
                Identity->Radios |= 1UL << Value[11 + Radio];
        }
    }
    else if (Value && Service == QcmCellRegistration && Size >= 5)
    {
        Identity->HomeCountryCode = Value[0] | (Value[1] << 8);
        Identity->HomeNetworkCode = Value[2] | (Value[3] << 8);
        QcmCellCopyName(Identity->HomeOperator, sizeof(Identity->HomeOperator), Value + 5, min(Value[4], Size - 5));
        Value = QcmQmiFind(Data, Length, 0x12, 2, NULL);
        Identity->HomeHasThreeDigits = Value && Value[0] && Value[1];
    }

    Link->Cell.Questions &= ~(1UL << Index);
    Identity->DeviceKnown = !(Link->Cell.Questions & QCM_QUESTIONS_DEVICE);
    Identity->SimKnown = Link->Cell.Status.Sim == CELLRADIO_SIM_READY && !(Link->Cell.Questions & QCM_QUESTIONS_CARD);
    QcmCellChanged(Link);
}

static
VOID
QcmCellReadSim(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    /* What the application on the card waits for, by its state */
    static const UCHAR States[] = { CELLRADIO_SIM_UNKNOWN, CELLRADIO_SIM_UNKNOWN, CELLRADIO_SIM_PIN, CELLRADIO_SIM_PUK, CELLRADIO_SIM_UNKNOWN,
                                    CELLRADIO_SIM_BAD, CELLRADIO_SIM_BAD, CELLRADIO_SIM_READY };
    UCHAR Sim = CELLRADIO_SIM_ABSENT, Attempts = 0;
    ULONG Size = 0, Offset = 9, Card, Application, Retries;
    PQCM_CELL Cell = &Link->Cell;
    const UCHAR *Value;

    /* The first application and card in use, three more pairs, then the cards with their applications */
    Value = QcmQmiFind(Data, Length, 0x10, 9, &Size);
    if (!Value)
        return;
    for (Card = 0; Card < Value[8] && Offset + 6 <= Size; ++Card)
    {
        ULONG Applications = Value[Offset + 5];
        UCHAR State = Value[Offset];

        if (State == 2 && Sim == CELLRADIO_SIM_ABSENT)
            Sim = CELLRADIO_SIM_BAD;
        else if (State == 1 && (Sim == CELLRADIO_SIM_ABSENT || Card == Value[1]))
            Sim = CELLRADIO_SIM_UNKNOWN;
        Offset += 6;
        for (Application = 0; Application < Applications && Offset + 7 <= Size; ++Application)
        {
            /* Behind the name: whether the card's PIN replaces this one, then state and attempts of the PIN and attempts of the PUK */
            Retries = Offset + 7 + Value[Offset + 6] + 2;
            if (Retries + 5 > Size)
                return;
            if (Card == Value[1] && Application == Value[0] && Value[Offset + 1] < RTL_NUMBER_OF(States))
            {
                Sim = States[Value[Offset + 1]];
                Attempts = (Sim == CELLRADIO_SIM_PIN) ? Value[Retries] : (Sim == CELLRADIO_SIM_PUK) ? Value[Retries + 1] : 0;
            }
            Offset = Retries + 5;
        }
    }
    /* The modem says that there is no card until it has looked */
    if (Sim == CELLRADIO_SIM_ABSENT && !Cell->ModeAccepted)
        Sim = CELLRADIO_SIM_UNKNOWN;
    if (Cell->Status.Sim != Sim)
    {
        DPRINT1("qcmodem: SIM card state %u\n", Sim);
        RtlZeroMemory(Cell->Identity.Subscriber, sizeof(Cell->Identity.Subscriber));
        RtlZeroMemory(Cell->Identity.Sim, sizeof(Cell->Identity.Sim));
        RtlZeroMemory(Cell->Identity.HomeOperator, sizeof(Cell->Identity.HomeOperator));
        RtlZeroMemory(Cell->Status.OwnNumber, sizeof(Cell->Status.OwnNumber));
        Cell->Identity.HomeCountryCode = Cell->Identity.HomeNetworkCode = 0;
        Cell->Identity.SimKnown = FALSE;
        Cell->Questions &= ~QCM_QUESTIONS_SIM;
        Cell->Status.Sim = Sim;
        if (Sim == CELLRADIO_SIM_READY)
        {
            Cell->Questions |= QCM_QUESTIONS_SIM;
            QcmCellAskIdentity(Link);
        }
    }
    Cell->Status.SimAttempts = Attempts;
    QcmCellChanged(Link);
}

/* Registration */

static
VOID
QcmCellReadRegistration(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PCELLRADIO_STATUS Status = &Link->Cell.Status;
    ULONG Size = 0, Before = Status->Registration;
    const UCHAR *Value;

    Value = QcmQmiFind(Data, Length, 0x01, 5, &Size);
    if (!Value)
        return;
    Status->Registration = Value[0];
    Status->PacketAttached = (Value[2] == QCM_ATTACHED);
    Status->Radio = (Value[4] && Size >= 6) ? Value[5] : 0;
    Value = QcmQmiFind(Data, Length, 0x10, 1, NULL);
    if (Value)
        Status->Roaming = !*Value;
    Value = QcmQmiFind(Data, Length, 0x12, 5, &Size);
    if (Value)
    {
        Status->CountryCode = Value[0] | (Value[1] << 8);
        Status->NetworkCode = Value[2] | (Value[3] << 8);
        QcmCellCopyName(Status->Operator, sizeof(Status->Operator), Value + 5, min(Value[4], Size - 5));
    }
    Value = QcmQmiFind(Data, Length, 0x27, 5, NULL);
    if (Value)
        Link->Cell.Identity.NetworkHasThreeDigits = (Value[4] != 0);
    if (Status->Registration != CELLRADIO_REGISTERED)
        Status->SignalPower = Status->SignalStrength = 0;
    if (Status->Registration != Before)
    {
        DPRINT1("qcmodem: registration %lu, radio %lu, network %lu-%lu\n", Status->Registration, Status->Radio, Status->CountryCode, Status->NetworkCode);
        Link->Cell.SignalAt = Link->Cell.Now;
    }
    QcmCellChanged(Link);
}

/* Calls */

static
VOID
QcmCellReadCalls(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PCELLRADIO_CALL Calls = Link->Cell.Status.Calls;
    ULONG Size = 0, NumbersSize = 0, Index, Number, Offset, Count = 0;
    const UCHAR *List, *Numbers;

    List = QcmQmiFind(Data, Length, 0x01, 1, &Size);
    Numbers = QcmQmiFind(Data, Length, 0x10, 1, &NumbersSize);
    if (!List || Size < 1 + List[0] * 7UL)
        return;
    RtlZeroMemory(Calls, sizeof(Link->Cell.Status.Calls));
    for (Index = 0; Index < List[0] && Count < CELLRADIO_CALL_COUNT; ++Index)
    {
        const UCHAR *Entry = List + 1 + Index * 7;

        DPRINT1("qcmodem: call %u is in state %u\n", Entry[0], Entry[1]);
        if (Entry[1] == CELLRADIO_CALL_ENDED)
            continue;
        Calls[Count].Id = Entry[0];
        Calls[Count].State = Entry[1];
        Calls[Count].Incoming = (Entry[3] == 2);
        /* Each number: call, whether it may be shown, length, text */
        for (Number = 0, Offset = 1; Numbers && Number < Numbers[0] && Offset + 3 <= NumbersSize; ++Number)
        {
            if (Numbers[Offset] == Entry[0])
            {
                QcmCellCopyText(Calls[Count].Number, sizeof(Calls[Count].Number), Numbers + Offset + 3,
                                min(Numbers[Offset + 2], NumbersSize - Offset - 3));
            }
            Offset += 3 + Numbers[Offset + 2];
        }
        ++Count;
    }
    QcmCellChanged(Link);
}

/* Text messages */

static
VOID
QcmCellReceiveMessage(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Size = 0, Bytes;
    const UCHAR *Value;
    BOOLEAN Kept;
    QCM_QMI Message;
    UCHAR Seen[6], Reason[2] = { 0, 0 };

    /* Whether to confirm, transaction, format, length, message */
    Value = QcmQmiFind(Data, Length, 0x11, 8, &Size);
    if (!Value)
        return;
    Bytes = Value[6] | (Value[7] << 8);
    if (Value[5] != QCM_MESSAGE_FORMAT_GSM || Bytes > Size - 8 || Bytes > CELLRADIO_PDU_MAXIMUM)
    {
        DPRINT1("qcmodem: text message of format %u, %lu bytes not understood\n", Value[5], Bytes);
        return;
    }
    Kept = QcmCellMessage(Link, Value + 8, Bytes);
    DPRINT1("qcmodem: text message, %lu bytes: %s\n", Bytes, Kept ? "kept" : "no room");
    if (Value[0])
        return;

    /* The network sends a message again that was not taken */
    RtlCopyMemory(Seen, Value + 1, sizeof(ULONG));
    Seen[4] = QCM_MESSAGE_PROTOCOL_GSM;
    Seen[5] = Kept;
    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_MESSAGES_SEEN);
    QcmQmiAdd(&Message, 0x01, Seen, sizeof(Seen));
    if (!Kept)
    {
        Reason[0] = 22;     /* 3GPP TS 24.011: memory capacity exceeded */
        Reason[1] = 0xd3;   /* 3GPP TS 23.040: the same */
        QcmQmiAdd(&Message, 0x11, Reason, sizeof(Reason));
    }
    QcmCellSend(Link, QcmCellMessages, &Message);
}

static
VOID
QcmCellReadVoiceServices(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const UCHAR *Messages = QcmQmiFind(Data, Length, 0x10, 4, NULL);
    const UCHAR *Voice = QcmQmiFind(Data, Length, 0x11, 4, NULL);
    BOOLEAN Offered;

    if (Messages)
    {
        Offered = (QcmCellRead(Messages) == QCM_SERVICE_FULL);
        if (Offered && !Link->Cell.MessagesOffered)
            Link->Cell.MessagesAt = Link->Cell.Now + QCM_MESSAGES_DELAY;
        Link->Cell.MessagesOffered = Offered;
        Link->Cell.Status.MessagesReady &= Offered;
    }
    if (Voice)
        Link->Cell.Status.VoiceReady = (QcmCellRead(Voice) == QCM_SERVICE_FULL);
    DPRINT1("qcmodem: over LTE: messages %u, calls %u\n", Link->Cell.MessagesOffered, Link->Cell.Status.VoiceReady);
    QcmCellChanged(Link);
}

static
VOID
QcmCellSetFormat(
    _Inout_ PQCM_LINK Link)
{
    ULONG Endpoint[2] = { QCM_ENDPOINT_ENGINE, QCM_ENDPOINT_NUMBER }, Value;
    UCHAR None = 0;
    QCM_QMI Message;

    QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_FORMAT_SET);
    QcmQmiAdd(&Message, 0x10, &None, sizeof(None));
    Value = QCM_FORMAT_RAW_IP;
    QcmQmiAdd(&Message, 0x11, &Value, sizeof(Value));
    Value = QCM_FORMAT_QMAP;
    QcmQmiAdd(&Message, 0x12, &Value, sizeof(Value));
    QcmQmiAdd(&Message, 0x13, &Value, sizeof(Value));
    Value = QCM_GATHER_PACKETS;
    QcmQmiAdd(&Message, 0x15, &Value, sizeof(Value));
    Value = QCM_GATHER_BYTES;
    QcmQmiAdd(&Message, 0x16, &Value, sizeof(Value));
    QcmQmiAdd(&Message, 0x17, Endpoint, sizeof(Endpoint));
    QcmCellSend(Link, QcmCellFormat, &Message);
}

static
ULONG
QcmCellRequestClass(
    _In_ QCM_CELL_SERVICE Service,
    _In_ USHORT Id)
{
    if (Service == QcmCellMessages)
        return CELLRADIO_CLASS_MESSAGES;
    if (Service == QcmCellVoice && (Id == QCM_VOICE_TONE_START || Id == QCM_VOICE_TONE_STOP))
        return CELLRADIO_CLASS_TONES;
    return CELLRADIO_CLASS_CALLS;
}

static
VOID
QcmCellFinishRequest(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Class,
    _In_ ULONG Error)
{
    PQCM_CELL Cell = &Link->Cell;

    ASSERT(Class < CELLRADIO_REQUEST_CLASSES);
    Cell->RequestTransaction[Class] = 0;
    if (Class == CELLRADIO_CLASS_TONES)
    {
        /* The answer to one step of the tones, the rest follows from the clock */
        if (!Error && Cell->ToneKeys[0])
        {
            Cell->ToneOn = !Cell->ToneOn;
            Cell->ToneAt = Cell->Now + (Cell->ToneOn ? QCM_TONE_MILLISECONDS : QCM_TONE_PAUSE);
            if (Cell->ToneOn || Cell->ToneKeys[++Cell->ToneNext])
                return;
        }
        Cell->ToneKeys[0] = ANSI_NULL;
        Cell->ToneOn = FALSE;
    }
    QcmCellRequestDone(Link, Class, Error);
}

static
VOID
QcmCellMessageArrived(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PQCM_CELL Cell = &Link->Cell;
    QCM_CELL_SERVICE Service;
    USHORT Transaction, Id;
    const UCHAR *Value;
    ULONG Error = 0, Size = 0, Class;
    UCHAR Kind;

    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(LocalPort);
    for (Service = QcmCellDevice; Service < QcmCellServiceCount && Cell->Ports[Service] != RemotePort; ++Service)
        ;
    if (Service == QcmCellServiceCount || !QcmQmiParse(Data, Length, &Kind, &Transaction, &Id) || Kind == QCM_REQUEST)
        return;
    if (Kind == QCM_RESPONSE)
    {
        Error = QcmCellResult(Data, Length);
        Class = QcmCellRequestClass(Service, Id);
        if (Cell->RequestTransaction[Class] && Transaction == Cell->RequestTransaction[Class])
        {
            QcmCellFinishRequest(Link, Class, Error);
        }
        QcmCellReadIdentity(Link, Service, Id, Transaction, Error, Data, Length);
        if (Error)
        {
            DPRINT1("qcmodem: service %lu refuses message %x, error %lu\n", QcmCellServices[Service], Id, Error);
            return;
        }
    }

    switch (Service)
    {
        case QcmCellPorts:
            if (Id == QCM_PORTS_OPEN)
            {
                Cell->PortsOpened = TRUE;
                QcmCellSetFormat(Link);
            }
            break;

        case QcmCellFormat:
            if (Id == QCM_FORMAT_SET)
                Cell->FormatSet = TRUE;
            break;

        case QcmCellDevice:
            if (Id == QCM_DEVICE_MODE)
            {
                Cell->Status.Online = (Cell->ModeSent == QCM_MODE_ONLINE);
                Cell->ModeAccepted = TRUE;
                if (Cell->Status.Sim == CELLRADIO_SIM_UNKNOWN)
                    QcmCellAsk(Link, QcmCellSim, QCM_SIM_STATUS);
                DPRINT1("qcmodem: radio %s\n", Cell->Status.Online ? "on" : "off");
                QcmCellChanged(Link);
            }
            else if (Id == QCM_DEVICE_NUMBER)
            {
                Value = QcmQmiFind(Data, Length, 0x01, 1, &Size);
                if (Value)
                {
                    RtlZeroMemory(Cell->Status.OwnNumber, sizeof(Cell->Status.OwnNumber));
                    RtlCopyMemory(Cell->Status.OwnNumber, Value, min(Size, CELLRADIO_NUMBER_LENGTH));
                    QcmCellChanged(Link);
                }
            }
            break;

        case QcmCellRegistration:
            if (Id == QCM_REGISTRATION_STATE)
                QcmCellReadRegistration(Link, Data, Length);
            Value = (Id == QCM_REGISTRATION_SIGNAL) ? QcmQmiFind(Data, Length, 0x14, 4, NULL) : NULL;
            if (Value)
            {
                Cell->Status.SignalPower = (SHORT)(Value[2] | (Value[3] << 8));
                Cell->Status.SignalStrength = (signed char)Value[0];
                QcmCellChanged(Link);
            }
            break;

        case QcmCellMessages:
            if (Kind == QCM_INDICATION && Id == QCM_MESSAGES_LISTEN)
                QcmCellReceiveMessage(Link, Data, Length);
            break;

        case QcmCellSim:
            if (Id == (Kind == QCM_INDICATION ? QCM_SIM_CHANGED : QCM_SIM_STATUS))
                QcmCellReadSim(Link, Data, Length);
            break;

        case QcmCellVoice:
            if (Kind == QCM_INDICATION && Id == QCM_VOICE_CALLS)
                QcmCellReadCalls(Link, Data, Length);
            break;

        case QcmCellVoiceState:
            if (Id == QCM_VOICE_STATE_BIND)
            {
                UCHAR On = 1;
                QCM_QMI Message;

                QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_VOICE_STATE_LISTEN);
                QcmQmiAdd(&Message, 0x10, &On, sizeof(On));
                QcmQmiAdd(&Message, 0x11, &On, sizeof(On));
                QcmCellSend(Link, QcmCellVoiceState, &Message);
                QcmCellAsk(Link, QcmCellVoiceState, QCM_VOICE_STATE_SERVICES);
            }
            else if (Id == (Kind == QCM_INDICATION ? QCM_VOICE_STATE_CHANGED : QCM_VOICE_STATE_SERVICES))
            {
                QcmCellReadVoiceServices(Link, Data, Length);
            }
            break;

        default:
            break;
    }
}

VOID
QcmCellOffer(
    _Inout_ PQCM_LINK Link)
{
    PQCM_CELL Cell = &Link->Cell;
    PQCM_NETWORK Network = &Cell->Networks[QCM_NETWORK_DATA];

    if (!Cell->Enabled || !Link->Ipa.Running)
        return;
    ASSERT(!Cell->LocalPort);
    Cell->Status.Registration = CELLRADIO_UNKNOWN;
    Cell->LocalPort = QcmRouterOpenPort(Link, QcmCellMessageArrived, NULL);
    Cell->VoiceNetworkPort = QcmRouterOpenPort(Link, QcmVoiceNetworkRequest, NULL);
    /* FIXME: IPv6 as well, where the access point has it */
    Network->Family = QCM_FAMILY_IPV4;
    Network->Number = QCM_NUMBER_DATA;
    QcmRouterOffer(Link, QCM_SERVICE_VOICE_NETWORK, QCM_INSTANCE_VOICE_NETWORK, Cell->VoiceNetworkPort);
}

VOID
QcmCellArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Number,
    _In_ ULONG Port)
{
    static const UCHAR On = 1, Route[] = { 5, 0, 0, 0, QCM_ROUTE_NO_STORAGE, QCM_ROUTE_TRANSFER, 0, 1, QCM_ROUTE_NO_STORAGE, QCM_ROUTE_TRANSFER,
                                           0, 2, QCM_ROUTE_NO_STORAGE, QCM_ROUTE_TRANSFER, 0, 3, QCM_ROUTE_NO_STORAGE, QCM_ROUTE_TRANSFER,
                                           0, 4, QCM_ROUTE_NO_STORAGE, QCM_ROUTE_TRANSFER };
    ULONG Zero = 0, Events = QCM_SIM_CARD_EVENTS, Ends[4] = { QCM_ENDPOINT_ENGINE, QCM_ENDPOINT_NUMBER, IPA_END_TO_MODEM, IPA_END_FROM_MODEM };
    UCHAR Ports[1 + sizeof(Ends)];
    QCM_CELL_SERVICE Service;
    QCM_QMI Message;

    if (!Link->Cell.LocalPort)
        return;
    for (Service = 0; Service < QcmCellServiceCount && QcmCellServices[Service] != Number; ++Service)
        ;
    if (Service == QcmCellServiceCount || Link->Cell.Ports[Service])
        return;
    Link->Cell.Ports[Service] = Port;

    switch (Service)
    {
        case QcmCellPorts:
            Ports[0] = 1;
            RtlCopyMemory(Ports + 1, Ends, sizeof(Ends));
            QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_PORTS_OPEN);
            QcmQmiAdd(&Message, 0x11, Ports, sizeof(Ports));
            QcmCellSend(Link, Service, &Message);
            break;

        case QcmCellFormat:
            /* The modem refuses the format before the ports are open */
            if (Link->Cell.PortsOpened)
                QcmCellSetFormat(Link);
            break;

        case QcmCellDevice:
            Link->Cell.Questions |= QCM_QUESTIONS_DEVICE;
            QcmCellAskIdentity(Link);
            break;

        case QcmCellSim:
            QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_SIM_LISTEN);
            QcmQmiAdd(&Message, 0x01, &Events, sizeof(Events));
            QcmCellSend(Link, Service, &Message);
            QcmCellAsk(Link, Service, QCM_SIM_STATUS);
            break;

        case QcmCellRegistration:
            QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_REGISTRATION_LISTEN);
            QcmQmiAdd(&Message, 0x13, &On, sizeof(On));
            QcmCellSend(Link, Service, &Message);
            QcmCellAsk(Link, Service, QCM_REGISTRATION_STATE);
            break;

        case QcmCellMessages:
            QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_MESSAGES_LISTEN);
            QcmQmiAdd(&Message, 0x10, &On, sizeof(On));
            QcmCellSend(Link, Service, &Message);
            QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_MESSAGES_ROUTES);
            QcmQmiAdd(&Message, 0x01, Route, sizeof(Route));
            QcmCellSend(Link, Service, &Message);
            break;

        case QcmCellVoice:
            QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_VOICE_LISTEN);
            QcmQmiAdd(&Message, 0x13, &On, sizeof(On));
            QcmCellSend(Link, Service, &Message);
            break;

        case QcmCellVoiceState:
            QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_VOICE_STATE_BIND);
            QcmQmiAdd(&Message, 0x10, &Zero, sizeof(Zero));
            QcmCellSend(Link, Service, &Message);
            break;

        default:
            break;
    }
}

static
NTSTATUS
QcmCellRequest(
    _Inout_ PQCM_LINK Link,
    _In_ QCM_CELL_SERVICE Service,
    _In_ USHORT Id,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    PQCM_CELL Cell = &Link->Cell;
    ULONG Class = QcmCellRequestClass(Service, Id);
    QCM_QMI Message;
    NTSTATUS Status;

    if (Cell->RequestTransaction[Class])
        return STATUS_DEVICE_BUSY;
    /* Zero means that there is no request */
    if (!++Link->Transaction)
        ++Link->Transaction;
    QcmQmiStart(&Message, QCM_REQUEST, Link->Transaction, Id);
    QcmQmiAdd(&Message, 0x01, Data, Length);
    Status = QcmCellSend(Link, Service, &Message);
    if (NT_SUCCESS(Status))
    {
        Cell->RequestTransaction[Class] = Link->Transaction;
        Cell->RequestEnd[Class] = Cell->Now + QCM_REQUEST_TIMEOUT;
    }
    return Status;
}

/* Networks other than CDMA have no request for a whole number, so each tone is started and stopped */
static
NTSTATUS
QcmCellNextTone(
    _Inout_ PQCM_LINK Link)
{
    PQCM_CELL Cell = &Link->Cell;
    UCHAR Data[2] = { Cell->ToneCall, (UCHAR)Cell->ToneKeys[Cell->ToneNext] };

    ASSERT(Data[1]);
    if (Cell->ToneOn)
        return QcmCellRequest(Link, QcmCellVoice, QCM_VOICE_TONE_STOP, Data, 1);
    return QcmCellRequest(Link, QcmCellVoice, QCM_VOICE_TONE_START, Data, sizeof(Data));
}

VOID
QcmCellPoll(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Milliseconds)
{
    PQCM_CELL Cell = &Link->Cell;
    UCHAR Mode = Cell->Settings.RadioOn ? QCM_MODE_ONLINE : QCM_MODE_LOW_POWER;
    QCM_QMI Message;
    ULONG Index;

    Cell->Now = Milliseconds;
    if (!Cell->LocalPort)
        return;
    QcmNetworkFollowSettings(Link);
    if (Cell->Questions && QcmCellIsDue(Link, Cell->QuestionsAt))
        QcmCellAskIdentity(Link);
    for (Index = 0; Index < QCM_NETWORK_COUNT; ++Index)
        QcmNetworkPoll(Link, &Cell->Networks[Index]);
    for (Index = 0; Index < CELLRADIO_REQUEST_CLASSES; ++Index)
    {
        if (!Cell->RequestTransaction[Index] || !QcmCellIsDue(Link, Cell->RequestEnd[Index]))
            continue;
        DPRINT1("qcmodem: no answer to the request of a client\n");
        QcmCellFinishRequest(Link, Index, CELLRADIO_ERROR_NO_ANSWER);
    }
    if (Cell->ToneKeys[0] && !Cell->RequestTransaction[CELLRADIO_CLASS_TONES] && QcmCellIsDue(Link, Cell->ToneAt) &&
        !NT_SUCCESS(QcmCellNextTone(Link)))
    {
        QcmCellFinishRequest(Link, CELLRADIO_CLASS_TONES, CELLRADIO_ERROR_NO_ANSWER);
    }
    if (Cell->MessagesOffered && !Cell->Status.MessagesReady && QcmCellIsDue(Link, Cell->MessagesAt))
    {
        Cell->Status.MessagesReady = TRUE;
        QcmCellChanged(Link);
    }
    /* The modem refuses this until its other parts have started */
    if (Cell->Ports[QcmCellDevice] && !Cell->Status.Online == !!Cell->Settings.RadioOn && QcmCellIsDue(Link, Cell->OnlineAt))
    {
        Cell->ModeSent = Mode;
        Cell->OnlineAt = Milliseconds + QCM_ONLINE_INTERVAL;
        QcmQmiStart(&Message, QCM_REQUEST, ++Link->Transaction, QCM_DEVICE_MODE);
        QcmQmiAdd(&Message, 0x01, &Mode, sizeof(Mode));
        QcmCellSend(Link, QcmCellDevice, &Message);
    }
    if (Cell->Status.Registration == CELLRADIO_REGISTERED && QcmCellIsDue(Link, Cell->SignalAt))
    {
        Cell->SignalAt = Milliseconds + QCM_SIGNAL_INTERVAL;
        QcmCellAsk(Link, QcmCellRegistration, QCM_REGISTRATION_SIGNAL);
        if (!Cell->Status.OwnNumber[0])
            QcmCellAsk(Link, QcmCellDevice, QCM_DEVICE_NUMBER);
    }
}

/* Requests of a client. One of each class at a time: QcmCellRequestDone follows each that was sent. */

NTSTATUS
QcmCellDial(
    _Inout_ PQCM_LINK Link,
    _In_z_ PCSTR Number)
{
    ULONG Length = (ULONG)strlen(Number), Index;

    if (!Length || Length > CELLRADIO_NUMBER_LENGTH)
        return STATUS_INVALID_PARAMETER;
    for (Index = 0; Index < Length; ++Index)
    {
        if ((Number[Index] < '0' || Number[Index] > '9') && Number[Index] != '*' && Number[Index] != '#' && (Number[Index] != '+' || Index))
            return STATUS_INVALID_PARAMETER;
    }
    return QcmCellRequest(Link, QcmCellVoice, QCM_VOICE_DIAL, Number, Length);
}

NTSTATUS
QcmCellAnswer(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Call)
{
    return QcmCellRequest(Link, QcmCellVoice, QCM_VOICE_ANSWER, &Call, sizeof(Call));
}

NTSTATUS
QcmCellEnd(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Call)
{
    return QcmCellRequest(Link, QcmCellVoice, QCM_VOICE_END, &Call, sizeof(Call));
}

NTSTATUS
QcmCellSendTones(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Call,
    _In_z_ PCSTR Keys)
{
    PQCM_CELL Cell = &Link->Cell;
    SIZE_T Length = strlen(Keys), Index;
    NTSTATUS Status;

    if (!Length || Length > CELLRADIO_NUMBER_LENGTH)
        return STATUS_INVALID_PARAMETER;
    for (Index = 0; Index < Length; ++Index)
    {
        if ((Keys[Index] < '0' || Keys[Index] > '9') && Keys[Index] != '*' && Keys[Index] != '#')
            return STATUS_INVALID_PARAMETER;
    }
    if (Cell->ToneKeys[0])
        return STATUS_DEVICE_BUSY;
    RtlCopyMemory(Cell->ToneKeys, Keys, Length + 1);
    Cell->ToneCall = Call;
    Cell->ToneNext = 0;
    Cell->ToneOn = FALSE;
    Status = QcmCellNextTone(Link);
    if (!NT_SUCCESS(Status))
        Cell->ToneKeys[0] = ANSI_NULL;
    return Status;
}

NTSTATUS
QcmCellSendMessage(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Pdu,
    _In_ ULONG Length)
{
    UCHAR Data[3 + CELLRADIO_PDU_MAXIMUM];

    if (!Length || Length > CELLRADIO_PDU_MAXIMUM)
        return STATUS_INVALID_PARAMETER;
    Data[0] = QCM_MESSAGE_FORMAT_GSM;
    Data[1] = (UCHAR)Length;
    Data[2] = (UCHAR)(Length >> 8);
    RtlCopyMemory(Data + 3, Pdu, Length);
    return QcmCellRequest(Link, QcmCellMessages, QCM_MESSAGES_SEND, Data, 3 + Length);
}

VOID
QcmCellSet(
    _Inout_ PQCM_LINK Link,
    _In_ const QCCELL_SETTINGS *Settings)
{
    Link->Cell.Settings = *Settings;
}

VOID
QcmCellStop(
    _Inout_ PQCM_LINK Link)
{
    PQCM_CELL Cell = &Link->Cell;
    ULONG Class;

    for (Class = 0; Class < CELLRADIO_REQUEST_CLASSES; ++Class)
    {
        if (Cell->RequestTransaction[Class] || (Class == CELLRADIO_CLASS_TONES && Cell->ToneKeys[0]))
            QcmCellFinishRequest(Link, Class, CELLRADIO_ERROR_NO_ANSWER);
    }
    /* The settings of the owner stay */
    RtlZeroMemory(&Cell->LocalPort, sizeof(*Cell) - FIELD_OFFSET(QCM_CELL, LocalPort));
    QcmCellChanged(Link);
}
