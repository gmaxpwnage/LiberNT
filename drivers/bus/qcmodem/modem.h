/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages between this processor and the modem: shared memory, channels, router and services
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <libernt/drivers/qcwlanif.h>
#include "ipa.h"
#include "cell.h"

/* One thread owns a QCM_LINK. Everything in link.c, router.c, services.c and wlanfw.c runs on it. */

#define QCM_NODE_LOCAL              1
#define QCM_NODE_MODEM              0
#define QCM_NODE_AUDIO              5
#define QCM_PORT_CONTROL            0xfffffffeUL
#define QCM_PORT_FIRST              0x4000
#define QCM_PORT_COUNT              48
#define QCM_MESSAGE_MAXIMUM         0x2100
/* The audio processor announces 116 */
#define QCM_BUFFER_COUNT            128
#define QCM_STORAGE_COUNT           4
#define QCM_WRITTEN_COUNT           16
#define QCM_WRITTEN_SIZE            0x40000
#define QCM_NAME_LENGTH             128

/* Kinds of router packets. The control packets repeat the kind in their first word. */
#define QCM_PACKET_DATA             1
#define QCM_PACKET_HELLO            2
#define QCM_PACKET_NEW_SERVICE      4
#define QCM_PACKET_SERVICE_GONE     5
#define QCM_PACKET_CLIENT_GONE      6
#define QCM_PACKET_RESUME           7

/* Kinds of service messages */
#define QCM_REQUEST                 0
#define QCM_RESPONSE                2
#define QCM_INDICATION              4

#define QCM_TAG_RESULT              2

#define QCM_SERVICE_ENGINE          49
#define QCM_SERVICE_SENSORS         400

typedef struct _QCM_LINK QCM_LINK, *PQCM_LINK;

typedef
VOID
(*PQCM_PORT_ROUTINE)(
    _Inout_ PQCM_LINK Link,
    _Inout_opt_ PVOID Context,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length);

typedef struct _QCM_PORT
{
    PQCM_PORT_ROUTINE Routine;
    PVOID Context;
} QCM_PORT, *PQCM_PORT;

/* A receive buffer the other side has announced for a channel */
typedef struct _QCM_BUFFER
{
    ULONG Id;
    ULONG Size;
    BOOLEAN Known;
    BOOLEAN Lent;
} QCM_BUFFER, *PQCM_BUFFER;

typedef struct _QCM_PACKET
{
    struct _QCM_PACKET *Next;
    ULONG Length;
    ULONG Data[ANYSIZE_ARRAY];
} QCM_PACKET, *PQCM_PACKET;

/* One of the modem's storage areas. Data is a copy in memory: what the modem writes never reaches the disk. */
typedef struct _QCM_STORAGE
{
    PCSTR Path;
    PUCHAR Data;
    ULONG Size;
} QCM_STORAGE, *PQCM_STORAGE;

typedef struct _QCM_FILE
{
    CHAR Name[QCM_NAME_LENGTH];
    PUCHAR Data;
    ULONG Size;
} QCM_FILE, *PQCM_FILE;

/* A running file transfer */
typedef struct _QCM_TRANSFER
{
    const UCHAR *Data;
    PQCM_FILE Written;
    ULONG Peer;
    ULONG Length;
    ULONG BlockSize;
    ULONG Window;
    ULONG Position;
    ULONG Block;
} QCM_TRANSFER, *PQCM_TRANSFER;

/* Registers of the modem processor and of what powers it */
typedef struct _QCM_HARDWARE
{
    PUCHAR Core;
    PUCHAR Status;
    PUCHAR Restart;
    PUCHAR PowerSync;
    PUCHAR AlternateReset;
    PUCHAR Clocks;
    PUCHAR PowerRequests;
    PUCHAR PowerMailbox;
} QCM_HARDWARE, *PQCM_HARDWARE;

