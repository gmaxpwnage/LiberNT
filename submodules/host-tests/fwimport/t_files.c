/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The firmware import against a small phone disk: logical partitions, ext4, FAT and damaged structures
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <hostrt.h>

#define UNIT_TEST
static LONG Allocations;
static PVOID TestAllocate(SIZE_T Size) { ++Allocations; return malloc(Size); }
static VOID TestFree(PVOID Buffer) { --Allocations; free(Buffer); }
#define FwiAllocate(Size)   TestAllocate(Size)
#define FwiFree(Buffer)     TestFree(Buffer)
#include "base/system/fwimport/volume.c"
#include "base/system/fwimport/files.c"
#include "base/system/fwimport/import.c"

/* Sectors: the logical vendor partition is in two pieces, the second one before the first and in another partition */
#define SYSTEM          2048
#define SYSTEM_SIZE     4096
#define VENDOR          8192
#define VENDOR_SIZE     2048
#define MODEM           12288
#define MODEM_SIZE      32768
#define PERSIST         57344
#define PERSIST_SIZE    2048
#define AREAS           61440
#define DISK_SIZE       65536
#define FIRST_PIECE     1024    /* sectors of the first piece, at 2048 in the system partition */
#define SECOND_PIECE    1024    /* at 512 in the vendor partition */

#define BLOCK           4096
#define INODES          256
#define INODE_SIZE      256

static UCHAR Disk[DISK_SIZE * 512], Saved[sizeof(Disk)];
static ULONG64 FailAt;
static ULONG Written;

static struct { CHAR Path[256]; UCHAR Data[0x9000]; ULONG Size; BOOLEAN Closed; } Files[64];
static ULONG FileCount, FullAfter;
static BOOLEAN Kept;

static NTSTATUS Read(PVOID Context, ULONG64 Offset, PVOID Buffer, ULONG Length)
{
    HOST_CHECK(!(Offset % 512) && !(Length % 512) && Length);
    if (Offset > sizeof(Disk) || Length > sizeof(Disk) - Offset)
        return STATUS_END_OF_FILE;
    if (FailAt && Offset <= FailAt && FailAt < Offset + Length)
        return STATUS_IO_DEVICE_ERROR;
    memcpy(Buffer, Disk + Offset, Length);
    return STATUS_SUCCESS;
}

static VOID Put16(PUCHAR At, ULONG Value) { At[0] = (UCHAR)Value; At[1] = (UCHAR)(Value >> 8); }
static VOID Put32(PUCHAR At, ULONG Value) { Put16(At, Value); Put16(At + 2, Value >> 16); }
static VOID Put64(PUCHAR At, ULONG64 Value) { Put32(At, (ULONG)Value); Put32(At + 4, (ULONG)(Value >> 32)); }

/* The pieces of the volume that is built now */
static ULONG64 Pieces[2], PieceSize;
static PUCHAR At(ULONG Block)
{
    ULONG64 Offset = (ULONG64)Block * BLOCK;

    return Disk + (Offset < PieceSize ? Pieces[0] + Offset : Pieces[1] + Offset - PieceSize);
}

static ULONG NextBlock, NextInode;

static PUCHAR Inode(ULONG Number)
{
    ULONG Offset = (Number - 1) * INODE_SIZE;

    return At(4 + Offset / BLOCK) + Offset % BLOCK;
}

static VOID StartExt4(ULONG64 First, ULONG64 Second, ULONG64 Size)
{
    PUCHAR Super;

    Pieces[0] = First; Pieces[1] = Second; PieceSize = Size;
    Super = At(0) + 1024;
    Put32(Super, INODES); Put32(Super + 24, 2); Put32(Super + 32, 32768); Put32(Super + 40, INODES);
    Put16(Super + 56, 0xef53); Put16(Super + 88, INODE_SIZE); Put32(Super + 96, 0x42);
    Put32(At(1) + 8, 4);
    NextBlock = 4 + INODES * INODE_SIZE / BLOCK;
    NextInode = 11;
}

