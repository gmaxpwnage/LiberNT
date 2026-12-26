/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The frames that join a network
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"

#define QCW_ELEMENT_VENDOR          221
#define QCW_ELEMENT_RATE_COUNT      8
#define QCW_PRIORITIES_SETTINGS     1

#define QCW_RATE_BASIC              0x80
#define QCW_RATE_MASK               0x7f

#define QCW_HT_NO_POWER_SAVING      0x000c
/* Aggregates up to 64 KB, 8 microseconds between frames */
#define QCW_HT_AGGREGATION          0x1b
#define QCW_HT_ELEMENT_LENGTH       26
#define QCW_HT_RATES_OFFSET         3

static const UCHAR QcwOwnRates[QCW_MAXIMUM_RATES] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };
#define QCW_FIRST_5GHZ_RATE         4

static const UCHAR QcwPrioritiesVendor[] = { 0x00, 0x50, 0xf2, 0x02 };
/* Vendor, kind, version, no saving of power */
static const UCHAR QcwPrioritiesElement[] = { 0x00, 0x50, 0xf2, 0x02, 0x00, 0x01, 0x00 };

/* After the vendor: kind, version, settings of the network, a reserved byte, then four bytes for each priority */
static
VOID
QcwReadPriorities(
    _In_ const QCW_NETWORK *Network,
    _Inout_ PQCW_ABILITIES Abilities)
{
    const ULONG HeaderSize = sizeof(QcwPrioritiesVendor) + 4;
    ULONG Offset, Length, Index;
    const UCHAR *Element;

    for (Offset = 0; Offset + 2 <= Network->ElementsLength; Offset += 2 + Length)
    {
        Length = Network->Elements[Offset + 1];
        if (Length > Network->ElementsLength - Offset - 2)
            break;
        Element = Network->Elements + Offset + 2;
        if (Network->Elements[Offset] != QCW_ELEMENT_VENDOR || Length <= sizeof(QcwPrioritiesVendor) ||
            !RtlEqualMemory(Element, QcwPrioritiesVendor, sizeof(QcwPrioritiesVendor)))
        {
            continue;
        }
        Abilities->Priorities = TRUE;
        if (Element[sizeof(QcwPrioritiesVendor)] != QCW_PRIORITIES_SETTINGS || Length < HeaderSize + 4 * QCW_PRIORITY_COUNT)
            continue;
        Abilities->HasAccess = TRUE;
        for (Index = 0; Index < QCW_PRIORITY_COUNT; ++Index)
        {
            Abilities->Access[Index].Spacing = Element[HeaderSize + 4 * Index] & 0x0f;
            Abilities->Access[Index].MinimumWindow = (1UL << (Element[HeaderSize + 4 * Index + 1] & 0x0f)) - 1;
            Abilities->Access[Index].MaximumWindow = (1UL << (Element[HeaderSize + 4 * Index + 1] >> 4)) - 1;
            Abilities->Access[Index].Burst = (Element[HeaderSize + 4 * Index + 2] | (Element[HeaderSize + 4 * Index + 3] << 8)) * 32;
        }
    }
}

/* Returns the rate as the network has it, or 0 */
static
UCHAR
QcwFindRate(
    _In_ const QCW_NETWORK *Network,
    _In_ UCHAR Rate)
{
    static const UCHAR Kinds[] = { QCW_ELEMENT_RATES, QCW_ELEMENT_MORE_RATES };
    const UCHAR *Element;
    ULONG Kind, Index, Length;

    for (Kind = 0; Kind < RTL_NUMBER_OF(Kinds); ++Kind)
    {
        Element = QcwFindElement(Network->Elements, Network->ElementsLength, Kinds[Kind], &Length);
        for (Index = 0; Index < Length; ++Index)
            if ((Element[Index] & QCW_RATE_MASK) == Rate)
                return Element[Index];
    }
    return 0;
}

