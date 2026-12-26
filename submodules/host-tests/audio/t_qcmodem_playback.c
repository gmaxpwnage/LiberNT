/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Loudspeaker playback of the Qualcomm modem driver against a model of the audio processor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/bus/qcmodem/playback.c"
#undef QCM_CENTER
#include "drivers/bus/qcmodem/audio.c"
#include <hostrt.h>

enum { ANSWER, REFUSE, SILENT };

static QCM_LINK *Link;
static ULONG Now, Rendered, BadCode, BadHow, BadCount;
/* What exists in the audio processor */
static struct { BOOLEAN SpeakerClock, SpeakerPort, Device, Connected, Memory, Stream, Format, Running, Voice, Amplifier; } Model;
static ULONG Writes, Pending[8], PendingCount, Answers[64][8], AnswerLength[64], AnswerCount;
/* A command never arrived, so the driver has to undo what may not be there */
static BOOLEAN Lost;
static UCHAR Samples[QCM_PLAYBACK_MEMORY_SIZE];

static VOID Answer(ULONG Service, ULONG Port, ULONG Token, ULONG Code, ULONG First, ULONG Second, ULONG Count)
{
    ULONG *Message = Answers[AnswerCount];

    HOST_CHECK(AnswerCount < 64);
    /* These come with a header of 24 bytes */
    Message[0] = 0x0260 | ((24 + Count * 4) << 16);
    Message[1] = Service | (4 << 8) | (Port << 16);
    Message[2] = Service | (5 << 8);
    Message[3] = Token;
    Message[4] = Code;
    Message[6] = First;
    Message[7] = Second;
    AnswerLength[AnswerCount++] = 24 + Count * 4;
}

