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
#define SMMU_TABLE_0                0x20
#define SMMU_TABLE_1                0x28
#define SMMU_TABLE_CONTROL          0x30
#define SMMU_MEMORY_KINDS_0         0x38
#define SMMU_MEMORY_KINDS_1         0x3c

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

static
NTSTATUS
FdtSmmuPassStream(
    _In_ PUCHAR Base,
    _In_ ULONG Size,
    _In_ ULONG Match)
{
    ULONG Id0 = FdtSmmuRead(Base, SMMU_ID0), Id1 = FdtSmmuRead(Base, SMMU_ID1);
    ULONG PageSize = (Id1 & SMMU_ID1_LARGE_PAGES) ? 0x10000 : 0x1000, Kinds = PageSize;
    ULONG Entries = Id0 & SMMU_ID0_ENTRIES, Banks = Id1 & SMMU_ID1_BANKS, Entry, Free = Entries, Bank, Kind = 0, Context, Value;

    for (Entry = 0; Entry < Entries; ++Entry)
    {
        Value = FdtSmmuRead(Base, SMMU_MATCH + Entry * sizeof(ULONG));
        if (Value == (Match | SMMU_MATCH_VALID))
            return STATUS_SUCCESS;
        if (!(Value & SMMU_MATCH_VALID) && Free == Entries)
            Free = Entry;
    }
    for (Bank = 0; Bank < Banks; ++Bank)
    {
        Kind = FdtSmmuRead(Base, Kinds + SMMU_BANK_KIND + Bank * sizeof(ULONG));
        if (!(Kind & SMMU_BANK_STAGES) || (Kind & SMMU_BANK_MASK) == SMMU_BANK_UNUSED)
            break;
    }
    /* The banks are in the second half */
    Context = ((1UL << (((Id1 >> 28) & 7) + 1)) + Bank) * PageSize;
    if (Free == Entries || Bank == Banks || Context > Size - PageSize)
        return STATUS_INSUFFICIENT_RESOURCES;

    FdtSmmuWrite(Base, Kinds + SMMU_BANK_KIND + Bank * sizeof(ULONG), (Kind & ~SMMU_BANK_MASK) | SMMU_BANK_STAGE_1);
    FdtSmmuWrite(Base, Kinds + SMMU_BANK_KIND_2 + Bank * sizeof(ULONG),
                 FdtSmmuRead(Base, Kinds + SMMU_BANK_KIND_2 + Bank * sizeof(ULONG)) | SMMU_BANK_64BIT);
    FdtSmmuWrite(Base, Context + SMMU_TABLE_0, 0);
    FdtSmmuWrite(Base, Context + SMMU_TABLE_1, 0);
    FdtSmmuWrite(Base, Context + SMMU_MEMORY_KINDS_0, 0);
    FdtSmmuWrite(Base, Context + SMMU_MEMORY_KINDS_1, 0);
    FdtSmmuWrite(Base, Context + SMMU_CONTROL, SMMU_CONTROL_PASS);
    FdtSmmuWrite(Base, Context + SMMU_TABLE_CONTROL, 0);
    KeMemoryBarrier();
    /* The route comes first: the entry works as soon as it is valid */
    FdtSmmuWrite(Base, SMMU_ROUTE + Free * sizeof(ULONG), Bank);
    KeMemoryBarrier();
    FdtSmmuWrite(Base, SMMU_MATCH + Free * sizeof(ULONG), Match | SMMU_MATCH_VALID);
    KeMemoryBarrier();
    DPRINT("fdtdrv: stream %lx goes to bank %lu\n", Match, Bank);
    return STATUS_SUCCESS;
}

/* FIXME: the device can reach all memory. A driver of the unit should give each device only its own buffers. */
NTSTATUS
NTAPI
FdtDriverPassStreams(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node)
{
    ULONG Length, Unit, Size, Index;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG64 Cells[3];
    const VOID *Value;
    PUCHAR Base;

    PAGED_CODE();
    Value = FdtGetProperty(&Tree->Fdt, Node, "iommus", &Length);
    if (!Value)
        return STATUS_SUCCESS;
    /* Each entry: the unit, the stream, and the bits of the stream that do not matter */
    if (!Length || Length % (RTL_NUMBER_OF(Cells) * sizeof(ULONG)))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (Index = 0; Index < Length / sizeof(ULONG) && NT_SUCCESS(Status); Index += RTL_NUMBER_OF(Cells))
    {
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        if (!FdtReadCells(Value, Length, Index, 1, &Cells[0]) || !FdtReadCells(Value, Length, Index + 1, 1, &Cells[1]) ||
            !FdtReadCells(Value, Length, Index + 2, 1, &Cells[2]))
        {
            break;
        }
        Unit = FdtDriverFindPhandle(Tree, (ULONG)Cells[0]);
        Base = (Unit == FDT_NO_NODE) ? NULL : FdtDriverMapReg(Tree, Unit, 0, NULL, &Size);
        if (!Base)
            break;
        Status = FdtSmmuPassStream(Base, Size, (ULONG)(Cells[1] & 0x7fff) | ((ULONG)(Cells[2] & 0x7fff) << 16));
        MmUnmapIoSpace(Base, Size);
    }
    return Status;
}
