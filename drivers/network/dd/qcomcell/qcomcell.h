/*
 * PROJECT:     LiberNT Qualcomm Cellular Network Adapter Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     State of an adapter
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntifs.h>
#include <ndis.h>
#include <libernt/drivers/qccellnet.h>
#include "frames.h"
#define NDEBUG
#include <debug.h>

#define QCN_TAG                     'nCcQ'
#define QCN_PACKET_LENGTH           1500
#define QCN_LINK_SPEED              100000000ULL
#define QCN_VENDOR_ID               0xffffff
#define QCN_DRIVER_VERSION          0x00010000
#define QCN_NDIS_VERSION            0x061e
#define QCN_LOOKAHEAD               (QCN_HEADER_LENGTH + QCN_PACKET_LENGTH)
#define QCN_MAXIMUM_HELD            512

typedef struct _QCN_ADAPTER
{
    NDIS_HANDLE Handle;

    /* Protects all below up to the modem driver */
    KSPIN_LOCK Lock;
    QCN_LEASE Lease;
    BOOLEAN Connected;
    BOOLEAN Running;
    ULONG PacketFilter;
    ULONG Lookahead;
    ULONG64 SentFrames;
    ULONG64 SentBytes;
    ULONG64 SendErrors;
    ULONG64 ReceivedFrames;
    ULONG64 ReceivedBytes;
    ULONG64 ReceiveErrors;

    /* Frames for the system. The DPC passes them on. */
    PNET_BUFFER_LIST FirstHeld;
    PNET_BUFFER_LIST LastHeld;
    ULONG HeldCount;
    ULONG ReturnCount;
    KEVENT AllReturned;
    KDPC Dpc;
    NDIS_HANDLE ReceivePool;
    ULONG64 SendBuffer[(8 + QCN_LOOKAHEAD + 7) / 8];
    UCHAR Reply[QCN_REPLY_MAXIMUM];

    /* The modem driver. Attached: its routines can run and Modem can be used. */
    PVOID Notification;
    UNICODE_STRING ModemName;
    WORK_QUEUE_ITEM OpenItem;
    KEVENT OpenDone;
    PFILE_OBJECT ModemFile;
    QCCELL_NETWORK_INTERFACE Modem;
    BOOLEAN Attached;
} QCN_ADAPTER, *PQCN_ADAPTER;

extern PDRIVER_OBJECT QcnDriverObject;

/* traffic.c */

NDIS_STATUS
QcnCreateTraffic(
    _Inout_ PQCN_ADAPTER Adapter);

VOID
QcnDeleteTraffic(
    _Inout_ PQCN_ADAPTER Adapter);

VOID
NTAPI
QcnReceivePacket(
    _In_ PVOID Context,
    _In_reads_bytes_(Length) const UCHAR *Packet,
    _In_ ULONG Length);

MINIPORT_SEND_NET_BUFFER_LISTS QcnSend;
MINIPORT_RETURN_NET_BUFFER_LISTS QcnReturn;
MINIPORT_CANCEL_SEND QcnCancelSend;
MINIPORT_PAUSE QcnPause;
MINIPORT_RESTART QcnContinue;

/* requests.c */

extern const NDIS_OID QcnSupportedRequests[];
extern const ULONG QcnSupportedRequestsSize;

MINIPORT_OID_REQUEST QcnRequest;
