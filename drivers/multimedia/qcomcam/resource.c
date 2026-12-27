/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Registers, interrupts and supplies from the device tree
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"

/* Entries of the camera node, from its binding */
#define NODE_RECEIVER(n)            (0 + (n))
#define NODE_PHY(n)                 (3 + (n))
#define NODE_WRITER(n)              (6 + (n))
#define NODE_CLOCK_CAMERA           0
#define NODE_CLOCK_GLOBAL           11

/* Each pin has a page in the west part of the pin controller */
#define CAM_PINS_OFFSET             0x100000
#define PIN_SPACING                 0x1000

/* General purpose pins of the power chips */
#define SUPPLY_TYPE                 0x04
#define SUPPLY_TYPE_PIN             0x10
#define SUPPLY_MODE                 0x40
#define SUPPLY_MODE_OUTPUT          1
#define SUPPLY_VOLTAGE              0x41
#define SUPPLY_PULL                 0x42
#define SUPPLY_PULL_NONE            5
#define SUPPLY_LEVEL                0x44
#define SUPPLY_LEVEL_HIGH           0x80
#define SUPPLY_DRIVE                0x45
#define SUPPLY_DRIVE_LOW            1
#define SUPPLY_ENABLE               0x46
#define SUPPLY_ENABLE_ON            0x80
#define SUPPLY_RAMP_MICROSECONDS    300

/* TODO: read the wiring from the nodes of the sensors when other boards need this driver */
static const USHORT CamSupplyBlocks[CamSupplyCount] =
{
    QCOM_SPMI_BLOCK_NUMBER(0, 0xcc00), QCOM_SPMI_BLOCK_NUMBER(2, 0xc200),
    QCOM_SPMI_BLOCK_NUMBER(2, 0xc300), QCOM_SPMI_BLOCK_NUMBER(2, 0xc100)
};

