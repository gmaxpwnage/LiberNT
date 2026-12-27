/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the system does when a battery gets low, critical or fails
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <stdint.h>
#include <stdio.h>
#define PAGED_CODE()
#define DPRINT1(...) ((void)0)
#define VOID void
#define _In_
#define _Inout_
#define TRUE 1
#define FALSE 0
#define min(a, b) ((a) < (b) ? (a) : (b))
#define NT_SUCCESS(s) ((NTSTATUS)(s) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BB)
#define BATTERY_UNKNOWN_CAPACITY 0xFFFFFFFF
#define BATTERY_POWER_ON_LINE 1
#define BATTERY_DISCHARGING 2
#define BATTERY_CHARGING 4
#define BATTERY_CRITICAL 8
#define POWER_ACTION_QUERY_ALLOWED 1
#define POWER_ACTION_UI_ALLOWED 2
#define POWER_ACTION_OVERRIDE_APPS 4
#define POWER_ACTION_CRITICAL 0x80000000
typedef uint8_t BOOLEAN;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int32_t NTSTATUS;
enum { PoAc, PoDc };
enum { PowerActionSleep = 2, PowerActionHibernate, PowerActionShutdown, PowerActionShutdownReset, PowerActionShutdownOff };
enum { PowerSystemSleeping1 = 2, PowerSystemHibernate = 5, PowerSystemShutdown };
enum { GUID_BATTERY_DISCHARGE_LEVEL_0, GUID_BATTERY_DISCHARGE_LEVEL_1, GUID_BATTERY_DISCHARGE_ACTION_0, GUID_BATTERY_DISCHARGE_ACTION_1 };

static ULONG Settings[4], Known, Calls, LastAction, LastFlags, Unsupported;
static int Keys[4] = { 0, 1, 2, 3 };
#define GUID_BATTERY_DISCHARGE_LEVEL_0 Keys[0]
#define GUID_BATTERY_DISCHARGE_LEVEL_1 Keys[1]
#define GUID_BATTERY_DISCHARGE_ACTION_0 Keys[2]
#define GUID_BATTERY_DISCHARGE_ACTION_1 Keys[3]
static int Failures;
#define CHECK(c) do { if (!(c)) { printf("line %d: %s\n", __LINE__, #c); Failures++; } } while (0)

static BOOLEAN PopReadPowerSettingFor(int *Setting, int Source, void *Value, ULONG Length)
{
    CHECK(Source == PoDc && Length == sizeof(ULONG));
    if (!Known)
        return FALSE;
    *(ULONG *)Value = Settings[*Setting];
    return TRUE;
}

static NTSTATUS ZwInitiatePowerAction(int Action, int State, ULONG Flags, BOOLEAN Asynchronous)
{
    if (Unsupported & (1u << Action))
        return STATUS_NOT_SUPPORTED;
    CHECK(Action != PowerActionShutdownOff || State == PowerSystemShutdown);
    Calls++;
    LastAction = Action;
    LastFlags = Flags;
    return STATUS_SUCCESS;
}

typedef struct
{
    ULONG PowerState, Capacity, FullCapacity, CriticalCapacity, Alarm;
    BOOLEAN Known;
} POP_SOURCE_BATTERY, *PPOP_SOURCE_BATTERY;
#include "po_battery_alarm.h"

static POP_SOURCE_BATTERY Battery;

static ULONG Report(ULONG State, ULONG Capacity)
{
    Calls = LastAction = 0;
    Battery.PowerState = State;
    Battery.Capacity = Capacity;
    PopSourceProtect(&Battery);
    CHECK(Calls <= 1);
    return LastAction;
}

static void Fresh(void)
{
    Battery = (POP_SOURCE_BATTERY){ .Known = TRUE, .FullCapacity = 10000, .CriticalCapacity = 300 };
    Unsupported = 0;
}

