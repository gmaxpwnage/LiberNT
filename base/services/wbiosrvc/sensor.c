/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds a fingerprint sensor and the adapters that its driver was installed with
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "wbiosrvc.h"
#include <cfgmgr32.h>
#include <devpkey.h>

#define ADAPTER_FOLDER              L"\\WinBioPlugIns\\"
#define CONFIGURATIONS_KEY          L"WinBio\\Configurations"
#define DATABASES_KEY               L"SYSTEM\\CurrentControlSet\\Services\\WbioSrvc\\Databases"
#define NAME_LENGTH                 64
#define GUID_LENGTH                 39

static
HRESULT
WINAPI
SetUnitStatus(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_reads_bytes_(Size) PWINBIO_EXTENDED_UNIT_STATUS Status,
    _In_ SIZE_T Size)
{
    if (!Pipeline || !Status)
        return E_POINTER;
    if (Size < sizeof(*Status))
        return E_INVALIDARG;
    DPRINT("wbiosrvc: sensor status %lu, reason %lx\n", Status->Availability, Status->ReasonCode);
    return S_OK;
}

static WINBIO_FRAMEWORK_INTERFACE Framework =
{
    WINBIO_FRAMEWORK_INTERFACE_VERSION_3_1,
    WINBIO_ADAPTER_TYPE_FRAMEWORK,
    sizeof(Framework),
    { 0x2f60a7d4, 0x91be, 0x4c0d, { 0xa3, 0x5b, 0x64, 0x0e, 0xc7, 0x18, 0xf2, 0x9d } },
    SetUnitStatus
};

static
HRESULT
Control(
    _In_ HANDLE Device,
    _In_ DWORD Code,
    _Out_writes_bytes_(Size) PVOID Output,
    _In_ DWORD Size,
    _Out_ PDWORD Bytes)
{
    OVERLAPPED Overlapped = { 0 };
    DWORD Error = ERROR_SUCCESS;

    *Bytes = 0;
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent)
        return HRESULT_FROM_WIN32(GetLastError());
    if (!DeviceIoControl(Device, Code, NULL, 0, Output, Size, NULL, &Overlapped))
        Error = GetLastError();
    if ((!Error || Error == ERROR_IO_PENDING) && GetOverlappedResult(Device, &Overlapped, Bytes, TRUE))
        Error = ERROR_SUCCESS;
    else if (!Error || Error == ERROR_IO_PENDING)
        Error = GetLastError();
    CloseHandle(Overlapped.hEvent);
    return HRESULT_FROM_WIN32(Error);
}

/* A sensor that supports several formats needs more than the structure */
static
PWINBIO_SENSOR_ATTRIBUTES
GetAttributes(
    _In_ HANDLE Device)
{
    PWINBIO_SENSOR_ATTRIBUTES Attributes;
    DWORD Size = 0, Bytes;

    if (FAILED(Control(Device, IOCTL_BIOMETRIC_GET_ATTRIBUTES, &Size, sizeof(Size), &Bytes)) || Bytes != sizeof(Size))
        Size = 0;
    Size = min(max(Size, sizeof(*Attributes)), SENSOR_ATTRIBUTES_LIMIT);
    Attributes = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    if (!Attributes)
        return NULL;
    if (SUCCEEDED(Control(Device, IOCTL_BIOMETRIC_GET_ATTRIBUTES, Attributes, Size, &Bytes)) &&
        Bytes >= FIELD_OFFSET(WINBIO_SENSOR_ATTRIBUTES, SupportedFormat) && SUCCEEDED(Attributes->WinBioHresult))
        return Attributes;
    HeapFree(GetProcessHeap(), 0, Attributes);
    return NULL;
}

static
VOID
CopyName(
    _Out_writes_(256) PWSTR To,
    _In_reads_(256) const WCHAR *From)
{
    CopyMemory(To, From, 255 * sizeof(WCHAR));
    To[255] = UNICODE_NULL;
}

static
VOID
Describe(
    _In_ const WINBIO_SENSOR_ATTRIBUTES *Attributes,
    _Inout_ WBIO_SENSOR *Sensor)
{
    Sensor->SubType = Attributes->SensorSubType;
    Sensor->Capabilities = Attributes->Capabilities;
    Sensor->MajorVersion = Attributes->FirmwareVersion.MajorVersion;
    Sensor->MinorVersion = Attributes->FirmwareVersion.MinorVersion;
    CopyName(Sensor->Manufacturer, Attributes->ManufacturerName);
    CopyName(Sensor->Model, Attributes->ModelName);
    CopyName(Sensor->Description, Attributes->ModelName);
    CopyName(Sensor->SerialNumber, Attributes->SerialNumber);
}

