/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Control bus of the sensors
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"

#define BUS_RESET                   0x004
#define BUS_RESET_ALL               0x0f73f3f7
#define BUS_START                   0x008
#define BUS_SCL(m)                  (0x100 + 0x100 * (m))
#define BUS_SDA_0(m)                (0x104 + 0x100 * (m))
#define BUS_SDA_1(m)                (0x108 + 0x100 * (m))
#define BUS_SDA_2(m)                (0x10c + 0x100 * (m))
#define BUS_MISC(m)                 (0x110 + 0x100 * (m))
#define BUS_READ_DATA(m)            (0x118 + 0x100 * (m))
#define BUS_READ_LEVEL(m)           (0x11c + 0x100 * (m))
#define BUS_QUEUE_RUN(m, q)         (0x300 + 0x200 * (m) + 0x100 * (q))
#define BUS_QUEUE_LEVEL(m, q)       (0x304 + 0x200 * (m) + 0x100 * (q))
#define BUS_QUEUE_LOAD(m, q)        (0x310 + 0x200 * (m) + 0x100 * (q))
#define BUS_EVENT_COMMIT            0xc00
#define BUS_EVENT_MASK              0xc04
#define BUS_EVENT_CLEAR             0xc08
#define BUS_EVENTS                  0xc0c

/* Events of master 0; those of master 1 are 12 bits higher, except for a missing answer, 2 bits */
#define BUS_READ_DONE               (1UL << 0)
#define BUS_QUEUE_0_DONE            (1UL << 4)
#define BUS_QUEUE_1_DONE            (1UL << 8)
#define BUS_RESET_DONE              (1UL << 24)
#define BUS_ERRORS_0                0x18000ee6
#define BUS_ERRORS_1                0x60ee6000

#define BUS_SET_ADDRESS(a)          (1UL | ((ULONG)(a) << 4))
#define BUS_WRITE(n)                (9UL | ((ULONG)(n) << 4))
#define BUS_READ(n)                 (10UL | ((ULONG)(n) << 4))
#define BUS_REPORT                  (8UL | (1UL << 8))

#define BUS_RETRIES                 20000

/* Polls: a transfer takes about 0.1 ms */
static
NTSTATUS
CamBusWait(
    _In_ PUCHAR Bus,
    _In_ ULONG Done,
    _In_ ULONG Errors)
{
    ULONG Retry, Events;

    for (Retry = 0; Retry < BUS_RETRIES; ++Retry)
    {
        Events = CamRead(Bus, BUS_EVENTS) & (Done | Errors);
        if (Events)
        {
            CamWrite(Bus, BUS_EVENT_CLEAR, Events);
            CamWrite(Bus, BUS_EVENT_COMMIT, 1);
            return (Events & Errors) ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS;
        }
        KeStallExecutionProcessor(5);
    }
    return STATUS_IO_TIMEOUT;
}

