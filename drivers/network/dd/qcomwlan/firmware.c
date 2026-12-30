/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Follows the firmware in the modem, and reports to the system what the radio did
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "qcomwlan.h"
#include <wdmguid.h>

#define QCW_TICK                    ((LONGLONG)QCW_SECOND / 4)
/* The modem needs some time after the system has started */
#define QCW_SCAN_TIME               (40 * QCW_SECOND)
#define QCW_NETWORK_TIME            (30 * QCW_SECOND)
#define QCW_FIRMWARE_OFF_TIME       (5 * (LONGLONG)QCW_SECOND)
#define QCW_MAXIMUM_RESTARTS        3

VOID
QcwQueueWork(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ ULONG Work)
{
    Adapter->Work |= Work;
    KeSetEvent(&Adapter->WorkEvent, IO_NETWORK_INCREMENT, FALSE);
}

static
VOID
QcwFinishScan(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ BOOLEAN Success)
{
    if (!Adapter->ScanPending || (Adapter->Work & QCW_WORK_SCAN_DONE))
        return;
    Adapter->ScanWaits = FALSE;
    Adapter->ScanSucceeded = Success;
    QcwQueueWork(Adapter, QCW_WORK_SCAN_DONE);
}

/* The radio code calls these with the lock held */

VOID
QcwStateChanged(
    _Inout_ PQCW_DEVICE Device)
{
    PQCW_ADAPTER Adapter = Device->Owner;

    if (Device->State != QcwReady)
    {
        QcwFinishScan(Adapter, FALSE);
        QcwLinkChanged(Device, QcwLinkBroken, 0);
        QcwQueueWork(Adapter, QCW_WORK_FAILED);
        return;
    }
    if (!NT_SUCCESS(QcwCreateInterface(Device, Adapter->Address)) || !NT_SUCCESS(QcwSetDefaults(Device)) || !NT_SUCCESS(QcwSetChannels(Device)))
    {
        QcwFail(Device, "cannot set the radio up");
        return;
    }
    if (Adapter->ScanWaits)
    {
        Adapter->ScanWaits = FALSE;
        if (!NT_SUCCESS(QcwScan(Device)))
            QcwFinishScan(Adapter, FALSE);
    }
    QcwQueueWork(Adapter, QCW_WORK_REST);
}

VOID
QcwScanDone(
    _Inout_ PQCW_DEVICE Device,
    _In_ BOOLEAN Success)
{
    QcwFinishScan(Device->Owner, Success);
    /* A connection can wait for this */
    QcwQueueWork(Device->Owner, QCW_WORK_CONNECTION);
}

VOID
QcwManagementFrame(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Channel,
    _In_ LONG Signal,
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length)
{
    PQCW_ADAPTER Adapter = Device->Owner;
    QCW_NETWORK Network;

    if (QcwParseNetwork(Frame, Length, Channel, Signal, &Network))
    {
        Network.LastSeen = KeQueryInterruptTime();
        QcwAddNetwork(&Adapter->Networks, &Network);
    }
}

static
VOID
NTAPI
QcwDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PQCW_ADAPTER Adapter = Context;
    PQCW_DEVICE Device = &Adapter->Device;

    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    KeAcquireSpinLockAtDpcLevel(&Adapter->Lock);
    if (Device->State != QcwStopped && Device->State != QcwFailed)
    {
        if (QcwPipesPoll(Device))
            KeInsertQueueDpc(Dpc, NULL, NULL);
        else if (Device->State != QcwFailed)
            QcwPipesEnableInterrupts(Device, TRUE);
    }
    KeReleaseSpinLockFromDpcLevel(&Adapter->Lock);
    QcwMoveTraffic(Adapter);
}

/* The firmware does not use the memory any more */
static
VOID
QcwStopDevice(
    _Inout_ PQCW_ADAPTER Adapter)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    if (Adapter->Device.State != QcwStopped)
        QcwStop(&Adapter->Device);
    QcwLinkChanged(&Adapter->Device, QcwLinkBroken, 0);
    Adapter->ArenaUsed = 0;
    Adapter->FirmwareEnabled = FALSE;
    KeReleaseSpinLock(&Adapter->Lock, Irql);
}

