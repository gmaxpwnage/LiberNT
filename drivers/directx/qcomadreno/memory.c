/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Graphics address spaces and the address translation unit
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "adreno.h"

#define ADR_SMMU_CONTEXT(Bank)      (0x8000 + (Bank) * 0x1000)
#define ADR_SMMU_STREAM_MATCH(Bank) (0x800 + (Bank) * sizeof(ULONG))
#define ADR_SMMU_STREAM_ROUTE(Bank) (0xc00 + (Bank) * sizeof(ULONG))
#define ADR_SMMU_BANK_TYPE(Bank)    (0x1000 + (Bank) * sizeof(ULONG))
#define ADR_SMMU_BANK_FORMAT(Bank)  (0x1800 + (Bank) * sizeof(ULONG))
#define ADR_SMMU_STREAM_VALID       0x80000000UL
#define ADR_SMMU_BANK_STAGE_ONE     0x1f300
#define ADR_SMMU_BANK_64BIT         1

#define ADR_BANK_CONTROL            0x000
#define ADR_BANK_TCR2               0x010
#define ADR_BANK_TTBR0_LOW          0x020
#define ADR_BANK_TTBR0_HIGH         0x024
#define ADR_BANK_TCR                0x030
#define ADR_BANK_MAIR0              0x038
#define ADR_BANK_MAIR1              0x03c
#define ADR_BANK_FAULT_STATUS       0x058
#define ADR_BANK_FAULT_LOW          0x060
#define ADR_BANK_FAULT_HIGH         0x064
#define ADR_BANK_TLB_INVALIDATE_ALL 0x618
#define ADR_BANK_TLB_SYNC           0x7f0
#define ADR_BANK_TLB_STATUS         0x7f4

#define ADR_BANK_CONTROL_ENABLE     0x127
#define ADR_BANK_TCR_39BIT_4K       0x00800019
#define ADR_BANK_TCR2_VALUE         0x38001
#define ADR_BANK_MAIR_VALUE         0xff44
#define ADR_BANK_FAULT_FLAGS        0x800001ff
#define ADR_BANK_SYNC_POLLS         10000

static
PADR_TABLE
AdrTableCreate(
    _Inout_ PADR_SPACE Space)
{
    PHYSICAL_ADDRESS Low, High, Boundary;
    PADR_TABLE Table;

    Low.QuadPart = 0;
    High.QuadPart = MAXLONGLONG;
    Boundary.QuadPart = 0;
    Table = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Table), ADR_TAG);
    if (!Table)
        return NULL;
    Table->Entries = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, Low, High, Boundary, MmNonCached);
    if (!Table->Entries)
    {
        ExFreePoolWithTag(Table, ADR_TAG);
        return NULL;
    }
    RtlZeroMemory(Table->Entries, PAGE_SIZE);
    Table->Physical = (ULONG64)MmGetPhysicalAddress(Table->Entries).QuadPart;
    InsertTailList(&Space->Tables, &Table->Link);
    return Table;
}

