/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Plays samples from memory on the loudspeaker, through the audio processor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

#define QCM_PLAYBACK_TIMEOUT        2000
/* The amplifier stays on for a while, so that short sounds in a row do not switch it each time */
#define QCM_PLAYBACK_LINGER         3000

/* Commands to the devices, which take the samples to a port */
#define QCM_DEVICE_CONNECT          0x00010325
#define QCM_DEVICE_OPEN             0x00010326
#define QCM_DEVICE_CLOSE            0x00010327
#define QCM_DEVICE_OPENED           0x00010329
#define QCM_DEVICE_PLAYS            1
#define QCM_DEVICE_TOPOLOGY_NONE    0x00010312
#define QCM_NO_PORT                 0xffffU

/* Commands to the streams, which take the samples from memory */
#define QCM_STREAM_CLOSE            0x00010bcd
#define QCM_STREAM_FLUSH            0x00010bce
#define QCM_STREAM_PAUSE            0x00010bd3
#define QCM_STREAM_MAP              0x00010d92
#define QCM_STREAM_MAPPED           0x00010d93
#define QCM_STREAM_UNMAP            0x00010d94
#define QCM_STREAM_FORMAT           0x00010d98
#define QCM_STREAM_WRITTEN          0x00010d99
#define QCM_STREAM_RUN              0x00010daa
#define QCM_STREAM_WRITE            0x00010dab
#define QCM_STREAM_OPEN             0x00010db3
#define QCM_STREAM_TOPOLOGY_NONE    0x00010c68
#define QCM_STREAM_SAMPLES          0x0001320c
#define QCM_STREAM_POOL             3

#define QCM_SESSION                 1
#define QCM_STREAM_PORT             ((QCM_SESSION << 8) | 1)
#define QCM_CENTER                  3

C_ASSERT(QCM_PLAYBACK_PERIOD_BYTES % 32 == 0);
C_ASSERT(QCM_PLAYBACK_PERIODS * QCM_PLAYBACK_PERIOD_BYTES <= QCM_PLAYBACK_MEMORY_SIZE);
C_ASSERT(QCM_PLAYBACK_MEMORY_SIZE % 4096 == 0);

static
VOID
QcmPlaybackCommand(
    _Inout_ PQCM_LINK Link,
    _In_ UCHAR Service,
    _In_ USHORT Port,
    _In_ ULONG Code,
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    Link->Playback.Code = Code;
    QcmAudioSend(Link, Service, Port, 0, Code, Data, Length);
}

/* What has to exist before a step can undo it */
static
ULONG
QcmPlaybackNeeds(
    _In_ QCM_PLAYBACK_STEP Step)
{
    switch (Step)
    {
        case QcmPlaybackPause:
        case QcmPlaybackFlush:
        case QcmPlaybackStreamClose:
            return QCM_PLAYBACK_HAS_STREAM;
        case QcmPlaybackDeviceClose:
            return QCM_PLAYBACK_HAS_DEVICE;
        case QcmPlaybackUnmap:
            return QCM_PLAYBACK_HAS_MEMORY;
        case QcmPlaybackPortOff:
            return QCM_PLAYBACK_HAS_PORT;
        case QcmPlaybackClockOff:
            return QCM_PLAYBACK_HAS_CLOCK;
        default:
            return 0;
    }
}

