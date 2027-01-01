/*
 * PROJECT:     LiberNT Qualcomm Adreno Graphics Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Device discovery, start and removal
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "adreno.h"

#define ADR_GLOBAL_CLOCK_CELL   4

static
NTSTATUS
AdrMapNode(
    _In_ PFDT_DRIVER_TREE Tree,
    _In_ ULONG Node,
    _In_ ULONG Index,
    _Out_opt_ PULONG64 Base,
    _Out_ PADR_WINDOW Window)
{
    if (Node == FDT_NO_NODE)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    Window->Base = FdtDriverMapReg(Tree, Node, Index, Base, &Window->Size);
    return Window->Base ? STATUS_SUCCESS : STATUS_DEVICE_CONFIGURATION_ERROR;
}

static
ULONG
AdrFindReferenced(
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
NTSTATUS
AdrFindHardware(
    _Inout_ PADR_ADAPTER Adapter)
{
    FDT_DRIVER_TREE Tree;
    ULONG Manager, Node, Child;
    NTSTATUS Status;

    Status = FdtDriverOpen(Adapter->Pdo, &Tree);
    if (!NT_SUCCESS(Status))
        return Status;
    Manager = AdrFindReferenced(&Tree, Tree.Node, "qcom,gmu", 0);
    Status = AdrMapNode(&Tree, Tree.Node, 0, &Adapter->GpuBase, &Adapter->Gpu);
    if (NT_SUCCESS(Status))
        Status = AdrMapNode(&Tree, Manager, 0, &Adapter->GmuBase, &Adapter->Gmu);
    if (NT_SUCCESS(Status))
        Status = AdrMapNode(&Tree, Manager, 1, NULL, &Adapter->PowerController);
    if (NT_SUCCESS(Status))
        Status = AdrMapNode(&Tree, Manager, 2, NULL, &Adapter->PowerSequence);
    if (NT_SUCCESS(Status))
        Status = AdrMapNode(&Tree, AdrFindReferenced(&Tree, Tree.Node, "iommus", 0), 0, NULL, &Adapter->Smmu);
    if (NT_SUCCESS(Status))
        Status = AdrMapNode(&Tree, AdrFindReferenced(&Tree, Manager, "clocks", 0), 0, NULL, &Adapter->ClockController);
    if (NT_SUCCESS(Status))
    {
        Status = AdrMapNode(&Tree, AdrFindReferenced(&Tree, Manager, "clocks", ADR_GLOBAL_CLOCK_CELL), 0, NULL,
                            &Adapter->GlobalClocks);
    }
    for (Child = FdtFirstChild(&Tree.Fdt, Tree.Node); NT_SUCCESS(Status) && Child != FDT_NO_NODE;
         Child = FdtNextSibling(&Tree.Fdt, Child))
    {
        Node = AdrFindReferenced(&Tree, Child, "memory-region", 0);
        if (Node != FDT_NO_NODE && FdtDriverReadReg(&Tree, Node, 0, &Adapter->ZapBase, &Adapter->ZapSize))
            break;
    }
    if (NT_SUCCESS(Status) && (!Adapter->ZapSize || (Adapter->ZapBase | Adapter->ZapSize) & (PAGE_SIZE - 1)))
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    FdtDriverClose(&Tree);
    return Status;
}

static
NTSTATUS
AdrAllocateShared(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    Adapter->KernelMdl = AdrAllocatePages(ADR_KERNEL_SIZE, MmWriteCombined);
    if (!Adapter->KernelMdl)
        return STATUS_INSUFFICIENT_RESOURCES;
    Adapter->Kernel = MmMapLockedPagesSpecifyCache(Adapter->KernelMdl, KernelMode, MmWriteCombined, NULL, FALSE,
                                                   NormalPagePriority | MdlMappingNoExecute);
    if (!Adapter->Kernel)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(Adapter->Kernel, ADR_KERNEL_SIZE);
    Status = AdrSpaceCreate(&Adapter->ManagementSpace);
    if (NT_SUCCESS(Status))
        Status = AdrSpaceMap(&Adapter->ManagementSpace, ADR_KERNEL_BASE, Adapter->KernelMdl, 0, ADR_RING_OFFSET,
                             ADR_PTE_READ_WRITE);
    if (NT_SUCCESS(Status))
        Status = AdrSpaceCreate(&Adapter->GraphicsSpace);
    if (NT_SUCCESS(Status))
        Status = AdrSpaceMap(&Adapter->GraphicsSpace, ADR_KERNEL_BASE + ADR_RING_OFFSET, Adapter->KernelMdl,
                             ADR_RING_OFFSET, ADR_FENCE_OFFSET - ADR_RING_OFFSET, ADR_PTE_READ_ONLY);
    if (NT_SUCCESS(Status))
        Status = AdrSpaceMap(&Adapter->GraphicsSpace, ADR_KERNEL_BASE + ADR_FENCE_OFFSET, Adapter->KernelMdl,
                             ADR_FENCE_OFFSET, PAGE_SIZE, ADR_PTE_READ_WRITE);
    return Status;
}

/* The status register can be read only while the graphics rail is on, so this waits for that */
static
NTSTATUS
AdrConnectInterrupt(
    _Inout_ PADR_ADAPTER Adapter)
{
    PCM_PARTIAL_RESOURCE_DESCRIPTOR Resource = &Adapter->InterruptResource;
    NTSTATUS Status;

    AdrGpuWrite(Adapter, ADR_RBBM_INT_0_MASK, 0);
    Status = IoConnectInterrupt(&Adapter->Interrupt, AdrInterrupt, Adapter, NULL, Resource->u.Interrupt.Vector,
                                (KIRQL)Resource->u.Interrupt.Level, (KIRQL)Resource->u.Interrupt.Level,
                                (Resource->Flags & CM_RESOURCE_INTERRUPT_LATCHED) ? Latched : LevelSensitive,
                                TRUE, Resource->u.Interrupt.Affinity, FALSE);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomadreno: the completion interrupt was not connected: %lx\n", Status);
    return Status;
}

