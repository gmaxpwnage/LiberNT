/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Clocks, power domains, pins and supplies of the cameras
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"

/* Clock branches in the global controller, from CAM_GLOBAL_CLOCKS_OFFSET */
#define GLOBAL_CAMERA_AHB           0x008
#define GLOBAL_CAMERA_AXI           0x020
#define GLOBAL_CAMERA_XO            0x02c

/* PLL */
#define PLL_MODE                    0x00
#define PLL_MULTIPLIER              0x04
#define PLL_USER                    0x0c
#define PLL_OPERATION               0x2c
#define PLL_FRACTION                0x38
#define PLL_MODE_OUTPUT             (1UL << 0)
#define PLL_MODE_BYPASS             (1UL << 1)
#define PLL_MODE_RUNNING            (1UL << 2)
#define PLL_MODE_UPDATE_BYPASS      (1UL << 23)
#define PLL_MODE_LOCKED             (1UL << 31)
#define PLL_USER_OUTPUTS            0x7
#define PLL_USER_EVEN_DIVIDER       (0xfUL << 8)
#define PLL_USER_EVEN_BY_2          (1UL << 8)
#define PLL_OPERATION_STANDBY       0
#define PLL_OPERATION_RUN           1

/* Clock sources */
#define SOURCE_UPDATE               (1UL << 0)
#define SOURCE_CONFIG               0x04
#define SOURCE_M                    0x08
#define SOURCE_N                    0x0c
#define SOURCE_D                    0x10
#define SOURCE_DUAL_EDGE            (2UL << 12)
#define SOURCE_FROM(s)              ((ULONG)(s) << 8)
/* In halves: 3 is a division by 1.5 */
#define SOURCE_DIVIDE(h)            ((ULONG)(h) - 1)
#define FROM_CRYSTAL                0
#define FROM_PLL2                   1
#define FROM_PLL1                   2
#define FROM_PLL3                   5

#define BRANCH_ON                   (1UL << 0)
#define BRANCH_STOPPED              (1UL << 31)

/* Power domains */
#define DOMAIN_COLLAPSE             (1UL << 0)
#define DOMAIN_HARDWARE             (1UL << 1)
#define DOMAIN_OVERRIDE             (1UL << 2)
#define DOMAIN_STATE                0x04
#define DOMAIN_IS_ON                (1UL << 16)
#define DOMAIN_TOP                  0xb134

/* Pins */
#define PIN_VALUE                   0x4
#define PIN_VALUE_HIGH              (1UL << 1)
#define PIN_PULL_DOWN               1
#define PIN_PULL_UP                 3
#define PIN_FUNCTION(f)             ((ULONG)(f) << 2)
#define PIN_DRIVES                  (1UL << 9)

#define CAM_POWER_RETRIES           2000

typedef struct _CAM_UNIT_CLOCKS
{
    USHORT Domain;
    USHORT WriterSource;
    USHORT ReceiverSource;
    USHORT TimerSource;
    USHORT SensorSource;
    USHORT SensorBranch;
    USHORT Branches[6];
} CAM_UNIT_CLOCKS;

/* The writer, its memory port, the receiver with its input, and the PHY with its timer */
static const CAM_UNIT_CLOCKS CamUnitClocks[CAM_COUNT] =
{
    { 0x9004, 0x900c, 0x9038, 0x5004, 0x4004, 0x401c, { 0x9024, 0x907c, 0x9050, 0x9078, 0x5020, 0x501c } },
    { 0xa004, 0xa00c, 0xa030, 0x5028, 0x4044, 0x405c, { 0xa024, 0xa054, 0xa048, 0xa050, 0x5044, 0x5040 } },
};

/* Memory port, registers, control bus */
static const USHORT CamCommonBranches[] = { 0xb13c, 0xb11c, 0xb124, 0xb0f0 };

