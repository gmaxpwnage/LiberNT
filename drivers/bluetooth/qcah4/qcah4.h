/*
 * PROJECT:     LiberNT Qualcomm Bluetooth
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WCN3990 GENI UART session
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntifs.h>
#include <wdf.h>
#include <bthxddi.h>

#define QCA_TAG '4acQ'
#define QCA_REGISTER_COUNT 22

typedef struct _QCA_DEVICE
{
    PULONG Gcc, Pins, Port;
    ULONG Saved[QCA_REGISTER_COUNT], Mux[4], Clock[4];
    ULONG Sampling, AddedVotes;
    BOOLEAN ClockSaved, Configured;
    WDFDEVICE Child;
    WDFWORKITEM Opener;
} QCA_DEVICE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(QCA_DEVICE, QcaDevice)

NTSTATUS QcaOpen(QCA_DEVICE *Dev);
NTSTATUS QcaClose(QCA_DEVICE *Dev);
BOOLEAN QcaSend(PULONG Port, const UCHAR *Data, ULONG Length);
