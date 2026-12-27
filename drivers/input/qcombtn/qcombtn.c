/*
 * PROJECT:     LiberNT Qualcomm PMIC Button Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Power and volume buttons behind the SPMI arbiter of Qualcomm phones
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <ntddkbd.h>
#include <kbdmou.h>
#include <initguid.h>
#include <poclass.h>
#include <libernt/drivers/qcomspmi.h>

#define NDEBUG
#include <debug.h>

#define PON_POWER_BIT               0
#define PON_RESIN_BIT               1

#define LINUX_KEY_VOLUMEDOWN        114
#define LINUX_KEY_VOLUMEUP          115
#define LINUX_KEY_POWER             116
#define GPIO_ACTIVE_LOW             1

#define SCAN_VOLUME_DOWN            0x2E
#define SCAN_VOLUME_UP              0x30

#define QCOMBTN_MAX_BLOCKS          4
#define QCOMBTN_MAX_KEYS            8
#define QCOMBTN_DEBOUNCE_MS         15
#define QCOMBTN_MAX_FAILURES        10
#define QCOMBTN_REPEAT_DELAY        250
#define QCOMBTN_REPEAT_RATE         30

typedef struct _QCOMBTN_BLOCK
{
    QCOM_SPMI_BLOCK Spmi;
    UCHAR Bits;
} QCOMBTN_BLOCK, *PQCOMBTN_BLOCK;

typedef struct _QCOMBTN_KEY
{
    ULONG Block;
    UCHAR Bit;
    BOOLEAN ActiveLow;
    BOOLEAN Pressed;
    /* Zero for the power button, which is not a key */
    USHORT ScanCode;
} QCOMBTN_KEY, *PQCOMBTN_KEY;

typedef struct _QCOMBTN_EXTENSION
{
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT Pdo;
    PKINTERRUPT Interrupt;
    KDPC InterruptDpc;
    KTIMER DebounceTimer;
    KDPC DebounceDpc;
    KTIMER RepeatTimer;
    KDPC RepeatDpc;

    /* Guards the keys, the class connection and the channels, except the interrupt registers */
    KSPIN_LOCK InputLock;
    BOOLEAN Started;
    ULONG Failures;
    ULONG BlockCount;
    QCOMBTN_BLOCK Blocks[QCOMBTN_MAX_BLOCKS];
    ULONG KeyCount;
    QCOMBTN_KEY Keys[QCOMBTN_MAX_KEYS];
    PQCOMBTN_KEY RepeatKey;
    CONNECT_DATA Class;
    KEYBOARD_INDICATOR_PARAMETERS Indicators;
    KEYBOARD_TYPEMATIC_PARAMETERS Typematic;

    KSPIN_LOCK ButtonLock;
    BOOLEAN ButtonReady;
    PIRP ButtonIrp;
    ULONG ButtonEvents;
    UNICODE_STRING ButtonInterface;
} QCOMBTN_EXTENSION, *PQCOMBTN_EXTENSION;

DRIVER_INITIALIZE DriverEntry;
static DRIVER_CANCEL QcomBtnCancel;
static KSERVICE_ROUTINE QcomBtnInterrupt;
static KDEFERRED_ROUTINE QcomBtnInterruptDpc;
static KDEFERRED_ROUTINE QcomBtnDebounceDpc;
static KDEFERRED_ROUTINE QcomBtnRepeatDpc;

static
VOID
QcomBtnAddKey(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _In_ ULONG Number,
    _In_ UCHAR Bit,
    _In_ BOOLEAN ActiveLow,
    _In_ ULONG Code)
{
    PQCOMBTN_KEY Key;
    ULONG Block;

    ASSERT(Bit < 8);
    if (Code != LINUX_KEY_POWER && Code != LINUX_KEY_VOLUMEDOWN && Code != LINUX_KEY_VOLUMEUP)
    {
        /* TODO: report keys other than power and volume */
        DPRINT1("qcombtn: key code %lu is not reported\n", Code);
        return;
    }
    for (Block = 0; Block < Extension->BlockCount && Extension->Blocks[Block].Spmi.Number != Number; ++Block)
        ;
    if (Block == QCOMBTN_MAX_BLOCKS || Extension->KeyCount == QCOMBTN_MAX_KEYS)
        return;
    if (Block == Extension->BlockCount)
    {
        RtlZeroMemory(&Extension->Blocks[Block], sizeof(Extension->Blocks[Block]));
        Extension->Blocks[Block].Spmi.Number = Number;
        Extension->BlockCount++;
    }
    Extension->Blocks[Block].Bits |= (UCHAR)(1 << Bit);

    Key = &Extension->Keys[Extension->KeyCount++];
    Key->Block = Block;
    Key->Bit = Bit;
    Key->ActiveLow = ActiveLow;
    Key->Pressed = FALSE;
    Key->ScanCode = Code == LINUX_KEY_POWER ? 0 : Code == LINUX_KEY_VOLUMEDOWN ? SCAN_VOLUME_DOWN : SCAN_VOLUME_UP;
}

