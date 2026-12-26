/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages between this processor and the modem: shared memory, channels, router and services
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <libernt/drivers/qcwlanif.h>

/* One thread owns a QCM_LINK. Everything in link.c, router.c, services.c and wlanfw.c runs on it. */

#define QCM_NODE_LOCAL              1
#define QCM_NODE_MODEM              0
#define QCM_PORT_CONTROL            0xfffffffeUL
#define QCM_PORT_FIRST              0x4000
#define QCM_PORT_COUNT              16
#define QCM_MESSAGE_MAXIMUM         0x2100
#define QCM_BUFFER_COUNT            64
#define QCM_STORAGE_COUNT           4
#define QCM_WRITTEN_COUNT           16
#define QCM_WRITTEN_SIZE            0x40000
#define QCM_NAME_LENGTH             128

/* Kinds of router packets. The control packets repeat the kind in their first word. */
#define QCM_PACKET_DATA             1
#define QCM_PACKET_HELLO            2
#define QCM_PACKET_NEW_SERVICE      4
#define QCM_PACKET_SERVICE_GONE     5
#define QCM_PACKET_CLIENT_GONE      6
#define QCM_PACKET_RESUME           7

/* Kinds of service messages */
#define QCM_REQUEST                 0
#define QCM_RESPONSE                2
#define QCM_INDICATION              4

#define QCM_TAG_RESULT              2

typedef struct _QCM_LINK QCM_LINK, *PQCM_LINK;

typedef
VOID
(*PQCM_PORT_ROUTINE)(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length);

typedef struct _QCM_PORT
{
    PQCM_PORT_ROUTINE Routine;
    PVOID Context;
} QCM_PORT, *PQCM_PORT;

/* A receive buffer the modem has announced for the router channel */
typedef struct _QCM_BUFFER
{
    ULONG Id;
    ULONG Size;
    BOOLEAN Known;
    BOOLEAN Lent;
} QCM_BUFFER, *PQCM_BUFFER;

typedef struct _QCM_PACKET
{
    struct _QCM_PACKET *Next;
    ULONG Length;
    ULONG Data[ANYSIZE_ARRAY];
} QCM_PACKET, *PQCM_PACKET;

/* One of the modem's storage areas. Data is a copy in memory: what the modem writes never reaches the disk. */
typedef struct _QCM_STORAGE
{
    PCSTR Path;
    PUCHAR Data;
    ULONG Size;
} QCM_STORAGE, *PQCM_STORAGE;

typedef struct _QCM_FILE
{
    CHAR Name[QCM_NAME_LENGTH];
    PUCHAR Data;
    ULONG Size;
} QCM_FILE, *PQCM_FILE;

/* A running file transfer */
typedef struct _QCM_TRANSFER
{
    const UCHAR *Data;
    PQCM_FILE Written;
    ULONG Peer;
    ULONG Length;
    ULONG BlockSize;
    ULONG Window;
    ULONG Position;
    ULONG Block;
} QCM_TRANSFER, *PQCM_TRANSFER;

/* Registers of the modem processor and of what powers it */
typedef struct _QCM_HARDWARE
{
    PUCHAR Core;
    PUCHAR Status;
    PUCHAR Restart;
    PUCHAR PowerSync;
    PUCHAR AlternateReset;
    PUCHAR Clocks;
    PUCHAR PowerRequests;
    PUCHAR PowerMailbox;
} QCM_HARDWARE, *PQCM_HARDWARE;

/* Memory that changes its owner. Mapped uncached. */
typedef struct _QCM_MEMORY
{
    PUCHAR Address;
    ULONG64 Physical;
    ULONG Size;
} QCM_MEMORY, *PQCM_MEMORY;

/* Who may use a piece of memory, as the secure firmware numbers them */
#define QCM_OWNER_LOCAL             0x0008      /* 3 */
#define QCM_OWNER_MODEM             0x8000      /* 15 */
#define QCM_OWNER_WIFI              0x1000000   /* 24 */
#define QCM_OWNER_WIFI_COPY         0x2000000   /* 25 */

