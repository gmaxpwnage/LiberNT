/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     State of the cellular radio, its calls and its text messages
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#ifdef DEFINE_GUID
/* The modem driver registers this GUID as a device interface and answers IRP_MN_QUERY_INTERFACE for it */
DEFINE_GUID(GUID_QCCELL_NETWORK, 0x0b9d3c1e, 0x52a4, 0x4f0c, 0x8e, 0x37, 0x1f, 0xa2, 0x5b, 0x90, 0x6d, 0x14);

#endif

#define QCCELL_NAME_LENGTH          64
#define QCCELL_NUMBER_LENGTH        82
#define QCCELL_CALL_COUNT           7
#define QCCELL_PDU_MAXIMUM          255

/* A text message that waits for the network does not hold up a call, nor does a tone the end of one */
#define QCCELL_CLASS_CALLS          0
#define QCCELL_CLASS_MESSAGES       1
#define QCCELL_CLASS_TONES          2
#define QCCELL_REQUEST_CLASSES      3

/* The modem did not answer: the request may have been carried out */
#define QCCELL_ERROR_NO_ANSWER      0xffffffff

/* Registration, as the modem numbers it */
#define QCCELL_NOT_REGISTERED       0
#define QCCELL_REGISTERED           1
#define QCCELL_SEARCHING            2
#define QCCELL_DENIED               3
#define QCCELL_UNKNOWN              4

#define QCCELL_RADIO_GSM            4
#define QCCELL_RADIO_UMTS           5
#define QCCELL_RADIO_LTE            8

#define QCCELL_SIM_UNKNOWN          0
#define QCCELL_SIM_ABSENT           1
#define QCCELL_SIM_READY            2
#define QCCELL_SIM_PIN              3
#define QCCELL_SIM_PUK              4
#define QCCELL_SIM_BAD              5

/* States of a call, as the modem numbers them */
#define QCCELL_CALL_NONE            0
#define QCCELL_CALL_ORIGINATING     1
#define QCCELL_CALL_INCOMING        2
#define QCCELL_CALL_ACTIVE          3
#define QCCELL_CALL_PROGRESSING     4
#define QCCELL_CALL_ALERTING        5
#define QCCELL_CALL_HELD            6
#define QCCELL_CALL_WAITING         7
#define QCCELL_CALL_DISCONNECTING   8
#define QCCELL_CALL_ENDED           9
#define QCCELL_CALL_SETUP           10

typedef struct _QCCELL_CALL
{
    UCHAR Id;
    UCHAR State;
    UCHAR Incoming;
    CHAR Number[QCCELL_NUMBER_LENGTH + 1];
} QCCELL_CALL, *PQCCELL_CALL;

/* An address of 4 or 16 bytes, in the order of the network. A phone's own data connection has 4. */
typedef struct _QCCELL_ADDRESSES
{
    UCHAR Connected;
    UCHAR PrefixLength;
    UCHAR Address[16];
    UCHAR Gateway[16];
    UCHAR NameServers[2][16];
    ULONG PacketMaximum;
} QCCELL_ADDRESSES, *PQCCELL_ADDRESSES;

typedef struct _QCCELL_STATUS
{
    ULONG Registration;
    ULONG Radio;
    ULONG CountryCode;
    ULONG NetworkCode;
    CHAR Operator[QCCELL_NAME_LENGTH];
    CHAR OwnNumber[QCCELL_NUMBER_LENGTH + 1]; /* As the SIM card has it, empty = not known */
    LONG SignalPower;                   /* dBm, 0 = not known */
    LONG SignalStrength;                /* dBm of all that is received (RSSI), 0 = not known */
    ULONG SettingsNumber;               /* The settings that the connection follows */
    ULONG DataFailures;                 /* Attempts to connect that failed with them */
    UCHAR Sim;
    UCHAR SimAttempts;                  /* Attempts left for the PIN or PUK it waits for */
    UCHAR PacketAttached;
    UCHAR Failed;
    UCHAR Online;
    UCHAR Roaming;
    UCHAR VoiceReady;                   /* Calls and messages over LTE */
    UCHAR MessagesReady;
    QCCELL_ADDRESSES Data;
    QCCELL_CALL Calls[QCCELL_CALL_COUNT];
    /* The last requests the modem has answered, and their errors, 0 = success */
    ULONG RequestDone[QCCELL_REQUEST_CLASSES];
    ULONG RequestError[QCCELL_REQUEST_CLASSES];
    /* Messages that IOCTL_QCCELL_READ_MESSAGE will return */
    ULONG MessageCount;
} QCCELL_STATUS, *PQCCELL_STATUS;

/* Requests from user mode, to the device QcCell */
#define QCCELL_DEVICE_NAME          L"QcCell"

typedef enum _QCCELL_REQUEST_KIND
{
    QccellDial,
    QccellAnswer,
    QccellEnd,
    QccellSendMessage,
    /* The keys of Number, one after the other, to the other side of the call */
    QccellSendTones
} QCCELL_REQUEST_KIND;

typedef struct _QCCELL_REQUEST
{
    ULONG Kind;
    ULONG Call;
    CHAR Number[QCCELL_NUMBER_LENGTH + 1];
    UCHAR Length;
    /* A message to send, as 3GPP TS 23.040 describes it, behind the address of the service center */
    UCHAR Pdu[QCCELL_PDU_MAXIMUM];
} QCCELL_REQUEST, *PQCCELL_REQUEST;

/* A received message, without the service center */
typedef struct _QCCELL_MESSAGE
{
    UCHAR Length;
    UCHAR Pdu[QCCELL_PDU_MAXIMUM];
} QCCELL_MESSAGE, *PQCCELL_MESSAGE;

/* Returns QCCELL_STATUS */
#define IOCTL_QCCELL_GET_STATUS     CTL_CODE(FILE_DEVICE_NETWORK, 0x900, METHOD_BUFFERED, FILE_READ_ACCESS)
/* Takes QCCELL_REQUEST and returns its number, a ULONG. One of each class at a time. */
#define IOCTL_QCCELL_REQUEST        CTL_CODE(FILE_DEVICE_NETWORK, 0x901, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
/* Returns the oldest QCCELL_MESSAGE and forgets it */
#define IOCTL_QCCELL_READ_MESSAGE   CTL_CODE(FILE_DEVICE_NETWORK, 0x902, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
/* Takes the number of a state, a ULONG, and returns that of the current one as soon as it is another. Start with 0. */
#define IOCTL_QCCELL_WAIT           CTL_CODE(FILE_DEVICE_NETWORK, 0x903, METHOD_BUFFERED, FILE_READ_ACCESS)
