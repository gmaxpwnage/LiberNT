/*
 * PROJECT:     LiberNT Qualcomm Loudspeaker Audio Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Moves through the buffer of the stream at the pace of the loudspeaker
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomaudio.h"

/* In units of 100 ns */
#define QCA_PERIOD_TIME             (10000000ULL * QCAUDIO_PERIOD_SAMPLES / QCAUDIO_SAMPLE_RATE)
/* The loudspeaker may take this long to start, or to ask again */
#define QCA_START_PATIENCE          10000000ULL
#define QCA_PATIENCE                1500000ULL
#define QCA_TIMER_MS                5
#define QCA_TIMER_RESOLUTION        10000
/* Further behind than this, the timer does not catch up any more */
#define QCA_LATE_MAXIMUM            (10 * QCA_PERIOD_TIME)

/* Takes one period from the buffer, or only passes over it if there is nobody to hear it. The lock is held. */
static
VOID
QcaAdvance(
    _Inout_ PQCA_DEVICE Device,
    _Out_writes_opt_(QCAUDIO_PERIOD_SAMPLES) PLONG Samples)
{
    ULONG Bytes = QCAUDIO_PERIOD_SAMPLES * Device->FrameBytes, Index;

    ASSERT(Device->Running && Device->Buffer);
    ASSERT(!(Device->PeriodBytes % Bytes) && !(Device->BufferBytes % Device->PeriodBytes));
    if (Samples)
        QcaMix(&Device->Mixer, Samples, QCAUDIO_PERIOD_SAMPLES, Device->Buffer, Device->BufferBytes, Device->Position, Device->SampleBits);
    /* The part before this position is free again */
    if (Device->Started && !(Device->Position % Device->PeriodBytes))
    {
        for (Index = 0; Index < QCA_EVENT_COUNT; ++Index)
        {
            if (Device->Events[Index])
                KeSetEvent(Device->Events[Index], IO_SOUND_INCREMENT, FALSE);
        }
    }
    Device->Started = TRUE;
    Device->Position = (Device->Position + Bytes) % Device->BufferBytes;
    Device->LastBytes = Bytes;
}

/* The modem driver calls this on its thread */
VOID
NTAPI
QcaRender(
    _In_ PVOID Context,
    _Out_writes_(Count) PLONG Samples,
    _In_ ULONG Count)
{
    PQCA_DEVICE Device = (PQCA_DEVICE)Context;
    KIRQL Irql;

    ASSERT(Count == QCAUDIO_PERIOD_SAMPLES);
    KeAcquireSpinLock(&Device->Lock, &Irql);
    if (Device->Running)
    {
        QcaAdvance(Device, Samples);
        Device->LastTime = KeQueryInterruptTime();
        Device->Asked = TRUE;
        Device->Silent = FALSE;
    }
    else
    {
        RtlZeroMemory(Samples, Count * sizeof(*Samples));
    }
    KeReleaseSpinLock(&Device->Lock, Irql);
}

/* Programs wait for the position to move. A call, or a modem that does not run, must not stop them. */
static
VOID
NTAPI
QcaTimer(
    _In_ PKDPC Dpc,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    PQCA_DEVICE Device = (PQCA_DEVICE)Context;
    ULONG64 Now;

    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    KeAcquireSpinLockAtDpcLevel(&Device->Lock);
    Now = KeQueryInterruptTime();
    if (Device->Running && !Device->Silent && Now - Device->LastTime > (Device->Asked ? QCA_PATIENCE : QCA_START_PATIENCE))
    {
        Device->Silent = TRUE;
        Device->LastTime = Now - QCA_PERIOD_TIME;
    }
    /* One period at a time: a buffer can have only two, and nobody would notice a whole round */
    if (Device->Running && Device->Silent && Now - Device->LastTime >= QCA_PERIOD_TIME)
    {
        QcaAdvance(Device, NULL);
        Device->LastTime += QCA_PERIOD_TIME;
        if (Now - Device->LastTime > QCA_LATE_MAXIMUM)
            Device->LastTime = Now;
    }
    KeReleaseSpinLockFromDpcLevel(&Device->Lock);
}

/* The lock is held, or the device is new */
static
VOID
QcaUpdateGain(
    _Inout_ PQCA_DEVICE Device)
{
    ULONG Channel;

    for (Channel = 0; Channel < QCA_CHANNELS; ++Channel)
        Device->Mixer.Goal[Channel] = Device->Mute ? 0 : QcaVolumeToGain(Device->Volume[Channel]);
}