/* 400 kHz from a clock of 19.2 MHz */
NTSTATUS
CamBusReset(
    _In_ PCAM_HARDWARE Hardware)
{
    PUCHAR Bus = Hardware->Bus;
    NTSTATUS Status;
    ULONG Master;

    CamWrite(Bus, BUS_EVENT_CLEAR, MAXULONG);
    CamWrite(Bus, BUS_EVENT_COMMIT, 1);
    CamWrite(Bus, BUS_EVENT_MASK, BUS_RESET_DONE | BUS_ERRORS_0 | BUS_ERRORS_1 | (0x111UL << 12) | 0x111UL);
    CamWrite(Bus, BUS_RESET, BUS_RESET_ALL);
    Status = CamBusWait(Bus, BUS_RESET_DONE, 0);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomcam: the control bus does not end its reset, %lx\n", CamRead(Bus, BUS_EVENTS));
        return Status;
    }
    CamWrite(Bus, BUS_EVENT_MASK, BUS_RESET_DONE | BUS_ERRORS_0 | BUS_ERRORS_1 | (0x111UL << 12) | 0x111UL);
    for (Master = 0; Master < CAM_COUNT; ++Master)
    {
        CamWrite(Bus, BUS_SCL(Master), (20UL << 16) | 28);
        CamWrite(Bus, BUS_SDA_0(Master), (21UL << 16) | 21);
        CamWrite(Bus, BUS_SDA_1(Master), (13UL << 16) | 18);
        CamWrite(Bus, BUS_SDA_2(Master), 32);
        CamWrite(Bus, BUS_MISC(Master), (1UL << 8) | (6UL << 4) | 3);
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
CamBusRun(
    _In_ PCAM_HARDWARE Hardware,
    _In_ ULONG Master,
    _In_ ULONG Queue,
    _In_ ULONG Done)
{
    PUCHAR Bus = Hardware->Bus;
    NTSTATUS Status;

    CamWrite(Bus, BUS_QUEUE_RUN(Master, Queue), CamRead(Bus, BUS_QUEUE_LEVEL(Master, Queue)));
    CamWrite(Bus, BUS_START, 1UL << (Master * 2 + Queue));
    Status = CamBusWait(Bus, Done << (12 * Master), Master ? BUS_ERRORS_1 : BUS_ERRORS_0);
    /* What is left in the queue must not run with the next transfer */
    if (!NT_SUCCESS(Status))
        CamBusReset(Hardware);
    return Status;
}

/* The first word of a write holds its length and three bytes, the others hold four */
NTSTATUS
CamBusSend(
    _In_ PCAM_HARDWARE Hardware,
    _In_ ULONG Master,
    _In_ UCHAR Address,
    _In_reads_(Count) const UCHAR *Data,
    _In_ ULONG Count)
{
    PUCHAR Bus = Hardware->Bus;
    ULONG Load = BUS_QUEUE_LOAD(Master, 0), Word = BUS_WRITE(Count), Index;

    ASSERT(Count >= 1 && Count <= 4);
    CamWrite(Bus, Load, BUS_SET_ADDRESS(Address));
    for (Index = 0; Index < min(Count, 3); ++Index)
        Word |= (ULONG)Data[Index] << (8 * (Index + 1));
    CamWrite(Bus, Load, Word);
    if (Count == 4)
        CamWrite(Bus, Load, Data[3]);
    CamWrite(Bus, Load, BUS_REPORT);
    return CamBusRun(Hardware, Master, 0, BUS_QUEUE_0_DONE);
}

/* One or two bytes, highest first */
NTSTATUS
CamBusReceive(
    _In_ PCAM_HARDWARE Hardware,
    _In_ ULONG Master,
    _In_ UCHAR Address,
    _Out_ PUSHORT Value,
    _In_ ULONG Bytes)
{
    PUCHAR Bus = Hardware->Bus;
    ULONG Load = BUS_QUEUE_LOAD(Master, 1), Level, Data = 0;
    NTSTATUS Status;

    ASSERT(Bytes == 1 || Bytes == 2);
    *Value = 0;
    CamWrite(Bus, Load, BUS_SET_ADDRESS(Address));
    CamWrite(Bus, Load, BUS_READ(Bytes));
    Status = CamBusRun(Hardware, Master, 1, BUS_READ_DONE);
    if (!NT_SUCCESS(Status))
        return Status;
    /* The first byte is the address */
    for (Level = CamRead(Bus, BUS_READ_LEVEL(Master)); Level; --Level)
        Data = CamRead(Bus, BUS_READ_DATA(Master));
    *Value = (USHORT)(Bytes == 1 ? (Data >> 8) & 0xff : (Data & 0xff00) | ((Data >> 16) & 0xff));
    return STATUS_SUCCESS;
}

/* Bytes go out highest first */
NTSTATUS
CamSensorWrite(
    _In_ PCAM_HARDWARE Hardware,
    _In_ PCAM_UNIT Unit,
    _In_ USHORT Register,
    _In_ ULONG Value,
    _In_ ULONG Bytes)
{
    UCHAR Data[4] = { (UCHAR)(Register >> 8), (UCHAR)Register, (UCHAR)(Bytes == 2 ? Value >> 8 : Value), (UCHAR)Value };

    ASSERT(Bytes == 1 || Bytes == 2);
    return CamBusSend(Hardware, Unit->Index, Unit->Sensor->Address, Data, Bytes + 2);
}

/* Reads two bytes */
NTSTATUS
CamSensorRead(
    _In_ PCAM_HARDWARE Hardware,
    _In_ PCAM_UNIT Unit,
    _In_ USHORT Register,
    _Out_ PUSHORT Value)
{
    const UCHAR Data[2] = { (UCHAR)(Register >> 8), (UCHAR)Register };
    NTSTATUS Status;

    *Value = 0;
    Status = CamBusSend(Hardware, Unit->Index, Unit->Sensor->Address, Data, sizeof(Data));
    return NT_SUCCESS(Status) ? CamBusReceive(Hardware, Unit->Index, Unit->Sensor->Address, Value, 2) : Status;
}
