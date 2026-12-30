/*
 * PROJECT:     LiberNT Qualcomm Fingerprint Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Device, the Windows biometric interface and the thread that waits for fingers
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <initguid.h>
#include "device.h"
#include <winerror.h>
#include <winbio_ioctl.h>
#include <libernt/drivers/fingerprint.h>
#include <bcrypt.h>

#define NDEBUG
#include <debug.h>

#define SHORT_WAIT_100NS            (-50000)
#define FINGER_POLL_100NS           (-200000)
#define ENROLL_PURPOSES             (WINBIO_PURPOSE_ENROLL | WINBIO_PURPOSE_ENROLL_FOR_VERIFICATION | WINBIO_PURPOSE_ENROLL_FOR_IDENTIFICATION)
#define MATCH_PURPOSES              (WINBIO_PURPOSE_VERIFY | WINBIO_PURPOSE_IDENTIFY)

typedef struct _QFP_PAYLOAD
{
    WINBIO_BIR Blocks;
    FINGER_SAMPLE Sample;
} QFP_PAYLOAD;

#define CAPTURE_SIZE                (FIELD_OFFSET(WINBIO_CAPTURE_DATA, CaptureData.Data) + sizeof(QFP_PAYLOAD))

DRIVER_INITIALIZE DriverEntry;
static EVT_WDF_DRIVER_DEVICE_ADD QfpDeviceAdd;
static EVT_WDF_DEVICE_PREPARE_HARDWARE QfpPrepareHardware;
static EVT_WDF_DEVICE_RELEASE_HARDWARE QfpReleaseHardware;
static EVT_WDF_DEVICE_D0_ENTRY QfpD0Entry;
static EVT_WDF_DEVICE_D0_EXIT QfpD0Exit;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL QfpDeviceControl;
static EVT_WDF_FILE_CLEANUP QfpFileCleanup;
static KSTART_ROUTINE QfpThread;

static
BOOLEAN
QfpHasCapture(
    _In_ PQFP_DEVICE Device)
{
    ULONG Waiting = 0;

    WdfIoQueueGetState(Device->Captures, &Waiting, NULL);
    return Waiting != 0;
}

static
BOOLEAN
QfpGoOn(
    _In_ PQFP_DEVICE Device)
{
    return !Device->Stopping && Device->Generation == Device->CaptureGeneration && QfpHasCapture(Device);
}

/* The lock is free while the sensor waits, so that a reset does not */
static
BOOLEAN
QfpWait(
    _In_ PQFP_SENSOR Sensor,
    _In_ QFP_WAIT Wait)
{
    PQFP_DEVICE Device = CONTAINING_RECORD(Sensor, QFP_DEVICE, Sensor);
    LARGE_INTEGER Interval = { .QuadPart = Wait == QfpWaitShortly ? SHORT_WAIT_100NS : FINGER_POLL_100NS };
    BOOLEAN Done;

    WdfWaitLockRelease(Device->Lock);
    do
    {
        KeDelayExecutionThread(KernelMode, FALSE, &Interval);
        Done = Wait == QfpWaitShortly || QfpLineIsHigh(Device);
    } while (!Done && QfpGoOn(Device));
    WdfWaitLockAcquire(Device->Lock, NULL);
    return Done && QfpGoOn(Device);
}

static
VOID
QfpFillCapture(
    _Out_writes_bytes_(CAPTURE_SIZE) PWINBIO_CAPTURE_DATA Data,
    _In_ HRESULT Result,
    _In_ ULONG SensorStatus,
    _In_ ULONG Reject,
    _In_ const FINGER_SAMPLE *Sample)
{
    QFP_PAYLOAD Payload;

    RtlZeroMemory(&Payload, sizeof(Payload));
    Payload.Blocks.VendorDataBlock.Size = sizeof(Payload.Sample);
    Payload.Blocks.VendorDataBlock.Offset = FIELD_OFFSET(QFP_PAYLOAD, Sample);
    Payload.Sample = *Sample;
    RtlZeroMemory(Data, CAPTURE_SIZE);
    Data->PayloadSize = CAPTURE_SIZE;
    Data->WinBioHresult = Result;
    Data->SensorStatus = SensorStatus;
    Data->RejectDetail = Reject;
    Data->CaptureData.Size = sizeof(Payload);
    RtlCopyMemory(Data->CaptureData.Data, &Payload, sizeof(Payload));
}