static
BOOLEAN
QcomBtnMatches(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _In_z_ PCSTR Compatible)
{
    ULONG Length;
    const VOID *Value = FdtGetProperty(&Tree->Fdt, Node, "status", &Length);

    if (Value && !FdtStringListContains(Value, Length, "okay") && !FdtStringListContains(Value, Length, "ok"))
        return FALSE;
    Value = FdtGetProperty(&Tree->Fdt, Node, "compatible", &Length);
    return Value && FdtStringListContains(Value, Length, Compatible);
}

static
BOOLEAN
QcomBtnFirstCell(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _In_ ULONG Limit,
    _Out_ PULONG Value)
{
    ULONG Length;
    const VOID *Property = FdtGetProperty(&Tree->Fdt, Node, "reg", &Length);

    *Value = 0;
    if (!Property || Length < sizeof(ULONG))
        return FALSE;
    *Value = FdtReadBigEndian32(Property);
    return *Value < Limit;
}

static
VOID
QcomBtnFindPowerKeys(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _In_ PFDT_DRIVER_TREE Tree)
{
    ULONG Chip, Block, Button, ChipNumber, Address, Code;
    BOOLEAN Power;

    for (Chip = FdtFirstChild(&Tree->Fdt, Tree->Node); Chip != FDT_NO_NODE; Chip = FdtNextSibling(&Tree->Fdt, Chip))
    {
        if (!QcomBtnFirstCell(Tree, Chip, 16, &ChipNumber))
            continue;
        for (Block = FdtFirstChild(&Tree->Fdt, Chip); Block != FDT_NO_NODE; Block = FdtNextSibling(&Tree->Fdt, Block))
        {
            if (!QcomBtnMatches(Tree, Block, "qcom,pm8998-pon") || !QcomBtnFirstCell(Tree, Block, 0x10000, &Address))
                continue;
            for (Button = FdtFirstChild(&Tree->Fdt, Block); Button != FDT_NO_NODE;
                 Button = FdtNextSibling(&Tree->Fdt, Button))
            {
                Power = QcomBtnMatches(Tree, Button, "qcom,pm8941-pwrkey");
                if (!Power && !QcomBtnMatches(Tree, Button, "qcom,pm8941-resin"))
                    continue;
                if (!FdtReadU32(&Tree->Fdt, Button, "linux,code", &Code))
                    Code = LINUX_KEY_POWER;
                QcomBtnAddKey(Extension, QCOM_SPMI_BLOCK_NUMBER(ChipNumber, Address), Power ? PON_POWER_BIT : PON_RESIN_BIT,
                              FALSE, Code);
            }
        }
    }
}

static
VOID
QcomBtnFindPinKeys(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _In_ PFDT_DRIVER_TREE Tree)
{
    ULONG Node, Button, Pins, Chip, ChipNumber, Address, Pin, Code, Length;
    const UCHAR *Line;

    for (Node = FdtRootNode(&Tree->Fdt); Node != FDT_NO_NODE; Node = FdtSkipToken(&Tree->Fdt, Node))
    {
        if (FdtReadToken(&Tree->Fdt, Node) != FDT_BEGIN_NODE || !QcomBtnMatches(Tree, Node, "gpio-keys"))
            continue;
        for (Button = FdtFirstChild(&Tree->Fdt, Node); Button != FDT_NO_NODE;
             Button = FdtNextSibling(&Tree->Fdt, Button))
        {
            Line = FdtGetProperty(&Tree->Fdt, Button, "gpios", &Length);
            if (!Line || Length != 3 * sizeof(ULONG) || !FdtReadU32(&Tree->Fdt, Button, "linux,code", &Code))
                continue;
            Pins = FdtDriverFindPhandle(Tree, FdtReadBigEndian32(Line));
            if (Pins == FDT_NO_NODE || !QcomBtnMatches(Tree, Pins, "qcom,spmi-gpio"))
                continue;
            Chip = FdtDriverFindParentNode(Tree, Pins);
            if (Chip == FDT_NO_NODE || FdtDriverFindParentNode(Tree, Chip) != Tree->Node)
                continue;
            Pin = FdtReadBigEndian32(Line + sizeof(ULONG));
            if (!QcomBtnFirstCell(Tree, Chip, 16, &ChipNumber) || !QcomBtnFirstCell(Tree, Pins, 0x10000, &Address) ||
                !Pin || Pin > 0x100 - (Address >> 8))
            {
                continue;
            }
            /* Pins count from 1, and each has a block of its own */
            QcomBtnAddKey(Extension, (ChipNumber << 8) | ((Address >> 8) + Pin - 1), 0,
                          (FdtReadBigEndian32(Line + 2 * sizeof(ULONG)) & GPIO_ACTIVE_LOW) != 0, Code);
        }
    }
}

