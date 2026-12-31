/*
 * PROJECT:     LiberNT Phone Firmware Import
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Files in ext4 and FAT volumes, only for reading
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "precomp.h"

/* The volumes belong to Android: nothing here writes, not even to replay a journal */
#define EXT4_SUPER_OFFSET           1024
#define EXT4_MAGIC                  0xef53
#define EXT4_ROOT_INODE             2
#define EXT4_INODE_SIZE             128
#define EXT4_DESCRIPTOR_SIZE        32
#define EXT4_WIDE_DESCRIPTOR_SIZE   64
#define EXT4_NEEDS_FILE_TYPE        0x00002
#define EXT4_NEEDS_64_BIT           0x00080
/* File type, journal to replay, extents, 64 bit, flexible groups, large attributes, checksum seed, large folders,
 * encryption and letter case. The last two only concern folders and files that are marked. */
#define EXT4_KNOWN_NEEDS            (0x2 | 0x4 | 0x40 | 0x80 | 0x200 | 0x400 | 0x2000 | 0x4000 | 0x10000 | 0x20000)
#define EXT4_KIND_MASK              0xf000
#define EXT4_KIND_FOLDER            0x4000
#define EXT4_KIND_FILE              0x8000
#define EXT4_FLAG_ENCRYPTED         0x00000800
#define EXT4_FLAG_EXTENTS           0x00080000
#define EXT4_FLAG_INLINE            0x10000000
#define EXT4_EXTENT_MAGIC           0xf30a
#define EXT4_EXTENT_DEPTH_LIMIT     5
#define EXT4_EXTENT_EMPTY           0x8000  /* longer ones are reserved and read as zeros */

#define FAT_ENTRY_SIZE              32
#define FAT_FOLDER                  0x10
#define FAT_LABEL                   0x08    /* also set in the pieces of long names */
#define FAT_DELETED                 0xe5
#define FAT_FIRST_CLUSTER           2
#define FAT_16_LEAST                4085
#define FAT_16_MOST                 65524

typedef struct _EXT4_NODE
{
    USHORT Magic;
    USHORT Count;
    USHORT Limit;
    USHORT Depth;
    ULONG Generation;
} EXT4_NODE;
C_ASSERT(sizeof(EXT4_NODE) == 12);

/* In a node with deeper ones, Length, High and the low half of Low are the address of the next node, lowest part first */
typedef struct _EXT4_EXTENT
{
    ULONG First;
    USHORT Length;
    USHORT High;
    ULONG Low;
} EXT4_EXTENT;
C_ASSERT(sizeof(EXT4_EXTENT) == 12);

static
ULONG
FwiGet16(
    _In_ const UCHAR *Bytes)
{
    return Bytes[0] | (Bytes[1] << 8);
}

static
ULONG
FwiGet32(
    _In_ const UCHAR *Bytes)
{
    return FwiGet16(Bytes) | (FwiGet16(Bytes + 2) << 16);
}

