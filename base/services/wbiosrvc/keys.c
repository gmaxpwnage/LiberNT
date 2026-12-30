/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Keys of programs that a finger releases
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "wbiosrvc.h"
#include <bcrypt.h>
#include <sddl.h>

#define KEY_BITS                    (WBIO_KEY_SIZE * 8)
#define PRIVATE_BLOB_LIMIT          1024
#define HEX_DIGEST_LENGTH           (WBIO_DIGEST_SIZE * 2)

static SRWLOCK KeyLock = SRWLOCK_INIT;

static
DWORD
MakeKeyPath(
    _In_ const WBIO_OWNER *Owner,
    _In_ PCWSTR Name,
    _Out_writes_(MAX_PATH) PWSTR Path)
{
    static const WCHAR Digits[] = L"0123456789abcdef";
    WCHAR File[HEX_DIGEST_LENGTH + ARRAYSIZE(L".key")];
    UCHAR Digest[WBIO_DIGEST_SIZE];
    PWSTR Folder;
    DWORD Error;
    ULONG Index;

    if (!*Name || wcslen(Name) > WBIO_MAX_NAME)
        return ERROR_INVALID_PARAMETER;
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR)Name, (ULONG)(wcslen(Name) * sizeof(WCHAR)), Digest, sizeof(Digest)))
        return ERROR_INTERNAL_ERROR;
    for (Index = 0; Index < sizeof(Digest); ++Index)
    {
        File[Index * 2] = Digits[Digest[Index] >> 4];
        File[Index * 2 + 1] = Digits[Digest[Index] & 15];
    }
    lstrcpyW(File + HEX_DIGEST_LENGTH, L".key");
    if (!ConvertSidToStringSidW((PSID)Owner->Sid, &Folder))
        return GetLastError();
    Error = FilesMakePath(Path, MAX_PATH, Folder, File);
    LocalFree(Folder);
    return Error;
}

static
BOOLEAN
GetPublicPart(
    _In_ BCRYPT_KEY_HANDLE Key,
    _Out_writes_bytes_(WBIO_KEY_SIZE) PUCHAR Modulus,
    _Out_writes_bytes_(WBIO_EXPONENT_SIZE) PUCHAR Exponent)
{
    union
    {
        BCRYPT_RSAKEY_BLOB Header;
        UCHAR Bytes[sizeof(BCRYPT_RSAKEY_BLOB) + 8 + WBIO_KEY_SIZE];
    } Blob;
    ULONG Size;

    if (BCryptExportKey(Key, NULL, BCRYPT_RSAPUBLIC_BLOB, Blob.Bytes, sizeof(Blob), &Size, 0) || Size < sizeof(Blob.Header) ||
        Blob.Header.cbModulus != WBIO_KEY_SIZE || Blob.Header.cbPublicExp != WBIO_EXPONENT_SIZE ||
        Size < sizeof(Blob.Header) + WBIO_EXPONENT_SIZE + WBIO_KEY_SIZE)
        return FALSE;
    CopyMemory(Exponent, Blob.Bytes + sizeof(Blob.Header), WBIO_EXPONENT_SIZE);
    CopyMemory(Modulus, Blob.Bytes + sizeof(Blob.Header) + WBIO_EXPONENT_SIZE, WBIO_KEY_SIZE);
    return TRUE;
}

static
HRESULT
LoadKey(
    _In_ const WBIO_OWNER *Owner,
    _In_ PCWSTR Name,
    _Out_ BCRYPT_ALG_HANDLE *Algorithm,
    _Out_ BCRYPT_KEY_HANDLE *Key)
{
    UCHAR Blob[PRIVATE_BLOB_LIMIT];
    WCHAR Path[MAX_PATH];
    DWORD Error, Size;

    *Algorithm = NULL;
    *Key = NULL;
    Error = MakeKeyPath(Owner, Name, Path);
    if (!Error)
    {
        AcquireSRWLockShared(&KeyLock);
        Error = FilesRead(Path, Blob, sizeof(Blob), &Size);
        ReleaseSRWLockShared(&KeyLock);
    }
    if (Error)
        return HRESULT_FROM_WIN32(Error);
    if (BCryptOpenAlgorithmProvider(Algorithm, BCRYPT_RSA_ALGORITHM, NULL, 0) ||
        BCryptImportKeyPair(*Algorithm, NULL, BCRYPT_RSAPRIVATE_BLOB, Key, Blob, Size, 0))
        Error = ERROR_FILE_CORRUPT;
    SecureZeroMemory(Blob, sizeof(Blob));
    if (Error && *Algorithm)
    {
        BCryptCloseAlgorithmProvider(*Algorithm, 0);
        *Algorithm = NULL;
    }
    return HRESULT_FROM_WIN32(Error);
}

