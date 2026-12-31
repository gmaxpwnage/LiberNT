/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the biometric adapters that are part of the system and for registered databases
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <apitest.h>
#include <winreg.h>
#include <winbio.h>
#include <winbio_adapter.h>
#include <winbio_err.h>

static FARPROC Load(PCWSTR Name, PCSTR Function)
{
    WCHAR Path[MAX_PATH];
    HMODULE Module;

    GetSystemDirectoryW(Path, ARRAYSIZE(Path));
    wcscat(Path, L"\\WinBioPlugIns\\");
    wcscat(Path, Name);
    Module = LoadLibraryW(Path);
    ok(Module != NULL, "%ls: error %lu\n", Name, GetLastError());
    return Module ? GetProcAddress(Module, Function) : NULL;
}

static void TestSensor(void)
{
    PWINBIO_QUERY_SENSOR_INTERFACE_FN Query = (PWINBIO_QUERY_SENSOR_INTERFACE_FN)Load(L"WinBioSensorAdapter.dll", "WbioQuerySensorInterface");
    PWINBIO_SENSOR_INTERFACE Sensor = NULL;
    WINBIO_PIPELINE Pipeline = { 0 };
    WINBIO_REJECT_DETAIL Reject;
    HRESULT Status;

    if (!Query)
    {
        skip("no sensor adapter\n");
        return;
    }
    Status = Query(&Sensor);
    ok_hex(Status, S_OK);
    ok_hex(Sensor->Type, WINBIO_ADAPTER_TYPE_SENSOR);
    ok(Sensor->Version.MajorVersion >= 1 && Sensor->Size >= FIELD_OFFSET(WINBIO_SENSOR_INTERFACE, PipelineInit), "version %u, %Iu bytes\n",
       Sensor->Version.MajorVersion, Sensor->Size);
    Status = Sensor->Attach(NULL);
    ok_hex(Status, E_POINTER);
    Status = Sensor->FinishCapture(&Pipeline, &Reject);
    ok_hex(Status, WINBIO_E_INVALID_DEVICE_STATE);
}

static void TestStorage(void)
{
    PWINBIO_QUERY_STORAGE_INTERFACE_FN Query = (PWINBIO_QUERY_STORAGE_INTERFACE_FN)Load(L"WinBioStorageAdapter.dll", "WbioQueryStorageInterface");
    WINBIO_IDENTITY Everyone = { WINBIO_ID_TYPE_WILDCARD };
    PWINBIO_STORAGE_INTERFACE Storage = NULL;
    WINBIO_PIPELINE Pipeline = { 0 };
    HRESULT Status;

    if (!Query)
    {
        skip("no storage adapter\n");
        return;
    }
    Status = Query(&Storage);
    ok_hex(Status, S_OK);
    ok_hex(Storage->Type, WINBIO_ADAPTER_TYPE_STORAGE);
    Pipeline.SensorHandle = Pipeline.EngineHandle = Pipeline.StorageHandle = INVALID_HANDLE_VALUE;
    Pipeline.StorageInterface = Storage;
    Status = Storage->Attach(NULL);
    ok_hex(Status, E_POINTER);
    Status = Storage->Attach(&Pipeline);
    ok_hex(Status, S_OK);
    Status = Storage->Attach(&Pipeline);
    ok_hex(Status, WINBIO_E_INVALID_DEVICE_STATE);
    Everyone.Value.Wildcard = WINBIO_IDENTITY_WILDCARD;
    Status = Storage->QueryBySubject(&Pipeline, &Everyone, WINBIO_SUBTYPE_ANY);
    ok(FAILED(Status), "a query without a database worked\n");
    Status = Storage->Detach(&Pipeline);
    ok_hex(Status, S_OK);
    ok(!Pipeline.StorageContext, "the context is still there\n");
}

static void TestDatabases(void)
{
    static const GUID Id = { 0x5c1f7a02, 0x9d3e, 0x4b68, { 0x8e, 0x17, 0x40, 0xb2, 0xd6, 0x93, 0x5f, 0xc8 } };
    static const GUID Format = { 0x1b7e4d90, 0x26c5, 0x4fa3, { 0x91, 0x0b, 0x7d, 0x58, 0xe4, 0x3a, 0x06, 0xbf } };
    static const WCHAR Name[] = L"SYSTEM\\CurrentControlSet\\Services\\WbioSrvc\\Databases\\{5C1F7A02-9D3E-4B68-8E17-40B2D6935FC8}";
    static const WCHAR FormatText[] = L"1B7E4D90-26C5-4FA3-910B-7D58E43A06BF", Path[] = L"C:\\test\\fingers.dat", Connection[] = L"nowhere";
    DWORD Type = WINBIO_TYPE_FINGERPRINT, Attributes = WINBIO_DATABASE_TYPE_FILE;
    WINBIO_STORAGE_SCHEMA *Storage = NULL;
    SIZE_T Count = 0, Index;
    HRESULT Status;
    LONG Error;
    HKEY Key;

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, Name, 0, NULL, REG_OPTION_VOLATILE, KEY_WRITE, NULL, &Key, NULL);
    if (Error)
    {
        skip("no right to register a database: %ld\n", Error);
        return;
    }
    RegSetValueExW(Key, L"BiometricType", 0, REG_DWORD, (PBYTE)&Type, sizeof(Type));
    RegSetValueExW(Key, L"Attributes", 0, REG_DWORD, (PBYTE)&Attributes, sizeof(Attributes));
    RegSetValueExW(Key, L"Format", 0, REG_SZ, (PBYTE)FormatText, sizeof(FormatText));
    RegSetValueExW(Key, L"FilePath", 0, REG_SZ, (PBYTE)Path, sizeof(Path));
    RegSetValueExW(Key, L"ConnectionString", 0, REG_SZ, (PBYTE)Connection, sizeof(Connection));
    RegCloseKey(Key);

    Status = WinBioEnumDatabases(WINBIO_TYPE_FINGERPRINT, &Storage, &Count);
    ok_hex(Status, S_OK);
    for (Index = 0; Index < Count && !IsEqualGUID(&Storage[Index].DatabaseId, &Id); ++Index);
    ok(Index < Count, "the database is not among %Iu\n", Count);
    if (Index < Count)
    {
        ok_hex(Storage[Index].BiometricFactor, WINBIO_TYPE_FINGERPRINT);
        ok_hex(Storage[Index].Attributes, WINBIO_DATABASE_TYPE_FILE);
        ok(IsEqualGUID(&Storage[Index].DataFormat, &Format), "wrong format\n");
        ok_wstr(Storage[Index].FilePath, Path);
        ok_wstr(Storage[Index].ConnectionString, Connection);
    }
    if (Storage)
        WinBioFree(Storage);
    Error = RegDeleteKeyW(HKEY_LOCAL_MACHINE, Name);
    ok_long(Error, ERROR_SUCCESS);
}

START_TEST(Adapters)
{
    TestSensor();
    TestStorage();
    TestDatabases();
}