static
VOID
QcmPlaybackSendStep(
    _Inout_ PQCM_LINK Link)
{
    PQCM_PLAYBACK Playback = &Link->Playback;
    ULONG64 Address = Playback->Memory.Physical | Playback->AddressBits;
    ULONG Words[8] = { 0 };

    Playback->Code = 0;
    switch (Playback->Step)
    {
        case QcmPlaybackClock:
        case QcmPlaybackClockOff:
            QcmAudioSpeakerClockSwitch(Link, Playback->Step == QcmPlaybackClock);
            break;
        case QcmPlaybackPort:
            QcmAudioDescribeSpeaker(Link);
            break;
        case QcmPlaybackSlots:
            QcmAudioDescribeSpeakerSlots(Link);
            break;
        case QcmPlaybackPortOn:
        case QcmPlaybackPortOff:
            QcmAudioSpeakerSwitch(Link, Playback->Step == QcmPlaybackPortOn);
            break;
        case QcmPlaybackDeviceOpen:
            Words[0] = QCM_DEVICE_PLAYS << 16;
            Words[1] = QCM_PORT_SPEAKER | (QCM_NO_PORT << 16);
            Words[2] = QCM_DEVICE_TOPOLOGY_NONE;
            Words[3] = 1 | (QCM_SPEAKER_BITS << 16);
            Words[4] = QCM_SAMPLE_RATE;
            Words[5] = QCM_CENTER;
            QcmPlaybackCommand(Link, QCM_AUDIO_DEVICES, QCM_PORT_SPEAKER, QCM_DEVICE_OPEN, Words, 7 * sizeof(ULONG));
            break;
        case QcmPlaybackMap:
            Words[0] = QCM_STREAM_POOL | (1 << 16);
            Words[2] = (ULONG)Address;
            Words[3] = (ULONG)(Address >> 32);
            Words[4] = QCM_PLAYBACK_MEMORY_SIZE;
            QcmPlaybackCommand(Link, QCM_AUDIO_STREAMS, 0, QCM_STREAM_MAP, Words, 5 * sizeof(ULONG));
            break;
        case QcmPlaybackStreamOpen:
            Words[1] = QCM_PLAYBACK_BITS << 16;
            Words[2] = QCM_STREAM_TOPOLOGY_NONE;
            Words[3] = QCM_STREAM_SAMPLES;
            QcmPlaybackCommand(Link, QCM_AUDIO_STREAMS, QCM_STREAM_PORT, QCM_STREAM_OPEN, Words, 4 * sizeof(ULONG));
            break;
        case QcmPlaybackConnect:
            Words[1] = 1;
            Words[2] = QCM_SESSION | (1 << 16);
            Words[3] = Playback->Device;
            QcmPlaybackCommand(Link, QCM_AUDIO_DEVICES, 0, QCM_DEVICE_CONNECT, Words, 4 * sizeof(ULONG));
            break;
        case QcmPlaybackFormat:
            /* The size of the rest, then one signed channel, little endian */
            Words[0] = 6 * sizeof(ULONG);
            Words[1] = 1 | (QCM_PLAYBACK_BITS << 16);
            Words[2] = QCM_SAMPLE_RATE;
            Words[3] = 1 | (QCM_PLAYBACK_BITS << 16);
            Words[4] = QCM_CENTER;
            QcmPlaybackCommand(Link, QCM_AUDIO_STREAMS, QCM_STREAM_PORT, QCM_STREAM_FORMAT, Words, 7 * sizeof(ULONG));
            break;
        case QcmPlaybackRun:
            QcmPlaybackCommand(Link, QCM_AUDIO_STREAMS, QCM_STREAM_PORT, QCM_STREAM_RUN, Words, 3 * sizeof(ULONG));
            break;
        case QcmPlaybackPause:
            QcmPlaybackCommand(Link, QCM_AUDIO_STREAMS, QCM_STREAM_PORT, QCM_STREAM_PAUSE, NULL, 0);
            break;
        case QcmPlaybackFlush:
            QcmPlaybackCommand(Link, QCM_AUDIO_STREAMS, QCM_STREAM_PORT, QCM_STREAM_FLUSH, NULL, 0);
            break;
        case QcmPlaybackStreamClose:
            QcmPlaybackCommand(Link, QCM_AUDIO_STREAMS, QCM_STREAM_PORT, QCM_STREAM_CLOSE, NULL, 0);
            break;
        case QcmPlaybackDeviceClose:
            QcmPlaybackCommand(Link, QCM_AUDIO_DEVICES, Playback->Device, QCM_DEVICE_CLOSE, NULL, 0);
            break;
        case QcmPlaybackUnmap:
            Words[0] = Playback->Map;
            QcmPlaybackCommand(Link, QCM_AUDIO_STREAMS, 0, QCM_STREAM_UNMAP, Words, sizeof(ULONG));
            break;
        default:
            ASSERT(FALSE);
            break;
    }
}

