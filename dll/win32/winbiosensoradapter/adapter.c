/*
 * PROJECT:     LiberNT Windows Biometric Framework
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sensor adapter for every driver with the Windows biometric driver interface
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#define WIN32_NO_STATUS
#include <windows.h>
#include <winioctl.h>
#include <initguid.h>
#include <winbio_ioctl.h>
#include <winbio_adapter.h>

#define SAMPLE_LIMIT                (16 * 1024 * 1024)
#define SAMPLE_MINIMUM              max(sizeof(WINBIO_CAPTURE_PARAMETERS), sizeof(WINBIO_CAPTURE_DATA))
#define SAMPLE_HEADER               FIELD_OFFSET(WINBIO_CAPTURE_DATA, CaptureData.Data)

struct _WINIBIO_SENSOR_CONTEXT
{
    OVERLAPPED Capture;
    OVERLAPPED Control;
    BOOLEAN Pending;
    BOOLEAN Ready;
    DWORD Size;
    union
    {
        PVOID Buffer;
        PWINBIO_CAPTURE_PARAMETERS Parameters;
        PWINBIO_CAPTURE_DATA Data;
    };
};

static
HRESULT
CheckPipeline(
    _In_opt_ PWINBIO_PIPELINE Pipeline)
{
    if (!Pipeline)
        return E_POINTER;
    return !Pipeline->SensorContext || !Pipeline->SensorHandle || Pipeline->SensorHandle == INVALID_HANDLE_VALUE
               ? WINBIO_E_INVALID_DEVICE_STATE : S_OK;
}

static
HRESULT
FromError(
    _In_ DWORD Error)
{
    switch (Error)
    {
        case ERROR_CANCELLED:
        case ERROR_OPERATION_ABORTED:
            return WINBIO_E_CANCELED;

        case ERROR_BUSY:
        case ERROR_NOT_READY:
            return WINBIO_E_DEVICE_BUSY;

        default:
            return WINBIO_E_DEVICE_FAILURE;
    }
}

static
HRESULT
Control(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ DWORD Code,
    _In_reads_bytes_opt_(InputSize) PVOID Input,
    _In_ DWORD InputSize,
    _Out_writes_bytes_(OutputSize) PVOID Output,
    _In_ DWORD OutputSize,
    _Out_ PDWORD Bytes)
{
    LPOVERLAPPED Overlapped = &Pipeline->SensorContext->Control;

    *Bytes = 0;
    if (!DeviceIoControl(Pipeline->SensorHandle, Code, Input, InputSize, Output, OutputSize, NULL, Overlapped) &&
        GetLastError() != ERROR_IO_PENDING)
        return FromError(GetLastError());
    if (!GetOverlappedResult(Pipeline->SensorHandle, Overlapped, Bytes, TRUE))
        return FromError(GetLastError());
    return S_OK;
}

/* A driver answers a buffer that is too small with the size that it needs */
static
HRESULT
ControlAnySize(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ DWORD Code,
    _In_ DWORD Minimum,
    _Outptr_result_bytebuffer_(*Bytes) PVOID *Answer,
    _Out_ PDWORD Bytes)
{
    DWORD Size = 0;
    HRESULT Status;

    *Answer = NULL;
    Status = Control(Pipeline, Code, NULL, 0, &Size, sizeof(Size), Bytes);
    if (FAILED(Status) || *Bytes != sizeof(Size))
        Size = 0;
    Size = max(Size, Minimum);
    if (Size > SAMPLE_LIMIT)
        return WINBIO_E_DEVICE_FAILURE;
    *Answer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    if (!*Answer)
        return E_OUTOFMEMORY;
    Status = Control(Pipeline, Code, NULL, 0, *Answer, Size, Bytes);
    if (SUCCEEDED(Status) && *Bytes < Minimum)
        Status = WINBIO_E_DEVICE_FAILURE;
    if (FAILED(Status))
    {
        HeapFree(GetProcessHeap(), 0, *Answer);
        *Answer = NULL;
    }
    return Status;
}

