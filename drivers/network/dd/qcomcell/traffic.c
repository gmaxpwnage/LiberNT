/*
 * PROJECT:     LiberNT Qualcomm Cellular Network Adapter Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Passes packets between the system and the modem driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcell.h"

typedef struct _QCN_RECEIVED
{
    PMDL Mdl;
    ULONG Length;
    /* The packet behind the header starts at a multiple of 8 */
    UCHAR Unused[6];
    UCHAR Frame[ANYSIZE_ARRAY];
} QCN_RECEIVED, *PQCN_RECEIVED;

static
VOID
QcnFreeReceived(
    _In_ PNET_BUFFER_LIST List)
{
    PQCN_RECEIVED Received = List->MiniportReserved[0];

    NdisFreeNetBufferList(List);
    IoFreeMdl(Received->Mdl);
    ExFreePoolWithTag(Received, QCN_TAG);
}

static
PQCN_RECEIVED
QcnAllocateReceived(
    _In_ ULONG Length)
{
    PQCN_RECEIVED Received;

    Received = ExAllocatePoolWithTag(NonPagedPool, FIELD_OFFSET(QCN_RECEIVED, Frame) + Length, QCN_TAG);
    if (!Received)
        return NULL;
    Received->Length = Length;
    Received->Mdl = IoAllocateMdl(Received->Frame, Length, FALSE, FALSE, NULL);
    if (!Received->Mdl)
    {
        ExFreePoolWithTag(Received, QCN_TAG);
        return NULL;
    }
    MmBuildMdlForNonPagedPool(Received->Mdl);
    return Received;
}

/* Takes the memory. The caller holds the lock. */
static
VOID
QcnHold(
    _Inout_ PQCN_ADAPTER Adapter,
    _In_ PQCN_RECEIVED Received)
{
    PNET_BUFFER_LIST List = NULL;

    if (Adapter->Running && Adapter->HeldCount < QCN_MAXIMUM_HELD)
        List = NdisAllocateNetBufferAndNetBufferList(Adapter->ReceivePool, 0, 0, Received->Mdl, 0, Received->Length);
    if (!List)
    {
        ++Adapter->ReceiveErrors;
        IoFreeMdl(Received->Mdl);
        ExFreePoolWithTag(Received, QCN_TAG);
        return;
    }
    List->MiniportReserved[0] = Received;
    List->SourceHandle = Adapter->Handle;
    NET_BUFFER_LIST_STATUS(List) = NDIS_STATUS_SUCCESS;
    NET_BUFFER_LIST_NEXT_NBL(List) = NULL;
    if (Adapter->FirstHeld)
        NET_BUFFER_LIST_NEXT_NBL(Adapter->LastHeld) = List;
    else
        Adapter->FirstHeld = List;
    Adapter->LastHeld = List;
    ++Adapter->HeldCount;
    KeInsertQueueDpc(&Adapter->Dpc, NULL, NULL);
}

static
VOID
NTAPI
QcnDpc(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PQCN_ADAPTER Adapter = Context;
    PNET_BUFFER_LIST Lists, List;
    ULONG Count;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    KeAcquireSpinLockAtDpcLevel(&Adapter->Lock);
    Lists = Adapter->FirstHeld;
    Count = Adapter->HeldCount;
    ASSERT(!Lists == !Count);
    Adapter->FirstHeld = NULL;
    Adapter->HeldCount = 0;
    if (Lists)
    {
        for (List = Lists; List; List = NET_BUFFER_LIST_NEXT_NBL(List))
        {
            ++Adapter->ReceivedFrames;
            Adapter->ReceivedBytes += NET_BUFFER_DATA_LENGTH(NET_BUFFER_LIST_FIRST_NB(List));
        }
        Adapter->ReturnCount += Count;
        KeClearEvent(&Adapter->AllReturned);
    }
    KeReleaseSpinLockFromDpcLevel(&Adapter->Lock);
    if (Lists)
        NdisMIndicateReceiveNetBufferLists(Adapter->Handle, Lists, NDIS_DEFAULT_PORT_NUMBER, Count, NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL);
}

NDIS_STATUS
QcnCreateTraffic(
    _Inout_ PQCN_ADAPTER Adapter)
{
    NET_BUFFER_LIST_POOL_PARAMETERS Parameters = { { NDIS_OBJECT_TYPE_DEFAULT, NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1, sizeof(Parameters) } };

    KeInitializeEvent(&Adapter->AllReturned, NotificationEvent, TRUE);
    KeInitializeDpc(&Adapter->Dpc, QcnDpc, Adapter);
    /* On one processor, so that frames stay in order */
    KeSetTargetProcessorDpc(&Adapter->Dpc, 0);
    Parameters.ProtocolId = NDIS_PROTOCOL_ID_DEFAULT;
    Parameters.fAllocateNetBuffer = TRUE;
    Parameters.PoolTag = QCN_TAG;
    Adapter->ReceivePool = NdisAllocateNetBufferListPool(Adapter->Handle, &Parameters);
    return Adapter->ReceivePool ? NDIS_STATUS_SUCCESS : NDIS_STATUS_RESOURCES;
}

VOID
QcnDeleteTraffic(
    _Inout_ PQCN_ADAPTER Adapter)
{
    ASSERT(!Adapter->FirstHeld);
    ASSERT(!Adapter->ReturnCount);
    if (Adapter->ReceivePool)
        NdisFreeNetBufferListPool(Adapter->ReceivePool);
}

