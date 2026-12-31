/*
 * PROJECT:     LiberNT Phone Firmware Import
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Partitions of the phone, and Android's logical partitions inside of them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "precomp.h"

#define GPT_SIGNATURE               0x5452415020494645ULL
#define GPT_ENTRY_SIZE              128

/* The description of the logical partitions follows two copies of the geometry, which start at byte 4096 */
#define LOGICAL_GEOMETRY_OFFSET     4096
#define LOGICAL_TABLES_OFFSET       12288
#define LOGICAL_GEOMETRY_MAGIC      0x616c4467
#define LOGICAL_HEADER_MAGIC        0x414c5030
#define LOGICAL_VERSION             10
#define LOGICAL_HEADER_SIZE         128
#define LOGICAL_TABLES_LIMIT        0x40000
#define LOGICAL_NAME_LENGTH         36
#define LOGICAL_ADDS_SLOT           0x2     /* attribute of a partition: its name lacks the slot */
#define LOGICAL_DEVICE_ADDS_SLOT    0x1
#define LOGICAL_LINEAR              0

typedef struct _GPT_HEADER
{
    ULONG64 Signature;
    ULONG Revision;
    ULONG HeaderSize;
    ULONG HeaderCheck;
    ULONG Reserved;
    ULONG64 Current;
    ULONG64 Backup;
    ULONG64 FirstUsable;
    ULONG64 LastUsable;
    GUID Disk;
    ULONG64 Entries;
    ULONG EntryCount;
    ULONG EntrySize;
} GPT_HEADER;
C_ASSERT(FIELD_OFFSET(GPT_HEADER, Entries) == 72);

typedef struct _GPT_ENTRY
{
    GUID Type;
    GUID Id;
    ULONG64 First;
    ULONG64 Last;
    ULONG64 Attributes;
    WCHAR Name[36];
} GPT_ENTRY;
C_ASSERT(sizeof(GPT_ENTRY) == GPT_ENTRY_SIZE);

typedef struct _LOGICAL_GEOMETRY
{
    ULONG Magic;
    ULONG Size;
    UCHAR Hash[32];
    ULONG TablesLimit;
    ULONG SlotCount;
    ULONG BlockSize;
} LOGICAL_GEOMETRY;
C_ASSERT(sizeof(LOGICAL_GEOMETRY) == 52);

typedef struct _LOGICAL_TABLE
{
    ULONG Offset;
    ULONG Count;
    ULONG EntrySize;
} LOGICAL_TABLE;

typedef struct _LOGICAL_HEADER
{
    ULONG Magic;
    USHORT Major;
    USHORT Minor;
    ULONG HeaderSize;
    UCHAR HeaderHash[32];
    ULONG TablesSize;
    UCHAR TablesHash[32];
    LOGICAL_TABLE Partitions;
    LOGICAL_TABLE Extents;
    LOGICAL_TABLE Groups;
    LOGICAL_TABLE Devices;
} LOGICAL_HEADER;
C_ASSERT(sizeof(LOGICAL_HEADER) == LOGICAL_HEADER_SIZE);

typedef struct _LOGICAL_PARTITION
{
    CHAR Name[LOGICAL_NAME_LENGTH];
    ULONG Attributes;
    ULONG FirstExtent;
    ULONG ExtentCount;
    ULONG Group;
} LOGICAL_PARTITION;
C_ASSERT(sizeof(LOGICAL_PARTITION) == 52);

typedef struct _LOGICAL_EXTENT
{
    ULONG64 Sectors;
    ULONG Kind;
    ULONG FirstSectorLow;
    ULONG FirstSectorHigh;
    ULONG Device;
} LOGICAL_EXTENT;
C_ASSERT(sizeof(LOGICAL_EXTENT) == 24);

typedef struct _LOGICAL_DEVICE
{
    ULONG64 FirstSector;
    ULONG Alignment;
    ULONG AlignmentOffset;
    ULONG64 Size;
    CHAR Name[LOGICAL_NAME_LENGTH];
    ULONG Flags;
} LOGICAL_DEVICE;
C_ASSERT(sizeof(LOGICAL_DEVICE) == 64);

