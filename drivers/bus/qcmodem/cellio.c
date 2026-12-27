/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What programs and the network adapter see of the cellular radio
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_CELL_LINK               L"\\DosDevices\\" QCCELL_DEVICE_NAME

static
VOID
QcmLockNetwork(
    _In_ PQCM_DEVICE Device)
{
    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    KeWaitForSingleObject(&Device->NetworkLock, Executive, KernelMode, FALSE, NULL);
}

static
VOID
QcmUnlockNetwork(
    _In_ PQCM_DEVICE Device)
{
    KeReleaseMutex(&Device->NetworkLock, FALSE);
}

/* The cellular code calls these on the thread */

VOID
QcmCellChanged(
    _Inout_ PQCM_LINK Link)
{
    PQCM_DEVICE Device = Link->Owner;
    PQCCELL_STATUS Status = &Link->Cell.Status;
    KIRQL Irql;

    KeAcquireSpinLock(&Device->CellLock, &Irql);
    RtlCopyMemory(Status->RequestDone, Device->CellStatus.RequestDone, sizeof(Status->RequestDone));
    RtlCopyMemory(Status->RequestError, Device->CellStatus.RequestError, sizeof(Status->RequestError));
    Status->MessageCount = Device->CellStatus.MessageCount;
    Device->CellStatus = *Status;
    KeReleaseSpinLock(&Device->CellLock, Irql);
    Device->NetworkIsNew = TRUE;
}

BOOLEAN
QcmCellMessage(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Pdu,
    _In_ ULONG Length)
{
    PQCM_DEVICE Device = Link->Owner;
    PQCCELL_MESSAGE Message;
    BOOLEAN Kept = FALSE;
    KIRQL Irql;

    ASSERT(Length <= QCCELL_PDU_MAXIMUM);
    KeAcquireSpinLock(&Device->CellLock, &Irql);
    if (Device->CellStatus.MessageCount < QCM_CELL_MESSAGE_COUNT)
    {
        Message = &Device->Messages[(Device->FirstMessage + Device->CellStatus.MessageCount) % QCM_CELL_MESSAGE_COUNT];
        Message->Length = (UCHAR)Length;
        RtlCopyMemory(Message->Pdu, Pdu, Length);
        ++Device->CellStatus.MessageCount;
        Kept = TRUE;
    }
    KeReleaseSpinLock(&Device->CellLock, Irql);
    return Kept;
}

VOID
QcmCellRequestDone(
    _Inout_ PQCM_LINK Link,
    ULONG Class,
    _In_ ULONG Error)
{
    PQCM_DEVICE Device = Link->Owner;
    KIRQL Irql;

    ASSERT(Class < QCCELL_REQUEST_CLASSES);
    KeAcquireSpinLock(&Device->CellLock, &Irql);
    ASSERT(Device->CellRequests[Class].Runs);
    Device->CellRequests[Class].Runs = FALSE;
    Device->CellStatus.RequestDone[Class] = Device->CellRequests[Class].Number;
    Device->CellStatus.RequestError[Class] = Error;
    KeReleaseSpinLock(&Device->CellLock, Irql);
}

static
VOID
QcmCellPacket(
    _In_opt_ PVOID Context,
    _In_ ULONG Network,
    _In_reads_bytes_(Length) const UCHAR *Packet,
    _In_ ULONG Length)
{
    PQCM_DEVICE Device = Context;

    /* The modem handles those of its own connections itself */
    if (Network == QCM_NUMBER_DATA && Device->NetworkPacket)
        Device->NetworkPacket(Device->NetworkContext, Packet, Length);
}

