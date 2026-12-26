/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Commands to the firmware and events from it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"
#include "commands.h"

/* Commands and events: group << 12, then a number from 1 */
#define QCW_COMMAND_INITIALIZE      0x0001
#define QCW_COMMAND_SCAN            0x3001
#define QCW_COMMAND_SCAN_CHANNELS   0x3003
#define QCW_COMMAND_CREATE          0x5001

#define QCW_EVENT_SERVICES          0x0001
#define QCW_EVENT_READY             0x0002
#define QCW_EVENT_MORE_SERVICES     0x0003
#define QCW_EVENT_SCAN              0x3001
#define QCW_EVENT_MANAGEMENT        0x7001

#define QCW_BLOCK_SERVICES          32
#define QCW_BLOCK_REGULATORY        33
#define QCW_BLOCK_MEMORY_REQUEST    34
#define QCW_BLOCK_READY             35
#define QCW_BLOCK_SCAN_EVENT        36
#define QCW_BLOCK_MANAGEMENT        44
#define QCW_BLOCK_INITIALIZE        74
#define QCW_BLOCK_RESOURCES         75
#define QCW_BLOCK_MEMORY            76
#define QCW_BLOCK_SCAN              77
#define QCW_BLOCK_SCAN_CHANNELS     79
#define QCW_BLOCK_CREATE            86
#define QCW_BLOCK_MORE_SERVICES     559

/* Services: bits in what the firmware reports */
#define QCW_SERVICE_BIT_REORDER     65
#define QCW_SERVICE_BIT_HIGH_MEMORY 179

/* The version of the command set */
#define QCW_VERSION_0               0x01000000
#define QCW_VERSION_1               53
#define QCW_VERSION_NAME_0          0x5f414351
#define QCW_VERSION_NAME_1          0x00004c4d

#define QCW_INTERFACE_COUNT         4
#define QCW_PEER_COUNT              33
#define QCW_FRAME_COUNT             1056
#define QCW_FRAMES_NATIVE           1
#define QCW_HOST_BUNDLED_REPORTS    0x200

/* What the number of units of a memory request depends on */
#define QCW_UNITS_PER_INTERFACE     1
#define QCW_UNITS_PER_PEER          2
#define QCW_UNITS_PER_ACTIVE_PEER   4

#define QCW_INTERFACE_STATION       2

#define QCW_SCAN_ID                 0xa001
#define QCW_SCAN_PASSIVE            0x01
#define QCW_SCAN_CHANNEL_REPORTS    0x10
#define QCW_SCAN_NO_PROBE_REQUESTS  0x20
#define QCW_SCAN_STARTED            0x01
#define QCW_SCAN_COMPLETED          0x02
#define QCW_SCAN_DEQUEUED           0x10
#define QCW_SCAN_START_FAILED       0x40

/* 20 dBm in steps of 0.5: what is allowed in every country */
#define QCW_CHANNEL_POWER           40

#define QCW_NOISE_FLOOR             (-95)

typedef struct _QCW_VERSION
{
    ULONG Version[2];
    ULONG Name[4];
} QCW_VERSION, *PQCW_VERSION;

typedef struct _QCW_SERVICES_EVENT
{
    ULONG Build;
    QCW_VERSION Version;
    ULONG Radio;
    ULONG MaximumFragments;
    ULONG Chains;
    ULONG HighThroughput;
    ULONG VeryHighThroughput;
    ULONG VeryHighThroughputRates;
    ULONG MinimumPower;
    ULONG MaximumPower;
    ULONG System;
    ULONG MinimumPacket;
    ULONG MaximumBeacon;
    ULONG MemoryRequests;
    ULONG ScanChannels;
} QCW_SERVICES_EVENT;

typedef struct _QCW_REGULATORY
{
    ULONG Domain;
    ULONG DomainExtension;
    ULONG Capabilities[2];
    ULONG Modes;
    ULONG Low2GHz;
    ULONG High2GHz;
    ULONG Low5GHz;
    ULONG High5GHz;
} QCW_REGULATORY;