/* Every block is an extent of its own. More than four need a deeper node. The blocks lie backwards, so nothing is read in one go by luck. */
static VOID MakeInode(ULONG Number, ULONG Mode, const UCHAR *Data, ULONG Size, ULONG Hole)
{
    PUCHAR Node = Inode(Number) + 40, Entry;
    ULONG Count = (Size + BLOCK - 1) / BLOCK, Index, Used = 0, Base;

    Put16(Inode(Number), Mode); Put32(Inode(Number) + 4, Size); Put32(Inode(Number) + 32, 0x80000);
    Put16(Node, 0xf30a); Put16(Node + 4, 4);
    if (Count > 4)
    {
        Put16(Node + 2, 1); Put16(Node + 6, 1); Put32(Node + 16, NextBlock);
        Node = At(NextBlock++);
        Put16(Node, 0xf30a); Put16(Node + 4, 340);
    }
    Base = NextBlock; NextBlock += Count;
    for (Index = 0; Index < Count; ++Index)
    {
        if (Index == Hole)
            continue;
        Entry = Node + 12 + 12 * Used++;
        Put32(Entry, Index); Put16(Entry + 4, 1); Put32(Entry + 8, Base + Count - 1 - Index);
        memcpy(At(Base + Count - 1 - Index), Data + Index * BLOCK, min(BLOCK, Size - Index * BLOCK));
    }
    Put16(Node + 2, Used);
}

static UCHAR Folder[BLOCK];
static ULONG FolderEnd, FolderLast;

static VOID StartFolder(VOID) { memset(Folder, 0, sizeof(Folder)); FolderEnd = FolderLast = 0; }
static VOID AddName(ULONG Number, PCSTR Name)
{
    FolderLast = FolderEnd;
    Put32(Folder + FolderEnd, Number); Folder[FolderEnd + 6] = (UCHAR)strlen(Name); memcpy(Folder + FolderEnd + 8, Name, strlen(Name));
    FolderEnd += (8 + (ULONG)strlen(Name) + 3) & ~3;
    Put16(Folder + FolderLast + 4, FolderEnd - FolderLast);
}
static VOID EndFolder(ULONG Number)
{
    Put16(Folder + FolderLast + 4, BLOCK - FolderLast);
    MakeInode(Number, 0x41ed, Folder, BLOCK, MAXULONG);
}

static VOID Fill(PUCHAR Data, ULONG Size, ULONG Seed)
{
    ULONG Index;

    for (Index = 0; Index < Size; ++Index)
        Data[Index] = (UCHAR)(Seed * 31 + Index * 7 + Index / 251);
}

static UCHAR Data[0x9000];
static VOID AddFile(PCSTR Name, ULONG Size, ULONG Seed)
{
    Fill(Data, Size, Seed);
    MakeInode(NextInode, 0x81a4, Data, Size, MAXULONG);
    AddName(NextInode++, Name);
}

/* Three parts, of which the second is empty */
static ULONG MakeHeader(PUCHAR Header, BOOLEAN Wide, ULONG First, ULONG Third)
{
    ULONG Entry = Wide ? 56 : 32, Field = Wide ? 32 : 16, Start = Wide ? 64 : 52;

    memset(Header, 0, 512);
    Put32(Header, 0x464c457f); Header[4] = Wide ? 2 : 1;
    Put32(Header + (Wide ? 32 : 28), Start); Put16(Header + (Wide ? 54 : 42), Entry); Put16(Header + (Wide ? 56 : 44), 3);
    Put32(Header + Start + Field, First); Put32(Header + Start + 2 * Entry + Field, Third);
    return Start + 3 * Entry;
}

