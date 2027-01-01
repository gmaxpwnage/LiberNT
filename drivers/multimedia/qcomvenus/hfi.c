/*
 * PROJECT:     LiberNT Qualcomm Venus Video Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start of the firmware and the queues to and from it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomvenus.h"

/* Registers */
#define CONTROL_CLEAR               0xd201c
#define CONTROL_START               0xd2048
#define CONTROL_STATUS              0xd204c
#define CONTROL_STATUS_ERROR        0xfe
#define CONTROL_STATUS_BAD_REGION   4
#define CONTROL_TABLE_VALID         0xd2050
#define CONTROL_TABLE               0xd2054
#define CONTROL_REASON              0xd205c
#define CONTROL_REGION              0xd2064
#define CONTROL_REGION_SIZE         0xd2068
#define DOORBELL                    0xdf018
#define DOORBELL_RING               (1UL << 15)
#define WRAPPER_STATUS              0xe000c
#define WRAPPER_MASK                0xe0010
#define WRAPPER_MASK_WATCHDOG       (1UL << 3)
#define WRAPPER_CLEAR               0xe0014
#define MEMORY_HALT                 0xe2008
#define MEMORY_HALT_REQUEST         (1UL << 16)
#define MEMORY_STATE                0xe200c
#define MEMORY_STATE_HALTED         (1UL << 24)

/* Shared memory: the table, the queues, the reason of a failure */
#define SHARED_QUEUES               0x1000
#define SHARED_REASON               (SHARED_QUEUES + VENUS_QUEUE_COUNT * VENUS_QUEUE_BYTES)
#define SHARED_REASON_BYTES         0x1000
#define QUEUE_KIND                  0x01010000
#define QUEUE_WORDS                 (VENUS_QUEUE_BYTES / sizeof(ULONG))

/* Packets */
#define COMMAND_INITIALIZE          0x10001
#define COMMAND_SET_PROPERTY        0x10005
#define COMMAND_GET_PROPERTY        0x10006
#define PROPERTY_DEBUG              1
#define PROPERTY_POWER_CONTROL      5
#define PROPERTY_VERSION            6
#define DEBUG_ERRORS                0x18
#define DEBUG_TO_QUEUE              1
#define ARCHITECTURE_OX             1
#define MESSAGE_INITIALIZED         0x20001
#define MESSAGE_DEBUG               0x20004
#define MESSAGE_PROPERTY            0x2000a
#define MESSAGE_EVENT               0x21001
#define EVENT_SYSTEM_ERROR          1

#define VENUS_START_MILLISECONDS    1000
#define VENUS_HALT_RETRIES          500

typedef struct _VENUS_TABLE
{
    ULONG Version;
    ULONG Size;
    ULONG QueueOffset;
    ULONG QueueSize;
    ULONG QueueCount;
    ULONG ActiveCount;
} VENUS_TABLE, *PVENUS_TABLE;

/* Positions and sizes are in words */
typedef struct _VENUS_QUEUE
{
    ULONG Status;
    ULONG Address;
    ULONG Kind;
    ULONG Size;
    ULONG PacketSize;
    ULONG PacketsLost;
    ULONG ReaderMark;
    ULONG WriterMark;
    volatile ULONG ReaderWaits;
    volatile ULONG WriterWaits;
    ULONG ReaderInterrupt;
    ULONG WriterInterrupt;
    volatile ULONG ReadAt;
    volatile ULONG WriteAt;
} VENUS_QUEUE, *PVENUS_QUEUE;

static
PVENUS_QUEUE
VenusQueue(
    _In_ PVENUS_HARDWARE Hardware,
    _In_ ULONG Index)
{
    ASSERT(Index < VENUS_QUEUE_COUNT);
    return (PVENUS_QUEUE)(Hardware->Shared.Data + sizeof(VENUS_TABLE)) + Index;
}

