/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Joins a network and leaves it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"
#include "commands.h"

#define QCW_COMMAND_RADIO_SETTING   0x4003
#define QCW_COMMAND_START           0x5003
#define QCW_COMMAND_UP              0x5005
#define QCW_COMMAND_STOP            0x5006
#define QCW_COMMAND_DOWN            0x5007
#define QCW_COMMAND_SETTING         0x5008
#define QCW_COMMAND_KEY             0x5009
#define QCW_COMMAND_PRIORITIES      0x500d
#define QCW_COMMAND_ADD_PEER        0x6001
#define QCW_COMMAND_DELETE_PEER     0x6002
#define QCW_COMMAND_PEER_SETTING    0x6004
#define QCW_COMMAND_JOINED          0x6005
#define QCW_COMMAND_FRAME           0x7008
#define QCW_COMMAND_POWER_MODE      0x9001
#define QCW_COMMAND_POWER_SETTING   0x9002

#define QCW_EVENT_STARTED           0x5001
#define QCW_EVENT_STOPPED           0x5002
#define QCW_EVENT_KEY_INSTALLED     0x5003
#define QCW_EVENT_FRAME_SENT        0x7006
#define QCW_EVENT_FRAMES_SENT       0x7007
#define QCW_EVENT_ROAM              0xb001

#define QCW_BLOCK_STARTED           40
#define QCW_BLOCK_KEY_INSTALLED     42
#define QCW_BLOCK_ROAM              48
#define QCW_BLOCK_RADIO_SETTING     82
#define QCW_BLOCK_START             88
#define QCW_BLOCK_UP                92
#define QCW_BLOCK_STOP              93
#define QCW_BLOCK_DOWN              94
#define QCW_BLOCK_SETTING           95
#define QCW_BLOCK_KEY               96
#define QCW_BLOCK_ADD_PEER          97
#define QCW_BLOCK_DELETE_PEER       98
#define QCW_BLOCK_PEER_SETTING      100
#define QCW_BLOCK_JOINED            101
#define QCW_BLOCK_VHT_RATES         102
#define QCW_BLOCK_POWER_MODE        108
#define QCW_BLOCK_POWER_SETTING     109
#define QCW_BLOCK_PRIORITIES        199
#define QCW_BLOCK_FRAME             422
#define QCW_BLOCK_FRAME_SENT        423
#define QCW_BLOCK_FRAMES_SENT       552

/* For the whole radio */
#define QCW_RADIO_DYNAMIC_WIDTH     0x0a
#define QCW_RADIO_PROTECTED_FRAMES  0x22
#define QCW_RADIO_ARP_PRIORITY      0x23
#define QCW_RADIO_NOISE_IMMUNITY    0x25
#define QCW_RADIO_IDLE_SLEEP        0x2c
/* For the interface */
#define QCW_SETTING_STREAMS         0x22
#define QCW_SETTING_SEND_FORMAT     0x30
#define QCW_FORMAT_NATIVE           1
/* For the access point */
#define QCW_PEER_AUTHORIZED         3
#define QCW_PEER_WAKE_UP            0xff
/* For power saving */
#define QCW_POWER_RECEIVE_WAKE      0
#define QCW_POWER_SEND_WAKE         1
#define QCW_POWER_POLL_COUNT        2
#define QCW_POWER_AWAKE_TIME        3
/* In milliseconds after the last frame */
#define QCW_AWAKE_TIME              100

#define QCW_PEER_AUTHENTICATED      0x00000001
#define QCW_PEER_PRIORITIES         0x00000002
#define QCW_PEER_NEEDS_HANDSHAKE    0x00000004
#define QCW_PEER_HT                 0x00001000
#define QCW_PEER_40_MHZ             0x00002000
#define QCW_PEER_VHT                0x02000000
#define QCW_PEER_80_MHZ             0x04000000

#define QCW_RATES_TWO_STREAMS       0x01
#define QCW_RATES_40_MHZ            0x02
#define QCW_RATES_SHORT_GUARD       0x04
#define QCW_RATES_HT                0x08
#define QCW_RATE_OLD                0x80

#define QCW_KEY_GROUP               0x01
#define QCW_CIPHER_CCM              4
#define QCW_LOST_BEACONS            2
#define QCW_FRAME_COPY              64

#define QCW_MILLISECOND             10000ULL
#define QCW_FIRMWARE_TIME           (3000 * QCW_MILLISECOND)
#define QCW_ANSWER_TIME             (400 * QCW_MILLISECOND)
#define QCW_SIGN_OFF_TIME           (200 * QCW_MILLISECOND)
#define QCW_ATTEMPTS                4

typedef struct _QCW_START
{
    ULONG Interface;
    ULONG Requestor;
    ULONG BeaconPeriod;
    ULONG MulticastPeriod;
    ULONG Flags;
    ULONG SsidLength;
    UCHAR Ssid[32];
    ULONG BeaconRate;
    ULONG BeaconPower;
    ULONG Absences;
    ULONG NoAcknowledgment;
} QCW_START, *PQCW_START;