HRESULT
KeyCreate(
    _In_ const WBIO_OWNER *Owner,
    _In_ PCWSTR Name,
    _In_ BOOLEAN Replace,
    _Out_writes_bytes_(WBIO_KEY_SIZE) PUCHAR Modulus,
    _Out_writes_bytes_(WBIO_EXPONENT_SIZE) PUCHAR Exponent)
{
    BCRYPT_ALG_HANDLE Algorithm = NULL;
    BCRYPT_KEY_HANDLE Key = NULL;
    UCHAR Blob[PRIVATE_BLOB_LIMIT];
    WCHAR Path[MAX_PATH];
    ULONG Size = 0;
    DWORD Error;

    Error = MakeKeyPath(Owner, Name, Path);
    if (Error)
        return HRESULT_FROM_WIN32(Error);
    if (BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_RSA_ALGORITHM, NULL, 0) ||
        BCryptGenerateKeyPair(Algorithm, &Key, KEY_BITS, 0) || BCryptFinalizeKeyPair(Key, 0) ||
        !GetPublicPart(Key, Modulus, Exponent) ||
        BCryptExportKey(Key, NULL, BCRYPT_RSAPRIVATE_BLOB, Blob, sizeof(Blob), &Size, 0))
        Error = ERROR_INTERNAL_ERROR;
    if (!Error)
    {
        AcquireSRWLockExclusive(&KeyLock);
        if (!Replace && GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES)
            Error = ERROR_ALREADY_EXISTS;
        else
            Error = FilesWrite(Path, Blob, Size);
        ReleaseSRWLockExclusive(&KeyLock);
    }
    SecureZeroMemory(Blob, sizeof(Blob));
    if (Key)
        BCryptDestroyKey(Key);
    if (Algorithm)
        BCryptCloseAlgorithmProvider(Algorithm, 0);
    return HRESULT_FROM_WIN32(Error);
}

HRESULT
KeyOpen(
    _In_ const WBIO_OWNER *Owner,
    _In_ PCWSTR Name,
    _Out_writes_bytes_(WBIO_KEY_SIZE) PUCHAR Modulus,
    _Out_writes_bytes_(WBIO_EXPONENT_SIZE) PUCHAR Exponent)
{
    BCRYPT_ALG_HANDLE Algorithm;
    BCRYPT_KEY_HANDLE Key;
    HRESULT Status;

    Status = LoadKey(Owner, Name, &Algorithm, &Key);
    if (FAILED(Status))
        return Status;
    if (!GetPublicPart(Key, Modulus, Exponent))
        Status = HRESULT_FROM_WIN32(ERROR_FILE_CORRUPT);
    BCryptDestroyKey(Key);
    BCryptCloseAlgorithmProvider(Algorithm, 0);
    return Status;
}

HRESULT
KeySign(
    _In_ const WBIO_OWNER *Owner,
    _In_ PCWSTR Name,
    _In_reads_bytes_(WBIO_DIGEST_SIZE) PUCHAR Digest,
    _Out_writes_bytes_(WBIO_KEY_SIZE) PUCHAR Signature)
{
    BCRYPT_PKCS1_PADDING_INFO Padding = { BCRYPT_SHA256_ALGORITHM };
    BCRYPT_ALG_HANDLE Algorithm;
    BCRYPT_KEY_HANDLE Key;
    HRESULT Status;
    ULONG Size;

    Status = LoadKey(Owner, Name, &Algorithm, &Key);
    if (FAILED(Status))
        return Status;
    if (BCryptSignHash(Key, &Padding, Digest, WBIO_DIGEST_SIZE, Signature, WBIO_KEY_SIZE, &Size, BCRYPT_PAD_PKCS1) || Size != WBIO_KEY_SIZE)
        Status = HRESULT_FROM_WIN32(ERROR_INTERNAL_ERROR);
    BCryptDestroyKey(Key);
    BCryptCloseAlgorithmProvider(Algorithm, 0);
    return Status;
}

HRESULT
KeyDelete(
    _In_ const WBIO_OWNER *Owner,
    _In_ PCWSTR Name)
{
    WCHAR Path[MAX_PATH];
    DWORD Error;

    Error = MakeKeyPath(Owner, Name, Path);
    if (!Error)
    {
        AcquireSRWLockExclusive(&KeyLock);
        if (!DeleteFileW(Path))
            Error = GetLastError();
        ReleaseSRWLockExclusive(&KeyLock);
    }
    return HRESULT_FROM_WIN32(Error);
}
