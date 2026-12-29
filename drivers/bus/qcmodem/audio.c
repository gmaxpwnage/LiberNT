/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Starts the audio processor and exchanges messages with its services
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_IMAGE_AUDIO             1
#define QCM_AUDIO_TIMEOUT           2000

/* A message: kind and header size, total size, sender, receiver, a number that comes back, and what it is about */
#define QCM_AUDIO_HEADER            20
#define QCM_AUDIO_KIND_COMMAND      (0x0200 | (QCM_AUDIO_HEADER / 4) << 4)
#define QCM_AUDIO_DOMAIN_AUDIO      4
#define QCM_AUDIO_DOMAIN_LOCAL      5

/* Commands to the ports */
#define QCM_PORT_START              0x000100e5
#define QCM_PORT_STOP               0x000100e6
#define QCM_PORT_SET                0x000100ef
#define QCM_PORTS_SET               0x000100f3
#define QCM_MODULE_PORT             0x0001020c
#define QCM_MODULE_GROUP            0x00010254
#define QCM_MODULE_SLOTS            0x0001028a
#define QCM_MODULE_CLOCK            0x0001028f
#define QCM_SETTING_GROUP_ENABLE    0x00010256
#define QCM_SETTING_CLOCK           0x00010290
#define QCM_SETTING_SLOTS           0x00010297
#define QCM_SETTING_PORT            0x0001029d
#define QCM_SETTING_GROUP           0x0001029e

/* Commands for calls */
#define QCM_VOICE_DESTROY           0x0001003c
#define QCM_VOICE_DEVICE_ENABLE     0x000100c6
#define QCM_VOICE_CREATE            0x000110ff
#define QCM_VOICE_STREAM_CREATE     0x00011140
#define QCM_VOICE_START             0x00011190
#define QCM_VOICE_STOP              0x00011192
#define QCM_VOICE_ATTACH_DEVICE     0x0001123e
#define QCM_VOICE_DETACH_DEVICE     0x0001123f
#define QCM_VOICE_VOLUME            0x000112c2
#define QCM_VOICE_SHARED_CONTROL    0x00011327
#define QCM_VOICE_MUTE              0x0001138b
#define QCM_VOICE_DEVICE_CREATE     0x00013169
#define QCM_VOICE_DEVICE_COMMIT     0x00013198
#define QCM_VOICE_SET               0x0001133d
#define QCM_MODULE_VOICE            0x0001316e
#define QCM_SETTING_MICROPHONE      0x00013253
#define QCM_SETTING_SPEAKER         0x00013254
#define QCM_SETTING_MICROPHONES     0x0001328e
#define QCM_SETTING_SPEAKERS        0x0001328f
#define QCM_VOICE_TOPOLOGY_NONE     0x00010f70
#define QCM_VOICE_CALIBRATION_NONE  0x0001135e
#define QCM_VOICE_ECHO_INTERNAL     0x00010f7c
#define QCM_VOICE_NO_PORT           0xffff

/* The modem finds the call by this name: the first subscription's */
#define QCM_VOICE_NAME              "11C05000"

/* The Pixel 3a has its microphones on the first TDM bus. Both buses run with 8 slots of 32 bits. */
#define QCM_PORT_MICROPHONE         0x9001
#define QCM_GROUP_MICROPHONE        0x9101
#define QCM_CLOCK_MICROPHONE        0x200
#define QCM_CLOCK_SPEAKER           0x202
#define QCM_CLOCK_RATE              12288000
#define QCM_CLOCK_INVERTED          4
#define QCM_SLOTS                   8
#define QCM_SLOT_BITS               32
#define QCM_MICROPHONE_BITS         16
#define QCM_NO_SLOT                 0xffff
#define QCM_CENTER                  3

