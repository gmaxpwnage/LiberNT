/*
 * PROJECT:     LiberNT Phone Firmware Import
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reading firmware files from the Android partitions of a phone
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define FWI_SECTOR_SIZE         512
#define FWI_BLOCK_LIMIT         4096
#define FWI_PIECE_SIZE          0x100000
#define FWI_FILE_LIMIT          0x4000000
#define FWI_NAME_LENGTH         128
#define FWI_EXTENT_LIMIT        16
#define FWI_PARTITION_LIMIT     128

/* Offset and Length are multiples of FWI_SECTOR_SIZE */
typedef
NTSTATUS
(*PFWI_READ)(
    _In_ PVOID Context,
    _In_ ULONG64 Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length);

typedef struct _FWI_PARTITION
{
    WCHAR Name[36];
    ULONG64 Offset;
    ULONG64 Length;
} FWI_PARTITION, *PFWI_PARTITION;

typedef struct _FWI_DISK
{
    PFWI_READ Read;
    PVOID Context;
    ULONG PartitionCount;
    FWI_PARTITION Partitions[FWI_PARTITION_LIMIT];
} FWI_DISK, *PFWI_DISK;

typedef struct _FWI_EXTENT
{
    ULONG64 Offset;
    ULONG64 Length;
} FWI_EXTENT, *PFWI_EXTENT;

/* A partition, or a logical one that is put together from pieces of partitions */
typedef struct _FWI_VOLUME
{
    PFWI_DISK Disk;
    ULONG ExtentCount;
    FWI_EXTENT Extents[FWI_EXTENT_LIMIT];
} FWI_VOLUME, *PFWI_VOLUME;

typedef enum _FWI_FORMAT
{
    FwiExt4,
    FwiFat
} FWI_FORMAT;

typedef struct _FWI_FILE_SYSTEM
{
    FWI_VOLUME Volume;
    FWI_FORMAT Format;
    ULONG BlockSize;
    union
    {
        struct
        {
            ULONG FirstBlock;
            ULONG InodeCount;
            ULONG InodesPerGroup;
            ULONG InodeSize;
            ULONG DescriptorSize;
        } Ext4;
        struct
        {
            ULONG64 Table;
            ULONG64 Root;
            ULONG64 Data;
            ULONG RootSize;
            ULONG ClusterSize;
            ULONG ClusterCount;
            ULONG64 KeptSector;     /* the part of the table read last */
            UCHAR Kept[FWI_SECTOR_SIZE];
        } Fat;
    };
} FWI_FILE_SYSTEM, *PFWI_FILE_SYSTEM;

typedef struct _FWI_FILE
{
    PFWI_FILE_SYSTEM FileSystem;
    ULONG64 Size;
    BOOLEAN Folder;
    union
    {
        ULONG Map[15];      /* ext4: the root of the tree of extents */
        struct
        {
            ULONG First;    /* FAT: the first cluster, and the one read last */
            ULONG Cluster;
            ULONG Index;
        } Fat;
    };
} FWI_FILE, *PFWI_FILE;

typedef struct _FWI_ENTRY
{
    CHAR Name[FWI_NAME_LENGTH];
    ULONG First;        /* number of the inode, or the first cluster */
    ULONG Size;         /* the last two only for FAT */
    BOOLEAN Folder;
} FWI_ENTRY, *PFWI_ENTRY;

/* Where the files go. Folder is relative to the folder of the drivers. */
typedef struct _FWI_TARGET
{
    PVOID Context;
    BOOLEAN (*Wanted)(_In_ PVOID Context, _In_z_ PCSTR Folder, _In_z_ PCSTR Name);
    NTSTATUS (*Create)(_In_ PVOID Context, _In_z_ PCSTR Folder, _In_z_ PCSTR Name);
    NTSTATUS (*Write)(_In_ PVOID Context, _In_reads_bytes_(Length) const VOID *Buffer, _In_ ULONG Length);
    NTSTATUS (*Close)(_In_ PVOID Context, _In_ NTSTATUS Status);
} FWI_TARGET, *PFWI_TARGET;

typedef struct _FWI_RESULT
{
    BOOLEAN Found;      /* this is the disk of a known phone */
    ULONG Copied;
    ULONG Missing;
    CHAR FirstMissing[FWI_NAME_LENGTH];
} FWI_RESULT, *PFWI_RESULT;

NTSTATUS
FwiOpenDisk(
    _Out_ PFWI_DISK Disk,
    _In_ PFWI_READ Read,
    _In_ PVOID Context);

BOOLEAN
FwiFindPartition(
    _In_ PFWI_DISK Disk,
    _In_z_ PCSTR Name,
    _Out_ PFWI_VOLUME Volume);

NTSTATUS
FwiFindLogical(
    _In_ PFWI_DISK Disk,
    _In_z_ PCSTR Name,
    _In_ CHAR Slot,
    _Out_ PFWI_VOLUME Volume);

NTSTATUS
FwiMount(
    _In_ const FWI_VOLUME *Volume,
    _Out_ PFWI_FILE_SYSTEM FileSystem);

NTSTATUS
FwiOpenFile(
    _In_ PFWI_FILE_SYSTEM FileSystem,
    _In_z_ PCSTR Path,
    _Out_ PFWI_FILE File);

/* Reads whole blocks: Offset and Length are multiples of the block size, what lies behind the end is zero */
NTSTATUS
FwiReadFile(
    _Inout_ PFWI_FILE File,
    _In_ ULONG64 Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length);

/* Position starts at zero, and Block stays as it is between the calls. STATUS_NO_MORE_FILES after the last name. */
NTSTATUS
FwiNextName(
    _Inout_ PFWI_FILE Folder,
    _Inout_ PULONG64 Position,
    _Inout_updates_bytes_(FWI_BLOCK_LIMIT) PUCHAR Block,
    _Out_ PFWI_ENTRY Entry);

NTSTATUS
FwiOpenEntry(
    _In_ PFWI_FILE_SYSTEM FileSystem,
    _In_ const FWI_ENTRY *Entry,
    _Out_ PFWI_FILE File);

/* Region: the letters of the Wi-Fi settings for this phone, or NULL. STATUS_NOT_FOUND: this is not a known phone. */
NTSTATUS
FwiImport(
    _In_ PFWI_DISK Disk,
    _In_opt_z_ PCSTR Region,
    _In_ PFWI_TARGET Target,
    _Out_ PFWI_RESULT Result);