/* Gives the audio processor every period it has finished again, with new samples */
static
VOID
QcmPlaybackFill(
    _Inout_ PQCM_LINK Link)
{
    PQCM_PLAYBACK Playback = &Link->Playback;
    ULONG Words[8] = { 0 }, Offset;
    ULONG64 Address;

    ASSERT(Playback->Queued <= QCM_PLAYBACK_PERIODS);
    while (Playback->Queued < QCM_PLAYBACK_PERIODS)
    {
        Offset = Playback->Next * QCM_PLAYBACK_PERIOD_BYTES;
        Address = (Playback->Memory.Physical + Offset) | Playback->AddressBits;
        /* The first periods only fill the queue. Sound from then on comes at an even pace. */
        if (Playback->Primed && Playback->Wanted)
            Playback->Render(Playback->Context, (PLONG)(Playback->Memory.Address + Offset), QCM_PLAYBACK_PERIOD_SAMPLES);
        else
            RtlZeroMemory(Playback->Memory.Address + Offset, QCM_PLAYBACK_PERIOD_BYTES);
        KeMemoryBarrier();
        Words[0] = (ULONG)Address;
        Words[1] = (ULONG)(Address >> 32);
        Words[2] = Playback->Map;
        Words[3] = QCM_PLAYBACK_PERIOD_BYTES;
        Words[4] = Playback->Next;
        if (!NT_SUCCESS(QcmAudioSend(Link, QCM_AUDIO_STREAMS, QCM_STREAM_PORT, Playback->Next, QCM_STREAM_WRITE, Words, sizeof(Words))))
            return;
        Playback->Next = (Playback->Next + 1) % QCM_PLAYBACK_PERIODS;
        ++Playback->Queued;
    }
    Playback->Primed = TRUE;
}

/* What a step brings into being */
static
ULONG
QcmPlaybackMakes(
    _In_ QCM_PLAYBACK_STEP Step)
{
    switch (Step)
    {
        case QcmPlaybackClock:
            return QCM_PLAYBACK_HAS_CLOCK;
        case QcmPlaybackPortOn:
            return QCM_PLAYBACK_HAS_PORT;
        case QcmPlaybackDeviceOpen:
            return QCM_PLAYBACK_HAS_DEVICE;
        case QcmPlaybackMap:
            return QCM_PLAYBACK_HAS_MEMORY;
        case QcmPlaybackStreamOpen:
            return QCM_PLAYBACK_HAS_STREAM;
        default:
            return 0;
    }
}

static
VOID
QcmPlaybackNextStep(
    _Inout_ PQCM_LINK Link,
    _In_ NTSTATUS Status)
{
    PQCM_PLAYBACK Playback = &Link->Playback;

    ASSERT(Playback->Waiting);
    ASSERT(Playback->Step != QcmPlaybackIdle && Playback->Step < QcmPlaybackStepCount);
    Playback->Waiting = FALSE;
    if (Playback->Step > QcmPlaybackRunning)
    {
        if (Playback->Step != QcmPlaybackPause && Playback->Step != QcmPlaybackFlush)
            Playback->Has &= ~QcmPlaybackNeeds(Playback->Step);
        ++Playback->Step;
        return;
    }
    if (NT_SUCCESS(Status))
        Playback->Has |= QcmPlaybackMakes(Playback->Step);
    /* Without an answer it may still be there. The device and the memory can only be given back by the numbers in the answers. */
    else if (Status == STATUS_IO_TIMEOUT)
        Playback->Has |= QcmPlaybackMakes(Playback->Step) & ~(QCM_PLAYBACK_HAS_DEVICE | QCM_PLAYBACK_HAS_MEMORY);
    if (!NT_SUCCESS(Status))
    {
        Playback->Failed = TRUE;
        Playback->Step = QcmPlaybackRunning + 1;
        return;
    }
    ++Playback->Step;
    if (Playback->Step == QcmPlaybackRunning)
    {
        Playback->Next = Playback->Queued = 0;
        Playback->Primed = FALSE;
        Playback->WriteFailed = FALSE;
    }
}

