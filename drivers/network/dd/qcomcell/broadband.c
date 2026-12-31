/*
 * PROJECT:     LiberNT Qualcomm Cellular Network Adapter Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests and reports of the mobile broadband interface
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcell.h"

#define QCN_WAIT_MILLISECONDS       60000
/* FIXME: the DHCP client compares states, and keeps the old address when the link comes back before it has looked */
#define QCN_LINK_DOWN_MILLISECONDS  1000

static const NDIS_STATUS QcnReportCodes[QcnSubjectCount] =
{
    NDIS_STATUS_WWAN_READY_INFO,
    NDIS_STATUS_WWAN_RADIO_STATE,
    NDIS_STATUS_WWAN_REGISTER_STATE,
    NDIS_STATUS_WWAN_PACKET_SERVICE,
    NDIS_STATUS_WWAN_CONTEXT_STATE,
    NDIS_STATUS_WWAN_SIGNAL_STATE,
    NDIS_STATUS_WWAN_DEVICE_CAPS,
    NDIS_STATUS_WWAN_PIN_INFO,
    NDIS_STATUS_WWAN_HOME_PROVIDER,
};

static
ULONG64
QcnMilliseconds(VOID)
{
    return KeQueryInterruptTime() / 10000;
}

static
VOID
QcnReportLink(
    _In_ PQCN_ADAPTER Adapter,
    _In_ BOOLEAN Connected)
{
    NDIS_STATUS_INDICATION Indication = { { 0 } };
    NDIS_LINK_STATE Link = { { 0 } };

    Link.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    Link.Header.Revision = NDIS_LINK_STATE_REVISION_1;
    Link.Header.Size = NDIS_SIZEOF_LINK_STATE_REVISION_1;
    Link.MediaConnectState = Connected ? MediaConnectStateConnected : MediaConnectStateDisconnected;
    Link.MediaDuplexState = MediaDuplexStateFull;
    Link.XmitLinkSpeed = Link.RcvLinkSpeed = Connected ? QCN_LINK_SPEED : NDIS_LINK_SPEED_UNKNOWN;
    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    Indication.SourceHandle = Adapter->Handle;
    Indication.StatusCode = NDIS_STATUS_LINK_STATE;
    Indication.StatusBuffer = &Link;
    Indication.StatusBufferSize = sizeof(Link);
    NdisMIndicateStatusEx(Adapter->Handle, &Indication);
}

static
VOID
QcnIndicate(
    _In_ PQCN_ADAPTER Adapter,
    _In_ QCN_SUBJECT Subject,
    _In_opt_ const QCN_TRANSACTION *Transaction,
    _In_ PQCN_ANSWER Answer,
    _In_ ULONG Size)
{
    NDIS_STATUS_INDICATION Indication = { { 0 } };

    Indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    Indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    Indication.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    Indication.SourceHandle = Adapter->Handle;
    Indication.StatusCode = QcnReportCodes[Subject];
    Indication.StatusBuffer = Answer;
    Indication.StatusBufferSize = Size;
    if (Transaction)
    {
        Indication.DestinationHandle = Transaction->RequestHandle;
        Indication.RequestId = Transaction->RequestId;
    }
    NdisMIndicateStatusEx(Adapter->Handle, &Indication);
}

static
VOID
QcnApplySettings(
    _Inout_ PQCN_ADAPTER Adapter)
{
    ++Adapter->Settings.Number;
    if (Adapter->Attached)
        Adapter->Modem.Set(Adapter->Modem.Context, &Adapter->Settings);
}

