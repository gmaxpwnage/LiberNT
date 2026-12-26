/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Mixer, buffer and position of the Qualcomm loudspeaker driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/wdm/audio/drivers/qcomaudio/mixer.c"
#include "drivers/wdm/audio/drivers/qcomaudio/engine.c"
#include <hostrt.h>
#include <math.h>

#define PERIOD QCAUDIO_PERIOD_SAMPLES
#define PERIOD_100NS 100000

static ULONG Switches;
static LONG FastClock;
static BOOLEAN SwitchedOn;
static QCA_DEVICE *Device;
static LONG Out[PERIOD], Reference[PERIOD];

VOID QcaSwitchModem(PQCA_DEVICE Which) { ++Switches; SwitchedOn = Which->Running; }

ULONG NTAPI ExSetTimerResolution(ULONG Time, BOOLEAN Set) { HOST_CHECK(Time == 10000); FastClock += Set ? 1 : -1; return Time; }

PMDL NTAPI MmAllocatePagesForMdlEx(PHYSICAL_ADDRESS Low, PHYSICAL_ADDRESS High, PHYSICAL_ADDRESS Skip, SIZE_T Bytes, MEMORY_CACHING_TYPE Cache, ULONG Flags)
{
    PVOID Memory = aligned_alloc(PAGE_SIZE, ALIGN_UP_BY(Bytes, PAGE_SIZE));

    return IoAllocateMdl(Memory, (ULONG)Bytes, FALSE, FALSE, NULL);
}

VOID NTAPI MmFreePagesFromMdl(PMDL Mdl) { free(MmGetMdlVirtualAddress(Mdl)); }

static VOID ExpireTimer(VOID)
{
    PKDPC Dpc = Device->Timer.Dpc;
    KIRQL Irql;

    HostExpireTimer(&Device->Timer);
    HOST_CHECK(KeRemoveQueueDpc(Dpc));
    KeRaiseIrql(DISPATCH_LEVEL, &Irql);
    Dpc->DeferredRoutine(Dpc, Dpc->DeferredContext, NULL, NULL);
    KeLowerIrql(Irql);
}

static VOID Wait(ULONG64 Time) { HostSetInterruptTime(HostGetInterruptTime() + Time); }

/* Loudness of a tone after the mixer, in dB below what went in */
static double Loss(double Frequency, double Amplitude)
{
    static LONG Frames[PERIOD * 2];
    QCA_MIXER Mixer = { { QCA_GAIN_ONE, QCA_GAIN_ONE }, { QCA_GAIN_ONE, QCA_GAIN_ONE } };
    double Sum = 0;
    ULONG Block, Index, Time = 0;

    for (Block = 0; Block < 100; ++Block)
    {
        for (Index = 0; Index < PERIOD; ++Index, ++Time)
            Frames[2 * Index] = Frames[2 * Index + 1] = (LONG)(Amplitude * 2147483647. * sin(2 * M_PI * Frequency * Time / 48000));
        QcaMix(&Mixer, Out, PERIOD, (PUCHAR)Frames, sizeof(Frames), 0, 32);
        for (Index = 0; Index < PERIOD && Block >= 50; ++Index)
            Sum += (double)Out[Index] * Out[Index];
    }
    return -10 * log10(Sum / (50. * PERIOD) / (Amplitude * Amplitude * 2147483647. * 2147483647. / 2));
}

