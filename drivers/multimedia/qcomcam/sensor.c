/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sony IMX363 and IMX355 image sensors
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"

#define SENSOR_CHIP_ID              0x0016
#define SENSOR_EXPOSURE             0x0202
#define SENSOR_GAIN                 0x0204
#define SENSOR_FRAME_LINES          0x0340
#define SENSOR_HOLD                 0x0104
#define SENSOR_EXPOSURE_MARGIN      10
#define SENSOR_WORD(r, v)           { (r), (UCHAR)((v) >> 8) }, { (r) + 1, (UCHAR)(v) }

/* 4032x3024, two by two pixels in one, 30 frames per second from a clock of 24 MHz */
static const CAM_REGISTER CamImx363Registers[] =
{
    SENSOR_WORD(0x0136, 0x1800),
    { 0x31a3, 0x00 }, { 0x64d4, 0x01 }, { 0x64d5, 0xaa }, { 0x64d6, 0x01 }, { 0x64d7, 0xa9 }, { 0x64d8, 0x01 },
    { 0x64d9, 0xa5 }, { 0x64da, 0x01 }, { 0x64db, 0xa1 }, { 0x720a, 0x24 }, { 0x720b, 0x89 }, { 0x720c, 0x85 },
    { 0x720d, 0xa1 }, { 0x720e, 0x6e }, { 0x729c, 0x59 }, { 0x817c, 0xff }, { 0x817d, 0x80 }, { 0x9348, 0x96 },
    { 0x934b, 0x8c }, { 0x934c, 0x82 }, { 0x9353, 0xaa }, { 0x9354, 0xaa }, { 0x4073, 0x30 },
    /* Ten bits, four lanes, one exposure */
    { 0x0112, 0x0a }, { 0x0113, 0x0a }, { 0x0114, 0x03 }, { 0x0220, 0x00 }, { 0x0221, 0x11 },
    SENSOR_WORD(0x0342, 8832),
    { 0x0381, 0x01 }, { 0x0383, 0x01 }, { 0x0385, 0x01 }, { 0x0387, 0x01 }, { 0x0900, 0x01 }, { 0x0901, 0x22 },
    { 0x30f4, 0x02 }, { 0x30f5, 0x80 }, { 0x30f6, 0x00 }, { 0x30f7, 0xc8 }, { 0x31a0, 0x00 }, { 0x31a5, 0x00 },
    { 0x31a6, 0x00 }, { 0x560f, 0xbe }, { 0x5856, 0x08 }, { 0x58d0, 0x10 }, { 0x734a, 0x01 }, { 0x734f, 0x2b },
    { 0x7441, 0x55 }, { 0x7914, 0x03 }, { 0x7928, 0x04 }, { 0x7929, 0x04 }, { 0x793f, 0x03 }, { 0xbc7b, 0x18 },
    SENSOR_WORD(0x0344, 0), SENSOR_WORD(0x0346, 0), SENSOR_WORD(0x0348, 4031), SENSOR_WORD(0x034a, 3023),
    SENSOR_WORD(0x034c, 2016), SENSOR_WORD(0x034e, 1512),
    SENSOR_WORD(0x0408, 0), SENSOR_WORD(0x040a, 0), SENSOR_WORD(0x040c, 2016), SENSOR_WORD(0x040e, 1512),
    /* Pixels 24 / 4 * 210 / 6 = 210 MHz, four at a time; wires 24 / 4 * 223 = 1338 Mbit/s */
    { 0x0301, 0x03 }, { 0x0303, 0x02 }, { 0x0305, 0x04 }, SENSOR_WORD(0x0306, 210), { 0x0309, 0x0a },
    { 0x030b, 0x01 }, { 0x030d, 0x04 }, SENSOR_WORD(0x030e, 223), { 0x0310, 0x01 },
    SENSOR_WORD(0x020e, 0x0100),
};