typedef struct _QCW_MEMORY_REQUEST
{
    ULONG Id;
    ULONG UnitSize;
    ULONG UnitKind;
    ULONG Units;
} QCW_MEMORY_REQUEST;

typedef struct _QCW_READY_EVENT
{
    QCW_VERSION Version;
    UCHAR Address[8];
    ULONG Status;
} QCW_READY_EVENT;

typedef struct _QCW_SCAN_EVENT
{
    ULONG Event;
    ULONG Reason;
    ULONG Frequency;
    ULONG Requestor;
    ULONG Id;
    ULONG Interface;
} QCW_SCAN_EVENT;

typedef struct _QCW_MANAGEMENT_EVENT
{
    ULONG Channel;
    ULONG SignalToNoise;
    ULONG Rate;
    ULONG Mode;
    ULONG Length;
    ULONG Status;
    ULONG Signal[4];
} QCW_MANAGEMENT_EVENT;

typedef struct _QCW_INITIALIZE
{
    QCW_VERSION Version;
    ULONG MemoryCount;
} QCW_INITIALIZE, *PQCW_INITIALIZE;

typedef struct _QCW_RESOURCES
{
    ULONG Interfaces;
    ULONG Peers;
    ULONG OffloadPeers;
    ULONG OffloadReorderBuffers;
    ULONG PeerKeys;
    ULONG Flows;
    ULONG AddressSearchLimit;
    ULONG SendChains;
    ULONG ReceiveChains;
    ULONG ReceiveTimeouts[4];
    ULONG ReceiveFormat;
    ULONG PendingScans;
    ULONG BeaconMissInterfaces;
    ULONG RoamInterfaces;
    ULONG RoamProfiles;
    ULONG MulticastGroups;
    ULONG MulticastEntries;
    ULONG MulticastToUnicast;
    ULONG SendLogSize;
    ULONG DistributionEntries;
    ULONG BurstSize;
    ULONG AggregateDelimiters;
    ULONG SkipDuplicateCheck;
    ULONG Voice;
    ULONG KeyOffloadInterfaces;
    ULONG Frames;
    ULONG MaximumFragments;
    ULONG DirectInterfaces;
    ULONG DirectConnections;
    ULONG BeaconInterfaces;
    ULONG MulticastFilters;
    ULONG WakeFilters;
    ULONG KeepAlivePatterns;
    ULONG KeepAlivePatternSize;
    ULONG DirectSleeping;
    ULONG DirectBuffering;
    ULONG SeparateCommands;
    ULONG Outside[3];
    ULONG HostCapabilities;
} QCW_RESOURCES, *PQCW_RESOURCES;
C_ASSERT(sizeof(QCW_RESOURCES) == 44 * sizeof(ULONG));

typedef struct _QCW_MEMORY_BLOCK
{
    ULONG Id;
    ULONG PhysicalLow;
    ULONG Size;
    ULONG PhysicalHigh;
} QCW_MEMORY_BLOCK, *PQCW_MEMORY_BLOCK;

typedef struct _QCW_CREATE
{
    ULONG Interface;
    ULONG Type;
    ULONG Subtype;
    UCHAR Address[8];
} QCW_CREATE, *PQCW_CREATE;

/* Times in milliseconds */
typedef struct _QCW_SCAN
{
    ULONG Id;
    ULONG Requestor;
    ULONG Interface;
    ULONG Priority;
    ULONG Events;
    ULONG ActiveTime;
    ULONG PassiveTime;
    ULONG MinimumRest;
    ULONG MaximumRest;
    ULONG RepeatProbe;
    ULONG ProbeSpacing;
    ULONG Idle;
    ULONG MaximumTime;
    ULONG ProbeDelay;
    ULONG Flags;
    ULONG Burst;
    ULONG Channels;
    ULONG Bssids;
    ULONG Ssids;
    ULONG ElementsLength;
    ULONG Probes;
    UCHAR Address[8];
    UCHAR AddressMask[8];
} QCW_SCAN, *PQCW_SCAN;

typedef struct _QCW_CHANNEL_RANGE
{
    USHORT First;
    USHORT Last;
    USHORT Step;
    USHORT Flags;
} QCW_CHANNEL_RANGE;