static
NTSTATUS
QcwStartDevice(
    _Inout_ PQCW_ADAPTER Adapter)
{
    PQCW_DEVICE Device = &Adapter->Device;
    NTSTATUS Status;
    KIRQL Irql;

    /* The radio starts to read memory with the first buffer it gets */
    Status = QcwOpenStream(Adapter);
    if (NT_SUCCESS(Status))
        Status = QcwConnectInterrupts(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    if (Device->State != QcwStopped)
        Status = STATUS_INVALID_DEVICE_STATE;
    else if (!QcwAllocateMemory(Device, QcwMemorySize(), &Device->Memory))
        Status = STATUS_INSUFFICIENT_RESOURCES;
    else
        Status = QcwStart(Device);
    if (NT_SUCCESS(Status))
        QcwPipesEnableInterrupts(Device, TRUE);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    return Status;
}

static
NTSTATUS
QcwEnableFirmware(
    _Inout_ PQCW_ADAPTER Adapter)
{
    BOOLEAN Enable;
    NTSTATUS Status;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Enable = !Adapter->FirmwareEnabled && !Adapter->FirmwareGone && !Adapter->Resting && !Adapter->Halting &&
             Adapter->Restarts <= QCW_MAXIMUM_RESTARTS;
    if (Enable)
    {
        KeClearEvent(&Adapter->FirmwareOff);
        Adapter->FirmwareEnabled = TRUE;
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    if (!Enable)
        return STATUS_SUCCESS;
    Status = Adapter->Firmware.Enable(Adapter->Firmware.Context, &QcwSetup);
    if (!NT_SUCCESS(Status))
        Adapter->FirmwareEnabled = FALSE;
    return Status;
}

static
VOID
NTAPI
QcwFirmwareEvent(
    _In_ PVOID Context,
    _In_ QCWLAN_EVENT Event)
{
    PQCW_ADAPTER Adapter = Context;
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL Irql;

    PAGED_CODE();
    DPRINT1("qcomwlan: firmware event %d\n", Event);
    if (Event == QcwlanFirmwareRunning)
    {
        Status = QcwStartDevice(Adapter);
    }
    else
    {
        QcwStopDevice(Adapter);
        KeSetEvent(&Adapter->FirmwareOff, IO_NO_INCREMENT, FALSE);
        if (Event == QcwlanFirmwareGone)
        {
            KeAcquireSpinLock(&Adapter->Lock, &Irql);
            Adapter->FirmwareGone = TRUE;
            QcwFinishScan(Adapter, FALSE);
            KeReleaseSpinLock(&Adapter->Lock, Irql);
        }
        else
        {
            Status = QcwEnableFirmware(Adapter);
        }
    }
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomwlan: the radio did not start: %lx\n", Status);
}

static
NTSTATUS
QcwQueryFirmware(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ PDEVICE_OBJECT DeviceObject)
{
    PIO_STACK_LOCATION Stack;
    IO_STATUS_BLOCK Result;
    NTSTATUS Status;
    KEVENT Event;
    PIRP Irp;

    KeInitializeEvent(&Event, NotificationEvent, FALSE);
    Irp = IoBuildSynchronousFsdRequest(IRP_MJ_PNP, DeviceObject, NULL, 0, NULL, &Event, &Result);
    if (!Irp)
        return STATUS_INSUFFICIENT_RESOURCES;
    Irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    Stack = IoGetNextIrpStackLocation(Irp);
    Stack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    Stack->Parameters.QueryInterface.InterfaceType = &GUID_QCWLAN_FIRMWARE;
    Stack->Parameters.QueryInterface.Size = sizeof(Adapter->Firmware);
    Stack->Parameters.QueryInterface.Version = QCWLAN_FIRMWARE_VERSION;
    Stack->Parameters.QueryInterface.Interface = (PINTERFACE)&Adapter->Firmware;
    Status = IoCallDriver(DeviceObject, Irp);
    if (Status == STATUS_PENDING)
    {
        KeWaitForSingleObject(&Event, Executive, KernelMode, FALSE, NULL);
        Status = Result.Status;
    }
    return Status;
}

static
VOID
QcwOpenFirmware(
    _Inout_ PQCW_ADAPTER Adapter)
{
    PDEVICE_OBJECT DeviceObject;
    NTSTATUS Status;

    if (Adapter->FirmwareFile)
        return;
    Status = IoGetDeviceObjectPointer(&Adapter->FirmwareName, FILE_READ_ATTRIBUTES, &Adapter->FirmwareFile, &DeviceObject);
    if (NT_SUCCESS(Status))
    {
        Status = QcwQueryFirmware(Adapter, DeviceObject);
        if (NT_SUCCESS(Status))
        {
            Status = Adapter->Firmware.Attach(Adapter->Firmware.Context, QcwFirmwareEvent, Adapter);
            if (!NT_SUCCESS(Status))
                Adapter->Firmware.InterfaceDereference(Adapter->Firmware.Context);
        }
        if (!NT_SUCCESS(Status))
        {
            ObDereferenceObject(Adapter->FirmwareFile);
            Adapter->FirmwareFile = NULL;
        }
    }
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomwlan: cannot use the modem driver: %lx\n", Status);
}

static
VOID
QcwReportScan(
    _Inout_ PQCW_ADAPTER Adapter)
{
    DOT11_STATUS_INDICATION Confirm = { DOT11_STATUS_SCAN_CONFIRM };
    ULONG64 Now = KeQueryInterruptTime();
    ULONG Count;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Confirm.ndisStatus = Adapter->ScanSucceeded ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE;
    if (Adapter->ScanSucceeded && Now > QCW_NETWORK_TIME)
        QcwForgetNetworks(&Adapter->Networks, Now - QCW_NETWORK_TIME);
    Count = Adapter->Networks.Count;
    Adapter->ScanPending = FALSE;
    Adapter->ScanDeadline = 0;
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    DPRINT1("qcomwlan: scan finished with %lx, %lu networks\n", Confirm.ndisStatus, Count);
    QcwIndicate(Adapter, NDIS_STATUS_DOT11_SCAN_CONFIRM, &Confirm, sizeof(Confirm));
}

static
VOID
QcwRestart(
    _Inout_ PQCW_ADAPTER Adapter)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    if (Adapter->Device.State == QcwFailed)
        QcwPipesEnableInterrupts(&Adapter->Device, FALSE);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    if (!Adapter->FirmwareFile || Adapter->FirmwareGone)
        return;
    ++Adapter->Restarts;
    DPRINT1("qcomwlan: restart %lu of the radio\n", Adapter->Restarts);
    /* It is enabled again when it reports that it is off */
    Adapter->Firmware.Disable(Adapter->Firmware.Context);
}

/* Without a network the radio has nothing to do while the display is off. It is only switched off when it is ready, so that
 * the firmware always reports that it is off: if the display came on before that, the radio starts again then. */
static
VOID
QcwUpdateRest(
    _Inout_ PQCW_ADAPTER Adapter)
{
    BOOLEAN Rest, Resting;
    NTSTATUS Status;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Resting = Adapter->Resting;
    Rest = Adapter->DisplayOff && (Resting || (Adapter->Device.State == QcwReady && Adapter->Connection == QcwConnectionNone &&
                                               Adapter->Device.Link.State == QcwLinkIdle));
    Adapter->Resting = Rest;
    if (Rest && !Resting)
        QcwFinishScan(Adapter, FALSE);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    if (Rest == Resting)
        return;
    DPRINT1("qcomwlan: the radio %s\n", Rest ? "rests" : "starts again");
    if (Rest)
    {
        Adapter->Firmware.Disable(Adapter->Firmware.Context);
        return;
    }
    Status = QcwEnableFirmware(Adapter);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomwlan: the radio did not start again: %lx\n", Status);
}

static
NTSTATUS
NTAPI
QcwDisplayChanged(
    _In_ LPCGUID Setting,
    _In_reads_bytes_(Length) PVOID Value,
    _In_ ULONG Length,
    _Inout_opt_ PVOID Context)
{
    PQCW_ADAPTER Adapter = Context;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Setting);
    if (Length < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Adapter->DisplayOff = *(PULONG)Value == PowerMonitorOff;
    QcwQueueWork(Adapter, QCW_WORK_REST);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    return STATUS_SUCCESS;
}

/* The caller holds the lock */
static
BOOLEAN
QcwHasDeadline(
    _In_ PQCW_ADAPTER Adapter)
{
    return Adapter->ScanDeadline || Adapter->Connection == QcwConnectionWanted ||
           (Adapter->Device.Link.State != QcwLinkIdle && Adapter->Device.Link.State != QcwLinkUp);
}

static
VOID
NTAPI
QcwThread(
    _In_ PVOID Context)
{
    PQCW_ADAPTER Adapter = Context;
    LARGE_INTEGER Tick;
    BOOLEAN Timed = FALSE;
    ULONG Work;
    KIRQL Irql;

    Tick.QuadPart = -QCW_TICK;
    while (!Adapter->Halting)
    {
        KeWaitForSingleObject(&Adapter->WorkEvent, Executive, KernelMode, FALSE, Timed ? &Tick : NULL);
        KeAcquireSpinLock(&Adapter->Lock, &Irql);
        if (Adapter->ScanDeadline && KeQueryInterruptTime() > Adapter->ScanDeadline)
            QcwFinishScan(Adapter, FALSE);
        QcwLinkTick(&Adapter->Device);
        if (Adapter->Connection == QcwConnectionWanted)
            Adapter->Work |= QCW_WORK_CONNECTION;
        Work = Adapter->Work;
        Adapter->Work = 0;
        KeReleaseSpinLock(&Adapter->Lock, Irql);

        if (Work & QCW_WORK_FIRMWARE_FOUND)
            QcwOpenFirmware(Adapter);
        if (Work & QCW_WORK_FAILED)
            QcwRestart(Adapter);
        if (Work & QCW_WORK_SCAN_DONE)
            QcwReportScan(Adapter);
        if (Work & QCW_WORK_CONNECTION)
            QcwUpdateConnection(Adapter);
        if (Work & QCW_WORK_REST)
            QcwUpdateRest(Adapter);
        KeAcquireSpinLock(&Adapter->Lock, &Irql);
        Timed = QcwHasDeadline(Adapter);
        KeReleaseSpinLock(&Adapter->Lock, Irql);
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* Opening the device has to wait until this has returned */
static
NTSTATUS
NTAPI
QcwInterfaceChanged(
    _In_ PVOID Notification,
    _In_ PVOID Context)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION Change = Notification;
    PQCW_ADAPTER Adapter = Context;
    KIRQL Irql;

    PAGED_CODE();
    if (!IsEqualGUID(&Change->Event, &GUID_DEVICE_INTERFACE_ARRIVAL) || Adapter->FirmwareName.Buffer)
        return STATUS_SUCCESS;
    Adapter->FirmwareName.Buffer = ExAllocatePoolWithTag(NonPagedPool, Change->SymbolicLinkName->Length, QCW_TAG);
    if (!Adapter->FirmwareName.Buffer)
        return STATUS_SUCCESS;
    Adapter->FirmwareName.MaximumLength = Change->SymbolicLinkName->Length;
    RtlCopyUnicodeString(&Adapter->FirmwareName, Change->SymbolicLinkName);
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    QcwQueueWork(Adapter, QCW_WORK_FIRMWARE_FOUND);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    return STATUS_SUCCESS;
}

NTSTATUS
QcwStartFirmware(
    _Inout_ PQCW_ADAPTER Adapter)
{
    NTSTATUS Status;
    HANDLE Thread;

    KeInitializeEvent(&Adapter->WorkEvent, SynchronizationEvent, FALSE);
    KeInitializeEvent(&Adapter->FirmwareOff, NotificationEvent, TRUE);
    KeInitializeDpc(&Adapter->Dpc, QcwDpc, Adapter);
    /* On one processor, so that frames stay in order */
    KeSetTargetProcessorDpc(&Adapter->Dpc, 0);
    Status = PsCreateSystemThread(&Thread, THREAD_ALL_ACCESS, NULL, NULL, NULL, QcwThread, Adapter);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ObReferenceObjectByHandle(Thread, SYNCHRONIZE, *PsThreadType, KernelMode, (PVOID *)&Adapter->Thread, NULL);
    ASSERT(NT_SUCCESS(Status));
    ZwClose(Thread);
    Status = PoRegisterPowerSettingCallback(NULL, &GUID_CONSOLE_DISPLAY_STATE, QcwDisplayChanged, Adapter, &Adapter->DisplayWatch);
    if (!NT_SUCCESS(Status))
    {
        Adapter->DisplayWatch = NULL;
        DPRINT1("qcomwlan: the radio stays on while the display is off: %lx\n", Status);
    }
    return IoRegisterPlugPlayNotification(EventCategoryDeviceInterfaceChange, PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_INTERFACES,
                                          (PVOID)&GUID_QCWLAN_FIRMWARE, QcwDriverObject, QcwInterfaceChanged, Adapter, &Adapter->Notification);
}

VOID
QcwStopFirmware(
    _Inout_ PQCW_ADAPTER Adapter)
{
    LARGE_INTEGER Timeout;

    PAGED_CODE();
    Adapter->Halting = TRUE;
    if (Adapter->DisplayWatch)
        PoUnregisterPowerSettingCallback(Adapter->DisplayWatch);
    if (Adapter->Notification)
        IoUnregisterPlugPlayNotification(Adapter->Notification);
    if (Adapter->Thread)
    {
        KeSetEvent(&Adapter->WorkEvent, IO_NO_INCREMENT, FALSE);
        KeWaitForSingleObject(Adapter->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Adapter->Thread);
    }
    if (Adapter->FirmwareFile)
    {
        if (Adapter->FirmwareEnabled)
        {
            Timeout.QuadPart = -QCW_FIRMWARE_OFF_TIME;
            Adapter->Firmware.Disable(Adapter->Firmware.Context);
            if (KeWaitForSingleObject(&Adapter->FirmwareOff, Executive, KernelMode, FALSE, &Timeout) != STATUS_SUCCESS)
                DPRINT1("qcomwlan: the firmware did not stop\n");
        }
        Adapter->Firmware.Detach(Adapter->Firmware.Context);
        Adapter->Firmware.InterfaceDereference(Adapter->Firmware.Context);
        ObDereferenceObject(Adapter->FirmwareFile);
    }
    QcwDisconnectInterrupts(Adapter);
    if (Adapter->FirmwareName.Buffer)
        ExFreePoolWithTag(Adapter->FirmwareName.Buffer, QCW_TAG);
}

NDIS_STATUS
QcwRequestScan(
    _Inout_ PQCW_ADAPTER Adapter)
{
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    if (!Adapter->RadioOn || Adapter->FirmwareGone || Adapter->Resting)
    {
        Status = NDIS_STATUS_DOT11_POWER_STATE_INVALID;
    }
    else if (Adapter->ScanPending || Adapter->Device.Scanning || Adapter->Connection == QcwConnectionWanted || Adapter->Connection == QcwConnectionJoining)
    {
        Status = NDIS_STATUS_DOT11_MEDIA_IN_USE;
    }
    else if (Adapter->Device.State == QcwReady && !NT_SUCCESS(QcwScan(&Adapter->Device)))
    {
        Status = NDIS_STATUS_FAILURE;
    }
    else
    {
        Adapter->ScanPending = TRUE;
        Adapter->ScanWaits = Adapter->Device.State != QcwReady;
        Adapter->ScanDeadline = KeQueryInterruptTime() + QCW_SCAN_TIME;
        KeSetEvent(&Adapter->WorkEvent, IO_NO_INCREMENT, FALSE);
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    return Status;
}
