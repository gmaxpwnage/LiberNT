/*
 * PROJECT:     LiberNT Qualcomm Venus Video Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Clocks and power domains of the video hardware
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomvenus.h"

/* Clock branches in the global controller, from VENUS_GLOBAL_CLOCKS_OFFSET */
#define GLOBAL_VIDEO_AHB            0x004
#define GLOBAL_VIDEO_AXI            0x01c
#define GLOBAL_VIDEO_XO             0x028

/* PLL */
#define PLL_BASE                    0x42c
#define PLL_MODE                    0x00
#define PLL_MULTIPLIER              0x04
#define PLL_USER                    0x0c
#define PLL_OPERATION               0x2c
#define PLL_FRACTION                0x38
#define PLL_MODE_OUTPUT             (1UL << 0)
#define PLL_MODE_RUNNING            (1UL << 2)
#define PLL_MODE_UPDATE_BYPASS      (1UL << 23)
#define PLL_MODE_LOCKED             (1UL << 31)
#define PLL_USER_OUTPUTS            0x7
#define PLL_OPERATION_STANDBY       0
#define PLL_OPERATION_RUN           1
/* 660 MHz from the 19.2 MHz crystal, and half of that for the video hardware. Chips with one codec go to 365 MHz. */
#define PLL_660_MULTIPLIER          34
#define PLL_660_FRACTION            0x6000

/* Clock source */
#define SOURCE_BASE                 0x7f0
#define SOURCE_CONFIG               0x04
#define SOURCE_UPDATE               (1UL << 0)
#define SOURCE_FROM_PLL             (1UL << 8)
/* In halves, less one */
#define SOURCE_DIVIDE_BY_2          3

/* Clock branches */
#define BRANCH_CORE                 0x850
#define BRANCH_REGISTERS            0x9b0
#define BRANCH_MEMORY               0x910
#define BRANCH_ON                   (1UL << 0)
#define BRANCH_STOPPED              (1UL << 31)

/* Power domains */
#define DOMAIN_TOP                  0x814
#define DOMAIN_COLLAPSE             (1UL << 0)
#define DOMAIN_HARDWARE             (1UL << 1)
#define DOMAIN_OVERRIDE             (1UL << 2)
#define DOMAIN_STATE                0x04
#define DOMAIN_IS_ON                (1UL << 16)

#define VENUS_POWER_RETRIES         2000

typedef struct _VENUS_CODEC_POWER
{
    USHORT Domain;
    USHORT Core;
    USHORT Memory;
} VENUS_CODEC_POWER;

static const VENUS_CODEC_POWER VenusCodecs[VENUS_CODEC_COUNT] =
{
    { 0x874, 0x890, 0x930 },
    { 0x8b4, 0x8d0, 0x950 },
};

static
NTSTATUS
VenusWaitFor(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ ULONG Mask,
    _In_ ULONG Value)
{
    ULONG Retry;

    for (Retry = 0; Retry < VENUS_POWER_RETRIES; ++Retry)
    {
        if ((VenusRead(Base, Offset) & Mask) == Value)
            return STATUS_SUCCESS;
        KeStallExecutionProcessor(1);
    }
    DPRINT1("qcomvenus: register %lx stays at %lx\n", Offset, VenusRead(Base, Offset));
    return STATUS_IO_TIMEOUT;
}

static
VOID
VenusBranch(
    _In_ PUCHAR Clocks,
    _In_ ULONG Offset,
    _In_ BOOLEAN On,
    _Inout_ PNTSTATUS Status)
{
    ULONG Value;

    if (!NT_SUCCESS(*Status))
        return;
    Value = VenusRead(Clocks, Offset);
    VenusWrite(Clocks, Offset, On ? Value | BRANCH_ON : Value & ~BRANCH_ON);
    if (On)
        *Status = VenusWaitFor(Clocks, Offset, BRANCH_STOPPED, 0);
}

static
VOID
VenusSetDomain(
    _In_ PUCHAR Clocks,
    _In_ ULONG Offset,
    _In_ BOOLEAN On,
    _Inout_ PNTSTATUS Status)
{
    ULONG Value;

    if (!NT_SUCCESS(*Status))
        return;
    Value = VenusRead(Clocks, Offset) & ~(DOMAIN_HARDWARE | DOMAIN_OVERRIDE);
    VenusWrite(Clocks, Offset, On ? Value & ~DOMAIN_COLLAPSE : Value | DOMAIN_COLLAPSE);
    KeStallExecutionProcessor(1);
    *Status = VenusWaitFor(Clocks, Offset + DOMAIN_STATE, DOMAIN_IS_ON, On ? DOMAIN_IS_ON : 0);
}

