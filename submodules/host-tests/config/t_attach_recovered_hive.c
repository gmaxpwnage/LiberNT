/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Writing back the boot hive the loader recovered keeps registry writers out until its dirty blocks are cleared
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntoskrnl.h>
#include <hostrt.h>

static ULONG RegistryLocks, FlusherLocks, Starving, Writes;
static BOOLEAN WriteSucceeds;
static ULONG DirtyBits[4];

static BOOLEAN WritersKeptOut(PCMHIVE Hive)
{
    return RegistryLocks == 1 && FlusherLocks == 1;
}

#define CmpLockRegistry TestLockRegistry
#define CmpUnlockRegistry TestUnlockRegistry
#define CmpTestRegistryLock() (RegistryLocks != 0)
#define CmpLockHiveFlusherExclusive TestLockFlusher
#define CmpUnlockHiveFlusher TestUnlockFlusher
#define CmpBeginStarveWriters() ((void)Starving++)
#define CmpEndStarveWriters() ((void)Starving--)
#define CmpOpenHiveFiles TestOpenHiveFiles
#define HvSyncHiveFromRecover TestSyncHiveFromRecover

static VOID TestLockRegistry(VOID)
{
    RegistryLocks++;
}

static VOID TestUnlockRegistry(VOID)
{
    HOST_CHECK(RegistryLocks == 1 && FlusherLocks == 0);
    RegistryLocks--;
}

/* A flush takes the registry lock first */
static VOID TestLockFlusher(PCMHIVE Hive)
{
    HOST_CHECK(RegistryLocks == 1);
    FlusherLocks++;
}

static VOID TestUnlockFlusher(PCMHIVE Hive)
{
    HOST_CHECK(FlusherLocks == 1);
    FlusherLocks--;
}

static NTSTATUS TestOpenHiveFiles(PCUNICODE_STRING BaseName, PCWSTR Extension, PHANDLE Primary, PHANDLE Log,
                                  PULONG PrimaryDisposition, PULONG LogDisposition, BOOLEAN CreateAllowed,
                                  BOOLEAN MarkAsSystemHive, BOOLEAN NoBuffering, BOOLEAN ForceAccessCheck,
                                  PULONG ClusterSize)
{
    *Primary = (HANDLE)4;
    *Log = (HANDLE)8;
    return STATUS_SUCCESS;
}

/* Every block has to be written, and nobody may change one until the dirty bits are cleared */
static BOOLEAN TestSyncHiveFromRecover(PHHIVE Hive)
{
    Writes++;
    HOST_CHECK(WritersKeptOut(CONTAINING_RECORD(Hive, CMHIVE, Hive)));
    HOST_CHECK(RtlAreBitsSet(&Hive->DirtyVector, 0, Hive->DirtyVector.SizeOfBitMap));
    return WriteSucceeds;
}

#include "cm_attach_hive.h"

static void Attach(ULONG BootRecover, BOOLEAN Succeeds)
{
    static CMHIVE Hive;
    static HBASE_BLOCK Base;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"SYSTEM");

    memset(&Hive, 0, sizeof(Hive));
    memset(DirtyBits, 0, sizeof(DirtyBits));
    DirtyBits[0] = 0x10;
    Base.BootRecover = BootRecover;
    Hive.Hive.BaseBlock = &Base;
    RtlInitializeBitMap(&Hive.Hive.DirtyVector, DirtyBits, 128);
    Hive.Hive.DirtyCount = 1;
    WriteSucceeds = Succeeds;
    Writes = 0;

    HOST_CHECK(NT_SUCCESS(CmpAttachHiveFile(&Hive, &Name)));
    HOST_CHECK(RegistryLocks == 0 && FlusherLocks == 0 && Starving == 0);
    HOST_CHECK(Hive.FileHandles[HFILE_TYPE_PRIMARY] == (HANDLE)4 && Hive.FileHandles[HFILE_TYPE_LOG] == (HANDLE)8);
    HOST_CHECK(Writes == (BootRecover ? 1 : 0));

    if (!BootRecover)
        HOST_CHECK(DirtyBits[0] == 0x10 && Hive.Hive.DirtyCount == 1);
    else if (Succeeds)
        HOST_CHECK(DirtyBits[0] == 0 && Hive.Hive.DirtyCount == 0 && Base.BootRecover == HBOOT_NO_BOOT_RECOVER);
    else
        HOST_CHECK(DirtyBits[3] == MAXULONG && Base.BootRecover == HBOOT_BOOT_RECOVERED_BY_HIVE_LOG);
}

int main(void)
{
    Attach(HBOOT_NO_BOOT_RECOVER, TRUE);
    Attach(HBOOT_BOOT_RECOVERED_BY_HIVE_LOG, TRUE);
    Attach(HBOOT_BOOT_RECOVERED_BY_HIVE_LOG, FALSE);
    return HOST_CHECK_DONE();
}
