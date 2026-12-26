/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The networks in reach
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define QCW_MAXIMUM_NETWORKS        96
#define QCW_MAXIMUM_ELEMENTS        512
#define QCW_MAXIMUM_SSID            32

#define QCW_ELEMENT_SSID            0
#define QCW_ELEMENT_RATES           1
#define QCW_ELEMENT_CHANNEL         3
#define QCW_ELEMENT_HT_CAPABILITIES 45
#define QCW_ELEMENT_MORE_RATES      50
#define QCW_ELEMENT_HT_OPERATION    61
#define QCW_ELEMENT_VHT_CAPABILITIES 191
#define QCW_ELEMENT_VHT_OPERATION   192

typedef struct _QCW_NETWORK
{
    ULONG64 Timestamp;
    ULONG64 LastSeen;
    LONG Signal;
    ULONG Frequency;
    USHORT BeaconPeriod;
    USHORT Capability;
    UCHAR Bssid[6];
    UCHAR SsidLength;
    UCHAR Ssid[QCW_MAXIMUM_SSID];
    ULONG ElementsLength;
    UCHAR Elements[QCW_MAXIMUM_ELEMENTS];
} QCW_NETWORK, *PQCW_NETWORK;

typedef struct _QCW_NETWORKS
{
    ULONG Count;
    QCW_NETWORK List[QCW_MAXIMUM_NETWORKS];
} QCW_NETWORKS, *PQCW_NETWORKS;

/* Frequency is in MHz */
ULONG
QcwChannelNumber(
    _In_ ULONG Frequency);

/* Returns the contents of the first element of a kind */
const UCHAR *
QcwFindElement(
    _In_reads_bytes_(Length) const UCHAR *Elements,
    _In_ ULONG Length,
    _In_ UCHAR Kind,
    _Out_ PULONG Size);

/* Reads a beacon or a probe response. Channel is a number, Signal is in dBm. */
BOOLEAN
QcwParseNetwork(
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length,
    _In_ ULONG Channel,
    _In_ LONG Signal,
    _Out_ PQCW_NETWORK Network);

VOID
QcwAddNetwork(
    _Inout_ PQCW_NETWORKS Networks,
    _In_ const QCW_NETWORK *Network);

VOID
QcwForgetNetworks(
    _Inout_ PQCW_NETWORKS Networks,
    _In_ ULONG64 SeenBefore);

/* The strongest one with this name */
const QCW_NETWORK *
QcwFindNetwork(
    _In_ const QCW_NETWORKS *Networks,
    _In_reads_bytes_(SsidLength) const UCHAR *Ssid,
    _In_ ULONG SsidLength,
    _In_reads_opt_(6) const UCHAR *Bssid);
