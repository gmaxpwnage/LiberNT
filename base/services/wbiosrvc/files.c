/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Files that only the system can read
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "wbiosrvc.h"
#include <sddl.h>

#define FOLDER                      L"\\WinBioDatabase"
#define STORE_NAME                  L"accounts.dat"
#define FOLDER_SECURITY             L"D:P(A;OICI;FA;;;SY)"
#define FILE_SECURITY               L"D:P(A;;FA;;;SY)"

static
DWORD
MakeFolder(
    _In_ PCWSTR Path)
{
    SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes) };
    DWORD Error = ERROR_SUCCESS;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(FOLDER_SECURITY, SDDL_REVISION_1, &Attributes.lpSecurityDescriptor, NULL))
        return GetLastError();
    /* The sensor driver may have made the folder with the rights of the folder above it */
    if (!CreateDirectoryW(Path, &Attributes))
    {
        Error = GetLastError();
        if (Error == ERROR_ALREADY_EXISTS)
            Error = SetFileSecurityW(Path, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, Attributes.lpSecurityDescriptor)
                        ? ERROR_SUCCESS : GetLastError();
    }
    LocalFree(Attributes.lpSecurityDescriptor);
    return Error;
}

DWORD
FilesMakePath(
    _Out_writes_(Length) PWSTR Path,
    _In_ ULONG Length,
    _In_opt_ PCWSTR Directory,
    _In_ PCWSTR Name)
{
    ULONG Used = GetSystemDirectoryW(Path, Length);
    DWORD Error;

    if (!Used || Used + ARRAYSIZE(FOLDER) + (Directory ? wcslen(Directory) + 1 : 0) + wcslen(Name) + 1 > Length)
        return ERROR_FILENAME_EXCED_RANGE;
    lstrcatW(Path, FOLDER);
    Error = MakeFolder(Path);
    if (!Error && Directory)
    {
        lstrcatW(Path, L"\\");
        lstrcatW(Path, Directory);
        Error = MakeFolder(Path);
    }
    lstrcatW(Path, L"\\");
    lstrcatW(Path, Name);
    return Error;
}

DWORD
FilesWrite(
    _In_ PCWSTR Path,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ DWORD Size)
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
FilesRead(
    _In_ PCWSTR Path,
    _Out_writes_bytes_(Limit) PVOID Data,
    _In_ DWORD Limit,
    _Out_ PDWORD Size)
{
    DWORD Error = ERROR_SUCCESS;
    LARGE_INTEGER Length;
    HANDLE File;

    *Size = 0;
    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError();
    if (!GetFileSizeEx(File, &Length))
        Error = GetLastError();
    else if (Length.QuadPart > Limit)
        Error = ERROR_FILE_CORRUPT;
    else if (!ReadFile(File, Data, Length.LowPart, Size, NULL))
        Error = GetLastError();
    CloseHandle(File);
    return Error;
}

VOID
FilesLoad(
    _Out_ PWBIO_STORE Store)
{
    UCHAR File[STORE_FILE_LIMIT];
    WCHAR Path[MAX_PATH];
    DWORD Error, Size;

    ZeroMemory(Store, sizeof(*Store));
    Error = FilesMakePath(Path, ARRAYSIZE(Path), NULL, STORE_NAME);
    if (!Error)
        Error = FilesRead(Path, File, sizeof(File), &Size);
    if (!Error && !StoreParse(File, Size, Store))
        Error = ERROR_FILE_CORRUPT;
    if (Error && Error != ERROR_FILE_NOT_FOUND)
    {
        DPRINT1("wbiosrvc: the list of fingers cannot be used: %lu\n", Error);
    }
}

HRESULT
FilesSave(
    _In_ const WBIO_STORE *Store)
{
    UCHAR File[STORE_FILE_LIMIT];
    WCHAR Path[MAX_PATH];
    DWORD Error;

    Error = FilesMakePath(Path, ARRAYSIZE(Path), NULL, STORE_NAME);
    if (!Error)
        Error = FilesWrite(Path, File, StoreFormat(Store, File));
    return HRESULT_FROM_WIN32(Error);
}