static
VOID
VenusPrepareQueues(
    _Inout_ PVENUS_HARDWARE Hardware)
{
    PVENUS_TABLE Table = (PVENUS_TABLE)Hardware->Shared.Data;
    PVENUS_QUEUE Queue;
    ULONG Index;

    RtlZeroMemory(Hardware->Shared.Data, SHARED_QUEUES);
    RtlZeroMemory(Hardware->Shared.Data + SHARED_REASON, SHARED_REASON_BYTES);
    Table->Size = sizeof(*Table) + VENUS_QUEUE_COUNT * sizeof(*Queue);
    Table->QueueOffset = sizeof(*Table);
    Table->QueueSize = sizeof(*Queue);
    Table->QueueCount = VENUS_QUEUE_COUNT;
    Table->ActiveCount = VENUS_QUEUE_COUNT;
    for (Index = 0; Index < VENUS_QUEUE_COUNT; ++Index)
    {
        Queue = VenusQueue(Hardware, Index);
        Queue->Status = 1;
        Queue->Address = Hardware->Shared.Address + SHARED_QUEUES + Index * VENUS_QUEUE_BYTES;
        Queue->Kind = QUEUE_KIND | Index;
        Queue->Size = QUEUE_WORDS;
        Queue->ReaderMark = 1;
        Queue->WriterMark = 1;
        /* Debug texts alone must not interrupt */
        Queue->ReaderWaits = Index != VENUS_QUEUE_DEBUG;
    }
    *(PULONG)(Hardware->Shared.Data + SHARED_REASON) = SHARED_REASON_BYTES;
    KeMemoryBarrier();
}

NTSTATUS
VenusSend(
    _Inout_ PVENUS_HARDWARE Hardware,
    _Inout_updates_bytes_(Size) PULONG Packet,
    _In_ ULONG Size)
{
    PVENUS_QUEUE Queue = VenusQueue(Hardware, VENUS_QUEUE_COMMANDS);
    PULONG Words = (PULONG)(Hardware->Shared.Data + SHARED_QUEUES + VENUS_QUEUE_COMMANDS * VENUS_QUEUE_BYTES);
    ULONG Count = Size / sizeof(ULONG), Index, At, Free;

    ASSERT(Count >= 2 && Size % sizeof(ULONG) == 0 && Size <= VENUS_PACKET_BYTES);
    Packet[0] = Size;
    VenusTrace(Packet, Count);
    VenusLock(Hardware);
    At = Queue->WriteAt;
    Free = Queue->ReadAt <= At ? QUEUE_WORDS - At + Queue->ReadAt : Queue->ReadAt - At;
    if (Hardware->Failed || At >= QUEUE_WORDS || Free <= Count)
    {
        VenusUnlock(Hardware);
        return STATUS_DEVICE_NOT_READY;
    }
    for (Index = 0; Index < Count; ++Index)
    {
        Words[At] = Packet[Index];
        At = At + 1 == QUEUE_WORDS ? 0 : At + 1;
    }
    KeMemoryBarrier();
    Queue->WriteAt = At;
    KeMemoryBarrier();
    if (Queue->ReaderWaits)
        VenusWrite(Hardware->Registers, DOORBELL, DOORBELL_RING);
    VenusUnlock(Hardware);
    return STATUS_SUCCESS;
}

/* Returns the words of the next packet in Hardware->Packet, or 0 */
static
ULONG
VenusTakePacket(
    _Inout_ PVENUS_HARDWARE Hardware,
    _In_ ULONG Number)
{
    PVENUS_QUEUE Queue = VenusQueue(Hardware, Number);
    const ULONG *Words = (const ULONG *)(Hardware->Shared.Data + SHARED_QUEUES + Number * VENUS_QUEUE_BYTES);
    ULONG At = Queue->ReadAt, End = Queue->WriteAt, Ready, Count, Index;

    if (At == End)
    {
        if (Number == VENUS_QUEUE_DEBUG)
            return 0;
        /* Ask for an interrupt, then look again: a packet may have come in between */
        Queue->ReaderWaits = 1;
        KeMemoryBarrier();
        End = Queue->WriteAt;
        if (At == End)
            return 0;
    }
    KeMemoryBarrier();
    if (At >= QUEUE_WORDS || End >= QUEUE_WORDS)
    {
        DPRINT1("qcomvenus: queue %lu is damaged: %lx %lx\n", Number, At, End);
        Hardware->Failed = TRUE;
        return 0;
    }
    Ready = End > At ? End - At : QUEUE_WORDS - At + End;
    Count = Words[At] / sizeof(ULONG);
    if (Count < 2 || Count > Ready || Count > RTL_NUMBER_OF(Hardware->Packet))
    {
        DPRINT1("qcomvenus: packet of %lx words dropped\n", Count);
        Queue->ReadAt = End;
        KeMemoryBarrier();
        return 0;
    }
    for (Index = 0; Index < Count; ++Index)
    {
        Hardware->Packet[Index] = Words[At];
        At = At + 1 == QUEUE_WORDS ? 0 : At + 1;
    }
    KeMemoryBarrier();
    Queue->ReadAt = At;
    KeMemoryBarrier();
    if (Queue->WriterWaits)
        VenusWrite(Hardware->Registers, DOORBELL, DOORBELL_RING);
    return Count;
}

