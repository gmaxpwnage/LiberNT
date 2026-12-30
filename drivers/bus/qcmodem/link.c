/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared memory sections and the message channels in them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_TABLE_SIZE              0x1000
#define QCM_TABLE_MAGIC             0x434f5424  /* $TOC */
#define QCM_SECTION_MAGIC           0x54525024  /* $PRT */
#define QCM_ITEM_MAGIC              0xa5a5
#define QCM_HOST_LOCAL              0
#define QCM_HOST_COMMON             0xfffe
#define QCM_LOCK_OWNER              1

#define QCM_ITEM_GOOGLE_BOARD       134
#define QCM_ITEM_CHIP_INFO          137
#define QCM_ITEM_CHANNEL_POINTERS   478
#define QCM_ITEM_TO_MODEM           479
#define QCM_ITEM_FROM_MODEM         480
#define QCM_QUEUE_SIZE              0x4000

/* Words of the channel pointers */
#define QCM_POINTER_SENT_TAIL       0
#define QCM_POINTER_SENT_HEAD       1
#define QCM_POINTER_RECEIVED_TAIL   2
#define QCM_POINTER_RECEIVED_HEAD   3

/* Channel commands: 16 bits command, 16 bits channel, 32 bits argument, then data. Each starts at a multiple of 8. */
#define QCM_COMMAND_VERSION         0
#define QCM_COMMAND_VERSION_OK      1
#define QCM_COMMAND_OPEN            2
#define QCM_COMMAND_CLOSE           3
#define QCM_COMMAND_OPEN_OK         4
#define QCM_COMMAND_BUFFERS         5
#define QCM_COMMAND_DONE            6
#define QCM_COMMAND_ASK_BUFFER      7
#define QCM_COMMAND_ASK_BUFFER_OK   8
#define QCM_COMMAND_DATA            9
#define QCM_COMMAND_CLOSE_OK        11
#define QCM_COMMAND_DATA_MORE       12
#define QCM_COMMAND_ASK_RING        13
#define QCM_COMMAND_DONE_KEEP       14
#define QCM_COMMAND_LINE_SIGNALS    15

#define QCM_CHANNEL_VERSION         1
#define QCM_FEATURE_KEEP_BUFFERS    1
#define QCM_CHANNEL_HEADER          8
#define QCM_DATA_HEADER             16
#define QCM_ROUTER_BUFFERS          8

/* Words of the chip information that the boot loader leaves */
#define QCM_CHIP_PLATFORM           13
#define QCM_CHIP_PLATFORM_VERSION   14
#define QCM_CHIP_PLATFORM_SUBTYPE   16
#define QCM_CHIP_WORDS              17

/* Signal block: magic, version, the two hosts, number of entries, then 16 entries of a name and a value */
#define QCM_SIGNALS_MAGIC           0x504d5324
#define QCM_SIGNALS_VERSION         0x101
#define QCM_SIGNALS_SIZE            0x154
#define QCM_SIGNALS_ENTRIES         16
#define QCM_SIGNAL_FAILED           0x1
#define QCM_SIGNAL_POWERS_ITSELF    0x4

typedef struct _QCM_TABLE_ENTRY
{
    ULONG Offset;
    ULONG Size;
    ULONG Flags;
    USHORT Host[2];
    ULONG CacheLine;
    ULONG Reserved[7];
} QCM_TABLE_ENTRY, *PQCM_TABLE_ENTRY;

typedef struct _QCM_SECTION
{
    ULONG Magic;
    USHORT Host[2];
    ULONG Size;
    volatile ULONG FreeStart;
    volatile ULONG FreeEnd;
    ULONG Reserved[3];
} QCM_SECTION, *PQCM_SECTION;

typedef struct _QCM_ITEM
{
    USHORT Magic;
    USHORT Number;
    ULONG Size;
    USHORT PaddingData;
    USHORT PaddingHeader;
    ULONG Reserved;
} QCM_ITEM, *PQCM_ITEM;

/* What the modem firmware of Google phones wants to know about the board */
typedef struct _QCM_GOOGLE_BOARD
{
    ULONG Version;
    ULONG ModemFlag;
    ULONG Major;
    ULONG Minor;
    ULONG Subtype;
    ULONG Platform;
    ULONG StorageMode;
    ULONG FactoryMode;
} QCM_GOOGLE_BOARD, *PQCM_GOOGLE_BOARD;

