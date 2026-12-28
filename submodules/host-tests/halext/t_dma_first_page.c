/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A finished device read drops the stale cache lines of every page, also without a virtual address
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#undef NDEBUG
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define NTAPI
#define VOID void
#define _In_
#define TRUE 1
#define FALSE 0
#define PAGE_SIZE 4096u
#define PAGE_SHIFT 12
#define MDL_IO_SPACE 0x800
#define ARM64_DSB(Kind) ((void)0)
#define RtlCopyMemory memcpy
#define MAXULONG_PTR UINTPTR_MAX
#define UNREFERENCED_PARAMETER(Parameter) ((void)(Parameter))
#define ADDRESS_AND_SIZE_TO_SPAN_PAGES(Va, Size) ((ULONG)((((uintptr_t)(Va) & (PAGE_SIZE - 1)) + (Size) + PAGE_SIZE - 1) >> PAGE_SHIFT))
#define MmGetMdlPfnArray(Mdl) ((Mdl)->Pages)
#define MmGetMdlVirtualAddress(Mdl) ((PVOID)((uintptr_t)(Mdl)->StartVa + (Mdl)->ByteOffset))
#define HAL_ARM64_MAP_REG_SIGNATURE 1
#define PAGES 4

typedef int BOOLEAN;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef uintptr_t ULONG_PTR, PFN_NUMBER, *PPFN_NUMBER;
typedef unsigned char *PUCHAR;
typedef void *PVOID;
typedef struct { ULONGLONG QuadPart; } PHYSICAL_ADDRESS;
typedef struct { BOOLEAN Coherent; } *PADAPTER_OBJECT;
typedef struct { PVOID StartVa; ULONG ByteOffset, ByteCount, MdlFlags; PFN_NUMBER Pages[PAGES]; } MDL, *PMDL;
typedef struct
{
    PVOID OriginalVa, MappedVa, BounceBuffer;
    ULONG Length;
    BOOLEAN UsesBounceBuffer, WriteToDevice, CopyBackDone;
} HAL_ARM64_MAP_REGISTER_ENTRY, *PHAL_ARM64_MAP_REGISTER_ENTRY;
typedef struct { ULONG Signature, NumberOfMapRegisters; HAL_ARM64_MAP_REGISTER_ENTRY Registers[1]; } HAL_ARM64_MAP_REGISTER_BASE, *PHAL_ARM64_MAP_REGISTER_BASE;

static ULONG Invalidated[PAGES], Cleaned[PAGES];
static ULONG Direct;

static PVOID HalpPhysicalAlias(ULONGLONG Physical)
{
    return (PVOID)(uintptr_t)Physical;
}

static BOOLEAN HalpArm64DmaCoherent(PADAPTER_OBJECT Adapter)
{
    return Adapter->Coherent;
}

static void Count(ULONG *Bytes, PVOID Address, ULONG Length)
{
    uintptr_t Page = ((uintptr_t)Address >> PAGE_SHIFT) - 0x100;

    assert(Address);
    if (Page >= PAGES)
    {
        Direct += Length;
        return;
    }
    Bytes[Page] += Length;
}

#define HalpArm64InvalidateDcacheRange(Address, Length) Count(Invalidated, Address, Length)
#define HalpArm64CleanDcacheRange(Address, Length) Count(Cleaned, Address, Length)
#include "dma_first_page_code.h"

static void Finish(uintptr_t Base, BOOLEAN Write, ULONG Flags, BOOLEAN Coherent)
{
    MDL Mdl = {(PVOID)Base, 0, PAGES * PAGE_SIZE, Flags, {0x100, 0x101, 0x102, 0x103}};
    struct { BOOLEAN Coherent; } Adapter = {Coherent};
    ULONG Page;

    memset(Invalidated, 0, sizeof(Invalidated));
    memset(Cleaned, 0, sizeof(Cleaned));
    Direct = 0;
    for (Page = 0; Page < PAGES; ++Page)
        assert(IoFlushAdapterBuffers((PADAPTER_OBJECT)&Adapter, &Mdl, NULL, (PVOID)(Base + Page * PAGE_SIZE), PAGE_SIZE, Write));
}

int main(void)
{
    ULONG Page;

    /* The file cache reads into page frames that have no virtual address, so its first page is at address zero */
    Finish(0, FALSE, 0, FALSE);
    for (Page = 0; Page < PAGES; ++Page)
        assert(Invalidated[Page] == PAGE_SIZE && !Cleaned[Page]);
    Finish(0, TRUE, 0, FALSE);
    for (Page = 0; Page < PAGES; ++Page)
        assert(Cleaned[Page] == PAGE_SIZE && !Invalidated[Page]);
    Finish(0x7000000, FALSE, 0, FALSE);
    for (Page = 0; Page < PAGES; ++Page)
        assert(Invalidated[Page] == PAGE_SIZE);

    /* Without page frames there is only the address, and zero is none */
    Finish(0, FALSE, MDL_IO_SPACE, FALSE);
    assert(Direct == (PAGES - 1) * PAGE_SIZE);
    Finish(0, FALSE, 0, TRUE);
    assert(!Invalidated[0] && !Invalidated[1] && !Direct);
    return 0;
}
