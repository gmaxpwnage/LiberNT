/*
 * PROJECT:     LiberNT Qualcomm SPMI Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Registers of the power chips behind the SPMI arbiter of Qualcomm phones
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <libernt/drivers/qcomspmi.h>

#define NDEBUG
#include <debug.h>

/* Version 5 of the arbiter */
#define ARB_VERSION                 0x000
#define ARB_FEATURES                0x004
#define ARB_FEATURES_CHANNELS       0x7FF
#define ARB_CHANNEL_MAP             0x900
#define ARB_MAP_BLOCK(v)            (((v) >> 8) & 0xFFF)
#define ARB_MAP_TAKES_INTERRUPTS    (1UL << 24)
#define ARB_CHANNEL_OWNERS          0x700
#define ARB_OWNER_MASK              7
#define ARB_OWNER_SELF              0
#define ARB_MAX_CHANNELS            512
#define ARB_CORE_SPAN               (ARB_CHANNEL_MAP + ARB_MAX_CHANNELS * sizeof(ULONG))
#define ARB_CONFIG_SPAN             (ARB_CHANNEL_OWNERS + ARB_MAX_CHANNELS * sizeof(ULONG))

#define CHANNEL_WRITE_SPACING       0x10000
#define CHANNEL_WRITE_SPAN          0x10C
#define CHANNEL_READ_SPACING        0x80
#define CHANNEL_READ_SPAN           0x20
#define CHANNEL_COMMAND             0x000
#define CHANNEL_CONFIG              0x004
#define CHANNEL_STATUS              0x008
#define CHANNEL_WRITE_DATA          0x010
#define CHANNEL_READ_DATA           0x018
#define CHANNEL_INTERRUPT_ENABLE    0x100
#define CHANNEL_INTERRUPT_STATUS    0x104
#define CHANNEL_INTERRUPT_CLEAR     0x108
#define CHANNEL_STATUS_DONE         1
#define CHANNEL_STATUS_DENIED       4
#define CHANNEL_ATTEMPTS            4
#define CHANNEL_READ_COMMAND        (1UL << 27)
#define CHANNEL_REGISTER(r)         ((ULONG)(r) << 4)
#define CHANNEL_RETRIES             1000

static
PUCHAR
QcomSpmiMap(
    _In_ const QCOM_SPMI_ARBITER *Arbiter,
    _In_z_ PCSTR Name,
    _In_ ULONG Offset,
    _In_ ULONG Span)
{
    ULONG Index = FdtDriverFindRegIndex(Arbiter->Tree, Arbiter->Node, Name);
    ULONG64 Base, Size;
    PHYSICAL_ADDRESS Address;

    if (Index == MAXULONG || !FdtDriverReadReg(Arbiter->Tree, Arbiter->Node, Index, &Base, &Size) ||
        Size < Span || Offset > Size - Span)
    {
        return NULL;
    }
    Address.QuadPart = (LONGLONG)(Base + Offset);
    return MmMapIoSpace(Address, Span, MmNonCached);
}

NTSTATUS
NTAPI
QcomSpmiOpen(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _Out_ PQCOM_SPMI_ARBITER Arbiter)
{
    ULONG Version;

    Arbiter->Tree = Tree;
    Arbiter->Node = Node;
    Arbiter->Core = QcomSpmiMap(Arbiter, "core", 0, ARB_CORE_SPAN);
    Arbiter->Config = QcomSpmiMap(Arbiter, "cnfg", 0, ARB_CONFIG_SPAN);
    if (!Arbiter->Core || !Arbiter->Config)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Version = READ_REGISTER_ULONG((PULONG)(Arbiter->Core + ARB_VERSION));
    if ((Version >> 28) != 5)
    {
        DPRINT1("qcomspmi: no support for arbiter version %lx\n", Version);
        return STATUS_NOT_SUPPORTED;
    }
    return STATUS_SUCCESS;
}