static VOID TestMixer(VOID)
{
    static SHORT Short[PERIOD * 2];
    static LONG Long[PERIOD * 2], Other[PERIOD];
    QCA_MIXER A, B;
    ULONG Index;
    LONG Level, Last = 0, Jump = 0;

    HOST_CHECK(QcaVolumeToGain(0) == QCA_GAIN_ONE);
    for (Level = QCA_VOLUME_MINIMUM; Level <= 0; Level += QCA_VOLUME_STEP)
    {
        HOST_CHECK(fabs(20 * log10((double)QcaVolumeToGain(Level) / QCA_GAIN_ONE) - Level / 65536.) < 0.001);
        HOST_CHECK(QcaVolumeToGain(Level) > Last);
        Last = QcaVolumeToGain(Level);
    }

    HOST_CHECK(fabs(Loss(1000, 0.9)) < 0.1);
    HOST_CHECK(fabs(Loss(10000, 0.9)) < 0.1);
    HOST_CHECK(fabs(Loss(300, 0.9) - 3) < 0.1);
    HOST_CHECK(fabs(Loss(30, 0.9) - 40) < 0.5);
    HOST_CHECK(fabs(Loss(1000, 0.00001)) < 0.2);

    /* 16 and 32 bits sound the same, and the end of the buffer cannot be heard */
    for (Index = 0; Index < PERIOD * 2; ++Index)
    {
        Short[Index] = (SHORT)(rand() - RAND_MAX / 2);
        Long[Index] = Short[Index] * 65536;
    }
    RtlZeroMemory(&A, sizeof(A));
    A.Goal[0] = QCA_GAIN_ONE / 3;
    A.Goal[1] = QCA_GAIN_ONE;
    B = A;
    QcaMix(&A, Out, PERIOD, (PUCHAR)Short, sizeof(Short), 0, 16);
    QcaMix(&B, Other, PERIOD, (PUCHAR)Long, sizeof(Long), 0, 32);
    HOST_CHECK(!memcmp(Out, Other, sizeof(Out)));
    HOST_CHECK(A.Gain[0] == A.Goal[0] && A.Gain[1] == QCA_GAIN_ONE);
    for (Index = 0; Index < PERIOD * 2; ++Index)
        Long[(Index + 100) % (PERIOD * 2)] = Short[Index] * 65536;
    B = A;
    QcaMix(&A, Out, PERIOD, (PUCHAR)Short, sizeof(Short), 0, 16);
    QcaMix(&B, Other, PERIOD, (PUCHAR)Long, sizeof(Long), 100 * sizeof(LONG), 32);
    HOST_CHECK(!memcmp(Out, Other, sizeof(Out)));

    /* The loudest samples there are, in the worst order */
    RtlZeroMemory(&A, sizeof(A));
    A.Goal[0] = A.Goal[1] = A.Gain[0] = A.Gain[1] = QCA_GAIN_ONE;
    for (Index = 0; Index < PERIOD * 2; ++Index)
        Long[Index] = (Index / 2 / 48) & 1 ? MAXLONG : -MAXLONG - 1;
    for (Level = 0; Level < 20; ++Level)
        QcaMix(&A, Out, PERIOD, (PUCHAR)Long, sizeof(Long), 0, 32);
    for (Index = 0; Index < PERIOD; ++Index)
        HOST_CHECK(Index % 48 > 5 || ((Index / 48) & 1 ? Out[Index] > MAXLONG / 2 : Out[Index] < -(MAXLONG / 2)));

    /* Mute falls without a step, and is silent after it */
    RtlZeroMemory(&A, sizeof(A));
    A.Goal[0] = A.Goal[1] = A.Gain[0] = A.Gain[1] = QCA_GAIN_ONE;
    for (Index = 0; Index < PERIOD * 2; ++Index)
        Long[Index] = (LONG)(1e9 * sin(2 * M_PI * 1000 * (Index / 2) / 48000));
    QcaMix(&A, Out, PERIOD, (PUCHAR)Long, sizeof(Long), 0, 32);
    Last = Out[PERIOD - 1];
    A.Goal[0] = A.Goal[1] = 0;
    QcaMix(&A, Out, PERIOD, (PUCHAR)Long, sizeof(Long), 0, 32);
    for (Index = 0; Index < PERIOD; Last = Out[Index++])
        Jump = max(Jump, labs(Out[Index] - Last));
    HOST_CHECK(Jump < 1.05e9 * 2 * M_PI * 1000 / 48000);
    for (Index = 0; Index < 20; ++Index)
        QcaMix(&A, Out, PERIOD, (PUCHAR)Long, sizeof(Long), 0, 32);
    for (Index = 0; Index < PERIOD; ++Index)
        HOST_CHECK(labs(Out[Index]) < 1000);
}

