/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The motor that moves the lens of the rear camera (LC898219)
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"

/* The settings of the module live in a permanent memory with an address of its own. Nothing here may write to it. */
#define LENS_ADDRESS                0x72
#define LENS_MEMORY_ADDRESS         0x73
#define LENS_MEMORY_SHIFTS          0x3f

#define LENS_TEMPERATURE            0x58
#define LENS_STANDBY                0x81
#define LENS_POSITION               0x84
#define LENS_CORRECTION             0x8c
#define LENS_SAMPLING               0x8d
#define LENS_SAMPLING_MODE          0x8e
#define LENS_STATE                  0xb3
#define LENS_STATE_BUSY             0xe0
#define LENS_LOAD                   0xe0
#define LENS_ID                     0xf0
#define LENS_ID_VALUE               0xa5

/* Twelve bits with a sign: the far end is negative */
#define LENS_FARTHEST               (-600)
#define LENS_POSITION_MASK          0xfff

#define LENS_LOAD_RETRIES           10

C_ASSERT(LENS_FARTHEST >= -2048 && LENS_FARTHEST + CAM_LENS_RANGE <= 2047);

static
NTSTATUS
CamLensWrite(
    _In_ PCAM_HARDWARE Hardware,
    _In_ UCHAR Register,
    _In_ ULONG Value,
    _In_ ULONG Bytes)
{
    UCHAR Data[3] = { Register, (UCHAR)(Bytes == 2 ? Value >> 8 : Value), (UCHAR)Value };

    ASSERT(Bytes == 1 || Bytes == 2);
    return CamBusSend(Hardware, CAM_REAR, LENS_ADDRESS, Data, Bytes + 1);
}

static
NTSTATUS
CamLensRead(
    _In_ PCAM_HARDWARE Hardware,
    _In_ UCHAR Address,
    _In_ UCHAR Register,
    _Out_ PUSHORT Value,
    _In_ ULONG Bytes)
{
    NTSTATUS Status;

    *Value = 0;
    Status = CamBusSend(Hardware, CAM_REAR, Address, &Register, sizeof(Register));
    return NT_SUCCESS(Status) ? CamBusReceive(Hardware, CAM_REAR, Address, Value, Bytes) : Status;
}

NTSTATUS
CamLensIdentify(
    _In_ PCAM_HARDWARE Hardware)
{
    USHORT Id;
    NTSTATUS Status = CamLensRead(Hardware, LENS_ADDRESS, LENS_ID, &Id, 1);

    if (NT_SUCCESS(Status) && Id != LENS_ID_VALUE)
        Status = STATUS_NOT_SUPPORTED;
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomcam: no focus, the lens motor answers %x: %lx\n", Id, Status);
    return Status;
}

static
NTSTATUS
CamLensLoad(
    _In_ PCAM_HARDWARE Hardware)
{
    NTSTATUS Status = CamLensWrite(Hardware, LENS_LOAD, 1, 1);
    USHORT State;
    ULONG Retry;

    CamDelay(8);
    for (Retry = 0; NT_SUCCESS(Status) && Retry < LENS_LOAD_RETRIES; ++Retry)
    {
        Status = CamLensRead(Hardware, LENS_ADDRESS, LENS_STATE, &State, 1);
        if (NT_SUCCESS(Status) && !(State & LENS_STATE_BUSY))
            return STATUS_SUCCESS;
        CamDelay(1);
    }
    return NT_SUCCESS(Status) ? STATUS_IO_TIMEOUT : Status;
}

/* After every power up. The motor needs the temperature from before it loads its settings. */
NTSTATUS
CamLensStart(
    _In_ PCAM_HARDWARE Hardware)
{
    static const struct { UCHAR Register, Shift; } Starts[] = { { 0x30, 3 }, { 0x32, 3 }, { 0x76, 0 }, { 0x78, 0 } };
    USHORT Shifts, Temperature = 0;
    ULONG Index, Shift;
    NTSTATUS Status;

    Status = CamLensRead(Hardware, LENS_MEMORY_ADDRESS, LENS_MEMORY_SHIFTS, &Shifts, 1);
    if (NT_SUCCESS(Status))
        Status = CamLensIdentify(Hardware);
    if (NT_SUCCESS(Status))
        Status = CamLensWrite(Hardware, LENS_SAMPLING_MODE, 0x15, 1);
    if (NT_SUCCESS(Status))
        Status = CamLensWrite(Hardware, LENS_SAMPLING, 0x20, 1);
    if (NT_SUCCESS(Status))
        Status = CamLensWrite(Hardware, LENS_STANDBY, 0x80, 1);
    CamDelay(1);
    if (NT_SUCCESS(Status))
        Status = CamLensRead(Hardware, LENS_ADDRESS, LENS_TEMPERATURE, &Temperature, 2);
    if (NT_SUCCESS(Status))
        Status = CamLensLoad(Hardware);
    for (Index = 0; NT_SUCCESS(Status) && Index < RTL_NUMBER_OF(Starts); ++Index)
    {
        Shift = (Shifts >> Starts[Index].Shift) & 7;
        Status = CamLensWrite(Hardware, Starts[Index].Register, (USHORT)(Temperature << (Shift <= 2 ? Shift : 0)), 2);
    }
    if (NT_SUCCESS(Status))
        Status = CamLensWrite(Hardware, LENS_CORRECTION, 0xe9, 1);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomcam: the lens motor did not start: %lx\n", Status);
    return Status;
}

/* From 0, far, to CAM_LENS_RANGE, near */
NTSTATUS
CamLensMove(
    _In_ PCAM_HARDWARE Hardware,
    _In_ ULONG Position)
{
    ASSERT(Position <= CAM_LENS_RANGE);
    return CamLensWrite(Hardware, LENS_POSITION, (ULONG)(LENS_FARTHEST + (LONG)Position) & LENS_POSITION_MASK, 2);
}
