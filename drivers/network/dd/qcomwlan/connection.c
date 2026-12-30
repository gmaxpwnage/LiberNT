/*
 * PROJECT:     LiberNT Qualcomm Integrated Wi-Fi Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Connects to the network that the system wants, and reports how it went
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomwlan.h"

/* For a scan that still runs and one of our own */
#define QCW_CONNECT_TIME            (30 * QCW_SECOND)

typedef struct _QCW_JOIN_REPORT
{
    DOT11_ASSOCIATION_COMPLETION_PARAMETERS Parameters;
    UCHAR Data[QCW_MAXIMUM_JOIN_FRAME + QCW_MAXIMUM_ELEMENTS];
} QCW_JOIN_REPORT, *PQCW_JOIN_REPORT;

/* Version 1, CCMP for groups and for this station, a preshared key, no capabilities */
static const UCHAR QcwSecurityElement[] =
{
    48, 20, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 2, 0, 0
};
C_ASSERT(sizeof(QcwSecurityElement) <= QCW_MAXIMUM_SECURITY);

VOID
QcwIndicate(
    _In_ PQCW_ADAPTER Adapter,
    _In_ NDIS_STATUS Status,
    _In_reads_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    NDIS_STATUS_INDICATION Indication = { { NDIS_OBJECT_TYPE_STATUS_INDICATION, NDIS_STATUS_INDICATION_REVISION_1, sizeof(Indication) } };

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    Indication.SourceHandle = Adapter->Handle;
    Indication.StatusCode = Status;
    Indication.StatusBuffer = Buffer;
    Indication.StatusBufferSize = Size;
    NdisMIndicateStatusEx(Adapter->Handle, &Indication);
}

static
VOID
QcwIndicateLink(
    _In_ PQCW_ADAPTER Adapter,
    _In_ ULONG64 Speed)
{
    NDIS_LINK_STATE State = { { NDIS_OBJECT_TYPE_DEFAULT, NDIS_LINK_STATE_REVISION_1, sizeof(State) } };

    State.MediaConnectState = Speed ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    State.MediaDuplexState = MediaDuplexStateFull;
    State.XmitLinkSpeed = State.RcvLinkSpeed = Speed ? Speed : NDIS_LINK_SPEED_UNKNOWN;
    QcwIndicate(Adapter, NDIS_STATUS_LINK_STATE, &State, sizeof(State));
}

static
VOID
QcwIndicateConnection(
    _In_ PQCW_ADAPTER Adapter,
    _In_ DOT11_ASSOC_STATUS Status)
{
    DOT11_CONNECTION_COMPLETION_PARAMETERS Parameters =
    {
        { NDIS_OBJECT_TYPE_DEFAULT, DOT11_CONNECTION_COMPLETION_PARAMETERS_REVISION_1, sizeof(Parameters) }, Status
    };

    QcwIndicate(Adapter, NDIS_STATUS_DOT11_CONNECTION_COMPLETION, &Parameters, sizeof(Parameters));
}

static
VOID
QcwIndicateFailure(
    _In_ PQCW_ADAPTER Adapter,
    _In_reads_(6) const UCHAR *Bssid,
    _In_ DOT11_ASSOC_STATUS Status)
{
    DOT11_ASSOCIATION_COMPLETION_PARAMETERS Parameters =
    {
        { NDIS_OBJECT_TYPE_DEFAULT, DOT11_ASSOCIATION_COMPLETION_PARAMETERS_REVISION_1, sizeof(Parameters) }
    };

    RtlCopyMemory(Parameters.MacAddr, Bssid, sizeof(Parameters.MacAddr));
    Parameters.uStatus = Status;
    QcwIndicate(Adapter, NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION, &Parameters, sizeof(Parameters));
    QcwIndicateConnection(Adapter, DOT11_CONNECTION_STATUS_FAILURE);
}

static
VOID
QcwIndicateLoss(
    _In_ PQCW_ADAPTER Adapter,
    _In_reads_(6) const UCHAR *Bssid,
    _In_ DOT11_ASSOC_STATUS Reason)
{
    DOT11_DISASSOCIATION_PARAMETERS Parameters = { { NDIS_OBJECT_TYPE_DEFAULT, DOT11_DISASSOCIATION_PARAMETERS_REVISION_1, sizeof(Parameters) } };

    RtlCopyMemory(Parameters.MacAddr, Bssid, sizeof(Parameters.MacAddr));
    Parameters.uReason = Reason;
    QcwIndicate(Adapter, NDIS_STATUS_DOT11_DISASSOCIATION, &Parameters, sizeof(Parameters));
    QcwIndicateLink(Adapter, 0);
}

