/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Starts processors whose firmware the secure firmware checks
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

/* The secure firmware's calls for signed images */
#define QCM_IMAGE_HEADERS           0x42000201
#define QCM_IMAGE_HEADERS_ARGUMENTS 0x82
#define QCM_IMAGE_MEMORY            0x42000202
#define QCM_IMAGE_MEMORY_ARGUMENTS  3
#define QCM_IMAGE_START             0x42000205
#define QCM_IMAGE_START_ARGUMENTS   1

static
BOOLEAN
QcmIsLoaded(
    _In_ const QCM_ELF_PART *Part)
{
    return Part->Type == QCM_ELF_LOAD && QCM_ELF_KIND(Part->Flags) != QCM_ELF_HASHES;
}

/* Loads the files "name.mdt" and "name.b00" and up, and starts the processor they are for. The scratch memory holds the headers. */
NTSTATUS
QcmStartImage(
    _In_ PQCM_LINK Link,
    _In_ ULONG Image,
    _In_z_ PCSTR Name,
    _In_ const QCM_MEMORY *Memory,
    _In_ const QCM_MEMORY *Scratch)
{
    ULONG64 Arguments[5] = { Image, Scratch->Physical, 0, 0, 0 };
    ULONG Size = 0, Read, Index, First = MAXULONG, Used = 0, Count, Offset;
    PQCM_ELF_PART Parts;
    QCM_ELF_HEADER Elf;
    CHAR File[32];
    NTSTATUS Status;
    LONG64 Result;

    ASSERT(strlen(Name) < sizeof(File) - sizeof(".b4294967295"));
    sprintf(File, "%s.mdt", Name);
    Status = QcmLoadFile(Link, File, Scratch->Address, Scratch->Size, &Size);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Size < sizeof(Elf))
        return STATUS_INVALID_IMAGE_FORMAT;
    QcmCopy(&Elf, Scratch->Address, sizeof(Elf));
    if (*(PULONG)Elf.Identity != QCM_ELF_MAGIC || Elf.PartSize != sizeof(*Parts) || Elf.Parts > Size ||
        Elf.PartCount * sizeof(*Parts) > Size - Elf.Parts)
    {
        return STATUS_INVALID_IMAGE_FORMAT;
    }
    Count = Elf.PartCount;
    Parts = ExAllocatePoolWithTag(NonPagedPool, Count * sizeof(*Parts) + 1, QCM_TAG);
    if (!Parts)
        return STATUS_INSUFFICIENT_RESOURCES;
    QcmCopy(Parts, Scratch->Address + Elf.Parts, Count * sizeof(*Parts));

    /* The addresses in the file only say how the parts lie to each other */
    for (Index = 0; Index < Count; ++Index)
    {
        if (QcmIsLoaded(&Parts[Index]))
            First = min(First, Parts[Index].Physical);
    }
    for (Index = 0; Index < Count; ++Index)
    {
        if (!QcmIsLoaded(&Parts[Index]))
            continue;
        Offset = Parts[Index].Physical - First;
        if (Offset > Memory->Size || Parts[Index].MemorySize > Memory->Size - Offset || Parts[Index].FileSize > Parts[Index].MemorySize)
        {
            Status = STATUS_INVALID_IMAGE_FORMAT;
            goto Done;
        }
        Used = max(Used, Offset + Parts[Index].MemorySize);
    }

    KeMemoryBarrier();
    Result = QcmSecureCall(QCM_IMAGE_HEADERS, QCM_IMAGE_HEADERS_ARGUMENTS, Arguments);
    DPRINT("qcmodem: headers of %s: %lld\n", Name, Result);
    if (!Result)
    {
        Arguments[1] = Memory->Physical;
        Arguments[2] = ALIGN_UP_BY(Used, PAGE_SIZE);
        Result = QcmSecureCall(QCM_IMAGE_MEMORY, QCM_IMAGE_MEMORY_ARGUMENTS, Arguments);
    }
    for (Index = 0; !Result && Index < Count; ++Index)
    {
        if (!QcmIsLoaded(&Parts[Index]))
            continue;
        Read = 0;
        Offset = Parts[Index].Physical - First;
        sprintf(File, "%s.b%02u", Name, (unsigned int)Index);
        if (Parts[Index].FileSize)
            Status = QcmLoadFile(Link, File, Memory->Address + Offset, Parts[Index].FileSize, &Read);
        if (NT_SUCCESS(Status) && Read != Parts[Index].FileSize)
            Status = STATUS_INVALID_IMAGE_FORMAT;
        if (!NT_SUCCESS(Status))
            goto Done;
        QcmClear(Memory->Address + Offset + Read, Parts[Index].MemorySize - Read);
    }
    DPRINT("qcmodem: memory of %s: %lld\n", Name, Result);
    if (!Result)
    {
        KeMemoryBarrier();
        Arguments[1] = Arguments[2] = 0;
        Result = QcmSecureCall(QCM_IMAGE_START, QCM_IMAGE_START_ARGUMENTS, Arguments);
    }
    if (Result)
    {
        DPRINT1("qcmodem: firmware %s was refused, error %lld\n", Name, Result);
        Status = STATUS_ACCESS_DENIED;
    }

Done:
    ExFreePoolWithTag(Parts, QCM_TAG);
    return Status;
}