const UCHAR CamPinNumbers[CAM_PIN_COUNT] =
{
    CAM_PIN_REAR_ANALOG, CAM_PIN_FRONT_RESET, CAM_PIN_REAR_CLOCK, CAM_PIN_FRONT_CLOCK, CAM_PIN_REAR_DATA,
    CAM_PIN_REAR_SERIAL, CAM_PIN_FRONT_DATA, CAM_PIN_FRONT_SERIAL, CAM_PIN_REAR_RESET
};

static
NTSTATUS
CamWaitFor(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ ULONG Mask,
    _In_ ULONG Value)
{
    ULONG Retry;

    for (Retry = 0; Retry < CAM_POWER_RETRIES; ++Retry)
    {
        if ((CamRead(Base, Offset) & Mask) == Value)
            return STATUS_SUCCESS;
        KeStallExecutionProcessor(1);
    }
    DPRINT1("qcomcam: register %lx stays at %lx\n", Offset, CamRead(Base, Offset));
    return STATUS_IO_TIMEOUT;
}

static
NTSTATUS
CamBranch(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ BOOLEAN On)
{
    ULONG Value = CamRead(Base, Offset);

    CamWrite(Base, Offset, On ? Value | BRANCH_ON : Value & ~BRANCH_ON);
    return On ? CamWaitFor(Base, Offset, BRANCH_STOPPED, 0) : STATUS_SUCCESS;
}

/* The rate is 19.2 MHz * (Multiplier + Fraction / 65536) */
static
NTSTATUS
CamStartPll(
    _In_ PUCHAR Pll,
    _In_ ULONG Multiplier,
    _In_ ULONG Fraction,
    _In_ BOOLEAN HalfRate)
{
    ULONG Mode = CamRead(Pll, PLL_MODE), User;
    NTSTATUS Status;

    if ((Mode & PLL_MODE_OUTPUT) && (CamRead(Pll, PLL_OPERATION) & PLL_OPERATION_RUN) &&
        CamRead(Pll, PLL_MULTIPLIER) == Multiplier)
    {
        return STATUS_SUCCESS;
    }
    Mode &= ~PLL_MODE_OUTPUT;
    CamWrite(Pll, PLL_MODE, Mode);
    CamWrite(Pll, PLL_OPERATION, PLL_OPERATION_STANDBY);
    CamWrite(Pll, PLL_MULTIPLIER, Multiplier);
    CamWrite(Pll, PLL_FRACTION, Fraction);
    User = CamRead(Pll, PLL_USER) & ~PLL_USER_EVEN_DIVIDER;
    CamWrite(Pll, PLL_USER, User | (HalfRate ? PLL_USER_EVEN_BY_2 : 0));
    Mode |= PLL_MODE_UPDATE_BYPASS | PLL_MODE_RUNNING;
    CamWrite(Pll, PLL_MODE, Mode);
    CamWrite(Pll, PLL_OPERATION, PLL_OPERATION_RUN);
    Status = CamWaitFor(Pll, PLL_MODE, PLL_MODE_LOCKED, PLL_MODE_LOCKED);
    if (!NT_SUCCESS(Status))
        return Status;
    CamWrite(Pll, PLL_USER, CamRead(Pll, PLL_USER) | PLL_USER_OUTPUTS);
    CamWrite(Pll, PLL_MODE, CamRead(Pll, PLL_MODE) | PLL_MODE_OUTPUT);
    return STATUS_SUCCESS;
}

static
VOID
CamStopPll(
    _In_ PUCHAR Pll)
{
    CamWrite(Pll, PLL_MODE, CamRead(Pll, PLL_MODE) & ~PLL_MODE_OUTPUT);
    CamWrite(Pll, PLL_USER, CamRead(Pll, PLL_USER) & ~PLL_USER_OUTPUTS);
    CamWrite(Pll, PLL_OPERATION, PLL_OPERATION_STANDBY);
}

