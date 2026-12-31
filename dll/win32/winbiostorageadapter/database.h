/*
 * PROJECT:     LiberNT Windows Biometric Framework
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Database of the storage adapter
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define WIN32_NO_STATUS
#include <windows.h>
#include <winbio_adapter.h>

#define DATABASE_RECORD_LIMIT       1024
#define DATABASE_INDEX_LIMIT        256
#define DATABASE_BLOB_LIMIT         (4 * 1024 * 1024)
#define DATABASE_FILE_LIMIT         (64 * 1024 * 1024)

typedef struct _DATABASE_RECORD
{
    struct _DATABASE_RECORD *Next;
    WINBIO_IDENTITY Identity;
    UCHAR SubFactor;
    ULONG TemplateSize;
    ULONG PayloadSize;
    PULONG Index;
    PUCHAR Template;
    PUCHAR Payload;
} DATABASE_RECORD, *PDATABASE_RECORD;

typedef struct _DATABASE
{
    GUID Id;
    GUID Format;
    ULONG IndexCount;
    ULONG Count;
    PDATABASE_RECORD Records;
} DATABASE, *PDATABASE;

/* database.c */
BOOLEAN
DatabaseIsIdentity(
    _In_ const WINBIO_IDENTITY *Identity);

BOOLEAN
DatabaseMatches(
    _In_ const DATABASE_RECORD *Record,
    _In_ const WINBIO_IDENTITY *Identity,
    _In_ UCHAR SubFactor);

HRESULT
DatabaseMakeRecord(
    _In_ const DATABASE *Database,
    _In_ const WINBIO_STORAGE_RECORD *Contents,
    _Outptr_ PDATABASE_RECORD *Record);

VOID
DatabaseFreeRecords(
    _In_opt_ PDATABASE_RECORD Records);

HRESULT
DatabaseParse(
    _In_reads_bytes_(Size) const UCHAR *File,
    _In_ ULONG Size,
    _Out_ PDATABASE Database);

HRESULT
DatabaseFormat(
    _In_ const DATABASE *Database,
    _Outptr_result_bytebuffer_(*Size) PUCHAR *File,
    _Out_ PULONG Size);

/* files.c */
DWORD
FileRead(
    _In_ PCWSTR Path,
    _Outptr_result_bytebuffer_(*Size) PUCHAR *Data,
    _Out_ PULONG Size);

/* The old file stays until the new one is complete */
DWORD
FileWrite(
    _In_ PCWSTR Path,
    _In_reads_bytes_(Size) const UCHAR *Data,
    _In_ ULONG Size);

DWORD
FileDelete(
    _In_ PCWSTR Path);