static ULONG Play(VOID)
{
    KSAUDIO_POSITION Position;

    QcaGetPosition(Device, &Position);
    HOST_CHECK(Position.PlayOffset == Position.WriteOffset && Position.PlayOffset < Device->BufferBytes);
    HOST_CHECK(!(Position.PlayOffset % Device->FrameBytes));
    return (ULONG)Position.PlayOffset;
}

static VOID TestBuffers(VOID)
{
    ULONG Actual;
    PMDL Mdl;

    HOST_CHECK(QcaSetState(Device, KSSTATE_RUN) == STATUS_INVALID_DEVICE_STATE);
    HOST_CHECK(!NT_SUCCESS(QcaAllocateBuffer(Device, 16, 0, 3840, &Mdl, &Actual)));
    HOST_CHECK(!NT_SUCCESS(QcaAllocateBuffer(Device, 16, 65, 3840, &Mdl, &Actual)));
    HOST_CHECK(!NT_SUCCESS(QcaAllocateBuffer(Device, 16, 2, 0, &Mdl, &Actual)));
    HOST_CHECK(!NT_SUCCESS(QcaAllocateBuffer(Device, 16, 2, MAXULONG, &Mdl, &Actual)));
    HOST_CHECK(NT_SUCCESS(QcaAllocateBuffer(Device, 16, 2, 2 * 480 * 4, &Mdl, &Actual)) && Actual == 2 * 480 * 4);
    HOST_CHECK(QcaAllocateBuffer(Device, 16, 2, 3840, &Mdl, &Actual) == STATUS_DEVICE_BUSY);
    QcaFreeBuffer(Device);
    HOST_CHECK(NT_SUCCESS(QcaAllocateBuffer(Device, 16, 2, 2 * 441 * 4, &Mdl, &Actual)) && Actual == 2 * 480 * 4);
    QcaFreeBuffer(Device);
    HOST_CHECK(NT_SUCCESS(QcaAllocateBuffer(Device, 32, 3, 3 * 1024 * 8, &Mdl, &Actual)) && Actual == 3 * 1440 * 8);
    QcaFreeBuffer(Device);
    HOST_CHECK(NT_SUCCESS(QcaAllocateBuffer(Device, 32, 1, 1, &Mdl, &Actual)) && Actual == 960 * 8);
    QcaFreeBuffer(Device);
    QcaFreeBuffer(Device);
}