static
DWORD
ReadNumber(
    _In_ HKEY Key,
    _In_ PCWSTR Name)
{
    DWORD Value = 0, Size = sizeof(Value);

    return RegGetValueW(Key, NULL, Name, RRF_RT_REG_DWORD, NULL, &Value, &Size) ? 0 : Value;
}

static
BOOLEAN
ReadText(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_writes_(Length) PWSTR Text,
    _In_ DWORD Length)
{
    DWORD Size = Length * sizeof(WCHAR);

    if (!RegGetValueW(Key, NULL, Name, RRF_RT_REG_SZ, NULL, Text, &Size))
        return TRUE;
    Text[0] = UNICODE_NULL;
    return FALSE;
}

/* Setup information writes them with braces or without */
static
BOOLEAN
ReadGuid(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_ GUID *Value)
{
    WCHAR Text[GUID_LENGTH];
    ULONG Length;

    ZeroMemory(Value, sizeof(*Value));
    if (!ReadText(Key, Name, Text, ARRAYSIZE(Text)))
        return FALSE;
    Length = (ULONG)wcslen(Text);
    if (Text[0] == L'{' && Length == GUID_LENGTH - 1)
    {
        Text[Length - 1] = UNICODE_NULL;
        return UuidFromStringW(Text + 1, Value) == RPC_S_OK;
    }
    return UuidFromStringW(Text, Value) == RPC_S_OK;
}

static
DWORD
OpenConfiguration(
    _In_ PWSTR Instance,
    _Out_ PHKEY Configuration)
{
    WCHAR Name[ARRAYSIZE(CONFIGURATIONS_KEY) + NAME_LENGTH] = CONFIGURATIONS_KEY L"\\";
    HKEY Device;
    DEVINST Node;
    DWORD Error;

    if (CM_Locate_DevNodeW(&Node, Instance, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
        CM_Open_DevNode_Key(Node, KEY_READ, 0, RegDisposition_OpenExisting, &Device, CM_REGISTRY_HARDWARE) != CR_SUCCESS)
        return ERROR_NOT_FOUND;
    Error = RegOpenKeyExW(Device, CONFIGURATIONS_KEY, 0, KEY_READ, Configuration);
    if (!Error)
    {
        if (!ReadText(*Configuration, L"DefaultConfiguration", Name + ARRAYSIZE(CONFIGURATIONS_KEY), NAME_LENGTH))
            Error = ERROR_NOT_FOUND;
        RegCloseKey(*Configuration);
    }
    if (!Error)
        Error = RegOpenKeyExW(Device, Name, 0, KEY_READ, Configuration);
    RegCloseKey(Device);
    return Error;
}

static
HRESULT
ReadDatabase(
    _In_ HKEY Configuration,
    _Out_ PPIPELINE_DATABASE Database)
{
    WCHAR Name[ARRAYSIZE(DATABASES_KEY) + GUID_LENGTH], File[GUID_LENGTH + 4];
    const GUID *Id = &Database->Id;
    DWORD Error;
    HKEY Key;

    ZeroMemory(Database, sizeof(*Database));
    if (!ReadGuid(Configuration, L"DatabaseId", &Database->Id))
        return WINBIO_E_CONFIGURATION_FAILURE;
    wsprintfW(File, L"%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X.DAT", Id->Data1, Id->Data2, Id->Data3, Id->Data4[0], Id->Data4[1],
              Id->Data4[2], Id->Data4[3], Id->Data4[4], Id->Data4[5], Id->Data4[6], Id->Data4[7]);
    wsprintfW(Name, L"%s\\{%.36s}", DATABASES_KEY, File);
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Name, 0, KEY_READ, &Key);
    if (Error)
        return HRESULT_FROM_WIN32(Error);
    (VOID)ReadGuid(Key, L"Format", &Database->Format);
    Database->Create = ReadNumber(Key, L"AutoCreate") != 0;
    Database->InitialSize = ReadNumber(Key, L"InitialSize");
    (VOID)ReadText(Key, L"ConnectionString", Database->Connection, ARRAYSIZE(Database->Connection));
    if (ReadNumber(Key, L"AutoName"))
        Error = FilesMakePath(Database->Path, ARRAYSIZE(Database->Path), NULL, File);
    else
        (VOID)ReadText(Key, L"FilePath", Database->Path, ARRAYSIZE(Database->Path));
    RegCloseKey(Key);
    return HRESULT_FROM_WIN32(Error);
}

