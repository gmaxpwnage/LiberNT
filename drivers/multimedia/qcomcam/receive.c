/*
 * PROJECT:     LiberNT Qualcomm Camera Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Way of a frame from the sensor's wires into memory
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "qcomcam.h"

/* PHY: lanes 0, 2, 4 and 6 carry data, 7 the clock */
#define PHY_COMMON(n)               (0x800 + 4 * (n))
#define PHY_LANE(l, r)              (0x100 * (l) + (r))
#define PHY_LANE_SETTLE             0x08
#define PHY_CLOCK_LANE              7

/* Receiver */
#define RX_RESET                    0x010
#define RX_RESET_ALL                0x1e
#define RX_LINK_EVENTS              0x020
#define RX_LINK_CLEAR               0x028
#define RX_OUTPUT_EVENTS            0x040
#define RX_OUTPUT_CLEAR             0x048
#define RX_TOP_EVENTS               0x070
#define RX_TOP_MASK                 0x074
#define RX_TOP_CLEAR                0x078
#define RX_EVENT_COMMAND            0x080
#define RX_LINK_CONFIG_0            0x100
#define RX_LINK_CONFIG_1            0x104
#define RX_OUTPUT_CONFIG_0          0x300
#define RX_OUTPUT_CONFIG_1          0x304
#define RX_OUTPUT_CONTROL           0x308
#define RX_OUTPUT_DROP_PATTERN      0x30c
#define RX_OUTPUT_DROP_PERIOD       0x310
#define RX_OUTPUT_EVENT_PATTERN     0x314
#define RX_OUTPUT_EVENT_PERIOD      0x318
#define RX_OUTPUT_PIXEL_PATTERN     0x324
#define RX_OUTPUT_PIXEL_PERIOD      0x328
#define RX_OUTPUT_LINE_PATTERN      0x32c
#define RX_OUTPUT_LINE_PERIOD       0x330
#define RX_FORMAT_RAW10             0x2b
#define RX_PAYLOAD_ONLY             0xf
#define RX_OUTPUT_ENABLE            (1UL << 31)
#define RX_RESUME                   1

/* Writer */
#define WR_RESET                    0x018
#define WR_RESET_ALL                0x00003f9f
#define WR_EVENT_COMMAND            0x058
#define WR_MASK_0                   0x05c
#define WR_MASK_1                   0x060
#define WR_CLEAR_0                  0x064
#define WR_CLEAR_1                  0x068
#define WR_EVENTS_0                 0x06c
#define WR_EVENTS_1                 0x070
#define WR_VIOLATION                0x07c
#define WR_UPDATE                   0x4ac
#define WR_UPDATE_OUTPUT_0          (1UL << 1)
#define WR_BUS_GROUP                (1UL << 9)
#define WR_RESET_DONE               (1UL << 31)
#define WR_BUS_CLOCK_GATES          0x200c
#define WR_BUS_MASK(n)              (0x2044 + 4 * (n))
#define WR_BUS_CLEAR(n)             (0x2050 + 4 * (n))
#define WR_BUS_EVENTS(n)            (0x205c + 4 * (n))
#define WR_BUS_COMMIT               0x2068
#define WR_BUS_FRAME_HEADER         0x2080
#define WR_BUS_NO_SYNC              0x2084
#define WR_BUS_TEST                 0x211c
#define WR_PORT_STATUS              0x2200
#define WR_PORT_CONFIG              0x2208
#define WR_PORT_ADDRESS             0x2214
#define WR_PORT_WIDTH               0x221c
#define WR_PORT_HEIGHT              0x2220
#define WR_PORT_PACKER              0x2224
#define WR_PORT_STRIDE              0x2228
#define WR_PORT_FRAME_SIZE          0x2258
#define WR_PORT_BURST               0x225c
#define WR_PORT_ON_AS_RECEIVED      3
#define WR_BUS_FRAME_DONE           (1UL << 0)
#define WR_BUS_ERRORS               0x00007800

#define CAM_RESET_RETRIES           2000

typedef struct _CAM_LANE_SETTING
{
    UCHAR Register;
    UCHAR Data;
    UCHAR Clock;
} CAM_LANE_SETTING;

