/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests of the system
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"

#define QCW_DRIVER_VERSION          0x00010000
#define QCW_NDIS_VERSION            0x061e
/* No maker identifier */
#define QCW_VENDOR_ID               0x00ffffff
#define QCW_KEY_COUNT               DOT11_MAX_NUM_DEFAULT_KEY

static const CHAR QcwDescription[] = "Qualcomm WCN3990 Wi-Fi Adapter";

const NDIS_OID QcwSupportedRequests[] =
{
    OID_GEN_SUPPORTED_LIST,
    OID_GEN_HARDWARE_STATUS,
    OID_GEN_MEDIA_SUPPORTED,
    OID_GEN_MEDIA_IN_USE,
    OID_GEN_PHYSICAL_MEDIUM,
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
    OID_GEN_MAXIMUM_LOOKAHEAD,
    OID_GEN_MAXIMUM_SEND_PACKETS,
    OID_GEN_MAC_OPTIONS,
    OID_GEN_XMIT_OK,
    OID_GEN_RCV_OK,
    OID_GEN_STATISTICS,
    OID_DOT11_DATA_RATE_MAPPING_TABLE,
    OID_DOT11_MPDU_MAX_LENGTH,
    OID_DOT11_CURRENT_OPERATION_MODE,
    OID_DOT11_OPERATION_MODE_CAPABILITY,
    OID_DOT11_CURRENT_PHY_TYPE,
    OID_DOT11_CURRENT_CHANNEL_NUMBER,
    OID_DOT11_SUPPORTED_PHY_TYPES,
    OID_DOT11_CURRENT_PACKET_FILTER,
    OID_DOT11_NIC_POWER_STATE,
    OID_DOT11_HARDWARE_PHY_STATE,
    OID_DOT11_AUTO_CONFIG_ENABLED,
    OID_DOT11_PERMANENT_ADDRESS,
    OID_DOT11_CURRENT_ADDRESS,
    OID_DOT11_MAC_ADDRESS,
    OID_DOT11_SCAN_REQUEST,
    OID_DOT11_ENUM_BSS_LIST,
    OID_DOT11_FLUSH_BSS_LIST,
    OID_DOT11_DESIRED_SSID_LIST,
    OID_DOT11_DESIRED_BSSID_LIST,
    OID_DOT11_DESIRED_BSS_TYPE,
    OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM,
    OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM,
    OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM,
    OID_DOT11_SUPPORTED_UNICAST_ALGORITHM_PAIR,
    OID_DOT11_SUPPORTED_MULTICAST_ALGORITHM_PAIR,
    OID_DOT11_EXTSTA_CAPABILITY,
    OID_DOT11_PRIVACY_EXEMPTION_LIST,
    OID_DOT11_CIPHER_DEFAULT_KEY_ID,
    OID_DOT11_CIPHER_DEFAULT_KEY,
    OID_DOT11_CIPHER_KEY_MAPPING_KEY,
    OID_DOT11_POWER_MGMT_REQUEST,
    OID_DOT11_CONNECT_REQUEST,
    OID_DOT11_DISCONNECT_REQUEST,
    OID_DOT11_RESET_REQUEST,
};
const ULONG QcwSupportedRequestsSize = sizeof(QcwSupportedRequests);

/* In units of 500 kbit/s */
static const DOT11_DATA_RATE_MAPPING_ENTRY QcwRates[] =
{
    { 2, 0, 2 }, { 4, 0, 4 }, { 11, 0, 11 }, { 12, 0, 12 }, { 18, 0, 18 }, { 22, 0, 22 },
    { 24, 0, 24 }, { 36, 0, 36 }, { 48, 0, 48 }, { 72, 0, 72 }, { 96, 0, 96 }, { 108, 0, 108 },
};

static const DOT11_AUTH_CIPHER_PAIR QcwSecurity[] =
{
    { DOT11_AUTH_ALGO_80211_OPEN, DOT11_CIPHER_ALGO_NONE },
    { DOT11_AUTH_ALGO_RSNA_PSK, DOT11_CIPHER_ALGO_CCMP },
};

static const DOT11_PHY_TYPE QcwRadioKinds[] = { dot11_phy_type_hrdsss, dot11_phy_type_ofdm, dot11_phy_type_erp, dot11_phy_type_ht };

