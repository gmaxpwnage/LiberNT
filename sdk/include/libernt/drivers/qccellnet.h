/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How the cellular network adapter reaches the data connection
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <libernt/drivers/qccell.h>

/* The modem driver registers this GUID as a device interface and answers IRP_MN_QUERY_INTERFACE for it */
DEFINE_GUID(GUID_QCCELL_NETWORK, 0x0b9d3c1e, 0x52a4, 0x4f0c, 0x8e, 0x37, 0x1f, 0xa2, 0x5b, 0x90, 0x6d, 0x14);

#define QCCELL_NETWORK_VERSION      1

/* Both run on a thread of the modem driver, at PASSIVE_LEVEL. The memory of a packet is uncached and only valid during the call. */
typedef VOID (NTAPI *PQCCELL_STATE_ROUTINE)(_In_ PVOID Context, _In_ const QCCELL_ADDRESSES *Addresses);
typedef VOID (NTAPI *PQCCELL_PACKET_ROUTINE)(_In_ PVOID Context, _In_reads_bytes_(Length) const UCHAR *Packet, _In_ ULONG Length);

typedef struct _QCCELL_NETWORK_INTERFACE
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;

    /* Reports the current state first, and then each change */
    NTSTATUS (NTAPI *Attach)(_In_ PVOID Context, _In_ PQCCELL_STATE_ROUTINE State, _In_ PQCCELL_PACKET_ROUTINE Packet, _In_ PVOID RoutineContext);

    /* The routines do not run any more when this returns. Not to be called from them. */
    VOID (NTAPI *Detach)(_In_ PVOID Context);

    /* Sends one IP packet. One call at a time, up to DISPATCH_LEVEL. Nothing is kept of the memory. */
    NTSTATUS (NTAPI *Send)(_In_ PVOID Context, _In_reads_bytes_(Length) const VOID *Packet, _In_ ULONG Length);
} QCCELL_NETWORK_INTERFACE, *PQCCELL_NETWORK_INTERFACE;
