/*
 * PROJECT:     LiberNT Qualcomm Venus Video Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Gives the signed firmware to the secure world, which starts it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomvenus.h"

#define FIRMWARE_HEADER             L"\\SystemRoot\\system32\\drivers\\qcom\\video\\venus.mdt"
#define FIRMWARE_SEGMENT            L"\\SystemRoot\\system32\\drivers\\qcom\\video\\venus.b%02lu"
#define FIRMWARE_LIMIT              (8 * 1024 * 1024)

/* Calls of the secure world. The shape is the number of values, and which of them are addresses. */
#define SECURE_INITIALIZE           0x42000201
#define SECURE_SET_MEMORY           0x42000202
#define SECURE_START                0x42000205
#define SECURE_STOP                 0x42000206
#define SECURE_VIDEO_RANGES         0x42000c08
#define SECURE_VIDEO                9
#define SECURE_ONE_VALUE            1
#define SECURE_THREE_VALUES         3
#define SECURE_FOUR_VALUES          4
#define SECURE_VALUE_AND_BUFFER     0x82
#define SECURE_INTERRUPTED          1

/* Addresses of the video hardware that hold protected pictures, which are not used here */
#define PROTECTED_LIMIT             0x70800000
#define PROTECTED_DATA              0x01000000
#define PROTECTED_DATA_SIZE         0x24800000
C_ASSERT(PROTECTED_LIMIT <= VENUS_SPACE_BASE);

#define ELF_MAGIC                   0x464c457f
#define ELF_LOAD                    1
#define ELF_KIND(Flags)             (((Flags) >> 24) & 7)
#define ELF_KIND_HASH               2

typedef struct _ELF_HEADER
{
    ULONG Magic;
    UCHAR Ident[12];
    USHORT Type;
    USHORT Machine;
    ULONG Version;
    ULONG Entry;
    ULONG ProgramOffset;
    ULONG SectionOffset;
    ULONG Flags;
    USHORT HeaderSize;
    USHORT ProgramSize;
    USHORT ProgramCount;
} ELF_HEADER;

typedef struct _ELF_PROGRAM
{
    ULONG Type;
    ULONG Offset;
    ULONG Virtual;
    ULONG Physical;
    ULONG FileSize;
    ULONG MemorySize;
    ULONG Flags;
    ULONG Align;
} ELF_PROGRAM;

