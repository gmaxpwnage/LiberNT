/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A finger that comes down turns the display on, one that rests or is lifted does not
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <stdio.h>
#include <string.h>

#define _In_
#define _Inout_
#define _In_reads_bytes_(x)
#define VOID void
#define TRUE 1
#define FALSE 0
#define min(a, b) ((a) < (b) ? (a) : (b))
#define RtlCopyMemory memcpy
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define HIDP_STATUS_SUCCESS 0
#define HidP_Input 0
#define HID_USAGE_PAGE_DIGITIZER 0
#define HID_USAGE_DIGITIZER_CONTACT_COUNT 0
#define TOUCHINPUT_STALE_CONTACT_TIMEOUT 1000
#define FINGERS 5

typedef unsigned int ULONG, *PULONG;
typedef unsigned short USHORT, *PUSHORT;
typedef unsigned long long ULONGLONG;
typedef unsigned char UCHAR, BOOLEAN;
typedef struct { BOOLEAN InContact; } TOUCH_CONTACT, *PTOUCH_CONTACT;
typedef struct
{
    ULONG FingerCount, ReportLength, FrameExpected, FrameReceived, FrameCount, Capacity, InContact;
    BOOLEAN HasContactCount, Pressed;
    PUSHORT FingerCollections;
    UCHAR Parse[FINGERS + 1];
    void *PreparsedData, *Source;
    PTOUCH_CONTACT Frame;
    ULONGLONG ReportTime, LastFrameTime;
} TOUCHINPUT_DEVICE, *PTOUCHINPUT_DEVICE;

static void *gTouchInput;
static ULONG Timers;

/* The test's reports: how many fingers follow, then whether each one touches */
static int HidP_GetUsageValue(int Type, int Page, int Collection, int Usage, PULONG Value, void *Data, const UCHAR *Report, ULONG Length)
{
    *Value = Report[0];
    return HIDP_STATUS_SUCCESS;
}

static void TouchInputReadContact(PTOUCHINPUT_DEVICE Device, USHORT Collection)
{
    Device->Frame[Device->FrameCount++].InContact = Device->Parse[1 + Collection];
}

static void UserEnterExclusive(void) { }
static void UserLeave(void) { }
static void PointerProcessTouchFrame(void *Source, PTOUCH_CONTACT Frame, ULONG Count) { }
static ULONGLONG KeQueryInterruptTime(void) { return 0; }
static void TouchInputArmStaleTimer(void *State, ULONGLONG Delay) { ++Timers; }

#include "touch_pressed_code.h"

static int Failures;

static void Check(PTOUCHINPUT_DEVICE Device, int Line, UCHAR Count, UCHAR First, UCHAR Second, ULONG InContact, BOOLEAN Pressed)
{
    const UCHAR Report[] = { Count, First, Second };
    ULONG Before = Timers;

    Device->Pressed = FALSE;
    if (!TouchInputDispatchReport(Device, Report, sizeof(Report)) || Device->InContact != InContact || Device->Pressed != Pressed ||
        Timers != Before + (InContact != 0))
    {
        printf("line %d: %u fingers, pressed %u\n", Line, Device->InContact, Device->Pressed);
        ++Failures;
    }
}

int main(void)
{
    USHORT Collections[FINGERS] = { 0, 1, 2, 3, 4 };
    TOUCH_CONTACT Frame[FINGERS];
    TOUCHINPUT_DEVICE Device = { .FingerCount = FINGERS, .ReportLength = FINGERS + 1, .Capacity = FINGERS, .HasContactCount = TRUE,
                                 .FingerCollections = Collections, .Frame = Frame };

    Check(&Device, __LINE__, 1, 1, 0, 1, TRUE);
    Check(&Device, __LINE__, 1, 1, 0, 1, FALSE);
    Check(&Device, __LINE__, 2, 1, 1, 2, TRUE);
    Check(&Device, __LINE__, 2, 1, 1, 2, FALSE);
    Check(&Device, __LINE__, 2, 0, 1, 1, FALSE);
    Check(&Device, __LINE__, 1, 0, 0, 0, FALSE);
    Check(&Device, __LINE__, 1, 1, 0, 1, TRUE);
    return Failures != 0;
}
