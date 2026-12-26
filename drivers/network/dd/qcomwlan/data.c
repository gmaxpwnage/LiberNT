/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Receives and sends frames
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"

/* To the firmware */
#define QCW_DATA_ASK_VERSION        0
#define QCW_DATA_SEND               1
#define QCW_DATA_RECEIVE_RING       2
#define QCW_DATA_AGGREGATION        5
#define QCW_DATA_SEND_BANK          6

/* From the firmware */
#define QCW_DATA_VERSION            0x00
#define QCW_DATA_PEER_MAPPED        0x03
#define QCW_DATA_SENT               0x07
#define QCW_DATA_RECEIVED           0x12

#define QCW_RECEIVED_OFFLOADED      0x20

#define QCW_DATA_RECEIVE_COUNT      1024
#define QCW_DATA_RECEIVE_SIZE       2048
#define QCW_ALL_RECEIVE_FLAGS       0xffff

#define QCW_SEND_HAS_HEADER         0x01
#define QCW_SEND_NOT_ENCRYPTED      0x04
#define QCW_SEND_FORMAT_SHIFT       5
#define QCW_SEND_NATIVE             1
#define QCW_SEND_PRIORITY_SHIFT     6
#define QCW_SEND_NO_PRIORITY        16
#define QCW_SEND_NO_INSPECTION      0x0800
#define QCW_SEND_ANY_PEER           0xffff
/* What the firmware sorts frames by: all headers up to the first bytes of the IP header */
#define QCW_SEND_PREVIEW            52

/* What the radio writes in front of a received frame. The numbers are offsets in bytes. */
#define QCW_FRAME_ATTENTION         4
#define QCW_FRAME_FRAGMENTS         8
#define QCW_FRAME_MPDU_START        16
#define QCW_FRAME_MSDU_START        28
#define QCW_FRAME_MSDU_END          48
#define QCW_FRAME_MPDU_END          104
#define QCW_FRAME_PPDU_START        108
#define QCW_FRAME_PPDU_END          148
#define QCW_FRAME_HEADER            296
#define QCW_FRAME_PAYLOAD           360

#define QCW_ATTENTION_BAD           0x78000000  /* length, integrity, decryption or checksum */
#define QCW_ATTENTION_DONE          0x80000000
#define QCW_MSDU_END_FLAGS          (QCW_FRAME_MSDU_END + 16)
#define QCW_MSDU_FIRST              0x00004000
#define QCW_MPDU_CIPHER_SHIFT       28
#define QCW_MPDU_NOT_ENCRYPTED      7

#pragma pack(push, 1)
typedef struct _QCW_DATA_RING
{
    UCHAR Kind;
    UCHAR Rings;
    USHORT Reserved;
    ULONG64 IndexPhysical;
    ULONG64 RingPhysical;
    USHORT Count;
    USHORT BufferSize;
    USHORT Flags;
    USHORT FirstIndex;
    /* In units of four bytes */
    USHORT HeaderOffset;
    USHORT PayloadOffset;
    USHORT PpduStartOffset;
    USHORT PpduEndOffset;
    USHORT MpduStartOffset;
    USHORT MpduEndOffset;
    USHORT MsduStartOffset;
    USHORT MsduEndOffset;
    USHORT AttentionOffset;
    USHORT FragmentsOffset;
} QCW_DATA_RING;
C_ASSERT(sizeof(QCW_DATA_RING) == 48);

typedef struct _QCW_DATA_BANK
{
    UCHAR Kind;
    UCHAR Flags;
    UCHAR Banks;
    UCHAR EntrySize;
    ULONG64 Physical[4];
    struct
    {
        USHORT First;
        USHORT Last;
    } Entries[4];
    ULONG QueuePhysical;
    USHORT QueuePeers;
    USHORT QueueFlows;
    UCHAR QueueRecordSize;
    UCHAR QueueRecordMultiplier;
    USHORT Reserved;
} QCW_DATA_BANK;
C_ASSERT(sizeof(QCW_DATA_BANK) == 64);