/* The channels that every country allows, with the limits that every country asks for */
static const QCW_CHANNEL_RANGE QcwChannelRanges[] =
{
    { 2412, 2462, 5, 0 },
    { 2467, 2472, 5, QCW_CHANNEL_PASSIVE },
    { 5180, 5240, 20, QCW_CHANNEL_PASSIVE },
    { 5260, 5320, 20, QCW_CHANNEL_PASSIVE | QCW_CHANNEL_RADAR },
    { 5500, 5720, 20, QCW_CHANNEL_PASSIVE | QCW_CHANNEL_RADAR },
    { 5745, 5825, 20, QCW_CHANNEL_PASSIVE },
};
#define QCW_MAXIMUM_CHANNELS        38

PQCW_COMMAND
QcwCommandCreate(
    _In_ ULONG Id,
    _In_ ULONG Capacity)
{
    PQCW_COMMAND Command;

    Capacity += sizeof(Id);
    Command = ExAllocatePoolWithTag(NonPagedPool, FIELD_OFFSET(QCW_COMMAND, Data) + Capacity, QCW_TAG);
    if (!Command)
        return NULL;
    RtlZeroMemory(Command, FIELD_OFFSET(QCW_COMMAND, Data) + Capacity);
    Command->Capacity = Capacity;
    Command->Length = sizeof(Id);
    Command->Data[0] = Id;
    return Command;
}

PVOID
QcwCommandAdd(
    _Inout_ PQCW_COMMAND Command,
    _In_ USHORT Kind,
    _In_ ULONG Length,
    _In_ BOOLEAN List)
{
    PQCW_BLOCK Block = (PQCW_BLOCK)((PUCHAR)Command->Data + Command->Length);

    ASSERT((Length & 3) == 0);
    ASSERT(Command->Length + sizeof(*Block) + Length <= Command->Capacity);
    Block->Length = (USHORT)Length;
    Block->Kind = Kind;
    Command->Length += sizeof(*Block) + (List ? 0 : Length);
    return Block + 1;
}

VOID
QcwCommandAddChannel(
    _Inout_ PQCW_COMMAND Command,
    _In_ ULONG Frequency,
    _In_ ULONG Center,
    _In_ ULONG Flags)
{
    PQCW_CHANNEL Channel = QcwCommandAdd(Command, QCW_BLOCK_CHANNEL, sizeof(*Channel), FALSE);

    Channel->Frequency = Frequency;
    Channel->Center = Center;
    Channel->Flags = Flags;
    Channel->MaximumPower = Channel->RegulatoryPower = Channel->MaximumSendPower = QCW_CHANNEL_POWER;
}

VOID
QcwCommandSend(
    _Inout_ PQCW_DEVICE Device,
    _In_ PQCW_COMMAND Command)
{
    ASSERT(Command->Length == Command->Capacity);
    if (Device->LastCommand)
        Device->LastCommand->Next = Command;
    else
        Device->FirstCommand = Command;
    Device->LastCommand = Command;
    QcwCommandsFlush(Device);
}

VOID
QcwCommandsFlush(
    _Inout_ PQCW_DEVICE Device)
{
    PQCW_COMMAND Command;
    NTSTATUS Status;

    while ((Command = Device->FirstCommand) != NULL && Device->Credits && Device->CommandEndpoint)
    {
        Status = QcwServiceSend(Device, Device->CommandEndpoint, Command->Data, Command->Length);
        if (Status == STATUS_DEVICE_BUSY)
            return;
        Device->FirstCommand = Command->Next;
        if (!Device->FirstCommand)
            Device->LastCommand = NULL;
        if (NT_SUCCESS(Status))
            --Device->Credits;
        else
            DPRINT1("qcomwlan: command %lx, %lu bytes, was not sent: %lx\n", Command->Data[0], Command->Length, Status);
        ExFreePoolWithTag(Command, QCW_TAG);
    }
}

