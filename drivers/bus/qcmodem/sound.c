/*
 * PROJECT:     LiberNT Qualcomm Modem Subsystem Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Amplifiers (CS35L36) and microphone converter (RT5514) of the Pixel 3a
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcmodem.h"
#include <libernt/drivers/sdm670power.h>

/* Votes for the clocks of the serial engine: its two bus clocks, and engine 2 of the second group */
#define QCM_BUS_CLOCK_VOTES             0x5200c
#define QCM_BUS_CLOCKS         ((3UL << 20) | (1UL << 24))

/* Pins: one page for each */
#define QCM_PIN_SPACING             0x1000
#define QCM_PIN_LEVEL               0x4
#define QCM_PIN_PULL_DOWN           1
#define QCM_PIN_FUNCTION(Number)    ((Number) << 2)
#define QCM_PIN_OUTPUT              (1UL << 9)
#define QCM_PIN_HIGH                2
#define QCM_PIN_EARPIECE_RESET      14
#define QCM_PIN_SPEAKER_RESET       16

#define QCM_CHIP_EARPIECE           0x40
#define QCM_CHIP_SPEAKER            0x41
#define QCM_CHIP_MICROPHONE         0x57

/* Amplifier */
#define QCM_AMP_IDENTITY            0x0000
#define QCM_AMP_IDENTITY_VALUE      0x35a36
#define QCM_AMP_KEY                 0x0020
#define QCM_AMP_VARIANT             0x0478
#define QCM_AMP_VARIANT_MASK        0xff0000
#define QCM_AMP_VARIANT_12V         0xcc0000
#define QCM_AMP_PATCH_CONTROL       0x0c00
#define QCM_AMP_PATCH_ACCESS        0x0c08
#define QCM_AMP_REVISION            0x200c
#define QCM_AMP_REVISION_B0         0xb0
#define QCM_AMP_ENABLE              0x2014
#define QCM_AMP_BLOCKS              0x2018
#define QCM_AMP_BLOCKS_MORE         0x201c
#define QCM_AMP_OVERRIDE            0x2020
#define QCM_AMP_MUTE                0x2024
#define QCM_AMP_MUTED               0x10
#define QCM_AMP_CLOCK               0x2c04
#define QCM_AMP_CLOCK_OPEN_LOOP     0x800
#define QCM_AMP_CLOCK_ON            0x10
#define QCM_AMP_CLOCK_12288K        (0x33 << 5)
#define QCM_AMP_PORT_ENABLE         0x483c
#define QCM_AMP_PORT_RECEIVE        0x10000
#define QCM_AMP_SOURCE              0x4c00
#define QCM_AMP_SOURCE_PORT         8
#define QCM_AMP_GAIN                0x6c04
#define QCM_AMP_GAIN_MASK           0x3e0
#define QCM_AMP_GAIN_DECIBELS(Gain) ((Gain) << 5)
#define QCM_AMP_STATUS              0xd0000c
#define QCM_AMP_STATUS_PATCHED      0x10000
#define QCM_AMP_STATUS_NOW          0xd0002c
#define QCM_AMP_STATUS_NO_CLOCK     0x2000
#define QCM_AMP_PATCH               0xe02800
#define QCM_AMP_PATCH_B0            0x00dd0102

/* Microphone converter. These registers appear at 18000000. */
#define QCM_MIC_REGISTER(Offset)    (0x18000000 | (Offset))
#define QCM_MIC_IDENTITY            QCM_MIC_REGISTER(0x2ff4)
#define QCM_MIC_IDENTITY_VALUE      0x10ec5514
#define QCM_MIC_POWER               QCM_MIC_REGISTER(0x2008)
#define QCM_MIC_VOLUME              QCM_MIC_REGISTER(0x2190)
#define QCM_MIC_VOLUME_ON           (0x00020401 | (43 << 1))
#define QCM_MIC_MUTE                (1UL << 7)
#define QCM_MIC_VOLUME_MUTED        (QCM_MIC_VOLUME_ON | QCM_MIC_MUTE)
#define QCM_MIC_CLOCKS              QCM_MIC_REGISTER(0x2104)
#define QCM_MIC_CLOCKS_IDLE         0x38020442
#define QCM_MIC_CLOCKS_ON           (QCM_MIC_CLOCKS_IDLE | (1UL << 23))
#define QCM_MIC_POWER_IDLE          0x00220000
#define QCM_MIC_POWER_ON            (QCM_MIC_POWER_IDLE | (1UL << 18) | (1UL << 16))