static
NTSTATUS
VenusStartPll(
    _In_ PUCHAR Pll)
{
    ULONG Mode = VenusRead(Pll, PLL_MODE);
    NTSTATUS Status;

    if ((Mode & PLL_MODE_OUTPUT) && (VenusRead(Pll, PLL_OPERATION) & PLL_OPERATION_RUN) &&
        VenusRead(Pll, PLL_MULTIPLIER) == PLL_660_MULTIPLIER)
    {
        return STATUS_SUCCESS;
    }
    Mode &= ~PLL_MODE_OUTPUT;
    VenusWrite(Pll, PLL_MODE, Mode);
    VenusWrite(Pll, PLL_OPERATION, PLL_OPERATION_STANDBY);
    VenusWrite(Pll, PLL_MULTIPLIER, PLL_660_MULTIPLIER);
    VenusWrite(Pll, PLL_FRACTION, PLL_660_FRACTION);
    Mode |= PLL_MODE_UPDATE_BYPASS | PLL_MODE_RUNNING;
    VenusWrite(Pll, PLL_MODE, Mode);
    VenusWrite(Pll, PLL_OPERATION, PLL_OPERATION_RUN);
    Status = VenusWaitFor(Pll, PLL_MODE, PLL_MODE_LOCKED, PLL_MODE_LOCKED);
    if (!NT_SUCCESS(Status))
        return Status;
    VenusWrite(Pll, PLL_USER, VenusRead(Pll, PLL_USER) | PLL_USER_OUTPUTS);
    VenusWrite(Pll, PLL_MODE, VenusRead(Pll, PLL_MODE) | PLL_MODE_OUTPUT);
    return STATUS_SUCCESS;
}

NTSTATUS
VenusPowerUp(
    _In_ PVENUS_HARDWARE Hardware)
{
    PUCHAR Clocks = Hardware->Clocks;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    ASSERT(Hardware->CodecCount >= 1 && Hardware->CodecCount <= VENUS_CODEC_COUNT);
    VenusBranch(Hardware->GlobalClocks, GLOBAL_VIDEO_XO, TRUE, &Status);
    /* These only run while something uses them, so there is nothing to wait for */
    VenusWrite(Hardware->GlobalClocks, GLOBAL_VIDEO_AHB, VenusRead(Hardware->GlobalClocks, GLOBAL_VIDEO_AHB) | BRANCH_ON);
    VenusWrite(Hardware->GlobalClocks, GLOBAL_VIDEO_AXI, VenusRead(Hardware->GlobalClocks, GLOBAL_VIDEO_AXI) | BRANCH_ON);
    VenusSetDomain(Clocks, DOMAIN_TOP, TRUE, &Status);
    for (Index = 0; Index < Hardware->CodecCount; ++Index)
        VenusSetDomain(Clocks, VenusCodecs[Index].Domain, TRUE, &Status);
    if (NT_SUCCESS(Status))
        Status = VenusStartPll(Clocks + PLL_BASE);
    if (NT_SUCCESS(Status))
    {
        VenusWrite(Clocks, SOURCE_BASE + SOURCE_CONFIG, SOURCE_FROM_PLL | SOURCE_DIVIDE_BY_2);
        VenusWrite(Clocks, SOURCE_BASE, VenusRead(Clocks, SOURCE_BASE) | SOURCE_UPDATE);
        Status = VenusWaitFor(Clocks, SOURCE_BASE, SOURCE_UPDATE, 0);
    }
    VenusBranch(Clocks, BRANCH_CORE, TRUE, &Status);
    VenusBranch(Clocks, BRANCH_REGISTERS, TRUE, &Status);
    VenusBranch(Clocks, BRANCH_MEMORY, TRUE, &Status);
    for (Index = 0; Index < Hardware->CodecCount; ++Index)
    {
        VenusBranch(Clocks, VenusCodecs[Index].Core, TRUE, &Status);
        VenusBranch(Clocks, VenusCodecs[Index].Memory, TRUE, &Status);
    }
    if (!NT_SUCCESS(Status))
        VenusPowerDown(Hardware);
    return Status;
}

/* The firmware switches the codecs on and off from here on */
VOID
VenusPowerToHardware(
    _In_ PVENUS_HARDWARE Hardware)
{
    ULONG Index;

    for (Index = 0; Index < Hardware->CodecCount; ++Index)
    {
        VenusWrite(Hardware->Clocks, VenusCodecs[Index].Domain,
                   VenusRead(Hardware->Clocks, VenusCodecs[Index].Domain) | DOMAIN_HARDWARE);
    }
    KeStallExecutionProcessor(1);
}

VOID
VenusPowerDown(
    _In_ PVENUS_HARDWARE Hardware)
{
    PUCHAR Clocks = Hardware->Clocks;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    for (Index = Hardware->CodecCount; Index-- > 0;)
    {
        VenusBranch(Clocks, VenusCodecs[Index].Memory, FALSE, &Status);
        VenusBranch(Clocks, VenusCodecs[Index].Core, FALSE, &Status);
    }
    VenusBranch(Clocks, BRANCH_MEMORY, FALSE, &Status);
    VenusBranch(Clocks, BRANCH_REGISTERS, FALSE, &Status);
    VenusBranch(Clocks, BRANCH_CORE, FALSE, &Status);
    for (Index = Hardware->CodecCount; Index-- > 0;)
    {
        Status = STATUS_SUCCESS;
        VenusSetDomain(Clocks, VenusCodecs[Index].Domain, FALSE, &Status);
    }
    Status = STATUS_SUCCESS;
    VenusSetDomain(Clocks, DOMAIN_TOP, FALSE, &Status);
    Status = STATUS_SUCCESS;
    VenusBranch(Hardware->GlobalClocks, GLOBAL_VIDEO_AXI, FALSE, &Status);
    VenusBranch(Hardware->GlobalClocks, GLOBAL_VIDEO_XO, FALSE, &Status);
}
