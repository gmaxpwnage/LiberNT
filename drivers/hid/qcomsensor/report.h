/*
 * PROJECT:     LiberNT Qualcomm Sensor HID Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     HID sensor collections, and the reports they describe
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define SENSOR_AXES                     3
#define SENSOR_REPORT_ID(Sensor)        ((UCHAR)((Sensor) + 1))
#define SENSOR_DEFAULT_RATE             10
#define SENSOR_MAXIMUM_RATE             200

#define HID_ITEM_USAGE_PAGE(Page)       0x05, (UCHAR)(Page)
#define HID_ITEM_USAGE(Usage)           0x0a, (UCHAR)((Usage) & 0xff), (UCHAR)(((Usage) >> 8) & 0xff)
#define HID_ITEM_COLLECTION(Type)       0xa1, (UCHAR)(Type)
#define HID_ITEM_END_COLLECTION         0xc0
#define HID_ITEM_REPORT_ID(Id)          0x85, (UCHAR)(Id)
#define HID_ITEM_VALUE32(Item, Value)   (Item), (UCHAR)((Value) & 0xff), (UCHAR)(((Value) >> 8) & 0xff), \
                                        (UCHAR)(((Value) >> 16) & 0xff), (UCHAR)(((Value) >> 24) & 0xff)
#define HID_ITEM_LOGICAL_MIN(Value)     0x15, (UCHAR)(Value)
#define HID_ITEM_LOGICAL_MIN32(Value)   HID_ITEM_VALUE32(0x17, Value)
#define HID_ITEM_LOGICAL_MAX(Value)     0x25, (UCHAR)(Value)
#define HID_ITEM_LOGICAL_MAX32(Value)   HID_ITEM_VALUE32(0x27, Value)
#define HID_ITEM_REPORT_SIZE(Bits)      0x75, (UCHAR)(Bits)
#define HID_ITEM_REPORT_COUNT(Count)    0x95, (UCHAR)(Count)
/* The power of ten is a signed number of four bits */
#define HID_ITEM_UNIT_EXPONENT(Power)   0x55, (UCHAR)((Power) & 0x0f)
#define HID_ITEM_INPUT(Flags)           0x81, (UCHAR)(Flags)
#define HID_ITEM_FEATURE(Flags)         0xb1, (UCHAR)(Flags)

#define HID_COLLECTION_PHYSICAL         0x00
#define HID_COLLECTION_LOGICAL          0x02
#define HID_MAIN_DATA_ARRAY_ABS         0x00
#define HID_MAIN_DATA_VAR_ABS           0x02

/* Positions in the lists of selectors, which start at 1: with 0 nothing is selected */
#define SENSOR_STATES                   7
#define SENSOR_STATE_READY              2
#define SENSOR_STATE_NO_DATA            4
#define SENSOR_EVENTS                   17
#define SENSOR_EVENT_DATA_UPDATED       4
#define SENSOR_EVENT_POLL_RESPONSE      5
#define SENSOR_REPORTING_STATES         6
#define SENSOR_REPORTING_NO_EVENTS      1
#define SENSOR_REPORTING_ALL_EVENTS     2
#define SENSOR_REPORTING_WAKE_NO_EVENTS 4
#define SENSOR_POWER_STATES             6
#define SENSOR_POWER_D0                 2
#define SENSOR_POWER_D1                 3

#define SENSOR_VALUE_MAX                0x7fffffffUL
#define SENSOR_VALUE_MIN                0x80000001UL

#define HID_ITEM_SELECTORS_6(First) \
    HID_ITEM_USAGE(First), HID_ITEM_USAGE((First) + 1), HID_ITEM_USAGE((First) + 2), HID_ITEM_USAGE((First) + 3), \
    HID_ITEM_USAGE((First) + 4), HID_ITEM_USAGE((First) + 5)
#define HID_ITEM_SELECTORS_7(First) \
    HID_ITEM_SELECTORS_6(First), HID_ITEM_USAGE((First) + 6)
#define HID_ITEM_SELECTORS_17(First) \
    HID_ITEM_SELECTORS_7(First), HID_ITEM_SELECTORS_7((First) + 7), HID_ITEM_USAGE((First) + 14), \
    HID_ITEM_USAGE((First) + 15), HID_ITEM_USAGE((First) + 16)

#define HID_SENSOR_CHOICE(Usage, Count, Selectors, Main) \
    HID_ITEM_USAGE(Usage), HID_ITEM_LOGICAL_MIN(1), HID_ITEM_LOGICAL_MAX(Count), HID_ITEM_REPORT_SIZE(8), \
    HID_ITEM_REPORT_COUNT(1), HID_ITEM_COLLECTION(HID_COLLECTION_LOGICAL), Selectors, Main(HID_MAIN_DATA_ARRAY_ABS), \
    HID_ITEM_END_COLLECTION