VOID
NTAPI
QcnReceivePacket(
    _In_ PVOID Context,
    _In_reads_bytes_(Length) const UCHAR *Packet,
    _In_ ULONG Length)
{
    PQCN_ADAPTER Adapter = Context;
    PQCN_RECEIVED Received = NULL;
    KIRQL Irql;

    C_ASSERT((FIELD_OFFSET(QCN_RECEIVED, Frame) + QCN_HEADER_LENGTH) % sizeof(ULONG64) == 0);
    if (Length && Length <= QCN_PACKET_LENGTH && Packet[0] >> 4 == 4)
        Received = QcnAllocateReceived(QCN_HEADER_LENGTH + Length);
    if (Received)
        RtlCopyMemory(Received->Frame + QCN_HEADER_LENGTH, Packet, Length);
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    if (Received)
    {
        QcnWriteHeader(&Adapter->Lease, Received->Frame);
        QcnHold(Adapter, Received);
    }
    else
    {
        ++Adapter->ReceiveErrors;
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
}

/* The caller holds the lock */
static
BOOLEAN
QcnSendBuffer(
    _Inout_ PQCN_ADAPTER Adapter,
    _In_ PNET_BUFFER Buffer)
{
    /* The packet behind the header goes to a multiple of 8 plus 4, as in the modem driver's buffers */
    PUCHAR Place = (PUCHAR)Adapter->SendBuffer + 6, Data;
    ULONG Length = NET_BUFFER_DATA_LENGTH(Buffer), ReplyLength;
    PQCN_RECEIVED Received;

    if (Length > QCN_LOOKAHEAD)
        return FALSE;
    Data = NdisGetDataBuffer(Buffer, Length, Place, 1, 0);
    if (!Data)
        return FALSE;
    if (Data != Place)
        RtlCopyMemory(Place, Data, Length);
    switch (QcnHandleFrame(&Adapter->Lease, Place, Length, Adapter->Reply, &ReplyLength))
    {
        case QcnForward:
            Length = (Place[QCN_HEADER_LENGTH + 2] << 8) | Place[QCN_HEADER_LENGTH + 3];
            ASSERT(Adapter->Attached);
            return NT_SUCCESS(Adapter->Modem.Send(Adapter->Modem.Context, Place + QCN_HEADER_LENGTH, Length));

        case QcnReply:
            Received = QcnAllocateReceived(ReplyLength);
            if (!Received)
                return FALSE;
            RtlCopyMemory(Received->Frame, Adapter->Reply, ReplyLength);
            QcnHold(Adapter, Received);
            return TRUE;

        default:
            /* Such as IPv6 and broadcasts, for which nobody is there */
            return TRUE;
    }
}

VOID
NTAPI
QcnSend(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_BUFFER_LIST Lists,
    _In_ NDIS_PORT_NUMBER Port,
    _In_ ULONG Flags)
{
    PQCN_ADAPTER Adapter = Context;
    PNET_BUFFER_LIST List;
    NDIS_STATUS Status;
    PNET_BUFFER Buffer;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Port);
    UNREFERENCED_PARAMETER(Flags);
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    for (List = Lists; List; List = NET_BUFFER_LIST_NEXT_NBL(List))
    {
        Status = !Adapter->Running ? NDIS_STATUS_PAUSED : !Adapter->Connected ? NDIS_STATUS_MEDIA_DISCONNECTED : NDIS_STATUS_SUCCESS;
        for (Buffer = NET_BUFFER_LIST_FIRST_NB(List); Buffer && Status != NDIS_STATUS_PAUSED && Status != NDIS_STATUS_MEDIA_DISCONNECTED;
             Buffer = NET_BUFFER_NEXT_NB(Buffer))
        {
            if (QcnSendBuffer(Adapter, Buffer))
            {
                ++Adapter->SentFrames;
                Adapter->SentBytes += NET_BUFFER_DATA_LENGTH(Buffer);
                continue;
            }
            ++Adapter->SendErrors;
            Status = NDIS_STATUS_FAILURE;
        }
        NET_BUFFER_LIST_STATUS(List) = Status;
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    NdisMSendNetBufferListsComplete(Adapter->Handle, Lists, Irql == DISPATCH_LEVEL ? NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL : 0);
}

/* Nothing waits here: a send is complete when it returns */
VOID
NTAPI
QcnCancelSend(
    _In_ NDIS_HANDLE Context,
    _In_ PVOID Id)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Id);
}

VOID
NTAPI
QcnReturn(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_BUFFER_LIST Lists,
    _In_ ULONG Flags)
{
    PQCN_ADAPTER Adapter = Context;
    PNET_BUFFER_LIST Next;
    ULONG Count = 0;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Flags);
    for (; Lists; Lists = Next, ++Count)
    {
        Next = NET_BUFFER_LIST_NEXT_NBL(Lists);
        QcnFreeReceived(Lists);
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
QcnPause(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS Parameters)
{
    PQCN_ADAPTER Adapter = Context;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Parameters);
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Adapter->Running = FALSE;
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    /* The DPC passes on what was held before */
    KeFlushQueuedDpcs();
    ASSERT(!Adapter->FirstHeld);
    KeWaitForSingleObject(&Adapter->AllReturned, Executive, KernelMode, FALSE, NULL);
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS
NTAPI
QcnContinue(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_MINIPORT_RESTART_PARAMETERS Parameters)
{
    PQCN_ADAPTER Adapter = Context;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(Parameters);
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Adapter->Running = TRUE;
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    return NDIS_STATUS_SUCCESS;
}
