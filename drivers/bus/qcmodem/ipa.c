/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Packet engine between this processor and the modem (IPA 3.5.1 with GSI rings)
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

/* Engine registers */
#define IPA_ROUTE                   0x048
#define IPA_LOCAL_MEMORY            0x054
#define IPA_BUS_WRITES              0x074
#define IPA_BUS_READS               0x078
#define IPA_HASH_FLUSH              0x090
#define IPA_COMPATIBILITY           0x1d0
#define IPA_CONTEXTS_BASE           0x1e8
#define IPA_COUNTERS                0x1f0
#define IPA_IDLE                    0x220
#define IPA_SOURCE_LIMITS(Type, Pair) (0x400 + 0x20 * (Type) + 4 * (Pair))
#define IPA_TARGET_LIMITS(Type, Pair) (0x500 + 0x20 * (Type) + 4 * (Pair))
#define IPA_END(End, Register)      (0x800 + 0x70 * (End) + (Register))
#define IPA_LOCAL                   0x7000

#define IPA_END_CONTROL             0x00
#define IPA_END_CONFIG              0x08
#define IPA_END_NAT                 0x0c
#define IPA_END_HEADER              0x10
#define IPA_END_HEADER_MORE         0x14
#define IPA_END_METADATA_MASK       0x18
#define IPA_END_MODE                0x20
#define IPA_END_AGGREGATION         0x24
#define IPA_END_BLOCK               0x2c
#define IPA_END_BLOCK_TIMER         0x30
#define IPA_END_SPLIT               0x34
#define IPA_END_RESOURCES           0x38
#define IPA_END_SEQUENCE            0x3c
#define IPA_END_STATUS              0x40
#define IPA_END_HASH                0x5c
#define IPA_HASH_FIELDS             0x007f007f

/* Ring registers of this processor */
#define GSI_CHANNEL(Id, Register)   (0x1c000 + 0x80 * (Id) + (Register))
#define GSI_EVENTS(Id, Register)    (0x1d000 + 0x80 * (Id) + (Register))
#define GSI_CHANNEL_BELL(Id)        (0x1e000 + 8 * (Id))
#define GSI_EVENTS_BELL(Id)         (0x1e100 + 8 * (Id))
#define GSI_STATUS                  0x1f000
#define GSI_CHANNEL_COMMAND         0x1f008
#define GSI_EVENTS_COMMAND          0x1f010
#define GSI_CAUSE                   0x1f080
#define GSI_CAUSE_MASK              0x1f088
#define GSI_CHANNEL_MASK            0x1f098
#define GSI_EVENTS_MASK             0x1f09c
#define GSI_TRANSFER_CAUSE          0x1f0b0
#define GSI_TRANSFER_MASK           0x1f0b8
#define GSI_TRANSFER_CLEAR          0x1f0c0
#define GSI_GLOBAL_CAUSE            0x1f100
#define GSI_GLOBAL_ENABLE           0x1f108
#define GSI_GLOBAL_CLEAR            0x1f110
#define GSI_GENERAL_CAUSE           0x1f118
#define GSI_GENERAL_ENABLE          0x1f120
#define GSI_GENERAL_CLEAR           0x1f128
#define GSI_INTERRUPT_KIND          0x1f180
#define GSI_ERROR                   0x1f200
#define GSI_ERROR_CLEAR             0x1f210
#define GSI_OTHER_CHANNEL_MASK      0xc020
#define GSI_OTHER_EVENTS_MASK       0xc024

#define GSI_CAUSE_GLOBAL            0x04
#define GSI_CAUSE_TRANSFER          0x08
#define GSI_CAUSE_GENERAL           0x40

#define GSI_CONTEXT_0               0x00
#define GSI_CONTEXT_1               0x04
#define GSI_CONTEXT_2               0x08
#define GSI_CONTEXT_3               0x0c
#define GSI_EVENTS_POSITION         0x10
#define GSI_EVENTS_MODERATION       0x20
#define GSI_EVENTS_REST             0x24
#define GSI_CHANNEL_PRIORITY        0x5c
#define GSI_CHANNEL_SCRATCH         0x60

#define GSI_KIND_GPI                2
#define GSI_STATE(Value)            (((Value) >> 20) & 0xf)
#define GSI_STATE_NONE              0
#define GSI_STATE_ALLOCATED         1
#define GSI_STATE_STARTED           2
#define GSI_COMMAND_ALLOCATE        0
#define GSI_COMMAND_START           1
#define GSI_COMMAND_SHIFT           24

/* Transfer elements: address, length or command, then flags */
#define GSI_ELEMENT                 16
#define GSI_CHAIN                   0x00000001
#define GSI_INTERRUPT_AT_END        0x00000200
#define GSI_KIND_TRANSFER           0x00020000
#define GSI_KIND_COMMAND            0x00030000

/* Commands of the engine */
#define IPA_COMMAND_FILTER_4        3
#define IPA_COMMAND_FILTER_6        4
#define IPA_COMMAND_ROUTE_4         7
#define IPA_COMMAND_ROUTE_6         8
#define IPA_COMMAND_HEADERS         9
#define IPA_COMMAND_COPY            19
#define IPA_COMMAND_SIZE            32