/* The radio code calls this with the lock held */
VOID
QcwLinkChanged(
    _Inout_ PQCW_DEVICE Device,
    _In_ QCW_LINK_RESULT Result,
    _In_ USHORT Code)
{
    PQCW_ADAPTER Adapter = Device->Owner;

    if (Result == QcwLinkJoined && Adapter->Connection == QcwConnectionJoining)
    {
        Adapter->Joined = TRUE;
    }
    else if (Result != QcwLinkJoined && Result != QcwLinkLeft && Adapter->Connection >= QcwConnectionJoining && !Adapter->Lost)
    {
        Adapter->Lost = TRUE;
        Adapter->LostResult = Result;
        Adapter->LostCode = Code;
    }
    /* A connection can also wait for the end of the last one */
    QcwQueueWork(Adapter, QCW_WORK_CONNECTION);
}

static
DOT11_ASSOC_STATUS
QcwLostStatus(
    _In_ PQCW_ADAPTER Adapter,
    _In_ BOOLEAN WasConnected)
{
    switch (Adapter->LostResult)
    {
        case QcwLinkRefused:
            return DOT11_ASSOC_STATUS_ASSOCIATION_RESPONSE | Adapter->LostCode;
        case QcwLinkDropped:
            return (WasConnected ? DOT11_ASSOC_STATUS_PEER_DEAUTHENTICATED : DOT11_ASSOC_STATUS_ASSOCIATION_RESPONSE) | Adapter->LostCode;
        case QcwLinkNoAnswer:
            return DOT11_ASSOC_STATUS_UNREACHABLE;
        default:
            return DOT11_ASSOC_STATUS_FAILURE;
    }
}

static
VOID
QcwReportJoined(
    _Inout_ PQCW_ADAPTER Adapter)
{
    PQCW_LINK Link = &Adapter->Device.Link;
    PQCW_JOIN_REPORT Report;
    ULONG RequestLength;
    ULONG64 Speed;
    ULONG Width;
    BOOLEAN Up;
    KIRQL Irql;

    Report = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Report), QCW_TAG);
    if (!Report)
    {
        KeAcquireSpinLock(&Adapter->Lock, &Irql);
        QcwLeave(&Adapter->Device);
        QcwLinkChanged(&Adapter->Device, QcwLinkBroken, 0);
        KeReleaseSpinLock(&Adapter->Lock, Irql);
        return;
    }
    RtlZeroMemory(Report, sizeof(*Report));
    Report->Parameters.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Report->Parameters.Header.Revision = DOT11_ASSOCIATION_COMPLETION_PARAMETERS_REVISION_1;
    Report->Parameters.Header.Size = sizeof(Report->Parameters);
    Report->Parameters.DSInfo = DOT11_DS_UNKNOWN;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    /* A failure of the radio erases the link */
    Up = Link->State == QcwLinkUp;
    if (Up)
    {
        Adapter->Connection = QcwConnectionUp;
        RtlCopyMemory(Report->Parameters.MacAddr, Link->Network.Bssid, sizeof(Link->Network.Bssid));
        Report->Parameters.AuthAlgo = Adapter->Settings.Authentication;
        Report->Parameters.UnicastCipher = Adapter->Settings.UnicastCipher;
        Report->Parameters.MulticastCipher = Adapter->Settings.MulticastCipher;
        Report->Parameters.bPortAuthorized = !Link->SecurityLength;
        RequestLength = Link->RequestLength - sizeof(QCW_FRAME);
        Report->Parameters.uAssocReqOffset = FIELD_OFFSET(QCW_JOIN_REPORT, Data);
        Report->Parameters.uAssocReqSize = RequestLength;
        RtlCopyMemory(Report->Data, Link->Request + sizeof(QCW_FRAME), RequestLength);
        Report->Parameters.uAssocRespOffset = FIELD_OFFSET(QCW_JOIN_REPORT, Data) + RequestLength;
        Report->Parameters.uAssocRespSize = Link->AnswerLength;
        RtlCopyMemory(Report->Data + RequestLength, Link->Answer, Link->AnswerLength);
        Speed = QcwBestSpeed(&Link->Abilities);
        Width = Link->Abilities.Width;
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    if (Up)
    {
        DPRINT1("qcomwlan: connected, channel of %lu MHz, %lu kbit/s at most\n", Width, (ULONG)(Speed / 1000));
        QcwIndicate(Adapter, NDIS_STATUS_DOT11_ASSOCIATION_COMPLETION, Report, sizeof(*Report));
        QcwIndicateLink(Adapter, Speed);
        QcwIndicateConnection(Adapter, DOT11_CONNECTION_STATUS_SUCCESS);
        KeAcquireSpinLock(&Adapter->Lock, &Irql);
        QcwSetDelivery(Adapter, TRUE);
        KeReleaseSpinLock(&Adapter->Lock, Irql);
        KeInsertQueueDpc(&Adapter->Dpc, NULL, NULL);
    }
    ExFreePoolWithTag(Report, QCW_TAG);
}

