/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     With a write fence the SD bus driver lets no request change an eMMC outside of the writable sectors
 * COPYRIGHT:   Copyright 2026 LiberNT
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define _In_
#define FALSE 0
#define TRUE 1
#define ASSERT(x) do { if (!(x)) { printf("ASSERT failed: %s (line %d)\n", #x, __LINE__); exit(2); } } while (0)
typedef unsigned char UCHAR, BOOLEAN;
typedef unsigned short USHORT;
typedef unsigned int ULONG;
typedef unsigned long long ULONGLONG;

/* The values are those of ntddsd.h and sddef.h */
enum { SDRF_GET_PROPERTY, SDRF_SET_PROPERTY, SDRF_DEVICE_COMMAND, SDRF_ERASE_COMMAND, SDRF_MMC_SOFT_RESET, SDRF_MMC_HPI,
       SDRF_IO_RW_DIRECT = 0x100, SDRF_IO_RW_EXTENDED, SDRF_EMMC_SWITCH, SDRF_EMMC_SELECT_PARTITION, SDRF_EMMC_SANITIZE };
enum { SDCC_STANDARD, SDCC_APP_CMD };
enum { SDTD_UNSPECIFIED, SDTD_READ, SDTD_WRITE };
enum { SDCMD_SWITCH_FUNC = 6, SDCMD_SELECT_CARD = 7, SDCMD_SEND_IF_COND = 8, SDCMD_SEND_CSD = 9, SDCMD_SEND_CID = 10,
       SDCMD_STOP_TRANSMISSION = 12, SDCMD_SEND_STATUS = 13, SDCMD_SET_BLOCKLEN = 16, SDCMD_READ_SINGLE_BLOCK = 17,
       SDCMD_READ_MULTIPLE_BLOCK = 18, SDCMD_WRITE_BLOCK = 24, SDCMD_WRITE_MULTIPLE_BLOCK = 25 };
#define SDRP_FLAG_APPEND_CMD_SEQ 1
#define SD_DEFAULT_BLOCK_SIZE 512
#define EMMC_EXT_CSD_FLUSH_CACHE 32
#define EMMC_EXT_CSD_CACHE_CTRL 33
#define EMMC_PARTITION_USER 0
#define SDBUS_MAX_WRITE_RANGES 8
typedef struct { ULONGLONG FirstSector, SectorCount; } SDBUS_WRITE_RANGE, *PSDBUS_WRITE_RANGE;
typedef struct { BOOLEAN WriteFence; ULONG WriteRangeCount; SDBUS_WRITE_RANGE WriteRanges[SDBUS_MAX_WRITE_RANGES]; } FDO_EXTENSION, *PFDO_EXTENSION;
typedef struct { PFDO_EXTENSION FdoExtension; BOOLEAN HighCapacity; } PDO_EXTENSION, *PPDO_EXTENSION;
typedef struct { ULONG Cmd, CmdClass, TransferDirection; } SDCMD_DESCRIPTOR, *PSDCMD_DESCRIPTOR;
typedef struct
{
    ULONG RequestFunction;
    USHORT Flags;
    struct
    {
        struct { SDCMD_DESCRIPTOR CmdDesc; ULONG Argument, Length; } DeviceCommand;
        struct { ULONG StartBlock, EndBlock; } EraseCommand;
        struct { UCHAR Access, Index, Value, CmdSet; } EmmcSwitch;
        struct { UCHAR PartitionId; } EmmcSelectPartition;
    } Parameters;
} SDBUS_REQUEST_PACKET, *PSDBUS_REQUEST_PACKET;

#include "sdbus_write_fence_code.h"

static ULONG Checks, Failures;
#define CHECK(Condition) do { Checks++; if (!(Condition)) { Failures++; printf("FAIL line %d: %s\n", __LINE__, #Condition); } } while (0)

static FDO_EXTENSION Fdo;
static PDO_EXTENSION Pdo = { &Fdo, TRUE };

static BOOLEAN Command(ULONG Class, ULONG Cmd, ULONG Direction, ULONG Argument, ULONG Length, USHORT Flags)
{
    SDBUS_REQUEST_PACKET Packet = { SDRF_DEVICE_COMMAND, Flags };

    Packet.Parameters.DeviceCommand.CmdDesc = (SDCMD_DESCRIPTOR){ Cmd, Class, Direction };
    Packet.Parameters.DeviceCommand.Argument = Argument;
    Packet.Parameters.DeviceCommand.Length = Length;
    return SdBusRequestPassesWriteFence(&Pdo, &Packet);
}

static BOOLEAN Write(ULONG First, ULONG Count)
{
    return Command(SDCC_STANDARD, Count > 1 ? SDCMD_WRITE_MULTIPLE_BLOCK : SDCMD_WRITE_BLOCK, SDTD_WRITE, First, Count * 512, 0);
}

