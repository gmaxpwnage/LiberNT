/*
 * PROJECT:     LiberNT Qualcomm Bluetooth
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     BTHX radio PDO, H4 receive queues and in-band sleep
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcah4.h"
#include "h4.h"
#include "stream.h"
#define NDEBUG
#include <debug.h>

#define QCA_HEADER FIELD_OFFSET(BTHX_HCI_READ_WRITE_CONTEXT, Data)
#define QCA_DEPTH 16

typedef struct _QCA_RING
{
    WDFQUEUE Reads;
    QCA_FRAME Frames[QCA_DEPTH];
    ULONG Head, Count;
} QCA_RING;

typedef struct _QCA_RADIO
{
    QCA_DEVICE *Parent;
    HANDLE Thread;
    KEVENT Stop, Work;
    WDFQUEUE Writes;
    QCA_RING Events, Acl;
    QCA_FRAME Rx;
    BOOLEAN Awake;
    UCHAR Tx[QCA_FRAME_SIZE + 1];
} QCA_RADIO;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(QCA_RADIO, QcaRadio)

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD QcaAdd;
static EVT_WDF_WORKITEM QcaOpenLater;
static EVT_WDF_DEVICE_D0_ENTRY QcaStart;
static EVT_WDF_DEVICE_D0_EXIT QcaStop;
static EVT_WDF_DEVICE_D0_ENTRY QcaRadioStart;
static EVT_WDF_DEVICE_D0_EXIT QcaRadioStop;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL QcaIoctl;
static KSTART_ROUTINE QcaWorker;

static NTSTATUS
QcaBuffer(WDFREQUEST Request, BOOLEAN Output, size_t Minimum, PVOID *Buffer)
{
    WDFMEMORY Memory;
    size_t Length;
    NTSTATUS Status;

    Status = Output ? WdfRequestRetrieveOutputMemory(Request, &Memory) :
                      WdfRequestRetrieveInputMemory(Request, &Memory);
    if (!NT_SUCCESS(Status))
        return Status;
    *Buffer = WdfMemoryGetBuffer(Memory, &Length);
    return Length >= Minimum ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
}

static VOID
QcaDeliver(QCA_RING *Ring)
{
    WDFREQUEST Request;
    PVOID Output;
    PBTHX_HCI_READ_WRITE_CONTEXT Packet;
    QCA_FRAME *Frame;
    NTSTATUS Status;

    while (Ring->Count && NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Ring->Reads, &Request)))
    {
        ASSERT(Ring->Head < QCA_DEPTH);
        Frame = &Ring->Frames[Ring->Head];
        Status = QcaBuffer(Request, TRUE, QCA_HEADER + Frame->Used, &Output);
        if (!NT_SUCCESS(Status))
        {
            WdfRequestComplete(Request, Status);
            continue;
        }
        Packet = Output;
        Packet->Type = Frame->Type;
        Packet->DataLen = Frame->Used;
        RtlCopyMemory(Packet->Data, Frame->Data, Frame->Used);
        Ring->Head = (Ring->Head + 1) % QCA_DEPTH;
        Ring->Count--;
        WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, QCA_HEADER + Frame->Used);
    }
}

static BOOLEAN
QcaSignal(QCA_RADIO *Radio, UCHAR Byte)
{
    return QcaSend(Radio->Parent->Port, &Byte, 1);
}

static NTSTATUS
QcaPump(QCA_RADIO *Radio)
{
    PULONG Port = Radio->Parent->Port;
    ULONG Count, Word, Fifo, Size, Index;
    QCA_RING *Ring;
    QCA_FRAME *Frame = &Radio->Rx;

    for (Count = 0; Count < 128; ++Count)
    {
        Fifo = READ_REGISTER_ULONG(Port + 0x804 / 4);
        if (!(Fifo & 0x1ffffffu))
            break;
        Size = 4;
        if ((Fifo & 0x81ffffffu) == 0x80000001u && (Fifo & 0x70000000u))
            Size = (Fifo >> 28u) & 7u;
        if (Size > 4)
            return STATUS_DEVICE_DATA_ERROR;
        Word = READ_REGISTER_ULONG(Port + 0x780 / 4);
        if (Fifo & 0x80000000u)
            WRITE_REGISTER_ULONG(Port + 0x648 / 4, 1u << 27u);
        for (Index = 0; Index < Size; ++Index, Word >>= 8u)
        {
            switch (QcaReceive(Frame, (UCHAR)Word))
            {
                case QcaRxReady:
                    Ring = Frame->Type == HciPacketEvent ? &Radio->Events : &Radio->Acl;
                    if (Ring->Count == QCA_DEPTH)
                        return STATUS_DATA_OVERRUN;
                    Ring->Frames[(Ring->Head + Ring->Count) % QCA_DEPTH] = *Frame;
                    Ring->Count++;
                    Frame->Type = 0;
                    QcaDeliver(Ring);
                    break;
                case QcaRxWake:
                    if (!QcaSignal(Radio, 0xfc))
                        return STATUS_IO_TIMEOUT;
                    break;
                case QcaRxAck:
                    Radio->Awake = TRUE;
                    break;
                case QcaRxError:
                    return STATUS_DEVICE_PROTOCOL_ERROR;
                case QcaRxSleep:
                case QcaRxMore:
                    break;
            }
        }
    }
    return STATUS_SUCCESS;
}

static VOID
QcaPause(VOID)
{
    LARGE_INTEGER Interval;

    Interval.QuadPart = -10000;
    KeDelayExecutionThread(KernelMode, FALSE, &Interval);
}

static NTSTATUS
QcaTransmit(QCA_RADIO *Radio, WDFREQUEST Request, PULONG Written)
{
    PBTHX_HCI_READ_WRITE_CONTEXT Packet;
    PVOID Input, Output;
    ULONG Attempt;
    NTSTATUS Status;

    Status = QcaBuffer(Request, FALSE, QCA_HEADER, &Input);
    if (!NT_SUCCESS(Status))
        return Status;
    Packet = Input;
    if (Packet->DataLen > QCA_FRAME_SIZE)
        return STATUS_INVALID_BUFFER_SIZE;
    Status = QcaBuffer(Request, FALSE, QCA_HEADER + Packet->DataLen, &Input);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Packet->Type == HciPacketCommand)
    {
        if (Packet->DataLen < 3 || Packet->DataLen != 3u + Packet->Data[2])
            return STATUS_INVALID_PARAMETER;
    }
    else if (Packet->Type != HciPacketAclData || Packet->DataLen < 4 ||
             Packet->DataLen != 4u + QcaGet16(Packet->Data + 2))
        return STATUS_INVALID_PARAMETER;
    Status = QcaBuffer(Request, TRUE, sizeof(ULONG), &Output);
    if (!NT_SUCCESS(Status))
        return Status;

    for (Attempt = 0; !Radio->Awake && Attempt < 5; ++Attempt)
    {
        ULONGLONG Start = KeQueryInterruptTime();

        if (!QcaSignal(Radio, 0xfd))
            return STATUS_IO_TIMEOUT;
        do
        {
            QcaPause();
            Status = QcaPump(Radio);
            if (!NT_SUCCESS(Status))
                return Status;
        } while (!Radio->Awake && KeQueryInterruptTime() - Start < 1000000);
    }
    if (!Radio->Awake)
    {
        DPRINT1("qcah4: wake not acknowledged\n");
        return STATUS_IO_TIMEOUT;
    }

    Radio->Tx[0] = Packet->Type;
    RtlCopyMemory(Radio->Tx + 1, Packet->Data, Packet->DataLen);
    if (!QcaSend(Radio->Parent->Port, Radio->Tx, Packet->DataLen + 1))
        return STATUS_IO_TIMEOUT;
    *Written = Packet->DataLen;
    *(PULONG)Output = *Written;
    return STATUS_SUCCESS;
}

static VOID NTAPI
QcaWorker(PVOID Parameter)
{
    QCA_RADIO *Radio = Parameter;
    LARGE_INTEGER Delay;
    WDFREQUEST Request;
    NTSTATUS Status;
    ULONG Written;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    Delay.QuadPart = -10000;
    while (!KeReadStateEvent(&Radio->Stop))
    {
        QcaDeliver(&Radio->Events);
        QcaDeliver(&Radio->Acl);
        Status = QcaPump(Radio);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("qcah4: RX failure %lx\n", Status);
            WdfDeviceSetFailed(Radio->Parent->Child, WdfDeviceFailedAttemptRestart);
            break;
        }
        if (NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Radio->Writes, &Request)))
        {
            Written = 0;
            Status = QcaTransmit(Radio, Request, &Written);
            if (!NT_SUCCESS(Status))
                DPRINT1("qcah4: TX failure %lx\n", Status);
            WdfRequestCompleteWithInformation(Request, Status, Written ? sizeof(ULONG) : 0);
            if (Status == STATUS_DEVICE_PROTOCOL_ERROR || Status == STATUS_DATA_OVERRUN ||
                Status == STATUS_DEVICE_DATA_ERROR)
            {
                WdfDeviceSetFailed(Radio->Parent->Child, WdfDeviceFailedAttemptRestart);
                break;
            }
            continue;
        }
        KeWaitForSingleObject(&Radio->Work, Executive, KernelMode, FALSE, &Delay);
    }
    if (Radio->Awake)
        QcaSignal(Radio, 0xfe);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID NTAPI
QcaIoctl(WDFQUEUE Queue, WDFREQUEST Request, size_t OutLength, size_t InLength, ULONG Code)
{
    QCA_RADIO *Radio = QcaRadio(WdfIoQueueGetDevice(Queue));
    NTSTATUS Status = STATUS_NOT_SUPPORTED;
    WDFQUEUE Target = NULL;
    PVOID Buffer;
    ULONG Size = 0;
    PBTHX_CAPABILITIES Capabilities;

    UNREFERENCED_PARAMETER(OutLength);
    UNREFERENCED_PARAMETER(InLength);
    if (WdfRequestGetRequestorMode(Request) != KernelMode)
    {
        WdfRequestComplete(Request, STATUS_ACCESS_DENIED);
        return;
    }
    switch (Code)
    {
        case IOCTL_BTHX_GET_VERSION:
            Status = QcaBuffer(Request, TRUE, sizeof(BTHX_VERSION), &Buffer);
            if (NT_SUCCESS(Status))
            {
                ((PBTHX_VERSION)Buffer)->Version = BTHX_DDI_VERSION_1;
                Size = sizeof(BTHX_VERSION);
            }
            break;
        case IOCTL_BTHX_SET_VERSION:
            Status = QcaBuffer(Request, FALSE, sizeof(BTHX_VERSION), &Buffer);
            if (NT_SUCCESS(Status) && ((PBTHX_VERSION)Buffer)->Version != BTHX_DDI_VERSION_1)
                Status = STATUS_NOT_SUPPORTED;
            break;
        case IOCTL_BTHX_QUERY_CAPABILITIES:
            Status = QcaBuffer(Request, TRUE, sizeof(BTHX_CAPABILITIES), &Buffer);
            if (NT_SUCCESS(Status))
            {
                Capabilities = Buffer;
                Size = sizeof(*Capabilities);
                RtlZeroMemory(Buffer, Size);
                Capabilities->MaxAclTransferInSize = QCA_ACL_SIZE;
                Capabilities->ScoSupport = ScoSupportNone;
            }
            break;
        case IOCTL_BTHX_WRITE_HCI:
            Target = Radio->Writes;
            break;
        case IOCTL_BTHX_READ_HCI:
            Status = QcaBuffer(Request, FALSE, sizeof(ULONG), &Buffer);
            if (!NT_SUCCESS(Status))
                break;
            if (*(PULONG)Buffer == HciPacketEvent)
                Target = Radio->Events.Reads;
            else if (*(PULONG)Buffer == HciPacketAclData)
                Target = Radio->Acl.Reads;
            else
                Status = STATUS_INVALID_PARAMETER;
            break;
        default:
            break;
    }
    if (Target)
    {
        Status = WdfRequestForwardToIoQueue(Request, Target);
        if (NT_SUCCESS(Status))
        {
            KeSetEvent(&Radio->Work, IO_NO_INCREMENT, FALSE);
            return;
        }
    }
    WdfRequestCompleteWithInformation(Request, Status, Size);
}

static NTSTATUS NTAPI
QcaRadioStart(WDFDEVICE Device, WDF_POWER_DEVICE_STATE State)
{
    QCA_RADIO *Radio = QcaRadio(Device);
    OBJECT_ATTRIBUTES Attributes;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(State);
    ASSERT(!Radio->Thread);
    ASSERT(Radio->Parent->Configured);
    Radio->Events.Head = Radio->Events.Count = 0;
    Radio->Acl.Head = Radio->Acl.Count = 0;
    Radio->Rx.Type = 0;
    Radio->Awake = FALSE;
    KeInitializeEvent(&Radio->Stop, NotificationEvent, FALSE);
    KeInitializeEvent(&Radio->Work, SynchronizationEvent, FALSE);
    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = PsCreateSystemThread(&Radio->Thread, SYNCHRONIZE, &Attributes, NULL, NULL, QcaWorker, Radio);
    return Status;
}

static NTSTATUS NTAPI
QcaRadioStop(WDFDEVICE Device, WDF_POWER_DEVICE_STATE State)
{
    QCA_RADIO *Radio = QcaRadio(Device);

    UNREFERENCED_PARAMETER(State);
    if (Radio->Thread)
    {
        KeSetEvent(&Radio->Stop, IO_NO_INCREMENT, FALSE);
        KeSetEvent(&Radio->Work, IO_NO_INCREMENT, FALSE);
        ZwWaitForSingleObject(Radio->Thread, FALSE, NULL);
        ZwClose(Radio->Thread);
        Radio->Thread = NULL;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS
QcaCreateRadio(WDFDEVICE Device)
{
    DECLARE_CONST_UNICODE_STRING(Id, L"QCAH4\\WCN3990");
    DECLARE_CONST_UNICODE_STRING(Compatible, L"MS_BTHX_BTHMINI");
    DECLARE_CONST_UNICODE_STRING(Instance, L"00");
    WDF_PNPPOWER_EVENT_CALLBACKS Callbacks;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_IO_QUEUE_CONFIG Config;
    PWDFDEVICE_INIT Init;
    WDFDEVICE Child;
    WDFQUEUE Queue;
    QCA_RADIO *Radio;
    NTSTATUS Status;

    Init = WdfPdoInitAllocate(Device);
    if (!Init)
        return STATUS_INSUFFICIENT_RESOURCES;
    WdfDeviceInitSetDeviceType(Init, FILE_DEVICE_BLUETOOTH);
    Status = WdfPdoInitAssignDeviceID(Init, &Id);
    if (NT_SUCCESS(Status))
        Status = WdfPdoInitAddHardwareID(Init, &Id);
    if (NT_SUCCESS(Status))
        Status = WdfPdoInitAddCompatibleID(Init, &Compatible);
    if (NT_SUCCESS(Status))
        Status = WdfPdoInitAssignInstanceID(Init, &Instance);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&Callbacks);
    Callbacks.EvtDeviceD0Entry = QcaRadioStart;
    Callbacks.EvtDeviceD0Exit = QcaRadioStop;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &Callbacks);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, QCA_RADIO);
    Attributes.ExecutionLevel = WdfExecutionLevelPassive;
    if (NT_SUCCESS(Status))
        Status = WdfDeviceCreate(&Init, &Attributes, &Child);
    if (!NT_SUCCESS(Status))
    {
        if (Init)
            WdfDeviceInitFree(Init);
        return Status;
    }
    Radio = QcaRadio(Child);
    Radio->Parent = QcaDevice(Device);
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&Config, WdfIoQueueDispatchParallel);
    Config.EvtIoDeviceControl = QcaIoctl;
    Config.EvtIoInternalDeviceControl = QcaIoctl;
    Status = WdfIoQueueCreate(Child, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Queue);
    WDF_IO_QUEUE_CONFIG_INIT(&Config, WdfIoQueueDispatchManual);
    if (NT_SUCCESS(Status))
        Status = WdfIoQueueCreate(Child, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Radio->Events.Reads);
    if (NT_SUCCESS(Status))
        Status = WdfIoQueueCreate(Child, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Radio->Acl.Reads);
    if (NT_SUCCESS(Status))
        Status = WdfIoQueueCreate(Child, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Radio->Writes);
    if (NT_SUCCESS(Status))
        Status = WdfFdoAddStaticChild(Device, Child);
    if (!NT_SUCCESS(Status))
    {
        WdfObjectDelete(Child);
        return Status;
    }
    QcaDevice(Device)->Child = Child;
    IoInvalidateDeviceRelations(WdfDeviceWdmGetPhysicalDevice(Device), BusRelations);
    return STATUS_SUCCESS;
}

/* The firmware takes about 17 s at this speed, and Plug and Play starts no other device while a start routine runs */
static VOID NTAPI
QcaOpenLater(WDFWORKITEM Item)
{
    WDFDEVICE Device = WdfWorkItemGetParentObject(Item);
    QCA_DEVICE *Dev = QcaDevice(Device);
    NTSTATUS Status;

    ASSERT(!Dev->Child);
    Status = QcaOpen(Dev);
    if (NT_SUCCESS(Status))
    {
        Status = QcaCreateRadio(Device);
        if (!NT_SUCCESS(Status))
            QcaClose(Dev);
    }
    DPRINT1("qcah4: transport start %lx\n", Status);
    if (!NT_SUCCESS(Status))
        WdfDeviceSetFailed(Device, WdfDeviceFailedNoRestart);
}

