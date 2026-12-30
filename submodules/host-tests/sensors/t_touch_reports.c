/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The HID parser finds the fingers of the Qualcomm touch screen driver, from the first touch to the last lift
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <ntddk.h>
#include <hidusage.h>
#include "drivers/hid/qcomtouch/report.h"
#include "sdk/lib/drivers/hidparser/hidp.c"
#undef NDEBUG
#define NDEBUG
#include "sdk/lib/drivers/hidparser/parser.c"
#include <hostrt.h>

#define MAX_X 1079
#define MAX_Y 2219

static UCHAR Objects[TOUCH_MAX_OBJECTS * RMI_F12_OBJECT_SIZE];
static TOUCH_CONTACTS Contacts;
static PHIDP_PREPARSED_DATA Data;
static ULONG64 Now = 123456789;

static VOID Put(ULONG Index, UCHAR Type, USHORT X, USHORT Y)
{
    PUCHAR Object = Objects + Index * RMI_F12_OBJECT_SIZE;

    Object[0] = Type;
    Object[1] = (UCHAR)X;
    Object[2] = (UCHAR)(X >> 8);
    Object[3] = (UCHAR)Y;
    Object[4] = (UCHAR)(Y >> 8);
}

static BOOLEAN Poll(BOOLEAN News, TOUCH_REPORT *Report)
{
    Now += 10 * 10000;
    return TouchBuildReport(&Contacts, News ? Objects : NULL, TOUCH_MAX_OBJECTS, MAX_X, MAX_Y, Now, Report);
}

static VOID Check(TOUCH_REPORT *Report, ULONG Place, ULONG Id, BOOLEAN Tip, ULONG X, ULONG Y)
{
    HIDP_VALUE_CAPS Caps[TOUCH_MAX_OBJECTS];
    USHORT Count = TOUCH_MAX_OBJECTS, Link;
    USAGE Usages[4];
    ULONG Value, Length = 4;

    HOST_CHECK(HidP_GetSpecificValueCaps(HidP_Input, 0x0D, 0, 0x51, Caps, &Count, Data) == HIDP_STATUS_SUCCESS && Count == TOUCH_MAX_OBJECTS);
    Link = Caps[Place].LinkCollection;
    HOST_CHECK(HidP_GetUsageValue(HidP_Input, 0x0D, Link, 0x51, &Value, Data, (PCHAR)Report, sizeof(*Report)) == HIDP_STATUS_SUCCESS);
    HOST_CHECK_MSG(Value == Id, "contact %u has identifier %u, expected %u", Place, Value, Id);
    HOST_CHECK(HidP_GetUsageValue(HidP_Input, 0x01, Link, 0x30, &Value, Data, (PCHAR)Report, sizeof(*Report)) == HIDP_STATUS_SUCCESS);
    HOST_CHECK_MSG(Value == X, "contact %u is at x %u, expected %u", Place, Value, X);
    HOST_CHECK(HidP_GetUsageValue(HidP_Input, 0x01, Link, 0x31, &Value, Data, (PCHAR)Report, sizeof(*Report)) == HIDP_STATUS_SUCCESS);
    HOST_CHECK_MSG(Value == Y, "contact %u is at y %u, expected %u", Place, Value, Y);
    HOST_CHECK(HidP_GetUsages(HidP_Input, 0x0D, Link, Usages, &Length, Data, (PCHAR)Report, sizeof(*Report)) == HIDP_STATUS_SUCCESS);
    HOST_CHECK(Length == (Tip ? 1u : 0u) && (!Tip || Usages[0] == 0x42));
}

static ULONG ContactCount(TOUCH_REPORT *Report)
{
    ULONG Value = MAXULONG;

    HOST_CHECK(HidP_GetUsageValue(HidP_Input, 0x0D, 0, 0x54, &Value, Data, (PCHAR)Report, sizeof(*Report)) == HIDP_STATUS_SUCCESS);
    return Value;
}

