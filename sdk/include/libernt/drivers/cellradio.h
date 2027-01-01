/*
 * PROJECT:     LiberNT Cellular Radio Interface
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the driver of a cellular radio offers to the Phone Service
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#ifdef DEFINE_GUID
/* The device interface of a radio that takes the requests below. It starts the Phone Service. */
DEFINE_GUID(GUID_DEVINTERFACE_CELLRADIO, 0x002eef0a, 0xbecf, 0x4ece, 0x80, 0xe7, 0x2f, 0x69, 0xb3, 0xad, 0x98, 0xfb);
#endif

#define CELLRADIO_NAME_LENGTH          64
#define CELLRADIO_NUMBER_LENGTH        82
#define CELLRADIO_CALL_COUNT           7
#define CELLRADIO_PDU_MAXIMUM          255

/* A text message that waits for the network does not hold up a call, nor does a tone the end of one */
#define CELLRADIO_CLASS_CALLS          0
#define CELLRADIO_CLASS_MESSAGES       1
#define CELLRADIO_CLASS_TONES          2
#define CELLRADIO_CLASS_SOUND          3
#define CELLRADIO_REQUEST_CLASSES      4

/* The radio did not answer: the request may have been carried out */
#define CELLRADIO_ERROR_NO_ANSWER      0xffffffff

/* Registration with the network */
#define CELLRADIO_NOT_REGISTERED       0
#define CELLRADIO_REGISTERED           1
#define CELLRADIO_SEARCHING            2
#define CELLRADIO_DENIED               3
#define CELLRADIO_UNKNOWN              4

#define CELLRADIO_RADIO_GSM            4
#define CELLRADIO_RADIO_UMTS           5
#define CELLRADIO_RADIO_LTE            8

#define CELLRADIO_SIM_UNKNOWN          0
#define CELLRADIO_SIM_ABSENT           1
#define CELLRADIO_SIM_READY            2
#define CELLRADIO_SIM_PIN              3
#define CELLRADIO_SIM_PUK              4
#define CELLRADIO_SIM_BAD              5

/* States of a call */
#define CELLRADIO_CALL_NONE            0
#define CELLRADIO_CALL_ORIGINATING     1
#define CELLRADIO_CALL_INCOMING        2
#define CELLRADIO_CALL_ACTIVE          3
#define CELLRADIO_CALL_PROGRESSING     4
#define CELLRADIO_CALL_ALERTING        5
#define CELLRADIO_CALL_HELD            6
#define CELLRADIO_CALL_WAITING         7
#define CELLRADIO_CALL_DISCONNECTING   8
#define CELLRADIO_CALL_ENDED           9
#define CELLRADIO_CALL_SETUP           10

typedef struct _CELLRADIO_CALL
{
    UCHAR Id;
    UCHAR State;
    UCHAR Incoming;
    CHAR Number[CELLRADIO_NUMBER_LENGTH + 1];
} CELLRADIO_CALL, *PCELLRADIO_CALL;

/* An address of 4 or 16 bytes, in the order of the network. A phone's own data connection has 4. */
typedef struct _CELLRADIO_ADDRESSES
{
    UCHAR Connected;
    UCHAR PrefixLength;
    UCHAR Address[16];
    UCHAR Gateway[16];
    UCHAR NameServers[2][16];
    ULONG PacketMaximum;
} CELLRADIO_ADDRESSES, *PCELLRADIO_ADDRESSES;

typedef struct _CELLRADIO_STATUS
{
    ULONG Registration;
    ULONG Radio;
    ULONG CountryCode;
    ULONG NetworkCode;
    CHAR Operator[CELLRADIO_NAME_LENGTH];
    CHAR OwnNumber[CELLRADIO_NUMBER_LENGTH + 1]; /* As the SIM card has it, empty = not known */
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
    UCHAR Muted;                        /* The other side of the call does not hear the microphone */
    CELLRADIO_ADDRESSES Data;
    CELLRADIO_CALL Calls[CELLRADIO_CALL_COUNT];
    /* The last requests the radio has answered, and their errors, 0 = success */
    ULONG RequestDone[CELLRADIO_REQUEST_CLASSES];
    ULONG RequestError[CELLRADIO_REQUEST_CLASSES];
    /* Messages that IOCTL_CELLRADIO_READ_MESSAGE will return */
    ULONG MessageCount;
} CELLRADIO_STATUS, *PCELLRADIO_STATUS;

typedef enum _CELLRADIO_REQUEST_KIND
{
    CellRadioDial,
    CellRadioAnswer,
    CellRadioEnd,
    CellRadioSendMessage,
    /* The keys of Number, one after the other, to the other side of the call */
    CellRadioSendTones,
    /* Turns the microphone off, or on again if Call is zero. Without a call it is refused, and each call starts with it on. */
    CellRadioMute
} CELLRADIO_REQUEST_KIND;

typedef struct _CELLRADIO_REQUEST
{
    ULONG Kind;
    ULONG Call;
    CHAR Number[CELLRADIO_NUMBER_LENGTH + 1];
    UCHAR Length;
    /* A message to send, as 3GPP TS 23.040 describes it, behind the address of the service center */
    UCHAR Pdu[CELLRADIO_PDU_MAXIMUM];
} CELLRADIO_REQUEST, *PCELLRADIO_REQUEST;

/* A received message, without the service center */
typedef struct _CELLRADIO_MESSAGE
{
    UCHAR Length;
    UCHAR Pdu[CELLRADIO_PDU_MAXIMUM];
} CELLRADIO_MESSAGE, *PCELLRADIO_MESSAGE;

/* Returns CELLRADIO_STATUS */
#define IOCTL_CELLRADIO_GET_STATUS     CTL_CODE(FILE_DEVICE_NETWORK, 0x900, METHOD_BUFFERED, FILE_READ_ACCESS)
/* Takes CELLRADIO_REQUEST and returns its number, a ULONG. One of each class at a time. */
#define IOCTL_CELLRADIO_REQUEST        CTL_CODE(FILE_DEVICE_NETWORK, 0x901, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
/* Returns the oldest CELLRADIO_MESSAGE and forgets it */
#define IOCTL_CELLRADIO_READ_MESSAGE   CTL_CODE(FILE_DEVICE_NETWORK, 0x902, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
/* Takes the number of a state, a ULONG, and returns that of the current one as soon as it is another. Start with 0. */
#define IOCTL_CELLRADIO_WAIT           CTL_CODE(FILE_DEVICE_NETWORK, 0x903, METHOD_BUFFERED, FILE_READ_ACCESS)
