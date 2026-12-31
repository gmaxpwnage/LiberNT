/*
 * PROJECT:     LiberNT Windows Biometric Framework
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Storage adapter that keeps the fingers in a file
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "database.h"

struct _WINIBIO_STORAGE_CONTEXT
{
    BOOLEAN Open;
    WCHAR Path[MAX_PATH];
    DATABASE Database;
    PDATABASE_RECORD Retired;       /* deleted, but the caller may still look at them */
    PDATABASE_RECORD Results[DATABASE_RECORD_LIMIT];
    ULONG ResultCount;
    ULONG Cursor;
};

static
HRESULT
CheckContext(
    _In_opt_ PWINBIO_PIPELINE Pipeline)
{
    if (!Pipeline)
        return E_POINTER;
    return Pipeline->StorageContext ? S_OK : WINBIO_E_INVALID_DEVICE_STATE;
}

static
HRESULT
CheckOpen(
    _In_opt_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CheckContext(Pipeline);

    return SUCCEEDED(Status) && !Pipeline->StorageContext->Open ? WINBIO_E_INVALID_DEVICE_STATE : Status;
}

static
VOID
DropResults(
    _Inout_ PWINIBIO_STORAGE_CONTEXT Context)
{
    Context->ResultCount = Context->Cursor = 0;
    DatabaseFreeRecords(Context->Retired);
    Context->Retired = NULL;
}

static
HRESULT
WINAPI
ClearContext(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CheckContext(Pipeline);

    if (SUCCEEDED(Status))
        DropResults(Pipeline->StorageContext);
    return Status;
}

static
HRESULT
WINAPI
CloseDatabase(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    PWINIBIO_STORAGE_CONTEXT Context;
    HRESULT Status = CheckContext(Pipeline);

    if (FAILED(Status))
        return Status;
    Context = Pipeline->StorageContext;
    DropResults(Context);
    DatabaseFreeRecords(Context->Database.Records);
    ZeroMemory(&Context->Database, sizeof(Context->Database));
    Context->Open = FALSE;
    return S_OK;
}

static
HRESULT
WINAPI
Attach(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    if (!Pipeline)
        return E_POINTER;
    if (Pipeline->StorageContext || Pipeline->StorageHandle != INVALID_HANDLE_VALUE)
        return WINBIO_E_INVALID_DEVICE_STATE;
    Pipeline->StorageContext = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Pipeline->StorageContext));
    return Pipeline->StorageContext ? S_OK : E_OUTOFMEMORY;
}

static
HRESULT
WINAPI
Detach(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CloseDatabase(Pipeline);

    if (FAILED(Status))
        return Status;
    HeapFree(GetProcessHeap(), 0, Pipeline->StorageContext);
    Pipeline->StorageContext = NULL;
    return S_OK;
}

static
HRESULT
FromError(
    _In_ DWORD Error)
{
    switch (Error)
    {
        case ERROR_SUCCESS:
            return S_OK;

        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
            return WINBIO_E_DATABASE_CANT_FIND;

        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            return WINBIO_E_DATABASE_LOCKED;

        case ERROR_FILE_CORRUPT:
            return WINBIO_E_DATABASE_CORRUPTED;

        default:
            return WINBIO_E_DATABASE_CANT_OPEN;
    }
}

static
HRESULT
Load(
    _In_ PCWSTR Path,
    _In_ const GUID *Id,
    _Out_ PDATABASE Database)
{
    PUCHAR File;
    HRESULT Status;
    ULONG Size;

    ZeroMemory(Database, sizeof(*Database));
    Status = FromError(FileRead(Path, &File, &Size));
    if (FAILED(Status))
        return Status;
    Status = DatabaseParse(File, Size, Database);
    SecureZeroMemory(File, Size);
    HeapFree(GetProcessHeap(), 0, File);
    if (SUCCEEDED(Status) && memcmp(&Database->Id, Id, sizeof(*Id)))
    {
        DatabaseFreeRecords(Database->Records);
        ZeroMemory(Database, sizeof(*Database));
        Status = WINBIO_E_DATABASE_CORRUPTED;
    }
    return Status;
}