/* What the sound chips are reached with. Without them, calls stay silent. */
typedef struct _QCM_SOUND
{
    PUCHAR Bus;
    /* Two tiles of the pin controller, and the one of the audio processor */
    PUCHAR PinsNorth;
    PUCHAR PinsWest;
    PUCHAR AudioPins;
    /* Microphone supply in the power chip */
    PUCHAR BiasRead;
    PUCHAR BiasWrite;
    BOOLEAN Tried;
    /* Earpiece and microphone, then the loudspeaker */
    BOOLEAN Ready;
    BOOLEAN SpeakerReady;
    /* The other side of the call does not hear the microphone */
    BOOLEAN Muted;
} QCM_SOUND, *PQCM_SOUND;

/* Memory that changes its owner. Mapped uncached. */
typedef struct _QCM_MEMORY
{
    PUCHAR Address;
    ULONG64 Physical;
    ULONG Size;
} QCM_MEMORY, *PQCM_MEMORY;

#define QCM_ELF_MAGIC               0x464c457f
#define QCM_ELF_LOAD                1
#define QCM_ELF_KIND(Flags)         (((Flags) >> 24) & 7)
#define QCM_ELF_HASHES              2

typedef struct _QCM_ELF_HEADER
{
    UCHAR Identity[16];
    USHORT Type;
    USHORT Machine;
    ULONG Version;
    ULONG Entry;
    ULONG Parts;
    ULONG Sections;
    ULONG Flags;
    USHORT HeaderSize;
    USHORT PartSize;
    USHORT PartCount;
    USHORT Reserved[3];
} QCM_ELF_HEADER, *PQCM_ELF_HEADER;

typedef struct _QCM_ELF_PART
{
    ULONG Type;
    ULONG Offset;
    ULONG Virtual;
    ULONG Physical;
    ULONG FileSize;
    ULONG MemorySize;
    ULONG Flags;
    ULONG Alignment;
} QCM_ELF_PART, *PQCM_ELF_PART;

C_ASSERT(sizeof(QCM_ELF_HEADER) == 52);
C_ASSERT(sizeof(QCM_ELF_PART) == 32);

/* Who may use a piece of memory, as the secure firmware numbers them */
#define QCM_OWNER_LOCAL             0x0008      /* 3 */
#define QCM_OWNER_MODEM             0x8000      /* 15 */
#define QCM_OWNER_WIFI              0x1000000   /* 24 */
#define QCM_OWNER_WIFI_COPY         0x2000000   /* 25 */

typedef enum _QCM_WIFI_STATE
{
    QcmWifiAbsent,
    QcmWifiRegistering,
    QcmWifiMemory,
    QcmWifiMemoryReady,
    QcmWifiDescribing,
    QcmWifiBoardFile,
    QcmWifiCalibration,
    QcmWifiWaiting,
    QcmWifiReady,
    QcmWifiConfiguring,
    QcmWifiStarting,
    QcmWifiRunning,
    QcmWifiFailed
} QCM_WIFI_STATE;

typedef struct _QCM_WIFI_INFO
{
    ULONG Chip;
    ULONG Family;
    ULONG Board;
    ULONG System;
    ULONG Version;
    CHAR Build[64];
} QCM_WIFI_INFO, *PQCM_WIFI_INFO;

#define QCM_CHANNEL_COUNT           3
#define QCM_CHANNEL_ROUTER          0
#define QCM_CHANNEL_AUDIO           1
#define QCM_CHANNEL_RPC             2
#define QCM_ROUTER_NAME             "IPCRTR"

typedef struct _QCM_CHANNEL
{
    ULONG Remote;
    ULONG Local;
    ULONG NextBuffer;
    BOOLEAN BufferAsked;
    QCM_BUFFER Buffers[QCM_BUFFER_COUNT];
    PQCM_PACKET FirstPacket;
    PQCM_PACKET LastPacket;
    ULONG PartLength;
    ULONG Part[QCM_MESSAGE_MAXIMUM / sizeof(ULONG)];
} QCM_CHANNEL, *PQCM_CHANNEL;

/* Services of the audio processor */
#define QCM_AUDIO_PORTS             4
#define QCM_AUDIO_STREAMS           7       /* Samples in memory */
#define QCM_AUDIO_DEVICES           8       /* Take them to a port */
#define QCM_AUDIO_VOICE             9       /* The call */
#define QCM_AUDIO_VOICE_STREAM      10      /* What goes to and comes from the modem */
#define QCM_AUDIO_VOICE_DEVICE      11      /* What goes to and comes from the ports */
#define QCM_AUDIO_RESULT            0x000110e8

