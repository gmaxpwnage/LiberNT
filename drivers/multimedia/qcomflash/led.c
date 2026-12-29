/*
 * PROJECT:     LiberNT Qualcomm Flash Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Registers of the flash block in Qualcomm's power chips with three channels
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomflash.h"

#define NDEBUG
#include <debug.h>

#define LED_TYPE                    0x04
#define LED_TYPE_FLASH              0x18
#define LED_SUBTYPE_PMI8998         3
#define LED_SUBTYPE_PM8150          4
#define LED_STATUS                  0x08
#define LED_STATUS_SHORT(c)         (1 << ((c) * 2))
#define LED_TIMER(c)                (0x40 + (c))
#define LED_CURRENT(c)              (0x43 + (c))
#define LED_MODULE                  0x46
#define LED_MODULE_ON               0x80
#define LED_RESOLUTION              0x47
#define LED_RESOLUTION_5_MA(c)      (3 << ((c) * 2))
#define LED_STROBE(c)               (0x49 + (c))
/* The channels follow the switch below and not the strobe pin, which would be active at high level */
#define LED_STROBE_BY_SOFTWARE      0x01
#define LED_SWITCH                  0x4C
/* Lowers the current by itself for a short circuit, an open circuit or a low supply */
#define LED_PROTECTION              0x76
#define LED_PROTECTION_ALL          0x07
#define LED_CLAMP_PMI8998           0xEA
#define LED_CLAMP_PM8150            0xEC

#define LED_STEP_MICROAMPERES       5000
#define LED_CHANNEL_MICROAMPERES    500000
#define LED_SETTLE_MILLISECONDS     1

NTSTATUS
FlashLedDescribe(
    _In_ const FDT_DRIVER_TREE *Tree,
    _Out_ PFLASH_LED Led,
    _Out_ PULONG Block)
{
    const FDT *Fdt = &Tree->Fdt;
    ULONG Chip, Node, Base, Length, SourcesLength, Limit, Index, Count, Channel;
    const VOID *Number, *Sources = NULL;

    PAGED_CODE();
    RtlZeroMemory(Led, sizeof(*Led));
    *Block = 0;
    Chip = FdtDriverFindParentNode((PFDT_DRIVER_TREE)Tree, Tree->Node);
    if (Chip == FDT_NO_NODE)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Number = FdtGetProperty(Fdt, Chip, "reg", &Length);
    if (!Number || Length < sizeof(ULONG) || FdtReadBigEndian32(Number) > 0xF ||
        !FdtReadU32(Fdt, Tree->Node, "reg", &Base) || Base > MAXUSHORT || (Base & 0xFF))
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    /* TODO: a phone with more than one flash LED needs an interface for each; this takes the first */
    for (Node = FdtFirstChild(Fdt, Tree->Node); Node != FDT_NO_NODE; Node = FdtNextSibling(Fdt, Node))
    {
        Sources = FdtGetProperty(Fdt, Node, "led-sources", &SourcesLength);
        if (Sources)
            break;
    }
    if (!Sources || !FdtReadU32(Fdt, Node, "led-max-microamp", &Limit))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Count = SourcesLength / sizeof(ULONG);
    if (!Count || Count > FLASH_CHANNELS || SourcesLength % sizeof(ULONG))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (Index = 0; Index < Count; ++Index)
    {
        /* The tree counts from one */
        Channel = FdtReadBigEndian32((const UCHAR *)Sources + Index * sizeof(ULONG));
        if (!Channel || Channel > FLASH_CHANNELS || (Led->Channels & (1 << (Channel - 1))))
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        Led->Channels |= 1 << (Channel - 1);
    }
    Limit /= Count;
    if (Limit < LED_STEP_MICROAMPERES)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    if (Limit > LED_CHANNEL_MICROAMPERES)
        Limit = LED_CHANNEL_MICROAMPERES;
    Led->TopCode = (UCHAR)(Limit / LED_STEP_MICROAMPERES - 1);
    *Block = QCOM_SPMI_BLOCK_NUMBER(FdtReadBigEndian32(Number), Base);
    return STATUS_SUCCESS;
}