VOID
QcwCommandsDiscard(
    _Inout_ PQCW_DEVICE Device)
{
    PQCW_COMMAND Command;

    while ((Command = Device->FirstCommand) != NULL)
    {
        Device->FirstCommand = Command->Next;
        ExFreePoolWithTag(Command, QCW_TAG);
    }
    Device->LastCommand = NULL;
}

const VOID *
QcwFindBlock(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ USHORT Kind,
    _In_ ULONG Index,
    _In_ ULONG Minimum,
    _Out_opt_ PULONG Size)
{
    const QCW_BLOCK *Block;

    while (Length >= sizeof(*Block))
    {
        Block = (const QCW_BLOCK *)Data;
        Data += sizeof(*Block);
        Length -= sizeof(*Block);
        if (Block->Length > Length)
            return NULL;
        if (Block->Kind == Kind && !Index--)
        {
            if (Size)
                *Size = Block->Length;
            return (Block->Length >= Minimum) ? Data : NULL;
        }
        Data += Block->Length;
        Length -= Block->Length;
    }
    return NULL;
}

BOOLEAN
QcwHasService(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Service)
{
    const QCW_CAPABILITIES *Capabilities = &Device->Capabilities;

    if (Service < 4 * RTL_NUMBER_OF(Capabilities->Services))
        return (Capabilities->Services[Service / 4] >> (Service % 4)) & 1;
    Service -= 4 * RTL_NUMBER_OF(Capabilities->Services);
    if (Service < 32 * RTL_NUMBER_OF(Capabilities->MoreServices))
        return (Capabilities->MoreServices[Service / 32] >> (Service % 32)) & 1;
    return FALSE;
}

static
BOOLEAN
QcwAllocateRequest(
    _Inout_ PQCW_DEVICE Device,
    _In_ const QCW_MEMORY_REQUEST *Request)
{
    PQCW_MEMORY Memory = &Device->FirmwareMemory[Device->FirmwareMemoryCount];
    ULONG Units = Request->Units;
    ULONG64 Size;

    if (Request->UnitKind & (QCW_UNITS_PER_ACTIVE_PEER | QCW_UNITS_PER_PEER))
        Units = QCW_PEER_COUNT + 1;
    else if (Request->UnitKind & QCW_UNITS_PER_INTERFACE)
        Units = QCW_INTERFACE_COUNT + 1;
    Size = (ULONG64)Units * (((ULONG64)Request->UnitSize + 3) & ~3ULL);
    DPRINT1("qcomwlan: firmware memory %lu: %lu units of %lu bytes\n", Request->Id, Units, Request->UnitSize);
    if (!Size || Size > 0x1000000 || !QcwAllocateMemory(Device, (ULONG)Size, Memory))
        return FALSE;
    ++Device->FirmwareMemoryCount;
    RtlZeroMemory(Memory->Address, Memory->Size);
    return !(Memory->Physical >> 32) || QcwHasService(Device, QCW_SERVICE_BIT_HIGH_MEMORY);
}