static
HRESULT
WINAPI
QueryStatus(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_SENSOR_STATUS Status)
{
    PWINBIO_DIAGNOSTICS Diagnostics;
    HRESULT Result = CheckPipeline(Pipeline);
    DWORD Bytes;

    if (FAILED(Result))
        return Result;
    if (!Status)
        return E_POINTER;
    *Status = WINBIO_SENSOR_STATUS_UNKNOWN;
    Result = ControlAnySize(Pipeline, IOCTL_BIOMETRIC_GET_SENSOR_STATUS, FIELD_OFFSET(WINBIO_DIAGNOSTICS, VendorDiagnostics),
                            (PVOID *)&Diagnostics, &Bytes);
    if (FAILED(Result))
        return Result;
    Result = Diagnostics->WinBioHresult;
    if (SUCCEEDED(Result))
        *Status = Diagnostics->SensorStatus;
    HeapFree(GetProcessHeap(), 0, Diagnostics);
    return Result;
}

static
HRESULT
Calibrate(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    PWINBIO_CALIBRATION_INFO Calibration;
    WINBIO_SENSOR_STATUS Status;
    HRESULT Result;
    DWORD Bytes;

    Result = QueryStatus(Pipeline, &Status);
    if (FAILED(Result) || Status != WINBIO_SENSOR_NOT_CALIBRATED)
        return Result;
    Result = ControlAnySize(Pipeline, IOCTL_BIOMETRIC_CALIBRATE, FIELD_OFFSET(WINBIO_CALIBRATION_INFO, CalibrationData),
                            (PVOID *)&Calibration, &Bytes);
    if (FAILED(Result))
        return Result;
    Result = Calibration->WinBioHresult;
    HeapFree(GetProcessHeap(), 0, Calibration);
    return Result;
}

static
VOID
FreeContext(
    _In_ PWINIBIO_SENSOR_CONTEXT Context)
{
    if (Context->Capture.hEvent)
        CloseHandle(Context->Capture.hEvent);
    if (Context->Control.hEvent)
        CloseHandle(Context->Control.hEvent);
    if (Context->Buffer)
    {
        SecureZeroMemory(Context->Buffer, Context->Size);
        HeapFree(GetProcessHeap(), 0, Context->Buffer);
    }
    HeapFree(GetProcessHeap(), 0, Context);
}

static
HRESULT
WINAPI
Attach(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    PWINIBIO_SENSOR_CONTEXT Context;
    HRESULT Status;

    if (!Pipeline)
        return E_POINTER;
    if (Pipeline->SensorContext)
        return WINBIO_E_INVALID_DEVICE_STATE;
    Context = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Context));
    if (!Context)
        return E_OUTOFMEMORY;
    Context->Capture.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Context->Control.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Context->Capture.hEvent || !Context->Control.hEvent)
    {
        FreeContext(Context);
        return E_OUTOFMEMORY;
    }
    Pipeline->SensorContext = Context;
    Status = Calibrate(Pipeline);
    if (FAILED(Status) && Status != WINBIO_E_DEVICE_BUSY)
    {
        Pipeline->SensorContext = NULL;
        FreeContext(Context);
        return Status;
    }
    return S_OK;
}

static
HRESULT
WINAPI
Cancel(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    HRESULT Status = CheckPipeline(Pipeline);

    if (SUCCEEDED(Status) && Pipeline->SensorContext->Pending)
        CancelIoEx(Pipeline->SensorHandle, &Pipeline->SensorContext->Capture);
    return Status;
}

static
HRESULT
WINAPI
FinishCapture(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_REJECT_DETAIL RejectDetail);