static
FARPROC
LoadAdapter(
    _In_ HKEY Configuration,
    _In_ PCWSTR Value,
    _In_ PCSTR Function,
    _Out_ HMODULE *Module)
{
    WCHAR Name[NAME_LENGTH], Path[MAX_PATH];
    FARPROC Query;
    UINT Length;

    *Module = NULL;
    if (!ReadText(Configuration, Value, Name, ARRAYSIZE(Name)) || wcspbrk(Name, L"\\/:"))
    {
        DPRINT1("wbiosrvc: the sensor has no %S\n", Value);
        return NULL;
    }
    Length = GetSystemDirectoryW(Path, ARRAYSIZE(Path));
    if (!Length || Length + ARRAYSIZE(ADAPTER_FOLDER) + ARRAYSIZE(Name) > ARRAYSIZE(Path))
        return NULL;
    lstrcatW(Path, ADAPTER_FOLDER);
    lstrcatW(Path, Name);
    *Module = LoadLibraryExW(Path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    Query = *Module ? GetProcAddress(*Module, Function) : NULL;
    if (!Query)
    {
        DPRINT1("wbiosrvc: %S cannot be used: %lu\n", Path, GetLastError());
    }
    return Query;
}

static
BOOLEAN
IsUsable(
    _In_ WINBIO_ADAPTER_INTERFACE_VERSION Version,
    _In_ WINBIO_ADAPTER_TYPE Type,
    _In_ USHORT Newest,
    _In_ WINBIO_ADAPTER_TYPE Wanted)
{
    if (Type == Wanted && Version.MajorVersion && Version.MajorVersion <= Newest)
        return TRUE;
    DPRINT1("wbiosrvc: adapter of type %lu, version %u.%u is not supported\n", Type, Version.MajorVersion, Version.MinorVersion);
    return FALSE;
}

static
BOOLEAN
LoadAdapters(
    _In_ HKEY Configuration,
    _Inout_ PSENSOR_UNIT Unit)
{
    PWINBIO_PIPELINE Pipeline = &Unit->Pipeline;
    PWINBIO_QUERY_SENSOR_INTERFACE_FN QuerySensor;
    PWINBIO_QUERY_ENGINE_INTERFACE_FN QueryEngine;
    PWINBIO_QUERY_STORAGE_INTERFACE_FN QueryStorage;

    QuerySensor = (PVOID)LoadAdapter(Configuration, L"SensorAdapterBinary", WINBIO_QUERY_SENSOR_INTERFACE_FN_NAME, &Unit->Modules[0]);
    QueryEngine = (PVOID)LoadAdapter(Configuration, L"EngineAdapterBinary", WINBIO_QUERY_ENGINE_INTERFACE_FN_NAME, &Unit->Modules[1]);
    QueryStorage = (PVOID)LoadAdapter(Configuration, L"StorageAdapterBinary", WINBIO_QUERY_STORAGE_INTERFACE_FN_NAME, &Unit->Modules[2]);
    return QuerySensor && QueryEngine && QueryStorage &&
           SUCCEEDED(QuerySensor(&Pipeline->SensorInterface)) && Pipeline->SensorInterface &&
           SUCCEEDED(QueryEngine(&Pipeline->EngineInterface)) && Pipeline->EngineInterface &&
           SUCCEEDED(QueryStorage(&Pipeline->StorageInterface)) && Pipeline->StorageInterface &&
           IsUsable(Pipeline->SensorInterface->Version, Pipeline->SensorInterface->Type, SENSOR_INTERFACE_NEWEST, WINBIO_ADAPTER_TYPE_SENSOR) &&
           IsUsable(Pipeline->EngineInterface->Version, Pipeline->EngineInterface->Type, ENGINE_INTERFACE_NEWEST, WINBIO_ADAPTER_TYPE_ENGINE) &&
           IsUsable(Pipeline->StorageInterface->Version, Pipeline->StorageInterface->Type, STORAGE_INTERFACE_NEWEST, WINBIO_ADAPTER_TYPE_STORAGE);
}

static
VOID
Release(
    _Inout_ PSENSOR_UNIT Unit)
{
    ULONG Index;

    if (Unit->Pipeline.SensorHandle != INVALID_HANDLE_VALUE)
        CloseHandle(Unit->Pipeline.SensorHandle);
    for (Index = 0; Index < ARRAYSIZE(Unit->Modules); ++Index)
    {
        if (Unit->Modules[Index])
            FreeLibrary(Unit->Modules[Index]);
    }
    ZeroMemory(Unit, sizeof(*Unit));
    Unit->Pipeline.SensorHandle = INVALID_HANDLE_VALUE;
}

static
BOOLEAN
OpenUnit(
    _In_ PCWSTR Path,
    _Out_ PSENSOR_UNIT Unit,
    _Out_ WBIO_SENSOR *Sensor)
{
    ULONG Size = sizeof(Sensor->DeviceInstanceId) - sizeof(WCHAR);
    PWINBIO_SENSOR_ATTRIBUTES Attributes;
    static PIPELINE_DATABASE Database;
    HRESULT Status;
    DEVPROPTYPE Type;
    DWORD Error, Mode;
    HKEY Key;

    ZeroMemory(Unit, sizeof(*Unit));
    ZeroMemory(Sensor, sizeof(*Sensor));
    Unit->Pipeline.FrameworkInterface = &Framework;
    Unit->Pipeline.SensorHandle = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (Unit->Pipeline.SensorHandle == INVALID_HANDLE_VALUE)
    {
        DPRINT1("wbiosrvc: %S does not open: %lu\n", Path, GetLastError());
        return FALSE;
    }
    Attributes = GetAttributes(Unit->Pipeline.SensorHandle);
    if (!Attributes || Attributes->SensorType != WINBIO_TYPE_FINGERPRINT ||
        CM_Get_Device_Interface_PropertyW(Path, &DEVPKEY_Device_InstanceId, &Type, (PBYTE)Sensor->DeviceInstanceId, &Size, 0) != CR_SUCCESS ||
        Type != DEVPROP_TYPE_STRING)
    {
        DPRINT1("wbiosrvc: %S is not a fingerprint sensor\n", Path);
        if (Attributes)
            HeapFree(GetProcessHeap(), 0, Attributes);
        Release(Unit);
        return FALSE;
    }
    Describe(Attributes, Sensor);
    HeapFree(GetProcessHeap(), 0, Attributes);

    Error = OpenConfiguration(Sensor->DeviceInstanceId, &Key);
    if (Error || !ReadNumber(Key, L"SystemSensor"))
    {
        DPRINT1("wbiosrvc: %S is not configured as a system sensor: %lu\n", Sensor->DeviceInstanceId, Error);
        if (!Error)
            RegCloseKey(Key);
        Release(Unit);
        return FALSE;
    }
    Mode = ReadNumber(Key, L"SensorMode");
    Status = ReadDatabase(Key, &Database);
    if (SUCCEEDED(Status) && !LoadAdapters(Key, Unit))
        Status = WINBIO_E_CONFIGURATION_FAILURE;
    RegCloseKey(Key);
    if (SUCCEEDED(Status))
        Status = PipelineOpen(&Unit->Pipeline, &Database, Mode ? Mode : WINBIO_SENSOR_BASIC_MODE);
    if (SUCCEEDED(Status))
        return TRUE;
    DPRINT1("wbiosrvc: %S cannot be used: %lx\n", Sensor->DeviceInstanceId, Status);
    Release(Unit);
    return FALSE;
}

BOOLEAN
SensorOpen(
    _Out_ PSENSOR_UNIT Unit,
    _Out_ WBIO_SENSOR *Sensor)
{
    GUID Class = GUID_DEVINTERFACE_BIOMETRIC_READER;
    PWSTR List = NULL, Path;
    BOOLEAN Opened = FALSE;
    CONFIGRET Result;
    ULONG Length;

    do
    {
        if (List)
            HeapFree(GetProcessHeap(), 0, List);
        List = NULL;
        if (CM_Get_Device_Interface_List_SizeW(&Length, &Class, NULL, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
            return FALSE;
        List = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)Length * sizeof(WCHAR));
        if (!List)
            return FALSE;
        Result = CM_Get_Device_Interface_ListW(&Class, NULL, List, Length, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    } while (Result == CR_BUFFER_SMALL);
    for (Path = List; Result == CR_SUCCESS && *Path && !Opened; Path += wcslen(Path) + 1)
        Opened = OpenUnit(Path, Unit, Sensor);
    HeapFree(GetProcessHeap(), 0, List);
    return Opened;
}

VOID
SensorClose(
    _Inout_ PSENSOR_UNIT Unit)
{
    PipelineClose(&Unit->Pipeline);
    Release(Unit);
}
