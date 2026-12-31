/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Fingers of the accounts, and which of them may sign in
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define STORE_LIMIT                 128
#define STORE_SID_SIZE              68
#define STORE_MARK_SIZE             32
#define STORE_FILE_LIMIT            (16 + STORE_LIMIT * 108)

typedef struct _WBIO_OWNER
{
    ULONG Size;
    UCHAR Sid[STORE_SID_SIZE];
} WBIO_OWNER, *PWBIO_OWNER;

/* The database of the sensor keeps the mark together with the finger. A finger that is added again gets a new one. */
typedef struct _WBIO_RECORD
{
    UCHAR Finger;
    BOOLEAN Trusted;    /* may sign in: the password was given after this finger was added */
    BOOLEAN Marked;
    UCHAR Mark[STORE_MARK_SIZE];
    WBIO_OWNER Owner;
} WBIO_RECORD, *PWBIO_RECORD;

typedef struct _WBIO_STORE
{
    ULONG Count;
    WBIO_RECORD Records[STORE_LIMIT];
} WBIO_STORE, *PWBIO_STORE;

BOOLEAN
StoreParse(
    _In_reads_bytes_(Size) const UCHAR *File,
    _In_ ULONG Size,
    _Out_ PWBIO_STORE Store);

/* Only the fingers that may sign in */
ULONG
StoreFormat(
    _In_ const WBIO_STORE *Store,
    _Out_writes_bytes_(STORE_FILE_LIMIT) PUCHAR File);

BOOLEAN
StoreSameOwner(
    _In_ const WBIO_OWNER *One,
    _In_ const WBIO_OWNER *Other);

PWBIO_RECORD
StoreFindMark(
    _In_ PWBIO_STORE Store,
    _In_ const WBIO_OWNER *Owner,
    _In_reads_bytes_(STORE_MARK_SIZE) const UCHAR *Mark);

PWBIO_RECORD
StoreFindFinger(
    _In_ PWBIO_STORE Store,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger);

/* A finger may sign in if the other store holds the very same one with that right */
VOID
StoreTakeTrust(
    _Inout_ PWBIO_STORE Store,
    _In_ PWBIO_STORE From);
