/*
 * PROJECT:     LiberNT Qualcomm Venus Video Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Device, its interrupt and the decoders of the clients
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomvenus.h"

/* The firmware takes a tenth of a second to start, so it keeps running for a while without a decoder */
#define VENUS_IDLE_SECONDS          5
#define VENUS_PAUSE_MILLISECONDS    20

#define VENUS_CODECS                (QCOM_VENUS_H264 | QCOM_VENUS_HEVC | QCOM_VENUS_VP9)
#define VENUS_TEN_BIT_CODECS        QCOM_VENUS_HEVC

C_ASSERT(QCOM_VENUS_H264 == VENUS_CODEC_H264 && QCOM_VENUS_HEVC == VENUS_CODEC_HEVC && QCOM_VENUS_VP9 == VENUS_CODEC_VP9);

static DRIVER_DISPATCH VenusPassThrough;
static DRIVER_DISPATCH VenusPower;
static DRIVER_DISPATCH VenusPnp;
static DRIVER_DISPATCH VenusCreate;
static DRIVER_DISPATCH VenusCleanup;
static DRIVER_DISPATCH VenusClose;
static DRIVER_DISPATCH VenusDeviceControl;
static DRIVER_ADD_DEVICE VenusAddDevice;
DRIVER_INITIALIZE DriverEntry;

VOID
VenusLock(
    _Inout_ PVENUS_HARDWARE Hardware)
{
    PVENUS_DEVICE Device = Hardware->Owner;

    ExAcquireFastMutex(&Device->HardwareLock);
}

VOID
VenusUnlock(
    _Inout_ PVENUS_HARDWARE Hardware)
{
    PVENUS_DEVICE Device = Hardware->Owner;

    ExReleaseFastMutex(&Device->HardwareLock);
}

VOID
VenusNotify(
    _Inout_ PVENUS_SESSION Session)
{
    KeSetEvent(&CONTAINING_RECORD(Session, VENUS_CLIENT, Session)->Event, IO_NO_INCREMENT, FALSE);
}

/* The thread below receives, and then wakes the one that waits here */
VOID
VenusPause(
    _Inout_ PVENUS_HARDWARE Hardware,
    _Inout_opt_ PVENUS_SESSION Session)
{
    PVENUS_DEVICE Device = Hardware->Owner;
    LARGE_INTEGER Timeout;

    Timeout.QuadPart = -10000LL * VENUS_PAUSE_MILLISECONDS;
    KeWaitForSingleObject(Session ? &CONTAINING_RECORD(Session, VENUS_CLIENT, Session)->Event : &Device->StartEvent,
                          Executive, KernelMode, FALSE, &Timeout);
}

ULONG64
VenusClock(VOID)
{
    return KeQueryInterruptTime() / 10000;
}

static
BOOLEAN
NTAPI
VenusInterrupt(
    _In_ PKINTERRUPT Interrupt,
    _In_ PVOID Context)
{
    PVENUS_DEVICE Device = Context;

    UNREFERENCED_PARAMETER(Interrupt);
    VenusAcknowledge(&Device->Hardware);
    KeInsertQueueDpc(&Device->Dpc, NULL, NULL);
    return TRUE;
}

static
VOID
NTAPI
VenusDpc(
    _In_ PKDPC Dpc,
    _In_ PVOID Context,
    _In_ PVOID First,
    _In_ PVOID Second)
{
    PVENUS_DEVICE Device = Context;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(First);
    UNREFERENCED_PARAMETER(Second);
    KeSetEvent(&Device->ReceiveEvent, IO_NO_INCREMENT, FALSE);
}

static
VOID
VenusReportFault(
    _Inout_ PVENUS_DEVICE Device)
{
    ULONG64 Address;
    ULONG Fault = FdtDriverTakeBankFault(&Device->Bank, &Address);

    if (Fault)
        DPRINT1("qcomvenus: access without memory at %I64x, flags %lx\n", Address, Fault);
}