/* Where the pieces of a frame to send are */
typedef struct _QCW_SEND_ENTRY
{
    ULONG Segmentation[5];
    USHORT Identification;
    UCHAR Flags;
    UCHAR Reserved;
    struct
    {
        ULONG PhysicalLow;
        USHORT PhysicalHigh;
        USHORT Length;
    } Pieces[6];
} QCW_SEND_ENTRY;
C_ASSERT(sizeof(QCW_SEND_ENTRY) == 72);

typedef struct _QCW_DATA_SEND_MESSAGE
{
    UCHAR Kind;
    UCHAR Flags;
    USHORT MoreFlags;
    USHORT Length;
    USHORT Entry;
    ULONG64 EntryPhysical;
    ULONG Peer;
    UCHAR Preview[QCW_SEND_PREVIEW];
} QCW_DATA_SEND_MESSAGE;
C_ASSERT(FIELD_OFFSET(QCW_DATA_SEND_MESSAGE, Preview) == 20);

typedef struct _QCW_DATA_SENT_MESSAGE
{
    UCHAR Kind;
    UCHAR Status;
    UCHAR Count;
    UCHAR Flags;
    USHORT Entries[ANYSIZE_ARRAY];
} QCW_DATA_SENT_MESSAGE;

typedef struct _QCW_DATA_PEER
{
    UCHAR Kind;
    UCHAR Interface;
    USHORT Peer;
    UCHAR Address[6];
} QCW_DATA_PEER;

typedef struct _QCW_DATA_ARRIVED
{
    UCHAR Kind;
    UCHAR Flags;
    USHORT Peer;
    UCHAR Interface;
    UCHAR Reserved;
    USHORT Count;
} QCW_DATA_ARRIVED;

typedef struct _QCW_DATA_ARRIVED_ENTRY
{
    ULONG64 Physical;
    USHORT Length;
    UCHAR Flags;
    UCHAR Reserved;
} QCW_DATA_ARRIVED_ENTRY;
#pragma pack(pop)

/* All memory of this file is one block */
typedef struct _QCW_DATA_MEMORY
{
    volatile ULONG Index;
    ULONG Reserved[1023];
    volatile ULONG64 Ring[QCW_DATA_RECEIVE_COUNT];
    QCW_SEND_ENTRY SendEntries[QCW_SEND_BUFFER_COUNT];
    DECLSPEC_ALIGN(2048) UCHAR SendBuffers[QCW_SEND_BUFFER_COUNT][QCW_SEND_BUFFER_SIZE];
    UCHAR ReceiveBuffers[QCW_DATA_RECEIVE_COUNT][QCW_DATA_RECEIVE_SIZE];
} QCW_DATA_MEMORY, *PQCW_DATA_MEMORY;

/* Gives a receive buffer to the radio. One entry of the ring always stays free. */
static
VOID
QcwDataOfferBuffer(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Buffer)
{
    PQCW_DATA_MEMORY Memory = (PQCW_DATA_MEMORY)Device->DataMemory.Address;
    ULONG Index = Memory->Index;

    *(volatile ULONG *)(Memory->ReceiveBuffers[Buffer] + QCW_FRAME_ATTENTION) = 0;
    Memory->Ring[Index] = Device->DataMemory.Physical + FIELD_OFFSET(QCW_DATA_MEMORY, ReceiveBuffers) + (ULONG64)Buffer * QCW_DATA_RECEIVE_SIZE;
    KeMemoryBarrier();
    Memory->Index = (Index + 1) & (QCW_DATA_RECEIVE_COUNT - 1);
}