C_ASSERT(sizeof(QCM_GOOGLE_BOARD) == 32);
C_ASSERT(sizeof(QCM_TABLE_ENTRY) == 48);
C_ASSERT(sizeof(QCM_SECTION) == 32);
C_ASSERT(sizeof(QCM_ITEM) == 16);

const QCM_PEER QcmModemPeer =
{
    1, QCM_NODE_MODEM, 421, 428, 435, 1UL << 12, 1UL << 14, "ipa", { { QCM_ROUTER_NAME, QcmRouterReceive } },
    QcmServicesStart, QcmModemServiceArrived, QcmEngineSignals, QcmModemFailed, QcmModemPowersItself
};

VOID
QcmCopy(
    _Out_writes_bytes_(Length) PVOID To,
    _In_reads_bytes_(Length) const VOID *From,
    _In_ ULONG Length)
{
    volatile UCHAR *Target = To;
    const volatile UCHAR *Source = From;

    if (!(((ULONG_PTR)Target ^ (ULONG_PTR)Source) & (sizeof(ULONG64) - 1)))
    {
        for (; Length && ((ULONG_PTR)Target & (sizeof(ULONG64) - 1)); --Length)
            *Target++ = *Source++;
        for (; Length >= sizeof(ULONG64); Length -= sizeof(ULONG64), Target += sizeof(ULONG64), Source += sizeof(ULONG64))
            *(volatile ULONG64 *)Target = *(const volatile ULONG64 *)Source;
    }
    for (; Length; --Length)
        *Target++ = *Source++;
}

VOID
QcmClear(
    _Out_writes_bytes_(Length) PVOID To,
    _In_ ULONG Length)
{
    volatile UCHAR *Target = To;

    for (; Length && ((ULONG_PTR)Target & (sizeof(ULONG64) - 1)); --Length)
        *Target++ = 0;
    for (; Length >= sizeof(ULONG64); Length -= sizeof(ULONG64), Target += sizeof(ULONG64))
        *(volatile ULONG64 *)Target = 0;
    for (; Length; --Length)
        *Target++ = 0;
}

static
PQCM_SECTION
QcmFindSection(
    _In_ PQCM_LINK Link,
    _In_ USHORT Host0,
    _In_ USHORT Host1)
{
    PULONG Table = (PULONG)(Link->SharedMemory + Link->SharedMemorySize - QCM_TABLE_SIZE);
    PQCM_TABLE_ENTRY Entry = (PQCM_TABLE_ENTRY)(Table + 8);
    PQCM_SECTION Section;
    ULONG Index, Count = Table[2];

    if (Table[0] != QCM_TABLE_MAGIC || Count > (QCM_TABLE_SIZE - 32) / sizeof(*Entry))
        return NULL;

    /* Sections of other hosts are locked: reading one stops the whole system */
    for (Index = 0; Index < Count; ++Index, ++Entry)
    {
        if (!Entry->Size || Entry->Host[0] != Host0 || Entry->Host[1] != Host1)
            continue;
        if (Entry->Offset >= Link->SharedMemorySize || Entry->Size > Link->SharedMemorySize - Entry->Offset)
            return NULL;
        Section = (PQCM_SECTION)(Link->SharedMemory + Entry->Offset);
        return (Section->Magic == QCM_SECTION_MAGIC && Section->Size == Entry->Size) ? Section : NULL;
    }
    return NULL;
}

static
PVOID
QcmFindItem(
    _In_ PQCM_SECTION Section,
    _In_ USHORT Number,
    _Out_ PULONG Size)
{
    ULONG Offset = sizeof(*Section), End = min(Section->FreeStart, Section->Size);
    PQCM_ITEM Item;

    while (Offset + sizeof(*Item) <= End)
    {
        Item = (PQCM_ITEM)((PUCHAR)Section + Offset);
        Offset += sizeof(*Item) + Item->PaddingHeader;
        if (Item->Magic != QCM_ITEM_MAGIC || Offset > End || Item->Size > End - Offset || Item->PaddingData > Item->Size)
            return NULL;
        if (Item->Number == Number)
        {
            *Size = Item->Size - Item->PaddingData;
            return (PUCHAR)Section + Offset;
        }
        Offset += Item->Size;
    }
    return NULL;
}