static
VOID
QcmCellRunRequest(
    _Inout_ PQCM_DEVICE Device,
    ULONG Class)
{
    PQCM_CLIENT_REQUEST Slot = &Device->CellRequests[Class];
    QCCELL_REQUEST Request;
    NTSTATUS Status = STATUS_DEVICE_NOT_READY;
    BOOLEAN Waits;
    KIRQL Irql;

    KeAcquireSpinLock(&Device->CellLock, &Irql);
    Waits = Slot->Waits;
    if (Waits)
    {
        ASSERT(!Slot->Runs);
        Request = Slot->Request;
        Slot->Waits = FALSE;
        Slot->Runs = TRUE;
    }
    KeReleaseSpinLock(&Device->CellLock, Irql);
    if (!Waits)
        return;

    if (!Device->Failed)
    {
        switch (Request.Kind)
        {
            case QccellDial:
                Status = QcmCellDial(&Device->Link, Request.Number);
                break;

            case QccellAnswer:
                Status = QcmCellAnswer(&Device->Link, (UCHAR)Request.Call);
                break;

            case QccellEnd:
                Status = QcmCellEnd(&Device->Link, (UCHAR)Request.Call);
                break;

            case QccellSendMessage:
                Status = QcmCellSendMessage(&Device->Link, Request.Pdu, Request.Length);
                break;
        }
    }
    if (!NT_SUCCESS(Status))
        QcmCellRequestDone(&Device->Link, Class, QCM_ERROR_NOT_SENT);
}

VOID
QcmCellHandleClients(
    _Inout_ PQCM_DEVICE Device)
{
    QCCELL_SETTINGS Settings;
    BOOLEAN New;
    ULONG Class;
    KIRQL Irql;

    KeAcquireSpinLock(&Device->CellLock, &Irql);
    New = Device->CellSettingsAreNew;
    Device->CellSettingsAreNew = FALSE;
    Settings = Device->CellSettings;
    KeReleaseSpinLock(&Device->CellLock, Irql);
    if (New)
        QcmCellSet(&Device->Link, &Settings);
    for (Class = 0; Class < QCCELL_REQUEST_CLASSES; ++Class)
        QcmCellRunRequest(Device, Class);
    if (!Device->NetworkIsNew)
        return;
    QcmLockNetwork(Device);
    Device->NetworkIsNew = FALSE;
    if (Device->NetworkState)
    {
        KeAcquireSpinLock(&Device->CellLock, &Irql);
        Device->NetworkStatus = Device->CellStatus;
        KeReleaseSpinLock(&Device->CellLock, Irql);
        Device->NetworkStatus.Failed = Device->Failed;
        Device->NetworkState(Device->NetworkContext, &Device->NetworkStatus, &Device->Link.Cell.Identity);
    }
    QcmUnlockNetwork(Device);
}

BOOLEAN
QcmCellPollPackets(
    _Inout_ PQCM_DEVICE Device)
{
    PIPA_DEVICE Ipa = &Device->Link.Ipa;
    ULONG Count;

    if (!Ipa->Running)
        return FALSE;
    QcmLockNetwork(Device);
    Count = IpaPoll(Ipa);
    QcmUnlockNetwork(Device);
    /* It comes at once if there is something new */
    if (!Count && Device->EngineInterrupt)
        IpaEnableInterrupt(Ipa);
    return Count != 0;
}

VOID
QcmCellInitialize(
    _Inout_ PQCM_DEVICE Device)
{
    KeInitializeMutex(&Device->NetworkLock, 0);
    KeInitializeSpinLock(&Device->CellLock);
    Device->CellSettings.RadioOn = TRUE;
    Device->CellSettings.DataOn = TRUE;
    Device->Link.Cell.Settings = Device->CellSettings;
}

/* Before the engine starts */
VOID
QcmCellSetReceiver(
    _Inout_ PQCM_DEVICE Device)
{
    ASSERT(!Device->Link.Ipa.Running);
    Device->Link.Ipa.Receive = QcmCellPacket;
    Device->Link.Ipa.ReceiveContext = Device;
}