#define HID_SENSOR_BEGIN(Sensor, Usage) \
    HID_ITEM_USAGE_PAGE(HID_USAGE_PAGE_SENSOR), HID_ITEM_USAGE(Usage), HID_ITEM_COLLECTION(HID_COLLECTION_PHYSICAL), \
    HID_ITEM_REPORT_ID(SENSOR_REPORT_ID(Sensor)), \
    HID_SENSOR_CHOICE(HID_USAGE_SENSORS_PROPERTY_REPORTING_STATE, SENSOR_REPORTING_STATES, \
                      HID_ITEM_SELECTORS_6(HID_USAGE_SENSORS_REPORTING_STATE_REPORT_NO_EVENTS), HID_ITEM_FEATURE), \
    HID_SENSOR_CHOICE(HID_USAGE_SENSORS_PROPERTY_POWER_STATE, SENSOR_POWER_STATES, \
                      HID_ITEM_SELECTORS_6(HID_USAGE_SENSORS_POWER_STATE_UNDEFINED), HID_ITEM_FEATURE), \
    HID_SENSOR_CHOICE(HID_USAGE_SENSORS_EVENT_SENSOR_STATE, SENSOR_STATES, \
                      HID_ITEM_SELECTORS_7(HID_USAGE_SENSORS_SENSOR_STATE_UNDEFINED), HID_ITEM_FEATURE), \
    HID_ITEM_USAGE(HID_USAGE_SENSORS_PROPERTY_REPORT_INTERVAL), HID_ITEM_LOGICAL_MIN(0), \
    HID_ITEM_LOGICAL_MAX32(SENSOR_VALUE_MAX), HID_ITEM_REPORT_SIZE(32), HID_ITEM_REPORT_COUNT(1), \
    HID_ITEM_UNIT_EXPONENT(0), HID_ITEM_FEATURE(HID_MAIN_DATA_VAR_ABS), \
    HID_SENSOR_CHOICE(HID_USAGE_SENSORS_EVENT_SENSOR_STATE, SENSOR_STATES, \
                      HID_ITEM_SELECTORS_7(HID_USAGE_SENSORS_SENSOR_STATE_UNDEFINED), HID_ITEM_INPUT), \
    HID_SENSOR_CHOICE(HID_USAGE_SENSORS_EVENT_SENSOR_EVENT, SENSOR_EVENTS, \
                      HID_ITEM_SELECTORS_17(HID_USAGE_SENSORS_SENSOR_EVENT_UNKNOWN), HID_ITEM_INPUT)

/* No unit is named, so the usage has its default one: G, degrees in a second, milligauss, bar, lux */
#define HID_SENSOR_VALUE_ITEMS(Count, Power) \
    HID_ITEM_LOGICAL_MIN32(SENSOR_VALUE_MIN), HID_ITEM_LOGICAL_MAX32(SENSOR_VALUE_MAX), HID_ITEM_REPORT_SIZE(32), \
    HID_ITEM_REPORT_COUNT(Count), HID_ITEM_UNIT_EXPONENT(Power), HID_ITEM_INPUT(HID_MAIN_DATA_VAR_ABS), HID_ITEM_END_COLLECTION

#define HID_SENSOR_AXES(FirstUsage, Power) \
    HID_ITEM_USAGE(FirstUsage), HID_ITEM_USAGE((FirstUsage) + 1), HID_ITEM_USAGE((FirstUsage) + 2), HID_SENSOR_VALUE_ITEMS(SENSOR_AXES, Power)

#define SENSOR_G_POWER                  (-4)
#define SENSOR_TURN_POWER               (-4)
#define SENSOR_FLUX_POWER               (-3)
#define SENSOR_PRESSURE_POWER           (-7)
#define SENSOR_LIGHT_POWER              (-2)