static
PVOID
QcmCreateItem(
    _Inout_ PQCM_SECTION Section,
    _In_ USHORT Number,
    _In_ ULONG Size)
{
    ULONG Offset, Index, Present, Full = ALIGN_UP_BY(Size, 8);
    volatile ULONG *Data;
    PQCM_ITEM Item;
    PVOID Found;

    Found = QcmFindItem(Section, Number, &Present);
    if (Found)
        return (Present == Size) ? Found : NULL;

    Offset = Section->FreeStart;
    if (Offset > Section->FreeEnd || Section->FreeEnd > Section->Size || Section->FreeEnd - Offset < sizeof(*Item) + Full)
        return NULL;

    Item = (PQCM_ITEM)((PUCHAR)Section + Offset);
    Data = (volatile ULONG *)(Item + 1);
    for (Index = 0; Index < Full / sizeof(ULONG); ++Index)
        Data[Index] = 0;
    Item->Magic = QCM_ITEM_MAGIC;
    Item->Number = Number;
    Item->Size = Full;
    Item->PaddingData = (USHORT)(Full - Size);
    Item->PaddingHeader = 0;
    Item->Reserved = 0;
    KeMemoryBarrier();
    Section->FreeStart = Offset + sizeof(*Item) + Full;
    return (PVOID)Data;
}

static
VOID
QcmSendCommand(
    _Inout_ PQCM_LINK Link,
    _In_ USHORT Command,
    _In_ ULONG Channel,
    _In_ ULONG Argument,
    _In_reads_bytes_(HeaderLength) const VOID *Header,
    _In_ ULONG HeaderLength,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    const ULONG *Source[2] = { Header, Data };
    ULONG Words[2] = { ALIGN_UP_BY(HeaderLength, 4) / 4, ALIGN_UP_BY(Length, 4) / 4 };
    ULONG Position = Link->Head / 4, End = Link->ToModemSize / 4, Part, Index;

    Link->ToModem[Position] = Command | (Channel << 16);
    Link->ToModem[Position + 1] = Argument;
    Position = (Position + 2) % End;
    for (Part = 0; Part < 2; ++Part)
    {
        for (Index = 0; Index < Words[Part]; ++Index)
        {
            Link->ToModem[Position] = Source[Part][Index];
            Position = (Position + 1) % End;
        }
    }
    Position = ALIGN_UP_BY(Position, 2) % End;
    KeMemoryBarrier();
    Link->Head = Position * 4;
    Link->Pointers[QCM_POINTER_SENT_HEAD] = Link->Head;
    KeMemoryBarrier();
    QcmRingDoorbell(Link, Link->Peer->RingChannels);
}

static
ULONG
QcmSendSpace(
    _In_ PQCM_LINK Link)
{
    ULONG Tail = Link->Pointers[QCM_POINTER_SENT_TAIL], Space;

    /* A full queue would look like an empty one, so a few bytes always stay free */
    if (Tail >= Link->ToModemSize)
        return 0;
    Space = (Tail + Link->ToModemSize - Link->Head - 1) % Link->ToModemSize;
    return (Space > 15) ? Space - 15 : 0;
}

static
VOID
QcmOfferBuffer(
    _Inout_ PQCM_LINK Link,
    _Inout_ PQCM_CHANNEL Channel)
{
    ULONG Buffer[2] = { QCM_MESSAGE_MAXIMUM, Channel->NextBuffer++ };

    /* All data goes through one assembly buffer, so the announced ones only exist as numbers */
    QcmSendCommand(Link, QCM_COMMAND_BUFFERS, Channel->Local, 1, Buffer, sizeof(Buffer), NULL, 0);
}

