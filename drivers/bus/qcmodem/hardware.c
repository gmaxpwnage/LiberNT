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
#define QCM_AUDIO_PROCESSOR         2
#define QCM_AUDIO_COMPATIBLE        "qcom,sdm670-adsp-pas"
#define QCM_AUDIO_HEADERS_SIZE      0x10000
#define QCM_AUDIO_STREAM_MASK       0xf
#define QCM_SOUND_BUS_ADDRESS       0xa88000
#define QCM_SOUND_BUS_SPAN          0x1000
#define QCM_POWER_CORE_SPAN         0x1100
#define QCM_POWER_SETTINGS_SPAN     (0x700 + QCM_POWER_CHANNELS * sizeof(ULONG))
#define QCM_POWER_CHANNEL_SPAN      0x20
#define QCM_INTERRUPT_CELLS         4
#define QCM_ENGINE_COMPATIBLE       "qcom,sdm670-ipa"
#define QCM_ENGINE_RINGS_INTERRUPT  1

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

/* The channel block that carries the signals between this processor and another */
static
ULONG
QcmFindSignals(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Wanted)
{
    ULONG Child, Length, Processor;
    const VOID *Compatible;

    for (Child = FdtFirstChild(&Tree->Fdt, FdtRootNode(&Tree->Fdt)); Child != FDT_NO_NODE; Child = FdtNextSibling(&Tree->Fdt, Child))
    {
        Compatible = FdtGetProperty(&Tree->Fdt, Child, "compatible", &Length);
        if (Compatible && FdtStringListContains(Compatible, Length, "qcom,smp2p") &&
            FdtReadU32(&Tree->Fdt, Child, "qcom,remote-pid", &Processor) && Processor == Wanted)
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
    _In_ ULONG Number,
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
        !CellCount || CellCount > RTL_NUMBER_OF(Cells) || Length < (Number + 1) * CellCount * sizeof(ULONG))
    {
        return FALSE;
    }
    Compatible = FdtGetProperty(&Tree->Fdt, Controller, "compatible", &CompatibleLength);
    if (!Compatible)
        return FALSE;
    for (Index = 0; Index < CellCount; ++Index)
        Cells[Index] = FdtReadBigEndian32(Interrupts + (Number * CellCount + Index) * sizeof(ULONG));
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

/* The packet engine has its own node: registers with the engine's memory behind them, then the rings */
static
NTSTATUS
QcmFindEngine(
    _Inout_ PQCM_DEVICE Device)
{
    PIPA_DEVICE Ipa = &Device->Link.Ipa;
    QCM_MEMORY Firmware = { 0 };
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status;

    Status = FdtDriverOpenByCompatible(QCM_ENGINE_COMPATIBLE, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Ipa->Registers = QcmMapRegisters(&Tree, Tree.Node, 0, 0, IPA_REGISTERS_SPAN, &Status);
    Ipa->Rings = QcmMapRegisters(&Tree, Tree.Node, 1, 0, IPA_RINGS_SPAN, &Status);
    if (NT_SUCCESS(Status) && !QcmFindInterrupt(&Tree, Tree.Node, QCM_ENGINE_RINGS_INTERRUPT, &Device->EngineLine, &Device->EngineEdge))
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    if (NT_SUCCESS(Status))
        Status = QcmFindMemory(&Tree, Tree.Node, TRUE, &Firmware);
    Ipa->Firmware = Firmware.Address;
    Ipa->FirmwarePhysical = Firmware.Physical;
    if (NT_SUCCESS(Status) && Firmware.Size != IPA_FIRMWARE_SIZE)
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    if (NT_SUCCESS(Status))
        Status = FdtDriverPassStreams(&Tree, Tree.Node);
    FdtDriverClose(&Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Ipa->Shared = QcmAllocateShared(IPA_SHARED_SIZE, &Ipa->SharedPhysical);
    return Ipa->Shared ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static
VOID
QcmReleaseEngine(
    _Inout_ PQCM_DEVICE Device)
{
    PIPA_DEVICE Ipa = &Device->Link.Ipa;

    QcmUnmap(Ipa->Registers, IPA_REGISTERS_SPAN);
    QcmUnmap(Ipa->Rings, IPA_RINGS_SPAN);
    QcmUnmap(Ipa->Firmware, IPA_FIRMWARE_SIZE);
    /* An engine that has started can still write into this */
    if (Ipa->Shared && !Device->Thread)
        MmFreeContiguousMemorySpecifyCache(Ipa->Shared, IPA_SHARED_SIZE, MmWriteCombined);
    RtlZeroMemory(Ipa, sizeof(*Ipa));
}

static
PVOID
QcmMapCompatible(
    _In_z_ PCSTR Compatible,
    _In_ ULONG Index,
    _In_ ULONG Offset,
    _In_ ULONG Span,
    _Inout_ NTSTATUS *Status)
{
    FDT_DRIVER_TREE Tree;
    PVOID Address;

    if (NT_SUCCESS(*Status))
        *Status = FdtDriverOpenByCompatible(Compatible, &Tree);
    if (!NT_SUCCESS(*Status))
        return NULL;
    Address = QcmMapRegisters(&Tree, Tree.Node, Index, Offset, Span, Status);
    FdtDriverClose(&Tree);
    return Address;
}

/* The chips are only known for this phone */
static
NTSTATUS
QcmFindSound(
    _Inout_ PQCM_SOUND Sound)
{
    static const CHAR Pins[] = "qcom,sdm670-tlmm", Power[] = "qcom,spmi-pmic-arb";
    ULONG Channel = MAXULONG, Length;
    PVOID Core, Settings;
    const VOID *Phone;
    FDT_DRIVER_TREE Tree;
    NTSTATUS Status;

    Status = FdtDriverOpenByCompatible(Pins, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Phone = FdtGetProperty(&Tree.Fdt, FdtRootNode(&Tree.Fdt), "compatible", &Length);
    if (!Phone || !FdtStringListContains(Phone, Length, "google,sargo"))
        Status = STATUS_NOT_SUPPORTED;
    FdtDriverClose(&Tree);

    Core = QcmMapCompatible(Power, 0, 0, QCM_POWER_CORE_SPAN, &Status);
    Settings = QcmMapCompatible(Power, 4, 0, QCM_POWER_SETTINGS_SPAN, &Status);
    if (NT_SUCCESS(Status))
        Channel = QcmFindPowerChannel(Core, Settings, QCM_POWER_BLOCK_BIAS);
    QcmUnmap(Core, QCM_POWER_CORE_SPAN);
    QcmUnmap(Settings, QCM_POWER_SETTINGS_SPAN);
    if (NT_SUCCESS(Status) && Channel == MAXULONG)
        Status = STATUS_NOT_FOUND;
    Sound->BiasWrite = QcmMapCompatible(Power, 1, Channel * QCM_POWER_WRITE_SPACING, QCM_POWER_CHANNEL_SPAN, &Status);
    Sound->BiasRead = QcmMapCompatible(Power, 2, Channel * QCM_POWER_READ_SPACING, QCM_POWER_CHANNEL_SPAN, &Status);
    Sound->PinsNorth = QcmMapCompatible(Pins, 0, QCM_PINS_NORTH, QCM_PINS_NORTH_SPAN, &Status);
    Sound->PinsWest = QcmMapCompatible(Pins, 0, QCM_PINS_WEST, QCM_PINS_WEST_SPAN, &Status);
    Sound->AudioPins = QcmMapCompatible("qcom,sdm670-lpass-lpi-pinctrl", 0, 0, QCM_AUDIO_PINS_SPAN, &Status);
    if (!NT_SUCCESS(Status))
        return Status;
    Sound->Bus = QcmMap(QCM_SOUND_BUS_ADDRESS, QCM_SOUND_BUS_SPAN);
    return Sound->Bus ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

/* The programs of the audio processor name their stream in the upper half of an address */
static
NTSTATUS
QcmFindPlayback(
    _In_ PFDT_DRIVER_TREE Tree,
    _Out_ PQCM_PLAYBACK Playback)
{
    const VOID *Streams;
    ULONG64 Stream;
    ULONG Length;
    NTSTATUS Status;

    Streams = FdtGetProperty(&Tree->Fdt, Tree->Node, "iommus", &Length);
    if (!Streams || !FdtReadCells(Streams, Length, 1, 1, &Stream))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Status = FdtDriverPassStreams(Tree, Tree->Node);
    if (!NT_SUCCESS(Status))
        return Status;
    Playback->AddressBits = (Stream & QCM_AUDIO_STREAM_MASK) << 32;
    Playback->Memory.Size = QCM_PLAYBACK_MEMORY_SIZE;
    Playback->Memory.Address = QcmAllocateShared(QCM_PLAYBACK_MEMORY_SIZE, &Playback->Memory.Physical);
    return Playback->Memory.Address ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

/* TODO: take the first bank of the node, once more than the sensors use remote calls */
static
NTSTATUS
QcmFindRemoteCalls(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Channels,
    _Out_ PQCM_RPC *Result)
{
    const VOID *Streams;
    ULONG64 Stream;
    ULONG Bank, Length;
    PQCM_RPC Rpc;
    NTSTATUS Status;

    *Result = NULL;
    Bank = QcmFindNamedChild(Tree, QcmFindNamedChild(Tree, Channels, "fastrpc"), "compute-cb@3");
    if (Bank == FDT_NO_NODE)
        return STATUS_NOT_FOUND;
    Streams = FdtGetProperty(&Tree->Fdt, Bank, "iommus", &Length);
    if (!Streams || !FdtReadCells(Streams, Length, 1, 1, &Stream))
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Status = FdtDriverPassStreams(Tree, Bank);
    if (!NT_SUCCESS(Status))
        return Status;
    Rpc = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Rpc), QCM_TAG);
    if (!Rpc)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Rpc, sizeof(*Rpc));
    Rpc->AddressBits = (Stream & QCM_AUDIO_STREAM_MASK) << 32;
    Status = QcmReadSettings(Rpc);
    if (NT_SUCCESS(Status))
    {
        Rpc->Memory.Size = QCM_RPC_MEMORY_SIZE;
        Rpc->Memory.Address = QcmAllocateShared(QCM_RPC_MEMORY_SIZE, &Rpc->Memory.Physical);
        if (!Rpc->Memory.Address)
            Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (!NT_SUCCESS(Status))
    {
        QcmRpcFreeFiles(Rpc);
        ExFreePoolWithTag(Rpc, QCM_TAG);
        return Status;
    }
    *Result = Rpc;
    return STATUS_SUCCESS;
}

static
VOID
QcmReleaseRemoteCalls(
    _In_opt_ PQCM_RPC Rpc)
{
    if (!Rpc)
        return;
    /* The audio processor may still use the memory once it was told about it */
    if (!Rpc->Attempts)
        MmFreeContiguousMemorySpecifyCache(Rpc->Memory.Address, Rpc->Memory.Size, MmWriteCombined);
    QcmRpcFreeFiles(Rpc);
    ExFreePoolWithTag(Rpc, QCM_TAG);
}

static
VOID
QcmReleaseSound(
    _Inout_ PQCM_SOUND Sound)
{
    QcmUnmap(Sound->Bus, QCM_SOUND_BUS_SPAN);
    QcmUnmap(Sound->PinsNorth, QCM_PINS_NORTH_SPAN);
    QcmUnmap(Sound->PinsWest, QCM_PINS_WEST_SPAN);
    QcmUnmap(Sound->AudioPins, QCM_AUDIO_PINS_SPAN);
    QcmUnmap(Sound->BiasRead, QCM_POWER_CHANNEL_SPAN);
    QcmUnmap(Sound->BiasWrite, QCM_POWER_CHANNEL_SPAN);
    RtlZeroMemory(Sound, sizeof(*Sound));
}

VOID
QcmUnmapAudio(
    _Inout_ PQCM_DEVICE Device)
{
    if (!Device->Audio)
        return;
    Device->AudioReady = FALSE;
    Device->AudioOpen = FALSE;
    QcmReleaseSound(&Device->Audio->Sound);
    /* The audio processor may still read what it plays */
    if (Device->Audio->Playback.Memory.Address && Device->Audio->Playback.Step == QcmPlaybackIdle)
        MmFreeContiguousMemorySpecifyCache(Device->Audio->Playback.Memory.Address, Device->Audio->Playback.Memory.Size, MmWriteCombined);
    QcmReleaseRemoteCalls(Device->Audio->Rpc);
    ExFreePoolWithTag(Device->Audio, QCM_TAG);
    Device->Audio = NULL;
}

/* FIXME: an audio processor that already runs, from before the device was stopped, is refused */
NTSTATUS
QcmStartAudio(
    _Inout_ PQCM_DEVICE Device)
{
    QCM_MEMORY Firmware = { 0 }, Headers = { 0 };
    QCM_PLAYBACK Playback = { { 0 } };
    PQCM_RPC Rpc = NULL;
    PQCM_LINK Link;
    FDT_DRIVER_TREE Tree;
    ULONG Channels;
    NTSTATUS Status;

    PAGED_CODE();
    ASSERT(!Device->Audio);
    Status = FdtDriverOpenByCompatible(QCM_AUDIO_COMPATIBLE, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Channels = QcmFindNamedChild(&Tree, Tree.Node, "glink-edge");
    if (!QcmFindInterrupt(&Tree, Channels, 0, &Device->InterruptLine[QCM_AUDIO_INTERRUPTS], &Device->InterruptEdge[QCM_AUDIO_INTERRUPTS]) ||
        !QcmFindInterrupt(&Tree, QcmFindSignals(&Tree, QCM_AUDIO_PROCESSOR), 0, &Device->InterruptLine[QCM_AUDIO_INTERRUPTS + 1],
                          &Device->InterruptEdge[QCM_AUDIO_INTERRUPTS + 1]))
    {
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    if (NT_SUCCESS(Status))
        Status = QcmFindMemory(&Tree, Tree.Node, TRUE, &Firmware);
    if (NT_SUCCESS(Status) && !NT_SUCCESS(QcmFindPlayback(&Tree, &Playback)))
        DPRINT1("qcmodem: only calls have sound, the audio processor does not reach other samples\n");
    if (NT_SUCCESS(Status))
    {
        NTSTATUS SensorStatus = QcmFindRemoteCalls(&Tree, Channels, &Rpc);

        if (!NT_SUCCESS(SensorStatus))
            DPRINT1("qcmodem: no sensors: %lx\n", SensorStatus);
    }
    FdtDriverClose(&Tree);
    if (!NT_SUCCESS(Status))
        return Status;

    Link = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Link), QCM_TAG);
    Headers.Size = QCM_AUDIO_HEADERS_SIZE;
    Headers.Address = QcmAllocateShared(Headers.Size, &Headers.Physical);
    if (Link && Headers.Address)
    {
        RtlZeroMemory(Link, sizeof(*Link));
        Link->Owner = Device;
        Link->Playback = Playback;
        Link->Playback.Render = QcmSoundRender;
        Link->Playback.Context = Device;
        Link->Rpc = Rpc;
        Link->Sensors.Sample = QcmSensorDeliver;
        Link->Sensors.Context = Device;
        /* All of these belong to the link of the modem, which stays longer */
        Link->Hardware = Device->Link.Hardware;
        Link->SharedMemory = Device->Link.SharedMemory;
        Link->SharedMemorySize = Device->Link.SharedMemorySize;
        Link->Lock = Device->Link.Lock;
        Link->Doorbell = Device->Link.Doorbell;
        Status = QcmAudioStart(Link, &Firmware, &Headers);
    }
    else
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
    }
    /* From here on, only the audio processor may touch its memory */
    QcmUnmap(Firmware.Address, Firmware.Size);
    if (Headers.Address)
        MmFreeContiguousMemorySpecifyCache(Headers.Address, Headers.Size, MmWriteCombined);
    if (!NT_SUCCESS(Status))
    {
        if (Link)
            ExFreePoolWithTag(Link, QCM_TAG);
        if (Playback.Memory.Address)
            MmFreeContiguousMemorySpecifyCache(Playback.Memory.Address, Playback.Memory.Size, MmWriteCombined);
        QcmReleaseRemoteCalls(Rpc);
        return Status;
    }
    Device->Audio = Link;
    Status = QcmFindSound(&Link->Sound);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcmodem: there is no sound, the sound chips are not usable: %lx\n", Status);
        QcmReleaseSound(&Link->Sound);
    }
    return STATUS_SUCCESS;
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
        (!QcmFindInterrupt(&Tree, Channels, 0, &Device->InterruptLine[0], &Device->InterruptEdge[0]) ||
         !QcmFindInterrupt(&Tree, QcmFindSignals(&Tree, QCM_MODEM_PROCESSOR), 0, &Device->InterruptLine[1], &Device->InterruptEdge[1])))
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

    /* Wi-Fi works without the packet engine */
    Status = QcmFindEngine(Device);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcmodem: no cellular network, the packet engine is not usable: %lx\n", Status);
        QcmReleaseEngine(Device);
    }
    Link->Cell.Enabled = NT_SUCCESS(Status);
    QcmCellSetReceiver(Device);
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
    QcmUnmapAudio(Device);
    QcmReleaseEngine(Device);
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

static
BOOLEAN
NTAPI
QcmEngineInterrupt(
    _In_ PKINTERRUPT Interrupt,
    _In_ PVOID Context)
{
    PQCM_DEVICE Device = Context;

    UNREFERENCED_PARAMETER(Interrupt);
    if (!IpaInterrupt(&Device->Link.Ipa))
        return FALSE;
    KeInsertQueueDpc(&Device->Dpc, NULL, NULL);
    return TRUE;
}

static
PKINTERRUPT
QcmConnectInterrupt(
    _In_ PQCM_DEVICE Device,
    _In_ PKSERVICE_ROUTINE Routine,
    _In_ ULONG Line,
    _In_ BOOLEAN Edge)
{
    PKINTERRUPT Interrupt = NULL;
    KAFFINITY Affinity = 0;
    NTSTATUS Status;
    ULONG Vector;
    KIRQL Irql;

    Vector = HalGetInterruptVector(Internal, 0, Line, Line, &Irql, &Affinity);
    Status = !Affinity ? STATUS_DEVICE_CONFIGURATION_ERROR :
             IoConnectInterrupt(&Interrupt, Routine, Device, NULL, Vector, Irql, Irql, Edge ? Latched : LevelSensitive, FALSE, Affinity, FALSE);
    if (NT_SUCCESS(Status))
        return Interrupt;
    DPRINT1("qcmodem: interrupt %lu was not connected: %lx\n", Line, Status);
    return NULL;
}

/* Without interrupts the thread still looks at the queues from time to time */
VOID
QcmConnectInterrupts(
    _Inout_ PQCM_DEVICE Device)
{
    ULONG Index;

    for (Index = 0; Index < QCM_INTERRUPT_COUNT; ++Index)
    {
        ASSERT(!Device->Interrupt[Index]);
        if (Index >= QCM_AUDIO_INTERRUPTS && !Device->Audio)
            break;
        Device->Interrupt[Index] = QcmConnectInterrupt(Device, QcmInterrupt, Device->InterruptLine[Index], Device->InterruptEdge[Index]);
    }
    ASSERT(!Device->EngineInterrupt);
    if (Device->Link.Ipa.Running)
        Device->EngineInterrupt = QcmConnectInterrupt(Device, QcmEngineInterrupt, Device->EngineLine, Device->EngineEdge);
    if (Device->EngineInterrupt)
        IpaEnableInterrupt(&Device->Link.Ipa);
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
    if (Device->EngineInterrupt)
        IoDisconnectInterrupt(Device->EngineInterrupt);
    Device->EngineInterrupt = NULL;
    KeFlushQueuedDpcs();
}
