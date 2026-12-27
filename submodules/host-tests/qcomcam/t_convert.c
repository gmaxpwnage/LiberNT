/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pictures and exposure control of the Qualcomm camera driver
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "drivers/multimedia/qcomcam/convert.c"
#include <hostrt.h>

#define BLACK 64
#define GUARD 64

static const struct { ULONG Width, Height, LineSize; BOOLEAN TurnRight; CAM_MODE Modes[4]; } Cameras[2] =
{
    { 2016, 1512, 2528, FALSE, { { 1512, 2016, 1 }, { 1080, 1920, 1 }, { 720, 960, 2 }, { 480, 640, 2 } } },
    { 1640, 1232, 2064, TRUE, { { 1232, 1640, 1 }, { 1080, 1440, 1 }, { 600, 800, 2 }, { 480, 640, 2 } } },
};

static CAM_WORK Work;
static CAM_TONE Tone;

static ULONG Sample(const CAM_RAW *Raw, ULONG X, ULONG Y)
{
    const UCHAR *Group = Raw->Data + Y * Raw->LineSize + X / 4 * 5;

    return Group[X % 4] << 2 | (Group[4] >> (X % 4 * 2) & 3);
}

static void SetSample(PUCHAR Data, ULONG LineSize, ULONG X, ULONG Y, ULONG Value)
{
    PUCHAR Group = Data + Y * LineSize + X / 4 * 5;

    Group[X % 4] = (UCHAR)(Value >> 2);
    Group[4] = (UCHAR)((Group[4] & ~(3 << (X % 4 * 2))) | (Value & 3) << (X % 4 * 2));
}

/* Beyond the cut the last sample of the same colour counts again */
static LONG Toned(const CAM_RAW *Raw, ULONG X, ULONG Y, ULONG Right)
{
    if (X >= Right) X -= 2;
    if (Y >= Raw->Height) Y -= 2;
    return Tone.Levels[(Y & 1) * 2 + (X & 1)][Sample(Raw, X, Y)];
}

/* One pixel at a time, from what the picture has to be: the driver works on strips and blocks */
static void CheckPicture(const CAM_RAW *Raw, const CAM_MODE *Mode, const UCHAR *Picture)
{
    ULONG Step = Mode->Step, Top = (Raw->Height - Mode->Width * Step) / 2 & ~1u, Left = (Raw->Width - Mode->Height * Step) / 2 & ~3u;
    ULONG X, Y, Row, Column, SourceX, SourceY, Block, Wrong = 0, Right = Left + Mode->Height * Step;
    const UCHAR *Colors = Picture + Mode->Width * Mode->Height;

    for (Y = 0; Y < Mode->Height; ++Y)
    {
        for (X = 0; X < Mode->Width; ++X)
        {
            Row = Raw->TurnRight ? Mode->Width - 1 - X : X;
            Column = Raw->TurnRight ? Y : Mode->Height - 1 - Y;
            SourceX = Left + Column * Step;
            SourceY = Top + Row * Step;
            Wrong += Picture[Y * Mode->Width + X] != 16 + ((Toned(Raw, SourceX, SourceY, Right) + Toned(Raw, SourceX + 1, SourceY, Right) +
                     Toned(Raw, SourceX, SourceY + 1, Right) + Toned(Raw, SourceX + 1, SourceY + 1, Right) + 128) >> 8);
        }
    }
    HOST_CHECK_MSG(Wrong == 0, "%u of the luma of %ux%u", Wrong, Mode->Width, Mode->Height);
    Wrong = 0;
    for (Y = 0; Y < Mode->Height / 2u; ++Y)
    {
        for (X = 0; X < Mode->Width / 2u; ++X)
        {
            LONG64 Red = 0, Green = 0, Blue = 0, U, V, One = (LONG64)Step << 20;

            Row = Raw->TurnRight ? Mode->Width / 2 - 1 - X : X;
            Column = Raw->TurnRight ? Y : Mode->Height / 2 - 1 - Y;
            for (Block = 0; Block < Step; ++Block)
            {
                SourceX = Left + (Column * Step + Block) * 2;
                SourceY = Top + Row * Step * 2;
                Red += Toned(Raw, SourceX, SourceY, Right);
                Green += Toned(Raw, SourceX + 1, SourceY, Right) + Toned(Raw, SourceX, SourceY + 1, Right);
                Blue += Toned(Raw, SourceX + 1, SourceY + 1, Right);
            }
            U = (U_RED * Red + U_GREEN * Green + U_BLUE * Blue + 128 * One + One / 2) / One;
            V = (V_RED * Red + V_GREEN * Green + V_BLUE * Blue + 128 * One + One / 2) / One;
            Wrong += Colors[Y * Mode->Width + X * 2] != min(max(U, 0), 255) || Colors[Y * Mode->Width + X * 2 + 1] != min(max(V, 0), 255);
        }
    }
    HOST_CHECK_MSG(Wrong == 0, "%u of the colours of %ux%u", Wrong, Mode->Width, Mode->Height);
}

