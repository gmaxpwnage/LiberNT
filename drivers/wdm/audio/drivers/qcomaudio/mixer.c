/*
 * PROJECT:     LiberNT Qualcomm Loudspeaker Audio Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Turns what programs play into what the loudspeaker gets
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomaudio.h"

/* -0.5 dB, 30 bits behind the point */
#define QCA_HALF_DECIBEL            1013677647LL

/* Butterworth high-pass, second order, 300 Hz at 48 kHz: below that this loudspeaker moves far, and nothing here watches it */
#define QCA_FILTER_BITS             27
#define QCA_FILTER_IN               130542028LL
#define QCA_FILTER_BACK_1           (-260983373LL)
#define QCA_FILTER_BACK_2           126967009LL

LONG
QcaVolumeToGain(
    _In_ LONG Level)
{
    LONG64 Gain = QCA_GAIN_ONE;

    ASSERT(Level <= 0);
    for (; Level <= -QCA_VOLUME_STEP; Level += QCA_VOLUME_STEP)
        Gain = (Gain * QCA_HALF_DECIBEL) >> 30;
    return (LONG)Gain;
}

VOID
QcaResetMixer(
    _Inout_ PQCA_MIXER Mixer)
{
    RtlZeroMemory(Mixer->In, sizeof(Mixer->In));
    RtlZeroMemory(Mixer->Out, sizeof(Mixer->Out));
    RtlCopyMemory(Mixer->Gain, Mixer->Goal, sizeof(Mixer->Gain));
}

static
LONG
QcaFilter(
    _Inout_ PQCA_MIXER Mixer,
    _In_ LONG Sample)
{
    LONG64 Sum;

    Sum = QCA_FILTER_IN * ((LONG64)Sample - 2 * (LONG64)Mixer->In[0] + Mixer->In[1]) - QCA_FILTER_BACK_1 * Mixer->Out[0] -
          QCA_FILTER_BACK_2 * Mixer->Out[1];
    Sum = (Sum + (1LL << (QCA_FILTER_BITS - 1))) >> QCA_FILTER_BITS;
    Mixer->In[1] = Mixer->In[0];
    Mixer->In[0] = Sample;
    Mixer->Out[1] = Mixer->Out[0];
    Mixer->Out[0] = Sum;
    /* Only what leaves is limited. The filter has to remember what it should have been. */
    return (LONG)min(max(Sum, -(LONG64)MAXLONG), (LONG64)MAXLONG);
}

VOID
QcaMix(
    _Inout_ PQCA_MIXER Mixer,
    _Out_writes_(Count) PLONG Samples,
    _In_ ULONG Count,
    _In_reads_bytes_(BufferBytes) const UCHAR *Buffer,
    _In_ ULONG BufferBytes,
    _In_ ULONG Position,
    _In_ ULONG SampleBits)
{
    ULONG Channel, Index, FrameBytes = QCA_MIXER_CHANNELS * SampleBits / 8;
    LONG64 Step[QCA_MIXER_CHANNELS], Gain[QCA_MIXER_CHANNELS], Sum;
    LONG Sample;

    ASSERT(Count);
    ASSERT(SampleBits == 16 || SampleBits == 32);
    ASSERT(Position < BufferBytes && !(BufferBytes % FrameBytes) && !(Position % FrameBytes));
    ASSERT(Count * FrameBytes <= BufferBytes);
    for (Channel = 0; Channel < QCA_MIXER_CHANNELS; ++Channel)
    {
        ASSERT(Mixer->Goal[Channel] >= 0 && Mixer->Goal[Channel] <= QCA_GAIN_ONE);
        Gain[Channel] = Mixer->Gain[Channel];
        Step[Channel] = ((LONG64)Mixer->Goal[Channel] - Mixer->Gain[Channel]) / (LONG)Count;
        Mixer->Gain[Channel] = Mixer->Goal[Channel];
    }
    for (Index = 0; Index < Count; ++Index)
    {
        Sum = 0;
        for (Channel = 0; Channel < QCA_MIXER_CHANNELS; ++Channel)
        {
            Sample = (SampleBits == 16) ? ((const SHORT *)(Buffer + Position))[Channel] * 0x10000 : ((const LONG *)(Buffer + Position))[Channel];
            Gain[Channel] += Step[Channel];
            Sum += Sample * Gain[Channel];
        }
        /* The mean of both channels */
        Samples[Index] = QcaFilter(Mixer, (LONG)(Sum >> 31));
        Position += FrameBytes;
        if (Position == BufferBytes)
            Position = 0;
    }
}