/* A program that writes one half whenever an event says that it is free: everything arrives once and in order */
static VOID TestStream(ULONG Bits, ULONG Periods)
{
    ULONG Half = Periods * PERIOD, Actual, Round, Index, Written = 0, Taken = 0, Events = 0, Last = 0, Now, Moved, Total = 0;
    static LONG Source[PERIOD * 2];
    QCA_MIXER Mixer = { { 0 } };
    KEVENT Event;
    PMDL Mdl;

    KeInitializeEvent(&Event, SynchronizationEvent, FALSE);
    HOST_CHECK(NT_SUCCESS(QcaAllocateBuffer(Device, Bits, 2, 2 * Half * 2 * Bits / 8, &Mdl, &Actual)));
    HOST_CHECK(Actual == 2 * Half * 2 * Bits / 8);
    HOST_CHECK(NT_SUCCESS(QcaRegisterEvent(Device, &Event, TRUE)));
#define SAMPLE(n) ((LONG)((ULONG)(n) * 2654435761U) >> 4 & ~0xffff)
#define WRITE(at, n) do { if (Bits == 16) ((PSHORT)Device->Buffer)[at] = (SHORT)(SAMPLE(n) >> 16); else ((PLONG)Device->Buffer)[at] = SAMPLE(n); } while (0)
    for (; Written < 4 * Half; ++Written)
        WRITE(Written, Written);
    QcaSetVolume(Device, 0, 0);
    QcaSetVolume(Device, 1, 0);
    Mixer.Goal[0] = Mixer.Goal[1] = QCA_GAIN_ONE;
    QcaResetMixer(&Mixer);
    HOST_CHECK(NT_SUCCESS(QcaSetState(Device, KSSTATE_RUN)) && SwitchedOn && HostTimerSet(&Device->Timer));
    HOST_CHECK(Play() == 0);
    /* The loudspeaker needs a moment to start. Nothing is lost. */
    for (Index = 0; Index < 30; ++Index)
    {
        Wait(PERIOD_100NS);
        ExpireTimer();
    }
    HOST_CHECK(Play() == 0 && !KeReadStateEvent(&Event));
    for (Round = 0; Round < 40 * Periods; ++Round)
    {
        for (Index = 0; Index < PERIOD * 2; ++Index)
            Source[Index] = SAMPLE(Taken + Index);
        Taken += PERIOD * 2;
        QcaMix(&Mixer, Reference, PERIOD, (PUCHAR)Source, sizeof(Source), 0, 32);
        QcaRender(Device, Out, PERIOD);
        HOST_CHECK(!memcmp(Out, Reference, sizeof(Out)));
        if (KeReadStateEvent(&Event))
        {
            KeClearEvent(&Event);
            ++Events;
            /* The cursor is in the other half now */
            HOST_CHECK(Play() / (Actual / 2) == Events % 2);
            for (Index = 0; Index < Half * 2; ++Index, ++Written)
                WRITE(Written % (4 * Half), Written);
        }
        for (Index = 0; Index < 5; ++Index)
        {
            Now = Play();
            Moved = (Now + Actual - Last) % Actual;
            HOST_CHECK(Moved < Actual / 2);
            Total += Moved;
            Last = Now;
            Wait(PERIOD_100NS / 5);
        }
        ExpireTimer();
    }
    HOST_CHECK(Events == 39);
    HOST_CHECK(Total <= Round * PERIOD * Device->FrameBytes && Total > (Round - 1) * PERIOD * Device->FrameBytes);
    HOST_CHECK(NT_SUCCESS(QcaSetState(Device, KSSTATE_PAUSE)) && !SwitchedOn && !HostTimerSet(&Device->Timer));
    Now = Play();
    Wait(10 * PERIOD_100NS);
    HOST_CHECK(Play() == Now);
    QcaRender(Device, Out, PERIOD);
    for (Index = 0; Index < PERIOD; ++Index)
        HOST_CHECK(!Out[Index]);
    HOST_CHECK(NT_SUCCESS(QcaSetState(Device, KSSTATE_STOP)) && Play() == 0);
    HOST_CHECK(NT_SUCCESS(QcaRegisterEvent(Device, &Event, FALSE)));
    HOST_CHECK(QcaRegisterEvent(Device, &Event, FALSE) == STATUS_NOT_FOUND);
    QcaFreeBuffer(Device);
}

