/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Copy engines: the rings that carry messages to and from the radio
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"

#define QCW_PIPE_BASE               0x240000
#define QCW_PIPE_SPACING            0x1000
#define QCW_READ_INDEXES_LOW        0x24c004
#define QCW_READ_INDEXES_HIGH       0x24c008
#define QCW_SHADOW_SEND_WRITE       0x32000

/* Registers of one pipe */
#define QCW_SEND_BASE_LOW           0x00
#define QCW_SEND_BASE_HIGH          0x04
#define QCW_SEND_COUNT              0x08
#define QCW_RECEIVE_BASE_LOW        0x0c
#define QCW_RECEIVE_BASE_HIGH       0x10
#define QCW_RECEIVE_COUNT           0x14
#define QCW_CONTROL                 0x18
#define QCW_INTERRUPT_ENABLE        0x2c
#define QCW_INTERRUPT_STATUS        0x30
#define QCW_ERROR_ENABLE            0x34
#define QCW_SEND_WRITE              0x3c
#define QCW_RECEIVE_WRITE           0x40
#define QCW_SEND_READ               0x44
#define QCW_RECEIVE_READ            0x48
#define QCW_SEND_MARKS              0x4c
#define QCW_RECEIVE_MARKS           0x50

#define QCW_CONTROL_SIZE_MASK       0x0000ffff
#define QCW_CONTROL_SWAP_SEND       0x00020000
#define QCW_CONTROL_SWAP_RECEIVE    0x00040000
#define QCW_CONTROL_STORE_INDEXES   0x00080000
#define QCW_INTERRUPT_COMPLETE      0x01
#define QCW_INTERRUPT_MARKS         0x1e
#define QCW_INTERRUPT_ERRORS        0x3e0
#define QCW_ADDRESS_HIGH_MASK       0x1f
#define QCW_ENDPOINT_SHIFT          4

#define QCW_PIPE_BUDGET             64

/* Our ends of the pipes */
typedef struct _QCW_PIPE_LAYOUT
{
    USHORT Count;
    USHORT Size;
    BOOLEAN Send;
} QCW_PIPE_LAYOUT;

static const QCW_PIPE_LAYOUT QcwPipeLayouts[QCW_PIPE_COUNT] =
{
    { 16, 2048, TRUE },     /* control */
    { 128, 2048, FALSE },   /* notices about data */
    { 64, 2048, FALSE },    /* control and command events */
    { 32, 2048, TRUE },     /* commands */
    { 512, 256, TRUE },     /* data to send */
    { 64, 512, FALSE },
    { 0, 0, FALSE },        /* the firmware's own */
    { 0, 0, FALSE },        /* diagnosis */
    { 32, 2048, FALSE },
    { 64, 2048, FALSE },
    { 64, 2048, FALSE },
    { 32, 2048, FALSE },    /* log */
};

/* The firmware's ends of the pipes */
static const QCWLAN_PIPE QcwFirmwarePipes[QCW_PIPE_COUNT] =
{
    { 0, QCWLAN_TO_FIRMWARE, 32, 2048, 0 },
    { 1, QCWLAN_TO_HOST, 32, 2048, 0 },
    { 2, QCWLAN_TO_HOST, 64, 2048, 0 },
    { 3, QCWLAN_TO_FIRMWARE, 32, 2048, 0 },
    { 4, QCWLAN_TO_FIRMWARE, 256, 256, QCWLAN_PIPE_NO_INTERRUPT },
    { 5, QCWLAN_TO_FIRMWARE, 1024, 64, QCWLAN_PIPE_NO_INTERRUPT },
    { 6, QCWLAN_BOTH, 32, 16384, 0 },
    { 7, QCWLAN_HOST_ONLY, 0, 0, QCWLAN_PIPE_NO_INTERRUPT },
    { 8, QCWLAN_TO_HOST, 32, 2048, 0 },
    { 9, QCWLAN_TO_HOST, 32, 2048, 0 },
    { 10, QCWLAN_TO_HOST, 32, 2048, 0 },
    { 11, QCWLAN_TO_HOST, 32, 2048, 0 },
};

