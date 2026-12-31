/*
 * PROJECT:     LiberNT Windows Biometric Framework client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Accounts, credentials, settings and sensors
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "winbiop.h"
#include <wincred.h>
#include <sddl.h>
#include <stdlib.h>
#include <wchar.h>

#define PASSWORD_LIMIT              512
#define POLICY_KEY                  L"SOFTWARE\\Policies\\Microsoft\\Biometrics"
#define SIGN_IN_POLICY_KEY          POLICY_KEY L"\\Credential Provider"
#define ACCOUNTS_KEY                L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WinBio\\AccountInfo"

#define DATABASES_KEY               L"SYSTEM\\CurrentControlSet\\Services\\WbioSrvc\\Databases"

/* The provider of this system */
static const GUID ProviderId = { 0x6d1f2c8e, 0x3b0a, 0x4f56, { 0x9c, 0x41, 0x7e, 0x25, 0xd8, 0x0b, 0x93, 0x1a } };

BOOLEAN
ReadIdentity(
    _In_ const WINBIO_IDENTITY *Identity,
    _Out_ WBIO_SID *Sid)
{
    ULONG Size = Identity->Value.AccountSid.Size;

    ZeroMemory(Sid, sizeof(*Sid));
    if (Identity->Type != WINBIO_ID_TYPE_SID || Size < sizeof(SID) || Size > sizeof(Sid->Data) ||
        !IsValidSid((PSID)Identity->Value.AccountSid.Data) || GetLengthSid((PSID)Identity->Value.AccountSid.Data) > Size)
        return FALSE;
    Sid->Size = GetLengthSid((PSID)Identity->Value.AccountSid.Data);
    CopyMemory(Sid->Data, Identity->Value.AccountSid.Data, Sid->Size);
    return TRUE;
}

VOID
WriteIdentity(
    _In_ const WBIO_SID *Sid,
    _Out_ PWINBIO_IDENTITY Identity)
{
    ZeroMemory(Identity, sizeof(*Identity));
    if (!Sid->Size || Sid->Size > sizeof(Identity->Value.AccountSid.Data))
        return;
    Identity->Type = WINBIO_ID_TYPE_SID;
    Identity->Value.AccountSid.Size = Sid->Size;
    CopyMemory(Identity->Value.AccountSid.Data, Sid->Data, Sid->Size);
}

static
HRESULT
GetSensor(
    _Out_ WBIO_SENSOR *Sensor)
{
    RPC_BINDING_HANDLE Binding;
    HRESULT Status;

    ZeroMemory(Sensor, sizeof(*Sensor));
    Status = WbioConnect(&Binding);
    if (FAILED(Status))
        return Status;
    WBIO_CALL(Status, WbioGetSensor(Binding, Sensor));
    RpcBindingFree(&Binding);
    if (Status == WINBIO_E_SENSOR_UNAVAILABLE || Status == WBIO_NO_SERVICE)
        return S_FALSE;
    return Status;
}

static
VOID
ReadGuid(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_ GUID *Value)
{
    WCHAR Text[39];
    DWORD Size = sizeof(Text);

    ZeroMemory(Value, sizeof(*Value));
    if (!RegGetValueW(Key, NULL, Name, RRF_RT_REG_SZ, NULL, Text, &Size))
        (VOID)UuidFromStringW(Text, Value);
}

