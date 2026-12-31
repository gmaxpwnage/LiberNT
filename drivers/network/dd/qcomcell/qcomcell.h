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
#include "answers.h"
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
#define QCN_TRANSACTION_COUNT       16

/* What has to happen before a request is answered */
typedef enum _QCN_GOAL
{
    QcnGoalNone = 0,
    QcnGoalIdentity,
    QcnGoalRadio,
    QcnGoalAttached,
    QcnGoalConnected,
    QcnGoalDisconnected
} QCN_GOAL;

typedef struct _QCN_TRANSACTION
{
    BOOLEAN InUse;
    QCN_SUBJECT Subject;
    QCN_GOAL Goal;
    WWAN_STATUS Status;
    ULONG Order;
    ULONG SettingsNumber;
    ULONG64 Deadline;
    PVOID RequestId;
    NDIS_HANDLE RequestHandle;
} QCN_TRANSACTION, *PQCN_TRANSACTION;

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

    /* Mobile broadband. Managed: a client decides about the connection. Busy: it is being made or ended for one. */
    QCN_MODEM Broadband;
    QCCELL_SETTINGS Settings;
    BOOLEAN ContextManaged;
    BOOLEAN ContextBusy;
    BOOLEAN Reporting;
    BOOLEAN LinkWaits;
    BOOLEAN LinkReported;
    ULONG64 LinkUpAt;
    QCN_TRANSACTION Transactions[QCN_TRANSACTION_COUNT];
    ULONG TransactionCount;
    QCN_ANSWER Reported[QcnUnsolicited];
    ULONG64 SignalReportedAt;
    KDPC ReportDpc;
    KTIMER ReportTimer;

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

/* broadband.c */

VOID
QcnStartBroadband(
    _Inout_ PQCN_ADAPTER Adapter);

VOID
QcnStopBroadband(
    _Inout_ PQCN_ADAPTER Adapter);

VOID
QcnSendSettings(
    _Inout_ PQCN_ADAPTER Adapter);

VOID
QcnBroadbandChanged(
    _Inout_ PQCN_ADAPTER Adapter,
    _In_ const CELLRADIO_STATUS *Status,
    _In_ const QCCELL_IDENTITY *Identity);

NDIS_STATUS
QcnQueryBroadband(
    _Inout_ PQCN_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request);

NDIS_STATUS
QcnSetBroadband(
    _Inout_ PQCN_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request);

/* requests.c */

extern const NDIS_OID QcnSupportedRequests[];
extern const ULONG QcnSupportedRequestsSize;

MINIPORT_OID_REQUEST QcnRequest;