static
VOID
QcmChannelOpened(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Channel,
    _In_z_ PCSTR Name)
{
    PQCM_CHANNEL Ours = NULL;
    ULONG Length = (ULONG)strlen(Name) + 1, Padded[8] = { 0 }, Index;

    DPRINT("qcmodem: processor %u opens channel %lu %s\n", Link->Peer->Host, Channel, Name);
    for (Index = 0; Index < QCM_CHANNEL_COUNT && !Ours; ++Index)
    {
        if (Link->Peer->Channels[Index].Name && !strcmp(Name, Link->Peer->Channels[Index].Name))
            Ours = &Link->Channels[Index];
    }
    if (!Ours || Ours->Remote)
        return;

    Ours->Remote = Channel;
    Ours->Local = (ULONG)(Ours - Link->Channels) + 1;
    ASSERT(Length <= sizeof(Padded));
    RtlCopyMemory(Padded, Name, Length);
    QcmSendCommand(Link, QCM_COMMAND_OPEN_OK, Channel, 0, NULL, 0, NULL, 0);
    QcmSendCommand(Link, QCM_COMMAND_OPEN, Ours->Local, Length, Padded, ALIGN_UP_BY(Length, 8), NULL, 0);
    for (Index = 0; Index < QCM_ROUTER_BUFFERS; ++Index)
        QcmOfferBuffer(Link, Ours);
}

static
PQCM_BUFFER
QcmFindBuffer(
    _In_ PQCM_CHANNEL Channel,
    _In_ ULONG Id)
{
    ULONG Index;

    for (Index = 0; Index < QCM_BUFFER_COUNT; ++Index)
    {
        if (Channel->Buffers[Index].Known && Channel->Buffers[Index].Id == Id)
            return &Channel->Buffers[Index];
    }
    return NULL;
}

static
VOID
QcmBuffersAnnounced(
    _Inout_ PQCM_CHANNEL Channel,
    _In_ const ULONG *Pairs,
    _In_ ULONG Count)
{
    PQCM_BUFFER Buffer;
    ULONG Index, Free;

    for (Index = 0; Index < Count; ++Index)
    {
        Buffer = QcmFindBuffer(Channel, Pairs[2 * Index + 1]);
        for (Free = 0; !Buffer && Free < QCM_BUFFER_COUNT; ++Free)
        {
            if (!Channel->Buffers[Free].Known)
                Buffer = &Channel->Buffers[Free];
        }
        if (!Buffer)
        {
            DPRINT1("qcmodem: too many buffers\n");
            return;
        }
        Buffer->Size = Pairs[2 * Index];
        Buffer->Id = Pairs[2 * Index + 1];
        Buffer->Known = TRUE;
        Buffer->Lent = FALSE;
    }
    Channel->BufferAsked = FALSE;
}