static
HRESULT
WINAPI
ClearContext(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    PWINIBIO_SENSOR_CONTEXT Context;
    HRESULT Status = CheckPipeline(Pipeline);
    WINBIO_REJECT_DETAIL Reject;

    if (FAILED(Status))
        return Status;
    Context = Pipeline->SensorContext;
    if (Context->Pending)
    {
        (VOID)Cancel(Pipeline);
        (VOID)FinishCapture(Pipeline, &Reject);
    }
    if (Context->Buffer)
        SecureZeroMemory(Context->Buffer, Context->Size);
    Context->Ready = FALSE;
    return S_OK;
}

static
HRESULT
WINAPI
Detach(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    if (!Pipeline)
        return E_POINTER;
    if (!Pipeline->SensorContext)
        return WINBIO_E_INVALID_DEVICE_STATE;
    (VOID)ClearContext(Pipeline);
    FreeContext(Pipeline->SensorContext);
    Pipeline->SensorContext = NULL;
    return S_OK;
}

static
HRESULT
WINAPI
Reset(
    _Inout_ PWINBIO_PIPELINE Pipeline)
{
    WINBIO_BLANK_PAYLOAD Answer = { 0 };
    HRESULT Status = CheckPipeline(Pipeline);
    DWORD Bytes;

    if (FAILED(Status))
        return Status;
    Status = Control(Pipeline, IOCTL_BIOMETRIC_RESET, NULL, 0, &Answer, sizeof(Answer), &Bytes);
    if (SUCCEEDED(Status))
        Status = Bytes < sizeof(Answer) ? WINBIO_E_DEVICE_FAILURE : Answer.WinBioHresult;
    return Status;
}

static
HRESULT
WINAPI
SetMode(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ WINBIO_SENSOR_MODE Mode)
{
    HRESULT Status = CheckPipeline(Pipeline);

    if (FAILED(Status))
        return Status;
    return Mode == WINBIO_SENSOR_BASIC_MODE || Mode == WINBIO_SENSOR_ADVANCED_MODE ? S_OK : WINBIO_E_INVALID_SENSOR_MODE;
}

static
HRESULT
Resize(
    _Inout_ PWINIBIO_SENSOR_CONTEXT Context,
    _In_ DWORD Size)
{
    PVOID Buffer;

    if (Size <= Context->Size)
        return S_OK;
    if (Size > SAMPLE_LIMIT)
        return WINBIO_E_DEVICE_FAILURE;
    Buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    if (!Buffer)
        return E_OUTOFMEMORY;
    if (Context->Buffer)
    {
        SecureZeroMemory(Context->Buffer, Context->Size);
        HeapFree(GetProcessHeap(), 0, Context->Buffer);
    }
    Context->Buffer = Buffer;
    Context->Size = Size;
    return S_OK;
}

/* The engine says which samples it can read */
static
HRESULT
FillParameters(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ WINBIO_BIR_PURPOSE Purpose,
    _Out_ PWINBIO_CAPTURE_PARAMETERS Parameters)
{
    HRESULT Status = E_NOTIMPL;

    ZeroMemory(Parameters, sizeof(*Parameters));
    if (Pipeline->EngineInterface && Pipeline->EngineInterface->QueryPreferredFormat)
        Status = Pipeline->EngineInterface->QueryPreferredFormat(Pipeline, &Parameters->Format, &Parameters->VendorFormat);
    if (Status == E_NOTIMPL)
    {
        Parameters->Format.Owner = WINBIO_ANSI_381_FORMAT_OWNER;
        Parameters->Format.Type = WINBIO_ANSI_381_FORMAT_TYPE;
        ZeroMemory(&Parameters->VendorFormat, sizeof(Parameters->VendorFormat));
    }
    else if (FAILED(Status))
        return Status;
    Parameters->PayloadSize = sizeof(*Parameters);
    Parameters->Purpose = Purpose;
    Parameters->Flags = WINBIO_DATA_FLAG_RAW;
    return S_OK;
}