static
VOID
QcomBtnUnmapBlocks(
    _Inout_ PQCOMBTN_EXTENSION Extension)
{
    ULONG Index;

    ASSERT(!Extension->Interrupt);
    for (Index = 0; Index < Extension->BlockCount; ++Index)
        QcomSpmiUnmapBlock(&Extension->Blocks[Index].Spmi);
    Extension->BlockCount = 0;
    Extension->KeyCount = 0;
}

static
NTSTATUS
QcomBtnMapBlocks(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _In_ PFDT_DRIVER_TREE Tree)
{
    QCOM_SPMI_ARBITER Arbiter;
    PQCOM_SPMI_BLOCK Block;
    ULONG Index;
    NTSTATUS Status;

    Status = QcomSpmiOpen(Tree, Tree->Node, &Arbiter);
    for (Index = 0; Index < Extension->BlockCount && NT_SUCCESS(Status); ++Index)
    {
        Block = &Extension->Blocks[Index].Spmi;
        Status = QcomSpmiMapBlock(&Arbiter, Block->Number, Block);
    }
    QcomSpmiClose(&Arbiter);
    return Status;
}

static
BOOLEAN
QcomBtnIsPressed(
    _In_ const QCOMBTN_KEY *Key,
    _In_ UCHAR State)
{
    return ((State >> Key->Bit) & 1) != Key->ActiveLow;
}

static
NTSTATUS
QcomBtnEnableBlock(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _In_ ULONG Index)
{
    PQCOMBTN_BLOCK Block = &Extension->Blocks[Index];
    UCHAR State;
    ULONG Key;
    NTSTATUS Status;

    Status = QcomSpmiWrite(&Block->Spmi, QCOM_BLOCK_ENABLE_CLEAR, Block->Bits);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiSetBits(&Block->Spmi, QCOM_BLOCK_INTERRUPT_EDGE, Block->Bits);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiSetBits(&Block->Spmi, QCOM_BLOCK_INTERRUPT_RISING, Block->Bits);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiSetBits(&Block->Spmi, QCOM_BLOCK_INTERRUPT_FALLING, Block->Bits);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiWrite(&Block->Spmi, QCOM_BLOCK_LATCHED_CLEAR, Block->Bits);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiRead(&Block->Spmi, QCOM_BLOCK_REALTIME_STATUS, &State, sizeof(State));
    if (!NT_SUCCESS(Status))
        return Status;

    /* A button already held down, as when it started the phone, counts from its next press */
    for (Key = 0; Key < Extension->KeyCount; ++Key)
    {
        if (Extension->Keys[Key].Block == Index)
            Extension->Keys[Key].Pressed = QcomBtnIsPressed(&Extension->Keys[Key], State);
    }
    QcomSpmiEnableInterrupt(&Block->Spmi);
    return QcomSpmiWrite(&Block->Spmi, QCOM_BLOCK_ENABLE_SET, Block->Bits);
}

static
VOID
QcomBtnDisableBlocks(
    _Inout_ PQCOMBTN_EXTENSION Extension)
{
    PQCOMBTN_BLOCK Block;
    ULONG Index;

    for (Index = 0; Index < Extension->BlockCount; ++Index)
    {
        Block = &Extension->Blocks[Index];
        if (!Block->Spmi.Write || !Block->Spmi.Read)
            continue;
        if (!NT_SUCCESS(QcomSpmiWrite(&Block->Spmi, QCOM_BLOCK_ENABLE_CLEAR, Block->Bits)))
            DPRINT1("qcombtn: block %lx not disabled\n", Block->Spmi.Number);
        QcomSpmiDisableInterrupt(&Block->Spmi);
    }
}

