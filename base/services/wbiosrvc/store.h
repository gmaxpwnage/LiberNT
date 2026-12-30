/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Which finger on the sensor belongs to which account
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define STORE_LIMIT                 16
#define STORE_SID_SIZE              68
#define STORE_FILE_LIMIT            (16 + STORE_LIMIT * 80)

typedef struct _WBIO_OWNER
{
    ULONG Size;
    UCHAR Sid[STORE_SID_SIZE];
} WBIO_OWNER, *PWBIO_OWNER;

typedef struct _WBIO_RECORD
{
    ULONG Template;
    UCHAR Finger;
    BOOLEAN Trusted;    /* may sign in: the password was given after this finger was added */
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

ULONG
StoreFormat(
    _In_ const WBIO_STORE *Store,
    _Out_writes_bytes_(STORE_FILE_LIMIT) PUCHAR File);

BOOLEAN
StoreSameOwner(
    _In_ const WBIO_OWNER *One,
    _In_ const WBIO_OWNER *Other);

PWBIO_RECORD
StoreFindTemplate(
    _In_ PWBIO_STORE Store,
    _In_ ULONG Template);

PWBIO_RECORD
StoreFindFinger(
    _In_ PWBIO_STORE Store,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger);

VOID
StoreRemove(
    _Inout_ PWBIO_STORE Store,
    _In_ PWBIO_RECORD Record);