static
NTSTATUS
CamSetSource(
    _In_ PUCHAR Clocks,
    _In_ ULONG Offset,
    _In_ ULONG From,
    _In_ ULONG Halves,
    _In_ BOOLEAN HalfRate)
{
    if (HalfRate)
    {
        /* 1 of 2, in the eight bits that these counters have */
        CamWrite(Clocks, Offset + SOURCE_M, 1);
        CamWrite(Clocks, Offset + SOURCE_N, 0xfe);
        CamWrite(Clocks, Offset + SOURCE_D, 0xfd);
    }
    CamWrite(Clocks, Offset + SOURCE_CONFIG, SOURCE_FROM(From) | SOURCE_DIVIDE(Halves) | (HalfRate ? SOURCE_DUAL_EDGE : 0));
    CamWrite(Clocks, Offset, CamRead(Clocks, Offset) | SOURCE_UPDATE);
    return CamWaitFor(Clocks, Offset, SOURCE_UPDATE, 0);
}

static
NTSTATUS
CamSetDomain(
    _In_ PUCHAR Clocks,
    _In_ ULONG Offset,
    _In_ BOOLEAN On)
{
    ULONG Value = CamRead(Clocks, Offset) & ~(DOMAIN_HARDWARE | DOMAIN_OVERRIDE);

    CamWrite(Clocks, Offset, On ? Value & ~DOMAIN_COLLAPSE : Value | DOMAIN_COLLAPSE);
    KeStallExecutionProcessor(1);
    return On ? CamWaitFor(Clocks, Offset + DOMAIN_STATE, DOMAIN_IS_ON, DOMAIN_IS_ON) : STATUS_SUCCESS;
}

static
PUCHAR
CamPin(
    _In_ PCAM_HARDWARE Hardware,
    _In_ ULONG Number)
{
    ULONG Index;

    for (Index = 0; Index < CAM_PIN_COUNT - 1 && CamPinNumbers[Index] != Number; ++Index)
        ;
    ASSERT(CamPinNumbers[Index] == Number);
    return Hardware->Pins[Index];
}

static
VOID
CamDrivePin(
    _In_ PCAM_HARDWARE Hardware,
    _In_ ULONG Number,
    _In_ BOOLEAN High)
{
    PUCHAR Pin = CamPin(Hardware, Number);

    CamWrite(Pin, PIN_VALUE, High ? PIN_VALUE_HIGH : 0);
    CamWrite(Pin, 0, PIN_DRIVES);
}

/* Function 1 of all these pins is the camera's */
static
VOID
CamUsePin(
    _In_ PCAM_HARDWARE Hardware,
    _In_ ULONG Number,
    _In_ ULONG Pull)
{
    CamWrite(CamPin(Hardware, Number), 0, PIN_FUNCTION(1) | Pull);
}

/* What both cameras share. The caller holds the lock. */
NTSTATUS
CamPowerUp(
    _Inout_ PCAM_HARDWARE Hardware)
{
    PUCHAR Clocks = Hardware->Clocks;
    NTSTATUS Status;
    ULONG Index;

    if (Hardware->Users++)
        return STATUS_SUCCESS;
    Status = CamBranch(Hardware->GlobalClocks, GLOBAL_CAMERA_AHB, TRUE);
    if (NT_SUCCESS(Status))
        Status = CamBranch(Hardware->GlobalClocks, GLOBAL_CAMERA_XO, TRUE);
    /* This one only runs while something uses it */
    CamWrite(Hardware->GlobalClocks, GLOBAL_CAMERA_AXI, CamRead(Hardware->GlobalClocks, GLOBAL_CAMERA_AXI) | BRANCH_ON);
    if (NT_SUCCESS(Status))
        Status = CamStartPll(Clocks + 0x1000, 42, 0x1556, FALSE);
    if (NT_SUCCESS(Status))
        Status = CamStartPll(Clocks + 0x2000, 50, 0, TRUE);
    if (NT_SUCCESS(Status))
        Status = CamStartPll(Clocks + 0x3000, 20, 0, FALSE);
    if (NT_SUCCESS(Status))
        Status = CamSetDomain(Clocks, DOMAIN_TOP, TRUE);
    /* Registers 80 MHz, control bus 19.2 MHz, input of the receivers 384 MHz */
    if (NT_SUCCESS(Status))
        Status = CamSetSource(Clocks, 0x6054, FROM_PLL2, 12, FALSE);
    if (NT_SUCCESS(Status))
        Status = CamSetSource(Clocks, 0xb0d8, FROM_CRYSTAL, 2, FALSE);
    if (NT_SUCCESS(Status))
        Status = CamSetSource(Clocks, 0x9060, FROM_PLL3, 2, FALSE);
    for (Index = 0; NT_SUCCESS(Status) && Index < RTL_NUMBER_OF(CamCommonBranches); ++Index)
        Status = CamBranch(Clocks, CamCommonBranches[Index], TRUE);
    if (NT_SUCCESS(Status))
        Status = CamBusReset(Hardware);
    if (NT_SUCCESS(Status))
        Status = CamSwitchSupply(Hardware, CamSupplyInterface, TRUE);
    if (!NT_SUCCESS(Status))
        CamPowerDown(Hardware);
    return Status;
}