/* Places in the engine's memory. Two guard words come before most of them. */
#define IPA_TABLE_SIZE              0x78
#define IPA_TABLE_SLOTS             (IPA_TABLE_SIZE / 8)
#define IPA_GUARD                   0xdeadbeef

#define IPA_FILTER_ENDS             ((1UL << 2) | (1UL << 3) | (1UL << 6))
#define IPA_FILTER_COUNT            3
#define IPA_FILTER_SLOT_SEND        1           /* After the map comes the first of these ends */

/* Our rules, behind the empty tables. A list starts at a multiple of 128. */
#define IPA_RULES_OFFSET            0x100
#define IPA_RULES_SPACING           0x80

#ifndef IPA_REPORT
#define IPA_REPORT(Data, Length)
#endif

#define IPA_BUFFER_SIZE             0x2000
#define IPA_COMMAND_TIMEOUT         200         /* Milliseconds */

typedef struct _IPA_PIPE_SETUP
{
    UCHAR Channel;
    UCHAR End;
    BOOLEAN ToEngine;
    UCHAR Queue;                                /* Elements the engine fetches ahead */
    USHORT Count;
    USHORT BufferSize;
    ULONG Header;
    ULONG HeaderMore;
    ULONG MetadataMask;
    ULONG Mode;
    ULONG Aggregation;
    ULONG Sequence;
    ULONG Status;
} IPA_PIPE_SETUP;

/* A packet starts with four bytes: padding, network, length including the padding */
#define IPA_HEADER_SIZE             4
#define IPA_HEADER_PADDING          0x3f
#define IPA_HEADER_COMMAND          0x80

static const IPA_PIPE_SETUP IpaPipes[IpaPipeCount] =
{
    /* Commands. What is left of them goes to the status pipe. */
    { 4, 5, TRUE, 20, 64, IPA_COMMAND_SIZE, 0, 0, 0, 3 | (9 << 4), 0, 0, 0 },
    /* Reports, and packets no rule matches */
    { 5, 9, FALSE, 8, 16, IPA_BUFFER_SIZE, 0, 2 << 10, 0, 0, 1 | (4 << 2) | (6 << 5) | (1 << 10), 0, 1 },
    /* To the modem, whose end 12 gets the status */
    { 3, IPA_END_TO_MODEM, TRUE, 16, 256, 0x800, IPA_HEADER_SIZE | (1 << 6), 1, 0, 0, 0, 0x0804, 1 | (12 << 1) },
    /* From the modem: the network number is byte 1 of the header, the length starts at byte 2 */
    { 6, IPA_END_FROM_MODEM, FALSE, 8, 128, IPA_BUFFER_SIZE, IPA_HEADER_SIZE | (1 << 6) | (1 << 7) | (1 << 19) | (2 << 20), 1 | 2 | 8, 0xff000000,
      0, 1 | (4 << 2) | (6 << 5) | (1 << 10) | (1 << 21), 0, 0 },
};

const IPA_LAYOUT IpaLayout =
{
    { 0x0288, 0x0388 }, { 0x0308, 0x0408 }, { 0x0488, 0x0588 }, { 0x0508, 0x0608 },
    0x0688, 0x0140, 0x07d0, 0x0200, 0x09d0, 0x0200, 0x0bd8, 0x1024, 8
};

static
ULONG
IpaRead(
    _In_ PUCHAR Base,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Base + Offset));
}

static
VOID
IpaWrite(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Base + Offset), Value);
}

static
ULONG
IpaLimits(
    _In_ const UCHAR *Pair)
{
    return Pair[0] | (Pair[1] << 8) | (Pair[2] << 16) | ((ULONG)Pair[3] << 24);
}

/* Smallest and largest share of each group, two groups to a register */
static
VOID
IpaShareResources(
    _In_ PIPA_DEVICE Ipa)
{
    static const UCHAR Source[5][8] =
    {
        { 1, 63, 1, 63, 0, 0, 1, 63 },
        { 10, 10, 10, 10, 0, 0, 8, 8 },
        { 12, 12, 14, 14, 0, 0, 8, 8 },
        { 0, 63, 0, 63, 0, 63, 0, 63 },
        { 14, 14, 20, 20, 0, 0, 14, 14 },
    };
    static const UCHAR Target[2][8] =
    {
        { 4, 4, 4, 4, 3, 3, 0, 0 },
        { 2, 63, 1, 63, 1, 2, 0, 0 },
    };
    ULONG Type, Pair;

    for (Type = 0; Type < RTL_NUMBER_OF(Source); ++Type)
    {
        for (Pair = 0; Pair < 2; ++Pair)
            IpaWrite(Ipa->Registers, IPA_SOURCE_LIMITS(Type, Pair), IpaLimits(&Source[Type][4 * Pair]));
    }
    for (Type = 0; Type < RTL_NUMBER_OF(Target); ++Type)
    {
        for (Pair = 0; Pair < 2; ++Pair)
            IpaWrite(Ipa->Registers, IPA_TARGET_LIMITS(Type, Pair), IpaLimits(&Target[Type][4 * Pair]));
    }
}