static
HRESULT
Save(
    _In_ PWINIBIO_STORAGE_CONTEXT Context)
{
    PUCHAR File;
    HRESULT Status;
    ULONG Size;
    DWORD Error;

    Status = DatabaseFormat(&Context->Database, &File, &Size);
    if (FAILED(Status))
        return Status;
    Error = FileWrite(Context->Path, File, Size);
    SecureZeroMemory(File, Size);
    HeapFree(GetProcessHeap(), 0, File);
    return Error ? WINBIO_E_DATABASE_WRITE_ERROR : S_OK;
}

static
HRESULT
Prepare(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_opt_ PWINBIO_UUID DatabaseId,
    _In_opt_ LPCWSTR FilePath)
{
    HRESULT Status = CheckContext(Pipeline);

    if (FAILED(Status))
        return Status;
    if (!DatabaseId || !FilePath)
        return E_POINTER;
    if (Pipeline->StorageContext->Open)
        return WINBIO_E_INVALID_DEVICE_STATE;
    if (!*FilePath || wcslen(FilePath) >= MAX_PATH)
        return WINBIO_E_DATABASE_CANT_OPEN;
    lstrcpyW(Pipeline->StorageContext->Path, FilePath);
    return S_OK;
}

static
HRESULT
WINAPI
OpenDatabase(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PWINBIO_UUID DatabaseId,
    _In_ LPCWSTR FilePath,
    _In_ LPCWSTR ConnectString)
{
    HRESULT Status = Prepare(Pipeline, DatabaseId, FilePath);

    UNREFERENCED_PARAMETER(ConnectString);
    if (SUCCEEDED(Status))
        Status = Load(FilePath, DatabaseId, &Pipeline->StorageContext->Database);
    if (SUCCEEDED(Status))
        Pipeline->StorageContext->Open = TRUE;
    return Status;
}

/* The service comes here after every failure to open. Only a missing or damaged file may be replaced. */
static
HRESULT
WINAPI
CreateDatabase(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PWINBIO_UUID DatabaseId,
    _In_ WINBIO_BIOMETRIC_TYPE Factor,
    _In_ PWINBIO_UUID Format,
    _In_ LPCWSTR FilePath,
    _In_ LPCWSTR ConnectString,
    _In_ SIZE_T IndexElementCount,
    _In_ SIZE_T InitialSize)
{
    HRESULT Status = Prepare(Pipeline, DatabaseId, FilePath);
    PWINIBIO_STORAGE_CONTEXT Context;
    DATABASE Old;

    UNREFERENCED_PARAMETER(Factor);
    UNREFERENCED_PARAMETER(ConnectString);
    UNREFERENCED_PARAMETER(InitialSize);
    if (FAILED(Status))
        return Status;
    if (!Format)
        return E_POINTER;
    if (IndexElementCount > DATABASE_INDEX_LIMIT)
        return E_INVALIDARG;
    Status = Load(FilePath, DatabaseId, &Old);
    if (SUCCEEDED(Status))
        DatabaseFreeRecords(Old.Records);
    if (Status != WINBIO_E_DATABASE_CANT_FIND && Status != WINBIO_E_DATABASE_CORRUPTED)
        return WINBIO_E_DATABASE_CANT_CREATE;
    Context = Pipeline->StorageContext;
    Context->Database.Id = *DatabaseId;
    Context->Database.Format = *Format;
    Context->Database.IndexCount = (ULONG)IndexElementCount;
    Status = Save(Context);
    if (FAILED(Status))
    {
        ZeroMemory(&Context->Database, sizeof(Context->Database));
        return WINBIO_E_DATABASE_CANT_CREATE;
    }
    Context->Open = TRUE;
    return S_OK;
}