typedef enum _QCM_WIFI_STATE
{
    QcmWifiAbsent,
    QcmWifiRegistering,
    QcmWifiMemory,
    QcmWifiMemoryReady,
    QcmWifiDescribing,
    QcmWifiBoardFile,
    QcmWifiCalibration,
    QcmWifiWaiting,
    QcmWifiReady,
    QcmWifiConfiguring,
    QcmWifiStarting,
    QcmWifiRunning,
    QcmWifiFailed
} QCM_WIFI_STATE;

typedef struct _QCM_WIFI_INFO
{
    ULONG Chip;
    ULONG Family;
    ULONG Board;
    ULONG System;
    ULONG Version;
    CHAR Build[64];
} QCM_WIFI_INFO, *PQCM_WIFI_INFO;

struct _QCM_LINK
{
    /* Set by the owner before QcmModemStart */
    QCM_HARDWARE Hardware;
    QCM_MEMORY BootMemory;
    QCM_MEMORY FirmwareMemory;
    QCM_MEMORY WifiMemory;
    QCM_MEMORY Exchange;
    BOOLEAN Google;

    /* Set by the owner before QcmLinkOpen. The mappings are uncached. */
    PUCHAR SharedMemory;
    ULONG SharedMemorySize;
    volatile ULONG *Lock;
    volatile ULONG *Doorbell;
    PUCHAR Area;
    ULONG64 AreaPhysical;
    ULONG AreaSize;
    QCM_STORAGE Storage[QCM_STORAGE_COUNT];
    PVOID Owner;

    /* Shared memory */
    PUCHAR Section;
    ULONG SectionSize;
    volatile ULONG *Pointers;
    volatile ULONG *ToModem;
    volatile ULONG *FromModem;
    ULONG ToModemSize;
    ULONG FromModemSize;
    volatile ULONG *SignalsIn;
    volatile ULONG *SignalsOut;
    ULONG Head;
    ULONG LastSignals;

    /* The router's channel */
    ULONG RemoteChannel;
    ULONG LocalChannel;
    ULONG NextBuffer;
    BOOLEAN BufferAsked;
    QCM_BUFFER Buffers[QCM_BUFFER_COUNT];
    PQCM_PACKET FirstPacket;
    PQCM_PACKET LastPacket;
    ULONG PartLength;
    ULONG Part[QCM_MESSAGE_MAXIMUM / sizeof(ULONG)];
    ULONG Command[(QCM_MESSAGE_MAXIMUM + 16) / sizeof(ULONG)];

    /* Router and services */
    QCM_PORT Ports[QCM_PORT_COUNT];
    USHORT Transaction;
    QCM_FILE Written[QCM_WRITTEN_COUNT];
    ULONG NotifierLocalPort;

    /* Wi-Fi firmware */
    QCM_WIFI_STATE WifiState;
    ULONG WifiLocalPort;
    ULONG WifiPort;
    BOOLEAN WifiMemorySeen;
    ULONG BoardSent;
    QCM_WIFI_INFO WifiInfo;
};

/* A service message under construction */
typedef struct _QCM_QMI
{
    ULONG Length;
    UCHAR Data[1024];
} QCM_QMI, *PQCM_QMI;

/* Provided by the owner of the link */

VOID
QcmRingDoorbell(
    _In_ PQCM_LINK Link,
    _In_ ULONG Bits);

/* Reads a firmware file into uncached memory */
NTSTATUS
QcmLoadFile(
    _In_ PQCM_LINK Link,
    _In_z_ PCSTR Name,
    _Out_writes_bytes_(Capacity) PUCHAR Buffer,
    _In_ ULONG Capacity,
    _Out_ PULONG Size);

/* Returns the first result of the secure firmware, 0 = success */
LONG64
QcmSecureCall(
    _In_ ULONG64 Function,
    _In_ ULONG64 Description,
    _In_reads_(5) const ULONG64 *Arguments);

VOID
QcmWifiChanged(
    _Inout_ PQCM_LINK Link);

