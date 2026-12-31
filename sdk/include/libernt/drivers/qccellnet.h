/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How the cellular network adapter reaches the data connection
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <libernt/drivers/cellradio.h>

#ifdef DEFINE_GUID
/* The modem driver registers this GUID as a device interface and answers IRP_MN_QUERY_INTERFACE for it */
DEFINE_GUID(GUID_QCCELL_NETWORK, 0x0b9d3c1e, 0x52a4, 0x4f0c, 0x8e, 0x37, 0x1f, 0xa2, 0x5b, 0x90, 0x6d, 0x14);
#endif

#define QCCELL_NETWORK_VERSION      2

#define QCCELL_ACCESS_POINT_LENGTH  100

/* Texts are empty if the modem does not tell them. The first four identify the phone and its owner: not for logs and not for IOCTL_CELLRADIO_GET_STATUS. */
typedef struct _QCCELL_IDENTITY
{
    CHAR Device[17];
    CHAR Subscriber[16];
    CHAR Sim[21];
    CHAR Unused[2];
    CHAR Manufacturer[32];
    CHAR Model[32];
    CHAR Firmware[32];
    CHAR HomeOperator[CELLRADIO_NAME_LENGTH];
    ULONG HomeCountryCode;
    ULONG HomeNetworkCode;
    ULONG Radios;                       /* Bit n: CELLRADIO_RADIO_* n */
    UCHAR HomeHasThreeDigits;
    UCHAR NetworkHasThreeDigits;
    UCHAR DeviceKnown;                  /* The modem has answered what it is */
    UCHAR SimKnown;                     /* The same for its SIM card */
} QCCELL_IDENTITY, *PQCCELL_IDENTITY;

typedef struct _QCCELL_SETTINGS
{
    ULONG Number;                       /* Different for each change */
    BOOLEAN RadioOn;
    BOOLEAN DataOn;
    /* No name leaves the choice to the modem */
    CHAR AccessPoint[QCCELL_ACCESS_POINT_LENGTH + 1];
} QCCELL_SETTINGS, *PQCCELL_SETTINGS;

/* Both run on a thread of the modem driver, at PASSIVE_LEVEL. The memory of a packet is uncached and only valid during the call. */
typedef VOID (NTAPI *PQCCELL_STATE_ROUTINE)(_In_ PVOID Context, _In_ const CELLRADIO_STATUS *Status, _In_ const QCCELL_IDENTITY *Identity);
typedef VOID (NTAPI *PQCCELL_PACKET_ROUTINE)(_In_ PVOID Context, _In_reads_bytes_(Length) const UCHAR *Packet, _In_ ULONG Length);

typedef struct _QCCELL_NETWORK_INTERFACE
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;

    /* Reports the current state first, and then each change and each measured signal */
    NTSTATUS (NTAPI *Attach)(_In_ PVOID Context, _In_ PQCCELL_STATE_ROUTINE State, _In_ PQCCELL_PACKET_ROUTINE Packet, _In_ PVOID RoutineContext);

    /* The routines do not run any more when this returns. Not to be called from them. */
    VOID (NTAPI *Detach)(_In_ PVOID Context);

    /* Sends one IP packet. One call at a time, up to DISPATCH_LEVEL. Nothing is kept of the memory. */
    NTSTATUS (NTAPI *Send)(_In_ PVOID Context, _In_reads_bytes_(Length) const VOID *Packet, _In_ ULONG Length);

    /* What the radio should do from now on, up to DISPATCH_LEVEL. The state tells when it does. */
    VOID (NTAPI *Set)(_In_ PVOID Context, _In_ const QCCELL_SETTINGS *Settings);
} QCCELL_NETWORK_INTERFACE, *PQCCELL_NETWORK_INTERFACE;
