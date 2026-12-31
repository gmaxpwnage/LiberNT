/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The Phone Service finds the radio of any driver by its device interface
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <hostcheck.h>
#include <cfgmgr32.h>

static const WCHAR *Interfaces;
static ULONG InterfacesLength, Late, Blocks, Opened;
static const WCHAR *Broken;

static LPVOID Allocate(SIZE_T Size)
{
    ++Blocks;
    return malloc(Size);
}

static BOOL Free(LPVOID Block)
{
    --Blocks;
    free(Block);
    return TRUE;
}

static CONFIGRET ListSize(PULONG Length, LPGUID Class, DEVINSTID_W Device, ULONG Flags)
{
    static const GUID Radio = { 0x002eef0a, 0xbecf, 0x4ece, { 0x80, 0xe7, 0x2f, 0x69, 0xb3, 0xad, 0x98, 0xfb } };

    HOST_CHECK(!memcmp(Class, &Radio, sizeof(Radio)) && !Device && Flags == CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    *Length = Late ? 2 : InterfacesLength;
    return CR_SUCCESS;
}

static CONFIGRET ListRead(LPGUID Class, DEVINSTID_W Device, PWSTR Buffer, ULONG Length, ULONG Flags)
{
    (void)Class, (void)Device, (void)Flags;
    if (Late)
    {
        --Late;
        return CR_BUFFER_SMALL;
    }
    HOST_CHECK(Length == InterfacesLength);
    memcpy(Buffer, Interfaces, Length * sizeof(WCHAR));
    return CR_SUCCESS;
}

static HANDLE OpenPath(LPCWSTR Path, DWORD Flags)
{
    HOST_CHECK(Flags == FILE_FLAG_OVERLAPPED);
    ++Opened;
    return Broken && Path[4] == Broken[4] ? INVALID_HANDLE_VALUE : (HANDLE)(ULONG_PTR)Path[4];
}

#undef HeapAlloc
#undef HeapFree
#define GetProcessHeap() NULL
#define HeapAlloc(Heap, Flags, Size) Allocate(Size)
#define HeapFree(Heap, Flags, Block) Free(Block)
#define CM_Get_Device_Interface_List_SizeW ListSize
#define CM_Get_Device_Interface_ListW ListRead
#define CreateFileW(Path, Access, Share, Security, Disposition, Flags, Template) OpenPath(Path, Flags)

#include "../../../base/services/phonesvc/radio.c"

#define ONE L"\\\\?\\ACPI#QCOM0001#0"
#define TWO L"\\\\?\\USB#VID_1234#1"

int main(void)
{
    static const WCHAR Both[] = ONE L"\0" TWO L"\0", None[] = L"";

    Interfaces = None;
    InterfacesLength = 1;
    HOST_CHECK(RadioOpen() == INVALID_HANDLE_VALUE && !Opened && !Blocks);

    Interfaces = Both;
    InterfacesLength = ARRAYSIZE(Both);
    HOST_CHECK(RadioOpen() == (HANDLE)(ULONG_PTR)L'A' && Opened == 1 && !Blocks);
    Broken = ONE;
    HOST_CHECK(RadioOpen() == (HANDLE)(ULONG_PTR)L'U' && Opened == 3 && !Blocks);

    /* Another radio arrived between the two questions */
    Late = 2;
    HOST_CHECK(RadioOpen() == (HANDLE)(ULONG_PTR)L'U' && !Late && !Blocks);

    Interfaces = ONE L"\0";
    InterfacesLength = ARRAYSIZE(ONE) + 1;
    HOST_CHECK(RadioOpen() == INVALID_HANDLE_VALUE && !Blocks);
    return HOST_CHECK_DONE();
}
