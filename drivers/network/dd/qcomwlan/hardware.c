/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Registers, interrupts, memory and the address of the adapter
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"

/* The pipes are the last registers that this driver uses */
#define QCW_REGISTERS_SIZE          0x24d000
#define QCW_ARENA_SIZE              0x300000
#define QCW_RECEIVE_SIZE            (QCW_RECEIVE_BUFFER_COUNT * QCW_RECEIVE_BUFFER_SIZE)

static
BOOLEAN
QcwIsStationAddress(
    _In_reads_(QCW_ADDRESS_LENGTH) const UCHAR *Address)
{
    static const UCHAR None[QCW_ADDRESS_LENGTH];

    return !(Address[0] & 1) && !RtlEqualMemory(Address, None, QCW_ADDRESS_LENGTH);
}

static
BOOLEAN
QcwReadTreeAddress(
    _Inout_ PQCW_ADAPTER Adapter)
{
    FDT_DRIVER_TREE Tree;
    const VOID *Value;
    BOOLEAN Found;
    ULONG Length;

    if (!NT_SUCCESS(FdtDriverOpen(Adapter->Pdo, &Tree)))
        return FALSE;
    Value = FdtGetProperty(&Tree.Fdt, Tree.Node, "local-mac-address", &Length);
    Found = Value && Length == QCW_ADDRESS_LENGTH && QcwIsStationAddress(Value);
    if (Found)
        RtlCopyMemory(Adapter->Address, Value, QCW_ADDRESS_LENGTH);
    FdtDriverClose(&Tree);
    return Found;
}

static
BOOLEAN
QcwReadConfiguredAddress(
    _Inout_ PQCW_ADAPTER Adapter)
{
    NDIS_CONFIGURATION_OBJECT Object = { { NDIS_OBJECT_TYPE_CONFIGURATION_OBJECT, NDIS_CONFIGURATION_OBJECT_REVISION_1, sizeof(Object) } };
    NDIS_HANDLE Configuration;
    NDIS_STATUS Status;
    PVOID Address;
    UINT Length;
    BOOLEAN Found;

    Object.NdisHandle = Adapter->Handle;
    if (NdisOpenConfigurationEx(&Object, &Configuration) != NDIS_STATUS_SUCCESS)
        return FALSE;
    NdisReadNetworkAddress(&Status, &Address, &Length, Configuration);
    Found = Status == NDIS_STATUS_SUCCESS && Length == QCW_ADDRESS_LENGTH && QcwIsStationAddress(Address);
    if (Found)
        RtlCopyMemory(Adapter->Address, Address, QCW_ADDRESS_LENGTH);
    NdisCloseConfiguration(Configuration);
    return Found;
}

/* The radio has no address of its own. FIXME: a made up one should stay the same after a restart. */
static
VOID
QcwFindAddress(
    _Inout_ PQCW_ADAPTER Adapter)
{
    ULONG Seed = KeQueryPerformanceCounter(NULL).LowPart, Index;

    if (QcwReadConfiguredAddress(Adapter) || QcwReadTreeAddress(Adapter))
        return;
    for (Index = 0; Index < QCW_ADDRESS_LENGTH; ++Index)
        Adapter->Address[Index] = (UCHAR)(RtlRandomEx(&Seed) >> 8);
    /* One station, not registered to a maker */
    Adapter->Address[0] = (Adapter->Address[0] & ~1) | 2;
}