static
HRESULT
WINAPI
StartCapture(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ WINBIO_BIR_PURPOSE Purpose,
    _Out_ LPOVERLAPPED *Overlapped)
{
    WINBIO_CAPTURE_PARAMETERS Parameters;
    PWINIBIO_SENSOR_CONTEXT Context;
    HRESULT Status = CheckPipeline(Pipeline);
    DWORD Size = 0, Bytes;

    if (FAILED(Status))
        return Status;
    if (!Overlapped)
        return E_POINTER;
    *Overlapped = NULL;
    if (Purpose == WINBIO_NO_PURPOSE_AVAILABLE)
        return E_INVALIDARG;
    Context = Pipeline->SensorContext;
    if (Context->Pending)
        return WINBIO_E_DEVICE_BUSY;
    Context->Ready = FALSE;
    Status = FillParameters(Pipeline, Purpose, &Parameters);
    if (FAILED(Status))
        return Status;
    if (!Context->Buffer)
    {
        Status = Control(Pipeline, IOCTL_BIOMETRIC_CAPTURE_DATA, &Parameters, sizeof(Parameters), &Size, sizeof(Size), &Bytes);
        if (FAILED(Status))
            return Status;
        Status = Resize(Context, max(Bytes == sizeof(Size) ? Size : 0, SAMPLE_MINIMUM));
        if (FAILED(Status))
            return Status;
    }
    ZeroMemory(Context->Buffer, Context->Size);
    *Context->Parameters = Parameters;
    if (!DeviceIoControl(Pipeline->SensorHandle, IOCTL_BIOMETRIC_CAPTURE_DATA, Context->Buffer, sizeof(Parameters), Context->Buffer,
                         Context->Size, NULL, &Context->Capture) &&
        GetLastError() != ERROR_IO_PENDING)
        return FromError(GetLastError());
    Context->Pending = TRUE;
    *Overlapped = &Context->Capture;
    return S_OK;
}

static
HRESULT
WINAPI
FinishCapture(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_REJECT_DETAIL RejectDetail)
{
    PWINIBIO_SENSOR_CONTEXT Context;
    HRESULT Status = CheckPipeline(Pipeline);
    DWORD Bytes = 0;

    if (FAILED(Status))
        return Status;
    if (!RejectDetail)
        return E_POINTER;
    *RejectDetail = 0;
    Context = Pipeline->SensorContext;
    if (!Context->Pending)
        return WINBIO_E_INVALID_DEVICE_STATE;
    if (!GetOverlappedResult(Pipeline->SensorHandle, &Context->Capture, &Bytes, TRUE))
    {
        Context->Pending = FALSE;
        return FromError(GetLastError());
    }
    Context->Pending = FALSE;
    if (Bytes == sizeof(DWORD) && Context->Data->PayloadSize > Context->Size)
    {
        /* Some drivers know the size only after a touch: the next one fits */
        Status = Resize(Context, Context->Data->PayloadSize);
        *RejectDetail = WINBIO_FP_POOR_QUALITY;
        return FAILED(Status) ? Status : WINBIO_E_BAD_CAPTURE;
    }
    if (Bytes < SAMPLE_HEADER)
        return WINBIO_E_DEVICE_FAILURE;
    if (Context->Data->SensorStatus == WINBIO_SENSOR_REJECT || Context->Data->WinBioHresult == WINBIO_E_BAD_CAPTURE)
    {
        *RejectDetail = Context->Data->RejectDetail ? Context->Data->RejectDetail : WINBIO_FP_POOR_QUALITY;
        return WINBIO_E_BAD_CAPTURE;
    }
    if (FAILED(Context->Data->WinBioHresult))
        return Context->Data->WinBioHresult;
    if (Context->Data->SensorStatus != WINBIO_SENSOR_ACCEPT || Context->Data->CaptureData.Size > Bytes - SAMPLE_HEADER)
        return WINBIO_E_DEVICE_FAILURE;
    Context->Ready = TRUE;
    return S_OK;
}

static
BOOLEAN
IsInside(
    _In_ const WINBIO_BIR_DATA *Block,
    _In_ DWORD Size)
{
    return !Block->Size || (Block->Offset <= Size && Block->Size <= Size - Block->Offset);
}

