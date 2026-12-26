/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How the Wi-Fi driver reaches the Wi-Fi firmware
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <libernt/drivers/qcwlanif.h>

typedef enum _QCWLAN_EVENT
{
    QcwlanFirmwareReady,
    QcwlanFirmwareRunning,
    QcwlanFirmwareGone
} QCWLAN_EVENT;

/* Runs on a thread of the modem driver, at PASSIVE_LEVEL */
typedef
VOID
(NTAPI *PQCWLAN_EVENT_ROUTINE)(
    _In_ PVOID Context,
    _In_ QCWLAN_EVENT Event);

/* The modem driver registers this GUID as a device interface and answers IRP_MN_QUERY_INTERFACE for it */
DEFINE_GUID(GUID_QCWLAN_FIRMWARE, 0x5d0e1a5c, 0x7f0b, 0x4d5e, 0x9b, 0x2f, 0x6c, 0x1d, 0x0e, 0x3a, 0x88, 0x41);

#define QCWLAN_FIRMWARE_VERSION     1

typedef struct _QCWLAN_FIRMWARE_INTERFACE
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;

    /* Reports the current state first, if there is one to report, and then each change */
    NTSTATUS (NTAPI *Attach)(_In_ PVOID Context, _In_ PQCWLAN_EVENT_ROUTINE Routine, _In_ PVOID RoutineContext);

    /* The routine does not run any more when this returns. Not to be called from it. */
    VOID (NTAPI *Detach)(_In_ PVOID Context);

    /* Starts the pipes of a ready firmware. The setup has to stay valid until the next event. */
    NTSTATUS (NTAPI *Enable)(_In_ PVOID Context, _In_ const QCWLAN_SETUP *Setup);

    /* Stops them. The firmware is ready again afterwards. */
    VOID (NTAPI *Disable)(_In_ PVOID Context);
} QCWLAN_FIRMWARE_INTERFACE, *PQCWLAN_FIRMWARE_INTERFACE;
