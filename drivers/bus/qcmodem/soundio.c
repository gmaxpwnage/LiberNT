/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Takes the samples for the loudspeaker from the sound driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"

C_ASSERT(QCAUDIO_SAMPLE_RATE == QCM_SAMPLE_RATE);
C_ASSERT(QCAUDIO_PERIOD_SAMPLES == QCM_PLAYBACK_PERIOD_SAMPLES);
C_ASSERT(QCAUDIO_PERIODS_AHEAD == QCM_PLAYBACK_PERIODS);

VOID
QcmSoundRender(
    _In_ PVOID Context,
    _Out_writes_(Count) PLONG Samples,
    _In_ ULONG Count)
{
    PQCM_DEVICE Device = Context;

    KeWaitForSingleObject(&Device->SoundLock, Executive, KernelMode, FALSE, NULL);
    if (Device->SoundRoutine)
        Device->SoundRoutine(Device->SoundContext, Samples, Count);
    else
        RtlZeroMemory(Samples, Count * sizeof(*Samples));
    KeReleaseMutex(&Device->SoundLock, FALSE);
}

static
NTSTATUS
NTAPI
QcmSoundAttach(
    _In_ PVOID Context,
    _In_ PQCAUDIO_RENDER_ROUTINE Routine,
    _In_ PVOID RoutineContext)
{
    PQCM_DEVICE Device = Context;
    NTSTATUS Status = STATUS_DEVICE_BUSY;

    PAGED_CODE();
    ASSERT(Routine);
    KeWaitForSingleObject(&Device->SoundLock, Executive, KernelMode, FALSE, NULL);
    if (!Device->SoundRoutine)
    {
        Device->SoundRoutine = Routine;
        Device->SoundContext = RoutineContext;
        Status = STATUS_SUCCESS;
    }
    KeReleaseMutex(&Device->SoundLock, FALSE);
    return Status;
}

static
VOID
NTAPI
QcmSoundSwitchClient(
    _In_ PVOID Context,
    _In_ BOOLEAN On)
{
    PQCM_DEVICE Device = Context;

    Device->SoundOn = On;
    KeSetEvent(&Device->WorkEvent, IO_NO_INCREMENT, FALSE);
}

static
VOID
NTAPI
QcmSoundDetach(
    _In_ PVOID Context)
{
    PQCM_DEVICE Device = Context;

    PAGED_CODE();
    QcmSoundSwitchClient(Device, FALSE);
    KeWaitForSingleObject(&Device->SoundLock, Executive, KernelMode, FALSE, NULL);
    Device->SoundRoutine = NULL;
    Device->SoundContext = NULL;
    KeReleaseMutex(&Device->SoundLock, FALSE);
}

VOID
QcmFillSoundInterface(
    _In_ PQCM_DEVICE Device,
    _Out_ PQCAUDIO_PLAYBACK_INTERFACE Interface)
{
    Interface->Size = sizeof(*Interface);
    Interface->Version = QCAUDIO_PLAYBACK_VERSION;
    Interface->Context = Device;
    Interface->InterfaceReference = QcmReference;
    Interface->InterfaceDereference = QcmDereference;
    Interface->Attach = QcmSoundAttach;
    Interface->Detach = QcmSoundDetach;
    Interface->Switch = QcmSoundSwitchClient;
    QcmReference(Device);
}