/* The setup information of a sensor registers its database here */
static
DWORD
ReadDatabases(
    _Out_writes_to_opt_(Limit, return) WINBIO_STORAGE_SCHEMA *Storage,
    _In_ DWORD Limit)
{
    DWORD Index, Count = 0, Length, Type, Size;
    WCHAR Name[40];
    HKEY Key, Entry;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, DATABASES_KEY, 0, KEY_READ, &Key))
        return 0;
    for (Index = 0; Count < Limit; ++Index)
    {
        GUID Id;

        Length = ARRAYSIZE(Name);
        if (RegEnumKeyExW(Key, Index, Name, &Length, NULL, NULL, NULL, NULL) == ERROR_NO_MORE_ITEMS)
            break;
        if (Length != 38 || Name[0] != L'{' || RegOpenKeyExW(Key, Name, 0, KEY_READ, &Entry))
            continue;
        Name[37] = UNICODE_NULL;
        Size = sizeof(Type);
        if (UuidFromStringW(Name + 1, &Id) == RPC_S_OK &&
            !RegGetValueW(Entry, NULL, L"BiometricType", RRF_RT_REG_DWORD, NULL, &Type, &Size) && Type == WINBIO_TYPE_FINGERPRINT)
        {
            if (Storage)
            {
                ZeroMemory(&Storage[Count], sizeof(*Storage));
                Storage[Count].BiometricFactor = Type;
                Storage[Count].DatabaseId = Id;
                ReadGuid(Entry, L"Format", &Storage[Count].DataFormat);
                Size = sizeof(Storage->Attributes);
                (VOID)RegGetValueW(Entry, NULL, L"Attributes", RRF_RT_REG_DWORD, NULL, &Storage[Count].Attributes, &Size);
                Size = sizeof(Storage->FilePath);
                (VOID)RegGetValueW(Entry, NULL, L"FilePath", RRF_RT_REG_SZ, NULL, Storage[Count].FilePath, &Size);
                Size = sizeof(Storage->ConnectionString);
                (VOID)RegGetValueW(Entry, NULL, L"ConnectionString", RRF_RT_REG_SZ, NULL, Storage[Count].ConnectionString, &Size);
            }
            ++Count;
        }
        RegCloseKey(Entry);
    }
    RegCloseKey(Key);
    return Count;
}

HRESULT
Enumerate(
    _In_ WINBIO_OPERATION_TYPE Operation,
    _In_ WINBIO_BIOMETRIC_TYPE Factor,
    _In_ SIZE_T Before,
    _Outptr_result_maybenull_ PUCHAR *Memory,
    _Out_ PSIZE_T Count)
{
    WBIO_SENSOR Sensor;
    HRESULT Status;
    DWORD Databases = 0;
    SIZE_T Size;
    PUCHAR Place;

    *Memory = NULL;
    *Count = 0;
    if (!Factor || Factor & ~KNOWN_FACTORS)
        return E_INVALIDARG;
    if (!(Factor & WINBIO_TYPE_FINGERPRINT))
        return S_OK;
    if (Operation == WINBIO_OPERATION_ENUM_BIOMETRIC_UNITS)
    {
        Status = GetSensor(&Sensor);
        if (Status != S_OK)
            return FAILED(Status) ? Status : S_OK;
        Size = sizeof(WINBIO_UNIT_SCHEMA);
    }
    else if (Operation == WINBIO_OPERATION_ENUM_DATABASES)
    {
        Databases = ReadDatabases(NULL, MAXDWORD);
        if (!Databases)
            return S_OK;
        Size = Databases * sizeof(WINBIO_STORAGE_SCHEMA);
    }
    else
        Size = sizeof(WINBIO_BSP_SCHEMA);
    *Memory = Allocate(Before + Size);
    if (!*Memory)
        return E_OUTOFMEMORY;
    *Count = 1;
    Place = *Memory + Before;
    if (Operation == WINBIO_OPERATION_ENUM_BIOMETRIC_UNITS)
    {
        WINBIO_UNIT_SCHEMA *Unit = (WINBIO_UNIT_SCHEMA *)Place;

        Unit->UnitId = WBIO_UNIT;
        Unit->PoolType = WINBIO_POOL_SYSTEM;
        Unit->BiometricFactor = WINBIO_TYPE_FINGERPRINT;
        Unit->SensorSubType = Sensor.SubType;
        Unit->Capabilities = Sensor.Capabilities;
        lstrcpynW(Unit->DeviceInstanceId, Sensor.DeviceInstanceId, WINBIO_MAX_STRING_LEN);
        lstrcpynW(Unit->Description, Sensor.Description, WINBIO_MAX_STRING_LEN);
        lstrcpynW(Unit->Manufacturer, Sensor.Manufacturer, WINBIO_MAX_STRING_LEN);
        lstrcpynW(Unit->Model, Sensor.Model, WINBIO_MAX_STRING_LEN);
        lstrcpynW(Unit->SerialNumber, Sensor.SerialNumber, WINBIO_MAX_STRING_LEN);
        Unit->FirmwareVersion.MajorVersion = Sensor.MajorVersion;
        Unit->FirmwareVersion.MinorVersion = Sensor.MinorVersion;
    }
    else if (Operation == WINBIO_OPERATION_ENUM_DATABASES)
        *Count = ReadDatabases((WINBIO_STORAGE_SCHEMA *)Place, Databases);
    else
    {
        WINBIO_BSP_SCHEMA *Provider = (WINBIO_BSP_SCHEMA *)Place;

        Provider->BiometricFactor = WINBIO_TYPE_FINGERPRINT;
        Provider->BspId = ProviderId;
        lstrcpynW(Provider->Description, L"Fingerprint Service Provider", WINBIO_MAX_STRING_LEN);
        lstrcpynW(Provider->Vendor, L"LiberNT", WINBIO_MAX_STRING_LEN);
        Provider->Version.MajorVersion = 1;
    }
    return S_OK;
}