/* Returns FALSE if the answer has to wait. Called with the lock. */
static
BOOLEAN
QcnIsAnswered(
    _Inout_ PQCN_ADAPTER Adapter,
    _Inout_ PQCN_TRANSACTION Transaction,
    _In_ BOOLEAN IsLate)
{
    const CELLRADIO_STATUS *Status = &Adapter->Broadband.Status;
    BOOLEAN IsApplied = (LONG)(Status->SettingsNumber - Transaction->SettingsNumber) >= 0;

    if (Transaction->Status != WWAN_STATUS_SUCCESS || Transaction->Goal == QcnGoalNone)
        return TRUE;
    if (Status->Failed)
    {
        Transaction->Status = WWAN_STATUS_FAILURE;
    }
    else if (Transaction->Goal == QcnGoalIdentity)
    {
        if (Adapter->Broadband.Identity.DeviceKnown)
            return TRUE;
        if (IsLate)
            Transaction->Status = WWAN_STATUS_NOT_INITIALIZED;
    }
    else if (Transaction->Goal == QcnGoalRadio)
    {
        if (!Status->Online == !Adapter->Settings.RadioOn)
            return TRUE;
        if (IsLate)
            Transaction->Status = WWAN_STATUS_FAILURE;
    }
    else if (Transaction->Goal == QcnGoalAttached)
    {
        if (Status->PacketAttached)
            return TRUE;
        if (IsLate)
            Transaction->Status = WWAN_STATUS_PACKET_SVC_DETACHED;
    }
    else if (IsApplied && !Adapter->LinkWaits && !Status->Data.Connected == (Transaction->Goal == QcnGoalDisconnected))
    {
        return TRUE;
    }
    else if (IsLate || (Transaction->Goal == QcnGoalConnected && IsApplied && Status->DataFailures))
    {
        Transaction->Status = WWAN_STATUS_FAILURE;
    }
    return Transaction->Status != WWAN_STATUS_SUCCESS;
}

/* Called with the lock */
static
VOID
QcnFinishContext(
    _Inout_ PQCN_ADAPTER Adapter,
    _In_ const QCN_TRANSACTION *Transaction)
{
    if (Transaction->Goal != QcnGoalConnected && Transaction->Goal != QcnGoalDisconnected)
        return;
    Adapter->ContextBusy = FALSE;
    if (Transaction->Goal == QcnGoalConnected && Transaction->Status != WWAN_STATUS_SUCCESS && Adapter->Settings.DataOn)
    {
        Adapter->Settings.DataOn = FALSE;
        QcnApplySettings(Adapter);
    }
}

/* Called with the lock. Returns the size of the answer, 0 if there is nothing to report. */
static
ULONG
QcnTakeAnswer(
    _Inout_ PQCN_ADAPTER Adapter,
    _Out_ PQCN_TRANSACTION Transaction,
    _Out_ QCN_SUBJECT *Subject,
    _Out_ PQCN_ANSWER Answer)
{
    ULONG64 Now = QcnMilliseconds();
    ULONG Index, Size, Oldest = QCN_TRANSACTION_COUNT;

    for (Index = 0; Index < QCN_TRANSACTION_COUNT; ++Index)
    {
        PQCN_TRANSACTION Entry = &Adapter->Transactions[Index];

        if (Entry->InUse && (Oldest == QCN_TRANSACTION_COUNT || Entry->Order < Adapter->Transactions[Oldest].Order) &&
            QcnIsAnswered(Adapter, Entry, Now >= Entry->Deadline))
        {
            Oldest = Index;
        }
    }
    if (Oldest != QCN_TRANSACTION_COUNT)
    {
        *Transaction = Adapter->Transactions[Oldest];
        Adapter->Transactions[Oldest].InUse = FALSE;
        QcnFinishContext(Adapter, Transaction);
    }
    if (!Adapter->ContextBusy)
        Adapter->Broadband.Activation = (Adapter->Broadband.Status.Data.Connected && !Adapter->LinkWaits) ? WwanActivationStateActivated : WwanActivationStateDeactivated;
    if (Oldest != QCN_TRANSACTION_COUNT)
    {
        *Subject = Transaction->Subject;
        Size = QcnDescribe(&Adapter->Broadband, *Subject, Transaction->Status, Answer);
        return Size;
    }

    Transaction->InUse = FALSE;
    for (Index = 0; Index < QcnUnsolicited; ++Index)
    {
        if (Index == QcnContext && Adapter->ContextBusy)
            continue;
        Size = QcnDescribe(&Adapter->Broadband, Index, WWAN_STATUS_SUCCESS, Answer);
        if (RtlEqualMemory(Answer, &Adapter->Reported[Index], sizeof(*Answer)))
            continue;
        if (Index == QcnSignal)
        {
            if (!QcnSignalIsNews(&Adapter->Broadband, Adapter->Reported[Index].Signal.SignalState.Rssi, Answer->Signal.SignalState.Rssi,
                                 Now - Adapter->SignalReportedAt))
            {
                continue;
            }
            Adapter->SignalReportedAt = Now;
        }
        Adapter->Reported[Index] = *Answer;
        *Subject = Index;
        return Size;
    }
    return 0;
}

