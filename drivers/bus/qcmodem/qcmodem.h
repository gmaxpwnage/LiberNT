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
#include "modem.h"
#define NDEBUG
#include <debug.h>

#define QCM_TAG                     'dMcQ'
#define QCM_INTERRUPT_COUNT         2

typedef struct _QCM_CACHED_FILE
{
    LIST_ENTRY Entry;
    ULONG Size;
    CHAR Name[QCM_NAME_LENGTH];
    UCHAR Data[ANYSIZE_ARRAY];
} QCM_CACHED_FILE, *PQCM_CACHED_FILE;

typedef struct _QCM_DEVICE
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT Pdo;
    PDEVICE_OBJECT Lower;
    UNICODE_STRING InterfaceName;

    ULONG InterruptLine[QCM_INTERRUPT_COUNT];
    BOOLEAN InterruptEdge[QCM_INTERRUPT_COUNT];
    PKINTERRUPT Interrupt[QCM_INTERRUPT_COUNT];
    KDPC Dpc;

    PETHREAD Thread;
    KEVENT WorkEvent;
    BOOLEAN Stopping;
    BOOLEAN Failed;

    /* Only the thread uses these */
    QCM_LINK Link;
    LIST_ENTRY Files;

    /* The Wi-Fi driver. The lock is held while its routine runs. */
    KMUTEX ClientLock;
    PQCWLAN_EVENT_ROUTINE ClientRoutine;
    PVOID ClientContext;
    const QCWLAN_SETUP *ClientSetup;
    BOOLEAN ClientIsNew;
    BOOLEAN ClientDisables;
} QCM_DEVICE, *PQCM_DEVICE;

/* hardware.c */

NTSTATUS
QcmFindHardware(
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

/* thread.c */

NTSTATUS
QcmStartThread(
    _Inout_ PQCM_DEVICE Device);

VOID
QcmStopThread(
    _Inout_ PQCM_DEVICE Device);

VOID
QcmFillInterface(
    _In_ PQCM_DEVICE Device,
    _Out_ PQCWLAN_FIRMWARE_INTERFACE Interface);
