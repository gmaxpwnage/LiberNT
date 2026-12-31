/*
 * PROJECT:     LiberNT Windows Biometric Framework
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Records of the storage adapter and the file they are kept in
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "database.h"

#define FILE_MAGIC                  0x42444E4C
#define FILE_VERSION                1

/* Both are followed by their data without gaps */
typedef struct _FILE_HEADER
{
    ULONG Magic;
    ULONG Version;
    ULONG Size;
    ULONG Checksum;     /* of everything behind it */
    GUID Id;
    GUID Format;
    ULONG IndexCount;
    ULONG Count;
} FILE_HEADER;

typedef struct _FILE_RECORD
{
    WINBIO_IDENTITY Identity;
    ULONG SubFactor;
    ULONG TemplateSize;
    ULONG PayloadSize;
} FILE_RECORD;

C_ASSERT(sizeof(FILE_HEADER) == 56);
C_ASSERT(sizeof(FILE_RECORD) == 88);

static
ULONG
Checksum(
    _In_reads_bytes_(Size) const UCHAR *Data,
    _In_ ULONG Size)
{
    ULONG Value = 0xFFFFFFFF, Index, Bit;

    for (Index = 0; Index < Size; ++Index)
    {
        Value ^= Data[Index];
        for (Bit = 0; Bit < 8; ++Bit)
            Value = Value >> 1 ^ (Value & 1 ? 0xEDB88320 : 0);
    }
    return ~Value;
}

BOOLEAN
DatabaseIsIdentity(
    _In_ const WINBIO_IDENTITY *Identity)
{
    switch (Identity->Type)
    {
        case WINBIO_ID_TYPE_NULL:
        case WINBIO_ID_TYPE_GUID:
        case WINBIO_ID_TYPE_SECURE_ID:
            return TRUE;

        case WINBIO_ID_TYPE_SID:
            return Identity->Value.AccountSid.Size && Identity->Value.AccountSid.Size <= sizeof(Identity->Value.AccountSid.Data);

        default:
            return FALSE;
    }
}

BOOLEAN
DatabaseMatches(
    _In_ const DATABASE_RECORD *Record,
    _In_ const WINBIO_IDENTITY *Identity,
    _In_ UCHAR SubFactor)
{
    if (SubFactor != WINBIO_SUBTYPE_ANY && SubFactor != Record->SubFactor)
        return FALSE;
    if (Identity->Type == WINBIO_ID_TYPE_WILDCARD)
        return TRUE;
    if (Identity->Type != Record->Identity.Type)
        return FALSE;
    switch (Identity->Type)
    {
        case WINBIO_ID_TYPE_NULL:
            return TRUE;

        case WINBIO_ID_TYPE_GUID:
            return !memcmp(&Identity->Value.TemplateGuid, &Record->Identity.Value.TemplateGuid, sizeof(GUID));

        case WINBIO_ID_TYPE_SID:
            return Identity->Value.AccountSid.Size == Record->Identity.Value.AccountSid.Size &&
                   !memcmp(Identity->Value.AccountSid.Data, Record->Identity.Value.AccountSid.Data, Record->Identity.Value.AccountSid.Size);

        case WINBIO_ID_TYPE_SECURE_ID:
            return !memcmp(Identity->Value.SecureId, Record->Identity.Value.SecureId, sizeof(Identity->Value.SecureId));

        default:
            return FALSE;
    }
}

static
PDATABASE_RECORD
Allocate(
    _In_ ULONG IndexCount,
    _In_ ULONG TemplateSize,
    _In_ ULONG PayloadSize)
{
    SIZE_T IndexSize = (SIZE_T)IndexCount * sizeof(ULONG);
    PDATABASE_RECORD Record;

    Record = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Record) + IndexSize + TemplateSize + PayloadSize);
    if (!Record)
        return NULL;
    Record->TemplateSize = TemplateSize;
    Record->PayloadSize = PayloadSize;
    Record->Index = (PULONG)(Record + 1);
    Record->Template = (PUCHAR)Record->Index + IndexSize;
    Record->Payload = Record->Template + TemplateSize;
    return Record;
}

HRESULT
DatabaseMakeRecord(
    _In_ const DATABASE *Database,
    _In_ const WINBIO_STORAGE_RECORD *Contents,
    _Outptr_ PDATABASE_RECORD *Record)
{
    *Record = NULL;
    if (Contents->IndexElementCount != Database->IndexCount || (Database->IndexCount && !Contents->IndexVector))
        return WINBIO_E_DATABASE_BAD_INDEX_VECTOR;
    if (!Contents->Identity || !DatabaseIsIdentity(Contents->Identity) || Contents->SubFactor == WINBIO_SUBTYPE_ANY ||
        !Contents->TemplateBlob || !Contents->TemplateBlobSize || Contents->TemplateBlobSize > DATABASE_BLOB_LIMIT ||
        (Contents->PayloadBlobSize && !Contents->PayloadBlob) || Contents->PayloadBlobSize > DATABASE_BLOB_LIMIT)
        return E_INVALIDARG;
    *Record = Allocate(Database->IndexCount, (ULONG)Contents->TemplateBlobSize, (ULONG)Contents->PayloadBlobSize);
    if (!*Record)
        return E_OUTOFMEMORY;
    (*Record)->Identity = *Contents->Identity;
    (*Record)->SubFactor = Contents->SubFactor;
    if (Database->IndexCount)
        CopyMemory((*Record)->Index, Contents->IndexVector, Database->IndexCount * sizeof(ULONG));
    CopyMemory((*Record)->Template, Contents->TemplateBlob, Contents->TemplateBlobSize);
    if (Contents->PayloadBlobSize)
        CopyMemory((*Record)->Payload, Contents->PayloadBlob, Contents->PayloadBlobSize);
    return S_OK;
}