static
VOID
NTAPI
QcnReport(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PQCN_ADAPTER Adapter = Context;
    QCN_TRANSACTION Transaction;
    QCN_SUBJECT Subject;
    QCN_ANSWER Answer;
    LARGE_INTEGER Due;
    ULONG64 First;
    ULONG Size, Index;
    BOOLEAN Up;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);

    KeAcquireSpinLockAtDpcLevel(&Adapter->Lock);
    /* The one that is at work also reports what has changed since */
    if (!Adapter->Reporting)
    {
        Adapter->Reporting = TRUE;
        for (;;)
        {
            if (Adapter->LinkWaits && !Adapter->LinkReported && QcnMilliseconds() >= Adapter->LinkUpAt)
            {
                Adapter->LinkWaits = FALSE;
                Adapter->Connected = TRUE;
            }
            if (Adapter->LinkReported != Adapter->Connected)
            {
                Up = Adapter->LinkReported = Adapter->Connected;
                Adapter->LinkUpAt = QcnMilliseconds() + QCN_LINK_DOWN_MILLISECONDS;
                KeReleaseSpinLockFromDpcLevel(&Adapter->Lock);
                QcnReportLink(Adapter, Up);
                KeAcquireSpinLockAtDpcLevel(&Adapter->Lock);
                continue;
            }
            Size = QcnTakeAnswer(Adapter, &Transaction, &Subject, &Answer);
            if (!Size)
                break;
            KeReleaseSpinLockFromDpcLevel(&Adapter->Lock);
            QcnIndicate(Adapter, Subject, Transaction.InUse ? &Transaction : NULL, &Answer, Size);
            KeAcquireSpinLockAtDpcLevel(&Adapter->Lock);
        }
        Adapter->Reporting = FALSE;

        for (First = Adapter->LinkWaits ? Adapter->LinkUpAt : MAXULONG64, Index = 0; Index < QCN_TRANSACTION_COUNT; ++Index)
        {
            if (Adapter->Transactions[Index].InUse)
                First = min(First, Adapter->Transactions[Index].Deadline);
        }
        if (First != MAXULONG64)
        {
            Due.QuadPart = (LONG64)(First + 1) * 10000 - (LONG64)KeQueryInterruptTime();
            Due.QuadPart = -max(Due.QuadPart, 10000);
            KeSetTimer(&Adapter->ReportTimer, Due, &Adapter->ReportDpc);
        }
    }
    KeReleaseSpinLockFromDpcLevel(&Adapter->Lock);
}

VOID
QcnStartBroadband(
    _Inout_ PQCN_ADAPTER Adapter)
{
    ULONG Index;

    Adapter->Settings.RadioOn = TRUE;
    Adapter->Settings.DataOn = TRUE;
    Adapter->Broadband.SignalInterval = QCN_SIGNAL_INTERVAL;
    Adapter->Broadband.SignalThreshold = QCN_SIGNAL_THRESHOLD;
    Adapter->Broadband.Activation = WwanActivationStateDeactivated;
    for (Index = 0; Index < QcnUnsolicited; ++Index)
        QcnDescribe(&Adapter->Broadband, Index, WWAN_STATUS_SUCCESS, &Adapter->Reported[Index]);
    KeInitializeDpc(&Adapter->ReportDpc, QcnReport, Adapter);
    KeInitializeTimer(&Adapter->ReportTimer);
}

/* The adapter gets no more requests and the modem driver does not call any more */
VOID
QcnStopBroadband(
    _Inout_ PQCN_ADAPTER Adapter)
{
    KeCancelTimer(&Adapter->ReportTimer);
    KeFlushQueuedDpcs();
}

VOID
QcnSendSettings(
    _Inout_ PQCN_ADAPTER Adapter)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    QcnApplySettings(Adapter);
    KeReleaseSpinLock(&Adapter->Lock, Irql);
}

VOID
QcnBroadbandChanged(
    _Inout_ PQCN_ADAPTER Adapter,
    _In_ const CELLRADIO_STATUS *Status,
    _In_ const QCCELL_IDENTITY *Identity)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    /* A connection that a client has made does not come back on its own */
    if (Adapter->ContextManaged && !Adapter->ContextBusy && Adapter->Settings.DataOn &&
        Adapter->Broadband.Status.Data.Connected && !Status->Data.Connected)
    {
        Adapter->Settings.DataOn = FALSE;
        QcnApplySettings(Adapter);
    }
    Adapter->Broadband.Status = *Status;
    Adapter->Broadband.Identity = *Identity;
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    KeInsertQueueDpc(&Adapter->ReportDpc, NULL, NULL);
}