/* The Pixel 3a has its amplifiers on the second TDM bus */
#define QCM_PORT_SPEAKER            0x9010
#define QCM_SPEAKER_BITS            32
#define QCM_SAMPLE_RATE             48000

/* What a call needs from the audio processor, in this order. Up to "running" it is set up, after it everything is undone. */
typedef enum _QCM_AUDIO_STEP
{
    QcmAudioIdle,
    QcmAudioSpeakerClock,
    QcmAudioMicrophoneClock,
    QcmAudioGroup,
    QcmAudioGroupOn,
    QcmAudioSpeaker,
    QcmAudioSpeakerSlots,
    QcmAudioMicrophone,
    QcmAudioMicrophoneSlots,
    QcmAudioSpeakerOn,
    QcmAudioMicrophoneOn,
    QcmAudioVoiceCreate,
    QcmAudioStreamCreate,
    QcmAudioShareControl,
    QcmAudioDeviceCreate,
    QcmAudioDeviceSpeakers,
    QcmAudioDeviceMicrophones,
    QcmAudioDeviceSpeaker,
    QcmAudioDeviceMicrophone,
    QcmAudioDeviceCommit,
    QcmAudioDeviceEnable,
    QcmAudioDeviceAttach,
    QcmAudioUnmute,
    QcmAudioVoiceStart,
    QcmAudioRunning,
    QcmAudioVoiceStop,
    QcmAudioDeviceDetach,
    QcmAudioDeviceDestroy,
    QcmAudioStreamDestroy,
    QcmAudioVoiceDestroy,
    QcmAudioMicrophoneOff,
    QcmAudioSpeakerOff,
    QcmAudioGroupOff,
    QcmAudioMicrophoneClockOff,
    QcmAudioSpeakerClockOff,
    QcmAudioStepCount
} QCM_AUDIO_STEP;

typedef struct _QCM_AUDIO
{
    QCM_AUDIO_STEP Step;
    BOOLEAN Waiting;
    ULONG Since;
    /* The audio processor's numbers for the parts of the call */
    USHORT Voice;
    USHORT Stream;
    USHORT Device;
} QCM_AUDIO, *PQCM_AUDIO;

/* What the loudspeaker needs to play samples from memory. Again set up to "running", and undone after it. */
typedef enum _QCM_PLAYBACK_STEP
{
    QcmPlaybackIdle,
    QcmPlaybackClock,
    QcmPlaybackPort,
    QcmPlaybackSlots,
    QcmPlaybackPortOn,
    QcmPlaybackDeviceOpen,
    QcmPlaybackMap,
    QcmPlaybackStreamOpen,
    QcmPlaybackConnect,
    QcmPlaybackFormat,
    QcmPlaybackRun,
    QcmPlaybackRunning,
    QcmPlaybackPause,
    QcmPlaybackFlush,
    QcmPlaybackStreamClose,
    QcmPlaybackDeviceClose,
    QcmPlaybackUnmap,
    QcmPlaybackPortOff,
    QcmPlaybackClockOff,
    QcmPlaybackStepCount
} QCM_PLAYBACK_STEP;

#define QCM_PLAYBACK_HAS_CLOCK      0x01
#define QCM_PLAYBACK_HAS_PORT       0x02
#define QCM_PLAYBACK_HAS_DEVICE     0x04
#define QCM_PLAYBACK_HAS_MEMORY     0x08
#define QCM_PLAYBACK_HAS_STREAM     0x10

/* One channel of signed 32-bit samples */
#define QCM_PLAYBACK_BITS           32
#define QCM_PLAYBACK_PERIOD_SAMPLES (QCM_SAMPLE_RATE / 100)
#define QCM_PLAYBACK_PERIOD_BYTES   (QCM_PLAYBACK_PERIOD_SAMPLES * sizeof(LONG))
#define QCM_PLAYBACK_PERIODS        4
#define QCM_PLAYBACK_MEMORY_SIZE    0x2000

