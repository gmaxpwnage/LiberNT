/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the Wi-Fi driver tells the firmware through the modem driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* The firmware takes these structures as they are, little endian */

#define QCWLAN_TO_HOST              1
#define QCWLAN_TO_FIRMWARE          2
#define QCWLAN_BOTH                 3
#define QCWLAN_HOST_ONLY            4

#define QCWLAN_PIPE_NO_INTERRUPT    8

#define QCWLAN_MAXIMUM_PIPES        12
#define QCWLAN_MAXIMUM_SERVICES     24
#define QCWLAN_MAXIMUM_SHADOWS      24

typedef struct _QCWLAN_PIPE
{
    ULONG Number;
    ULONG Direction;
    ULONG Entries;
    ULONG BufferSize;
    ULONG Flags;
} QCWLAN_PIPE, *PQCWLAN_PIPE;

typedef struct _QCWLAN_SERVICE
{
    ULONG Service;
    ULONG Direction;
    ULONG Pipe;
} QCWLAN_SERVICE, *PQCWLAN_SERVICE;

/* A pipe register that the radio keeps reachable while it sleeps */
typedef struct _QCWLAN_SHADOW
{
    USHORT Pipe;
    USHORT Register;
} QCWLAN_SHADOW, *PQCWLAN_SHADOW;

typedef struct _QCWLAN_SETUP
{
    const QCWLAN_PIPE *Pipes;
    const QCWLAN_SERVICE *Services;
    const QCWLAN_SHADOW *Shadows;
    ULONG PipeCount;
    ULONG ServiceCount;
    ULONG ShadowCount;
} QCWLAN_SETUP, *PQCWLAN_SETUP;