NTSTATUS
QcmAudioSend(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Service,
    _In_ USHORT Port,
    _In_ ULONG Token,
    _In_ ULONG Code,
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    ULONG Header[QCM_AUDIO_HEADER / sizeof(ULONG)];

    Header[0] = QCM_AUDIO_KIND_COMMAND | ((QCM_AUDIO_HEADER + Length) << 16);
    Header[1] = Service | (QCM_AUDIO_DOMAIN_LOCAL << 8);
    Header[2] = Service | (QCM_AUDIO_DOMAIN_AUDIO << 8) | ((ULONG)Port << 16);
    Header[3] = Token;
    Header[4] = Code;
    return QcmLinkQueue(Link, QCM_CHANNEL_AUDIO, Header, sizeof(Header), Data, Length);
}

/* A setting: module, number, size, then the value */
static
VOID
QcmAudioSet(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port,
    _In_ ULONG Module,
    _In_ ULONG Setting,
    _In_reads_bytes_(Length) const VOID *Value,
    _In_ ULONG Length)
{
    ULONG Words[4 + 3 + 16] = { 0 }, Total = 3 * sizeof(ULONG) + Length;
    /* The size, or the port and the size, then an address, which is not used */
    ASSERT(Length <= 16 * sizeof(ULONG));
    Words[0] = Port ? Port | (Total << 16) : Total;
    Words[4] = Module;
    Words[5] = Setting;
    Words[6] = Length;
    RtlCopyMemory(&Words[7], Value, Length);
    QcmAudioSend(Link, QCM_AUDIO_PORTS, 0, 0, Port ? QCM_PORT_SET : QCM_PORTS_SET, Words, 4 * sizeof(ULONG) + Total);
}

static
VOID
QcmAudioSetClock(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Clock,
    _In_ BOOLEAN On)
{
    ULONG Value[5] = { 1, Clock, On ? QCM_CLOCK_RATE : 0, QCM_CLOCK_INVERTED, On };

    QcmAudioSet(Link, 0, QCM_MODULE_CLOCK, QCM_SETTING_CLOCK, Value, sizeof(Value));
}

static
VOID
QcmAudioSetGroup(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN Enable)
{
    ULONG Value[2] = { QCM_GROUP_MICROPHONE | (Enable << 16) };

    /* The reference sends the size of the largest setting of a group */
    QcmAudioSet(Link, 0, QCM_MODULE_GROUP, QCM_SETTING_GROUP_ENABLE, Value, sizeof(ULONG));
}

static
VOID
QcmAudioDescribeGroup(
    _Inout_ PQCM_LINK Link)
{
    ULONG Value[11] = { 1, QCM_GROUP_MICROPHONE, QCM_PORT_MICROPHONE, 0, 0, 0, QCM_SLOTS, QCM_SAMPLE_RATE, QCM_SLOT_BITS,
                        QCM_SLOTS | (QCM_SLOT_BITS << 16), 0xff };

    QcmAudioSet(Link, 0, QCM_MODULE_GROUP, QCM_SETTING_GROUP, Value, sizeof(Value));
}

static
VOID
QcmAudioDescribePort(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port,
    _In_ ULONG Bits,
    _In_ ULONG Mask)
{
    /* One channel, linear samples. The sync signal comes from here, one bit long and one bit ahead. */
    ULONG Value[9] = { 1, 1, QCM_SAMPLE_RATE, Bits, 0, 1 | (QCM_SLOTS << 16), 0, 1 | (QCM_SLOT_BITS << 16), Mask };

    QcmAudioSet(Link, Port, QCM_MODULE_PORT, QCM_SETTING_PORT, Value, sizeof(Value));
}

static
VOID
QcmAudioDescribeSlots(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Port,
    _In_ ULONG Bits)
{
    USHORT Value[14] = { 1, 0, 1, (USHORT)Bits, 0, 0, 0, QCM_NO_SLOT, QCM_NO_SLOT, QCM_NO_SLOT, QCM_NO_SLOT, QCM_NO_SLOT, QCM_NO_SLOT, QCM_NO_SLOT };

    QcmAudioSet(Link, Port, QCM_MODULE_SLOTS, QCM_SETTING_SLOTS, Value, sizeof(Value));
}