typedef struct _QCW_STARTED
{
    ULONG Interface;
    ULONG Requestor;
    ULONG Kind;
    ULONG Status;
} QCW_STARTED;

typedef struct _QCW_UP
{
    ULONG Interface;
    ULONG Id;
    UCHAR Bssid[8];
} QCW_UP, *PQCW_UP;

typedef struct _QCW_PEER
{
    ULONG Interface;
    UCHAR Address[8];
    ULONG Kind;
} QCW_PEER, *PQCW_PEER;

typedef struct _QCW_PEER_SETTING
{
    ULONG Interface;
    UCHAR Address[8];
    ULONG Setting;
    ULONG Value;
} QCW_PEER_SETTING, *PQCW_PEER_SETTING;

typedef struct _QCW_JOINED
{
    UCHAR Address[8];
    ULONG Interface;
    ULONG IsNew;
    ULONG Id;
    ULONG Flags;
    ULONG Capability;
    ULONG ListenInterval;
    ULONG HtCapability;
    ULONG MaximumAggregate;
    ULONG AggregateSpacing;
    ULONG RateFlags;
    ULONG Streams;
    ULONG VhtCapability;
    ULONG Mode;
    ULONG HtInformation[2];
    ULONG RateCount;
    ULONG HtRateCount;
} QCW_JOINED, *PQCW_JOINED;
C_ASSERT(sizeof(QCW_JOINED) == 76);

typedef struct _QCW_VHT_RATES
{
    ULONG ReceiveLimit;
    ULONG ReceiveRates;
    ULONG SendLimit;
    ULONG SendRates;
} QCW_VHT_RATES, *PQCW_VHT_RATES;

typedef struct _QCW_PRIORITIES
{
    ULONG Interface;
    struct
    {
        ULONG Header;
        QCW_ACCESS Access;
        ULONG Admission;
        ULONG NoAcknowledgment;
    } List[QCW_PRIORITY_COUNT];
} QCW_PRIORITIES;
C_ASSERT(sizeof(QCW_PRIORITIES) == 116);

typedef struct _QCW_KEY
{
    ULONG Interface;
    UCHAR Address[8];
    ULONG Index;
    ULONG Flags;
    ULONG Cipher;
    ULONG Counters[14];
    ULONG Length;
    ULONG SendCheckLength;
    ULONG ReceiveCheckLength;
} QCW_KEY, *PQCW_KEY;
C_ASSERT(sizeof(QCW_KEY) == 92);

typedef struct _QCW_KEY_INSTALLED
{
    ULONG Interface;
    UCHAR Address[8];
    ULONG Index;
    ULONG Flags;
    ULONG Status;
} QCW_KEY_INSTALLED;

typedef struct _QCW_SEND_FRAME
{
    ULONG Interface;
    ULONG Entry;
    ULONG Frequency;
    ULONG PhysicalLow;
    ULONG PhysicalHigh;
    ULONG Length;
    ULONG CopyLength;
} QCW_SEND_FRAME, *PQCW_SEND_FRAME;

typedef struct _QCW_ROAM
{
    ULONG Interface;
    ULONG Reason;
} QCW_ROAM;

/* A command of one block with numbers. The interface is always number 0. */
static
BOOLEAN
QcwSendNumbers(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Id,
    _In_ USHORT Kind,
    _In_reads_bytes_(Length) const VOID *Numbers,
    _In_ ULONG Length)
{
    PQCW_COMMAND Command = QcwCommandCreate(Id, sizeof(QCW_BLOCK) + Length);

    if (!Command)
        return FALSE;
    RtlCopyMemory(QcwCommandAdd(Command, Kind, Length, FALSE), Numbers, Length);
    QcwCommandSend(Device, Command);
    return TRUE;
}

static
BOOLEAN
QcwSendSetting(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Id,
    _In_ USHORT Kind,
    _In_ ULONG Setting,
    _In_ ULONG Value)
{
    ULONG Numbers[3] = { 0, Setting, Value };

    return QcwSendNumbers(Device, Id, Kind, Numbers, sizeof(Numbers));
}

/* Without a network the radio always sleeps: the firmware keeps it on otherwise. It stays on for the frames of a new link.
 * A mode that could not be sent is sent at the next change of the link. */
static
BOOLEAN
QcwUpdatePower(
    _Inout_ PQCW_DEVICE Device,
    _In_ BOOLEAN Always)
{
    ULONG Mode[2] = { 0, 0 };
    BOOLEAN Sleep = Device->Link.State == QcwLinkUp ? Device->PowerSaving && Device->Link.Authorized : Device->Link.State == QcwLinkIdle;

    if (!Always && Sleep == Device->RadioSleeps)
        return TRUE;
    Mode[1] = Sleep;
    if (!QcwSendNumbers(Device, QCW_COMMAND_POWER_MODE, QCW_BLOCK_POWER_MODE, Mode, sizeof(Mode)))
        return FALSE;
    Device->RadioSleeps = Sleep;
    return TRUE;
}

