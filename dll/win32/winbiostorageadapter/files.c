/*
 * PROJECT:     LiberNT Windows Biometric Framework
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Files of the storage adapter, which only the system can read
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "database.h"
#include <sddl.h>

#define FILE_SECURITY               L"D:P(A;;FA;;;SY)"

DWORD
FileRead(
    _In_ PCWSTR Path,
    _Outptr_result_bytebuffer_(*Size) PUCHAR *Data,
    _Out_ PULONG Size)
{
    DWORD Error = ERROR_SUCCESS;
    LARGE_INTEGER Length;
    HANDLE File;

    *Data = NULL;
    *Size = 0;
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!GetFileSizeEx(File, &Length))
        Error = GetLastError();
    else if (Length.QuadPart > DATABASE_FILE_LIMIT)
        Error = ERROR_FILE_CORRUPT;
    else
    {
        *Data = HeapAlloc(GetProcessHeap(), 0, Length.LowPart + 1);
        if (!*Data)
            Error = ERROR_NOT_ENOUGH_MEMORY;
        else if (!ReadFile(File, *Data, Length.LowPart, Size, NULL))
            Error = GetLastError();
        else if (*Size != Length.LowPart)
            Error = ERROR_READ_FAULT;
    }
    CloseHandle(File);
    if (Error && *Data)
    {
        HeapFree(GetProcessHeap(), 0, *Data);
        *Data = NULL;
    }
    return Error;
}

DWORD
FileWrite(
    _In_ PCWSTR Path,
    _In_reads_bytes_(Size) const UCHAR *Data,
    _In_ ULONG Size)
{
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes) };
    DWORD Error = ERROR_SUCCESS, Written;
    WCHAR New[MAX_PATH + 4];
    HANDLE File;

    if (wcslen(Path) >= MAX_PATH)
        return ERROR_FILENAME_EXCED_RANGE;
    lstrcpyW(New, Path);
    lstrcatW(New, L".new");
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(FILE_SECURITY, SDDL_REVISION_1, &Attributes.lpSecurityDescriptor, NULL))
        return GetLastError();
    DeleteFileW(New);
    File = CreateFileW(New, GENERIC_WRITE, 0, &Attributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        Error = GetLastError();
    LocalFree(Attributes.lpSecurityDescriptor);
    if (Error)
        return Error;
    if (!WriteFile(File, Data, Size, &Written, NULL) || !FlushFileBuffers(File))
        Error = GetLastError();
    else if (Written != Size)
        Error = ERROR_DISK_FULL;
    CloseHandle(File);
    if (!Error && !MoveFileExW(New, Path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        Error = GetLastError();
    if (Error)
        DeleteFileW(New);
    return Error;
}

DWORD
FileDelete(
    _In_ PCWSTR Path)
{
    return DeleteFileW(Path) ? ERROR_SUCCESS : GetLastError();
}
