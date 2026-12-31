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
#include <rpc.h>
#include <wbiosrvc_s.h>
#include "pipeline.h"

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
#define SENSOR_ATTRIBUTES_LIMIT     0x10000
#define SENSOR_INTERFACE_NEWEST     6
#define ENGINE_INTERFACE_NEWEST     6
#define STORAGE_INTERFACE_NEWEST    5

typedef struct _SENSOR_UNIT
{
    WINBIO_PIPELINE Pipeline;
    HMODULE Modules[3];
} SENSOR_UNIT, *PSENSOR_UNIT;

BOOLEAN
SensorOpen(
    _Out_ PSENSOR_UNIT Unit,
    _Out_ WBIO_SENSOR *Sensor);

VOID
SensorClose(
    _Inout_ PSENSOR_UNIT Unit);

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

/* Lets programs see without the service whether an account has a finger */
VOID
ServerPublishAccounts(VOID);
