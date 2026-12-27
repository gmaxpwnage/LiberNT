/*
 * PROJECT:     LiberNT Qualcomm SPMI Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Registers of the power chips behind the SPMI arbiter of Qualcomm phones
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <libernt/drivers/fdtdrv.h>

/* Every register block of the power chips has a channel, and only its owner may touch it: others stop the machine */
#define QCOM_SPMI_BLOCK_NUMBER(Chip, Address)   (((ULONG)(Chip) << 8) | ((ULONG)(Address) >> 8))
#define QCOM_SPMI_MAX_READ                      4

/* Interrupt registers that most blocks have */
#define QCOM_BLOCK_REALTIME_STATUS              0x10
#define QCOM_BLOCK_INTERRUPT_EDGE               0x11
#define QCOM_BLOCK_INTERRUPT_RISING             0x12
#define QCOM_BLOCK_INTERRUPT_FALLING            0x13
#define QCOM_BLOCK_LATCHED_CLEAR                0x14
#define QCOM_BLOCK_ENABLE_SET                   0x15
#define QCOM_BLOCK_ENABLE_CLEAR                 0x16

typedef struct _QCOM_SPMI_ARBITER
{
    PFDT_DRIVER_TREE Tree;
    ULONG Node;
    PUCHAR Core;
    PUCHAR Config;
} QCOM_SPMI_ARBITER, *PQCOM_SPMI_ARBITER;

/* Reads and writes have registers of their own, but two reads or two writes of one block need the caller's lock */
typedef struct _QCOM_SPMI_BLOCK
{
    ULONG Number;
    PUCHAR Write;
    PUCHAR Read;
} QCOM_SPMI_BLOCK, *PQCOM_SPMI_BLOCK;

/* The arbiter is only needed while blocks are mapped; the caller closes it after a failure too */
NTSTATUS
NTAPI
QcomSpmiOpen(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _Out_ PQCOM_SPMI_ARBITER Arbiter);

VOID
NTAPI
QcomSpmiClose(
    _Inout_ PQCOM_SPMI_ARBITER Arbiter);

NTSTATUS
NTAPI
QcomSpmiMapBlock(
    _In_ PQCOM_SPMI_ARBITER Arbiter,
    _In_ ULONG Number,
    _Out_ PQCOM_SPMI_BLOCK Block);

VOID
NTAPI
QcomSpmiUnmapBlock(
    _Inout_ PQCOM_SPMI_BLOCK Block);

NTSTATUS
NTAPI
QcomSpmiRead(
    _In_ const QCOM_SPMI_BLOCK *Block,
    _In_ UCHAR Register,
    _Out_writes_bytes_all_(Length) PVOID Data,
    _In_range_(1, QCOM_SPMI_MAX_READ) ULONG Length);

NTSTATUS
NTAPI
QcomSpmiWrite(
    _In_ const QCOM_SPMI_BLOCK *Block,
    _In_ UCHAR Register,
    _In_ UCHAR Value);

NTSTATUS
NTAPI
QcomSpmiSetBits(
    _In_ const QCOM_SPMI_BLOCK *Block,
    _In_ UCHAR Register,
    _In_ UCHAR Bits);

/* Lets the block's interrupts reach the processor, without those that waited */
VOID
NTAPI
QcomSpmiEnableInterrupt(
    _In_ const QCOM_SPMI_BLOCK *Block);

VOID
NTAPI
QcomSpmiDisableInterrupt(
    _In_ const QCOM_SPMI_BLOCK *Block);

/* For the interrupt routine: a block that interrupted stays quiet until QcomSpmiRearmInterrupt */
BOOLEAN
NTAPI
QcomSpmiTakeInterrupt(
    _In_ const QCOM_SPMI_BLOCK *Block);

/* The caller reads the state after this: a change after the latch interrupts again, an earlier one is in the state */
NTSTATUS
NTAPI
QcomSpmiRearmInterrupt(
    _In_ const QCOM_SPMI_BLOCK *Block,
    _In_ UCHAR Bits);