VOID
VenusAcknowledge(
    _In_ PVENUS_HARDWARE Hardware)
{
    ULONG Status = VenusRead(Hardware->Registers, WRAPPER_STATUS);

    VenusWrite(Hardware->Registers, CONTROL_CLEAR, 1);
    VenusWrite(Hardware->Registers, WRAPPER_CLEAR, Status);
}

VOID
VenusFail(
    _Inout_ PVENUS_HARDWARE Hardware)
{
    PCHAR Reason = (PCHAR)Hardware->Shared.Data + SHARED_REASON + sizeof(ULONG);
    ULONG Index;

    Reason[SHARED_REASON_BYTES - sizeof(ULONG) - 1] = 0;
    DPRINT1("qcomvenus: the firmware stopped: %s\n", Reason);
    VenusLock(Hardware);
    Hardware->Failed = TRUE;
    for (Index = 0; Index < VENUS_SESSION_LIMIT; ++Index)
    {
        if (Hardware->Sessions[Index])
        {
            Hardware->Sessions[Index]->Events |= VENUS_EVENT_FAILED;
            VenusNotify(Hardware->Sessions[Index]);
        }
    }
    VenusUnlock(Hardware);
}

static
VOID
VenusSystemMessage(
    _Inout_ PVENUS_HARDWARE Hardware,
    _In_ ULONG Words)
{
    const ULONG *Packet = Hardware->Packet;
    ULONG Length;

    switch (Packet[1])
    {
        case MESSAGE_INITIALIZED:
            if (Words > 2 && Packet[2] == 0)
                Hardware->Ready = TRUE;
            else
                VenusFail(Hardware);
            break;

        case MESSAGE_PROPERTY:
            if (Words > 4 && Packet[3] == PROPERTY_VERSION)
            {
                Length = min((Words - 4) * sizeof(ULONG), sizeof(Hardware->Version) - 1);
                RtlCopyMemory(Hardware->Version, &Packet[4], Length);
                Hardware->Version[Length] = 0;
            }
            break;

        default:
            DPRINT1("qcomvenus: message %lx\n", Packet[1]);
            break;
    }
}

/* The caller makes sure that only one thread is here */
VOID
VenusReceive(
    _Inout_ PVENUS_HARDWARE Hardware)
{
    const ULONG *Packet = Hardware->Packet;
    PVENUS_SESSION Session;
    ULONG Words, Index;

    while ((Words = VenusTakePacket(Hardware, VENUS_QUEUE_MESSAGES)) != 0)
    {
        if (Packet[1] == MESSAGE_EVENT && Words >= 6 && Packet[3] == EVENT_SYSTEM_ERROR)
        {
            VenusFail(Hardware);
            continue;
        }
        /* Session messages are the events, the replies to open and close, and everything from 0x220000 */
        if (Words < 3 || (Packet[1] < 0x21000 && Packet[1] != 0x20006 && Packet[1] != 0x20007))
        {
            VenusSystemMessage(Hardware, Words);
            continue;
        }
        Session = NULL;
        VenusLock(Hardware);
        for (Index = 0; Index < VENUS_SESSION_LIMIT; ++Index)
        {
            if (Hardware->Sessions[Index] && Hardware->Sessions[Index]->Id == Packet[2])
                Session = Hardware->Sessions[Index];
        }
        if (Session)
        {
            VenusSessionMessage(Session, Packet, Words);
            VenusNotify(Session);
        }
        VenusUnlock(Hardware);
    }
    while ((Words = VenusTakePacket(Hardware, VENUS_QUEUE_DEBUG)) != 0)
    {
        if (Packet[1] == MESSAGE_DEBUG && Words > 6)
        {
            Hardware->Packet[Words - 1] &= 0x00ffffff;
            /* The text begins and ends with a new line */
            DPRINT1("qcomvenus:%s", (const CHAR *)&Packet[6]);
        }
    }
}