static
VOID
QcomBtnSendKey(
    _In_ PQCOMBTN_EXTENSION Extension,
    _In_ const QCOMBTN_KEY *Key)
{
    KEYBOARD_INPUT_DATA Input;
    ULONG Consumed = 0;

    ASSERT(KeGetCurrentIrql() == DISPATCH_LEVEL);
    ASSERT(Key->ScanCode);
    if (!Extension->Class.ClassService)
        return;
    RtlZeroMemory(&Input, sizeof(Input));
    Input.MakeCode = Key->ScanCode;
    Input.Flags = KEY_E0 | (Key->Pressed ? KEY_MAKE : KEY_BREAK);
    ((PSERVICE_CALLBACK_ROUTINE)Extension->Class.ClassService)(Extension->Class.ClassDeviceObject,
                                                               &Input, &Input + 1, &Consumed);
}

static
VOID
QcomBtnArmRepeat(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _In_ BOOLEAN First)
{
    LARGE_INTEGER DueTime;
    ULONG Delay = Extension->Typematic.Delay ? Extension->Typematic.Delay : QCOMBTN_REPEAT_DELAY;
    ULONG Rate = Extension->Typematic.Rate ? Extension->Typematic.Rate : QCOMBTN_REPEAT_RATE;

    DueTime.QuadPart = First ? -10000LL * Delay : -10000000LL / Rate;
    KeSetTimer(&Extension->RepeatTimer, DueTime, &Extension->RepeatDpc);
}

static
VOID
QcomBtnArmDebounce(
    _Inout_ PQCOMBTN_EXTENSION Extension)
{
    LARGE_INTEGER DueTime;

    DueTime.QuadPart = -10000LL * QCOMBTN_DEBOUNCE_MS;
    KeSetTimer(&Extension->DebounceTimer, DueTime, &Extension->DebounceDpc);
}

static
VOID
QcomBtnReportPower(
    _Inout_ PQCOMBTN_EXTENSION Extension)
{
    PIRP Irp;
    KIRQL OldIrql;

    KeAcquireSpinLock(&Extension->ButtonLock, &OldIrql);
    Irp = Extension->ButtonIrp;
    if (Irp && IoSetCancelRoutine(Irp, NULL))
    {
        Extension->ButtonIrp = NULL;
    }
    else
    {
        Irp = NULL;
        if (Extension->ButtonReady)
            Extension->ButtonEvents |= SYS_BUTTON_POWER;
    }
    KeReleaseSpinLock(&Extension->ButtonLock, OldIrql);
    if (Irp)
    {
        *(PULONG)Irp->AssociatedIrp.SystemBuffer = SYS_BUTTON_POWER;
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(ULONG);
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
}

static
NTSTATUS
QcomBtnSampleBlock(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _In_ ULONG Index,
    _Inout_ PBOOLEAN PowerPressed)
{
    PQCOMBTN_BLOCK Block = &Extension->Blocks[Index];
    PQCOMBTN_KEY Key;
    BOOLEAN Pressed;
    UCHAR State;
    NTSTATUS Status;

    Status = QcomSpmiRearmInterrupt(&Block->Spmi, Block->Bits);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = QcomSpmiRead(&Block->Spmi, QCOM_BLOCK_REALTIME_STATUS, &State, sizeof(State));
    if (!NT_SUCCESS(Status))
        return Status;

    for (Key = Extension->Keys; Key < Extension->Keys + Extension->KeyCount; ++Key)
    {
        if (Key->Block != Index)
            continue;
        Pressed = QcomBtnIsPressed(Key, State);
        if (Pressed == Key->Pressed)
            continue;
        Key->Pressed = Pressed;
        if (!Key->ScanCode)
        {
            *PowerPressed |= Pressed;
            continue;
        }
        QcomBtnSendKey(Extension, Key);
        if (Pressed)
        {
            Extension->RepeatKey = Key;
            QcomBtnArmRepeat(Extension, TRUE);
        }
        else if (Extension->RepeatKey == Key)
        {
            Extension->RepeatKey = NULL;
            KeCancelTimer(&Extension->RepeatTimer);
        }
    }
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
QcomBtnDebounceDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PQCOMBTN_EXTENSION Extension = DeferredContext;
    BOOLEAN PowerPressed = FALSE, Failed = FALSE;
    ULONG Index;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    KeAcquireSpinLockAtDpcLevel(&Extension->InputLock);
    for (Index = 0; Extension->Started && Index < Extension->BlockCount; ++Index)
    {
        Status = QcomBtnSampleBlock(Extension, Index, &PowerPressed);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("qcombtn: reading block %lx failed: %lx\n", Extension->Blocks[Index].Spmi.Number, Status);
            Failed = TRUE;
        }
    }
    if (!Failed)
        Extension->Failures = 0;
    else if (++Extension->Failures < QCOMBTN_MAX_FAILURES)
        QcomBtnArmDebounce(Extension);
    KeReleaseSpinLockFromDpcLevel(&Extension->InputLock);

    if (PowerPressed)
        QcomBtnReportPower(Extension);
}