/* 3280x2464, two by two pixels in one, 30 frames per second from a clock of 19.2 MHz */
static const CAM_REGISTER CamImx355Registers[] =
{
    { 0x304e, 0x03 }, { 0x4348, 0x16 }, { 0x4350, 0x19 }, { 0x4408, 0x0a }, { 0x440c, 0x0b }, { 0x4411, 0x5f },
    { 0x4412, 0x2c }, { 0x4623, 0x00 }, { 0x462c, 0x0f }, { 0x462d, 0x00 }, { 0x462e, 0x00 }, { 0x4684, 0x54 },
    { 0x480a, 0x07 }, { 0x4908, 0x07 }, { 0x4909, 0x07 }, { 0x490d, 0x0a }, { 0x491e, 0x0f }, { 0x4921, 0x06 },
    { 0x4923, 0x28 }, { 0x4924, 0x28 }, { 0x4925, 0x29 }, { 0x4926, 0x29 }, { 0x4927, 0x1f }, { 0x4928, 0x20 },
    { 0x4929, 0x20 }, { 0x492a, 0x20 }, { 0x492c, 0x05 }, { 0x492d, 0x06 }, { 0x492e, 0x06 }, { 0x492f, 0x06 },
    { 0x4930, 0x03 }, { 0x4931, 0x04 }, { 0x4932, 0x04 }, { 0x4933, 0x05 }, { 0x595e, 0x01 }, { 0x5963, 0x01 },
    { 0x3030, 0x01 }, { 0x3031, 0x01 }, { 0x3045, 0x01 }, { 0x4010, 0x00 }, { 0x4011, 0x00 }, { 0x4012, 0x00 },
    { 0x4013, 0x01 }, { 0x68a8, 0xfe }, { 0x68a9, 0xff }, { 0x6888, 0x00 }, { 0x6889, 0x00 }, { 0x68b0, 0x00 },
    { 0x3058, 0x00 }, { 0x305a, 0x00 }, { 0x3088, 0x04 }, { 0x6813, 0x02 }, { 0x6835, 0x07 }, { 0x6836, 0x01 },
    { 0x6837, 0x04 }, { 0x684d, 0x07 }, { 0x684e, 0x01 }, { 0x684f, 0x04 },
    /* Ten bits, four lanes, one exposure, one digital gain for all colours */
    { 0x0112, 0x0a }, { 0x0113, 0x0a }, { 0x0114, 0x03 }, { 0x0220, 0x00 }, { 0x0222, 0x01 }, { 0x3070, 0x01 },
    /* Everything from 19.2 / 2 * 75 = 720 MHz, which is also the rate of the wires */
    SENSOR_WORD(0x0136, 0x1333), { 0x0301, 0x05 }, { 0x0303, 0x01 }, { 0x0305, 0x02 }, SENSOR_WORD(0x0306, 120),
    { 0x030b, 0x01 }, { 0x030d, 0x02 }, SENSOR_WORD(0x030e, 75), { 0x0310, 0x00 }, SENSOR_WORD(0x0820, 2880),
    { 0x0700, 0x00 }, { 0x0701, 0x10 },
    SENSOR_WORD(0x0342, 1836),
    SENSOR_WORD(0x0344, 0), SENSOR_WORD(0x0346, 0), SENSOR_WORD(0x0348, 3279), SENSOR_WORD(0x034a, 2463),
    SENSOR_WORD(0x034c, 1640), SENSOR_WORD(0x034e, 1232),
    { 0x0900, 0x01 }, { 0x0901, 0x22 }, { 0x0902, 0x00 },
    SENSOR_WORD(0x020e, 0x0100),
};

const CAM_SENSOR CamSensors[CAM_COUNT] =
{
    { "IMX363", 0x0363, 0x1a, 4, 2016, 1512, 3170, 10514, 512, 448, 18, RTL_NUMBER_OF(CamImx363Registers), CamImx363Registers },
    { "IMX355", 0x0355, 0x1a, 4, 1640, 1232, 5228, 6375, 1024, 960, 19, RTL_NUMBER_OF(CamImx355Registers), CamImx355Registers },
};

NTSTATUS
CamSensorIdentify(
    _In_ PCAM_HARDWARE Hardware,
    _In_ PCAM_UNIT Unit)
{
    USHORT ChipId;
    NTSTATUS Status = CamSensorRead(Hardware, Unit, SENSOR_CHIP_ID, &ChipId);

    if (!NT_SUCCESS(Status))
    {
        DPRINT1("qcomcam: the %s does not answer: %lx\n", Unit->Sensor->Name, Status);
        return Status;
    }
    if (ChipId != Unit->Sensor->ChipId)
    {
        DPRINT1("qcomcam: chip %x in the place of the %s\n", ChipId, Unit->Sensor->Name);
        return STATUS_NOT_SUPPORTED;
    }
    return STATUS_SUCCESS;
}

NTSTATUS
CamSensorSetup(
    _In_ PCAM_HARDWARE Hardware,
    _In_ PCAM_UNIT Unit)
{
    const CAM_SENSOR *Sensor = Unit->Sensor;
    NTSTATUS Status;
    ULONG Index;

    Status = CamSensorWrite(Hardware, Unit, CAM_SENSOR_STREAM, 0, 1);
    for (Index = 0; NT_SUCCESS(Status) && Index < Sensor->RegisterCount; ++Index)
        Status = CamSensorWrite(Hardware, Unit, Sensor->Registers[Index].Address, Sensor->Registers[Index].Value, 1);
    if (NT_SUCCESS(Status))
        Status = CamSensorWrite(Hardware, Unit, SENSOR_FRAME_LINES, Sensor->FrameLines, 2);
    if (NT_SUCCESS(Status))
        Status = CamSensorSetExposure(Hardware, Unit, Sensor->FrameLines / 4, 0);
    return Status;
}

/* Both values begin with the same frame */
NTSTATUS
CamSensorSetExposure(
    _In_ PCAM_HARDWARE Hardware,
    _In_ PCAM_UNIT Unit,
    _In_ ULONG Lines,
    _In_ ULONG Gain)
{
    const CAM_SENSOR *Sensor = Unit->Sensor;
    NTSTATUS Status, Released;

    Lines = min(max(Lines, 4), (ULONG)Sensor->FrameLines - SENSOR_EXPOSURE_MARGIN);
    Gain = min(Gain, Sensor->GainLimit);
    Status = CamSensorWrite(Hardware, Unit, SENSOR_HOLD, 1, 1);
    if (!NT_SUCCESS(Status))
        return Status;
    Status = CamSensorWrite(Hardware, Unit, SENSOR_EXPOSURE, Lines, 2);
    if (NT_SUCCESS(Status))
        Status = CamSensorWrite(Hardware, Unit, SENSOR_GAIN, Gain, 2);
    Released = CamSensorWrite(Hardware, Unit, SENSOR_HOLD, 0, 1);
    return NT_SUCCESS(Status) ? Released : Status;
}
