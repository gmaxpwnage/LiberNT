/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The frames that join a network
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define QCW_FRAME_ASSOCIATE         0x00
#define QCW_FRAME_ASSOCIATED        0x10
#define QCW_FRAME_LEAVE             0xa0
#define QCW_FRAME_AUTHENTICATE      0xb0
#define QCW_FRAME_SIGN_OFF          0xc0

#define QCW_CAPABILITY_NETWORK      0x0001
#define QCW_CAPABILITY_PRIVACY      0x0010
#define QCW_CAPABILITY_SHORT_START  0x0020
#define QCW_CAPABILITY_SHORT_SLOT   0x0400

#define QCW_HT_WIDE                 0x0002
#define QCW_HT_SHORT_GUARD_20       0x0020
#define QCW_HT_SHORT_GUARD_40       0x0040
#define QCW_VHT_SHORT_GUARD_80      0x00000020
#define QCW_VHT_AGGREGATION         0x03800000
#define QCW_VHT_AGGREGATION_SHIFT   23
/* Two bits for each of eight streams */
#define QCW_VHT_NO_STREAM           3
#define QCW_VHT_NO_RATES            0xffff
#define QCW_LISTEN_INTERVAL         5
#define QCW_MAXIMUM_RATES           12
#define QCW_MAXIMUM_HT_RATES        16
#define QCW_MAXIMUM_JOIN_FRAME      256
#define QCW_MAXIMUM_SECURITY        32
#define QCW_REASON_LEAVING          3
#define QCW_PRIORITY_COUNT          4

#pragma pack(push, 1)
typedef struct _QCW_FRAME
{
    UCHAR Control[2];
    USHORT Duration;
    UCHAR Destination[6];
    UCHAR Source[6];
    UCHAR Bssid[6];
    USHORT Sequence;
} QCW_FRAME, *PQCW_FRAME;
C_ASSERT(sizeof(QCW_FRAME) == 24);
#pragma pack(pop)

/* As in the element */
typedef struct _QCW_VHT
{
    ULONG Capability;
    USHORT ReceiveRates;
    USHORT ReceiveLimit;
    USHORT SendRates;
    USHORT SendLimit;
} QCW_VHT, *PQCW_VHT;
C_ASSERT(sizeof(QCW_VHT) == 12);

typedef struct _QCW_ACCESS
{
    ULONG MinimumWindow;
    ULONG MaximumWindow;
    ULONG Spacing;
    /* In microseconds */
    ULONG Burst;
} QCW_ACCESS;

/* What this station and the network have in common */
typedef struct _QCW_ABILITIES
{
    /* In units of 500 kbit/s, as in the elements, with the bit for a basic rate */
    UCHAR Rates[QCW_MAXIMUM_RATES];
    ULONG RateCount;
    UCHAR HtRates[QCW_MAXIMUM_HT_RATES];
    ULONG HtRateCount;
    USHORT HtCapability;
    UCHAR HtAggregation;
    /* The number of streams is 0 without VHT. The rates are those of the network, for the streams that both have. */
    UCHAR VhtStreams;
    QCW_VHT Vht;
    /* The width of the channel and its middle, in MHz */
    ULONG Width;
    ULONG Center;
    BOOLEAN Priorities;
    /* How the network wants best effort, background, video and voice frames to be sent */
    BOOLEAN HasAccess;
    QCW_ACCESS Access[QCW_PRIORITY_COUNT];
} QCW_ABILITIES, *PQCW_ABILITIES;

/* Streams is 0 when this station must not use HT. VHT needs HT. */
VOID
QcwCompareAbilities(
    _In_ const QCW_NETWORK *Network,
    _In_ ULONG Streams,
    _In_ BOOLEAN AllowVht,
    _Out_ PQCW_ABILITIES Abilities);

/* In bits per second */
ULONG64
QcwBestSpeed(
    _In_ const QCW_ABILITIES *Abilities);

/* These return the length of the frame */

ULONG
QcwBuildAuthentication(
    _Out_writes_(QCW_MAXIMUM_JOIN_FRAME) PUCHAR Frame,
    _In_reads_(6) const UCHAR *Address,
    _In_reads_(6) const UCHAR *Bssid);

ULONG
QcwBuildAssociation(
    _Out_writes_(QCW_MAXIMUM_JOIN_FRAME) PUCHAR Frame,
    _In_reads_(6) const UCHAR *Address,
    _In_ const QCW_NETWORK *Network,
    _In_ const QCW_ABILITIES *Abilities,
    _In_reads_bytes_(SecurityLength) const UCHAR *Security,
    _In_ ULONG SecurityLength);

ULONG
QcwBuildSignOff(
    _Out_writes_(QCW_MAXIMUM_JOIN_FRAME) PUCHAR Frame,
    _In_reads_(6) const UCHAR *Address,
    _In_reads_(6) const UCHAR *Bssid);