static const CAM_LANE_SETTING CamLaneSettings[] =
{
    { 0x04, 0x0c, 0x0c },
    { 0x2c, 0x01, 0x01 },
    { 0x34, 0x0f, 0x0f },
    { 0x1c, 0x0a, 0x0a },
    { 0x14, 0x60, 0x60 },
    { 0x28, 0x00, 0x04 },
    { 0x3c, 0xb8, 0xb8 },
    { 0x00, 0x91, 0x80 },
    { 0x0c, 0x00, 0xa5 },
    { 0x10, 0x52, 0x52 },
    { 0x38, 0xfe, 0x1f },
    { 0x60, 0x00, 0x00 },
    { 0x64, 0x7f, 0x7f },
};

static
VOID
CamStartPhy(
    _In_ PCAM_UNIT Unit)
{
    PUCHAR Phy = Unit->Phy;
    ULONG Lane, Index, Number, Enabled = 1UL << PHY_CLOCK_LANE;

    CamWrite(Phy, PHY_COMMON(0), 1);
    CamDelay(5);
    CamWrite(Phy, PHY_COMMON(0), 0);
    for (Lane = 0; Lane < Unit->Sensor->Lanes; ++Lane)
        Enabled |= 1UL << (2 * Lane);
    CamWrite(Phy, PHY_COMMON(5), Enabled);
    CamWrite(Phy, PHY_COMMON(6), 1);
    CamWrite(Phy, PHY_COMMON(7), 2);
    CamWrite(Phy, PHY_COMMON(0), 0);
    for (Lane = 0; Lane <= Unit->Sensor->Lanes; ++Lane)
    {
        Number = Lane == Unit->Sensor->Lanes ? PHY_CLOCK_LANE : 2 * Lane;
        for (Index = 0; Index < RTL_NUMBER_OF(CamLaneSettings); ++Index)
        {
            CamWrite(Phy, PHY_LANE(Number, CamLaneSettings[Index].Register),
                     Number == PHY_CLOCK_LANE ? CamLaneSettings[Index].Clock : CamLaneSettings[Index].Data);
        }
        CamWrite(Phy, PHY_LANE(Number, PHY_LANE_SETTLE), Unit->Sensor->Settle);
    }
    for (Index = 11; Index < 22; ++Index)
        CamWrite(Phy, PHY_COMMON(Index), 0);
}

static
NTSTATUS
CamStartReceiver(
    _In_ PCAM_UNIT Unit)
{
    PUCHAR Receiver = Unit->Receiver;
    ULONG Retry, Config;

    CamWrite(Receiver, RX_TOP_CLEAR, 1);
    CamWrite(Receiver, RX_EVENT_COMMAND, 1);
    CamWrite(Receiver, RX_TOP_MASK, 1);
    CamWrite(Receiver, RX_EVENT_COMMAND, 1);
    CamWrite(Receiver, RX_RESET, RX_RESET_ALL);
    for (Retry = 0; Retry < CAM_RESET_RETRIES && !(CamRead(Receiver, RX_TOP_EVENTS) & 1); ++Retry)
        KeStallExecutionProcessor(5);
    if (Retry == CAM_RESET_RETRIES)
    {
        DPRINT1("qcomcam: receiver %lu does not end its reset\n", Unit->Index);
        return STATUS_IO_TIMEOUT;
    }
    /* Only the writer interrupts */
    CamWrite(Receiver, RX_TOP_CLEAR, 1);
    CamWrite(Receiver, RX_EVENT_COMMAND, 1);
    CamWrite(Receiver, RX_TOP_MASK, 0);

    Config = RX_OUTPUT_ENABLE | (RX_FORMAT_RAW10 << 16) | (RX_PAYLOAD_ONLY << 12) | 7;
    CamWrite(Receiver, RX_OUTPUT_CONFIG_0, Config & ~RX_OUTPUT_ENABLE);
    CamWrite(Receiver, RX_OUTPUT_CONFIG_1, 2);
    CamWrite(Receiver, RX_OUTPUT_DROP_PERIOD, 1);
    CamWrite(Receiver, RX_OUTPUT_DROP_PATTERN, 0);
    CamWrite(Receiver, RX_OUTPUT_EVENT_PERIOD, 1);
    CamWrite(Receiver, RX_OUTPUT_EVENT_PATTERN, 0);
    CamWrite(Receiver, RX_OUTPUT_PIXEL_PERIOD, 1);
    CamWrite(Receiver, RX_OUTPUT_PIXEL_PATTERN, 0);
    CamWrite(Receiver, RX_OUTPUT_LINE_PERIOD, 1);
    CamWrite(Receiver, RX_OUTPUT_LINE_PATTERN, 0);
    CamWrite(Receiver, RX_OUTPUT_CONTROL, 0);
    CamWrite(Receiver, RX_OUTPUT_CONFIG_0, Config);
    /* Lane n of the PHY is lane n here; each unit has the PHY of its own number */
    CamWrite(Receiver, RX_LINK_CONFIG_0, (Unit->Sensor->Lanes - 1) | (0x3210UL << 4) | (Unit->Index << 20));
    CamWrite(Receiver, RX_LINK_CONFIG_1, 0x41);
    CamWrite(Receiver, RX_OUTPUT_CONTROL, RX_RESUME);
    return STATUS_SUCCESS;
}