typedef struct _QCM_PLAYBACK
{
    /* Set by the owner: memory for the samples, address bits that name the stream of the audio processor, and who has the samples */
    QCM_MEMORY Memory;
    ULONG64 AddressBits;
    VOID (*Render)(_In_ PVOID Context, _Out_writes_(Count) PLONG Samples, _In_ ULONG Count);
    PVOID Context;
    BOOLEAN Wanted;

    QCM_PLAYBACK_STEP Step;
    BOOLEAN Waiting;
    BOOLEAN Failed;
    BOOLEAN WriteFailed;
    BOOLEAN SpeakerOn;
    BOOLEAN Primed;
    ULONG Since;
    ULONG LastWanted;
    ULONG Has;
    /* The command that is not answered yet, 0 if any answer will do */
    ULONG Code;
    /* The audio processor's numbers for the device and the memory */
    USHORT Device;
    ULONG Map;
    ULONG Next;
    ULONG Queued;
    ULONG Periods;
} QCM_PLAYBACK, *PQCM_PLAYBACK;

typedef enum _QCM_RPC_STEP
{
    QcmRpcIdle,
    QcmRpcJoin,
    QcmRpcOpenModule,
    QcmRpcRegister,
    QcmRpcListen,
    QcmRpcRunning,
    QcmRpcFailed
} QCM_RPC_STEP;

#define QCM_RPC_BUFFER_SIZE         0x10000
#define QCM_RPC_MEMORY_SIZE         (0x1000 + 2 * QCM_RPC_BUFFER_SIZE)
#define QCM_RPC_FILE_COUNT          192
#define QCM_RPC_FILE_LIMIT          0x40000
#define QCM_RPC_OPEN_COUNT          16

typedef struct _QCM_RPC_OPENED
{
    PQCM_FILE File;
    ULONG Position;
} QCM_RPC_OPENED, *PQCM_RPC_OPENED;

/* The sensor programs of the audio processor ask this side for their settings */
typedef struct _QCM_RPC
{
    /* Set by the owner: memory, address bits that name the stream, and the settings */
    QCM_MEMORY Memory;
    ULONG64 AddressBits;
    QCM_FILE Files[QCM_RPC_FILE_COUNT];

    QCM_RPC_STEP Step;
    ULONG Number;
    ULONG Attempts;
    ULONG Since;
    QCM_RPC_OPENED Opened[QCM_RPC_OPEN_COUNT];
    CHAR Folder[16];
    ULONG FolderNext;
    UCHAR Request[QCM_RPC_BUFFER_SIZE];
    UCHAR Reply[QCM_RPC_BUFFER_SIZE];
} QCM_RPC, *PQCM_RPC;

typedef enum _QCM_SENSOR_TYPE
{
    QcmSensorAccelerometer,
    QcmSensorGyroscope,
    QcmSensorCompass,
    QcmSensorPressure,
    QcmSensorLight,
    QcmSensorProximity,
    QcmSensorCount
} QCM_SENSOR_TYPE;

#define QCM_SENSOR_VALUES           8

typedef struct _QCM_SENSOR
{
    BOOLEAN Found;
    ULONG64 Number[2];
    /* Samples in a second, 0 if off. Wanted is set by the owner, any number but 0 for a sensor that only tells changes. */
    volatile ULONG Wanted;
    ULONG Running;
    ULONG Samples;
    ULONG Values[QCM_SENSOR_VALUES];
} QCM_SENSOR, *PQCM_SENSOR;

typedef struct _QCM_SENSORS
{
    /* Set by the owner. The values are floating point numbers, see QcmFloatToNumber. */
    VOID (*Sample)(_In_opt_ PVOID Context, _In_ ULONG Sensor, _In_reads_(Count) const ULONG *Values, _In_ ULONG Count);
    PVOID Context;

    ULONG LocalPort;
    ULONG Port;
    QCM_SENSOR Sensors[QcmSensorCount];
} QCM_SENSORS, *PQCM_SENSORS;