static
HRESULT
GetSample(
    _In_opt_ PWINBIO_PIPELINE Pipeline,
    _Outptr_ PWINBIO_BIR *Sample,
    _Out_ PDWORD Size)
{
    HRESULT Status = CheckPipeline(Pipeline);
    WINBIO_BIR Blocks;

    if (FAILED(Status))
        return Status;
    if (!Pipeline->SensorContext->Ready)
        return WINBIO_E_NO_CAPTURE_DATA;
    *Sample = (PWINBIO_BIR)Pipeline->SensorContext->Data->CaptureData.Data;
    *Size = Pipeline->SensorContext->Data->CaptureData.Size;
    if (*Size < sizeof(Blocks))
        return WINBIO_E_NO_CAPTURE_DATA;
    CopyMemory(&Blocks, *Sample, sizeof(Blocks));
    if (!IsInside(&Blocks.HeaderBlock, *Size) || !IsInside(&Blocks.StandardDataBlock, *Size) ||
        !IsInside(&Blocks.VendorDataBlock, *Size) || !IsInside(&Blocks.SignatureBlock, *Size))
        return WINBIO_E_DEVICE_FAILURE;
    return S_OK;
}

static
HRESULT
WINAPI
ExportSensorData(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _Out_ PWINBIO_BIR *SampleBuffer,
    _Out_ PSIZE_T SampleSize)
{
    PWINBIO_BIR Sample;
    HRESULT Status;
    DWORD Size;

    if (!SampleBuffer || !SampleSize)
        return E_POINTER;
    Status = GetSample(Pipeline, &Sample, &Size);
    if (FAILED(Status))
        return Status;
    *SampleBuffer = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!*SampleBuffer)
        return E_OUTOFMEMORY;
    CopyMemory(*SampleBuffer, Sample, Size);
    *SampleSize = Size;
    return S_OK;
}

static
HRESULT
WINAPI
PushDataToEngine(
    _Inout_ PWINBIO_PIPELINE Pipeline,
    _In_ WINBIO_BIR_PURPOSE Purpose,
    _In_ WINBIO_BIR_DATA_FLAGS Flags,
    _Out_ PWINBIO_REJECT_DETAIL RejectDetail)
{
    PWINBIO_BIR Sample;
    HRESULT Status;
    DWORD Size;

    UNREFERENCED_PARAMETER(Flags);
    if (!RejectDetail)
        return E_POINTER;
    *RejectDetail = 0;
    Status = GetSample(Pipeline, &Sample, &Size);
    if (FAILED(Status))
        return Status;
    if (!Pipeline->EngineInterface || !Pipeline->EngineInterface->AcceptSampleData)
        return E_NOTIMPL;
    return Pipeline->EngineInterface->AcceptSampleData(Pipeline, Sample, Size, Purpose, RejectDetail);
}

/* TODO: indicators and the control codes of a vendor */
static WINBIO_SENSOR_INTERFACE Interface =
{
    WINBIO_SENSOR_INTERFACE_VERSION_1,
    WINBIO_ADAPTER_TYPE_SENSOR,
    sizeof(Interface),
    { 0xb7c1e08a, 0x4d36, 0x4a9f, { 0x8e, 0x12, 0x53, 0xd0, 0x6f, 0x2b, 0x94, 0xc7 } },
    .Attach = Attach,
    .Detach = Detach,
    .ClearContext = ClearContext,
    .QueryStatus = QueryStatus,
    .Reset = Reset,
    .SetMode = SetMode,
    .StartCapture = StartCapture,
    .FinishCapture = FinishCapture,
    .ExportSensorData = ExportSensorData,
    .Cancel = Cancel,
    .PushDataToEngine = PushDataToEngine
};

HRESULT
WINAPI
WbioQuerySensorInterface(
    _Out_ PWINBIO_SENSOR_INTERFACE *SensorInterface)
{
    if (!SensorInterface)
        return E_POINTER;
    *SensorInterface = &Interface;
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