static
VOID
QcwInitialize(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_(Device->FirmwareMemoryCount) const ULONG *MemoryIds)
{
    ULONG ListSize = Device->FirmwareMemoryCount * (sizeof(QCW_BLOCK) + sizeof(QCW_MEMORY_BLOCK)), Index;
    BOOLEAN Reorder = QcwHasService(Device, QCW_SERVICE_BIT_REORDER);
    PQCW_INITIALIZE Initialize;
    PQCW_RESOURCES Resources;
    PQCW_MEMORY_BLOCK Memory;
    PQCW_COMMAND Command;

    Command = QcwCommandCreate(QCW_COMMAND_INITIALIZE, 3 * sizeof(QCW_BLOCK) + sizeof(*Initialize) + sizeof(*Resources) + ListSize);
    if (!Command)
    {
        QcwFail(Device, "no memory for a command");
        return;
    }
    Initialize = QcwCommandAdd(Command, QCW_BLOCK_INITIALIZE, sizeof(*Initialize), FALSE);
    Initialize->Version.Version[0] = QCW_VERSION_0;
    Initialize->Version.Version[1] = QCW_VERSION_1;
    Initialize->Version.Name[0] = QCW_VERSION_NAME_0;
    Initialize->Version.Name[1] = QCW_VERSION_NAME_1;
    Initialize->MemoryCount = Device->FirmwareMemoryCount;

    Resources = QcwCommandAdd(Command, QCW_BLOCK_RESOURCES, sizeof(*Resources), FALSE);
    Resources->Interfaces = QCW_INTERFACE_COUNT;
    Resources->Peers = QCW_PEER_COUNT;
    Resources->OffloadPeers = Reorder ? QCW_INTERFACE_COUNT : 0;
    Resources->OffloadReorderBuffers = Reorder ? QCW_INTERFACE_COUNT : 0;
    Resources->PeerKeys = 2;
    Resources->Flows = 2 * QCW_PEER_COUNT;
    Resources->AddressSearchLimit = 16;
    Resources->SendChains = 7;
    Resources->ReceiveChains = 7;
    Resources->ReceiveTimeouts[0] = 100;
    Resources->ReceiveTimeouts[1] = 100;
    Resources->ReceiveTimeouts[2] = 100;
    Resources->ReceiveTimeouts[3] = 40;
    Resources->ReceiveFormat = QCW_FRAMES_NATIVE;
    Resources->PendingScans = 4;
    Resources->BeaconMissInterfaces = QCW_INTERFACE_COUNT;
    Resources->RoamInterfaces = QCW_INTERFACE_COUNT;
    Resources->RoamProfiles = 8;
    Resources->SendLogSize = 1024;
    Resources->DistributionEntries = 2;
    Resources->KeyOffloadInterfaces = 2;
    Resources->Frames = QCW_FRAME_COUNT;
    Resources->MaximumFragments = 2;
    Resources->DirectInterfaces = 1;
    Resources->DirectConnections = 32;
    Resources->BeaconInterfaces = 2;
    Resources->MulticastFilters = 5;
    Resources->WakeFilters = 22;
    Resources->KeepAlivePatterns = 6;
    Resources->DirectSleeping = 1;
    Resources->DirectBuffering = 1;
    Resources->HostCapabilities = QCW_HOST_BUNDLED_REPORTS;

    QcwCommandAdd(Command, QCW_BLOCK_LIST, ListSize, TRUE);
    for (Index = 0; Index < Device->FirmwareMemoryCount; ++Index)
    {
        Memory = QcwCommandAdd(Command, QCW_BLOCK_MEMORY, sizeof(*Memory), FALSE);
        Memory->Id = MemoryIds[Index];
        Memory->PhysicalLow = (ULONG)Device->FirmwareMemory[Index].Physical;
        Memory->PhysicalHigh = (ULONG)(Device->FirmwareMemory[Index].Physical >> 32);
        Memory->Size = Device->FirmwareMemory[Index].Size;
    }
    Device->State = QcwInitializing;
    QcwCommandSend(Device, Command);
}

