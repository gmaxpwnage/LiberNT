/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Power, clocks, memory ownership and firmware of the modem processor (SDM670)
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#include <libernt/drivers/sdm670power.h>

/* Resources and their highest levels, from the command database of the chip. The normal levels carry the highest clocks that this
 * side runs from them: 384 MHz for the eMMC, 430 MHz for the display and 404 MHz for the cameras. */
#define QCM_POWER_CX                0x30000
#define QCM_POWER_CX_TOP            7
#define QCM_POWER_CX_NORMAL         6
#define QCM_POWER_MX                0x30010
#define QCM_POWER_MX_TOP            4
#define QCM_POWER_MX_NORMAL         3
#define QCM_POWER_MODEM             0x30060
#define QCM_POWER_MODEM_TOP         8
#define QCM_POWER_CRYSTAL           0x30080
#define QCM_POWER_CRYSTAL_ON        3

/* Mailbox of the always-on processor */
#define QCM_MAILBOX_MAGIC           0x4d41494c
#define QCM_MAILBOX_UP              0xffff
#define QCM_MAILBOX_MESSAGE         64
#define QCM_RING_MAILBOX            1

/* Global clock controller */
#define QCM_CLOCK_VOTES             0x52004
#define QCM_CLOCK_VOTES_MODEM       ((1UL << 10) | (1UL << 13) | (1UL << 17))
#define QCM_CLOCK_CONFIG_BUS        0x8a000
#define QCM_CLOCK_MULTIMEDIA_BUS    0x8a004
#define QCM_CLOCK_SYSTEM_BUS        0x8a150
#define QCM_CLOCK_MEMORY            0x8a154

/* Modem processor */
#define QCM_CORE_SLEEP_CLOCK        0x3c
#define QCM_CORE_CLOCK_OFF          0x80000000UL
#define QCM_CORE_START              0x400
#define QCM_CORE_BOOT               0x404
#define QCM_POWER_SYNC_MODEM        (1UL << 9)

/* Status words shared with the boot program */
#define QCM_STATUS_IMAGE            0x00
#define QCM_STATUS_ROM              0x04
#define QCM_STATUS_COMMAND          0x08
#define QCM_STATUS_PROGRAM          0x0c
#define QCM_STATUS_HEADERS          0x10
#define QCM_STATUS_FIRMWARE         0x14
#define QCM_STATUS_LOADED           0x18
#define QCM_STATUS_POWERED          0x40
#define QCM_COMMAND_HEADERS         1
#define QCM_COMMAND_LOAD            2
#define QCM_PROGRAM_STARTED         0           /* Any positive status */
#define QCM_PROGRAM_HEADERS_OK      3
#define QCM_PROGRAM_FIRMWARE_OK     4

/* The secure firmware's call that changes the owners of memory */
#define QCM_CALL_ASSIGN             0xc2000c16
#define QCM_CALL_ASSIGN_ARGUMENTS   0x1117
#define QCM_ACCESS_READ_WRITE       6
#define QCM_OWNERS_MAXIMUM          4

/* The headers of the firmware follow the boot program in its memory */
#define QCM_BOOT_PROGRAM_SIZE       0x100000
#define QCM_HEADERS_MAXIMUM         0x10000

typedef struct _QCM_MEMORY_RANGE
{
    ULONG64 Physical;
    ULONG64 Size;
} QCM_MEMORY_RANGE, *PQCM_MEMORY_RANGE;

typedef struct _QCM_NEW_OWNER
{
    ULONG Owner;
    ULONG Access;
    ULONG64 Context;
    ULONG ContextSize;
    ULONG Reserved;
} QCM_NEW_OWNER, *PQCM_NEW_OWNER;

/* Laid out in the exchange page */
typedef struct _QCM_ASSIGN
{
    ULONG64 More[4];
    QCM_MEMORY_RANGE Range;
    QCM_NEW_OWNER To[QCM_OWNERS_MAXIMUM];
    ULONG From[QCM_OWNERS_MAXIMUM];
} QCM_ASSIGN, *PQCM_ASSIGN;

