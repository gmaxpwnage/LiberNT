/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The networks in reach
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"

#define QCW_FRAME_BEACON            0x80
#define QCW_FRAME_PROBE_RESPONSE    0x50

#define QCW_LAST_2GHZ_CHANNEL       14

#pragma pack(push, 1)
typedef struct _QCW_BEACON
{
    UCHAR Control[2];
    USHORT Duration;
    UCHAR Destination[6];
    UCHAR Source[6];
    UCHAR Bssid[6];
    USHORT Sequence;
    ULONG64 Timestamp;
    USHORT Period;
    USHORT Capability;
    UCHAR Elements[ANYSIZE_ARRAY];
} QCW_BEACON;
#pragma pack(pop)
C_ASSERT(FIELD_OFFSET(QCW_BEACON, Elements) == 36);

static
ULONG
QcwChannelFrequency(
    _In_ ULONG Channel)
{
    if (Channel == QCW_LAST_2GHZ_CHANNEL)
        return 2484;
    return Channel < QCW_LAST_2GHZ_CHANNEL ? 2407 + 5 * Channel : 5000 + 5 * Channel;
}

ULONG
QcwChannelNumber(
    _In_ ULONG Frequency)
{
    if (Frequency >= 5000)
        return (Frequency - 5000) / 5;
    return Frequency == 2484 ? QCW_LAST_2GHZ_CHANNEL : (Frequency - 2407) / 5;
}

const UCHAR *
QcwFindElement(
    _In_reads_bytes_(Length) const UCHAR *Elements,
    _In_ ULONG Length,
    _In_ UCHAR Kind,
    _Out_ PULONG Size)
{
    ULONG Offset = 0;

    while (Length - Offset >= 2 && Elements[Offset + 1] <= Length - Offset - 2)
    {
        if (Elements[Offset] == Kind)
        {
            *Size = Elements[Offset + 1];
            return Elements + Offset + 2;
        }
        Offset += 2 + Elements[Offset + 1];
    }
    *Size = 0;
    return NULL;
}

/* An access point can hide its name behind zeros of the same length */
static
BOOLEAN
QcwIsHidden(
    _In_ const QCW_NETWORK *Network)
{
    ULONG Index;

    for (Index = 0; Index < Network->SsidLength; ++Index)
        if (Network->Ssid[Index])
            return FALSE;
    return TRUE;
}

BOOLEAN
QcwParseNetwork(
    _In_reads_bytes_(Length) const UCHAR *Frame,
    _In_ ULONG Length,
    _In_ ULONG Channel,
    _In_ LONG Signal,
    _Out_ PQCW_NETWORK Network)
{
    const QCW_BEACON *Beacon = (const QCW_BEACON *)Frame;
    ULONG Offset, Size, ElementsLength;
    const UCHAR *Element;

    if (Length < FIELD_OFFSET(QCW_BEACON, Elements) || (Beacon->Control[0] != QCW_FRAME_BEACON && Beacon->Control[0] != QCW_FRAME_PROBE_RESPONSE))
        return FALSE;
    ElementsLength = Length - FIELD_OFFSET(QCW_BEACON, Elements);
    Element = QcwFindElement(Beacon->Elements, ElementsLength, QCW_ELEMENT_SSID, &Size);
    if (!Element || Size > QCW_MAXIMUM_SSID)
        return FALSE;

    RtlZeroMemory(Network, sizeof(*Network));
    Network->SsidLength = (UCHAR)Size;
    RtlCopyMemory(Network->Ssid, Element, Size);
    RtlCopyMemory(Network->Bssid, Beacon->Bssid, sizeof(Network->Bssid));
    Network->Timestamp = Beacon->Timestamp;
    Network->BeaconPeriod = Beacon->Period;
    Network->Capability = Beacon->Capability;
    Network->Signal = Signal;

    /* On 2.4 GHz a beacon can also be heard on the channels beside its own */
    Element = QcwFindElement(Beacon->Elements, ElementsLength, QCW_ELEMENT_CHANNEL, &Size);
    if (Element && Size == 1 && Channel <= QCW_LAST_2GHZ_CHANNEL && Element[0] >= 1 && Element[0] <= QCW_LAST_2GHZ_CHANNEL)
        Channel = Element[0];
    Network->Frequency = QcwChannelFrequency(Channel);

    for (Offset = 0; ElementsLength - Offset >= 2; Offset += Size)
    {
        Element = Beacon->Elements + Offset;
        Size = 2 + Element[1];
        if (Size > ElementsLength - Offset)
            break;
        if (Size > QCW_MAXIMUM_ELEMENTS - Network->ElementsLength)
            continue;
        RtlCopyMemory(Network->Elements + Network->ElementsLength, Element, Size);
        Network->ElementsLength += Size;
    }
    return TRUE;
}

VOID
QcwAddNetwork(
    _Inout_ PQCW_NETWORKS Networks,
    _In_ const QCW_NETWORK *Network)
{
    PQCW_NETWORK Entry, Weakest = NULL;
    ULONG Index;

    for (Index = 0; Index < Networks->Count; ++Index)
    {
        Entry = &Networks->List[Index];
        if (RtlEqualMemory(Entry->Bssid, Network->Bssid, sizeof(Entry->Bssid)))
        {
            if (QcwIsHidden(Network) && !QcwIsHidden(Entry))
            {
                Entry->Signal = Network->Signal;
                Entry->LastSeen = Network->LastSeen;
            }
            else
            {
                *Entry = *Network;
            }
            return;
        }
        if (!Weakest || Entry->Signal < Weakest->Signal)
            Weakest = Entry;
    }
    if (Networks->Count < QCW_MAXIMUM_NETWORKS)
        Networks->List[Networks->Count++] = *Network;
    else if (Weakest->Signal < Network->Signal)
        *Weakest = *Network;
}

VOID
QcwForgetNetworks(
    _Inout_ PQCW_NETWORKS Networks,
    _In_ ULONG64 SeenBefore)
{
    ULONG Index = 0;

    while (Index < Networks->Count)
    {
        if (Networks->List[Index].LastSeen >= SeenBefore)
            ++Index;
        else if (Index != --Networks->Count)
            Networks->List[Index] = Networks->List[Networks->Count];
    }
}

const QCW_NETWORK *
QcwFindNetwork(
    _In_ const QCW_NETWORKS *Networks,
    _In_reads_bytes_(SsidLength) const UCHAR *Ssid,
    _In_ ULONG SsidLength,
    _In_reads_opt_(6) const UCHAR *Bssid)
{
    const QCW_NETWORK *Entry, *Best = NULL;
    ULONG Index;

    for (Index = 0; Index < Networks->Count; ++Index)
    {
        Entry = &Networks->List[Index];
        if (Entry->SsidLength == SsidLength && RtlEqualMemory(Entry->Ssid, Ssid, SsidLength) &&
            (!Bssid || RtlEqualMemory(Entry->Bssid, Bssid, sizeof(Entry->Bssid))) && (!Best || Entry->Signal > Best->Signal))
        {
            Best = Entry;
        }
    }
    return Best;
}