VOID
QcwCompareAbilities(
    _In_ const QCW_NETWORK *Network,
    _In_ ULONG Streams,
    _Out_ PQCW_ABILITIES Abilities)
{
    const UCHAR *Element;
    ULONG Index, Length;
    UCHAR Rate;

    RtlZeroMemory(Abilities, sizeof(*Abilities));
    QcwReadPriorities(Network, Abilities);
    for (Index = (Network->Frequency < 5000) ? 0 : QCW_FIRST_5GHZ_RATE; Index < RTL_NUMBER_OF(QcwOwnRates); ++Index)
    {
        Rate = QcwFindRate(Network, QcwOwnRates[Index]);
        if (Rate)
            Abilities->Rates[Abilities->RateCount++] = Rate;
    }

    /* HT needs priorities */
    Element = QcwFindElement(Network->Elements, Network->ElementsLength, QCW_ELEMENT_HT_CAPABILITIES, &Length);
    if (!Abilities->Priorities || !Element || Length < QCW_HT_ELEMENT_LENGTH)
        return;
    /* Only what this station can do too */
    Abilities->HtCapability = (Element[0] | (Element[1] << 8)) & (QCW_HT_NO_POWER_SAVING | QCW_HT_SHORT_GUARD_20);
    Abilities->HtAggregation = Element[2];
    for (Index = 0; Index < min(8 * Streams, QCW_MAXIMUM_HT_RATES); ++Index)
        if (Element[QCW_HT_RATES_OFFSET + Index / 8] & (1 << (Index % 8)))
            Abilities->HtRates[Abilities->HtRateCount++] = (UCHAR)Index;
}

ULONG64
QcwBestSpeed(
    _In_ const QCW_ABILITIES *Abilities)
{
    /* One stream, in units of 100 kbit/s */
    static const USHORT HtSpeeds[2][8] = { { 65, 130, 195, 260, 390, 520, 585, 650 }, { 72, 144, 217, 289, 433, 578, 650, 722 } };
    ULONG Best = 0, Index;

    if (Abilities->HtRateCount)
    {
        Index = Abilities->HtRates[Abilities->HtRateCount - 1];
        return (ULONG64)HtSpeeds[(Abilities->HtCapability & QCW_HT_SHORT_GUARD_20) ? 1 : 0][Index % 8] * (Index / 8 + 1) * 100000;
    }
    for (Index = 0; Index < Abilities->RateCount; ++Index)
        Best = max(Best, (ULONG)(Abilities->Rates[Index] & QCW_RATE_MASK));
    return (ULONG64)Best * 500000;
}

static
PUCHAR
QcwStartFrame(
    _Out_writes_(QCW_MAXIMUM_JOIN_FRAME) PUCHAR Frame,
    _In_ UCHAR Kind,
    _In_reads_(6) const UCHAR *Address,
    _In_reads_(6) const UCHAR *Bssid)
{
    PQCW_FRAME Header = (PQCW_FRAME)Frame;

    RtlZeroMemory(Frame, QCW_MAXIMUM_JOIN_FRAME);
    Header->Control[0] = Kind;
    RtlCopyMemory(Header->Destination, Bssid, sizeof(Header->Destination));
    RtlCopyMemory(Header->Source, Address, sizeof(Header->Source));
    RtlCopyMemory(Header->Bssid, Bssid, sizeof(Header->Bssid));
    return Frame + sizeof(*Header);
}

static
PUCHAR
QcwAddNumber(
    _Out_writes_(2) PUCHAR Position,
    _In_ USHORT Number)
{
    Position[0] = (UCHAR)Number;
    Position[1] = (UCHAR)(Number >> 8);
    return Position + 2;
}

static
PUCHAR
QcwAddElement(
    _Out_writes_(2 + Length) PUCHAR Position,
    _In_ UCHAR Kind,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    Position[0] = Kind;
    Position[1] = (UCHAR)Length;
    RtlCopyMemory(Position + 2, Data, Length);
    return Position + 2 + Length;
}