static
NTSTATUS
AdrStart(
    _Inout_ PADR_ADAPTER Adapter)
{
    NTSTATUS Status;

    Status = AdrPowerOn(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    Adapter->Report.State = QcomAdrenoPowered;
    DPRINT1("qcomadreno: powered\n");
    Status = AdrStartManager(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = AdrSetLevel(Adapter, 1);
    if (NT_SUCCESS(Status))
        Status = AdrKeepAwake(Adapter);
    if (NT_SUCCESS(Status))
        Status = AdrConnectInterrupt(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    Adapter->Report.State = QcomAdrenoManaged;
    DPRINT1("qcomadreno: the management processor runs\n");
    Status = AdrLoadSecureImage(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    Adapter->Report.State = QcomAdrenoVerified;
    DPRINT1("qcomadreno: the secure image was accepted\n");
    Status = AdrStartEngine(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    /* The highest clock every speed bin allows */
    Status = AdrSetLevel(Adapter, ADR_GRAPHICS_LEVELS - 1);
    if (!NT_SUCCESS(Status))
        return Status;
    Adapter->Report.Frequency = Adapter->Report.CurrentFrequency;
    Adapter->Report.State = QcomAdrenoReady;
    return STATUS_SUCCESS;
}

/* Names the user mode drivers for as long as this boot lasts */
static
VOID
AdrPublish(VOID)
{
    static const WCHAR OpenGlDriver[] = L"mesa_gallium.dll";
    UNICODE_STRING Path =
        RTL_CONSTANT_STRING(L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers\\RenderNode");
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"OpenGLDriverName");
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Key;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, &Path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwCreateKey(&Key, KEY_SET_VALUE, &Attributes, 0, NULL, REG_OPTION_VOLATILE, NULL);
    if (NT_SUCCESS(Status))
    {
        Status = ZwSetValueKey(Key, &Name, 0, REG_SZ, (PVOID)OpenGlDriver, sizeof(OpenGlDriver));
        ZwClose(Key);
    }
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomadreno: the OpenGL driver could not be published: %lx\n", Status);
}

static
VOID
NTAPI
AdrStartThread(
    _In_ PVOID Context)
{
    PADR_ADAPTER Adapter = Context;
    NTSTATUS Status = AdrStart(Adapter);

    Adapter->Report.StartStatus = (ULONG)Status;
    if (NT_SUCCESS(Status))
        AdrPublish();
    DPRINT1("qcomadreno: start finished with %lx in state %lu, %lu Hz\n", Status, Adapter->Report.State,
            Adapter->Report.Frequency);
    if (NT_SUCCESS(Status))
        AdrWatchEngine(Adapter);
    PsTerminateSystemThread(Status);
}

static
VOID
AdrUnmapWindow(
    _Inout_ PADR_WINDOW Window)
{
    if (Window->Base)
        MmUnmapIoSpace(Window->Base, Window->Size);
    Window->Base = NULL;
}

/* FIXME: the management processor is left running, so the block cannot be started again */
static
VOID
AdrStop(
    _Inout_ PADR_ADAPTER Adapter)
{
    if (Adapter->StartThread)
    {
        Adapter->Stopping = TRUE;
        KeSetEvent(&Adapter->WorkEvent, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&Adapter->HangEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Adapter->StartThread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Adapter->StartThread);
        Adapter->StartThread = NULL;
    }
    if (Adapter->Report.State >= QcomAdrenoVerified && !Adapter->PoweredDown)
    {
        AdrGpuWrite(Adapter, ADR_RBBM_INT_0_MASK, 0);
        AdrGpuWrite(Adapter, ADR_CP_SQE_CNTL, 0);
    }
    if (Adapter->Interrupt)
        IoDisconnectInterrupt(Adapter->Interrupt);
    Adapter->Interrupt = NULL;
    KeFlushQueuedDpcs();
    /* The management processor keeps using its memory, so that is left mapped */
    if (Adapter->Report.State == QcomAdrenoStopped)
    {
        AdrSpaceDestroy(&Adapter->GraphicsSpace);
        AdrSpaceDestroy(&Adapter->ManagementSpace);
        if (Adapter->Kernel)
            MmUnmapLockedPages(Adapter->Kernel, Adapter->KernelMdl);
        Adapter->Kernel = NULL;
        if (Adapter->KernelMdl)
            AdrFreePages(Adapter->KernelMdl);
        Adapter->KernelMdl = NULL;
    }
    Adapter->Report.State = QcomAdrenoStopped;
    AdrUnmapWindow(&Adapter->Gpu);
    AdrUnmapWindow(&Adapter->Gmu);
    AdrUnmapWindow(&Adapter->Smmu);
    AdrUnmapWindow(&Adapter->ClockController);
    AdrUnmapWindow(&Adapter->GlobalClocks);
    AdrUnmapWindow(&Adapter->PowerController);
    AdrUnmapWindow(&Adapter->PowerSequence);
}

static
NTSTATUS
AdrFindInterrupt(
    _Inout_ PADR_ADAPTER Adapter,
    _In_opt_ PCM_RESOURCE_LIST Resources)
{
    ULONG Index;

    for (Index = 0; Resources && Resources->Count && Index < Resources->List[0].PartialResourceList.Count; ++Index)
    {
        if (Resources->List[0].PartialResourceList.PartialDescriptors[Index].Type == CmResourceTypeInterrupt)
        {
            Adapter->InterruptResource = Resources->List[0].PartialResourceList.PartialDescriptors[Index];
            return STATUS_SUCCESS;
        }
    }
    return STATUS_DEVICE_CONFIGURATION_ERROR;
}

static
NTSTATUS
AdrStartDevice(
    _Inout_ PADR_ADAPTER Adapter,
    _In_opt_ PCM_RESOURCE_LIST Resources)
{
    HANDLE Thread;
    NTSTATUS Status;

    if (Adapter->KernelMdl)
        return STATUS_DEVICE_BUSY;
    Status = AdrFindHardware(Adapter);
    if (NT_SUCCESS(Status))
        Status = AdrFindInterrupt(Adapter, Resources);
    if (NT_SUCCESS(Status))
        Status = AdrAllocateShared(Adapter);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomadreno: the graphics block could not be described: %lx\n", Status);
        AdrStop(Adapter);
        return Status;
    }
    Adapter->Stopping = FALSE;
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, AdrStartThread, Adapter);
    if (!NT_SUCCESS(Status))
    {
        AdrStop(Adapter);
        return Status;
    }
    Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode,
                                       (PVOID *)&Adapter->StartThread, NULL);
    ZwClose(Thread);
    return Status;
}

static
NTSTATUS
NTAPI
AdrPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PADR_ADAPTER Adapter = DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    UNICODE_STRING Link = RTL_CONSTANT_STRING(QCOM_ADRENO_DOS_DEVICE_NAME);
    NTSTATUS Status;

    switch (Stack->MinorFunction)
    {
        case IRP_MN_START_DEVICE:
            Status = IoForwardIrpSynchronously(Adapter->Lower, Irp) ? Irp->IoStatus.Status : STATUS_UNSUCCESSFUL;
            if (NT_SUCCESS(Status))
                Status = AdrStartDevice(Adapter, Stack->Parameters.StartDevice.AllocatedResourcesTranslated);
            Irp->IoStatus.Status = Status;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return Status;

        /* The block cannot be started a second time */
        case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_QUERY_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
            IoCompleteRequest(Irp, IO_NO_INCREMENT);
            return STATUS_UNSUCCESSFUL;

        case IRP_MN_SURPRISE_REMOVAL:
        case IRP_MN_STOP_DEVICE:
            AdrStop(Adapter);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_CANCEL_STOP_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE:
            Irp->IoStatus.Status = STATUS_SUCCESS;
            break;

        case IRP_MN_REMOVE_DEVICE:
            IoDeleteSymbolicLink(&Link);
            AdrStop(Adapter);
            AdrForgetMemory(Adapter);
            Irp->IoStatus.Status = STATUS_SUCCESS;
            IoSkipCurrentIrpStackLocation(Irp);
            Status = IoCallDriver(Adapter->Lower, Irp);
            IoDetachDevice(Adapter->Lower);
            IoDeleteDevice(DeviceObject);
            return Status;
    }
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Adapter->Lower, Irp);
}

