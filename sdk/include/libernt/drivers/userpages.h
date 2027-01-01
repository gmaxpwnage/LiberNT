/*
 * PROJECT:     LiberNT driver interfaces
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tells drivers that pin a program's pages when such pages are taken away to be used again
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* The memory manager keeps pinned pages out of use, but a driver that maps memory of its own into programs reuses it
 * as soon as the mapping is gone. It calls back after the mapping went and before the memory is used again, at
 * IRQL <= APC_LEVEL. Argument1 is the range, Argument2 is NULL */
#define USER_PAGES_CALLBACK L"\\Callback\\LiberNTUserPagesUnmapped"

typedef struct _USER_PAGES_UNMAPPED
{
    PEPROCESS Process;
    ULONG_PTR Address;
    SIZE_T Length;
} USER_PAGES_UNMAPPED, *PUSER_PAGES_UNMAPPED;