/* Open system: algorithm 0, step 1, status 0 */
ULONG
QcwBuildAuthentication(
    _Out_writes_(QCW_MAXIMUM_JOIN_FRAME) PUCHAR Frame,
    _In_reads_(6) const UCHAR *Address,
    _In_reads_(6) const UCHAR *Bssid)
{
    PUCHAR Position = QcwStartFrame(Frame, QCW_FRAME_AUTHENTICATE, Address, Bssid);

    Position = QcwAddNumber(Position, 0);
    Position = QcwAddNumber(Position, 1);
    Position = QcwAddNumber(Position, 0);
    return (ULONG)(Position - Frame);
}

ULONG
QcwBuildSignOff(
    _Out_writes_(QCW_MAXIMUM_JOIN_FRAME) PUCHAR Frame,
    _In_reads_(6) const UCHAR *Address,
    _In_reads_(6) const UCHAR *Bssid)
{
    return (ULONG)(QcwAddNumber(QcwStartFrame(Frame, QCW_FRAME_SIGN_OFF, Address, Bssid), QCW_REASON_LEAVING) - Frame);
}

ULONG
QcwBuildAssociation(
    _Out_writes_(QCW_MAXIMUM_JOIN_FRAME) PUCHAR Frame,
    _In_reads_(6) const UCHAR *Address,
    _In_ const QCW_NETWORK *Network,
    _In_ const QCW_ABILITIES *Abilities,
    _In_reads_bytes_(SecurityLength) const UCHAR *Security,
    _In_ ULONG SecurityLength)
{
    USHORT Capability = QCW_CAPABILITY_NETWORK | (Network->Capability & (QCW_CAPABILITY_PRIVACY | QCW_CAPABILITY_SHORT_START | QCW_CAPABILITY_SHORT_SLOT));
    PUCHAR Position = QcwStartFrame(Frame, QCW_FRAME_ASSOCIATE, Address, Network->Bssid);
    ULONG First = min(Abilities->RateCount, QCW_ELEMENT_RATE_COUNT), Index;
    UCHAR Ht[QCW_HT_ELEMENT_LENGTH] = { 0 };

    ASSERT(SecurityLength <= QCW_MAXIMUM_SECURITY);
    Position = QcwAddNumber(Position, Capability);
    Position = QcwAddNumber(Position, QCW_LISTEN_INTERVAL);
    Position = QcwAddElement(Position, QCW_ELEMENT_SSID, Network->Ssid, Network->SsidLength);
    Position = QcwAddElement(Position, QCW_ELEMENT_RATES, Abilities->Rates, First);
    if (Abilities->RateCount > First)
        Position = QcwAddElement(Position, QCW_ELEMENT_MORE_RATES, Abilities->Rates + First, Abilities->RateCount - First);
    RtlCopyMemory(Position, Security, SecurityLength);
    Position += SecurityLength;
    if (Abilities->HtRateCount)
    {
        QcwAddNumber(Ht, QCW_HT_NO_POWER_SAVING | QCW_HT_SHORT_GUARD_20);
        Ht[2] = QCW_HT_AGGREGATION;
        for (Index = 0; Index < Abilities->HtRateCount; ++Index)
            Ht[QCW_HT_RATES_OFFSET + Abilities->HtRates[Index] / 8] |= 1 << (Abilities->HtRates[Index] % 8);
        Position = QcwAddElement(Position, QCW_ELEMENT_HT_CAPABILITIES, Ht, sizeof(Ht));
    }
    if (Abilities->Priorities)
        Position = QcwAddElement(Position, QCW_ELEMENT_VENDOR, QcwPrioritiesElement, sizeof(QcwPrioritiesElement));
    ASSERT(Position <= Frame + QCW_MAXIMUM_JOIN_FRAME);
    return (ULONG)(Position - Frame);
}