VOID
QcaInitialize(
    _Out_ PQCA_DEVICE Device)
{
    ULONG Channel;

    RtlZeroMemory(Device, sizeof(*Device));
    Device->References = 1;
    KeInitializeSpinLock(&Device->Lock);
    KeInitializeEvent(&Device->OpenDone, NotificationEvent, TRUE);
    KeInitializeTimer(&Device->Timer);
    KeInitializeDpc(&Device->TimerDpc, QcaTimer, Device);
    for (Channel = 0; Channel < QCA_CHANNELS; ++Channel)
        Device->Volume[Channel] = QCA_VOLUME_DEFAULT;
    QcaUpdateGain(Device);
}

VOID
QcaReference(
    _Inout_ PQCA_DEVICE Device)
{
    ASSERT(Device->References > 0);
    InterlockedIncrement(&Device->References);
}

VOID
QcaDereference(
    _Inout_ PQCA_DEVICE Device)
{
    ASSERT(Device->References > 0);
    if (InterlockedDecrement(&Device->References))
        return;
    ASSERT(!Device->Running && !Device->Mdl && !Device->Attached);
    KeFlushQueuedDpcs();
    ExFreePoolWithTag(Device, QCA_TAG);
}

NTSTATUS
QcaAllocateBuffer(
    _Inout_ PQCA_DEVICE Device,
    _In_ ULONG SampleBits,
    _In_ ULONG Notifications,
    _In_ ULONG RequestedBytes,
    _Out_ PMDL *Mdl,
    _Out_ PULONG ActualBytes)
{
    ULONG FrameBytes = QCA_CHANNELS * SampleBits / 8, Smallest = QCAUDIO_PERIOD_SAMPLES * FrameBytes, Period;
    PHYSICAL_ADDRESS Low, High, Skip;
    PMDL Pages;
    PVOID Buffer;

    PAGED_CODE();
    ASSERT(SampleBits == 16 || SampleBits == 32);
    if (Device->Mdl)
        return STATUS_DEVICE_BUSY;
    if (!Notifications || Notifications > QCA_NOTIFICATION_MAXIMUM || !RequestedBytes || RequestedBytes > QCA_BUFFER_MAXIMUM)
        return STATUS_INVALID_PARAMETER;
    /* The loudspeaker takes whole periods, so the buffer consists of them */
    Period = max(RequestedBytes / Notifications, 1);
    Period = (Period + Smallest - 1) / Smallest * Smallest;
    /* It never takes from the part that is written */
    if (Notifications == 1)
        Period = max(Period, 2 * Smallest);

    Low.QuadPart = 0;
    High.QuadPart = -1;
    Skip.QuadPart = 0;
    Pages = MmAllocatePagesForMdlEx(Low, High, Skip, Period * Notifications, MmCached, MM_ALLOCATE_FULLY_REQUIRED);
    if (!Pages)
        return STATUS_INSUFFICIENT_RESOURCES;
    Buffer = MmMapLockedPagesSpecifyCache(Pages, KernelMode, MmCached, NULL, FALSE, NormalPagePriority);
    if (!Buffer)
    {
        MmFreePagesFromMdl(Pages);
        ExFreePool(Pages);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(Buffer, Period * Notifications);
    Device->Mdl = Pages;
    Device->Buffer = (PUCHAR)Buffer;
    Device->BufferBytes = Period * Notifications;
    Device->PeriodBytes = Period;
    Device->SampleBits = SampleBits;
    Device->FrameBytes = FrameBytes;
    Device->Position = 0;
    Device->LastBytes = 0;
    *Mdl = Pages;
    *ActualBytes = Device->BufferBytes;
    return STATUS_SUCCESS;
}

VOID
QcaFreeBuffer(
    _Inout_ PQCA_DEVICE Device)
{
    PAGED_CODE();
    ASSERT(!Device->Running);
    if (!Device->Mdl)
        return;
    MmUnmapLockedPages(Device->Buffer, Device->Mdl);
    MmFreePagesFromMdl(Device->Mdl);
    ExFreePool(Device->Mdl);
    Device->Mdl = NULL;
    Device->Buffer = NULL;
    Device->BufferBytes = 0;
}

NTSTATUS
QcaSetState(
    _Inout_ PQCA_DEVICE Device,
    _In_ KSSTATE State)
{
    BOOLEAN Run = (State == KSSTATE_RUN), Changed;
    LARGE_INTEGER Due;
    KIRQL Irql;

    if (Run && !Device->Buffer)
        return STATUS_INVALID_DEVICE_STATE;
    KeAcquireSpinLock(&Device->Lock, &Irql);
    Changed = (Device->Running != Run);
    if (Run && Changed)
    {
        Device->LastTime = KeQueryInterruptTime();
        Device->LastBytes = 0;
        Device->Asked = Device->Silent = Device->Started = FALSE;
        QcaResetMixer(&Device->Mixer);
    }
    Device->Running = Run;
    if (State == KSSTATE_STOP)
        Device->Position = Device->LastBytes = 0;
    KeReleaseSpinLock(&Device->Lock, Irql);
    if (Changed)
        ExSetTimerResolution(QCA_TIMER_RESOLUTION, Run);
    if (Run)
    {
        Due.QuadPart = -10000LL * QCA_TIMER_MS;
        KeSetTimerEx(&Device->Timer, Due, QCA_TIMER_MS, &Device->TimerDpc);
    }
    else
    {
        KeCancelTimer(&Device->Timer);
    }
    QcaSwitchModem(Device);
    return STATUS_SUCCESS;
}

VOID
QcaGetPosition(
    _Inout_ PQCA_DEVICE Device,
    _Out_ PKSAUDIO_POSITION Position)
{
    ULONG Bytes = 0;
    ULONG64 Elapsed;
    KIRQL Irql;

    KeAcquireSpinLock(&Device->Lock, &Irql);
    /* The samples of a period play one after the other. The next period only begins when it is taken. */
    if (Device->LastBytes)
    {
        Bytes = Device->LastBytes - Device->FrameBytes;
        Elapsed = KeQueryInterruptTime() - Device->LastTime;
        if (Device->Running && Elapsed < QCA_PERIOD_TIME)
            Bytes = min(Bytes, (ULONG)(Elapsed * QCAUDIO_SAMPLE_RATE / 10000000) * Device->FrameBytes);
        Bytes = (Device->Position + Device->BufferBytes - Device->LastBytes + Bytes) % Device->BufferBytes;
    }
    else
    {
        Bytes = Device->Position;
    }
    KeReleaseSpinLock(&Device->Lock, Irql);
    Position->PlayOffset = Position->WriteOffset = Bytes;
}

NTSTATUS
QcaRegisterEvent(
    _Inout_ PQCA_DEVICE Device,
    _In_ PKEVENT Event,
    _In_ BOOLEAN Register)
{
    PKEVENT Old = Register ? NULL : Event, New = Register ? Event : NULL;
    NTSTATUS Status = Register ? STATUS_INSUFFICIENT_RESOURCES : STATUS_NOT_FOUND;
    ULONG Index;
    KIRQL Irql;

    if (!Event)
        return STATUS_INVALID_PARAMETER;
    KeAcquireSpinLock(&Device->Lock, &Irql);
    for (Index = 0; Index < QCA_EVENT_COUNT; ++Index)
    {
        if (Device->Events[Index] != Old)
            continue;
        Device->Events[Index] = New;
        Status = STATUS_SUCCESS;
        break;
    }
    KeReleaseSpinLock(&Device->Lock, Irql);
    return Status;
}

LONG
QcaGetVolume(
    _Inout_ PQCA_DEVICE Device,
    _In_ ULONG Channel)
{
    ASSERT(Channel < QCA_CHANNELS);
    return Device->Volume[Channel];
}

VOID
QcaSetVolume(
    _Inout_ PQCA_DEVICE Device,
    _In_ ULONG Channel,
    _In_ LONG Level)
{
    KIRQL Irql;

    ASSERT(Channel < QCA_CHANNELS);
    Level = min(max(Level, QCA_VOLUME_MINIMUM), QCA_VOLUME_MAXIMUM);
    KeAcquireSpinLock(&Device->Lock, &Irql);
    Device->Volume[Channel] = Level;
    QcaUpdateGain(Device);
    KeReleaseSpinLock(&Device->Lock, Irql);
}

VOID
QcaSetMute(
    _Inout_ PQCA_DEVICE Device,
    _In_ BOOLEAN Mute)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Device->Lock, &Irql);
    Device->Mute = Mute;
    QcaUpdateGain(Device);
    KeReleaseSpinLock(&Device->Lock, Irql);
}
