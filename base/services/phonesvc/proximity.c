/*
 * PROJECT:     LiberNT Phone Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Turns the display and its touch screen off while the telephone is at the ear
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "phonesvc.h"
#include "../sensorservice/sensor.h"
#include "ear.h"

/* The sensor only tells changes, for it any number is the same */
#define SENSOR_INTERVAL             100

static SRWLOCK EarLock = SRWLOCK_INIT;
static EAR Ear;
static HANDLE Thread;
static HANDLE Wake;
static volatile LONG Stopping;

static
VOID
Act(
    _In_ EAR_ACTION Action)
{
    /* The touch screen sleeps while the display is off */
    if (Action == EarDisplayOff)
        DefWindowProcW(GetDesktopWindow(), WM_SYSCOMMAND, SC_MONITORPOWER, 2);
    else if (Action == EarDisplayOn)
        SetThreadExecutionState(ES_DISPLAY_REQUIRED);
    if (Action != EarNothing)
        DPRINT("phonesvc: display %s\n", Action == EarDisplayOn ? "on" : "off");
}

/* Until the sensor is not needed any more, or gone */
static
VOID
FollowSensor(
    _In_ PSENSOR Sensor)
{
    const BOOL Flag = SensorHas(Sensor, HID_USAGE_SENSORS_DATA_FIELD_HUMAN_PROXIMITY_OUT_OF_RANGE);
    const BOOL Range = SensorHas(Sensor, HID_USAGE_SENSORS_DATA_FIELD_HUMAN_PROXIMITY_RANGE);
    const LONG Exponent = Range ? SensorExponent(Sensor, HID_USAGE_SENSORS_DATA_FIELD_HUMAN_PROXIMITY_RANGE) : 0;
    DWORD Error = Flag || Range ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED, Milliseconds;
    USAGE Fields[2];
    LONG Values[2];
    BOOLEAN Covered = FALSE, Covers;
    EAR_ACTION Action;
    BOOLEAN Near;

    Fields[0] = HID_USAGE_SENSORS_DATA_FIELD_HUMAN_PROXIMITY_OUT_OF_RANGE;
    Fields[Flag] = HID_USAGE_SENSORS_DATA_FIELD_HUMAN_PROXIMITY_RANGE;
    for (;;)
    {
        AcquireSRWLockExclusive(&EarLock);
        Action = EarPassTime(&Ear, GetTickCount());
        Milliseconds = EarWait(&Ear, GetTickCount());
        Covers = EarCovers(&Ear);
        if (Stopping || !EarNeedsSensor(&Ear) || (Error != ERROR_SUCCESS && Error != ERROR_CANCELLED && Error != WAIT_TIMEOUT))
        {
            if (Action == EarNothing)
                Action = EarLoseSensor(&Ear);
            Covers = FALSE;
            Sensor = NULL;
        }
        ReleaseSRWLockExclusive(&EarLock);
        Act(Action);
        /* The dark display does not mean that the telephone is not in use */
        if (Covers != Covered)
            SetThreadExecutionState(ES_CONTINUOUS | (Covers ? ES_SYSTEM_REQUIRED : 0));
        Covered = Covers;
        if (!Sensor)
            break;

        Error = SensorRead(Sensor, Wake, Milliseconds, Flag + Range, Fields, Values);
        if (Error != ERROR_SUCCESS)
            continue;
        Near = !(Flag && Values[0]) && (!Range || EarIsNear(Values[Flag], Exponent));
        AcquireSRWLockExclusive(&EarLock);
        Action = EarSample(&Ear, Near, GetTickCount());
        ReleaseSRWLockExclusive(&EarLock);
        Act(Action);
    }
}

static
DWORD
WINAPI
ProximityThread(
    _In_ PVOID Parameter)
{
    SENSOR Sensor;
    BOOLEAN Needed;
    DWORD Error;

    UNREFERENCED_PARAMETER(Parameter);
    while (WaitForSingleObject(Wake, INFINITE) == WAIT_OBJECT_0 && !Stopping)
    {
        AcquireSRWLockShared(&EarLock);
        Needed = EarNeedsSensor(&Ear);
        ReleaseSRWLockShared(&EarLock);
        if (!Needed)
            continue;
        Error = SensorOpen(&Sensor, HID_USAGE_SENSORS_BIOMETRIC_HUMAN_PROXIMITY, SENSOR_INTERVAL, NULL, NULL);
        if (Error)
        {
            DPRINT1("phonesvc: no proximity sensor: %lu\n", Error);
            continue;
        }
        FollowSensor(&Sensor);
        SensorClose(&Sensor);
    }
    return 0;
}

VOID
ProximityStart(VOID)
{
    EarReset(&Ear);
    Stopping = FALSE;
    Wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (Wake)
        Thread = CreateThread(NULL, 0, ProximityThread, NULL, 0, NULL);
    if (!Thread)
        DPRINT1("phonesvc: the display stays on at the ear: %lu\n", GetLastError());
}

/* Nothing may call the other functions any more */
VOID
ProximityStop(VOID)
{
    if (Thread)
    {
        InterlockedExchange(&Stopping, TRUE);
        SetEvent(Wake);
        WaitForSingleObject(Thread, INFINITE);
        CloseHandle(Thread);
        Thread = NULL;
    }
    if (Wake)
        CloseHandle(Wake);
    Wake = NULL;
}

BOOL
ProximityFollowCalls(
    _In_reads_(CELLRADIO_CALL_COUNT) const CELLRADIO_CALL *Calls)
{
    BOOLEAN Talking = EarIsTalking(Calls), Changed, Covers;

    AcquireSRWLockExclusive(&EarLock);
    Changed = Ear.Talking != Talking;
    EarSetTalking(&Ear, Talking);
    Covers = EarCovers(&Ear);
    ReleaseSRWLockExclusive(&EarLock);
    if (Changed && Wake)
        SetEvent(Wake);
    return Covers;
}

VOID
ProximityNoteDisplay(
    _In_ BOOL On)
{
    AcquireSRWLockExclusive(&EarLock);
    EarNoteDisplay(&Ear, On != FALSE);
    ReleaseSRWLockExclusive(&EarLock);
    if (Wake)
        SetEvent(Wake);
}
