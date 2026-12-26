/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Queues and start-up messages of the management processor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "adreno.h"

/* SDM670 rails: each vote is the resource level, the memory rail index and the graphics rail index
 * of the phone's command database */
const ADR_LEVEL AdrGraphicsLevels[ADR_GRAPHICS_LEVELS] =
{
    { 0, 0 },
    { (0x30 << 16) | (3 << 8) | 2, 180000 },
    { (0x40 << 16) | (3 << 8) | 3, 267000 },
    { (0x80 << 16) | (3 << 8) | 4, 355000 },
    { (0xc0 << 16) | (3 << 8) | 5, 430000 },
};

static const ADR_LEVEL AdrManagementLevels[] =
{
    { 0, 0 },
    { (0x30 << 16) | (3 << 8) | 2, 200000 },
};

/* The queue table and the headers of the command, message and debug queues */
VOID
AdrHfiInitializeQueues(
    _Out_writes_(ADR_HFI_HEADER_DWORDS + ADR_HFI_QUEUES * ADR_HFI_QUEUE_DWORDS) volatile ULONG *Table)
{
    static const ULONG Type[ADR_HFI_QUEUES] = { (10 << 8) | 0, (10 << 8) | 4, (10 << 8) | 5 };
    volatile ULONG *Queue = Table + ADR_HFI_HEADER_DWORDS;
    ULONG Index;

    Table[0] = 0;
    Table[1] = ADR_HFI_HEADER_DWORDS + ADR_HFI_QUEUES * ADR_HFI_QUEUE_DWORDS;
    Table[2] = ADR_HFI_HEADER_DWORDS;
    Table[3] = ADR_HFI_QUEUE_DWORDS;
    Table[4] = ADR_HFI_QUEUES;
    Table[5] = ADR_HFI_QUEUES;
    for (Index = 0; Index < ADR_HFI_QUEUES; ++Index, Queue += ADR_HFI_QUEUE_DWORDS)
    {
        Queue[0] = 1;
        Queue[1] = ADR_KERNEL_BASE + ADR_HFI_OFFSET + (Index + 1) * ADR_HFI_QUEUE_SIZE;
        Queue[2] = Type[Index];
        Queue[3] = ADR_HFI_QUEUE_SIZE / sizeof(ULONG);
        Queue[4] = 0;
        Queue[5] = 0;
        Queue[6] = 1;
        Queue[7] = 1;
        Queue[8] = 1;
        Queue[9] = 0;
        Queue[ADR_HFI_READ_INDEX] = 0;
        Queue[ADR_HFI_WRITE_INDEX] = 0;
    }
}

/* Builds start-up message Index, which must be sent in order, and returns its length */
ULONG
AdrHfiBuildMessage(
    _In_ ULONG Index,
    _Out_writes_(ADR_HFI_MAX_DWORDS) PULONG Message)
{
    static const ULONG Bandwidth[] =
    {
        1, 3, 3, 5, 7,
        0x50034, 0x5007c, 0x5004c, 0, 0, 0,
        0x40000000, 0, 0x40000000, 0, 0, 0,
        0x60000001, 0x20000001, 0x60000001, 0, 0, 0,
        0x50000, 0x5005c, 0x5000c, 0, 0, 0, 0, 0,
        0x40000000, 0x40000000, 0x40000000
    };
    static const UCHAR Identifier[ADR_HFI_MESSAGES] = { 0, 1, 4, 3, 5 };
    PULONG Body = Message + 1;
    ULONG Count = 0, Level;

    RtlZeroMemory(Message, ADR_HFI_MAX_DWORDS * sizeof(ULONG));
    switch (Index)
    {
        case 0:
            Body[1] = ADR_KERNEL_BASE + ADR_HFI_DEBUG_OFFSET;
            Body[2] = ADR_HFI_DEBUG_SIZE;
            Body[3] = 1;
            Count = 4;
            break;

        case 1:
            Body[0] = (1UL << 28) | (1UL << 19) | (1UL << 17);
            Count = 1;
            break;

        case 2:
            Body[0] = RTL_NUMBER_OF(AdrGraphicsLevels);
            Body[1] = RTL_NUMBER_OF(AdrManagementLevels);
            for (Level = 0; Level < RTL_NUMBER_OF(AdrGraphicsLevels); ++Level)
            {
                Body[2 + 2 * Level] = AdrGraphicsLevels[Level].Vote;
                Body[3 + 2 * Level] = AdrGraphicsLevels[Level].KiloHertz;
            }
            Count = 2 + 2 * ADR_HFI_MAX_GRAPHICS_LEVELS;
            for (Level = 0; Level < RTL_NUMBER_OF(AdrManagementLevels); ++Level)
            {
                Body[Count + 2 * Level] = AdrManagementLevels[Level].Vote;
                Body[Count + 1 + 2 * Level] = AdrManagementLevels[Level].KiloHertz;
            }
            Count += 2 * ADR_HFI_MAX_MANAGEMENT_LEVELS;
            break;

        case 3:
            RtlCopyMemory(Body, Bandwidth, sizeof(Bandwidth));
            Count = ADR_HFI_BANDWIDTH_DWORDS;
            break;

        default:
            break;
    }
    Message[0] = ((Index + 1) << 20) | ((Count + 1) << 8) | Identifier[Index];
    return Count + 1;
}