/* The handset microphone hangs on the microphone supply of the second power chip */
#define QCM_BIAS_ENABLE             0x40
#define QCM_BIAS_ON                 0x80
#define QCM_BIAS_VOLTAGE            0x41
#define QCM_BIAS_1800_MILLIVOLTS    0x20
#define QCM_BIAS_RESISTOR           0x43
#define QCM_BIAS_TEST               0x45
#define QCM_BIAS_MASTER             0x46
#define QCM_BIAS_MASTER_ON          0x30

/* For so long after its supply comes on, the microphone gives a loud noise */
#define QCM_MIC_SETTLE_MILLISECONDS 80

typedef struct _QCM_CHIP_WRITE
{
    ULONG Register;
    ULONG Value;
} QCM_CHIP_WRITE;

typedef struct _QCM_CHIP_CHANGE
{
    ULONG Register;
    ULONG Mask;
    ULONG Value;
} QCM_CHIP_CHANGE;

/* Corrections from the maker for revision B0 */
static const QCM_CHIP_WRITE QcmAmpCorrections[] =
{
    { 0x7064, 0x0929a800 }, { 0x7850, 0x00002fa9 }, { 0x7854, 0x0003f1d5 }, { 0x7858, 0x0003f5e3 }, { 0x785c, 0x00001137 },
    { 0x7860, 0x0001a7a5 }, { 0x7864, 0x0002f16a }, { 0x7868, 0x00003e21 }, { 0x7848, 0x00000001 }, { 0x3854, 0x05180240 },
    { 0x7418, 0x509001c8 }, { 0x394c, 0x028764bd },
};

/* Limits that protect the 10 V variant, and windows of the sample rate detector for a bit clock above 6 MHz. Need the key. */
static const QCM_CHIP_CHANGE QcmAmpLocked[] =
{
    { 0x394c, 0x00078000, 0x0c << 15 },
    { 0x3804, 0x00000004, 0x00000004 },
    { 0x3800, 0x000000ff, 0x00000096 },
    { 0x2d10, 0x000007ff, 3 * 4 + 4 },
    { 0x2d10, 0x00fff800, (8 * 4 + 4) << 12 },
};

/* TODO: Android uses 17 dB, but the audio processor then guards the loudspeaker's movement and heat */
#define QCM_SPEAKER_GAIN            6

/* Board values: 1 uH, 10 V, 1.8 A. Port: slot 0, 32 bits, 48 kHz, the sync signal is one bit ahead, inverted bit clock. */
static const QCM_CHIP_CHANGE QcmAmpSettings[] =
{
    { 0x6c04, 0x000007e0, 0x00000400 },
    { 0x6808, 0x00003f00, 0x00003f00 },
    { 0x7400, 0x00000019, 0x00000018 },
    { 0x3804, 0x00000003, 0x00000001 },
    { 0x3808, 0x0000007f, 0x00000014 },
    { 0x3810, 0x0000ffff, 0x00003c3c },
    { 0x3818, 0x0000000f, 0x00000000 },
    { 0x3814, 0x0000ff03, 0x00007500 },
    { 0x4220, 0x00000003, 0x00000001 },
    { 0x3830, 0x0000003f, 0x00000010 },
    { QCM_AMP_OVERRIDE, 0x00000002, 0x00000000 },
    { 0x4800, 0x00200140, 0x00200100 },
    { 0x4804, 0x00000005, 0x00000000 },
    { 0x4808, 0x00000007, 0x00000000 },
    { 0x4818, 0x00ff0000, 0x00200000 },
    { 0x482c, 0x0000003f, 0x00000000 },
    { 0x2c0c, 0x0000001f, 0x00000003 },
};

