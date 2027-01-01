/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What programs and the network adapter see of the cellular radio
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"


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

/* Whoever changes the state empties the queue after that, so no change is missed here */
static
NTSTATUS
NTAPI
QcmWaitInsert(
    _In_ PIO_CSQ Queue,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context)
{
    PQCM_DEVICE Device = CONTAINING_RECORD(Queue, QCM_DEVICE, WaitQueue);
    PULONG Number = Irp->AssociatedIrp.SystemBuffer;
    ULONG Seen = *Number;

    UNREFERENCED_PARAMETER(Context);
    *Number = ReadULongNoFence(&Device->StateNumber);
    if (Device->Stopping || *Number != Seen)
        return STATUS_UNSUCCESSFUL;
    InsertTailList(&Device->WaitList, &Irp->Tail.Overlay.ListEntry);
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
QcmWaitRemove(
    _In_ PIO_CSQ Queue,
    _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Queue);
    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
}

static
PIRP
NTAPI
QcmWaitPeek(
    _In_ PIO_CSQ Queue,
    _In_opt_ PIRP Irp,
    _In_opt_ PVOID File)
{
    PQCM_DEVICE Device = CONTAINING_RECORD(Queue, QCM_DEVICE, WaitQueue);
    PLIST_ENTRY Entry = Irp ? Irp->Tail.Overlay.ListEntry.Flink : Device->WaitList.Flink;

    for (; Entry != &Device->WaitList; Entry = Entry->Flink)
    {
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        if (!File || IoGetCurrentIrpStackLocation(Irp)->FileObject == File)
            return Irp;
    }
    return NULL;
}

_IRQL_raises_(DISPATCH_LEVEL)
_Acquires_lock_(CONTAINING_RECORD(Queue, QCM_DEVICE, WaitQueue)->WaitLock)
static
VOID
NTAPI
QcmWaitAcquire(
    _In_ PIO_CSQ Queue,
    _Out_ PKIRQL Irql)
{
    KeAcquireSpinLock(&CONTAINING_RECORD(Queue, QCM_DEVICE, WaitQueue)->WaitLock, Irql);
}

_IRQL_requires_(DISPATCH_LEVEL)
_Releases_lock_(CONTAINING_RECORD(Queue, QCM_DEVICE, WaitQueue)->WaitLock)
static
VOID
NTAPI
QcmWaitRelease(
    _In_ PIO_CSQ Queue,
    _In_ KIRQL Irql)
{
    KeReleaseSpinLock(&CONTAINING_RECORD(Queue, QCM_DEVICE, WaitQueue)->WaitLock, Irql);
}