static VOID AddProgram(PCSTR Name, BOOLEAN Wide, ULONG First, ULONG Third)
{
    UCHAR Header[512];
    CHAR Path[64];
    ULONG Size = MakeHeader(Header, Wide, First, Third);

    sprintf(Path, "%s.mdt", Name); MakeInode(NextInode, 0x81a4, Header, Size, MAXULONG); AddName(NextInode++, Path);
    sprintf(Path, "%s.b00", Name); AddFile(Path, First, 1);
    sprintf(Path, "%s.b02", Name); AddFile(Path, Third, 3);
}

static VOID AddPartition(ULONG Index, PCSTR Name, ULONG First, ULONG Size)
{
    PUCHAR Entry = Disk + 1024 + Index * 128;

    Entry[0] = Entry[16] = 1; Put64(Entry + 32, First); Put64(Entry + 40, First + Size - 1);
    for (Entry += 56; *Name; Entry += 2)
        *Entry = *Name++;
}

/* Logical partitions as Android's updater writes them: two sets and their backups */
static VOID MakeTables(ULONG Set, BOOLEAN AddsSlot)
{
    PUCHAR Header = Disk + SYSTEM * 512 + 12288 + Set * 4096, Tables = Header + 128;

    memset(Header, 0, 4096);
    Put32(Header, 0x414c5030); Put16(Header + 4, 10); Put32(Header + 8, 128); Put32(Header + 44, 2 * 52 + 3 * 24 + 2 * 64);
    Put32(Header + 80, 0); Put32(Header + 84, 2); Put32(Header + 88, 52);
    Put32(Header + 92, 104); Put32(Header + 96, 3); Put32(Header + 100, 24);
    Put32(Header + 116, 176); Put32(Header + 120, 2); Put32(Header + 124, 64);
    strcpy((char *)Tables, AddsSlot ? "system" : "system_a"); Put32(Tables + 36, AddsSlot ? 2 : 0); Put32(Tables + 44, 1);
    Tables += 52; strcpy((char *)Tables, AddsSlot ? "vendor" : "vendor_a"); Put32(Tables + 36, AddsSlot ? 3 : 1); Put32(Tables + 40, 1); Put32(Tables + 44, 2);
    Tables += 52; Put64(Tables, 8);
    Tables += 24; Put64(Tables, FIRST_PIECE); Put64(Tables + 12, 2048);
    Tables += 24; Put64(Tables, SECOND_PIECE); Put64(Tables + 12, 512); Put32(Tables + 20, 1);
    Tables += 24; strcpy((char *)Tables + 24, AddsSlot ? "system" : "system_a"); Put32(Tables + 60, AddsSlot);
    Tables += 64; strcpy((char *)Tables + 24, AddsSlot ? "vendor" : "vendor_a"); Put32(Tables + 60, AddsSlot);
}

/* FAT16 with sectors of 4096 bytes, as on the phone. The clusters of a file are every other one. */
static ULONG NextCluster;
static USHORT AddFatData(const UCHAR *Bytes, ULONG Size)
{
    PUCHAR Base = Disk + MODEM * 512, Table = Base + 4096;
    ULONG First = NextCluster, Position;

    for (Position = 0; Position < Size; Position += 4096, NextCluster += 2)
    {
        memcpy(Base + 6 * 4096 + (NextCluster - 2) * 4096, Bytes + Position, min(4096, Size - Position));
        Put16(Table + 2 * NextCluster, Position + 4096 < Size ? NextCluster + 2 : 0xffff);
    }
    return (USHORT)First;
}
static VOID FatEntry(PUCHAR Entry, PCSTR Name, UCHAR Kind, ULONG First, ULONG Size)
{
    memcpy(Entry, Name, 11); Entry[11] = Kind; Put16(Entry + 26, First); Put32(Entry + 28, Size);
}