C_ASSERT(sizeof(QCM_NEW_OWNER) == 24);

static
ULONG
QcmRead(
    _In_ PUCHAR Base,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Base + Offset));
}

static
VOID
QcmWrite(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Base + Offset), Value);
}

static
NTSTATUS
QcmWait(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ ULONG Mask,
    _In_ ULONG Expected,
    _In_ ULONG Milliseconds,
    _In_z_ PCSTR What)
{
    ULONG Waited, Value = 0;

    for (Waited = 0; Waited < Milliseconds * 20; ++Waited)
    {
        Value = QcmRead(Base, Offset);
        if ((Value & Mask) == Expected)
            return STATUS_SUCCESS;
        KeStallExecutionProcessor(50);
    }
    DPRINT1("qcmodem: %s: no answer, %08lx\n", What, Value);
    return STATUS_IO_TIMEOUT;
}

VOID
QcmSleep(
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Pause;

    Pause.QuadPart = -(LONG64)Milliseconds * 10000;
    KeDelayExecutionThread(KernelMode, FALSE, &Pause);
}

NTSTATUS
QcmRequestPower(
    _In_ PQCM_LINK Link,
    _In_ ULONG Resource,
    _In_ ULONG Value)
{
    return Sdm670RequestPower(Link->Hardware.PowerRequests, Resource, Value);
}

NTSTATUS
QcmSetRadioPower(
    _In_ PQCM_LINK Link,
    _In_ BOOLEAN On)
{
    return Sdm670RadioPower(Link->Hardware.PowerRequests, On);
}