static
VOID
QfpCompleteCaptures(
    _In_ PQFP_DEVICE Device,
    _In_ HRESULT Result,
    _In_ ULONG SensorStatus,
    _In_ ULONG Reject,
    _In_ const FINGER_SAMPLE *Sample)
{
    PWINBIO_CAPTURE_DATA Data;
    WDFREQUEST Request;
    NTSTATUS Status;

    while (NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Device->Captures, &Request)))
    {
        Status = WdfRequestRetrieveOutputBuffer(Request, CAPTURE_SIZE, (PVOID *)&Data, NULL);
        if (NT_SUCCESS(Status))
            QfpFillCapture(Data, Result, SensorStatus, Reject, Sample);
        WdfRequestCompleteWithInformation(Request, Status, NT_SUCCESS(Status) ? CAPTURE_SIZE : 0);
    }
}

static
VOID
QfpServeCapture(
    _In_ PQFP_DEVICE Device)
{
    FINGER_SAMPLE Sample = { sizeof(Sample) };
    ULONG SensorStatus = WINBIO_SENSOR_ACCEPT, Reject = 0;
    PQFP_SENSOR Sensor = &Device->Sensor;
    BOOLEAN Changed;
    NTSTATUS Status;

    Device->CaptureGeneration = Device->Generation;
    Sample.Enrolling = (Device->Purpose & ENROLL_PURPOSES) != 0;
    Status = QfpCapture(Sensor, QfpWait, &Sample.Result);
    if (Status == STATUS_CANCELLED)
        return;
    if (NT_SUCCESS(Status) && Sample.Result)
    {
        SensorStatus = WINBIO_SENSOR_REJECT;
        Reject = Sample.Result == QFP_RESULT_TOO_FAST ? WINBIO_FP_TOO_FAST : WINBIO_FP_POOR_QUALITY;
        Sample.Remaining = Device->Remaining;
    }
    else if (NT_SUCCESS(Status) && Sample.Enrolling)
    {
        Status = QfpFingerEnrollImage(Sensor, &Sample.Result, &Sample.Remaining);
        if (NT_SUCCESS(Status))
            Device->Remaining = Sample.Remaining;
    }
    else if (NT_SUCCESS(Status))
    {
        Status = QfpFingerIdentify(Sensor, &Sample.Result, &Sample.Template, &Changed);
        if (NT_SUCCESS(Status) && Sample.Result)
        {
            SensorStatus = WINBIO_SENSOR_REJECT;
            Reject = WINBIO_FP_POOR_QUALITY;
        }
        if (Changed && !Sample.Template)
            DPRINT1("qcomfp: an unknown finger changed the templates, not saved\n");
        else if (Changed && NT_SUCCESS(QfpFingerStore(Sensor)))
            (VOID)QfpWriteDatabase(&Sensor->Client);
    }
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomfp: capture failed: %lx, result %ld\n", Status, Sample.Result);
        Sample.Template = 0;
        SensorStatus = WINBIO_SENSOR_FAILURE;
    }
    QfpCompleteCaptures(Device, NT_SUCCESS(Status) ? S_OK : HRESULT_FROM_NT(STATUS_IO_DEVICE_ERROR), SensorStatus, Reject, &Sample);
}