const UCHAR *
QcmFindFile(
    _In_ PQCM_LINK Link,
    _In_z_ PCSTR Name,
    _Out_ PULONG Size);

VOID
QcmServiceArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Service,
    _In_ ULONG Instance,
    _In_ ULONG Port);

VOID
QcmModemFailed(
    _Inout_ PQCM_LINK Link,
    _In_z_ PCSTR Reason);

/* link.c */

/* Copies and clears with aligned accesses only, as device memory needs it */
VOID
QcmCopy(
    _Out_writes_bytes_(Length) PVOID To,
    _In_reads_bytes_(Length) const VOID *From,
    _In_ ULONG Length);

VOID
QcmClear(
    _Out_writes_bytes_(Length) PVOID To,
    _In_ ULONG Length);

NTSTATUS
QcmLinkDescribeGoogleBoard(
    _Inout_ PQCM_LINK Link);

NTSTATUS
QcmLinkPrepare(
    _Inout_ PQCM_LINK Link);

NTSTATUS
QcmLinkOpen(
    _Inout_ PQCM_LINK Link);

VOID
QcmLinkClose(
    _Inout_ PQCM_LINK Link);

/* Returns TRUE if there may be more to do */
BOOLEAN
QcmLinkPoll(
    _Inout_ PQCM_LINK Link);

NTSTATUS
QcmLinkQueue(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(HeaderLength) const VOID *Header,
    _In_ ULONG HeaderLength,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

/* router.c */

VOID
QcmRouterReceive(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const ULONG *Packet,
    _In_ ULONG Length);

NTSTATUS
QcmRouterSend(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Kind,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

ULONG
QcmRouterOpenPort(
    _Inout_ PQCM_LINK Link,
    _In_ PQCM_PORT_ROUTINE Routine,
    _In_opt_ PVOID Context);

VOID
QcmRouterClosePort(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG LocalPort);

VOID
QcmRouterOffer(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Service,
    _In_ ULONG Instance,
    _In_ ULONG LocalPort);

VOID
QcmQmiStart(
    _Out_ PQCM_QMI Message,
    _In_ UCHAR Kind,
    _In_ USHORT Transaction,
    _In_ USHORT Id);

VOID
QcmQmiAdd(
    _Inout_ PQCM_QMI Message,
    _In_ UCHAR Tag,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

VOID
QcmQmiAddResult(
    _Inout_ PQCM_QMI Message,
    _In_ BOOLEAN Success);

NTSTATUS
QcmQmiSend(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_ const QCM_QMI *Message);

BOOLEAN
QcmQmiParse(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _Out_ PUCHAR Kind,
    _Out_ PUSHORT Transaction,
    _Out_ PUSHORT Id);

const UCHAR *
QcmQmiFind(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ UCHAR Tag,
    _In_ ULONG Minimum,
    _Out_opt_ PULONG Size);

/* services.c */

VOID
QcmServicesStart(
    _Inout_ PQCM_LINK Link);

VOID
QcmServicesStop(
    _Inout_ PQCM_LINK Link);

VOID
QcmNotifierArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port);

/* start.c */

NTSTATUS
QcmModemStart(
    _Inout_ PQCM_LINK Link);

NTSTATUS
QcmSetOwners(
    _In_ PQCM_LINK Link,
    _In_ ULONG64 Physical,
    _In_ ULONG Size,
    _In_ ULONG From,
    _In_ ULONG To);

NTSTATUS
QcmSetRadioPower(
    _In_ PQCM_LINK Link,
    _In_ BOOLEAN On);

/* wlanfw.c */

VOID
QcmWifiArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port);

/* Valid once the firmware is ready. The state becomes QcmWifiRunning when the firmware has started its pipes. */
NTSTATUS
QcmWifiEnable(
    _Inout_ PQCM_LINK Link,
    _In_ const QCWLAN_SETUP *Setup);

VOID
QcmWifiDisable(
    _Inout_ PQCM_LINK Link);

NTSTATUS
QcmWifiSend(
    _Inout_ PQCM_LINK Link,
    _In_ const QCM_QMI *Message);