/* The processor at the other end of a link: its numbers in the shared memory, its doorbell bits, and who handles what it sends */
typedef struct _QCM_PEER
{
    USHORT Host;
    USHORT Node;
    USHORT CrashItem;
    USHORT SignalsOutItem;
    USHORT SignalsInItem;
    ULONG RingChannels;
    ULONG RingSignals;
    /* Name of the signals besides those about a crash */
    PCSTR Signals;
    /* The first one is the router's */
    struct
    {
        PCSTR Name;
        VOID (*Receive)(_Inout_ PQCM_LINK Link, _In_reads_bytes_(Length) const ULONG *Message, _In_ ULONG Length);
    } Channels[QCM_CHANNEL_COUNT];
    /* The router is there and wants to know what this side offers */
    VOID (*Offer)(_Inout_ PQCM_LINK Link);
    VOID (*ServiceArrived)(_Inout_ PQCM_LINK Link, _In_ ULONG Service, _In_ ULONG Instance, _In_ ULONG Port);
    VOID (*SignalsChanged)(_Inout_ PQCM_LINK Link, _In_ ULONG Signals);
    VOID (*Failed)(_Inout_ PQCM_LINK Link, _In_z_ PCSTR Reason);
    /* It has requested its own power now. May be NULL. */
    VOID (*PowersItself)(_Inout_ PQCM_LINK Link);
} QCM_PEER;

struct _QCM_LINK
{
    const QCM_PEER *Peer;

    /* Set by the owner before QcmModemStart */
    QCM_HARDWARE Hardware;
    QCM_MEMORY BootMemory;
    QCM_MEMORY FirmwareMemory;
    QCM_MEMORY WifiMemory;
    QCM_MEMORY Exchange;
    BOOLEAN Google;

    /* Set by the owner before QcmLinkOpen. The mappings are uncached. */
    PUCHAR SharedMemory;
    ULONG SharedMemorySize;
    volatile ULONG *Lock;
    volatile ULONG *Doorbell;
    PUCHAR Area;
    ULONG64 AreaPhysical;
    ULONG AreaSize;
    QCM_STORAGE Storage[QCM_STORAGE_COUNT];
    PVOID Owner;

    /* Shared memory */
    PUCHAR Section;
    ULONG SectionSize;
    volatile ULONG *Pointers;
    volatile ULONG *ToModem;
    volatile ULONG *FromModem;
    ULONG ToModemSize;
    ULONG FromModemSize;
    volatile ULONG *SignalsIn;
    volatile ULONG *SignalsOut;
    ULONG Head;
    ULONG LastSignals;
    ULONG LastOwnSignals;

    QCM_CHANNEL Channels[QCM_CHANNEL_COUNT];

    /* Sound, only in the link to the audio processor */
    QCM_AUDIO Audio;
    QCM_SOUND Sound;
    QCM_PLAYBACK Playback;
    /* Without this the sensors do not start */
    PQCM_RPC Rpc;
    QCM_SENSORS Sensors;
    ULONG Command[(QCM_MESSAGE_MAXIMUM + 16) / sizeof(ULONG)];

    /* Router and services */
    QCM_PORT Ports[QCM_PORT_COUNT];
    USHORT Transaction;
    QCM_FILE Written[QCM_WRITTEN_COUNT];
    ULONG NotifierLocalPort;

    /* The packet engine, there if its registers are set */
    IPA_DEVICE Ipa;
    ULONG EngineLocalPort;
    ULONG EngineListener;
    ULONG EngineAnswerPort;
    ULONG EnginePort;
    BOOLEAN EngineDescribed;
    BOOLEAN EngineModemComplete;
    BOOLEAN EngineReady;

    QCM_CELL Cell;

    /* Wi-Fi firmware */
    QCM_WIFI_STATE WifiState;
    ULONG WifiLocalPort;
    ULONG WifiPort;
    BOOLEAN WifiMemorySeen;
    ULONG BoardSent;
    QCM_WIFI_INFO WifiInfo;
};

/* A service message under construction */
typedef struct _QCM_QMI
{
    ULONG Length;
    UCHAR Data[1024];
} QCM_QMI, *PQCM_QMI;

/* Provided by the owner of the link */