static
VOID
NTAPI
QfpThread(
    _In_ PVOID Context)
{
    PQFP_DEVICE Device = Context;
    FINGER_SAMPLE Nothing = { sizeof(Nothing) };
    LONG Ignored;
    NTSTATUS Status;

    WdfWaitLockAcquire(Device->Lock, NULL);
    Status = QfpHardwareStart(Device);
    Device->Ready = NT_SUCCESS(Status);
    Device->Failed = !Device->Ready;
    DPRINT1("qcomfp: start %lx, program %lu\n", Status, Device->Sensor.Finger);
    while (!Device->Stopping)
    {
        if (QfpHasCapture(Device))
        {
            if (Device->Ready)
                QfpServeCapture(Device);
            else
                QfpCompleteCaptures(Device, HRESULT_FROM_NT(STATUS_IO_DEVICE_ERROR), WINBIO_SENSOR_FAILURE, 0, &Nothing);
            if (QfpHasCapture(Device))
                continue;
        }
        if (Device->Ready)
            (VOID)QfpFingerStep(&Device->Sensor, QfpSleep, &Ignored);
        WdfWaitLockRelease(Device->Lock);
        KeWaitForSingleObject(&Device->Wake, Executive, KernelMode, FALSE, NULL);
        WdfWaitLockAcquire(Device->Lock, NULL);
    }
    Device->Ready = Device->Enrolling = FALSE;
    QfpHardwareStop(Device);
    WdfWaitLockRelease(Device->Lock);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static
NTSTATUS
QfpBeginEnroll(
    _In_ PQFP_DEVICE Device)
{
    ULONG Templates[QFP_TEMPLATE_LIMIT], Count;
    NTSTATUS Status;

    if (Device->Enrolling)
        return STATUS_INVALID_DEVICE_STATE;
    Status = QfpFingerList(&Device->Sensor, Templates, &Count);
    if (NT_SUCCESS(Status) && Count >= QFP_TEMPLATE_LIMIT)
        Status = STATUS_QUOTA_EXCEEDED;
    if (NT_SUCCESS(Status))
        Status = QfpFingerBeginEnroll(&Device->Sensor);
    if (NT_SUCCESS(Status))
    {
        Device->Enrolling = TRUE;
        Device->Remaining = MAXULONG;
    }
    return Status;
}

static
NTSTATUS
QfpDiscardEnroll(
    _In_ PQFP_DEVICE Device)
{
    Device->Enrolling = FALSE;
    return QfpFingerLoad(&Device->Sensor);
}

/* The secure world wants a proof of permission. The password behind it lives only for this one request */
static
NTSTATUS
QfpCommitEnroll(
    _In_ PQFP_DEVICE Device,
    _Out_ PULONG Template)
{
    UCHAR Secret[QFP_SECRET_SIZE];
    NTSTATUS Status;

    *Template = 0;
    if (!Device->Enrolling || Device->Remaining)
        return STATUS_INVALID_DEVICE_STATE;
    Status = BCryptGenRandom(NULL, Secret, sizeof(Secret), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (NT_SUCCESS(Status))
        Status = QfpKeeperAuthorizeEnroll(&Device->Sensor, Secret);
    RtlSecureZeroMemory(Secret, sizeof(Secret));
    if (NT_SUCCESS(Status))
        Status = QfpFingerEndEnroll(&Device->Sensor, Template);
    if (NT_SUCCESS(Status))
        Status = QfpFingerStore(&Device->Sensor);
    if (NT_SUCCESS(Status))
        Status = QfpWriteDatabase(&Device->Sensor.Client);
    Device->Enrolling = FALSE;
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomfp: the finger was not enrolled: %lx\n", Status);
        *Template = 0;
        if (NT_SUCCESS(QfpReadDatabase(&Device->Sensor.Client)))
            (VOID)QfpFingerLoad(&Device->Sensor);
    }
    return Status;
}

static
NTSTATUS
QfpDeleteTemplate(
    _In_ PQFP_DEVICE Device,
    _In_ ULONG Template)
{
    NTSTATUS Status = QfpFingerDelete(&Device->Sensor, Template);

    if (NT_SUCCESS(Status))
        Status = QfpFingerStore(&Device->Sensor);
    return NT_SUCCESS(Status) ? QfpWriteDatabase(&Device->Sensor.Client) : Status;
}

static
NTSTATUS
QfpPrivateControl(
    _In_ PQFP_DEVICE Device,
    _In_ ULONG Code,
    _Inout_opt_ PVOID Buffer,
    _In_ size_t InputLength,
    _In_ size_t OutputLength,
    _Out_ PULONG_PTR Information)
{
    PFINGER_TEMPLATES List = Buffer;
    PFINGER_TEMPLATE One = Buffer;

    C_ASSERT(FINGER_LIMIT == QFP_TEMPLATE_LIMIT);
    if (!Device->Ready)
        return STATUS_DEVICE_NOT_READY;
    if (QfpHasCapture(Device))
        return STATUS_DEVICE_BUSY;
    switch (Code)
    {
        case IOCTL_FINGER_BEGIN_ENROLL:
            return QfpBeginEnroll(Device);

        case IOCTL_FINGER_COMMIT_ENROLL:
            if (OutputLength < sizeof(*One))
                return STATUS_BUFFER_TOO_SMALL;
            *Information = sizeof(*One);
            return QfpCommitEnroll(Device, &One->Template);

        case IOCTL_FINGER_DISCARD_ENROLL:
            return QfpDiscardEnroll(Device);

        case IOCTL_FINGER_LIST:
            if (OutputLength < sizeof(*List))
                return STATUS_BUFFER_TOO_SMALL;
            RtlZeroMemory(List, sizeof(*List));
            *Information = sizeof(*List);
            return QfpFingerList(&Device->Sensor, List->Templates, &List->Count);

        case IOCTL_FINGER_DELETE:
            if (InputLength < sizeof(*One))
                return STATUS_INVALID_PARAMETER;
            return Device->Enrolling ? STATUS_INVALID_DEVICE_STATE : QfpDeleteTemplate(Device, One->Template);

        default:
            return STATUS_INVALID_DEVICE_REQUEST;
    }
}

/* A buffer of one number asks for the size, as the biometric interface wants it */
static
BOOLEAN
QfpAnswersSize(
    _In_opt_ PVOID Buffer,
    _In_ size_t Length,
    _In_ ULONG Needed,
    _Out_ PNTSTATUS Status,
    _Out_ PULONG_PTR Information)
{
    *Information = 0;
    *Status = STATUS_SUCCESS;
    if (Length >= Needed)
        return FALSE;
    if (!Buffer || Length < sizeof(ULONG))
        *Status = STATUS_INVALID_PARAMETER;
    else
    {
        *(PULONG)Buffer = Needed;
        *Information = sizeof(ULONG);
    }
    return TRUE;
}

static
VOID
QfpFillAttributes(
    _Out_ PWINBIO_SENSOR_ATTRIBUTES Attributes)
{
    RtlZeroMemory(Attributes, sizeof(*Attributes));
    Attributes->PayloadSize = sizeof(*Attributes);
    Attributes->WinBioHresult = S_OK;
    Attributes->WinBioVersion.MajorVersion = WINBIO_WBDI_MAJOR_VERSION;
    Attributes->WinBioVersion.MinorVersion = WINBIO_WBDI_MINOR_VERSION;
    Attributes->SensorType = WINBIO_TYPE_FINGERPRINT;
    Attributes->SensorSubType = WINBIO_FP_SENSOR_SUBTYPE_TOUCH;
    Attributes->Capabilities = WINBIO_CAPABILITY_SENSOR | WINBIO_CAPABILITY_MATCHING | WINBIO_CAPABILITY_DATABASE |
                               WINBIO_CAPABILITY_PROCESSING | WINBIO_CAPABILITY_ENCRYPTION;
    RtlCopyMemory(Attributes->ManufacturerName, L"Fingerprint Cards", sizeof(L"Fingerprint Cards"));
    RtlCopyMemory(Attributes->ModelName, L"FPC1022", sizeof(L"FPC1022"));
    Attributes->SupportedFormatEntries = 1;
    Attributes->SupportedFormat[0].Owner = 0x001B;
    Attributes->SupportedFormat[0].Type = 0x0401;
}

/* TRUE if the request waits for a finger now */
static
BOOLEAN
QfpStartCapture(
    _In_ PQFP_DEVICE Device,
    _In_ WDFREQUEST Request,
    _In_ size_t InputLength,
    _Out_ PWINBIO_CAPTURE_DATA Data,
    _Out_ PNTSTATUS Status,
    _Out_ PULONG_PTR Information)
{
    PWINBIO_CAPTURE_PARAMETERS Parameters = (PWINBIO_CAPTURE_PARAMETERS)Data;
    FINGER_SAMPLE Nothing = { sizeof(Nothing) };
    HRESULT Result = S_OK;
    UCHAR Purpose;

    if (InputLength < sizeof(*Parameters))
    {
        *Status = STATUS_INVALID_PARAMETER;
        return FALSE;
    }
    Purpose = Parameters->Purpose;
    if (QfpHasCapture(Device))
        Result = WINBIO_E_DATA_COLLECTION_IN_PROGRESS;
    else if (Device->Failed)
        Result = HRESULT_FROM_NT(STATUS_IO_DEVICE_ERROR);
    else if (!(Purpose & (ENROLL_PURPOSES | MATCH_PURPOSES)) || ((Purpose & ENROLL_PURPOSES) != 0) != Device->Enrolling)
        Result = HRESULT_FROM_NT(STATUS_INVALID_DEVICE_STATE);
    if (Result == S_OK)
    {
        /* A cancelled capture may still wait for a finger and must not take over this one */
        InterlockedIncrement(&Device->Generation);
        Device->Purpose = Purpose;
        *Status = WdfRequestForwardToIoQueue(Request, Device->Captures);
        if (NT_SUCCESS(*Status))
            KeSetEvent(&Device->Wake, IO_NO_INCREMENT, FALSE);
        return NT_SUCCESS(*Status);
    }
    QfpFillCapture(Data, Result, Device->Failed ? WINBIO_SENSOR_FAILURE : WINBIO_SENSOR_BUSY, 0, &Nothing);
    *Information = CAPTURE_SIZE;
    return FALSE;
}

static
VOID
QfpDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputLength,
    _In_ size_t InputLength,
    _In_ ULONG Code)
{
    PQFP_DEVICE Device = QfpGetDevice(WdfIoQueueGetDevice(Queue));
    PVOID Buffer = WdfRequestWdmGetIrp(Request)->AssociatedIrp.SystemBuffer;
    FINGER_SAMPLE Nothing = { sizeof(Nothing) };
    PWINBIO_DIAGNOSTICS Diagnostics = Buffer;
    PWINBIO_BLANK_PAYLOAD Blank = Buffer;
    ULONG_PTR Information = 0;
    NTSTATUS Status;

    switch (Code)
    {
        case IOCTL_BIOMETRIC_GET_ATTRIBUTES:
            if (QfpAnswersSize(Buffer, OutputLength, sizeof(WINBIO_SENSOR_ATTRIBUTES), &Status, &Information))
                break;
            QfpFillAttributes(Buffer);
            Information = sizeof(WINBIO_SENSOR_ATTRIBUTES);
            break;

        case IOCTL_BIOMETRIC_GET_SENSOR_STATUS:
            if (QfpAnswersSize(Buffer, OutputLength, sizeof(*Diagnostics), &Status, &Information))
                break;
            RtlZeroMemory(Diagnostics, sizeof(*Diagnostics));
            Diagnostics->PayloadSize = sizeof(*Diagnostics);
            Diagnostics->SensorStatus = Device->Failed ? WINBIO_SENSOR_FAILURE : Device->Ready ? WINBIO_SENSOR_READY : WINBIO_SENSOR_BUSY;
            Information = sizeof(*Diagnostics);
            break;

        case IOCTL_BIOMETRIC_RESET:
            if (QfpAnswersSize(Buffer, OutputLength, sizeof(*Blank), &Status, &Information))
                break;
            InterlockedIncrement(&Device->Generation);
            QfpCompleteCaptures(Device, WINBIO_E_CANCELED, WINBIO_SENSOR_READY, 0, &Nothing);
            WdfWaitLockAcquire(Device->Lock, NULL);
            if (Device->Ready && Device->Enrolling)
                Status = QfpDiscardEnroll(Device);
            WdfWaitLockRelease(Device->Lock);
            Blank->PayloadSize = sizeof(*Blank);
            Blank->WinBioHresult = NT_SUCCESS(Status) ? S_OK : HRESULT_FROM_NT(STATUS_IO_DEVICE_ERROR);
            Status = STATUS_SUCCESS;
            Information = sizeof(*Blank);
            break;

        case IOCTL_BIOMETRIC_CAPTURE_DATA:
            if (QfpAnswersSize(Buffer, OutputLength, CAPTURE_SIZE, &Status, &Information))
                break;
            if (QfpStartCapture(Device, Request, InputLength, Buffer, &Status, &Information))
                return;
            break;

        default:
            WdfWaitLockAcquire(Device->Lock, NULL);
            Status = QfpPrivateControl(Device, Code, Buffer, InputLength, OutputLength, &Information);
            WdfWaitLockRelease(Device->Lock);
            if (!NT_SUCCESS(Status))
                Information = 0;
            break;
    }
    WdfRequestCompleteWithInformation(Request, Status, Information);
}