/* The caller holds the power lock */
static
VOID
VenusStopHardware(
    _Inout_ PVENUS_DEVICE Device)
{
    if (!Device->Running)
        return;
    ASSERT(!Device->Users);
    VenusReportFault(Device);
    VenusHaltFirmware(&Device->Hardware);
    IoDisconnectInterrupt(Device->Interrupt);
    Device->Interrupt = NULL;
    KeFlushQueuedDpcs();
    VenusUnloadImage();
    VenusPowerDown(&Device->Hardware);
    Device->Running = FALSE;
}

/* The caller holds the power lock */
static
NTSTATUS
VenusStartHardware(
    _Inout_ PVENUS_DEVICE Device)
{
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Line = &Device->Line;
    PVENUS_HARDWARE Hardware = &Device->Hardware;
    NTSTATUS Status;

    /* After a failure the firmware starts anew as soon as nothing uses it */
    if (Device->Running && Hardware->Failed && !Device->Users)
        VenusStopHardware(Device);
    if (Device->Running)
        return Hardware->Failed ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS;

    Status = VenusPowerUp(Hardware);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = VenusLoadImage(Device);
    if (!NT_SUCCESS(Status))
    {
        VenusPowerDown(Hardware);
        return Status;
    }
    VenusAcknowledge(Hardware);
    Status = IoConnectInterrupt(&Device->Interrupt, VenusInterrupt, Device, NULL, Line->u.Interrupt.Vector,
                                (KIRQL)Line->u.Interrupt.Level, (KIRQL)Line->u.Interrupt.Level,
                                (Line->Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? Latched : LevelSensitive,
                                TRUE, Line->u.Interrupt.Affinity, FALSE);
    if (!NT_SUCCESS(Status))
    {
        VenusUnloadImage();
        VenusPowerDown(Hardware);
        return Status;
    }
    Device->Running = TRUE;
    VenusPowerToHardware(Hardware);
    Status = VenusStartFirmware(Hardware);
    DPRINT1("qcomvenus: the firmware started with %lx: %s\n", Status, Hardware->Version);
    if (!NT_SUCCESS(Status))
        VenusStopHardware(Device);
    return Status;
}

/* Receives from the firmware, and stops it when it has nothing to do */
static
VOID
NTAPI
VenusThread(
    _In_ PVOID Context)
{
    PVENUS_DEVICE Device = Context;
    LARGE_INTEGER Timeout;
    NTSTATUS Status;

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    while (!Device->Stopping)
    {
        Timeout.QuadPart = -10000000LL * VENUS_IDLE_SECONDS;
        Status = KeWaitForSingleObject(&Device->ReceiveEvent, Executive, KernelMode, FALSE, &Timeout);
        if (Status != STATUS_TIMEOUT)
        {
            VenusReceive(&Device->Hardware);
            KeSetEvent(&Device->StartEvent, IO_NO_INCREMENT, FALSE);
            continue;
        }
        /* Whoever has the lock uses the hardware, and may wait for this thread */
        Timeout.QuadPart = 0;
        if (KeWaitForSingleObject(&Device->PowerLock, Executive, KernelMode, FALSE, &Timeout) != STATUS_SUCCESS)
            continue;
        if (!Device->Users)
            VenusStopHardware(Device);
        KeReleaseMutex(&Device->PowerLock, FALSE);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
PUCHAR
VenusMapNode(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _In_ ULONG Offset,
    _In_ ULONG Span,
    _Inout_ PNTSTATUS Status)
{
    PHYSICAL_ADDRESS Address;
    PUCHAR Registers;
    ULONG64 Base, Size;

    if (!NT_SUCCESS(*Status))
        return NULL;
    if (Node == FDT_NO_NODE || !FdtDriverReadReg(Tree, Node, 0, &Base, &Size) || Offset + Span > Size)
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
ULONG
VenusFindReferenced(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_z_ PCSTR Property)
{
    const VOID *Value;
    ULONG64 Phandle;
    ULONG Length;

    Value = FdtGetProperty(&Tree->Fdt, Tree->Node, Property, &Length);
    if (!Value || !FdtReadCells(Value, Length, 0, 1, &Phandle))
        return FDT_NO_NODE;
    return FdtDriverFindPhandle(Tree, (ULONG)Phandle);
}

static
VOID
VenusReleaseHardware(
    _Inout_ PVENUS_DEVICE Device)
{
    PVENUS_HARDWARE Hardware = &Device->Hardware;

    if (Device->Thread)
    {
        Device->Stopping = TRUE;
        KeSetEvent(&Device->ReceiveEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Device->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Device->Thread);
        Device->Thread = NULL;
    }
    VenusStopHardware(Device);
    if (Device->Bank.Unit)
    {
        VenusFree(Hardware, &Hardware->Shared);
        FdtDriverCloseBank(&Device->Bank);
    }
    VenusSpaceDestroy(Device);
    if (Hardware->Registers)
        MmUnmapIoSpace(Hardware->Registers, VENUS_REGISTERS_SPAN);
    if (Hardware->Clocks)
        MmUnmapIoSpace(Hardware->Clocks, VENUS_CLOCKS_SPAN);
    if (Hardware->GlobalClocks)
        MmUnmapIoSpace(Hardware->GlobalClocks, VENUS_GLOBAL_CLOCKS_SPAN);
    Hardware->Registers = Hardware->Clocks = Hardware->GlobalClocks = NULL;
    Device->Started = FALSE;
}

static
NTSTATUS
VenusStartDevice(
    _Inout_ PVENUS_DEVICE Device,
    _In_opt_ PCM_RESOURCE_LIST Resources)
{
    PVENUS_HARDWARE Hardware = &Device->Hardware;
    FDT_DRIVER_TREE Tree, Global;
    ULONG Index, Memory;
    BOOLEAN HasLine = FALSE;
    HANDLE Thread;
    NTSTATUS Status;

    PAGED_CODE();
    if (Device->Started)
        return STATUS_DEVICE_BUSY;
    Device->Stopping = FALSE;
    for (Index = 0; Resources && Resources->Count && Index < Resources->List[0].PartialResourceList.Count; ++Index)
    {
        if (Resources->List[0].PartialResourceList.PartialDescriptors[Index].Type == CmResourceTypeInterrupt && !HasLine)
        {
            Device->Line = Resources->List[0].PartialResourceList.PartialDescriptors[Index];
            HasLine = TRUE;
        }
    }
    if (!HasLine)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Status = FdtDriverOpen(Device->Pdo, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Hardware->Registers = VenusMapNode(&Tree, Tree.Node, 0, VENUS_REGISTERS_SPAN, &Status);
    Hardware->Clocks = VenusMapNode(&Tree, VenusFindReferenced(&Tree, "clocks"), 0, VENUS_CLOCKS_SPAN, &Status);
    Memory = VenusFindReferenced(&Tree, "memory-region");
    if (NT_SUCCESS(Status) &&
        (Memory == FDT_NO_NODE || !FdtDriverReadReg(&Tree, Memory, 0, &Device->FirmwareBase, &Device->FirmwareSize) ||
         !Device->FirmwareSize || ((Device->FirmwareBase | Device->FirmwareSize) & (PAGE_SIZE - 1))))
    {
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    if (NT_SUCCESS(Status))
        Status = VenusSpaceCreate(Device);
    if (NT_SUCCESS(Status))
        Status = FdtDriverOpenBank(&Tree, Tree.Node, (ULONG64)MmGetPhysicalAddress(Device->Root).QuadPart, &Device->Bank);
    FdtDriverClose(&Tree);

    if (NT_SUCCESS(Status))
        Status = FdtDriverOpenByCompatible("qcom,gcc-sdm670", &Global);
    if (NT_SUCCESS(Status))
    {
        Hardware->GlobalClocks = VenusMapNode(&Global, Global.Node, VENUS_GLOBAL_CLOCKS_OFFSET, VENUS_GLOBAL_CLOCKS_SPAN, &Status);
        FdtDriverClose(&Global);
    }
    /* Some of these chips have two codecs. TODO: use the second one for several large pictures at once. */
    Hardware->CodecCount = 1;
    if (NT_SUCCESS(Status))
        Status = VenusAllocate(Hardware, VENUS_SHARED_BYTES, VenusForWriting, &Hardware->Shared);
    if (NT_SUCCESS(Status))
        Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, VenusThread, Device);
    if (NT_SUCCESS(Status))
    {
        Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&Device->Thread, NULL);
        ASSERT(NT_SUCCESS(Status));
        ZwClose(Thread);
        Device->Started = TRUE;
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomvenus: the device did not start: %lx\n", Status);
        VenusReleaseHardware(Device);
    }
    return Status;
}

/* The caller holds the lock of the client */
static
VOID
VenusCloseClient(
    _Inout_ PVENUS_DEVICE Device,
    _Inout_ PVENUS_CLIENT Client)
{
    if (!Client->Counted)
        return;
    VenusCloseSession(&Client->Session);
    KeWaitForSingleObject(&Device->PowerLock, Executive, KernelMode, FALSE, NULL);
    ASSERT(Device->Users);
    --Device->Users;
    Client->Counted = FALSE;
    KeReleaseMutex(&Device->PowerLock, FALSE);
}

static
NTSTATUS
VenusOpenClient(
    _Inout_ PVENUS_DEVICE Device,
    _Inout_ PVENUS_CLIENT Client,
    _In_ const QCOM_VENUS_OPEN *Open,
    _Out_ PQCOM_VENUS_LAYOUT Layout)
{
    BOOLEAN TenBit = Open->BitsPerSample == 10;
    NTSTATUS Status;

    if (Client->Counted)
        return STATUS_INVALID_DEVICE_STATE;
    if (!Open->Width || !Open->Height || Open->Width > VENUS_MAXIMUM_WIDTH || Open->Height > VENUS_MAXIMUM_HEIGHT)
        return STATUS_INVALID_PARAMETER;
    /* One bit: one codec */
    if (!Open->Codec || (Open->Codec & (Open->Codec - 1)) || (Open->BitsPerSample != 8 && !TenBit) ||
        !(Open->Codec & (TenBit ? VENUS_TEN_BIT_CODECS : VENUS_CODECS)))
    {
        return STATUS_NOT_SUPPORTED;
    }
    KeWaitForSingleObject(&Device->PowerLock, Executive, KernelMode, FALSE, NULL);
    Status = VenusStartHardware(Device);
    if (NT_SUCCESS(Status))
    {
        ++Device->Users;
        Client->Counted = TRUE;
    }
    KeReleaseMutex(&Device->PowerLock, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;
    RtlZeroMemory(&Client->Session, sizeof(Client->Session));
    Status = VenusOpenSession(&Device->Hardware, &Client->Session, Open->Codec, Open->Width, Open->Height, TenBit);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomvenus: no decoder for codec %lx with %lux%lu: %lx\n", Open->Codec, Open->Width, Open->Height, Status);
        VenusReportFault(Device);
        VenusCloseClient(Device, Client);
        return Status;
    }
    Layout->PictureBytes = VenusPictureBytes(Open->Width, Open->Height, TenBit);
    Layout->Pitch = VenusPicturePitch(Open->Width, TenBit);
    Layout->ChromaOffset = Layout->Pitch * VenusPictureRows(Open->Height);
    Layout->InputBytes = Client->Session.Input.Size;
    Layout->FieldBytes = Open->Codec == VENUS_CODEC_H264 ? VenusFieldBytes(Open->Width, Open->Height) : 0;
    Layout->FieldChromaOffset = Layout->FieldBytes ? VenusFieldChromaOffset(Open->Width, Open->Height) : 0;
    ASSERT(!Layout->FieldBytes || 2 * Layout->FieldBytes > Layout->PictureBytes);
    return STATUS_SUCCESS;
}

static
NTSTATUS
VenusDecodeForClient(
    _Inout_ PVENUS_DEVICE Device,
    _Inout_ PVENUS_CLIENT Client,
    _In_reads_bytes_(Bytes) const VOID *Input,
    _In_ ULONG Bytes,
    _In_opt_ PMDL Output,
    _Out_ PULONG_PTR Information)
{
    PVENUS_MEMORY Picture;
    NTSTATUS Status;
    PVOID Target;
    ULONG Size;

    *Information = 0;
    if (!Client->Session.Started)
        return STATUS_INVALID_DEVICE_STATE;
    if (!Input || !Bytes || Bytes > Client->Session.Input.Size)
        return STATUS_INVALID_PARAMETER;
    if (!Output)
        return STATUS_BUFFER_TOO_SMALL;
    Target = MmGetSystemAddressForMdlSafe(Output, NormalPagePriority | MdlMappingNoExecute);
    if (!Target)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(Client->Session.Input.Data, Input, Bytes);
    Status = VenusDecode(&Client->Session, Bytes, &Picture);
    if (!NT_SUCCESS(Status))
    {
        VenusReportFault(Device);
        return Status;
    }
    /* Only the headers of the stream tell which form the picture has */
    Size = Client->Session.Fields ? 2 * VenusFieldBytes(Client->Session.Width, Client->Session.Height) :
                                    VenusPictureBytes(Client->Session.Width, Client->Session.Height, Client->Session.TenBit);
    ASSERT(Picture->Size >= Size);
    if (MmGetMdlByteCount(Output) < Size)
        return STATUS_BUFFER_TOO_SMALL;
    RtlCopyMemory(Target, Picture->Data, Size);
    *Information = Size;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
VenusDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PVENUS_DEVICE Device = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PVENUS_CLIENT Client = Stack->FileObject->FsContext;
    ULONG InputLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    QCOM_VENUS_LAYOUT Layout;
    QCOM_VENUS_OPEN Open;
    PQCOM_VENUS_QUERY Query;
    ULONG_PTR Information = 0;
    NTSTATUS Status;

    Status = KeWaitForSingleObject(&Client->Lock, Executive, KernelMode, FALSE, NULL);
    ASSERT(Status == STATUS_SUCCESS);
    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_QCOM_VENUS_QUERY:
            if (OutputLength < sizeof(*Query))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            Query = Buffer;
            RtlZeroMemory(Query, sizeof(*Query));
            if (Device->Hardware.Version[0] || VenusHaveImage())
            {
                Query->Codecs = VENUS_CODECS;
                Query->TenBitCodecs = VENUS_TEN_BIT_CODECS;
            }
            Query->MaximumWidth = VENUS_MAXIMUM_WIDTH;
            Query->MaximumHeight = VENUS_MAXIMUM_HEIGHT;
            Query->Sessions = Device->Users;
            C_ASSERT(sizeof(Query->Version) == sizeof(Device->Hardware.Version));
            RtlCopyMemory(Query->Version, Device->Hardware.Version, sizeof(Query->Version));
            Information = sizeof(*Query);
            break;

        case IOCTL_QCOM_VENUS_OPEN:
            if (InputLength < sizeof(Open) || OutputLength < sizeof(Layout))
            {
                Status = STATUS_BUFFER_TOO_SMALL;
                break;
            }
            RtlCopyMemory(&Open, Buffer, sizeof(Open));
            Status = VenusOpenClient(Device, Client, &Open, &Layout);
            if (NT_SUCCESS(Status))
            {
                RtlCopyMemory(Buffer, &Layout, sizeof(Layout));
                Information = sizeof(Layout);
            }
            break;

        case IOCTL_QCOM_VENUS_DECODE:
            Status = VenusDecodeForClient(Device, Client, Buffer, InputLength, Irp->MdlAddress, &Information);
            break;

        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }
    KeReleaseMutex(&Client->Lock, FALSE);
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
NTAPI
VenusCreate(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PVENUS_DEVICE Device = DeviceObject->DeviceExtension;
    PVENUS_CLIENT Client = NULL;
    NTSTATUS Status = STATUS_DEVICE_NOT_READY;

    if (Device->Started)
    {
        Client = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Client), VENUS_TAG);
        Status = Client ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    }
    if (Client)
    {
        KeInitializeEvent(&Client->Event, SynchronizationEvent, FALSE);
        KeInitializeMutex(&Client->Lock, 0);
        IoGetCurrentIrpStackLocation(Irp)->FileObject->FsContext = Client;
    }
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return Status;
}

static
NTSTATUS
NTAPI
VenusCleanup(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PVENUS_CLIENT Client = IoGetCurrentIrpStackLocation(Irp)->FileObject->FsContext;

    KeWaitForSingleObject(&Client->Lock, Executive, KernelMode, FALSE, NULL);
    VenusCloseClient(DeviceObject->DeviceExtension, Client);
    KeReleaseMutex(&Client->Lock, FALSE);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
VenusClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;
    PVENUS_CLIENT Client = FileObject->FsContext;

    /* A request that was sent before the cleanup can have opened a decoder after it */
    VenusCloseClient(DeviceObject->DeviceExtension, Client);
    FileObject->FsContext = NULL;
    ExFreePoolWithTag(Client, VENUS_TAG);
    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
VenusPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PVENUS_DEVICE Device = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    UNICODE_STRING Link = RTL_CONSTANT_STRING(QCOM_VENUS_DOS_DEVICE_NAME);
    NTSTATUS Status;

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = IoForwardIrpSynchronously(Device->Lower, Irp) ? Irp->IoStatus.Status : STATUS_UNSUCCESSFUL;
            if (NT_SUCCESS(Status))
                Status = VenusStartDevice(Device, Stack->Parameters.StartDevice.AllocatedResourcesTranslated);
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;

        /* The block is a part of the chip, and decoders can be open */
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_UNSUCCESSFUL;

        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        /* Also comes after a start that failed */
        case IRP_MN_REMOVE_DEVICE:
            IoDeleteSymbolicLink(&Link);
            if (Device->Started)
                VenusReleaseHardware(Device);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Device->Lower, Irp);
            IoDetachDevice(Device->Lower);
            IoDeleteDevice(DeviceObject);
            return Status;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Device->Lower, Irp);
}