static VOID Descriptor(VOID)
{
    static UCHAR Bytes[TOUCH_DESCRIPTOR_SIZE];
    static HIDP_DEVICE_DESC Device;
    HIDP_VALUE_CAPS Axis[TOUCH_MAX_OBJECTS];
    TOUCH_LIMIT_REPORT Limit = { TOUCH_LIMIT_REPORT_ID, 7 };
    USHORT Count;
    ULONG Value, i;
    HIDP_CAPS Caps;

    TouchBuildDescriptor(MAX_X, MAX_Y, Bytes);
    HOST_CHECK(HidP_GetCollectionDescription(Bytes, sizeof(Bytes), NonPagedPool, &Device) == STATUS_SUCCESS);
    HOST_CHECK(Device.CollectionDescLength == 1);
    Data = Device.CollectionDesc[0].PreparsedData;
    HOST_CHECK(HidP_GetCaps(Data, &Caps) == HIDP_STATUS_SUCCESS);
    HOST_CHECK_MSG(Caps.UsagePage == 0x0D && Caps.Usage == 0x04, "it is usage %x:%x, not a touch screen", Caps.UsagePage, Caps.Usage);
    HOST_CHECK_MSG(Caps.InputReportByteLength == sizeof(TOUCH_REPORT), "input reports have %u bytes", Caps.InputReportByteLength);
    HOST_CHECK_MSG(Caps.FeatureReportByteLength == sizeof(Limit), "feature reports have %u bytes", Caps.FeatureReportByteLength);
    for (i = 0; i < 2; ++i)
    {
        Count = TOUCH_MAX_OBJECTS;
        HOST_CHECK(HidP_GetSpecificValueCaps(HidP_Input, 0x01, 0, (USAGE)(0x30 + i), Axis, &Count, Data) == HIDP_STATUS_SUCCESS);
        HOST_CHECK(Count == TOUCH_MAX_OBJECTS);
        while (Count--)
            HOST_CHECK(Axis[Count].LogicalMin == 0 && Axis[Count].LogicalMax == (i ? MAX_Y : MAX_X));
    }
    HOST_CHECK(HidP_GetUsageValue(HidP_Feature, 0x0D, 0, 0x55, &Value, Data, (PCHAR)&Limit, sizeof(Limit)) == HIDP_STATUS_SUCCESS && Value == 7);
}

int main(void)
{
    TOUCH_REPORT Report;
    ULONG i, Value;

    Descriptor();
    HOST_CHECK(!Poll(FALSE, &Report));
    HOST_CHECK_MSG(!Poll(TRUE, &Report), "nothing on the screen is not news");

    /* Two fingers, the second one in a later place */
    Put(1, RMI_F12_FINGER, 100, 200);
    HOST_CHECK(Poll(TRUE, &Report) && ContactCount(&Report) == 1);
    Check(&Report, 0, 1, TRUE, 100, 200);
    HOST_CHECK(HidP_GetUsageValue(HidP_Input, 0x0D, 0, 0x56, &Value, Data, (PCHAR)&Report, sizeof(Report)) == HIDP_STATUS_SUCCESS);
    HOST_CHECK_MSG(Value == (USHORT)(Now / 1000), "the scan time counts 100 us");
    Put(4, RMI_F12_GLOVED_FINGER, 5000, MAX_Y);
    HOST_CHECK(Poll(TRUE, &Report) && ContactCount(&Report) == 2);
    Check(&Report, 0, 1, TRUE, 100, 200);
    Check(&Report, 1, 4, TRUE, MAX_X, MAX_Y);

    /* Resting fingers come again before 100 ms are over */
    for (i = 0; i < 4; ++i)
        HOST_CHECK(!Poll(i % 2, &Report));
    HOST_CHECK(Poll(FALSE, &Report) && ContactCount(&Report) == 2);
    Check(&Report, 1, 4, TRUE, MAX_X, MAX_Y);
    HOST_CHECK(!Poll(FALSE, &Report));

    /* A finger that becomes a palm lifts where it last was, once, and the other one goes on */
    Put(1, 3, 700, 800);
    Put(4, RMI_F12_FINGER, 0, 0);
    HOST_CHECK(Poll(TRUE, &Report) && ContactCount(&Report) == 2);
    Check(&Report, 0, 1, FALSE, 100, 200);
    Check(&Report, 1, 4, TRUE, 0, 0);
    Put(4, RMI_F12_FINGER, 1, 0);
    HOST_CHECK(Poll(TRUE, &Report) && ContactCount(&Report) == 1);
    Check(&Report, 0, 4, TRUE, 1, 0);
    Put(4, 0, 0, 0);
    HOST_CHECK(Poll(TRUE, &Report) && ContactCount(&Report) == 1);
    Check(&Report, 0, 4, FALSE, 1, 0);
    HOST_CHECK(!Contacts.Held);
    for (i = 0; i < 20; ++i)
        HOST_CHECK(!Poll(FALSE, &Report));

    /* All fingers at once */
    for (i = 0; i < TOUCH_MAX_OBJECTS; ++i)
        Put(i, RMI_F12_FINGER, (USHORT)(10 * i), (USHORT)(20 * i));
    HOST_CHECK(Poll(TRUE, &Report) && ContactCount(&Report) == TOUCH_MAX_OBJECTS);
    for (i = 0; i < TOUCH_MAX_OBJECTS; ++i)
        Check(&Report, i, i, TRUE, 10 * i, 20 * i);
    return HOST_CHECK_DONE();
}