static VOID MakeModem(VOID)
{
    PUCHAR Base = Disk + MODEM * 512;
    UCHAR Image[2 * 4096] = { 0 }, Header[512];
    ULONG Size = MakeHeader(Header, FALSE, 5000, 20000), Index = 0;

    Put16(Base + 11, 4096); Base[13] = 1; Put16(Base + 14, 1); Base[16] = 2; Put16(Base + 17, 128); Put16(Base + 19, MODEM_SIZE / 8); Put16(Base + 22, 2);
    Put16(Base + 510, 0xaa55);
    NextCluster = 2;
    /* A deleted name and a piece of a long one come first, and the last names are in the second cluster of the folder */
    FatEntry(Image, "\xe5" "ODEM   MDT", 0x20, 9, 9);
    FatEntry(Image + 32, "Am.o.d.e.m.", 0x0f, 0, 0);
    for (Index = 2; Index < 128; ++Index)
        FatEntry(Image + 32 * Index, "OTHER   BIN", 0x20, 0, 0);
    FatEntry(Image + 32 * 128, "MBA     MBN", 0x20, (Fill(Data, 9000, 4), AddFatData(Data, 9000)), 9000);
    FatEntry(Image + 32 * 129, "MODEM   MDT", 0x20, AddFatData(Header, Size), Size);
    FatEntry(Image + 32 * 130, "MODEM   B00", 0x20, (Fill(Data, 5000, 1), AddFatData(Data, 5000)), 5000);
    FatEntry(Image + 32 * 131, "MODEM   B02", 0x20, (Fill(Data, 20000, 3), AddFatData(Data, 20000)), 20000);
    FatEntry(Image + 32 * 132, "MODEMR  JSN", 0x20, (Fill(Data, 405, 5), AddFatData(Data, 405)), 405);
    FatEntry(Image + 32 * 133, "VERSION CFG", 0x20, (Fill(Data, 31, 6), AddFatData(Data, 31)), 31);
    FatEntry(Base + 5 * 4096, "IMAGE      ", 0x10, AddFatData(Image, sizeof(Image)), 0);
}

static VOID MakeVendor(PCSTR Properties)
{
    ULONG Firmware = 3;

    StartExt4((SYSTEM + 2048) * 512, (VENDOR + 512) * 512, FIRST_PIECE * 512);
    StartFolder();
    AddName(0, "deleted.bin");
    AddFile("a630_sqe.fw", 0x7d88, 10);
    AddFile("a630_gmu.bin", 0x8000, 11);
    AddProgram("a615_zap", FALSE, 148, 1984);
    AddProgram("venus", FALSE, 212, 2048);
    AddProgram("ipa_fws", FALSE, 212, 320);
    AddProgram("adsp", FALSE, 1044, 236);
    AddFile("wlanmdsp.mbn", 7000, 12);
    AddFile("crbtfw21.tlv", 6000, 13);
    AddFile("crnv21.bin", 4602, 14);
    AddProgram("fpctzappfingerprint", TRUE, 512, 304);
    AddFile("bdwlan-sargo.bin", 300, 20);
    AddFile("bdwlan-sargo-USA.bin", 300, 21);
    EndFolder(Firmware);
    StartFolder();
    AddName(2, "."); AddName(2, ".."); AddName(Firmware, "firmware");
    MakeInode(NextInode, 0x81a4, (const UCHAR *)Properties, (ULONG)strlen(Properties), MAXULONG); AddName(NextInode++, "build.prop");
    EndFolder(2);
}

static VOID MakePersist(VOID)
{
    StartExt4(PERSIST * 512, 0, PERSIST_SIZE * 512);
    StartFolder(); AddName(6, "."); AddName(5, ".."); AddFile("bmi160_0", 700, 30); AddFile("sns_tilt", 1, 31);
    AddFile("not plain", 5, 32); AddFile("..x", 5, 32); EndFolder(6);
    StartFolder(); AddName(6, "registry"); AddFile("sns_reg_config", 553, 33); AddFile("sns_reg_ctrl", 0, 34); EndFolder(5);
    StartFolder(); AddName(5, "registry"); EndFolder(4);
    StartFolder(); AddName(4, "sensors"); EndFolder(2);
}