VOID
QcmPlaybackReceive(
    _Inout_ PQCM_LINK Link,
    _In_ ULONG Code,
    _In_reads_(Count) const ULONG *Data,
    _In_ ULONG Count)
{
    PQCM_PLAYBACK Playback = &Link->Playback;
    NTSTATUS Status = STATUS_SUCCESS;

    if (Code == QCM_STREAM_WRITTEN || (Code == QCM_AUDIO_RESULT && Count >= 2 && Data[0] == QCM_STREAM_WRITE))
    {
        if (Code == QCM_AUDIO_RESULT && Data[1] && Playback->Step == QcmPlaybackRunning && !Playback->WriteFailed)
        {
            Playback->WriteFailed = TRUE;
            DPRINT1("qcmodem: the audio processor refuses samples, error %lu\n", Data[1]);
        }
        if (Playback->Step == QcmPlaybackRunning && Playback->Queued)
        {
            --Playback->Queued;
            ++Playback->Periods;
        }
        return;
    }
    if (!Playback->Waiting)
        return;
    if (Code == QCM_AUDIO_RESULT && Count >= 2)
    {
        /* A late answer to something else */
        if (Playback->Code && Data[0] != Playback->Code)
            return;
        if (Data[1])
        {
            DPRINT1("qcmodem: playback step %u: %lx refused, error %lu\n", Playback->Step, Data[0], Data[1]);
            Status = STATUS_IO_DEVICE_ERROR;
        }
    }
    else if (Code == QCM_DEVICE_OPENED && Count >= 2 && Playback->Step == QcmPlaybackDeviceOpen)
    {
        Playback->Device = (USHORT)Data[1];
        if (Data[0])
        {
            DPRINT1("qcmodem: playback: no device, error %lu\n", Data[0]);
            Status = STATUS_IO_DEVICE_ERROR;
        }
    }
    else if (Code == QCM_STREAM_MAPPED && Count >= 1 && Playback->Step == QcmPlaybackMap)
    {
        Playback->Map = Data[0];
    }
    else
    {
        return;
    }
    QcmPlaybackNextStep(Link, Status);
}

/* Call it often. It returns TRUE while the loudspeaker is in use. */
BOOLEAN
QcmPlaybackPoll(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN Allowed,
    _In_ ULONG Milliseconds)
{
    PQCM_PLAYBACK Playback = &Link->Playback;
    ULONG Needs;

    if (!Playback->Memory.Address || !Link->Sound.SpeakerReady)
        return FALSE;
    if (Playback->Waiting && Milliseconds - Playback->Since > QCM_PLAYBACK_TIMEOUT)
    {
        DPRINT1("qcmodem: playback step %u: no answer\n", Playback->Step);
        QcmPlaybackNextStep(Link, STATUS_IO_TIMEOUT);
    }
    if (Playback->Waiting)
        return TRUE;
    if (Playback->Wanted)
        Playback->LastWanted = Milliseconds;
    else
        Playback->Failed = FALSE;
    if (Playback->Step == QcmPlaybackStepCount)
        Playback->Step = QcmPlaybackIdle;
    if (Playback->Step == QcmPlaybackIdle && Playback->Wanted && Allowed && !Playback->Failed)
        ++Playback->Step;
    if (Playback->Step == QcmPlaybackRunning)
    {
        if (Allowed && !Playback->WriteFailed && Milliseconds - Playback->LastWanted <= QCM_PLAYBACK_LINGER)
        {
            QcmPlaybackFill(Link);
            if (!Playback->SpeakerOn)
            {
                Playback->SpeakerOn = TRUE;
                QcmSpeakerSwitch(Link, TRUE);
            }
            return TRUE;
        }
        Playback->Failed |= Playback->WriteFailed;
        Playback->WriteFailed = FALSE;
        ++Playback->Step;
    }
    if (Playback->Step > QcmPlaybackRunning && Playback->SpeakerOn)
    {
        QcmSpeakerSwitch(Link, FALSE);
        Playback->SpeakerOn = FALSE;
    }
    for (; Playback->Step > QcmPlaybackRunning && Playback->Step < QcmPlaybackStepCount; ++Playback->Step)
    {
        Needs = QcmPlaybackNeeds(Playback->Step);
        ASSERT(Needs);
        if ((Playback->Has & Needs) == Needs)
            break;
    }
    if (Playback->Step == QcmPlaybackIdle)
        return FALSE;
    if (Playback->Step == QcmPlaybackStepCount)
        return TRUE;
    Playback->Waiting = TRUE;
    Playback->Since = Milliseconds;
    QcmPlaybackSendStep(Link);
    return TRUE;
}

VOID
QcmPlaybackAbandon(
    _Inout_ PQCM_LINK Link)
{
    if (Link->Playback.SpeakerOn)
        QcmSpeakerSwitch(Link, FALSE);
    Link->Playback.SpeakerOn = FALSE;
}