NTSTATUS QcmLinkQueue(PQCM_LINK Which, ULONG Channel, const VOID *HeaderData, ULONG HeaderLength, const VOID *Payload, ULONG Length)
{
    const ULONG *Header = HeaderData;
    ULONG Data[32] = { 0 }, Service = Header[1] & 0xff, Port = Header[2] >> 16, Code = Header[4], Error = 0;
    BOOLEAN Wrong = FALSE;

    HOST_CHECK(Which == Link && Channel == QCM_CHANNEL_AUDIO && HeaderLength == 20 && (Header[0] >> 16) == 20 + Length && Length <= sizeof(Data));
    if (Length)
        RtlCopyMemory(Data, Payload, Length);
    if (Code == BadCode && BadCount)
    {
        --BadCount;
        if (BadHow == SILENT)
        {
            Lost = TRUE;
            return STATUS_SUCCESS;
        }
        Wrong = TRUE;
        Error = 2;
    }
    if (Service == QCM_AUDIO_PORTS)
    {
        if (!Wrong && Code == QCM_PORTS_SET && Data[5] == QCM_SETTING_CLOCK && Data[8] == QCM_CLOCK_SPEAKER)
        {
            HOST_CHECK(Lost || Model.SpeakerClock != (Data[11] != 0));
            HOST_CHECK(Data[11] || !Model.SpeakerPort);
            Model.SpeakerClock = Data[11] != 0;
        }
        if (!Wrong && (Code == QCM_PORT_START || Code == QCM_PORT_STOP) && Data[0] == QCM_PORT_SPEAKER)
        {
            HOST_CHECK(Lost || (Model.SpeakerClock && Model.SpeakerPort != (Code == QCM_PORT_START)));
            HOST_CHECK(Code == QCM_PORT_START || !Model.Device);
            HOST_CHECK(!Model.Amplifier);
            Model.SpeakerPort = Code == QCM_PORT_START;
        }
        Answer(Service, 0, 0, QCM_AUDIO_RESULT, Code, Error, 2);
        return STATUS_SUCCESS;
    }
    if (Service == QCM_AUDIO_DEVICES)
    {
        if (Code == QCM_DEVICE_OPEN)
        {
            HOST_CHECK(Length == 28 && Data[0] == 0x10000 && Data[1] == 0xffff9010 && Data[2] == 0x10312 && Data[3] == 0x200001 && Data[4] == 48000 && Data[5] == 3);
            HOST_CHECK(Model.SpeakerPort && !Model.Device);
            if (Wrong && BadHow == REFUSE)
            {
                Answer(Service, 0, 0, QCM_DEVICE_OPENED, 1, 0, 2);
                return STATUS_SUCCESS;
            }
            Model.Device = TRUE;
            Answer(Service, 0, 0, QCM_DEVICE_OPENED, 0, 0x33, 2);
            return STATUS_SUCCESS;
        }
        if (Code == QCM_DEVICE_CONNECT && !Wrong)
        {
            HOST_CHECK(Length == 16 && !Data[0] && Data[1] == 1 && Data[2] == 0x10001 && Data[3] == 0x33 && Model.Device && Model.Stream);
            Model.Connected = TRUE;
        }
        if (Code == QCM_DEVICE_CLOSE && !Wrong)
        {
            HOST_CHECK(Port == 0x33 && Model.Device && !Model.Stream);
            Model.Device = Model.Connected = FALSE;
        }
        Answer(Service, 0, 0, QCM_AUDIO_RESULT, Code, Error, 2);
        return STATUS_SUCCESS;
    }
    if (Service != QCM_AUDIO_STREAMS)
    {
        /* A call */
        HOST_CHECK(!Model.Device && !Model.Stream);
        if (Code == QCM_VOICE_START)
            Model.Voice = TRUE;
        if (Code == QCM_VOICE_STOP)
            Model.Voice = FALSE;
        Answer(Service, 7, 0, QCM_AUDIO_RESULT, Code, Error, 2);
        return STATUS_SUCCESS;
    }
    if (Code == QCM_STREAM_MAP && !Wrong)
    {
        HOST_CHECK(Length == 20 && Data[0] == 0x10003 && !Data[1] && Data[2] == 0x12345000 && Data[3] == 1 && Data[4] == 0x2000 && !Model.Memory);
        Model.Memory = TRUE;
        Answer(Service, 0, 0, QCM_STREAM_MAPPED, 0x77, 0, 1);
        return STATUS_SUCCESS;
    }
    if (Code == QCM_STREAM_WRITE)
    {
        HOST_CHECK(Length == 32 && Port == 0x101 && Data[0] == 0x12345000 + Data[4] * 1920 && Data[1] == 1 && Data[2] == 0x77 && Data[3] == 1920);
        HOST_CHECK(Data[4] == Writes++ % 4 && Header[3] == Data[4] && Model.Running && Model.Connected && PendingCount < 4);
        if (Wrong)
            Answer(Service, 0x101, Header[3], QCM_AUDIO_RESULT, Code, Error, 2);
        else
            Pending[PendingCount++] = Data[4];
        return STATUS_SUCCESS;
    }
    if (!Wrong)
    {
        switch (Code)
        {
            case QCM_STREAM_OPEN:
                HOST_CHECK(Length == 16 && !Data[0] && Data[1] == 0x200000 && Data[2] == 0x10c68 && Data[3] == 0x1320c && !Model.Stream);
                Model.Stream = TRUE;
                break;
            case QCM_STREAM_FORMAT:
                HOST_CHECK(Length == 28 && Data[0] == 24 && Data[1] == 0x200001 && Data[2] == 48000 && Data[3] == 0x200001 && Data[4] == 3 && !Data[5] && !Data[6]);
                Model.Format = TRUE;
                break;
            case QCM_STREAM_RUN:
                HOST_CHECK(Length == 12 && Model.Format && Model.Connected);
                Model.Running = TRUE;
                Writes = 0;
                break;
            case QCM_STREAM_PAUSE:
                HOST_CHECK((Lost || Model.Stream) && !Model.Amplifier);
                Model.Running = FALSE;
                break;
            case QCM_STREAM_FLUSH:
                for (; PendingCount; --PendingCount)
                    Answer(Service, 0x101, 0, QCM_STREAM_WRITTEN, 0, 1, 2);
                break;
            case QCM_STREAM_CLOSE:
                HOST_CHECK(Lost || Model.Stream);
                Model.Stream = Model.Format = Model.Running = FALSE;
                PendingCount = 0;
                break;
            case QCM_STREAM_UNMAP:
                HOST_CHECK(Data[0] == 0x77 && Model.Memory && !Model.Stream);
                Model.Memory = FALSE;
                break;
            default:
                HostFail("unknown command %x", Code);
        }
    }
    Answer(Service, Port, 0, QCM_AUDIO_RESULT, Code, Error, 2);
    return STATUS_SUCCESS;
}