static VOID MakeDisk(VOID)
{
    PUCHAR Header = Disk + 512;
    ULONG Set;

    memset(Disk, 0, sizeof(Disk));
    Put64(Header, 0x5452415020494645ULL); Put64(Header + 48, DISK_SIZE - 34); Put64(Header + 72, 2); Put32(Header + 80, 128); Put32(Header + 84, 128);
    AddPartition(0, "modem", 100, 1);       /* names that only start like the wanted ones */
    AddPartition(1, "modem_ab", 101, 1);
    AddPartition(3, "system_a", SYSTEM, SYSTEM_SIZE);
    AddPartition(4, "vendor_a", VENDOR, VENDOR_SIZE);
    AddPartition(5, "modem_a", MODEM, MODEM_SIZE);
    AddPartition(9, "persist", PERSIST, PERSIST_SIZE);
    AddPartition(10, "modemst1", AREAS, 16);
    AddPartition(11, "modemst2", AREAS + 16, 16);
    AddPartition(12, "fsg", AREAS + 32, 16);
    AddPartition(13, "fsc", AREAS + 48, 8);
    Fill(Disk + AREAS * 512, 56 * 512, 40);
    Put32(Disk + SYSTEM * 512 + 4096, 0x616c4467); Put32(Disk + SYSTEM * 512 + 4096 + 40, 4096); Put32(Disk + SYSTEM * 512 + 4096 + 44, 2);
    for (Set = 0; Set < 4; ++Set)
        MakeTables(Set, FALSE);
    MakeVendor("# device\nro.x=1\n\nro.product.vendor.device=sargo\nro.y=2\n");
    MakeModem();
    MakePersist();
    memcpy(Saved, Disk, sizeof(Disk));
}

static BOOLEAN Wanted(PVOID Context, PCSTR FolderName, PCSTR Name) { return !Kept || strcmp(Name, "mba.mbn"); }
static NTSTATUS Create(PVOID Context, PCSTR FolderName, PCSTR Name)
{
    if (FileCount == RTL_NUMBER_OF(Files))
        return STATUS_DISK_FULL;
    HOST_CHECK(!FileCount || Files[FileCount - 1].Closed);
    memset(&Files[FileCount], 0, sizeof(Files[0]));
    sprintf(Files[FileCount++].Path, "%s\\%s", FolderName, Name);
    return STATUS_SUCCESS;
}
static NTSTATUS Write(PVOID Context, const VOID *Buffer, ULONG Length)
{
    if (FullAfter && ++Written > FullAfter)
        return STATUS_DISK_FULL;
    /* Damaged sizes can be larger than any file here */
    if (Files[FileCount - 1].Size + Length > sizeof(Files[0].Data))
        return STATUS_DISK_FULL;
    memcpy(Files[FileCount - 1].Data + Files[FileCount - 1].Size, Buffer, Length);
    Files[FileCount - 1].Size += Length;
    return STATUS_SUCCESS;
}
static NTSTATUS Close(PVOID Context, NTSTATUS Status)
{
    Files[FileCount - 1].Closed = TRUE;
    if (!NT_SUCCESS(Status))
        --FileCount;
    return Status;
}

static NTSTATUS Run(PCSTR Region, PFWI_RESULT Result)
{
    FWI_TARGET Target = { NULL, Wanted, Create, Write, Close };
    static FWI_DISK Phone;
    NTSTATUS Status;

    FileCount = Written = 0;
    memset(Result, 0, sizeof(*Result));
    Status = FwiOpenDisk(&Phone, Read, NULL);
    if (NT_SUCCESS(Status))
        Status = FwiImport(&Phone, Region, &Target, Result);
    HOST_CHECK(!Allocations);
    return Status;
}