static
BOOLEAN
QcwAllocateReceiveMemory(
    _Inout_ PQCW_ADAPTER Adapter)
{
    PHYSICAL_ADDRESS Lowest = { 0 }, Highest, Boundary = { 0 };
    PQCW_MEMORY Memory = &Adapter->Device.ReceiveMemory;

    Highest.QuadPart = MAXULONG;
    Memory->Address = MmAllocateContiguousMemorySpecifyCache(QCW_RECEIVE_SIZE, Lowest, Highest, Boundary, MmCached);
    if (!Memory->Address)
        return FALSE;
    Memory->Size = QCW_RECEIVE_SIZE;
    Memory->Physical = MmGetPhysicalAddress(Memory->Address).QuadPart;
    Adapter->ReceiveMdl = IoAllocateMdl(Memory->Address, QCW_RECEIVE_SIZE, FALSE, FALSE, NULL);
    Adapter->ReceivePart = IoAllocateMdl(Memory->Address, QCW_RECEIVE_BUFFER_SIZE, FALSE, FALSE, NULL);
    if (!Adapter->ReceiveMdl || !Adapter->ReceivePart)
        return FALSE;
    MmBuildMdlForNonPagedPool(Adapter->ReceiveMdl);
    /* Nothing that was written there before may reach the memory later */
    KeFlushIoBuffers(Adapter->ReceiveMdl, TRUE, TRUE);
    return TRUE;
}

/* The caller holds the lock, which also protects the partial MDL */
VOID
QcwSyncReceived(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Offset,
    _In_ ULONG Length,
    _In_ BOOLEAN ToRadio)
{
    PQCW_ADAPTER Adapter = Device->Owner;

    ASSERT(Offset % QCW_RECEIVE_BUFFER_SIZE + Length <= QCW_RECEIVE_BUFFER_SIZE);
    IoBuildPartialMdl(Adapter->ReceiveMdl, Adapter->ReceivePart, Device->ReceiveMemory.Address + Offset, Length);
    KeFlushIoBuffers(Adapter->ReceivePart, !ToRadio, TRUE);
    MmPrepareMdlForReuse(Adapter->ReceivePart);
}

