/*
 * PROJECT:     LiberNT SD/SDIO/eMMC Bus Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Replay protected area of an eMMC, for the secure world of Qualcomm phones
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "sdbus.h"
#include <initguid.h>
#include <libernt/drivers/qcomprotected.h>

#define NDEBUG
#include <debug.h>

#define PROTECTED_TAG               'PbdS'
#define PROTECTED_RELIABLE          0x80000000UL
#define PROTECTED_ALL_FRAMES        (QCOM_PROTECTED_WRITE_FRAMES + 1 + QCOM_PROTECTED_ANSWER_LIMIT)

/* No repetition: the secure world counts the writes and decides itself what to do after a failure */
static NTSTATUS
SdBusProtectedTransfer(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ PUCHAR Frames,
    _In_ ULONG Count,
    _In_ BOOLEAN Write,
    _In_ BOOLEAN Reliable)
{
    SDCMD_DESCRIPTOR Command = { SDCMD_SET_BLOCK_COUNT, SDCC_STANDARD, SDTD_UNSPECIFIED, SDTT_CMD_ONLY, SDRT_1 };
    ULONG Length = Count * QCOM_PROTECTED_FRAME, Response[4] = { 0 };
    NTSTATUS Status;
    PMDL Mdl;

    Mdl = IoAllocateMdl(Frames, Length, FALSE, FALSE, NULL);
    if (!Mdl)
        return STATUS_INSUFFICIENT_RESOURCES;
    MmBuildMdlForNonPagedPool(Mdl);
    Status = SdBusSendSdhciCommand(FdoExtension, &Command, Count | (Reliable ? PROTECTED_RELIABLE : 0), NULL, 0, 0, 0, Response);
    if (NT_SUCCESS(Status))
        Status = SdBusR1Status(Response[0]);
    if (NT_SUCCESS(Status))
    {
        Command.Cmd = Write ? SDCMD_WRITE_MULTIPLE_BLOCK : SDCMD_READ_MULTIPLE_BLOCK;
        Command.TransferDirection = Write ? SDTD_WRITE : SDTD_READ;
        Command.TransferType = SDTT_MULTI_BLOCK_NO_CMD12;
        Status = SdBusSendSdhciCommand(FdoExtension, &Command, 0, Mdl, Length, QCOM_PROTECTED_FRAME, 0, Response);
        if (NT_SUCCESS(Status))
            Status = SdBusR1Status(Response[0]);
    }
    IoFreeMdl(Mdl);
    return Status;
}

static PPDO_EXTENSION
SdBusFindEmmc(
    _In_ PFDO_EXTENSION FdoExtension)
{
    PPDO_EXTENSION Child, Found = NULL;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;

    KeAcquireSpinLock(&FdoExtension->Lock, &OldIrql);
    for (Entry = FdoExtension->ChildPdoList.Flink; Entry != &FdoExtension->ChildPdoList && !Found; Entry = Entry->Flink)
    {
        Child = CONTAINING_RECORD(Entry, PDO_EXTENSION, ListEntry);
        if (Child->Present && Child->CardType == SdCardTypeEmmc)
            Found = Child;
    }
    KeReleaseSpinLock(&FdoExtension->Lock, OldIrql);
    return Found;
}

