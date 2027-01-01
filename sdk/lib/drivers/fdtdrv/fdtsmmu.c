/*
 * PROJECT:     LiberNT Device Tree Driver Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Lets a device reach memory through the system's memory management unit
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <libernt/drivers/fdtdrv.h>
#define NDEBUG
#include <debug.h>

/* Arm SMMU architecture version 2, global space 0 */
#define SMMU_ID0                    0x20
#define SMMU_ID1                    0x24
#define SMMU_MATCH                  0x800
#define SMMU_ROUTE                  0xc00
/* Global space 1 */
#define SMMU_BANK_KIND              0x000
#define SMMU_BANK_KIND_2            0x800
/* A context bank */
#define SMMU_CONTROL                0x00
#define SMMU_TABLE_CONTROL_2        0x10
#define SMMU_TABLE_0                0x20
#define SMMU_TABLE_0_HIGH           0x24
#define SMMU_TABLE_1                0x28
#define SMMU_TABLE_CONTROL          0x30
#define SMMU_MEMORY_KINDS_0         0x38
#define SMMU_MEMORY_KINDS_1         0x3c
#define SMMU_FAULT                  0x58
#define SMMU_FAULT_ADDRESS          0x60
#define SMMU_FAULT_ADDRESS_HIGH     0x64
#define SMMU_FORGET_ALL             0x618
#define SMMU_SYNC                   0x7f0
#define SMMU_SYNC_STATUS            0x7f4

#define SMMU_ID0_ENTRIES            0x000000ff
#define SMMU_ID1_BANKS              0x000000ff
#define SMMU_ID1_LARGE_PAGES        0x80000000
#define SMMU_MATCH_VALID            0x80000000
#define SMMU_BANK_MASK              0x000300ff
#define SMMU_BANK_STAGES            0x00030000
#define SMMU_BANK_STAGE_1           0x00010000
#define SMMU_BANK_UNUSED            0x000100ff
#define SMMU_BANK_64BIT             0x00000001
/* Report faults, do not translate */
#define SMMU_CONTROL_PASS           0x000000e0
/* Translate, and end accesses that have no translation */
#define SMMU_CONTROL_TRANSLATE      0x00000127
/* 39 bits of address in pages of 4 KB, one table, which the unit reads from memory itself */
#define SMMU_TABLE_CONTROL_39BIT    0x00800019
#define SMMU_TABLE_CONTROL_2_39BIT  0x00038001
/* Kind 0 is not cached */
#define SMMU_MEMORY_KINDS_VALUE     0x0000ff44
#define SMMU_FAULT_FLAGS            0x800001ff
#define SMMU_SYNC_RETRIES           10000

static
ULONG
FdtSmmuRead(
    _In_ PUCHAR Base,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Base + Offset));
}

static
VOID
FdtSmmuWrite(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Base + Offset), Value);
}

/* Finds a bank that nothing uses */
static
NTSTATUS
FdtSmmuFindBank(
    _In_ PUCHAR Base,
    _In_ ULONG Size,
    _Out_ PULONG Number,
    _Out_ PULONG Context)
{
    ULONG Id1 = FdtSmmuRead(Base, SMMU_ID1), PageSize = (Id1 & SMMU_ID1_LARGE_PAGES) ? 0x10000 : 0x1000;
    ULONG Banks = Id1 & SMMU_ID1_BANKS, Bank, Kind;

    for (Bank = 0; Bank < Banks; ++Bank)
    {
        Kind = FdtSmmuRead(Base, PageSize + SMMU_BANK_KIND + Bank * sizeof(ULONG));
        if (!(Kind & SMMU_BANK_STAGES) || (Kind & SMMU_BANK_MASK) == SMMU_BANK_UNUSED)
            break;
    }
    /* The banks are in the second half */
    *Context = ((1UL << (((Id1 >> 28) & 7) + 1)) + Bank) * PageSize;
    if (Bank == Banks || *Context > Size - PageSize)
        return STATUS_INSUFFICIENT_RESOURCES;
    *Number = Bank;
    FdtSmmuWrite(Base, PageSize + SMMU_BANK_KIND + Bank * sizeof(ULONG), (Kind & ~SMMU_BANK_MASK) | SMMU_BANK_STAGE_1);
    FdtSmmuWrite(Base, PageSize + SMMU_BANK_KIND_2 + Bank * sizeof(ULONG),
                 FdtSmmuRead(Base, PageSize + SMMU_BANK_KIND_2 + Bank * sizeof(ULONG)) | SMMU_BANK_64BIT);
    return STATUS_SUCCESS;
}