/* A program that goes away in the middle leaves no half enrolled finger behind */
static
VOID
QfpFileCleanup(
    _In_ WDFFILEOBJECT File)
{
    PQFP_DEVICE Device = QfpGetDevice(WdfFileObjectGetDevice(File));

    InterlockedIncrement(&Device->Generation);
    WdfWaitLockAcquire(Device->Lock, NULL);
    if (Device->Ready && Device->Enrolling)
        (VOID)QfpDiscardEnroll(Device);
    WdfWaitLockRelease(Device->Lock);
}

static
NTSTATUS
QfpPrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST Raw,
    _In_ WDFCMRESLIST Translated)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Translated);
    Status = QfpMapPins(QfpGetDevice(Device), WdfDeviceWdmGetPhysicalDevice(Device));
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomfp: the pins of the sensor are not usable: %lx\n", Status);
    return Status;
}

static
NTSTATUS
QfpReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST Translated)
{
    UNREFERENCED_PARAMETER(Translated);
    QfpUnmapPins(QfpGetDevice(Device));
    return STATUS_SUCCESS;
}

static
NTSTATUS
QfpD0Entry(
    _In_ WDFDEVICE Object,
    _In_ WDF_POWER_DEVICE_STATE Previous)
{
    PQFP_DEVICE Device = QfpGetDevice(Object);
    HANDLE Handle;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Previous);
    Device->Stopping = FALSE;
    Device->Failed = FALSE;
    Status = PsCreateSystemThread(&Handle, THREAD_ALL_ACCESS, NULL, NULL, NULL, QfpThread, Device);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = ObReferenceObjectByHandle(Handle, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&Device->Thread, NULL);
    NT_ASSERT(NT_SUCCESS(Status));
    ZwClose(Handle);
    return Status;
}