VOID
CamPowerDown(
    _Inout_ PCAM_HARDWARE Hardware)
{
    ULONG Index;

    ASSERT(Hardware->Users != 0);
    if (--Hardware->Users)
        return;
    CamSwitchSupply(Hardware, CamSupplyInterface, FALSE);
    for (Index = RTL_NUMBER_OF(CamCommonBranches); Index-- > 0;)
        CamBranch(Hardware->Clocks, CamCommonBranches[Index], FALSE);
    CamSetSource(Hardware->Clocks, 0x9060, FROM_CRYSTAL, 2, FALSE);
    CamSetSource(Hardware->Clocks, 0x6054, FROM_CRYSTAL, 2, FALSE);
    CamSetDomain(Hardware->Clocks, DOMAIN_TOP, FALSE);
    for (Index = 1; Index <= 3; ++Index)
        CamStopPll(Hardware->Clocks + 0x1000 * Index);
    CamBranch(Hardware->GlobalClocks, GLOBAL_CAMERA_AXI, FALSE);
}

NTSTATUS
CamUnitPowerUp(
    _Inout_ PCAM_HARDWARE Hardware,
    _Inout_ PCAM_UNIT Unit)
{
    const CAM_UNIT_CLOCKS *Set = &CamUnitClocks[Unit->Index];
    BOOLEAN Rear = Unit->Index == CAM_REAR;
    ULONG Index;
    NTSTATUS Status;

    ASSERT(!Unit->Powered);
    Status = CamPowerUp(Hardware);
    if (!NT_SUCCESS(Status))
        return Status;
    Unit->Powered = TRUE;

    Status = CamSetDomain(Hardware->Clocks, Set->Domain, TRUE);
    /* Writer 404 MHz, receiver 384 MHz, timer of the PHY 269.3 MHz */
    if (NT_SUCCESS(Status))
        Status = CamSetSource(Hardware->Clocks, Set->WriterSource, FROM_PLL1, 4, FALSE);
    if (NT_SUCCESS(Status))
        Status = CamSetSource(Hardware->Clocks, Set->ReceiverSource, FROM_PLL3, 2, FALSE);
    if (NT_SUCCESS(Status))
        Status = CamSetSource(Hardware->Clocks, Set->TimerSource, FROM_PLL1, 6, FALSE);
    for (Index = 0; NT_SUCCESS(Status) && Index < RTL_NUMBER_OF(Set->Branches); ++Index)
        Status = CamBranch(Hardware->Clocks, Set->Branches[Index], TRUE);

    /* The sensor: supplies, then its clock, then the end of its reset */
    CamDrivePin(Hardware, Rear ? CAM_PIN_REAR_RESET : CAM_PIN_FRONT_RESET, FALSE);
    if (Rear && NT_SUCCESS(Status))
    {
        CamDrivePin(Hardware, CAM_PIN_REAR_ANALOG, TRUE);
        Status = CamSwitchSupply(Hardware, CamSupplyFocus, TRUE);
    }
    if (NT_SUCCESS(Status))
        Status = CamSwitchSupply(Hardware, Rear ? CamSupplyRear : CamSupplyFront, TRUE);
    CamDelay(1);
    CamUsePin(Hardware, Rear ? CAM_PIN_REAR_DATA : CAM_PIN_FRONT_DATA, PIN_PULL_UP);
    CamUsePin(Hardware, Rear ? CAM_PIN_REAR_SERIAL : CAM_PIN_FRONT_SERIAL, PIN_PULL_UP);
    CamUsePin(Hardware, Rear ? CAM_PIN_REAR_CLOCK : CAM_PIN_FRONT_CLOCK, 0);
    /* 24 MHz for the sensor on the back, 19.2 MHz for the one on the front */
    if (NT_SUCCESS(Status))
        Status = Rear ? CamSetSource(Hardware->Clocks, Set->SensorSource, FROM_PLL2, 20, TRUE) :
                        CamSetSource(Hardware->Clocks, Set->SensorSource, FROM_CRYSTAL, 2, FALSE);
    if (NT_SUCCESS(Status))
        Status = CamBranch(Hardware->Clocks, Set->SensorBranch, TRUE);
    CamDelay(1);
    CamDrivePin(Hardware, Rear ? CAM_PIN_REAR_RESET : CAM_PIN_FRONT_RESET, TRUE);
    CamDelay(12);
    if (!NT_SUCCESS(Status))
        CamUnitPowerDown(Hardware, Unit);
    return Status;
}

