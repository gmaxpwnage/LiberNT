/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver state
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntifs.h>
#include <stdio.h>
#include <stdlib.h>
#include <libernt/drivers/fdtdrv.h>
#include <libernt/drivers/qcwlanfw.h>
#include <libernt/drivers/qccellnet.h>
#include <libernt/drivers/qcaudio.h>
#include <libernt/drivers/qcsensor.h>
#include "modem.h"
#define NDEBUG
#include <debug.h>

#define QCM_TAG                     'dMcQ'
/* Two each from the modem and the audio processor: messages and signals */
#define QCM_INTERRUPT_COUNT         4
#define QCM_AUDIO_INTERRUPTS        2
#define QCM_CELL_MESSAGE_COUNT      32

typedef struct _QCM_CACHED_FILE
{
    LIST_ENTRY Entry;
    ULONG Size;
    CHAR Name[QCM_NAME_LENGTH];
    UCHAR Data[ANYSIZE_ARRAY];
} QCM_CACHED_FILE, *PQCM_CACHED_FILE;

typedef struct _QCM_CLIENT_REQUEST
{
    BOOLEAN Waits;
    BOOLEAN Runs;
    ULONG Number;
    CELLRADIO_REQUEST Request;
} QCM_CLIENT_REQUEST, *PQCM_CLIENT_REQUEST;

typedef struct _QCM_DEVICE
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT Lower;
    UNICODE_STRING InterfaceName;
    UNICODE_STRING NetworkName;
    UNICODE_STRING RadioName;
    UNICODE_STRING SoundName;
    UNICODE_STRING SensorName;

    ULONG InterruptLine[QCM_INTERRUPT_COUNT];
    BOOLEAN InterruptEdge[QCM_INTERRUPT_COUNT];
    PKINTERRUPT Interrupt[QCM_INTERRUPT_COUNT];
    KDPC Dpc;
    ULONG EngineLine;
    BOOLEAN EngineEdge;
    PKINTERRUPT EngineInterrupt;

    PETHREAD Thread;
    KEVENT WorkEvent;
    BOOLEAN Stopping;
    BOOLEAN Failed;
    /* The modem crashes when a call comes before the audio processor runs */
    BOOLEAN AudioReady;

    /* Only the thread uses these */
    QCM_LINK Link;
    LIST_ENTRY Files;
    PQCM_LINK Audio;
    BOOLEAN AudioOpen;

    /* The Wi-Fi driver. The lock is held while its routine runs. */
    KMUTEX ClientLock;
    PQCWLAN_EVENT_ROUTINE ClientRoutine;
    PVOID ClientContext;
    const QCWLAN_SETUP *ClientSetup;
    BOOLEAN ClientIsNew;
    BOOLEAN ClientDisables;

    /* The cellular network adapter. The lock is held while its routines run. */
    KMUTEX NetworkLock;
    PQCCELL_STATE_ROUTINE NetworkState;
    PQCCELL_PACKET_ROUTINE NetworkPacket;
    PVOID NetworkContext;
    BOOLEAN NetworkIsNew;
    CELLRADIO_STATUS NetworkStatus;

    /* The sound driver. The lock is held while its routine runs. */
    KMUTEX SoundLock;
    PQCAUDIO_RENDER_ROUTINE SoundRoutine;
    PVOID SoundContext;
    volatile BOOLEAN SoundOn;

    /* The sensor driver. The lock is held while its routine runs. */
    KMUTEX SensorLock;
    PQCSENSOR_SAMPLE_ROUTINE SensorRoutine;
    PVOID SensorContext;
    volatile ULONG SensorRates[QcSensorCount];

    /* What user mode sees of the cellular radio */
    KSPIN_LOCK CellLock;
    CELLRADIO_STATUS CellStatus;
    QCCELL_SETTINGS CellSettings;
    BOOLEAN CellSettingsAreNew;
    ULONG CellRequestNumber;
    QCM_CLIENT_REQUEST CellRequests[CELLRADIO_REQUEST_CLASSES];
    ULONG FirstMessage;
    /* Requests that wait for another state than the one they name */
    ULONG StateNumber;
    IO_CSQ WaitQueue;
    LIST_ENTRY WaitList;
    KSPIN_LOCK WaitLock;
    CELLRADIO_MESSAGE Messages[QCM_CELL_MESSAGE_COUNT];
} QCM_DEVICE, *PQCM_DEVICE;

