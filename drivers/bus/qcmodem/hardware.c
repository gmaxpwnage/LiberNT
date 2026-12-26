/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds the modem and what belongs to it in the device tree
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_CORE_SPAN               0x408
#define QCM_STATUS_SPAN             0x48
#define QCM_ALTERNATE_RESET         0x44
#define QCM_RESTART_OFFSET          0x10000
#define QCM_POWER_SYNC_OFFSET       0x100
#define QCM_CLOCKS_SPAN             0x8b000
#define QCM_REQUESTS_INDEX          2
#define QCM_REQUESTS_SPAN           0x10000
#define QCM_MAILBOX_SPAN            0x400
#define QCM_DOORBELL_OFFSET         0xc
#define QCM_LOCK_SPACING            0x1000
#define QCM_FIRMWARE_LIMIT          0x10000000
#define QCM_AREA_SIZE               0x200000
#define QCM_MODEM_PROCESSOR         1
#define QCM_INTERRUPT_CELLS         4

NTSYSAPI
BOOLEAN
NTAPI
HalArm64TranslateDeviceTreeInterrupt(
    _In_reads_bytes_(CompatibleLength) const CHAR *Compatible,
    _In_ ULONG CompatibleLength,
    _In_reads_(CellCount) const ULONG *Cells,
    _In_ ULONG CellCount,
    _Out_ PULONG Gsi,
    _Out_ PBOOLEAN EdgeTriggered);

static
PVOID
QcmMap(
    _In_ ULONG64 Physical,
    _In_ ULONG Size)
{
    PHYSICAL_ADDRESS Address;

    Address.QuadPart = (LONGLONG)Physical;
    return MmMapIoSpace(Address, Size, MmNonCached);
}

static
VOID
QcmUnmap(
    _In_opt_ volatile VOID *Address,
    _In_ ULONG Size)
{
    if (Address)
        MmUnmapIoSpace((PVOID)Address, Size);
}

static
ULONG
QcmFindReferenced(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _In_z_ PCSTR Property,
    _In_ ULONG Cell)
{
    const VOID *Value;
    ULONG64 Phandle;
    ULONG Length;

    if (Node == FDT_NO_NODE)
        return FDT_NO_NODE;
    Value = FdtGetProperty(&Tree->Fdt, Node, Property, &Length);
    if (!Value || !FdtReadCells(Value, Length, Cell, 1, &Phandle))
        return FDT_NO_NODE;
    return FdtDriverFindPhandle(Tree, (ULONG)Phandle);
}

static
ULONG
QcmFindNamedChild(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _In_z_ PCSTR Name)
{
    ULONG Child, Length;
    const CHAR *Found;

    for (Child = FdtFirstChild(&Tree->Fdt, Node); Child != FDT_NO_NODE; Child = FdtNextSibling(&Tree->Fdt, Child))
    {
        Found = FdtNodeName(&Tree->Fdt, Child, &Length);
        if (Found && Length == strlen(Name) && RtlEqualMemory(Found, Name, Length))
            break;
    }
    return Child;
}

/* The channel block that carries the signals between this processor and the modem */
static
ULONG
QcmFindSignals(
    _In_ PFDT_DRIVER_TREE Tree)
{
    ULONG Child, Length, Processor;
    const VOID *Compatible;

    for (Child = FdtFirstChild(&Tree->Fdt, FdtRootNode(&Tree->Fdt)); Child != FDT_NO_NODE; Child = FdtNextSibling(&Tree->Fdt, Child))
    {
        Compatible = FdtGetProperty(&Tree->Fdt, Child, "compatible", &Length);
        if (Compatible && FdtStringListContains(Compatible, Length, "qcom,smp2p") &&
            FdtReadU32(&Tree->Fdt, Child, "qcom,remote-pid", &Processor) && Processor == QCM_MODEM_PROCESSOR)
        {
            break;
        }
    }
    return Child;
}

/* Maps a part of a register block. Sets *Status and returns NULL when it is not there. */
static
PVOID
QcmMapRegisters(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _In_ ULONG Index,
    _In_ ULONG Offset,
    _In_ ULONG Span,
    _Inout_ NTSTATUS *Status)
{
    ULONG64 Physical, Size;
    PVOID Address;

    if (!NT_SUCCESS(*Status))
        return NULL;
    if (Node == FDT_NO_NODE || !FdtDriverReadReg(Tree, Node, Index, &Physical, &Size) || Size < Offset || Size - Offset < Span)
    {
        *Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        return NULL;
    }
    Address = QcmMap(Physical + Offset, Span);
    if (!Address)
        *Status = STATUS_INSUFFICIENT_RESOURCES;
    return Address;
}

