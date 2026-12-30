/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Common definitions
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define WIN32_NO_STATUS
#include <windows.h>
#include <winsvc.h>
#include <winioctl.h>
#include <winbio_ioctl.h>
#include <libernt/drivers/fingerprint.h>
#include <rpc.h>
#include <wbiosrvc_s.h>
#include "core.h"

#define NDEBUG
#include <debug.h>

typedef struct _CLIENT
{
    CORE_SESSION Core;
    ULONG_PTR Id;
    DWORD Session;
    BOOLEAN System;
    BOOLEAN Closing;
    ULONG Waiters;
} CLIENT, *PCLIENT;

/* engine.c. Quiet: the sensor does not wait for a finger until the lock is released */
extern WBIO_CORE Core;

DWORD
EngineStart(VOID);

VOID
EngineStop(VOID);

VOID
EngineLock(
    _In_ BOOLEAN Quiet);

VOID
EngineUnlock(
    _In_ BOOLEAN Quiet);

VOID
EngineWake(VOID);

VOID
EngineSleep(
    _In_ DWORD Milliseconds);

HRESULT
EngineGetSensor(
    _Out_ WBIO_SENSOR *Sensor);

/* sensor.c */
HANDLE
SensorOpen(
    _Out_ WBIO_SENSOR *Sensor);

HRESULT
SensorControl(
    _In_ HANDLE Device,
    _In_ DWORD Code,
    _In_reads_bytes_opt_(InputSize) PVOID Input,
    _In_ DWORD InputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ DWORD OutputSize);

DWORD
SensorBeginCapture(
    _In_ HANDLE Device,
    _In_ UCHAR Purpose,
    _Inout_ LPOVERLAPPED Overlapped);

/* FALSE if the capture was cancelled */
BOOLEAN
SensorEndCapture(
    _In_ HANDLE Device,
    _Inout_ LPOVERLAPPED Overlapped,
    _Out_ PCORE_SAMPLE Sample);

/* files.c */
VOID
FilesLoad(
    _Out_ PWBIO_STORE Store);

HRESULT
FilesSave(
    _In_ const WBIO_STORE *Store);

DWORD
FilesWrite(
    _In_ PCWSTR Path,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ DWORD Size);

DWORD
FilesRead(
    _In_ PCWSTR Path,
    _Out_writes_bytes_(Limit) PVOID Data,
    _In_ DWORD Limit,
    _Out_ PDWORD Size);

DWORD
FilesMakePath(
    _Out_writes_(Length) PWSTR Path,
    _In_ ULONG Length,
    _In_opt_ PCWSTR Directory,
    _In_ PCWSTR Name);

/* keys.c */
HRESULT
KeyCreate(
    _In_ const WBIO_OWNER *Owner,
    _In_ PCWSTR Name,
    _In_ BOOLEAN Replace,
    _Out_writes_bytes_(WBIO_KEY_SIZE) PUCHAR Modulus,
    _Out_writes_bytes_(WBIO_EXPONENT_SIZE) PUCHAR Exponent);

HRESULT
KeyOpen(
    _In_ const WBIO_OWNER *Owner,
    _In_ PCWSTR Name,
    _Out_writes_bytes_(WBIO_KEY_SIZE) PUCHAR Modulus,
    _Out_writes_bytes_(WBIO_EXPONENT_SIZE) PUCHAR Exponent);

HRESULT
KeySign(
    _In_ const WBIO_OWNER *Owner,
    _In_ PCWSTR Name,
    _In_reads_bytes_(WBIO_DIGEST_SIZE) PUCHAR Digest,
    _Out_writes_bytes_(WBIO_KEY_SIZE) PUCHAR Signature);

HRESULT
KeyDelete(
    _In_ const WBIO_OWNER *Owner,
    _In_ PCWSTR Name);

/* server.c */
RPC_STATUS
ServerStart(VOID);

VOID
ServerStop(VOID);