/* Gives the device a name that programs can open */
VOID
QcmCellSetLink(
    _Inout_ PQCM_DEVICE Device,
    _In_ BOOLEAN Create)
{
    UNICODE_STRING Link = RTL_CONSTANT_STRING(QCM_CELL_LINK), Target;
    WCHAR Name[128];
    NTSTATUS Status;
    ULONG Length;

    PAGED_CODE();
    if (!Create)
    {
        if (Device->CellLink)
            IoDeleteSymbolicLink(&Link);
        Device->CellLink = FALSE;
        return;
    }
    ASSERT(!Device->CellLink);
    Status = IoGetDeviceProperty(Device->Pdo, DevicePropertyPhysicalDeviceObjectName, sizeof(Name), Name, &Length);
    if (NT_SUCCESS(Status))
    {
        RtlInitUnicodeString(&Target, Name);
        Status = IoCreateSymbolicLink(&Link, &Target);
    }
    Device->CellLink = NT_SUCCESS(Status);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcmodem: programs cannot use the telephone: %lx\n", Status);
}

static
NTSTATUS
QcmCellTakeRequest(
    _Inout_ PQCM_DEVICE Device,
    _In_ const QCCELL_REQUEST *Request,
    _Out_ PULONG Number)
{
    PQCM_CLIENT_REQUEST Slot = &Device->CellRequests[Request->Kind == QccellSendMessage ? QCCELL_CLASS_MESSAGES : QCCELL_CLASS_CALLS];
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL Irql;

    *Number = 0;
    if (Request->Kind > QccellSendMessage || Request->Number[QCCELL_NUMBER_LENGTH] || Request->Call > MAXUCHAR)
        return STATUS_INVALID_PARAMETER;
    if (Device->Failed || (Request->Kind == QccellDial && !Device->AudioReady))
        return STATUS_DEVICE_NOT_READY;
    KeAcquireSpinLock(&Device->CellLock, &Irql);
    if (Slot->Waits || Slot->Runs)
    {
        Status = STATUS_DEVICE_BUSY;
    }
    else
    {
        Slot->Request = *Request;
        Slot->Waits = TRUE;
        Slot->Number = ++Device->CellRequestNumber;
        *Number = Slot->Number;
    }
    KeReleaseSpinLock(&Device->CellLock, Irql);
    if (NT_SUCCESS(Status))
        KeSetEvent(&Device->WorkEvent, IO_NO_INCREMENT, FALSE);
    return Status;
}

/* Returns STATUS_INVALID_DEVICE_REQUEST if the request is for another driver */
NTSTATUS
QcmCellControl(
    _Inout_ PQCM_DEVICE Device,
    _Inout_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG InputLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputLength = Stack->Parameters.DeviceIoControl.OutputBufferLength, Number;
    PVOID Buffer = Irp->AssociatedIrp.SystemBuffer;
    NTSTATUS Status = STATUS_SUCCESS;
    KIRQL Irql;

    switch (Stack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_QCCELL_GET_STATUS:
            Irp->IoStatus.Information = 0;
            if (OutputLength < sizeof(QCCELL_STATUS))
                return STATUS_BUFFER_TOO_SMALL;
            KeAcquireSpinLock(&Device->CellLock, &Irql);
            RtlCopyMemory(Buffer, &Device->CellStatus, sizeof(QCCELL_STATUS));
            KeReleaseSpinLock(&Device->CellLock, Irql);
            Irp->IoStatus.Information = sizeof(QCCELL_STATUS);
            return STATUS_SUCCESS;

        case IOCTL_QCCELL_REQUEST:
            Irp->IoStatus.Information = 0;
            if (InputLength != sizeof(QCCELL_REQUEST) || OutputLength < sizeof(ULONG))
                return STATUS_INVALID_PARAMETER;
            Status = QcmCellTakeRequest(Device, Buffer, &Number);
            if (NT_SUCCESS(Status))
            {
                RtlCopyMemory(Buffer, &Number, sizeof(Number));
                Irp->IoStatus.Information = sizeof(Number);
            }
            return Status;

        case IOCTL_QCCELL_READ_MESSAGE:
            Irp->IoStatus.Information = 0;
            if (OutputLength < sizeof(QCCELL_MESSAGE))
                return STATUS_BUFFER_TOO_SMALL;
            KeAcquireSpinLock(&Device->CellLock, &Irql);
            if (Device->CellStatus.MessageCount)
            {
                RtlCopyMemory(Buffer, &Device->Messages[Device->FirstMessage], sizeof(QCCELL_MESSAGE));
                Device->FirstMessage = (Device->FirstMessage + 1) % QCM_CELL_MESSAGE_COUNT;
                --Device->CellStatus.MessageCount;
                Irp->IoStatus.Information = sizeof(QCCELL_MESSAGE);
            }
            else
            {
                Status = STATUS_NO_MORE_ENTRIES;
            }
            KeReleaseSpinLock(&Device->CellLock, Irql);
            return Status;
    }
    return STATUS_INVALID_DEVICE_REQUEST;
}

