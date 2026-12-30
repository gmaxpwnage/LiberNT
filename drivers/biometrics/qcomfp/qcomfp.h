/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Common definitions
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntifs.h>
#include <libernt/drivers/qcomprotected.h>
#include "secure.h"

#define QFP_TEMPLATE_LIMIT          5
#define QFP_SECRET_SIZE             32

/* Results of the fingerprint program above zero */
#define QFP_RESULT_WAIT_AGAIN       0x105
#define QFP_RESULT_POOR_IMAGE       0x106
#define QFP_RESULT_TOO_FAST         0x107
#define QFP_RESULT_ENROLL_FIRST     0x10F
#define QFP_RESULT_ENROLL_LAST      0x114

typedef struct _QFP_SENSOR
{
    QFP_CLIENT Client;
    ULONG Finger;
    ULONG Keeper;
} QFP_SENSOR, *PQFP_SENSOR;

typedef enum _QFP_STEP
{
    QfpWaitFingerLost,
    QfpCheckFingerLost,
    QfpWaitFingerDown,
    QfpCaptureImage,
    QfpSleep
} QFP_STEP;

NTSTATUS QfpFingerStart(_In_ PQFP_SENSOR Sensor);
NTSTATUS QfpFingerStep(_In_ PQFP_SENSOR Sensor, _In_ QFP_STEP Step, _Out_ PLONG Result);
NTSTATUS QfpFingerLoad(_In_ PQFP_SENSOR Sensor);
NTSTATUS QfpFingerStore(_In_ PQFP_SENSOR Sensor);
NTSTATUS QfpFingerBeginEnroll(_In_ PQFP_SENSOR Sensor);
NTSTATUS QfpFingerEnrollImage(_In_ PQFP_SENSOR Sensor, _Out_ PLONG Result, _Out_ PULONG Remaining);
NTSTATUS QfpFingerEndEnroll(_In_ PQFP_SENSOR Sensor, _Out_ PULONG Template);
NTSTATUS QfpFingerIdentify(_In_ PQFP_SENSOR Sensor, _Out_ PLONG Result, _Out_ PULONG Template, _Out_ PBOOLEAN Changed);
NTSTATUS QfpFingerList(_In_ PQFP_SENSOR Sensor, _Out_writes_(QFP_TEMPLATE_LIMIT) PULONG Templates, _Out_ PULONG Count);
NTSTATUS QfpFingerDelete(_In_ PQFP_SENSOR Sensor, _In_ ULONG Template);
NTSTATUS QfpFingerChallenge(_In_ PQFP_SENSOR Sensor, _Out_ PULONG64 Challenge);
NTSTATUS QfpFingerAuthorize(_In_ PQFP_SENSOR Sensor, _In_reads_bytes_(Size) const VOID *Token, _In_ ULONG Size);
NTSTATUS QfpFingerSetKey(_In_ PQFP_SENSOR Sensor, _In_reads_bytes_(Size) const VOID *Key, _In_ ULONG Size);

NTSTATUS QfpKeeperStart(_In_ PQFP_SENSOR Sensor);
NTSTATUS QfpKeeperAuthorizeEnroll(_In_ PQFP_SENSOR Sensor, _In_reads_(QFP_SECRET_SIZE) const UCHAR *Secret);

typedef enum _QFP_WAIT
{
    QfpWaitForLine,
    QfpWaitShortly
} QFP_WAIT;

/* FALSE ends the capture */
typedef BOOLEAN (*PQFP_WAIT_ROUTINE)(_In_ PQFP_SENSOR Sensor, _In_ QFP_WAIT Wait);

NTSTATUS QfpCapture(_In_ PQFP_SENSOR Sensor, _In_ PQFP_WAIT_ROUTINE Wait, _Out_ PLONG Result);