VOID
NTAPI
QcomSpmiClose(
    _Inout_ PQCOM_SPMI_ARBITER Arbiter)
{
    if (Arbiter->Core)
        MmUnmapIoSpace(Arbiter->Core, ARB_CORE_SPAN);
    if (Arbiter->Config)
        MmUnmapIoSpace(Arbiter->Config, ARB_CONFIG_SPAN);
    RtlZeroMemory(Arbiter, sizeof(*Arbiter));
}

static
ULONG
QcomSpmiFindChannel(
    _In_ const QCOM_SPMI_ARBITER *Arbiter,
    _In_ ULONG Number)
{
    ULONG Channel, Count, Map, Owner;

    Count = READ_REGISTER_ULONG((PULONG)(Arbiter->Core + ARB_FEATURES)) & ARB_FEATURES_CHANNELS;
    if (Count > ARB_MAX_CHANNELS)
        Count = ARB_MAX_CHANNELS;
    for (Channel = 0; Channel < Count; ++Channel)
    {
        Map = READ_REGISTER_ULONG((PULONG)(Arbiter->Core + ARB_CHANNEL_MAP) + Channel);
        if (ARB_MAP_BLOCK(Map) != Number || !(Map & ARB_MAP_TAKES_INTERRUPTS))
            continue;
        Owner = READ_REGISTER_ULONG((PULONG)(Arbiter->Config + ARB_CHANNEL_OWNERS) + Channel);
        if ((Owner & ARB_OWNER_MASK) == ARB_OWNER_SELF)
            return Channel;
    }
    return MAXULONG;
}

NTSTATUS
NTAPI
QcomSpmiMapBlock(
    _In_ PQCOM_SPMI_ARBITER Arbiter,
    _In_ ULONG Number,
    _Out_ PQCOM_SPMI_BLOCK Block)
{
    ULONG Channel;

    ASSERT(Arbiter->Core && Arbiter->Config);
    RtlZeroMemory(Block, sizeof(*Block));
    Block->Number = Number;
    Channel = QcomSpmiFindChannel(Arbiter, Number);
    if (Channel == MAXULONG)
    {
        DPRINT1("qcomspmi: block %lx belongs to another processor\n", Number);
        return STATUS_ACCESS_DENIED;
    }
    Block->Write = QcomSpmiMap(Arbiter, "chnls", Channel * CHANNEL_WRITE_SPACING, CHANNEL_WRITE_SPAN);
    Block->Read = QcomSpmiMap(Arbiter, "obsrvr", Channel * CHANNEL_READ_SPACING, CHANNEL_READ_SPAN);
    if (!Block->Write || !Block->Read)
    {
        QcomSpmiUnmapBlock(Block);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

VOID
NTAPI
QcomSpmiUnmapBlock(
    _Inout_ PQCOM_SPMI_BLOCK Block)
{
    if (Block->Write)
        MmUnmapIoSpace(Block->Write, CHANNEL_WRITE_SPAN);
    if (Block->Read)
        MmUnmapIoSpace(Block->Read, CHANNEL_READ_SPAN);
    Block->Write = Block->Read = NULL;
}

static
NTSTATUS
QcomSpmiAttempt(
    _In_ PUCHAR Channel,
    _In_ ULONG Command,
    _Out_ PULONG Result)
{
    ULONG Retry, Status;

    *Result = 0;
    WRITE_REGISTER_ULONG((PULONG)(Channel + CHANNEL_COMMAND), Command);
    for (Retry = 0; Retry < CHANNEL_RETRIES; ++Retry)
    {
        Status = READ_REGISTER_ULONG((PULONG)(Channel + CHANNEL_STATUS));
        if (Status)
        {
            *Result = Status;
            return Status == CHANNEL_STATUS_DONE ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
        }
        KeStallExecutionProcessor(1);
    }
    return STATUS_IO_TIMEOUT;
}

/* The arbiter can drop a command while other drivers and processors use the bus, and every command here can be repeated */
static
NTSTATUS
QcomSpmiCommand(
    _In_ PUCHAR Channel,
    _In_ ULONG Command)
{
    ULONG Attempt, Result;
    NTSTATUS Status;

    for (Attempt = 1; ; ++Attempt)
    {
        Status = QcomSpmiAttempt(Channel, Command, &Result);
        if (NT_SUCCESS(Status))
            return Status;
        DPRINT1("qcomspmi: command %lx ended with %lx, attempt %lu\n", Command, Result, Attempt);
        if (Status == STATUS_IO_TIMEOUT || (Result & CHANNEL_STATUS_DENIED) || Attempt == CHANNEL_ATTEMPTS)
            return Status;
        KeStallExecutionProcessor(20);
    }
}

NTSTATUS
NTAPI
QcomSpmiRead(
    _In_ const QCOM_SPMI_BLOCK *Block,
    _In_ UCHAR Register,
    _Out_writes_bytes_all_(Length) PVOID Data,
    _In_range_(1, QCOM_SPMI_MAX_READ) ULONG Length)
{
    ULONG Value;
    NTSTATUS Status;

    ASSERT(Block->Read);
    ASSERT(Length >= 1 && Length <= QCOM_SPMI_MAX_READ);
    RtlZeroMemory(Data, Length);
    WRITE_REGISTER_ULONG((PULONG)(Block->Read + CHANNEL_CONFIG), 0);
    Status = QcomSpmiCommand(Block->Read, CHANNEL_READ_COMMAND | CHANNEL_REGISTER(Register) | (Length - 1));
    if (NT_SUCCESS(Status))
    {
        Value = READ_REGISTER_ULONG((PULONG)(Block->Read + CHANNEL_READ_DATA));
        RtlCopyMemory(Data, &Value, Length);
    }
    return Status;
}

NTSTATUS
NTAPI
QcomSpmiWrite(
    _In_ const QCOM_SPMI_BLOCK *Block,
    _In_ UCHAR Register,
    _In_ UCHAR Value)
{
    ASSERT(Block->Write);
    WRITE_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_CONFIG), 0);
    WRITE_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_WRITE_DATA), Value);
    return QcomSpmiCommand(Block->Write, CHANNEL_REGISTER(Register));
}