static
VOID
NTAPI
QcomBtnRepeatDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    PQCOMBTN_EXTENSION Extension = DeferredContext;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    KeAcquireSpinLockAtDpcLevel(&Extension->InputLock);
    if (Extension->Started && Extension->RepeatKey)
    {
        ASSERT(Extension->RepeatKey->Pressed);
        QcomBtnSendKey(Extension, Extension->RepeatKey);
        QcomBtnArmRepeat(Extension, FALSE);
    }
    KeReleaseSpinLockFromDpcLevel(&Extension->InputLock);
}

static
VOID
NTAPI
QcomBtnInterruptDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID DeferredContext,
    _In_opt_ PVOID SystemArgument1,
    _In_opt_ PVOID SystemArgument2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    QcomBtnArmDebounce(DeferredContext);
}

/* A block that interrupted stays quiet until its buttons are read */
static
BOOLEAN
NTAPI
QcomBtnInterrupt(
    _In_ PKINTERRUPT Interrupt,
    _In_ PVOID ServiceContext)
{
    PQCOMBTN_EXTENSION Extension = ServiceContext;
    BOOLEAN Ours = FALSE;
    ULONG Index;

    UNREFERENCED_PARAMETER(Interrupt);

    for (Index = 0; Index < Extension->BlockCount; ++Index)
        Ours |= QcomSpmiTakeInterrupt(&Extension->Blocks[Index].Spmi);
    if (Ours)
        KeInsertQueueDpc(&Extension->InterruptDpc, NULL, NULL);
    return Ours;
}