static
VOID
NTAPI
QcmWaitCanceled(
    _In_ PIO_CSQ Queue,
    _In_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(Queue);
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

VOID
QcmCellStopWaiting(
    _Inout_ PQCM_DEVICE Device,
    _In_opt_ PFILE_OBJECT File)
{
    PIRP Irp;

    while ((Irp = IoCsqRemoveNextIrp(&Device->WaitQueue, File)) != NULL)
        QcmWaitCanceled(&Device->WaitQueue, Irp);
}

/* Something in the status is new */
static
VOID
QcmCellWake(
    _Inout_ PQCM_DEVICE Device)
{
    ULONG Number;
    KIRQL Irql;
    PIRP Irp;

    KeAcquireSpinLock(&Device->CellLock, &Irql);
    /* Zero is the state that no one has seen */
    if (!++Device->StateNumber)
        ++Device->StateNumber;
    Number = Device->StateNumber;
    KeReleaseSpinLock(&Device->CellLock, Irql);
    while ((Irp = IoCsqRemoveNextIrp(&Device->WaitQueue, NULL)) != NULL)
    {
        RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, &Number, sizeof(Number));
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(Number);
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
}

static
NTSTATUS
QcmCellWait(
    _Inout_ PQCM_DEVICE Device,
    _Inout_ PIRP Irp)
{
    if (Device->Stopping)
        return STATUS_DEVICE_NOT_READY;
    /* The queue only marks the requests that it keeps. Without the mark the program never learns of one that is completed here. */
    IoMarkIrpPending(Irp);
    if (!NT_SUCCESS(IoCsqInsertIrpEx(&Device->WaitQueue, Irp, NULL, NULL)))
    {
        Irp->IoStatus.Status = STATUS_SUCCESS;
        Irp->IoStatus.Information = sizeof(ULONG);
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
    return STATUS_PENDING;
}

/* The cellular code calls these on the thread */

VOID
QcmCellChanged(
    _Inout_ PQCM_LINK Link)
{
    PQCM_DEVICE Device = Link->Owner;
    PCELLRADIO_STATUS Status = &Link->Cell.Status;
    KIRQL Irql;

    KeAcquireSpinLock(&Device->CellLock, &Irql);
    RtlCopyMemory(Status->RequestDone, Device->CellStatus.RequestDone, sizeof(Status->RequestDone));
    RtlCopyMemory(Status->RequestError, Device->CellStatus.RequestError, sizeof(Status->RequestError));
    Status->MessageCount = Device->CellStatus.MessageCount;
    Device->CellStatus = *Status;
    KeReleaseSpinLock(&Device->CellLock, Irql);
    Device->NetworkIsNew = TRUE;
    QcmCellWake(Device);
}

BOOLEAN
QcmCellMessage(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Pdu,
    _In_ ULONG Length)
{
    PQCM_DEVICE Device = Link->Owner;
    PCELLRADIO_MESSAGE Message;
    BOOLEAN Kept = FALSE;
    KIRQL Irql;

    ASSERT(Length <= CELLRADIO_PDU_MAXIMUM);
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
    if (Kept)
        QcmCellWake(Device);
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

    ASSERT(Class < CELLRADIO_REQUEST_CLASSES);
    KeAcquireSpinLock(&Device->CellLock, &Irql);
    ASSERT(Device->CellRequests[Class].Runs);
    Device->CellRequests[Class].Runs = FALSE;
    Device->CellStatus.RequestDone[Class] = Device->CellRequests[Class].Number;
    Device->CellStatus.RequestError[Class] = Error;
    KeReleaseSpinLock(&Device->CellLock, Irql);
    QcmCellWake(Device);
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

/* Returns TRUE while there is a call. After the last one the microphone is no longer muted. */
BOOLEAN
QcmCellFollowCalls(
    _Inout_ PQCM_DEVICE Device)
{
    PCELLRADIO_STATUS Status = &Device->Link.Cell.Status;
    ULONG Index;

    for (Index = 0; Index < CELLRADIO_CALL_COUNT; ++Index)
    {
        if (Status->Calls[Index].State)
            return TRUE;
    }
    if (Status->Muted)
    {
        ASSERT(Device->Audio);
        Device->Audio->Sound.Muted = FALSE;
        Status->Muted = FALSE;
        QcmCellChanged(&Device->Link);
    }
    return FALSE;
}

static
NTSTATUS
QcmCellMute(
    _Inout_ PQCM_DEVICE Device,
    _In_ BOOLEAN Muted)
{
    NTSTATUS Status;

    if (!Device->Audio || !QcmCellFollowCalls(Device))
        return STATUS_DEVICE_NOT_READY;
    Status = QcmSoundMute(Device->Audio, Muted);
    if (!NT_SUCCESS(Status))
        return Status;
    Device->Link.Cell.Status.Muted = Muted;
    QcmCellChanged(&Device->Link);
    QcmCellRequestDone(&Device->Link, CELLRADIO_CLASS_SOUND, 0);
    return STATUS_SUCCESS;
}

static
VOID
QcmCellRunRequest(
    _Inout_ PQCM_DEVICE Device,
    ULONG Class)
{
    PQCM_CLIENT_REQUEST Slot = &Device->CellRequests[Class];
    CELLRADIO_REQUEST Request;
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
            case CellRadioDial:
                Status = QcmCellDial(&Device->Link, Request.Number);
                break;

            case CellRadioAnswer:
                Status = QcmCellAnswer(&Device->Link, (UCHAR)Request.Call);
                break;

            case CellRadioEnd:
                Status = QcmCellEnd(&Device->Link, (UCHAR)Request.Call);
                break;

            case CellRadioSendMessage:
                Status = QcmCellSendMessage(&Device->Link, Request.Pdu, Request.Length);
                break;

            case CellRadioSendTones:
                Status = QcmCellSendTones(&Device->Link, (UCHAR)Request.Call, Request.Number);
                break;

            case CellRadioMute:
                Status = QcmCellMute(Device, Request.Call != 0);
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
    for (Class = 0; Class < CELLRADIO_REQUEST_CLASSES; ++Class)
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
    KeInitializeSpinLock(&Device->WaitLock);
    InitializeListHead(&Device->WaitList);
    IoCsqInitializeEx(&Device->WaitQueue, QcmWaitInsert, QcmWaitRemove, QcmWaitPeek, QcmWaitAcquire, QcmWaitRelease, QcmWaitCanceled);
    Device->StateNumber = 1;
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

static
NTSTATUS
QcmCellTakeRequest(
    _Inout_ PQCM_DEVICE Device,
    _In_ const CELLRADIO_REQUEST *Request,
    _Out_ PULONG Number)
{
    NTSTATUS Status = STATUS_SUCCESS;
    PQCM_CLIENT_REQUEST Slot;
    KIRQL Irql;

    *Number = 0;
    if (Request->Kind > CellRadioMute || Request->Number[CELLRADIO_NUMBER_LENGTH] || Request->Call > MAXUCHAR)
        return STATUS_INVALID_PARAMETER;
    Slot = &Device->CellRequests[Request->Kind == CellRadioSendMessage ? CELLRADIO_CLASS_MESSAGES :
                                 Request->Kind == CellRadioSendTones ? CELLRADIO_CLASS_TONES :
                                 Request->Kind == CellRadioMute ? CELLRADIO_CLASS_SOUND : CELLRADIO_CLASS_CALLS];
    if (Device->Failed || (Request->Kind == CellRadioDial && !Device->AudioReady))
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
        case IOCTL_CELLRADIO_GET_STATUS:
            Irp->IoStatus.Information = 0;
            if (OutputLength < sizeof(CELLRADIO_STATUS))
                return STATUS_BUFFER_TOO_SMALL;
            KeAcquireSpinLock(&Device->CellLock, &Irql);
            RtlCopyMemory(Buffer, &Device->CellStatus, sizeof(CELLRADIO_STATUS));
            KeReleaseSpinLock(&Device->CellLock, Irql);
            Irp->IoStatus.Information = sizeof(CELLRADIO_STATUS);
            return STATUS_SUCCESS;

        case IOCTL_CELLRADIO_REQUEST:
            Irp->IoStatus.Information = 0;
            if (InputLength != sizeof(CELLRADIO_REQUEST) || OutputLength < sizeof(ULONG))
                return STATUS_INVALID_PARAMETER;
            Status = QcmCellTakeRequest(Device, Buffer, &Number);
            if (NT_SUCCESS(Status))
            {
                RtlCopyMemory(Buffer, &Number, sizeof(Number));
                Irp->IoStatus.Information = sizeof(Number);
            }
            return Status;

        case IOCTL_CELLRADIO_READ_MESSAGE:
            Irp->IoStatus.Information = 0;
            if (OutputLength < sizeof(CELLRADIO_MESSAGE))
                return STATUS_BUFFER_TOO_SMALL;
            KeAcquireSpinLock(&Device->CellLock, &Irql);
            if (Device->CellStatus.MessageCount)
            {
                RtlCopyMemory(Buffer, &Device->Messages[Device->FirstMessage], sizeof(CELLRADIO_MESSAGE));
                Device->FirstMessage = (Device->FirstMessage + 1) % QCM_CELL_MESSAGE_COUNT;
                --Device->CellStatus.MessageCount;
                Irp->IoStatus.Information = sizeof(CELLRADIO_MESSAGE);
            }
            else
            {
                Status = STATUS_NO_MORE_ENTRIES;
            }
            KeReleaseSpinLock(&Device->CellLock, Irql);
            return Status;

        case IOCTL_CELLRADIO_WAIT:
            Irp->IoStatus.Information = 0;
            if (InputLength != sizeof(ULONG) || OutputLength < sizeof(ULONG))
                return STATUS_INVALID_PARAMETER;
            return QcmCellWait(Device, Irp);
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