static const QCWLAN_SERVICE QcwFirmwareServices[] =
{
    { QCW_SERVICE_COMMAND_VOICE, QCWLAN_TO_FIRMWARE, 3 },
    { QCW_SERVICE_COMMAND_VOICE, QCWLAN_TO_HOST, 2 },
    { QCW_SERVICE_COMMAND_BACKGROUND, QCWLAN_TO_FIRMWARE, 3 },
    { QCW_SERVICE_COMMAND_BACKGROUND, QCWLAN_TO_HOST, 2 },
    { QCW_SERVICE_COMMAND_BEST_EFFORT, QCWLAN_TO_FIRMWARE, 3 },
    { QCW_SERVICE_COMMAND_BEST_EFFORT, QCWLAN_TO_HOST, 2 },
    { QCW_SERVICE_COMMAND_VIDEO, QCWLAN_TO_FIRMWARE, 3 },
    { QCW_SERVICE_COMMAND_VIDEO, QCWLAN_TO_HOST, 2 },
    { QCW_SERVICE_COMMAND, QCWLAN_TO_FIRMWARE, 3 },
    { QCW_SERVICE_COMMAND, QCWLAN_TO_HOST, 2 },
    { QCW_SERVICE_CONTROL, QCWLAN_TO_FIRMWARE, 0 },
    { QCW_SERVICE_CONTROL, QCWLAN_TO_HOST, 2 },
    { QCW_SERVICE_RAW, QCWLAN_TO_FIRMWARE, 0 },
    { QCW_SERVICE_RAW, QCWLAN_TO_HOST, 2 },
    { QCW_SERVICE_DATA, QCWLAN_TO_FIRMWARE, 4 },
    { QCW_SERVICE_DATA, QCWLAN_TO_HOST, 1 },
    { QCW_SERVICE_RAW, QCWLAN_TO_FIRMWARE, 5 },
    { QCW_SERVICE_DATA_2, QCWLAN_TO_HOST, 9 },
    { QCW_SERVICE_DATA_3, QCWLAN_TO_HOST, 10 },
    { QCW_SERVICE_LOG, QCWLAN_TO_HOST, 11 },
    { 0, 0, 0 },
};
C_ASSERT(RTL_NUMBER_OF(QcwFirmwareServices) <= QCWLAN_MAXIMUM_SERVICES);

static const QCWLAN_SHADOW QcwFirmwareShadows[] =
{
    { 0, QCW_SEND_WRITE },
    { 3, QCW_SEND_WRITE },
    { 4, QCW_SEND_WRITE },
    { 5, QCW_SEND_WRITE },
    { 7, QCW_SEND_WRITE },
    { 1, QCW_RECEIVE_WRITE },
    { 2, QCW_RECEIVE_WRITE },
    { 7, QCW_RECEIVE_WRITE },
    { 8, QCW_RECEIVE_WRITE },
    { 9, QCW_RECEIVE_WRITE },
    { 10, QCW_RECEIVE_WRITE },
    { 11, QCW_RECEIVE_WRITE },
};

const QCWLAN_SETUP QcwSetup =
{
    QcwFirmwarePipes,
    QcwFirmwareServices,
    QcwFirmwareShadows,
    RTL_NUMBER_OF(QcwFirmwarePipes),
    RTL_NUMBER_OF(QcwFirmwareServices),
    RTL_NUMBER_OF(QcwFirmwareShadows)
};

static
ULONG
QcwPipeRead(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Number,
    _In_ ULONG Register)
{
    return READ_REGISTER_ULONG((PULONG)(Device->Registers + QCW_PIPE_BASE + Number * QCW_PIPE_SPACING + Register));
}

static
VOID
QcwPipeWrite(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Number,
    _In_ ULONG Register,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Device->Registers + QCW_PIPE_BASE + Number * QCW_PIPE_SPACING + Register), Value);
}

/* The read indexes come first, then all rings, then all buffers */
ULONG
QcwMemorySize(VOID)
{
    ULONG Number, Size = PAGE_SIZE;

    for (Number = 0; Number < QCW_PIPE_COUNT; ++Number)
        Size += QcwPipeLayouts[Number].Count * (sizeof(QCW_DESCRIPTOR) + QcwPipeLayouts[Number].Size);
    return Size;
}

static
VOID
QcwPipeOfferBuffer(
    _In_ PQCW_PIPE Pipe,
    _In_ const QCW_PIPE_LAYOUT *Layout)
{
    ULONG64 Physical = Pipe->BuffersPhysical + Pipe->Write * Layout->Size;
    volatile QCW_DESCRIPTOR *Entry = &Pipe->Ring[Pipe->Write];

    Entry->AddressLow = (ULONG)Physical;
    Entry->AddressHigh = (ULONG)(Physical >> 32) & QCW_ADDRESS_HIGH_MASK;
    Entry->Length = 0;
    Pipe->Write = (Pipe->Write + 1) & (Layout->Count - 1);
}

