/*
 * PROJECT:     LiberNT SD/SDIO/eMMC Bus Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hardware-specific SDHCI hooks
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#ifndef _SDBUS_HARDWARE_H_
#define _SDBUS_HARDWARE_H_

#include "sdbus.h"

typedef struct _SDBUS_HARDWARE_OPS
{
    VOID (*Release)(_In_ PFDO_EXTENSION FdoExtension);
    VOID (*InitializeController)(_In_ PFDO_EXTENSION FdoExtension);
    VOID (*SelectPins)(_In_ PFDO_EXTENSION FdoExtension,
                       _In_ BOOLEAN MmcTiming);
    BOOLEAN (*CanVoltageSwitch)(_In_ PFDO_EXTENSION FdoExtension);
    NTSTATUS (*VoltageSwitch)(_In_ PFDO_EXTENSION FdoExtension,
                              _In_ BOOLEAN To18);
    NTSTATUS (*QueryUhsModes)(_In_ PFDO_EXTENSION FdoExtension,
                              _Out_ PULONG Modes);
    VOID (*GetSlotCapabilities)(_In_ PFDO_EXTENSION FdoExtension,
                                _Inout_ PULONG Capabilities,
                                _Inout_ PULONG Capabilities2);
    ULONG (*GetBaseClock)(_In_ PFDO_EXTENSION FdoExtension);
    NTSTATUS (*SetHs400EnhancedStrobe)(_In_ PFDO_EXTENSION FdoExtension,
                                       _In_ BOOLEAN Enable);
    /* For a host that waits for an answer when a reset or the power control register changes the bus power */
    VOID (*AnswerPowerRequests)(_In_ PFDO_EXTENSION FdoExtension);
    /* Gets the source of the card clock ready for a speed. The card clock is off during the call */
    VOID (*PrepareClock)(_In_ PFDO_EXTENSION FdoExtension,
                         _In_ ULONG TargetClockKhz);
    /* For a host without the standard tuning: finds the sampling point for HS200 with SdBusReadTuningBlock */
    NTSTATUS (*Tune)(_In_ PFDO_EXTENSION FdoExtension);
    /* After a transfer with a damaged command or damaged data, with the card ready for the next command */
    VOID (*RestoreTiming)(_In_ PFDO_EXTENSION FdoExtension);
} SDBUS_HARDWARE_OPS, *PSDBUS_HARDWARE_OPS;

typedef struct _SDBUS_HARDWARE_EXTENSION
{
    const SDBUS_HARDWARE_OPS *Ops;
} SDBUS_HARDWARE_EXTENSION, *PSDBUS_HARDWARE_EXTENSION;

NTSTATUS
SdBusHardwareMapResources(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ PHYSICAL_ADDRESS HostPhysicalAddress,
    _In_ PCM_PARTIAL_RESOURCE_LIST PartialList);

VOID
SdBusHardwareGetSlotCapabilities(
    _In_ PFDO_EXTENSION FdoExtension,
    _Inout_ PULONG Capabilities,
    _Inout_ PULONG Capabilities2);

VOID
SdBusHardwareRelease(
    _In_ PFDO_EXTENSION FdoExtension);

VOID
SdBusHardwareInitializeController(
    _In_ PFDO_EXTENSION FdoExtension);

VOID
SdBusHardwareAnswerPowerRequests(
    _In_ PFDO_EXTENSION FdoExtension);

VOID
SdBusHardwareSelectPins(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ BOOLEAN MmcTiming);

BOOLEAN
SdBusHardwareCanVoltageSwitch(
    _In_ PFDO_EXTENSION FdoExtension);

NTSTATUS
SdBusHardwareVoltageSwitch(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ BOOLEAN To18);

NTSTATUS
SdBusHardwareQueryUhsModes(
    _In_ PFDO_EXTENSION FdoExtension,
    _Out_ PULONG Modes);

ULONG
SdBusHardwareGetBaseClock(
    _In_ PFDO_EXTENSION FdoExtension);

NTSTATUS
SdBusHardwareSetHs400EnhancedStrobe(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ BOOLEAN Enable);

VOID
SdBusHardwarePrepareClock(
    _In_ PFDO_EXTENSION FdoExtension,
    _In_ ULONG TargetClockKhz);

/* STATUS_NOT_SUPPORTED means that the host has the standard tuning */
NTSTATUS
SdBusHardwareTune(
    _In_ PFDO_EXTENSION FdoExtension);

VOID
SdBusHardwareRestoreTiming(
    _In_ PFDO_EXTENSION FdoExtension);

NTSTATUS
SdBusHardwareAttach(
    _In_ PFDO_EXTENSION FdoExtension);

NTSTATUS
SdBusK1xAttach(
    _In_ PFDO_EXTENSION FdoExtension);

NTSTATUS
SdBusJh7110Attach(
    _In_ PFDO_EXTENSION FdoExtension);

NTSTATUS
SdBusQcomAttach(
    _In_ PFDO_EXTENSION FdoExtension);

#endif /* _SDBUS_HARDWARE_H_ */