VOID
QcwResetSettings(
    _Out_ PQCW_SETTINGS Settings)
{
    RtlZeroMemory(Settings, sizeof(*Settings));
    Settings->AnyBssid = TRUE;
    Settings->Authentication = DOT11_AUTH_ALGO_80211_OPEN;
    Settings->UnicastCipher = Settings->MulticastCipher = DOT11_CIPHER_ALGO_NONE;
    Settings->AutomaticSettings = DOT11_PHY_AUTO_CONFIG_ENABLED_FLAG | DOT11_MAC_AUTO_CONFIG_ENABLED_FLAG;
    Settings->Lookahead = DOT11_MAX_PDU_SIZE;
}

static
NDIS_STATUS
QcwAnswer(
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
QcwAnswerNumber(
    _Inout_ PNDIS_OID_REQUEST Request,
    _In_ ULONG Number)
{
    return QcwAnswer(Request, &Number, sizeof(Number));
}

/* All lists of this interface start with the header, the number of entries here and the number of all entries */
typedef struct _QCW_LIST
{
    NDIS_OBJECT_HEADER Header;
    ULONG Count;
    ULONG TotalCount;
} QCW_LIST;
C_ASSERT(sizeof(QCW_LIST) == FIELD_OFFSET(DOT11_PHY_TYPE_LIST, dot11PhyType));
C_ASSERT(sizeof(QCW_LIST) == FIELD_OFFSET(DOT11_AUTH_CIPHER_PAIR_LIST, AuthCipherPairs));
C_ASSERT(sizeof(QCW_LIST) == FIELD_OFFSET(DOT11_AUTH_ALGORITHM_LIST, AlgorithmIds));
C_ASSERT(sizeof(QCW_LIST) == FIELD_OFFSET(DOT11_CIPHER_ALGORITHM_LIST, AlgorithmIds));
C_ASSERT(sizeof(QCW_LIST) == FIELD_OFFSET(DOT11_SSID_LIST, SSIDs));
C_ASSERT(sizeof(QCW_LIST) == FIELD_OFFSET(DOT11_BSSID_LIST, BSSIDs));
C_ASSERT(sizeof(QCW_LIST) == FIELD_OFFSET(DOT11_PRIVACY_EXEMPTION_LIST, PrivacyExemptionEntries));

static
NDIS_STATUS
QcwAnswerList(
    _Inout_ PNDIS_OID_REQUEST Request,
    _In_ ULONG StructureSize,
    _In_reads_bytes_(Count * EntrySize) const VOID *Entries,
    _In_ ULONG Count,
    _In_ ULONG EntrySize)
{
    ULONG Size = max(sizeof(QCW_LIST) + Count * EntrySize, StructureSize);
    QCW_LIST List = { { NDIS_OBJECT_TYPE_DEFAULT, 1, (USHORT)StructureSize }, Count, Count };
    PUCHAR Buffer = Request->DATA.QUERY_INFORMATION.InformationBuffer;

    if (Request->DATA.QUERY_INFORMATION.InformationBufferLength < Size)
    {
        Request->DATA.QUERY_INFORMATION.BytesNeeded = Size;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }
    RtlZeroMemory(Buffer, Size);
    RtlCopyMemory(Buffer, &List, sizeof(List));
    RtlCopyMemory(Buffer + sizeof(List), Entries, Count * EntrySize);
    Request->DATA.QUERY_INFORMATION.BytesWritten = Size;
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
QcwAnswerStatistics(
    _In_ PQCW_ADAPTER Adapter,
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
        return QcwAnswer(Request, &Statistics.ifHCOutUcastPkts, sizeof(Statistics.ifHCOutUcastPkts));
    if (Request->DATA.QUERY_INFORMATION.Oid == OID_GEN_RCV_OK)
        return QcwAnswer(Request, &Statistics.ifHCInUcastPkts, sizeof(Statistics.ifHCInUcastPkts));
    return QcwAnswer(Request, &Statistics, NDIS_SIZEOF_STATISTICS_INFO_REVISION_1);
}

static
NDIS_STATUS
QcwQuery(
    _In_ PQCW_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    const QCW_SETTINGS *Settings = &Adapter->Settings;

    Request->DATA.QUERY_INFORMATION.BytesWritten = 0;
    Request->DATA.QUERY_INFORMATION.BytesNeeded = 0;
    switch (Request->DATA.QUERY_INFORMATION.Oid)
    {
        case OID_GEN_SUPPORTED_LIST:
            return QcwAnswer(Request, QcwSupportedRequests, sizeof(QcwSupportedRequests));
        case OID_GEN_HARDWARE_STATUS:
            return QcwAnswerNumber(Request, NdisHardwareStatusReady);
        case OID_GEN_MEDIA_SUPPORTED:
        case OID_GEN_MEDIA_IN_USE:
            return QcwAnswerNumber(Request, NdisMediumNative802_11);
        case OID_GEN_PHYSICAL_MEDIUM:
            return QcwAnswerNumber(Request, NdisPhysicalMediumNative802_11);
        case OID_GEN_MAXIMUM_FRAME_SIZE:
            return QcwAnswerNumber(Request, QCW_FRAME_LENGTH);
        case OID_GEN_MAXIMUM_TOTAL_SIZE:
        case OID_GEN_TRANSMIT_BLOCK_SIZE:
        case OID_GEN_RECEIVE_BLOCK_SIZE:
        case OID_GEN_MAXIMUM_LOOKAHEAD:
        case OID_DOT11_MPDU_MAX_LENGTH:
            return QcwAnswerNumber(Request, DOT11_MAX_PDU_SIZE);
        case OID_GEN_VENDOR_ID:
            return QcwAnswerNumber(Request, QCW_VENDOR_ID);
        case OID_GEN_VENDOR_DESCRIPTION:
            return QcwAnswer(Request, QcwDescription, sizeof(QcwDescription));
        case OID_GEN_VENDOR_DRIVER_VERSION:
            return QcwAnswerNumber(Request, QCW_DRIVER_VERSION);
        case OID_GEN_DRIVER_VERSION:
        {
            USHORT Version = QCW_NDIS_VERSION;

            return QcwAnswer(Request, &Version, sizeof(Version));
        }
        case OID_GEN_CURRENT_PACKET_FILTER:
            return QcwAnswerNumber(Request, Settings->PacketFilter);
        case OID_GEN_CURRENT_LOOKAHEAD:
            return QcwAnswerNumber(Request, Settings->Lookahead);
        case OID_GEN_MAXIMUM_SEND_PACKETS:
            return QcwAnswerNumber(Request, 1);
        case OID_GEN_MAC_OPTIONS:
            return QcwAnswerNumber(Request, NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA | NDIS_MAC_OPTION_TRANSFERS_NOT_PEND | NDIS_MAC_OPTION_NO_LOOPBACK);
        case OID_GEN_XMIT_OK:
        case OID_GEN_RCV_OK:
        case OID_GEN_STATISTICS:
            return QcwAnswerStatistics(Adapter, Request);
        case OID_DOT11_DATA_RATE_MAPPING_TABLE:
        {
            DOT11_DATA_RATE_MAPPING_TABLE Table = { { NDIS_OBJECT_TYPE_DEFAULT, DOT11_DATA_RATE_MAPPING_TABLE_REVISION_1, sizeof(Table) } };

            Table.uDataRateMappingLength = RTL_NUMBER_OF(QcwRates);
            RtlCopyMemory(Table.DataRateMappingEntries, QcwRates, sizeof(QcwRates));
            return QcwAnswer(Request, &Table, sizeof(Table));
        }
        case OID_DOT11_CURRENT_OPERATION_MODE:
        {
            DOT11_CURRENT_OPERATION_MODE Mode = { 0, DOT11_OPERATION_MODE_EXTENSIBLE_STATION };

            return QcwAnswer(Request, &Mode, sizeof(Mode));
        }
        case OID_DOT11_OPERATION_MODE_CAPABILITY:
        {
            DOT11_OPERATION_MODE_CAPABILITY Capability = { 0 };

            Capability.uMajorVersion = 2;
            Capability.uNumOfTXBuffers = Capability.uNumOfRXBuffers = 64;
            Capability.uOpModeCapability = DOT11_OPERATION_MODE_EXTENSIBLE_STATION;
            return QcwAnswer(Request, &Capability, sizeof(Capability));
        }
        case OID_DOT11_CURRENT_PHY_TYPE:
            return QcwAnswerNumber(Request, dot11_phy_type_ht);
        case OID_DOT11_CURRENT_CHANNEL_NUMBER:
        {
            ULONG Channel = 0;
            KIRQL Irql;

            KeAcquireSpinLock(&Adapter->Lock, &Irql);
            if (Adapter->Connection == QcwConnectionUp)
                Channel = QcwChannelNumber(Adapter->Device.Link.Network.Frequency);
            KeReleaseSpinLock(&Adapter->Lock, Irql);
            return Channel ? QcwAnswerNumber(Request, Channel) : NDIS_STATUS_INVALID_STATE;
        }
        case OID_DOT11_SUPPORTED_PHY_TYPES:
            return QcwAnswerList(Request, sizeof(DOT11_PHY_TYPE_LIST), QcwRadioKinds, RTL_NUMBER_OF(QcwRadioKinds), sizeof(QcwRadioKinds[0]));
        case OID_DOT11_CURRENT_PACKET_FILTER:
            return QcwAnswerNumber(Request, Settings->FramesFilter);
        case OID_DOT11_NIC_POWER_STATE:
        case OID_DOT11_HARDWARE_PHY_STATE:
            return QcwAnswer(Request, &Adapter->RadioOn, sizeof(Adapter->RadioOn));
        case OID_DOT11_AUTO_CONFIG_ENABLED:
            return QcwAnswerNumber(Request, Settings->AutomaticSettings);
        case OID_DOT11_PERMANENT_ADDRESS:
        case OID_DOT11_CURRENT_ADDRESS:
        case OID_DOT11_MAC_ADDRESS:
            return QcwAnswer(Request, Adapter->Address, sizeof(Adapter->Address));
        case OID_DOT11_DESIRED_SSID_LIST:
            return QcwAnswerList(Request, sizeof(DOT11_SSID_LIST), &Settings->Ssid, 1, sizeof(Settings->Ssid));
        case OID_DOT11_DESIRED_BSSID_LIST:
            return QcwAnswerList(Request, sizeof(DOT11_BSSID_LIST), Settings->Bssid, 1, sizeof(Settings->Bssid));
        case OID_DOT11_DESIRED_BSS_TYPE:
            return QcwAnswerNumber(Request, dot11_BSS_type_infrastructure);
        case OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM:
            return QcwAnswerList(Request, sizeof(DOT11_AUTH_ALGORITHM_LIST), &Settings->Authentication, 1, sizeof(ULONG));
        case OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM:
            return QcwAnswerList(Request, sizeof(DOT11_CIPHER_ALGORITHM_LIST), &Settings->UnicastCipher, 1, sizeof(ULONG));
        case OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM:
            return QcwAnswerList(Request, sizeof(DOT11_CIPHER_ALGORITHM_LIST), &Settings->MulticastCipher, 1, sizeof(ULONG));
        case OID_DOT11_SUPPORTED_UNICAST_ALGORITHM_PAIR:
        case OID_DOT11_SUPPORTED_MULTICAST_ALGORITHM_PAIR:
            return QcwAnswerList(Request, sizeof(DOT11_AUTH_CIPHER_PAIR_LIST), QcwSecurity, RTL_NUMBER_OF(QcwSecurity), sizeof(QcwSecurity[0]));
        case OID_DOT11_EXTSTA_CAPABILITY:
        {
            DOT11_EXTSTA_CAPABILITY Capability = { { NDIS_OBJECT_TYPE_DEFAULT, DOT11_EXTSTA_CAPABILITY_REVISION_1, sizeof(Capability) } };

            Capability.uScanSSIDListSize = 1;
            Capability.uDesiredBSSIDListSize = 1;
            Capability.uDesiredSSIDListSize = 1;
            Capability.uPrivacyExemptionListSize = 1;
            Capability.uKeyMappingTableSize = 1;
            Capability.uDefaultKeyTableSize = QCW_KEY_COUNT;
            return QcwAnswer(Request, &Capability, sizeof(Capability));
        }
        case OID_DOT11_CIPHER_DEFAULT_KEY_ID:
            return QcwAnswerNumber(Request, Settings->DefaultKey);
    }
    return NDIS_STATUS_NOT_SUPPORTED;
}

/* The only entry of a list, or NULL */
static
const VOID *
QcwListEntry(
    _In_ PNDIS_OID_REQUEST Request,
    _In_ ULONG EntrySize)
{
    const QCW_LIST *List = Request->DATA.SET_INFORMATION.InformationBuffer;

    if (Request->DATA.SET_INFORMATION.InformationBufferLength < sizeof(*List) + EntrySize || List->Header.Type != NDIS_OBJECT_TYPE_DEFAULT || List->Count != 1)
        return NULL;
    return List + 1;
}

/* Returns FALSE for what the driver cannot do */
static
BOOLEAN
QcwSetNumber(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ NDIS_OID Oid,
    _In_ ULONG Number)
{
    PQCW_SETTINGS Settings = &Adapter->Settings;
    NTSTATUS Status;
    KIRQL Irql;

    switch (Oid)
    {
        case OID_GEN_CURRENT_PACKET_FILTER:
            Settings->PacketFilter = Number;
            return !(Number & ~(NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST | NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_BROADCAST));
        case OID_DOT11_CURRENT_PACKET_FILTER:
            Settings->FramesFilter = Number;
            return !(Number & ~(DOT11_PACKET_TYPE_DIRECTED_DATA | DOT11_PACKET_TYPE_MULTICAST_DATA | DOT11_PACKET_TYPE_BROADCAST_DATA |
                                DOT11_PACKET_TYPE_ALL_MULTICAST_DATA));
        case OID_GEN_CURRENT_LOOKAHEAD:
            Settings->Lookahead = Number;
            return Number <= DOT11_MAX_PDU_SIZE;
        case OID_DOT11_AUTO_CONFIG_ENABLED:
            Settings->AutomaticSettings = Number;
            return !(Number & ~(DOT11_PHY_AUTO_CONFIG_ENABLED_FLAG | DOT11_MAC_AUTO_CONFIG_ENABLED_FLAG));
        case OID_DOT11_DESIRED_BSS_TYPE:
            return Number == dot11_BSS_type_infrastructure;
        case OID_DOT11_CIPHER_DEFAULT_KEY_ID:
            Settings->DefaultKey = Number;
            return Number < QCW_KEY_COUNT;
        /* TODO: the levels of power saving only differ in how long the radio may miss frames; the firmware wakes for each beacon that announces some */
        case OID_DOT11_POWER_MGMT_REQUEST:
            if (Number != DOT11_POWER_SAVING_NO_POWER_SAVING && Number != DOT11_POWER_SAVING_FAST_PSP &&
                Number != DOT11_POWER_SAVING_MAX_PSP && Number != DOT11_POWER_SAVING_MAXIMUM_LEVEL)
            {
                return FALSE;
            }
            KeAcquireSpinLock(&Adapter->Lock, &Irql);
            Status = QcwSetPowerSaving(&Adapter->Device, Number != DOT11_POWER_SAVING_NO_POWER_SAVING);
            KeReleaseSpinLock(&Adapter->Lock, Irql);
            return NT_SUCCESS(Status);
    }
    return FALSE;
}

static
NDIS_STATUS
QcwSetList(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request)
{
    static const UCHAR Broadcast[QCW_ADDRESS_LENGTH] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    NDIS_OID Oid = Request->DATA.SET_INFORMATION.Oid;
    PQCW_SETTINGS Settings = &Adapter->Settings;
    const DOT11_SSID *Ssid;
    const VOID *Entry;
    ULONG Number;

    Entry = QcwListEntry(Request, Oid == OID_DOT11_DESIRED_SSID_LIST ? sizeof(*Ssid) : Oid == OID_DOT11_DESIRED_BSSID_LIST ? QCW_ADDRESS_LENGTH : sizeof(ULONG));
    if (!Entry)
        return NDIS_STATUS_INVALID_DATA;
    if (Oid == OID_DOT11_DESIRED_SSID_LIST)
    {
        Ssid = Entry;
        if (Ssid->uSSIDLength > sizeof(Ssid->ucSSID))
            return NDIS_STATUS_INVALID_DATA;
        Settings->Ssid = *Ssid;
        return NDIS_STATUS_SUCCESS;
    }
    if (Oid == OID_DOT11_DESIRED_BSSID_LIST)
    {
        RtlCopyMemory(Settings->Bssid, Entry, QCW_ADDRESS_LENGTH);
        Settings->AnyBssid = RtlEqualMemory(Entry, Broadcast, QCW_ADDRESS_LENGTH);
        return NDIS_STATUS_SUCCESS;
    }

    Number = *(const ULONG *)Entry;
    if (Oid == OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM)
    {
        if (Number != DOT11_AUTH_ALGO_80211_OPEN && Number != DOT11_AUTH_ALGO_RSNA_PSK)
            return NDIS_STATUS_NOT_SUPPORTED;
        Settings->Authentication = Number;
        return NDIS_STATUS_SUCCESS;
    }
    if (Number != DOT11_CIPHER_ALGO_NONE && Number != DOT11_CIPHER_ALGO_CCMP)
        return NDIS_STATUS_NOT_SUPPORTED;
    if (Oid == OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM)
        Settings->UnicastCipher = Number;
    else
        Settings->MulticastCipher = Number;
    return NDIS_STATUS_SUCCESS;
}

/* The keys go away together with the link, so that there is nothing to do to delete one */
static
NDIS_STATUS
QcwSetDefaultKey(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request)
{
    const ULONG HeaderSize = FIELD_OFFSET(DOT11_CIPHER_DEFAULT_KEY_VALUE, ucKey);
    const DOT11_CIPHER_DEFAULT_KEY_VALUE *Key = Request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength;

    if (Length < HeaderSize)
        return NDIS_STATUS_INVALID_LENGTH;
    if (Key->Header.Type != NDIS_OBJECT_TYPE_DEFAULT || Key->uKeyIndex >= QCW_KEY_COUNT || (!Key->bDelete && Key->usKeyLength > Length - HeaderSize))
        return NDIS_STATUS_INVALID_DATA;
    /* The system also stores its passphrase this way, for radios that do the handshake */
    if (Key->bDelete || Key->AlgorithmId == DOT11_CIPHER_ALGO_NONE)
        return NDIS_STATUS_SUCCESS;
    if (Key->AlgorithmId != DOT11_CIPHER_ALGO_CCMP)
        return NDIS_STATUS_NOT_SUPPORTED;
    return QcwInstallKey(Adapter, TRUE, Key->uKeyIndex, Key->ucKey, Key->usKeyLength);
}

static
NDIS_STATUS
QcwSetPairwiseKeys(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request)
{
    const ULONG HeaderSize = FIELD_OFFSET(DOT11_CIPHER_KEY_MAPPING_KEY_VALUE, ucKey);
    const DOT11_BYTE_ARRAY *Array = Request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength, Offset;
    DOT11_CIPHER_KEY_MAPPING_KEY_VALUE Key;
    NDIS_STATUS Status;

    if (Length < FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer))
        return NDIS_STATUS_INVALID_LENGTH;
    if (Array->Header.Type != NDIS_OBJECT_TYPE_DEFAULT || Array->uNumOfBytes > Length - FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer))
        return NDIS_STATUS_INVALID_DATA;
    for (Offset = 0; Offset < Array->uNumOfBytes; Offset += HeaderSize + Key.usKeyLength)
    {
        if (Array->uNumOfBytes - Offset < HeaderSize)
            return NDIS_STATUS_INVALID_DATA;
        RtlCopyMemory(&Key, Array->ucBuffer + Offset, HeaderSize);
        if (Key.usKeyLength > Array->uNumOfBytes - Offset - HeaderSize)
            return NDIS_STATUS_INVALID_DATA;
        if (Key.bDelete)
            continue;
        if (Key.AlgorithmId != DOT11_CIPHER_ALGO_CCMP)
            return NDIS_STATUS_NOT_SUPPORTED;
        Status = QcwInstallKey(Adapter, FALSE, 0, Array->ucBuffer + Offset + HeaderSize, Key.usKeyLength);
        if (Status != NDIS_STATUS_SUCCESS)
            return Status;
    }
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
QcwSet(
    _Inout_ PQCW_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    PVOID Buffer = Request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG Length = Request->DATA.SET_INFORMATION.InformationBufferLength;
    KIRQL Irql;

    Request->DATA.SET_INFORMATION.BytesRead = Length;
    Request->DATA.SET_INFORMATION.BytesNeeded = 0;
    switch (Request->DATA.SET_INFORMATION.Oid)
    {
        /* TODO: ask for one hidden network by its name, and look only at the channels in the request */
        case OID_DOT11_SCAN_REQUEST:
            return QcwRequestScan(Adapter);

        case OID_DOT11_FLUSH_BSS_LIST:
            KeAcquireSpinLock(&Adapter->Lock, &Irql);
            Adapter->Networks.Count = 0;
            KeReleaseSpinLock(&Adapter->Lock, Irql);
            return NDIS_STATUS_SUCCESS;

        case OID_DOT11_CURRENT_OPERATION_MODE:
            if (Length < sizeof(DOT11_CURRENT_OPERATION_MODE))
                return NDIS_STATUS_INVALID_LENGTH;
            return ((PDOT11_CURRENT_OPERATION_MODE)Buffer)->uCurrentOpMode == DOT11_OPERATION_MODE_EXTENSIBLE_STATION ? NDIS_STATUS_SUCCESS :
                                                                                                                    NDIS_STATUS_NOT_SUPPORTED;
        case OID_DOT11_NIC_POWER_STATE:
            if (Length < sizeof(BOOLEAN))
                return NDIS_STATUS_INVALID_LENGTH;
            Adapter->RadioOn = *(PBOOLEAN)Buffer != 0;
            if (!Adapter->RadioOn)
                QcwDisconnectNetwork(Adapter, DOT11_ASSOC_STATUS_RADIO_OFF);
            return NDIS_STATUS_SUCCESS;

        case OID_DOT11_DESIRED_SSID_LIST:
        case OID_DOT11_DESIRED_BSSID_LIST:
        case OID_DOT11_ENABLED_AUTHENTICATION_ALGORITHM:
        case OID_DOT11_ENABLED_UNICAST_CIPHER_ALGORITHM:
        case OID_DOT11_ENABLED_MULTICAST_CIPHER_ALGORITHM:
            return QcwSetList(Adapter, Request);

        case OID_DOT11_CONNECT_REQUEST:
            return QcwConnectNetwork(Adapter);

        case OID_DOT11_DISCONNECT_REQUEST:
            return QcwDisconnectNetwork(Adapter, DOT11_ASSOC_STATUS_DISASSOCIATED_BY_OS);

        case OID_DOT11_CIPHER_DEFAULT_KEY:
            return QcwSetDefaultKey(Adapter, Request);

        case OID_DOT11_CIPHER_KEY_MAPPING_KEY:
            return QcwSetPairwiseKeys(Adapter, Request);

        /* The driver itself lets frames of the handshake pass without a key, and nothing else */
        case OID_DOT11_PRIVACY_EXEMPTION_LIST:
            return Length < sizeof(QCW_LIST) ? NDIS_STATUS_INVALID_LENGTH : NDIS_STATUS_SUCCESS;

        case OID_GEN_CURRENT_PACKET_FILTER:
        case OID_GEN_CURRENT_LOOKAHEAD:
        case OID_DOT11_CURRENT_PACKET_FILTER:
        case OID_DOT11_AUTO_CONFIG_ENABLED:
        case OID_DOT11_DESIRED_BSS_TYPE:
        case OID_DOT11_CIPHER_DEFAULT_KEY_ID:
        case OID_DOT11_POWER_MGMT_REQUEST:
            if (Length < sizeof(ULONG))
                return NDIS_STATUS_INVALID_LENGTH;
            return QcwSetNumber(Adapter, Request->DATA.SET_INFORMATION.Oid, *(PULONG)Buffer) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_NOT_SUPPORTED;
    }
    return NDIS_STATUS_NOT_SUPPORTED;
}

/* 100 at -50 dBm and 0 at -100 dBm */
static
ULONG
QcwLinkQuality(
    _In_ LONG Signal)
{
    return Signal >= -50 ? 100 : Signal <= -100 ? 0 : 2 * (Signal + 100);
}

static
NDIS_STATUS
QcwListNetworks(
    _In_ PQCW_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    const ULONG HeaderSize = FIELD_OFFSET(DOT11_BYTE_ARRAY, ucBuffer), EntrySize = FIELD_OFFSET(DOT11_BSS_ENTRY, ucBuffer);
    PDOT11_BYTE_ARRAY Array = Request->DATA.METHOD_INFORMATION.InformationBuffer;
    const QCW_NETWORK *Network;
    PDOT11_BSS_ENTRY Entry;
    ULONG Index, Size = 0;
    PUCHAR Position;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    for (Index = 0; Index < Adapter->Networks.Count; ++Index)
        Size += EntrySize + Adapter->Networks.List[Index].ElementsLength;
    if (Request->DATA.METHOD_INFORMATION.OutputBufferLength < HeaderSize + Size)
    {
        KeReleaseSpinLock(&Adapter->Lock, Irql);
        Request->DATA.METHOD_INFORMATION.BytesNeeded = HeaderSize + Size;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }
    RtlZeroMemory(Array, HeaderSize + Size);
    Array->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Array->Header.Revision = DOT11_BSS_ENTRY_BYTE_ARRAY_REVISION_1;
    Array->Header.Size = sizeof(*Array);
    Array->uNumOfBytes = Array->uTotalNumOfBytes = Size;
    Position = Array->ucBuffer;
    for (Index = 0; Index < Adapter->Networks.Count; ++Index)
    {
        Network = &Adapter->Networks.List[Index];
        Entry = (PDOT11_BSS_ENTRY)Position;
        Entry->PhySpecificInfo.uChCenterFrequency = Network->Frequency;
        RtlCopyMemory(Entry->dot11BSSID, Network->Bssid, QCW_ADDRESS_LENGTH);
        Entry->dot11BSSType = (Network->Capability & DOT11_CAPABILITY_INFO_IBSS) ? dot11_BSS_type_independent : dot11_BSS_type_infrastructure;
        Entry->lRSSI = Network->Signal;
        Entry->uLinkQuality = QcwLinkQuality(Network->Signal);
        Entry->bInRegDomain = TRUE;
        Entry->usBeaconPeriod = Network->BeaconPeriod;
        Entry->ullTimestamp = Network->Timestamp;
        Entry->ullHostTimestamp = Network->LastSeen;
        Entry->usCapabilityInformation = Network->Capability;
        Entry->uBufferLength = Network->ElementsLength;
        RtlCopyMemory(Entry->ucBuffer, Network->Elements, Network->ElementsLength);
        Position += EntrySize + Network->ElementsLength;
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    Request->DATA.METHOD_INFORMATION.BytesWritten = HeaderSize + Size;
    return NDIS_STATUS_SUCCESS;
}

static
NDIS_STATUS
QcwReset(
    _Inout_ PQCW_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    PDOT11_RESET_REQUEST Reset = Request->DATA.METHOD_INFORMATION.InformationBuffer;
    PDOT11_STATUS_INDICATION Confirm = Request->DATA.METHOD_INFORMATION.InformationBuffer;

    if (Request->DATA.METHOD_INFORMATION.InputBufferLength < sizeof(*Reset) || Request->DATA.METHOD_INFORMATION.OutputBufferLength < sizeof(*Confirm))
    {
        Request->DATA.METHOD_INFORMATION.BytesNeeded = max(sizeof(*Reset), sizeof(*Confirm));
        return NDIS_STATUS_INVALID_LENGTH;
    }
    if (!RtlEqualMemory(Reset->dot11MacAddress, Adapter->Address, QCW_ADDRESS_LENGTH))
        return NDIS_STATUS_NOT_SUPPORTED;
    QcwDisconnectNetwork(Adapter, DOT11_ASSOC_STATUS_DISASSOCIATED_BY_RESET);
    if (Reset->bSetDefaultMIB)
        QcwResetSettings(&Adapter->Settings);
    Confirm->uStatusType = DOT11_STATUS_RESET_CONFIRM;
    Confirm->ndisStatus = NDIS_STATUS_SUCCESS;
    Request->DATA.METHOD_INFORMATION.BytesWritten = sizeof(*Confirm);
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS
NTAPI
QcwRequest(
    _In_ NDIS_HANDLE Context,
    _In_ PNDIS_OID_REQUEST Request)
{
    switch (Request->RequestType)
    {
        case NdisRequestQueryInformation:
        case NdisRequestQueryStatistics:
            return QcwQuery(Context, Request);

        case NdisRequestSetInformation:
            return QcwSet(Context, Request);

        case NdisRequestMethod:
            Request->DATA.METHOD_INFORMATION.BytesWritten = 0;
            Request->DATA.METHOD_INFORMATION.BytesNeeded = 0;
            Request->DATA.METHOD_INFORMATION.BytesRead = Request->DATA.METHOD_INFORMATION.InputBufferLength;
            if (Request->DATA.METHOD_INFORMATION.Oid == OID_DOT11_ENUM_BSS_LIST)
                return QcwListNetworks(Context, Request);
            if (Request->DATA.METHOD_INFORMATION.Oid == OID_DOT11_RESET_REQUEST)
                return QcwReset(Context, Request);
            break;

        default:
            break;
    }
    return NDIS_STATUS_NOT_SUPPORTED;
}