static
VOID
QcwPipeStart(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Number)
{
    const QCW_PIPE_LAYOUT *Layout = &QcwPipeLayouts[Number];
    PQCW_PIPE Pipe = &Device->Pipes[Number];
    ULONG Control, Index;

    ASSERT((Layout->Count & (Layout->Count - 1)) == 0);
    Control = QcwPipeRead(Device, Number, QCW_CONTROL);
    if (Layout->Send)
    {
        Pipe->Read = QcwPipeRead(Device, Number, QCW_SEND_READ) & (Layout->Count - 1);
        Pipe->Write = QcwPipeRead(Device, Number, QCW_SEND_WRITE) & (Layout->Count - 1);
        QcwPipeWrite(Device, Number, QCW_SEND_BASE_LOW, (ULONG)Pipe->RingPhysical);
        QcwPipeWrite(Device, Number, QCW_SEND_BASE_HIGH, (ULONG)(Pipe->RingPhysical >> 32) & QCW_ADDRESS_HIGH_MASK);
        QcwPipeWrite(Device, Number, QCW_SEND_COUNT, Layout->Count);
        QcwPipeWrite(Device, Number, QCW_CONTROL, (Control & ~(QCW_CONTROL_SIZE_MASK | QCW_CONTROL_SWAP_SEND)) | Layout->Size);
        QcwPipeWrite(Device, Number, QCW_SEND_MARKS, Layout->Count);
        return;
    }

    Pipe->Read = QcwPipeRead(Device, Number, QCW_RECEIVE_READ) & (Layout->Count - 1);
    Pipe->Write = Pipe->Read;
    QcwPipeWrite(Device, Number, QCW_RECEIVE_BASE_LOW, (ULONG)Pipe->RingPhysical);
    QcwPipeWrite(Device, Number, QCW_RECEIVE_BASE_HIGH,
                 (QcwPipeRead(Device, Number, QCW_RECEIVE_BASE_HIGH) & ~QCW_ADDRESS_HIGH_MASK) |
                 ((ULONG)(Pipe->RingPhysical >> 32) & QCW_ADDRESS_HIGH_MASK));
    QcwPipeWrite(Device, Number, QCW_RECEIVE_COUNT, Layout->Count);
    QcwPipeWrite(Device, Number, QCW_CONTROL, Control & ~QCW_CONTROL_SWAP_RECEIVE);
    QcwPipeWrite(Device, Number, QCW_RECEIVE_MARKS, Layout->Count);
    for (Index = 0; Index < (ULONG)Layout->Count - 1; ++Index)
        QcwPipeOfferBuffer(Pipe, Layout);
    KeMemoryBarrier();
    QcwPipeWrite(Device, Number, QCW_RECEIVE_WRITE, Pipe->Write);
}

VOID
QcwPipesStart(
    _Inout_ PQCW_DEVICE Device)
{
    ULONG Number, RingOffset = PAGE_SIZE, BufferOffset = PAGE_SIZE;

    ASSERT(Device->Memory.Size >= QcwMemorySize());
    RtlZeroMemory(Device->Memory.Address, Device->Memory.Size);

    /* The radio writes how far it has read: that stays readable while it sleeps */
    Device->ReadIndexes = (volatile ULONG *)Device->Memory.Address;
    WRITE_REGISTER_ULONG((PULONG)(Device->Registers + QCW_READ_INDEXES_LOW), (ULONG)Device->Memory.Physical);
    WRITE_REGISTER_ULONG((PULONG)(Device->Registers + QCW_READ_INDEXES_HIGH), (ULONG)(Device->Memory.Physical >> 32) & QCW_ADDRESS_HIGH_MASK);

    for (Number = 0; Number < QCW_PIPE_COUNT; ++Number)
        BufferOffset += QcwPipeLayouts[Number].Count * sizeof(QCW_DESCRIPTOR);
    for (Number = 0; Number < QCW_PIPE_COUNT; ++Number)
    {
        const QCW_PIPE_LAYOUT *Layout = &QcwPipeLayouts[Number];
        PQCW_PIPE Pipe = &Device->Pipes[Number];

        QcwPipeWrite(Device, Number, QCW_CONTROL, QcwPipeRead(Device, Number, QCW_CONTROL) | QCW_CONTROL_STORE_INDEXES);
        Pipe->Ring = (volatile QCW_DESCRIPTOR *)(Device->Memory.Address + RingOffset);
        Pipe->RingPhysical = Device->Memory.Physical + RingOffset;
        Pipe->Buffers = Device->Memory.Address + BufferOffset;
        Pipe->BuffersPhysical = Device->Memory.Physical + BufferOffset;
        RingOffset += Layout->Count * sizeof(QCW_DESCRIPTOR);
        BufferOffset += Layout->Count * Layout->Size;
        if (Layout->Count)
            QcwPipeStart(Device, Number);
    }
}