/* The result follows as a report. Called with the lock. */
static
NDIS_STATUS
QcnPromise(
    _Inout_ PQCN_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_ QCN_SUBJECT Subject,
    _In_ WWAN_STATUS Status,
    _In_ QCN_GOAL Goal)
{
    PQCN_TRANSACTION Transaction = NULL;
    ULONG Index;

    for (Index = 0; Index < QCN_TRANSACTION_COUNT && !Transaction; ++Index)
    {
        if (!Adapter->Transactions[Index].InUse)
            Transaction = &Adapter->Transactions[Index];
    }
    if (!Transaction)
        return NDIS_STATUS_RESOURCES;
    Transaction->InUse = TRUE;
    Transaction->Subject = Subject;
    Transaction->Status = Status;
    Transaction->Goal = Goal;
    Transaction->Order = ++Adapter->TransactionCount;
    Transaction->RequestId = Request->RequestId;
    Transaction->RequestHandle = Request->RequestHandle;
    /* The settings that follow a request for a connection */
    Transaction->SettingsNumber = Adapter->Settings.Number + 1;
    Transaction->Deadline = QcnMilliseconds() + QCN_WAIT_MILLISECONDS;
    if (Status == WWAN_STATUS_SUCCESS && (Goal == QcnGoalConnected || Goal == QcnGoalDisconnected))
        Adapter->ContextBusy = TRUE;
    KeInsertQueueDpc(&Adapter->ReportDpc, NULL, NULL);
    return NDIS_STATUS_INDICATION_REQUIRED;
}