/* Returns TRUE when the radio has begun, or when there is nothing to wait for any more */
static
BOOLEAN
QcwTryToJoin(
    _Inout_ PQCW_ADAPTER Adapter,
    _Out_ PDOT11_ASSOCIATION_START_PARAMETERS Start,
    _Out_ DOT11_ASSOC_STATUS *Failure)
{
    const QCW_SETTINGS *Settings = &Adapter->Settings;
    PQCW_DEVICE Device = &Adapter->Device;
    const QCW_NETWORK *Network;
    BOOLEAN Late = KeQueryInterruptTime() > Adapter->ConnectDeadline;

    *Failure = DOT11_ASSOC_STATUS_UNREACHABLE;
    if (Device->State != QcwReady || Device->Scanning || Device->Link.State != QcwLinkIdle)
        return Late;
    Network = QcwFindNetwork(&Adapter->Networks, Settings->Ssid.ucSSID, Settings->Ssid.uSSIDLength, Settings->AnyBssid ? NULL : Settings->Bssid);
    if (!Network)
    {
        if (Late || Adapter->ConnectScanned || !NT_SUCCESS(QcwScan(Device)))
            return TRUE;
        Adapter->ConnectScanned = TRUE;
        return FALSE;
    }

    RtlZeroMemory(Start, sizeof(*Start));
    Start->Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Start->Header.Revision = DOT11_ASSOCIATION_START_PARAMETERS_REVISION_1;
    Start->Header.Size = sizeof(*Start);
    RtlCopyMemory(Start->MacAddr, Network->Bssid, sizeof(Network->Bssid));
    Start->SSID = Settings->Ssid;
    *Failure = NT_SUCCESS(QcwJoin(Device, Network, QcwSecurityElement,
                                  Settings->Authentication == DOT11_AUTH_ALGO_RSNA_PSK ? sizeof(QcwSecurityElement) : 0)) ? DOT11_ASSOC_STATUS_SUCCESS :
                                                                                                                         DOT11_ASSOC_STATUS_FAILURE;
    return TRUE;
}