static
NTSTATUS
QcomBtnConnect(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _In_opt_ PCM_RESOURCE_LIST Resources)
{
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    ULONG Index;

    ASSERT(!Extension->Interrupt);
    if (!Resources || !Resources->Count)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (Index = 0; Index < Resources->List[0].PartialResourceList.Count; ++Index)
    {
        Descriptor = &Resources->List[0].PartialResourceList.PartialDescriptors[Index];
        if (Descriptor->Type != CmResourceTypeInterrupt)
            continue;
        return IoConnectInterrupt(&Extension->Interrupt, QcomBtnInterrupt, Extension, NULL,
                                  Descriptor->u.Interrupt.Vector,
                                  (KIRQL)Descriptor->u.Interrupt.Level,
                                  (KIRQL)Descriptor->u.Interrupt.Level,
                                  (Descriptor->Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? Latched : LevelSensitive,
                                  Descriptor->ShareDisposition == CmResourceShareShared,
                                  Descriptor->u.Interrupt.Affinity, FALSE);
    }
    return STATUS_DEVICE_CONFIGURATION_ERROR;
}

static
VOID
QcomBtnStop(
    _Inout_ PQCOMBTN_EXTENSION Extension)
{
    PIRP Irp;
    KIRQL OldIrql;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    if (Extension->ButtonInterface.Buffer)
    {
        if (!NT_SUCCESS(IoSetDeviceInterfaceState(&Extension->ButtonInterface, FALSE)))
            DPRINT1("qcombtn: interface %wZ not disabled\n", &Extension->ButtonInterface);
        RtlFreeUnicodeString(&Extension->ButtonInterface);
        RtlZeroMemory(&Extension->ButtonInterface, sizeof(Extension->ButtonInterface));
    }

    KeAcquireSpinLock(&Extension->InputLock, &OldIrql);
    Extension->Started = FALSE;
    KeReleaseSpinLock(&Extension->InputLock, OldIrql);
    if (Extension->Interrupt)
    {
        IoDisconnectInterrupt(Extension->Interrupt);
        Extension->Interrupt = NULL;
    }
    /* The interrupt's DPC sets the timer, so it has to finish first */
    KeFlushQueuedDpcs();
    KeCancelTimer(&Extension->DebounceTimer);
    KeCancelTimer(&Extension->RepeatTimer);
    KeFlushQueuedDpcs();
    Extension->RepeatKey = NULL;
    QcomBtnDisableBlocks(Extension);
    QcomBtnUnmapBlocks(Extension);

    KeAcquireSpinLock(&Extension->ButtonLock, &OldIrql);
    Extension->ButtonReady = FALSE;
    Extension->ButtonEvents = 0;
    Irp = Extension->ButtonIrp;
    if (Irp && IoSetCancelRoutine(Irp, NULL))
        Extension->ButtonIrp = NULL;
    else
        Irp = NULL;
    KeReleaseSpinLock(&Extension->ButtonLock, OldIrql);
    if (Irp)
    {
        Irp->IoStatus.Status = STATUS_DELETE_PENDING;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
}

static
NTSTATUS
QcomBtnEnable(
    _Inout_ PQCOMBTN_EXTENSION Extension)
{
    ULONG Index;
    KIRQL OldIrql;
    NTSTATUS Status = STATUS_SUCCESS;

    KeAcquireSpinLock(&Extension->InputLock, &OldIrql);
    for (Index = 0; Index < Extension->BlockCount && NT_SUCCESS(Status); ++Index)
        Status = QcomBtnEnableBlock(Extension, Index);
    if (NT_SUCCESS(Status))
    {
        Extension->Failures = 0;
        Extension->Started = TRUE;
        /* Catches what changed before the interrupts were on */
        QcomBtnArmDebounce(Extension);
    }
    KeReleaseSpinLock(&Extension->InputLock, OldIrql);
    return Status;
}

static
BOOLEAN
QcomBtnHasPowerButton(
    _In_ const QCOMBTN_EXTENSION *Extension)
{
    ULONG Index;

    for (Index = 0; Index < Extension->KeyCount; ++Index)
    {
        if (!Extension->Keys[Index].ScanCode)
            return TRUE;
    }
    return FALSE;
}

static
NTSTATUS
QcomBtnStart(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _In_opt_ PCM_RESOURCE_LIST Resources)
{
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    ASSERT(!Extension->Started);
    ASSERT(!Extension->BlockCount);
    ASSERT(!Extension->KeyCount);

    Status = FdtDriverOpen(Extension->Pdo, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    QcomBtnFindPowerKeys(Extension, &Tree);
    QcomBtnFindPinKeys(Extension, &Tree);
    Status = Extension->KeyCount ? QcomBtnMapBlocks(Extension, &Tree) : STATUS_NOT_SUPPORTED;
    FdtDriverClose(&Tree);
    if (NT_SUCCESS(Status))
        Status = QcomBtnConnect(Extension, Resources);
    if (NT_SUCCESS(Status))
        Status = QcomBtnEnable(Extension);
    if (NT_SUCCESS(Status) && QcomBtnHasPowerButton(Extension))
    {
        Extension->ButtonReady = TRUE;
        Status = IoRegisterDeviceInterface(Extension->Pdo, &GUID_DEVICE_SYS_BUTTON, NULL, &Extension->ButtonInterface);
        if (NT_SUCCESS(Status))
            Status = IoSetDeviceInterfaceState(&Extension->ButtonInterface, TRUE);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcombtn: start failed: %lx\n", Status);
        QcomBtnStop(Extension);
        return Status;
    }
    DPRINT1("qcombtn: ready, %lu buttons\n", Extension->KeyCount);
    return STATUS_SUCCESS;
}

static
NTSTATUS
QcomBtnComplete(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information)
{
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
VOID
NTAPI
QcomBtnCancel(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCOMBTN_EXTENSION Extension = DeviceObject->DeviceExtension;
    KIRQL OldIrql;

    IoReleaseCancelSpinLock(Irp->CancelIrql);
    KeAcquireSpinLock(&Extension->ButtonLock, &OldIrql);
    if (Extension->ButtonIrp == Irp)
        Extension->ButtonIrp = NULL;
    KeReleaseSpinLock(&Extension->ButtonLock, OldIrql);
    QcomBtnComplete(Irp, STATUS_CANCELLED, 0);
}

static
NTSTATUS
QcomBtnWaitForPower(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _Inout_ PIRP Irp)
{
    ULONG Events;
    KIRQL OldIrql;
    NTSTATUS Status;

    KeAcquireSpinLock(&Extension->ButtonLock, &OldIrql);
    if (!Extension->ButtonReady)
    {
        Status = STATUS_DEVICE_NOT_READY;
    }
    else if (Extension->ButtonEvents)
    {
        Events = Extension->ButtonEvents;
        Extension->ButtonEvents = 0;
        KeReleaseSpinLock(&Extension->ButtonLock, OldIrql);
        *(PULONG)Irp->AssociatedIrp.SystemBuffer = Events;
        return QcomBtnComplete(Irp, STATUS_SUCCESS, sizeof(ULONG));
    }
    else if (Extension->ButtonIrp)
    {
        Status = STATUS_DEVICE_BUSY;
    }
    else
    {
        IoMarkIrpPending(Irp);
        IoSetCancelRoutine(Irp, QcomBtnCancel);
        if (!Irp->Cancel || !IoSetCancelRoutine(Irp, NULL))
        {
            Extension->ButtonIrp = Irp;
            KeReleaseSpinLock(&Extension->ButtonLock, OldIrql);
            return STATUS_PENDING;
        }
        KeReleaseSpinLock(&Extension->ButtonLock, OldIrql);
        QcomBtnComplete(Irp, STATUS_CANCELLED, 0);
        return STATUS_PENDING;
    }
    KeReleaseSpinLock(&Extension->ButtonLock, OldIrql);
    return QcomBtnComplete(Irp, Status, 0);
}

static
NTSTATUS
NTAPI
QcomBtnDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCOMBTN_EXTENSION Extension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG Code = Stack->Parameters.DeviceIoControl.IoControlCode;

    if (Code != IOCTL_GET_SYS_BUTTON_CAPS && Code != IOCTL_GET_SYS_BUTTON_EVENT)
    {
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(Extension->LowerDevice, Irp);
    }
    if (Stack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(ULONG))
        return QcomBtnComplete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
    if (Code == IOCTL_GET_SYS_BUTTON_EVENT)
        return QcomBtnWaitForPower(Extension, Irp);
    if (!Extension->ButtonReady)
        return QcomBtnComplete(Irp, STATUS_DEVICE_NOT_READY, 0);
    *(PULONG)Irp->AssociatedIrp.SystemBuffer = SYS_BUTTON_POWER;
    return QcomBtnComplete(Irp, STATUS_SUCCESS, sizeof(ULONG));
}

static
VOID
QcomBtnSetClass(
    _Inout_ PQCOMBTN_EXTENSION Extension,
    _In_opt_ const CONNECT_DATA *Class)
{
    KIRQL OldIrql;

    KeAcquireSpinLock(&Extension->InputLock, &OldIrql);
    if (Class)
        Extension->Class = *Class;
    else
        RtlZeroMemory(&Extension->Class, sizeof(Extension->Class));
    KeReleaseSpinLock(&Extension->InputLock, OldIrql);
}

static
NTSTATUS
QcomBtnReturn(
    _Inout_ PIRP Irp,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    if (IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.OutputBufferLength < Length)
        return QcomBtnComplete(Irp, STATUS_BUFFER_TOO_SMALL, 0);
    RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, Data, Length);
    return QcomBtnComplete(Irp, STATUS_SUCCESS, Length);
}

static
NTSTATUS
QcomBtnAccept(
    _Inout_ PIRP Irp,
    _Out_writes_bytes_(Length) PVOID Data,
    _In_ ULONG Length)
{
    if (IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.InputBufferLength < Length)
        return QcomBtnComplete(Irp, STATUS_INVALID_PARAMETER, 0);
    RtlCopyMemory(Data, Irp->AssociatedIrp.SystemBuffer, Length);
    return QcomBtnComplete(Irp, STATUS_SUCCESS, 0);
}

static
NTSTATUS
QcomBtnQueryAttributes(
    _Inout_ PIRP Irp)
{
    KEYBOARD_ATTRIBUTES Attributes;

    RtlZeroMemory(&Attributes, sizeof(Attributes));
    Attributes.KeyboardIdentifier.Type = 4;
    Attributes.KeyboardMode = 1;
    Attributes.NumberOfFunctionKeys = 12;
    Attributes.NumberOfIndicators = 3;
    Attributes.NumberOfKeysTotal = 101;
    Attributes.InputDataQueueLength = 100;
    Attributes.KeyRepeatMinimum.Rate = 2;
    Attributes.KeyRepeatMinimum.Delay = 250;
    Attributes.KeyRepeatMaximum.Rate = 30;
    Attributes.KeyRepeatMaximum.Delay = 1000;
    return QcomBtnReturn(Irp, &Attributes, sizeof(Attributes));
}

static
NTSTATUS
NTAPI
QcomBtnInternalDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCOMBTN_EXTENSION Extension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);

    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_INTERNAL_KEYBOARD_CONNECT:
            if (Stack->Parameters.DeviceIoControl.InputBufferLength < sizeof(CONNECT_DATA))
                return QcomBtnComplete(Irp, STATUS_INVALID_PARAMETER, 0);
            if (Extension->Class.ClassService)
                return QcomBtnComplete(Irp, STATUS_SHARING_VIOLATION, 0);
            QcomBtnSetClass(Extension, Stack->Parameters.DeviceIoControl.Type3InputBuffer);
            return QcomBtnComplete(Irp, STATUS_SUCCESS, 0);

        case IOCTL_INTERNAL_KEYBOARD_DISCONNECT:
            QcomBtnSetClass(Extension, NULL);
            return QcomBtnComplete(Irp, STATUS_SUCCESS, 0);

        case IOCTL_KEYBOARD_QUERY_ATTRIBUTES:
            return QcomBtnQueryAttributes(Irp);

        case IOCTL_KEYBOARD_QUERY_INDICATORS:
            return QcomBtnReturn(Irp, &Extension->Indicators, sizeof(Extension->Indicators));

        case IOCTL_KEYBOARD_SET_INDICATORS:
            return QcomBtnAccept(Irp, &Extension->Indicators, sizeof(Extension->Indicators));

        case IOCTL_KEYBOARD_QUERY_TYPEMATIC:
            return QcomBtnReturn(Irp, &Extension->Typematic, sizeof(Extension->Typematic));

        case IOCTL_KEYBOARD_SET_TYPEMATIC:
            return QcomBtnAccept(Irp, &Extension->Typematic, sizeof(Extension->Typematic));

        default:
            return QcomBtnComplete(Irp, STATUS_NOT_SUPPORTED, 0);
    }
}