NTSTATUS
QcwDataStart(
    _Inout_ PQCW_DEVICE Device)
{
    ULONG Message = QCW_DATA_ASK_VERSION, Buffer, Entry;

    if (!Device->DataMemory.Address && !QcwAllocateMemory(Device, sizeof(QCW_DATA_MEMORY), &Device->DataMemory))
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Device->DataMemory.Address, FIELD_OFFSET(QCW_DATA_MEMORY, SendBuffers));
    for (Buffer = 0; Buffer < QCW_DATA_RECEIVE_COUNT - 1; ++Buffer)
        QcwDataOfferBuffer(Device, Buffer);
    RtlZeroMemory(Device->SendUsed, sizeof(Device->SendUsed));
    for (Entry = 0; Entry < QCW_SEND_BUFFER_COUNT; ++Entry)
        Device->SendFree[Entry] = (USHORT)Entry;
    Device->SendFreeCount = QCW_SEND_BUFFER_COUNT;
    return QcwServiceSend(Device, Device->DataEndpoint, &Message, sizeof(Message));
}

VOID
QcwDataStop(
    _Inout_ PQCW_DEVICE Device)
{
    if (Device->DataMemory.Address)
        QcwFreeMemory(Device, &Device->DataMemory);
    RtlZeroMemory(&Device->DataMemory, sizeof(Device->DataMemory));
    Device->SendFreeCount = 0;
}

PUCHAR
QcwDataReserve(
    _Inout_ PQCW_DEVICE Device,
    _Out_ PULONG Entry,
    _Out_ PULONG64 Physical)
{
    PQCW_DATA_MEMORY Memory = (PQCW_DATA_MEMORY)Device->DataMemory.Address;

    *Entry = 0;
    *Physical = 0;
    if (!Device->SendFreeCount)
        return NULL;
    *Entry = Device->SendFree[--Device->SendFreeCount];
    ASSERT(!Device->SendUsed[*Entry]);
    Device->SendUsed[*Entry] = TRUE;
    *Physical = Device->DataMemory.Physical + FIELD_OFFSET(QCW_DATA_MEMORY, SendBuffers) + (ULONG64)*Entry * QCW_SEND_BUFFER_SIZE;
    return Memory->SendBuffers[*Entry];
}

/* The firmware can name an entry that was never given to it */
VOID
QcwDataRelease(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Entry)
{
    if (Entry >= QCW_SEND_BUFFER_COUNT || !Device->SendUsed[Entry])
        return;
    Device->SendUsed[Entry] = FALSE;
    Device->SendFree[Device->SendFreeCount++] = (USHORT)Entry;
    QcwLinkFrameSent(Device, Entry);
}

NTSTATUS
QcwDataSend(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Entry,
    _In_ ULONG Length,
    _In_ BOOLEAN Encrypt)
{
    PQCW_DATA_MEMORY Memory = (PQCW_DATA_MEMORY)Device->DataMemory.Address;
    QCW_SEND_ENTRY *Place = &Memory->SendEntries[Entry];
    QCW_DATA_SEND_MESSAGE Message = { 0 };
    NTSTATUS Status;

    ASSERT(Device->SendUsed[Entry] && Length <= QCW_SEND_BUFFER_SIZE);
    RtlZeroMemory(Place, sizeof(*Place));
    Place->Pieces[0].PhysicalLow = (ULONG)(Device->DataMemory.Physical + FIELD_OFFSET(QCW_DATA_MEMORY, SendBuffers) + Entry * QCW_SEND_BUFFER_SIZE);
    Place->Pieces[0].PhysicalHigh = (USHORT)((Device->DataMemory.Physical + FIELD_OFFSET(QCW_DATA_MEMORY, SendBuffers) + Entry * QCW_SEND_BUFFER_SIZE) >> 32);
    Place->Pieces[0].Length = (USHORT)Length;

    Message.Kind = QCW_DATA_SEND;
    Message.Flags = QCW_SEND_HAS_HEADER | (QCW_SEND_NATIVE << QCW_SEND_FORMAT_SHIFT) | (Encrypt ? 0 : QCW_SEND_NOT_ENCRYPTED);
    Message.MoreFlags = QCW_SEND_NO_INSPECTION | ((Device->Link.Abilities.Priorities ? 0 : QCW_SEND_NO_PRIORITY) << QCW_SEND_PRIORITY_SHIFT);
    Message.Length = (USHORT)Length;
    Message.Entry = (USHORT)Entry;
    Message.EntryPhysical = Device->DataMemory.Physical + FIELD_OFFSET(QCW_DATA_MEMORY, SendEntries) + Entry * sizeof(*Place);
    Message.Peer = QCW_SEND_ANY_PEER;
    RtlCopyMemory(Message.Preview, Memory->SendBuffers[Entry], min(Length, QCW_SEND_PREVIEW));
    Status = QcwServiceSend(Device, Device->DataEndpoint, &Message, sizeof(Message));
    if (!NT_SUCCESS(Status))
        QcwDataRelease(Device, Entry);
    return Status;
}

