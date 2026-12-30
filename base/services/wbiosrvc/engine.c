/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Thread that waits for fingers on behalf of the programs
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "wbiosrvc.h"

WBIO_CORE Core;

static SRWLOCK Lock = SRWLOCK_INIT;
static CONDITION_VARIABLE Settled = CONDITION_VARIABLE_INIT;
static HANDLE Changed, StopEvent, Thread;
static HANDLE Device = INVALID_HANDLE_VALUE;
static WBIO_SENSOR Sensor;
static BOOLEAN Capturing, Lost, Stopped;
static ULONG QuietCount;

static
VOID
CloseDevice(VOID)
{
    if (Device != INVALID_HANDLE_VALUE)
        CloseHandle(Device);
    Device = INVALID_HANDLE_VALUE;
    Lost = FALSE;
}

static
BOOLEAN
OpenDevice(VOID)
{
    if (Stopped)
        return FALSE;
    if (Lost)
        CloseDevice();
    if (Device == INVALID_HANDLE_VALUE)
        Device = SensorOpen(&Sensor);
    return Device != INVALID_HANDLE_VALUE;
}

static
HRESULT
Control(
    _In_ DWORD Code,
    _In_reads_bytes_opt_(InputSize) PVOID Input,
    _In_ DWORD InputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ DWORD OutputSize)
{
    HRESULT Status;

    if (!OpenDevice())
        return WINBIO_E_SENSOR_UNAVAILABLE;
    Status = SensorControl(Device, Code, Input, InputSize, Output, OutputSize);
    if (Status == WINBIO_E_DEVICE_FAILURE)
        Lost = TRUE;
    return Status;
}

static
HRESULT
DeviceBegin(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    return Control(IOCTL_FINGER_BEGIN_ENROLL, NULL, 0, NULL, 0);
}

static
HRESULT
DeviceCommit(
    _In_ PVOID Context,
    _Out_ PULONG Template)
{
    FINGER_TEMPLATE New = { 0 };
    HRESULT Status;

    UNREFERENCED_PARAMETER(Context);
    Status = Control(IOCTL_FINGER_COMMIT_ENROLL, NULL, 0, &New, sizeof(New));
    *Template = New.Template;
    return SUCCEEDED(Status) && !New.Template ? WINBIO_E_DEVICE_FAILURE : Status;
}

static
HRESULT
DeviceDiscard(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    return Control(IOCTL_FINGER_DISCARD_ENROLL, NULL, 0, NULL, 0);
}

static
HRESULT
DeviceList(
    _In_ PVOID Context,
    _Out_writes_(Limit) PULONG Templates,
    _In_ ULONG Limit,
    _Out_ PULONG Count,
    _Out_ PULONG Room)
{
    FINGER_TEMPLATES List = { 0 };
    HRESULT Status;

    UNREFERENCED_PARAMETER(Context);
    Status = Control(IOCTL_FINGER_LIST, NULL, 0, &List, sizeof(List));
    *Count = min(min(List.Count, FINGER_LIMIT), Limit);
    *Room = FINGER_LIMIT;
    CopyMemory(Templates, List.Templates, *Count * sizeof(*Templates));
    return Status;
}

static
HRESULT
DeviceDelete(
    _In_ PVOID Context,
    _In_ ULONG Template)
{
    FINGER_TEMPLATE Old = { Template };

    UNREFERENCED_PARAMETER(Context);
    return Control(IOCTL_FINGER_DELETE, &Old, sizeof(Old), NULL, 0);
}

static
HRESULT
DeviceSave(
    _In_ PVOID Context,
    _In_ const WBIO_STORE *Store)
{
    UNREFERENCED_PARAMETER(Context);
    return FilesSave(Store);
}

static const CORE_DEVICE DeviceCalls =
{
    DeviceBegin,
    DeviceCommit,
    DeviceDiscard,
    DeviceList,
    DeviceDelete,
    DeviceSave
};

static
BOOLEAN
StillWanted(
    _In_ ULONG Order)
{
    PCORE_SESSION Session;
    BOOLEAN Wanted;

    AcquireSRWLockExclusive(&Lock);
    Session = CoreNext(&Core);
    Wanted = !QuietCount && Session && Session->Order == Order;
    ReleaseSRWLockExclusive(&Lock);
    return Wanted;
}

static
BOOLEAN
WaitForFinger(
    _In_ UCHAR Purpose,
    _In_ ULONG Order,
    _Out_ PCORE_SAMPLE Sample)
{
    OVERLAPPED Overlapped = { 0 };
    HANDLE Events[3];
    BOOLEAN Valid;
    DWORD Result;

    ZeroMemory(Sample, sizeof(*Sample));
    Sample->Error = WINBIO_E_DEVICE_FAILURE;
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent)
        return TRUE;
    if (SensorBeginCapture(Device, Purpose, &Overlapped))
    {
        CloseHandle(Overlapped.hEvent);
        return TRUE;
    }
    Events[0] = Overlapped.hEvent;
    Events[1] = StopEvent;
    Events[2] = Changed;
    do
        Result = WaitForMultipleObjects(ARRAYSIZE(Events), Events, FALSE, INFINITE);
    while (Result == WAIT_OBJECT_0 + 2 && StillWanted(Order));
    if (Result != WAIT_OBJECT_0)
        CancelIoEx(Device, &Overlapped);
    Valid = SensorEndCapture(Device, &Overlapped, Sample);
    CloseHandle(Overlapped.hEvent);
    return Valid;
}