/* Brings the digital signal processor of the converter out of the way. Each needs 2 ms. */
static const QCM_CHIP_WRITE QcmMicReset[] =
{
    { 0xfafafafa, 1 }, { 0x18002000, 0x000010ec }, { 0xfafafafa, 1 }, { 0x18002004, 0x00808f81 }, { 0xfafafafa, 1 }, { 0x18002008, 0x00770000 },
    { 0xfafafafa, 1 }, { 0x18002f08, 0x00000006 }, { 0xfafafafa, 1 }, { 0x18002f10, 0x00000000 }, { 0xfafafafa, 1 }, { 0x18002f10, 0x00000001 },
    { 0xfafafafa, 0 }, { 0x18001100, 0x0000031f }, { 0x18001104, 0x00000007 }, { 0x18001108, 0 }, { 0x1800110c, 0 }, { 0x18001110, 0 },
    { 0x18001114, 0 }, { 0x18001118, 0 }, { 0x1800111c, 0 }, { 0x18002000, 0x000010ec }, { 0x18001044, 0 },
};

/* First digital microphone to slot 0: 8 slots of 32 bits. The 12.288 MHz bit clock is doubled, which gives 512 clocks for each sample. */
static const QCM_CHIP_WRITE QcmMicSettings[] =
{
    { QCM_MIC_REGISTER(0x2070), 0x00000040 },
    { QCM_MIC_CLOCKS, QCM_MIC_CLOCKS_IDLE },
    { QCM_MIC_REGISTER(0x20ac), 0x44000eee },
    { QCM_MIC_REGISTER(0x2200), 0x00028704 },
    { QCM_MIC_REGISTER(0x2224), 0x00000800 },
    { QCM_MIC_REGISTER(0x2180), 0x00000003 },
    { QCM_MIC_REGISTER(0x2198), 0x10000342 },
    { QCM_MIC_REGISTER(0x21a8), 0x10000342 },
    { QCM_MIC_REGISTER(0x2010), 0x16030ff0 },
    { QCM_MIC_REGISTER(0x2100), 0x00003004 },
    { QCM_MIC_REGISTER(0x2260), (2 << 16) | (6 << 4) },
    { QCM_MIC_REGISTER(0x2264), 0x00030225 },
    { QCM_MIC_REGISTER(0x2108), 0x00010113 },
    { QCM_MIC_REGISTER(0x20a4), 0x00000002 },
};

static
NTSTATUS
QcmChipChange(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip,
    _In_ ULONG Register,
    _In_ ULONG Mask,
    _In_ ULONG Value)
{
    ULONG Old;
    NTSTATUS Status;

    ASSERT(!(Value & ~Mask));
    Status = QcmChipRead(Bus, Chip, Register, &Old);
    if (NT_SUCCESS(Status) && (Old & Mask) != Value)
        Status = QcmChipWrite(Bus, Chip, Register, (Old & ~Mask) | Value);
    return Status;
}

static
NTSTATUS
QcmChipWriteList(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip,
    _In_reads_(Count) const QCM_CHIP_WRITE *List,
    _In_ ULONG Count,
    _In_ ULONG Milliseconds)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    for (Index = 0; Index < Count && NT_SUCCESS(Status); ++Index)
    {
        Status = QcmChipWrite(Bus, Chip, List[Index].Register, List[Index].Value);
        if (Milliseconds)
            QcmSleep(Milliseconds);
    }
    return Status;
}

static
NTSTATUS
QcmChipChangeList(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip,
    _In_reads_(Count) const QCM_CHIP_CHANGE *List,
    _In_ ULONG Count)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    for (Index = 0; Index < Count && NT_SUCCESS(Status); ++Index)
        Status = QcmChipChange(Bus, Chip, List[Index].Register, List[Index].Mask, List[Index].Value);
    return Status;
}

/* Some registers of the amplifier only accept writes between these */
static
NTSTATUS
QcmAmpLock(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip,
    _In_ BOOLEAN Lock)
{
    NTSTATUS Status = QcmChipWrite(Bus, Chip, QCM_AMP_KEY, Lock ? 0xcccc : 0x5555);

    return NT_SUCCESS(Status) ? QcmChipWrite(Bus, Chip, QCM_AMP_KEY, Lock ? 0x3333 : 0xaaaa) : Status;
}

