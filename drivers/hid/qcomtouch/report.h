/*
 * PROJECT:     LiberNT Qualcomm I2C Touch Screen Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The HID reports of the touch screen, and the contacts in them
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define RMI_F12_OBJECT_SIZE         8
#define RMI_F12_FINGER              0x01
#define RMI_F12_GLOVED_FINGER       0x06

#define TOUCH_MAX_OBJECTS           10
#define TOUCH_INPUT_REPORT_ID       1
#define TOUCH_LIMIT_REPORT_ID       2
/* A finger that rests is reported again before the system takes it for lost, which it does after 100 ms */
#define TOUCH_REPEAT_100NS          (50 * 10000)

#pragma pack(push, 1)
typedef struct _TOUCH_REPORT_CONTACT
{
    UCHAR Tip;
    UCHAR Id;
    USHORT X;
    USHORT Y;
} TOUCH_REPORT_CONTACT, *PTOUCH_REPORT_CONTACT;

typedef struct _TOUCH_REPORT
{
    UCHAR ReportId;
    TOUCH_REPORT_CONTACT Contacts[TOUCH_MAX_OBJECTS];
    USHORT ScanTime;
    UCHAR Count;
} TOUCH_REPORT, *PTOUCH_REPORT;

typedef struct _TOUCH_LIMIT_REPORT
{
    UCHAR ReportId;
    UCHAR MaximumCount;
} TOUCH_LIMIT_REPORT, *PTOUCH_LIMIT_REPORT;
#pragma pack(pop)
C_ASSERT(sizeof(TOUCH_REPORT) == 64);

typedef struct _TOUCH_CONTACTS
{
    ULONG Held;
    USHORT X[TOUCH_MAX_OBJECTS];
    USHORT Y[TOUCH_MAX_OBJECTS];
    ULONG64 ReportTime;
} TOUCH_CONTACTS, *PTOUCH_CONTACTS;

static const UCHAR TouchDescriptorStart[] =
{
    0x05, 0x0D, 0x09, 0x04, 0xA1, 0x01, 0x85, TOUCH_INPUT_REPORT_ID, 0x15, 0x00
};

/* Tip switch, contact identifier, X and Y; the two maxima are filled in from the controller */
static const UCHAR TouchDescriptorFinger[] =
{
    0x05, 0x0D, 0x09, 0x22, 0xA1, 0x02,
    0x09, 0x42, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x95, 0x07, 0x81, 0x03,
    0x09, 0x51, 0x25, TOUCH_MAX_OBJECTS - 1, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x75, 0x10, 0x09, 0x30, 0x26, 0x00, 0x00, 0x81, 0x02, 0x09, 0x31, 0x26, 0x00, 0x00, 0x81, 0x02,
    0xC0
};
#define TOUCH_FINGER_MAX_X          37
#define TOUCH_FINGER_MAX_Y          44

/* Scan time in units of 100 us, contact count, and as a feature the most contacts there can be */
static const UCHAR TouchDescriptorEnd[] =
{
    0x05, 0x0D, 0x09, 0x56, 0x55, 0x0C, 0x66, 0x01, 0x10, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x75, 0x10, 0x81, 0x02,
    0x55, 0x00, 0x65, 0x00, 0x09, 0x54, 0x25, TOUCH_MAX_OBJECTS, 0x75, 0x08, 0x81, 0x02,
    0x85, TOUCH_LIMIT_REPORT_ID, 0x09, 0x55, 0xB1, 0x02,
    0xC0
};

#define TOUCH_DESCRIPTOR_SIZE \
    (sizeof(TouchDescriptorStart) + TOUCH_MAX_OBJECTS * sizeof(TouchDescriptorFinger) + sizeof(TouchDescriptorEnd))

static inline VOID
TouchBuildDescriptor(
    _In_ USHORT MaxX,
    _In_ USHORT MaxY,
    _Out_writes_bytes_all_(TOUCH_DESCRIPTOR_SIZE) PUCHAR Descriptor)
{
    ULONG Finger;

    ASSERT(MaxX && MaxX <= MAXSHORT && MaxY && MaxY <= MAXSHORT);
    RtlCopyMemory(Descriptor, TouchDescriptorStart, sizeof(TouchDescriptorStart));
    Descriptor += sizeof(TouchDescriptorStart);
    for (Finger = 0; Finger < TOUCH_MAX_OBJECTS; ++Finger, Descriptor += sizeof(TouchDescriptorFinger))
    {
        RtlCopyMemory(Descriptor, TouchDescriptorFinger, sizeof(TouchDescriptorFinger));
        Descriptor[TOUCH_FINGER_MAX_X] = (UCHAR)MaxX;
        Descriptor[TOUCH_FINGER_MAX_X + 1] = (UCHAR)(MaxX >> 8);
        Descriptor[TOUCH_FINGER_MAX_Y] = (UCHAR)MaxY;
        Descriptor[TOUCH_FINGER_MAX_Y + 1] = (UCHAR)(MaxY >> 8);
    }
    RtlCopyMemory(Descriptor, TouchDescriptorEnd, sizeof(TouchDescriptorEnd));
}

/* Objects is NULL when the controller has nothing new. A finger that left is reported once more, where it last was. */
static inline BOOLEAN
TouchBuildReport(
    _Inout_ PTOUCH_CONTACTS Contacts,
    _In_reads_bytes_opt_(ObjectCount * RMI_F12_OBJECT_SIZE) const UCHAR *Objects,
    _In_ ULONG ObjectCount,
    _In_ USHORT MaxX,
    _In_ USHORT MaxY,
    _In_ ULONG64 Time,
    _Out_ PTOUCH_REPORT Report)
{
    PTOUCH_REPORT_CONTACT Contact;
    const UCHAR *Object;
    BOOLEAN Changed = FALSE;
    BOOLEAN Finger;
    USHORT X, Y;
    ULONG Index;

    ASSERT(ObjectCount <= TOUCH_MAX_OBJECTS);
    RtlZeroMemory(Report, sizeof(*Report));
    Report->ReportId = TOUCH_INPUT_REPORT_ID;
    for (Index = 0; Index < ObjectCount; ++Index)
    {
        Finger = (Contacts->Held >> Index) & 1;
        if (Objects)
        {
            Object = Objects + Index * RMI_F12_OBJECT_SIZE;
            Finger = Object[0] == RMI_F12_FINGER || Object[0] == RMI_F12_GLOVED_FINGER;
            if (Finger)
            {
                X = min((USHORT)(Object[1] | (Object[2] << 8)), MaxX);
                Y = min((USHORT)(Object[3] | (Object[4] << 8)), MaxY);
                Changed |= X != Contacts->X[Index] || Y != Contacts->Y[Index];
                Contacts->X[Index] = X;
                Contacts->Y[Index] = Y;
            }
        }
        if (!Finger && !(Contacts->Held & (1UL << Index)))
            continue;
        Contact = &Report->Contacts[Report->Count++];
        Contact->Tip = Finger;
        Contact->Id = (UCHAR)Index;
        Contact->X = Contacts->X[Index];
        Contact->Y = Contacts->Y[Index];
        if (Finger != ((Contacts->Held >> Index) & 1))
        {
            Contacts->Held ^= 1UL << Index;
            Changed = TRUE;
        }
    }
    if (!Report->Count || (!Changed && Time - Contacts->ReportTime < TOUCH_REPEAT_100NS))
        return FALSE;
    Contacts->ReportTime = Time;
    Report->ScanTime = (USHORT)(Time / 1000);
    return TRUE;
}