static
NTSTATUS
NTAPI
QcmNetworkAttach(
    _In_ PVOID Context,
    _In_ PQCCELL_STATE_ROUTINE State,
    _In_ PQCCELL_PACKET_ROUTINE Packet,
    _In_ PVOID RoutineContext)
{
    PQCM_DEVICE Device = Context;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();
    QcmLockNetwork(Device);
    if (Device->NetworkState)
    {
        Status = STATUS_DEVICE_BUSY;
    }
    else
    {
        Device->NetworkState = State;
        Device->NetworkPacket = Packet;
        Device->NetworkContext = RoutineContext;
        Device->NetworkIsNew = TRUE;
    }
    QcmUnlockNetwork(Device);
    KeSetEvent(&Device->WorkEvent, IO_NO_INCREMENT, FALSE);
    return Status;
}

static
VOID
NTAPI
QcmNetworkDetach(
    _In_ PVOID Context)
{
    PQCM_DEVICE Device = Context;

    PAGED_CODE();
    QcmLockNetwork(Device);
    Device->NetworkState = NULL;
    Device->NetworkPacket = NULL;
    Device->NetworkContext = NULL;
    QcmUnlockNetwork(Device);
}

static
NTSTATUS
NTAPI
QcmNetworkSend(
    _In_ PVOID Context,
    _In_reads_bytes_(Length) const VOID *Packet,
    _In_ ULONG Length)
{
    PQCM_DEVICE Device = Context;

    if (Device->Failed)
        return STATUS_DEVICE_NOT_READY;
    return IpaSend(&Device->Link.Ipa, QCM_NUMBER_DATA, Packet, Length);
}

static
VOID
NTAPI
QcmNetworkSet(
    _In_ PVOID Context,
    _In_ const QCCELL_SETTINGS *Settings)
{
    PQCM_DEVICE Device = Context;
    KIRQL Irql;

    KeAcquireSpinLock(&Device->CellLock, &Irql);
    Device->CellSettings = *Settings;
    Device->CellSettings.AccessPoint[QCCELL_ACCESS_POINT_LENGTH] = '\0';
    Device->CellSettingsAreNew = TRUE;
    KeReleaseSpinLock(&Device->CellLock, Irql);
    KeSetEvent(&Device->WorkEvent, IO_NO_INCREMENT, FALSE);
}

VOID
QcmFillNetworkInterface(
    _In_ PQCM_DEVICE Device,
    _Out_ PQCCELL_NETWORK_INTERFACE Interface)
{
    Interface->Size = sizeof(*Interface);
    Interface->Version = QCCELL_NETWORK_VERSION;
    Interface->Context = Device;
    Interface->InterfaceReference = QcmReference;
    Interface->InterfaceDereference = QcmDereference;
    Interface->Attach = QcmNetworkAttach;
    Interface->Detach = QcmNetworkDetach;
    Interface->Send = QcmNetworkSend;
    Interface->Set = QcmNetworkSet;
    QcmReference(Device);
}