static BOOLEAN Has(PCSTR Path, ULONG Size, ULONG Seed)
{
    ULONG Index;

    Fill(Data, Size, Seed);
    for (Index = 0; Index < FileCount; ++Index)
    {
        if (!strcmp(Files[Index].Path, Path))
            return Files[Index].Size == Size && !memcmp(Files[Index].Data, Data, Size);
    }
    return FALSE;
}
static BOOLEAN Exists(PCSTR Path)
{
    ULONG Index;

    for (Index = 0; Index < FileCount && strcmp(Files[Index].Path, Path);)
        ++Index;
    return Index < FileCount;
}
static VOID Restore(VOID) { memcpy(Disk, Saved, sizeof(Disk)); FailAt = 0; FullAfter = 0; Kept = FALSE; }

#define ALL_FILES   35

static VOID CheckAll(VOID)
{
    HOST_CHECK(Has("qcom\\a630_sqe.fw", 0x7d88, 10));
    HOST_CHECK(Has("qcom\\a630_gmu.bin", 0x8000, 11));
    HOST_CHECK(Has("qcom\\a615_zap.b00", 148, 1) && Has("qcom\\a615_zap.b02", 1984, 3) && Exists("qcom\\a615_zap.mdt") && !Exists("qcom\\a615_zap.b01"));
    HOST_CHECK(Has("qcom\\video\\venus.b00", 212, 1) && Has("qcom\\video\\venus.b02", 2048, 3) && Exists("qcom\\video\\venus.mdt"));
    HOST_CHECK(Has("qcom\\modem\\mba.mbn", 9000, 4));
    HOST_CHECK(Has("qcom\\modem\\modem.b00", 5000, 1) && Has("qcom\\modem\\modem.b02", 20000, 3) && Exists("qcom\\modem\\modem.mdt"));
    HOST_CHECK(Has("qcom\\modem\\modemr.jsn", 405, 5) && Has("qcom\\modem\\version.cfg", 31, 6));
    HOST_CHECK(Exists("qcom\\modem\\ipa_fws.mdt") && Exists("qcom\\modem\\adsp.mdt") && Has("qcom\\modem\\wlanmdsp.mbn", 7000, 12));
    HOST_CHECK(Has("qca\\crbtfw21.tlv", 6000, 13) && Has("qca\\crnv21.bin", 4602, 14));
    HOST_CHECK(Has("qcom\\fingerprint\\fpctzappfingerprint.b02", 304, 3) && Exists("qcom\\fingerprint\\fpctzappfingerprint.mdt"));
    HOST_CHECK(Has("qcom\\sensors\\sns_reg_config", 553, 33) && Has("qcom\\sensors\\sns_reg_ctrl", 0, 34));
    HOST_CHECK(Has("qcom\\sensors\\registry\\bmi160_0", 700, 30) && Has("qcom\\sensors\\registry\\sns_tilt", 1, 31));
    HOST_CHECK(!Exists("qcom\\sensors\\registry\\not plain") && !Exists("qcom\\sensors\\registry\\..x"));
    HOST_CHECK(Exists("qcom\\modem\\modem_fs1") && Exists("qcom\\modem\\modem_fs2") && Exists("qcom\\modem\\modem_fsg") && Exists("qcom\\modem\\modem_fsc"));
}