VOID
QcmAudioSpeakerClockSwitch(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN On)
{
    QcmAudioSetClock(Link, QCM_CLOCK_SPEAKER, On);
}

VOID
QcmAudioDescribeSpeaker(
    _Inout_ PQCM_LINK Link)
{
    QcmAudioDescribePort(Link, QCM_PORT_SPEAKER, QCM_SPEAKER_BITS, 1);
}

VOID
QcmAudioDescribeSpeakerSlots(
    _Inout_ PQCM_LINK Link)
{
    QcmAudioDescribeSlots(Link, QCM_PORT_SPEAKER, QCM_SPEAKER_BITS);
}

VOID
QcmAudioSpeakerSwitch(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN On)
{
    ULONG Port = QCM_PORT_SPEAKER;

    QcmAudioSend(Link, QCM_AUDIO_PORTS, 0, 0, On ? QCM_PORT_START : QCM_PORT_STOP, &Port, sizeof(Port));
}

static
VOID
QcmAudioCreate(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Service,
    _In_ ULONG Code)
{
    CHAR Name[20] = QCM_VOICE_NAME;

    QcmAudioSend(Link, Service, 0, 0, Code, Name, sizeof(Name));
}

static
VOID
QcmAudioCreateDevice(
    _Inout_ PQCM_LINK Link)
{
#pragma pack(push, 1)
    struct
    {
        USHORT Direction;
        USHORT Microphone;
        ULONG MicrophoneTopology;
        USHORT Speaker;
        ULONG SpeakerTopology;
        ULONG Calibration;
        ULONG Echo;
        USHORT EchoPort;
        CHAR Name[20];
    } Value =
    {
        2, QCM_PORT_MICROPHONE, QCM_VOICE_TOPOLOGY_NONE, QCM_PORT_SPEAKER, QCM_VOICE_TOPOLOGY_NONE, QCM_VOICE_CALIBRATION_NONE,
        QCM_VOICE_ECHO_INTERNAL, QCM_VOICE_NO_PORT, ""
    };
#pragma pack(pop)

    C_ASSERT(sizeof(Value) == 44);
    QcmAudioSend(Link, QCM_AUDIO_VOICE_DEVICE, 0, 0, QCM_VOICE_DEVICE_CREATE, &Value, sizeof(Value));
}

/* Tells the device side of the call what the ports carry */
static
VOID
QcmAudioSetDevice(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Setting,
    _In_ ULONG First,
    _In_ ULONG Second,
    _In_ ULONG Third,
    _In_ ULONG Count)
{
    ULONG Words[4 + 3 + 5] = { 0 }, Size = (Count + 2) * sizeof(ULONG);

    Words[3] = 3 * sizeof(ULONG) + Size;
    Words[4] = QCM_MODULE_VOICE;
    Words[5] = Setting;
    Words[6] = Size;
    Words[7] = First;
    Words[8] = Second;
    if (Count == 3)
        Words[9] = Third;
    Words[7 + Count] = QCM_CENTER;
    QcmAudioSend(Link, QCM_AUDIO_VOICE_DEVICE, Link->Audio.Device, 0, QCM_VOICE_SET, Words, 4 * sizeof(ULONG) + Words[3]);
}