static void TestPictures(void)
{
    ULONG Camera, Index, Strip, Count, Size, Place, Seed = 1;
    CAM_CONTROL Control;
    PUCHAR Data, Picture;
    CAM_RAW Raw;

    CamControlStart(&Control, 3160, 8 * CAM_GAIN_ONE);
    CamSetTone(&Tone, &Control);
    for (Camera = 0; Camera < 2; ++Camera)
    {
        /* Exactly the frame, so a read past its end is found */
        Size = Cameras[Camera].LineSize * Cameras[Camera].Height;
        Data = malloc(Size);
        for (Place = 0; Place < Size; ++Place)
            Data[Place] = (UCHAR)((Seed = Seed * 1103515245 + 12345) >> 16);
        Raw = (CAM_RAW){ Data, Cameras[Camera].LineSize, Cameras[Camera].Width, Cameras[Camera].Height, Cameras[Camera].TurnRight };
        for (Index = 0; Index < 4; ++Index)
        {
            const CAM_MODE *Mode = &Cameras[Camera].Modes[Index];

            Size = CAM_MODE_SIZE(Mode);
            Picture = malloc(Size + GUARD);
            memset(Picture, 0xa5, Size + GUARD);
            Count = CamStripCount(Mode);
            for (Strip = Count; Strip-- > 0; )
                CamConvertStrip(&Work, &Tone, &Raw, Mode, Strip, Picture);
            for (Place = Size; Place < Size + GUARD && Picture[Place] == 0xa5; ++Place)
                ;
            HOST_CHECK(Place == Size + GUARD);
            CheckPicture(&Raw, Mode, Picture);
            free(Picture);
        }
        free(Data);
    }
}

/* A scene in Bayer samples, seen with the exposure the control asks for */
static void Expose(PUCHAR Data, const CAM_CONTROL *Control, double Light, double RedShare, double BlueShare)
{
    double Signal = Light * Control->Lines * Control->SensorGain / CAM_GAIN_ONE;
    const double Shares[4] = { RedShare, 1, 1, BlueShare };
    ULONG X, Y;

    for (Y = 0; Y < 64; ++Y)
        for (X = 0; X < 64; ++X)
            SetSample(Data, 80, X, Y, (ULONG)min(BLACK + Signal * Shares[(Y & 1) * 2 + (X & 1)], 1023.0));
}

static void TestExposure(void)
{
    static const double Lights[] = { 15, 5, 0.5, 0.05, 0.02 };
    static UCHAR Data[80 * 64], Picture[64 * 64 * 3 / 2];
    const CAM_RAW Raw = { Data, 80, 64, 64, TRUE };
    const CAM_MODE Mode = { 64, 64, 1 };
    CAM_STATISTICS Statistics;
    CAM_CONTROL Control;
    ULONG Index, Step, Strip;

    for (Index = 0; Index < RTL_NUMBER_OF(Lights); ++Index)
    {
        CamControlStart(&Control, 3160, 8 * CAM_GAIN_ONE);
        for (Step = 0; Step < 60; ++Step)
        {
            Expose(Data, &Control, Lights[Index], 0.5, 0.6);
            CamMeasure(&Raw, &Statistics);
            CamControlStep(&Control, &Statistics);
            HOST_CHECK(Control.Lines >= 8 && Control.Lines <= 3160);
            HOST_CHECK(Control.SensorGain >= CAM_GAIN_ONE && Control.SensorGain <= 8 * CAM_GAIN_ONE);
            HOST_CHECK(Control.SensorGain == CAM_GAIN_ONE || Control.Lines == 3160 || Control.Lines * 9 < 3160 * 10);
            if (Step >= 10)
                HOST_CHECK_MSG(Control.Settled, "light %g, step %u", Lights[Index], Step);
        }
        CamSetTone(&Tone, &Control);
        Expose(Data, &Control, Lights[Index], 0.5, 0.6);
        for (Strip = 0; Strip < CamStripCount(&Mode); ++Strip)
            CamConvertStrip(&Work, &Tone, &Raw, &Mode, Strip, Picture);
        HOST_CHECK_MSG(abs(Picture[64 * 64] - 128) <= 4 && abs(Picture[64 * 64 + 1] - 128) <= 4, "a grey scene has the colour %u %u",
                       Picture[64 * 64], Picture[64 * 64 + 1]);
    }
}

static void TestLimits(void)
{
    static UCHAR Data[80 * 64];
    const CAM_RAW Raw = { Data, 80, 64, 64, TRUE };
    CAM_STATISTICS Statistics;
    CAM_CONTROL Control;
    ULONG Step, Red, Blue;

    CamControlStart(&Control, 3160, 8 * CAM_GAIN_ONE);
    for (Step = 0; Step < 20; ++Step)
    {
        Expose(Data, &Control, 1000, 1, 1);
        CamMeasure(&Raw, &Statistics);
        CamControlStep(&Control, &Statistics);
    }
    HOST_CHECK(Control.Lines == 8 && Control.SensorGain == CAM_GAIN_ONE && Control.DigitalGain == CAM_GAIN_ONE);

    CamControlStart(&Control, 3160, 8 * CAM_GAIN_ONE);
    Red = Control.RedGain;
    Blue = Control.BlueGain;
    for (Step = 0; Step < 20; ++Step)
    {
        Expose(Data, &Control, 0, 1, 1);
        CamMeasure(&Raw, &Statistics);
        CamControlStep(&Control, &Statistics);
    }
    HOST_CHECK(Control.Lines == 3160 && Control.SensorGain == 8 * CAM_GAIN_ONE && Control.DigitalGain == 4 * CAM_GAIN_ONE);
    HOST_CHECK(Control.RedGain == Red && Control.BlueGain == Blue);
    CamSetTone(&Tone, &Control);
    HOST_CHECK(Tone.Levels[0][BLACK] == 0 && Tone.Levels[3][0] == 0);
    HOST_CHECK(Tone.Levels[0][1023] + Tone.Levels[1][1023] + Tone.Levels[2][1023] + Tone.Levels[3][1023] <= 220 * 256);
}

int main(void)
{
    TestPictures();
    TestExposure();
    TestLimits();
    return HOST_CHECK_DONE();
}
