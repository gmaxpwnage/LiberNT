/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Passes data frames between the system and the radio
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"

#define QCW_FRAME_KIND_MASK         0x0f
#define QCW_FRAME_DATA              0x08
/* A frame of this kind has no contents */
#define QCW_FRAME_EMPTY             0x40
#define QCW_FRAME_DIRECTION_MASK    0x03
#define QCW_FRAME_FROM_NETWORK      0x02
#define QCW_FRAME_PROTECTED         0x40

/* Always left for frames of the link itself */
#define QCW_SPARE_BUFFERS           8
/* What can wait until the system knows about the link */
#define QCW_MAXIMUM_HELD            64

static const UCHAR QcwHandshakeHeader[] = { 0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8e };

typedef struct _QCW_RECEIVED
{
    DOT11_EXTSTA_RECV_CONTEXT Context;
    PMDL Mdl;
    UCHAR Frame[ANYSIZE_ARRAY];
} QCW_RECEIVED, *PQCW_RECEIVED;

NDIS_STATUS
QcwCreateTraffic(
    _Inout_ PQCW_ADAPTER Adapter)
{
    NET_BUFFER_LIST_POOL_PARAMETERS Parameters = { { NDIS_OBJECT_TYPE_DEFAULT, NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1, sizeof(Parameters) } };

    KeInitializeEvent(&Adapter->AllReturned, NotificationEvent, TRUE);
    Parameters.ProtocolId = NDIS_PROTOCOL_ID_DEFAULT;
    Parameters.fAllocateNetBuffer = TRUE;
    Parameters.PoolTag = QCW_TAG;
    Adapter->ReceivePool = NdisAllocateNetBufferListPool(Adapter->Handle, &Parameters);
    return Adapter->ReceivePool ? NDIS_STATUS_SUCCESS : NDIS_STATUS_RESOURCES;
}

static
VOID
QcwFreeReceived(
    _In_ PNET_BUFFER_LIST List)
{
    PQCW_RECEIVED Received = List->MiniportReserved[0];

    NdisFreeNetBufferList(List);
    IoFreeMdl(Received->Mdl);
    ExFreePoolWithTag(Received, QCW_TAG);
}

/* The caller holds the lock */
static
VOID
QcwDropHeld(
    _Inout_ PQCW_ADAPTER Adapter)
{
    PNET_BUFFER_LIST List;

    while (Adapter->FirstHeld)
    {
        List = Adapter->FirstHeld;
        Adapter->FirstHeld = NET_BUFFER_LIST_NEXT_NBL(List);
        QcwFreeReceived(List);
    }
    Adapter->HeldCount = 0;
}

VOID
QcwDeleteTraffic(
    _Inout_ PQCW_ADAPTER Adapter)
{
    ASSERT(!Adapter->FirstWaiting && !Adapter->ReturnCount);
    QcwDropHeld(Adapter);
    if (Adapter->ReceivePool)
        NdisFreeNetBufferListPool(Adapter->ReceivePool);
}

static
BOOLEAN
QcwIsHandshake(
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length)
{
    return Length >= sizeof(QCW_FRAME) + sizeof(QcwHandshakeHeader) &&
           RtlEqualMemory(Frame + sizeof(QCW_FRAME), QcwHandshakeHeader, sizeof(QcwHandshakeHeader));
}