static
BOOLEAN
ReadPolicy(
    _In_ PCWSTR Key,
    _In_ PCWSTR Name,
    _Out_ PDWORD Value)
{
    DWORD Size = sizeof(*Value);

    return RegGetValueW(HKEY_LOCAL_MACHINE, Key, Name, RRF_RT_REG_DWORD, NULL, Value, &Size) == ERROR_SUCCESS;
}

static
VOID
GetSetting(
    _In_ PCWSTR Key,
    _In_ PCWSTR Name,
    _Out_ BOOLEAN *Value,
    _Out_ PWINBIO_SETTING_SOURCE_TYPE Source)
{
    BOOLEAN Policy;
    DWORD Number;

    Policy = ReadPolicy(Key, Name, &Number);
    if (Value)
        *Value = !Policy || Number;
    if (Source)
        *Source = Policy ? WINBIO_SETTING_SOURCE_POLICY : WINBIO_SETTING_SOURCE_DEFAULT;
}

VOID
WINAPI
WinBioGetEnabledSetting(
    _Out_ BOOLEAN *Value,
    _Out_ PWINBIO_SETTING_SOURCE_TYPE Source)
{
    GetSetting(POLICY_KEY, L"Enabled", Value, Source);
}

VOID
WINAPI
WinBioGetLogonSetting(
    _Out_ BOOLEAN *Value,
    _Out_ PWINBIO_SETTING_SOURCE_TYPE Source)
{
    GetSetting(SIGN_IN_POLICY_KEY, L"Enabled", Value, Source);
}

VOID
WINAPI
WinBioGetDomainLogonSetting(
    _Out_ BOOLEAN *Value,
    _Out_ PWINBIO_SETTING_SOURCE_TYPE Source)
{
    GetSetting(SIGN_IN_POLICY_KEY, L"Domain Accounts", Value, Source);
}