/* Returns the entry that has this stream, or else a free one */
static
ULONG
FdtSmmuFindEntry(
    _In_ PUCHAR Base,
    _In_ ULONG Match,
    _Out_ PBOOLEAN Found)
{
    ULONG Entries = FdtSmmuRead(Base, SMMU_ID0) & SMMU_ID0_ENTRIES, Entry, Free = MAXULONG, Value;

    *Found = FALSE;
    for (Entry = 0; Entry < Entries; ++Entry)
    {
        Value = FdtSmmuRead(Base, SMMU_MATCH + Entry * sizeof(ULONG));
        if (Value == (Match | SMMU_MATCH_VALID))
        {
            *Found = TRUE;
            return Entry;
        }
        if (!(Value & SMMU_MATCH_VALID) && Free == MAXULONG)
            Free = Entry;
    }
    return Free;
}

static
VOID
FdtSmmuRoute(
    _In_ PUCHAR Base,
    _In_ ULONG Entry,
    _In_ ULONG Match,
    _In_ ULONG Bank)
{
    KeMemoryBarrier();
    /* The route comes first: the entry works as soon as it is valid */
    FdtSmmuWrite(Base, SMMU_ROUTE + Entry * sizeof(ULONG), Bank);
    KeMemoryBarrier();
    FdtSmmuWrite(Base, SMMU_MATCH + Entry * sizeof(ULONG), Match | SMMU_MATCH_VALID);
    KeMemoryBarrier();
    DPRINT("fdtdrv: stream %lx goes to bank %lu\n", Match, Bank);
}

static
NTSTATUS
FdtSmmuPassStream(
    _In_ PUCHAR Base,
    _In_ ULONG Size,
    _In_ ULONG Match)
{
    ULONG Entry, Bank, Context;
    BOOLEAN Found;
    NTSTATUS Status;

    Entry = FdtSmmuFindEntry(Base, Match, &Found);
    if (Found)
        return STATUS_SUCCESS;
    if (Entry == MAXULONG)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = FdtSmmuFindBank(Base, Size, &Bank, &Context);
    if (!NT_SUCCESS(Status))
        return Status;
    FdtSmmuWrite(Base, Context + SMMU_TABLE_0, 0);
    FdtSmmuWrite(Base, Context + SMMU_TABLE_1, 0);
    FdtSmmuWrite(Base, Context + SMMU_MEMORY_KINDS_0, 0);
    FdtSmmuWrite(Base, Context + SMMU_MEMORY_KINDS_1, 0);
    FdtSmmuWrite(Base, Context + SMMU_CONTROL, SMMU_CONTROL_PASS);
    FdtSmmuWrite(Base, Context + SMMU_TABLE_CONTROL, 0);
    FdtSmmuRoute(Base, Entry, Match, Bank);
    return STATUS_SUCCESS;
}

/* Reads one entry of "iommus": the unit, and the stream with the bits that do not matter */
static
BOOLEAN
FdtSmmuReadStream(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_reads_bytes_(Length) const VOID *Value,
    _In_ ULONG Length,
    _In_ ULONG Cell,
    _Out_ PULONG Unit,
    _Out_ PULONG Match)
{
    ULONG64 Cells[3];

    if (!FdtReadCells(Value, Length, Cell, 1, &Cells[0]) || !FdtReadCells(Value, Length, Cell + 1, 1, &Cells[1]) ||
        !FdtReadCells(Value, Length, Cell + 2, 1, &Cells[2]))
    {
        return FALSE;
    }
    *Unit = FdtDriverFindPhandle(Tree, (ULONG)Cells[0]);
    *Match = (ULONG)(Cells[1] & 0x7fff) | ((ULONG)(Cells[2] & 0x7fff) << 16);
    return *Unit != FDT_NO_NODE;
}

NTSTATUS
NTAPI
FdtDriverOpenBank(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _In_ ULONG64 Table,
    _Out_ PFDT_DRIVER_BANK Bank)
{
    ULONG Length, Unit, Match, Index, Entry, Number = MAXULONG, Entries[FDT_DRIVER_BANK_STREAMS];
    BOOLEAN Found;
    NTSTATUS Status;
    const VOID *Value;

    PAGED_CODE();
    RtlZeroMemory(Bank, sizeof(*Bank));
    Value = FdtGetProperty(&Tree->Fdt, Node, "iommus", &Length);
    if (!Value || !Length || Length % (3 * sizeof(ULONG)) || Length > 3 * sizeof(ULONG) * FDT_DRIVER_BANK_STREAMS ||
        !FdtSmmuReadStream(Tree, Value, Length, 0, &Unit, &Match))
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    Bank->Unit = FdtDriverMapReg(Tree, Unit, 0, NULL, &Bank->UnitSize);
    if (!Bank->Unit)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Status = FdtSmmuFindBank(Bank->Unit, Bank->UnitSize, &Number, &Bank->Context);
    if (!NT_SUCCESS(Status))
        goto Failed;
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_CONTROL, 0);
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_MEMORY_KINDS_0, SMMU_MEMORY_KINDS_VALUE);
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_MEMORY_KINDS_1, 0);
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_TABLE_CONTROL, SMMU_TABLE_CONTROL_39BIT);
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_TABLE_CONTROL_2, SMMU_TABLE_CONTROL_2_39BIT);
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_FAULT, MAXULONG);
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_TABLE_0, (ULONG)Table);
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_TABLE_0_HIGH, (ULONG)(Table >> 32));
    FdtDriverFlushBank(Bank);
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_CONTROL, SMMU_CONTROL_TRANSLATE);
    for (Index = 0; Index < Length / (3 * sizeof(ULONG)); ++Index)
    {
        ULONG Other;

        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        if (!FdtSmmuReadStream(Tree, Value, Length, 3 * Index, &Other, &Match) || Other != Unit)
            goto Failed;
        Entry = FdtSmmuFindEntry(Bank->Unit, Match, &Found);
        if (Entry == MAXULONG)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
            goto Failed;
        }
        Entries[Index] = Entry;
        FdtSmmuRoute(Bank->Unit, Entry, Match, Number);
    }
    RtlCopyMemory(Bank->Entries, Entries, Index * sizeof(ULONG));
    Bank->EntryCount = Index;
    return STATUS_SUCCESS;

