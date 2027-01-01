/*
 * PROJECT:     LiberNT Phone Firmware Import
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which files the drivers of the phone need, and where the phone has them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "precomp.h"

#define FWI_PROGRAM_PART_LIMIT      64
#define FWI_PATH_LENGTH             (2 * FWI_NAME_LENGTH)
#define FWI_PROPERTIES_LIMIT        0x10000

#define ELF_MAGIC                   0x464c457f
#define ELF_32_BIT                  1
#define ELF_64_BIT                  2

typedef enum _FWI_SOURCE
{
    FwiVendor,
    FwiModem,
    FwiPersist,
    FwiSourceCount
} FWI_SOURCE;

typedef enum _FWI_KIND
{
    FwiSingle,      /* one file */
    FwiProgram,     /* name.mdt, which has the headers, and name.b00 and up, the parts they describe */
    FwiAll          /* every file of a folder */
} FWI_KIND;

typedef struct _FWI_ITEM
{
    FWI_SOURCE Source;
    FWI_KIND Kind;
    PCSTR Path;
    PCSTR Folder;
} FWI_ITEM;

static const FWI_ITEM FwiItems[] =
{
    /* Graphics */
    { FwiVendor, FwiSingle, "firmware/a630_sqe.fw", "qcom" },
    { FwiVendor, FwiSingle, "firmware/a630_gmu.bin", "qcom" },
    { FwiVendor, FwiProgram, "firmware/a615_zap", "qcom" },
    /* Video decoder */
    { FwiVendor, FwiProgram, "firmware/venus", "qcom\\video" },
    /* Modem, packet engine, audio processor and Wi-Fi */
    { FwiModem, FwiSingle, "image/mba.mbn", "qcom\\modem" },
    { FwiModem, FwiProgram, "image/modem", "qcom\\modem" },
    { FwiModem, FwiSingle, "image/modemr.jsn", "qcom\\modem" },
    { FwiModem, FwiSingle, "image/version.cfg", "qcom\\modem" },
    { FwiVendor, FwiProgram, "firmware/ipa_fws", "qcom\\modem" },
    { FwiVendor, FwiProgram, "firmware/adsp", "qcom\\modem" },
    { FwiVendor, FwiSingle, "firmware/wlanmdsp.mbn", "qcom\\modem" },
    /* Bluetooth */
    { FwiVendor, FwiSingle, "firmware/crbtfw21.tlv", "qca" },
    { FwiVendor, FwiSingle, "firmware/crnv21.bin", "qca" },
    /* Fingerprint sensor */
    { FwiVendor, FwiProgram, "firmware/fpctzappfingerprint", "qcom\\fingerprint" },
    /* Settings and calibration of the sensors */
    { FwiPersist, FwiSingle, "sensors/registry/sns_reg_config", "qcom\\sensors" },
    { FwiPersist, FwiSingle, "sensors/registry/sns_reg_ctrl", "qcom\\sensors" },
    { FwiPersist, FwiAll, "sensors/registry/registry", "qcom\\sensors\\registry" },
};

/* The storage areas of the modem: identity and calibration of this one phone */
static const struct
{
    PCSTR Partition;
    PCSTR Name;
} FwiAreas[] =
{
    { "modemst1", "modem_fs1" },
    { "modemst2", "modem_fs2" },
    { "fsg", "modem_fsg" },
    { "fsc", "modem_fsc" },
};

typedef struct _FWI_IMPORT
{
    PFWI_TARGET Target;
    PFWI_RESULT Result;
    PUCHAR Piece;
    BOOLEAN Mounted[FwiSourceCount];
    FWI_FILE_SYSTEM FileSystems[FwiSourceCount];
} FWI_IMPORT, *PFWI_IMPORT;

static
VOID
FwiMiss(
    _Inout_ PFWI_IMPORT Import,
    _In_z_ PCSTR Name)
{
    if (!Import->Result->Missing++)
        _snprintf(Import->Result->FirstMissing, sizeof(Import->Result->FirstMissing) - 1, "%s", Name);
}

static
PCSTR
FwiLastName(
    _In_z_ PCSTR Path)
{
    PCSTR Last = strrchr(Path, '/');

    return Last ? Last + 1 : Path;
}