/* Divides the shared memory: rings first, because they must start at a multiple of their size */
static
NTSTATUS
IpaDivideMemory(
    _Inout_ PIPA_DEVICE Ipa)
{
    ULONG Physical = (ULONG)Ipa->SharedPhysical, Offset = 0, Size, Pipe;
    PIPA_CHANNEL Channel;

    if (Ipa->SharedPhysical + IPA_SHARED_SIZE > 0x100000000ULL || (Physical & (PAGE_SIZE - 1)))
        return STATUS_INVALID_PARAMETER;
    QcmClear(Ipa->Shared, IPA_SHARED_SIZE);
    RtlZeroMemory(Ipa->Channels, sizeof(Ipa->Channels));

    for (Pipe = 0; Pipe < IpaPipeCount; ++Pipe)
    {
        Channel = &Ipa->Channels[Pipe];
        Size = IpaPipes[Pipe].Count * GSI_ELEMENT;
        ASSERT(!(Size & (Size - 1)));
        ASSERT(Size <= PAGE_SIZE);
        Channel->Transfers = Ipa->Shared + Offset;
        Channel->TransfersPhysical = Physical + Offset;
        Offset += PAGE_SIZE;
        Channel->Events = Ipa->Shared + Offset;
        Channel->EventsPhysical = Physical + Offset;
        Offset += PAGE_SIZE;
    }
    Ipa->Zeros = Offset;
    Offset += 2 * PAGE_SIZE;
    Ipa->Tables = Offset;
    Offset += PAGE_SIZE;
    for (Pipe = 0; Pipe < IpaPipeCount; ++Pipe)
    {
        Channel = &Ipa->Channels[Pipe];
        Channel->Buffers = Ipa->Shared + Offset;
        Channel->BuffersPhysical = Physical + Offset;
        Offset = ALIGN_UP_BY(Offset + IpaPipes[Pipe].Count * IpaPipes[Pipe].BufferSize, PAGE_SIZE);
    }
    ASSERT(Offset <= IPA_SHARED_SIZE);
    return (Offset <= IPA_SHARED_SIZE) ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
}