static
HRESULT
WINAPI
EraseDatabase(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PWINBIO_UUID DatabaseId,
    _In_ LPCWSTR FilePath,
    _In_ LPCWSTR ConnectString)
{
    HRESULT Status = Prepare(Pipeline, DatabaseId, FilePath);
    DATABASE Old;

    UNREFERENCED_PARAMETER(ConnectString);
    if (SUCCEEDED(Status))
        Status = Load(FilePath, DatabaseId, &Old);
    if (FAILED(Status))
        return Status;
    DatabaseFreeRecords(Old.Records);
    return FileDelete(FilePath) ? WINBIO_E_DATABASE_CANT_ERASE : S_OK;
}

static
HRESULT
WINAPI
GetDataFormat(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_UUID Format,
    _Out_ PWINBIO_VERSION Version)
{
    HRESULT Status = CheckOpen(Pipeline);

    if (FAILED(Status))
        return Status;
    if (!Format || !Version)
        return E_POINTER;
    *Format = Pipeline->StorageContext->Database.Format;
    Version->MajorVersion = 1;
    Version->MinorVersion = 0;
    return S_OK;
}

static
HRESULT
WINAPI
GetDatabaseSize(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PSIZE_T AvailableRecordCount,
    _Out_ PSIZE_T TotalRecordCount)
{
    HRESULT Status = CheckOpen(Pipeline);

    if (FAILED(Status))
        return Status;
    if (!AvailableRecordCount || !TotalRecordCount)
        return E_POINTER;
    *TotalRecordCount = Pipeline->StorageContext->Database.Count;
    *AvailableRecordCount = DATABASE_RECORD_LIMIT - *TotalRecordCount;
    return S_OK;
}

static
HRESULT
WINAPI
AddRecord(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PWINBIO_STORAGE_RECORD RecordContents)
{
    PWINIBIO_STORAGE_CONTEXT Context;
    HRESULT Status = CheckOpen(Pipeline);
    PDATABASE_RECORD Record, *Place;

    if (FAILED(Status))
        return Status;
    if (!RecordContents)
        return E_POINTER;
    Context = Pipeline->StorageContext;
    Status = DatabaseMakeRecord(&Context->Database, RecordContents, &Record);
    if (FAILED(Status))
        return Status;
    for (Place = &Context->Database.Records; *Place; Place = &(*Place)->Next)
    {
        if (DatabaseMatches(*Place, &Record->Identity, Record->SubFactor))
        {
            DatabaseFreeRecords(Record);
            return WINBIO_E_DUPLICATE_ENROLLMENT;
        }
    }
    if (Context->Database.Count >= DATABASE_RECORD_LIMIT)
    {
        DatabaseFreeRecords(Record);
        return WINBIO_E_DATABASE_FULL;
    }
    *Place = Record;
    ++Context->Database.Count;
    Status = Save(Context);
    if (FAILED(Status))
    {
        *Place = NULL;
        --Context->Database.Count;
        DatabaseFreeRecords(Record);
    }
    return Status;
}

