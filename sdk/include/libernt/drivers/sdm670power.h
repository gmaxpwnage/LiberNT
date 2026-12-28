/*
 * PROJECT:     LiberNT SDM670 drivers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Serialize shared QUP clock votes and RPMh requests across drivers
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

typedef struct _SDM670_GUARD
{
    HANDLE Handle;
    PKEVENT Event;
} SDM670_GUARD;

static inline NTSTATUS
Sdm670Acquire(SDM670_GUARD *Guard)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\Sdm670PowerLock");
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    Guard->Event = IoCreateSynchronizationEvent(&Name, &Guard->Handle);
    if (!Guard->Event)
        return STATUS_INSUFFICIENT_RESOURCES;
    Status = KeWaitForSingleObject(Guard->Event, Executive, KernelMode, FALSE, NULL);
    if (Status != STATUS_SUCCESS)
    {
        ZwClose(Guard->Handle);
        return STATUS_DEVICE_BUSY;
    }
    return STATUS_SUCCESS;
}

static inline VOID
Sdm670Release(SDM670_GUARD *Guard)
{
    ASSERT(Guard->Event != NULL);
    KeSetEvent(Guard->Event, IO_NO_INCREMENT, FALSE);
    ZwClose(Guard->Handle);
}

static inline NTSTATUS
Sdm670ClockVote(PULONG Votes, ULONG Enable, ULONG Disable, PULONG Added)
{
    SDM670_GUARD Guard;
    ULONG Original;
    NTSTATUS Status = Sdm670Acquire(&Guard);

    if (!NT_SUCCESS(Status))
        return Status;
    ASSERT(!(Enable & Disable));
    Original = READ_REGISTER_ULONG(Votes);
    if (Added)
        *Added = Enable & ~Original;
    WRITE_REGISTER_ULONG(Votes, (Original | Enable) & ~Disable);
    (VOID)READ_REGISTER_ULONG(Votes);
    Sdm670Release(&Guard);
    return STATUS_SUCCESS;
}

static inline NTSTATUS
Sdm670RequestPower(PUCHAR Base, ULONG Resource, ULONG Value)
{
    SDM670_GUARD Guard;
    PULONG Set = (PULONG)(Base + 0xd00 + 672);
    ULONG Index;
    NTSTATUS Status = Sdm670Acquire(&Guard);

    if (!NT_SUCCESS(Status))
        return Status;
    WRITE_REGISTER_ULONG(Set + 0x14 / 4, 0);
    WRITE_REGISTER_ULONG(Set + 0x1c / 4, 0);
    WRITE_REGISTER_ULONG(Set + 0x30 / 4, 0x10108);
    WRITE_REGISTER_ULONG(Set + 0x34 / 4, Resource);
    WRITE_REGISTER_ULONG(Set + 0x38 / 4, Value);
    WRITE_REGISTER_ULONG(Set + 0x10 / 4, 1);
    WRITE_REGISTER_ULONG(Set + 0x1c / 4, 1);
    WRITE_REGISTER_ULONG(Set + 0x14 / 4, 0x10000);
    WRITE_REGISTER_ULONG(Set + 0x14 / 4, 0x1010000);
    for (Index = 0; Index < 400; ++Index)
    {
        if (READ_REGISTER_ULONG(Set + 0x3c / 4) & 0x10000)
            break;
        KeStallExecutionProcessor(50);
    }
    WRITE_REGISTER_ULONG(Set + 0x14 / 4, 0);
    WRITE_REGISTER_ULONG(Set + 0x1c / 4, 0);
    Sdm670Release(&Guard);
    return Index == 400 ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
}

static inline NTSTATUS
Sdm670RadioPower(PUCHAR Base, BOOLEAN On)
{
    static const ULONG Supplies[][2] = {
        {0x40a00, 800}, {0x40c00, 1800}, {0x40600, 1304}, {0x41600, 3312}
    };
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    for (Index = 0; Index < RTL_NUMBER_OF(Supplies); ++Index)
    {
        ULONG Resource = Supplies[Index][0];
        if (On)
        {
            Status = Sdm670RequestPower(Base, Resource, Supplies[Index][1]);
            if (NT_SUCCESS(Status))
                Status = Sdm670RequestPower(Base, Resource + 8, 7);
        }
        if (NT_SUCCESS(Status))
            Status = Sdm670RequestPower(Base, Resource + 4, On);
        if (!NT_SUCCESS(Status))
            return Status;
    }
    return Sdm670RequestPower(Base, 0x4c404, On);
}