NTSTATUS
IpaConfigure(
    _Inout_ PIPA_DEVICE Ipa)
{
    static const USHORT Guards[] = { 0x288, 0x308, 0x388, 0x408, 0x488, 0x508, 0x588, 0x608, 0x688, 0x7d0 };
    ULONG Index, Value = IpaRead(Ipa->Registers, IPA_LOCAL_MEMORY);
    NTSTATUS Status;

    /* Size and start, in units of 8 bytes */
    if (Value != 0x400)
    {
        DPRINT1("qcmodem: the packet engine describes its memory as %08lx\n", Value);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    Status = IpaDivideMemory(Ipa);
    if (!NT_SUCCESS(Status))
        return Status;

    IpaWrite(Ipa->Registers, IPA_COMPATIBILITY, 0x3b);
    IpaWrite(Ipa->Registers, IPA_BUS_WRITES, 8 | (4 << 4));
    IpaWrite(Ipa->Registers, IPA_BUS_READS, 8 | (12 << 4));
    IpaWrite(Ipa->Registers, IPA_COUNTERS, 15 << 4);
    IpaWrite(Ipa->Registers, IPA_IDLE, 256);
    for (Index = 0; Index < RTL_NUMBER_OF(Guards); ++Index)
    {
        IpaWrite(Ipa->Registers, IPA_LOCAL + Guards[Index] - 4, IPA_GUARD);
        IpaWrite(Ipa->Registers, IPA_LOCAL + Guards[Index] - 8, IPA_GUARD);
    }
    IpaWrite(Ipa->Registers, IPA_LOCAL + 0x1c00 - 4, IPA_GUARD);
    for (Index = 0; Index < IPA_TABLE_SLOTS; ++Index)
    {
        Value = IpaRead(Ipa->Registers, IPA_END(Index, IPA_END_HASH));
        IpaWrite(Ipa->Registers, IPA_END(Index, IPA_END_HASH), Value & ~IPA_HASH_FIELDS);
    }
    IpaShareResources(Ipa);
    return STATUS_SUCCESS;
}

static
NTSTATUS
IpaRingCommand(
    _In_ PIPA_DEVICE Ipa,
    _In_ ULONG Register,
    _In_ ULONG Context,
    _In_ ULONG Id,
    _In_ ULONG Command,
    _In_ ULONG Expected)
{
    ULONG Waited, State = 0;

    IpaWrite(Ipa->Rings, Register, Id | (Command << GSI_COMMAND_SHIFT));
    for (Waited = 0; Waited < 5000; ++Waited)
    {
        State = GSI_STATE(IpaRead(Ipa->Rings, Context));
        if (State == Expected)
            return STATUS_SUCCESS;
        KeStallExecutionProcessor(10);
    }
    DPRINT1("qcmodem: packet ring %lu, command %lu: state %lu instead of %lu, error %08lx\n", Id, Command, State, Expected,
            IpaRead(Ipa->Rings, GSI_ERROR));
    return STATUS_IO_TIMEOUT;
}

static
NTSTATUS
IpaOpenChannel(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Pipe)
{
    const IPA_PIPE_SETUP *Setup = &IpaPipes[Pipe];
    PIPA_CHANNEL Channel = &Ipa->Channels[Pipe];
    PUCHAR Rings = Ipa->Rings;
    ULONG Size = Setup->Count * GSI_ELEMENT, Id = Setup->Channel, Value;
    NTSTATUS Status;

    if (GSI_STATE(IpaRead(Rings, GSI_EVENTS(Pipe, GSI_CONTEXT_0))) != GSI_STATE_NONE ||
        GSI_STATE(IpaRead(Rings, GSI_CHANNEL(Id, GSI_CONTEXT_0))) != GSI_STATE_NONE)
    {
        DPRINT1("qcmodem: packet ring %lu is in use\n", Id);
        return STATUS_DEVICE_BUSY;
    }

    Status = IpaRingCommand(Ipa, GSI_EVENTS_COMMAND, GSI_EVENTS(Pipe, GSI_CONTEXT_0), Pipe, GSI_COMMAND_ALLOCATE, GSI_STATE_ALLOCATED);
    if (!NT_SUCCESS(Status))
        return Status;
    IpaWrite(Rings, GSI_EVENTS(Pipe, GSI_CONTEXT_0), GSI_KIND_GPI | (1 << 16) | (GSI_ELEMENT << 24));
    IpaWrite(Rings, GSI_EVENTS(Pipe, GSI_CONTEXT_1), Size);
    IpaWrite(Rings, GSI_EVENTS(Pipe, GSI_CONTEXT_2), Channel->EventsPhysical);
    IpaWrite(Rings, GSI_EVENTS(Pipe, GSI_CONTEXT_3), 0);
    /* One interrupt per event, at most one a millisecond */
    IpaWrite(Rings, GSI_EVENTS(Pipe, GSI_EVENTS_MODERATION), 32 | (1 << 16));
    for (Value = 0; Value < 5; ++Value)
        IpaWrite(Rings, GSI_EVENTS(Pipe, GSI_EVENTS_REST + 4 * Value), 0);
    IpaWrite(Rings, GSI_EVENTS_BELL(Pipe), Channel->EventsPhysical + Size - GSI_ELEMENT);

    Status = IpaRingCommand(Ipa, GSI_CHANNEL_COMMAND, GSI_CHANNEL(Id, GSI_CONTEXT_0), Id, GSI_COMMAND_ALLOCATE, GSI_STATE_ALLOCATED);
    if (!NT_SUCCESS(Status))
        return Status;
    IpaWrite(Rings, GSI_CHANNEL(Id, GSI_CONTEXT_0),
             GSI_KIND_GPI | (Setup->ToEngine ? 1 << 3 : 0) | (Pipe << 14) | (GSI_ELEMENT << 24));
    IpaWrite(Rings, GSI_CHANNEL(Id, GSI_CONTEXT_1), Size);
    IpaWrite(Rings, GSI_CHANNEL(Id, GSI_CONTEXT_2), Channel->TransfersPhysical);
    IpaWrite(Rings, GSI_CHANNEL(Id, GSI_CONTEXT_3), 0);
    IpaWrite(Rings, GSI_CHANNEL(Id, GSI_CHANNEL_PRIORITY), (1 << 9) | (Pipe == IpaPipeCommand ? 0xf : 0));
    IpaWrite(Rings, GSI_CHANNEL(Id, GSI_CHANNEL_SCRATCH), 0);
    IpaWrite(Rings, GSI_CHANNEL(Id, GSI_CHANNEL_SCRATCH + 4), 0);
    IpaWrite(Rings, GSI_CHANNEL(Id, GSI_CHANNEL_SCRATCH + 8), (ULONG)Setup->Queue * GSI_ELEMENT << 16);
    Value = IpaRead(Rings, GSI_CHANNEL(Id, GSI_CHANNEL_SCRATCH + 12)) & 0xffff;
    IpaWrite(Rings, GSI_CHANNEL(Id, GSI_CHANNEL_SCRATCH + 12), Value | (2 * GSI_ELEMENT << 16));
    return STATUS_SUCCESS;
}

static
VOID
IpaConfigureEnd(
    _In_ PIPA_DEVICE Ipa,
    _In_ const IPA_PIPE_SETUP *Setup)
{
    PUCHAR Base = Ipa->Registers + IPA_END(Setup->End, 0);

    /* Neither delayed nor suspended */
    IpaWrite(Base, IPA_END_CONTROL, IpaRead(Base, IPA_END_CONTROL) & ~3UL);
    IpaWrite(Base, IPA_END_CONFIG, 0);
    IpaWrite(Base, IPA_END_HEADER, Setup->Header);
    IpaWrite(Base, IPA_END_HEADER_MORE, Setup->HeaderMore);
    IpaWrite(Base, IPA_END_AGGREGATION, Setup->Aggregation);
    IpaWrite(Base, IPA_END_RESOURCES, 1);
    if (Setup->ToEngine)
    {
        IpaWrite(Base, IPA_END_NAT, 0);
        IpaWrite(Base, IPA_END_MODE, Setup->Mode);
        IpaWrite(Base, IPA_END_SPLIT, 0);
        IpaWrite(Base, IPA_END_SEQUENCE, Setup->Sequence);
    }
    else
    {
        IpaWrite(Base, IPA_END_METADATA_MASK, Setup->MetadataMask);
        IpaWrite(Base, IPA_END_BLOCK, 0);
    }
    IpaWrite(Base, IPA_END_STATUS, Setup->Status);
}

static
VOID
IpaWriteElement(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Pipe,
    _In_ ULONG Physical,
    _In_ ULONG Length,
    _In_ ULONG Flags)
{
    PIPA_CHANNEL Channel = &Ipa->Channels[Pipe];
    volatile ULONG *Element;

    Element = (volatile ULONG *)(Channel->Transfers + (Channel->Written % IpaPipes[Pipe].Count) * GSI_ELEMENT);
    Element[0] = Physical;
    Element[1] = 0;
    Element[2] = Length;
    Element[3] = Flags;
    ++Channel->Written;
}

static
VOID
IpaRingBell(
    _In_ PIPA_DEVICE Ipa,
    _In_ ULONG Pipe)
{
    PIPA_CHANNEL Channel = &Ipa->Channels[Pipe];

    KeMemoryBarrier();
    IpaWrite(Ipa->Rings, GSI_CHANNEL_BELL(IpaPipes[Pipe].Channel),
             Channel->TransfersPhysical + (Channel->Written % IpaPipes[Pipe].Count) * GSI_ELEMENT);
}

static
ULONG
IpaElementPhysical(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Pipe)
{
    PIPA_CHANNEL Channel = &Ipa->Channels[Pipe];

    return Channel->BuffersPhysical + (Channel->Written % IpaPipes[Pipe].Count) * IpaPipes[Pipe].BufferSize;
}

static
VOID
IpaOfferBuffer(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Pipe)
{
    IpaWriteElement(Ipa, Pipe, IpaElementPhysical(Ipa, Pipe), IPA_BUFFER_SIZE, GSI_KIND_TRANSFER | GSI_INTERRUPT_AT_END);
}

/* One IP packet after the other, each behind its header */
static
VOID
IpaReceived(
    _Inout_ PIPA_DEVICE Ipa,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Size, Padding;

    while (Length >= IPA_HEADER_SIZE)
    {
        Size = (Data[2] << 8) | Data[3];
        Padding = Data[0] & IPA_HEADER_PADDING;
        /* The engine can fill the buffer up with zeros */
        if (!Size)
            return;
        if (Size > Length - IPA_HEADER_SIZE || Padding >= Size)
        {
            IPA_REPORT(Data, Length);
            ++Ipa->PacketsBad;
            return;
        }
        if (!(Data[0] & IPA_HEADER_COMMAND))
        {
            ++Ipa->PacketsReceived;
            if (Ipa->Receive)
                Ipa->Receive(Ipa->ReceiveContext, Data[1], Data + IPA_HEADER_SIZE, Size - Padding);
        }
        Data += IPA_HEADER_SIZE + Size;
        Length -= IPA_HEADER_SIZE + Size;
    }
}

static
ULONG
IpaPollPipe(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Pipe)
{
    const IPA_PIPE_SETUP *Setup = &IpaPipes[Pipe];
    PIPA_CHANNEL Channel = &Ipa->Channels[Pipe];
    volatile ULONG *Event;
    ULONG End, Slot, Length, Count = 0;

    End = (IpaRead(Ipa->Rings, GSI_EVENTS(Pipe, GSI_EVENTS_POSITION)) - Channel->EventsPhysical) / GSI_ELEMENT;
    if (End >= Setup->Count)
        return 0;
    KeMemoryBarrier();
    while (Channel->EventsRead % Setup->Count != End)
    {
        Event = (volatile ULONG *)(Channel->Events + (Channel->EventsRead % Setup->Count) * GSI_ELEMENT);
        Slot = (Event[0] - Channel->TransfersPhysical) / GSI_ELEMENT;
        Length = Event[2] & 0xffff;
        ++Channel->EventsRead;
        ++Count;
        if (Slot >= Setup->Count)
        {
            ++Ipa->PacketsBad;
            continue;
        }
        if (Setup->ToEngine)
        {
            /* An event stands for all elements up to the one it names */
            Channel->Completed += (Slot + 1 - Channel->Completed) % Setup->Count;
            continue;
        }
        if (Pipe == IpaPipeReceive && Length <= IPA_BUFFER_SIZE)
            IpaReceived(Ipa, Channel->Buffers + Slot * IPA_BUFFER_SIZE, Length);
        else
        {
            ++Ipa->StatusReports;
            IPA_REPORT(Channel->Buffers + Slot * IPA_BUFFER_SIZE, Length);
        }
        /* Buffers come back in the order they were offered */
        ++Channel->Completed;
        IpaOfferBuffer(Ipa, Pipe);
    }
    if (Count)
    {
        if (!Setup->ToEngine)
            IpaRingBell(Ipa, Pipe);
        IpaWrite(Ipa->Rings, GSI_EVENTS_BELL(Pipe),
                 Channel->EventsPhysical + ((Channel->EventsRead - 1) % Setup->Count) * GSI_ELEMENT);
    }
    return Count;
}

/* Commands wait in the ring as one chain until IpaRunCommands */
static
VOID
IpaAddCommand(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Command,
    _In_reads_bytes_(Length) const VOID *Parameters,
    _In_ ULONG Length,
    _In_ BOOLEAN Last)
{
    PIPA_CHANNEL Channel = &Ipa->Channels[IpaPipeCommand];
    ULONG Slot = Channel->Written % IpaPipes[IpaPipeCommand].Count;

    ASSERT(Length <= IPA_COMMAND_SIZE);
    QcmClear(Channel->Buffers + Slot * IPA_COMMAND_SIZE, IPA_COMMAND_SIZE);
    QcmCopy(Channel->Buffers + Slot * IPA_COMMAND_SIZE, Parameters, Length);
    IpaWriteElement(Ipa, IpaPipeCommand, IpaElementPhysical(Ipa, IpaPipeCommand), Command,
                    GSI_KIND_COMMAND | (Last ? GSI_INTERRUPT_AT_END : GSI_CHAIN));
}

static
VOID
IpaAddClear(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Offset,
    _In_ ULONG Size,
    _In_ BOOLEAN Last)
{
    ULONG64 Parameters[2];

    ASSERT(Size && Size <= 2 * PAGE_SIZE);
    Parameters[0] = ((ULONG64)Size << 16) | ((ULONG64)Offset << 32);
    Parameters[1] = Ipa->SharedPhysical + Ipa->Zeros;
    IpaAddCommand(Ipa, IPA_COMMAND_COPY, Parameters, sizeof(Parameters), Last);
}

static
NTSTATUS
IpaRunCommands(
    _Inout_ PIPA_DEVICE Ipa)
{
    PIPA_CHANNEL Channel = &Ipa->Channels[IpaPipeCommand];
    ULONG Waited;

    IpaRingBell(Ipa, IpaPipeCommand);
    for (Waited = 0; Waited < IPA_COMMAND_TIMEOUT * 20; ++Waited)
    {
        IpaPollPipe(Ipa, IpaPipeCommand);
        if (Channel->Completed == Channel->Written)
            return STATUS_SUCCESS;
        KeStallExecutionProcessor(50);
    }
    DPRINT1("qcmodem: packet engine commands stay at %lu of %lu, error %08lx\n", Channel->Completed, Channel->Written,
            IpaRead(Ipa->Rings, GSI_ERROR));
    return STATUS_IO_TIMEOUT;
}

/* Tables without rules: a map of the ends that have one, then the address of an empty rule for each */
static
VOID
IpaAddTable(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Command,
    _In_ ULONG Hashed,
    _In_ ULONG Plain,
    _In_ BOOLEAN Filter,
    _In_ BOOLEAN Last)
{
    ULONG Size = Filter ? (1 + IPA_FILTER_COUNT) * 8 : IPA_TABLE_SIZE;
    ULONG64 Physical = Ipa->SharedPhysical + Ipa->Tables + (Filter ? 8 : 16);
    ULONG64 Parameters[3];

    Parameters[0] = Physical;
    Parameters[1] = Size | ((ULONG64)Hashed << 12) | ((ULONG64)Size << 28) | ((ULONG64)Plain << 40);
    Parameters[2] = Physical;
    IpaAddCommand(Ipa, Command, Parameters, sizeof(Parameters), Last);
}

static
NTSTATUS
IpaClearEngine(
    _Inout_ PIPA_DEVICE Ipa)
{
    volatile ULONG64 *Table = (volatile ULONG64 *)(Ipa->Shared + Ipa->Tables);
    ULONG Used = (1 + IPA_FILTER_COUNT) * 8, Index;
    ULONG64 Parameters[2];
    NTSTATUS Status;

    Parameters[0] = Ipa->SharedPhysical + Ipa->Zeros;
    Parameters[1] = IpaLayout.HeadersSize | (IpaLayout.Headers << 12);
    IpaAddCommand(Ipa, IPA_COMMAND_HEADERS, Parameters, sizeof(Parameters), FALSE);
    IpaAddClear(Ipa, IpaLayout.ModemContexts, IpaLayout.ModemContextsSize, FALSE);
    IpaAddClear(Ipa, IpaLayout.LocalContexts, IpaLayout.LocalContextsSize, FALSE);
    IpaAddClear(Ipa, IpaLayout.Modem, IpaLayout.ModemSize, TRUE);
    Status = IpaRunCommands(Ipa);
    if (!NT_SUCCESS(Status))
        return Status;
    IpaWrite(Ipa->Registers, IPA_CONTEXTS_BASE, IpaLayout.ModemContexts);

    Table[0] = 0;
    Table[1] = IPA_FILTER_ENDS << 1;
    for (Index = 0; Index < IPA_TABLE_SLOTS; ++Index)
        Table[2 + Index] = Ipa->SharedPhysical + Ipa->Tables;
    IpaAddTable(Ipa, IPA_COMMAND_ROUTE_4, IpaLayout.HashedRoutes[0], IpaLayout.Routes[0], FALSE, FALSE);
    IpaAddTable(Ipa, IPA_COMMAND_ROUTE_6, IpaLayout.HashedRoutes[1], IpaLayout.Routes[1], FALSE, FALSE);
    for (Index = 0; Index < 2; ++Index)
    {
        IpaAddTable(Ipa, Index ? IPA_COMMAND_FILTER_6 : IPA_COMMAND_FILTER_4, IpaLayout.HashedFilters[Index], IpaLayout.Filters[Index], TRUE, FALSE);
        IpaAddClear(Ipa, IpaLayout.Filters[Index] + Used, IPA_TABLE_SIZE - Used, FALSE);
        IpaAddClear(Ipa, IpaLayout.HashedFilters[Index] + Used, IPA_TABLE_SIZE - Used, Index == 1);
    }
    return IpaRunCommands(Ipa);
}

NTSTATUS
IpaSetRules(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Family,
    _In_reads_(Count) const IPA_RULE *Rules,
    _In_ ULONG Count)
{
    ULONG Offset = Ipa->Tables + IPA_RULES_OFFSET + Family * IPA_RULES_SPACING, Index, Word = 0;
    volatile ULONG64 *Words = (volatile ULONG64 *)(Ipa->Shared + Offset);
    ULONG64 Parameters[2];

    ASSERT(Family < 2);
    C_ASSERT((3 * IPA_RULES_MAXIMUM + 2) * sizeof(ULONG64) <= IPA_RULES_SPACING);
    if (!Ipa->Running)
        return STATUS_DEVICE_NOT_READY;
    if (Count > IPA_RULES_MAXIMUM)
        return STATUS_INVALID_PARAMETER;

    /* The packets keep their headers. The match for all has an offset, a mask and a value. Zero ends the list, then comes the table's entry. */
    for (Index = 0; Index < Count; ++Index)
    {
        ASSERT(Rules[Index].Table < 32);
        ASSERT(Rules[Index].Id < 1023);
        Words[Word++] = Rules[Index].Match | ((ULONG64)(Rules[Index].Table & 31) << 21) | (1ULL << 26) | ((ULONG64)(Index + 1) << 32) |
                        ((ULONG64)(Rules[Index].Id & 1023) << 48);
        if (Rules[Index].Match == IPA_MATCH_ALL)
        {
            Words[Word++] = 0;
            Words[Word++] = 0;
        }
    }
    Words[Word++] = 0;
    Words[Word] = Ipa->SharedPhysical + Offset;

    Parameters[0] = (8ULL << 16) | ((ULONG64)(IpaLayout.Filters[Family] + IPA_FILTER_SLOT_SEND * 8) << 32);
    Parameters[1] = Ipa->SharedPhysical + Offset + Word * sizeof(ULONG64);
    IpaAddCommand(Ipa, IPA_COMMAND_COPY, Parameters, sizeof(Parameters), TRUE);
    return IpaRunCommands(Ipa);
}

NTSTATUS
IpaStart(
    _Inout_ PIPA_DEVICE Ipa)
{
    PUCHAR Rings = Ipa->Rings;
    ULONG Pipe, Index;
    NTSTATUS Status = STATUS_SUCCESS;

    ASSERT(!Ipa->Running);
    if (!(IpaRead(Rings, GSI_STATUS) & 1))
    {
        DPRINT1("qcmodem: the packet rings are off\n");
        return STATUS_DEVICE_NOT_READY;
    }
    IpaWrite(Rings, GSI_INTERRUPT_KIND, 1);
    IpaWrite(Rings, GSI_CAUSE_MASK, 0);
    IpaWrite(Rings, GSI_CHANNEL_MASK, 0);
    IpaWrite(Rings, GSI_EVENTS_MASK, 0);
    IpaWrite(Rings, GSI_GLOBAL_ENABLE, 0);
    IpaWrite(Rings, GSI_TRANSFER_MASK, 0);
    IpaWrite(Rings, GSI_OTHER_CHANNEL_MASK, 0);
    IpaWrite(Rings, GSI_OTHER_EVENTS_MASK, 0);
    IpaWrite(Rings, GSI_GENERAL_ENABLE, 0);
    IpaWrite(Rings, GSI_ERROR, 0);

    for (Pipe = 0; Pipe < IpaPipeCount && NT_SUCCESS(Status); ++Pipe)
    {
        Status = IpaOpenChannel(Ipa, Pipe);
        IpaConfigureEnd(Ipa, &IpaPipes[Pipe]);
    }
    for (Pipe = 0; Pipe < IpaPipeCount && NT_SUCCESS(Status); ++Pipe)
    {
        Status = IpaRingCommand(Ipa, GSI_CHANNEL_COMMAND, GSI_CHANNEL(IpaPipes[Pipe].Channel, GSI_CONTEXT_0), IpaPipes[Pipe].Channel,
                                GSI_COMMAND_START, GSI_STATE_STARTED);
        if (NT_SUCCESS(Status) && Pipe == IpaPipeCommand)
            Status = IpaClearEngine(Ipa);
        if (NT_SUCCESS(Status) && !IpaPipes[Pipe].ToEngine)
        {
            for (Index = 0; Index < IpaPipes[Pipe].Count - 1UL; ++Index)
                IpaOfferBuffer(Ipa, Pipe);
            IpaRingBell(Ipa, Pipe);
        }
    }
    if (!NT_SUCCESS(Status))
        return Status;

    /* Packets without a rule go to the status pipe with their headers */
    IpaWrite(Ipa->Registers, IPA_ROUTE, (IpaPipes[IpaPipeStatus].End << 1) | (1 << 6) | (IpaPipes[IpaPipeStatus].End << 17) | (1 << 24));
    Ipa->Running = TRUE;
    return STATUS_SUCCESS;
}

NTSTATUS
IpaSend(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Network,
    _In_reads_bytes_(Length) const VOID *Packet,
    _In_ ULONG Length)
{
    PIPA_CHANNEL Channel = &Ipa->Channels[IpaPipeSend];
    const IPA_PIPE_SETUP *Setup = &IpaPipes[IpaPipeSend];
    PUCHAR Buffer;

    if (!Ipa->Running)
        return STATUS_DEVICE_NOT_READY;
    if (!Length || Length > IPA_PACKET_MAXIMUM)
        return STATUS_INVALID_BUFFER_SIZE;
    if (Channel->Written - Channel->Completed >= Setup->Count - 1UL)
        return STATUS_DEVICE_BUSY;

    Buffer = Channel->Buffers + (Channel->Written % Setup->Count) * Setup->BufferSize;
    *(volatile ULONG *)Buffer = (Network << 8) | ((Length & 0xff00) << 8) | ((Length & 0xff) << 24);
    QcmCopy(Buffer + IPA_HEADER_SIZE, Packet, Length);
    IpaWriteElement(Ipa, IpaPipeSend, IpaElementPhysical(Ipa, IpaPipeSend), IPA_HEADER_SIZE + Length,
                    GSI_KIND_TRANSFER | GSI_INTERRUPT_AT_END);
    IpaRingBell(Ipa, IpaPipeSend);
    ++Ipa->PacketsSent;
    return STATUS_SUCCESS;
}

ULONG
IpaPoll(
    _Inout_ PIPA_DEVICE Ipa)
{
    if (!Ipa->Running)
        return 0;
    return IpaPollPipe(Ipa, IpaPipeSend) + IpaPollPipe(Ipa, IpaPipeReceive) + IpaPollPipe(Ipa, IpaPipeStatus);
}

BOOLEAN
IpaInterrupt(
    _Inout_ PIPA_DEVICE Ipa)
{
    PUCHAR Rings = Ipa->Rings;
    ULONG Cause = IpaRead(Rings, GSI_CAUSE), Value;

    if (!Cause)
        return FALSE;
    if (Cause & GSI_CAUSE_GLOBAL)
    {
        Value = IpaRead(Rings, GSI_GLOBAL_CAUSE);
        DPRINT1("qcmodem: packet ring error %08lx, cause %lx\n", IpaRead(Rings, GSI_ERROR), Value);
        IpaWrite(Rings, GSI_ERROR, 0);
        IpaWrite(Rings, GSI_ERROR_CLEAR, MAXULONG);
        IpaWrite(Rings, GSI_GLOBAL_CLEAR, Value);
    }
    if (Cause & GSI_CAUSE_GENERAL)
    {
        Value = IpaRead(Rings, GSI_GENERAL_CAUSE);
        DPRINT1("qcmodem: packet rings failed, cause %lx\n", Value);
        IpaWrite(Rings, GSI_GENERAL_CLEAR, Value);
    }
    if (Cause & GSI_CAUSE_TRANSFER)
    {
        IpaWrite(Rings, GSI_TRANSFER_MASK, 0);
        IpaWrite(Rings, GSI_TRANSFER_CLEAR, IpaRead(Rings, GSI_TRANSFER_CAUSE));
    }
    return TRUE;
}

VOID
IpaEnableInterrupt(
    _Inout_ PIPA_DEVICE Ipa)
{
    PUCHAR Rings = Ipa->Rings;

    IpaWrite(Rings, GSI_GLOBAL_ENABLE, 1);
    IpaWrite(Rings, GSI_GENERAL_ENABLE, 0xe);
    IpaWrite(Rings, GSI_CAUSE_MASK, GSI_CAUSE_GLOBAL | GSI_CAUSE_TRANSFER | GSI_CAUSE_GENERAL);
    IpaWrite(Rings, GSI_TRANSFER_MASK, (1UL << IpaPipeStatus) | (1UL << IpaPipeSend) | (1UL << IpaPipeReceive));
}
