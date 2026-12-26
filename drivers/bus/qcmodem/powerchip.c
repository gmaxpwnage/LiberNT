/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reaches one block of registers in the power chips
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

/* The arbiter gives each block of the power chips its own channel. Only its owner may write. */
#define QCM_ARBITER_VERSION         0x0
#define QCM_ARBITER_FEATURES        0x4
#define QCM_ARBITER_CHANNELS        0x3ff
#define QCM_ARBITER_MAP             0x900
#define QCM_ARBITER_OWNERS          0x700
#define QCM_ARBITER_OWNER_MASK      7
#define QCM_ARBITER_OWNER_SELF      0

#define QCM_CHANNEL_COMMAND         0x00
#define QCM_CHANNEL_INTERRUPTS      0x04
#define QCM_CHANNEL_STATUS          0x08
#define QCM_CHANNEL_WRITTEN         0x10
#define QCM_CHANNEL_READ            0x18
#define QCM_CHANNEL_DONE            1
#define QCM_CHANNEL_COMMAND_READ    (1UL << 27)
#define QCM_CHANNEL_REGISTER(r)     ((ULONG)(r) << 4)
#define QCM_CHANNEL_RETRIES         1000

/* Block is the number of the chip and of the block: 0x3f1 is block f1 of chip 3. Returns MAXULONG if it is not ours. */
ULONG
QcmFindPowerChannel(
    _In_ PUCHAR Core,
    _In_ PUCHAR Settings,
    _In_ ULONG Block)
{
    ULONG Channel, Count, Version = READ_REGISTER_ULONG((PULONG)(Core + QCM_ARBITER_VERSION));

    if ((Version >> 28) != 5)
    {
        DPRINT1("qcmodem: no support for a power chip arbiter of version %lx\n", Version);
        return MAXULONG;
    }
    Count = READ_REGISTER_ULONG((PULONG)(Core + QCM_ARBITER_FEATURES)) & QCM_ARBITER_CHANNELS;
    if (Count > QCM_POWER_CHANNELS)
        Count = QCM_POWER_CHANNELS;
    for (Channel = 0; Channel < Count; ++Channel)
    {
        if (((READ_REGISTER_ULONG((PULONG)(Core + QCM_ARBITER_MAP) + Channel) >> 8) & 0xfff) == Block &&
            (READ_REGISTER_ULONG((PULONG)(Settings + QCM_ARBITER_OWNERS) + Channel) & QCM_ARBITER_OWNER_MASK) == QCM_ARBITER_OWNER_SELF)
        {
            return Channel;
        }
    }
    return MAXULONG;
}

static
NTSTATUS
QcmPowerCommand(
    _In_ PUCHAR Channel,
    _In_ ULONG Command)
{
    ULONG Status, Retry;

    WRITE_REGISTER_ULONG((PULONG)(Channel + QCM_CHANNEL_COMMAND), Command);
    for (Retry = 0; Retry < QCM_CHANNEL_RETRIES; ++Retry)
    {
        Status = READ_REGISTER_ULONG((PULONG)(Channel + QCM_CHANNEL_STATUS));
        if (Status)
            return Status == QCM_CHANNEL_DONE ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR;
        KeStallExecutionProcessor(1);
    }
    return STATUS_IO_TIMEOUT;
}

NTSTATUS
QcmPowerChange(
    _In_ PUCHAR ReadChannel,
    _In_ PUCHAR WriteChannel,
    _In_ UCHAR Register,
    _In_ UCHAR Mask,
    _In_ UCHAR Value)
{
    ULONG Old;
    NTSTATUS Status;

    ASSERT(!(Value & ~Mask));
    WRITE_REGISTER_ULONG((PULONG)(ReadChannel + QCM_CHANNEL_INTERRUPTS), 0);
    Status = QcmPowerCommand(ReadChannel, QCM_CHANNEL_COMMAND_READ | QCM_CHANNEL_REGISTER(Register));
    if (!NT_SUCCESS(Status))
        return Status;
    Old = READ_REGISTER_ULONG((PULONG)(ReadChannel + QCM_CHANNEL_READ)) & 0xff;
    WRITE_REGISTER_ULONG((PULONG)(WriteChannel + QCM_CHANNEL_INTERRUPTS), 0);
    WRITE_REGISTER_ULONG((PULONG)(WriteChannel + QCM_CHANNEL_WRITTEN), (Old & ~(ULONG)Mask) | Value);
    return QcmPowerCommand(WriteChannel, QCM_CHANNEL_REGISTER(Register));
}
