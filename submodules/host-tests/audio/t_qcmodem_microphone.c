/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Microphone of the Qualcomm modem driver in a call, against a model of its supply and its converter
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/bus/qcmodem/sound.c"
#include <hostrt.h>

#define CHIP_REGISTERS  64

static QCM_LINK *Link;
static UCHAR Power[256], AudioPins[QCM_AUDIO_PINS_SPAN];
static ULONG Now, SupplyOnAt;
static BOOLEAN Supplied;
static struct { UCHAR Chip; ULONG Register, Value; } Chips[CHIP_REGISTERS];
static ULONG ChipCount;

/* As measured on the phone: the enable bit alone gives no voltage */
static VOID UpdateSupply(VOID)
{
    BOOLEAN On = (Power[0x40] & 0x80) && (Power[0x46] & 0x30) == 0x30;

    if (On && !Supplied)
        SupplyOnAt = Now;
    Supplied = On;
}

static PULONG ChipRegister(UCHAR Chip, ULONG Register)
{
    ULONG Index;

    for (Index = 0; Index < ChipCount; ++Index)
    {
        if (Chips[Index].Chip == Chip && Chips[Index].Register == Register)
            return &Chips[Index].Value;
    }
    HOST_CHECK(ChipCount < CHIP_REGISTERS);
    Chips[ChipCount].Chip = Chip;
    Chips[ChipCount].Register = Register;
    return &Chips[ChipCount++].Value;
}

VOID QcmSleep(ULONG Milliseconds)
{
    Now += Milliseconds;
}

NTSTATUS QcmBusOpen(PUCHAR Bus)
{
    (void)Bus;
    return STATUS_SUCCESS;
}

NTSTATUS QcmRequestPower(PQCM_LINK Which, ULONG Resource, ULONG Value)
{
    (void)Resource; (void)Value;
    HOST_CHECK(Which == Link);
    return STATUS_SUCCESS;
}

NTSTATUS QcmPowerChange(PUCHAR ReadChannel, PUCHAR WriteChannel, UCHAR Register, UCHAR Mask, UCHAR Value)
{
    HOST_CHECK(ReadChannel == Link->Sound.BiasRead && WriteChannel == Link->Sound.BiasWrite && !(Value & ~Mask));
    Power[Register] = (Power[Register] & ~Mask) | Value;
    UpdateSupply();
    return STATUS_SUCCESS;
}

NTSTATUS QcmChipRead(PUCHAR Bus, UCHAR Chip, ULONG Register, PULONG Value)
{
    (void)Bus;
    *Value = *ChipRegister(Chip, Register);
    return STATUS_SUCCESS;
}

NTSTATUS QcmChipWrite(PUCHAR Bus, UCHAR Chip, ULONG Register, ULONG Value)
{
    (void)Bus;
    *ChipRegister(Chip, Register) = Value;
    if (Chip == QCM_CHIP_MICROPHONE && Register == QCM_MIC_VOLUME && !(Value & (1UL << 7)))
    {
        HOST_CHECK(Supplied);
        /* The microphone starts with noise at full level */
        HOST_CHECK(Now - SupplyOnAt >= 80);
    }
    return STATUS_SUCCESS;
}

int main(void)
{
    ULONG Call;

    Link = calloc(1, sizeof(*Link));
    Link->Sound.Ready = TRUE;
    Link->Sound.Bus = (PUCHAR)1;
    Link->Sound.BiasRead = (PUCHAR)2;
    Link->Sound.BiasWrite = (PUCHAR)3;
    Link->Sound.AudioPins = AudioPins;
    /* Bits of others */
    Power[0x46] = 0x01;

    for (Call = 0; Call < 2; ++Call)
    {
        QcmSoundSwitch(Link, TRUE);
        HOST_CHECK(Supplied);
        HOST_CHECK((Power[0x41] & 0xf8) == 0x20);
        HOST_CHECK(!(*ChipRegister(QCM_CHIP_MICROPHONE, QCM_MIC_VOLUME) & (1UL << 7)));
        HOST_CHECK(Power[0x46] == 0x31);

        QcmSoundSwitch(Link, FALSE);
        HOST_CHECK(!Supplied);
        HOST_CHECK(*ChipRegister(QCM_CHIP_MICROPHONE, QCM_MIC_VOLUME) & (1UL << 7));
        HOST_CHECK(Power[0x46] == 0x01 && !(Power[0x40] & 0x80));
        Now += 1000;
    }
    free(Link);
    return HOST_CHECK_DONE();
}
