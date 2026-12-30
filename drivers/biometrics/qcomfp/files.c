/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The secure program and the encrypted fingers on disk
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "device.h"
#include <ntstrsafe.h>

#define NDEBUG
#include <debug.h>

#define PROGRAM_PATH                L"\\SystemRoot\\System32\\drivers\\qcom\\fingerprint\\fpctzappfingerprint"
#define PROGRAM_PARTS               8
#define PROGRAM_LIMIT               0x200000
#define DATABASE_FOLDER             L"\\SystemRoot\\System32\\WinBioDatabase"
#define DATABASE_PATH               DATABASE_FOLDER L"\\qcomfp.dat"
#define DATABASE_NEW_PATH           DATABASE_FOLDER L"\\qcomfp.new"

static
NTSTATUS
QfpOpen(
    _In_z_ PCWSTR Path,
    _In_ ACCESS_MASK Access,
    _In_ ULONG Disposition,
    _In_ ULONG Options,
    _Out_ PHANDLE File)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Name;

    PAGED_CODE();
    *File = NULL;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    return ZwCreateFile(File, Access | SYNCHRONIZE, &Attributes, &IoStatus, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ, Disposition,
                        Options | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
}

static
NTSTATUS
QfpReadWhole(
    _In_z_ PCWSTR Path,
    _Out_writes_bytes_to_(Capacity, *Size) PUCHAR Buffer,
    _In_ ULONG Capacity,
    _Out_ PULONG Size)
{
    FILE_STANDARD_INFORMATION Information;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;
    HANDLE File;

    *Size = 0;
    Status = QfpOpen(Path, GENERIC_READ, FILE_OPEN, FILE_NON_DIRECTORY_FILE, &File);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ZwQueryInformationFile(File, &IoStatus, &Information, sizeof(Information), FileStandardInformation);
    if (NT_SUCCESS(Status) && (Information.EndOfFile.QuadPart <= 0 || Information.EndOfFile.QuadPart > Capacity))
        Status = STATUS_FILE_INVALID;
    if (NT_SUCCESS(Status))
        Status = ZwReadFile(File, NULL, NULL, NULL, &IoStatus, Buffer, Information.EndOfFile.LowPart, NULL, NULL);
    if (NT_SUCCESS(Status) && IoStatus.Information != Information.EndOfFile.LowPart)
        Status = STATUS_END_OF_FILE;
    if (NT_SUCCESS(Status))
        *Size = Information.EndOfFile.LowPart;
    ZwClose(File);
    return Status;
}

VOID
QfpFreeProgram(
    _In_ PUCHAR Image)
{
    MmFreeContiguousMemorySpecifyCache(Image, PROGRAM_LIMIT, MmCached);
}

/* The header and the parts of the program follow each other without gaps */
NTSTATUS
QfpReadProgram(
    _Out_ PUCHAR *Image,
    _Out_ PULONG HeaderSize,
    _Out_ PULONG Size)
{
    PHYSICAL_ADDRESS Lowest = { 0 }, Highest, Boundary = { 0 };
    WCHAR Path[128];
    ULONG Part, Length;
    NTSTATUS Status;

    *HeaderSize = *Size = 0;
    Highest.QuadPart = MAXULONG;
    *Image = MmAllocateContiguousMemorySpecifyCache(PROGRAM_LIMIT, Lowest, Highest, Boundary, MmCached);
    if (!*Image)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = QfpReadWhole(PROGRAM_PATH L".mdt", *Image, PROGRAM_LIMIT, HeaderSize);
    *Size = *HeaderSize;
    for (Part = 0; NT_SUCCESS(Status) && Part < PROGRAM_PARTS; ++Part)
    {
        Status = RtlStringCchPrintfW(Path, RTL_NUMBER_OF(Path), PROGRAM_PATH L".b%02lu", Part);
        if (NT_SUCCESS(Status))
            Status = QfpReadWhole(Path, *Image + *Size, PROGRAM_LIMIT - *Size, &Length);
        if (NT_SUCCESS(Status))
            *Size += Length;
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomfp: the program of the sensor cannot be read: %lx\n", Status);
        QfpFreeProgram(*Image);
        *Image = NULL;
    }
    return Status;
}

NTSTATUS
QfpReadDatabase(
    _Inout_ PQFP_CLIENT Client)
{
    NTSTATUS Status = QfpReadWhole(DATABASE_PATH, Client->Database, QFP_DATABASE_LIMIT, &Client->DatabaseSize);

    Client->DatabaseChanged = FALSE;
    return Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND ? STATUS_SUCCESS : Status;
}

/* The old file stays until the new one is complete */
NTSTATUS
QfpWriteDatabase(
    _Inout_ PQFP_CLIENT Client)
{
    UCHAR Buffer[FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + sizeof(DATABASE_PATH)];
    PFILE_RENAME_INFORMATION Rename = (PFILE_RENAME_INFORMATION)Buffer;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;
    HANDLE File;

    if (!Client->DatabaseChanged)
        return STATUS_SUCCESS;
    if (!Client->DatabaseSize)
        return STATUS_INVALID_DEVICE_STATE;
    Status = QfpOpen(DATABASE_FOLDER, FILE_LIST_DIRECTORY, FILE_OPEN_IF, FILE_DIRECTORY_FILE, &File);
    if (!NT_SUCCESS(Status))
        return Status;
    ZwClose(File);
    Status = QfpOpen(DATABASE_NEW_PATH, GENERIC_WRITE | DELETE, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH, &File);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ZwWriteFile(File, NULL, NULL, NULL, &IoStatus, Client->Database, Client->DatabaseSize, NULL, NULL);
    if (NT_SUCCESS(Status))
        Status = ZwFlushBuffersFile(File, &IoStatus);
    if (NT_SUCCESS(Status))
    {
        RtlZeroMemory(Buffer, sizeof(Buffer));
        Rename->ReplaceIfExists = TRUE;
        Rename->FileNameLength = sizeof(DATABASE_PATH) - sizeof(WCHAR);
        RtlCopyMemory(Rename->FileName, DATABASE_PATH, Rename->FileNameLength);
        Status = ZwSetInformationFile(File, &IoStatus, Rename, sizeof(Buffer), FileRenameInformation);
    }
    ZwClose(File);
    if (NT_SUCCESS(Status))
        Client->DatabaseChanged = FALSE;
    else
        DPRINT1("qcomfp: the fingers cannot be saved: %lx\n", Status);
    return Status;
}