/* Handles the command at the start of Link->Command. Returns its length, 0 = not complete yet. */
static
ULONG
QcmReceiveCommand(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Available)
{
    USHORT Command = (USHORT)Link->Command[0];
    ULONG Channel = Link->Command[0] >> 16, Argument = Link->Command[1], Length = QCM_CHANNEL_HEADER;
    PULONG Data = Link->Command + 2;
    PQCM_CHANNEL Ours = NULL;
    PQCM_BUFFER Buffer;
    ULONG Index;

    for (Index = 0; Index < QCM_CHANNEL_COUNT; ++Index)
    {
        if (Link->Channels[Index].Remote && Link->Channels[Index].Remote == Channel)
            Ours = &Link->Channels[Index];
    }

    /* Commands that carry data */
    if (Command == QCM_COMMAND_OPEN)
        Length += Argument & 0xffff;
    else if (Command == QCM_COMMAND_BUFFERS)
        Length = (Argument < QCM_BUFFER_COUNT) ? Length + Argument * 8 : MAXULONG;
    else if (Command == QCM_COMMAND_DATA || Command == QCM_COMMAND_DATA_MORE)
        Length = (Available < QCM_DATA_HEADER) ? QCM_DATA_HEADER :
                 (Data[0] <= QCM_MESSAGE_MAXIMUM) ? QCM_DATA_HEADER + Data[0] : MAXULONG;
    if (Length > sizeof(Link->Command))
    {
        DPRINT1("qcmodem: broken command %u, %08lx, skipping what is queued\n", Command, Argument);
        return Available;
    }
    if (Length > Available)
        return 0;

    switch (Command)
    {
        case QCM_COMMAND_VERSION:
            QcmSendCommand(Link, QCM_COMMAND_VERSION_OK, Channel, Argument & QCM_FEATURE_KEEP_BUFFERS, NULL, 0, NULL, 0);
            break;

        case QCM_COMMAND_OPEN:
            if (Length > QCM_CHANNEL_HEADER)
            {
                ((PCHAR)Link->Command)[Length - 1] = ANSI_NULL;
                QcmChannelOpened(Link, Channel, (PCSTR)Data);
            }
            break;

        case QCM_COMMAND_CLOSE:
            QcmSendCommand(Link, QCM_COMMAND_CLOSE_OK, Channel, 0, NULL, 0, NULL, 0);
            if (Ours)
                DPRINT1("qcmodem: processor %u closed channel %s\n", Link->Peer->Host, Link->Peer->Channels[Ours - Link->Channels].Name);
            break;

        case QCM_COMMAND_BUFFERS:
            if (Ours)
                QcmBuffersAnnounced(Ours, Data, Argument);
            break;

        case QCM_COMMAND_DONE:
        case QCM_COMMAND_DONE_KEEP:
            Buffer = Ours ? QcmFindBuffer(Ours, Argument) : NULL;
            if (Buffer)
            {
                Buffer->Lent = FALSE;
                Buffer->Known = (Command == QCM_COMMAND_DONE_KEEP);
            }
            break;

        case QCM_COMMAND_ASK_BUFFER:
            if (Ours)
            {
                BOOLEAN Fits = Argument <= QCM_MESSAGE_MAXIMUM;

                if (Fits)
                    QcmOfferBuffer(Link, Ours);
                QcmSendCommand(Link, QCM_COMMAND_ASK_BUFFER_OK, Ours->Local, Fits, NULL, 0, NULL, 0);
            }
            break;

        case QCM_COMMAND_ASK_BUFFER_OK:
            if (Ours && !Argument)
                Ours->BufferAsked = FALSE;
            break;

        case QCM_COMMAND_DATA:
        case QCM_COMMAND_DATA_MORE:
            if (!Ours)
                break;
            if (Command == QCM_COMMAND_DATA)
                Ours->PartLength = 0;
            if (Data[0] > sizeof(Ours->Part) - Ours->PartLength || (Ours->PartLength & 3))
            {
                DPRINT1("qcmodem: message is too long\n");
                Ours->PartLength = 0;
                break;
            }
            RtlCopyMemory((PUCHAR)Ours->Part + Ours->PartLength, Data + 2, Data[0]);
            Ours->PartLength += Data[0];
            if (!Data[1])
            {
                QcmSendCommand(Link, QCM_COMMAND_DONE_KEEP, Ours->Local, Argument, NULL, 0, NULL, 0);
                Link->Peer->Channels[Ours - Link->Channels].Receive(Link, Ours->Part, Ours->PartLength);
            }
            break;

        case QCM_COMMAND_ASK_RING:
            QcmRingDoorbell(Link, Link->Peer->RingChannels);
            break;

        case QCM_COMMAND_VERSION_OK:
        case QCM_COMMAND_OPEN_OK:
        case QCM_COMMAND_CLOSE_OK:
        case QCM_COMMAND_LINE_SIGNALS:
            break;

        default:
            DPRINT1("qcmodem: unknown command %u, %08lx\n", Command, Argument);
            break;
    }
    return ALIGN_UP_BY(Length, 8);
}

static
BOOLEAN
QcmReceive(
    _Inout_ PQCM_LINK Link)
{
    ULONG Tail = Link->Pointers[QCM_POINTER_RECEIVED_TAIL], Head = Link->Pointers[QCM_POINTER_RECEIVED_HEAD];
    ULONG Available, Index, Used, End = Link->FromModemSize / 4;

    if (Tail == Head || Tail >= Link->FromModemSize || Head >= Link->FromModemSize)
        return FALSE;
    KeMemoryBarrier();

    Available = (Head + Link->FromModemSize - Tail) % Link->FromModemSize;
    if (Available < QCM_CHANNEL_HEADER)
        return FALSE;
    for (Index = 0; Index < min(Available, sizeof(Link->Command)) / 4; ++Index)
        Link->Command[Index] = Link->FromModem[(Tail / 4 + Index) % End];
    Used = QcmReceiveCommand(Link, Available);
    if (!Used)
        return FALSE;
    KeMemoryBarrier();
    Link->Pointers[QCM_POINTER_RECEIVED_TAIL] = (Tail + min(Used, Available)) % Link->FromModemSize;
    return TRUE;
}

