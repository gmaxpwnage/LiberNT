/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Adreno address tables, start-up messages and packet headers match what the hardware accepted
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#define __dsb(Type)
#define _ARM64_BARRIER_SY 15
#include "drivers/directx/qcomadreno/hfi.c"
#include "drivers/directx/qcomadreno/memory.c"
#include <hostrt.h>
#include <stdlib.h>

#define MAX_LIVE 64

static PVOID Live[MAX_LIVE];
static LONG FailAfter = MAXLONG;

ULONG __cdecl DbgPrint(PCSTR Format, ...)
{
    return 0;
}

PVOID NTAPI MmAllocateContiguousMemorySpecifyCache(SIZE_T Bytes, PHYSICAL_ADDRESS Low, PHYSICAL_ADDRESS High,
                                                   PHYSICAL_ADDRESS Boundary, MEMORY_CACHING_TYPE Type)
{
    ULONG Index;

    if (FailAfter-- <= 0)
        return NULL;
    for (Index = 0; Live[Index]; ++Index)
        ;
    Live[Index] = aligned_alloc(PAGE_SIZE, Bytes);
    return Live[Index];
}

VOID NTAPI MmFreeContiguousMemorySpecifyCache(PVOID Address, SIZE_T Bytes, MEMORY_CACHING_TYPE Type)
{
    ULONG Index;

    for (Index = 0; Index < MAX_LIVE && Live[Index] != Address; ++Index)
        ;
    HOST_CHECK_MSG(Index < MAX_LIVE, "a table was freed twice");
    Live[Index] = NULL;
    free(Address);
}

PHYSICAL_ADDRESS NTAPI MmGetPhysicalAddress(PVOID Address)
{
    PHYSICAL_ADDRESS Physical;

    Physical.QuadPart = (LONGLONG)(ULONG_PTR)Address;
    return Physical;
}

static ULONG LiveCount(VOID)
{
    ULONG Index, Count = 0;

    for (Index = 0; Index < MAX_LIVE; ++Index)
        Count += Live[Index] != NULL;
    return Count;
}

/* What the translation unit does with a 39-bit address and 4 KB pages */
static ULONG64 Walk(PADR_SPACE Space, ULONG64 Address)
{
    PULONG64 Table = (PULONG64)(ULONG_PTR)Space->Root->Physical;
    ULONG64 Entry = 0;
    LONG Shift;

    for (Shift = 30; Shift >= 12; Shift -= 9)
    {
        Entry = Table[(Address >> Shift) & 511];
        if ((Entry & 3) != 3)
            return 0;
        Table = (PULONG64)(ULONG_PTR)(Entry & 0xfffffffff000ULL);
    }
    return Entry;
}

static ULONG Hash(const volatile ULONG *Data, ULONG Count)
{
    ULONG Value = 0x811c9dc5;

    while (Count--)
        Value = (Value ^ *Data++) * 0x01000193;
    return Value;
}

static VOID TestSpace(VOID)
{
    static const ULONG Base = 0x801ff000;
    struct { MDL Mdl; PFN_NUMBER Frames[4]; } Pages = { 0 };
    ADR_SPACE Space;
    ULONG Tables;

    Pages.Mdl.ByteCount = 4 * PAGE_SIZE;
    Pages.Frames[0] = 0x100123;
    Pages.Frames[1] = 0x90001;
    Pages.Frames[2] = 0x17e2bf;
    Pages.Frames[3] = 0x80000;
    HOST_CHECK(NT_SUCCESS(AdrSpaceCreate(&Space)));
    HOST_CHECK(NT_SUCCESS(AdrSpaceMap(&Space, Base, &Pages.Mdl, PAGE_SIZE, 3 * PAGE_SIZE, ADR_PTE_READ_WRITE)));
    HOST_CHECK_MSG(Walk(&Space, Base) == 0x90001443ULL, "the first page is wrong");
    HOST_CHECK_MSG(Walk(&Space, Base + PAGE_SIZE) == 0x17e2bf443ULL, "a page past a 2 MB edge is wrong");
    HOST_CHECK(Walk(&Space, Base + 2 * PAGE_SIZE) == 0x80000443ULL);
    HOST_CHECK(!Walk(&Space, Base + 3 * PAGE_SIZE) && !Walk(&Space, Base - PAGE_SIZE));
    AdrSpaceUnmap(&Space, Base + PAGE_SIZE, PAGE_SIZE);
    HOST_CHECK(Walk(&Space, Base) && !Walk(&Space, Base + PAGE_SIZE) && Walk(&Space, Base + 2 * PAGE_SIZE));
    HOST_CHECK(NT_SUCCESS(AdrSpaceMap(&Space, 0xfffff000, &Pages.Mdl, 0, PAGE_SIZE, ADR_PTE_READ_ONLY)));
    HOST_CHECK_MSG(Walk(&Space, 0xfffff000) == 0x1001234c3ULL, "the last page below 4 GB is wrong");
    HOST_CHECK(NT_SUCCESS(AdrSpaceMap(&Space, Base + PAGE_SIZE, &Pages.Mdl, PAGE_SIZE, PAGE_SIZE,
                                      ADR_PTE_READ_WRITE | ADR_PTE_COHERENT)));
    HOST_CHECK_MSG(Walk(&Space, Base + PAGE_SIZE) == 0x90001647ULL, "a page shared with the caches is wrong");

    Tables = LiveCount();
    FailAfter = 1;
    HOST_CHECK(!NT_SUCCESS(AdrSpaceMap(&Space, 0xa01ff000, &Pages.Mdl, 0, 2 * PAGE_SIZE, ADR_PTE_READ_WRITE)));
    FailAfter = MAXLONG;
    HOST_CHECK_MSG(!Walk(&Space, 0xa01ff000), "a failed mapping stayed behind");
    HOST_CHECK(LiveCount() == Tables + 1);
    AdrSpaceDestroy(&Space);
    HOST_CHECK_MSG(!LiveCount(), "tables were not freed");
    AdrSpaceDestroy(&Space);
}

/* Lengths and fingerprints of the queue image a Pixel 3a's management processor answered without errors */
static VOID TestMessages(VOID)
{
    static const ULONG End[ADR_HFI_MESSAGES] = { 0x5, 0x7, 0x32, 0xd2, 0xd3 };
    ULONG Queue[0xd3 + ADR_HFI_MAX_DWORDS], Table[42];
    ULONG Index, Position = 0;

    for (Index = 0; Index < ADR_HFI_MESSAGES; ++Index)
    {
        Position += AdrHfiBuildMessage(Index, Queue + Position);
        HOST_CHECK_MSG(Position == End[Index], "a start-up message has the wrong length");
    }
    HOST_CHECK_MSG(Hash(Queue, Position) == 0x6d0106ae, "the start-up messages changed");
    AdrHfiInitializeQueues(Table);
    HOST_CHECK_MSG(Hash(Table, 42) == 0x340e34f8, "the queue table changed");
}

int main(void)
{
    TestSpace();
    TestMessages();
    HOST_CHECK(AdrPacketHeader(ADR_CP_ME_INIT, 8) == 0x70c80008);
    HOST_CHECK(AdrPacketHeader(ADR_CP_SET_SECURE_MODE, 1) == 0x70e60001);
    HOST_CHECK(AdrPacketHeader(ADR_CP_MEM_WRITE, 3) == 0x703d8003);
    return HOST_CHECK_DONE();
}