static
VOID
QcmAudioSendStep(
    _Inout_ PQCM_LINK Link)
{
    PQCM_AUDIO Audio = &Link->Audio;
    ULONG Value[2] = { 0 };

    switch (Audio->Step)
    {
        case QcmAudioSpeakerClock:
        case QcmAudioSpeakerClockOff:
            QcmAudioSpeakerClockSwitch(Link, Audio->Step == QcmAudioSpeakerClock);
            break;
        case QcmAudioMicrophoneClock:
        case QcmAudioMicrophoneClockOff:
            QcmAudioSetClock(Link, QCM_CLOCK_MICROPHONE, Audio->Step == QcmAudioMicrophoneClock);
            break;
        case QcmAudioGroup:
            QcmAudioDescribeGroup(Link);
            break;
        case QcmAudioGroupOn:
        case QcmAudioGroupOff:
            QcmAudioSetGroup(Link, Audio->Step == QcmAudioGroupOn);
            break;
        case QcmAudioSpeaker:
            QcmAudioDescribeSpeaker(Link);
            break;
        case QcmAudioSpeakerSlots:
            QcmAudioDescribeSpeakerSlots(Link);
            break;
        case QcmAudioMicrophone:
            QcmAudioDescribePort(Link, QCM_PORT_MICROPHONE, QCM_MICROPHONE_BITS, 0xff);
            break;
        case QcmAudioMicrophoneSlots:
            QcmAudioDescribeSlots(Link, QCM_PORT_MICROPHONE, QCM_MICROPHONE_BITS);
            break;
        case QcmAudioSpeakerOn:
        case QcmAudioSpeakerOff:
            QcmAudioSpeakerSwitch(Link, Audio->Step == QcmAudioSpeakerOn);
            break;
        case QcmAudioMicrophoneOn:
        case QcmAudioMicrophoneOff:
            Value[0] = QCM_PORT_MICROPHONE;
            QcmAudioSend(Link, QCM_AUDIO_PORTS, 0, 0, Audio->Step == QcmAudioMicrophoneOn ? QCM_PORT_START : QCM_PORT_STOP, Value, sizeof(ULONG));
            break;
        case QcmAudioVoiceCreate:
            QcmAudioCreate(Link, QCM_AUDIO_VOICE, QCM_VOICE_CREATE);
            break;
        case QcmAudioStreamCreate:
            QcmAudioCreate(Link, QCM_AUDIO_VOICE_STREAM, QCM_VOICE_STREAM_CREATE);
            break;
        case QcmAudioShareControl:
            Value[0] = TRUE;
            QcmAudioSend(Link, QCM_AUDIO_VOICE, Audio->Voice, 0, QCM_VOICE_SHARED_CONTROL, Value, sizeof(UCHAR));
            break;
        case QcmAudioDeviceCreate:
            QcmAudioCreateDevice(Link);
            break;
        case QcmAudioDeviceSpeakers:
            QcmAudioSetDevice(Link, QCM_SETTING_SPEAKERS, 1, QCM_SPEAKER_BITS, 0, 2);
            break;
        case QcmAudioDeviceMicrophones:
            QcmAudioSetDevice(Link, QCM_SETTING_MICROPHONES, 1, QCM_MICROPHONE_BITS, 0, 2);
            break;
        case QcmAudioDeviceSpeaker:
            QcmAudioSetDevice(Link, QCM_SETTING_SPEAKER, QCM_PORT_SPEAKER, 1 | (QCM_SPEAKER_BITS << 16), QCM_SAMPLE_RATE, 3);
            break;
        case QcmAudioDeviceMicrophone:
            QcmAudioSetDevice(Link, QCM_SETTING_MICROPHONE, QCM_PORT_MICROPHONE, 1 | (QCM_MICROPHONE_BITS << 16), QCM_SAMPLE_RATE, 3);
            break;
        case QcmAudioDeviceCommit:
            QcmAudioSend(Link, QCM_AUDIO_VOICE_DEVICE, Audio->Device, 0, QCM_VOICE_DEVICE_COMMIT, NULL, 0);
            break;
        case QcmAudioDeviceEnable:
            QcmAudioSend(Link, QCM_AUDIO_VOICE_DEVICE, Audio->Device, 0, QCM_VOICE_DEVICE_ENABLE, NULL, 0);
            break;
        case QcmAudioDeviceAttach:
        case QcmAudioDeviceDetach:
            Value[0] = Audio->Device;
            QcmAudioSend(Link, QCM_AUDIO_VOICE, Audio->Voice, 0,
                         Audio->Step == QcmAudioDeviceAttach ? QCM_VOICE_ATTACH_DEVICE : QCM_VOICE_DETACH_DEVICE, Value, sizeof(USHORT));
            break;
        case QcmAudioUnmute:
            QcmAudioSend(Link, QCM_AUDIO_VOICE_STREAM, Audio->Stream, 0, QCM_VOICE_MUTE, Value, 3 * sizeof(USHORT));
            break;
        case QcmAudioVoiceStart:
        case QcmAudioVoiceStop:
            QcmAudioSend(Link, QCM_AUDIO_VOICE, Audio->Voice, 0, Audio->Step == QcmAudioVoiceStart ? QCM_VOICE_START : QCM_VOICE_STOP, NULL, 0);
            break;
        case QcmAudioDeviceDestroy:
            QcmAudioSend(Link, QCM_AUDIO_VOICE_DEVICE, Audio->Device, 0, QCM_VOICE_DESTROY, NULL, 0);
            break;
        case QcmAudioStreamDestroy:
            QcmAudioSend(Link, QCM_AUDIO_VOICE_STREAM, Audio->Stream, 0, QCM_VOICE_DESTROY, NULL, 0);
            break;
        case QcmAudioVoiceDestroy:
            QcmAudioSend(Link, QCM_AUDIO_VOICE, Audio->Voice, 0, QCM_VOICE_DESTROY, NULL, 0);
            break;
        default:
            ASSERT(FALSE);
            break;
    }
}