static
DWORD
WINAPI
EngineThread(
    _In_opt_ PVOID Context)
{
    HANDLE Events[2] = { StopEvent, Changed };
    PCORE_SESSION Session;
    CORE_SAMPLE Sample;
    UCHAR Purpose;
    BOOLEAN Valid;
    ULONG Order;

    UNREFERENCED_PARAMETER(Context);
    while (WaitForSingleObject(StopEvent, 0) != WAIT_OBJECT_0)
    {
        AcquireSRWLockExclusive(&Lock);
        Session = QuietCount ? NULL : CoreNext(&Core);
        if (!Session)
        {
            ReleaseSRWLockExclusive(&Lock);
            WaitForMultipleObjects(ARRAYSIZE(Events), Events, FALSE, INFINITE);
            continue;
        }
        Order = Session->Order;
        if (OpenDevice())
        {
            Purpose = CorePrepare(&Core, Session);
            if (Purpose)
            {
                Capturing = TRUE;
                ReleaseSRWLockExclusive(&Lock);
                Valid = WaitForFinger(Purpose, Order, &Sample);
                AcquireSRWLockExclusive(&Lock);
                Capturing = FALSE;
                if (Sample.Error == WINBIO_E_DEVICE_FAILURE && Valid)
                    Lost = TRUE;
                Session = CoreNext(&Core);
                if (Valid && Session && Session->Order == Order)
                    CoreTouch(&Core, Session, &Sample, GetTickCount64());
            }
        }
        else
        {
            ZeroMemory(&Sample, sizeof(Sample));
            Sample.Error = WINBIO_E_SENSOR_UNAVAILABLE;
            CoreTouch(&Core, Session, &Sample, 0);
        }
        ReleaseSRWLockExclusive(&Lock);
        WakeAllConditionVariable(&Settled);
    }
    return 0;
}

VOID
EngineLock(
    _In_ BOOLEAN Quiet)
{
    AcquireSRWLockExclusive(&Lock);
    if (!Quiet)
        return;
    ++QuietCount;
    SetEvent(Changed);
    while (Capturing)
        SleepConditionVariableSRW(&Settled, &Lock, INFINITE, 0);
}

VOID
EngineUnlock(
    _In_ BOOLEAN Quiet)
{
    if (Quiet)
        --QuietCount;
    SetEvent(Changed);
    ReleaseSRWLockExclusive(&Lock);
    WakeAllConditionVariable(&Settled);
}

VOID
EngineWake(VOID)
{
    WakeAllConditionVariable(&Settled);
}

VOID
EngineSleep(
    _In_ DWORD Milliseconds)
{
    SetEvent(Changed);
    SleepConditionVariableSRW(&Settled, &Lock, Milliseconds, 0);
}

HRESULT
EngineGetSensor(
    _Out_ WBIO_SENSOR *Description)
{
    HRESULT Status = S_OK;

    ZeroMemory(Description, sizeof(*Description));
    AcquireSRWLockExclusive(&Lock);
    if (Capturing || OpenDevice())
        *Description = Sensor;
    else
        Status = WINBIO_E_SENSOR_UNAVAILABLE;
    ReleaseSRWLockExclusive(&Lock);
    return Status;
}

DWORD
EngineStart(VOID)
{
    DWORD Error = ERROR_SUCCESS;

    Core.Device = &DeviceCalls;
    FilesLoad(&Core.Store);
    Stopped = FALSE;
    Changed = CreateEventW(NULL, FALSE, FALSE, NULL);
    StopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Thread = Changed && StopEvent ? CreateThread(NULL, 0, EngineThread, NULL, 0, NULL) : NULL;
    if (!Thread)
    {
        Error = GetLastError();
        EngineStop();
    }
    return Error;
}

VOID
EngineStop(VOID)
{
    if (Thread)
    {
        SetEvent(StopEvent);
        WaitForSingleObject(Thread, INFINITE);
        CloseHandle(Thread);
    }
    AcquireSRWLockExclusive(&Lock);
    if (Core.Enroller)
        (VOID)CoreEnrollDiscard(&Core, Core.Enroller);
    CloseDevice();
    Stopped = TRUE;
    if (Changed)
        CloseHandle(Changed);
    if (StopEvent)
        CloseHandle(StopEvent);
    Thread = Changed = StopEvent = NULL;
    ReleaseSRWLockExclusive(&Lock);
}