/* hardware.c */

NTSTATUS
QcmFindHardware(
    _Inout_ PQCM_DEVICE Device);

/* Finds the audio processor and the sound chips, and starts the processor. Calls and sound need it, all else works without. */
NTSTATUS
QcmStartAudio(
    _Inout_ PQCM_DEVICE Device);

VOID
QcmUnmapAudio(
    _Inout_ PQCM_DEVICE Device);

VOID
QcmUnmapHardware(
    _Inout_ PQCM_DEVICE Device);

VOID
QcmUnmapFirmware(
    _Inout_ PQCM_LINK Link);

VOID
QcmConnectInterrupts(
    _Inout_ PQCM_DEVICE Device);

VOID
QcmDisconnectInterrupts(
    _Inout_ PQCM_DEVICE Device);

/* files.c */

NTSTATUS
QcmReadStorage(
    _Inout_ PQCM_DEVICE Device);

VOID
QcmFreeFiles(
    _Inout_ PQCM_DEVICE Device);

/* Without its settings the audio processor does not start the sensors */
NTSTATUS
QcmReadSettings(
    _Inout_ PQCM_RPC Rpc);

/* thread.c */

NTSTATUS
QcmStartThread(
    _Inout_ PQCM_DEVICE Device);

VOID
QcmStopThread(
    _Inout_ PQCM_DEVICE Device);

VOID
NTAPI
QcmReference(
    _In_ PVOID Context);

VOID
NTAPI
QcmDereference(
    _In_ PVOID Context);

VOID
QcmFillInterface(
    _In_ PQCM_DEVICE Device,
    _Out_ PQCWLAN_FIRMWARE_INTERFACE Interface);

/* soundio.c */

VOID
QcmSoundRender(
    _In_ PVOID Context,
    _Out_writes_(Count) PLONG Samples,
    _In_ ULONG Count);

VOID
QcmFillSoundInterface(
    _In_ PQCM_DEVICE Device,
    _Out_ PQCAUDIO_PLAYBACK_INTERFACE Interface);

/* sensorio.c */

VOID
QcmSensorDeliver(
    _In_ PVOID Context,
    _In_ ULONG Sensor,
    _In_reads_(Count) const ULONG *Values,
    _In_ ULONG Count);

VOID
QcmPollSensors(
    _Inout_ PQCM_DEVICE Device,
    _In_ ULONG Milliseconds);

VOID
QcmFillSensorInterface(
    _In_ PQCM_DEVICE Device,
    _Out_ PQCSENSOR_SOURCE_INTERFACE Interface);

/* cellio.c */

VOID
QcmCellInitialize(
    _Inout_ PQCM_DEVICE Device);

VOID
QcmCellSetReceiver(
    _Inout_ PQCM_DEVICE Device);

/* Returns TRUE while there is a call */
BOOLEAN
QcmCellFollowCalls(
    _Inout_ PQCM_DEVICE Device);

VOID
QcmCellHandleClients(
    _Inout_ PQCM_DEVICE Device);

/* Returns TRUE if there may be more packets */
BOOLEAN
QcmCellPollPackets(
    _Inout_ PQCM_DEVICE Device);

/* Ends the waiting of one file, or of all */
VOID
QcmCellStopWaiting(
    _Inout_ PQCM_DEVICE Device,
    _In_opt_ PFILE_OBJECT File);

NTSTATUS
QcmCellControl(
    _Inout_ PQCM_DEVICE Device,
    _Inout_ PIRP Irp);

VOID
QcmFillNetworkInterface(
    _In_ PQCM_DEVICE Device,
    _Out_ PQCCELL_NETWORK_INTERFACE Interface);