NTSTATUS
QcmLinkQueue(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Channel,
    _In_reads_bytes_(HeaderLength) const VOID *Header,
    _In_ ULONG HeaderLength,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    ULONG Total = HeaderLength + ALIGN_UP_BY(Length, 4);
    PQCM_CHANNEL Ours = &Link->Channels[Channel];
    PQCM_PACKET Packet;

    ASSERT(Channel < QCM_CHANNEL_COUNT);
    if (Total > QCM_MESSAGE_MAXIMUM)
        return STATUS_INVALID_BUFFER_SIZE;
    Packet = ExAllocatePoolWithTag(NonPagedPool, FIELD_OFFSET(QCM_PACKET, Data) + Total, QCM_TAG);
    if (!Packet)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Packet, FIELD_OFFSET(QCM_PACKET, Data) + Total);
    /* The router wants its packets filled up, the audio services want the exact length */
    Packet->Length = (Channel == QCM_CHANNEL_ROUTER) ? Total : HeaderLength + Length;
    RtlCopyMemory(Packet->Data, Header, HeaderLength);
    RtlCopyMemory((PUCHAR)Packet->Data + HeaderLength, Data, Length);
    if (Ours->LastPacket)
        Ours->LastPacket->Next = Packet;
    else
        Ours->FirstPacket = Packet;
    Ours->LastPacket = Packet;
    return STATUS_SUCCESS;
}

static
VOID
QcmSendPackets(
    _Inout_ PQCM_LINK Link,
    _Inout_ PQCM_CHANNEL Channel)
{
    PQCM_BUFFER Buffer, Best;
    PQCM_PACKET Packet;
    ULONG Index, Sizes[2];

    while ((Packet = Channel->FirstPacket) != NULL && Channel->Remote)
    {
        if (QcmSendSpace(Link) < QCM_DATA_HEADER + Packet->Length + 64)
            return;

        for (Best = NULL, Index = 0; Index < QCM_BUFFER_COUNT; ++Index)
        {
            Buffer = &Channel->Buffers[Index];
            if (Buffer->Known && !Buffer->Lent && Buffer->Size >= Packet->Length && (!Best || Buffer->Size < Best->Size))
                Best = Buffer;
        }
        if (!Best)
        {
            if (!Channel->BufferAsked)
                QcmSendCommand(Link, QCM_COMMAND_ASK_BUFFER, Channel->Local, Packet->Length, NULL, 0, NULL, 0);
            Channel->BufferAsked = TRUE;
            return;
        }

        Best->Lent = TRUE;
        Sizes[0] = Packet->Length;
        Sizes[1] = 0;
        QcmSendCommand(Link, QCM_COMMAND_DATA, Channel->Local, Best->Id, Sizes, sizeof(Sizes), Packet->Data, Packet->Length);
        Channel->FirstPacket = Packet->Next;
        if (!Channel->FirstPacket)
            Channel->LastPacket = NULL;
        ExFreePoolWithTag(Packet, QCM_TAG);
    }
}

static
VOID
QcmReportCrash(
    _Inout_ PQCM_LINK Link)
{
    PQCM_SECTION Section = QcmFindSection(Link, QCM_HOST_COMMON, QCM_HOST_COMMON);
    CHAR Reason[128] = "no reason given";
    PUCHAR Text = NULL;
    ULONG Size = 0, Index;

    if (Section)
        Text = QcmFindItem(Section, Link->Peer->CrashItem, &Size);
    if (Text && Size)
    {
        for (Index = 0; Index < min(Size, sizeof(Reason) - 1); ++Index)
            Reason[Index] = Text[Index];
        Reason[Index] = ANSI_NULL;
    }
    Link->Peer->Failed(Link, Reason);
}

/* An entry of the signal block: 16 bytes of name, then the value */
static
volatile ULONG *
QcmFindSignals(
    _In_ volatile ULONG *Block,
    _In_z_ PCSTR Name)
{
    ULONG Index, Count = min(Block[3] >> 16, QCM_SIGNALS_ENTRIES), Words[4] = { 0 };
    volatile ULONG *Entry = Block + 5;

    ASSERT(strlen(Name) < sizeof(Words));
    RtlCopyMemory(Words, Name, strlen(Name));
    for (Index = 0; Index < Count; ++Index, Entry += 5)
    {
        if (Entry[0] == Words[0] && Entry[1] == Words[1] && Entry[2] == Words[2])
            return Entry + 4;
    }
    return NULL;
}

