/*
 * PROJECT:     LiberNT Qualcomm Loudspeaker Audio Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Driver state
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#include <ntddk.h>
#include <portcls.h>
#include <ksmedia.h>
#include <libernt/drivers/qcaudio.h>
#include "mixer.h"
#define NDEBUG
#include <debug.h>

#define QCA_TAG                     'uAcQ'
#define QCA_CHANNELS                QCA_MIXER_CHANNELS
#define QCA_EVENT_COUNT             4
#define QCA_NOTIFICATION_MAXIMUM    64
#define QCA_BUFFER_MAXIMUM          0x80000

/* KS volume: 1/65536 dB */
#define QCA_VOLUME_STEP             0x8000
#define QCA_VOLUME_MINIMUM          (-60 * 0x10000)
#define QCA_VOLUME_MAXIMUM          0
#define QCA_VOLUME_DEFAULT          (-12 * 0x10000)

typedef struct _QCA_DEVICE
{
    volatile LONG References;

    /* The buffer, its position, the events, the volume and the mixer */
    KSPIN_LOCK Lock;
    PMDL Mdl;
    PUCHAR Buffer;
    ULONG BufferBytes;
    /* One event after each of these */
    ULONG PeriodBytes;
    ULONG SampleBits;
    ULONG FrameBytes;
    BOOLEAN Running;
    /* Taken from the buffer so far, how much of that the last time, and when */
    ULONG Position;
    ULONG LastBytes;
    ULONG64 LastTime;
    /* The loudspeaker asks for samples. If it does not, time passes in silence. */
    BOOLEAN Asked;
    BOOLEAN Silent;
    BOOLEAN Started;
    PKEVENT Events[QCA_EVENT_COUNT];
    LONG Volume[QCA_CHANNELS];
    BOOLEAN Mute;
    QCA_MIXER Mixer;
    KTIMER Timer;
    KDPC TimerDpc;

    volatile LONG StreamOpen;

    /* The modem driver */
    PVOID Notification;
    UNICODE_STRING ModemName;
    WORK_QUEUE_ITEM OpenItem;
    KEVENT OpenDone;
    PFILE_OBJECT ModemFile;
    QCAUDIO_PLAYBACK_INTERFACE Modem;
    volatile BOOLEAN Attached;
} QCA_DEVICE, *PQCA_DEVICE;

/* What PortCls keeps for itself comes first */
typedef struct _QCA_EXTENSION
{
    ULONG_PTR PortClass[64];
    PQCA_DEVICE Device;
} QCA_EXTENSION, *PQCA_EXTENSION;

#ifdef __cplusplus
extern "C" {
#endif

/* engine.c */

/* The device starts with one reference. The last one frees it. */
VOID
QcaInitialize(
    _Out_ PQCA_DEVICE Device);

VOID
QcaReference(
    _Inout_ PQCA_DEVICE Device);

VOID
QcaDereference(
    _Inout_ PQCA_DEVICE Device);

NTSTATUS
QcaAllocateBuffer(
    _Inout_ PQCA_DEVICE Device,
    _In_ ULONG SampleBits,
    _In_ ULONG Notifications,
    _In_ ULONG RequestedBytes,
    _Out_ PMDL *Mdl,
    _Out_ PULONG ActualBytes);

/* The stream must not run */
VOID
QcaFreeBuffer(
    _Inout_ PQCA_DEVICE Device);

NTSTATUS
QcaSetState(
    _Inout_ PQCA_DEVICE Device,
    _In_ KSSTATE State);

VOID
QcaGetPosition(
    _Inout_ PQCA_DEVICE Device,
    _Out_ PKSAUDIO_POSITION Position);

NTSTATUS
QcaRegisterEvent(
    _Inout_ PQCA_DEVICE Device,
    _In_ PKEVENT Event,
    _In_ BOOLEAN Register);

LONG
QcaGetVolume(
    _Inout_ PQCA_DEVICE Device,
    _In_ ULONG Channel);

VOID
QcaSetVolume(
    _Inout_ PQCA_DEVICE Device,
    _In_ ULONG Channel,
    _In_ LONG Level);

VOID
QcaSetMute(
    _Inout_ PQCA_DEVICE Device,
    _In_ BOOLEAN Mute);

VOID
NTAPI
QcaRender(
    _In_ PVOID Context,
    _Out_writes_(Count) PLONG Samples,
    _In_ ULONG Count);

/* modem.c */

NTSTATUS
QcaFindModem(
    _Inout_ PQCA_DEVICE Device,
    _In_ PDRIVER_OBJECT DriverObject);

VOID
QcaCloseModem(
    _Inout_ PQCA_DEVICE Device);

VOID
QcaSwitchModem(
    _Inout_ PQCA_DEVICE Device);

#ifdef __cplusplus
}

/* miniport.cpp */

NTSTATUS
QcaCreateTopology(
    _In_ PQCA_DEVICE Device,
    _Out_ PUNKNOWN *Miniport);

NTSTATUS
QcaCreateWave(
    _In_ PQCA_DEVICE Device,
    _Out_ PUNKNOWN *Miniport);
#endif