/* The firmware is in its memory, and the secure world has started its processor */
NTSTATUS
VenusStartFirmware(
    _Inout_ PVENUS_HARDWARE Hardware)
{
    PUCHAR Registers = Hardware->Registers;
    ULONG Packet[6], Retry, Value = 0;
    ULONG64 Start;
    NTSTATUS Status;

    ASSERT(Hardware->Shared.Size >= VENUS_SHARED_BYTES);
    Hardware->Ready = FALSE;
    Hardware->Failed = FALSE;
    VenusPrepareQueues(Hardware);
    VenusWrite(Registers, CONTROL_REGION, Hardware->Shared.Address);
    VenusWrite(Registers, CONTROL_REGION_SIZE, VENUS_SHARED_BYTES);
    VenusWrite(Registers, CONTROL_TABLE, Hardware->Shared.Address);
    VenusWrite(Registers, CONTROL_TABLE_VALID, 1);
    VenusWrite(Registers, CONTROL_REASON, Hardware->Shared.Address + SHARED_REASON);
    VenusWrite(Registers, WRAPPER_MASK, WRAPPER_MASK_WATCHDOG);
    VenusWrite(Registers, CONTROL_START, 1);
    for (Retry = 0; Retry < 1000 && !Value; ++Retry)
    {
        KeStallExecutionProcessor(100);
        Value = VenusRead(Registers, CONTROL_STATUS);
    }
    if (!Value || (Value & CONTROL_STATUS_ERROR) == CONTROL_STATUS_BAD_REGION)
    {
        DPRINT1("qcomvenus: the firmware did not start: %lx\n", Value);
        return STATUS_IO_DEVICE_ERROR;
    }

    Packet[1] = COMMAND_INITIALIZE;
    Packet[2] = ARCHITECTURE_OX;
    Status = VenusSend(Hardware, Packet, 3 * sizeof(ULONG));
    Packet[1] = COMMAND_SET_PROPERTY;
    Packet[2] = 1;
    Packet[3] = PROPERTY_DEBUG;
    Packet[4] = DEBUG_ERRORS;
    Packet[5] = DEBUG_TO_QUEUE;
    if (NT_SUCCESS(Status))
        Status = VenusSend(Hardware, Packet, 6 * sizeof(ULONG));
    Packet[3] = PROPERTY_POWER_CONTROL;
    Packet[4] = 1;
    if (NT_SUCCESS(Status))
        Status = VenusSend(Hardware, Packet, 5 * sizeof(ULONG));
    Packet[1] = COMMAND_GET_PROPERTY;
    Packet[3] = PROPERTY_VERSION;
    if (NT_SUCCESS(Status))
        Status = VenusSend(Hardware, Packet, 4 * sizeof(ULONG));
    Start = VenusClock();
    while (NT_SUCCESS(Status) && !(Hardware->Ready && Hardware->Version[0]))
    {
        if (Hardware->Failed)
            Status = STATUS_IO_DEVICE_ERROR;
        else if (VenusClock() - Start > VENUS_START_MILLISECONDS)
            Status = STATUS_IO_TIMEOUT;
        else
            VenusPause(Hardware, NULL);
    }
    if (Status == STATUS_IO_TIMEOUT && Hardware->Ready)
        Status = STATUS_SUCCESS;
    return Status;
}

/* The firmware must not reach the memory any more when the secure world stops its processor */
VOID
VenusHaltFirmware(
    _Inout_ PVENUS_HARDWARE Hardware)
{
    PUCHAR Registers = Hardware->Registers;
    ULONG Retry;

    Hardware->Ready = FALSE;
    VenusWrite(Registers, WRAPPER_MASK, MAXULONG);
    VenusWrite(Registers, MEMORY_HALT, VenusRead(Registers, MEMORY_HALT) | MEMORY_HALT_REQUEST);
    for (Retry = 0; Retry < VENUS_HALT_RETRIES; ++Retry)
    {
        if (VenusRead(Registers, MEMORY_STATE) & MEMORY_STATE_HALTED)
            return;
        KeStallExecutionProcessor(10);
    }
    DPRINT1("qcomvenus: the memory port did not stop\n");
}