HRESULT
WINAPI
WinBioGetEnrolledFactors(
    _In_ WINBIO_IDENTITY *AccountOwner,
    _Out_ WINBIO_BIOMETRIC_TYPE *EnrolledFactors)
{
    WCHAR Name[256];
    DWORD Factors, Index, Length, Size;
    PWSTR Text;
    WBIO_SID Sid;
    HKEY Key;

    if (!AccountOwner || !EnrolledFactors)
        return E_POINTER;
    *EnrolledFactors = 0;
    if (AccountOwner->Type != WINBIO_ID_TYPE_WILDCARD && !ReadIdentity(AccountOwner, &Sid))
        return E_INVALIDARG;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ACCOUNTS_KEY, 0, KEY_READ | KEY_WOW64_64KEY, &Key))
        return S_OK;
    if (AccountOwner->Type == WINBIO_ID_TYPE_SID)
    {
        Size = sizeof(Factors);
        if (ConvertSidToStringSidW(Sid.Data, &Text))
        {
            if (!RegGetValueW(Key, Text, L"EnrolledFactors", RRF_RT_REG_DWORD, NULL, &Factors, &Size))
                *EnrolledFactors = Factors;
            LocalFree(Text);
        }
    }
    else
    {
        for (Index = 0; Length = ARRAYSIZE(Name), !RegEnumKeyExW(Key, Index, Name, &Length, NULL, NULL, NULL, NULL); ++Index)
        {
            Size = sizeof(Factors);
            if (!RegGetValueW(Key, Name, L"EnrolledFactors", RRF_RT_REG_DWORD, NULL, &Factors, &Size))
                *EnrolledFactors |= Factors;
        }
    }
    RegCloseKey(Key);
    return S_OK;
}

static
HRESULT
Unprotect(
    _In_reads_(Length) PCWSTR Text,
    _In_ DWORD Length,
    _Out_writes_(PASSWORD_LIMIT) PWSTR Password)
{
    DWORD Limit = PASSWORD_LIMIT;

    ZeroMemory(Password, PASSWORD_LIMIT * sizeof(WCHAR));
    if (!CredUnprotectW(FALSE, (PWSTR)Text, Length, Password, &Limit))
        return HRESULT_FROM_WIN32(GetLastError());
    return S_OK;
}

static
HRESULT
ReadPassword(
    _In_reads_bytes_(Size) PUCHAR Credential,
    _In_ SIZE_T Size,
    _In_ WINBIO_CREDENTIAL_FORMAT Format,
    _Out_writes_(PASSWORD_LIMIT) PWSTR Password)
{
    DWORD UserLength = 0, DomainLength = 0, PasswordLength = PASSWORD_LIMIT;
    WCHAR User[CREDUI_MAX_USERNAME_LENGTH + 1], Domain[CREDUI_MAX_DOMAIN_TARGET_LENGTH + 1];
    CRED_PROTECTION_TYPE Protection = CredUnprotected;
    WCHAR Protected[PASSWORD_LIMIT];
    HRESULT Status = S_OK;
    SIZE_T Length;

    ZeroMemory(Password, PASSWORD_LIMIT * sizeof(WCHAR));
    if (Format == WINBIO_PASSWORD_PACKED)
    {
        UserLength = ARRAYSIZE(User);
        DomainLength = ARRAYSIZE(Domain);
        if (Size > MAXDWORD || !CredUnPackAuthenticationBufferW(0, Credential, (DWORD)Size, User, &UserLength, Domain, &DomainLength, Password, &PasswordLength))
            return E_INVALIDARG;
        lstrcpynW(Protected, Password, ARRAYSIZE(Protected));
        if (CredIsProtectedW(Protected, &Protection) && Protection != CredUnprotected)
            Status = Unprotect(Protected, (DWORD)wcslen(Protected) + 1, Password);
        SecureZeroMemory(Protected, sizeof(Protected));
        return Status;
    }
    if (Format != WINBIO_PASSWORD_GENERIC && Format != WINBIO_PASSWORD_PROTECTED)
        return E_INVALIDARG;
    Length = Size / sizeof(WCHAR);
    if (Size % sizeof(WCHAR) || !Length || Length > PASSWORD_LIMIT)
        return E_INVALIDARG;
    CopyMemory(Protected, Credential, Size);
    if (wcsnlen(Protected, Length) == Length)
        Status = E_INVALIDARG;
    else if (Format == WINBIO_PASSWORD_PROTECTED)
        Status = Unprotect(Protected, (DWORD)wcslen(Protected) + 1, Password);
    else
        lstrcpyW(Password, Protected);
    SecureZeroMemory(Protected, sizeof(Protected));
    return Status;
}

