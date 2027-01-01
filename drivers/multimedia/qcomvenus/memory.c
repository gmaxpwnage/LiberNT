/*
 * PROJECT:     LiberNT Qualcomm Venus Video Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Memory for the video hardware, which reaches nothing else
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomvenus.h"

/* Entries of the translation tables */
#define ENTRY_TABLE                 0x003ULL
#define ENTRY_PAGE                  0x003ULL
#define ENTRY_READ_WRITE            0x040ULL
#define ENTRY_ACCESSED              0x400ULL
#define ROOT_INDEX                  (VENUS_SPACE_BASE >> 30)

static
PULONG64
VenusCreateTable(VOID)
{
    PHYSICAL_ADDRESS Low, High, Boundary;
    PULONG64 Table;

    Low.QuadPart = 0;
    High.QuadPart = MAXLONGLONG;
    Boundary.QuadPart = 0;
    Table = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, Low, High, Boundary, MmNonCached);
    if (Table)
        RtlZeroMemory(Table, PAGE_SIZE);
    return Table;
}

static
VOID
VenusFreeTable(
    _Inout_ PULONG64 *Table)
{
    if (*Table)
        MmFreeContiguousMemorySpecifyCache(*Table, PAGE_SIZE, MmNonCached);
    *Table = NULL;
}