/* Loads one word into the controller inside the amplifier and lets it run once. Needs the key. */
static
NTSTATUS
QcmAmpPatch(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip)
{
    static const QCM_CHIP_WRITE Load[] =
    {
        { QCM_AMP_PATCH_CONTROL, 0 }, { QCM_AMP_PATCH_ACCESS, 1 }, { QCM_AMP_PATCH, QCM_AMP_PATCH_B0 },
        { QCM_AMP_PATCH_ACCESS, 0 }, { QCM_AMP_PATCH_CONTROL, 1 },
    };
    ULONG Value = 0, Retry;
    NTSTATUS Status;

    QcmSleep(10);
    Status = QcmChipWriteList(Bus, Chip, Load, RTL_NUMBER_OF(Load), 0);
    for (Retry = 0; Retry < 20 && NT_SUCCESS(Status) && !(Value & QCM_AMP_STATUS_PATCHED); ++Retry)
    {
        QcmSleep(2);
        Status = QcmChipRead(Bus, Chip, QCM_AMP_STATUS, &Value);
    }
    if (NT_SUCCESS(Status) && !(Value & QCM_AMP_STATUS_PATCHED))
        Status = STATUS_IO_TIMEOUT;
    if (NT_SUCCESS(Status))
        Status = QcmChipWrite(Bus, Chip, QCM_AMP_STATUS, QCM_AMP_STATUS_PATCHED);
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_PATCH_CONTROL, 1, 0);
    return Status;
}

static
NTSTATUS
QcmAmpPrepare(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip)
{
    ULONG Identity, Revision, Variant;
    NTSTATUS Status;

    Status = QcmChipRead(Bus, Chip, QCM_AMP_IDENTITY, &Identity);
    if (NT_SUCCESS(Status))
        Status = QcmChipRead(Bus, Chip, QCM_AMP_REVISION, &Revision);
    if (NT_SUCCESS(Status))
        Status = QcmChipRead(Bus, Chip, QCM_AMP_VARIANT, &Variant);
    if (!NT_SUCCESS(Status))
        return Status;
    DPRINT1("qcmodem: amplifier %x: identity %lx, revision %lx, variant %lx\n", Chip, Identity, Revision, Variant);
    /* FIXME: revision A0 needs other corrections, the 12 V variant other limits */
    if (Identity != QCM_AMP_IDENTITY_VALUE || (Revision >> 8) != QCM_AMP_REVISION_B0 ||
        (Variant & QCM_AMP_VARIANT_MASK) == QCM_AMP_VARIANT_12V)
    {
        return STATUS_NOT_SUPPORTED;
    }
    Status = QcmAmpLock(Bus, Chip, FALSE);
    if (NT_SUCCESS(Status))
        Status = QcmAmpPatch(Bus, Chip);
    if (NT_SUCCESS(Status))
        Status = QcmChipWriteList(Bus, Chip, QcmAmpCorrections, RTL_NUMBER_OF(QcmAmpCorrections), 0);
    if (NT_SUCCESS(Status))
        Status = QcmChipChangeList(Bus, Chip, QcmAmpLocked, RTL_NUMBER_OF(QcmAmpLocked));
    if (NT_SUCCESS(Status))
        Status = QcmAmpLock(Bus, Chip, TRUE);
    if (NT_SUCCESS(Status))
        Status = QcmChipChangeList(Bus, Chip, QcmAmpSettings, RTL_NUMBER_OF(QcmAmpSettings));
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_MUTE, QCM_AMP_MUTED, QCM_AMP_MUTED);
    return Status;
}

static
NTSTATUS
QcmMicrophonePrepare(
    _In_ PUCHAR Bus)
{
    ULONG Identity;
    NTSTATUS Status;

    Status = QcmChipWriteList(Bus, QCM_CHIP_MICROPHONE, QcmMicReset, RTL_NUMBER_OF(QcmMicReset), 2);
    if (NT_SUCCESS(Status))
        Status = QcmChipRead(Bus, QCM_CHIP_MICROPHONE, QCM_MIC_IDENTITY, &Identity);
    if (!NT_SUCCESS(Status))
        return Status;
    DPRINT1("qcmodem: microphone converter: identity %lx\n", Identity);
    if (Identity != QCM_MIC_IDENTITY_VALUE)
        return STATUS_NOT_SUPPORTED;
    return QcmChipWriteList(Bus, QCM_CHIP_MICROPHONE, QcmMicSettings, RTL_NUMBER_OF(QcmMicSettings), 0);
}

static
VOID
QcmSetPin(
    _In_ PUCHAR Pins,
    _In_ ULONG Number,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Pins + Number * QCM_PIN_SPACING), Value);
}