int main(void)
{
    /* The defaults of Windows: hibernate at 5 percent, nothing at 10 */
    Fresh();
    CHECK(!Report(BATTERY_DISCHARGING, 900));
    CHECK(!Report(BATTERY_DISCHARGING, 501));
    CHECK(Report(BATTERY_DISCHARGING, 500) == PowerActionHibernate);
    /* Once, until there is a supply again */
    CHECK(!Report(BATTERY_DISCHARGING, 490));
    CHECK(!Report(BATTERY_DISCHARGING, 600));
    CHECK(!Report(BATTERY_DISCHARGING, 480));
    CHECK(!Report(BATTERY_POWER_ON_LINE | BATTERY_CHARGING, 480));
    CHECK(Report(BATTERY_DISCHARGING, 480) == PowerActionHibernate);
    /* A battery about to fail acts again */
    CHECK(Report(BATTERY_DISCHARGING | BATTERY_CRITICAL, 470) == PowerActionHibernate);
    CHECK(!Report(BATTERY_DISCHARGING | BATTERY_CRITICAL, 460));

    /* The higher of the two levels counts */
    Fresh();
    Battery.CriticalCapacity = 1000;
    CHECK(!Report(BATTERY_DISCHARGING, 1001));
    CHECK(Report(BATTERY_DISCHARGING, 1000) == PowerActionHibernate);
    Fresh();
    Battery.CriticalCapacity = BATTERY_UNKNOWN_CAPACITY;
    CHECK(!Report(BATTERY_DISCHARGING, 501));
    CHECK(Report(BATTERY_DISCHARGING, 500) == PowerActionHibernate);

    /* What cannot sleep or hibernate shuts down */
    Fresh();
    Unsupported = 1 << PowerActionHibernate;
    CHECK(Report(BATTERY_DISCHARGING, 500) == PowerActionShutdownOff);
    /* A program may hold that up, but not once the battery fails */
    CHECK((LastFlags & POWER_ACTION_QUERY_ALLOWED) && !(LastFlags & (POWER_ACTION_OVERRIDE_APPS | POWER_ACTION_CRITICAL)));
    CHECK(Report(BATTERY_DISCHARGING | BATTERY_CRITICAL, 400) == PowerActionShutdownOff);
    CHECK(LastFlags == POWER_ACTION_CRITICAL);
    Fresh();
    Unsupported = 1 << PowerActionHibernate | 1 << PowerActionShutdownOff;
    CHECK(!Report(BATTERY_DISCHARGING, 500));
    Unsupported = 0;
    CHECK(Report(BATTERY_DISCHARGING, 500) == PowerActionHibernate);

    /* The supply: a level alone does nothing there, a failing battery that discharges does */
    Fresh();
    CHECK(!Report(BATTERY_POWER_ON_LINE | BATTERY_DISCHARGING, 100));
    CHECK(!Report(BATTERY_POWER_ON_LINE | BATTERY_CRITICAL, 0));
    CHECK(Report(BATTERY_POWER_ON_LINE | BATTERY_DISCHARGING | BATTERY_CRITICAL, 0) == PowerActionHibernate);

    /* An unknown charge says nothing, unless the battery does */
    Fresh();
    CHECK(!Report(BATTERY_DISCHARGING, BATTERY_UNKNOWN_CAPACITY));
    Battery.FullCapacity = Battery.CriticalCapacity = BATTERY_UNKNOWN_CAPACITY;
    CHECK(!Report(BATTERY_DISCHARGING, 1));
    CHECK(Report(BATTERY_DISCHARGING | BATTERY_CRITICAL, BATTERY_UNKNOWN_CAPACITY) == PowerActionHibernate);
    Fresh();
    Battery.Known = FALSE;
    CHECK(!Report(BATTERY_DISCHARGING | BATTERY_CRITICAL, 0));

    /* The user's settings */
    Known = 1;
    Settings[0] = 7; Settings[1] = 20; Settings[2] = PopSourceShutdown; Settings[3] = PopSourceSleep;
    Fresh();
    CHECK(!Report(BATTERY_DISCHARGING, 2001));
    CHECK(Report(BATTERY_DISCHARGING, 2000) == PowerActionSleep);
    CHECK(!Report(BATTERY_DISCHARGING, 701));
    CHECK(Report(BATTERY_DISCHARGING, 700) == PowerActionShutdownOff);
    /* Nothing, until the user wants something */
    Fresh();
    Settings[2] = Settings[3] = PopSourceDoNothing;
    CHECK(!Report(BATTERY_DISCHARGING, 100));
    CHECK(!Report(BATTERY_DISCHARGING | BATTERY_CRITICAL, 0));
    Settings[2] = PopSourceShutdown;
    CHECK(Report(BATTERY_DISCHARGING | BATTERY_CRITICAL, 0) == PowerActionShutdownOff);

    printf("%s\n", Failures ? "FAILED" : "ok");
    return Failures != 0;
}