static
NTSTATUS
NTAPI
QcomBtnPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCOMBTN_EXTENSION Extension = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PDEVICE_OBJECT LowerDevice = Extension->LowerDevice;
    NTSTATUS Status;

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = IoForwardIrpSynchronously(LowerDevice, Irp) ? Irp->IoStatus.Status : STATUS_UNSUCCESSFUL;
            if (NT_SUCCESS(Status))
                Status = QcomBtnStart(Extension, Stack->Parameters.StartDevice.AllocatedResourcesTranslated);
            return QcomBtnComplete(Irp, Status, Irp->IoStatus.Information);

        case IRP_MN_STOP_DEVICE:
        case IRP_MN_SURPRISE_REMOVAL:
            QcomBtnStop(Extension);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            QcomBtnStop(Extension);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(LowerDevice, Irp);
            IoDetachDevice(LowerDevice);
            IoDeleteDevice(DeviceObject);
            return Status;

        default:
            break;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
QcomBtnPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCOMBTN_EXTENSION Extension = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Extension->LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
QcomBtnSystemControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PQCOMBTN_EXTENSION Extension = DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Extension->LowerDevice, Irp);
}

static
NTSTATUS
NTAPI
QcomBtnCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    return QcomBtnComplete(Irp, STATUS_SUCCESS, 0);
}