static
NTSTATUS
NTAPI
VenusPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PVENUS_DEVICE Device = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Device->Lower, Irp);
}

static
NTSTATUS
NTAPI
VenusPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PVENUS_DEVICE Device = DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Device->Lower, Irp);
}

static
NTSTATUS
NTAPI
VenusAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT Pdo)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(QCOM_VENUS_DEVICE_NAME);
    UNICODE_STRING Link = RTL_CONSTANT_STRING(QCOM_VENUS_DOS_DEVICE_NAME);
    PVENUS_DEVICE Device;
    PDEVICE_OBJECT Fdo;
    NTSTATUS Status;

    Status = IoCreateDevice(DriverObject, sizeof(*Device), &Name, FILE_DEVICE_VIDEO, FILE_DEVICE_SECURE_OPEN, FALSE, &Fdo);
    if (!NT_SUCCESS(Status))
        return Status;
    Device = Fdo->DeviceExtension;
    RtlZeroMemory(Device, sizeof(*Device));
    Device->Self = Fdo;
    Device->Pdo = Pdo;
    Device->Hardware.Owner = Device;
    ExInitializeFastMutex(&Device->HardwareLock);
    ExInitializeFastMutex(&Device->SpaceLock);
    KeInitializeMutex(&Device->PowerLock, 0);
    KeInitializeEvent(&Device->ReceiveEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Device->StartEvent, SynchronizationEvent, FALSE);
    KeInitializeDpc(&Device->Dpc, VenusDpc, Device);
    Device->Lower = IoAttachDeviceToDeviceStack(Fdo, Pdo);
    if (!Device->Lower)
    {
        IoDeleteDevice(Fdo);
        return STATUS_NO_SUCH_DEVICE;
    }
    Status = IoCreateSymbolicLink(&Link, &Name);
    if (!NT_SUCCESS(Status))
    {
        IoDetachDevice(Device->Lower);
        IoDeleteDevice(Fdo);
        return Status;
    }
    Fdo->Flags |= DO_DIRECT_IO | DO_POWER_PAGABLE;
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    ULONG Index;

    UNREFERENCED_PARAMETER(RegistryPath);
    for (Index = 0; Index <= IRP_MJ_MAXIMUM_FUNCTION; ++Index)
        DriverObject->MajorFunction[Index] = VenusPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = VenusCreate;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = VenusCleanup;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = VenusClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = VenusDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = VenusPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = VenusPower;
    DriverObject->DriverExtension->AddDevice = VenusAddDevice;
    return STATUS_SUCCESS;
}
