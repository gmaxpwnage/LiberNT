/*
 * PROJECT:     LiberNT Phone Firmware Import
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Copies the firmware of a phone from its Android partitions at the first start
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

/* The firmware belongs to others and is signed for the phone, so an image of LiberNT can neither contain nor replace it.
 * The Session Manager runs this program before the drivers of the phone matter. It only reads from Android's partitions. */

#include "precomp.h"
#include <libernt/fdtlib.h>

#define NDEBUG
#include <debug.h>

#define FWI_DRIVERS                 L"\\SystemRoot\\System32\\drivers\\"
/* With a new number when the list of files grows: an installation that has the old ones then gets the new ones */
#define FWI_DONE_NAME               FWI_DRIVERS L"qcom\\imported2"
#define FWI_BUSY_NAME               FWI_DRIVERS L"qcom\\importing"
#define FWI_DISK_LIMIT              8
#define FWI_PATH_LIMIT              (sizeof(FWI_DRIVERS) / sizeof(WCHAR) + 2 * FWI_NAME_LENGTH)

typedef struct _FWI_WRITER
{
    HANDLE File;
    BOOLEAN Again;      /* the last import did not end, so its files may be incomplete */
} FWI_WRITER, *PFWI_WRITER;

typedef struct _FWI_READER
{
    HANDLE Disk;
    PUCHAR Buffer;      /* whole pages, as some disks want them */
} FWI_READER, *PFWI_READER;

static
VOID
FwiPrint(
    _In_z_ PCWSTR Text)
{
    UNICODE_STRING String;

    RtlInitUnicodeString(&String, Text);
    NtDisplayString(&String);
}

static
NTSTATUS
FwiOpen(
    _Out_ PHANDLE File,
    _In_z_ PCWSTR Path,
    _In_ ACCESS_MASK Access,
    _In_ ULONG Sharing,
    _In_ ULONG Disposition,
    _In_ ULONG Options)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Name;

    *File = NULL;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtCreateFile(File, Access | SYNCHRONIZE, &Attributes, &IoStatus, NULL, FILE_ATTRIBUTE_NORMAL, Sharing, Disposition,
                        Options | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
}

static
BOOLEAN
FwiExists(
    _In_z_ PCWSTR Path)
{
    OBJECT_ATTRIBUTES Attributes;
    FILE_BASIC_INFORMATION Information;
    UNICODE_STRING Name;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NT_SUCCESS(NtQueryAttributesFile(&Attributes, &Information));
}

/* Leaves an empty file whose name is the message */
static
NTSTATUS
FwiMark(
    _In_z_ PCWSTR Path)
{
    IO_STATUS_BLOCK IoStatus;
    HANDLE File;
    NTSTATUS Status;

    Status = FwiOpen(&File, Path, GENERIC_WRITE, 0, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = NtFlushBuffersFile(File, &IoStatus);
    NtClose(File);
    return Status;
}

static
NTSTATUS
FwiUnmark(
    _In_z_ PCWSTR Path)
{
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Name;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtDeleteFile(&Attributes);
}

static
NTSTATUS
FwiQueryValue(
    _In_z_ PCWSTR KeyName,
    _In_z_ PCWSTR ValueName,
    _Outptr_ PKEY_VALUE_PARTIAL_INFORMATION *Result)
{
    PKEY_VALUE_PARTIAL_INFORMATION Information;
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Name;
    ULONG Length = 0;
    HANDLE Key;
    NTSTATUS Status;

    *Result = NULL;
    RtlInitUnicodeString(&Name, KeyName);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenKey(&Key, KEY_QUERY_VALUE, &Attributes);
    if (!NT_SUCCESS(Status))
        return Status;
    RtlInitUnicodeString(&Name, ValueName);
    Status = NtQueryValueKey(Key, &Name, KeyValuePartialInformation, NULL, 0, &Length);
    if (Status == STATUS_BUFFER_TOO_SMALL || Status == STATUS_BUFFER_OVERFLOW)
    {
        Information = FwiAllocate(Length);
        Status = Information ? NtQueryValueKey(Key, &Name, KeyValuePartialInformation, Information, Length, &Length) : STATUS_INSUFFICIENT_RESOURCES;
        if (NT_SUCCESS(Status))
            *Result = Information;
        else if (Information)
            FwiFree(Information);
    }
    else if (NT_SUCCESS(Status))
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
    }
    NtClose(Key);
    return Status;
}