VOID
QcmLinkSignal(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Signals)
{
    volatile ULONG *Value = QcmFindSignals(Link->SignalsOut, Link->Peer->Signals);

    ASSERT(Value);
    if (!Value)
        return;
    *Value = Signals;
    KeMemoryBarrier();
    QcmRingDoorbell(Link, Link->Peer->RingSignals);
}

static
VOID
QcmReadSignals(
    _Inout_ PQCM_LINK Link)
{
    volatile ULONG *Entry = QcmFindSignals(Link->SignalsIn, "slave-kernel");
    ULONG Value;

    if (Entry && (Value = *Entry) != Link->LastSignals)
    {
        DPRINT("qcmodem: signals %lx -> %lx\n", Link->LastSignals, Value);
        if (Value & ~Link->LastSignals & QCM_SIGNAL_FAILED)
            QcmReportCrash(Link);
        else if ((Value & ~Link->LastSignals & QCM_SIGNAL_POWERS_ITSELF) && Link->Peer->PowersItself)
            Link->Peer->PowersItself(Link);
        Link->LastSignals = Value;
    }
    Entry = QcmFindSignals(Link->SignalsIn, Link->Peer->Signals);
    if (Entry && (Value = *Entry) != Link->LastOwnSignals)
    {
        Link->LastOwnSignals = Value;
        Link->Peer->SignalsChanged(Link, Value);
    }
}

BOOLEAN
QcmLinkPoll(
    _Inout_ PQCM_LINK Link)
{
    ULONG Commands, Index;

    /* Bounded, so that a talkative modem cannot keep the packets from going out */
    for (Commands = 0; Commands < 64 && QcmSendSpace(Link) >= 256 && QcmReceive(Link); ++Commands)
        ;
    if (Commands)
        QcmRingDoorbell(Link, Link->Peer->RingChannels);
    for (Index = 0; Index < QCM_CHANNEL_COUNT; ++Index)
        QcmSendPackets(Link, &Link->Channels[Index]);
    QcmReadSignals(Link);
    return Commands != 0;
}

static
BOOLEAN
QcmLockItems(
    _In_ PQCM_LINK Link)
{
    ULONG Waited;

    for (Waited = 0; Waited < 1000; ++Waited)
    {
        *Link->Lock = QCM_LOCK_OWNER;
        if (*Link->Lock == QCM_LOCK_OWNER)
            return TRUE;
        KeStallExecutionProcessor(10);
    }
    DPRINT1("qcmodem: the shared memory stays locked by %lu\n", *Link->Lock);
    return FALSE;
}

static
VOID
QcmUnlockItems(
    _In_ PQCM_LINK Link)
{
    KeMemoryBarrier();
    *Link->Lock = 0;
}