static
HRESULT
WINAPI
DeleteRecord(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PWINBIO_IDENTITY Identity,
    _In_ WINBIO_BIOMETRIC_SUBTYPE SubFactor)
{
    PDATABASE_RECORD Record, Next, Kept = NULL, Gone = NULL, *KeptEnd = &Kept, *GoneEnd = &Gone, Before;
    HRESULT Status = CheckOpen(Pipeline);
    PWINIBIO_STORAGE_CONTEXT Context;
    ULONG Count = 0, Position, Old;
    BOOLEAN *Matches;

    if (FAILED(Status))
        return Status;
    if (!Identity)
        return E_POINTER;
    if (Identity->Type != WINBIO_ID_TYPE_WILDCARD && !DatabaseIsIdentity(Identity))
        return E_INVALIDARG;
    Context = Pipeline->StorageContext;
    Old = Context->Database.Count;
    Before = Context->Database.Records;
    Matches = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Old + 1);
    if (!Matches)
        return E_OUTOFMEMORY;
    for (Record = Before, Position = 0; Record; Record = Record->Next, ++Position)
    {
        Matches[Position] = DatabaseMatches(Record, Identity, SubFactor);
        Count += Matches[Position];
    }
    if (!Count)
    {
        HeapFree(GetProcessHeap(), 0, Matches);
        return WINBIO_E_DATABASE_NO_SUCH_RECORD;
    }
    for (Record = Before, Position = 0; Record; Record = Next, ++Position)
    {
        PDATABASE_RECORD **End = Matches[Position] ? &GoneEnd : &KeptEnd;

        Next = Record->Next;
        Record->Next = NULL;
        **End = Record;
        *End = &Record->Next;
    }
    Context->Database.Records = Kept;
    Context->Database.Count = Old - Count;
    Status = Save(Context);
    if (FAILED(Status))
    {
        PDATABASE_RECORD *Place = &Context->Database.Records;

        for (Position = 0; Position < Old; ++Position)
        {
            PDATABASE_RECORD *From = Matches[Position] ? &Gone : &Kept;

            Record = *From;
            *From = Record->Next;
            *Place = Record;
            Place = &Record->Next;
        }
        *Place = NULL;
        Context->Database.Count = Old;
    }
    else
    {
        *GoneEnd = Context->Retired;
        Context->Retired = Gone;
        Context->ResultCount = Context->Cursor = 0;
    }
    HeapFree(GetProcessHeap(), 0, Matches);
    return Status;
}

static
HRESULT
WINAPI
QueryBySubject(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ PWINBIO_IDENTITY Identity,
    _In_ WINBIO_BIOMETRIC_SUBTYPE SubFactor)
{
    WINBIO_IDENTITY Wanted;
    PWINIBIO_STORAGE_CONTEXT Context;
    HRESULT Status = CheckOpen(Pipeline);
    PDATABASE_RECORD Record;

    if (FAILED(Status))
        return Status;
    if (!Identity)
        return E_POINTER;
    if (Identity->Type != WINBIO_ID_TYPE_WILDCARD && !DatabaseIsIdentity(Identity))
        return E_INVALIDARG;
    Wanted = *Identity;
    Context = Pipeline->StorageContext;
    DropResults(Context);
    for (Record = Context->Database.Records; Record; Record = Record->Next)
    {
        if (DatabaseMatches(Record, &Wanted, SubFactor))
            Context->Results[Context->ResultCount++] = Record;
    }
    return Context->ResultCount ? S_OK : WINBIO_E_DATABASE_NO_RESULTS;
}

static
HRESULT
WINAPI
QueryByContent(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ WINBIO_BIOMETRIC_SUBTYPE SubFactor,
    _In_reads_(IndexElementCount) ULONG IndexVector[],
    _In_ SIZE_T IndexElementCount)
{
    PWINIBIO_STORAGE_CONTEXT Context;
    HRESULT Status = CheckOpen(Pipeline);
    PDATABASE_RECORD Record;

    if (FAILED(Status))
        return Status;
    Context = Pipeline->StorageContext;
    if (IndexElementCount != Context->Database.IndexCount)
        return WINBIO_E_DATABASE_BAD_INDEX_VECTOR;
    if (IndexElementCount && !IndexVector)
        return E_POINTER;
    Context->ResultCount = Context->Cursor = 0;
    for (Record = Context->Database.Records; Record; Record = Record->Next)
    {
        if ((SubFactor == WINBIO_SUBTYPE_ANY || SubFactor == Record->SubFactor) &&
            (!IndexElementCount || !memcmp(Record->Index, IndexVector, IndexElementCount * sizeof(ULONG))))
            Context->Results[Context->ResultCount++] = Record;
    }
    DatabaseFreeRecords(Context->Retired);
    Context->Retired = NULL;
    return Context->ResultCount ? S_OK : WINBIO_E_DATABASE_NO_RESULTS;
}

