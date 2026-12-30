/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     One touch of the sensor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomfp.h"

#define CAPTURE_ATTEMPTS            4

NTSTATUS
QfpCapture(
    _In_ PQFP_SENSOR Sensor,
    _In_ PQFP_WAIT_ROUTINE Wait,
    _Out_ PLONG Result)
{
    ULONG Attempt = 0;
    NTSTATUS Status;
    LONG Ignored;

    /* The finger of the previous touch has to leave first */
    for (;;)
    {
        Status = QfpFingerStep(Sensor, QfpWaitFingerLost, Result);
        if (!NT_SUCCESS(Status))
            goto Exit;
        if (!Wait(Sensor, QfpWaitForLine))
            goto Cancelled;
        Status = QfpFingerStep(Sensor, QfpCheckFingerLost, Result);
        if (!NT_SUCCESS(Status))
            goto Exit;
        if (*Result != QFP_RESULT_WAIT_AGAIN)
            break;
        if (!Wait(Sensor, QfpWaitShortly))
            goto Cancelled;
    }
    do
    {
        Status = QfpFingerStep(Sensor, QfpWaitFingerDown, Result);
        if (!NT_SUCCESS(Status))
            goto Exit;
        if (!Wait(Sensor, QfpWaitForLine))
            goto Cancelled;
        Status = QfpFingerStep(Sensor, QfpCaptureImage, Result);
    } while (NT_SUCCESS(Status) && *Result == QFP_RESULT_TOO_FAST && ++Attempt < CAPTURE_ATTEMPTS);
    goto Exit;

Cancelled:
    Status = STATUS_CANCELLED;
Exit:
    if (!NT_SUCCESS(Status))
        (VOID)QfpFingerStep(Sensor, QfpSleep, &Ignored);
    return Status;
}