static
VOID
QcwServicesEvent(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    PQCW_CAPABILITIES Capabilities = &Device->Capabilities;
    ULONG MemoryIds[QCW_FIRMWARE_MEMORY_COUNT], WordsSize = 0, ListSize = 0, Index;
    const QCW_SERVICES_EVENT *Event = QcwFindBlock(Data, Length, QCW_BLOCK_SERVICES, 0, sizeof(*Event), NULL);
    const QCW_REGULATORY *Regulatory = QcwFindBlock(Data, Length, QCW_BLOCK_REGULATORY, 0, sizeof(*Regulatory), NULL);
    const VOID *Words = QcwFindBlock(Data, Length, QCW_BLOCK_WORDS, 0, 0, &WordsSize);
    const UCHAR *List = QcwFindBlock(Data, Length, QCW_BLOCK_LIST, 0, 0, &ListSize);
    const QCW_MEMORY_REQUEST *Request;

    if (Device->State != QcwWaitingForServices)
        return;
    if (!Event || !Regulatory || !Words || !List)
    {
        QcwFail(Device, "bad description of the firmware");
        return;
    }
    if (Event->Version.Version[0] != QCW_VERSION_0 || Event->Version.Name[0] != QCW_VERSION_NAME_0 || Event->Version.Name[1] != QCW_VERSION_NAME_1)
    {
        QcwFail(Device, "unknown set of commands");
        return;
    }
    Capabilities->Version = Event->Build;
    Capabilities->Chains = Event->Chains;
    Capabilities->HighThroughput = Event->HighThroughput;
    Capabilities->VeryHighThroughput = Event->VeryHighThroughput;
    Capabilities->VeryHighThroughputRates = Event->VeryHighThroughputRates;
    Capabilities->RegulatoryDomain = Regulatory->Domain;
    Capabilities->Low2GHz = Regulatory->Low2GHz;
    Capabilities->High2GHz = Regulatory->High2GHz;
    Capabilities->Low5GHz = Regulatory->Low5GHz;
    Capabilities->High5GHz = Regulatory->High5GHz;
    RtlCopyMemory(Capabilities->Services, Words, min(WordsSize, sizeof(Capabilities->Services)));
    DPRINT1("qcomwlan: firmware %lx, %lu chains, domain %lx, %lu-%lu and %lu-%lu MHz, HT %lx, VHT %lx, %lu memory requests\n",
            Capabilities->Version, Capabilities->Chains, Capabilities->RegulatoryDomain, Capabilities->Low2GHz, Capabilities->High2GHz,
            Capabilities->Low5GHz, Capabilities->High5GHz, Capabilities->HighThroughput, Capabilities->VeryHighThroughput, Event->MemoryRequests);

    ASSERT(!Device->FirmwareMemoryCount);
    for (Index = 0; Index < Event->MemoryRequests; ++Index)
    {
        Request = QcwFindBlock(List, ListSize, QCW_BLOCK_MEMORY_REQUEST, Index, sizeof(*Request), NULL);
        if (!Request || Index >= QCW_FIRMWARE_MEMORY_COUNT || !QcwAllocateRequest(Device, Request))
        {
            QcwFail(Device, "no memory for the firmware");
            return;
        }
        MemoryIds[Index] = Request->Id;
    }
    QcwInitialize(Device, MemoryIds);
}

static
VOID
QcwReadyEvent(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const QCW_READY_EVENT *Event = QcwFindBlock(Data, Length, QCW_BLOCK_READY, 0, sizeof(*Event), NULL);

    if (Device->State != QcwInitializing)
        return;
    if (!Event || Event->Status)
    {
        QcwFail(Device, "the firmware did not start");
        return;
    }
    RtlCopyMemory(Device->Capabilities.Address, Event->Address, sizeof(Device->Capabilities.Address));
    Device->State = QcwStartingData;
    if (!NT_SUCCESS(QcwDataStart(Device)))
        QcwFail(Device, "cannot start the data interface");
}

static
VOID
QcwScanEvent(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const QCW_SCAN_EVENT *Event = QcwFindBlock(Data, Length, QCW_BLOCK_SCAN_EVENT, 0, sizeof(*Event), NULL);

    if (!Event || Event->Id != QCW_SCAN_ID || !Device->Scanning)
        return;
    DPRINT("qcomwlan: scan event %lx, reason %lu, %lu MHz\n", Event->Event, Event->Reason, Event->Frequency);
    if (Event->Event & (QCW_SCAN_COMPLETED | QCW_SCAN_DEQUEUED | QCW_SCAN_START_FAILED))
    {
        Device->Scanning = FALSE;
        QcwScanDone(Device, Event->Event == QCW_SCAN_COMPLETED && !Event->Reason);
    }
}

static
VOID
QcwManagementEvent(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG FrameSize = 0;
    const QCW_MANAGEMENT_EVENT *Event = QcwFindBlock(Data, Length, QCW_BLOCK_MANAGEMENT, 0, sizeof(*Event), NULL);
    const UCHAR *Frame = QcwFindBlock(Data, Length, QCW_BLOCK_BYTES, 0, 0, &FrameSize);

    if (!Event || !Frame || Event->Length > FrameSize)
        return;
    QcwLinkFrame(Device, Frame, Event->Length);
    QcwManagementFrame(Device, Event->Channel, QCW_NOISE_FLOOR + (LONG)Event->SignalToNoise, Frame, Event->Length);
}