/* Tells the always-on processor that another one starts */
NTSTATUS
QcmAnnounceImage(
    _In_ PQCM_LINK Link,
    _In_z_ PCSTR Name)
{
    ULONG Words[QCM_MAILBOX_MESSAGE / sizeof(ULONG)] = { 0 };
    enum { Magic, Version, Features, TheirLink, TheirLinkSeen, TheirChannel, TheirChannelSeen, TheirSize, TheirOffset,
           OurLink, OurLinkSeen, OurChannel, OurChannelSeen, OurSize, OurOffset };
    PUCHAR Mailbox = Link->Hardware.PowerMailbox;
    ULONG Offset, Index;
    NTSTATUS Status;

#define QCM_WORD(Name) ((Name) * sizeof(ULONG))
    if (QcmRead(Mailbox, QCM_WORD(Magic)) != QCM_MAILBOX_MAGIC || QcmRead(Mailbox, QCM_WORD(Version)) != 1)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    if (QcmRead(Mailbox, QCM_WORD(OurChannelSeen)) != QCM_MAILBOX_UP)
    {
        QcmWrite(Mailbox, QCM_WORD(TheirLinkSeen), QcmRead(Mailbox, QCM_WORD(TheirLink)));
        QcmWrite(Mailbox, QCM_WORD(OurLink), QCM_MAILBOX_UP);
        QcmRingDoorbell(Link, QCM_RING_MAILBOX);
        Status = QcmWait(Mailbox, QCM_WORD(OurLinkSeen), MAXULONG, QCM_MAILBOX_UP, 100, "power mailbox");
        if (!NT_SUCCESS(Status))
            return Status;
        QcmWrite(Mailbox, QCM_WORD(OurChannel), QCM_MAILBOX_UP);
        QcmRingDoorbell(Link, QCM_RING_MAILBOX);
        Status = QcmWait(Mailbox, QCM_WORD(TheirChannel), MAXULONG, QCM_MAILBOX_UP, 100, "power mailbox");
        if (!NT_SUCCESS(Status))
            return Status;
        QcmWrite(Mailbox, QCM_WORD(TheirChannelSeen), QCM_MAILBOX_UP);
        QcmRingDoorbell(Link, QCM_RING_MAILBOX);
        Status = QcmWait(Mailbox, QCM_WORD(OurChannelSeen), MAXULONG, QCM_MAILBOX_UP, 100, "power mailbox");
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Offset = QcmRead(Mailbox, QCM_WORD(OurOffset));
    if (QcmRead(Mailbox, QCM_WORD(OurSize)) < sizeof(ULONG) + sizeof(Words) || Offset > PAGE_SIZE - sizeof(ULONG) - sizeof(Words))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
#undef QCM_WORD
    ASSERT(strlen(Name) <= 8);
    sprintf((PCHAR)Words, "{class: image, res: load_state, name: %s, val: on}", Name);
    for (Index = 0; Index < sizeof(Words) / sizeof(ULONG); ++Index)
        QcmWrite(Mailbox, Offset + sizeof(ULONG) * (Index + 1), Words[Index]);
    QcmWrite(Mailbox, Offset, sizeof(Words));
    QcmRingDoorbell(Link, QCM_RING_MAILBOX);
    return QcmWait(Mailbox, Offset, MAXULONG, 0, 100, "power message");
}

NTSTATUS
QcmSetOwners(
    _In_ PQCM_LINK Link,
    _In_ ULONG64 Physical,
    _In_ ULONG Size,
    _In_ ULONG From,
    _In_ ULONG To)
{
    PQCM_ASSIGN Assign = (PQCM_ASSIGN)Link->Exchange.Address;
    ULONG64 Page = Link->Exchange.Physical, Arguments[5];
    ULONG Bit, FromCount = 0, ToCount = 0;
    LONG64 Result;

    RtlZeroMemory(Assign, sizeof(*Assign));
    for (Bit = 0; Bit < 32; ++Bit)
    {
        if ((From & (1UL << Bit)) && FromCount < QCM_OWNERS_MAXIMUM)
            Assign->From[FromCount++] = Bit;
        if ((To & (1UL << Bit)) && ToCount < QCM_OWNERS_MAXIMUM)
        {
            Assign->To[ToCount].Owner = Bit;
            Assign->To[ToCount++].Access = QCM_ACCESS_READ_WRITE;
        }
    }
    Assign->Range.Physical = Physical;
    Assign->Range.Size = Size;
    Assign->More[0] = FromCount * sizeof(ULONG);
    Assign->More[1] = Page + FIELD_OFFSET(QCM_ASSIGN, To);
    Assign->More[2] = ToCount * sizeof(QCM_NEW_OWNER);
    KeMemoryBarrier();

    Arguments[0] = Page + FIELD_OFFSET(QCM_ASSIGN, Range);
    Arguments[1] = sizeof(Assign->Range);
    Arguments[2] = Page + FIELD_OFFSET(QCM_ASSIGN, From);
    Arguments[3] = Page;
    Arguments[4] = 0;
    Result = QcmSecureCall(QCM_CALL_ASSIGN, QCM_CALL_ASSIGN_ARGUMENTS, Arguments);
    if (Result)
    {
        DPRINT1("qcmodem: memory at %llx not moved from %lx to %lx, error %lld\n", Physical, From, To, Result);
        return STATUS_ACCESS_DENIED;
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
QcmWaitProgram(
    _In_ PQCM_LINK Link,
    _In_ ULONG Expected,
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Pause;
    ULONG Waited, Value = 0;

    /* Checking the firmware takes long, so the processor is left to others */
    Pause.QuadPart = -10000;
    for (Waited = 0; Waited < Milliseconds; ++Waited)
    {
        Value = QcmRead(Link->Hardware.Status, QCM_STATUS_PROGRAM);
        if ((LONG)Value > 0 && (Value == Expected || Expected == QCM_PROGRAM_STARTED))
        {
            DPRINT("qcmodem: boot program status %lx\n", Value);
            return STATUS_SUCCESS;
        }
        if ((LONG)Value < 0)
            break;
        KeDelayExecutionThread(KernelMode, FALSE, &Pause);
    }
    DPRINT1("qcmodem: the boot program stopped, status %lx instead of %lx\n", Value, Expected);
    return STATUS_IMAGE_CHECKSUM_MISMATCH;
}

static
NTSTATUS
QcmStartBootProgram(
    _Inout_ PQCM_LINK Link)
{
    PQCM_HARDWARE Hardware = &Link->Hardware;
    NTSTATUS Status;
    ULONG Size;

    Status = QcmLoadFile(Link, "mba.mbn", Link->BootMemory.Address, QCM_BOOT_PROGRAM_SIZE, &Size);
    if (!NT_SUCCESS(Status))
        return Status;
    KeMemoryBarrier();
    Status = QcmSetOwners(Link, Link->BootMemory.Physical, QCM_BOOT_PROGRAM_SIZE, QCM_OWNER_LOCAL, QCM_OWNER_MODEM);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The power controller must not react to the reset */
    QcmWrite(Hardware->PowerSync, 0, QcmRead(Hardware->PowerSync, 0) | QCM_POWER_SYNC_MODEM);
    QcmWrite(Hardware->AlternateReset, 0, 1);
    QcmWrite(Hardware->Restart, 0, 1);
    KeStallExecutionProcessor(200);
    QcmWrite(Hardware->Restart, 0, 0);
    KeStallExecutionProcessor(200);
    QcmWrite(Hardware->AlternateReset, 0, 0);
    QcmWrite(Hardware->PowerSync, 0, QcmRead(Hardware->PowerSync, 0) & ~QCM_POWER_SYNC_MODEM);

    QcmWrite(Hardware->Status, QCM_STATUS_IMAGE, (ULONG)Link->BootMemory.Physical);
    QcmWrite(Hardware->Status, QCM_STATUS_FIRMWARE, 0);
    QcmWrite(Hardware->Status, QCM_STATUS_LOADED, 0);

    QcmWrite(Hardware->Core, QCM_CORE_SLEEP_CLOCK, QcmRead(Hardware->Core, QCM_CORE_SLEEP_CLOCK) | 1);
    Status = QcmWait(Hardware->Core, QCM_CORE_SLEEP_CLOCK, QCM_CORE_CLOCK_OFF, 0, 10, "sleep clock");
    if (!NT_SUCCESS(Status))
        return Status;
    QcmWrite(Hardware->Core, QCM_CORE_START, 1);
    QcmWrite(Hardware->Core, QCM_CORE_BOOT, 1);
    Status = QcmWait(Hardware->Status, QCM_STATUS_POWERED, 1, 1, 100, "modem processor");
    if (NT_SUCCESS(Status))
        Status = QcmWait(Hardware->Status, QCM_STATUS_ROM, MAXULONG, 1, 1000, "modem boot ROM");
    return NT_SUCCESS(Status) ? QcmWaitProgram(Link, QCM_PROGRAM_STARTED, 1000) : Status;
}

static
NTSTATUS
QcmLoadFirmware(
    _Inout_ PQCM_LINK Link)
{
    PUCHAR Headers = Link->BootMemory.Address + QCM_BOOT_PROGRAM_SIZE;
    ULONG64 HeadersPhysical = Link->BootMemory.Physical + QCM_BOOT_PROGRAM_SIZE;
    PUCHAR Status = Link->Hardware.Status;
    ULONG Size = 0, Index, Loaded = 0, Read, Offset;
    QCM_ELF_HEADER Elf;
    PQCM_ELF_PART Parts;
    CHAR Name[16];
    NTSTATUS Result;

    QcmClear(Headers, QCM_HEADERS_MAXIMUM);
    Result = QcmLoadFile(Link, "modem.mdt", Headers, QCM_HEADERS_MAXIMUM, &Size);
    if (!NT_SUCCESS(Result))
        return Result;
    if (Size < sizeof(Elf))
        return STATUS_INVALID_IMAGE_FORMAT;
    QcmCopy(&Elf, Headers, sizeof(Elf));
    if (*(PULONG)Elf.Identity != QCM_ELF_MAGIC || Elf.PartSize != sizeof(*Parts) || Elf.Parts > Size ||
        Elf.PartCount * sizeof(*Parts) > Size - Elf.Parts)
    {
        return STATUS_INVALID_IMAGE_FORMAT;
    }
    Parts = ExAllocatePoolWithTag(NonPagedPool, Elf.PartCount * sizeof(*Parts) + 1, QCM_TAG);
    if (!Parts)
        return STATUS_INSUFFICIENT_RESOURCES;
    QcmCopy(Parts, Headers + Elf.Parts, Elf.PartCount * sizeof(*Parts));
    KeMemoryBarrier();

    /* First the signed headers alone. They hold the hashes of all parts. */
    Result = QcmSetOwners(Link, HeadersPhysical, QCM_HEADERS_MAXIMUM, QCM_OWNER_LOCAL, QCM_OWNER_MODEM);
    if (!NT_SUCCESS(Result))
        goto Done;
    QcmWrite(Status, QCM_STATUS_LOADED, 0);
    QcmWrite(Status, QCM_STATUS_HEADERS, (ULONG)HeadersPhysical);
    QcmWrite(Status, QCM_STATUS_COMMAND, QCM_COMMAND_HEADERS);
    Result = QcmWaitProgram(Link, QCM_PROGRAM_HEADERS_OK, 1000);
    if (!NT_SUCCESS(Result))
        goto Done;

    Result = QcmSetOwners(Link, Link->FirmwareMemory.Physical, Link->FirmwareMemory.Size, QCM_OWNER_LOCAL, QCM_OWNER_LOCAL | QCM_OWNER_MODEM);
    for (Index = 0; NT_SUCCESS(Result) && Index < Elf.PartCount; ++Index)
    {
        if (Parts[Index].Type != QCM_ELF_LOAD || !Parts[Index].MemorySize || QCM_ELF_KIND(Parts[Index].Flags) == QCM_ELF_HASHES)
            continue;
        Offset = Parts[Index].Physical - (ULONG)Link->FirmwareMemory.Physical;
        if (Parts[Index].Physical < Link->FirmwareMemory.Physical || Offset > Link->FirmwareMemory.Size ||
            Parts[Index].MemorySize > Link->FirmwareMemory.Size - Offset || Parts[Index].FileSize > Parts[Index].MemorySize)
        {
            Result = STATUS_INVALID_IMAGE_FORMAT;
            break;
        }
        Read = 0;
        if (Parts[Index].FileSize)
        {
            sprintf(Name, "modem.b%02u", (unsigned int)Index);
            Result = QcmLoadFile(Link, Name, Link->FirmwareMemory.Address + Offset, Parts[Index].FileSize, &Read);
            if (NT_SUCCESS(Result) && Read != Parts[Index].FileSize)
                Result = STATUS_INVALID_IMAGE_FORMAT;
        }
        QcmClear(Link->FirmwareMemory.Address + Offset + Read, Parts[Index].MemorySize - Read);
        KeMemoryBarrier();

        /* The boot program checks the parts while they arrive */
        Loaded += Parts[Index].MemorySize;
        if (!QcmRead(Status, QCM_STATUS_LOADED))
        {
            QcmWrite(Status, QCM_STATUS_FIRMWARE, (ULONG)Link->FirmwareMemory.Physical);
            QcmWrite(Status, QCM_STATUS_COMMAND, QCM_COMMAND_LOAD);
        }
        QcmWrite(Status, QCM_STATUS_LOADED, Loaded);
        if ((LONG)QcmRead(Status, QCM_STATUS_PROGRAM) < 0)
            break;
    }
    if (NT_SUCCESS(Result))
        Result = QcmSetOwners(Link, Link->FirmwareMemory.Physical, Link->FirmwareMemory.Size, QCM_OWNER_LOCAL | QCM_OWNER_MODEM, QCM_OWNER_MODEM);
    if (NT_SUCCESS(Result))
        Result = QcmWaitProgram(Link, QCM_PROGRAM_FIRMWARE_OK, 10000);

Done:
    ExFreePoolWithTag(Parts, QCM_TAG);
    return Result;
}

NTSTATUS
QcmModemStart(
    _Inout_ PQCM_LINK Link)
{
    static const ULONG Clocks[] = { QCM_CLOCK_CONFIG_BUS, QCM_CLOCK_SYSTEM_BUS, QCM_CLOCK_MULTIMEDIA_BUS, QCM_CLOCK_MEMORY };
    static const ULONG Levels[][2] =
    {
        { QCM_POWER_CRYSTAL, QCM_POWER_CRYSTAL_ON },
        { QCM_POWER_CX, QCM_POWER_CX_TOP },
        { QCM_POWER_MX, QCM_POWER_MX_TOP },
        { QCM_POWER_MODEM, QCM_POWER_MODEM_TOP },
    };
    PUCHAR Controller = Link->Hardware.Clocks;
    NTSTATUS Status;
    ULONG Index;

    if (Link->BootMemory.Size < QCM_BOOT_PROGRAM_SIZE + QCM_HEADERS_MAXIMUM || Link->Exchange.Size < sizeof(QCM_ASSIGN))
        return STATUS_INVALID_PARAMETER;
    Link->Peer = &QcmModemPeer;
    Status = QcmLinkPrepare(Link);
    if (NT_SUCCESS(Status) && Link->Google)
        Status = QcmLinkDescribeGoogleBoard(Link);

    for (Index = 0; NT_SUCCESS(Status) && Index < RTL_NUMBER_OF(Levels); ++Index)
        Status = QcmRequestPower(Link, Levels[Index][0], Levels[Index][1]);
    if (NT_SUCCESS(Status))
        Status = QcmAnnounceImage(Link, "modem");
    if (!NT_SUCCESS(Status))
        return Status;
    QcmEngineStart(Link);

    QcmWrite(Controller, QCM_CLOCK_VOTES, QcmRead(Controller, QCM_CLOCK_VOTES) | QCM_CLOCK_VOTES_MODEM);
    for (Index = 0; Index < RTL_NUMBER_OF(Clocks); ++Index)
        QcmWrite(Controller, Clocks[Index], QcmRead(Controller, Clocks[Index]) | 1);

    Status = QcmStartBootProgram(Link);
    if (NT_SUCCESS(Status))
        Status = QcmLoadFirmware(Link);
    if (NT_SUCCESS(Status))
        Status = QcmSetOwners(Link, Link->AreaPhysical, Link->AreaSize, QCM_OWNER_LOCAL, QCM_OWNER_LOCAL | QCM_OWNER_MODEM);
    DPRINT1("qcmodem: modem start: 0x%08lx\n", Status);
    return Status;
}

VOID
QcmModemPowersItself(
    _Inout_ PQCM_LINK Link)
{
    /* TODO: lower levels while the display and the eMMC rest. Each driver would have to ask for the level of its clocks. */
    static const ULONG Levels[][2] =
    {
        { QCM_POWER_MODEM, 0 },
        { QCM_POWER_CX, QCM_POWER_CX_NORMAL },
        { QCM_POWER_MX, QCM_POWER_MX_NORMAL },
    };
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    for (Index = 0; NT_SUCCESS(Status) && Index < RTL_NUMBER_OF(Levels); ++Index)
        Status = QcmRequestPower(Link, Levels[Index][0], Levels[Index][1]);
    DPRINT1("qcmodem: the modem powers itself, the start levels are back to normal: 0x%08lx\n", Status);
}