static
VOID
QcmAudioNextStep(
    _Inout_ PQCM_LINK Link)
{
    ASSERT(Link->Audio.Waiting);
    ASSERT(Link->Audio.Step < QcmAudioStepCount);
    Link->Audio.Waiting = FALSE;
    ++Link->Audio.Step;
    if (Link->Audio.Step == QcmAudioRunning)
    {
        DPRINT1("qcmodem: the call has sound\n");
        QcmSoundSwitch(Link, TRUE);
    }
}

/* The audio processor has carried out what the current step asked for */
static
VOID
QcmAudioStepDone(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Service,
    _In_ USHORT Port,
    _In_ ULONG Code,
    _In_ ULONG Error)
{
    PQCM_AUDIO Audio = &Link->Audio;

    if (!Audio->Waiting)
        return;
    if (Error)
        DPRINT1("qcmodem: audio step %u: service %u refuses %lx, error %lu\n", Audio->Step, Service, Code, Error);
    else if (Audio->Step == QcmAudioVoiceCreate)
        Audio->Voice = Port;
    else if (Audio->Step == QcmAudioStreamCreate)
        Audio->Stream = Port;
    else if (Audio->Step == QcmAudioDeviceCreate)
        Audio->Device = Port;
    QcmAudioNextStep(Link);
}

/* Call it often. While there is a call, its sound flows. Without one, the loudspeaker can play. */
VOID
QcmAudioPoll(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN Call,
    _In_ ULONG Milliseconds)
{
    PQCM_AUDIO Audio = &Link->Audio;

    if (!Link->Channels[QCM_CHANNEL_AUDIO].Remote)
        return;
    if (Audio->Waiting && Milliseconds - Audio->Since > QCM_AUDIO_TIMEOUT)
    {
        /* Better a call without sound than one that never ends */
        DPRINT1("qcmodem: audio step %u: no answer\n", Audio->Step);
        QcmAudioNextStep(Link);
    }
    if (Audio->Waiting)
        return;
    if (Link->Sound.Bus && !Link->Sound.Tried)
    {
        Link->Sound.Tried = TRUE;
        QcmSoundPrepare(Link);
    }
    if (Audio->Step == QcmAudioStepCount)
        Audio->Step = QcmAudioIdle;
    /* A call and other sound use the same port. TODO: mix them */
    if (QcmPlaybackPoll(Link, Audio->Step == QcmAudioIdle && !Call, Milliseconds))
        return;
    if (Audio->Step == QcmAudioIdle && Call)
        ++Audio->Step;
    /* A start always runs to its end, so that the stop finds everything in place */
    if (Audio->Step == QcmAudioRunning && !Call)
    {
        QcmSoundSwitch(Link, FALSE);
        ++Audio->Step;
    }
    if (Audio->Step == QcmAudioIdle || Audio->Step == QcmAudioRunning)
        return;
    Audio->Waiting = TRUE;
    Audio->Since = Milliseconds;
    QcmAudioSendStep(Link);
}