VOID
CamUnitPowerDown(
    _Inout_ PCAM_HARDWARE Hardware,
    _Inout_ PCAM_UNIT Unit)
{
    const CAM_UNIT_CLOCKS *Set = &CamUnitClocks[Unit->Index];
    BOOLEAN Rear = Unit->Index == CAM_REAR;
    ULONG Index;

    if (!Unit->Powered)
        return;
    ASSERT(!Unit->Streaming);
    CamDrivePin(Hardware, Rear ? CAM_PIN_REAR_RESET : CAM_PIN_FRONT_RESET, FALSE);
    CamBranch(Hardware->Clocks, Set->SensorBranch, FALSE);
    CamSwitchSupply(Hardware, Rear ? CamSupplyRear : CamSupplyFront, FALSE);
    if (Rear)
    {
        CamSwitchSupply(Hardware, CamSupplyFocus, FALSE);
        CamDrivePin(Hardware, CAM_PIN_REAR_ANALOG, FALSE);
    }
    CamWrite(CamPin(Hardware, Rear ? CAM_PIN_REAR_DATA : CAM_PIN_FRONT_DATA), 0, PIN_PULL_DOWN);
    CamWrite(CamPin(Hardware, Rear ? CAM_PIN_REAR_SERIAL : CAM_PIN_FRONT_SERIAL), 0, PIN_PULL_DOWN);
    CamWrite(CamPin(Hardware, Rear ? CAM_PIN_REAR_CLOCK : CAM_PIN_FRONT_CLOCK), 0, PIN_PULL_DOWN);
    /* The sources go back to the crystal before their domain loses power */
    CamSetSource(Hardware->Clocks, Set->WriterSource, FROM_CRYSTAL, 2, FALSE);
    CamSetSource(Hardware->Clocks, Set->ReceiverSource, FROM_CRYSTAL, 2, FALSE);
    CamSetSource(Hardware->Clocks, Set->TimerSource, FROM_CRYSTAL, 2, FALSE);
    for (Index = RTL_NUMBER_OF(Set->Branches); Index-- > 0;)
        CamBranch(Hardware->Clocks, Set->Branches[Index], FALSE);
    CamSetDomain(Hardware->Clocks, Set->Domain, FALSE);
    Unit->Powered = FALSE;
    CamPowerDown(Hardware);
}