static
NTSTATUS
QfpD0Exit(
    _In_ WDFDEVICE Object,
    _In_ WDF_POWER_DEVICE_STATE Target)
{
    PQFP_DEVICE Device = QfpGetDevice(Object);

    UNREFERENCED_PARAMETER(Target);
    InterlockedExchange(&Device->Stopping, TRUE);
    KeSetEvent(&Device->Wake, IO_NO_INCREMENT, FALSE);
    if (Device->Thread)
    {
        KeWaitForSingleObject(Device->Thread, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(Device->Thread);
        Device->Thread = NULL;
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
QfpDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS Power;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_FILEOBJECT_CONFIG Files;
    WDF_IO_QUEUE_CONFIG Queue;
    PQFP_DEVICE Context;
    WDFDEVICE Device;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Driver);
    PAGED_CODE();
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&Power);
    Power.EvtDevicePrepareHardware = QfpPrepareHardware;
    Power.EvtDeviceReleaseHardware = QfpReleaseHardware;
    Power.EvtDeviceD0Entry = QfpD0Entry;
    Power.EvtDeviceD0Exit = QfpD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &Power);
    WdfDeviceInitSetExclusive(Init, TRUE);
    WDF_FILEOBJECT_CONFIG_INIT(&Files, WDF_NO_EVENT_CALLBACK, WDF_NO_EVENT_CALLBACK, QfpFileCleanup);
    WdfDeviceInitSetFileObjectConfig(Init, &Files, WDF_NO_OBJECT_ATTRIBUTES);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, QFP_DEVICE);
    Attributes.ExecutionLevel = WdfExecutionLevelPassive;
    Status = WdfDeviceCreate(&Init, &Attributes, &Device);
    if (!NT_SUCCESS(Status))
        return Status;
    Context = QfpGetDevice(Device);
    KeInitializeEvent(&Context->Wake, SynchronizationEvent, FALSE);
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
    Attributes.ParentObject = Device;
    Status = WdfWaitLockCreate(&Attributes, &Context->Lock);
    if (NT_SUCCESS(Status))
    {
        WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&Queue, WdfIoQueueDispatchSequential);
        Queue.EvtIoDeviceControl = QfpDeviceControl;
        Status = WdfIoQueueCreate(Device, &Queue, WDF_NO_OBJECT_ATTRIBUTES, NULL);
    }
    if (NT_SUCCESS(Status))
    {
        WDF_IO_QUEUE_CONFIG_INIT(&Queue, WdfIoQueueDispatchManual);
        Status = WdfIoQueueCreate(Device, &Queue, WDF_NO_OBJECT_ATTRIBUTES, &Context->Captures);
    }
    if (NT_SUCCESS(Status))
        Status = WdfDeviceCreateDeviceInterface(Device, &GUID_DEVINTERFACE_BIOMETRIC_READER, NULL);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomfp: the device was not set up: %lx\n", Status);
    return Status;
}

NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG Config;

    WDF_DRIVER_CONFIG_INIT(&Config, QfpDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &Config, WDF_NO_HANDLE);
}
