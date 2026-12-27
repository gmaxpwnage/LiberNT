/*
 * PROJECT:     LiberNT powrprof API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The low and critical battery settings of the balanced plan
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <apitest.h>
#include <windows.h>
#include <powrprof.h>

static const GUID Balanced = {0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}};
static const GUID Subgroup = {0xe73a048d, 0xbf27, 0x4f12, {0x97, 0x31, 0x8b, 0x20, 0x76, 0xe8, 0x89, 0x1f}};

/* As powercfg /q lists them on Windows 11 */
static const struct
{
    GUID Setting;
    PCWSTR Name;
    DWORD Value;
    DWORD Maximum;
    PCWSTR Last;
} Settings[] =
{
    {{0x5dbb7c9f, 0x38e9, 0x40d2, {0x97, 0x49, 0x4f, 0x8a, 0x0e, 0x9f, 0x64, 0x0f}}, L"Critical battery notification", 1, 1, L"On"},
    {{0x637ea02f, 0xbbcb, 0x4015, {0x8e, 0x2c, 0xa1, 0xc7, 0xb9, 0xc0, 0xb5, 0x46}}, L"Critical battery action", 2, 3, L"Shut down"},
    {{0x8183ba9a, 0xe910, 0x48da, {0x87, 0x69, 0x14, 0xae, 0x6d, 0xc1, 0x17, 0x0a}}, L"Low battery level", 10, 100, NULL},
    {{0x9a66d8d7, 0x4ff7, 0x4ef9, {0xb5, 0xa2, 0x5a, 0x32, 0x6c, 0xa2, 0xa4, 0x69}}, L"Critical battery level", 5, 100, NULL},
    {{0xbcded951, 0x187b, 0x4d05, {0xbc, 0xcc, 0xf7, 0xe5, 0x19, 0x60, 0xc2, 0x58}}, L"Low battery notification", 1, 1, L"On"},
    {{0xd8742dcb, 0x3e6a, 0x4b3c, {0xb3, 0xfe, 0x37, 0x46, 0x23, 0xcd, 0xcf, 0x06}}, L"Low battery action", 0, 3, L"Shut down"},
    {{0xf3c5027d, 0xcd16, 0x4930, {0xaa, 0x6b, 0x90, 0xdb, 0x84, 0x4a, 0x8f, 0x00}}, L"Reserve battery level", 7, 100, NULL},
};

START_TEST(BatterySettings)
{
    WCHAR Name[64];
    DWORD Size, Value;
    ULONG Index;

    /* A machine whose user changed them fails this */
    for (Index = 0; Index < _countof(Settings); Index++)
    {
        const GUID *Setting = &Settings[Index].Setting;

        winetest_push_context("%ls", Settings[Index].Name);
        Value = MAXDWORD;
        ok_long(PowerReadACValueIndex(NULL, &Balanced, &Subgroup, Setting, &Value), ERROR_SUCCESS);
        ok_long(Value, Settings[Index].Value);
        Value = MAXDWORD;
        ok_long(PowerReadDCValueIndex(NULL, &Balanced, &Subgroup, Setting, &Value), ERROR_SUCCESS);
        ok_long(Value, Settings[Index].Value);
        Size = sizeof(Name);
        ok_long(PowerReadFriendlyName(NULL, NULL, &Subgroup, Setting, (PUCHAR)Name, &Size), ERROR_SUCCESS);
        ok_wstr(Name, Settings[Index].Name);
        if (Settings[Index].Last)
        {
            Size = sizeof(Name);
            ok_long(PowerReadPossibleFriendlyName(NULL, &Subgroup, Setting, Settings[Index].Maximum, (PUCHAR)Name, &Size), ERROR_SUCCESS);
            ok_wstr(Name, Settings[Index].Last);
            Size = sizeof(Name);
            ok(PowerReadPossibleFriendlyName(NULL, &Subgroup, Setting, Settings[Index].Maximum + 1, (PUCHAR)Name, &Size) != ERROR_SUCCESS,
               "one more choice\n");
        }
        else
        {
            ok_long(PowerReadValueMax(NULL, &Subgroup, Setting, &Value), ERROR_SUCCESS);
            ok_long(Value, Settings[Index].Maximum);
        }
        winetest_pop_context();
    }
}