VOID
QcwPipesEnableInterrupts(
    _In_ PQCW_DEVICE Device,
    _In_ BOOLEAN Enable)
{
    ULONG Number, Value;

    for (Number = 0; Number < QCW_PIPE_COUNT; ++Number)
    {
        const QCW_PIPE_LAYOUT *Layout = &QcwPipeLayouts[Number];

        Value = QcwPipeRead(Device, Number, QCW_INTERRUPT_ENABLE) & ~(QCW_INTERRUPT_COMPLETE | QCW_INTERRUPT_MARKS);
        /* What was sent is looked at with the next message */
        if (Enable && Layout->Count && !Layout->Send)
            Value |= QCW_INTERRUPT_COMPLETE;
        QcwPipeWrite(Device, Number, QCW_INTERRUPT_ENABLE, Value);
        QcwPipeWrite(Device, Number, QCW_ERROR_ENABLE, QcwPipeRead(Device, Number, QCW_ERROR_ENABLE) & ~QCW_INTERRUPT_ERRORS);
    }
}

VOID
QcwPipeMask(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Number)
{
    QcwPipeWrite(Device, Number, QCW_INTERRUPT_ENABLE, 0);
}

static
BOOLEAN
QcwPipeReceive(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Number)
{
    const QCW_PIPE_LAYOUT *Layout = &QcwPipeLayouts[Number];
    PQCW_PIPE Pipe = &Device->Pipes[Number];
    ULONG Length, Count;

    QcwPipeWrite(Device, Number, QCW_INTERRUPT_STATUS, QCW_INTERRUPT_COMPLETE | QCW_INTERRUPT_MARKS);
    for (Count = 0; Count < QCW_PIPE_BUDGET; ++Count)
    {
        Length = Pipe->Ring[Pipe->Read].Length;
        if (!Length)
            break;
        KeMemoryBarrier();
        if (Length <= Layout->Size)
            QcwServiceReceive(Device, Pipe->Buffers + Pipe->Read * Layout->Size, Length);
        if (Device->State == QcwStopped || Device->State == QcwFailed)
            return FALSE;
        Pipe->Ring[Pipe->Read].Length = 0;
        Pipe->Read = (Pipe->Read + 1) & (Layout->Count - 1);
        QcwPipeOfferBuffer(Pipe, Layout);
    }
    if (Count)
    {
        KeMemoryBarrier();
        QcwPipeWrite(Device, Number, QCW_RECEIVE_WRITE, Pipe->Write);
    }
    return Count == QCW_PIPE_BUDGET;
}

BOOLEAN
QcwPipesPoll(
    _Inout_ PQCW_DEVICE Device)
{
    BOOLEAN More = FALSE;
    ULONG Number;

    for (Number = 0; Number < QCW_PIPE_COUNT; ++Number)
    {
        if (Device->State == QcwStopped || Device->State == QcwFailed)
            return FALSE;
        if (QcwPipeLayouts[Number].Count && !QcwPipeLayouts[Number].Send)
            More |= QcwPipeReceive(Device, Number);
    }
    return More;
}

NTSTATUS
QcwPipeSend(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Number,
    _In_ ULONG Endpoint,
    _In_reads_bytes_(HeaderLength) const VOID *Header,
    _In_ ULONG HeaderLength,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    const QCW_PIPE_LAYOUT *Layout = &QcwPipeLayouts[Number];
    PQCW_PIPE Pipe = &Device->Pipes[Number];
    ULONG Next = (Pipe->Write + 1) & (Layout->Count - 1);
    volatile QCW_DESCRIPTOR *Entry = &Pipe->Ring[Pipe->Write];
    PUCHAR Buffer = Pipe->Buffers + Pipe->Write * Layout->Size;
    ULONG64 Physical = Pipe->BuffersPhysical + Pipe->Write * Layout->Size;

    ASSERT(Layout->Send);
    if (HeaderLength > Layout->Size || Length > Layout->Size - HeaderLength)
        return STATUS_INVALID_BUFFER_SIZE;
    Pipe->Read = Device->ReadIndexes[Number] & (Layout->Count - 1);
    if (Next == Pipe->Read)
        return STATUS_DEVICE_BUSY;

    RtlCopyMemory(Buffer, Header, HeaderLength);
    RtlCopyMemory(Buffer + HeaderLength, Data, Length);
    Entry->AddressLow = (ULONG)Physical;
    Entry->AddressHigh = (ULONG)(Physical >> 32) & QCW_ADDRESS_HIGH_MASK;
    Entry->Length = (USHORT)(HeaderLength + Length);
    Entry->Flags = (USHORT)(Endpoint << QCW_ENDPOINT_SHIFT);
    Pipe->Write = Next;
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG((PULONG)(Device->Registers + QCW_SHADOW_SEND_WRITE + Number * sizeof(ULONG)), Next);
    return STATUS_SUCCESS;
}