NTSTATUS
VenusSpaceCreate(
    _Inout_ PVENUS_DEVICE Device)
{
    ASSERT(!Device->Root);
    Device->Root = VenusCreateTable();
    Device->Directory = VenusCreateTable();
    Device->PageBits = ExAllocatePoolZero(NonPagedPoolNx, VENUS_SPACE_PAGES / 8, VENUS_TAG);
    if (!Device->Root || !Device->Directory || !Device->PageBits)
    {
        VenusSpaceDestroy(Device);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlInitializeBitMap(&Device->Pages, Device->PageBits, VENUS_SPACE_PAGES);
    Device->Root[ROOT_INDEX] = (ULONG64)MmGetPhysicalAddress(Device->Directory).QuadPart | ENTRY_TABLE;
    KeMemoryBarrier();
    return STATUS_SUCCESS;
}

VOID
VenusSpaceDestroy(
    _Inout_ PVENUS_DEVICE Device)
{
    ULONG Index;

    ASSERT(!Device->Bank.Unit);
    for (Index = 0; Index < VENUS_SPACE_TABLES; ++Index)
        VenusFreeTable(&Device->Tables[Index]);
    VenusFreeTable(&Device->Directory);
    VenusFreeTable(&Device->Root);
    if (Device->PageBits)
        ExFreePoolWithTag(Device->PageBits, VENUS_TAG);
    Device->PageBits = NULL;
}

static
NTSTATUS
VenusMap(
    _Inout_ PVENUS_DEVICE Device,
    _In_ PMDL Mdl,
    _In_ ULONG Count,
    _Out_ PULONG Address)
{
    PPFN_NUMBER Frames = MmGetMdlPfnArray(Mdl);
    ULONG First, Page, Index;
    NTSTATUS Status = STATUS_SUCCESS;

    ExAcquireFastMutex(&Device->SpaceLock);
    /* A page between two buffers stays free, so that an access past the end does not go unnoticed */
    First = RtlFindClearBitsAndSet(&Device->Pages, Count + 1, 0);
    if (First == MAXULONG)
    {
        ExReleaseFastMutex(&Device->SpaceLock);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    for (Index = First / VENUS_TABLE_ENTRIES; Index <= (First + Count) / VENUS_TABLE_ENTRIES; ++Index)
    {
        if (Device->Tables[Index])
            continue;
        Device->Tables[Index] = VenusCreateTable();
        if (!Device->Tables[Index])
        {
            RtlClearBits(&Device->Pages, First, Count + 1);
            Status = STATUS_INSUFFICIENT_RESOURCES;
            break;
        }
        KeMemoryBarrier();
        Device->Directory[Index] = (ULONG64)MmGetPhysicalAddress(Device->Tables[Index]).QuadPart | ENTRY_TABLE;
    }
    for (Index = 0; NT_SUCCESS(Status) && Index < Count; ++Index)
    {
        Page = First + Index;
        Device->Tables[Page / VENUS_TABLE_ENTRIES][Page % VENUS_TABLE_ENTRIES] =
            ((ULONG64)Frames[Index] << PAGE_SHIFT) | ENTRY_PAGE | ENTRY_READ_WRITE | ENTRY_ACCESSED;
    }
    KeMemoryBarrier();
    ExReleaseFastMutex(&Device->SpaceLock);
    *Address = VENUS_SPACE_BASE + (First << PAGE_SHIFT);
    return Status;
}

static
VOID
VenusUnmap(
    _Inout_ PVENUS_DEVICE Device,
    _In_ ULONG Address,
    _In_ ULONG Count)
{
    ULONG First = (Address - VENUS_SPACE_BASE) >> PAGE_SHIFT, Page, Index;

    ASSERT(Address >= VENUS_SPACE_BASE && First + Count < VENUS_SPACE_PAGES);
    ExAcquireFastMutex(&Device->SpaceLock);
    for (Index = 0; Index < Count; ++Index)
    {
        Page = First + Index;
        Device->Tables[Page / VENUS_TABLE_ENTRIES][Page % VENUS_TABLE_ENTRIES] = 0;
    }
    FdtDriverFlushBank(&Device->Bank);
    RtlClearBits(&Device->Pages, First, Count + 1);
    ExReleaseFastMutex(&Device->SpaceLock);
}

NTSTATUS
VenusAllocate(
    _Inout_ PVENUS_HARDWARE Hardware,
    _In_ ULONG Size,
    _In_ VENUS_USE Use,
    _Out_ PVENUS_MEMORY Memory)
{
    MEMORY_CACHING_TYPE Caching = Use == VenusForReading ? MmCached : MmWriteCombined;
    PHYSICAL_ADDRESS Low, High, Skip;
    NTSTATUS Status;
    PMDL Mdl;

    RtlZeroMemory(Memory, sizeof(*Memory));
    Size = (ULONG)ROUND_TO_PAGES(Size);
    ASSERT(Size);
    Low.QuadPart = 0;
    High.QuadPart = MAXLONGLONG;
    Skip.QuadPart = 0;
    Mdl = MmAllocatePagesForMdlEx(Low, High, Skip, Size, Caching, MM_ALLOCATE_FULLY_REQUIRED);
    if (!Mdl)
        return STATUS_INSUFFICIENT_RESOURCES;
    if (Use != VenusForFirmware)
    {
        Memory->Data = MmMapLockedPagesSpecifyCache(Mdl, KernelMode, Caching, NULL, FALSE, NormalPagePriority | MdlMappingNoExecute);
        if (!Memory->Data)
        {
            MmFreePagesFromMdl(Mdl);
            ExFreePool(Mdl);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    }
    /* What the processor still has of these pages must not reach the memory later */
    if (Use == VenusForReading)
        KeFlushIoBuffers(Mdl, FALSE, TRUE);
    Status = VenusMap(Hardware->Owner, Mdl, Size >> PAGE_SHIFT, &Memory->Address);
    if (!NT_SUCCESS(Status))
    {
        if (Memory->Data)
            MmUnmapLockedPages(Memory->Data, Mdl);
        MmFreePagesFromMdl(Mdl);
        ExFreePool(Mdl);
        RtlZeroMemory(Memory, sizeof(*Memory));
        return Status;
    }
    Memory->Size = Size;
    Memory->Owner = Mdl;
    return STATUS_SUCCESS;
}

VOID
VenusFree(
    _Inout_ PVENUS_HARDWARE Hardware,
    _Inout_ PVENUS_MEMORY Memory)
{
    PMDL Mdl = Memory->Owner;

    if (!Mdl)
        return;
    VenusUnmap(Hardware->Owner, Memory->Address, Memory->Size >> PAGE_SHIFT);
    if (Memory->Data)
        MmUnmapLockedPages(Memory->Data, Mdl);
    MmFreePagesFromMdl(Mdl);
    ExFreePool(Mdl);
    RtlZeroMemory(Memory, sizeof(*Memory));
}

VOID
VenusInvalidate(
    _In_ PVENUS_HARDWARE Hardware,
    _In_ const VENUS_MEMORY *Memory)
{
    UNREFERENCED_PARAMETER(Hardware);
    KeFlushIoBuffers(Memory->Owner, TRUE, TRUE);
}
