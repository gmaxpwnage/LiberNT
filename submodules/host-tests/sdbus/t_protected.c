/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The order of commands for the protected area of an eMMC, and that nothing but the allowed frames reaches it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntifs.h>
#include <initguid.h>
#include "sdk/include/psdk/sddef.h"
#include <libernt/drivers/sd/sddef.h>
#include <libernt/drivers/qcomprotected.h>
#include <hostrt.h>

#define DPRINT1(...)
#define EMMC_PARTITION_USER 0
#define EMMC_PARTITION_RPMB 3
#define PROTECTED_TAG       'PbdS'
#define PROTECTED_RELIABLE  0x80000000UL
#define PROTECTED_ALL_FRAMES (QCOM_PROTECTED_WRITE_FRAMES + 1 + QCOM_PROTECTED_ANSWER_LIMIT)

typedef struct { LIST_ENTRY ListEntry; SD_CARD_TYPE CardType; BOOLEAN Present; } PDO_EXTENSION, *PPDO_EXTENSION;
typedef struct { LIST_ENTRY ChildPdoList; KSPIN_LOCK Lock; FAST_MUTEX CommandMutex; BOOLEAN WriteFence; } FDO_EXTENSION, *PFDO_EXTENSION;

static FDO_EXTENSION Fdo;
static PDO_EXTENSION Emmc = { { 0 }, SdCardTypeEmmc, TRUE };
static ULONG Partition, Commands, FailAt;
static struct { UCHAR Command; ULONG Argument, Length; USHORT Type; } Seen[16];

static NTSTATUS SdBusEmmcSelectPartition(PFDO_EXTENSION Extension, PPDO_EXTENSION Child, UCHAR Id)
{
    HOST_CHECK(Extension == &Fdo && Child == &Emmc);
    Partition = Id;
    return STATUS_SUCCESS;
}

static NTSTATUS SdBusR1Status(ULONG Response)
{
    return Response ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS;
}

static NTSTATUS SdBusSendSdhciCommand(PFDO_EXTENSION Extension, const SDCMD_DESCRIPTOR *Command, ULONG Argument, PMDL Mdl,
                                      ULONG Length, ULONG BlockSize, ULONG Flags, PULONG Response)
{
    PUCHAR Data = Mdl ? MmGetMdlVirtualAddress(Mdl) : NULL;

    HOST_CHECK(Extension == &Fdo && Partition == EMMC_PARTITION_RPMB && !Flags && Commands < RTL_NUMBER_OF(Seen));
    HOST_CHECK(!Data || (BlockSize == 512 && MmGetMdlByteCount(Mdl) == Length));
    Seen[Commands].Command = Command->Cmd;
    Seen[Commands].Argument = Argument;
    Seen[Commands].Length = Length;
    Seen[Commands].Type = Command->TransferDirection == SDTD_WRITE ? QcomProtectedField(Data, 510) : 0;
    if (Command->TransferDirection == SDTD_READ)
        memset(Data, 0xA5, Length);
    Response[0] = 0;
    return ++Commands == FailAt ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
}

#include "sdbus_protected_code.h"

static union { QCOM_PROTECTED_REQUEST Request; UCHAR Bytes[QCOM_PROTECTED_FRAME * 50]; } Buffer;

static VOID Frame(ULONG Index, USHORT Type, USHORT Address, USHORT Blocks)
{
    PUCHAR Bytes = Buffer.Request.Frames + Index * QCOM_PROTECTED_FRAME;

    memset(Bytes, 0, QCOM_PROTECTED_FRAME);
    Bytes[504] = Address >> 8;
    Bytes[505] = (UCHAR)Address;
    Bytes[507] = (UCHAR)Blocks;
    Bytes[511] = (UCHAR)Type;
}

