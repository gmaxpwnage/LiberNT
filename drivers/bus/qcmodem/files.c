/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Firmware files and copies of the modem's storage areas
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_FILE_FOLDER             "\\SystemRoot\\System32\\drivers\\qcom\\modem\\"
#define QCM_SETTINGS_FOLDER         "\\SystemRoot\\System32\\drivers\\qcom\\sensors\\"
#define QCM_SETTINGS_REGISTRY       "registry"
#define QCM_FOLDER_LENGTH           64
#define QCM_FILE_LIMIT              0x4000000
#define QCM_FILE_PIECE              0x100000

static
BOOLEAN
QcmIsPlainName(
    _In_z_ PCSTR Name)
{
    PCSTR Position;

    for (Position = Name; *Position; ++Position)
    {
        if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-", *Position))
            return FALSE;
    }
    return Position != Name && Position - Name < QCM_NAME_LENGTH && *Name != '.';
}

static
NTSTATUS
QcmOpenFile(
    _In_z_ PCSTR Folder,
    _In_z_ PCSTR Name,
    _Out_ PHANDLE File,
    _Out_ PULONG Size)
{
    CHAR Path[QCM_FOLDER_LENGTH + QCM_NAME_LENGTH];
    FILE_STANDARD_INFORMATION Information;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Unicode;
    ANSI_STRING Ansi;
    NTSTATUS Status;

    PAGED_CODE();
    *File = NULL;
    *Size = 0;
    if (!QcmIsPlainName(Name))
        return STATUS_OBJECT_NAME_INVALID;
    ASSERT(strlen(Folder) < QCM_FOLDER_LENGTH);
    strcpy(Path, Folder);
    strcat(Path, Name);
    RtlInitAnsiString(&Ansi, Path);
    Status = RtlAnsiStringToUnicodeString(&Unicode, &Ansi, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;
    InitializeObjectAttributes(&Attributes, &Unicode, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(File, GENERIC_READ | SYNCHRONIZE, &Attributes, &IoStatus, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_SEQUENTIAL_ONLY, NULL, 0);
    RtlFreeUnicodeString(&Unicode);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ZwQueryInformationFile(*File, &IoStatus, &Information, sizeof(Information), FileStandardInformation);
    if (NT_SUCCESS(Status) && (Information.EndOfFile.QuadPart < 0 || Information.EndOfFile.QuadPart > QCM_FILE_LIMIT))
        Status = STATUS_FILE_TOO_LARGE;
    if (!NT_SUCCESS(Status))
    {
        ZwClose(*File);
        *File = NULL;
        return Status;
    }
    *Size = Information.EndOfFile.LowPart;
    return STATUS_SUCCESS;
}

static
NTSTATUS
QcmReadPiece(
    _In_ HANDLE File,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    Status = ZwReadFile(File, NULL, NULL, NULL, &IoStatus, Buffer, Length, NULL, NULL);
    return (NT_SUCCESS(Status) && IoStatus.Information != Length) ? STATUS_END_OF_FILE : Status;
}

/* The target is device memory, which the file system must not write itself */
NTSTATUS
QcmLoadFile(
    _In_ PQCM_LINK Link,
    _In_z_ PCSTR Name,
    _Out_writes_bytes_(Capacity) PUCHAR Buffer,
    _In_ ULONG Capacity,
    _Out_ PULONG Size)
{
    ULONG Position, Length, FileSize;
    NTSTATUS Status;
    PUCHAR Piece;
    HANDLE File;

    UNREFERENCED_PARAMETER(Link);
    *Size = 0;
    Status = QcmOpenFile(QCM_FILE_FOLDER, Name, &File, &FileSize);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcmodem: %s cannot be opened: %lx\n", Name, Status);
        return Status;
    }
    Piece = ExAllocatePoolWithTag(PagedPool, QCM_FILE_PIECE, QCM_TAG);
    if (!Piece)
        Status = STATUS_INSUFFICIENT_RESOURCES;
    else if (FileSize > Capacity)
        Status = STATUS_BUFFER_TOO_SMALL;
    for (Position = 0; NT_SUCCESS(Status) && Position < FileSize; Position += Length)
    {
        Length = min(FileSize - Position, QCM_FILE_PIECE);
        Status = QcmReadPiece(File, Piece, Length);
        if (NT_SUCCESS(Status))
            QcmCopy(Buffer + Position, Piece, Length);
    }
    if (Piece)
        ExFreePoolWithTag(Piece, QCM_TAG);
    ZwClose(File);
    if (NT_SUCCESS(Status))
        *Size = FileSize;
    else
        DPRINT1("qcmodem: %s cannot be loaded: %lx\n", Name, Status);
    return Status;
}

static
PQCM_CACHED_FILE
QcmCacheFile(
    _Inout_ PQCM_DEVICE Device,
    _In_z_ PCSTR Name)
{
    PQCM_CACHED_FILE Cached;
    PLIST_ENTRY Entry;
    NTSTATUS Status;
    HANDLE File;
    ULONG Size;

    for (Entry = Device->Files.Flink; Entry != &Device->Files; Entry = Entry->Flink)
    {
        Cached = CONTAINING_RECORD(Entry, QCM_CACHED_FILE, Entry);
        if (!_stricmp(Cached->Name, Name))
            return Cached;
    }
    Status = QcmOpenFile(QCM_FILE_FOLDER, Name, &File, &Size);
    if (!NT_SUCCESS(Status))
    {
        DPRINT("qcmodem: no file %s: %lx\n", Name, Status);
        return NULL;
    }
    Cached = ExAllocatePoolWithTag(PagedPool, FIELD_OFFSET(QCM_CACHED_FILE, Data) + (SIZE_T)Size + 1, QCM_TAG);
    if (Cached)
    {
        Status = Size ? QcmReadPiece(File, Cached->Data, Size) : STATUS_SUCCESS;
        if (NT_SUCCESS(Status))
        {
            strcpy(Cached->Name, Name);
            Cached->Size = Size;
            InsertTailList(&Device->Files, &Cached->Entry);
        }
        else
        {
            ExFreePoolWithTag(Cached, QCM_TAG);
            Cached = NULL;
        }
    }
    ZwClose(File);
    return Cached;
}

/* The modem asks for files by their place in its own file system. Only the read-only part of that has files. */
const UCHAR *
QcmFindFile(
    _In_ PQCM_LINK Link,
    _In_z_ PCSTR Name,
    _Out_ PULONG Size)
{
    static const CHAR Folder[] = "/readonly/";
    PCSTR Last = strrchr(Name, '/');
    PQCM_CACHED_FILE Cached = NULL;

    if (!Last)
        Cached = QcmCacheFile(Link->Owner, Name);
    else if (!strncmp(Name, Folder, sizeof(Folder) - 1))
        Cached = QcmCacheFile(Link->Owner, Last + 1);
    *Size = Cached ? Cached->Size : 0;
    return Cached ? Cached->Data : NULL;
}

/* What the modem writes only changes these copies: the originals hold the calibration of the radio */
NTSTATUS
QcmReadStorage(
    _Inout_ PQCM_DEVICE Device)
{
    static const PCSTR Paths[QCM_STORAGE_COUNT] = { "/boot/modem_fs1", "/boot/modem_fs2", "/boot/modem_fsg", "/boot/modem_fsc" };
    PQCM_CACHED_FILE Cached;
    ULONG Index;

    for (Index = 0; Index < QCM_STORAGE_COUNT; ++Index)
    {
        Cached = QcmCacheFile(Device, strrchr(Paths[Index], '/') + 1);
        if (!Cached)
        {
            DPRINT1("qcmodem: no copy of %s\n", Paths[Index]);
            return STATUS_OBJECT_NAME_NOT_FOUND;
        }
        Device->Link.Storage[Index].Path = Paths[Index];
        Device->Link.Storage[Index].Data = Cached->Data;
        Device->Link.Storage[Index].Size = Cached->Size;
    }
    return STATUS_SUCCESS;
}

VOID
QcmFreeFiles(
    _Inout_ PQCM_DEVICE Device)
{
    while (!IsListEmpty(&Device->Files))
        ExFreePoolWithTag(CONTAINING_RECORD(RemoveHeadList(&Device->Files), QCM_CACHED_FILE, Entry), QCM_TAG);
}

static
NTSTATUS
QcmReadSetting(
    _Inout_ PQCM_RPC Rpc,
    _In_z_ PCSTR Folder,
    _In_z_ PCSTR Prefix,
    _In_z_ PCSTR Name)
{
    CHAR FullName[QCM_NAME_LENGTH];
    PUCHAR Data = NULL;
    NTSTATUS Status;
    HANDLE File;
    ULONG Size;

    if (strlen(Prefix) + strlen(Name) >= sizeof(FullName))
        return STATUS_NAME_TOO_LONG;
    strcpy(FullName, Prefix);
    strcat(FullName, Name);
    Status = QcmOpenFile(Folder, Name, &File, &Size);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Size > QCM_RPC_FILE_LIMIT)
        Status = STATUS_FILE_TOO_LARGE;
    else
        Data = ExAllocatePoolWithTag(PagedPool, Size + 1, QCM_TAG);
    if (Data)
    {
        if (Size)
            Status = QcmReadPiece(File, Data, Size);
        if (NT_SUCCESS(Status))
            Status = QcmRpcAddFile(Rpc, FullName, Data, Size);
        ExFreePoolWithTag(Data, QCM_TAG);
    }
    else if (NT_SUCCESS(Status))
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    ZwClose(File);
    return Status;
}