static
NTSTATUS
FwiReadPartitions(
    _Inout_ PFWI_DISK Disk,
    _Out_writes_bytes_(FWI_BLOCK_LIMIT) PUCHAR Block)
{
    const GPT_HEADER *Header = (const GPT_HEADER *)Block;
    const GPT_ENTRY *Entry;
    ULONG64 Entries, LastUsable;
    ULONG Count, Index;
    PFWI_PARTITION Partition;
    NTSTATUS Status;

    Status = Disk->Read(Disk->Context, FWI_SECTOR_SIZE, Block, FWI_SECTOR_SIZE);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Header->Signature != GPT_SIGNATURE || Header->EntrySize != GPT_ENTRY_SIZE || Header->Entries < 2 ||
        Header->Entries > Header->LastUsable || Header->LastUsable > MAXLONGLONG / FWI_SECTOR_SIZE)
    {
        return STATUS_UNRECOGNIZED_VOLUME;
    }
    Entries = Header->Entries * FWI_SECTOR_SIZE;
    LastUsable = Header->LastUsable;
    Count = min(Header->EntryCount, FWI_PARTITION_LIMIT);
    for (Index = 0; Index < Count; ++Index)
    {
        if (!(Index % (FWI_SECTOR_SIZE / GPT_ENTRY_SIZE)))
        {
            Status = Disk->Read(Disk->Context, Entries + Index * GPT_ENTRY_SIZE, Block, FWI_SECTOR_SIZE);
            if (!NT_SUCCESS(Status))
                return Status;
        }
        Entry = (const GPT_ENTRY *)Block + Index % (FWI_SECTOR_SIZE / GPT_ENTRY_SIZE);
        if (!Entry->First || Entry->Last < Entry->First || Entry->Last > LastUsable)
            continue;
        Partition = &Disk->Partitions[Disk->PartitionCount++];
        RtlCopyMemory(Partition->Name, Entry->Name, sizeof(Partition->Name));
        Partition->Offset = Entry->First * FWI_SECTOR_SIZE;
        Partition->Length = (Entry->Last - Entry->First + 1) * FWI_SECTOR_SIZE;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
FwiOpenDisk(
    _Out_ PFWI_DISK Disk,
    _In_ PFWI_READ Read,
    _In_ PVOID Context)
{
    PUCHAR Block;
    NTSTATUS Status;

    RtlZeroMemory(Disk, sizeof(*Disk));
    Disk->Read = Read;
    Disk->Context = Context;
    Block = FwiAllocate(FWI_BLOCK_LIMIT);
    if (!Block)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = FwiReadPartitions(Disk, Block);
    FwiFree(Block);
    return Status;
}

BOOLEAN
FwiFindPartition(
    _In_ PFWI_DISK Disk,
    _In_z_ PCSTR Name,
    _Out_ PFWI_VOLUME Volume)
{
    ULONG Index, Position;
    const WCHAR *Found;

    RtlZeroMemory(Volume, sizeof(*Volume));
    for (Index = 0; Index < Disk->PartitionCount; ++Index)
    {
        Found = Disk->Partitions[Index].Name;
        for (Position = 0; Position < RTL_NUMBER_OF(Disk->Partitions[Index].Name) && Name[Position] && Found[Position] == (UCHAR)Name[Position];)
            ++Position;
        if (Name[Position] || (Position < RTL_NUMBER_OF(Disk->Partitions[Index].Name) && Found[Position]))
            continue;
        Volume->Disk = Disk;
        Volume->ExtentCount = 1;
        Volume->Extents[0].Offset = Disk->Partitions[Index].Offset;
        Volume->Extents[0].Length = Disk->Partitions[Index].Length;
        return TRUE;
    }
    return FALSE;
}

NTSTATUS
FwiReadVolume(
    _In_ const FWI_VOLUME *Volume,
    _In_ ULONG64 Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    PUCHAR Target = Buffer;
    ULONG Index, Part;
    NTSTATUS Status;

    ASSERT(!(Offset % FWI_SECTOR_SIZE));
    ASSERT(!(Length % FWI_SECTOR_SIZE));
    for (Index = 0; Length && Index < Volume->ExtentCount; ++Index)
    {
        if (Offset >= Volume->Extents[Index].Length)
        {
            Offset -= Volume->Extents[Index].Length;
            continue;
        }
        Part = (ULONG)min(Length, Volume->Extents[Index].Length - Offset);
        Status = Volume->Disk->Read(Volume->Disk->Context, Volume->Extents[Index].Offset + Offset, Target, Part);
        if (!NT_SUCCESS(Status))
            return Status;
        Target += Part;
        Length -= Part;
        Offset = 0;
    }
    return Length ? STATUS_DISK_CORRUPT_ERROR : STATUS_SUCCESS;
}

/* Compares a name of the tables, to which the slot may have to be added */
static
BOOLEAN
FwiIsLogicalName(
    _In_reads_(LOGICAL_NAME_LENGTH) const CHAR *Found,
    _In_ BOOLEAN AddSlot,
    _In_ CHAR Slot,
    _In_z_ PCSTR Name)
{
    SIZE_T Length = 0;

    while (Length < LOGICAL_NAME_LENGTH && Found[Length])
        ++Length;
    if (strncmp(Found, Name, Length))
        return FALSE;
    Name += Length;
    if (AddSlot)
        return Name[0] == '_' && Name[1] == Slot && !Name[2];
    return !Name[0];
}

static
const VOID *
FwiLogicalEntry(
    _In_ const LOGICAL_HEADER *Header,
    _In_ const LOGICAL_TABLE *Table,
    _In_ ULONG Index)
{
    return (const UCHAR *)Header + Header->HeaderSize + Table->Offset + Index * Table->EntrySize;
}

static
BOOLEAN
FwiIsLogicalTable(
    _In_ const LOGICAL_HEADER *Header,
    _In_ const LOGICAL_TABLE *Table,
    _In_ ULONG EntrySize)
{
    return Table->EntrySize == EntrySize && !(Table->Offset % sizeof(ULONG)) && Table->Offset <= Header->TablesSize &&
           Table->Count <= (Header->TablesSize - Table->Offset) / EntrySize;
}

static
NTSTATUS
FwiMapLogical(
    _In_ PFWI_DISK Disk,
    _In_ const LOGICAL_HEADER *Header,
    _In_ ULONG Size,
    _In_z_ PCSTR Name,
    _In_ CHAR Slot,
    _Out_ PFWI_VOLUME Volume)
{
    const LOGICAL_PARTITION *Partition = NULL;
    CHAR DeviceName[LOGICAL_NAME_LENGTH + 3];
    LOGICAL_EXTENT Extent;
    LOGICAL_DEVICE Device;
    FWI_VOLUME Part;
    ULONG64 First;
    ULONG Index;

    if (Header->Magic != LOGICAL_HEADER_MAGIC || Header->Major != LOGICAL_VERSION || Header->HeaderSize < sizeof(*Header) ||
        (Header->HeaderSize % sizeof(ULONG)) || Header->HeaderSize > Size || Header->TablesSize > Size - Header->HeaderSize ||
        !FwiIsLogicalTable(Header, &Header->Partitions, sizeof(LOGICAL_PARTITION)) ||
        !FwiIsLogicalTable(Header, &Header->Extents, sizeof(LOGICAL_EXTENT)) ||
        !FwiIsLogicalTable(Header, &Header->Devices, sizeof(LOGICAL_DEVICE)))
    {
        return STATUS_UNRECOGNIZED_VOLUME;
    }
    for (Index = 0; Index < Header->Partitions.Count; ++Index)
    {
        Partition = FwiLogicalEntry(Header, &Header->Partitions, Index);
        if (FwiIsLogicalName(Partition->Name, !!(Partition->Attributes & LOGICAL_ADDS_SLOT), Slot, Name))
            break;
    }
    if (Index == Header->Partitions.Count)
        return STATUS_NOT_FOUND;
    if (!Partition->ExtentCount || Partition->ExtentCount > FWI_EXTENT_LIMIT || Partition->FirstExtent > Header->Extents.Count ||
        Partition->ExtentCount > Header->Extents.Count - Partition->FirstExtent)
    {
        return STATUS_DISK_CORRUPT_ERROR;
    }
    Volume->Disk = Disk;
    for (Index = 0; Index < Partition->ExtentCount; ++Index)
    {
        RtlCopyMemory(&Extent, FwiLogicalEntry(Header, &Header->Extents, Partition->FirstExtent + Index), sizeof(Extent));
        if (Extent.Kind != LOGICAL_LINEAR || Extent.Device >= Header->Devices.Count)
            return STATUS_NOT_SUPPORTED;
        RtlCopyMemory(&Device, FwiLogicalEntry(Header, &Header->Devices, Extent.Device), sizeof(Device));
        RtlZeroMemory(DeviceName, sizeof(DeviceName));
        RtlCopyMemory(DeviceName, Device.Name, sizeof(Device.Name));
        if (Device.Flags & LOGICAL_DEVICE_ADDS_SLOT)
        {
            strcat(DeviceName, "_");
            strncat(DeviceName, &Slot, 1);
        }
        if (!FwiFindPartition(Disk, DeviceName, &Part))
            return STATUS_NOT_FOUND;
        First = Extent.FirstSectorLow | ((ULONG64)Extent.FirstSectorHigh << 32);
        if (First > Part.Extents[0].Length / FWI_SECTOR_SIZE || Extent.Sectors > Part.Extents[0].Length / FWI_SECTOR_SIZE - First)
            return STATUS_DISK_CORRUPT_ERROR;
        Volume->Extents[Index].Offset = Part.Extents[0].Offset + First * FWI_SECTOR_SIZE;
        Volume->Extents[Index].Length = Extent.Sectors * FWI_SECTOR_SIZE;
    }
    Volume->ExtentCount = Partition->ExtentCount;
    return STATUS_SUCCESS;
}

/* On phones that were updated to logical partitions the tables are in the system partition of the same slot */
NTSTATUS
FwiFindLogical(
    _In_ PFWI_DISK Disk,
    _In_z_ PCSTR Name,
    _In_ CHAR Slot,
    _Out_ PFWI_VOLUME Volume)
{
    CHAR SystemName[] = "system_?";
    const LOGICAL_GEOMETRY *Geometry;
    ULONG Copy, Limit, Count;
    FWI_VOLUME System;
    PUCHAR Buffer;
    NTSTATUS Status;

    RtlZeroMemory(Volume, sizeof(*Volume));
    SystemName[sizeof(SystemName) - 2] = Slot;
    if (!FwiFindPartition(Disk, SystemName, &System))
        return STATUS_NOT_FOUND;
    Buffer = FwiAllocate(LOGICAL_TABLES_LIMIT);
    if (!Buffer)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = FwiReadVolume(&System, LOGICAL_GEOMETRY_OFFSET, Buffer, FWI_SECTOR_SIZE);
    if (!NT_SUCCESS(Status))
        goto Done;
    Geometry = (const LOGICAL_GEOMETRY *)Buffer;
    Limit = Geometry->TablesLimit;
    Count = Geometry->SlotCount;
    if (Geometry->Magic != LOGICAL_GEOMETRY_MAGIC || Limit < LOGICAL_HEADER_SIZE || Limit > LOGICAL_TABLES_LIMIT || (Limit % FWI_SECTOR_SIZE) ||
        !Count || Count > 4)
    {
        Status = STATUS_UNRECOGNIZED_VOLUME;
        goto Done;
    }
    /* One set for each slot, then the backups. The one of this slot is up to date. */
    for (Copy = 0; Copy < 2 * Count; ++Copy)
    {
        Status = FwiReadVolume(&System, LOGICAL_TABLES_OFFSET + (ULONG64)Limit * ((Copy / Count) * Count + (Slot - 'a' + Copy) % Count), Buffer, Limit);
        if (NT_SUCCESS(Status))
            Status = FwiMapLogical(Disk, (const LOGICAL_HEADER *)Buffer, Limit, Name, Slot, Volume);
        if (NT_SUCCESS(Status))
            break;
        RtlZeroMemory(Volume, sizeof(*Volume));
    }

Done:
    FwiFree(Buffer);
    return Status;
}
