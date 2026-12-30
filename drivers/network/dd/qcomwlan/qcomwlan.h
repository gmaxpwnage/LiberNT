/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Adapter state
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntifs.h>
#include <ndis.h>
#include <windot11.h>
#include <libernt/drivers/fdtdrv.h>
#include <libernt/drivers/qcwlanfw.h>
#include "wlan.h"
#define NDEBUG
#include <debug.h>

#define QCW_TAG                     'lWcQ'
#define QCW_ADDRESS_LENGTH          6
#define QCW_FRAME_LENGTH            1500
#define QCW_LINK_SPEED              866700000ULL

/* What the thread has to do */
#define QCW_WORK_FIRMWARE_FOUND     0x01
#define QCW_WORK_FAILED             0x02
#define QCW_WORK_SCAN_DONE          0x04
#define QCW_WORK_CONNECTION         0x08
#define QCW_WORK_REST               0x10

#define QCW_SECOND                  10000000ULL

typedef struct _QCW_ADAPTER QCW_ADAPTER, *PQCW_ADAPTER;

typedef struct _QCW_INTERRUPT
{
    PQCW_ADAPTER Adapter;
    PKINTERRUPT Object;
    ULONG Vector;
    KAFFINITY Affinity;
    KIRQL Irql;
    KINTERRUPT_MODE Mode;
} QCW_INTERRUPT, *PQCW_INTERRUPT;

typedef enum _QCW_CONNECTION
{
    QcwConnectionNone,
    /* The radio has not begun yet */
    QcwConnectionWanted,
    QcwConnectionJoining,
    /* The system knows about the link */
    QcwConnectionUp
} QCW_CONNECTION;

typedef struct _QCW_SETTINGS
{
    DOT11_SSID Ssid;
    UCHAR Bssid[QCW_ADDRESS_LENGTH];
    BOOLEAN AnyBssid;
    ULONG Authentication;
    ULONG UnicastCipher;
    ULONG MulticastCipher;
    ULONG DefaultKey;
    ULONG AutomaticSettings;
    ULONG PacketFilter;
    ULONG FramesFilter;
    ULONG Lookahead;
} QCW_SETTINGS, *PQCW_SETTINGS;

struct _QCW_ADAPTER
{
    NDIS_HANDLE Handle;
    PDEVICE_OBJECT Pdo;
    UCHAR Address[QCW_ADDRESS_LENGTH];
    BOOLEAN Halting;
    BOOLEAN RadioOn;

    /* Protects the device and everything below that has no other owner */
    KSPIN_LOCK Lock;
    QCW_DEVICE Device;
    QCW_MEMORY Arena;
    ULONG ArenaUsed;
    /* All of the receive memory, and the part that is being synchronized */
    PMDL ReceiveMdl;
    PMDL ReceivePart;
    KDPC Dpc;
    /* Number n belongs to pipe n */
    QCW_INTERRUPT Interrupts[QCW_PIPE_COUNT];

    PVOID Notification;
    UNICODE_STRING FirmwareName;
    PFILE_OBJECT FirmwareFile;
    QCWLAN_FIRMWARE_INTERFACE Firmware;
    KEVENT FirmwareOff;
    BOOLEAN FirmwareEnabled;
    BOOLEAN FirmwareGone;
    PVOID DisplayWatch;
    BOOLEAN DisplayOff;
    /* The radio is off until the display comes on */
    BOOLEAN Resting;
    ULONG Restarts;

    PETHREAD Thread;
    KEVENT WorkEvent;
    ULONG Work;

    BOOLEAN ScanPending;
    BOOLEAN ScanWaits;
    BOOLEAN ScanSucceeded;
    ULONG64 ScanDeadline;
    QCW_NETWORKS Networks;

    QCW_SETTINGS Settings;

    /* Keeps the reports to the system in order. Is taken before the lock. */
    KMUTEX ConnectionMutex;
    QCW_CONNECTION Connection;
    UCHAR Bssid[QCW_ADDRESS_LENGTH];
    BOOLEAN ConnectScanned;
    ULONG64 ConnectDeadline;
    /* What the radio did and the thread has not reported yet */
    BOOLEAN Joined;
    BOOLEAN Lost;
    QCW_LINK_RESULT LostResult;
    USHORT LostCode;

