/*
 * PROJECT:     LiberNT Qualcomm Cellular Network Adapter Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Answers the questions of NDIS
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcell.h"

static const CHAR QcnDescription[] = "Qualcomm Cellular Network Adapter";

const NDIS_OID QcnSupportedRequests[] =
{
    OID_GEN_SUPPORTED_LIST,
    OID_GEN_HARDWARE_STATUS,
    OID_GEN_MEDIA_SUPPORTED,
    OID_GEN_MEDIA_IN_USE,
    OID_GEN_PHYSICAL_MEDIUM,
    OID_GEN_MAXIMUM_LOOKAHEAD,
    OID_GEN_MAXIMUM_FRAME_SIZE,
    OID_GEN_MAXIMUM_TOTAL_SIZE,
    OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_RECEIVE_BLOCK_SIZE,
    OID_GEN_VENDOR_ID,
    OID_GEN_VENDOR_DESCRIPTION,
    OID_GEN_VENDOR_DRIVER_VERSION,
    OID_GEN_DRIVER_VERSION,
    OID_GEN_CURRENT_PACKET_FILTER,
    OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_MAC_OPTIONS,
    OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_XMIT_OK,
    OID_GEN_RCV_OK,
    OID_GEN_STATISTICS,
    OID_802_3_PERMANENT_ADDRESS,
    OID_802_3_CURRENT_ADDRESS,
    OID_802_3_MULTICAST_LIST,
    OID_802_3_MAXIMUM_LIST_SIZE,
    OID_WWAN_DRIVER_CAPS,
    OID_WWAN_DEVICE_CAPS,
    OID_WWAN_READY_INFO,
    OID_WWAN_RADIO_STATE,
    OID_WWAN_PIN,
    OID_WWAN_HOME_PROVIDER,
    OID_WWAN_REGISTER_STATE,
    OID_WWAN_PACKET_SERVICE,
    OID_WWAN_SIGNAL_STATE,
    OID_WWAN_CONNECT,
};
const ULONG QcnSupportedRequestsSize = sizeof(QcnSupportedRequests);

static
NDIS_STATUS
QcnAnswer(
    _Inout_ PNDIS_OID_REQUEST Request,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size)
{
    if (Request->DATA.QUERY_INFORMATION.InformationBufferLength < Size)
    {
        Request->DATA.QUERY_INFORMATION.BytesNeeded = Size;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }
    RtlCopyMemory(Request->DATA.QUERY_INFORMATION.InformationBuffer, Data, Size);
    Request->DATA.QUERY_INFORMATION.BytesWritten = Size;
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
QcnAnswerNumber(
    _Inout_ PNDIS_OID_REQUEST Request,
    _In_ ULONG Number)
{
    return QcnAnswer(Request, &Number, sizeof(Number));
}

static
NDIS_STATUS
QcnAnswerStatistics(
    _In_ PQCN_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    NDIS_STATISTICS_INFO Statistics = { { NDIS_OBJECT_TYPE_DEFAULT, NDIS_STATISTICS_INFO_REVISION_1, NDIS_SIZEOF_STATISTICS_INFO_REVISION_1 } };
    KIRQL Irql;

    Statistics.SupportedStatistics = NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_RCV | NDIS_STATISTICS_FLAGS_VALID_DIRECTED_FRAMES_XMIT |
                                     NDIS_STATISTICS_FLAGS_VALID_BYTES_RCV | NDIS_STATISTICS_FLAGS_VALID_BYTES_XMIT |
                                     NDIS_STATISTICS_FLAGS_VALID_RCV_ERROR | NDIS_STATISTICS_FLAGS_VALID_XMIT_ERROR;
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Statistics.ifHCInUcastPkts = Adapter->ReceivedFrames;
    Statistics.ifHCInOctets = Adapter->ReceivedBytes;
    Statistics.ifInErrors = Adapter->ReceiveErrors;
    Statistics.ifHCOutUcastPkts = Adapter->SentFrames;
    Statistics.ifHCOutOctets = Adapter->SentBytes;
    Statistics.ifOutErrors = Adapter->SendErrors;
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    if (Request->DATA.QUERY_INFORMATION.Oid == OID_GEN_XMIT_OK)
        return QcnAnswer(Request, &Statistics.ifHCOutUcastPkts, sizeof(Statistics.ifHCOutUcastPkts));
    if (Request->DATA.QUERY_INFORMATION.Oid == OID_GEN_RCV_OK)
        return QcnAnswer(Request, &Statistics.ifHCInUcastPkts, sizeof(Statistics.ifHCInUcastPkts));
    return QcnAnswer(Request, &Statistics, NDIS_SIZEOF_STATISTICS_INFO_REVISION_1);
}

static
NDIS_STATUS
QcnQuery(
    _In_ PQCN_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    Request->DATA.QUERY_INFORMATION.BytesWritten = 0;
    Request->DATA.QUERY_INFORMATION.BytesNeeded = 0;
    switch (Request->DATA.QUERY_INFORMATION.Oid)
    {
        case OID_GEN_SUPPORTED_LIST:
            return QcnAnswer(Request, QcnSupportedRequests, sizeof(QcnSupportedRequests));
        case OID_GEN_HARDWARE_STATUS:
            return QcnAnswerNumber(Request, NdisHardwareStatusReady);
        case OID_GEN_MEDIA_SUPPORTED:
        case OID_GEN_MEDIA_IN_USE:
            return QcnAnswerNumber(Request, NdisMedium802_3);
        case OID_GEN_PHYSICAL_MEDIUM:
            return QcnAnswerNumber(Request, NdisPhysicalMediumWirelessWan);
        case OID_GEN_MAXIMUM_FRAME_SIZE:
            return QcnAnswerNumber(Request, QCN_PACKET_LENGTH);
        case OID_GEN_MAXIMUM_LOOKAHEAD:
        case OID_GEN_MAXIMUM_TOTAL_SIZE:
        case OID_GEN_TRANSMIT_BLOCK_SIZE:
        case OID_GEN_RECEIVE_BLOCK_SIZE:
            return QcnAnswerNumber(Request, QCN_LOOKAHEAD);
        case OID_GEN_VENDOR_ID:
            return QcnAnswerNumber(Request, QCN_VENDOR_ID);
        case OID_GEN_VENDOR_DESCRIPTION:
            return QcnAnswer(Request, QcnDescription, sizeof(QcnDescription));
        case OID_GEN_VENDOR_DRIVER_VERSION:
            return QcnAnswerNumber(Request, QCN_DRIVER_VERSION);
        case OID_GEN_DRIVER_VERSION:
        {
            USHORT Version = QCN_NDIS_VERSION;

            return QcnAnswer(Request, &Version, sizeof(Version));
        }
        case OID_GEN_CURRENT_PACKET_FILTER:
            return QcnAnswerNumber(Request, Adapter->PacketFilter);
        case OID_GEN_CURRENT_LOOKAHEAD:
            return QcnAnswerNumber(Request, Adapter->Lookahead);
        case OID_GEN_MAC_OPTIONS:
            return QcnAnswerNumber(Request, NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK);
        case OID_GEN_MAXIMUM_SEND_PACKETS:
        case OID_802_3_MAXIMUM_LIST_SIZE:
            return QcnAnswerNumber(Request, 32);
        case OID_GEN_XMIT_OK:
        case OID_GEN_RCV_OK:
        case OID_GEN_STATISTICS:
            return QcnAnswerStatistics(Adapter, Request);
        case OID_802_3_PERMANENT_ADDRESS:
        case OID_802_3_CURRENT_ADDRESS:
            return QcnAnswer(Request, Adapter->Lease.Station, sizeof(Adapter->Lease.Station));
        case OID_802_3_MULTICAST_LIST:
            return NDIS_STATUS_SUCCESS;
        case OID_WWAN_DRIVER_CAPS:
        {
            NDIS_WWAN_DRIVER_CAPS Caps =
            {
                { NDIS_OBJECT_TYPE_DEFAULT, NDIS_WWAN_DRIVER_CAPS_REVISION_1, sizeof(Caps) },
                { WWAN_MAJOR_VERSION_2, WWAN_MINOR_VERSION_0, WWAN_DRIVER_CAPS_NONE }
            };

            return QcnAnswer(Request, &Caps, sizeof(Caps));
        }
    }
    return QcnQueryBroadband(Adapter, Request);
}

static
NDIS_STATUS
QcnSet(
    _Inout_ PQCN_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    const VOID *Buffer = Request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength;

    Request->DATA.SET_INFORMATION.BytesRead = 0;
    Request->DATA.SET_INFORMATION.BytesNeeded = 0;
    switch (Request->DATA.SET_INFORMATION.Oid)
    {
        case OID_GEN_CURRENT_PACKET_FILTER:
        case OID_GEN_CURRENT_LOOKAHEAD:
            if (Length < sizeof(ULONG))
            {
                Request->DATA.SET_INFORMATION.BytesNeeded = sizeof(ULONG);
                return NDIS_STATUS_INVALID_LENGTH;
            }
            if (Request->DATA.SET_INFORMATION.Oid == OID_GEN_CURRENT_PACKET_FILTER)
                RtlCopyMemory(&Adapter->PacketFilter, Buffer, sizeof(ULONG));
            else
                RtlCopyMemory(&Adapter->Lookahead, Buffer, sizeof(ULONG));
            Request->DATA.SET_INFORMATION.BytesRead = sizeof(ULONG);
            return NDIS_STATUS_SUCCESS;

        case OID_802_3_MULTICAST_LIST:
            if (Length % QCN_ADDRESS_LENGTH)
                return NDIS_STATUS_INVALID_LENGTH;
            /* The cellular network has no groups */
            Request->DATA.SET_INFORMATION.BytesRead = Length;
            return NDIS_STATUS_SUCCESS;
    }
    return QcnSetBroadband(Adapter, Request);
}

NDIS_STATUS
NTAPI
QcnRequest(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_OID_REQUEST Request)
{
    switch (Request->RequestType)
    {
        case NdisRequestQueryInformation:
        case NdisRequestQueryStatistics:
            return QcnQuery(Context, Request);
        case NdisRequestSetInformation:
            return QcnSet(Context, Request);
        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
}