static BOOLEAN Erase(ULONG First, ULONG Last)
{
    SDBUS_REQUEST_PACKET Packet = { SDRF_ERASE_COMMAND };

    Packet.Parameters.EraseCommand.StartBlock = First;
    Packet.Parameters.EraseCommand.EndBlock = Last;
    return SdBusRequestPassesWriteFence(&Pdo, &Packet);
}

static BOOLEAN Function(ULONG Which, UCHAR Value)
{
    SDBUS_REQUEST_PACKET Packet = { Which };

    Packet.Parameters.EmmcSwitch.Index = Value;
    Packet.Parameters.EmmcSelectPartition.PartitionId = Value;
    return SdBusRequestPassesWriteFence(&Pdo, &Packet);
}

int main(void)
{
    ULONG Cmd, Index;

    /* No fence: nothing changes for other hosts */
    CHECK(Write(0, 1) && Erase(0, 100) && Function(SDRF_EMMC_SANITIZE, 0) && Function(SDRF_IO_RW_DIRECT, 0));

    /* A fence without ranges: reads only */
    Fdo.WriteFence = TRUE;
    CHECK(!Write(0, 1) && !Write(1000, 8) && !Erase(1000, 1000));
    CHECK(Command(SDCC_STANDARD, SDCMD_READ_MULTIPLE_BLOCK, SDTD_READ, 0, 65536, 0));

    Fdo.WriteRanges[0] = (SDBUS_WRITE_RANGE){ 1000, 100 };
    Fdo.WriteRanges[1] = (SDBUS_WRITE_RANGE){ 1100, 50 };
    Fdo.WriteRanges[2] = (SDBUS_WRITE_RANGE){ 0xfffffff0, 16 };
    Fdo.WriteRangeCount = 3;
    CHECK(Write(1000, 1) && Write(1000, 100) && Write(1099, 1) && Write(1100, 50));
    CHECK(!Write(999, 1) && !Write(999, 2) && !Write(1149, 2) && !Write(1150, 1) && !Write(0, 1));
    /* Over the border of two ranges: no single one holds it */
    CHECK(!Write(1099, 2));
    CHECK(Write(0xffffffff, 1) && !Write(0xffffffff, 2));
    CHECK(!Command(SDCC_STANDARD, SDCMD_WRITE_BLOCK, SDTD_WRITE, 1000, 0, 0));
    CHECK(!Command(SDCC_STANDARD, SDCMD_WRITE_BLOCK, SDTD_WRITE, 1000, 100, 0));
    CHECK(!Command(SDCC_STANDARD, SDCMD_WRITE_BLOCK, SDTD_WRITE, 1000, 512, SDRP_FLAG_APPEND_CMD_SEQ));
    /* The address of a small card counts bytes */
    Pdo.HighCapacity = FALSE;
    CHECK(!Write(1000, 1));
    Pdo.HighCapacity = TRUE;

    CHECK(Erase(1000, 1099) && Erase(1000, 1000));
    CHECK(!Erase(1000, 1100) && !Erase(999, 1000) && !Erase(1001, 1000) && !Erase(0, 0xffffffff));

    /* Everything else that could change the card */
    for (Cmd = 0; Cmd < 64; ++Cmd)
    {
        BOOLEAN Known = (Cmd >= 7 && Cmd <= 10) || Cmd == 12 || Cmd == 13 || (Cmd >= 16 && Cmd <= 18);

        CHECK(Command(SDCC_STANDARD, Cmd, SDTD_UNSPECIFIED, 1000, 0, 0) == Known);
        CHECK(!Command(SDCC_APP_CMD, Cmd, SDTD_WRITE, 1000, 512, 0));
        if (Cmd != SDCMD_WRITE_BLOCK && Cmd != SDCMD_WRITE_MULTIPLE_BLOCK)
            CHECK(!Command(SDCC_STANDARD, Cmd, SDTD_WRITE, 1000, 512, 0));
    }
    for (Index = 0; Index < 256; ++Index)
    {
        CHECK(Function(SDRF_EMMC_SWITCH, (UCHAR)Index) == (Index == 32 || Index == 33));
        CHECK(Function(SDRF_EMMC_SELECT_PARTITION, (UCHAR)Index) == (Index == 0));
    }
    CHECK(!Function(SDRF_EMMC_SANITIZE, 0) && !Function(SDRF_MMC_HPI, 0) && !Function(SDRF_IO_RW_EXTENDED, 0));
    CHECK(Function(SDRF_GET_PROPERTY, 0) && Function(SDRF_SET_PROPERTY, 0) && Function(SDRF_MMC_SOFT_RESET, 0));

    printf("sdbus.write_fence: %u checks / %u failures\n", Checks, Failures);
    return Failures ? 1 : 0;
}