NTSTATUS
NTAPI
QcomSpmiSetBits(
    _In_ const QCOM_SPMI_BLOCK *Block,
    _In_ UCHAR Register,
    _In_ UCHAR Bits)
{
    UCHAR Value;
    NTSTATUS Status = QcomSpmiRead(Block, Register, &Value, sizeof(Value));

    if (NT_SUCCESS(Status))
        Status = QcomSpmiWrite(Block, Register, Value | Bits);
    return Status;
}

VOID
NTAPI
QcomSpmiEnableInterrupt(
    _In_ const QCOM_SPMI_BLOCK *Block)
{
    WRITE_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_INTERRUPT_CLEAR), MAXUCHAR);
    WRITE_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_INTERRUPT_ENABLE), 1);
}

VOID
NTAPI
QcomSpmiDisableInterrupt(
    _In_ const QCOM_SPMI_BLOCK *Block)
{
    WRITE_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_INTERRUPT_ENABLE), 0);
    WRITE_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_INTERRUPT_CLEAR), MAXUCHAR);
}

BOOLEAN
NTAPI
QcomSpmiTakeInterrupt(
    _In_ const QCOM_SPMI_BLOCK *Block)
{
    ULONG Status = READ_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_INTERRUPT_STATUS));

    if (!Status)
        return FALSE;
    WRITE_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_INTERRUPT_ENABLE), 0);
    WRITE_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_INTERRUPT_CLEAR), Status);
    (VOID)READ_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_INTERRUPT_STATUS));
    return TRUE;
}

NTSTATUS
NTAPI
QcomSpmiRearmInterrupt(
    _In_ const QCOM_SPMI_BLOCK *Block,
    _In_ UCHAR Bits)
{
    WRITE_REGISTER_ULONG((PULONG)(Block->Write + CHANNEL_INTERRUPT_ENABLE), 1);
    return QcomSpmiWrite(Block, QCOM_BLOCK_LATCHED_CLEAR, Bits);
}