VOID QcmSoundPrepare(PQCM_LINK Which) { Which->Sound.Ready = Which->Sound.SpeakerReady = TRUE; }
VOID QcmSoundSwitch(PQCM_LINK Which, BOOLEAN On) { HOST_CHECK(!Model.Amplifier); }
VOID QcmSpeakerSwitch(PQCM_LINK Which, BOOLEAN On) { HOST_CHECK(Model.SpeakerPort && Model.Running && Model.Amplifier != On); Model.Amplifier = On; }
NTSTATUS QcmLinkPrepare(PQCM_LINK Which) { return STATUS_NOT_SUPPORTED; }
NTSTATUS QcmAnnounceImage(PQCM_LINK Which, PCSTR Name) { return STATUS_NOT_SUPPORTED; }
NTSTATUS QcmStartImage(PQCM_LINK Which, ULONG Image, PCSTR Name, const QCM_MEMORY *Firmware, const QCM_MEMORY *Scratch) { return STATUS_NOT_SUPPORTED; }
VOID QcmRouterReceive(PQCM_LINK Which, const ULONG *Message, ULONG Length) { }
VOID QcmRegistryOffer(PQCM_LINK Which) { }

static VOID Render(PVOID Context, PLONG Out, ULONG Count)
{
    HOST_CHECK(Context == &Rendered && Count == 480 && ((PUCHAR)Out - Samples) % 1920 == 0 && (PUCHAR)(Out + Count) <= Samples + 4 * 1920);
    /* Never what the audio processor may still play */
    for (ULONG Index = 0; Index < PendingCount; ++Index)
        HOST_CHECK((PUCHAR)Out != Samples + Pending[Index] * 1920);
    ++Rendered;
}

/* Runs for some milliseconds. The audio processor plays a period every 10. */
static VOID Run(ULONG Milliseconds, BOOLEAN Call)
{
    ULONG Index, Count;

    for (; Milliseconds; --Milliseconds)
    {
        ++Now;
        if (!(Now % 10) && Model.Running && PendingCount)
        {
            Answer(QCM_AUDIO_STREAMS, 0x101, Pending[0], QCM_STREAM_WRITTEN, 0x12345000 + Pending[0] * 1920, 1, 2);
            --PendingCount;
            RtlMoveMemory(Pending, Pending + 1, PendingCount * sizeof(ULONG));
        }
        Count = AnswerCount;
        for (Index = 0; Index < Count; ++Index)
            QcmAudioReceive(Link, Answers[Index], AnswerLength[Index]);
        HOST_CHECK(AnswerCount == Count);
        AnswerCount = 0;
        QcmAudioPoll(Link, Call, Now);
    }
}

static BOOLEAN Clean(VOID)
{
    static const UCHAR Nothing[sizeof(Model)];

    return !memcmp(&Model, Nothing, sizeof(Model)) && Link->Playback.Step == QcmPlaybackIdle && !Link->Playback.Has && Link->Audio.Step == QcmAudioIdle;
}

