/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How the sensor driver reaches the sensors behind the audio processor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* The modem driver registers this GUID as a device interface and answers IRP_MN_QUERY_INTERFACE for it */
DEFINE_GUID(GUID_QCSENSOR_SOURCE, 0x8c1f4e27, 0x3b6a, 0x4d95, 0x9e, 0x72, 0x5d, 0x0a, 0xb4, 0x1c, 0x68, 0xf3);

#define QCSENSOR_SOURCE_VERSION     1

/* Values are whole numbers of 1/QCSENSOR_SCALE of the unit. X points right, Y up and Z out of the upright screen. */
#define QCSENSOR_SCALE              10000

typedef enum _QCSENSOR_TYPE
{
    QcSensorAccelerometer,          /* X, Y, Z in m/s^2, what the device is pushed with: a device at rest is pushed up */
    QcSensorGyroscope,              /* X, Y, Z in rad/s */
    QcSensorCompass,                /* X, Y, Z in microtesla */
    QcSensorPressure,               /* hPa */
    QcSensorLight,                  /* lux */
    QcSensorProximity,              /* Not 0 if something is close */
    QcSensorCount
} QCSENSOR_TYPE;

/* At PASSIVE_LEVEL */
typedef VOID (NTAPI *PQCSENSOR_SAMPLE_ROUTINE)(_In_ PVOID Context, _In_ ULONG Sensor, _In_reads_(Count) const LONG *Values, _In_ ULONG Count);

typedef struct _QCSENSOR_SOURCE_INTERFACE
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;

    /* One client at a time. PASSIVE_LEVEL. */
    NTSTATUS (NTAPI *Attach)(_In_ PVOID Context, _In_ PQCSENSOR_SAMPLE_ROUTINE Routine, _In_ PVOID RoutineContext);

    /* All sensors are off, and the routine is not called again after this returns. PASSIVE_LEVEL, not from the routine. */
    VOID (NTAPI *Detach)(_In_ PVOID Context);

    /* Samples in a second, 0 turns the sensor off. Light and proximity only tell changes, for them any number but 0 is the same.
     * Up to DISPATCH_LEVEL. */
    VOID (NTAPI *Switch)(_In_ PVOID Context, _In_ ULONG Sensor, _In_ ULONG Rate);
} QCSENSOR_SOURCE_INTERFACE, *PQCSENSOR_SOURCE_INTERFACE;