static
VOID
QcmAudioReceive(
    _Inout_ PQCM_LINK Link,
    _In_reads_bytes_(Length) const ULONG *Message,
    _In_ ULONG Length)
{
    const ULONG *Data;
    ULONG Header;

    /* Answers have a longer header than the messages from here. It tells its size. */
    Header = (Length >= QCM_AUDIO_HEADER) ? ((Message[0] >> 4) & 0xf) * sizeof(ULONG) : 0;
    if (Header < QCM_AUDIO_HEADER || Header > Length || (Message[0] >> 16) > Length)
    {
        DPRINT1("qcmodem: broken audio message of %lu bytes\n", Length);
        return;
    }
    Data = Message + Header / sizeof(ULONG);
    Length -= Header;
    if ((UCHAR)Message[1] == QCM_AUDIO_STREAMS || (UCHAR)Message[1] == QCM_AUDIO_DEVICES || Link->Playback.Waiting)
        QcmPlaybackReceive(Link, Message[4], Data, Length / sizeof(ULONG));
    else if (Message[4] == QCM_AUDIO_RESULT && Length >= 2 * sizeof(ULONG))
        QcmAudioStepDone(Link, (UCHAR)Message[1], (USHORT)(Message[1] >> 16), Data[0], Data[1]);
    else
        DPRINT("qcmodem: audio service %lu: message %lx, %lu bytes\n", Message[1] & 0xff, Message[4], Length);
}

static
VOID
QcmAudioServiceArrived(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Service,
    _In_ ULONG Instance,
    _In_ ULONG Port)
{
    DPRINT("qcmodem: audio processor: service %lu, instance %lx, port %lx\n", Service, Instance, Port);
    if (Service == QCM_SERVICE_SENSORS)
        QcmSensorsArrived(Link, Port);
}

static
VOID
QcmAudioSignals(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Signals)
{
    UNREFERENCED_PARAMETER(Link);
    DPRINT1("qcmodem: audio processor signals %lx\n", Signals);
}

static
VOID
QcmAudioFailed(
    _Inout_ PQCM_LINK Link,
    _In_z_ PCSTR Reason)
{
    UNREFERENCED_PARAMETER(Link);
    DPRINT1("qcmodem: the audio processor failed: %s\n", Reason);
}

static const QCM_PEER QcmAudioPeer =
{
    2, QCM_NODE_AUDIO, 423, 429, 443, 1UL << 24, 1UL << 26, "sleepstate",
    { { QCM_ROUTER_NAME, QcmRouterReceive }, { "apr_audio_svc", QcmAudioReceive }, { "fastrpcglink-apps-dsp", QcmRpcReceive } },
    QcmRegistryOffer, QcmAudioServiceArrived, QcmAudioSignals, QcmAudioFailed
};

NTSTATUS
QcmAudioStart(
    _Inout_ PQCM_LINK Link,
    _In_ const QCM_MEMORY *Firmware,
    _In_ const QCM_MEMORY *Scratch)
{
    NTSTATUS Status;

    Link->Peer = &QcmAudioPeer;
    Status = QcmLinkPrepare(Link);
    if (NT_SUCCESS(Status))
        Status = QcmAnnounceImage(Link, "adsp");
    if (NT_SUCCESS(Status))
        Status = QcmStartImage(Link, QCM_IMAGE_AUDIO, "adsp", Firmware, Scratch);
    DPRINT1("qcmodem: audio processor start: 0x%08lx\n", Status);
    return Status;
}