/* Says what came since the last call. Runs at the level of the interrupt. */
ULONG
CamStreamEvents(
    _In_ PCAM_UNIT Unit)
{
    PUCHAR Writer = Unit->Writer;
    ULONG Events0, Events1, Bus0, Bus1, Bus2, Result = 0;

    Events0 = CamRead(Writer, WR_EVENTS_0);
    Events1 = CamRead(Writer, WR_EVENTS_1);
    Bus0 = CamRead(Writer, WR_BUS_EVENTS(0));
    Bus1 = CamRead(Writer, WR_BUS_EVENTS(1));
    Bus2 = CamRead(Writer, WR_BUS_EVENTS(2));
    if (!(Events0 | Events1 | Bus0 | Bus1 | Bus2))
        return 0;
    CamWrite(Writer, WR_CLEAR_0, Events0);
    CamWrite(Writer, WR_CLEAR_1, Events1);
    CamWrite(Writer, WR_BUS_CLEAR(0), Bus0);
    CamWrite(Writer, WR_BUS_CLEAR(1), Bus1);
    CamWrite(Writer, WR_BUS_CLEAR(2), Bus2);
    KeMemoryBarrier();
    CamWrite(Writer, WR_EVENT_COMMAND, 1);
    CamWrite(Writer, WR_BUS_COMMIT, 1);
    if (Events0 & WR_RESET_DONE)
        Result |= CAM_EVENT_RESET;
    if (Bus1 & WR_BUS_FRAME_DONE)
        Result |= CAM_EVENT_FRAME;
    if (Bus0 & WR_BUS_ERRORS)
        Result |= CAM_EVENT_ERROR;
    return Result;
}

static
NTSTATUS
CamResetWriter(
    _In_ PCAM_UNIT Unit)
{
    PUCHAR Writer = Unit->Writer;
    ULONG Retry;

    CamWrite(Writer, WR_MASK_1, 0);
    CamWrite(Writer, WR_BUS_MASK(0), 0);
    CamWrite(Writer, WR_BUS_MASK(1), 0);
    CamWrite(Writer, WR_BUS_MASK(2), 0);
    /* The end of the reset shows without its interrupt */
    CamWrite(Writer, WR_MASK_0, 0);
    KeMemoryBarrier();
    CamWrite(Writer, WR_RESET, WR_RESET_ALL);
    for (Retry = 0; Retry < CAM_RESET_RETRIES && !(CamRead(Writer, WR_EVENTS_0) & WR_RESET_DONE); ++Retry)
        KeStallExecutionProcessor(5);
    CamStreamEvents(Unit);
    if (Retry < CAM_RESET_RETRIES)
        return STATUS_SUCCESS;
    DPRINT1("qcomcam: writer %lu does not end its reset\n", Unit->Index);
    return STATUS_IO_TIMEOUT;
}

/* The writer keeps two addresses: the frame in progress and the next one */
VOID
CamStreamNext(
    _In_ PCAM_UNIT Unit,
    _In_ ULONG Address)
{
    CamWrite(Unit->Writer, WR_PORT_ADDRESS, Address);
    CamWrite(Unit->Writer, WR_PORT_FRAME_SIZE, CAM_FRAME_SIZE(Unit->Sensor));
    KeMemoryBarrier();
    CamWrite(Unit->Writer, WR_UPDATE, WR_UPDATE_OUTPUT_0);
    KeMemoryBarrier();
}