NTSTATUS
VenusSecureCall(
    _In_ ULONG Function,
    _In_ ULONG Shape,
    _In_reads_(4) const ULONG64 *Arguments)
{
    register ULONG64 x0 __asm__("x0") = Function;
    register ULONG64 x1 __asm__("x1");
    register ULONG64 x2 __asm__("x2");
    register ULONG64 x3 __asm__("x3");
    register ULONG64 x4 __asm__("x4");
    register ULONG64 x5 __asm__("x5");
    register ULONG64 x6 __asm__("x6") = 0;
    register ULONG64 x7 __asm__("x7");

    /* The secure firmware gives the processor back for interrupts: x6 names the call to resume */
    do
    {
        x1 = Shape;
        x2 = Arguments[0];
        x3 = Arguments[1];
        x4 = Arguments[2];
        x5 = Arguments[3];
        x7 = 0;
        __asm__ __volatile__(
            "smc #0"
            : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
            :
            : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    } while (x0 == SECURE_INTERRUPTED);
    if (x0 || x1)
    {
        DPRINT1("qcomvenus: secure call %08lx returned %I64x %I64x\n", Function, x0, x1);
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

/* The firmware is not part of the system: fwimport.exe takes it from the phone's Android */
BOOLEAN
VenusHaveImage(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(FIRMWARE_HEADER);
    OBJECT_ATTRIBUTES Attributes = RTL_CONSTANT_OBJECT_ATTRIBUTES(&Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE);
    FILE_NETWORK_OPEN_INFORMATION Information;

    PAGED_CODE();
    return NT_SUCCESS(ZwQueryFullAttributesFile(&Attributes, &Information));
}

static
NTSTATUS
VenusReadFile(
    _In_z_ PCWSTR Path,
    _Outptr_ PVOID *Buffer,
    _Out_ PULONG Size)
{
    FILE_STANDARD_INFORMATION Information;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    UNICODE_STRING Name;
    HANDLE File;
    PVOID Data = NULL;
    NTSTATUS Status;

    PAGED_CODE();
    *Buffer = NULL;
    *Size = 0;
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateFile(&File, GENERIC_READ | SYNCHRONIZE, &Attributes, &IoStatus, NULL, FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomvenus: %ws could not be opened: %lx\n", Path, Status);
        return Status;
    }
    Status = ZwQueryInformationFile(File, &IoStatus, &Information, sizeof(Information), FileStandardInformation);
    if (NT_SUCCESS(Status) && (Information.EndOfFile.QuadPart <= 0 || Information.EndOfFile.QuadPart > FIRMWARE_LIMIT))
        Status = STATUS_INVALID_IMAGE_FORMAT;
    if (NT_SUCCESS(Status))
    {
        Data = ExAllocatePoolWithTag(PagedPool, Information.EndOfFile.LowPart, VENUS_TAG);
        if (!Data)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (NT_SUCCESS(Status))
        Status = ZwReadFile(File, NULL, NULL, NULL, &IoStatus, Data, Information.EndOfFile.LowPart, NULL, NULL);
    if (NT_SUCCESS(Status) && IoStatus.Information != Information.EndOfFile.LowPart)
        Status = STATUS_END_OF_FILE;
    ZwClose(File);
    if (!NT_SUCCESS(Status))
    {
        if (Data)
            ExFreePoolWithTag(Data, VENUS_TAG);
        return Status;
    }
    *Buffer = Data;
    *Size = Information.EndOfFile.LowPart;
    return STATUS_SUCCESS;
}

static
BOOLEAN
VenusIsLoaded(
    _In_ const ELF_PROGRAM *Program)
{
    return Program->Type == ELF_LOAD && ELF_KIND(Program->Flags) != ELF_KIND_HASH && Program->MemorySize;
}

static
NTSTATUS
VenusPlaceSegments(
    _In_ PVENUS_DEVICE Device,
    _In_reads_bytes_(Size) const VOID *Image,
    _In_ ULONG Size,
    _Out_ PULONG Used)
{
    const ELF_HEADER *Header = Image;
    const ELF_PROGRAM *Program;
    PHYSICAL_ADDRESS Address;
    ULONG Index, Lowest = MAXULONG, Length, Offset;
    WCHAR Path[RTL_NUMBER_OF(FIRMWARE_SEGMENT)];
    PUCHAR Target;
    PVOID Segment;
    NTSTATUS Status = STATUS_SUCCESS;

    *Used = 0;
    if (Size < sizeof(*Header) || Header->Magic != ELF_MAGIC || Header->ProgramSize != sizeof(*Program) ||
        Header->ProgramOffset > Size || (Header->ProgramOffset & (sizeof(ULONG) - 1)) ||
        Header->ProgramCount > (Size - Header->ProgramOffset) / sizeof(*Program))
    {
        return STATUS_INVALID_IMAGE_FORMAT;
    }
    Program = (const ELF_PROGRAM *)((const UCHAR *)Image + Header->ProgramOffset);
    for (Index = 0; Index < Header->ProgramCount; ++Index)
    {
        if (VenusIsLoaded(&Program[Index]))
            Lowest = min(Lowest, Program[Index].Physical);
    }
    if (Lowest == MAXULONG)
        return STATUS_INVALID_IMAGE_FORMAT;

    Address.QuadPart = (LONGLONG)Device->FirmwareBase;
    Target = MmMapIoSpace(Address, (SIZE_T)Device->FirmwareSize, MmWriteCombined);
    if (!Target)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Target, (SIZE_T)Device->FirmwareSize);
    for (Index = 0; NT_SUCCESS(Status) && Index < Header->ProgramCount; ++Index)
    {
        if (!VenusIsLoaded(&Program[Index]))
            continue;
        Offset = Program[Index].Physical - Lowest;
        if (Offset > Device->FirmwareSize || Program[Index].MemorySize > Device->FirmwareSize - Offset)
        {
            Status = STATUS_INVALID_IMAGE_FORMAT;
            break;
        }
        *Used = max(*Used, Offset + Program[Index].MemorySize);
        if (!Program[Index].FileSize)
            continue;
        RtlStringCbPrintfW(Path, sizeof(Path), FIRMWARE_SEGMENT, Index);
        Status = VenusReadFile(Path, &Segment, &Length);
        if (!NT_SUCCESS(Status))
            break;
        if (Length == Program[Index].FileSize && Length <= Program[Index].MemorySize)
            RtlCopyMemory(Target + Offset, Segment, Length);
        else
            Status = STATUS_INVALID_IMAGE_FORMAT;
        ExFreePoolWithTag(Segment, VENUS_TAG);
    }
    KeMemoryBarrier();
    MmUnmapIoSpace(Target, (SIZE_T)Device->FirmwareSize);
    *Used = (ULONG)ROUND_TO_PAGES(*Used);
    return Status;
}

NTSTATUS
VenusLoadImage(
    _Inout_ PVENUS_DEVICE Device)
{
    ULONG64 Arguments[4] = { SECURE_VIDEO };
    PHYSICAL_ADDRESS Low, High, Boundary;
    PVOID Image, Metadata;
    ULONG Size, Used;
    NTSTATUS Status;

    PAGED_CODE();
    Status = VenusReadFile(FIRMWARE_HEADER, &Image, &Size);
    if (!NT_SUCCESS(Status))
        return Status;
    Low.QuadPart = 0;
    High.QuadPart = MAXULONG;
    Boundary.QuadPart = 0;
    Metadata = MmAllocateContiguousMemorySpecifyCache(Size, Low, High, Boundary, MmNonCached);
    if (!Metadata)
    {
        ExFreePoolWithTag(Image, VENUS_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlCopyMemory(Metadata, Image, Size);
    KeMemoryBarrier();
    Arguments[1] = (ULONG64)MmGetPhysicalAddress(Metadata).QuadPart;
    Status = VenusSecureCall(SECURE_INITIALIZE, SECURE_VALUE_AND_BUFFER, Arguments);
    if (NT_SUCCESS(Status))
        Status = VenusPlaceSegments(Device, Image, Size, &Used);
    if (NT_SUCCESS(Status))
    {
        Arguments[1] = Device->FirmwareBase;
        Arguments[2] = Used;
        Status = VenusSecureCall(SECURE_SET_MEMORY, SECURE_THREE_VALUES, Arguments);
    }
    if (NT_SUCCESS(Status))
    {
        Status = VenusSecureCall(SECURE_START, SECURE_ONE_VALUE, Arguments);
        if (NT_SUCCESS(Status))
        {
            Arguments[0] = 0;
            Arguments[1] = PROTECTED_LIMIT;
            Arguments[2] = PROTECTED_DATA;
            Arguments[3] = PROTECTED_DATA_SIZE;
            Status = VenusSecureCall(SECURE_VIDEO_RANGES, SECURE_FOUR_VALUES, Arguments);
            if (!NT_SUCCESS(Status))
                VenusUnloadImage();
        }
    }
    MmFreeContiguousMemorySpecifyCache(Metadata, Size, MmNonCached);
    ExFreePoolWithTag(Image, VENUS_TAG);
    return Status;
}

VOID
VenusUnloadImage(VOID)
{
    const ULONG64 Arguments[4] = { SECURE_VIDEO };

    VenusSecureCall(SECURE_STOP, SECURE_ONE_VALUE, Arguments);
}
