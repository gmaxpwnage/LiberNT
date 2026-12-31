/*
 * PROJECT:     LiberNT Windows Biometric Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Thread that waits for fingers on behalf of the programs
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "wbiosrvc.h"
#include <bcrypt.h>

WBIO_CORE Core;

static SRWLOCK Lock = SRWLOCK_INIT;
static CONDITION_VARIABLE Settled = CONDITION_VARIABLE_INIT;
static HANDLE Changed, StopEvent, Thread;
static SENSOR_UNIT Unit;
static WBIO_SENSOR Sensor;
static BOOLEAN Opened, Capturing, Lost, Stopped;
static ULONG QuietCount;

static
VOID
CloseDevice(VOID)
{
    if (Opened)
        SensorClose(&Unit);
    Opened = Lost = FALSE;
}

static
BOOLEAN
OpenDevice(VOID)
{
    static WBIO_STORE Trusted;

    if (Stopped)
        return FALSE;
    if (Lost)
        CloseDevice();
    if (Opened)
        return TRUE;
    Opened = SensorOpen(&Unit, &Sensor);
    if (!Opened)
        return FALSE;
    FilesLoad(&Trusted);
    if (FAILED(CoreLoad(&Core, &Trusted)))
    {
        DPRINT1("wbiosrvc: the fingers of the sensor cannot be read\n");
        CloseDevice();
        return FALSE;
    }
    ServerPublishAccounts();
    return TRUE;
}

static
HRESULT
DeviceBegin(
    _In_ PVOID Context,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger)
{
    UNREFERENCED_PARAMETER(Context);
    return OpenDevice() ? PipelineBeginEnroll(&Unit.Pipeline, Owner, Finger) : WINBIO_E_SENSOR_UNAVAILABLE;
}

static
HRESULT
DeviceCommit(
    _In_ PVOID Context,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger,
    _Out_ PBOOLEAN New)
{
    UCHAR Mark[STORE_MARK_SIZE];

    UNREFERENCED_PARAMETER(Context);
    *New = FALSE;
    if (!Opened || Lost)
        return WINBIO_E_SENSOR_UNAVAILABLE;
    if (BCryptGenRandom(NULL, Mark, sizeof(Mark), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
    {
        (VOID)PipelineDiscardEnroll(&Unit.Pipeline);
        return E_FAIL;
    }
    return PipelineCommitEnroll(&Unit.Pipeline, Owner, Finger, Mark, New);
}

static
HRESULT
DeviceDiscard(
    _In_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Context);
    return Opened && !Lost ? PipelineDiscardEnroll(&Unit.Pipeline) : S_OK;
}

static
HRESULT
DeviceList(
    _In_ PVOID Context,
    _Out_ PWBIO_STORE Store)
{
    UNREFERENCED_PARAMETER(Context);
    return Opened && !Lost ? PipelineList(&Unit.Pipeline, Store) : WINBIO_E_SENSOR_UNAVAILABLE;
}

static
HRESULT
DeviceDelete(
    _In_ PVOID Context,
    _In_ const WBIO_OWNER *Owner,
    _In_ UCHAR Finger)
{
    UNREFERENCED_PARAMETER(Context);
    return OpenDevice() ? PipelineDelete(&Unit.Pipeline, Owner, Finger) : WINBIO_E_SENSOR_UNAVAILABLE;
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

/* FALSE if the capture was cancelled */
static
BOOLEAN
WaitForFinger(
    _In_ const CORE_SESSION *Wanted,
    _In_ UCHAR Purpose,
    _Out_ PCORE_SAMPLE Sample,
    _Out_ PBOOLEAN Failed)
{
    PWINBIO_PIPELINE Pipeline = &Unit.Pipeline;
    LPOVERLAPPED Overlapped;
    HANDLE Events[3];
    HRESULT Status;
    DWORD Result;

    ZeroMemory(Sample, sizeof(*Sample));
    *Failed = FALSE;
    Status = PipelineStartCapture(Pipeline, Purpose, &Overlapped);
    if (FAILED(Status))
    {
        Sample->Error = Status;
        *Failed = Status != WINBIO_E_DEVICE_BUSY;
        return TRUE;
    }
    Events[0] = Overlapped->hEvent;
    Events[1] = StopEvent;
    Events[2] = Changed;
    do
        Result = WaitForMultipleObjects(ARRAYSIZE(Events), Events, FALSE, INFINITE);
    while (Result == WAIT_OBJECT_0 + 2 && StillWanted(Wanted->Order));
    if (Result != WAIT_OBJECT_0)
        (VOID)Pipeline->SensorInterface->Cancel(Pipeline);
    return PipelineFinishCapture(Pipeline, Wanted->Operation, Purpose, &Wanted->Claim, Wanted->Finger, Sample, Failed);
}

static
DWORD
WINAPI
EngineThread(
    _In_opt_ PVOID Context)
{
    HANDLE Events[2] = { StopEvent, Changed };
    CORE_SESSION Wanted;
    PCORE_SESSION Session;
    CORE_SAMPLE Sample;
    BOOLEAN Valid, Failed;
    UCHAR Purpose;

    UNREFERENCED_PARAMETER(Context);
    EngineLock(FALSE);
    EngineUnlock(FALSE);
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
        if (OpenDevice())
        {
            Purpose = CorePrepare(&Core, Session);
            Wanted = *Session;
            Capturing = TRUE;
            ReleaseSRWLockExclusive(&Lock);
            Valid = WaitForFinger(&Wanted, Purpose, &Sample, &Failed);
            AcquireSRWLockExclusive(&Lock);
            Capturing = FALSE;
            Lost = Failed;
            Session = CoreNext(&Core);
            if (Valid && Session && Session->Order == Wanted.Order)
                CoreTouch(&Core, Session, &Sample, GetTickCount64());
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
    if (Quiet)
    {
        ++QuietCount;
        SetEvent(Changed);
        while (Capturing)
            SleepConditionVariableSRW(&Settled, &Lock, INFINITE, 0);
    }
    if (!Capturing)
        (VOID)OpenDevice();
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