static
VOID
CamStartWriter(
    _In_ PCAM_UNIT Unit)
{
    PUCHAR Writer = Unit->Writer;

    /* The events of the memory port are one event of the writer */
    CamWrite(Writer, WR_MASK_0, WR_BUS_GROUP);
    CamWrite(Writer, WR_BUS_MASK(0), WR_BUS_ERRORS);
    CamWrite(Writer, WR_BUS_MASK(1), WR_BUS_FRAME_DONE);
    CamWrite(Writer, WR_BUS_FRAME_HEADER, 0);
    CamWrite(Writer, WR_BUS_CLOCK_GATES, 0xfffff);
    CamWrite(Writer, WR_BUS_TEST, 0);
    CamWrite(Writer, WR_BUS_NO_SYNC, 0xffffff);
    /* The bytes go to memory as they come: these sizes mean "to the end of the frame" */
    CamWrite(Writer, WR_PORT_BURST, 0xf);
    CamWrite(Writer, WR_PORT_WIDTH, 0xff01);
    CamWrite(Writer, WR_PORT_HEIGHT, 0);
    CamWrite(Writer, WR_PORT_PACKER, 0);
    CamWrite(Writer, WR_PORT_STRIDE, 0xff01);
    CamWrite(Writer, WR_PORT_CONFIG, WR_PORT_ON_AS_RECEIVED);
}

NTSTATUS
CamStreamStart(
    _In_ PCAM_HARDWARE Hardware,
    _Inout_ PCAM_UNIT Unit,
    _In_ ULONG First,
    _In_ ULONG Second)
{
    NTSTATUS Status;

    ASSERT(Unit->Powered && !Unit->Streaming);
    Status = CamResetWriter(Unit);
    if (NT_SUCCESS(Status))
        Status = CamSensorSetup(Hardware, Unit);
    if (!NT_SUCCESS(Status))
        return Status;
    CamStartPhy(Unit);
    CamStartWriter(Unit);
    CamStreamNext(Unit, First);
    CamStreamNext(Unit, Second);
    Status = CamStartReceiver(Unit);
    if (NT_SUCCESS(Status))
        Status = CamSensorWrite(Hardware, Unit, CAM_SENSOR_STREAM, 1, 1);
    Unit->Streaming = TRUE;
    if (!NT_SUCCESS(Status))
        CamStreamStop(Hardware, Unit);
    return Status;
}

/* After this the hardware does not write to memory any more */
VOID
CamStreamStop(
    _In_ PCAM_HARDWARE Hardware,
    _Inout_ PCAM_UNIT Unit)
{
    if (!Unit->Streaming)
        return;
    CamSensorWrite(Hardware, Unit, CAM_SENSOR_STREAM, 0, 1);
    CamWrite(Unit->Receiver, RX_OUTPUT_CONTROL, 0);
    /* The sensor ends the frame that it has begun */
    CamDelay(Unit->Sensor->FrameLines * Unit->Sensor->LineTime / 1000000 + 5);
    CamWrite(Unit->Writer, WR_PORT_CONFIG, 0);
    CamWrite(Unit->Writer, WR_UPDATE, WR_UPDATE_OUTPUT_0);
    CamWrite(Unit->Receiver, RX_OUTPUT_CONFIG_0, 0);
    CamWrite(Unit->Phy, PHY_COMMON(5), 0);
    CamWrite(Unit->Phy, PHY_COMMON(6), 0);
    CamResetWriter(Unit);
    Unit->Streaming = FALSE;
}

VOID
CamStreamReport(
    _In_ PCAM_UNIT Unit)
{
    DPRINT1("qcomcam: camera %lu: link %lx, output %lx, writer %lx %lx, bus %lx %lx, violation %lx, port %lx %lx\n", Unit->Index,
            CamRead(Unit->Receiver, RX_LINK_EVENTS), CamRead(Unit->Receiver, RX_OUTPUT_EVENTS), CamRead(Unit->Writer, WR_EVENTS_0),
            CamRead(Unit->Writer, WR_EVENTS_1), CamRead(Unit->Writer, WR_BUS_EVENTS(0)), CamRead(Unit->Writer, WR_BUS_EVENTS(1)),
            CamRead(Unit->Writer, WR_VIOLATION), CamRead(Unit->Writer, WR_PORT_STATUS), CamRead(Unit->Writer, WR_PORT_STATUS + 4));
    CamWrite(Unit->Receiver, RX_LINK_CLEAR, MAXULONG);
    CamWrite(Unit->Receiver, RX_OUTPUT_CLEAR, MAXULONG);
    CamWrite(Unit->Receiver, RX_EVENT_COMMAND, 1);
}
