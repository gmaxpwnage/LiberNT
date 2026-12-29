/*
 * PROJECT:     LiberNT powrprof API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The adaptive brightness setting of the balanced plan
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <apitest.h>
#include <windows.h>
#include <powrprof.h>

static const GUID Balanced = {0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}};
static const GUID Subgroup = {0x7516b95f, 0xf776, 0x4464, {0x8c, 0x53, 0x06, 0x16, 0x7f, 0x40, 0xcc, 0x99}};
static const GUID Setting = {0xfbd9aa66, 0x9553, 0x4097, {0xba, 0x44, 0xed, 0x6e, 0x9d, 0x65, 0xea, 0xb8}};

START_TEST(AdaptiveBrightness)
{
    DWORD Ac = MAXDWORD, Dc = MAXDWORD, Value;
    WCHAR Name[64];
    DWORD Size;

    ok_long(PowerReadACValueIndex(NULL, &Balanced, &Subgroup, &Setting, &Ac), ERROR_SUCCESS);
    ok_long(PowerReadDCValueIndex(NULL, &Balanced, &Subgroup, &Setting, &Dc), ERROR_SUCCESS);
    ok(Ac <= 1, "AC value %lu\n", Ac);
    ok(Dc <= 1, "DC value %lu\n", Dc);
    if (Ac > 1 || Dc > 1)
        return;

    ok_long(PowerWriteDCValueIndex(NULL, &Balanced, &Subgroup, &Setting, !Dc), ERROR_SUCCESS);
    Value = MAXDWORD;
    ok_long(PowerReadDCValueIndex(NULL, &Balanced, &Subgroup, &Setting, &Value), ERROR_SUCCESS);
    ok_long(Value, !Dc);
    Value = MAXDWORD;
    ok_long(PowerReadACValueIndex(NULL, &Balanced, &Subgroup, &Setting, &Value), ERROR_SUCCESS);
    ok_long(Value, Ac);
    ok_long(PowerWriteDCValueIndex(NULL, &Balanced, &Subgroup, &Setting, Dc), ERROR_SUCCESS);

    Size = sizeof(Name);
    ok_long(PowerReadPossibleFriendlyName(NULL, &Subgroup, &Setting, 0, (PUCHAR)Name, &Size), ERROR_SUCCESS);
    ok_wstr(Name, L"Off");
    Size = sizeof(Name);
    ok_long(PowerReadPossibleFriendlyName(NULL, &Subgroup, &Setting, 1, (PUCHAR)Name, &Size), ERROR_SUCCESS);
    ok_wstr(Name, L"On");
    Size = sizeof(Name);
    ok(PowerReadPossibleFriendlyName(NULL, &Subgroup, &Setting, 2, (PUCHAR)Name, &Size) != ERROR_SUCCESS, "a third choice\n");
}