NDIS_STATUS
QcnQueryBroadband(
    _Inout_ PQCN_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    WWAN_STATUS Obstacle;
    NDIS_STATUS Status;
    KIRQL Irql;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Obstacle = QcnObstacle(&Adapter->Broadband);
    switch (Request->DATA.QUERY_INFORMATION.Oid)
    {
        case OID_WWAN_DEVICE_CAPS:
            Status = QcnPromise(Adapter, Request, QcnDevice, WWAN_STATUS_SUCCESS, QcnGoalIdentity);
            break;
        case OID_WWAN_READY_INFO:
            Status = QcnPromise(Adapter, Request, QcnReadiness, WWAN_STATUS_SUCCESS, QcnGoalNone);
            break;
        case OID_WWAN_RADIO_STATE:
            Status = QcnPromise(Adapter, Request, QcnRadio, WWAN_STATUS_SUCCESS, QcnGoalNone);
            break;
        case OID_WWAN_PIN:
            Status = QcnPromise(Adapter, Request, QcnPin, Obstacle == WWAN_STATUS_PIN_REQUIRED ? WWAN_STATUS_SUCCESS : Obstacle, QcnGoalNone);
            break;
        case OID_WWAN_HOME_PROVIDER:
            Status = QcnPromise(Adapter, Request, QcnHomeProvider, Obstacle, QcnGoalNone);
            break;
        case OID_WWAN_REGISTER_STATE:
            Status = QcnPromise(Adapter, Request, QcnRegistration, Obstacle, QcnGoalNone);
            break;
        case OID_WWAN_PACKET_SERVICE:
            Status = QcnPromise(Adapter, Request, QcnPacketService, Obstacle, QcnGoalNone);
            break;
        case OID_WWAN_SIGNAL_STATE:
            Status = QcnPromise(Adapter, Request, QcnSignal, Obstacle, QcnGoalNone);
            break;
        case OID_WWAN_CONNECT:
            Status = QcnPromise(Adapter, Request, QcnContext, Obstacle, QcnGoalNone);
            break;
        default:
            Status = NDIS_STATUS_NOT_SUPPORTED;
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    return Status;
}

/* Called with the lock */
static
NDIS_STATUS
QcnSetContext(
    _Inout_ PQCN_ADAPTER Adapter,
    _In_ PNDIS_OID_REQUEST Request,
    _In_ const WWAN_SET_CONTEXT_STATE *Set)
{
    BOOLEAN Activate = Set->ActivationCommand == WwanActivationCommandActivate;
    PQCCELL_SETTINGS Settings = &Adapter->Settings;
    CHAR AccessPoint[QCCELL_ACCESS_POINT_LENGTH + 1];
    WWAN_STATUS Status = QcnObstacle(&Adapter->Broadband);
    NDIS_STATUS Result;
    ULONG Index;

    C_ASSERT(sizeof(AccessPoint) == WWAN_ACCESSSTRING_LEN);
    RtlZeroMemory(AccessPoint, sizeof(AccessPoint));
    for (Index = 0; Activate && Index < WWAN_ACCESSSTRING_LEN && Set->AccessString[Index]; ++Index)
    {
        if (Index == QCCELL_ACCESS_POINT_LENGTH || Set->AccessString[Index] <= L' ' || Set->AccessString[Index] >= 0x7f)
            return QcnPromise(Adapter, Request, QcnContext, WWAN_STATUS_INVALID_ACCESS_STRING, QcnGoalNone);
        AccessPoint[Index] = (CHAR)Set->AccessString[Index];
    }

    if (Status != WWAN_STATUS_SUCCESS)
        ;
    else if (Adapter->ContextBusy)
        Status = WWAN_STATUS_BUSY;
    else if (Set->ActivationCommand >= WwanActivationCommandCancel)
        Status = WWAN_STATUS_NO_DEVICE_SUPPORT;
    else if (!Activate && (!Settings->DataOn || Set->ConnectionId != Adapter->Broadband.ConnectionId))
        Status = WWAN_STATUS_CONTEXT_NOT_ACTIVATED;
    else if (!Activate)
        ;
    else if (!Settings->RadioOn)
        Status = WWAN_STATUS_RADIO_POWER_OFF;
    else if (Adapter->Broadband.Status.Registration != CELLRADIO_REGISTERED)
        Status = WWAN_STATUS_NOT_REGISTERED;
    /* TODO: names and passwords, and IPv6 */
    else if (Set->UserName[0] || Set->Password[0] || Set->Compression != WwanCompressionNone || Set->IPType == WwanIPTypeIPv6)
        Status = WWAN_STATUS_NO_DEVICE_SUPPORT;
    else if (Adapter->ContextManaged && Settings->DataOn && Set->ConnectionId != Adapter->Broadband.ConnectionId)
        Status = WWAN_STATUS_MAX_ACTIVATED_CONTEXTS;
    if (Status != WWAN_STATUS_SUCCESS)
        return QcnPromise(Adapter, Request, QcnContext, Status, QcnGoalNone);

    Result = QcnPromise(Adapter, Request, QcnContext, WWAN_STATUS_SUCCESS, Activate ? QcnGoalConnected : QcnGoalDisconnected);
    if (Result != NDIS_STATUS_INDICATION_REQUIRED)
        return Result;
    Adapter->ContextManaged = TRUE;
    Adapter->Broadband.Activation = Activate ? WwanActivationStateActivating : WwanActivationStateDeactivating;
    Settings->DataOn = Activate;
    if (Activate)
    {
        Adapter->Broadband.ConnectionId = Set->ConnectionId;
        RtlCopyMemory(Settings->AccessPoint, AccessPoint, sizeof(AccessPoint));
    }
    QcnApplySettings(Adapter);
    return Result;
}

NDIS_STATUS
QcnSetBroadband(
    _Inout_ PQCN_ADAPTER Adapter,
    _Inout_ PNDIS_OID_REQUEST Request)
{
    const VOID *Buffer = Request->DATA.SET_INFORMATION.InformationBuffer;
    const NDIS_OBJECT_HEADER *Header = Buffer;
    PQCN_MODEM Modem = &Adapter->Broadband;
    WWAN_STATUS Obstacle;
    NDIS_STATUS Status;
    ULONG Size;
    KIRQL Irql;

    switch (Request->DATA.SET_INFORMATION.Oid)
    {
        case OID_WWAN_RADIO_STATE:
            Size = sizeof(NDIS_WWAN_SET_RADIO_STATE);
            break;
        case OID_WWAN_REGISTER_STATE:
            Size = sizeof(NDIS_WWAN_SET_REGISTER_STATE);
            break;
        case OID_WWAN_PACKET_SERVICE:
            Size = sizeof(NDIS_WWAN_SET_PACKET_SERVICE);
            break;
        case OID_WWAN_SIGNAL_STATE:
            Size = sizeof(NDIS_WWAN_SET_SIGNAL_INDICATION);
            break;
        case OID_WWAN_CONNECT:
            Size = sizeof(NDIS_WWAN_SET_CONTEXT_STATE);
            break;
        case OID_WWAN_PIN:
            Size = sizeof(NDIS_OBJECT_HEADER);
            break;
        default:
            return NDIS_STATUS_NOT_SUPPORTED;
    }
    if (Request->DATA.SET_INFORMATION.InformationBufferLength < Size)
    {
        Request->DATA.SET_INFORMATION.BytesNeeded = Size;
        return NDIS_STATUS_INVALID_LENGTH;
    }
    if (Header->Type != NDIS_OBJECT_TYPE_DEFAULT || !Header->Revision || Header->Size < Size)
        return NDIS_STATUS_INVALID_DATA;
    Request->DATA.SET_INFORMATION.BytesRead = Size;

    KeAcquireSpinLock(&Adapter->Lock, &Irql);
    Obstacle = QcnObstacle(Modem);
    switch (Request->DATA.SET_INFORMATION.Oid)
    {
        case OID_WWAN_RADIO_STATE:
        {
            BOOLEAN On = ((const NDIS_WWAN_SET_RADIO_STATE *)Buffer)->RadioAction != WwanRadioOff;

            Status = QcnPromise(Adapter, Request, QcnRadio, Modem->Status.Failed ? WWAN_STATUS_FAILURE : WWAN_STATUS_SUCCESS, QcnGoalRadio);
            if (Status == NDIS_STATUS_INDICATION_REQUIRED && On != Adapter->Settings.RadioOn)
            {
                Adapter->Settings.RadioOn = On;
                QcnApplySettings(Adapter);
            }
            break;
        }
        case OID_WWAN_REGISTER_STATE:
            /* The modem chooses the network, and does so all the time */
            if (Obstacle == WWAN_STATUS_SUCCESS &&
                ((const NDIS_WWAN_SET_REGISTER_STATE *)Buffer)->SetRegisterState.RegisterAction != WwanRegisterActionAutomatic)
            {
                Obstacle = WWAN_STATUS_NO_DEVICE_SUPPORT;
            }
            Status = QcnPromise(Adapter, Request, QcnRegistration, Obstacle, QcnGoalNone);
            break;
        case OID_WWAN_PACKET_SERVICE:
            if (Obstacle == WWAN_STATUS_SUCCESS && !Adapter->Settings.RadioOn)
                Obstacle = WWAN_STATUS_RADIO_POWER_OFF;
            else if (Obstacle == WWAN_STATUS_SUCCESS &&
                     ((const NDIS_WWAN_SET_PACKET_SERVICE *)Buffer)->PacketServiceAction != WwanPacketServiceActionAttach)
                Obstacle = WWAN_STATUS_NO_DEVICE_SUPPORT;
            Status = QcnPromise(Adapter, Request, QcnPacketService, Obstacle, QcnGoalAttached);
            break;
        case OID_WWAN_SIGNAL_STATE:
        {
            const WWAN_SET_SIGNAL_INDICATION *Set = &((const NDIS_WWAN_SET_SIGNAL_INDICATION *)Buffer)->SignalIndication;

            Modem->SignalInterval = Set->RssiInterval == WWAN_RSSI_DEFAULT ? QCN_SIGNAL_INTERVAL : Set->RssiInterval;
            if (Modem->SignalInterval != WWAN_RSSI_DISABLE && Modem->SignalInterval < QCN_SIGNAL_INTERVAL_LEAST)
                Modem->SignalInterval = QCN_SIGNAL_INTERVAL_LEAST;
            Modem->SignalThreshold = Set->RssiThreshold == WWAN_RSSI_DEFAULT ? QCN_SIGNAL_THRESHOLD : Set->RssiThreshold;
            Status = QcnPromise(Adapter, Request, QcnSignal, Obstacle, QcnGoalNone);
            break;
        }
        case OID_WWAN_CONNECT:
            Status = QcnSetContext(Adapter, Request, &((const NDIS_WWAN_SET_CONTEXT_STATE *)Buffer)->SetContextState);
            break;
        default:
            /* TODO: give the PIN to the SIM card */
            Status = QcnPromise(Adapter, Request, QcnPin, WWAN_STATUS_NO_DEVICE_SUPPORT, QcnGoalNone);
            break;
    }
    KeReleaseSpinLock(&Adapter->Lock, Irql);
    return Status;
}
