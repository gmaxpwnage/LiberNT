/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Cellular network: registration, data connections, calls and text messages
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <libernt/drivers/qccellnet.h>

#define QCM_NETWORK_DATA            0
#define QCM_NETWORK_VOICE           1           /* The first of those the modem asks for */
#define QCM_NETWORK_COUNT           8
#define QCM_NUMBER_DATA             1
#define QCM_ACCESS_POINT_LENGTH     QCCELL_ACCESS_POINT_LENGTH
#define QCM_ERROR_NOT_SENT          0xffff
#define QCM_FAMILY_IPV4             4
#define QCM_FAMILY_IPV6             6

typedef enum _QCM_NETWORK_STATE
{
    QcmNetworkIdle,
    QcmNetworkBinding,
    QcmNetworkFamily,
    QcmNetworkStarting,
    QcmNetworkSettings,
    QcmNetworkConnected,
    QcmNetworkStopping
} QCM_NETWORK_STATE;

/* One connection of one IP version */
typedef struct _QCM_NETWORK
{
    QCM_NETWORK_STATE State;
    BOOLEAN Wanted;
    UCHAR Family;
    UCHAR Number;                   /* Marks its packets. Both versions of one access point share it. */
    UCHAR Profile;
    USHORT Transaction;
    ULONG LocalPort;
    ULONG Handle;
    ULONG RetryAt;
    ULONG Failures;
    /* No name leaves the choice to the modem */
    CHAR AccessPoint[QCM_ACCESS_POINT_LENGTH + 1];
    CELLRADIO_ADDRESSES Addresses;

    /* Whom of the modem's parts to tell */
    ULONG Peer;
    ULONG PeerConnection;
    ULONG PeerSubscription;
    USHORT PeerTransaction;
} QCM_NETWORK, *PQCM_NETWORK;

typedef enum _QCM_CELL_SERVICE
{
    QcmCellData,
    QcmCellDevice,
    QcmCellRegistration,
    QcmCellMessages,
    QcmCellVoice,
    QcmCellSim,
    QcmCellFormat,
    QcmCellVoiceState,
    QcmCellPorts,
    QcmCellServiceCount
} QCM_CELL_SERVICE;

typedef struct _QCM_CELL
{
    /* Set by the owner before QcmModemStart */
    BOOLEAN Enabled;
    QCCELL_SETTINGS Settings;

    ULONG LocalPort;
    ULONG VoiceNetworkPort;
    ULONG Ports[QcmCellServiceCount];
    ULONG Now;
    ULONG SignalAt;
    ULONG OnlineAt;
    BOOLEAN PortsOpened;
    BOOLEAN FormatSet;
    QCM_NETWORK Networks[QCM_NETWORK_COUNT];
    CELLRADIO_STATUS Status;
    QCCELL_IDENTITY Identity;
    UCHAR ModeSent;
    BOOLEAN ModeAccepted;
    /* Questions about the identity that the modem has not answered */
    ULONG Questions;
    ULONG QuestionsAt;
    USHORT QuestionTransactions[8];
    BOOLEAN MessagesOffered;
    ULONG MessagesAt;

    /* The requests of clients that the modem has not answered */
    USHORT RequestTransaction[CELLRADIO_REQUEST_CLASSES];
    ULONG RequestEnd[CELLRADIO_REQUEST_CLASSES];

    /* The keys whose tones are not finished, empty if there are none */
    CHAR ToneKeys[CELLRADIO_NUMBER_LENGTH + 1];
    ULONG ToneNext;
    ULONG ToneAt;
    UCHAR ToneCall;
    BOOLEAN ToneOn;
} QCM_CELL, *PQCM_CELL;