NTSTATUS
FlashLedOff(
    _Inout_ PFLASH_LED Led)
{
    NTSTATUS Status, ModuleStatus;

    ASSERT(Led->Block.Write);
    /* Either of the two is enough for darkness */
    Status = QcomSpmiWrite(&Led->Block, LED_SWITCH, 0);
    ModuleStatus = QcomSpmiWrite(&Led->Block, LED_MODULE, 0);
    if (NT_SUCCESS(Status))
        Status = ModuleStatus;
    if (NT_SUCCESS(Status))
        Led->Lit = FALSE;
    else
        DPRINT1("qcomflash: the LED was not switched off: %lx\n", Status);
    return Status;
}

NTSTATUS
FlashLedPrepare(
    _Inout_ PFLASH_LED Led)
{
    UCHAR Type[2];
    NTSTATUS Status;

    C_ASSERT(sizeof(Type) <= QCOM_SPMI_MAX_READ);
    Status = QcomSpmiRead(&Led->Block, LED_TYPE, Type, sizeof(Type));
    if (!NT_SUCCESS(Status))
        return Status;
    if (Type[0] != LED_TYPE_FLASH || (Type[1] != LED_SUBTYPE_PMI8998 && Type[1] != LED_SUBTYPE_PM8150))
    {
        DPRINT1("qcomflash: no support for a block of type %x.%x\n", Type[0], Type[1]);
        return STATUS_NOT_SUPPORTED;
    }
    /* The firmware could have left it on */
    Status = FlashLedOff(Led);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiSetBits(&Led->Block, LED_PROTECTION, LED_PROTECTION_ALL);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiWrite(&Led->Block, Type[1] == LED_SUBTYPE_PMI8998 ? LED_CLAMP_PMI8998 : LED_CLAMP_PM8150, Led->TopCode);
    return Status;
}

static
NTSTATUS
FlashLedCheck(
    _In_ const FLASH_LED *Led)
{
    LARGE_INTEGER Interval;
    UCHAR State[3];
    ULONG Channel;
    NTSTATUS Status;

    Interval.QuadPart = -10000LL * LED_SETTLE_MILLISECONDS;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
    Status = QcomSpmiRead(&Led->Block, LED_STATUS, State, sizeof(State));
    if (!NT_SUCCESS(Status))
        return Status;
    if (State[0] || State[1])
        DPRINT1("qcomflash: status %02x %02x %02x\n", State[0], State[1], State[2]);
    for (Channel = 0; Channel < FLASH_CHANNELS; ++Channel)
    {
        if ((Led->Channels & (1 << Channel)) && (State[0] & LED_STATUS_SHORT(Channel)))
            return STATUS_DEVICE_HARDWARE_ERROR;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
FlashLedOn(
    _Inout_ PFLASH_LED Led,
    _In_range_(0, 100) UCHAR Percent)
{
    UCHAR Code = (UCHAR)((ULONG)Led->TopCode * Percent / 100), Resolution = 0;
    ULONG Channel;
    NTSTATUS Status;

    ASSERT(Percent <= 100);
    ASSERT(Led->Channels);
    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
    Status = FlashLedOff(Led);
    for (Channel = 0; NT_SUCCESS(Status) && Channel < FLASH_CHANNELS; ++Channel)
    {
        if (!(Led->Channels & (1 << Channel)))
            continue;
        Resolution |= LED_RESOLUTION_5_MA(Channel);
        Status = QcomSpmiWrite(&Led->Block, LED_CURRENT(Channel), Code);
        if (NT_SUCCESS(Status))
            Status = QcomSpmiWrite(&Led->Block, LED_TIMER(Channel), 0);
        if (NT_SUCCESS(Status))
            Status = QcomSpmiWrite(&Led->Block, LED_STROBE(Channel), LED_STROBE_BY_SOFTWARE);
    }
    /* A coarser step would make the same code a higher current, so nothing is lit before this one is right */
    if (NT_SUCCESS(Status))
        Status = QcomSpmiWrite(&Led->Block, LED_RESOLUTION, Resolution);
    if (!NT_SUCCESS(Status))
        return Status;
    Led->Lit = TRUE;
    Status = QcomSpmiWrite(&Led->Block, LED_MODULE, LED_MODULE_ON);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiWrite(&Led->Block, LED_SWITCH, Led->Channels);
    if (NT_SUCCESS(Status))
        Status = FlashLedCheck(Led);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomflash: the LED was not switched on: %lx\n", Status);
        FlashLedOff(Led);
    }
    return Status;
}