NTSTATUS
AdrSpaceCreate(
    _Out_ PADR_SPACE Space)
{
    InitializeListHead(&Space->Tables);
    Space->Root = AdrTableCreate(Space);
    return Space->Root ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

VOID
AdrSpaceDestroy(
    _Inout_ PADR_SPACE Space)
{
    PADR_TABLE Table;

    if (!Space->Root)
        return;
    while (!IsListEmpty(&Space->Tables))
    {
        Table = CONTAINING_RECORD(RemoveHeadList(&Space->Tables), ADR_TABLE, Link);
        MmFreeContiguousMemorySpecifyCache(Table->Entries, PAGE_SIZE, MmNonCached);
        ExFreePoolWithTag(Table, ADR_TAG);
    }
    Space->Root = NULL;
}

static
PULONG64
AdrSpaceEntry(
    _Inout_ PADR_SPACE Space,
    _In_ ULONG Address,
    _In_ BOOLEAN Create)
{
    PADR_TABLE Table = Space->Root, Child;
    ULONG Level, Index;

    for (Level = 0; Level < ADR_LEVELS - 1; ++Level)
    {
        Index = AdrTableIndex(Address, Level);
        Child = Table->Child[Index];
        if (!Child)
        {
            if (!Create)
                return NULL;
            Child = AdrTableCreate(Space);
            if (!Child)
                return NULL;
            Table->Child[Index] = Child;
            __dsb(_ARM64_BARRIER_SY);
            Table->Entries[Index] = Child->Physical | ADR_PTE_TABLE;
        }
        Table = Child;
    }
    return &Table->Entries[AdrTableIndex(Address, ADR_LEVELS - 1)];
}

/* Mapping reserved addresses cannot fail */
NTSTATUS
AdrSpaceReserve(
    _Inout_ PADR_SPACE Space,
    _In_ ULONG Address,
    _In_ ULONG Length)
{
    ULONG At;

    for (At = 0; At < Length; At += PAGE_SIZE)
    {
        if (!AdrSpaceEntry(Space, Address + At, TRUE))
            return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

VOID
AdrSpaceUnmap(
    _Inout_ PADR_SPACE Space,
    _In_ ULONG Address,
    _In_ ULONG Length)
{
    PULONG64 Entry;
    ULONG At;

    for (At = 0; At < Length; At += PAGE_SIZE)
    {
        Entry = AdrSpaceEntry(Space, Address + At, FALSE);
        if (Entry)
            *Entry = 0;
    }
    __dsb(_ARM64_BARRIER_SY);
}

NTSTATUS
AdrSpaceMap(
    _Inout_ PADR_SPACE Space,
    _In_ ULONG Address,
    _In_ PMDL Mdl,
    _In_ ULONG Offset,
    _In_ ULONG Length,
    _In_ ULONG64 Access)
{
    PPFN_NUMBER Frames = MmGetMdlPfnArray(Mdl);
    PULONG64 Entry;
    ULONG At;

    NT_ASSERT(!((Address | Offset | Length) & (PAGE_SIZE - 1)));
    NT_ASSERT(Offset + Length <= MmGetMdlByteCount(Mdl));
    for (At = 0; At < Length; At += PAGE_SIZE)
    {
        Entry = AdrSpaceEntry(Space, Address + At, TRUE);
        if (!Entry)
        {
            AdrSpaceUnmap(Space, Address, At);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        *Entry = ((ULONG64)Frames[(Offset + At) >> PAGE_SHIFT] << PAGE_SHIFT) | ADR_PTE_PAGE | ADR_PTE_ACCESSED | Access;
    }
    __dsb(_ARM64_BARRIER_SY);
    return STATUS_SUCCESS;
}

PMDL
AdrAllocatePages(
    _In_ SIZE_T Size,
    _In_ MEMORY_CACHING_TYPE Caching)
{
    PHYSICAL_ADDRESS Low, High, Skip;

    Low.QuadPart = 0;
    High.QuadPart = MAXLONGLONG;
    Skip.QuadPart = 0;
    return MmAllocatePagesForMdlEx(Low, High, Skip, Size, Caching, MM_ALLOCATE_FULLY_REQUIRED);
}

VOID
AdrFreePages(
    _In_ PMDL Mdl)
{
    MmFreePagesFromMdl(Mdl);
    ExFreePool(Mdl);
}

VOID
AdrBankFlush(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ ULONG Bank)
{
    ULONG Context = ADR_SMMU_CONTEXT(Bank), Poll;

    __dsb(_ARM64_BARRIER_SY);
    AdrWrite(&Adapter->Smmu, Context + ADR_BANK_TLB_INVALIDATE_ALL, 0);
    AdrWrite(&Adapter->Smmu, Context + ADR_BANK_TLB_SYNC, 0);
    for (Poll = 0; Poll < ADR_BANK_SYNC_POLLS; ++Poll)
    {
        if (!(AdrRead(&Adapter->Smmu, Context + ADR_BANK_TLB_STATUS) & 1))
            return;
        KeStallExecutionProcessor(1);
    }
    DPRINT1("qcomadreno: translation bank %lu did not finish its invalidation\n", Bank);
}

VOID
AdrBankSwitch(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ ULONG Bank,
    _In_ PADR_SPACE Space)
{
    ULONG Context = ADR_SMMU_CONTEXT(Bank);

    AdrWrite(&Adapter->Smmu, Context + ADR_BANK_TTBR0_LOW, (ULONG)Space->Root->Physical);
    AdrWrite(&Adapter->Smmu, Context + ADR_BANK_TTBR0_HIGH, (ULONG)(Space->Root->Physical >> 32));
    AdrBankFlush(Adapter, Bank);
}

VOID
AdrBankStart(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ ULONG Bank,
    _In_ ULONG Stream,
    _In_ PADR_SPACE Space)
{
    ULONG Context = ADR_SMMU_CONTEXT(Bank);

    AdrWrite(&Adapter->Smmu, Context + ADR_BANK_MAIR0, ADR_BANK_MAIR_VALUE);
    AdrWrite(&Adapter->Smmu, Context + ADR_BANK_MAIR1, 0);
    AdrWrite(&Adapter->Smmu, Context + ADR_BANK_TCR, ADR_BANK_TCR_39BIT_4K);
    AdrWrite(&Adapter->Smmu, Context + ADR_BANK_TCR2, ADR_BANK_TCR2_VALUE);
    AdrWrite(&Adapter->Smmu, Context + ADR_BANK_FAULT_STATUS, MAXULONG);
    AdrWrite(&Adapter->Smmu, ADR_SMMU_BANK_FORMAT(Bank), ADR_SMMU_BANK_64BIT);
    AdrWrite(&Adapter->Smmu, ADR_SMMU_BANK_TYPE(Bank), ADR_SMMU_BANK_STAGE_ONE);
    AdrBankSwitch(Adapter, Bank, Space);
    AdrWrite(&Adapter->Smmu, Context + ADR_BANK_CONTROL, ADR_BANK_CONTROL_ENABLE);
    AdrWrite(&Adapter->Smmu, ADR_SMMU_STREAM_ROUTE(Bank), Bank);
    AdrWrite(&Adapter->Smmu, ADR_SMMU_STREAM_MATCH(Bank), ADR_SMMU_STREAM_VALID | Stream);
}

ULONG
AdrBankReportFault(
    _Inout_ PADR_ADAPTER Adapter,
    _In_ ULONG Bank)
{
    ULONG Context = ADR_SMMU_CONTEXT(Bank);
    ULONG Fault = AdrRead(&Adapter->Smmu, Context + ADR_BANK_FAULT_STATUS) & ADR_BANK_FAULT_FLAGS;

    if (Fault)
    {
        Adapter->Report.FaultStatus = Fault;
        Adapter->Report.FaultAddress = ((ULONG64)AdrRead(&Adapter->Smmu, Context + ADR_BANK_FAULT_HIGH) << 32) |
                                       AdrRead(&Adapter->Smmu, Context + ADR_BANK_FAULT_LOW);
        DPRINT1("qcomadreno: translation bank %lu fault %08lx at %I64x\n", Bank, Fault, Adapter->Report.FaultAddress);
        AdrWrite(&Adapter->Smmu, Context + ADR_BANK_FAULT_STATUS, MAXULONG);
        ++Adapter->Report.Faults;
    }
    return Fault;
}