/* The names become names of files here, so nothing but plain ones passes */
static
BOOLEAN
FwiIsPlainName(
    _In_z_ PCSTR Name)
{
    static const CHAR Plain[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";

    return *Name && *Name != '.' && !Name[strspn(Name, Plain)];
}

/* A source that cannot be read counts as missing; only the target ends the import */
static
NTSTATUS
FwiCopy(
    _Inout_ PFWI_IMPORT Import,
    _Inout_opt_ PFWI_FILE File,
    _In_opt_ const FWI_VOLUME *Volume,
    _In_z_ PCSTR Folder,
    _In_z_ PCSTR Name)
{
    ULONG64 Size = File ? File->Size : Volume->Extents[0].Length, Position;
    ULONG Length;
    NTSTATUS Status, ReadStatus = STATUS_SUCCESS;

    if (!Import->Target->Wanted(Import->Target->Context, Folder, Name))
        return STATUS_SUCCESS;
    if ((File && File->Folder) || Size > FWI_FILE_LIMIT)
    {
        FwiMiss(Import, Name);
        return STATUS_SUCCESS;
    }
    Status = Import->Target->Create(Import->Target->Context, Folder, Name);
    if (!NT_SUCCESS(Status))
        return Status;
    for (Position = 0; Position < Size; Position += Length)
    {
        Length = (ULONG)min(Size - Position, FWI_PIECE_SIZE);
        if (File)
            ReadStatus = FwiReadFile(File, Position, Import->Piece, FWI_PIECE_SIZE);
        else
            ReadStatus = FwiReadVolume(Volume, Position, Import->Piece, Length);
        if (!NT_SUCCESS(ReadStatus))
            break;
        Status = Import->Target->Write(Import->Target->Context, Import->Piece, Length);
        if (!NT_SUCCESS(Status))
            break;
    }
    if (!NT_SUCCESS(ReadStatus))
    {
        FwiMiss(Import, Name);
        Import->Target->Close(Import->Target->Context, ReadStatus);
        return STATUS_SUCCESS;
    }
    Status = Import->Target->Close(Import->Target->Context, Status);
    if (NT_SUCCESS(Status))
        ++Import->Result->Copied;
    return Status;
}

static
NTSTATUS
FwiCopyPath(
    _Inout_ PFWI_IMPORT Import,
    _In_ FWI_SOURCE Source,
    _In_z_ PCSTR Path,
    _In_z_ PCSTR Folder,
    _In_z_ PCSTR Name)
{
    FWI_FILE File;

    if (!Import->Mounted[Source] || !NT_SUCCESS(FwiOpenFile(&Import->FileSystems[Source], Path, &File)))
    {
        FwiMiss(Import, Name);
        return STATUS_SUCCESS;
    }
    return FwiCopy(Import, &File, NULL, Folder, Name);
}

/* Sizes of the parts, from the headers in the .mdt file */
static
ULONG
FwiReadParts(
    _In_reads_bytes_(Size) const UCHAR *Header,
    _In_ ULONG Size,
    _Out_writes_(FWI_PROGRAM_PART_LIMIT) PULONG64 Parts)
{
    ULONG64 Table = 0;
    ULONG EntrySize, Count, Index;
    BOOLEAN Wide;

    if (Size < 64 || *(const ULONG *)Header != ELF_MAGIC || (Header[4] != ELF_32_BIT && Header[4] != ELF_64_BIT))
        return 0;
    Wide = Header[4] == ELF_64_BIT;
    RtlCopyMemory(&Table, Header + (Wide ? 32 : 28), Wide ? sizeof(ULONG64) : sizeof(ULONG));
    EntrySize = *(const USHORT *)(Header + (Wide ? 54 : 42));
    Count = *(const USHORT *)(Header + (Wide ? 56 : 44));
    if (EntrySize != (Wide ? 56u : 32u) || !Count || Count > FWI_PROGRAM_PART_LIMIT || Table > Size || Count * EntrySize > Size - Table)
        return 0;
    for (Index = 0; Index < Count; ++Index)
    {
        Parts[Index] = 0;
        RtlCopyMemory(&Parts[Index], Header + Table + Index * EntrySize + (Wide ? 32 : 16), Wide ? sizeof(ULONG64) : sizeof(ULONG));
    }
    return Count;
}

/* The secure world refuses a program of which one part is from another version, so all have to fit before the first is copied */
static
NTSTATUS
FwiCopyProgram(
    _Inout_ PFWI_IMPORT Import,
    _In_ const FWI_ITEM *Item)
{
    ULONG64 Parts[FWI_PROGRAM_PART_LIMIT];
    CHAR Path[FWI_PATH_LENGTH];
    ULONG Count = 0, Index;
    FWI_FILE File;
    NTSTATUS Status;

    _snprintf(Path, sizeof(Path), "%s.mdt", Item->Path);
    if (Import->Mounted[Item->Source] && NT_SUCCESS(FwiOpenFile(&Import->FileSystems[Item->Source], Path, &File)) && !File.Folder &&
        File.Size <= FWI_PIECE_SIZE && NT_SUCCESS(FwiReadFile(&File, 0, Import->Piece, FWI_PIECE_SIZE)))
    {
        Count = FwiReadParts(Import->Piece, (ULONG)File.Size, Parts);
    }
    for (Index = 0; Index < Count; ++Index)
    {
        _snprintf(Path, sizeof(Path), "%s.b%02lu", Item->Path, (unsigned long)Index);
        if (Parts[Index] && (!NT_SUCCESS(FwiOpenFile(&Import->FileSystems[Item->Source], Path, &File)) || File.Folder || File.Size != Parts[Index]))
            break;
    }
    if (!Count || Index < Count)
    {
        FwiMiss(Import, FwiLastName(Item->Path));
        return STATUS_SUCCESS;
    }
    for (Index = 0; Index < Count; ++Index)
    {
        if (!Parts[Index])
            continue;
        _snprintf(Path, sizeof(Path), "%s.b%02lu", Item->Path, (unsigned long)Index);
        Status = FwiCopyPath(Import, Item->Source, Path, Item->Folder, FwiLastName(Path));
        if (!NT_SUCCESS(Status))
            return Status;
    }
    _snprintf(Path, sizeof(Path), "%s.mdt", Item->Path);
    return FwiCopyPath(Import, Item->Source, Path, Item->Folder, FwiLastName(Path));
}

static
NTSTATUS
FwiCopyAll(
    _Inout_ PFWI_IMPORT Import,
    _In_ const FWI_ITEM *Item)
{
    PFWI_FILE_SYSTEM FileSystem = &Import->FileSystems[Item->Source];
    ULONG64 Position = 0;
    ULONG Count = 0;
    FWI_ENTRY Entry;
    FWI_FILE Folder, File;
    PUCHAR Block;
    NTSTATUS Status;

    if (!Import->Mounted[Item->Source] || !NT_SUCCESS(FwiOpenFile(FileSystem, Item->Path, &Folder)) || !Folder.Folder)
    {
        FwiMiss(Import, Item->Path);
        return STATUS_SUCCESS;
    }
    Block = FwiAllocate(FWI_BLOCK_LIMIT);
    if (!Block)
        return STATUS_INSUFFICIENT_RESOURCES;
    for (;;)
    {
        Status = FwiNextName(&Folder, &Position, Block, &Entry);
        if (!NT_SUCCESS(Status))
            break;
        if (!FwiIsPlainName(Entry.Name))
            continue;
        if (!NT_SUCCESS(FwiOpenEntry(FileSystem, &Entry, &File)))
        {
            FwiMiss(Import, Entry.Name);
            continue;
        }
        if (File.Folder)
            continue;
        ++Count;
        Status = FwiCopy(Import, &File, NULL, Item->Folder, Entry.Name);
        if (!NT_SUCCESS(Status))
        {
            FwiFree(Block);
            return Status;
        }
    }
    FwiFree(Block);
    if (Status != STATUS_NO_MORE_FILES || !Count)
        FwiMiss(Import, Item->Path);
    return STATUS_SUCCESS;
}

/* Android's list of properties names the phone. Only one kind has drivers here. */
static
BOOLEAN
FwiIsKnownPhone(
    _Inout_ PFWI_IMPORT Import)
{
    static const CHAR Wanted[] = "ro.product.vendor.device=sargo";
    PCSTR Line;
    FWI_FILE File;

    if (!NT_SUCCESS(FwiOpenFile(&Import->FileSystems[FwiVendor], "build.prop", &File)) || File.Folder || File.Size > FWI_PROPERTIES_LIMIT ||
        !NT_SUCCESS(FwiReadFile(&File, 0, Import->Piece, 2 * FWI_PROPERTIES_LIMIT)))
    {
        return FALSE;
    }
    /* What lies behind the file is zero */
    for (Line = (PCSTR)Import->Piece; Line; Line = strchr(Line, '\n'))
    {
        if (*Line == '\n')
            ++Line;
        if (!strncmp(Line, Wanted, sizeof(Wanted) - 1) && strchr("\r\n", Line[sizeof(Wanted) - 1]))
            return TRUE;
    }
    return FALSE;
}

/* The files of the modem and of the vendor belong together, so both come from the same slot. LiberNT may have replaced the other one. */
static
NTSTATUS
FwiFindSources(
    _Inout_ PFWI_IMPORT Import,
    _In_ PFWI_DISK Disk)
{
    CHAR ModemName[] = "modem_?", VendorName[] = "vendor_?";
    FWI_VOLUME Volume;
    FWI_FILE File;
    CHAR Slot;

    for (Slot = 'a'; Slot <= 'b'; ++Slot)
    {
        ModemName[sizeof(ModemName) - 2] = Slot;
        VendorName[sizeof(VendorName) - 2] = Slot;
        if (!NT_SUCCESS(FwiFindLogical(Disk, VendorName, Slot, &Volume)) || !NT_SUCCESS(FwiMount(&Volume, &Import->FileSystems[FwiVendor])) ||
            !FwiIsKnownPhone(Import))
        {
            continue;
        }
        if (!FwiFindPartition(Disk, ModemName, &Volume) || !NT_SUCCESS(FwiMount(&Volume, &Import->FileSystems[FwiModem])) ||
            !NT_SUCCESS(FwiOpenFile(&Import->FileSystems[FwiModem], "image/modem.mdt", &File)))
        {
            continue;
        }
        Import->Mounted[FwiVendor] = Import->Mounted[FwiModem] = TRUE;
        Import->Mounted[FwiPersist] = FwiFindPartition(Disk, "persist", &Volume) &&
                                      NT_SUCCESS(FwiMount(&Volume, &Import->FileSystems[FwiPersist]));
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_FOUND;
}

NTSTATUS
FwiImport(
    _In_ PFWI_DISK Disk,
    _In_opt_z_ PCSTR Region,
    _In_ PFWI_TARGET Target,
    _Out_ PFWI_RESULT Result)
{
    CHAR Path[FWI_PATH_LENGTH];
    PFWI_IMPORT Import;
    FWI_VOLUME Volume;
    FWI_FILE File;
    ULONG Index;
    NTSTATUS Status;

    RtlZeroMemory(Result, sizeof(*Result));
    Import = FwiAllocate(sizeof(*Import));
    if (!Import)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Import, sizeof(*Import));
    Import->Target = Target;
    Import->Result = Result;
    Import->Piece = FwiAllocate(FWI_PIECE_SIZE);
    Status = Import->Piece ? FwiFindSources(Import, Disk) : STATUS_INSUFFICIENT_RESOURCES;
    Result->Found = NT_SUCCESS(Status);

    for (Index = 0; NT_SUCCESS(Status) && Index < RTL_NUMBER_OF(FwiItems); ++Index)
    {
        switch (FwiItems[Index].Kind)
        {
            case FwiSingle:
                Status = FwiCopyPath(Import, FwiItems[Index].Source, FwiItems[Index].Path, FwiItems[Index].Folder, FwiLastName(FwiItems[Index].Path));
                break;
            case FwiProgram:
                Status = FwiCopyProgram(Import, &FwiItems[Index]);
                break;
            case FwiAll:
                Status = FwiCopyAll(Import, &FwiItems[Index]);
                break;
        }
    }
    if (NT_SUCCESS(Status))
    {
        /* The limits of the Wi-Fi radio depend on where the phone was sold; the file without a region fits all */
        strcpy(Path, "firmware/bdwlan-sargo.bin");
        if (Region && FwiIsPlainName(Region) && strlen(Region) < FWI_NAME_LENGTH / 2)
            _snprintf(Path, sizeof(Path), "firmware/bdwlan-sargo-%s.bin", Region);
        if (!NT_SUCCESS(FwiOpenFile(&Import->FileSystems[FwiVendor], Path, &File)))
            strcpy(Path, "firmware/bdwlan-sargo.bin");
        Status = FwiCopyPath(Import, FwiVendor, Path, "qcom\\modem", "bdwlan.bin");
    }
    for (Index = 0; NT_SUCCESS(Status) && Index < RTL_NUMBER_OF(FwiAreas); ++Index)
    {
        if (FwiFindPartition(Disk, FwiAreas[Index].Partition, &Volume))
            Status = FwiCopy(Import, NULL, &Volume, "qcom\\modem", FwiAreas[Index].Name);
        else
            FwiMiss(Import, FwiAreas[Index].Name);
    }
    if (Import->Piece)
        FwiFree(Import->Piece);
    FwiFree(Import);
    return Status;
}