/* The radio part of the modem firmware of Google phones crashes without this item. Call before the modem starts. */
NTSTATUS
QcmLinkDescribeGoogleBoard(
    _Inout_ PQCM_LINK Link)
{
    PQCM_SECTION Section = QcmFindSection(Link, QCM_HOST_COMMON, QCM_HOST_COMMON);
    volatile QCM_GOOGLE_BOARD *Board;
    ULONG ChipSize = 0;
    PULONG Chip;

    if (!Section)
        return STATUS_NOT_FOUND;
    Chip = QcmFindItem(Section, QCM_ITEM_CHIP_INFO, &ChipSize);
    if (!Chip || ChipSize < QCM_CHIP_WORDS * sizeof(ULONG))
        return STATUS_NOT_FOUND;
    if (!QcmLockItems(Link))
        return STATUS_IO_TIMEOUT;
    Board = QcmCreateItem(Section, QCM_ITEM_GOOGLE_BOARD, sizeof(*Board));
    if (Board)
    {
        Board->Major = (Chip[QCM_CHIP_PLATFORM_VERSION] >> 16) & 0xff;
        Board->Minor = Chip[QCM_CHIP_PLATFORM_VERSION] & 0xff;
        Board->Platform = Chip[QCM_CHIP_PLATFORM];
        Board->Subtype = Chip[QCM_CHIP_PLATFORM_SUBTYPE];
        DPRINT1("qcmodem: board %lu, version %lu.%lu, radio %lu\n", Board->Platform, Board->Major, Board->Minor, Board->Subtype);
    }
    QcmUnlockItems(Link);
    return Board ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

/* Creates this side's items. Call before the modem starts, so that it never sees what an earlier start has left there. */
NTSTATUS
QcmLinkPrepare(
    _Inout_ PQCM_LINK Link)
{
    PQCM_SECTION Section = QcmFindSection(Link, QCM_HOST_LOCAL, Link->Peer->Host);
    ULONG Index;

    if (!Section)
    {
        DPRINT1("qcmodem: no shared memory section\n");
        return STATUS_NOT_FOUND;
    }
    if (!QcmLockItems(Link))
        return STATUS_IO_TIMEOUT;
    Link->Pointers = QcmCreateItem(Section, QCM_ITEM_CHANNEL_POINTERS, 32);
    Link->ToModem = QcmCreateItem(Section, QCM_ITEM_TO_MODEM, QCM_QUEUE_SIZE);
    Link->SignalsOut = QcmCreateItem(Section, Link->Peer->SignalsOutItem, QCM_SIGNALS_SIZE);
    QcmUnlockItems(Link);
    if (!Link->Pointers || !Link->ToModem || !Link->SignalsOut)
    {
        DPRINT1("qcmodem: the shared memory is full or in use\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    for (Index = 0; Index < 4; ++Index)
        Link->Pointers[Index] = 0;
    Link->Head = 0;
    Link->ToModemSize = QCM_QUEUE_SIZE;
    Link->SignalsOut[0] = 0;
    Link->SignalsOut[1] = QCM_SIGNALS_VERSION;
    Link->SignalsOut[2] = QCM_HOST_LOCAL | (Link->Peer->Host << 16);
    Link->SignalsOut[3] = QCM_SIGNALS_ENTRIES | (1 << 16);
    Link->SignalsOut[4] = 0;
    for (Index = 0; Index < 5; ++Index)
        Link->SignalsOut[5 + Index] = 0;
    for (Index = 0; Link->Peer->Signals[Index]; ++Index)
        Link->SignalsOut[5 + Index / 4] |= (ULONG)Link->Peer->Signals[Index] << (8 * (Index % 4));
    KeMemoryBarrier();
    return STATUS_SUCCESS;
}

/* Returns STATUS_DEVICE_NOT_READY until the modem has created its half */
NTSTATUS
QcmLinkOpen(
    _Inout_ PQCM_LINK Link)
{
    PQCM_SECTION Section = QcmFindSection(Link, QCM_HOST_LOCAL, Link->Peer->Host);
    ULONG SignalsSize = 0;

    if (!Section || !Link->Pointers)
        return STATUS_NOT_FOUND;
    Link->FromModem = QcmFindItem(Section, QCM_ITEM_FROM_MODEM, &Link->FromModemSize);
    Link->SignalsIn = QcmFindItem(Section, Link->Peer->SignalsInItem, &SignalsSize);
    if (!Link->FromModem || !Link->SignalsIn || Link->SignalsIn[0] != QCM_SIGNALS_MAGIC)
        return STATUS_DEVICE_NOT_READY;
    if (Link->FromModemSize < QCM_QUEUE_SIZE || (Link->FromModemSize & 7) || SignalsSize < QCM_SIGNALS_SIZE)
    {
        DPRINT1("qcmodem: queue of %lx bytes, signals of %lx bytes\n", Link->FromModemSize, SignalsSize);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    Link->SignalsOut[0] = QCM_SIGNALS_MAGIC;
    KeMemoryBarrier();
    QcmRingDoorbell(Link, Link->Peer->RingSignals);
    QcmSendCommand(Link, QCM_COMMAND_VERSION, QCM_CHANNEL_VERSION, QCM_FEATURE_KEEP_BUFFERS, NULL, 0, NULL, 0);
    return STATUS_SUCCESS;
}

VOID
QcmLinkClose(
    _Inout_ PQCM_LINK Link)
{
    PQCM_PACKET Packet;
    ULONG Index;

    for (Index = 0; Index < QCM_CHANNEL_COUNT; ++Index)
    {
        while ((Packet = Link->Channels[Index].FirstPacket) != NULL)
        {
            Link->Channels[Index].FirstPacket = Packet->Next;
            ExFreePoolWithTag(Packet, QCM_TAG);
        }
        Link->Channels[Index].LastPacket = NULL;
    }
    QcmServicesStop(Link);
}
