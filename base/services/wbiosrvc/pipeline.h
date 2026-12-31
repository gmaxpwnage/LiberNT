/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sensor, engine and storage adapter of one biometric unit
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <winbio_adapter.h>
#include "core.h"

typedef struct _PIPELINE_DATABASE
{
    WINBIO_UUID Id;
    WINBIO_UUID Format;
    BOOLEAN Create;
    ULONG InitialSize;
    WCHAR Path[MAX_PATH];
    WCHAR Connection[MAX_PATH];
} PIPELINE_DATABASE, *PPIPELINE_DATABASE;

/* The three interfaces and the sensor handle are set. Nothing is left attached after a failure. */
HRESULT
PipelineOpen(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PPIPELINE_DATABASE Database,
    _In_ WINBIO_SENSOR_MODE Mode);

VOID
PipelineClose(
    _Inout_ PWINBIO_PIPELINE Pipeline);

HRESULT
PipelineStartCapture(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ WINBIO_BIR_PURPOSE Purpose,
    _Out_ LPOVERLAPPED *Overlapped);

/* FALSE if the capture was cancelled. Lost is set if the sensor does not work any more. */
BOOLEAN
PipelineFinishCapture(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ CORE_OPERATION Operation,
    _In_ WINBIO_BIR_PURPOSE Purpose,
    _In_ const WBIO_OWNER *Claim,
    _In_ UCHAR Finger,
    _Out_ PCORE_SAMPLE Sample,
    _Out_ PBOOLEAN Lost);

HRESULT
PipelineBeginEnroll(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger);

/* The enrollment is over in any case */
HRESULT
PipelineCommitEnroll(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger,
    _In_reads_bytes_(STORE_MARK_SIZE) const UCHAR *Mark,
    _Out_ PBOOLEAN New);

HRESULT
PipelineDiscardEnroll(
    _Inout_ PWINBIO_PIPELINE Pipeline);

HRESULT
PipelineList(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWBIO_STORE Store);

HRESULT
PipelineDelete(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger);