static
HRESULT
CheckResults(
    _In_opt_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CheckOpen(Pipeline);

    return SUCCEEDED(Status) && !Pipeline->StorageContext->ResultCount ? WINBIO_E_DATABASE_NO_RESULTS : Status;
}

static
HRESULT
WINAPI
GetRecordCount(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PSIZE_T RecordCount)
{
    HRESULT Status = CheckOpen(Pipeline);

    if (FAILED(Status))
        return Status;
    if (!RecordCount)
        return E_POINTER;
    *RecordCount = Pipeline->StorageContext->ResultCount;
    return *RecordCount ? S_OK : WINBIO_E_DATABASE_NO_RESULTS;
}

static
HRESULT
WINAPI
FirstRecord(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CheckResults(Pipeline);

    if (SUCCEEDED(Status))
        Pipeline->StorageContext->Cursor = 0;
    return Status;
}

static
HRESULT
WINAPI
NextRecord(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CheckResults(Pipeline);

    if (FAILED(Status))
        return Status;
    if (Pipeline->StorageContext->Cursor + 1 >= Pipeline->StorageContext->ResultCount)
        return WINBIO_E_DATABASE_NO_MORE_RECORDS;
    ++Pipeline->StorageContext->Cursor;
    return S_OK;
}

static
HRESULT
WINAPI
GetCurrentRecord(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_STORAGE_RECORD RecordContents)
{
    HRESULT Status = CheckResults(Pipeline);
    PDATABASE_RECORD Record;

    if (FAILED(Status))
        return Status;
    if (!RecordContents)
        return E_POINTER;
    Record = Pipeline->StorageContext->Results[Pipeline->StorageContext->Cursor];
    RecordContents->Identity = &Record->Identity;
    RecordContents->SubFactor = Record->SubFactor;
    RecordContents->IndexElementCount = Pipeline->StorageContext->Database.IndexCount;
    RecordContents->IndexVector = RecordContents->IndexElementCount ? Record->Index : NULL;
    RecordContents->TemplateBlob = Record->Template;
    RecordContents->TemplateBlobSize = Record->TemplateSize;
    RecordContents->PayloadBlob = Record->PayloadSize ? Record->Payload : NULL;
    RecordContents->PayloadBlobSize = Record->PayloadSize;
    return S_OK;
}

/* TODO: the control codes of a vendor */
static WINBIO_STORAGE_INTERFACE Interface =
{
    WINBIO_STORAGE_INTERFACE_VERSION_1,
    WINBIO_ADAPTER_TYPE_STORAGE,
    sizeof(Interface),
    { 0x3e95d2b6, 0xc80f, 0x4174, { 0xb1, 0xe7, 0x0a, 0x9c, 0x5d, 0x46, 0x38, 0xf2 } },
    .Attach = Attach,
    .Detach = Detach,
    .ClearContext = ClearContext,
    .CreateDatabase = CreateDatabase,
    .EraseDatabase = EraseDatabase,
    .OpenDatabase = OpenDatabase,
    .CloseDatabase = CloseDatabase,
    .GetDataFormat = GetDataFormat,
    .GetDatabaseSize = GetDatabaseSize,
    .AddRecord = AddRecord,
    .DeleteRecord = DeleteRecord,
    .QueryBySubject = QueryBySubject,
    .QueryByContent = QueryByContent,
    .GetRecordCount = GetRecordCount,
    .FirstRecord = FirstRecord,
    .NextRecord = NextRecord,
    .GetCurrentRecord = GetCurrentRecord
};

HRESULT
WINAPI
WbioQueryStorageInterface(
    _Out_ PWINBIO_STORAGE_INTERFACE *StorageInterface)
{
    if (!StorageInterface)
        return E_POINTER;
    *StorageInterface = &Interface;
    return S_OK;
}

BOOL
WINAPI
DllMain(
    HINSTANCE Instance,
    DWORD Reason,
    PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);
    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(Instance);
    return TRUE;
}