static VOID TestWhole(VOID)
{
    FWI_RESULT Result;
    ULONG Set;

    HOST_CHECK(Run("USA", &Result) == STATUS_SUCCESS && Result.Found && !Result.Missing);
    if (Result.Copied != ALL_FILES)
        printf("%lu files\n", (unsigned long)Result.Copied);
    HOST_CHECK(Result.Copied == ALL_FILES && FileCount == ALL_FILES);
    CheckAll();
    HOST_CHECK(Has("qcom\\modem\\bdwlan.bin", 300, 21));
    /* Without a region, with one that has no file, and with one that is no name */
    HOST_CHECK(Run(NULL, &Result) == STATUS_SUCCESS && !Result.Missing && Has("qcom\\modem\\bdwlan.bin", 300, 20));
    HOST_CHECK(Run("JPN", &Result) == STATUS_SUCCESS && !Result.Missing && Has("qcom\\modem\\bdwlan.bin", 300, 20));
    HOST_CHECK(Run("/../USA", &Result) == STATUS_SUCCESS && !Result.Missing && Has("qcom\\modem\\bdwlan.bin", 300, 20));
    /* Names without the slot, as in the image from the factory */
    for (Set = 0; Set < 4; ++Set)
        MakeTables(Set, TRUE);
    HOST_CHECK(Run("USA", &Result) == STATUS_SUCCESS && Result.Copied == ALL_FILES && !Result.Missing);
    CheckAll();
    /* Only the last backup of the tables is left */
    Restore();
    for (Set = 0; Set < 3; ++Set)
        memset(Disk + SYSTEM * 512 + 12288 + Set * 4096, 0xff, 4096);
    HOST_CHECK(Run("USA", &Result) == STATUS_SUCCESS && Result.Copied == ALL_FILES && !Result.Missing);
    /* What is there already stays */
    Restore();
    Kept = TRUE;
    HOST_CHECK(Run("USA", &Result) == STATUS_SUCCESS && Result.Copied == ALL_FILES - 1 && !Result.Missing && !Exists("qcom\\modem\\mba.mbn"));
    Restore();
}

static VOID TestOtherDisks(VOID)
{
    FWI_RESULT Result;

    MakeVendor("ro.product.vendor.device=sargon\n#ro.product.vendor.device=sargo\n");
    HOST_CHECK(Run("USA", &Result) == STATUS_NOT_FOUND && !Result.Found && !FileCount);
    Restore();
    memset(Disk + 512, 0, 512);
    HOST_CHECK(Run("USA", &Result) == STATUS_UNRECOGNIZED_VOLUME && !Result.Found && !FileCount);
    Restore();
    /* LiberNT in the place of Android */
    memset(Disk + SYSTEM * 512, 0, SYSTEM_SIZE * 512);
    HOST_CHECK(Run("USA", &Result) == STATUS_NOT_FOUND && !Result.Found && !FileCount);
    Restore();
}

static PUCHAR FindName(PCSTR Name)
{
    ULONG Length = (ULONG)strlen(Name), Offset;

    for (Offset = SYSTEM * 512; Offset < sizeof(Disk) - Length; ++Offset)
    {
        if (Disk[Offset - 2] == Length && !memcmp(Disk + Offset, Name, Length))
            return Disk + Offset - 8;
    }
    HOST_CHECK(FALSE);
    return NULL;
}

static VOID TestMissing(VOID)
{
    FWI_RESULT Result;
    PUCHAR Entry;

    /* A part of a program is gone, or has another size: the whole program is left out, the rest is copied */
    FindName("adsp.b02")[8] = 'x';
    HOST_CHECK(Run("USA", &Result) == STATUS_SUCCESS && Result.Missing == 1 && !strcmp(Result.FirstMissing, "adsp"));
    HOST_CHECK(Result.Copied == ALL_FILES - 3 && !Exists("qcom\\modem\\adsp.mdt") && !Exists("qcom\\modem\\adsp.b00"));
    Restore();
    Pieces[0] = (SYSTEM + 2048) * 512; Pieces[1] = (VENDOR + 512) * 512; PieceSize = FIRST_PIECE * 512;
    Entry = Inode(FwiGet32(FindName("adsp.b02")));
    Put32(Entry + 4, 237);
    HOST_CHECK(Run("USA", &Result) == STATUS_SUCCESS && Result.Missing == 1 && Result.Copied == ALL_FILES - 3);
    Restore();
    /* An unreadable place in one file */
    Entry = Inode(FwiGet32(FindName("crnv21.bin")));
    FailAt = At(FwiGet32(Entry + 40 + 12 + 8)) - Disk;
    HOST_CHECK(Run("USA", &Result) == STATUS_SUCCESS && Result.Missing == 1 && !strcmp(Result.FirstMissing, "crnv21.bin") && !Exists("qca\\crnv21.bin"));
    HOST_CHECK(Result.Copied == ALL_FILES - 1);
    Restore();
    /* No sensor settings at all */
    memset(Disk + PERSIST * 512, 0, 8192);
    HOST_CHECK(Run("USA", &Result) == STATUS_SUCCESS && Result.Missing == 3 && Result.Copied == ALL_FILES - 4);
    Restore();
    /* A full target ends the import */
    FullAfter = 5;
    HOST_CHECK(Run("USA", &Result) == STATUS_DISK_FULL && Result.Found && Result.Copied == 5 && FileCount == 5);
    Restore();
}

