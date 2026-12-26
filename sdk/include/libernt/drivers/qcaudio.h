/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How the sound driver reaches the loudspeaker behind the audio processor
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* The modem driver registers this GUID as a device interface and answers IRP_MN_QUERY_INTERFACE for it */
DEFINE_GUID(GUID_QCAUDIO_PLAYBACK, 0x5d0b7c52, 0x9e1f, 0x4c36, 0xa4, 0x0b, 0x73, 0xc8, 0x16, 0xe2, 0x4f, 0x9d);

#define QCAUDIO_PLAYBACK_VERSION    1
#define QCAUDIO_SAMPLE_RATE         48000
/* The routine is always asked for this many samples */
#define QCAUDIO_PERIOD_SAMPLES      480
/* So many periods are on their way to the loudspeaker */
#define QCAUDIO_PERIODS_AHEAD       4

/* Fills in the next samples: one channel, signed, at PASSIVE_LEVEL, every 10 ms while the loudspeaker plays */
typedef VOID (NTAPI *PQCAUDIO_RENDER_ROUTINE)(_In_ PVOID Context, _Out_writes_(Count) PLONG Samples, _In_ ULONG Count);

typedef struct _QCAUDIO_PLAYBACK_INTERFACE
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;

    /* One client at a time. PASSIVE_LEVEL. */
    NTSTATUS (NTAPI *Attach)(_In_ PVOID Context, _In_ PQCAUDIO_RENDER_ROUTINE Routine, _In_ PVOID RoutineContext);

    /* After this returns, the routine is not called again. PASSIVE_LEVEL, not from the routine. */
    VOID (NTAPI *Detach)(_In_ PVOID Context);

    /* Up to DISPATCH_LEVEL */
    VOID (NTAPI *Switch)(_In_ PVOID Context, _In_ BOOLEAN On);
} QCAUDIO_PLAYBACK_INTERFACE, *PQCAUDIO_PLAYBACK_INTERFACE;