static VOID TestFault(ULONG Code, ULONG How)
{
    ULONG Before;

    BadCode = Code;
    BadHow = How;
    BadCount = 1;
    Link->Playback.Wanted = TRUE;
    Run(20000, FALSE);
    HOST_CHECK(!BadCount);
    /* Everything is given back, except what the audio processor never confirmed, and it does not try again and again */
    HOST_CHECK(Link->Playback.Step == QcmPlaybackIdle && !Link->Playback.Has && !Model.Amplifier && !Model.Stream && !Model.Memory);
    HOST_CHECK(Clean());
    Before = Rendered;
    Run(1000, FALSE);
    HOST_CHECK(Rendered == Before);
    Link->Playback.Wanted = FALSE;
    Run(10, FALSE);
    /* The next sound gets a new chance */
    Lost = FALSE;
    Link->Playback.Wanted = TRUE;
    Run(1000, FALSE);
    HOST_CHECK(Rendered >= Before + 90 && Model.Amplifier);
    Link->Playback.Wanted = FALSE;
    Run(4000, FALSE);
    HOST_CHECK(Clean());
}

int main(void)
{
    static const ULONG Setup[] = { QCM_PORTS_SET, QCM_PORT_SET, QCM_PORT_START, QCM_DEVICE_OPEN, QCM_STREAM_MAP, QCM_STREAM_OPEN, QCM_DEVICE_CONNECT, QCM_STREAM_FORMAT, QCM_STREAM_RUN };
    ULONG Index, Before;

    Link = calloc(1, sizeof(*Link));
    Link->Channels[QCM_CHANNEL_AUDIO].Remote = 1;
    Link->Sound.Bus = (PUCHAR)1;
    Run(100, FALSE);
    HOST_CHECK(Clean());

    /* Without memory for the samples nothing happens */
    Link->Playback.Wanted = TRUE;
    Run(100, FALSE);
    HOST_CHECK(Clean());
    Link->Playback.Memory.Address = Samples;
    Link->Playback.Memory.Physical = 0x12345000;
    Link->Playback.Memory.Size = sizeof(Samples);
    Link->Playback.AddressBits = 1ULL << 32;
    Link->Playback.Render = Render;
    Link->Playback.Context = &Rendered;

    Run(1050, FALSE);
    HOST_CHECK(Model.Amplifier && Rendered >= 98 && Rendered <= 104);
    /* A short pause leaves the amplifier on */
    Link->Playback.Wanted = FALSE;
    Before = Rendered;
    Run(2000, FALSE);
    HOST_CHECK(Model.Amplifier && Rendered == Before);
    Link->Playback.Wanted = TRUE;
    Run(100, FALSE);
    HOST_CHECK(Model.Amplifier && Rendered >= Before + 9);

    /* A call takes the loudspeaker's port over, and gives it back */
    Before = Rendered;
    Run(500, TRUE);
    HOST_CHECK(Model.Voice && !Model.Amplifier && !Model.Stream && !Model.Device && Rendered <= Before + 1);
    HOST_CHECK(Link->Audio.Step == QcmAudioRunning);
    Run(1000, FALSE);
    HOST_CHECK(!Model.Voice && Model.Amplifier && Rendered >= Before + 85);
    Link->Playback.Wanted = FALSE;
    Run(4000, FALSE);
    HOST_CHECK(Clean());

    /* A call that begins while the loudspeaker is set up */
    for (Index = 1; Index < 25; ++Index)
    {
        Link->Playback.Wanted = TRUE;
        Run(Index, FALSE);
        Run(300, TRUE);
        HOST_CHECK(Model.Voice && !Model.Stream);
        Link->Playback.Wanted = FALSE;
        Run(300, FALSE);
        HOST_CHECK(Clean());
    }

    for (Index = 0; Index < RTL_NUMBER_OF(Setup); ++Index)
    {
        TestFault(Setup[Index], REFUSE);
        TestFault(Setup[Index], SILENT);
    }
    TestFault(QCM_STREAM_WRITE, REFUSE);
    free(Link);
    return HOST_CHECK_DONE();
}