static
VOID
QcwDataSent(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const QCW_DATA_SENT_MESSAGE *Message = (const QCW_DATA_SENT_MESSAGE *)Data;
    ULONG Index;

    if (Message->Count > (Length - FIELD_OFFSET(QCW_DATA_SENT_MESSAGE, Entries)) / sizeof(Message->Entries[0]))
        return;
    for (Index = 0; Index < Message->Count; ++Index)
        QcwDataRelease(Device, Message->Entries[Index]);
}

static
NTSTATUS
QcwDataConfigure(
    _Inout_ PQCW_DEVICE Device)
{
    /* The firmware's own defaults: 64 frames in an aggregate, 3 packets in a frame */
    static const UCHAR Aggregation[4] = { QCW_DATA_AGGREGATION, 64, 3, 0 };
    PQCW_DATA_MEMORY Memory = (PQCW_DATA_MEMORY)Device->DataMemory.Address;
    QCW_DATA_BANK Bank = { 0 };
    QCW_DATA_RING Ring = { 0 };
    NTSTATUS Status;

    Bank.Kind = QCW_DATA_SEND_BANK;
    Bank.Banks = 1;
    Bank.EntrySize = sizeof(QCW_SEND_ENTRY);
    Bank.Physical[0] = Device->DataMemory.Physical + FIELD_OFFSET(QCW_DATA_MEMORY, SendEntries);
    Bank.Entries[0].Last = QCW_SEND_BUFFER_COUNT - 1;
    Bank.QueueRecordSize = 1;
    Status = QcwServiceSend(Device, Device->DataEndpoint, &Bank, sizeof(Bank));
    if (!NT_SUCCESS(Status))
        return Status;

    Ring.Kind = QCW_DATA_RECEIVE_RING;
    Ring.Rings = 1;
    Ring.IndexPhysical = Device->DataMemory.Physical + FIELD_OFFSET(QCW_DATA_MEMORY, Index);
    Ring.RingPhysical = Device->DataMemory.Physical + FIELD_OFFSET(QCW_DATA_MEMORY, Ring);
    Ring.Count = QCW_DATA_RECEIVE_COUNT;
    Ring.BufferSize = QCW_DATA_RECEIVE_SIZE;
    Ring.Flags = QCW_ALL_RECEIVE_FLAGS;
    Ring.FirstIndex = (USHORT)Memory->Index;
    Ring.HeaderOffset = QCW_FRAME_HEADER / 4;
    Ring.PayloadOffset = QCW_FRAME_PAYLOAD / 4;
    Ring.PpduStartOffset = QCW_FRAME_PPDU_START / 4;
    Ring.PpduEndOffset = QCW_FRAME_PPDU_END / 4;
    Ring.MpduStartOffset = QCW_FRAME_MPDU_START / 4;
    Ring.MpduEndOffset = QCW_FRAME_MPDU_END / 4;
    Ring.MsduStartOffset = QCW_FRAME_MSDU_START / 4;
    Ring.MsduEndOffset = QCW_FRAME_MSDU_END / 4;
    Ring.AttentionOffset = QCW_FRAME_ATTENTION / 4;
    Ring.FragmentsOffset = QCW_FRAME_FRAGMENTS / 4;
    Status = QcwServiceSend(Device, Device->DataEndpoint, &Ring, sizeof(Ring));
    if (!NT_SUCCESS(Status))
        return Status;
    return QcwServiceSend(Device, Device->DataEndpoint, Aggregation, sizeof(Aggregation));
}