static
NTSTATUS
FwiMountExt4(
    _In_reads_bytes_(FWI_BLOCK_LIMIT) const UCHAR *Start,
    _Inout_ PFWI_FILE_SYSTEM FileSystem)
{
    const UCHAR *Super = Start + EXT4_SUPER_OFFSET;
    ULONG Needs = FwiGet32(Super + 96);

    if (FwiGet16(Super + 56) != EXT4_MAGIC)
        return STATUS_UNRECOGNIZED_VOLUME;
    if (FwiGet32(Super + 24) > 2 || !(Needs & EXT4_NEEDS_FILE_TYPE) || (Needs & ~EXT4_KNOWN_NEEDS))
        return STATUS_NOT_SUPPORTED;
    FileSystem->Format = FwiExt4;
    FileSystem->BlockSize = 1024 << FwiGet32(Super + 24);
    FileSystem->Ext4.InodeCount = FwiGet32(Super);
    FileSystem->Ext4.FirstBlock = FwiGet32(Super + 20);
    FileSystem->Ext4.InodesPerGroup = FwiGet32(Super + 40);
    FileSystem->Ext4.InodeSize = FwiGet16(Super + 88);
    FileSystem->Ext4.DescriptorSize = (Needs & EXT4_NEEDS_64_BIT) ? FwiGet16(Super + 254) : EXT4_DESCRIPTOR_SIZE;
    if (!FileSystem->Ext4.InodesPerGroup || FileSystem->Ext4.FirstBlock > 1 || FileSystem->Ext4.InodeSize < EXT4_INODE_SIZE ||
        FileSystem->Ext4.InodeSize > FileSystem->BlockSize || (FileSystem->Ext4.InodeSize & (FileSystem->Ext4.InodeSize - 1)) ||
        FileSystem->Ext4.DescriptorSize < EXT4_DESCRIPTOR_SIZE || FileSystem->Ext4.DescriptorSize > FileSystem->BlockSize ||
        (FileSystem->Ext4.DescriptorSize & (FileSystem->Ext4.DescriptorSize - 1)))
    {
        return STATUS_DISK_CORRUPT_ERROR;
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
FwiMountFat(
    _In_reads_bytes_(FWI_BLOCK_LIMIT) const UCHAR *Start,
    _Inout_ PFWI_FILE_SYSTEM FileSystem)
{
    ULONG SectorSize = FwiGet16(Start + 11), ClusterSize = Start[13] * SectorSize, Reserved = FwiGet16(Start + 14);
    ULONG TableSize = FwiGet16(Start + 22), Sectors = FwiGet16(Start + 19), System;

    if (FwiGet16(Start + 510) != 0xaa55 || (SectorSize != 512 && SectorSize != 1024 && SectorSize != 2048 && SectorSize != 4096) ||
        !Start[13] || (Start[13] & (Start[13] - 1)) || !Reserved || !Start[16])
    {
        return STATUS_UNRECOGNIZED_VOLUME;
    }
    if (!Sectors)
        Sectors = FwiGet32(Start + 32);
    FileSystem->Format = FwiFat;
    FileSystem->BlockSize = FWI_SECTOR_SIZE;
    FileSystem->Fat.ClusterSize = ClusterSize;
    FileSystem->Fat.RootSize = FwiGet16(Start + 17) * FAT_ENTRY_SIZE;
    FileSystem->Fat.Table = (ULONG64)Reserved * SectorSize;
    FileSystem->Fat.Root = FileSystem->Fat.Table + (ULONG64)Start[16] * TableSize * SectorSize;
    FileSystem->Fat.Data = FileSystem->Fat.Root + FileSystem->Fat.RootSize;
    System = Reserved + Start[16] * TableSize + (FileSystem->Fat.RootSize + SectorSize - 1) / SectorSize;
    if (Sectors <= System)
        return STATUS_DISK_CORRUPT_ERROR;
    FileSystem->Fat.ClusterCount = (Sectors - System) / Start[13];
    /* The phones use the 16 bit format */
    if (!TableSize || FileSystem->Fat.ClusterCount < FAT_16_LEAST || FileSystem->Fat.ClusterCount > FAT_16_MOST ||
        (FileSystem->Fat.RootSize % SectorSize) || ClusterSize > FWI_PIECE_SIZE ||
        (FileSystem->Fat.ClusterCount + FAT_FIRST_CLUSTER) * sizeof(USHORT) > (ULONG64)TableSize * SectorSize)
    {
        return STATUS_NOT_SUPPORTED;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
FwiMount(
    _In_ const FWI_VOLUME *Volume,
    _Out_ PFWI_FILE_SYSTEM FileSystem)
{
    PUCHAR Start;
    NTSTATUS Status;

    RtlZeroMemory(FileSystem, sizeof(*FileSystem));
    FileSystem->Volume = *Volume;
    Start = FwiAllocate(FWI_BLOCK_LIMIT);
    if (!Start)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = FwiReadVolume(Volume, 0, Start, FWI_BLOCK_LIMIT);
    if (NT_SUCCESS(Status))
        Status = FwiMountExt4(Start, FileSystem);
    if (Status == STATUS_UNRECOGNIZED_VOLUME)
        Status = FwiMountFat(Start, FileSystem);
    FwiFree(Start);
    return Status;
}

static
NTSTATUS
FwiReadInode(
    _In_ PFWI_FILE_SYSTEM FileSystem,
    _In_ ULONG Number,
    _Out_ PFWI_FILE File)
{
    ULONG BlockSize = FileSystem->BlockSize, Group, Index, Kind, Flags;
    ULONG64 Offset, Table;
    PUCHAR Block;
    const UCHAR *Inode;
    NTSTATUS Status;

    RtlZeroMemory(File, sizeof(*File));
    if (!Number || Number > FileSystem->Ext4.InodeCount)
        return STATUS_DISK_CORRUPT_ERROR;
    Group = (Number - 1) / FileSystem->Ext4.InodesPerGroup;
    Index = (Number - 1) % FileSystem->Ext4.InodesPerGroup;
    Block = FwiAllocate(BlockSize);
    if (!Block)
        return STATUS_INSUFFICIENT_RESOURCES;
    Offset = (ULONG64)(FileSystem->Ext4.FirstBlock + 1) * BlockSize + (ULONG64)Group * FileSystem->Ext4.DescriptorSize;
    Status = FwiReadVolume(&FileSystem->Volume, Offset - Offset % BlockSize, Block, BlockSize);
    if (!NT_SUCCESS(Status))
        goto Done;
    Table = FwiGet32(Block + Offset % BlockSize + 8);
    if (FileSystem->Ext4.DescriptorSize >= EXT4_WIDE_DESCRIPTOR_SIZE)
        Table |= (ULONG64)FwiGet16(Block + Offset % BlockSize + 40) << 32;
    Offset = Table * BlockSize + (ULONG64)Index * FileSystem->Ext4.InodeSize;
    Status = FwiReadVolume(&FileSystem->Volume, Offset - Offset % BlockSize, Block, BlockSize);
    if (!NT_SUCCESS(Status))
        goto Done;
    Inode = Block + Offset % BlockSize;
    Kind = FwiGet16(Inode) & EXT4_KIND_MASK;
    Flags = FwiGet32(Inode + 32);
    File->FileSystem = FileSystem;
    File->Folder = Kind == EXT4_KIND_FOLDER;
    File->Size = FwiGet32(Inode + 4) | ((ULONG64)FwiGet32(Inode + 108) << 32);
    RtlCopyMemory(File->Map, Inode + 40, sizeof(File->Map));
    if (Kind != EXT4_KIND_FOLDER && Kind != EXT4_KIND_FILE)
        Status = STATUS_OBJECT_TYPE_MISMATCH;
    else if (Flags & (EXT4_FLAG_ENCRYPTED | EXT4_FLAG_INLINE))
        Status = STATUS_NOT_SUPPORTED;
    else if (File->Size && !(Flags & EXT4_FLAG_EXTENTS))
        Status = STATUS_NOT_SUPPORTED;

Done:
    FwiFree(Block);
    return Status;
}

/* Finds where a block of a file is, and how many follow it there. No address: it was never written. */
static
NTSTATUS
FwiFindBlocks(
    _In_ PFWI_FILE File,
    _In_ ULONG First,
    _Out_ PULONG64 Address,
    _Out_ PULONG Count,
    _Out_writes_bytes_(File->FileSystem->BlockSize) PUCHAR Block)
{
    const EXT4_NODE *Node = (const EXT4_NODE *)File->Map;
    const EXT4_EXTENT *Entries, *Found;
    ULONG Space = sizeof(File->Map), Depth, Index, Length, End = MAXULONG;
    ULONG64 Deeper;
    NTSTATUS Status;

    *Address = 0;
    *Count = 0;
    Depth = Node->Depth;
    if (Depth > EXT4_EXTENT_DEPTH_LIMIT)
        return STATUS_DISK_CORRUPT_ERROR;
    for (;; --Depth)
    {
        if (Node->Magic != EXT4_EXTENT_MAGIC || Node->Depth != Depth || Node->Count > (Space - sizeof(*Node)) / sizeof(*Entries))
            return STATUS_DISK_CORRUPT_ERROR;
        Entries = (const EXT4_EXTENT *)(Node + 1);
        for (Index = 0; Index < Node->Count && Entries[Index].First <= First;)
            ++Index;
        if (Index < Node->Count)
            End = min(End, Entries[Index].First);
        if (!Index)
        {
            *Count = End - First;
            return STATUS_SUCCESS;
        }
        Found = &Entries[Index - 1];
        if (!Depth)
            break;
        Space = File->FileSystem->BlockSize;
        Deeper = Found->Length | ((ULONG)Found->High << 16) | ((ULONG64)(USHORT)Found->Low << 32);
        Status = FwiReadVolume(&File->FileSystem->Volume, Deeper * Space, Block, Space);
        if (!NT_SUCCESS(Status))
            return Status;
        Node = (const EXT4_NODE *)Block;
    }
    Length = Found->Length > EXT4_EXTENT_EMPTY ? Found->Length - EXT4_EXTENT_EMPTY : Found->Length;
    if (First - Found->First >= Length)
    {
        *Count = End - First;
        return STATUS_SUCCESS;
    }
    *Count = Length - (First - Found->First);
    if (Found->Length <= EXT4_EXTENT_EMPTY)
        *Address = (Found->Low | ((ULONG64)Found->High << 32)) + (First - Found->First);
    return STATUS_SUCCESS;
}

static
NTSTATUS
FwiReadExt4(
    _In_ PFWI_FILE File,
    _In_ ULONG64 Offset,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length)
{
    ULONG BlockSize = File->FileSystem->BlockSize, Count, Part;
    ULONG64 Address;
    PUCHAR Block;
    NTSTATUS Status = STATUS_SUCCESS;

    if ((Offset + Length) / BlockSize > MAXULONG)
        return STATUS_FILE_TOO_LARGE;
    Block = FwiAllocate(BlockSize);
    if (!Block)
        return STATUS_INSUFFICIENT_RESOURCES;
    while (Length)
    {
        Status = FwiFindBlocks(File, (ULONG)(Offset / BlockSize), &Address, &Count, Block);
        if (NT_SUCCESS(Status) && !Count)
            Status = STATUS_DISK_CORRUPT_ERROR;
        if (!NT_SUCCESS(Status))
            break;
        Part = (ULONG)min(Length, (ULONG64)Count * BlockSize);
        if (Address)
            Status = FwiReadVolume(&File->FileSystem->Volume, Address * BlockSize, Buffer, Part);
        else
            RtlZeroMemory(Buffer, Part);
        if (!NT_SUCCESS(Status))
            break;
        Offset += Part;
        Buffer += Part;
        Length -= Part;
    }
    FwiFree(Block);
    return Status;
}

static
NTSTATUS
FwiNextCluster(
    _Inout_ PFWI_FILE_SYSTEM FileSystem,
    _Inout_ PULONG Cluster)
{
    ULONG64 Offset = FileSystem->Fat.Table + (ULONG64)*Cluster * sizeof(USHORT);
    ULONG64 Sector = Offset - Offset % FWI_SECTOR_SIZE;
    NTSTATUS Status;

    if (FileSystem->Fat.KeptSector != Sector)
    {
        FileSystem->Fat.KeptSector = 0;
        Status = FwiReadVolume(&FileSystem->Volume, Sector, FileSystem->Fat.Kept, FWI_SECTOR_SIZE);
        if (!NT_SUCCESS(Status))
            return Status;
        FileSystem->Fat.KeptSector = Sector;
    }
    *Cluster = FwiGet16(FileSystem->Fat.Kept + Offset % FWI_SECTOR_SIZE);
    return STATUS_SUCCESS;
}

static
NTSTATUS
FwiReadFat(
    _Inout_ PFWI_FILE File,
    _In_ ULONG64 Offset,
    _Out_writes_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length)
{
    PFWI_FILE_SYSTEM FileSystem = File->FileSystem;
    ULONG ClusterSize = FileSystem->Fat.ClusterSize, Index, Inside, Part;
    NTSTATUS Status;

    if (File->Folder && !File->Fat.First)
    {
        if (Offset >= FileSystem->Fat.RootSize)
            return STATUS_END_OF_FILE;
        Part = (ULONG)min(Length, FileSystem->Fat.RootSize - Offset);
        RtlZeroMemory(Buffer + Part, Length - Part);
        return FwiReadVolume(&FileSystem->Volume, FileSystem->Fat.Root + Offset, Buffer, Part);
    }
    for (; Length; Length -= Part, Buffer += Part, Offset += Part)
    {
        Index = (ULONG)(Offset / ClusterSize);
        Inside = (ULONG)(Offset % ClusterSize);
        if (!File->Fat.Cluster || Index < File->Fat.Index)
        {
            File->Fat.Cluster = File->Fat.First;
            File->Fat.Index = 0;
        }
        for (;;)
        {
            if (File->Fat.Cluster < FAT_FIRST_CLUSTER || File->Fat.Cluster - FAT_FIRST_CLUSTER >= FileSystem->Fat.ClusterCount)
            {
                File->Fat.Cluster = 0;
                return File->Folder ? STATUS_END_OF_FILE : STATUS_DISK_CORRUPT_ERROR;
            }
            if (File->Fat.Index == Index)
                break;
            Status = FwiNextCluster(FileSystem, &File->Fat.Cluster);
            if (!NT_SUCCESS(Status))
                return Status;
            ++File->Fat.Index;
        }
        Part = min(Length, ClusterSize - Inside);
        Status = FwiReadVolume(&FileSystem->Volume,
                               FileSystem->Fat.Data + (ULONG64)(File->Fat.Cluster - FAT_FIRST_CLUSTER) * ClusterSize + Inside, Buffer, Part);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
FwiReadFile(
    _Inout_ PFWI_FILE File,
    _In_ ULONG64 Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    ULONG64 Whole;
    ULONG Part = Length;

    ASSERT(!(Offset % File->FileSystem->BlockSize));
    ASSERT(!(Length % File->FileSystem->BlockSize));
    if (!File->Folder)
    {
        Whole = (File->Size + File->FileSystem->BlockSize - 1) / File->FileSystem->BlockSize * File->FileSystem->BlockSize;
        Part = Offset >= Whole ? 0 : (ULONG)min(Length, Whole - Offset);
        RtlZeroMemory((PUCHAR)Buffer + Part, Length - Part);
        if (!Part)
            return STATUS_SUCCESS;
    }
    if (File->FileSystem->Format == FwiFat)
        return FwiReadFat(File, Offset, Buffer, Part);
    return FwiReadExt4(File, Offset, Buffer, Part);
}

static
NTSTATUS
FwiNextExt4Name(
    _In_ PFWI_FILE Folder,
    _Inout_ PULONG64 Position,
    _Inout_updates_bytes_(FWI_BLOCK_LIMIT) PUCHAR Block,
    _Out_ PFWI_ENTRY Entry)
{
    ULONG BlockSize = Folder->FileSystem->BlockSize, Inside, Length, NameLength;
    const UCHAR *Found;
    NTSTATUS Status;

    while (*Position < Folder->Size)
    {
        Inside = (ULONG)(*Position % BlockSize);
        if (!Inside)
        {
            Status = FwiReadFile(Folder, *Position, Block, BlockSize);
            if (!NT_SUCCESS(Status))
                return Status;
        }
        if (BlockSize - Inside < 8)
            return STATUS_DISK_CORRUPT_ERROR;
        Found = Block + Inside;
        Length = FwiGet16(Found + 4);
        NameLength = Found[6];
        if (Length < 8 || (Length % 4) || Length > BlockSize - Inside || NameLength > Length - 8)
            return STATUS_DISK_CORRUPT_ERROR;
        *Position += Length;
        if (!FwiGet32(Found) || !NameLength || NameLength >= sizeof(Entry->Name))
            continue;
        Entry->First = FwiGet32(Found);
        RtlCopyMemory(Entry->Name, Found + 8, NameLength);
        Entry->Name[NameLength] = 0;
        return STATUS_SUCCESS;
    }
    return STATUS_NO_MORE_FILES;
}

/* The names that matter here are short ones, and Android asks for them in small letters */
static
NTSTATUS
FwiNextFatName(
    _In_ PFWI_FILE Folder,
    _Inout_ PULONG64 Position,
    _Inout_updates_bytes_(FWI_BLOCK_LIMIT) PUCHAR Block,
    _Out_ PFWI_ENTRY Entry)
{
    const UCHAR *Found;
    ULONG Index, Length;
    NTSTATUS Status;

    for (;;)
    {
        if (!(*Position % FWI_SECTOR_SIZE))
        {
            Status = FwiReadFile(Folder, *Position, Block, FWI_SECTOR_SIZE);
            if (Status == STATUS_END_OF_FILE)
                return STATUS_NO_MORE_FILES;
            if (!NT_SUCCESS(Status))
                return Status;
        }
        Found = Block + *Position % FWI_SECTOR_SIZE;
        if (!Found[0])
            return STATUS_NO_MORE_FILES;
        *Position += FAT_ENTRY_SIZE;
        if (Found[0] == FAT_DELETED || (Found[11] & FAT_LABEL))
            continue;
        for (Index = 0, Length = 0; Index < 11; ++Index)
        {
            if (Found[Index] == ' ')
                continue;
            if (Index >= 8 && !memchr(Entry->Name, '.', Length))
                Entry->Name[Length++] = '.';
            Entry->Name[Length++] = (Found[Index] >= 'A' && Found[Index] <= 'Z') ? Found[Index] + ('a' - 'A') : Found[Index];
        }
        Entry->Name[Length] = 0;
        Entry->First = FwiGet16(Found + 26);
        Entry->Size = FwiGet32(Found + 28);
        Entry->Folder = !!(Found[11] & FAT_FOLDER);
        return STATUS_SUCCESS;
    }
}

NTSTATUS
FwiNextName(
    _Inout_ PFWI_FILE Folder,
    _Inout_ PULONG64 Position,
    _Inout_updates_bytes_(FWI_BLOCK_LIMIT) PUCHAR Block,
    _Out_ PFWI_ENTRY Entry)
{
    ASSERT(Folder->Folder);
    RtlZeroMemory(Entry, sizeof(*Entry));
    if (Folder->FileSystem->Format == FwiFat)
        return FwiNextFatName(Folder, Position, Block, Entry);
    return FwiNextExt4Name(Folder, Position, Block, Entry);
}

NTSTATUS
FwiOpenEntry(
    _In_ PFWI_FILE_SYSTEM FileSystem,
    _In_ const FWI_ENTRY *Entry,
    _Out_ PFWI_FILE File)
{
    if (FileSystem->Format == FwiExt4)
        return FwiReadInode(FileSystem, Entry->First, File);
    RtlZeroMemory(File, sizeof(*File));
    File->FileSystem = FileSystem;
    File->Folder = Entry->Folder;
    File->Size = Entry->Size;
    File->Fat.First = Entry->First;
    /* Only the root has no first cluster */
    return Entry->Folder && !Entry->First ? STATUS_DISK_CORRUPT_ERROR : STATUS_SUCCESS;
}

NTSTATUS
FwiOpenFile(
    _In_ PFWI_FILE_SYSTEM FileSystem,
    _In_z_ PCSTR Path,
    _Out_ PFWI_FILE File)
{
    FWI_ENTRY Entry;
    ULONG64 Position;
    SIZE_T Length;
    PUCHAR Block;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(File, sizeof(*File));
    File->FileSystem = FileSystem;
    File->Folder = TRUE;
    if (FileSystem->Format == FwiExt4)
        Status = FwiReadInode(FileSystem, EXT4_ROOT_INODE, File);
    if (!NT_SUCCESS(Status))
        return Status;
    Block = FwiAllocate(FWI_BLOCK_LIMIT);
    if (!Block)
        return STATUS_INSUFFICIENT_RESOURCES;
    while (*Path)
    {
        Length = strcspn(Path, "/");
        if (!File->Folder)
        {
            Status = STATUS_OBJECT_PATH_NOT_FOUND;
            break;
        }
        Position = 0;
        do
            Status = FwiNextName(File, &Position, Block, &Entry);
        while (NT_SUCCESS(Status) && (strncmp(Entry.Name, Path, Length) || Entry.Name[Length]));
        if (Status == STATUS_NO_MORE_FILES)
            Status = STATUS_OBJECT_NAME_NOT_FOUND;
        if (NT_SUCCESS(Status))
            Status = FwiOpenEntry(FileSystem, &Entry, File);
        if (!NT_SUCCESS(Status))
            break;
        Path += Length;
        if (*Path)
            ++Path;
    }
    FwiFree(Block);
    return Status;
}