VOID
QcwUpdateConnection(
    _Inout_ PQCW_ADAPTER Adapter)
{
    DOT11_ASSOCIATION_START_PARAMETERS Start = { { 0 } };
    DOT11_ASSOC_STATUS Status = DOT11_ASSOC_STATUS_SUCCESS;
    BOOLEAN Decided = FALSE, Joined, Lost, WasConnected;
    KIRQL Irql;

    KeWaitForSingleObject(&Adapter->ConnectionMutex, Executive, KernelMode, FALSE, NULL);
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    if (Adapter->Connection == QcwConnectionWanted && QcwTryToJoin(Adapter, &Start, &Status))
    {
        Decided = TRUE;
        Adapter->Connection = Status == DOT11_ASSOC_STATUS_SUCCESS ? QcwConnectionJoining : QcwConnectionNone;
        RtlCopyMemory(Adapter->Bssid, Start.MacAddr, sizeof(Adapter->Bssid));
    }
    Joined = Adapter->Joined;
    Adapter->Joined = FALSE;
    KeReleaseSpinLock(&Adapter->Lock, Irql);

    if (Decided && Status == DOT11_ASSOC_STATUS_SUCCESS)
    {
        QcwIndicate(Adapter, NDIS_STATUS_DOT11_ASSOCIATION_START, &Start, sizeof(Start));
    }
    else if (Decided)
    {
        DPRINT1("qcomwlan: cannot connect: %lx\n", Status);
        QcwIndicateFailure(Adapter, Adapter->Bssid, Status);
    }
    if (Joined)
        QcwReportJoined(Adapter);

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Lost = Adapter->Lost;
    WasConnected = Adapter->Connection == QcwConnectionUp;
    if (Lost)
    {
        Status = QcwLostStatus(Adapter, WasConnected);
        Adapter->Lost = FALSE;
        Adapter->Connection = QcwConnectionNone;
        QcwSetDelivery(Adapter, FALSE);
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    if (Lost)
    {
        QcwMoveTraffic(Adapter);
        if (WasConnected)
            QcwIndicateLoss(Adapter, Adapter->Bssid, Status);
        else
            QcwIndicateFailure(Adapter, Adapter->Bssid, Status);
    }
    KeReleaseMutex(&Adapter->ConnectionMutex, FALSE);
}

NDIS_STATUS
QcwConnectNetwork(
    _Inout_ PQCW_ADAPTER Adapter)
{
    const QCW_SETTINGS *Settings = &Adapter->Settings;
    NDIS_STATUS Status = NDIS_STATUS_SUCCESS;
    BOOLEAN Secure;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Secure = Settings->Authentication == DOT11_AUTH_ALGO_RSNA_PSK;
    if (!Adapter->RadioOn || Adapter->FirmwareGone || Adapter->Resting)
    {
        Status = NDIS_STATUS_DOT11_POWER_STATE_INVALID;
    }
    else if (Adapter->Connection != QcwConnectionNone)
    {
        Status = NDIS_STATUS_DOT11_MEDIA_IN_USE;
    }
    else if (!Settings->Ssid.uSSIDLength || Settings->UnicastCipher != (ULONG)(Secure ? DOT11_CIPHER_ALGO_CCMP : DOT11_CIPHER_ALGO_NONE) ||
             Settings->MulticastCipher != Settings->UnicastCipher)
    {
        Status = NDIS_STATUS_INVALID_STATE;
    }
    else
    {
        Adapter->Connection = QcwConnectionWanted;
        Adapter->ConnectScanned = FALSE;
        Adapter->ConnectDeadline = KeQueryInterruptTime() + QCW_CONNECT_TIME;
        QcwQueueWork(Adapter, QCW_WORK_CONNECTION);
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    return Status;
}

NDIS_STATUS
QcwDisconnectNetwork(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ DOT11_ASSOC_STATUS Reason)
{
    QCW_CONNECTION Connection;
    KIRQL Irql;

    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
    KeWaitForSingleObject(&Adapter->ConnectionMutex, Executive, KernelMode, FALSE, NULL);
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Connection = Adapter->Connection;
    Adapter->Connection = QcwConnectionNone;
    Adapter->Joined = Adapter->Lost = FALSE;
    QcwSetDelivery(Adapter, FALSE);
    if (Connection >= QcwConnectionJoining)
        QcwLeave(&Adapter->Device);
    /* The thread has to look at the time limits */
    KeSetEvent(&Adapter->WorkEvent, IO_NO_INCREMENT, FALSE);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    if (Connection == QcwConnectionUp)
    {
        QcwMoveTraffic(Adapter);
        QcwIndicateLoss(Adapter, Adapter->Bssid, Reason);
    }
    KeReleaseMutex(&Adapter->ConnectionMutex, FALSE);
    return Connection == QcwConnectionNone ? NDIS_STATUS_INVALID_STATE : NDIS_STATUS_SUCCESS;
}

NDIS_STATUS
QcwInstallKey(
    _Inout_ PQCW_ADAPTER Adapter,
    _In_ BOOLEAN Group,
    _In_ ULONG Index,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    const ULONG HeaderSize = FIELD_OFFSET(DOT11_KEY_ALGO_CCMP, ucCCMPKey);
    const DOT11_KEY_ALGO_CCMP *Key = (const DOT11_KEY_ALGO_CCMP *)Data;
    ULONG KeyLength;
    NTSTATUS Status;
    KIRQL Irql;

    if (Length < HeaderSize + QCW_KEY_LENGTH)
        return NDIS_STATUS_INVALID_DATA;
    RtlCopyMemory(&KeyLength, &Key->ulCCMPKeyLength, sizeof(KeyLength));
    if (KeyLength != QCW_KEY_LENGTH)
        return NDIS_STATUS_INVALID_DATA;
    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Status = QcwSetKey(&Adapter->Device, Group, Index, Data + HeaderSize);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    if (!NT_SUCCESS(Status))
        DPRINT1("qcomwlan: a key was not set: %lx\n", Status);
    return NT_SUCCESS(Status) ? NDIS_STATUS_SUCCESS : Status == STATUS_INVALID_DEVICE_STATE ? NDIS_STATUS_INVALID_STATE : NDIS_STATUS_RESOURCES;
}