static
NTSTATUS
QcmReadSettingsFolder(
    _Inout_ PQCM_RPC Rpc,
    _In_z_ PCSTR Folder,
    _In_z_ PCSTR Prefix)
{
    union
    {
        FILE_DIRECTORY_INFORMATION Entry;
        UCHAR Space[FIELD_OFFSET(FILE_DIRECTORY_INFORMATION, FileName) + QCM_NAME_LENGTH * sizeof(WCHAR)];
    } Buffer;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Unicode;
    ANSI_STRING Ansi;
    CHAR Name[QCM_NAME_LENGTH];
    NTSTATUS Status, FileStatus;
    HANDLE Directory;
    ULONG Length;

    RtlInitAnsiString(&Ansi, Folder);
    Status = RtlAnsiStringToUnicodeString(&Unicode, &Ansi, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;
    InitializeObjectAttributes(&Attributes, &Unicode, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenFile(&Directory, FILE_LIST_DIRECTORY | SYNCHRONIZE, &Attributes, &IoStatus, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_DIRECTORY_FILE);
    RtlFreeUnicodeString(&Unicode);
    if (!NT_SUCCESS(Status))
        return Status;
    for (;;)
    {
        Status = ZwQueryDirectoryFile(Directory, NULL, NULL, NULL, &IoStatus, &Buffer, sizeof(Buffer), FileDirectoryInformation, TRUE, NULL, FALSE);
        /* A name that does not fit is not one of the settings */
        if (Status == STATUS_BUFFER_OVERFLOW)
            continue;
        if (!NT_SUCCESS(Status))
            break;
        if (Buffer.Entry.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        FileStatus = RtlUnicodeToMultiByteN(Name, sizeof(Name) - 1, &Length, Buffer.Entry.FileName, Buffer.Entry.FileNameLength);
        if (NT_SUCCESS(FileStatus))
        {
            Name[Length] = 0;
            FileStatus = QcmReadSetting(Rpc, Folder, Prefix, Name);
        }
        if (!NT_SUCCESS(FileStatus))
            DPRINT1("qcmodem: a sensor setting cannot be read: %lx\n", FileStatus);
    }
    ZwClose(Directory);
    return Status == STATUS_NO_MORE_FILES ? STATUS_SUCCESS : Status;
}

/* TODO: keep what the sensor programs write, which is how they remember what they learned about the compass */
NTSTATUS
QcmReadSettings(
    _Inout_ PQCM_RPC Rpc)
{
    NTSTATUS Status;

    PAGED_CODE();
    Status = QcmReadSettingsFolder(Rpc, QCM_SETTINGS_FOLDER, "");
    if (NT_SUCCESS(Status))
        Status = QcmReadSettingsFolder(Rpc, QCM_SETTINGS_FOLDER QCM_SETTINGS_REGISTRY "\\", QCM_SETTINGS_REGISTRY "/");
    return Status;
}