/* A system in memory forgets the files at the restart that they need */
static
BOOLEAN
FwiRunsFromMemory(VOID)
{
    static const WCHAR Memory[] = L"ramdisk(";
    PKEY_VALUE_PARTIAL_INFORMATION Device;
    BOOLEAN Result;

    if (!NT_SUCCESS(FwiQueryValue(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control", L"SystemBootDevice", &Device)))
        return FALSE;
    Result = Device->DataLength >= sizeof(Memory) && !_wcsnicmp((PCWSTR)Device->Data, Memory, RTL_NUMBER_OF(Memory) - 1);
    FwiFree(Device);
    return Result;
}

/* The boot loader of the phone knows where it was sold, and U-Boot writes that into the node of the radio */
static
BOOLEAN
FwiQueryRegion(
    _Out_writes_z_(Size) PSTR Region,
    _In_ ULONG Size)
{
    PKEY_VALUE_PARTIAL_INFORMATION Tree;
    const CHAR *Value = NULL;
    ULONG Node, Length = 0;
    FDT Fdt;

    *Region = 0;
    if (!NT_SUCCESS(FwiQueryValue(L"\\Registry\\Machine\\HARDWARE\\DESCRIPTION\\System", L"DeviceTree", &Tree)))
        return FALSE;
    if (FdtOpen(Tree->Data, Tree->DataLength, &Fdt))
    {
        if (FdtFindNode(&Fdt, "/soc@0/wifi@18800000", &Node, NULL))
            Value = FdtGetProperty(&Fdt, Node, "libernt,region", &Length);
        if (Value && Length > 1 && Length <= Size && !Value[Length - 1])
            RtlCopyMemory(Region, Value, Length);
    }
    FwiFree(Tree);
    return !!*Region;
}

static
NTSTATUS
FwiReadDisk(
    _In_ PVOID Context,
    _In_ ULONG64 Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    PFWI_READER Reader = Context;
    IO_STATUS_BLOCK IoStatus;
    LARGE_INTEGER Position;
    ULONG64 First = Offset - Offset % PAGE_SIZE;
    ULONG Inside = (ULONG)(Offset - First), Whole;
    NTSTATUS Status;

    ASSERT(Length <= FWI_PIECE_SIZE);
    Whole = (Inside + Length + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    Position.QuadPart = First;
    Status = NtReadFile(Reader->Disk, NULL, NULL, NULL, &IoStatus, Reader->Buffer, Whole, &Position, NULL);
    if (!NT_SUCCESS(Status))
        return Status;
    /* The last page of a disk may be a part of one */
    if (IoStatus.Information < Inside + Length)
        return STATUS_END_OF_FILE;
    RtlCopyMemory(Buffer, Reader->Buffer + Inside, Length);
    return STATUS_SUCCESS;
}

static
VOID
FwiMakePath(
    _Out_writes_z_(FWI_PATH_LIMIT) PWSTR Path,
    _In_z_ PCSTR Folder,
    _In_z_ PCSTR Name)
{
    _snwprintf(Path, FWI_PATH_LIMIT, FWI_DRIVERS L"%S\\%S", Folder, Name);
    Path[FWI_PATH_LIMIT - 1] = 0;
}

/* Files that are there stay as they are: someone may have put them there */
static
BOOLEAN
FwiWanted(
    _In_ PVOID Context,
    _In_z_ PCSTR Folder,
    _In_z_ PCSTR Name)
{
    PFWI_WRITER Writer = Context;
    WCHAR Path[FWI_PATH_LIMIT];

    FwiMakePath(Path, Folder, Name);
    return Writer->Again || !FwiExists(Path);
}

static
NTSTATUS
FwiCreateFolder(
    _In_z_ PCWSTR Path)
{
    HANDLE Folder;
    NTSTATUS Status;

    Status = FwiOpen(&Folder, Path, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF, FILE_DIRECTORY_FILE);
    if (NT_SUCCESS(Status))
        NtClose(Folder);
    return Status;
}

static
NTSTATUS
FwiCreate(
    _In_ PVOID Context,
    _In_z_ PCSTR Folder,
    _In_z_ PCSTR Name)
{
    PFWI_WRITER Writer = Context;
    WCHAR Path[FWI_PATH_LIMIT];
    PWCHAR Separator;
    NTSTATUS Status;

    ASSERT(!Writer->File);
    FwiMakePath(Path, Folder, Name);
    for (Separator = Path + RTL_NUMBER_OF(FWI_DRIVERS) - 1; (Separator = wcschr(Separator, L'\\')); ++Separator)
    {
        *Separator = 0;
        Status = FwiCreateFolder(Path);
        *Separator = L'\\';
        if (!NT_SUCCESS(Status))
            return Status;
    }
    /* Before the first file: from here on an end without an answer leaves incomplete files */
    if (!Writer->Again)
    {
        Status = FwiCreateFolder(FWI_DRIVERS L"qcom");
        if (NT_SUCCESS(Status))
            Status = FwiMark(FWI_BUSY_NAME);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    return FwiOpen(&Writer->File, Path, GENERIC_WRITE, 0, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE | FILE_SEQUENTIAL_ONLY);
}

static
NTSTATUS
FwiWrite(
    _In_ PVOID Context,
    _In_reads_bytes_(Length) const VOID *Buffer,
    _In_ ULONG Length)
{
    PFWI_WRITER Writer = Context;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    Status = NtWriteFile(Writer->File, NULL, NULL, NULL, &IoStatus, (PVOID)Buffer, Length, NULL, NULL);
    return NT_SUCCESS(Status) && IoStatus.Information != Length ? STATUS_DISK_FULL : Status;
}

static
NTSTATUS
FwiClose(
    _In_ PVOID Context,
    _In_ NTSTATUS Status)
{
    FILE_DISPOSITION_INFORMATION Disposition = { TRUE };
    PFWI_WRITER Writer = Context;
    IO_STATUS_BLOCK IoStatus;

    if (NT_SUCCESS(Status))
        Status = NtFlushBuffersFile(Writer->File, &IoStatus);
    if (!NT_SUCCESS(Status))
        NtSetInformationFile(Writer->File, &IoStatus, &Disposition, sizeof(Disposition), FileDispositionInformation);
    NtClose(Writer->File);
    Writer->File = NULL;
    return Status;
}

static
NTSTATUS
FwiImportFromDisk(
    _In_ ULONG Number,
    _Out_ PFWI_RESULT Result)
{
    FWI_WRITER Writer = { NULL, FwiExists(FWI_BUSY_NAME) };
    FWI_TARGET Target = { &Writer, FwiWanted, FwiCreate, FwiWrite, FwiClose };
    SIZE_T Size = FWI_PIECE_SIZE + 2 * PAGE_SIZE;
    PVOID Buffer = NULL;
    FWI_READER Reader;
    WCHAR Path[64];
    CHAR Region[32];
    PFWI_DISK Disk;
    NTSTATUS Status;

    RtlZeroMemory(Result, sizeof(*Result));
    _snwprintf(Path, RTL_NUMBER_OF(Path), L"\\Device\\Harddisk%lu\\Partition0", Number);
    Status = FwiOpen(&Reader.Disk, Path, FILE_READ_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, FILE_NON_DIRECTORY_FILE);
    if (!NT_SUCCESS(Status))
        return Status;
    Disk = FwiAllocate(sizeof(*Disk));
    Status = Disk ? NtAllocateVirtualMemory(NtCurrentProcess(), &Buffer, 0, &Size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) :
                    STATUS_INSUFFICIENT_RESOURCES;
    if (NT_SUCCESS(Status))
    {
        Reader.Buffer = Buffer;
        Status = FwiOpenDisk(Disk, FwiReadDisk, &Reader);
        if (NT_SUCCESS(Status))
            Status = FwiImport(Disk, FwiQueryRegion(Region, sizeof(Region)) ? Region : NULL, &Target, Result);
        Size = 0;
        NtFreeVirtualMemory(NtCurrentProcess(), &Buffer, &Size, MEM_RELEASE);
    }
    if (Disk)
        FwiFree(Disk);
    NtClose(Reader.Disk);
    return Status;
}

static
VOID
FwiRestart(VOID)
{
    BOOLEAN Enabled;
    NTSTATUS Status;

    Status = RtlAdjustPrivilege(SE_SHUTDOWN_PRIVILEGE, TRUE, FALSE, &Enabled);
    if (NT_SUCCESS(Status))
        Status = NtShutdownSystem(ShutdownReboot);
    DPRINT1("fwimport: the system could not be restarted: %lx\n", Status);
}

int
__cdecl
_main(
    int argc,
    char *argv[],
    char *envp[],
    ULONG DebugFlag)
{
    FWI_RESULT Result;
    ULONG Number;
    NTSTATUS Status = STATUS_NOT_FOUND;

    if (FwiExists(FWI_DONE_NAME) || FwiRunsFromMemory())
        return 0;
    for (Number = 0; Number < FWI_DISK_LIMIT; ++Number)
    {
        Status = FwiImportFromDisk(Number, &Result);
        if (Result.Found)
            break;
    }
    if (Number == FWI_DISK_LIMIT)
        return 0;

    DPRINT1("fwimport: status %lx, %lu files copied, %lu missing, the first is %s\n", Status, Result.Copied, Result.Missing,
            Result.Missing ? Result.FirstMissing : "-");
    if (NT_SUCCESS(Status) && Result.Missing)
        FwiPrint(L"Some of the phone's firmware was not found in its Android partitions. A part of the hardware will not work.\r\n");
    else if (NT_SUCCESS(Status))
        Status = FwiMark(FWI_DONE_NAME);
    if (NT_SUCCESS(Status) && FwiExists(FWI_BUSY_NAME))
        Status = FwiUnmark(FWI_BUSY_NAME);
    if (!NT_SUCCESS(Status))
    {
        /* The next start copies all files again. Without a restart, or a disk that keeps nothing would restart the phone for ever. */
        FwiPrint(L"The phone's firmware could not be copied from its Android partitions.\r\n");
        return Status;
    }
    if (Result.Copied)
    {
        FwiPrint(L"The phone's firmware was copied from its Android partitions. The phone starts again to use it.\r\n");
        FwiRestart();
    }
    return 0;
}
