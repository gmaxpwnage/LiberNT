/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which program a touch belongs to and what it means
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <winbio_types.h>
#include "store.h"

#define CORE_FAILURE_LIMIT          5
#define CORE_PROOF_MILLISECONDS     10000
#define CORE_FINGER_LIMIT           16      /* of one account */

typedef enum _CORE_OPERATION
{
    CoreNothing,
    CoreIdentify,
    CoreVerify,
    CoreLocate,
    CoreEnroll
} CORE_OPERATION;

typedef enum _CORE_FOCUS
{
    CoreNoFocus,
    CoreWindowFocus,
    CoreManualFocus     /* the sign-in screen: goes before every program */
} CORE_FOCUS;

/* What the sensor and its engine made of one touch */
typedef struct _CORE_SAMPLE
{
    HRESULT Error;
    ULONG Reject;
    WBIO_OWNER Owner;       /* nobody if no finger matched */
    UCHAR Finger;
    BOOLEAN Marked;
    UCHAR Mark[STORE_MARK_SIZE];
    BOOLEAN Complete;       /* the finger can be added now */
    ULONG Percent;
} CORE_SAMPLE, *PCORE_SAMPLE;

typedef struct _CORE_RESULT
{
    HRESULT Status;
    WBIO_OWNER Owner;
    UCHAR Finger;
    BOOLEAN Match;
    ULONG Reject;
} CORE_RESULT, *PCORE_RESULT;

typedef struct _CORE_SESSION
{
    struct _CORE_SESSION *Next;
    WBIO_OWNER Owner;
    BOOLEAN Administrator;
    BOOLEAN Done;
    CORE_FOCUS Focus;
    CORE_OPERATION Operation;
    ULONG Order;
    WBIO_OWNER Claim;
    UCHAR Finger;
    BOOLEAN Proven;
    ULONGLONG ProofTime;
    CORE_RESULT Result;
} CORE_SESSION, *PCORE_SESSION;

/* None of these may run while the sensor waits for a finger */
typedef struct _CORE_DEVICE
{
    HRESULT (*Begin)(_In_ PVOID Context, _In_ const WBIO_OWNER *Owner, _In_ UCHAR Finger);
    HRESULT (*Commit)(_In_ PVOID Context, _In_ const WBIO_OWNER *Owner, _In_ UCHAR Finger, _Out_ PBOOLEAN New);
    HRESULT (*Discard)(_In_ PVOID Context);
    HRESULT (*List)(_In_ PVOID Context, _Out_ PWBIO_STORE Store);
    HRESULT (*Delete)(_In_ PVOID Context, _In_ const WBIO_OWNER *Owner, _In_ UCHAR Finger);
    HRESULT (*Save)(_In_ PVOID Context, _In_ const WBIO_STORE *Store);
} CORE_DEVICE, *PCORE_DEVICE;

typedef struct _WBIO_CORE
{
    const CORE_DEVICE *Device;
    PVOID Context;
    WBIO_STORE Store;
    PCORE_SESSION Sessions;
    ULONG Order;
    ULONG Failures;
    PCORE_SESSION Locker;
    PCORE_SESSION Enroller;
    UCHAR EnrollFinger;
    BOOLEAN EnrollReady;
    ULONG EnrollPercent;
} WBIO_CORE, *PWBIO_CORE;

/* Reads the fingers from the database of a sensor that was just opened */
HRESULT
CoreLoad(
    _Inout_ PWBIO_CORE Core,
    _In_ PWBIO_STORE Trusted);

VOID
CoreAddSession(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session);

VOID
CoreRemoveSession(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session);

HRESULT
CoreStart(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session,
    _In_ CORE_OPERATION Operation,
    _In_opt_ const WBIO_OWNER *Claim,
    _In_ UCHAR Finger);

VOID
CoreCancel(
    _Inout_ PCORE_SESSION Session);

PCORE_SESSION
CoreNext(
    _In_ PWBIO_CORE Core);

/* The purpose of the capture for the session */
UCHAR
CorePrepare(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session);

VOID
CoreTouch(
    _Inout_ PWBIO_CORE Core,
    _Inout_ PCORE_SESSION Session,
    _In_ const CORE_SAMPLE *Sample,
    _In_ ULONGLONG Now);

/* S_FALSE while another session has the sensor for itself */
HRESULT
CoreLock(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session);

VOID
CoreUnlock(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session);

HRESULT
CoreEnrollBegin(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session,
    _In_ UCHAR Finger);

HRESULT
CoreEnrollCommit(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session,
    _Out_ PBOOLEAN New);

HRESULT
CoreEnrollDiscard(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session);

HRESULT
CoreEnumerate(
    _In_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session,
    _In_ const WBIO_OWNER *Owner,
    _Out_writes_(CORE_FINGER_LIMIT) PUCHAR Fingers,
    _Out_ PULONG Count);

HRESULT
CoreDelete(
    _Inout_ PWBIO_CORE Core,
    _In_ PCORE_SESSION Session,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger);

/* No owner stands for all accounts */
HRESULT
CoreSetTrust(
    _Inout_ PWBIO_CORE Core,
    _In_opt_ const WBIO_OWNER *Owner,
    _In_ BOOLEAN Trusted);

BOOLEAN
CoreIsTrusted(
    _In_ PWBIO_CORE Core,
    _In_ const WBIO_OWNER *Owner);

/* TRUE once after the user of the session has shown a finger that may sign in */
BOOLEAN
CoreTakeProof(
    _Inout_ PCORE_SESSION Session,
    _In_ ULONGLONG Now);
