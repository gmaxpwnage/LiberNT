/*
 * PROJECT:     LiberNT Qualcomm Cellular Network Adapter Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The modem in the terms of the mobile broadband interface
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntifs.h>
#include <ndis.h>
#include <ndiswwan.h>
#include <libernt/drivers/qccellnet.h>

#define QCN_SIGNAL_INTERVAL         30
#define QCN_SIGNAL_INTERVAL_LEAST   10
#define QCN_SIGNAL_THRESHOLD        2

/* Those before QcnUnsolicited are also reported when nobody has asked */
typedef enum _QCN_SUBJECT
{
    QcnReadiness = 0,
    QcnRadio,
    QcnRegistration,
    QcnPacketService,
    QcnContext,
    QcnSignal,
    QcnUnsolicited,
    QcnDevice = QcnUnsolicited,
    QcnPin,
    QcnHomeProvider,
    QcnSubjectCount
} QCN_SUBJECT;

typedef struct _QCN_MODEM
{
    CELLRADIO_STATUS Status;
    QCCELL_IDENTITY Identity;
    ULONG ConnectionId;
    WWAN_ACTIVATION_STATE Activation;
    ULONG SignalInterval;
    ULONG SignalThreshold;
} QCN_MODEM, *PQCN_MODEM;

typedef union _QCN_ANSWER
{
    NDIS_OBJECT_HEADER Header;
    struct
    {
        NDIS_WWAN_READY_INFO Info;
        WCHAR Number[WWAN_TN_LEN];
    } Ready;
    NDIS_WWAN_RADIO_STATE Radio;
    NDIS_WWAN_REGISTRATION_STATE Registration;
    NDIS_WWAN_PACKET_SERVICE_STATE Packet;
    NDIS_WWAN_CONTEXT_STATE Context;
    NDIS_WWAN_SIGNAL_STATE Signal;
    NDIS_WWAN_DEVICE_CAPS Device;
    NDIS_WWAN_PIN_INFO Pin;
    NDIS_WWAN_HOME_PROVIDER Home;
} QCN_ANSWER, *PQCN_ANSWER;

/* Returns the size of the answer */
ULONG
QcnDescribe(
    _In_ const QCN_MODEM *Modem,
    _In_ QCN_SUBJECT Subject,
    _In_ WWAN_STATUS Status,
    _Out_ PQCN_ANSWER Answer);

/* What prevents the use of the network as long as the modem and its SIM card stay as they are */
WWAN_STATUS
QcnObstacle(
    _In_ const QCN_MODEM *Modem);

/* Whether to report a signal other than the one reported Milliseconds ago */
BOOLEAN
QcnSignalIsNews(
    _In_ const QCN_MODEM *Modem,
    _In_ ULONG Before,
    _In_ ULONG Now,
    _In_ ULONG64 Milliseconds);