/* Extents that were reserved or left out read as zeros */
static VOID TestHoles(VOID)
{
    FWI_RESULT Result;
    PUCHAR Entry;
    ULONG Index;

    Pieces[0] = (SYSTEM + 2048) * 512; Pieces[1] = (VENDOR + 512) * 512; PieceSize = FIRST_PIECE * 512;
    Entry = Inode(FwiGet32(FindName("wlanmdsp.mbn"))) + 40 + 12;
    Put16(Entry + 4, 0x8001);
    Entry = Inode(FwiGet32(FindName("crbtfw21.tlv"))) + 40 + 12;
    memmove(Entry, Entry + 12, 12); Put16(Entry - 10, 1);
    HOST_CHECK(Run("USA", &Result) == STATUS_SUCCESS && !Result.Missing && Result.Copied == ALL_FILES);
    for (Index = 0; Index < FileCount; ++Index)
    {
        if (!strcmp(Files[Index].Path, "qcom\\modem\\wlanmdsp.mbn"))
        {
            Fill(Data, 7000, 12); memset(Data, 0, BLOCK);
            HOST_CHECK(Files[Index].Size == 7000 && !memcmp(Files[Index].Data, Data, 7000));
        }
        if (!strcmp(Files[Index].Path, "qca\\crbtfw21.tlv"))
        {
            Fill(Data, 6000, 13); memset(Data, 0, BLOCK);
            HOST_CHECK(Files[Index].Size == 6000 && !memcmp(Files[Index].Data, Data, 6000));
        }
    }
    Restore();
}

/* Whatever is on the disk, the import ends, stays inside its buffers and frees them. The checks are the ones in Read, Write and the sanitizer's. */
static VOID TestDamage(VOID)
{
    static const struct { ULONG Offset, Length; } Areas[] =
    {
        { 512, 2560 }, { SYSTEM * 512 + 4096, 64 }, { SYSTEM * 512 + 12288, 512 }, { (SYSTEM + 2048) * 512 + 1024, 256 }, { (SYSTEM + 2048) * 512 + 4096, 64 },
        { (SYSTEM + 2048) * 512 + 4 * BLOCK, 40 * INODE_SIZE }, { MODEM * 512, 64 }, { MODEM * 512 + 4096, 256 }, { MODEM * 512 + 5 * 4096, 64 },
        { PERSIST * 512 + 1024, 256 }, { PERSIST * 512 + 4 * BLOCK, 20 * INODE_SIZE },
    };
    ULONG Round, Seed = 1, Change, Area;
    FWI_RESULT Result;

    for (Round = 0; Round < 3000; ++Round)
    {
        Area = Round % RTL_NUMBER_OF(Areas);
        for (Change = 0; Change < 4; ++Change)
        {
            Seed = Seed * 1103515245 + 12345;
            Disk[Areas[Area].Offset + (Seed >> 8) % Areas[Area].Length] = (Round & 1) ? 0xff : (UCHAR)(Seed >> 24);
        }
        (VOID)Run("USA", &Result);
        memcpy(Disk + Areas[Area].Offset, Saved + Areas[Area].Offset, Areas[Area].Length);
    }
    HOST_CHECK(!memcmp(Disk, Saved, sizeof(Disk)));
}

int main(void)
{
    MakeDisk();
    TestWhole();
    TestOtherDisks();
    TestMissing();
    TestHoles();
    TestDamage();
    return HOST_CHECK_DONE();
}
