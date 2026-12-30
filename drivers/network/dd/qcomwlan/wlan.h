/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pipes, firmware services and firmware commands
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <libernt/drivers/qcwlanif.h>
#include "networks.h"
#include "association.h"

/* The caller of every function here holds the lock of the device */

#define QCW_PIPE_COUNT              12
#define QCW_ENDPOINT_COUNT          9
#define QCW_FIRMWARE_MEMORY_COUNT   16
#define QCW_SEND_BUFFER_COUNT       256
#define QCW_SEND_BUFFER_SIZE        2048
#define QCW_RECEIVE_BUFFER_COUNT    1024
#define QCW_RECEIVE_BUFFER_SIZE     2048
#define QCW_KEY_LENGTH              16

/* Services of the firmware: group, then number */
#define QCW_SERVICE_CONTROL             0x0001
#define QCW_SERVICE_COMMAND             0x0100
#define QCW_SERVICE_COMMAND_BEST_EFFORT 0x0101
#define QCW_SERVICE_COMMAND_BACKGROUND  0x0102
#define QCW_SERVICE_COMMAND_VIDEO       0x0103
#define QCW_SERVICE_COMMAND_VOICE       0x0104
#define QCW_SERVICE_DATA                0x0300
#define QCW_SERVICE_DATA_2              0x0301
#define QCW_SERVICE_DATA_3              0x0302
#define QCW_SERVICE_LOG                 0x0600
#define QCW_SERVICE_RAW                 0xfe00

typedef struct _QCW_DEVICE QCW_DEVICE, *PQCW_DEVICE;

/* Memory that the radio reads and writes */
typedef struct _QCW_MEMORY
{
    PUCHAR Address;
    ULONG64 Physical;
    ULONG Size;
} QCW_MEMORY, *PQCW_MEMORY;

typedef struct _QCW_DESCRIPTOR
{
    ULONG AddressLow;
    ULONG AddressHigh;
    USHORT Length;
    USHORT Flags;
    ULONG Hash;
} QCW_DESCRIPTOR, *PQCW_DESCRIPTOR;
C_ASSERT(sizeof(QCW_DESCRIPTOR) == 16);

/* Entry n of the ring always uses buffer n */
typedef struct _QCW_PIPE
{
    volatile QCW_DESCRIPTOR *Ring;
    ULONG64 RingPhysical;
    PUCHAR Buffers;
    ULONG64 BuffersPhysical;
    ULONG Read;
    ULONG Write;
} QCW_PIPE, *PQCW_PIPE;

typedef struct _QCW_ENDPOINT
{
    USHORT Service;
    UCHAR Pipe;
    UCHAR Sequence;
    ULONG MaximumLength;
} QCW_ENDPOINT, *PQCW_ENDPOINT;

typedef struct _QCW_COMMAND
{
    struct _QCW_COMMAND *Next;
    ULONG Capacity;
    ULONG Length;
    ULONG Data[ANYSIZE_ARRAY];
} QCW_COMMAND, *PQCW_COMMAND;

typedef enum _QCW_STATE
{
    QcwStopped,
    QcwWaitingForFirmware,
    QcwConnectingData,
    QcwConnectingCommands,
    QcwWaitingForServices,
    QcwInitializing,
    QcwStartingData,
    QcwReady,
    QcwFailed
} QCW_STATE;

/* What the firmware and the board can do */
typedef struct _QCW_CAPABILITIES
{
    ULONG Version;
    ULONG HighThroughput;
    ULONG VeryHighThroughput;
    ULONG VeryHighThroughputRates;
    ULONG Chains;
    ULONG RegulatoryDomain;
    ULONG Low2GHz;
    ULONG High2GHz;
    ULONG Low5GHz;
    ULONG High5GHz;
    /* The first 128 services take four bits of each word, the others all bits */
    ULONG Services[32];
    ULONG MoreServices[4];
    UCHAR Address[6];
} QCW_CAPABILITIES, *PQCW_CAPABILITIES;

typedef enum _QCW_LINK_STATE
{
    QcwLinkIdle,
    QcwLinkStarting,
    QcwLinkAddingPeer,
    QcwLinkAuthenticating,
    QcwLinkAssociating,
    QcwLinkUp,
    QcwLinkSigningOff,
    QcwLinkStopping
} QCW_LINK_STATE;