NTSTATUS
QcwSetPowerSaving(
    _Inout_ PQCW_DEVICE Device,
    _In_ BOOLEAN PowerSaving)
{
    Device->PowerSaving = PowerSaving;
    /* Otherwise it is sent when the device is ready */
    if (Device->State != QcwReady || QcwUpdatePower(Device, FALSE))
        return STATUS_SUCCESS;
    return STATUS_INSUFFICIENT_RESOURCES;
}

NTSTATUS
QcwSetDefaults(
    _Inout_ PQCW_DEVICE Device)
{
    static const struct
    {
        USHORT Command;
        USHORT Block;
        ULONG Setting;
        ULONG Value;
    } Settings[] =
    {
        { QCW_COMMAND_RADIO_SETTING, QCW_BLOCK_RADIO_SETTING, QCW_RADIO_PROTECTED_FRAMES, 1 },
        { QCW_COMMAND_RADIO_SETTING, QCW_BLOCK_RADIO_SETTING, QCW_RADIO_DYNAMIC_WIDTH, 1 },
        { QCW_COMMAND_RADIO_SETTING, QCW_BLOCK_RADIO_SETTING, QCW_RADIO_IDLE_SLEEP, 1 },
        { QCW_COMMAND_RADIO_SETTING, QCW_BLOCK_RADIO_SETTING, QCW_RADIO_ARP_PRIORITY, 0 },
        { QCW_COMMAND_RADIO_SETTING, QCW_BLOCK_RADIO_SETTING, QCW_RADIO_NOISE_IMMUNITY, 1 },
        { QCW_COMMAND_SETTING, QCW_BLOCK_SETTING, QCW_SETTING_SEND_FORMAT, QCW_FORMAT_NATIVE },
        { QCW_COMMAND_POWER_SETTING, QCW_BLOCK_POWER_SETTING, QCW_POWER_RECEIVE_WAKE, 0 },
        { QCW_COMMAND_POWER_SETTING, QCW_BLOCK_POWER_SETTING, QCW_POWER_SEND_WAKE, 1 },
        { QCW_COMMAND_POWER_SETTING, QCW_BLOCK_POWER_SETTING, QCW_POWER_POLL_COUNT, 0 },
        { QCW_COMMAND_POWER_SETTING, QCW_BLOCK_POWER_SETTING, QCW_POWER_AWAKE_TIME, QCW_AWAKE_TIME },
    };
    ULONG Index;

    if (Device->State != QcwReady)
        return STATUS_DEVICE_NOT_READY;
    for (Index = 0; Index < RTL_NUMBER_OF(Settings); ++Index)
        if (!QcwSendSetting(Device, Settings[Index].Command, Settings[Index].Block, Settings[Index].Setting, Settings[Index].Value))
            return STATUS_INSUFFICIENT_RESOURCES;
    if (!QcwSendSetting(Device, QCW_COMMAND_SETTING, QCW_BLOCK_SETTING, QCW_SETTING_STREAMS, max(Device->Capabilities.Chains, 1)) ||
        !QcwUpdatePower(Device, TRUE))
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

static
VOID
QcwLinkWait(
    _Inout_ PQCW_DEVICE Device,
    _In_ QCW_LINK_STATE State,
    _In_ ULONG64 Time)
{
    Device->Link.State = State;
    Device->Link.Deadline = KeQueryInterruptTime() + Time;
}

static
BOOLEAN
QcwSendPeer(
    _Inout_ PQCW_DEVICE Device,
    _In_ BOOLEAN Add)
{
    QCW_PEER Peer = { 0 };

    RtlCopyMemory(Peer.Address, Device->Link.Network.Bssid, sizeof(Device->Link.Network.Bssid));
    /* A peer that goes away has no kind */
    return QcwSendNumbers(Device, Add ? QCW_COMMAND_ADD_PEER : QCW_COMMAND_DELETE_PEER, Add ? QCW_BLOCK_ADD_PEER : QCW_BLOCK_DELETE_PEER, &Peer,
                          Add ? sizeof(Peer) : FIELD_OFFSET(QCW_PEER, Kind));
}

static
BOOLEAN
QcwSendPeerSetting(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Setting,
    _In_ ULONG Value)
{
    QCW_PEER_SETTING Data = { 0 };

    RtlCopyMemory(Data.Address, Device->Link.Network.Bssid, sizeof(Device->Link.Network.Bssid));
    Data.Setting = Setting;
    Data.Value = Value;
    return QcwSendNumbers(Device, QCW_COMMAND_PEER_SETTING, QCW_BLOCK_PEER_SETTING, &Data, sizeof(Data));
}

/* The radio reads the frame itself, but wants to see its start first */
static
BOOLEAN
QcwSendJoinFrame(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length)
{
    ULONG CopyLength = min((ULONG)ALIGN_UP_BY(Length, sizeof(ULONG)), QCW_FRAME_COPY), Entry;
    PQCW_SEND_FRAME Send;
    PQCW_COMMAND Command;
    ULONG64 Physical;
    PUCHAR Buffer;

    Buffer = QcwDataReserve(Device, &Entry, &Physical);
    if (!Buffer)
        return FALSE;
    Command = QcwCommandCreate(QCW_COMMAND_FRAME, 2 * sizeof(QCW_BLOCK) + sizeof(*Send) + CopyLength);
    if (!Command)
    {
        QcwDataRelease(Device, Entry);
        return FALSE;
    }
    RtlCopyMemory(Buffer, Frame, Length);
    ((PQCW_FRAME)Buffer)->Sequence = (USHORT)(Device->Link.Sequence++ << 4);
    Send = QcwCommandAdd(Command, QCW_BLOCK_FRAME, sizeof(*Send), FALSE);
    Send->Entry = Entry;
    Send->PhysicalLow = (ULONG)Physical;
    Send->PhysicalHigh = (ULONG)(Physical >> 32);
    Send->Length = Length;
    Send->CopyLength = CopyLength;
    RtlCopyMemory(QcwCommandAdd(Command, QCW_BLOCK_BYTES, CopyLength, FALSE), Buffer, CopyLength);
    Device->Link.LastFrame = Entry;
    QcwCommandSend(Device, Command);
    return TRUE;
}

static
BOOLEAN
QcwSendAuthentication(
    _Inout_ PQCW_DEVICE Device)
{
    UCHAR Frame[QCW_MAXIMUM_JOIN_FRAME];

    QcwLinkWait(Device, QcwLinkAuthenticating, QCW_ANSWER_TIME);
    return QcwSendJoinFrame(Device, Frame, QcwBuildAuthentication(Frame, Device->Address, Device->Link.Network.Bssid));
}

static
BOOLEAN
QcwSendAssociation(
    _Inout_ PQCW_DEVICE Device)
{
    PQCW_LINK Link = &Device->Link;

    QcwLinkWait(Device, QcwLinkAssociating, QCW_ANSWER_TIME);
    Link->RequestLength = QcwBuildAssociation(Link->Request, Device->Address, &Link->Network, &Link->Abilities, Link->Security, Link->SecurityLength);
    return QcwSendJoinFrame(Device, Link->Request, Link->RequestLength);
}

static
BOOLEAN
QcwSendStart(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG ChannelFlags)
{
    PQCW_LINK Link = &Device->Link;
    PQCW_COMMAND Command;
    PQCW_START Start;

    Command = QcwCommandCreate(QCW_COMMAND_START, 2 * sizeof(QCW_BLOCK) + sizeof(*Start) + QCW_CHANNEL_BLOCK_SIZE);
    if (!Command)
        return FALSE;
    Start = QcwCommandAdd(Command, QCW_BLOCK_START, sizeof(*Start), FALSE);
    Start->BeaconPeriod = Link->Network.BeaconPeriod;
    Start->MulticastPeriod = 1;
    /* This station listens first only where there can be radar */
    QcwCommandAddChannel(Command, Link->Network.Frequency, Link->Abilities.Center,
                         Link->ChannelMode | ((ChannelFlags & QCW_CHANNEL_RADAR) ? QCW_CHANNEL_RADAR | QCW_CHANNEL_PASSIVE : 0));
    QcwCommandAdd(Command, QCW_BLOCK_LIST, 0, FALSE);
    QcwLinkWait(Device, QcwLinkStarting, QCW_FIRMWARE_TIME);
    QcwUpdatePower(Device, FALSE);
    QcwCommandSend(Device, Command);
    return TRUE;
}

static
ULONG
QcwAggregateSpacing(
    _In_ UCHAR Aggregation)
{
    /* In microseconds. The firmware knows no parts of one. */
    static const UCHAR Spacing[8] = { 0, 1, 1, 1, 2, 4, 8, 16 };

    return Spacing[(Aggregation >> 2) & 7];
}

static
BOOLEAN
QcwSendJoined(
    _Inout_ PQCW_DEVICE Device)
{
    PQCW_LINK Link = &Device->Link;
    const QCW_ABILITIES *Abilities = &Link->Abilities;
    ULONG RatesLength = (ULONG)ALIGN_UP_BY(Abilities->RateCount, sizeof(ULONG)), HtRatesLength = (ULONG)ALIGN_UP_BY(Abilities->HtRateCount, sizeof(ULONG)), Index;
    PQCW_COMMAND Command;
    PQCW_VHT_RATES VhtRates;
    PQCW_JOINED Joined;
    PUCHAR Rates;

    Command = QcwCommandCreate(QCW_COMMAND_JOINED, 4 * sizeof(QCW_BLOCK) + sizeof(*Joined) + RatesLength + HtRatesLength + sizeof(*VhtRates));
    if (!Command)
        return FALSE;
    Joined = QcwCommandAdd(Command, QCW_BLOCK_JOINED, sizeof(*Joined), FALSE);
    RtlCopyMemory(Joined->Address, Link->Network.Bssid, sizeof(Link->Network.Bssid));
    Joined->IsNew = 1;
    Joined->Id = Link->Id;
    Joined->Flags = QCW_PEER_AUTHENTICATED | (Abilities->Priorities ? QCW_PEER_PRIORITIES : 0) | (Link->SecurityLength ? QCW_PEER_NEEDS_HANDSHAKE : 0);
    Joined->Capability = Link->Network.Capability;
    Joined->ListenInterval = QCW_LISTEN_INTERVAL;
    Joined->Streams = 1;
    Joined->Mode = Link->Mode;
    Joined->RateCount = Abilities->RateCount;
    Joined->HtRateCount = Abilities->HtRateCount;
    if (Abilities->HtRateCount)
    {
        Joined->Flags |= QCW_PEER_HT;
        Joined->HtCapability = Abilities->HtCapability;
        Joined->MaximumAggregate = (1UL << (13 + (Abilities->HtAggregation & 3))) - 1;
        Joined->AggregateSpacing = QcwAggregateSpacing(Abilities->HtAggregation);
        Joined->RateFlags = QCW_RATES_HT | ((Abilities->HtCapability & (QCW_HT_SHORT_GUARD_20 | QCW_HT_SHORT_GUARD_40)) ? QCW_RATES_SHORT_GUARD : 0);
        if (Abilities->Width > 20)
        {
            Joined->Flags |= QCW_PEER_40_MHZ;
            Joined->RateFlags |= QCW_RATES_40_MHZ;
        }
        if (Abilities->HtRates[Abilities->HtRateCount - 1] >= 8)
        {
            Joined->Streams = 2;
            Joined->RateFlags |= QCW_RATES_TWO_STREAMS;
        }
    }
    if (Abilities->VhtStreams)
    {
        Joined->Flags |= QCW_PEER_VHT | (Abilities->Width == 80 ? QCW_PEER_80_MHZ : 0);
        Joined->VhtCapability = Abilities->Vht.Capability;
        Joined->Streams = Abilities->VhtStreams;
        /* Some access points have 0 here, which is less than they say for HT */
        Joined->MaximumAggregate = max(Joined->MaximumAggregate, (1UL << (13 + (Abilities->Vht.Capability >> QCW_VHT_AGGREGATION_SHIFT))) - 1);
    }
    Rates = QcwCommandAdd(Command, QCW_BLOCK_BYTES, RatesLength, FALSE);
    for (Index = 0; Index < Abilities->RateCount; ++Index)
    {
        Rates[Index] = Abilities->Rates[Index] & 0x7f;
        if (Rates[Index] <= 11 || Rates[Index] == 22)
            Rates[Index] |= QCW_RATE_OLD;
    }
    RtlCopyMemory(QcwCommandAdd(Command, QCW_BLOCK_BYTES, HtRatesLength, FALSE), Abilities->HtRates, Abilities->HtRateCount);
    VhtRates = QcwCommandAdd(Command, QCW_BLOCK_VHT_RATES, sizeof(*VhtRates), FALSE);
    if (Abilities->VhtStreams)
    {
        VhtRates->ReceiveLimit = Abilities->Vht.ReceiveLimit;
        VhtRates->ReceiveRates = Abilities->Vht.ReceiveRates;
        VhtRates->SendLimit = Abilities->Vht.SendLimit;
        VhtRates->SendRates = Abilities->Vht.SendRates;
    }
    QcwCommandSend(Device, Command);
    return TRUE;
}

static
BOOLEAN
QcwSendPriorities(
    _Inout_ PQCW_DEVICE Device)
{
    QCW_PRIORITIES Priorities = { 0 };
    ULONG Index;

    if (!Device->Link.Abilities.HasAccess)
        return TRUE;
    for (Index = 0; Index < QCW_PRIORITY_COUNT; ++Index)
        Priorities.List[Index].Access = Device->Link.Abilities.Access[Index];
    return QcwSendNumbers(Device, QCW_COMMAND_PRIORITIES, QCW_BLOCK_PRIORITIES, &Priorities, sizeof(Priorities));
}

/* Takes the network out of the firmware. It answers when it has stopped. */
static
VOID
QcwLinkRemove(
    _Inout_ PQCW_DEVICE Device)
{
    static const ULONG Interface = 0;
    PQCW_LINK Link = &Device->Link;
    BOOLEAN Sent = TRUE;

    QcwLinkWait(Device, QcwLinkStopping, QCW_FIRMWARE_TIME);
    if (Link->PeerAdded)
        Sent = QcwSendPeer(Device, FALSE);
    if (Link->IsUp)
        Sent = Sent && QcwSendNumbers(Device, QCW_COMMAND_DOWN, QCW_BLOCK_DOWN, &Interface, sizeof(Interface));
    Link->PeerAdded = Link->IsUp = FALSE;
    if (!Sent || !QcwSendNumbers(Device, QCW_COMMAND_STOP, QCW_BLOCK_STOP, &Interface, sizeof(Interface)))
        QcwFail(Device, "no memory to leave the network");
}

static
VOID
QcwLinkEnd(
    _Inout_ PQCW_DEVICE Device,
    _In_ QCW_LINK_RESULT Result,
    _In_ USHORT Code)
{
    DPRINT1("qcomwlan: the link ended in state %d, result %d, code %u\n", Device->Link.State, Result, Code);
    QcwLinkRemove(Device);
    QcwLinkChanged(Device, Result, Code);
}

static
VOID
QcwChooseModes(
    _Inout_ PQCW_LINK Link)
{
    const QCW_ABILITIES *Abilities = &Link->Abilities;

    if (Link->Network.Frequency < 5000)
        Link->ChannelMode = Abilities->HtRateCount ? QCW_MODE_11G_HT20 : QCW_MODE_11G;
    else if (Abilities->Width == 80)
        Link->ChannelMode = QCW_MODE_VHT80;
    else if (Abilities->Width == 40)
        Link->ChannelMode = QCW_MODE_11A_HT40;
    else
        Link->ChannelMode = Abilities->HtRateCount ? QCW_MODE_11A_HT20 : QCW_MODE_11A;
    Link->Mode = Link->ChannelMode;
    if (Abilities->VhtStreams && Abilities->Width < 80)
        Link->Mode = (Abilities->Width == 40) ? QCW_MODE_VHT40 : QCW_MODE_VHT20;
}

NTSTATUS
QcwJoin(
    _Inout_ PQCW_DEVICE Device,
    _In_ const QCW_NETWORK *Network,
    _In_reads_bytes_(SecurityLength) const UCHAR *Security,
    _In_ ULONG SecurityLength)
{
    PQCW_LINK Link = &Device->Link;
    ULONG ChannelFlags;

    if (Device->State != QcwReady)
        return STATUS_DEVICE_NOT_READY;
    if (Link->State != QcwLinkIdle || Device->Scanning)
        return STATUS_DEVICE_BUSY;
    if (SecurityLength > sizeof(Link->Security) || !QcwFindChannel(Network->Frequency, &ChannelFlags))
        return STATUS_NOT_SUPPORTED;
    RtlZeroMemory(Link, sizeof(*Link));
    Link->Network = *Network;
    Link->SecurityLength = SecurityLength;
    RtlCopyMemory(Link->Security, Security, SecurityLength);
    QcwCompareAbilities(Network, (Device->Capabilities.HighThroughput & 1) ? Device->Capabilities.Chains : 0, Device->Capabilities.VeryHighThroughput != 0, &Link->Abilities);
    if (!Link->Abilities.RateCount)
        return STATUS_NOT_SUPPORTED;
    QcwChooseModes(Link);
    if (QcwSendStart(Device, ChannelFlags))
        return STATUS_SUCCESS;
    Link->State = QcwLinkIdle;
    return STATUS_INSUFFICIENT_RESOURCES;
}

VOID
QcwLeave(
    _Inout_ PQCW_DEVICE Device)
{
    UCHAR Frame[QCW_MAXIMUM_JOIN_FRAME];
    PQCW_LINK Link = &Device->Link;

    if (Device->State != QcwReady || Link->State == QcwLinkIdle || Link->State == QcwLinkSigningOff || Link->State == QcwLinkStopping)
        return;
    if ((Link->State == QcwLinkUp || Link->State == QcwLinkAssociating) &&
        QcwSendJoinFrame(Device, Frame, QcwBuildSignOff(Frame, Device->Address, Link->Network.Bssid)))
    {
        QcwLinkWait(Device, QcwLinkSigningOff, QCW_SIGN_OFF_TIME);
        return;
    }
    QcwLinkRemove(Device);
}

VOID
QcwLinkTick(
    _Inout_ PQCW_DEVICE Device)
{
    PQCW_LINK Link = &Device->Link;
    BOOLEAN Sent;

    if (Device->State != QcwReady || Link->State == QcwLinkIdle || Link->State == QcwLinkUp || KeQueryInterruptTime() < Link->Deadline)
        return;
    switch (Link->State)
    {
        case QcwLinkAuthenticating:
        case QcwLinkAssociating:
            if (++Link->Attempts >= QCW_ATTEMPTS)
            {
                QcwLinkEnd(Device, QcwLinkNoAnswer, 0);
                break;
            }
            Sent = (Link->State == QcwLinkAuthenticating) ? QcwSendAuthentication(Device) : QcwSendAssociation(Device);
            if (!Sent)
                QcwLinkEnd(Device, QcwLinkBroken, 0);
            break;

        case QcwLinkSigningOff:
            QcwLinkRemove(Device);
            break;

        default:
            QcwFail(Device, "the firmware does not answer");
            break;
    }
}

VOID
QcwLinkPeerMapped(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_(6) const UCHAR *Address)
{
    if (Device->Link.State != QcwLinkAddingPeer || !RtlEqualMemory(Address, Device->Link.Network.Bssid, sizeof(Device->Link.Network.Bssid)))
        return;
    if (!QcwSendAuthentication(Device))
        QcwLinkEnd(Device, QcwLinkBroken, 0);
}

VOID
QcwLinkFrameSent(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Entry)
{
    if (Device->Link.State == QcwLinkSigningOff && Entry == Device->Link.LastFrame)
        QcwLinkRemove(Device);
}

static
VOID
QcwLinkAssociated(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Answer,
    _In_ ULONG Length)
{
    PQCW_LINK Link = &Device->Link;
    QCW_UP Up = { 0 };

    Link->AnswerLength = min(Length, sizeof(Link->Answer));
    RtlCopyMemory(Link->Answer, Answer, Link->AnswerLength);
    /* The two highest bits are always set in the frame */
    Link->Id = (Answer[4] | (Answer[5] << 8)) & 0x3fff;
    Up.Id = Link->Id;
    RtlCopyMemory(Up.Bssid, Link->Network.Bssid, sizeof(Link->Network.Bssid));
    Link->IsUp = TRUE;
    if (!QcwSendPriorities(Device) || !QcwSendJoined(Device) || !QcwSendNumbers(Device, QCW_COMMAND_UP, QCW_BLOCK_UP, &Up, sizeof(Up)) ||
        !QcwSendPeerSetting(Device, QCW_PEER_WAKE_UP, 1) || (!Link->SecurityLength && !QcwSendPeerSetting(Device, QCW_PEER_AUTHORIZED, 1)))
    {
        QcwLinkEnd(Device, QcwLinkBroken, 0);
        return;
    }
    Link->State = QcwLinkUp;
    Link->Authorized = !Link->SecurityLength;
    QcwUpdatePower(Device, FALSE);
    QcwLinkChanged(Device, QcwLinkJoined, 0);
}

VOID
QcwLinkFrame(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length)
{
    const QCW_FRAME *Header = (const QCW_FRAME *)Frame;
    PQCW_LINK Link = &Device->Link;
    USHORT Fields[3] = { 0 };

    if (Length < sizeof(*Header) || Link->State < QcwLinkAuthenticating || Link->State > QcwLinkUp ||
        !RtlEqualMemory(Header->Source, Link->Network.Bssid, sizeof(Header->Source)) ||
        !RtlEqualMemory(Header->Bssid, Link->Network.Bssid, sizeof(Header->Bssid)))
    {
        return;
    }
    if (!(Header->Destination[0] & 1) && !RtlEqualMemory(Header->Destination, Device->Address, sizeof(Header->Destination)))
        return;
    Frame += sizeof(*Header);
    Length -= sizeof(*Header);
    RtlCopyMemory(Fields, Frame, min(Length, sizeof(Fields)));
    switch (Header->Control[0])
    {
        case QCW_FRAME_AUTHENTICATE:
            /* Algorithm, step, status */
            if (Link->State != QcwLinkAuthenticating || Length < sizeof(Fields) || Fields[0] || Fields[1] != 2)
                break;
            Link->Attempts = 0;
            if (Fields[2])
                QcwLinkEnd(Device, QcwLinkRefused, Fields[2]);
            else if (!QcwSendAssociation(Device))
                QcwLinkEnd(Device, QcwLinkBroken, 0);
            break;

        case QCW_FRAME_ASSOCIATED:
            /* Capability, status, identifier */
            if (Link->State != QcwLinkAssociating || Length < sizeof(Fields))
                break;
            if (Fields[1])
                QcwLinkEnd(Device, QcwLinkRefused, Fields[1]);
            else
                QcwLinkAssociated(Device, Frame, Length);
            break;

        case QCW_FRAME_LEAVE:
        case QCW_FRAME_SIGN_OFF:
            if (Length >= sizeof(USHORT))
                QcwLinkEnd(Device, Link->State == QcwLinkUp ? QcwLinkDropped : QcwLinkRefused, Fields[0]);
            break;
    }
}

/* All keys belong to the access point. Pairwise ones have index 0. */
NTSTATUS
QcwSetKey(
    _Inout_ PQCW_DEVICE Device,
    _In_ BOOLEAN Group,
    _In_ ULONG Index,
    _In_reads_(QCW_KEY_LENGTH) const UCHAR *Key)
{
    PQCW_COMMAND Command;
    PQCW_KEY Data;

    if (Device->State != QcwReady || Device->Link.State != QcwLinkUp)
        return STATUS_INVALID_DEVICE_STATE;
    Command = QcwCommandCreate(QCW_COMMAND_KEY, 2 * sizeof(QCW_BLOCK) + sizeof(*Data) + QCW_KEY_LENGTH);
    if (!Command)
        return STATUS_INSUFFICIENT_RESOURCES;
    Data = QcwCommandAdd(Command, QCW_BLOCK_KEY, sizeof(*Data), FALSE);
    RtlCopyMemory(Data->Address, Device->Link.Network.Bssid, sizeof(Device->Link.Network.Bssid));
    Data->Index = Index;
    Data->Flags = Group ? QCW_KEY_GROUP : 0;
    Data->Cipher = QCW_CIPHER_CCM;
    Data->Length = QCW_KEY_LENGTH;
    RtlCopyMemory(QcwCommandAdd(Command, QCW_BLOCK_BYTES, QCW_KEY_LENGTH, FALSE), Key, QCW_KEY_LENGTH);
    if (!Group)
        Device->Link.Encrypted = TRUE;
    QcwCommandSend(Device, Command);
    return STATUS_SUCCESS;
}

static
VOID
QcwLinkStarted(
    _Inout_ PQCW_DEVICE Device,
    _In_opt_ const QCW_STARTED *Event)
{
    if (Device->Link.State != QcwLinkStarting)
        return;
    if (!Event || Event->Status)
    {
        DPRINT1("qcomwlan: the channel did not start: %lx\n", Event ? Event->Status : MAXULONG);
        Device->Link.State = QcwLinkIdle;
        QcwUpdatePower(Device, FALSE);
        QcwLinkChanged(Device, QcwLinkBroken, 0);
        return;
    }
    QcwLinkWait(Device, QcwLinkAddingPeer, QCW_FIRMWARE_TIME);
    Device->Link.PeerAdded = QcwSendPeer(Device, TRUE);
    if (!Device->Link.PeerAdded)
        QcwLinkEnd(Device, QcwLinkBroken, 0);
}

static
VOID
QcwKeyInstalled(
    _Inout_ PQCW_DEVICE Device,
    _In_opt_ const QCW_KEY_INSTALLED *Event)
{
    if (!Event || Device->Link.State != QcwLinkUp)
        return;
    if (Event->Status)
    {
        DPRINT1("qcomwlan: key %lu, flags %lx, was not taken: %lx\n", Event->Index, Event->Flags, Event->Status);
        return;
    }
    if (Event->Flags & QCW_KEY_GROUP)
        return;
    if (!QcwSendPeerSetting(Device, QCW_PEER_AUTHORIZED, 1))
    {
        QcwLinkEnd(Device, QcwLinkBroken, 0);
        return;
    }
    Device->Link.Authorized = TRUE;
    QcwUpdatePower(Device, FALSE);
}

static
VOID
QcwFramesSent(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const ULONG *Count = QcwFindBlock(Data, Length, QCW_BLOCK_FRAMES_SENT, 0, sizeof(*Count), NULL);
    const ULONG *Entries;
    ULONG Size, Index;

    Entries = QcwFindBlock(Data, Length, QCW_BLOCK_WORDS, 0, sizeof(*Entries), &Size);
    if (!Count || !Entries)
        return;
    for (Index = 0; Index < min(*Count, Size / sizeof(*Entries)); ++Index)
        QcwDataRelease(Device, Entries[Index]);
}

BOOLEAN
QcwLinkEvent(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Id,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const QCW_ROAM *Roam;
    const ULONG *Entry;

    switch (Id)
    {
        case QCW_EVENT_STARTED:
            QcwLinkStarted(Device, QcwFindBlock(Data, Length, QCW_BLOCK_STARTED, 0, sizeof(QCW_STARTED), NULL));
            return TRUE;

        case QCW_EVENT_STOPPED:
            if (Device->Link.State == QcwLinkStopping)
            {
                Device->Link.State = QcwLinkIdle;
                QcwUpdatePower(Device, FALSE);
                QcwLinkChanged(Device, QcwLinkLeft, 0);
            }
            return TRUE;

        case QCW_EVENT_KEY_INSTALLED:
            QcwKeyInstalled(Device, QcwFindBlock(Data, Length, QCW_BLOCK_KEY_INSTALLED, 0, sizeof(QCW_KEY_INSTALLED), NULL));
            return TRUE;

        case QCW_EVENT_FRAME_SENT:
            Entry = QcwFindBlock(Data, Length, QCW_BLOCK_FRAME_SENT, 0, sizeof(*Entry), NULL);
            if (Entry)
                QcwDataRelease(Device, *Entry);
            return TRUE;

        case QCW_EVENT_FRAMES_SENT:
            QcwFramesSent(Device, Data, Length);
            return TRUE;

        case QCW_EVENT_ROAM:
            Roam = QcwFindBlock(Data, Length, QCW_BLOCK_ROAM, 0, sizeof(*Roam), NULL);
            if (Roam && Roam->Reason == QCW_LOST_BEACONS && Device->Link.State == QcwLinkUp)
                QcwLinkEnd(Device, QcwLinkNoAnswer, 0);
            return TRUE;
    }
    return FALSE;
}