HRESULT
WINAPI
WinBioSetCredential(
    _In_ WINBIO_CREDENTIAL_TYPE Type,
    _In_reads_bytes_(CredentialSize) PUCHAR Credential,
    _In_ SIZE_T CredentialSize,
    _In_ WINBIO_CREDENTIAL_FORMAT Format)
{
    WCHAR Password[PASSWORD_LIMIT];
    RPC_BINDING_HANDLE Binding;
    HRESULT Status;

    if (!Credential)
        return E_POINTER;
    if (Type != WINBIO_CREDENTIAL_PASSWORD)
        return E_INVALIDARG;
    Status = ReadPassword(Credential, CredentialSize, Format, Password);
    if (SUCCEEDED(Status))
        Status = WbioConnect(&Binding);
    if (SUCCEEDED(Status))
    {
        WBIO_CALL(Status, WbioSetCredential(Binding, Password));
        RpcBindingFree(&Binding);
    }
    SecureZeroMemory(Password, sizeof(Password));
    return Status;
}

static
HRESULT
RemoveCredential(
    _In_ WBIO_SID *Owner)
{
    RPC_BINDING_HANDLE Binding;
    HRESULT Status;

    Status = WbioConnect(&Binding);
    if (FAILED(Status))
        return Status;
    WBIO_CALL(Status, WbioRemoveCredential(Binding, Owner));
    RpcBindingFree(&Binding);
    return Status;
}

HRESULT
WINAPI
WinBioRemoveCredential(
    _In_ WINBIO_IDENTITY Identity,
    _In_ WINBIO_CREDENTIAL_TYPE Type)
{
    WBIO_SID Owner;

    if ((Type != WINBIO_CREDENTIAL_PASSWORD && Type != WINBIO_CREDENTIAL_ALL) || !ReadIdentity(&Identity, &Owner))
        return E_INVALIDARG;
    return RemoveCredential(&Owner);
}

HRESULT
WINAPI
WinBioRemoveAllCredentials(VOID)
{
    WBIO_SID Everyone = { 0 };

    return RemoveCredential(&Everyone);
}

HRESULT
WINAPI
WinBioRemoveAllDomainCredentials(VOID)
{
    return S_OK;
}

HRESULT
WINAPI
WinBioGetCredentialState(
    _In_ WINBIO_IDENTITY Identity,
    _In_ WINBIO_CREDENTIAL_TYPE Type,
    _Out_ WINBIO_CREDENTIAL_STATE *CredentialState)
{
    RPC_BINDING_HANDLE Binding;
    WBIO_SID Owner;
    HRESULT Status;
    BYTE Set = FALSE;

    if (!CredentialState)
        return E_POINTER;
    *CredentialState = WINBIO_CREDENTIAL_NOT_SET;
    if (Type != WINBIO_CREDENTIAL_PASSWORD || !ReadIdentity(&Identity, &Owner))
        return E_INVALIDARG;
    Status = WbioConnect(&Binding);
    if (FAILED(Status))
        return Status;
    WBIO_CALL(Status, WbioGetCredential(Binding, &Owner, &Set));
    RpcBindingFree(&Binding);
    if (SUCCEEDED(Status) && Set)
        *CredentialState = WINBIO_CREDENTIAL_SET;
    return Status;
}

static
HRESULT
ChangeFocus(
    _In_ BOOLEAN Focus)
{
    UCHAR System[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(System);
    BOOL Member = FALSE;

    if (!CreateWellKnownSid(WinLocalSystemSid, NULL, System, &Size) || !CheckTokenMembership(NULL, System, &Member) || !Member)
        return E_ACCESSDENIED;
    SetManualFocus(Focus);
    return S_OK;
}

HRESULT
WINAPI
WinBioAcquireFocus(VOID)
{
    return ChangeFocus(TRUE);
}

HRESULT
WINAPI
WinBioReleaseFocus(VOID)
{
    return ChangeFocus(FALSE);
}