VOID
QcmRingDoorbell(
    _In_ PQCM_LINK Link,
    _In_ ULONG Bits);

/* Reads a firmware file into uncached memory */
NTSTATUS
QcmLoadFile(
    _In_ PQCM_LINK Link,
    _In_z_ PCSTR Name,
    _Out_writes_bytes_(Capacity) PUCHAR Buffer,
    _In_ ULONG Capacity,
    _Out_ PULONG Size);

/* Returns the first result of the secure firmware, 0 = success */
LONG64
QcmSecureCall(
    _In_ ULONG64 Function,
    _In_ ULONG64 Description,
    _In_reads_(5) const ULONG64 *Arguments);

VOID
QcmWifiChanged(
    _Inout_ PQCM_LINK Link);

const UCHAR *
QcmFindFile(
    _In_ PQCM_LINK Link,
    _In_z_ PCSTR Name,
    _Out_ PULONG Size);

VOID
QcmServiceArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Service,
    _In_ ULONG Instance,
    _In_ ULONG Port);

VOID
QcmModemFailed(
    _Inout_ PQCM_LINK Link,
    _In_z_ PCSTR Reason);

/* The cellular state is different. Called often, so keep it short. */
VOID
QcmCellChanged(
    _Inout_ PQCM_LINK Link);

/* A text message as 3GPP TS 23.040 describes it, without the service center. Returns FALSE if there is no room for it. */
BOOLEAN
QcmCellMessage(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Pdu,
    _In_ ULONG Length);

/* The modem has answered the request of a client: 0 = success */
VOID
QcmCellRequestDone(
    _Inout_ PQCM_LINK Link,
    ULONG Class,
    _In_ ULONG Error);

/* link.c */

extern const QCM_PEER QcmModemPeer;

/* Copies and clears with aligned accesses only, as device memory needs it */
VOID
QcmCopy(
    _Out_writes_bytes_(Length) PVOID To,
    _In_reads_bytes_(Length) const VOID *From,
    _In_ ULONG Length);

VOID
QcmClear(
    _Out_writes_bytes_(Length) PVOID To,
    _In_ ULONG Length);

NTSTATUS
QcmLinkDescribeGoogleBoard(
    _Inout_ PQCM_LINK Link);

NTSTATUS
QcmLinkPrepare(
    _Inout_ PQCM_LINK Link);

NTSTATUS
QcmLinkOpen(
    _Inout_ PQCM_LINK Link);

VOID
QcmLinkClose(
    _Inout_ PQCM_LINK Link);

/* Returns TRUE if there may be more to do */
BOOLEAN
QcmLinkPoll(
    _Inout_ PQCM_LINK Link);

/* Sets the signals about the packet engine */
VOID
QcmLinkSignal(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Signals);

NTSTATUS
QcmLinkQueue(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Channel,
    _In_reads_bytes_(HeaderLength) const VOID *Header,
    _In_ ULONG HeaderLength,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

/* sensors.c */

VOID
QcmSensorsArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port);

VOID
QcmSensorsPoll(
    _Inout_ PQCM_LINK Link);

ULONG
QcmNumberToFloat(
    _In_ ULONG Number);

LONG
QcmFloatToNumber(
    _In_ ULONG Float,
    _In_ ULONG Scale);

/* rpc.c */

VOID
QcmRpcReceive(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const ULONG *Message,
    _In_ ULONG Length);

VOID
QcmRpcPoll(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Milliseconds);

/* The name starts below the folder of the settings, as in "registry/power" */
NTSTATUS
QcmRpcAddFile(
    _Inout_ PQCM_RPC Rpc,
    _In_z_ PCSTR Name,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size);

VOID
QcmRpcFreeFiles(
    _Inout_ PQCM_RPC Rpc);

ULONG
QcmRpcHandle(
    _Inout_ PQCM_RPC Rpc,
    _In_ ULONG Module,
    _In_ ULONG Scalars,
    _In_reads_bytes_(Length) PUCHAR Request,
    _In_ ULONG Length,
    _Out_writes_bytes_(QCM_RPC_BUFFER_SIZE) PUCHAR Reply,
    _Out_ PULONG ReplyLength);