static NTSTATUS NTAPI
QcaStart(WDFDEVICE Device, WDF_POWER_DEVICE_STATE Previous)
{
    QCA_DEVICE *Dev = QcaDevice(Device);
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Previous);
    if (!Dev->Child)
    {
        WdfWorkItemEnqueue(Dev->Opener);
        return STATUS_SUCCESS;
    }
    /* The radio device exists already and starts next, so the transport has to be ready */
    Status = QcaOpen(Dev);
    DPRINT1("qcah4: transport restart %lx\n", Status);
    return Status;
}

static NTSTATUS NTAPI
QcaStop(WDFDEVICE Device, WDF_POWER_DEVICE_STATE Target)
{
    UNREFERENCED_PARAMETER(Target);
    WdfWorkItemFlush(QcaDevice(Device)->Opener);
    return QcaClose(QcaDevice(Device));
}

static NTSTATUS NTAPI
QcaAdd(WDFDRIVER Driver, PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS Callbacks;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_WORKITEM_CONFIG Config;
    WDFDEVICE Device;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Driver);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&Callbacks);
    Callbacks.EvtDeviceD0Entry = QcaStart;
    Callbacks.EvtDeviceD0Exit = QcaStop;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &Callbacks);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, QCA_DEVICE);
    Status = WdfDeviceCreate(&Init, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
        return Status;
    WDF_WORKITEM_CONFIG_INIT(&Config, QcaOpenLater);
    Config.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Device;
    return WdfWorkItemCreate(&Config, &Attributes, &QcaDevice(Device)->Opener);
}

NTSTATUS NTAPI
DriverEntry(PDRIVER_OBJECT Driver, PUNICODE_STRING Path)
{
    WDF_DRIVER_CONFIG Config;

    WDF_DRIVER_CONFIG_INIT(&Config, QcaAdd);
    return WdfDriverCreate(Driver, Path, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
}