typedef enum _QCW_LINK_RESULT
{
    QcwLinkJoined,
    /* The code is the status or the reason from the access point */
    QcwLinkRefused,
    QcwLinkDropped,
    QcwLinkNoAnswer,
    QcwLinkBroken,
    /* Another network can be joined now */
    QcwLinkLeft
} QCW_LINK_RESULT;

typedef struct _QCW_LINK
{
    QCW_LINK_STATE State;
    ULONG64 Deadline;
    ULONG Attempts;
    ULONG LastFrame;
    ULONG ChannelMode;
    /* How the access point sends and receives */
    ULONG Mode;
    USHORT Sequence;
    USHORT Id;
    BOOLEAN PeerAdded;
    BOOLEAN IsUp;
    /* There is a pairwise key */
    BOOLEAN Encrypted;
    /* The handshake is over, or the network has none */
    BOOLEAN Authorized;
    QCW_NETWORK Network;
    QCW_ABILITIES Abilities;
    /* The security element of the request. Without one the network is open. */
    ULONG SecurityLength;
    UCHAR Security[QCW_MAXIMUM_SECURITY];
    /* The request is a whole frame, the answer has no header */
    ULONG RequestLength;
    UCHAR Request[QCW_MAXIMUM_JOIN_FRAME];
    ULONG AnswerLength;
    UCHAR Answer[QCW_MAXIMUM_ELEMENTS];
} QCW_LINK, *PQCW_LINK;

struct _QCW_DEVICE
{
    /* Set by the owner before QcwStart */
    PUCHAR Registers;
    QCW_MEMORY Memory;
    /* All receive buffers. The processor reads them through its cache, see QcwSyncReceived. */
    QCW_MEMORY ReceiveMemory;
    PVOID Owner;

    QCW_STATE State;
    volatile ULONG *ReadIndexes;
    QCW_PIPE Pipes[QCW_PIPE_COUNT];

    QCW_ENDPOINT Endpoints[QCW_ENDPOINT_COUNT];
    UCHAR DataEndpoint;
    UCHAR CommandEndpoint;
    ULONG CreditSize;
    ULONG Credits;
    PQCW_COMMAND FirstCommand;
    PQCW_COMMAND LastCommand;

    QCW_CAPABILITIES Capabilities;
    QCW_MEMORY FirmwareMemory[QCW_FIRMWARE_MEMORY_COUNT];
    ULONG FirmwareMemoryCount;
    QCW_MEMORY DataMemory;
    BOOLEAN Scanning;

    UCHAR Address[6];
    QCW_LINK Link;
    /* Wanted while a network is joined */
    BOOLEAN PowerSaving;
    /* What the firmware was told */
    BOOLEAN RadioSleeps;
    /* The buffers for sending that are free */
    USHORT SendFree[QCW_SEND_BUFFER_COUNT];
    ULONG SendFreeCount;
    BOOLEAN SendUsed[QCW_SEND_BUFFER_COUNT];
    /* Only the first part of a received frame says it */
    BOOLEAN ReceiveEncrypted;
};

/* Provided by the owner */

BOOLEAN
QcwAllocateMemory(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Size,
    _Out_ PQCW_MEMORY Memory);

VOID
QcwFreeMemory(
    _In_ PQCW_DEVICE Device,
    _Inout_ PQCW_MEMORY Memory);

/* Makes a part of the receive memory the same for the radio and the processor: before the radio gets it, and after it has written there */
VOID
QcwSyncReceived(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Offset,
    _In_ ULONG Length,
    _In_ BOOLEAN ToRadio);

/* The state is QcwReady or QcwFailed */
VOID
QcwStateChanged(
    _Inout_ PQCW_DEVICE Device);

/* A beacon or another management frame. Signal is in dBm. */
VOID
QcwManagementFrame(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Channel,
    _In_ LONG Signal,
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length);

/* A received data frame, with an 802.11 header */
VOID
QcwDataFrame(
    _Inout_ PQCW_DEVICE Device,
    _In_ BOOLEAN Encrypted,
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length);

VOID
QcwScanDone(
    _Inout_ PQCW_DEVICE Device,
    _In_ BOOLEAN Success);

VOID
QcwLinkChanged(
    _Inout_ PQCW_DEVICE Device,
    _In_ QCW_LINK_RESULT Result,
    _In_ USHORT Code);

/* pipes.c */

extern const QCWLAN_SETUP QcwSetup;

/* Bytes of QCW_DEVICE.Memory */
ULONG
QcwMemorySize(VOID);

VOID
QcwPipesStart(
    _Inout_ PQCW_DEVICE Device);