VOID
QcwCommandEvent(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Id, Size = 0;
    const ULONG *Words;

    if (Length < sizeof(Id))
        return;
    RtlCopyMemory(&Id, Data, sizeof(Id));
    Id &= 0xffffff;
    Data += sizeof(Id);
    Length -= sizeof(Id);
    switch (Id)
    {
        case QCW_EVENT_MORE_SERVICES:
            /* A count, then the bits */
            Words = QcwFindBlock(Data, Length, QCW_BLOCK_MORE_SERVICES, 0, sizeof(ULONG), &Size);
            if (Words)
                RtlCopyMemory(Device->Capabilities.MoreServices, Words + 1, min(Size - sizeof(ULONG), sizeof(Device->Capabilities.MoreServices)));
            break;

        case QCW_EVENT_SERVICES:
            QcwServicesEvent(Device, Data, Length);
            break;

        case QCW_EVENT_READY:
            QcwReadyEvent(Device, Data, Length);
            break;

        case QCW_EVENT_SCAN:
            QcwScanEvent(Device, Data, Length);
            break;

        case QCW_EVENT_MANAGEMENT:
            QcwManagementEvent(Device, Data, Length);
            break;

        default:
            if (QcwLinkEvent(Device, Id, Data, Length))
                break;
            DPRINT("qcomwlan: event %lx, %lu bytes\n", Id, Length);
            break;
    }
}

NTSTATUS
QcwCreateInterface(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_(6) const UCHAR *Address)
{
    PQCW_COMMAND Command;
    PQCW_CREATE Create;

    if (Device->State != QcwReady)
        return STATUS_DEVICE_NOT_READY;
    Command = QcwCommandCreate(QCW_COMMAND_CREATE, sizeof(QCW_BLOCK) + sizeof(*Create));
    if (!Command)
        return STATUS_INSUFFICIENT_RESOURCES;
    Create = QcwCommandAdd(Command, QCW_BLOCK_CREATE, sizeof(*Create), FALSE);
    Create->Type = QCW_INTERFACE_STATION;
    RtlCopyMemory(Create->Address, Address, sizeof(Device->Address));
    RtlCopyMemory(Device->Address, Address, sizeof(Device->Address));
    QcwCommandSend(Device, Command);
    return STATUS_SUCCESS;
}

BOOLEAN
QcwFindChannel(
    _In_ ULONG Frequency,
    _Out_ PULONG Flags)
{
    ULONG Range;

    for (Range = 0; Range < RTL_NUMBER_OF(QcwChannelRanges); ++Range)
    {
        if (Frequency >= QcwChannelRanges[Range].First && Frequency <= QcwChannelRanges[Range].Last)
        {
            *Flags = QcwChannelRanges[Range].Flags;
            return TRUE;
        }
    }
    return FALSE;
}

/* Lists the channels that the board supports */
static
ULONG
QcwListChannels(
    _In_ PQCW_DEVICE Device,
    _Out_writes_(QCW_MAXIMUM_CHANNELS) PULONG Frequencies,
    _Out_writes_(QCW_MAXIMUM_CHANNELS) PULONG Flags)
{
    const QCW_CAPABILITIES *Capabilities = &Device->Capabilities;
    ULONG Range, Frequency, Count = 0;

    for (Range = 0; Range < RTL_NUMBER_OF(QcwChannelRanges); ++Range)
    {
        for (Frequency = QcwChannelRanges[Range].First; Frequency <= QcwChannelRanges[Range].Last; Frequency += QcwChannelRanges[Range].Step)
        {
            if ((Frequency < Capabilities->Low2GHz || Frequency > Capabilities->High2GHz) &&
                (Frequency < Capabilities->Low5GHz || Frequency > Capabilities->High5GHz))
            {
                continue;
            }
            ASSERT(Count < QCW_MAXIMUM_CHANNELS);
            Frequencies[Count] = Frequency;
            Flags[Count++] = QcwChannelRanges[Range].Flags;
        }
    }
    return Count;
}