static const UCHAR SensorDescriptor[] =
{
    HID_SENSOR_BEGIN(QcSensorAccelerometer, HID_USAGE_SENSORS_MOTION_ACCELEROMETER_3D),
    HID_SENSOR_AXES(HID_USAGE_SENSORS_DATA_FIELD_ACCELERATION_AXIS_X, SENSOR_G_POWER),

    HID_SENSOR_BEGIN(QcSensorGyroscope, HID_USAGE_SENSORS_MOTION_GYROMETER_3D),
    HID_SENSOR_AXES(HID_USAGE_SENSORS_DATA_FIELD_ANGULAR_VELOCITY_ABOUT_X_AXIS, SENSOR_TURN_POWER),

    HID_SENSOR_BEGIN(QcSensorCompass, HID_USAGE_SENSORS_ORIENTATION_COMPASS_3D),
    HID_SENSOR_AXES(HID_USAGE_SENSORS_DATA_FIELD_MAGNETIC_FLUX_X_AXIS, SENSOR_FLUX_POWER),

    HID_SENSOR_BEGIN(QcSensorPressure, HID_USAGE_SENSORS_ENVIRONMENTAL_ATMOSPHERIC_PRESSURE),
    HID_ITEM_USAGE(HID_USAGE_SENSORS_DATA_FIELD_ATMOSPHERIC_PRESSURE), HID_SENSOR_VALUE_ITEMS(1, SENSOR_PRESSURE_POWER),

    HID_SENSOR_BEGIN(QcSensorLight, HID_USAGE_SENSORS_LIGHT_AMBIENT_LIGHT),
    HID_ITEM_USAGE(HID_USAGE_SENSORS_DATA_FIELD_ILLUMINANCE), HID_SENSOR_VALUE_ITEMS(1, SENSOR_LIGHT_POWER),

    HID_SENSOR_BEGIN(QcSensorProximity, HID_USAGE_SENSORS_BIOMETRIC_HUMAN_PROXIMITY),
    HID_ITEM_USAGE(HID_USAGE_SENSORS_DATA_FIELD_HUMAN_PROXIMITY_OUT_OF_RANGE), HID_ITEM_LOGICAL_MIN(0), HID_ITEM_LOGICAL_MAX(1),
    HID_ITEM_REPORT_SIZE(8), HID_ITEM_REPORT_COUNT(1), HID_ITEM_INPUT(HID_MAIN_DATA_VAR_ABS), HID_ITEM_END_COLLECTION
};

#pragma pack(push, 1)
typedef struct _SENSOR_FEATURE_REPORT
{
    UCHAR ReportId;
    UCHAR ReportingState;
    UCHAR PowerState;
    UCHAR SensorState;
    ULONG Interval;
} SENSOR_FEATURE_REPORT, *PSENSOR_FEATURE_REPORT;

typedef struct _SENSOR_INPUT_REPORT
{
    UCHAR ReportId;
    UCHAR SensorState;
    UCHAR SensorEvent;
    union
    {
        LONG Values[SENSOR_AXES];
        UCHAR OutOfRange;
    };
} SENSOR_INPUT_REPORT, *PSENSOR_INPUT_REPORT;
#pragma pack(pop)

C_ASSERT(sizeof(SENSOR_FEATURE_REPORT) == 8);
C_ASSERT(sizeof(SENSOR_INPUT_REPORT) == 15);

static inline ULONG
SensorInputLength(
    _In_ ULONG Sensor)
{
    ASSERT(Sensor < QcSensorCount);
    if (Sensor <= QcSensorCompass)
        return FIELD_OFFSET(SENSOR_INPUT_REPORT, Values[SENSOR_AXES]);
    return Sensor == QcSensorProximity ? FIELD_OFFSET(SENSOR_INPUT_REPORT, OutOfRange) + sizeof(UCHAR) : FIELD_OFFSET(SENSOR_INPUT_REPORT, Values[1]);
}

/* Turns the units of QCSENSOR_SCALE into those of the descriptor */
static inline LONG
SensorConvert(
    _In_ ULONG Sensor,
    _In_ LONG Value)
{
    LONG64 Result = Value;

    ASSERT(Sensor < QcSensorCount);
    C_ASSERT(QCSENSOR_SCALE == 10000);
    switch (Sensor)
    {
        /* One G is 9.80665 m/s^2. HID and Windows report where gravity pulls, which is the opposite of what holds the device. */
        case QcSensorAccelerometer:
            Result = -Result * 100000 / 980665;
            break;
        /* 180 degrees are pi */
        case QcSensorGyroscope:
            Result = Result * 180000000 / 3141593;
            break;
        case QcSensorLight:
            Result = max(Result, 0) / (QCSENSOR_SCALE / 100);
            break;
        case QcSensorProximity:
            Result = Result == 0;
            break;
        /* A microtesla is 10 milligauss, a hectopascal is a millibar: the powers of ten in the descriptor say that */
        default:
            break;
    }
    return (LONG)max(min(Result, (LONG64)MAXLONG), -(LONG64)MAXLONG);
}

/* Samples in a second for the settings that programs have made, 0 if nobody wants any */
static inline ULONG
SensorRate(
    _In_ const SENSOR_FEATURE_REPORT *Feature)
{
    if (Feature->ReportingState == SENSOR_REPORTING_NO_EVENTS || Feature->ReportingState == SENSOR_REPORTING_WAKE_NO_EVENTS ||
        (Feature->PowerState != SENSOR_POWER_D0 && Feature->PowerState != SENSOR_POWER_D1))
    {
        return 0;
    }
    return Feature->Interval ? max(min(1000 / Feature->Interval, SENSOR_MAXIMUM_RATE), 1) : SENSOR_DEFAULT_RATE;
}
