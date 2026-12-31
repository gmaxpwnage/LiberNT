/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Check which packages both driver database writers leave to a user-mode installer
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <hostcrt.h>
#include <initguid.h>
#include <cguid.h>
#include "dll/win32/setupapi/driver.c"
#include <hostwine.h>
#include <hostkernel32.h>

const GUID GUID_NULL;
unsigned long InboxFlags(const char *Guid, const char *Sections);

static BOOL CoInstallerSection;
static PCWSTR AbsoluteSection;
static DWORD PackageConfigFlags;

LONG WINAPI
RegCreateKeyExW(HKEY Key, LPCWSTR Name, DWORD Reserved, LPWSTR Class, DWORD Options, REGSAM Access,
                LPSECURITY_ATTRIBUTES Security, PHKEY Result, LPDWORD Disposition)
{
    *Result = (HKEY)1;
    return ERROR_SUCCESS;
}

LONG WINAPI
RegSetValueExW(HKEY Key, LPCWSTR Name, DWORD Reserved, DWORD Type, const BYTE *Data, DWORD Size)
{
    if (!wcscmp(Name, L"ConfigFlags"))
    {
        HOST_CHECK(Type == REG_DWORD && Size == sizeof(DWORD));
        memcpy(&PackageConfigFlags, Data, sizeof(DWORD));
    }
    return ERROR_SUCCESS;
}

LONG WINAPI RegCloseKey(HKEY Key) { return ERROR_SUCCESS; }
LONG WINAPI RegDeleteKeyW(HKEY Key, LPCWSTR Name) { return ERROR_SUCCESS; }

LONG WINAPI
RegQueryInfoKeyW(HKEY Key, LPWSTR Class, LPDWORD ClassLength, LPDWORD Reserved, LPDWORD SubKeys, LPDWORD LongestSubKey,
                 LPDWORD LongestClass, LPDWORD Values, LPDWORD LongestName, LPDWORD LongestValue, LPDWORD Security, PFILETIME Time)
{
    *SubKeys = *Values = 0;
    return ERROR_SUCCESS;
}

BOOL WINAPI
SetupFindFirstLineW(HINF Inf, PCWSTR Section, PCWSTR Key, PINFCONTEXT Context)
{
    return CoInstallerSection && !wcscmp(Section, L"Install.CoInstallers");
}

BOOL
SETUPAPI_HasAbsoluteRegistry(HINF Inf, PCWSTR Section, PCWSTR Service)
{
    return AbsoluteSection && !wcscmp(Section, AbsoluteSection);
}

static DWORD
PackageFlags(const GUID *Class, BOOL CoInstallers, PCWSTR Absolute)
{
    CoInstallerSection = CoInstallers;
    AbsoluteSection = Absolute;
    PackageConfigFlags = MAXDWORD;
    DriverDatabaseRecordConfiguration((HINF)1, (HKEY)1, L"Install", Class);
    return PackageConfigFlags;
}

static void
CheckClass(const GUID *Class, DWORD Expected)
{
    char Text[40];

    snprintf(Text, sizeof(Text), "{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
             (unsigned)Class->Data1, Class->Data2, Class->Data3, Class->Data4[0], Class->Data4[1],
             Class->Data4[2], Class->Data4[3], Class->Data4[4], Class->Data4[5], Class->Data4[6], Class->Data4[7]);
    HOST_CHECK_MSG(InboxFlags(Text, "") == Expected, "in-box class %s", Text);
    HOST_CHECK_MSG(PackageFlags(Class, FALSE, NULL) == Expected, "added class %s", Text);
    HOST_CHECK(InboxFlags(Text, "[Install.CoInstallers]\r\nAddReg=Values\r\n") == CONFIGFLAG_FINISH_INSTALL);
    HOST_CHECK(PackageFlags(Class, TRUE, NULL) == CONFIGFLAG_FINISH_INSTALL);
}

/* What the kernel cannot write is left to the installer, whatever the class */
static void
CheckRegistry(const char *Sections, DWORD Expected)
{
    unsigned long Flags = InboxFlags("{53d29ef7-377c-4d14-864b-eb3a85769359}", Sections);

    HOST_CHECK_MSG(Flags == Expected, "flags %lx for\n%s", Flags, Sections);
}

int main(void)
{
    static const GUID Biometric = { 0x53d29ef7, 0x377c, 0x4d14, { 0x86, 0x4b, 0xeb, 0x3a, 0x85, 0x76, 0x93, 0x59 } };

    CheckRegistry("[Install.HW]\r\nAddReg=Values\r\n[Values]\r\nHKR,\"Sub\\Key\",Value,,1\r\n", 0);
    CheckRegistry("AddReg=Values\r\n[Values]\r\nHKR,,Value,,1\r\nHKLM,\"SYSTEM\\CurrentControlSet\\Services\\Other\\Databases\",Value,,1\r\n",
                  CONFIGFLAG_FINISH_INSTALL);
    CheckRegistry("[Install.HW]\r\nAddReg=Values\r\n[Values]\r\nHKLM,\"SOFTWARE\\Key\",Value,,1\r\n", CONFIGFLAG_FINISH_INSTALL);
    CheckRegistry("Needs=Shared\r\n[Shared]\r\nAddReg=Values\r\n[Values]\r\nHKCR,Key,Value,,1\r\n", CONFIGFLAG_FINISH_INSTALL);
#define SERVICE "[Install.Services]\r\nAddService=Own,2,Service\r\n[Service]\r\nServiceType=1\r\nStartType=3\r\nServiceBinary=own.sys\r\n"
    CheckRegistry("AddReg=Values\r\n" SERVICE "[Values]\r\nHKLM,\"SYSTEM\\CurrentControlSet\\Services\\own\\Parameters\",Value,,1\r\n", 0);
    CheckRegistry("AddReg=Values\r\n" SERVICE "[Values]\r\nHKLM,\"SYSTEM\\CurrentControlSet\\Services\\Owner\",Value,,1\r\n",
                  CONFIGFLAG_FINISH_INSTALL);
    CheckRegistry(SERVICE "AddReg=Values\r\n[Values]\r\nHKLM,\"SYSTEM\\CurrentControlSet\\Services\\Other\",Value,,1\r\n", 0);
    HOST_CHECK(PackageFlags(&Biometric, FALSE, NULL) == 0);
    HOST_CHECK(PackageFlags(&Biometric, FALSE, L"Install") == CONFIGFLAG_FINISH_INSTALL);
    HOST_CHECK(PackageFlags(&Biometric, FALSE, L"Install.HW") == CONFIGFLAG_FINISH_INSTALL);
    CheckClass(&GUID_DEVCLASS_PORTS, CONFIGFLAG_FINISH_INSTALL);
    CheckClass(&GUID_DEVCLASS_NET, CONFIGFLAG_FINISH_INSTALL);
    CheckClass(&GUID_DEVCLASS_MEDIA, CONFIGFLAG_FINISH_INSTALL);
    CheckClass(&GUID_DEVCLASS_DISKDRIVE, 0);
    CheckClass(&GUID_DEVCLASS_VOLUME, 0);
    CheckClass(&GUID_DEVCLASS_KEYBOARD, 0);
    CheckClass(&GUID_DEVCLASS_MOUSE, 0);
    CheckClass(&GUID_DEVCLASS_MONITOR, 0);
    CheckClass(&GUID_DEVCLASS_DISPLAY, 0);
    CheckClass(&GUID_DEVCLASS_HDC, 0);
    return HOST_CHECK_DONE();
}