static
NTSTATUS
NTAPI
QcomBtnAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT PhysicalDeviceObject)
{
    PQCOMBTN_EXTENSION Extension;
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status;

    Status = IoCreateDevice(DriverObject, sizeof(*Extension), NULL, FILE_DEVICE_KEYBOARD, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &DeviceObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Extension = DeviceObject->DeviceExtension;
    RtlZeroMemory(Extension, sizeof(*Extension));
    Extension->Pdo = PhysicalDeviceObject;
    Extension->Typematic.Rate = QCOMBTN_REPEAT_RATE;
    Extension->Typematic.Delay = QCOMBTN_REPEAT_DELAY;
    KeInitializeSpinLock(&Extension->InputLock);
    KeInitializeSpinLock(&Extension->ButtonLock);
    KeInitializeDpc(&Extension->InterruptDpc, QcomBtnInterruptDpc, Extension);
    KeInitializeTimer(&Extension->DebounceTimer);
    KeInitializeDpc(&Extension->DebounceDpc, QcomBtnDebounceDpc, Extension);
    KeInitializeTimer(&Extension->RepeatTimer);
    KeInitializeDpc(&Extension->RepeatDpc, QcomBtnRepeatDpc, Extension);

    Extension->LowerDevice = IoAttachDeviceToDeviceStack(DeviceObject, PhysicalDeviceObject);
    if (!Extension->LowerDevice)
    {
        IoDeleteDevice(DeviceObject);
        return STATUS_NO_SUCH_DEVICE;
    }
    DeviceObject->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    DeviceObject->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
QcomBtnUnload(
    _In_ PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    UNREFERENCED_PARAMETER(RegistryPath);

    DriverObject->DriverExtension->AddDevice = QcomBtnAddDevice;
    DriverObject->DriverUnload = QcomBtnUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = QcomBtnCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = QcomBtnCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = QcomBtnCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = QcomBtnDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = QcomBtnInternalDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = QcomBtnPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = QcomBtnPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL] = QcomBtnSystemControl;
    return STATUS_SUCCESS;
}
