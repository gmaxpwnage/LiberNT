/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Command packets, address table entries and management processor messages
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define ADR_CP_WAIT_MEM_WRITES      0x12
#define ADR_CP_WAIT_FOR_IDLE        0x26
#define ADR_CP_MEM_WRITE            0x3d
#define ADR_CP_INDIRECT_BUFFER      0x3f
#define ADR_CP_EVENT_WRITE          0x46
#define ADR_CP_ME_INIT              0x48
#define ADR_CP_SET_SECURE_MODE      0x66
#define ADR_CP_MEMCPY               0x75

#define ADR_EVENT_CACHE_FLUSH_TS    0x04
#define ADR_EVENT_CCU_CLEAN_DEPTH   0x18
#define ADR_EVENT_CCU_CLEAN_COLOR   0x19
#define ADR_EVENT_CACHE_INVALIDATE  0x31
#define ADR_EVENT_INTERRUPT         0x80000000UL

#define ADR_TABLE_ENTRIES           512
#define ADR_LEVELS                  3
#define ADR_ADDRESS_LIMIT           0x100000000ULL

#define ADR_PTE_TABLE               0x003ULL
#define ADR_PTE_PAGE                0x003ULL
#define ADR_PTE_ACCESSED            0x400ULL
#define ADR_PTE_READ_WRITE          0x040ULL
#define ADR_PTE_READ_ONLY           0x0c0ULL
#define ADR_PTE_COHERENT            0x204ULL

/* Memory shared with the management processor, by offset from ADR_KERNEL_BASE */
#define ADR_KERNEL_BASE             0x60000000UL
#define ADR_HFI_OFFSET              0x10000
#define ADR_HFI_QUEUE_SIZE          0x1000
#define ADR_HFI_QUEUES              3
#define ADR_HFI_LOG_OFFSET          0x20000
#define ADR_HFI_DEBUG_OFFSET        0x30000
#define ADR_HFI_DEBUG_SIZE          0x4000
#define ADR_RING_OFFSET             0x40000
#define ADR_RING_DWORDS             8192
#define ADR_SQE_OFFSET              0x50000
#define ADR_SQE_LIMIT               0x10000
#define ADR_FENCE_OFFSET            0x60000
#define ADR_KERNEL_SIZE             0x70000

#define ADR_HFI_HEADER_DWORDS       6
#define ADR_HFI_QUEUE_DWORDS        12
#define ADR_HFI_READ_INDEX          10
#define ADR_HFI_WRITE_INDEX         11
#define ADR_HFI_MESSAGES            5
#define ADR_HFI_MAX_DWORDS          256

typedef struct _ADR_LEVEL
{
    ULONG Vote;
    ULONG KiloHertz;
} ADR_LEVEL;

FORCEINLINE
ULONG
AdrOddParity(
    _In_ ULONG Value)
{
    Value ^= Value >> 16;
    Value ^= Value >> 8;
    Value ^= Value >> 4;
    return (~0x6996UL >> (Value & 0xf)) & 1;
}

FORCEINLINE
ULONG
AdrPacketHeader(
    _In_ ULONG Opcode,
    _In_ ULONG Count)
{
    return 0x70000000UL | Count | (AdrOddParity(Count) << 15) | (Opcode << 16) | (AdrOddParity(Opcode) << 23);
}

FORCEINLINE
ULONG
AdrTableIndex(
    _In_ ULONG64 Address,
    _In_ ULONG Level)
{
    return (ULONG)(Address >> (12 + 9 * (ADR_LEVELS - 1 - Level))) & (ADR_TABLE_ENTRIES - 1);
}

#define ADR_HFI_MAX_GRAPHICS_LEVELS     16
#define ADR_HFI_MAX_MANAGEMENT_LEVELS   4
#define ADR_HFI_BANDWIDTH_DWORDS        159

#define ADR_GRAPHICS_LEVELS             5

extern const ADR_LEVEL AdrGraphicsLevels[ADR_GRAPHICS_LEVELS];

VOID AdrHfiInitializeQueues(_Out_writes_(ADR_HFI_HEADER_DWORDS + ADR_HFI_QUEUES * ADR_HFI_QUEUE_DWORDS) volatile ULONG *Table);
ULONG AdrHfiBuildMessage(_In_ ULONG Index, _Out_writes_(ADR_HFI_MAX_DWORDS) PULONG Message);