VOID
CamDelay(
    _In_ ULONG Milliseconds)
{
    LARGE_INTEGER Interval;

    ASSERT(KeGetCurrentIrql() <= APC_LEVEL);
    Interval.QuadPart = -10000LL * Milliseconds;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

NTSTATUS
CamSwitchSupply(
    _In_ PCAM_HARDWARE Hardware,
    _In_ CAM_SUPPLY Supply,
    _In_ BOOLEAN On)
{
    PCAM_DEVICE Device = Hardware->Owner;
    const QCOM_SPMI_BLOCK *Block = &Device->Supplies[Supply];
    NTSTATUS Status = STATUS_SUCCESS;

    ASSERT(Supply < CamSupplyCount);
    if (On)
    {
        Status = QcomSpmiWrite(Block, SUPPLY_VOLTAGE, 0);
        if (NT_SUCCESS(Status))
            Status = QcomSpmiWrite(Block, SUPPLY_PULL, SUPPLY_PULL_NONE);
        if (NT_SUCCESS(Status))
            Status = QcomSpmiWrite(Block, SUPPLY_DRIVE, SUPPLY_DRIVE_LOW);
        if (NT_SUCCESS(Status))
            Status = QcomSpmiWrite(Block, SUPPLY_MODE, SUPPLY_MODE_OUTPUT);
    }
    if (NT_SUCCESS(Status))
        Status = QcomSpmiWrite(Block, SUPPLY_LEVEL, On ? SUPPLY_LEVEL_HIGH : 0);
    if (NT_SUCCESS(Status))
        Status = QcomSpmiWrite(Block, SUPPLY_ENABLE, SUPPLY_ENABLE_ON);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomcam: supply %d was not switched: %lx\n", Supply, Status);
    KeStallExecutionProcessor(SUPPLY_RAMP_MICROSECONDS);
    return Status;
}

static
PUCHAR
CamMap(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _In_ ULONG Index,
    _In_ ULONG Offset,
    _In_ ULONG Span,
    _Inout_ PNTSTATUS Status)
{
    PHYSICAL_ADDRESS Address;
    PUCHAR Registers = NULL;
    ULONG64 Base, Size;

    if (!NT_SUCCESS(*Status))
        return NULL;
    if (Node == FDT_NO_NODE || Index == MAXULONG || !FdtDriverReadReg(Tree, Node, Index, &Base, &Size) || Size < Span || Offset > Size - Span)
    {
        *Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        return NULL;
    }
    Address.QuadPart = (LONGLONG)(Base + Offset);
    Registers = MmMapIoSpace(Address, Span, MmNonCached);
    if (!Registers)
        *Status = STATUS_INSUFFICIENT_RESOURCES;
    return Registers;
}

static
VOID
CamUnmap(
    _Inout_ PUCHAR *Registers,
    _In_ ULONG Span)
{
    if (*Registers)
        MmUnmapIoSpace(*Registers, Span);
    *Registers = NULL;
}

static
ULONG
CamFindClocks(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Entry)
{
    const VOID *Value;
    ULONG64 Phandle;
    ULONG Length;

    /* Two cells each: the controller and the clock */
    Value = FdtGetProperty(&Tree->Fdt, Tree->Node, "clocks", &Length);
    if (!Value || !FdtReadCells(Value, Length, Entry * 2, 1, &Phandle))
        return FDT_NO_NODE;
    return FdtDriverFindPhandle(Tree, (ULONG)Phandle);
}

static
VOID
CamFindLines(
    _Inout_ PCAM_DEVICE Device,
    _In_opt_ PCM_RESOURCE_LIST Resources)
{
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    ULONG Index, Line = 0;

    for (Index = 0; Resources && Resources->Count && Index < Resources->List[0].PartialResourceList.Count; ++Index)
    {
        Descriptor = &Resources->List[0].PartialResourceList.PartialDescriptors[Index];
        if (Descriptor->Type != CmResourceTypeInterrupt)
            continue;
        if (Line >= NODE_WRITER(0) && Line < NODE_WRITER(CAM_COUNT))
            Device->Cameras[Line - NODE_WRITER(0)].Line = *Descriptor;
        ++Line;
    }
}

static
NTSTATUS
CamMapSupplies(
    _Inout_ PCAM_DEVICE Device)
{
    QCOM_SPMI_ARBITER Arbiter = { 0 };
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status;
    ULONG Index;
    UCHAR Type;

    Status = FdtDriverOpenByCompatible("qcom,spmi-pmic-arb", &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = QcomSpmiOpen(&Tree, Tree.Node, &Arbiter);
    for (Index = 0; NT_SUCCESS(Status) && Index < CamSupplyCount; ++Index)
    {
        Status = QcomSpmiMapBlock(&Arbiter, CamSupplyBlocks[Index], &Device->Supplies[Index]);
        if (NT_SUCCESS(Status))
            Status = QcomSpmiRead(&Device->Supplies[Index], SUPPLY_TYPE, &Type, sizeof(Type));
        if (NT_SUCCESS(Status) && Type != SUPPLY_TYPE_PIN)
            Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    QcomSpmiClose(&Arbiter);
    FdtDriverClose(&Tree);
    return Status;
}

static
NTSTATUS
CamMapPins(
    _Inout_ PCAM_HARDWARE Hardware)
{
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status;
    ULONG Index;

    Status = FdtDriverOpenByCompatible("qcom,sdm670-tlmm", &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    /* The chip has one range here, and the west part of it is at 1 MB */
    for (Index = 0; Index < CAM_PIN_COUNT; ++Index)
        Hardware->Pins[Index] = CamMap(&Tree, Tree.Node, 0, CAM_PINS_OFFSET + CamPinNumbers[Index] * PIN_SPACING, CAM_PIN_SPAN, &Status);
    FdtDriverClose(&Tree);
    return Status;
}

static
BOOLEAN
CamIsKnownBoard(
    _In_ PFDT_DRIVER_TREE Tree)
{
    static const CHAR Board[] = "google,sargo";
    const CHAR *Compatible;
    ULONG Length;

    Compatible = FdtGetProperty(&Tree->Fdt, FdtRootNode(&Tree->Fdt), "compatible", &Length);
    return Compatible && Length >= sizeof(Board) && RtlEqualMemory(Compatible, Board, sizeof(Board));
}

NTSTATUS
CamMapHardware(
    _Inout_ PCAM_DEVICE Device,
    _In_opt_ PCM_RESOURCE_LIST Resources)
{
    PCAM_HARDWARE Hardware = &Device->Hardware;
    FDT_DRIVER_TREE Tree, Bus;
    NTSTATUS Status;
    ULONG Index;

    PAGED_CODE();
    ASSERT(!Device->Mapped);
    Status = FdtDriverOpen(Device->KsDevice->PhysicalDeviceObject, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Device->Mapped = TRUE;
    Hardware->Owner = Device;
    if (!CamIsKnownBoard(&Tree))
    {
        DPRINT1("qcomcam: the wiring of the cameras of this board is not known\n");
        Status = STATUS_NOT_SUPPORTED;
    }
    Hardware->Clocks = CamMap(&Tree, CamFindClocks(&Tree, NODE_CLOCK_CAMERA), 0, 0, CAM_CLOCKS_SPAN, &Status);
    Hardware->GlobalClocks = CamMap(&Tree, CamFindClocks(&Tree, NODE_CLOCK_GLOBAL), 0, CAM_GLOBAL_CLOCKS_OFFSET, CAM_GLOBAL_CLOCKS_SPAN, &Status);
    for (Index = 0; Index < CAM_COUNT; ++Index)
    {
        PCAM_UNIT Unit = &Hardware->Units[Index];

        Unit->Index = Index;
        Unit->Sensor = &CamSensors[Index];
        Unit->Phy = CamMap(&Tree, Tree.Node, NODE_PHY(Index), 0, CAM_PHY_SPAN, &Status);
        Unit->Receiver = CamMap(&Tree, Tree.Node, NODE_RECEIVER(Index), 0, CAM_RECEIVER_SPAN, &Status);
        Unit->Writer = CamMap(&Tree, Tree.Node, NODE_WRITER(Index), 0, CAM_WRITER_SPAN, &Status);
    }
    if (NT_SUCCESS(Status))
        Status = FdtDriverPassStreams(&Tree, Tree.Node);
    FdtDriverClose(&Tree);

    if (NT_SUCCESS(Status))
        Status = FdtDriverOpenByCompatible("qcom,sdm670-cci", &Bus);
    if (NT_SUCCESS(Status))
    {
        Hardware->Bus = CamMap(&Bus, Bus.Node, 0, 0, CAM_BUS_SPAN, &Status);
        FdtDriverClose(&Bus);
    }
    if (NT_SUCCESS(Status))
        Status = CamMapPins(Hardware);
    if (NT_SUCCESS(Status))
        Status = CamMapSupplies(Device);
    CamFindLines(Device, Resources);
    if (!NT_SUCCESS(Status))
        CamUnmapHardware(Device);
    return Status;
}

VOID
CamUnmapHardware(
    _Inout_ PCAM_DEVICE Device)
{
    PCAM_HARDWARE Hardware = &Device->Hardware;
    ULONG Index;

    PAGED_CODE();
    if (!Device->Mapped)
        return;
    ASSERT(Hardware->Users == 0);
    for (Index = 0; Index < CamSupplyCount; ++Index)
        QcomSpmiUnmapBlock(&Device->Supplies[Index]);
    for (Index = 0; Index < CAM_PIN_COUNT; ++Index)
        CamUnmap(&Hardware->Pins[Index], CAM_PIN_SPAN);
    for (Index = 0; Index < CAM_COUNT; ++Index)
    {
        ASSERT(!Hardware->Units[Index].Powered);
        CamUnmap(&Hardware->Units[Index].Phy, CAM_PHY_SPAN);
        CamUnmap(&Hardware->Units[Index].Receiver, CAM_RECEIVER_SPAN);
        CamUnmap(&Hardware->Units[Index].Writer, CAM_WRITER_SPAN);
    }
    CamUnmap(&Hardware->Bus, CAM_BUS_SPAN);
    CamUnmap(&Hardware->GlobalClocks, CAM_GLOBAL_CLOCKS_SPAN);
    CamUnmap(&Hardware->Clocks, CAM_CLOCKS_SPAN);
    Device->Mapped = FALSE;
}
