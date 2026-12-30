/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests to the driver of the fingerprint sensor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "wbiosrvc.h"
#include <cfgmgr32.h>
#include <devpkey.h>

#define SAMPLE_BUFFER_SIZE          4096

static union
{
    WINBIO_CAPTURE_PARAMETERS Parameters;
    WINBIO_CAPTURE_DATA Data;
    UCHAR Bytes[SAMPLE_BUFFER_SIZE];
} Capture;

HRESULT
SensorControl(
    _In_ HANDLE Device,
    _In_ DWORD Code,
    _In_reads_bytes_opt_(InputSize) PVOID Input,
    _In_ DWORD InputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ DWORD OutputSize)
{
    OVERLAPPED Overlapped = { 0 };
    DWORD Bytes = 0, Error = ERROR_SUCCESS;

    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent)
        return HRESULT_FROM_WIN32(GetLastError());
    if (!DeviceIoControl(Device, Code, Input, InputSize, Output, OutputSize, NULL, &Overlapped))
        Error = GetLastError();
    if (Error == ERROR_IO_PENDING)
        Error = ERROR_SUCCESS;
    if (!Error && !GetOverlappedResult(Device, &Overlapped, &Bytes, TRUE))
        Error = GetLastError();
    CloseHandle(Overlapped.hEvent);
    if (Error == ERROR_BUSY || Error == ERROR_NOT_READY)
        return WINBIO_E_DEVICE_BUSY;
    if (Error || Bytes != OutputSize)
        return WINBIO_E_DEVICE_FAILURE;
    return S_OK;
}

static
VOID
Describe(
    _In_ PCWSTR Path,
    _In_ const WINBIO_SENSOR_ATTRIBUTES *Attributes,
    _Out_ WBIO_SENSOR *Sensor)
{
    ULONG Size = sizeof(Sensor->DeviceInstanceId) - sizeof(WCHAR);
    DEVPROPTYPE Type;

    ZeroMemory(Sensor, sizeof(*Sensor));
    Sensor->SubType = Attributes->SensorSubType;
    Sensor->Capabilities = Attributes->Capabilities;
    Sensor->MajorVersion = Attributes->FirmwareVersion.MajorVersion;
    Sensor->MinorVersion = Attributes->FirmwareVersion.MinorVersion;
    lstrcpynW(Sensor->Manufacturer, Attributes->ManufacturerName, ARRAYSIZE(Sensor->Manufacturer));
    lstrcpynW(Sensor->Model, Attributes->ModelName, ARRAYSIZE(Sensor->Model));
    lstrcpynW(Sensor->Description, Attributes->ModelName, ARRAYSIZE(Sensor->Description));
    lstrcpynW(Sensor->SerialNumber, Attributes->SerialNumber, ARRAYSIZE(Sensor->SerialNumber));
    if (CM_Get_Device_Interface_PropertyW(Path, &DEVPKEY_Device_InstanceId, &Type, (PBYTE)Sensor->DeviceInstanceId, &Size, 0) != CR_SUCCESS ||
        Type != DEVPROP_TYPE_STRING)
        Sensor->DeviceInstanceId[0] = UNICODE_NULL;
}