NTSTATUS
SdBusProtectedStorage(
    _In_ PFDO_EXTENSION FdoExtension,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG InputLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    PQCOM_PROTECTED_REQUEST Request = Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS Status, RestoreStatus;
    PUCHAR Frames, Order, Answer;
    PPDO_EXTENSION Emmc;
    ULONG Count, Answers;
    BOOLEAN Write;

    if (Irp->RequestorMode != KernelMode || !FdoExtension->WriteFence)
        return STATUS_ACCESS_DENIED;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || !Request || InputLength < FIELD_OFFSET(QCOM_PROTECTED_REQUEST, Frames))
        return STATUS_INVALID_PARAMETER;
    Count = Request->FrameCount;
    Answers = Request->AnswerCount;
    if (!Count || Count > QCOM_PROTECTED_WRITE_FRAMES || !Answers || Answers > QCOM_PROTECTED_ANSWER_LIMIT ||
        InputLength != FIELD_OFFSET(QCOM_PROTECTED_REQUEST, Frames) + Count * QCOM_PROTECTED_FRAME ||
        Stack->Parameters.DeviceIoControl.OutputBufferLength != Answers * QCOM_PROTECTED_FRAME)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Frames = ExAllocatePoolWithTag(NonPagedPoolNx, PROTECTED_ALL_FRAMES * QCOM_PROTECTED_FRAME, PROTECTED_TAG);
    if (!Frames)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Frames, PROTECTED_ALL_FRAMES * QCOM_PROTECTED_FRAME);
    RtlCopyMemory(Frames, Request->Frames, Count * QCOM_PROTECTED_FRAME);
    Order = Frames + QCOM_PROTECTED_WRITE_FRAMES * QCOM_PROTECTED_FRAME;
    Answer = Order + QCOM_PROTECTED_FRAME;
    Write = QcomProtectedField(Frames, 510) == QCOM_PROTECTED_TYPE_WRITE;
    if (!QcomProtectedMayPass(Frames, Count, TRUE) || (Write && Answers != 1))
    {
        DPRINT1("SdBusProtectedStorage: request of type %x refused\n", QcomProtectedField(Frames, 510));
        ExFreePoolWithTag(Frames, PROTECTED_TAG);
        return STATUS_ACCESS_DENIED;
    }

    ExAcquireFastMutex(&FdoExtension->CommandMutex);
    Emmc = SdBusFindEmmc(FdoExtension);
    Status = Emmc ? SdBusEmmcSelectPartition(FdoExtension, Emmc, EMMC_PARTITION_RPMB) : STATUS_NO_SUCH_DEVICE;
    if (NT_SUCCESS(Status))
    {
        Status = SdBusProtectedTransfer(FdoExtension, Frames, Count, TRUE, Write);
        if (NT_SUCCESS(Status) && Write)
        {
            Order[511] = QCOM_PROTECTED_TYPE_RESULT;
            Status = SdBusProtectedTransfer(FdoExtension, Order, 1, TRUE, FALSE);
        }
        if (NT_SUCCESS(Status))
            Status = SdBusProtectedTransfer(FdoExtension, Answer, Answers, FALSE, FALSE);
    }
    if (Emmc)
    {
        RestoreStatus = SdBusEmmcSelectPartition(FdoExtension, Emmc, EMMC_PARTITION_USER);
        if (!NT_SUCCESS(RestoreStatus))
            DPRINT1("SdBusProtectedStorage: the user area is not selected again: 0x%08lx\n", RestoreStatus);
        if (NT_SUCCESS(Status))
            Status = RestoreStatus;
    }
    ExReleaseFastMutex(&FdoExtension->CommandMutex);
    if (NT_SUCCESS(Status))
    {
        RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, Answer, Answers * QCOM_PROTECTED_FRAME);
        Irp->IoStatus.Information = Answers * QCOM_PROTECTED_FRAME;
    }
    ExFreePoolWithTag(Frames, PROTECTED_TAG);
    return Status;
}

VOID
SdBusProtectedRegister(
    _In_ PFDO_EXTENSION FdoExtension)
{
    NTSTATUS Status;

    if (FdoExtension->ProtectedLink.Buffer)
        return;
    Status = IoRegisterDeviceInterface(FdoExtension->PhysicalDevice, &GUID_DEVINTERFACE_QCOM_PROTECTED_STORAGE, NULL,
                                       &FdoExtension->ProtectedLink);
    if (NT_SUCCESS(Status))
        Status = IoSetDeviceInterfaceState(&FdoExtension->ProtectedLink, TRUE);
    if (!NT_SUCCESS(Status))
        DPRINT1("SdBusProtectedRegister: no protected storage for other drivers: 0x%08lx\n", Status);
}

VOID
SdBusProtectedUnregister(
    _In_ PFDO_EXTENSION FdoExtension)
{
    if (!FdoExtension->ProtectedLink.Buffer)
        return;
    (VOID)IoSetDeviceInterfaceState(&FdoExtension->ProtectedLink, FALSE);
    RtlFreeUnicodeString(&FdoExtension->ProtectedLink);
}
