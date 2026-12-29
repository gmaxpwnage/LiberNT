/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Hardware of the camera subsystem of the SDM670 and of the sensors behind it
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define CAM_COUNT                   2
#define CAM_REAR                    0
#define CAM_FRONT                   1

/* Parts of the register space that are mapped */
#define CAM_CLOCKS_SPAN             0x10000
#define CAM_GLOBAL_CLOCKS_OFFSET    0xb000
#define CAM_GLOBAL_CLOCKS_SPAN      0x1000
#define CAM_BUS_SPAN                0x1000
#define CAM_PHY_SPAN                0x1000
#define CAM_RECEIVER_SPAN           0x1000
#define CAM_WRITER_SPAN             0x4000
#define CAM_PIN_SPAN                0x8

/* Pins of the main chip */
#define CAM_PIN_REAR_ANALOG         8
#define CAM_PIN_FRONT_RESET         9
#define CAM_PIN_REAR_CLOCK          13
#define CAM_PIN_FRONT_CLOCK         15
#define CAM_PIN_REAR_DATA           17
#define CAM_PIN_REAR_SERIAL         18
#define CAM_PIN_FRONT_DATA          19
#define CAM_PIN_FRONT_SERIAL        20
#define CAM_PIN_REAR_RESET          127
#define CAM_PIN_COUNT               9

/* Supplies that the power chips switch */
typedef enum _CAM_SUPPLY
{
    CamSupplyInterface = 0,
    CamSupplyRear,
    CamSupplyFront,
    CamSupplyFocus,
    CamSupplyCount
} CAM_SUPPLY;

typedef struct _CAM_REGISTER
{
    USHORT Address;
    UCHAR Value;
} CAM_REGISTER;

typedef struct _CAM_SENSOR
{
    PCSTR Name;
    USHORT ChipId;
    UCHAR Address;
    UCHAR Lanes;
    /* Pixels that the sensor sends, ten bits each */
    USHORT Width;
    USHORT Height;
    /* Lines from one frame to the next, and the time of a line in nanoseconds */
    USHORT FrameLines;
    USHORT LineTime;
    /* The gain is Base / (Base - register) */
    USHORT GainBase;
    USHORT GainLimit;
    /* Settle time of the receiver, in its own clocks */
    UCHAR Settle;
    USHORT RegisterCount;
    const CAM_REGISTER *Registers;
} CAM_SENSOR, *PCAM_SENSOR;

/* Four pixels take five bytes, and the writer rounds every line up to 16 bytes */
#define CAM_LINE_SIZE(s)            (((ULONG)(s)->Width * 5 / 4 + 15) & ~15UL)
#define CAM_FRAME_SIZE(s)           (CAM_LINE_SIZE(s) * (s)->Height)

/* One sensor with a receiver and a writer of its own, so that both cameras can run at the same time */
typedef struct _CAM_UNIT
{
    ULONG Index;
    const CAM_SENSOR *Sensor;
    PUCHAR Phy;
    PUCHAR Receiver;
    PUCHAR Writer;
    BOOLEAN Powered;
    BOOLEAN Streaming;
} CAM_UNIT, *PCAM_UNIT;

typedef struct _CAM_HARDWARE
{
    PUCHAR Clocks;
    PUCHAR GlobalClocks;
    PUCHAR Bus;
    /* In the order of CamPinNumbers */
    PUCHAR Pins[CAM_PIN_COUNT];
    PVOID Owner;
    ULONG Users;
    CAM_UNIT Units[CAM_COUNT];
} CAM_HARDWARE, *PCAM_HARDWARE;

/* Steps of the lens motor from far to near */
#define CAM_LENS_RANGE              1150

#define CAM_SENSOR_STREAM           0x0100

/* What the writer reported since the last time */
#define CAM_EVENT_FRAME             0x01
#define CAM_EVENT_ERROR             0x02
#define CAM_EVENT_RESET             0x04

extern const UCHAR CamPinNumbers[CAM_PIN_COUNT];
extern const CAM_SENSOR CamSensors[CAM_COUNT];

static inline
ULONG
CamRead(
    _In_ PUCHAR Base,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Base + Offset));
}

static inline
VOID
CamWrite(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Base + Offset), Value);
}

/* power.c */
NTSTATUS CamPowerUp(PCAM_HARDWARE Hardware);
VOID CamPowerDown(PCAM_HARDWARE Hardware);
NTSTATUS CamUnitPowerUp(PCAM_HARDWARE Hardware, PCAM_UNIT Unit);
VOID CamUnitPowerDown(PCAM_HARDWARE Hardware, PCAM_UNIT Unit);

/* serial.c */
NTSTATUS CamBusReset(PCAM_HARDWARE Hardware);
NTSTATUS CamBusSend(PCAM_HARDWARE Hardware, ULONG Master, UCHAR Address, const UCHAR *Data, ULONG Count);
NTSTATUS CamBusReceive(PCAM_HARDWARE Hardware, ULONG Master, UCHAR Address, PUSHORT Value, ULONG Bytes);
NTSTATUS CamSensorWrite(PCAM_HARDWARE Hardware, PCAM_UNIT Unit, USHORT Register, ULONG Value, ULONG Bytes);
NTSTATUS CamSensorRead(PCAM_HARDWARE Hardware, PCAM_UNIT Unit, USHORT Register, PUSHORT Value);

/* sensor.c */
NTSTATUS CamSensorIdentify(PCAM_HARDWARE Hardware, PCAM_UNIT Unit);
NTSTATUS CamSensorSetup(PCAM_HARDWARE Hardware, PCAM_UNIT Unit);
NTSTATUS CamSensorSetExposure(PCAM_HARDWARE Hardware, PCAM_UNIT Unit, ULONG Lines, ULONG Gain);

/* lens.c */
NTSTATUS CamLensIdentify(PCAM_HARDWARE Hardware);
NTSTATUS CamLensStart(PCAM_HARDWARE Hardware);
NTSTATUS CamLensMove(PCAM_HARDWARE Hardware, ULONG Position);

/* receive.c */
NTSTATUS CamStreamStart(PCAM_HARDWARE Hardware, PCAM_UNIT Unit, ULONG First, ULONG Second);
VOID CamStreamStop(PCAM_HARDWARE Hardware, PCAM_UNIT Unit);
VOID CamStreamNext(PCAM_UNIT Unit, ULONG Address);
ULONG CamStreamEvents(PCAM_UNIT Unit);
VOID CamStreamReport(PCAM_UNIT Unit);

/* The part that embeds this code */
NTSTATUS CamSwitchSupply(PCAM_HARDWARE Hardware, CAM_SUPPLY Supply, BOOLEAN On);
VOID CamDelay(ULONG Milliseconds);
