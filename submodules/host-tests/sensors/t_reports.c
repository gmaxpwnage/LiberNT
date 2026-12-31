/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The HID parser finds in the sensor reports what the Qualcomm sensor driver puts there
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <hidusage.h>
#include <libernt/drivers/qcsensor.h>
#include "drivers/hid/qcomsensor/report.h"
#include "sdk/lib/drivers/hidparser/hidp.c"
#undef NDEBUG
#define NDEBUG
#include "sdk/lib/drivers/hidparser/parser.c"
#include <hostrt.h>

static const struct { USAGE Usage, First; ULONG Count, Power; } Expected[QcSensorCount] =
{
    { 0x73, 0x453, 3, 0x0c }, { 0x76, 0x457, 3, 0x0c }, { 0x83, 0x485, 3, 0x0d }, { 0x31, 0x431, 1, 0x09 }, { 0x41, 0x4d1, 1, 0x0e }, { 0x12, 0x4b3, 1, 0 }
};

static VOID Select(PHIDP_PREPARSED_DATA Data, PCHAR Report, ULONG Length, USAGE First, USAGE Last, USAGE Wanted)
{
    ULONG Count;
    USAGE Usage;

    for (Usage = First; Usage <= Last; ++Usage)
    {
        Count = 1;
        HidP_UnsetUsages(HidP_Feature, HID_USAGE_PAGE_SENSOR, 0, &Usage, &Count, Data, Report, Length);
    }
    Count = 1;
    HOST_CHECK(HidP_SetUsages(HidP_Feature, HID_USAGE_PAGE_SENSOR, 0, &Wanted, &Count, Data, Report, Length) == HIDP_STATUS_SUCCESS);
}

int main(void)
{
    HIDP_DEVICE_DESC Device = { 0 };
    ULONG Sensor, Axis, Value, Count;
    HIDP_VALUE_CAPS Found;
    USHORT One;
    USAGE Usages[4];
    HIDP_CAPS Caps;

    HOST_CHECK(HidP_GetCollectionDescription((PHIDP_REPORT_DESCRIPTOR)SensorDescriptor, sizeof(SensorDescriptor), NonPagedPool, &Device) ==
               STATUS_SUCCESS);
    HOST_CHECK(Device.CollectionDescLength == QcSensorCount && Device.ReportIDsLength == QcSensorCount);
    for (Sensor = 0; Sensor < QcSensorCount; ++Sensor)
    {
        PHIDP_PREPARSED_DATA Data = Device.CollectionDesc[Sensor].PreparsedData;
        SENSOR_FEATURE_REPORT Feature = { SENSOR_REPORT_ID(Sensor), SENSOR_REPORTING_NO_EVENTS, SENSOR_POWER_D0, SENSOR_STATE_NO_DATA, 100 };
        SENSOR_INPUT_REPORT Input = { SENSOR_REPORT_ID(Sensor), SENSOR_STATE_READY, SENSOR_EVENT_DATA_UPDATED, { { -5, 0x12345, -0x7fffffff } } };
        ULONG Length = SensorInputLength(Sensor);

        HOST_CHECK(HidP_GetCaps(Data, &Caps) == HIDP_STATUS_SUCCESS && Caps.UsagePage == 0x20 && Caps.Usage == Expected[Sensor].Usage);
        HOST_CHECK(Caps.InputReportByteLength == Length && Caps.FeatureReportByteLength == sizeof(Feature));
        if (Sensor == QcSensorProximity)
            Input.OutOfRange = 1;
        for (Axis = 0; Axis < Expected[Sensor].Count; ++Axis)
        {
            One = 1;
            HOST_CHECK(HidP_GetSpecificValueCaps(HidP_Input, 0x20, 0, Expected[Sensor].First + Axis, &Found, &One, Data) == HIDP_STATUS_SUCCESS &&
                       One == 1 && Found.UnitsExp == Expected[Sensor].Power && Found.ReportID == SENSOR_REPORT_ID(Sensor));
            HOST_CHECK(HidP_GetUsageValue(HidP_Input, 0x20, 0, Expected[Sensor].First + Axis, &Value, Data, (PCHAR)&Input, Length) ==
                       HIDP_STATUS_SUCCESS);
            HOST_CHECK(Value == (Sensor == QcSensorProximity ? 1 : (ULONG)Input.Values[Axis]));
        }
        Count = 4;
        HOST_CHECK(HidP_GetUsages(HidP_Input, 0x20, 0, Usages, &Count, Data, (PCHAR)&Input, Length) == HIDP_STATUS_SUCCESS && Count == 2);
        HOST_CHECK((Usages[0] == 0x801 && Usages[1] == 0x813) || (Usages[1] == 0x801 && Usages[0] == 0x813));

        /* What the sensor service does to switch a sensor on */
        HOST_CHECK(!SensorRate(&Feature));
        HOST_CHECK(HidP_SetUsageValue(HidP_Feature, 0x20, 0, 0x30e, 20, Data, (PCHAR)&Feature, sizeof(Feature)) == HIDP_STATUS_SUCCESS);
        Select(Data, (PCHAR)&Feature, sizeof(Feature), 0x850, 0x855, 0x851);
        Select(Data, (PCHAR)&Feature, sizeof(Feature), 0x840, 0x845, 0x841);
        HOST_CHECK(Feature.ReportId == SENSOR_REPORT_ID(Sensor) && Feature.ReportingState == SENSOR_REPORTING_ALL_EVENTS &&
                   Feature.PowerState == SENSOR_POWER_D0 && Feature.SensorState == SENSOR_STATE_NO_DATA && Feature.Interval == 20);
        HOST_CHECK(SensorRate(&Feature) == 50);
        Feature.Interval = 0;
        HOST_CHECK(SensorRate(&Feature) == SENSOR_DEFAULT_RATE);
        Feature.Interval = 60000;
        HOST_CHECK(SensorRate(&Feature) == 1);
        Feature.Interval = 1;
        HOST_CHECK(SensorRate(&Feature) == SENSOR_MAXIMUM_RATE);
        Select(Data, (PCHAR)&Feature, sizeof(Feature), 0x850, 0x855, 0x855);
        HOST_CHECK(!SensorRate(&Feature));
    }

    /* Flat on the table the device is pushed up with 1 G, which HID calls -1 G along Z */
    HOST_CHECK(SensorConvert(QcSensorAccelerometer, 98066) == -9999 && SensorConvert(QcSensorAccelerometer, -98067) == 10000);
    HOST_CHECK(SensorConvert(QcSensorGyroscope, 31416) == 1800004 && SensorConvert(QcSensorGyroscope, MAXLONG) == MAXLONG);
    HOST_CHECK(SensorConvert(QcSensorGyroscope, MINLONG) == -MAXLONG);
    HOST_CHECK(SensorConvert(QcSensorCompass, 480000) == 480000 && SensorConvert(QcSensorPressure, 10132500) == 10132500);
    HOST_CHECK(SensorConvert(QcSensorLight, 1519870) == 15198 && SensorConvert(QcSensorLight, -1) == 0);
    HOST_CHECK(SensorConvert(QcSensorProximity, 10000) == 0 && SensorConvert(QcSensorProximity, 0) == 1);
    return HOST_CHECK_DONE();
}
