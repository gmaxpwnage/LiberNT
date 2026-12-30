/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The device and what it owns
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include "qcomfp.h"
#include <wdf.h>

#define QFP_TAG                     'pfcQ'

typedef struct _QFP_DEVICE
{
    QFP_SENSOR Sensor;
    WDFQUEUE Captures;
    WDFWAITLOCK Lock;
    PKTHREAD Thread;
    KEVENT Wake;
    PUCHAR ResetPin;
    PUCHAR LinePin;
    PFILE_OBJECT StorageFile;
    PDEVICE_OBJECT Storage;
    volatile LONG Generation;
    LONG CaptureGeneration;
    volatile LONG Stopping;
    UCHAR Purpose;
    BOOLEAN Ready;
    BOOLEAN Failed;
    BOOLEAN Listening;
    BOOLEAN Enrolling;
    ULONG Remaining;
} QFP_DEVICE, *PQFP_DEVICE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(QFP_DEVICE, QfpGetDevice)

NTSTATUS QfpMapPins(_Inout_ PQFP_DEVICE Device, _In_ PDEVICE_OBJECT Physical);
VOID QfpUnmapPins(_Inout_ PQFP_DEVICE Device);
NTSTATUS QfpHardwareStart(_Inout_ PQFP_DEVICE Device);
VOID QfpHardwareStop(_Inout_ PQFP_DEVICE Device);
BOOLEAN QfpLineIsHigh(_In_ PQFP_DEVICE Device);

NTSTATUS QfpReadProgram(_Out_ PUCHAR *Image, _Out_ PULONG HeaderSize, _Out_ PULONG Size);
VOID QfpFreeProgram(_In_ PUCHAR Image);
NTSTATUS QfpReadDatabase(_Inout_ PQFP_CLIENT Client);
NTSTATUS QfpWriteDatabase(_Inout_ PQFP_CLIENT Client);