/* During a call nobody asks for samples, but programs still have to get on */
static VOID TestSilence(VOID)
{
    static const ULONG Steps[] = { 10000, 50000, 60000 };
    ULONG Actual, Index, Step, Before, Moves, Time, Events = 0;
    KEVENT Event;
    PMDL Mdl;

    KeInitializeEvent(&Event, SynchronizationEvent, FALSE);
    HOST_CHECK(NT_SUCCESS(QcaAllocateBuffer(Device, 16, 2, 2 * PERIOD * 4, &Mdl, &Actual)));
    HOST_CHECK(NT_SUCCESS(QcaRegisterEvent(Device, &Event, TRUE)));
    HOST_CHECK(NT_SUCCESS(QcaSetState(Device, KSSTATE_RUN)));
    for (Index = 0; Index < 300; ++Index)
    {
        Wait(PERIOD_100NS);
        ExpireTimer();
        Events += KeReadStateEvent(&Event) != 0;
        KeClearEvent(&Event);
    }
    /* A second of patience, then one event for each period */
    HOST_CHECK(Events >= 195 && Events <= 201);

    HOST_CHECK(FastClock == 1);

    /* However late the timer comes, it moves one period at a time, or a program with two of them sees nothing. It catches up. */
    for (Step = 0; Step < RTL_NUMBER_OF(Steps); ++Step)
    {
        for (Index = Moves = 0; Index < 400; ++Index)
        {
            Before = Device->Position;
            Wait(Index % 20 ? Steps[Step] : 3 * PERIOD_100NS);
            ExpireTimer();
            Moves += Device->Position != Before;
        }
        Time = 380 * Steps[Step] + 60 * PERIOD_100NS;
        HOST_CHECK(Moves + 4 >= min(400, Time / PERIOD_100NS) && Moves <= Time / PERIOD_100NS + 4);
    }
    Wait(1000 * PERIOD_100NS);
    ExpireTimer();
    ExpireTimer();
    HOST_CHECK(HostGetInterruptTime() - Device->LastTime <= PERIOD_100NS);
    Play();

    /* The loudspeaker comes back, then stops asking again */
    QcaRender(Device, Out, PERIOD);
    HOST_CHECK(!Device->Silent);
    Wait(PERIOD_100NS);
    Index = Device->Position;
    ExpireTimer();
    HOST_CHECK(Device->Position == Index);
    Wait(20 * PERIOD_100NS);
    ExpireTimer();
    HOST_CHECK(Device->Silent && Device->Position != Index);
    HOST_CHECK(NT_SUCCESS(QcaSetState(Device, KSSTATE_STOP)));
    HOST_CHECK(NT_SUCCESS(QcaRegisterEvent(Device, &Event, FALSE)));
    QcaFreeBuffer(Device);
}

static VOID TestVolume(VOID)
{
    QcaSetVolume(Device, 0, 0x100000);
    HOST_CHECK(QcaGetVolume(Device, 0) == QCA_VOLUME_MAXIMUM && Device->Mixer.Goal[0] == QCA_GAIN_ONE);
    QcaSetVolume(Device, 1, MINLONG);
    HOST_CHECK(QcaGetVolume(Device, 1) == QCA_VOLUME_MINIMUM && Device->Mixer.Goal[1] > 0);
    QcaSetMute(Device, TRUE);
    HOST_CHECK(!Device->Mixer.Goal[0] && !Device->Mixer.Goal[1]);
    QcaSetVolume(Device, 1, 0);
    HOST_CHECK(!Device->Mixer.Goal[1]);
    QcaSetMute(Device, FALSE);
    HOST_CHECK(Device->Mixer.Goal[1] == QCA_GAIN_ONE);
}

int main(void)
{
    KEVENT Events[QCA_EVENT_COUNT + 1];
    ULONG Index;

    Device = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Device), QCA_TAG);
    QcaInitialize(Device);
    HOST_CHECK(QcaGetVolume(Device, 0) == QCA_VOLUME_DEFAULT);
    TestMixer();
    TestBuffers();
    TestStream(16, 1);
    TestStream(32, 1);
    TestStream(16, 3);
    TestSilence();
    TestVolume();
    for (Index = 0; Index <= QCA_EVENT_COUNT; ++Index)
        HOST_CHECK(NT_SUCCESS(QcaRegisterEvent(Device, &Events[Index], TRUE)) == (Index < QCA_EVENT_COUNT));
    HOST_CHECK(QcaRegisterEvent(Device, NULL, TRUE) == STATUS_INVALID_PARAMETER);
    QcaReference(Device);
    QcaDereference(Device);
    QcaDereference(Device);
    HOST_CHECK(!FastClock && HostPoolAllocations == HostPoolFrees);
    return HOST_CHECK_DONE();
}