/* These pins belong to the audio processor. They only answer while it runs, and forget their settings when it powers its part down. */
static
VOID
QcmSetAudioPins(
    _In_ PUCHAR Pins)
{
    QcmSetPin(Pins, 8, QCM_PIN_FUNCTION(3) | QCM_PIN_PULL_DOWN);
    QcmSetPin(Pins, 9, QCM_PIN_FUNCTION(3) | QCM_PIN_PULL_DOWN);
    QcmSetPin(Pins, 10, QCM_PIN_FUNCTION(4) | QCM_PIN_PULL_DOWN);
    QcmSetPin(Pins, 11, QCM_PIN_FUNCTION(2) | QCM_PIN_PULL_DOWN);
}

static
NTSTATUS
QcmBiasSwitch(
    _In_ PQCM_LINK Link,
    _In_ BOOLEAN On)
{
    /* Others use these too, so they stay on. Supply 7 and 1 of the second power chip, 10 of the first. */
    static const struct
    {
        ULONG Resource;
        ULONG Millivolts;
    } Supplies[] = { { 0x41c00, 3088 }, { 0x40d00, 1800 }, { 0x42200, 880 } };
    static const struct
    {
        UCHAR Register;
        UCHAR Mask;
        UCHAR Value;
    } Steps[] =
    {
        /* Without the master bias the supply gives no voltage, though it says that it is on */
        { QCM_BIAS_MASTER, QCM_BIAS_MASTER_ON, QCM_BIAS_MASTER_ON },
        { QCM_BIAS_VOLTAGE, 0xf8, QCM_BIAS_1800_MILLIVOLTS }, { QCM_BIAS_TEST, 0x02, 0x02 }, { QCM_BIAS_RESISTOR, 0x80, 0x80 },
        { QCM_BIAS_ENABLE, 0x45, 0x04 }, { QCM_BIAS_ENABLE, QCM_BIAS_ON, QCM_BIAS_ON }, { QCM_BIAS_RESISTOR, 0x40, 0x40 },
    };
    PQCM_SOUND Sound = &Link->Sound;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    if (!On)
    {
        QcmPowerChange(Sound->BiasRead, Sound->BiasWrite, QCM_BIAS_ENABLE, QCM_BIAS_ON, 0);
        QcmPowerChange(Sound->BiasRead, Sound->BiasWrite, QCM_BIAS_RESISTOR, 0xc0, 0x40);
        return QcmPowerChange(Sound->BiasRead, Sound->BiasWrite, QCM_BIAS_MASTER, QCM_BIAS_MASTER_ON, 0);
    }
    for (Index = 0; Index < RTL_NUMBER_OF(Supplies) && NT_SUCCESS(Status); ++Index)
    {
        Status = QcmRequestPower(Link, Supplies[Index].Resource, Supplies[Index].Millivolts);
        if (NT_SUCCESS(Status))
            Status = QcmRequestPower(Link, Supplies[Index].Resource + QCM_SUPPLY_ENABLE, TRUE);
    }
    for (Index = 0; Index < RTL_NUMBER_OF(Steps) && NT_SUCCESS(Status); ++Index)
        Status = QcmPowerChange(Sound->BiasRead, Sound->BiasWrite, Steps[Index].Register, Steps[Index].Mask, Steps[Index].Value);
    return Status;
}