static
NTSTATUS
NTAPI
AdrPower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PADR_ADAPTER Adapter = DeviceObject->DeviceExtension;

    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(Adapter->Lower, Irp);
}

static
NTSTATUS
NTAPI
AdrPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    PADR_ADAPTER Adapter = DeviceObject->DeviceExtension;

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(Adapter->Lower, Irp);
}

static
NTSTATUS
NTAPI
AdrAddDevice(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PDEVICE_OBJECT Pdo)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(QCOM_ADRENO_DEVICE_NAME);
    UNICODE_STRING Link = RTL_CONSTANT_STRING(QCOM_ADRENO_DOS_DEVICE_NAME);
    PADR_ADAPTER Adapter;
    PDEVICE_OBJECT Fdo;
    NTSTATUS Status;

    Status = IoCreateDevice(DriverObject, sizeof(ADR_ADAPTER), &Name, FILE_DEVICE_VIDEO, FILE_DEVICE_SECURE_OPEN,
                            FALSE, &Fdo);
    if (!NT_SUCCESS(Status))
        return Status;
    Adapter = Fdo->DeviceExtension;
    RtlZeroMemory(Adapter, sizeof(*Adapter));
    Adapter->Self = Fdo;
    Adapter->Pdo = Pdo;
    ExInitializeFastMutex(&Adapter->Lock);
    KeInitializeEvent(&Adapter->FenceEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&Adapter->WorkEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Adapter->HangEvent, SynchronizationEvent, FALSE);
    KeInitializeDpc(&Adapter->FenceDpc, AdrFenceDpc, Adapter);
    KeInitializeSpinLock(&Adapter->QueueLock);
    InitializeListHead(&Adapter->Waiting);
    InitializeListHead(&Adapter->SharedJobs);
    InitializeListHead(&Adapter->ManagementSpace.Tables);
    InitializeListHead(&Adapter->GraphicsSpace.Tables);
    Adapter->Lower = IoAttachDeviceToDeviceStack(Fdo, Pdo);
    if (!Adapter->Lower)
    {
        IoDeleteDevice(Fdo);
        return STATUS_NO_SUCH_DEVICE;
    }
    Status = AdrWatchMemory(Adapter);
    if (NT_SUCCESS(Status))
    {
        Status = IoCreateSymbolicLink(&Link, &Name);
        if (!NT_SUCCESS(Status))
            AdrForgetMemory(Adapter);
    }
    if (!NT_SUCCESS(Status))
    {
        IoDetachDevice(Adapter->Lower);
        IoDeleteDevice(Fdo);
        return Status;
    }
    Fdo->Flags |= DO_POWER_PAGABLE;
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
        DriverObject->MajorFunction[Index] = AdrPassThrough;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = AdrCreate;
    DriverObject->MajorFunction[IRP_MJ_CLEANUP] = AdrCleanup;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = AdrClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = AdrDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_PNP] = AdrPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER] = AdrPower;
    DriverObject->DriverExtension->AddDevice = AdrAddDevice;
    return STATUS_SUCCESS;
}
