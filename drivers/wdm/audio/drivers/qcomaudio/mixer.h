/*
 * PROJECT:     LiberNT Qualcomm Loudspeaker Audio Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Turns what programs play into what the loudspeaker gets
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define QCA_MIXER_CHANNELS          2
#define QCA_GAIN_ONE                (1L << 30)

typedef struct _QCA_MIXER
{
    /* The gain moves to its goal within one call, so that nothing clicks */
    LONG Gain[QCA_MIXER_CHANNELS];
    LONG Goal[QCA_MIXER_CHANNELS];
    /* Filter: the last two samples that came in and went out. The latter can be larger than a sample. */
    LONG In[2];
    LONG64 Out[2];
} QCA_MIXER, *PQCA_MIXER;

#ifdef __cplusplus
extern "C" {
#endif

/* From 1/65536 dB, at most 0 */
LONG
QcaVolumeToGain(
    _In_ LONG Level);

VOID
QcaResetMixer(
    _Inout_ PQCA_MIXER Mixer);

/* Takes Count frames of two channels from a buffer that starts over at its end, at most once in a call */
VOID
QcaMix(
    _Inout_ PQCA_MIXER Mixer,
    _Out_writes_(Count) PLONG Samples,
    _In_ ULONG Count,
    _In_reads_bytes_(BufferBytes) const UCHAR *Buffer,
    _In_ ULONG BufferBytes,
    _In_ ULONG Position,
    _In_ ULONG SampleBits);

#ifdef __cplusplus
}
#endif