NDIS_STATUS
QcwFindHardware(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ PNDIS_RESOURCE_LIST Resources)
{
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Descriptor;
    PHYSICAL_ADDRESS Lowest = { 0 }, Highest, Boundary = { 0 };
    PQCW_INTERRUPT Interrupt;
    ULONG Index, Pipe = 0;

    if (!Resources)
        return NDIS_STATUS_RESOURCES;
    for (Index = 0; Index < Resources->Count; ++Index)
    {
        Descriptor = &Resources->PartialDescriptors[Index];
        if (Descriptor->Type == CmResourceTypeMemory && !Adapter->Device.Registers && Descriptor->u.Memory.Length >= QCW_REGISTERS_SIZE)
        {
            Adapter->Device.Registers = MmMapIoSpace(Descriptor->u.Memory.Start, QCW_REGISTERS_SIZE, MmNonCached);
        }
        else if (Descriptor->Type == CmResourceTypeInterrupt && Pipe < QCW_PIPE_COUNT)
        {
            Interrupt = &Adapter->Interrupts[Pipe++];
            Interrupt->Vector = Descriptor->u.Interrupt.Vector;
            Interrupt->Irql = (KIRQL)Descriptor->u.Interrupt.Level;
            Interrupt->Affinity = Descriptor->u.Interrupt.Affinity;
            Interrupt->Mode = (Descriptor->Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? Latched : LevelSensitive;
        }
    }
    if (!Adapter->Device.Registers || Pipe != QCW_PIPE_COUNT)
    {
        DPRINT1("qcomwlan: %lu interrupts, registers %p\n", Pipe, Adapter->Device.Registers);
        return NDIS_STATUS_RESOURCES;
    }

    ASSERT(QCW_ARENA_SIZE > QcwMemorySize());
    Highest.QuadPart = MAXULONG;
    Adapter->Arena.Address = MmAllocateContiguousMemorySpecifyCache(QCW_ARENA_SIZE, Lowest, Highest, Boundary, MmWriteCombined);
    if (!Adapter->Arena.Address)
        return NDIS_STATUS_RESOURCES;
    Adapter->Arena.Size = QCW_ARENA_SIZE;
    Adapter->Arena.Physical = MmGetPhysicalAddress(Adapter->Arena.Address).QuadPart;
    if (!QcwAllocateReceiveMemory(Adapter))
        return NDIS_STATUS_RESOURCES;
    QcwFindAddress(Adapter);
    return NDIS_STATUS_SUCCESS;
}

VOID
QcwReleaseHardware(
    _Inout_ PQCW_ADAPTER Adapter)
{
    /* Firmware that did not stop may still write there */
    if (Adapter->Arena.Address && !Adapter->FirmwareEnabled)
        MmFreeContiguousMemorySpecifyCache(Adapter->Arena.Address, Adapter->Arena.Size, MmWriteCombined);
    if (Adapter->Device.ReceiveMemory.Address && !Adapter->FirmwareEnabled)
        MmFreeContiguousMemorySpecifyCache(Adapter->Device.ReceiveMemory.Address, Adapter->Device.ReceiveMemory.Size, MmCached);
    if (Adapter->ReceivePart)
        IoFreeMdl(Adapter->ReceivePart);
    if (Adapter->ReceiveMdl)
        IoFreeMdl(Adapter->ReceiveMdl);
    if (Adapter->Device.Registers)
        MmUnmapIoSpace(Adapter->Device.Registers, QCW_REGISTERS_SIZE);
}

BOOLEAN
QcwAllocateMemory(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Size,
    _Out_ PQCW_MEMORY Memory)
{
    PQCW_ADAPTER Adapter = Device->Owner;

    if (Size > Adapter->Arena.Size - Adapter->ArenaUsed)
        return FALSE;
    Memory->Address = Adapter->Arena.Address + Adapter->ArenaUsed;
    Memory->Physical = Adapter->Arena.Physical + Adapter->ArenaUsed;
    Memory->Size = Size;
    Adapter->ArenaUsed += ROUND_TO_PAGES(Size);
    return TRUE;
}

/* The arena is emptied as a whole when the device stops */
VOID
QcwFreeMemory(
    _In_ PQCW_DEVICE Device,
    _Inout_ PQCW_MEMORY Memory)
{
    UNREFERENCED_PARAMETER(Device);
    RtlZeroMemory(Memory, sizeof(*Memory));
}

static
BOOLEAN
NTAPI
QcwInterruptRoutine(
    _In_ PKINTERRUPT Object,
    _In_ PVOID Context)
{
    PQCW_INTERRUPT Interrupt = Context;
    PQCW_ADAPTER Adapter = Interrupt->Adapter;

    UNREFERENCED_PARAMETER(Object);
    QcwPipeMask(&Adapter->Device, (ULONG)(Interrupt - Adapter->Interrupts));
    KeInsertQueueDpc(&Adapter->Dpc, NULL, NULL);
    return TRUE;
}

NTSTATUS
QcwConnectInterrupts(
    _Inout_ PQCW_ADAPTER Adapter)
{
    PQCW_INTERRUPT Interrupt;
    NTSTATUS Status;
    ULONG Pipe;

    for (Pipe = 0; Pipe < QCW_PIPE_COUNT; ++Pipe)
    {
        Interrupt = &Adapter->Interrupts[Pipe];
        if (Interrupt->Object)
            continue;
        Interrupt->Adapter = Adapter;
        Status = IoConnectInterrupt(&Interrupt->Object, QcwInterruptRoutine, Interrupt, NULL, Interrupt->Vector, Interrupt->Irql, Interrupt->Irql,
                                    Interrupt->Mode, FALSE, Interrupt->Affinity, FALSE);
        if (!NT_SUCCESS(Status))
        {
            Interrupt->Object = NULL;
            QcwDisconnectInterrupts(Adapter);
            return Status;
        }
    }
    return STATUS_SUCCESS;
}

VOID
QcwDisconnectInterrupts(
    _Inout_ PQCW_ADAPTER Adapter)
{
    ULONG Pipe;

    for (Pipe = 0; Pipe < QCW_PIPE_COUNT; ++Pipe)
    {
        if (Adapter->Interrupts[Pipe].Object)
            IoDisconnectInterrupt(Adapter->Interrupts[Pipe].Object);
        Adapter->Interrupts[Pipe].Object = NULL;
    }
    KeFlushQueuedDpcs();
}

NTSTATUS
QcwOpenStream(
    _In_ PQCW_ADAPTER Adapter)
{
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status;

    Status = FdtDriverOpen(Adapter->Pdo, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = FdtDriverPassStreams(&Tree, Tree.Node);
    FdtDriverClose(&Tree);
    return Status;
}