static
NTSTATUS
QcmFindMemory(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _In_ BOOLEAN Map,
    _Out_ PQCM_MEMORY Memory)
{
    ULONG Region = QcmFindReferenced(Tree, Node, "memory-region", 0);
    ULONG64 Physical, Size;

    if (Region == FDT_NO_NODE || !FdtDriverReadReg(Tree, Region, 0, &Physical, &Size) || !Size || Size > QCM_FIRMWARE_LIMIT ||
        ((Physical | Size) & (PAGE_SIZE - 1)) || Physical + Size > 0x100000000ULL)
    {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    Memory->Physical = Physical;
    Memory->Size = (ULONG)Size;
    if (!Map)
        return STATUS_SUCCESS;
    Memory->Address = QcmMap(Physical, Memory->Size);
    return Memory->Address ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static
BOOLEAN
QcmFindInterrupt(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _Out_ PULONG Line,
    _Out_ PBOOLEAN Edge)
{
    ULONG Up, Controller, Phandle, Length, CompatibleLength, CellCount, Index, Cells[QCM_INTERRUPT_CELLS];
    const UCHAR *Interrupts;
    const CHAR *Compatible;

    if (Node == FDT_NO_NODE)
        return FALSE;
    for (Up = Node; !FdtReadU32(&Tree->Fdt, Up, "interrupt-parent", &Phandle);)
    {
        Up = (Up == FdtRootNode(&Tree->Fdt)) ? FDT_NO_NODE : FdtDriverFindParentNode(Tree, Up);
        if (Up == FDT_NO_NODE)
            return FALSE;
    }
    Controller = FdtDriverFindPhandle(Tree, Phandle);
    Interrupts = FdtGetProperty(&Tree->Fdt, Node, "interrupts", &Length);
    if (Controller == FDT_NO_NODE || !Interrupts || !FdtReadU32(&Tree->Fdt, Controller, "#interrupt-cells", &CellCount) ||
        !CellCount || CellCount > RTL_NUMBER_OF(Cells) || Length < CellCount * sizeof(ULONG))
    {
        return FALSE;
    }
    Compatible = FdtGetProperty(&Tree->Fdt, Controller, "compatible", &CompatibleLength);
    if (!Compatible)
        return FALSE;
    for (Index = 0; Index < CellCount; ++Index)
        Cells[Index] = FdtReadBigEndian32(Interrupts + Index * sizeof(ULONG));
    return HalArm64TranslateDeviceTreeInterrupt(Compatible, CompatibleLength, Cells, CellCount, Line, Edge);
}

/* Shared memory of all processors, and the lock of its item list */
static
NTSTATUS
QcmFindSharedMemory(
    _Inout_ PQCM_LINK Link)
{
    FDT_DRIVER_TREE Tree;
    ULONG64 Physical, Size = 0, Number = 0;
    const VOID *Locks;
    NTSTATUS Status;
    ULONG Length;

    Status = FdtDriverOpenByCompatible("qcom,smem", &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Locks = FdtGetProperty(&Tree.Fdt, Tree.Node, "hwlocks", &Length);
    if (!Locks || !FdtReadCells(Locks, Length, 1, 1, &Number) || Number > 0xff ||
        !FdtDriverReadReg(&Tree, Tree.Node, 0, &Physical, &Size) || Size < 2 * PAGE_SIZE || Size > QCM_FIRMWARE_LIMIT)
    {
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    Link->Lock = QcmMapRegisters(&Tree, QcmFindReferenced(&Tree, Tree.Node, "hwlocks", 0), 0, (ULONG)Number * QCM_LOCK_SPACING, sizeof(ULONG), &Status);
    if (NT_SUCCESS(Status))
    {
        /* Never cached: reading ahead into the part of another processor stops the system */
        Link->SharedMemory = QcmMap(Physical, (ULONG)Size);
        Link->SharedMemorySize = (ULONG)Size;
        if (!Link->SharedMemory)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    FdtDriverClose(&Tree);
    return Status;
}

/* The radio has its own node, but its firmware gets its memory through the modem */
static
NTSTATUS
QcmFindWifiMemory(
    _Inout_ PQCM_LINK Link)
{
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status = FdtDriverOpenByCompatible("qcom,wcn3990-wifi", &Tree);

    if (!NT_SUCCESS(Status))
        return Status;
    Status = QcmFindMemory(&Tree, Tree.Node, FALSE, &Link->WifiMemory);
    FdtDriverClose(&Tree);
    return Status;
}

static
BOOLEAN
QcmIsGooglePhone(
    _In_ PFDT_DRIVER_TREE Tree)
{
    static const CHAR Vendor[] = "google,";
    const CHAR *Compatible;
    ULONG Length;

    Compatible = FdtGetProperty(&Tree->Fdt, FdtRootNode(&Tree->Fdt), "compatible", &Length);
    return Compatible && Length >= sizeof(Vendor) && RtlEqualMemory(Compatible, Vendor, sizeof(Vendor) - 1);
}

static
PVOID
QcmAllocateShared(
    _In_ ULONG Size,
    _Out_ PULONG64 Physical)
{
    PHYSICAL_ADDRESS Lowest = { 0 }, Highest, Boundary = { 0 };
    PVOID Address;

    Highest.QuadPart = MAXULONG;
    Address = MmAllocateContiguousMemorySpecifyCache(Size, Lowest, Highest, Boundary, MmWriteCombined);
    *Physical = Address ? (ULONG64)MmGetPhysicalAddress(Address).QuadPart : 0;
    return Address;
}

NTSTATUS
QcmFindHardware(
    _Inout_ PQCM_DEVICE Device)
{
    PQCM_LINK Link = &Device->Link;
    PQCM_HARDWARE Hardware = &Link->Hardware;
    FDT_DRIVER_TREE Tree;
    ULONG Modem, Channels, Requests;
    NTSTATUS Status;

    Status = FdtDriverOpen(Device->Pdo, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Modem = Tree.Node;
    Link->Google = QcmIsGooglePhone(&Tree);
    Channels = QcmFindNamedChild(&Tree, Modem, "glink-edge");
    /* The power domains are a child of the block that takes the requests */
    Requests = QcmFindReferenced(&Tree, Modem, "power-domains", 0);
    if (Requests != FDT_NO_NODE)
        Requests = FdtDriverFindParentNode(&Tree, Requests);

    Hardware->Core = QcmMapRegisters(&Tree, Modem, 0, 0, QCM_CORE_SPAN, &Status);
    Hardware->Status = QcmMapRegisters(&Tree, Modem, 1, 0, QCM_STATUS_SPAN, &Status);
    Hardware->AlternateReset = Hardware->Status ? Hardware->Status + QCM_ALTERNATE_RESET : NULL;
    Hardware->Clocks = QcmMapRegisters(&Tree, QcmFindReferenced(&Tree, Modem, "clocks", 0), 0, 0, QCM_CLOCKS_SPAN, &Status);
    Hardware->Restart = QcmMapRegisters(&Tree, QcmFindReferenced(&Tree, Modem, "resets", 0), 0, QCM_RESTART_OFFSET, sizeof(ULONG), &Status);
    Hardware->PowerSync = QcmMapRegisters(&Tree, QcmFindReferenced(&Tree, Modem, "resets", 2), 0, QCM_POWER_SYNC_OFFSET, sizeof(ULONG), &Status);
    Hardware->PowerRequests = QcmMapRegisters(&Tree, Requests, QCM_REQUESTS_INDEX, 0, QCM_REQUESTS_SPAN, &Status);
    Hardware->PowerMailbox = QcmMapRegisters(&Tree, QcmFindReferenced(&Tree, Modem, "qcom,qmp", 0), 0, 0, QCM_MAILBOX_SPAN, &Status);
    Link->Doorbell = QcmMapRegisters(&Tree, QcmFindReferenced(&Tree, Channels, "mboxes", 0), 0, QCM_DOORBELL_OFFSET, sizeof(ULONG), &Status);
    if (NT_SUCCESS(Status))
        Status = QcmFindMemory(&Tree, QcmFindNamedChild(&Tree, Modem, "mba"), TRUE, &Link->BootMemory);
    if (NT_SUCCESS(Status))
        Status = QcmFindMemory(&Tree, QcmFindNamedChild(&Tree, Modem, "mpss"), TRUE, &Link->FirmwareMemory);
    if (NT_SUCCESS(Status) &&
        (!QcmFindInterrupt(&Tree, Channels, &Device->InterruptLine[0], &Device->InterruptEdge[0]) ||
         !QcmFindInterrupt(&Tree, QcmFindSignals(&Tree), &Device->InterruptLine[1], &Device->InterruptEdge[1])))
    {
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    FdtDriverClose(&Tree);

    if (NT_SUCCESS(Status))
        Status = QcmFindSharedMemory(Link);
    if (NT_SUCCESS(Status))
        Status = QcmFindWifiMemory(Link);
    if (!NT_SUCCESS(Status))
        return Status;

    Link->Exchange.Size = PAGE_SIZE;
    Link->Exchange.Address = QcmAllocateShared(PAGE_SIZE, &Link->Exchange.Physical);
    Link->AreaSize = QCM_AREA_SIZE;
    Link->Area = QcmAllocateShared(QCM_AREA_SIZE, &Link->AreaPhysical);
    if (!Link->Exchange.Address || !Link->Area)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Link->Area, QCM_AREA_SIZE);
    return STATUS_SUCCESS;
}

/* The modem's own memory stops the system when this processor touches it */
VOID
QcmUnmapFirmware(
    _Inout_ PQCM_LINK Link)
{
    QcmUnmap(Link->BootMemory.Address, Link->BootMemory.Size);
    Link->BootMemory.Address = NULL;
    QcmUnmap(Link->FirmwareMemory.Address, Link->FirmwareMemory.Size);
    Link->FirmwareMemory.Address = NULL;
}

VOID
QcmUnmapHardware(
    _Inout_ PQCM_DEVICE Device)
{
    PQCM_LINK Link = &Device->Link;
    PQCM_HARDWARE Hardware = &Link->Hardware;

    QcmUnmapFirmware(Link);
    QcmUnmap(Hardware->Core, QCM_CORE_SPAN);
    QcmUnmap(Hardware->Status, QCM_STATUS_SPAN);
    QcmUnmap(Hardware->Clocks, QCM_CLOCKS_SPAN);
    QcmUnmap(Hardware->Restart, sizeof(ULONG));
    QcmUnmap(Hardware->PowerSync, sizeof(ULONG));
    QcmUnmap(Hardware->PowerRequests, QCM_REQUESTS_SPAN);
    QcmUnmap(Hardware->PowerMailbox, QCM_MAILBOX_SPAN);
    QcmUnmap(Link->Doorbell, sizeof(ULONG));
    QcmUnmap(Link->Lock, sizeof(ULONG));
    QcmUnmap(Link->SharedMemory, Link->SharedMemorySize);
    if (Link->Exchange.Address)
        MmFreeContiguousMemorySpecifyCache(Link->Exchange.Address, Link->Exchange.Size, MmWriteCombined);
    /* A modem that has started keeps its share of the area, so that is not given back */
    if (Link->Area && !Device->Thread)
        MmFreeContiguousMemorySpecifyCache(Link->Area, Link->AreaSize, MmWriteCombined);
    RtlZeroMemory(Link, sizeof(*Link));
}

static
BOOLEAN
NTAPI
QcmInterrupt(
    _In_ PKINTERRUPT Interrupt,
    _In_ PVOID Context)
{
    PQCM_DEVICE Device = Context;

    UNREFERENCED_PARAMETER(Interrupt);
    KeInsertQueueDpc(&Device->Dpc, NULL, NULL);
    return TRUE;
}

/* Without interrupts the thread still looks at the queues from time to time */
VOID
QcmConnectInterrupts(
    _Inout_ PQCM_DEVICE Device)
{
    KAFFINITY Affinity;
    NTSTATUS Status;
    ULONG Index, Vector;
    KIRQL Irql;

    for (Index = 0; Index < QCM_INTERRUPT_COUNT; ++Index)
    {
        ASSERT(!Device->Interrupt[Index]);
        Affinity = 0;
        Vector = HalGetInterruptVector(Internal, 0, Device->InterruptLine[Index], Device->InterruptLine[Index], &Irql, &Affinity);
        Status = !Affinity ? STATUS_DEVICE_CONFIGURATION_ERROR :
                 IoConnectInterrupt(&Device->Interrupt[Index], QcmInterrupt, Device, NULL, Vector, Irql, Irql,
                                    Device->InterruptEdge[Index] ? Latched : LevelSensitive, FALSE, Affinity, FALSE);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("qcmodem: interrupt %lu was not connected: %lx\n", Device->InterruptLine[Index], Status);
            Device->Interrupt[Index] = NULL;
        }
    }
}

VOID
QcmDisconnectInterrupts(
    _Inout_ PQCM_DEVICE Device)
{
    ULONG Index;

    for (Index = 0; Index < QCM_INTERRUPT_COUNT; ++Index)
    {
        if (Device->Interrupt[Index])
            IoDisconnectInterrupt(Device->Interrupt[Index]);
        Device->Interrupt[Index] = NULL;
    }
    KeFlushQueuedDpcs();
}