static NTSTATUS Send(ULONG Frames, ULONG Answers, KPROCESSOR_MODE Mode, LONG Short)
{
    PIRP Irp = HostAllocateIrp(1);
    PIO_STACK_LOCATION Stack = IoGetNextIrpStackLocation(Irp);
    NTSTATUS Status;

    IoSetNextIrpStackLocation(Irp);
    Buffer.Request.FrameCount = Frames;
    Buffer.Request.AnswerCount = Answers;
    Stack->Parameters.DeviceIoControl.InputBufferLength = FIELD_OFFSET(QCOM_PROTECTED_REQUEST, Frames) + Frames * QCOM_PROTECTED_FRAME - Short;
    Stack->Parameters.DeviceIoControl.OutputBufferLength = Answers * QCOM_PROTECTED_FRAME;
    Irp->AssociatedIrp.SystemBuffer = &Buffer;
    Irp->RequestorMode = Mode;
    Irp->IoStatus.Information = 0;
    Commands = 0;
    memset(Seen, 0, sizeof(Seen));
    Status = SdBusProtectedStorage(&Fdo, Irp);
    HOST_CHECK(Irp->IoStatus.Information == (NT_SUCCESS(Status) ? Answers * QCOM_PROTECTED_FRAME : 0));
    HOST_CHECK(Partition == EMMC_PARTITION_USER && HostPoolAllocations == HostPoolFrees);
    return Status;
}

int main(void)
{
    ULONG Index;

    InitializeListHead(&Fdo.ChildPdoList);
    KeInitializeSpinLock(&Fdo.Lock);
    ExInitializeFastMutex(&Fdo.CommandMutex);
    Fdo.WriteFence = TRUE;
    Frame(0, 4, 0x68, 0);
    HOST_CHECK(Send(1, 1, KernelMode, 0) == STATUS_NO_SUCH_DEVICE && !Commands);
    InsertTailList(&Fdo.ChildPdoList, &Emmc.ListEntry);

    Frame(0, 4, 0x68, 0);
    HOST_CHECK(Send(1, 48, KernelMode, 0) == STATUS_SUCCESS && Commands == 4);
    HOST_CHECK(Seen[0].Command == 23 && Seen[0].Argument == 1 && Seen[1].Command == 25 && Seen[1].Type == 4 && Seen[1].Length == 512);
    HOST_CHECK(Seen[2].Command == 23 && Seen[2].Argument == 48 && Seen[3].Command == 18 && Seen[3].Length == 48 * 512);
    HOST_CHECK(Buffer.Bytes[0] == 0xA5 && Buffer.Bytes[48 * 512 - 1] == 0xA5);

    Frame(0, 3, 0x68, 2);
    Frame(1, 3, 0x68, 2);
    HOST_CHECK(Send(2, 1, KernelMode, 0) == STATUS_SUCCESS && Commands == 6);
    HOST_CHECK(Seen[0].Argument == 0x80000002 && Seen[1].Command == 25 && Seen[1].Type == 3 && Seen[1].Length == 1024);
    HOST_CHECK(Seen[2].Argument == 1 && Seen[3].Command == 25 && Seen[3].Type == 5 && Seen[5].Command == 18);

    /* After a failure nothing is sent again, and the user area comes back */
    for (Index = 1; Index <= 6; ++Index)
    {
        Frame(0, 3, 0x68, 2);
        Frame(1, 3, 0x68, 2);
        FailAt = Index;
        HOST_CHECK(Send(2, 1, KernelMode, 0) == STATUS_IO_TIMEOUT && Commands == Index);
    }
    FailAt = 0;

    Frame(0, 1, 0, 1);
    HOST_CHECK(Send(1, 1, KernelMode, 0) == STATUS_ACCESS_DENIED && !Commands);
    Frame(0, 3, 0, 2);
    Frame(1, 3, 0, 2);
    HOST_CHECK(Send(2, 1, KernelMode, 0) == STATUS_ACCESS_DENIED && !Commands);
    Frame(0, 3, 0x68, 2);
    Frame(1, 3, 0x68, 2);
    HOST_CHECK(Send(2, 2, KernelMode, 0) == STATUS_ACCESS_DENIED && !Commands);
    HOST_CHECK(Send(2, 1, UserMode, 0) == STATUS_ACCESS_DENIED && !Commands);
    Frame(0, 4, 0x68, 0);
    HOST_CHECK(Send(1, 49, KernelMode, 0) == STATUS_INVALID_PARAMETER && !Commands);
    HOST_CHECK(Send(1, 1, KernelMode, 1) == STATUS_INVALID_PARAMETER && !Commands);
    HOST_CHECK(Send(0, 1, KernelMode, 0) == STATUS_INVALID_PARAMETER && !Commands);
    Fdo.WriteFence = FALSE;
    HOST_CHECK(Send(1, 1, KernelMode, 0) == STATUS_ACCESS_DENIED && !Commands);
    return HOST_CHECK_DONE();
}
