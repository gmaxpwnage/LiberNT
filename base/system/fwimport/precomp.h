/*
 * PROJECT:     LiberNT Phone Firmware Import
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Private header
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#ifndef UNIT_TEST
#include <stdio.h>
#include <string.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>

#define NTOS_MODE_USER
#include <ndk/cmfuncs.h>
#include <ndk/exfuncs.h>
#include <ndk/iofuncs.h>
#include <ndk/mmfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/setypes.h>
#endif

#include "fwimport.h"

#ifndef FwiAllocate
#define FwiAllocate(Size)   RtlAllocateHeap(RtlGetProcessHeap(), 0, (Size))
#define FwiFree(Buffer)     RtlFreeHeap(RtlGetProcessHeap(), 0, (Buffer))
#endif

NTSTATUS
FwiReadVolume(
    _In_ const FWI_VOLUME *Volume,
    _In_ ULONG64 Offset,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length);