/* The radio code calls this with the lock held */
VOID
QcwDataFrame(
    _Inout_ PQCW_DEVICE Device,
    _In_ BOOLEAN Encrypted,
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length)
{
    const QCW_FRAME *Header = (const QCW_FRAME *)Frame;
    PQCW_ADAPTER Adapter = Device->Owner;
    PQCW_RECEIVED Received;
    PNET_BUFFER_LIST List;

    if (!Adapter->Running || Device->Link.State != QcwLinkUp || Length <= sizeof(*Header) ||
        (Header->Control[0] & (QCW_FRAME_KIND_MASK | QCW_FRAME_EMPTY)) != QCW_FRAME_DATA ||
        (Header->Control[1] & QCW_FRAME_DIRECTION_MASK) != QCW_FRAME_FROM_NETWORK ||
        !RtlEqualMemory(Header->Source, Device->Link.Network.Bssid, sizeof(Header->Source)))
    {
        return;
    }
    /* The access point repeats what this station sends to a group. The third address is the sender. */
    if (RtlEqualMemory(Header->Bssid, Adapter->Address, sizeof(Header->Bssid)))
        return;
    if (Device->Link.SecurityLength && !Encrypted && !QcwIsHandshake(Frame, Length))
        return;
    if (!Adapter->Deliver && Adapter->HeldCount >= QCW_MAXIMUM_HELD)
    {
        ++Adapter->ReceiveErrors;
        return;
    }

    Received = ExAllocatePoolWithTag(NonPagedPool, FIELD_OFFSET(QCW_RECEIVED, Frame) + Length, QCW_TAG);
    if (!Received)
    {
        ++Adapter->ReceiveErrors;
        return;
    }
    RtlZeroMemory(&Received->Context, sizeof(Received->Context));
    Received->Context.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Received->Context.Header.Revision = DOT11_EXTSTA_RECV_CONTEXT_REVISION_1;
    Received->Context.Header.Size = sizeof(Received->Context);
    Received->Context.usNumberOfMPDUsReceived = 1;
    Received->Context.uChCenterFrequency = Device->Link.Network.Frequency;
    Received->Context.lRSSI = Device->Link.Network.Signal;
    RtlCopyMemory(Received->Frame, Frame, Length);
    ((PQCW_FRAME)Received->Frame)->Control[1] &= ~QCW_FRAME_PROTECTED;
    Received->Mdl = IoAllocateMdl(Received->Frame, Length, FALSE, FALSE, NULL);
    List = NULL;
    if (Received->Mdl)
    {
        MmBuildMdlForNonPagedPool(Received->Mdl);
        List = NdisAllocateNetBufferAndNetBufferList(Adapter->ReceivePool, 0, 0, Received->Mdl, 0, Length);
    }
    if (!List)
    {
        if (Received->Mdl)
            IoFreeMdl(Received->Mdl);
        ExFreePoolWithTag(Received, QCW_TAG);
        ++Adapter->ReceiveErrors;
        return;
    }
    List->MiniportReserved[0] = Received;
    List->SourceHandle = Adapter->Handle;
    NET_BUFFER_LIST_STATUS(List) = NDIS_STATUS_SUCCESS;
    NET_BUFFER_LIST_NEXT_NBL(List) = NULL;
    NET_BUFFER_LIST_INFO(List, MediaSpecificInformation) = &Received->Context;
    if (Adapter->FirstHeld)
        NET_BUFFER_LIST_NEXT_NBL(Adapter->LastHeld) = List;
    else
        Adapter->FirstHeld = List;
    Adapter->LastHeld = List;
    ++Adapter->HeldCount;
}

VOID
QcwSetDelivery(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ BOOLEAN Deliver)
{
    Adapter->Deliver = Deliver;
    if (!Deliver)
        QcwDropHeld(Adapter);
}

/* A frame can have several buffers. Returns FALSE if it has to wait. */
static
BOOLEAN
QcwSendList(
    _Inout_ PQCW_ADAPTER Adapter,
    _Inout_ PNET_BUFFER_LIST List)
{
    const DOT11_EXTSTA_SEND_CONTEXT *Context = NET_BUFFER_LIST_INFO(List, MediaSpecificInformation);
    PQCW_DEVICE Device = &Adapter->Device;
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;
    ULONG Count = 0, Entry, Length;
    ULONG64 Physical;
    PNET_BUFFER Buffer;
    PUCHAR Place, Data;
    BOOLEAN Encrypt;

    if (!Adapter->Running || Adapter->Connection != QcwConnectionUp || Device->State != QcwReady || Device->Link.State != QcwLinkUp)
    {
        NET_BUFFER_LIST_STATUS(List) = Adapter->Running ? NDIS_STATUS_MEDIA_DISCONNECTED : NDIS_STATUS_PAUSED;
        return TRUE;
    }
    for (Buffer = NET_BUFFER_LIST_FIRST_NB(List); Buffer; Buffer = NET_BUFFER_NEXT_NB(Buffer))
        ++Count;
    if (Count > QCW_SEND_BUFFER_COUNT - QCW_SPARE_BUFFERS)
    {
        NET_BUFFER_LIST_STATUS(List) = NDIS_STATUS_INVALID_PACKET;
        return TRUE;
    }
    if (Device->SendFreeCount < Count + QCW_SPARE_BUFFERS)
        return FALSE;

    Encrypt = Device->Link.Encrypted && !(Context && Context->usExemptionActionType == DOT11_EXEMPT_ALWAYS);
    for (Buffer = NET_BUFFER_LIST_FIRST_NB(List); Buffer; Buffer = NET_BUFFER_NEXT_NB(Buffer))
    {
        Length = NET_BUFFER_DATA_LENGTH(Buffer);
        Place = (Length > sizeof(QCW_FRAME) && Length <= QCW_SEND_BUFFER_SIZE) ? QcwDataReserve(Device, &Entry, &Physical) : NULL;
        Data = Place ? NdisGetDataBuffer(Buffer, Length, Place, 1, 0) : NULL;
        if (Data && Data != Place)
            RtlCopyMemory(Place, Data, Length);
        if (Data && (Encrypt || !Device->Link.SecurityLength || QcwIsHandshake(Data, Length)) &&
            NT_SUCCESS(QcwDataSend(Device, Entry, Length, Encrypt)))
        {
            ++Adapter->SentFrames;
            Adapter->SentBytes += Length;
            continue;
        }
        /* Has no effect if sending has already released it */
        if (Place)
            QcwDataRelease(Device, Entry);
        ++Adapter->SendErrors;
        Status = NDIS_STATUS_FAILURE;
    }
    NET_BUFFER_LIST_STATUS(List) = Status;
    return TRUE;
}