/* Only sensors that match and keep the fingers themselves */
HANDLE
SensorOpen(
    _Out_ WBIO_SENSOR *Sensor)
{
    GUID Class = GUID_DEVINTERFACE_BIOMETRIC_READER;
    WINBIO_SENSOR_ATTRIBUTES Attributes;
    HANDLE Device = INVALID_HANDLE_VALUE;
    FINGER_TEMPLATES Templates;
    PWSTR List = NULL, Path;
    CONFIGRET Result;
    ULONG Length;

    ZeroMemory(Sensor, sizeof(*Sensor));
    do
    {
        if (List)
            HeapFree(GetProcessHeap(), 0, List);
        List = NULL;
        if (CM_Get_Device_Interface_List_SizeW(&Length, &Class, NULL, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
            return INVALID_HANDLE_VALUE;
        List = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)Length * sizeof(WCHAR));
        if (!List)
            return INVALID_HANDLE_VALUE;
        Result = CM_Get_Device_Interface_ListW(&Class, NULL, List, Length, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    } while (Result == CR_BUFFER_SMALL);
    for (Path = List; Result == CR_SUCCESS && *Path; Path += wcslen(Path) + 1)
    {
        Device = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (Device == INVALID_HANDLE_VALUE)
        {
            DPRINT1("wbiosrvc: %S does not open: %lu\n", Path, GetLastError());
            continue;
        }
        if (SUCCEEDED(SensorControl(Device, IOCTL_BIOMETRIC_GET_ATTRIBUTES, NULL, 0, &Attributes, sizeof(Attributes))) &&
            Attributes.SensorType == WINBIO_TYPE_FINGERPRINT &&
            SensorControl(Device, IOCTL_FINGER_LIST, NULL, 0, &Templates, sizeof(Templates)) != WINBIO_E_DEVICE_FAILURE)
        {
            Describe(Path, &Attributes, Sensor);
            break;
        }
        CloseHandle(Device);
        Device = INVALID_HANDLE_VALUE;
    }
    HeapFree(GetProcessHeap(), 0, List);
    return Device;
}

DWORD
SensorBeginCapture(
    _In_ HANDLE Device,
    _In_ UCHAR Purpose,
    _Inout_ LPOVERLAPPED Overlapped)
{
    ZeroMemory(&Capture, sizeof(Capture));
    Capture.Parameters.PayloadSize = sizeof(Capture.Parameters);
    Capture.Parameters.Purpose = Purpose;
    Capture.Parameters.Format.Owner = WINBIO_ANSI_381_FORMAT_OWNER;
    Capture.Parameters.Format.Type = WINBIO_ANSI_381_FORMAT_TYPE;
    Capture.Parameters.Flags = WINBIO_DATA_FLAG_PROCESSED;
    if (DeviceIoControl(Device, IOCTL_BIOMETRIC_CAPTURE_DATA, &Capture, sizeof(Capture.Parameters), &Capture, sizeof(Capture), NULL, Overlapped) ||
        GetLastError() == ERROR_IO_PENDING)
        return ERROR_SUCCESS;
    return GetLastError();
}

static
BOOLEAN
ReadSample(
    _In_ DWORD Size,
    _Out_ FINGER_SAMPLE *Sample)
{
    const DWORD Header = FIELD_OFFSET(WINBIO_CAPTURE_DATA, CaptureData.Data);
    WINBIO_BIR Blocks;

    if (Size < Header + sizeof(Blocks) || Capture.Data.CaptureData.Size > Size - Header || Capture.Data.CaptureData.Size < sizeof(Blocks))
        return FALSE;
    CopyMemory(&Blocks, Capture.Data.CaptureData.Data, sizeof(Blocks));
    if (Blocks.VendorDataBlock.Size < sizeof(*Sample) || Blocks.VendorDataBlock.Offset > Capture.Data.CaptureData.Size ||
        Blocks.VendorDataBlock.Size > Capture.Data.CaptureData.Size - Blocks.VendorDataBlock.Offset)
        return FALSE;
    CopyMemory(Sample, Capture.Data.CaptureData.Data + Blocks.VendorDataBlock.Offset, sizeof(*Sample));
    return Sample->Size == sizeof(*Sample);
}

BOOLEAN
SensorEndCapture(
    _In_ HANDLE Device,
    _Inout_ LPOVERLAPPED Overlapped,
    _Out_ PCORE_SAMPLE Sample)
{
    FINGER_SAMPLE Finger;
    DWORD Bytes = 0;

    ZeroMemory(Sample, sizeof(*Sample));
    if (!GetOverlappedResult(Device, Overlapped, &Bytes, TRUE))
    {
        Sample->Error = WINBIO_E_DEVICE_FAILURE;
        return GetLastError() != ERROR_OPERATION_ABORTED;
    }
    if (Bytes < sizeof(Capture.Data))
        Sample->Error = WINBIO_E_DEVICE_FAILURE;
    else if (FAILED(Capture.Data.WinBioHresult))
        Sample->Error = Capture.Data.WinBioHresult;
    else if (Capture.Data.SensorStatus == WINBIO_SENSOR_REJECT)
        Sample->Reject = Capture.Data.RejectDetail ? Capture.Data.RejectDetail : WINBIO_FP_POOR_QUALITY;
    else if (Capture.Data.SensorStatus != WINBIO_SENSOR_ACCEPT || !ReadSample(Bytes, &Finger))
        Sample->Error = WINBIO_E_DEVICE_FAILURE;
    else
    {
        Sample->Template = Finger.Template;
        Sample->Remaining = Finger.Remaining;
    }
    return TRUE;
}