    BOOLEAN Running;
    BOOLEAN Deliver;
    PNET_BUFFER_LIST FirstWaiting;
    NDIS_HANDLE ReceivePool;
    PNET_BUFFER_LIST FirstHeld;
    PNET_BUFFER_LIST LastHeld;
    ULONG HeldCount;
    ULONG ReturnCount;
    KEVENT AllReturned;
    ULONG64 SentFrames;
    ULONG64 SentBytes;
    ULONG64 SendErrors;
    ULONG64 ReceivedFrames;
    ULONG64 ReceivedBytes;
    ULONG64 ReceiveErrors;
};

/* qcomwlan.c */

extern PDRIVER_OBJECT QcwDriverObject;

/* hardware.c */

NDIS_STATUS
QcwFindHardware(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ PNDIS_RESOURCE_LIST Resources);

VOID
QcwReleaseHardware(
    _Inout_ PQCW_ADAPTER Adapter);

NTSTATUS
QcwConnectInterrupts(
    _Inout_ PQCW_ADAPTER Adapter);

VOID
QcwDisconnectInterrupts(
    _Inout_ PQCW_ADAPTER Adapter);

NTSTATUS
QcwOpenStream(
    _In_ PQCW_ADAPTER Adapter);

/* firmware.c */

NTSTATUS
QcwStartFirmware(
    _Inout_ PQCW_ADAPTER Adapter);

VOID
QcwStopFirmware(
    _Inout_ PQCW_ADAPTER Adapter);

/* The caller holds the lock */
VOID
QcwQueueWork(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ ULONG Work);

NDIS_STATUS
QcwRequestScan(
    _Inout_ PQCW_ADAPTER Adapter);

/* connection.c */

VOID
QcwIndicate(
    _In_ PQCW_ADAPTER Adapter,
    _In_ NDIS_STATUS Status,
    _In_reads_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size);

/* For the thread only: goes on with a connection and reports what has changed */
VOID
QcwUpdateConnection(
    _Inout_ PQCW_ADAPTER Adapter);

/* The result comes as a report */
NDIS_STATUS
QcwConnectNetwork(
    _Inout_ PQCW_ADAPTER Adapter);

NDIS_STATUS
QcwDisconnectNetwork(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ DOT11_ASSOC_STATUS Reason);

/* Data is a DOT11_KEY_ALGO_CCMP, not always aligned */
NDIS_STATUS
QcwInstallKey(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ BOOLEAN Group,
    _In_ ULONG Index,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length);

/* traffic.c */

NDIS_STATUS
QcwCreateTraffic(
    _Inout_ PQCW_ADAPTER Adapter);

VOID
QcwDeleteTraffic(
    _Inout_ PQCW_ADAPTER Adapter);

/* Received frames are held until the system knows about the link. The caller holds the lock. */
VOID
QcwSetDelivery(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ BOOLEAN Deliver);

/* Sends what waits, or gives it back without a link. Only the DPC may call this while received frames are delivered. */
VOID
QcwMoveTraffic(
    _Inout_ PQCW_ADAPTER Adapter);

VOID
NTAPI
QcwSend(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_BUFFER_LIST Lists,
    _In_ NDIS_PORT_NUMBER Port,
    _In_ ULONG Flags);

VOID
NTAPI
QcwCancelSend(
    _In_ NDIS_HANDLE Context,
    _In_ PVOID Id);

VOID
NTAPI
QcwReturn(
    _In_ NDIS_HANDLE Context,
    _In_ PNET_BUFFER_LIST Lists,
    _In_ ULONG Flags);

NDIS_STATUS
NTAPI
QcwPause(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_MINIPORT_PAUSE_PARAMETERS Parameters);

NDIS_STATUS
NTAPI
QcwContinue(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_MINIPORT_RESTART_PARAMETERS Parameters);

/* requests.c */

extern const NDIS_OID QcwSupportedRequests[];
extern const ULONG QcwSupportedRequestsSize;

VOID
QcwResetSettings(
    _Out_ PQCW_SETTINGS Settings);

NDIS_STATUS
NTAPI
QcwRequest(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_OID_REQUEST Request);