VOID
QcmSoundPrepare(
    _Inout_ PQCM_LINK Link)
{
    PQCM_SOUND Sound = &Link->Sound;
    PUCHAR North = Sound->PinsNorth, West = Sound->PinsWest;
    PULONG Votes = (PULONG)(Link->Hardware.Clocks + QCM_BUS_CLOCK_VOTES);
    ULONG Pin;
    NTSTATUS Status;

    if (!NT_SUCCESS(Sdm670ClockVote(Votes, QCM_BUS_CLOCKS, 0, NULL)))
        return;
    KeStallExecutionProcessor(200);

    QcmSetPin(North, 55, QCM_PIN_FUNCTION(1));
    QcmSetPin(North, 56, QCM_PIN_FUNCTION(1));
    for (Pin = 65; Pin <= 68; ++Pin)
        QcmSetPin(North, Pin, QCM_PIN_FUNCTION(1) | QCM_PIN_PULL_DOWN);

    QcmSetPin(West + QCM_PIN_LEVEL, QCM_PIN_SPEAKER_RESET, 0);
    QcmSetPin(West, QCM_PIN_SPEAKER_RESET, QCM_PIN_OUTPUT);
    QcmSetPin(West + QCM_PIN_LEVEL, QCM_PIN_EARPIECE_RESET, 0);
    QcmSetPin(West, QCM_PIN_EARPIECE_RESET, QCM_PIN_OUTPUT);
    QcmSleep(2);
    QcmSetPin(West + QCM_PIN_LEVEL, QCM_PIN_EARPIECE_RESET, QCM_PIN_HIGH);
    QcmSetPin(West + QCM_PIN_LEVEL, QCM_PIN_SPEAKER_RESET, QCM_PIN_HIGH);
    QcmSleep(3);

    Status = QcmBusOpen(Sound->Bus);
    if (NT_SUCCESS(Status))
        Status = QcmAmpPrepare(Sound->Bus, QCM_CHIP_EARPIECE);
    if (NT_SUCCESS(Status))
        Status = QcmMicrophonePrepare(Sound->Bus);
    Sound->Ready = NT_SUCCESS(Status);
    DPRINT1("qcmodem: sound chips: 0x%08lx\n", Status);

    /* TODO: speaker mode for calls */
    Status = QcmAmpPrepare(Sound->Bus, QCM_CHIP_SPEAKER);
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Sound->Bus, QCM_CHIP_SPEAKER, QCM_AMP_GAIN, QCM_AMP_GAIN_MASK, QCM_AMP_GAIN_DECIBELS(QCM_SPEAKER_GAIN));
    Sound->SpeakerReady = NT_SUCCESS(Status);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcmodem: the loudspeaker is not usable: 0x%08lx\n", Status);
        QcmSetPin(West + QCM_PIN_LEVEL, QCM_PIN_SPEAKER_RESET, 0);
    }
}

static
NTSTATUS
QcmAmpOn(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip)
{
    ULONG Now = 0;
    NTSTATUS Status;

    /* The clock comes from the port, so the reference can only be taken now */
    Status = QcmChipChange(Bus, Chip, QCM_AMP_CLOCK, QCM_AMP_CLOCK_OPEN_LOOP, QCM_AMP_CLOCK_OPEN_LOOP);
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_CLOCK, 0x7e0 | QCM_AMP_CLOCK_ON | 7, QCM_AMP_CLOCK_12288K);
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_CLOCK, QCM_AMP_CLOCK_OPEN_LOOP, 0);
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_CLOCK, QCM_AMP_CLOCK_ON, QCM_AMP_CLOCK_ON);
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_PORT_ENABLE, QCM_AMP_PORT_RECEIVE, QCM_AMP_PORT_RECEIVE);
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_BLOCKS_MORE, 0x10, 0x10);
    /* The amplifier itself, and the voltage converter that feeds it */
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_BLOCKS, 0x31, 0x21);
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_ENABLE, 1, 1);
    QcmSleep(3);
    if (NT_SUCCESS(Status))
        Status = QcmChipRead(Bus, Chip, QCM_AMP_STATUS_NOW, &Now);
    if (Now & QCM_AMP_STATUS_NO_CLOCK)
        DPRINT1("qcmodem: amplifier %x has no clock, %lx\n", Chip, Now);
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_SOURCE, 0x7f, QCM_AMP_SOURCE_PORT);
    if (NT_SUCCESS(Status))
        Status = QcmChipChange(Bus, Chip, QCM_AMP_MUTE, QCM_AMP_MUTED, 0);
    return Status;
}

static
VOID
QcmAmpOff(
    _In_ PUCHAR Bus,
    _In_ UCHAR Chip)
{
    /* Each is tried, whatever becomes of the others */
    QcmChipChange(Bus, Chip, QCM_AMP_SOURCE, 0x7f, 0);
    QcmChipChange(Bus, Chip, QCM_AMP_MUTE, QCM_AMP_MUTED, QCM_AMP_MUTED);
    QcmChipChange(Bus, Chip, QCM_AMP_ENABLE, 1, 0);
    QcmSleep(3);
    QcmChipChange(Bus, Chip, QCM_AMP_BLOCKS, 0x31, 0x10);
    QcmChipChange(Bus, Chip, QCM_AMP_PORT_ENABLE, QCM_AMP_PORT_RECEIVE, 0);
}

