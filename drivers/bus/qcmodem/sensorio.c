/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Gives the samples of the sensors to the sensor driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

C_ASSERT((ULONG)QcSensorAccelerometer == (ULONG)QcmSensorAccelerometer);
C_ASSERT((ULONG)QcSensorGyroscope == (ULONG)QcmSensorGyroscope);
C_ASSERT((ULONG)QcSensorCompass == (ULONG)QcmSensorCompass);
C_ASSERT((ULONG)QcSensorPressure == (ULONG)QcmSensorPressure);
C_ASSERT((ULONG)QcSensorLight == (ULONG)QcmSensorLight);
C_ASSERT((ULONG)QcSensorProximity == (ULONG)QcmSensorProximity);
C_ASSERT((ULONG)QcSensorCount == (ULONG)QcmSensorCount);

VOID
QcmSensorDeliver(
    _In_ PVOID Context,
    _In_ ULONG Sensor,
    _In_reads_(Count) const ULONG *Values,
    _In_ ULONG Count)
{
    PQCM_DEVICE Device = Context;
    LONG Numbers[QCM_SENSOR_VALUES];
    ULONG Index;

    ASSERT(Sensor < QcmSensorCount && Count <= QCM_SENSOR_VALUES);
    for (Index = 0; Index < Count; ++Index)
        Numbers[Index] = QcmFloatToNumber(Values[Index], QCSENSOR_SCALE);
    KeWaitForSingleObject(&Device->SensorLock, Executive, KernelMode, FALSE, NULL);
    if (Device->SensorRoutine)
        Device->SensorRoutine(Device->SensorContext, Sensor, Numbers, Count);
    KeReleaseMutex(&Device->SensorLock, FALSE);
}

VOID
QcmPollSensors(
    _Inout_ PQCM_DEVICE Device,
    _In_ ULONG Milliseconds)
{
    PQCM_LINK Link = Device->Audio;
    ULONG Index;

    for (Index = 0; Index < QcmSensorCount; ++Index)
        Link->Sensors.Sensors[Index].Wanted = Device->SensorRates[Index];
    QcmRpcPoll(Link, Milliseconds);
    QcmSensorsPoll(Link);
}

static
NTSTATUS
NTAPI
QcmSensorAttach(
    _In_ PVOID Context,
    _In_ PQCSENSOR_SAMPLE_ROUTINE Routine,
    _In_ PVOID RoutineContext)
{
    PQCM_DEVICE Device = Context;
    NTSTATUS Status = STATUS_DEVICE_BUSY;

    PAGED_CODE();
    ASSERT(Routine);
    KeWaitForSingleObject(&Device->SensorLock, Executive, KernelMode, FALSE, NULL);
    if (!Device->SensorRoutine)
    {
        Device->SensorRoutine = Routine;
        Device->SensorContext = RoutineContext;
        Status = STATUS_SUCCESS;
    }
    KeReleaseMutex(&Device->SensorLock, FALSE);
    return Status;
}

static
VOID
NTAPI
QcmSensorSwitchClient(
    _In_ PVOID Context,
    _In_ ULONG Sensor,
    _In_ ULONG Rate)
{
    PQCM_DEVICE Device = Context;

    ASSERT(Sensor < QcmSensorCount);
    Device->SensorRates[Sensor] = Rate;
    KeSetEvent(&Device->WorkEvent, IO_NO_INCREMENT, FALSE);
}

static
VOID
NTAPI
QcmSensorDetach(
    _In_ PVOID Context)
{
    PQCM_DEVICE Device = Context;
    ULONG Index;

    PAGED_CODE();
    for (Index = 0; Index < QcmSensorCount; ++Index)
        QcmSensorSwitchClient(Device, Index, 0);
    KeWaitForSingleObject(&Device->SensorLock, Executive, KernelMode, FALSE, NULL);
    Device->SensorRoutine = NULL;
    Device->SensorContext = NULL;
    KeReleaseMutex(&Device->SensorLock, FALSE);
}

VOID
QcmFillSensorInterface(
    _In_ PQCM_DEVICE Device,
    _Out_ PQCSENSOR_SOURCE_INTERFACE Interface)
{
    Interface->Size = sizeof(*Interface);
    Interface->Version = QCSENSOR_SOURCE_VERSION;
    Interface->Context = Device;
    Interface->InterfaceReference = QcmReference;
    Interface->InterfaceDereference = QcmDereference;
    Interface->Attach = QcmSensorAttach;
    Interface->Detach = QcmSensorDetach;
    Interface->Switch = QcmSensorSwitchClient;
    QcmReference(Device);
}