NTSTATUS
QcwSetChannels(
    _Inout_ PQCW_DEVICE Device)
{
    ULONG Frequencies[QCW_MAXIMUM_CHANNELS], Flags[QCW_MAXIMUM_CHANNELS], Count, Index, ListSize;
    PQCW_COMMAND Command;
    PULONG Number;

    if (Device->State != QcwReady)
        return STATUS_DEVICE_NOT_READY;
    Count = QcwListChannels(Device, Frequencies, Flags);
    ListSize = Count * QCW_CHANNEL_BLOCK_SIZE;
    Command = QcwCommandCreate(QCW_COMMAND_SCAN_CHANNELS, 2 * sizeof(QCW_BLOCK) + sizeof(*Number) + ListSize);
    if (!Command)
        return STATUS_INSUFFICIENT_RESOURCES;
    Number = QcwCommandAdd(Command, QCW_BLOCK_SCAN_CHANNELS, sizeof(*Number), FALSE);
    *Number = Count;
    QcwCommandAdd(Command, QCW_BLOCK_LIST, ListSize, TRUE);
    for (Index = 0; Index < Count; ++Index)
    {
        QcwCommandAddChannel(Command, Frequencies[Index], Frequencies[Index], (Frequencies[Index] < 5000 ? QCW_MODE_11G : QCW_MODE_11A) |
                             QCW_CHANNEL_ALLOW_HT | QCW_CHANNEL_ALLOW_VHT | Flags[Index]);
    }
    QcwCommandSend(Device, Command);
    return STATUS_SUCCESS;
}

NTSTATUS
QcwScan(
    _Inout_ PQCW_DEVICE Device)
{
    ULONG Frequencies[QCW_MAXIMUM_CHANNELS], Flags[QCW_MAXIMUM_CHANNELS], Count, ListSize;
    PQCW_COMMAND Command;
    PQCW_SCAN Scan;

    if (Device->State != QcwReady)
        return STATUS_DEVICE_NOT_READY;
    if (Device->Scanning)
        return STATUS_DEVICE_BUSY;
    Count = QcwListChannels(Device, Frequencies, Flags);
    ListSize = Count * sizeof(ULONG);
    Command = QcwCommandCreate(QCW_COMMAND_SCAN, 5 * sizeof(QCW_BLOCK) + sizeof(*Scan) + ListSize + 8);
    if (!Command)
        return STATUS_INSUFFICIENT_RESOURCES;
    Scan = QcwCommandAdd(Command, QCW_BLOCK_SCAN, sizeof(*Scan), FALSE);
    Scan->Id = Scan->Requestor = QCW_SCAN_ID;
    Scan->Priority = 1;
    Scan->Events = QCW_SCAN_STARTED | QCW_SCAN_COMPLETED | QCW_SCAN_DEQUEUED | QCW_SCAN_START_FAILED;
    Scan->ActiveTime = 50;
    Scan->PassiveTime = 150;
    Scan->MinimumRest = 50;
    Scan->MaximumRest = 500;
    Scan->MaximumTime = 20000;
    Scan->ProbeDelay = 5;
    Scan->Flags = QCW_SCAN_PASSIVE | QCW_SCAN_CHANNEL_REPORTS | QCW_SCAN_NO_PROBE_REQUESTS;
    Scan->Channels = Count;
    Scan->Bssids = 1;
    Scan->Probes = 3;
    RtlCopyMemory(QcwCommandAdd(Command, QCW_BLOCK_WORDS, ListSize, FALSE), Frequencies, ListSize);
    QcwCommandAdd(Command, QCW_BLOCK_FIXED_LIST, 0, FALSE);
    memset(QcwCommandAdd(Command, QCW_BLOCK_FIXED_LIST, 8, FALSE), 0xff, 6);
    QcwCommandAdd(Command, QCW_BLOCK_BYTES, 0, FALSE);
    Device->Scanning = TRUE;
    QcwCommandSend(Device, Command);
    return STATUS_SUCCESS;
}