/* The converter must have its clock */
static
NTSTATUS
QcmMicrophoneMute(
    _In_ PUCHAR Bus,
    _In_ BOOLEAN Muted)
{
    ULONG Value;
    NTSTATUS Status;

    Status = QcmChipWrite(Bus, QCM_CHIP_MICROPHONE, QCM_MIC_VOLUME, Muted ? QCM_MIC_VOLUME_MUTED : QCM_MIC_VOLUME_ON);
    /* Nobody may believe that they are not heard when they are */
    if (NT_SUCCESS(Status))
        Status = QcmChipRead(Bus, QCM_CHIP_MICROPHONE, QCM_MIC_VOLUME, &Value);
    if (NT_SUCCESS(Status) && !(Value & QCM_MIC_MUTE) != !Muted)
        Status = STATUS_IO_DEVICE_ERROR;
    return Status;
}

NTSTATUS
QcmSoundMute(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN Muted)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Link->Sound.Ready)
        return STATUS_DEVICE_NOT_READY;
    /* Before that, the switch follows it */
    if (Link->Audio.Step == QcmAudioRunning)
        Status = QcmMicrophoneMute(Link->Sound.Bus, Muted);
    if (NT_SUCCESS(Status))
        Link->Sound.Muted = Muted;
    DPRINT1("qcmodem: microphone %s: 0x%08lx\n", Muted ? "muted" : "on", Status);
    return Status;
}

/* The clocks of both ports must run */
VOID
QcmSoundSwitch(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN On)
{
    PUCHAR Bus = Link->Sound.Bus;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Link->Sound.Ready)
        return;
    if (On)
    {
        QcmSetAudioPins(Link->Sound.AudioPins);
        Status = QcmBiasSwitch(Link, TRUE);
        if (NT_SUCCESS(Status))
            Status = QcmChipWrite(Bus, QCM_CHIP_MICROPHONE, QCM_MIC_POWER, QCM_MIC_POWER_ON);
        if (NT_SUCCESS(Status))
            Status = QcmChipWrite(Bus, QCM_CHIP_MICROPHONE, QCM_MIC_CLOCKS, QCM_MIC_CLOCKS_ON);
        if (NT_SUCCESS(Status))
            Status = QcmAmpOn(Bus, QCM_CHIP_EARPIECE);
        /* This also gives the converter its clock, without which the volume register takes no value */
        QcmSleep(QCM_MIC_SETTLE_MILLISECONDS);
        if (NT_SUCCESS(Status))
            Status = QcmMicrophoneMute(Bus, Link->Sound.Muted);
    }
    else
    {
        QcmAmpOff(Bus, QCM_CHIP_EARPIECE);
        QcmChipWrite(Bus, QCM_CHIP_MICROPHONE, QCM_MIC_VOLUME, QCM_MIC_VOLUME_MUTED);
        QcmChipWrite(Bus, QCM_CHIP_MICROPHONE, QCM_MIC_CLOCKS, QCM_MIC_CLOCKS_IDLE);
        QcmChipWrite(Bus, QCM_CHIP_MICROPHONE, QCM_MIC_POWER, QCM_MIC_POWER_IDLE);
        QcmBiasSwitch(Link, FALSE);
    }
    DPRINT1("qcmodem: sound chips %s: 0x%08lx\n", On ? "on" : "off", Status);
}

VOID
QcmSpeakerSwitch(
    _Inout_ PQCM_LINK Link,
    _In_ BOOLEAN On)
{
    PUCHAR Bus = Link->Sound.Bus;
    NTSTATUS Status = STATUS_SUCCESS;

    ASSERT(Link->Sound.SpeakerReady);
    if (On)
    {
        QcmSetAudioPins(Link->Sound.AudioPins);
        Status = QcmAmpOn(Bus, QCM_CHIP_SPEAKER);
    }
    if (!On || !NT_SUCCESS(Status))
        QcmAmpOff(Bus, QCM_CHIP_SPEAKER);
    DPRINT1("qcmodem: loudspeaker %s: 0x%08lx\n", On ? "on" : "off", Status);
}