/* The caller holds the lock. Returns the lists that are finished. */
static
PNET_BUFFER_LIST
QcwSendWaiting(
    _Inout_ PQCW_ADAPTER Adapter)
{
    PNET_BUFFER_LIST Finished = NULL, *Last = &Finished, List;

    while (Adapter->FirstWaiting && QcwSendList(Adapter, Adapter->FirstWaiting))
    {
        List = Adapter->FirstWaiting;
        Adapter->FirstWaiting = NET_BUFFER_LIST_NEXT_NBL(List);
        NET_BUFFER_LIST_NEXT_NBL(List) = NULL;
        *Last = List;
        Last = &NET_BUFFER_LIST_NEXT_NBL(List);
    }
    return Finished;
}

VOID
QcwMoveTraffic(
    _Inout_ PQCW_ADAPTER Adapter)
{
    PNET_BUFFER_LIST Finished, Received = NULL, List;
    ULONG Count = 0;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Finished = QcwSendWaiting(Adapter);
    if (Adapter->Deliver && Adapter->Running && Adapter->FirstHeld)
    {
        Received = Adapter->FirstHeld;
        Count = Adapter->HeldCount;
        Adapter->FirstHeld = NULL;
        Adapter->HeldCount = 0;
        for (List = Received; List; List = NET_BUFFER_LIST_NEXT_NBL(List))
        {
            ++Adapter->ReceivedFrames;
            Adapter->ReceivedBytes += NET_BUFFER_DATA_LENGTH(NET_BUFFER_LIST_FIRST_NB(List));
        }
        Adapter->ReturnCount += Count;
        KeClearEvent(&Adapter->AllReturned);
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);

    if (Finished)
        NdisMSendNetBufferListsComplete(Adapter->Handle, Finished, Irql == DISPATCH_LEVEL ? NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
    if (Received)
    {
        ASSERT(Irql == DISPATCH_LEVEL);
        NdisMIndicateReceiveNetBufferLists(Adapter->Handle, Received, NDIS_DEFAULT_PORT_NUMBER, Count, NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL);
    }
}

VOID
NTAPI
QcwSend(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_BUFFER_LIST Lists,
    _In_ NDIS_PORT_NUMBER Port,
    _In_ ULONG Flags)
{
    PNET_BUFFER_LIST *Last, Finished;
    PQCW_ADAPTER Adapter = Context;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Port);
    UNREFERENCED_PARAMETER(Flags);
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    for (Last = &Adapter->FirstWaiting; *Last; Last = &NET_BUFFER_LIST_NEXT_NBL(*Last))
        ;
    *Last = Lists;
    Finished = QcwSendWaiting(Adapter);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    if (Finished)
        NdisMSendNetBufferListsComplete(Adapter->Handle, Finished, Irql == DISPATCH_LEVEL ? NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}

VOID
NTAPI
QcwCancelSend(
    _In_ NDIS_HANDLE Context,
    _In_ PVOID Id)
{
    PNET_BUFFER_LIST *Link, Cancelled = NULL, List;
    PQCW_ADAPTER Adapter = Context;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    for (Link = &Adapter->FirstWaiting; *Link;)
    {
        List = *Link;
        if (NDIS_GET_NET_BUFFER_LIST_CANCEL_ID(List) != Id)
        {
            Link = &NET_BUFFER_LIST_NEXT_NBL(List);
            continue;
        }
        *Link = NET_BUFFER_LIST_NEXT_NBL(List);
        NET_BUFFER_LIST_STATUS(List) = NDIS_STATUS_SEND_ABORTED;
        NET_BUFFER_LIST_NEXT_NBL(List) = Cancelled;
        Cancelled = List;
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    if (Cancelled)
        NdisMSendNetBufferListsComplete(Adapter->Handle, Cancelled, Irql == DISPATCH_LEVEL ? NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}

VOID
NTAPI
QcwReturn(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_BUFFER_LIST Lists,
    _In_ ULONG Flags)
{
    PQCW_ADAPTER Adapter = Context;
    PNET_BUFFER_LIST Next;
    ULONG Count = 0;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Flags);
    for (; Lists; Lists = Next, ++Count)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(Lists);
        QcwFreeReceived(Lists);
    }
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    ASSERT(Adapter->ReturnCount >= Count);
    Adapter->ReturnCount -= Count;
    if (!Adapter->ReturnCount)
        KeSetEvent(&Adapter->AllReturned, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
}

NDIS_STATUS
NTAPI
QcwPause(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS Parameters)
{
    PQCW_ADAPTER Adapter = Context;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Parameters);
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Adapter->Running = FALSE;
    QcwDropHeld(Adapter);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    QcwMoveTraffic(Adapter);
    /* The DPC can still be giving frames back */
    KeFlushQueuedDpcs();
    KeWaitForSingleObject(&Adapter->AllReturned, Executive, KernelMode, FALSE, NULL);
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS
NTAPI
QcwContinue(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_MINIPORT_RESTART_PARAMETERS Parameters)
{
    PQCW_ADAPTER Adapter = Context;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Parameters);
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Adapter->Running = TRUE;
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    return NDIS_STATUS_SUCCESS;
}
