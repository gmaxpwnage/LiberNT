/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Check which registry entries of an added package are left to the installer
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <hostcrt.h>
#include "dll/win32/setupapi/install.c"
#include <hostwine.h>
#include <hostkernel32.h>

typedef struct _LINE
{
    PCWSTR Section, Key, Fields[2];
} LINE;

static const LINE *Lines;
static UINT LineCount;

static BOOL
Find(UINT Index, PCWSTR Section, PCWSTR Key, PINFCONTEXT Context)
{
    for (; Index < LineCount; ++Index)
    {
        if (!_wcsicmp(Lines[Index].Section, Section) && (!Key || (Lines[Index].Key && !_wcsicmp(Lines[Index].Key, Key))))
        {
            Context->Line = Index;
            return TRUE;
        }
    }
    return FALSE;
}

BOOL WINAPI
SetupFindFirstLineW(HINF Inf, PCWSTR Section, PCWSTR Key, PINFCONTEXT Context)
{
    return Find(0, Section, Key, Context);
}

BOOL WINAPI
SetupFindNextLine(PINFCONTEXT Previous, PINFCONTEXT Context)
{
    return Find(Previous->Line + 1, Lines[Previous->Line].Section, NULL, Context);
}

BOOL WINAPI
SetupFindNextMatchLineW(PINFCONTEXT Previous, PCWSTR Key, PINFCONTEXT Context)
{
    return Find(Previous->Line + 1, Lines[Previous->Line].Section, Key, Context);
}

DWORD WINAPI
SetupGetFieldCount(PINFCONTEXT Context)
{
    return Lines[Context->Line].Fields[1] ? 2 : 1;
}

BOOL WINAPI
SetupGetStringFieldW(PINFCONTEXT Context, DWORD Index, PWSTR Buffer, DWORD Size, PDWORD Needed)
{
    PCWSTR Text = Index >= 1 && Index <= 2 ? Lines[Context->Line].Fields[Index - 1] : NULL;

    if (!Text)
        return FALSE;
    if (Needed)
        *Needed = wcslen(Text) + 1;
    if (Size <= wcslen(Text))
        return FALSE;
    wcscpy(Buffer, Text);
    return TRUE;
}

static BOOL
Entry(PCWSTR Root, PCWSTR Key, PCWSTR Service)
{
    const LINE Inf[] = { { L"Install", L"AddReg", { L"Plain", L"Values" } }, { L"Plain", NULL, { L"HKR", L"Sub\\Key" } },
                         { L"Values", NULL, { L"HKR", L"" } }, { L"Values", NULL, { Root, Key } } };

    Lines = Inf;
    LineCount = ARRAYSIZE(Inf);
    return SETUPAPI_HasAbsoluteRegistry((HINF)1, L"Install", Service);
}

int main(void)
{
    static const LINE Needed[] = { { L"Install", L"Needs", { L"Shared" } }, { L"Shared", L"AddReg", { L"Values" } },
                                   { L"Values", NULL, { L"HKCR", L"Key" } } };
#define SERVICES L"SYSTEM\\CurrentControlSet\\Services\\"

    HOST_CHECK(!Entry(L"HKR", L"WinBio\\Configurations", L"Own"));
    HOST_CHECK(!Entry(L"hkr", L"", L""));
    HOST_CHECK(Entry(L"HKLM", SERVICES L"Other\\Databases", L"Own"));
    HOST_CHECK(Entry(L"HKLM", L"SOFTWARE\\Own", L"Own"));
    HOST_CHECK(Entry(L"HKCR", NULL, L"Own"));
    HOST_CHECK(!Entry(L"HKLM", SERVICES L"own", L"Own"));
    HOST_CHECK(!Entry(L"HKLM", L"\\System\\CurrentControlSet\\Services\\OWN\\Parameters", L"Own"));
    HOST_CHECK(Entry(L"HKLM", SERVICES L"Owner", L"Own"));
    HOST_CHECK(Entry(L"HKLM", SERVICES L"Own", L""));

    Lines = Needed;
    LineCount = ARRAYSIZE(Needed);
    HOST_CHECK(SETUPAPI_HasAbsoluteRegistry((HINF)1, L"Install", L"Own"));
    HOST_CHECK(!SETUPAPI_HasAbsoluteRegistry((HINF)1, L"Install.HW", L"Own"));
    return HOST_CHECK_DONE();
}