/* router.c */

VOID
QcmRouterReceive(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const ULONG *Packet,
    _In_ ULONG Length);

NTSTATUS
QcmRouterSend(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Kind,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

ULONG
QcmRouterOpenPort(
    _Inout_ PQCM_LINK Link,
    _In_ PQCM_PORT_ROUTINE Routine,
    _In_opt_ PVOID Context);

VOID
QcmRouterClosePort(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG LocalPort);

VOID
QcmRouterOffer(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Service,
    _In_ ULONG Instance,
    _In_ ULONG LocalPort);

VOID
QcmQmiStart(
    _Out_ PQCM_QMI Message,
    _In_ UCHAR Kind,
    _In_ USHORT Transaction,
    _In_ USHORT Id);

VOID
QcmQmiAdd(
    _Inout_ PQCM_QMI Message,
    _In_ UCHAR Tag,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

VOID
QcmQmiAddResult(
    _Inout_ PQCM_QMI Message,
    _In_ BOOLEAN Success);

NTSTATUS
QcmQmiSend(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG LocalPort,
    _In_ ULONG RemotePort,
    _In_ const QCM_QMI *Message);

BOOLEAN
QcmQmiParse(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _Out_ PUCHAR Kind,
    _Out_ PUSHORT Transaction,
    _Out_ PUSHORT Id);

const UCHAR *
QcmQmiFind(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length,
    _In_ UCHAR Tag,
    _In_ ULONG Minimum,
    _Out_opt_ PULONG Size);

/* services.c */

/* Offers the list of the parts of the other processors */
VOID
QcmRegistryOffer(
    _Inout_ PQCM_LINK Link);

VOID
QcmModemServiceArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Service,
    _In_ ULONG Instance,
    _In_ ULONG Port);

VOID
QcmServicesStart(
    _Inout_ PQCM_LINK Link);

VOID
QcmServicesStop(
    _Inout_ PQCM_LINK Link);

VOID
QcmNotifierArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port);

/* start.c */

NTSTATUS
QcmModemStart(
    _Inout_ PQCM_LINK Link);

/* Gives back the power that was only requested to start the modem */
VOID
QcmModemPowersItself(
    _Inout_ PQCM_LINK Link);

NTSTATUS
QcmSetOwners(
    _In_ PQCM_LINK Link,
    _In_ ULONG64 Physical,
    _In_ ULONG Size,
    _In_ ULONG From,
    _In_ ULONG To);

/* Registers of a power supply, from its address */
#define QCM_SUPPLY_ENABLE           4
#define QCM_SUPPLY_MODE             8
#define QCM_SUPPLY_FULL_POWER       7

VOID
QcmSleep(
    _In_ ULONG Milliseconds);

NTSTATUS
QcmRequestPower(
    _In_ PQCM_LINK Link,
    _In_ ULONG Resource,
    _In_ ULONG Value);

NTSTATUS
QcmAnnounceImage(
    _In_ PQCM_LINK Link,
    _In_z_ PCSTR Name);

NTSTATUS
QcmSetRadioPower(
    _In_ PQCM_LINK Link,
    _In_ BOOLEAN On);

/* wlanfw.c */

VOID
QcmWifiArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port);

/* Valid once the firmware is ready. The state becomes QcmWifiRunning when the firmware has started its pipes. */
NTSTATUS
QcmWifiEnable(
    _Inout_ PQCM_LINK Link,
    _In_ const QCWLAN_SETUP *Setup);

VOID
QcmWifiDisable(
    _Inout_ PQCM_LINK Link);

NTSTATUS
QcmWifiSend(
    _Inout_ PQCM_LINK Link,
    _In_ const QCM_QMI *Message);

/* image.c */

NTSTATUS
QcmStartImage(
    _In_ PQCM_LINK Link,
    _In_ ULONG Image,
    _In_z_ PCSTR Name,
    _In_ const QCM_MEMORY *Memory,
    _In_ const QCM_MEMORY *Scratch);

/* ipalink.c */

NTSTATUS
QcmEngineStart(
    _Inout_ PQCM_LINK Link);