static
VOID
QcwDataArrived(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PQCW_DATA_MEMORY Memory = (PQCW_DATA_MEMORY)Device->DataMemory.Address;
    ULONG64 Base = Device->DataMemory.Physical + FIELD_OFFSET(QCW_DATA_MEMORY, ReceiveBuffers);
    const QCW_DATA_ARRIVED *Message = (const QCW_DATA_ARRIVED *)Data;
    const QCW_DATA_ARRIVED_ENTRY *Entry = (const QCW_DATA_ARRIVED_ENTRY *)(Message + 1);
    ULONG Index, Buffer, Attention;

    if (Length < sizeof(*Message) || Message->Count > (Length - sizeof(*Message)) / sizeof(*Entry))
        return;
    for (Index = 0; Index < Message->Count; ++Index, ++Entry)
    {
        if (Entry->Physical < Base || Entry->Physical - Base >= sizeof(Memory->ReceiveBuffers) || ((Entry->Physical - Base) % QCW_DATA_RECEIVE_SIZE))
        {
            QcwFail(Device, "a frame arrived in unknown memory");
            return;
        }
        Buffer = (ULONG)((Entry->Physical - Base) / QCW_DATA_RECEIVE_SIZE);
        Attention = *(volatile ULONG *)(Memory->ReceiveBuffers[Buffer] + QCW_FRAME_ATTENTION);
        if ((Attention & QCW_ATTENTION_DONE) && !(Attention & QCW_ATTENTION_BAD) && !(Message->Flags & QCW_RECEIVED_OFFLOADED) &&
            Entry->Length <= QCW_DATA_RECEIVE_SIZE - QCW_FRAME_PAYLOAD)
        {
            if (*(volatile ULONG *)(Memory->ReceiveBuffers[Buffer] + QCW_MSDU_END_FLAGS) & QCW_MSDU_FIRST)
            {
                Device->ReceiveEncrypted = (*(volatile ULONG *)(Memory->ReceiveBuffers[Buffer] + QCW_FRAME_MPDU_START) >> QCW_MPDU_CIPHER_SHIFT) !=
                                           QCW_MPDU_NOT_ENCRYPTED;
            }
            QcwDataFrame(Device, Device->ReceiveEncrypted, Memory->ReceiveBuffers[Buffer] + QCW_FRAME_PAYLOAD, Entry->Length);
        }
        QcwDataOfferBuffer(Device, Buffer);
    }
}

VOID
QcwDataMessage(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    if (Length < 4 || !Device->DataMemory.Address)
        return;
    switch (Data[0])
    {
        case QCW_DATA_VERSION:
            if (Device->State != QcwStartingData)
                break;
            DPRINT1("qcomwlan: data interface %u.%u\n", Data[2], Data[1]);
            if ((Data[2] != 2 && Data[2] != 3) || !NT_SUCCESS(QcwDataConfigure(Device)))
            {
                QcwFail(Device, "the data interface did not start");
                break;
            }
            Device->State = QcwReady;
            QcwStateChanged(Device);
            break;

        case QCW_DATA_PEER_MAPPED:
            if (Length >= sizeof(QCW_DATA_PEER))
                QcwLinkPeerMapped(Device, ((const QCW_DATA_PEER *)Data)->Address);
            break;

        case QCW_DATA_SENT:
            QcwDataSent(Device, Data, Length);
            break;

        case QCW_DATA_RECEIVED:
            QcwDataArrived(Device, Data, Length);
            break;

        default:
            DPRINT("qcomwlan: data message %x, %lu bytes\n", Data[0], Length);
            break;
    }
}