Failed:
    /* The streams that are routed already end in a bank that translates nothing */
    if (Number != MAXULONG)
        FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_CONTROL, 0);
    MmUnmapIoSpace(Bank->Unit, Bank->UnitSize);
    Bank->Unit = NULL;
    return Status;
}

VOID
NTAPI
FdtDriverFlushBank(
    _In_ PFDT_DRIVER_BANK Bank)
{
    ULONG Retry;

    KeMemoryBarrier();
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_FORGET_ALL, 0);
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_SYNC, 0);
    for (Retry = 0; Retry < SMMU_SYNC_RETRIES; ++Retry)
    {
        if (!(FdtSmmuRead(Bank->Unit, Bank->Context + SMMU_SYNC_STATUS) & 1))
            return;
        KeStallExecutionProcessor(1);
    }
    DPRINT1("fdtdrv: a bank did not forget its translations\n");
}

ULONG
NTAPI
FdtDriverTakeBankFault(
    _In_ PFDT_DRIVER_BANK Bank,
    _Out_ PULONG64 Address)
{
    ULONG Fault = FdtSmmuRead(Bank->Unit, Bank->Context + SMMU_FAULT) & SMMU_FAULT_FLAGS;

    *Address = 0;
    if (Fault)
    {
        *Address = ((ULONG64)FdtSmmuRead(Bank->Unit, Bank->Context + SMMU_FAULT_ADDRESS_HIGH) << 32) |
                   FdtSmmuRead(Bank->Unit, Bank->Context + SMMU_FAULT_ADDRESS);
        FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_FAULT, MAXULONG);
    }
    return Fault;
}

VOID
NTAPI
FdtDriverCloseBank(
    _Inout_ PFDT_DRIVER_BANK Bank)
{
    ULONG Id1, PageSize, Index, Number;

    PAGED_CODE();
    if (!Bank->Unit)
        return;
    for (Index = 0; Index < Bank->EntryCount; ++Index)
        FdtSmmuWrite(Bank->Unit, SMMU_MATCH + Bank->Entries[Index] * sizeof(ULONG), 0);
    KeMemoryBarrier();
    FdtSmmuWrite(Bank->Unit, Bank->Context + SMMU_CONTROL, 0);
    FdtDriverFlushBank(Bank);
    Id1 = FdtSmmuRead(Bank->Unit, SMMU_ID1);
    PageSize = (Id1 & SMMU_ID1_LARGE_PAGES) ? 0x10000 : 0x1000;
    Number = Bank->Context / PageSize - (1UL << (((Id1 >> 28) & 7) + 1));
    FdtSmmuWrite(Bank->Unit, PageSize + SMMU_BANK_KIND + Number * sizeof(ULONG), SMMU_BANK_UNUSED);
    MmUnmapIoSpace(Bank->Unit, Bank->UnitSize);
    Bank->Unit = NULL;
}

/* FIXME: the device can reach all memory. A driver of the unit should give each device only its own buffers. */
NTSTATUS
NTAPI
FdtDriverPassStreams(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node)
{
    ULONG Length, Unit, Match, Size, Index;
    NTSTATUS Status = STATUS_SUCCESS;
    const VOID *Value;
    PUCHAR Base;

    PAGED_CODE();
    Value = FdtGetProperty(&Tree->Fdt, Node, "iommus", &Length);
    if (!Value)
        return STATUS_SUCCESS;
    if (!Length || Length % (3 * sizeof(ULONG)))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (Index = 0; Index < Length / sizeof(ULONG) && NT_SUCCESS(Status); Index += 3)
    {
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        Base = FdtSmmuReadStream(Tree, Value, Length, Index, &Unit, &Match) ? FdtDriverMapReg(Tree, Unit, 0, NULL, &Size) : NULL;
        if (!Base)
            break;
        Status = FdtSmmuPassStream(Base, Size, Match);
        MmUnmapIoSpace(Base, Size);
    }
    return Status;
}