VOID
QcwPipesEnableInterrupts(
    _In_ PQCW_DEVICE Device,
    _In_ BOOLEAN Enable);

/* Needs no lock. QcwPipesEnableInterrupts lets the pipe interrupt again. */
VOID
QcwPipeMask(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Number);

/* Handles everything that has arrived, up to a limit for each pipe. Returns TRUE if there may be more. */
BOOLEAN
QcwPipesPoll(
    _Inout_ PQCW_DEVICE Device);

/* Copies both parts into the next buffer of the pipe */
NTSTATUS
QcwPipeSend(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Number,
    _In_ ULONG Endpoint,
    _In_reads_bytes_(HeaderLength) const VOID *Header,
    _In_ ULONG HeaderLength,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

/* endpoints.c */

NTSTATUS
QcwStart(
    _Inout_ PQCW_DEVICE Device);

VOID
QcwStop(
    _Inout_ PQCW_DEVICE Device);

VOID
QcwFail(
    _Inout_ PQCW_DEVICE Device,
    _In_z_ PCSTR Reason);

VOID
QcwServiceReceive(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length);

NTSTATUS
QcwServiceSend(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Endpoint,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

/* data.c */

/* Asks for the version of the data interface. The device is ready after the answer. */
NTSTATUS
QcwDataStart(
    _Inout_ PQCW_DEVICE Device);

VOID
QcwDataStop(
    _Inout_ PQCW_DEVICE Device);

/* Returns a buffer of QCW_SEND_BUFFER_SIZE bytes, or NULL when all are in use */
PUCHAR
QcwDataReserve(
    _Inout_ PQCW_DEVICE Device,
    _Out_ PULONG Entry,
    _Out_ PULONG64 Physical);

VOID
QcwDataRelease(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Entry);

/* Sends the data frame in a reserved buffer. The buffer is released when it has been sent, or at once on failure. */
NTSTATUS
QcwDataSend(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Entry,
    _In_ ULONG Length,
    _In_ BOOLEAN Encrypt);

VOID
QcwDataMessage(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length);

/* commands.c */

VOID
QcwCommandEvent(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length);

/* Sends waiting commands while the firmware has room for them */
VOID
QcwCommandsFlush(
    _Inout_ PQCW_DEVICE Device);

VOID
QcwCommandsDiscard(
    _Inout_ PQCW_DEVICE Device);

BOOLEAN
QcwHasService(
    _In_ PQCW_DEVICE Device,
    _In_ ULONG Service);

NTSTATUS
QcwCreateInterface(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_(6) const UCHAR *Address);

NTSTATUS
QcwSetChannels(
    _Inout_ PQCW_DEVICE Device);

/* Listens on all channels. Never transmits. */
NTSTATUS
QcwScan(
    _Inout_ PQCW_DEVICE Device);

/* link.c */

/* For a new interface */
NTSTATUS
QcwSetDefaults(
    _Inout_ PQCW_DEVICE Device);

/* Whether the radio may sleep between the beacons of a joined network */
NTSTATUS
QcwSetPowerSaving(
    _Inout_ PQCW_DEVICE Device,
    _In_ BOOLEAN PowerSaving);

/* Reports the outcome with QcwLinkChanged */
NTSTATUS
QcwJoin(
    _Inout_ PQCW_DEVICE Device,
    _In_ const QCW_NETWORK *Network,
    _In_reads_bytes_(SecurityLength) const UCHAR *Security,
    _In_ ULONG SecurityLength);

VOID
QcwLeave(
    _Inout_ PQCW_DEVICE Device);

/* To be called a few times each second while the link is neither idle nor up */
VOID
QcwLinkTick(
    _Inout_ PQCW_DEVICE Device);

NTSTATUS
QcwSetKey(
    _Inout_ PQCW_DEVICE Device,
    _In_ BOOLEAN Group,
    _In_ ULONG Index,
    _In_reads_(QCW_KEY_LENGTH) const UCHAR *Key);

VOID
QcwLinkFrame(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length);

VOID
QcwLinkFrameSent(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Entry);

VOID
QcwLinkPeerMapped(
    _Inout_ PQCW_DEVICE Device,
    _In_reads_(6) const UCHAR *Address);

/* Returns FALSE for an event that has nothing to do with the link */
BOOLEAN
QcwLinkEvent(
    _Inout_ PQCW_DEVICE Device,
    _In_ ULONG Id,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length);