VOID
DatabaseFreeRecords(
    _In_opt_ PDATABASE_RECORD Records)
{
    PDATABASE_RECORD Next;

    for (; Records; Records = Next)
    {
        Next = Records->Next;
        SecureZeroMemory(Records->Template, (SIZE_T)Records->TemplateSize + Records->PayloadSize);
        HeapFree(GetProcessHeap(), 0, Records);
    }
}

HRESULT
DatabaseParse(
    _In_reads_bytes_(Size) const UCHAR *File,
    _In_ ULONG Size,
    _Out_ PDATABASE Database)
{
    const ULONG Covered = FIELD_OFFSET(FILE_HEADER, Id);
    PDATABASE_RECORD Record, *Place = &Database->Records;
    ULONG Offset = sizeof(FILE_HEADER), IndexSize, Index;
    FILE_HEADER Header;
    FILE_RECORD Entry;

    ZeroMemory(Database, sizeof(*Database));
    if (Size < sizeof(Header))
        return WINBIO_E_DATABASE_CORRUPTED;
    CopyMemory(&Header, File, sizeof(Header));
    if (Header.Magic != FILE_MAGIC || Header.Version != FILE_VERSION || Header.Size != Size || Header.IndexCount > DATABASE_INDEX_LIMIT ||
        Header.Count > DATABASE_RECORD_LIMIT || Header.Checksum != Checksum(File + Covered, Size - Covered))
        return WINBIO_E_DATABASE_CORRUPTED;
    IndexSize = Header.IndexCount * sizeof(ULONG);
    for (Index = 0; Index < Header.Count; ++Index)
    {
        if (Size - Offset < sizeof(Entry))
            break;
        CopyMemory(&Entry, File + Offset, sizeof(Entry));
        Offset += sizeof(Entry);
        if (!DatabaseIsIdentity(&Entry.Identity) || Entry.SubFactor >= WINBIO_SUBTYPE_ANY || Entry.TemplateSize > DATABASE_BLOB_LIMIT ||
            Entry.PayloadSize > DATABASE_BLOB_LIMIT || Size - Offset < IndexSize + Entry.TemplateSize + Entry.PayloadSize)
            break;
        Record = Allocate(Header.IndexCount, Entry.TemplateSize, Entry.PayloadSize);
        if (!Record)
        {
            DatabaseFreeRecords(Database->Records);
            ZeroMemory(Database, sizeof(*Database));
            return E_OUTOFMEMORY;
        }
        Record->Identity = Entry.Identity;
        Record->SubFactor = (UCHAR)Entry.SubFactor;
        CopyMemory(Record->Index, File + Offset, IndexSize + Entry.TemplateSize + Entry.PayloadSize);
        Offset += IndexSize + Entry.TemplateSize + Entry.PayloadSize;
        *Place = Record;
        Place = &Record->Next;
    }
    if (Index < Header.Count || Offset != Size)
    {
        DatabaseFreeRecords(Database->Records);
        ZeroMemory(Database, sizeof(*Database));
        return WINBIO_E_DATABASE_CORRUPTED;
    }
    Database->Id = Header.Id;
    Database->Format = Header.Format;
    Database->IndexCount = Header.IndexCount;
    Database->Count = Header.Count;
    return S_OK;
}

HRESULT
DatabaseFormat(
    _In_ const DATABASE *Database,
    _Outptr_result_bytebuffer_(*Size) PUCHAR *File,
    _Out_ PULONG Size)
{
    const ULONG Covered = FIELD_OFFSET(FILE_HEADER, Id);
    SIZE_T Needed = sizeof(FILE_HEADER), Length;
    FILE_HEADER Header = { FILE_MAGIC, FILE_VERSION };
    const DATABASE_RECORD *Record;
    PUCHAR Place;

    *File = NULL;
    *Size = 0;
    for (Record = Database->Records; Record; Record = Record->Next)
    {
        Needed += sizeof(FILE_RECORD) + Database->IndexCount * sizeof(ULONG) + Record->TemplateSize + Record->PayloadSize;
        if (Needed > DATABASE_FILE_LIMIT)
            return WINBIO_E_DATABASE_FULL;
    }
    *File = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Needed);
    if (!*File)
        return E_OUTOFMEMORY;
    Place = *File + sizeof(Header);
    for (Record = Database->Records; Record; Record = Record->Next)
    {
        FILE_RECORD Entry = { Record->Identity, Record->SubFactor, Record->TemplateSize, Record->PayloadSize };

        CopyMemory(Place, &Entry, sizeof(Entry));
        Length = Database->IndexCount * sizeof(ULONG) + Record->TemplateSize + Record->PayloadSize;
        CopyMemory(Place + sizeof(Entry), Record->Index, Length);
        Place += sizeof(Entry) + Length;
    }
    Header.Size = (ULONG)Needed;
    Header.Id = Database->Id;
    Header.Format = Database->Format;
    Header.IndexCount = Database->IndexCount;
    Header.Count = Database->Count;
    CopyMemory(*File, &Header, sizeof(Header));
    Header.Checksum = Checksum(*File + Covered, Header.Size - Covered);
    CopyMemory(*File, &Header, sizeof(Header));
    *Size = Header.Size;
    return S_OK;
}