VOID
QcmEngineSignals(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Signals);

VOID
QcmEngineOffer(
    _Inout_ PQCM_LINK Link);

VOID
QcmEngineArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port);

/* cell.c */

VOID
QcmCellOffer(
    _Inout_ PQCM_LINK Link);

VOID
QcmCellArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Number,
    _In_ ULONG Port);

VOID
QcmCellPoll(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Milliseconds);

VOID
QcmCellSet(
    _Inout_ PQCM_LINK Link,
    _In_ const QCCELL_SETTINGS *Settings);

VOID
QcmCellStop(
    _Inout_ PQCM_LINK Link);

NTSTATUS
QcmCellDial(
    _Inout_ PQCM_LINK Link,
    _In_z_ PCSTR Number);

NTSTATUS
QcmCellAnswer(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Call);

NTSTATUS
QcmCellEnd(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Call);

/* The keys 0 to 9, * and # */
NTSTATUS
QcmCellSendTones(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Call,
    _In_z_ PCSTR Keys);

NTSTATUS
QcmCellSendMessage(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const UCHAR *Pdu,
    _In_ ULONG Length);

/* audio.c */

/* Starts the audio processor. Its link has the hardware, the shared memory, the lock and the doorbell of the modem's. */
NTSTATUS
QcmAudioStart(
    _Inout_ PQCM_LINK Link,
    _In_ const QCM_MEMORY *Firmware,
    _In_ const QCM_MEMORY *Scratch);

VOID
QcmAudioPoll(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN Call,
    _In_ ULONG Milliseconds);

NTSTATUS
QcmAudioSend(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Service,
    _In_ USHORT Port,
    _In_ ULONG Token,
    _In_ ULONG Code,
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length);

VOID
QcmAudioSpeakerClockSwitch(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN On);

VOID
QcmAudioDescribeSpeaker(
    _Inout_ PQCM_LINK Link);

VOID
QcmAudioDescribeSpeakerSlots(
    _Inout_ PQCM_LINK Link);

VOID
QcmAudioSpeakerSwitch(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN On);

/* playback.c */

BOOLEAN
QcmPlaybackPoll(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN Allowed,
    _In_ ULONG Milliseconds);

/* The link ends. The audio processor is no longer asked. */
VOID
QcmPlaybackAbandon(
    _Inout_ PQCM_LINK Link);

VOID
QcmPlaybackReceive(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Code,
    _In_reads_(Count) const ULONG *Data,
    _In_ ULONG Count);

/* i2c.c */

NTSTATUS
QcmBusOpen(
    _In_ PUCHAR Bus);

NTSTATUS
QcmChipRead(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip,
    _In_ ULONG Register,
    _Out_ PULONG Value);

NTSTATUS
QcmChipWrite(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip,
    _In_ ULONG Register,
    _In_ ULONG Value);

/* powerchip.c */

#define QCM_POWER_CHANNELS          512
#define QCM_POWER_READ_SPACING      0x80
#define QCM_POWER_WRITE_SPACING     0x10000
#define QCM_POWER_BLOCK_BIAS        0x3f1

ULONG
QcmFindPowerChannel(
    _In_ PUCHAR Core,
    _In_ PUCHAR Settings,
    _In_ ULONG Block);

NTSTATUS
QcmPowerChange(
    _In_ PUCHAR ReadChannel,
    _In_ PUCHAR WriteChannel,
    _In_ UCHAR Register,
    _In_ UCHAR Mask,
    _In_ UCHAR Value);

/* sound.c */

#define QCM_PINS_NORTH              0x500000
#define QCM_PINS_NORTH_SPAN         0x45000
#define QCM_PINS_WEST               0x100000
#define QCM_PINS_WEST_SPAN          0x11000
#define QCM_AUDIO_PINS_SPAN         0xc000

VOID
QcmSoundPrepare(
    _Inout_ PQCM_LINK Link);

VOID
QcmSoundSwitch(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN On);

/* Also before the call has sound */
NTSTATUS
QcmSoundMute(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN Muted);

/* The clock of the port must run */
VOID
QcmSpeakerSwitch(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN On);
