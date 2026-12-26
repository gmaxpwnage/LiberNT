/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Packet engine between this processor and the modem (IPA 3.5.1 with GSI rings)
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define IPA_REGISTERS_SPAN          0x9000      /* The registers and the engine's own memory after them */
#define IPA_RINGS_SPAN              0x20000
#define IPA_SHARED_SIZE             0x200000
#define IPA_FIRMWARE_SIZE           0x10000
#define IPA_PACKET_MAXIMUM          2000

typedef enum _IPA_PIPE
{
    IpaPipeCommand,
    IpaPipeStatus,
    IpaPipeSend,
    IpaPipeReceive,
    IpaPipeCount
} IPA_PIPE;

typedef struct _IPA_CHANNEL
{
    PUCHAR Transfers;
    PUCHAR Events;
    PUCHAR Buffers;
    ULONG TransfersPhysical;
    ULONG EventsPhysical;
    ULONG BuffersPhysical;
    /* Counted without end. The place in the ring is the count modulo its size. */
    ULONG Written;
    ULONG Completed;
    ULONG EventsRead;
} IPA_CHANNEL, *PIPA_CHANNEL;

typedef struct _IPA_DEVICE IPA_DEVICE, *PIPA_DEVICE;

/* Called with one IP packet. The memory is uncached and only valid during the call. */
typedef
VOID
(*PIPA_RECEIVE_ROUTINE)(
    _In_opt_ PVOID Context,
    _In_ ULONG Network,
    _In_reads_bytes_(Length) const UCHAR *Packet,
    _In_ ULONG Length);

struct _IPA_DEVICE
{
    /* Set by the owner before IpaStart. All mappings are uncached. */
    PUCHAR Registers;
    PUCHAR Rings;
    PUCHAR Shared;
    ULONG64 SharedPhysical;
    PUCHAR Firmware;
    ULONG64 FirmwarePhysical;
    PIPA_RECEIVE_ROUTINE Receive;
    PVOID ReceiveContext;

    IPA_CHANNEL Channels[IpaPipeCount];
    ULONG Tables;
    ULONG Zeros;
    BOOLEAN Running;

    ULONG64 PacketsSent;
    ULONG64 PacketsReceived;
    ULONG64 PacketsBad;
    ULONG64 StatusReports;
};

/* Places in the engine's own memory, for the old and the new version of IP */
typedef struct _IPA_LAYOUT
{
    ULONG HashedFilters[2];
    ULONG Filters[2];
    ULONG HashedRoutes[2];
    ULONG Routes[2];
    ULONG Headers;
    ULONG HeadersSize;
    ULONG ModemContexts;
    ULONG ModemContextsSize;
    ULONG LocalContexts;
    ULONG LocalContextsSize;
    ULONG Modem;
    ULONG ModemSize;
    ULONG ModemRoutes;
} IPA_LAYOUT;

extern const IPA_LAYOUT IpaLayout;

#define IPA_END_FROM_MODEM          10
#define IPA_END_TO_MODEM            2

/* Needs its clock. The secure firmware must have started the engine's firmware between the two. */
NTSTATUS
IpaConfigure(
    _Inout_ PIPA_DEVICE Ipa);

NTSTATUS
IpaStart(
    _Inout_ PIPA_DEVICE Ipa);

/* Which of the modem's route tables outgoing packets take */
#define IPA_MATCH_ALL               0x0020      /* Compares no bits of the first word */
#define IPA_MATCH_FRAGMENTS         0x8000
#define IPA_RULES_MAXIMUM           4

typedef struct _IPA_RULE
{
    USHORT Match;
    USHORT Id;
    ULONG Table;
} IPA_RULE, *PIPA_RULE;

/* The first rule that matches counts. Family: 0 = IPv4, 1 = IPv6. */
NTSTATUS
IpaSetRules(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Family,
    _In_reads_(Count) const IPA_RULE *Rules,
    _In_ ULONG Count);

/* The caller serializes these two against themselves, not against each other */
NTSTATUS
IpaSend(
    _Inout_ PIPA_DEVICE Ipa,
    _In_ ULONG Network,
    _In_reads_bytes_(Length) const VOID *Packet,
    _In_ ULONG Length);

ULONG
IpaPoll(
    _Inout_ PIPA_DEVICE Ipa);

/* For the interrupt: returns FALSE if it came from elsewhere. Call IpaPoll, then IpaEnableInterrupt. */
BOOLEAN
IpaInterrupt(
    _Inout_ PIPA_DEVICE Ipa);

VOID
IpaEnableInterrupt(
    _Inout_ PIPA_DEVICE Ipa);
